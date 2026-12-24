"""A boot partition as on a real disk (64 MiB, FAT32, 512-byte clusters), and ways to damage it, for the tests."""
import os
import random
import struct
import subprocess
import tempfile

ENV = dict(os.environ, MTOOLS_SKIP_CHECK="1")
SIZE = 64 << 20


def sh(*cmd, data=None):
    return subprocess.run([str(c) for c in cmd], input=data, check=True, capture_output=True, env=ENV).stdout


def rnd(seed, n):
    return random.Random(seed).randbytes(n)


FILES = {
    "/EFI/BOOT/BOOTX64.EFI": rnd("efi", 126000), "/kernel.efi": rnd("k-a", 300000), "/initrd.img": rnd("i-a", 260000),
    "/gbos/a/initrd.img": rnd("i-a2", 250000), "/gbos/a/release.txt": b"google build 1\n", "/gbos/b/kernel.efi": rnd("k-b", 310000),
    "/gbos/b/initrd.img": rnd("i-b", 270000), "/gbos/b/release.txt": b"google build 2\n" * 40, "/gbos/update-state.txt": b"updating b\n" * 60,
    "/loader/loader.conf": b"default lapis-debug.conf\n",
    **{f"/loader/entries/{n}": f"title {n}\n".encode() * k for k, n in
       ((40, "lapis-quiet.conf"), (41, "lapis-debug.conf"), (3, "prev-lapis-quiet.conf"), (42, "prev-lapis-debug.conf"), (2, "gbos-self-update.conf"))}}


def volume(path, files=FILES):
    """Written by mkfs.fat and mtools, not by our own code"""
    with open(path, "wb") as f:
        f.truncate(SIZE)
    sh("mkfs.fat", "-F", 32, "-s", 1, "-n", "ESP", "-i", "461813AC", path)
    for d in ("/EFI", "/EFI/BOOT", "/loader", "/loader/entries", "/gbos", "/gbos/a", "/gbos/b"):
        sh("mmd", "-i", path, "::" + d)
    for name, data in files.items():
        sh("mcopy", "-i", path, "-", "::" + name, data=data)
    with open(path, "rb") as f:
        return f.read()


class Vol:
    """The partition's bytes, to be damaged at a known place"""
    def __init__(self, data):
        self.b = bytearray(data)
        self.rsv, self.fsz, self.root = (struct.unpack_from(f, data, o)[0] for f, o in (("<H", 14), ("<I", 36), ("<I", 44)))
        self.data, self.n = (self.rsv + 2 * self.fsz) * 512, len(data) // 512 - self.rsv - 2 * self.fsz

    def at(self, cluster):
        return self.data + (cluster - 2) * 512

    def link(self, copy, cluster, value=None):
        """The entry of a cluster in FAT 1 (copy 0) or FAT 2 (copy 1)"""
        at = (self.rsv + copy * self.fsz) * 512 + cluster * 4
        if value is not None:
            struct.pack_into("<I", self.b, at, value)
        return struct.unpack_from("<I", self.b, at)[0]

    def chain(self, first, copy=0, whole=False):
        """The clusters from first on. whole: none if the last one does not carry an end mark"""
        out = []
        while 2 <= first < self.n + 2:
            out.append(first)
            first = self.link(copy, first) & 0x0FFFFFFF
        return [] if whole and first < 0x0FFFFFF8 else out

    def slot(self, path, whole=False):
        """(place of its folder entry, first cluster, places of its long name)"""
        chain, at, first, parts = self.chain(self.root, whole=whole), None, None, []
        for name in path.strip("/").split("/"):
            text, long, parts = "", b"", []
            for at in (self.at(c) + i for c in chain for i in range(0, 512, 32)):
                d = self.b[at:at + 32]
                if d[0] in (0, 0xE5):
                    long, parts = b"", []
                    continue
                if d[11] == 0x0F:
                    long, parts = d[1:11] + d[14:26] + d[28:32] + long, parts + [at]
                    continue
                short = d[:8].decode("latin1").rstrip() + ("." + d[8:11].decode("latin1").rstrip()).rstrip(".")
                text = long.decode("utf-16le").split("\0")[0] or short
                if text.lower() == name.lower():
                    break
                long, parts = b"", []
            else:
                raise KeyError(path)
            first = struct.unpack_from("<H", self.b, at + 26)[0] | struct.unpack_from("<H", self.b, at + 20)[0] << 16
            chain = self.chain(first, whole=whole)
        return at, first, parts


def one_damage(data, folders, paths):
    """[(what, {place: byte})]: every way to damage one entry of these folders, one link of these paths' first clusters or the
    start of their data. Only what changes the disk, and the same change only once."""
    v, out = Vol(data), []
    for folder in folders:
        for c in v.chain(v.slot(folder)[1] if folder.strip("/") else v.root):
            for at in range(v.at(c), v.at(c) + 512, 32):
                d = v.b[at:at + 32]
                if d[0] in (0, 0xE5):
                    continue
                name = f"long name at {at % 512}" if d[11] == 0x0F else d[:11].decode("latin1").rstrip()
                out += [(f"{folder.rstrip('/')}/{name}, {how}", {at + i: x}) for how, i, x in (
                    ("deleted", 0, 0xE5), ("end of the folder", 0, 0), ("first letter", 0, d[0] ^ 1), ("second letter", 1, d[1] ^ 4),
                    ("kind", 11, d[11] ^ 0x10), ("part of a long name", 11, 0x0F), ("place, high", 20, d[20] ^ 0xFF),
                    ("place", 26, d[26] ^ 0xFF), ("size", 28, d[28] ^ 0xFF))]
    for p in paths:
        c = v.slot(p)[1]
        out += [(f"{p}, FAT {'and'.join(str(t + 1) for t in tables)} {to:x}", {(v.rsv + t * v.fsz) * 512 + c * 4 + i: x for t in tables
                 for i, x in enumerate(struct.pack("<I", to))}) for tables in ((0,), (1,), (0, 1)) for to in (0, 0x0FFFFFFF, c + 7)]
        out += [(f"{p}, first {n} bytes 0", dict.fromkeys(range(v.at(c), v.at(c) + n), 0)) for n in (1, 32, 64, 512)]
    once = {}
    for what, patch in out:
        real = tuple((at, x) for at, x in sorted(patch.items()) if v.b[at] != x)
        if real:
            once.setdefault(real, what)
    return [(what, dict(real)) for real, what in once.items()]


def damage(data, rng):
    """One case of random damage: (what, the damaged bytes). Bits, sectors, chains, folder entries; 1 to 4 of them."""
    v, what = Vol(data), []
    folders = [v.at(c) for c in v.chain(v.root)]
    for p in ("/loader", "/loader/entries", "/gbos", "/gbos/a", "/gbos/b", "/EFI", "/EFI/BOOT"):
        try:
            folders += [v.at(c) for c in v.chain(v.slot(p)[1])]
        except KeyError:
            pass
    used = [c for c in range(2, min(4000, v.n)) if v.link(0, c)]
    for _ in range(rng.choice((1, 1, 1, 2, 3, 4))):
        kind = rng.choice(("bit", "sector", "chain", "entry"))
        # where it hurts: the tables' used part, the folders, now and then anywhere
        meta = [(v.rsv + i * v.fsz) * 512 + rng.randrange(max(used) // 128 + 1) * 512 for i in (0, 1)] + [rng.choice(folders)] * 2
        place = rng.choice(meta + [512, rng.randrange(0, len(data), 512)] if rng.random() < .9 else [0])
        if kind == "bit":
            at = place + rng.randrange(512)
            v.b[at] ^= 1 << rng.randrange(8)
        elif kind == "sector":
            v.b[place:place + 512] = rng.choice((bytes(512), b"\xff" * 512, rng.randbytes(512), bytes(v.b[(o := rng.choice(meta)):o + 512])))
        elif kind == "chain":
            place = rng.choice(used)
            to = rng.choice((0, 1, 0x0FFFFFF7, 0x0FFFFFFF, v.n + 2, rng.randrange(2, v.n + 2), rng.choice(used), place))
            for i in rng.choice(((0,), (1,), (0, 1))):
                v.link(i, place, to)
        else:
            place = rng.choice(folders) + rng.randrange(16) * 32
            at, n = rng.choice(((0, 1), (0, 11), (11, 1), (13, 1), (20, 2), (26, 2), (28, 4), (0, 32)))
            v.b[place + at:place + at + n] = rng.choice((bytes(n), rng.randbytes(n), struct.pack("<I", rng.choice(used))[:n].ljust(n, b"\0")))
        what.append(f"{kind} at {place}")
    return ", ".join(what), bytes(v.b)

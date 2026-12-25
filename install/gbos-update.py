#!/usr/bin/env python3
"""Update an installed Googlebook (USB stick or internal disk) to a newer release and keep the user's data.

The disk has two slots, a and b, the way Android lays them out: the dynamic partitions <name>_a / <name>_b in super
(one LP metadata describes both), and boot_x, init_boot_x, vendor_boot_x, vbmeta_x, pvmfw_x, recovery_x, ota_recovery_x.
A release image fills slot a. An update writes the new release into the slot that is NOT started by default, while
the running one stays untouched, then points the boot menu at it:
  - the dynamic partitions go to free space in super (the old ones of that slot are dropped), the physical slot
    partitions are overwritten, the LP metadata is rewritten with the other slot's extents unchanged;
  - the ESP gets /gbos/<slot>/initrd.img (the release's ramdisk, lz4, plus its bootconfig with
    androidboot.slot_suffix=_<slot> and this disk's boot_a GUID) and, when the kernel differs from every kernel already
    there, /gbos/<slot>/kernel.efi;
  - the release's entries (lapis-quiet.conf, lapis-debug.conf; releases before v0.2 also lapis.conf) start the new slot;
    the running slot's quiet and serial-debug entries become prev-<entry> "... (previous version)" when the ESP has room
    for both slots' files, and a running-slot entry the release no longer has (the plain lapis.conf) is removed.
Never written: userdata, metadata, misc, frp_persist, desktop_security_persist, desktop_security_storage, the GPT, and
every partition that is not a slot partition, super or the ESP. Nothing else of the disk changes.

Refused before anything is written: a disk whose partition table differs from the release's (except where userdata
starts), another AVB key, another model, another KeyMint/Gatekeeper selection (the lock screen and keystore keys
depend on them), an older Google build, too little room in super, a release that fails its checksums, a FAT whose
size field reaches past its partition.

Order of the writes (inspect the progress file and boot menu before retrying):
  state file -> [installer stick: its internal-disk entries all start the running slot from the stick's own copy, and
  nothing on the stick points at the target slot] -> the target slot's old entries and files removed -> dynamic
  partitions -> physical slot partitions -> LP metadata -> new boot files -> [installer stick: its menu starts the new
  slot, "(previous version)" the running one] -> the disk's menu switched -> state file removed.
When the ESP cannot hold both versions' boot files (on the KANO's 64 MiB ESP: every Google build with a new kernel), the
old ones are removed before the new ones are written (--without-fallback, or an installer stick that keeps the running
version): from then until the menu is switched, the disk's own menu cannot start either version, and a stop there says
so. Inspect the disk before resuming. (Only when the new files would still fit next to the old ones but two previous-version
entries would not, i.e. within a few KiB, the new files go first and the old ones after the switch.)

usage:
  gbos-update.py inspect  <disk>
  gbos-update.py plan     <disk> <source> [--mode stick|nvme]
  gbos-update.py apply    <disk> <source> --mode stick|nvme [--rdev MAJ:MIN [--syspath P] [--bytes N]]
                          [--without-fallback] [--stick-boot <XBOOTLDR device or image@@offset>] [--allow-build-change]
  gbos-update.py rollback <disk> [--rdev MAJ:MIN [--syspath P] [--bytes N]] [--stick-boot ...] [--allow-build-change]
  <source>: --image <release.img> (checked against <release.img>.sha256)
         or --pristine <dir> --super <device holding the release's super> (the installer stick's data)
--allow-build-change: rollback to another Google build; apply when the build of a damaged slot cannot be read.
<disk> may be a regular file (tests). On a block device every write goes through one O_EXCL descriptor checked
against --rdev (and, when given, the realpath of /sys/dev/block/MAJ:MIN and the size in bytes); every written range of
a partition is read back (page cache dropped) and compared by SHA-256, every FAT file is read back after mcopy.
Exit: 0 done, 1 failed after writing started (inspect before retrying), 2 refused (nothing written).
"""
import copy, errno, fnmatch, hashlib, json, os, re, selectors, shlex, shutil, stat, struct, subprocess, sys, tempfile, time, uuid, zlib

SECTOR = 512
MIB = 1 << 20
SLOT_PHYS = ("boot", "init_boot", "vendor_boot", "vbmeta", "pvmfw", "recovery", "ota_recovery")
NEVER = ("userdata", "metadata", "misc", "frp_persist", "desktop_security_persist", "desktop_security_storage")
ESP = "EFI-SYSTEM"
ENTRIES = ("lapis-quiet.conf", "lapis-debug.conf", "lapis.conf")    # every entry name a release may have
REQUIRED_ENTRIES = ("lapis-quiet.conf", "lapis-debug.conf")           # lapis.conf (plain) was dropped in v0.2
PREV = "prev-"
PREV_TITLE = " (previous version)"
OUR_ENTRIES = {*ENTRIES, *(PREV + n for n in ENTRIES)}                # every other entry was made by somebody else and stays
SLOT_FILES = ("initrd.img", "kernel.efi", "release.txt")              # what a release or an update puts into /gbos/a and /gbos/b
OUR_BOOT_FILE = re.compile(r"/(gbos/[ab]/)?(kernel\.efi|initrd\.img)")   # what an entry of ours starts
STICK_ENTRIES = {"gbos-nvme.conf", "gbos-nvme-prev.conf", "gbos-nvme-debug.conf"}       # the same for the internal disk's entries on
STICK_BOOT_FILE = re.compile(r"/gbos-nvme/([ab]/)?(kernel\.efi|initrd\.img)")           # the installer stick, and for what they start
LOADER_CONF = "/loader/loader.conf"
OUR_LOADERS = ("default lapis-quiet.conf\ntimeout 5\neditor no\nauto-firmware no\n",)     # as the releases so far wrote it: a new text is added here
STATE = "/gbos/update-state.txt"
STATE_NEW = "/gbos/update-state.new"   # the next one, while the old one is replaced
UPDATER = "gbos-upd.conf"   # with more than 13 letters it takes one more place in the menu's folder. Reserved entry name: starts an updater on this disk, not a slot. Nothing makes one yet
LIFT = "initcall_blacklist=nvme_init,mei_me_driver_init"
LZ4_LEGACY = b"\x02\x21\x4c\x18"
BCMAGIC = b"#BOOTCONFIG\n"
FAIL_AT = os.environ.get("GBOS_UPDATE_TEST_FAIL_AT", "")   # test hook: stop after the named step (exit 1)
WRITING = []                                                # set at the first change to the disk
WINDOW = []                                                 # set while the disk's own menu cannot start any version
STICK = []                                                  # set when the installer stick's menu is part of the change
OLDER = []                                                  # what older() says of the disk that is being updated
ANY_BUILD = []                                              # --allow-build-change
HOLD = []                                                   # descriptors held O_EXCL until the end
FAT_LIMIT = 300                                             # seconds for one call of mtools; nothing else has a limit


class Refuse(Exception):
    """Nothing was written."""


class Failed(Exception):
    """Writing had started."""


def say(*a):
    print(*a, flush=True)


def run(cmd, data=None, text=False, pass_fds=(), limit=None):
    try:
        r = subprocess.run(cmd, input=data, capture_output=True, text=text, pass_fds=pass_fds, timeout=limit,
                           env=dict(os.environ, MTOOLS_SKIP_CHECK="1"))
    except subprocess.TimeoutExpired:
        raise RuntimeError(f"{cmd[0]} was not done with the boot partition after {limit} s")
    if r.returncode:
        err = r.stderr if text else r.stderr.decode(errors="replace")
        raise RuntimeError(f"{' '.join(map(str, cmd))} failed: {err.strip()[:300]}")
    return r.stdout


# ------------------------------------------------------------------ disks

class Disk:
    """A disk or disk image. write=True: block devices are opened O_EXCL and checked against rdev."""

    def __init__(self, path, write=False, rdev=None, syspath=None, nbytes=None):
        self.path = os.path.realpath(path)
        st = os.stat(self.path)
        self.blk = stat.S_ISBLK(st.st_mode)
        if not self.blk and not stat.S_ISREG(st.st_mode):
            raise Refuse(f"{path} is neither a block device nor a regular file")
        # Do not block opening a substituted FIFO before we can classify the fd.
        flags = (os.O_RDWR if write else os.O_RDONLY) | os.O_CLOEXEC | os.O_NOFOLLOW | os.O_NONBLOCK
        if write and self.blk:
            flags |= os.O_EXCL
        try:
            fd = os.open(self.path, flags)
        except OSError as e:
            raise Refuse(f"cannot open {self.path}{' exclusively' if write and self.blk else ''}: {e.strerror}")
        try:
            fst = os.fstat(fd)
            before = (stat.S_IFMT(st.st_mode), st.st_dev, st.st_ino, st.st_rdev)
            opened = (stat.S_IFMT(fst.st_mode), fst.st_dev, fst.st_ino, fst.st_rdev)
            if opened != before:
                raise Refuse(f"{self.path} changed while opening")
            self.blk = stat.S_ISBLK(fst.st_mode)
            os.set_blocking(fd, True)
            if self.blk and rdev is not None and f"{os.major(fst.st_rdev)}:{os.minor(fst.st_rdev)}" != rdev:
                raise Refuse(f"{self.path} is {os.major(fst.st_rdev)}:{os.minor(fst.st_rdev)}, not the confirmed {rdev}")
            if write and self.blk and rdev is None:
                raise Refuse("a block device is only written with --rdev (its confirmed major:minor)")
            if self.blk and syspath is not None:
                sp = os.path.realpath(f"/sys/dev/block/{os.major(fst.st_rdev)}:{os.minor(fst.st_rdev)}")
                if sp != syspath:
                    raise Refuse(f"{self.path} is {sp} in sysfs, not the confirmed {syspath}")
            self.size = os.lseek(fd, 0, os.SEEK_END)
            if nbytes is not None and self.size != int(nbytes):
                raise Refuse(f"{self.path} has {self.size} bytes, not the confirmed {nbytes}")
            self.write = write
            self.forbidden = []          # (start, end, why): byte ranges no update may write
            self.proved = {}             # slots that unproved() has checked, until something is written
        except BaseException:
            try:
                os.close(fd)
            except OSError:
                pass
            raise
        self.fd = fd

    def guard(self, ranges):
        self.forbidden = list(ranges)

    def pread(self, off, n):
        out = bytearray()
        while len(out) < n:
            b = os.pread(self.fd, min(n - len(out), 16 << 20), off + len(out))
            if not b:
                raise RuntimeError(f"{self.path}: short read at {off + len(out)}")
            out += b
        return bytes(out)

    def pwrite(self, off, data):
        assert self.write
        self.proved.clear()
        for a, b, why in self.forbidden:
            if off < b and off + len(data) > a:
                raise Failed(f"refusing to write {off}+{len(data)}: it overlaps {why}")
        mv = memoryview(data)
        while mv:
            n = os.pwrite(self.fd, mv, off)
            off += n
            mv = mv[n:]

    def sync_drop(self):
        os.fsync(self.fd)
        if self.blk:
            import fcntl
            fcntl.ioctl(self.fd, 0x1261)  # BLKFLSBUF: the next reads come from the disk
        if hasattr(os, "posix_fadvise"):
            os.posix_fadvise(self.fd, 0, 0, os.POSIX_FADV_DONTNEED)

    def sha(self, off, n):
        h = hashlib.sha256()
        left = n
        while left:
            b = self.pread(off + n - left, min(left, 16 << 20))
            h.update(b)
            left -= len(b)
        return h.hexdigest()

    def vol(self, off):
        """mtools image spec of a FAT file system at byte offset off."""
        return f"/proc/self/fd/{self.fd}@@{off}"


def gpt_read(disk):
    """Primary GPT of a Disk: {name: dict(n, start, len, type, guid, attrs)}; checks CRCs and names."""
    mbr, hd = disk.pread(0, 512), disk.pread(512, 512)
    if mbr[510:512] != b"\x55\xaa" or mbr[450] != 0xEE:
        raise Refuse(f"{disk.path}: no protective MBR")
    if hd[:8] != b"EFI PART":
        raise Refuse(f"{disk.path}: no GPT")
    hsize, hcrc = struct.unpack_from("<II", hd, 12)
    if not 92 <= hsize <= 512 or zlib.crc32(hd[:16] + bytes(4) + hd[20:hsize]) != hcrc:
        raise Refuse(f"{disk.path}: GPT header CRC is wrong")
    lba, n, esz, ecrc = struct.unpack_from("<QIII", hd, 72)
    if esz < 128 or n * esz > MIB:
        raise Refuse(f"{disk.path}: odd GPT entry table")
    t = disk.pread(lba * 512, n * esz)
    if zlib.crc32(t) != ecrc:
        raise Refuse(f"{disk.path}: GPT entries CRC is wrong")
    out = {}
    for i in range(n):
        e = t[i * esz:(i + 1) * esz]
        if e[:16] == bytes(16):
            continue
        first, last, attrs = struct.unpack_from("<QQQ", e, 32)
        name = e[56:128].decode("utf-16le").rstrip("\0")
        if not re.fullmatch(r"[A-Za-z0-9_.-]{1,36}", name) or name in out:
            raise Refuse(f"{disk.path}: partition {i + 1} has an odd or repeated name {name!r}")
        out[name] = dict(n=i + 1, start=first * 512, len=(last + 1 - first) * 512, type=str(uuid.UUID(bytes_le=e[:16])),
                         guid=str(uuid.UUID(bytes_le=e[16:32])), attrs=attrs)
    for need in ("super", ESP, "boot_a", "userdata") + tuple(f"{p}_{s}" for p in SLOT_PHYS for s in "ab"):
        if need not in out:
            raise Refuse(f"{disk.path}: no {need} partition (not a Googlebook disk of this layout)")
    return out


# ------------------------------------------------------------------ LP metadata (super)

GEO_MAGIC, HDR_MAGIC = 0x616C4467, 0x414C5030
RESERVED = 4096
GEO_SIZE = 4096


class LP:
    """LP metadata of one super: geometry, header template, groups and block-device tables kept as bytes,
    partitions as dicts with explicit extents (sector, count) relative to super."""

    @staticmethod
    def geometry(raw):
        magic, ssize = struct.unpack_from("<II", raw, 0)
        if magic != GEO_MAGIC or ssize < 52:
            raise Refuse("super: no LP geometry")
        g = bytearray(raw[:ssize]); csum = bytes(g[8:40]); g[8:40] = bytes(32)
        if hashlib.sha256(g).digest() != csum:
            raise Refuse("super: LP geometry checksum")
        mx, slots, lbs = struct.unpack_from("<III", raw, 40)
        return mx, slots, lbs

    @classmethod
    def read(cls, rd, size):
        """rd(off, n) reads super; size = super bytes. Reads metadata slot 0 (primary, else backup) and checks the
        other slots: a slot that differs means an interrupted write (reported, the newest valid one is not guessed)."""
        g1 = rd(RESERVED, GEO_SIZE)
        g2 = rd(RESERVED + GEO_SIZE, GEO_SIZE)
        mx, slots, lbs = cls.geometry(g1)
        if cls.geometry(g2) != (mx, slots, lbs):
            raise Refuse("super: the two LP geometry copies differ")
        copies = {}
        for s in range(slots):
            for kind, base in (("primary", RESERVED + 2 * GEO_SIZE), ("backup", RESERVED + 2 * GEO_SIZE + slots * mx)):
                raw = rd(base + s * mx, mx)
                try:
                    copies[(s, kind)] = cls.parse(raw)
                except Refuse as e:
                    copies[(s, kind)] = e
        good = [v for v in copies.values() if not isinstance(v, Refuse)]
        if not good:
            raise Refuse("super: no valid LP metadata copy")
        first = copies.get((0, "primary"))
        if isinstance(first, Refuse):
            first = copies.get((0, "backup"))
        if isinstance(first, Refuse):
            raise Refuse("super: slot 0 LP metadata is damaged in both copies")
        lp = first
        lp.mx, lp.slots, lp.lbs, lp.size = mx, slots, lbs, size
        lp.consistent = all(not isinstance(v, Refuse) and v.blob == first.blob for v in copies.values())
        lp.validate()
        return lp

    @classmethod
    def parse(cls, raw):
        magic, major, minor, hsz = struct.unpack_from("<IHHI", raw, 0)
        if magic != HDR_MAGIC or not 128 <= hsz <= 512:
            raise Refuse("super: no LP header")
        h = bytearray(raw[:hsz]); csum = bytes(h[12:44]); h[12:44] = bytes(32)
        if hashlib.sha256(h).digest() != csum:
            raise Refuse("super: LP header checksum")
        tsize = struct.unpack_from("<I", raw, 44)[0]
        t = raw[hsz:hsz + tsize]
        if len(t) != tsize or hashlib.sha256(t).digest() != raw[48:80]:
            raise Refuse("super: LP tables checksum")
        self = cls()
        self.header = bytes(raw[:hsz]); self.blob = bytes(raw[:hsz + tsize])
        d = lambda o: struct.unpack_from("<III", raw, o)
        pt, ex, gr, bd = d(80), d(92), d(104), d(116)
        if pt[2] != 52 or ex[2] != 24 or gr[2] != 48 or bd[2] != 64:
            raise Refuse("super: unknown LP table entry sizes")
        for off, num, esz in (pt, ex, gr, bd):
            if off + num * esz > tsize:
                raise Refuse("super: LP table outside the tables")
        self.groups_raw = t[gr[0]:gr[0] + gr[1] * 48]
        self.bdevs_raw = t[bd[0]:bd[0] + bd[1] * 64]
        self.groups = [t[gr[0] + i * 48:gr[0] + i * 48 + 36].split(b"\0")[0].decode() for i in range(gr[1])]
        self.group_max = [struct.unpack_from("<Q", t, gr[0] + i * 48 + 40)[0] for i in range(gr[1])]
        exts = [struct.unpack_from("<QIQI", t, ex[0] + i * 24) for i in range(ex[1])]
        self.parts = []
        for i in range(pt[1]):
            o = pt[0] + i * 52
            name = t[o:o + 36].split(b"\0")[0].decode()
            attrs, fe, ne, gi = struct.unpack_from("<IIII", t, o + 36)
            if fe + ne > len(exts) or gi >= len(self.groups):
                raise Refuse(f"super: LP partition {name} points outside the tables")
            el = []
            for j in range(fe, fe + ne):
                nsec, ttype, data, src = exts[j]
                if ttype != 0 or src != 0:
                    raise Refuse(f"super: LP partition {name} has a non-linear extent")
                el.append((data, nsec))
            self.parts.append(dict(name=name, attrs=attrs, group=gi, extents=el))
        if bd[1] != 1:
            raise Refuse("super: expected one LP block device")
        first, align, aoff, bsize = struct.unpack_from("<QIIQ", self.bdevs_raw, 0)
        self.first, self.align, self.bsize = first, align, bsize
        return self

    def validate(self):
        if self.align % SECTOR or self.first * SECTOR < RESERVED + 2 * GEO_SIZE + 2 * self.slots * self.mx or \
                self.bsize != self.size:
            raise Refuse("super: LP block device does not match the super partition")
        spans = sorted((a, a + n, p["name"]) for p in self.parts for a, n in p["extents"])
        for a, b, name in spans:
            if a < self.first or b * SECTOR > self.size:
                raise Refuse(f"super: extent of {name} outside the data area")
        # extents of the two slots may not overlap; within one LP table, overlapping extents mean damage
        for (a1, b1, n1), (a2, b2, n2) in zip(spans, spans[1:]):
            if a2 < b1:
                raise Refuse(f"super: extents of {n1} and {n2} overlap")

    def part(self, name):
        return next((p for p in self.parts if p["name"] == name), None)

    def size_of(self, name):
        p = self.part(name)
        return sum(n for _, n in p["extents"]) * SECTOR if p else 0

    def serialize(self):
        names = [p["name"] for p in self.parts]
        if len(set(names)) != len(names):
            raise RuntimeError("LP: repeated partition name")
        ptab, etab = bytearray(), bytearray()
        for p in self.parts:
            nm = p["name"].encode()
            if len(nm) > 35:
                raise RuntimeError(f"LP: partition name too long: {p['name']}")
            ptab += nm.ljust(36, b"\0") + struct.pack("<IIII", p["attrs"], len(etab) // 24, len(p["extents"]), p["group"])
            for a, n in p["extents"]:
                etab += struct.pack("<QIQI", n, 0, a, 0)
        tables = bytes(ptab) + bytes(etab) + self.groups_raw + self.bdevs_raw
        h = bytearray(self.header)
        struct.pack_into("<I", h, 44, len(tables))
        h[48:80] = hashlib.sha256(tables).digest()
        o = 0
        for at, num, esz in ((80, len(self.parts), 52), (92, len(etab) // 24, 24), (104, len(self.groups), 48),
                             (116, len(self.bdevs_raw) // 64, 64)):
            struct.pack_into("<III", h, at, o, num, esz)
            o += num * esz
        h[12:44] = bytes(32)
        h[12:44] = hashlib.sha256(h).digest()
        blob = bytes(h) + tables
        if len(blob) > self.mx:
            raise RuntimeError("LP: metadata larger than a metadata slot")
        return blob

    def slot_offsets(self):
        """(super-relative byte offset) of every metadata copy, in the order they are rewritten: the other slots'
        backup then primary, slot 0 (the one the running slot a may read) last."""
        p0 = RESERVED + 2 * GEO_SIZE
        b0 = p0 + self.slots * self.mx
        order = list(range(1, self.slots)) + [0]
        return [off for s in order for off in (b0 + s * self.mx, p0 + s * self.mx)]


def allocate(lp, sizes, keep):
    """Linear extents for sizes {name: bytes} in super, avoiding every extent of the partitions in keep and the
    metadata area; 1 MiB aligned, largest first, one extent when a gap is big enough."""
    al = max(lp.align // SECTOR, 1)
    used = sorted((a, a + n) for p in lp.parts if p["name"] in keep for a, n in p["extents"])
    free, pos = [], lp.first
    for a, b in used + [(lp.size // SECTOR, lp.size // SECTOR)]:
        start = -(-pos // al) * al
        if a > start:
            free.append([start, a])
        pos = max(pos, b)
    out = {}
    for name, nbytes in sorted(sizes.items(), key=lambda kv: -kv[1]):
        need = -(-nbytes // SECTOR)      # an extent only has to START aligned; its length need not be a multiple
        gap = next((g for g in free if g[1] - g[0] >= need), None)
        ext = []
        if gap:
            ext.append((gap[0], need))
            gap[0] = -(-(gap[0] + need) // al) * al
        else:
            left = need
            for g in free:
                if left == 0:
                    break
                take = min(left, g[1] - g[0])
                if take <= 0:
                    continue
                ext.append((g[0], take))
                left -= take
                g[0] = -(-(g[0] + take) // al) * al
            if left:
                raise Refuse(f"super has no room for {name} ({nbytes // MIB} MiB) next to the running slot")
        free = [g for g in free if g[1] > g[0]]
        out[name] = ext
    return out


# ------------------------------------------------------------------ AVB, bootconfig, ramdisk, entries

def vbmeta_key(raw):
    if raw[:4] != b"AVB0":
        raise Refuse("vbmeta: no AVB header")
    auth, aux = struct.unpack_from(">QQ", raw, 12)
    po, ps = struct.unpack_from(">QQ", raw, 64)
    a = 256 + auth + po
    if ps == 0 or a + ps > len(raw):
        raise Refuse("vbmeta: no public key")
    return hashlib.sha256(raw[a:a + ps]).hexdigest()


def extent_reader(read, extents):
    """reader(offset, length) of the data that lies in [(start, length)] of read, in that order."""
    def get(off, n):
        parts = []
        for start, length in extents:
            if n and off < length:
                take = min(n, length - off)
                parts.append(read(start + off, take))
                off, n = 0, n - take
            elif n:
                off -= length
        return b"".join(parts)
    return get


def avb_records(raw):
    """(kind, content) of everything that vbmeta says"""
    auth, aux = struct.unpack_from(">QQ", raw, 12)
    at, size = struct.unpack_from(">QQ", raw, 96)
    if raw[:4] != b"AVB0" or at + size > aux or 256 + auth + aux > len(raw):
        raise Refuse("vbmeta is damaged")
    at += 256 + auth
    end = at + size
    while at < end:
        tag, n = struct.unpack_from(">QQ", raw, at)
        yield tag, raw[at + 16:at + 16 + n]
        at += 16 + n


def avb_build(raw):
    """The Google build of the system that vbmeta is for"""
    for tag, b in avb_records(raw):
        if tag == 0:                                 # a property
            key, value = struct.unpack_from(">QQ", b)
            if b[16:16 + key] == b"com.android.build.system.fingerprint":
                return build_id(b[17 + key:17 + key + value].decode())
    raise Refuse("vbmeta does not name a Google build")


def avb_unused(raw):
    """Whether this is the vbmeta of a slot that was never installed, as in Google's image: whole, and for the boot images
    only. Every update writes one that names a system."""
    auth, aux = struct.unpack_from(">QQ", raw, 12)
    at, size = struct.unpack_from(">QQ", raw, 32)
    if raw[:4] != b"AVB0" or size not in (32, 64) or at + size > auth or 256 + auth + aux > len(raw):
        return False
    own = hashlib.new("sha256" if size == 32 else "sha512", raw[:256] + raw[256 + auth:256 + auth + aux]).digest()
    return own == raw[256 + at:256 + at + size] and "system" not in avb_hashes(raw)


def avb_hashes(raw):
    """{partition: what vbmeta says its content is}: size, salt and digest; for a hash tree also its place (tree)"""
    out = {}
    for tag, b in avb_records(raw):
        if tag not in (1, 2):                        # a hash tree, a hash; the others do not describe a content
            continue
        if tag == 1:
            _, size, *tree, block, hblock, _, _, _ = struct.unpack_from(">IQQQIIIQQ", b)
            more, b = dict(tree=tuple(tree)), b[56:]
        else:
            size, more, b, block, hblock = struct.unpack_from(">Q", b)[0], {}, b[8:], 4096, 4096
        algorithm, name, salt, digest = b[:32].rstrip(b"\0"), *struct.unpack_from(">III", b, 32)
        b = b[108:]
        name, salt, digest = b[:name].decode(), b[name:name + salt], b[name + salt:name + salt + digest]
        if algorithm != b"sha256" or (block, hblock) != (4096, 4096) or len(digest) != 32 or name in out:
            raise Refuse(f"vbmeta has an unknown record of {name!r}")
        out[name] = dict(size=size, salt=salt, digest=digest, **more)
    return out


def hash_of(read, size, h):
    for off in range(0, size, 16 * MIB):
        h.update(read(off, min(16 * MIB, size - off)))
    return h.digest()


def hash_tree(read, h):
    """The root of the hash tree (dm-verity, as avbtool builds it) of a partition's data; None when the tree in the
    partition is another one, because Android checks what it reads against that"""
    seed, levels = hashlib.sha256(h["salt"]), []

    def level(pieces):
        out = bytearray()
        for b in pieces:
            for i in range(0, len(b), 4096):
                x = seed.copy()
                x.update(b[i:i + 4096])
                out += x.digest()
        return bytes(out) + bytes(-len(out) % 4096)
    top = level(read(o, min(16 * MIB, h["size"] - o)) for o in range(0, h["size"], 16 * MIB))
    levels = [top]
    while len(top) > 4096:
        top = level([top])
        levels.insert(0, top)
    at, size = h["tree"]
    return level([top])[:32] if read(at, size) == b"".join(levels) else None


def cpio_whole(b):
    """Whether a ramdisk can be read to its end: newc archives one after the other, zeros between them"""
    at, ended = 0, False
    while at < len(b):
        if ended:
            at = re.compile(rb"\0*").match(b, at).end()
            if at == len(b):
                break
        if b[at:at + 6] != b"070701" or not re.fullmatch(rb"[0-9A-Fa-f]{104}", b[at + 6:at + 110]):
            return False
        size, name = int(b[at + 54:at + 62], 16), int(b[at + 94:at + 102], 16)
        ended = b[at + 110:at + 110 + name] == b"TRAILER!!!\0"
        at = (at + 110 + name + 3 & ~3) + size + 3 & ~3
    return ended and at <= len(b) + 3


def split_initrd(d):
    """(ramdisk bytes, bootconfig lines) of an initrd that ends in a bootconfig."""
    if not d.endswith(BCMAGIC):
        raise Refuse("initrd has no bootconfig")
    end = len(d) - len(BCMAGIC)
    size, csum = struct.unpack_from("<II", d, end - 8)
    start = end - 8 - size
    bc = d[start:start + size]
    if start < 0 or (sum(bc) & 0xFFFFFFFF) != csum:
        raise Refuse("initrd bootconfig checksum")
    return d[:start], bc


def bc_get(bc, key):
    hits = [l for l in bc.split(b"\n") if l.startswith(key.encode() + b"=")]
    if len(hits) != 1:
        raise Refuse(f"bootconfig: {len(hits)} lines of {key}")
    return hits[0].split(b"=", 1)[1].decode()


def bc_set(bc, key, value):
    lines = bc.split(b"\n")
    hits = [i for i, l in enumerate(lines) if l.startswith(key.encode() + b"=")]
    if len(hits) != 1:
        raise Refuse(f"bootconfig: {len(hits)} lines of {key}")
    lines[hits[0]] = key.encode() + b"=" + value.encode()
    return b"\n".join(lines)


def bc_blob(bc):
    return bc + struct.pack("<II", len(bc), sum(bc) & 0xFFFFFFFF) + BCMAGIC


def ramdisk_plain(rd):
    if rd[:4] == LZ4_LEGACY:
        return run(["lz4", "-d", "-c"], rd)
    return rd


PREVIEW_RAMDISK_MAX = 256 * 1024 * 1024
PREVIEW_LZ4_TIMEOUT = 60


def preview_lz4(data, args, limit, action, tmp=None):
    """Run an LZ4 operation with output and wall-clock bounds, reaping our child."""
    with tempfile.TemporaryFile(dir=tmp) as source:
        source.write(data)
        source.seek(0)
        proc = subprocess.Popen(["lz4", *args], stdin=source, stdout=subprocess.PIPE,
                                stderr=subprocess.DEVNULL)
        try:
            out = bytearray()
            deadline = time.monotonic() + PREVIEW_LZ4_TIMEOUT
            with selectors.DefaultSelector() as selector:
                selector.register(proc.stdout, selectors.EVENT_READ)
                while True:
                    remaining = deadline - time.monotonic()
                    if remaining <= 0 or not selector.select(remaining):
                        raise Refuse(f"preview: ramdisk {action} timed out")
                    part = os.read(proc.stdout.fileno(), min(1024 * 1024, limit + 1 - len(out)))
                    if not part:
                        break
                    out.extend(part)
                    if len(out) > limit:
                        raise Refuse("preview: ramdisk exceeds output limit")
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise Refuse(f"preview: ramdisk {action} timed out")
            try:
                status = proc.wait(timeout=remaining)
            except subprocess.TimeoutExpired:
                raise Refuse(f"preview: ramdisk {action} timed out")
            if status:
                raise Refuse(f"preview: ramdisk {action} failed")
            return bytes(out)
        finally:
            proc.stdout.close()
            if proc.poll() is None:
                try:
                    proc.kill()
                except ProcessLookupError:
                    pass
            proc.wait()


def preview_ramdisk_plain(rd, tmp=None):
    """Decode with an output and wall-clock bound; reap only our own child."""
    if rd[:4] != LZ4_LEGACY:
        if len(rd) > PREVIEW_RAMDISK_MAX:
            raise Refuse("preview: ramdisk exceeds output limit")
        return rd
    return preview_lz4(rd, ["-d", "-c"], PREVIEW_RAMDISK_MAX, "decoder", tmp)


def preview_ramdisk_compress(rd, tmp=None):
    if len(rd) > PREVIEW_RAMDISK_MAX:
        raise Refuse("preview: ramdisk exceeds input limit")
    # LZ4 framing can make output slightly larger than the input.
    return preview_lz4(rd, ["-l", "-12", "--favor-decSpeed", "-c"],
                       PREVIEW_RAMDISK_MAX + (PREVIEW_RAMDISK_MAX // 255) + (1 << 20), "encoder", tmp)


def ramdisk_prop(rd, key, preview=False, preview_tmp=None):
    """A property from system/etc/ramdisk/build.prop inside an (lz4 or plain) newc ramdisk."""
    body = preview_ramdisk_plain(rd, preview_tmp) if preview else ramdisk_plain(rd)
    off = 0
    while True:
        off = body.find(b"070701", off)
        if off < 0:
            break
        h = body[off:off + 110]
        try:
            ns, fs = int(h[94:102], 16), int(h[54:62], 16)
        except ValueError:
            off += 6
            continue
        nend = (off + 110 + ns + 3) & ~3
        name = body[off + 110:off + 110 + ns - 1]
        if name == b"system/etc/ramdisk/build.prop":
            for line in body[nend:nend + fs].decode(errors="replace").splitlines():
                if line.startswith(key + "="):
                    return line.split("=", 1)[1]
            break
        off = (nend + fs + 3) & ~3
    raise Refuse(f"ramdisk has no {key}")


def build_id(fp):
    m = re.fullmatch(r"[^/]+/[^/]+/[^:]+:[^/]+/[^/]+/(\d+):\w+/[\w-]+", fp)
    if not m:
        raise Refuse(f"odd build fingerprint {fp!r}")
    return int(m.group(1))


def entry_parse(text):
    text, e = text.replace("\r\n", "\n"), {"initrd": []}       # as systemd-boot reads it: edited on Windows it still starts
    for line in text.splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        k, _, v = line.partition(" ")
        if k == "initrd":
            e["initrd"].append(v.strip())
        else:
            e[k] = v.strip()
    if not e.get("title") or not e.get("linux") or not e["initrd"] or "options" not in e:
        raise Refuse("boot entry without title, linux, initrd or options")
    if re.search(r"[\0-\x08\x0b-\x1f\x7f]", text) or \
            not all(re.fullmatch(r"(/[A-Za-z0-9_+~.-]+)+", x) for x in [e["linux"], *e["initrd"]]):
        raise Refuse("boot entry with odd characters")
    return e


def loader_lines(text):
    """[(line with its end, key, value)] of loader.conf, key and value "" where there is none; as systemd-boot reads it (261,
    line_get_key_value): blanks around, "#" at the start, one pair of quotes; and it ignores an "@" name that it does not know"""
    out = []
    for line in re.findall(r"[^\r\n]*(?:\r\n|\r|\n)|[^\r\n]+", text):
        m = re.fullmatch(r"([^ \t#][^ \t]*)[ \t]+(.+)", line.strip("\r\n").strip(" \t"))
        key, value = m.groups() if m else ("", "")
        if value[:1] in ("'", '"') and value[-1:] == value[:1]:
            value = value[1:-1]
        out.append((line, key, "" if value[:1] == "@" and value.lower() != "@saved" else value))
    return out


def without_counter(name):
    """The name that systemd-boot compares, in small letters: arch+3-1.conf is arch.conf (261, boot_entry_parse_tries)"""
    return re.sub(r"\+[0-9]+(-[0-9]+)?(?=\.conf$)", "", name.lower())


def loader_default(text):
    """[(number of the line, name or pattern)] of the entry that starts by default: the last "preferred" goes before the last "default\""""
    last = {key: (i, value) for i, (_, key, value) in enumerate(loader_lines(text)) if key in ("preferred", "default") and value}
    return [last[k] for k in ("preferred", "default") if k in last]


def loader_with(text, entry):
    """loader.conf with entry as the default: one "default" line, no "preferred" line that names something else, and every other
    line as it is. All of those lines go, not only the last one of each, which counts now: the one before it would count then"""
    rows = loader_lines(text)
    last = max((i for i, (_, key, _) in enumerate(rows) if key == "default"), default=None)
    out = []
    for i, (line, key, value) in enumerate(rows):
        if key == "default" and i != last or key == "preferred" and value.lower() not in ("", entry):
            continue
        out.append(f"default {entry}" + re.search(r"[\r\n]*$", line)[0] if i == last and value.lower() != entry else line)
    if last is None:
        out += ["\n"] * bool(out and out[-1][-1] not in "\r\n") + [f"default {entry}\n"]
    return "".join(out)


# ---------------------------------------------------------------- what somebody else put on the boot partition

def named_files(text, there, ours):
    """The files that an entry can start: of all its words, taken as paths, those that are in there, and those that are a boot
    file of ours whether it is there or not. More generous than any boot loader: "linux", "efi", "initrd=" in the options,
    either slash, any case, a name with spaces. Not comments, titles and the menu's own files. In small letters, as there is."""
    out = set()
    for line in text.splitlines():
        if re.match(r"\s*(#|title\s)", line):
            continue
        for word in (*line.split(None, 1)[1:], *re.split(r"[\s=,]+", line)):
            path = []
            for part in re.split(r"[\\/]+", word.strip().strip("\"'").lower()):
                path = path[:-1] if part == ".." else path + [part] * (part not in ("", "."))
            out.add("/" + "/".join(path))
    return {x for x in out if ours.fullmatch(x) or x in there and not x.startswith(("/loader/", STATE[:-3]))}


def not_ours(check, names=OUR_ENTRIES, ours=OUR_BOOT_FILE):
    """({name: the files that it names}, {name: the slots that those start}) of the entries of the boot menu that somebody else
    made: for another system, or a changed copy of one of ours. Ours has one of our names, and starts files of ours or cannot
    be read any more. Read with our own reader, because mtools does not find every name."""
    there, others, slots = {p.lower(): p for p in check.files}, {}, {}
    content = lambda path: check.bytes_of(check.files[path])[:check.sizes[path]]
    tail = lambda path, x: check.bytes_of(x[-2:])[:check.sizes[path] - len(x[:-2]) * check.cs]
    for path in check.files:
        folder, _, name = path.rpartition("/")
        if folder.lower() != "/loader/entries" or not name.lower().endswith(".conf") or name == UPDATER:
            continue
        named = named_files(content(path).decode("utf-8", "replace"), there, ours)
        if name in names and all(map(ours.fullmatch, named)):
            continue
        others[name], slots[name] = named, set()
        for x in named & there.keys():
            if tail(there[x], check.files[there[x]]).endswith(BCMAGIC):     # an initrd of ours, wherever somebody put it
                try:
                    slots[name].add(bc_get(split_initrd(content(there[x]))[1], "androidboot.slot_suffix").lstrip("_"))
                except Refuse:
                    pass
    return others, slots


def entry_text(title, linux, initrd, options):
    return f"title {title}\nlinux {linux}\n" + "".join(f"initrd {i}\n" for i in initrd) + f"options {options}\n"


def lift(options):
    """NVMe entries: only the NVMe initcall block lifted; module_blacklist and efi=noruntime must stay."""
    toks = options.split()
    bl = [x for x in toks if x.startswith("module_blacklist=")]
    if toks.count(LIFT) != 1 or "efi=noruntime" not in toks or len(bl) != 1 or \
            {"nvme", "nvme_core"} & set(bl[0][17:].split(",")):
        raise Refuse("a release entry cannot be changed for the internal disk safely")
    return " ".join("initcall_blacklist=mei_me_driver_init" if t == LIFT else t for t in toks)


def model_of(title):
    m = re.match(r"Googlebook (\S+) ", title)
    if not m:
        raise Refuse(f"boot entry title {title!r} does not name a model")
    return m.group(1)


# ------------------------------------------------------------------ FAT volumes (mtools)

def fat_fits(boot_sector, length, what):
    """Refuse a FAT whose BPB says it is larger than its partition: mtools would write past the partition's end."""
    bps = struct.unpack_from("<H", boot_sector, 11)[0]
    total = struct.unpack_from("<H", boot_sector, 19)[0] or struct.unpack_from("<I", boot_sector, 32)[0]
    if boot_sector[510:512] != b"\x55\xaa" or bps not in (512, 1024, 2048, 4096) or not total:
        raise Refuse(f"{what}: not a FAT file system")
    if total * bps > length:
        raise Refuse(f"{what}: its FAT says {total * bps} bytes, but the partition has {length}")


FAT_MASK, FAT_BAD, FAT_END, FAT_LAST = 0x0FFFFFFF, 0x0FFFFFF7, 0x0FFFFFF8, 0x0FFFFFFF
FAT_CLEAN = 0x0C000000               # in FAT[1]: the volume was left clean, no errors
OURS = re.compile(r"/gbos(/.*)?|/loader/entries/.+|/loader/loader\.conf|/kernel\.efi|/initrd\.img", re.I)
OUR_FOLDERS = re.compile(r"/gbos(/.*)?|/loader/entries", re.I)
KNOWN = re.compile(r"(?!/gbos/).*|/gbos/(update(/.*)?|update-state\.(txt|new)|[ab](/(kernel\.efi|initrd\.img|release\.txt))?)", re.I)   # else a name went wrong
# on the installer stick only its internal-disk entries and their files; its own entries lie in the same folder and are never
# written here. GBOS-N~1.CON: the short name of one of ours whose long name is not whole
STICK_OURS = re.compile(r"/gbos-nvme(/.*)?|/gbos-n[^/]*~[0-9]+|/loader/entries/gbos-n(vme[^/]*\.conf|[^/]*~[0-9]+\.con)", re.I)
STICK_OWN = ("/vmlinuz-linux", "/initramfs-linux.img", "/loader/entries/gbos-install.conf", "/loader/entries/gbos-update.conf")
STICK_ENTRIES = ("gbos-nvme.conf", "gbos-nvme-prev.conf", "gbos-nvme-debug.conf")
STICK_FOLDERS = re.compile(r"/gbos-nvme(/.*)?|/loader/entries", re.I)
SHORT = re.compile(rb"[A-Z0-9!#$%&'()@^_`{}~\x80-\xff-]+")


class FatCheck:
    """What is wrong with a FAT32 boot partition, for example after a power cut, and what would be left after a repair.
    Reads the two file tables (FAT 1 and FAT 2) and the folders, never a file's content but where the two tables name
    different places for it. Own code: mtools follows a broken chain wherever it leads, sometimes for ever.

    A file's chain is whole when it starts where the folder says, stays inside the partition, does not come back to itself
    and ends after as many clusters as the size needs. Which table counts is decided for each file and folder alone:
      whole in one table only: that one. Whole in both and equal: nothing to decide. Whole in both and different: the way
      that no other file claims; else FAT 1 if both give the same bytes; else broken. Whole in neither: broken.
      A folder may have been growing: where the tables part, the way that leads to folder entries counts; if none does,
      the folder ends there. One of our folders that is broken is cut back to its good start.
      Two that claim the same cluster: the one that both tables agree on stays, the other is broken; else both are.
    Broken things are dropped where only the updater writes (OURS). Anything else that is broken is refused.

    problems: one line each, for a person. dropped: {path: why}. files, folders: {path: clusters} of what stays, sizes.
    notes: what is odd but nobody's trouble. want: the table as it has to be. marked: an earlier repair was not followed by an update yet."""

    def __init__(self, read, length, what, need=(), stick=False):
        """need: without these files it is refused, whatever else is there. stick: the installer stick's, not a disk's"""
        self.read, self.what, self.stick = read, what, stick
        self.ours, self.our_folders = (STICK_OURS, STICK_FOLDERS) if stick else (OURS, OUR_FOLDERS)
        self.help = "Check the partition with fsck.fat from another Linux system" + (", or write the stick again" if stick else "") + ", then run the update again"
        self.length, b = length, read(0, SECTOR)
        fat_fits(b, length, what)
        bps, self.spc, self.rsv, fats, roots, sectors, self.media, short = struct.unpack_from("<HBHBHHBH", b, 11)
        total, self.fsz, flags, version, self.root, self.info = struct.unpack_from("<IIHHIH", b, 32)
        self.cs, self.data = self.spc * SECTOR, self.rsv + 2 * self.fsz
        self.n = ((sectors or total) - self.data) // self.spc if self.spc else 0
        if bps != SECTOR or self.spc not in (1, 2, 4, 8, 16, 32, 64, 128) or fats != 2 or roots or short or flags or version \
                or not 1 <= self.info < self.rsv or self.n < 1 or (self.n + 2) * 4 > self.fsz * SECTOR or not 2 <= self.root < self.n + 2:
            raise Refuse(f"{what}: its boot sector is damaged, or it is not laid out as on a Googlebook")
        # the spare copy has to say the same about the layout when anything is wrong: with a wrong size good files look damaged
        spare = struct.unpack_from("<H", b, 50)[0]
        copy = read(spare * SECTOR, SECTOR) if 0 < spare < self.rsv else b if not spare else b""
        self.notes, layout = [], copy[11:64] == b[11:64]
        if b[65] & 1:                                # Linux sets it while the partition is mounted
            self.notes.append("it was not unmounted cleanly some time; an update leaves this mark alone")
        if copy != b:
            self.notes.append("the boot sector and its spare copy differ where no one reads them; an update leaves both alone")
        self.raw = [struct.unpack(f"<{self.n + 2}I", read((self.rsv + i * self.fsz) * SECTOR, (self.n + 2) * 4)) for i in (0, 1)]
        self.fats = [[x & FAT_MASK for x in t] for t in self.raw]
        self.problems, self.dropped, self.items, self.erase, self.tails, self.either = [], {}, [], [], [], {}
        self.holes = set()                           # folders that may have lost an entry whose name cannot be read
        self.trifles, self.longer = [], set()        # problems that lose nothing; clusters where a folder was just growing
        try:
            self._read(b, need)
        except Refuse:
            if layout:
                raise
        else:
            if layout or not self.problems:
                return
        raise Refuse(f"{what}: it is damaged, and its boot sector and the spare copy of it do not say the same about its layout")

    def _read(self, b, need):
        """b: the boot sector"""
        what = self.what
        chain, whole, _ = self._pick(self.root, None)
        if not whole:
            raise Refuse(f"{what}: its main folder is damaged. {self.help}")
        self.label = b"NO NAME    "
        self._walk("", chain, ())
        if self.label != (b[71:82] if b[66] == 0x29 else b"NO NAME    "):
            self.notes.append("the partition's name differs between its main folder and the boot sector; an update leaves both alone")
        self._claims(chain)
        there = {x.lower() for x in self.files}      # as the firmware looks for them
        for path in need:
            if path.lower() not in there:
                raise Refuse(f"{what}: {path} is not there")
        self._table(chain)
        self._count()

    # ---- places and chains

    def _at(self, cluster):
        return (self.data + (cluster - 2) * self.spc) * SECTOR

    def bytes_of(self, chain):
        """The clusters' bytes; neighbours are read together."""
        out, i = [], 0
        while i < len(chain):
            j = i + 1
            while j < len(chain) and chain[j] == chain[j - 1] + 1:
                j += 1
            out.append(self.read(self._at(chain[i]), (j - i) * self.cs))
            i = j
        return b"".join(out)

    def _chain(self, fat, first, want):
        """(clusters, whole) from first on in one table; want: how many there have to be, None for a folder"""
        out, seen, c, limit = [], set(), first, 4096 if want is None else want
        while 2 <= c < self.n + 2 and c not in seen and len(out) < limit:
            out.append(c)
            seen.add(c)
            c = fat[c]
        return out, bool(out) and c >= FAT_END and want in (None, len(out))

    def _pick(self, first, want):
        """(clusters, whole, both tables agree) of a file or folder: the rules above"""
        (a, a_ok), (b, b_ok) = (self._chain(f, first, want) for f in self.fats)
        if a_ok != b_ok:
            return (a if a_ok else b), True, False
        if a_ok and a == b:
            return a, True, True
        if a_ok and want is not None:
            self.either[first] = a, b                # decided when every other file is known
            return a, True, False
        if want is not None or a == b:
            return max(a, b, key=len), False, a == b
        same = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
        more = max(a, b, key=len)[same:]
        if a_ok and b_ok and same == min(len(a), len(b)) and more and not any(self.bytes_of(more)):
            self.longer |= {a[same - 1], *more}      # an empty cluster at the end, which one table has already: see grow()
        for x, y, ok in ((a, b, a_ok), (b, a, b_ok)):
            here, there = (self._entries(z[same:])[0] if z[same:] else [] for z in (x, y))
            if here and all(e["sane"] and not e["dot"] for e in here) and not (there and all(e["sane"] and not e["dot"] for e in there)):
                return x, ok, False
        return a[:same], a_ok and same in (len(a), len(b)), False

    # ---- folders

    def _entry(self, d, at, parts):
        """One folder entry: d its 32 bytes at byte at, parts the [(place, bytes)] of the long name before it"""
        first, size = struct.unpack_from("<H", d, 26)[0] | struct.unpack_from("<H", d, 20)[0] << 16, struct.unpack_from("<I", d, 28)[0]
        raw = d[:8].rstrip(b" "), d[8:11].rstrip(b" ")
        folder, dot = bool(d[11] & 0x10), raw in ((b".", b""), (b"..", b""))
        sane = not d[11] & 0xC8 and (dot or bool(SHORT.fullmatch(raw[0][:1].replace(b"\5", b"\xe5") + raw[0][1:] + raw[1])) and raw[0] != b""
                                     and sum(c > 0x7F for c in raw[0] + raw[1]) * 2 <= len(raw[0] + raw[1])) \
            and (first == 0 or 2 <= first < self.n + 2) and not (folder and size)
        # as mtools reads it, which gets these names from the engine: code page 850, and only A to Z have a small letter
        base, ext = ((b.lower() if d[12] & small else b).decode("cp850") for b, small in zip(raw, (8, 16)))
        name = base + ("." + ext if ext else "")
        good = not parts
        if parts:
            total, sums = 0, 0
            for x in d[:11]:
                sums = ((sums >> 1) + ((sums & 1) << 7) + x) & 0xFF
            text = b"".join(p[1:11] + p[14:26] + p[28:32] for _, p in reversed(parts)).decode("utf-16le", "replace")
            good = [p[0] for _, p in parts] == [len(parts) | 0x40, *range(len(parts) - 1, 0, -1)] and \
                all(p[11] == 0x0F and p[13] == sums and p[12] == 0 and p[26:28] == b"\0\0" for _, p in parts)
            text, _, rest = text.partition("\0")
            good = good and bool(text) and not rest.strip("\uffff") and not re.search(r'[\x00-\x1f"*/:<>?\\|]', text)
            name = text if good else name
        return dict(name=name, folder=folder, dot=dot, first=first, size=size, sane=sane, named=good,
                    places=([p for p, _ in parts] if good else []) + [at], loose=[] if good else [p for p, _ in parts])

    def _entries(self, chain):
        """(entries, places that need cleaning) of a folder: parts of a long name that belong to nothing, and what lies
        after the end mark although nothing should"""
        out, parts, loose, tail, ended, label = [], [], [], [], False, False
        raw = self.bytes_of(chain)
        for i in range(0, len(raw), 32):
            d, at = raw[i:i + 32], self._at(chain[i // self.cs]) + i % self.cs
            if ended or d[0] == 0:
                ended = True
                if any(d):
                    tail.append(at)
            elif d[0] != 0xE5 and d[11] & 0x3F == 0x0F:
                if parts and d[0] & 0x40:            # a new name begins: the one before belongs to nothing
                    loose, parts = loose + [p for p, _ in parts], []
                parts.append((at, d))
                continue
            elif d[0] != 0xE5 and (chain[0] != self.root or d[11] not in (0x08, 0x28) or label or any(d[20:22] + d[26:])):
                out.append(self._entry(d, at, parts))
                loose, parts = loose + out[-1]["loose"], []
            elif d[0] != 0xE5:
                label, self.label = True, d[:11]     # the partition's own name
            loose, parts = loose + [p for p, _ in parts], []
        return out, (loose + [p for p, _ in parts], tail)

    def layout(self):
        """For room() and rehearse(), as a repair leaves it. places: {folder: [who has each of its 32-byte places, None for a free
        one]}, long: {folder: how many clusters}, clusters: {file: how many}, all in small letters; free and size of the clusters"""
        who, gone, places = {at: e["path"].lower() for e in self.items for at in e["places"]}, {*self.erase, *self.tails}, {}
        for path, chain in {"": self._pick(self.root, None)[0], **self.folders}.items():
            raw, end, places[path.lower()] = self.bytes_of(chain), False, []
            for i in range(0, len(raw), 32):
                at, end = self._at(chain[i // self.cs]) + i % self.cs, end or raw[i] == 0
                places[path.lower()].append(None if end or raw[i] == 0xE5 or at in gone else who.get(at, "."))
        return dict(places=places, long={p: len(x) * 32 // self.cs for p, x in places.items()}, clusters={p.lower(): len(x) for p, x in self.files.items()},
                    free=self.free, size=self.cs)

    @staticmethod
    def shown(path):
        return path.encode("unicode_escape").decode()

    def _drop(self, item, why):
        path = item["path"]
        if not self.ours.fullmatch(path) and (item["named"] or self.stick or not OUR_FOLDERS.fullmatch(path.rpartition("/")[0] or "/")):
            raise Refuse(f"{self.what}: {self.shown(path)} is damaged ({why}). An update does not write it, so it cannot repair it. {self.help}")
        self.dropped[path] = why
        if not item["named"]:
            self.holes.add(path.rpartition("/")[0] or "/")
        self.erase += item["places"]

    def _may_be_ours(self, at):
        """Whether a folder record of the installer stick that belongs to no file, or lies after the folder's end, can be left of
        one of the updater's entries: a part of its long name, or its short one. The first byte may be 0, which ends a folder."""
        d = self.read(at, 32)
        if d[0] == 0xE5:                             # deleted some time
            return True
        if d[11] & 0x3F != 0x0F:
            return bool(re.fullmatch(rb"[G\0]BOS-N~[0-9]CON", d[:11]))
        names = [n.encode("utf-16le") + b"\0\0" + b"\xff" * 24 for n in STICK_ENTRIES]
        return any(d[0] in (0, k + 1, k + 1 | 0x40) and d[1:11] + d[14:26] + d[28:32] == n[26 * k:26 * k + 26] for n in names for k in (0, 1))

    def _walk(self, path, chain, parent, depth=0):
        entries, (loose, tail) = self._entries(chain)
        ours, names = bool(self.our_folders.fullmatch(path)), set()
        if depth > 8 or len(self.items) + len(entries) > 4096:
            raise Refuse(f"{self.what}: its folders are damaged. {self.help}")
        if self.stick and path.lower() == "/loader/entries" and not all(self._may_be_ours(at) for at in loose + tail):
            raise Refuse(f"{self.what}: a file in {path} that an update does not write is damaged, so it cannot repair it. {self.help}")
        if loose or tail:
            self.holes.add(path or "/")
        if loose:
            self.erase += loose
            self.problems.append(f"{path or '/'}: {len(loose)} parts of a long name belong to no file")
        if tail and not ours:
            raise Refuse(f"{self.what}: the folder {path or '/'} is damaged. An update does not write it, so it cannot repair it. {self.help}")
        if tail:
            self.tails += tail
            self.problems.append(f"{path}: old data after the end of the folder")
        for i, e in enumerate(entries):
            e["path"] = f"{path}/{e['name']}"
            if e["dot"]:
                if path and i < 2 and e["name"] == (".", "..")[i] and e["first"] in ((chain[0],), parent)[i]:
                    continue
                e["sane"] = False
            if not e["sane"] or ours and (not e["named"] or e["name"].isupper() and re.search(r"~\d", e["name"])):
                e["named"] = False
                self._drop(e, "its entry in the folder is damaged")
                continue
            if not e["named"]:
                if self.stick and self.ours.fullmatch(e["path"]):
                    self._drop(e, "its long name is damaged")
                    continue
                raise Refuse(f"{self.what}: the long name of {self.shown(e['path'])} is damaged. An update cannot repair it. {self.help}")
            if e["name"].lower() in names:
                self._drop(e, "the name is there twice")
                continue
            want = None if e["folder"] else -(-e["size"] // self.cs)
            if want == 0:
                e["chain"], whole, e["sure"] = [], e["first"] == 0, True
            else:
                e["chain"], whole, e["sure"] = self._pick(e["first"], want) if want is None or want <= self.n else ([], False, True)
            if e["folder"]:
                head = self._entries(e["chain"][:1])[0] if e["chain"] else []
                up = (chain[0],) if path else (0, self.root)     # a folder in the main one may name it either way
                if [x["name"] for x in head[:2] if x["folder"] and x["sane"]] != [".", ".."] or head[0]["first"] != e["first"] or head[1]["first"] not in up:
                    self._drop(e, "it is not a folder any more")
                    continue
                if not whole and self.our_folders.fullmatch(e["path"]):
                    self.problems.append(f"{e['path']}: the folder is cut back to its first {len(e['chain'])} clusters, the rest is lost")
                    self.holes.add(e["path"])
                    whole = True
            if not whole:
                self._drop(e, "it is a folder without an end" if e["folder"] else
                           f"{len(e['chain'])} of {want} clusters are there" if len(e["chain"]) < (want or 1) else "its clusters do not end where they should")
                continue
            names.add(e["name"].lower())
            self.items.append(e)
            if not KNOWN.fullmatch(e["path"]):
                self.holes.add(path)
            if e["folder"]:
                self._walk(e["path"], e["chain"], up, depth + 1)

    # ---- the whole partition

    def _claims(self, root):
        """Two that claim the same cluster"""
        taken = {c for e in self.items if e["first"] not in self.either for c in e["chain"]} | set(root)
        for e in [e for e in self.items if not e["folder"] and e["first"] in self.either]:
            ways = self.either[e["first"]]
            free = [x for x in ways if not taken & set(x)]
            if len(free) == 1:
                e["chain"] = free[0]
            elif self.bytes_of(ways[0]) != self.bytes_of(ways[1]):
                self.items.remove(e)
                self._drop(e, "the two copies of the file table lead to different data")
        owners = {c: [None] for c in root}
        for e in self.items:
            for c in e["chain"]:
                owners.setdefault(c, []).append(e)
        lost = {}
        for claim in owners.values():
            if len(claim) > 1:
                sure = [e for e in claim if e is None or e["sure"]]
                for e in claim:
                    if e is not None and sure != [e]:
                        lost[id(e)] = e
        for e in lost.values():
            self._drop(e, "another file claims the same place")
        gone = {e["path"] for e in lost.values()}
        self.items = [e for e in self.items if not any(e["path"] == g or e["path"].startswith(g + "/") for g in gone)]
        self.files = {e["path"]: e["chain"] for e in self.items if not e["folder"]}
        self.folders = {e["path"]: e["chain"] for e in self.items if e["folder"]}
        self.sizes = {e["path"]: e["size"] for e in self.items if not e["folder"]}

    def _table(self, root):
        self.want = [0] * (self.n + 2)
        self.want[0], self.want[1] = 0x0FFFFF00 | self.media, FAT_LAST
        for chain in [root, *self.files.values(), *self.folders.values()]:
            for a, b in zip(chain, chain[1:] + [FAT_LAST]):
                self.want[a] = b
                if b == FAT_LAST:                    # any end mark is as good as another
                    self.want[a] = next((f[a] for f in self.fats if f[a] >= FAT_END), b)
        for c in range(2, self.n + 2):
            if not self.want[c] and FAT_BAD in (self.fats[0][c], self.fats[1][c]):
                self.want[c] = FAT_BAD
        self.marked = any(f[1] & FAT_CLEAN != FAT_CLEAN for f in self.fats)
        have = [[f[0], f[1] | FAT_CLEAN, *f[2:]] for f in self.fats]
        if have[0] != have[1] or self.raw[0][2:] != self.raw[1][2:]:
            self.problems.append("the two copies of the file table differ")
            if all(not self.want[c] or c in self.longer for c in range(2, self.n + 2) if self.fats[0][c] != self.fats[1][c]) and have[0][:2] == have[1][:2]:
                self.trifles.append(self.problems[-1])
        nobody = sum(1 for c in range(2, self.n + 2) if not self.want[c] and (have[0][c] or have[1][c]))
        if nobody:
            self.problems.append(f"{-(-nobody * self.cs // 1024)} KiB belong to no file")
            self.trifles.append(self.problems[-1])
        self.problems += [f"{self.shown(p)}: {why}. It would be dropped" for p, why in self.dropped.items()]
        if not self.problems and have[0] != self.want:
            self.problems.append("the head of the file table is damaged")
            self.trifles.append(self.problems[-1])

    def _count(self):
        """The free space that the partition says it has: mtools believes it."""
        b = self.read(self.info * SECTOR, SECTOR)
        self.free = self.want[2:].count(0)
        said, _ = struct.unpack_from("<II", b, 488)
        if (b[:4], b[484:488], b[508:512]) != (b"RRaA", b"rrAa", b"\0\0\x55\xaa") or said not in (self.free, 0xFFFFFFFF):
            self.problems.append("the free space it says it has is wrong")
            self.trifles.append(self.problems[-1])
        self.lost = [x for x in self.problems if x not in self.trifles]

    # ---- the repair: only what to write, nothing is written here

    def table_sector(self, copy, k, want, clean):
        """Sector k of one table: the entries of want, their four unused bits as they are in FAT 1"""
        out = bytearray(self.read((self.rsv + copy * self.fsz + k) * SECTOR, SECTOR))
        for i, c in enumerate(range(k * 128, min((k + 1) * 128, self.n + 2))):
            value = want[c] if c != 1 else want[1] | FAT_CLEAN if clean else want[1] & ~FAT_CLEAN
            struct.pack_into("<I", out, i * 4, self.raw[0][c] & ~FAT_MASK | value)
        return (self.rsv + copy * self.fsz + k) * SECTOR, bytes(out)

    def used(self):
        """(place, length) of everything that counts: what lies before the first cluster, then every cluster that belongs to
        a file or folder, at most 1 MiB at once"""
        for at in range(0, self.data * SECTOR, MIB):
            yield at, min(MIB, self.data * SECTOR - at)
        most, c = max(1, MIB // self.cs), 2
        while c < self.n + 2:
            if not self.want[c] or self.want[c] == FAT_BAD:
                c += 1
                continue
            n = 1
            while n < most and c + n < self.n + 2 and self.want[c + n] and self.want[c + n] != FAT_BAD:
                n += 1
            yield self.data * SECTOR + (c - 2) * self.cs, n * self.cs
            c += n

    def left_clean(self):
        """The last step, when nothing has to remember that there was a repair"""
        return dict(self.table_sector(copy, 0, self.want, True) for copy in (0, 1))

    def _space(self, free):
        b = bytearray(self.read(self.info * SECTOR, SECTOR))
        b[:4], b[484:488], b[508:512] = b"RRaA", b"rrAa", b"\0\0\x55\xaa"
        struct.pack_into("<II", b, 488, free, 0xFFFFFFFF)
        return {self.info * SECTOR: bytes(b)}

    def repair(self):
        """[{place: new bytes of that sector}], to be written in this order with a flush after each:
        the mark ("not left clean" in both tables, the free space unknown), so that a stop on the way cannot hide that
        something was lost; the folders without what is dropped; FAT 2; FAT 1; the free space. Every file that stays is
        whole in at least one table at any moment, so a run after a cut keeps it too."""
        folders = {}
        for at, b in [(x, b"\xe5") for x in self.erase] + [(x, bytes(32)) for x in self.tails]:
            sector = at // SECTOR * SECTOR
            old = folders.setdefault(sector, bytearray(self.read(sector, SECTOR)))
            old[at - sector:at - sector + len(b)] = b
        mark = dict(self.table_sector(i, 0, self.fats[i], False) for i in (0, 1))
        tables = [dict(self.table_sector(i, k, self.want, False) for k in range(-(-(self.n + 2) // 128))) for i in (1, 0)]
        tables = [{at: b for at, b in t.items() if mark.get(at, None) != b and (at in mark or self.read(at, SECTOR) != b)} for t in tables]
        return [mark | self._space(0xFFFFFFFF), {at: bytes(b) for at, b in folders.items()}, *tables, self._space(self.free)]


class Repair:
    """The repair of one damaged boot partition, the disk's or the installer stick's. First on a copy, which everything is
    read from while the update can still be refused; begin() then writes it to the partition itself."""
    def __init__(self, check, steps, copy):
        self.check, self.steps, self.copy = check, steps, copy
        self.new = {at: b for step in steps for at, b in step.items()}
        with open(copy, "wb") as f:                  # what is free stays a hole: tmp may be in memory, and a stick's is large
            f.truncate(check.length)
            for at, data in self.pieces():
                f.seek(at)
                f.write(data)
        self.fat = Fat(copy, os.path.dirname(copy))
        with open(copy, "rb") as f:
            after = FatCheck(lambda o, n: (f.seek(o), f.read(n))[1], check.length, "the repaired boot partition", stick=check.stick)
        if after.problems or (after.files, after.sizes) != (check.files, check.sizes):
            raise Refuse(f"{check.what} is damaged in a way that the updater cannot repair")
        for path, chain in check.files.items():      # mtools has to read what our own reader found whole
            if self.fat.read(path) != check.bytes_of(chain)[:check.sizes[path]]:
                raise Refuse(f"{check.what} is damaged, and {path} would not be the same after a repair")

    def pieces(self):
        """(place, bytes) of all that counts, as the repair leaves it"""
        for at, n in self.check.used():
            data = bytearray(self.check.read(at, n))
            for x in range(at, at + n, SECTOR):
                if x in self.new:
                    data[x - at:x - at + SECTOR] = self.new[x]
            yield at, bytes(data)

    def begin(self, write, name):
        """write(step): {place: sector}, then a flush"""
        with open(self.copy, "rb") as f:
            for at, data in self.pieces():
                f.seek(at)
                if f.read(len(data)) != data:
                    raise Refuse(f"{self.check.what} changed while the update was prepared")
        WRITING.append(True)
        for step in self.steps:
            write(step)
        c = self.check
        now = FatCheck(c.read, c.length, c.what, stick=c.stick)
        if now.problems or now.files != c.files:
            raise Failed(f"{c.what} is not as it should be after the repair")
        say(f"ok   repaired: {name}")


def damage(check, name, then):
    """What is wrong with a boot partition and what a repair would do, in plain words"""
    notes = check.notes + (["it is marked as not left clean: something stopped while it was written or repaired"] if check.marked else [])
    return [f"{name}: " + ("damaged" if check.problems else "in order")] + [f"  {x}" for x in check.problems + notes] \
        + (["  " + then] if check.problems else [])


def free_run(row, name):
    """(where a new name goes in a folder: the first free places in a row that are enough, None without; how many it needs)"""
    need = 1 + -(-len(name.encode("utf-16le")) // 26)
    return next((i for i in range(len(row) - need + 1) if not any(row[i:i + need])), None), need


def rehearse(layout, steps):
    """What a boot partition goes through while an update writes and deletes names, on paper: ({folder: how many clusters it needs}
    for those that have to get longer, how many clusters are free at the worst moment). steps: [(path, its length, or None when it
    goes)]. Folders get longer before the first name goes (make_room), so that is when their clusters are needed."""
    def go(first):
        rows, size, free, wanted = {p: list(r) for p, r in layout["places"].items()}, dict(layout["clusters"]), layout["free"] - first, {}
        low, per = free, layout["size"] // 32

        def gone(path):
            folder = path.rpartition("/")[0]
            if folder in rows:
                rows[folder] = [None if x == path else x for x in rows[folder]]
            return size.pop(path, 0)

        def put(path, clusters):
            nonlocal free, low
            folder, _, name = path.rpartition("/")
            if folder not in rows:
                put(folder, 1)
                rows[folder] = [".", "."] + [None] * (per - 2)
            back = gone(path)
            at, need = free_run(rows[folder], name)
            while at is None:
                rows[folder] += [None] * per
                wanted[folder] = len(rows[folder]) // per
                at, need = free_run(rows[folder], name)
            rows[folder][at:at + need] = [path] * need
            size[path] = clusters
            low = min(low, free - clusters)          # as if the old one went only now
            free += back - clusters

        for path, length in steps:
            if length is None:
                free += gone(path.lower())
            else:
                put(path.lower(), -(-length // layout["size"]))
        return wanted, low
    wanted, _ = go(0)
    return wanted, go(sum(n - layout["long"].get(p, 1) for p, n in wanted.items()))[1]


def grow(fat, folder):
    """One more cluster for a folder, before mtools needs it: mtools makes a folder longer in one go, and a power cut in the middle
    of that can lose all of it, the boot menu for example. A flush ends each step, and there is one before the first: until then
    a cluster that mtools just gave free may still belong to a file on the disk. The new cluster is empty and has its end mark
    in both tables before anything leads to it, and FAT 1, which the firmware reads, is always the last to change. After a cut
    the folder ends where it did or behind the new cluster, and at most that cluster belongs to nothing. Nothing else changes
    in the tables, the mark for "left clean" neither. Fat and BoundedMutableFat both use this."""
    read, length, write = fat.part
    write({})
    c = FatCheck(read, length, "the boot partition", stick=isinstance(fat, Stick))
    if c.problems:
        raise Failed(f"the boot partition is not in order before the folder {folder or '/'} gets longer: " + "; ".join(c.problems))
    chain = next((x for p, x in c.folders.items() if p.lower() == folder.lower()), None) if folder else c._pick(c.root, None)[0]
    new = next((x for x in range(2, c.n + 2) if not (c.want[x] or c.fats[0][x] or c.fats[1][x])), None)
    if chain is None or new is None:
        raise Failed("the boot partition is full" if new is None else f"the folder {folder} is not there")

    def entry(table, cluster, value):
        at = (c.rsv + table * c.fsz) * SECTOR + cluster * 4
        b = bytearray(read(at // SECTOR * SECTOR, SECTOR))
        struct.pack_into("<I", b, at % SECTOR, struct.unpack_from("<I", b, at % SECTOR)[0] & ~FAT_MASK | value)
        return {at // SECTOR * SECTOR: bytes(b)}
    write({c._at(new) + i: bytes(SECTOR) for i in range(0, c.cs, SECTOR)} | entry(1, new, FAT_LAST))
    write(entry(0, new, FAT_LAST) | c._space(c.free - 1))
    write(entry(1, chain[-1], new))
    write(entry(0, chain[-1], new))
    now = FatCheck(read, length, "the boot partition", stick=isinstance(fat, Stick))
    if now.problems or now.files != c.files or now.folders != {**c.folders, **{p: x + [new] for p, x in c.folders.items() if x == chain}}:
        raise Failed(f"the folder {folder or '/'} is not as it should be after it was made longer")


def room(fat, path):
    """The net below make_room(): before mtools writes a new name, there is a place for it in its folder."""
    if fat.part is None:                             # a copy, or nothing is written yet
        return
    folder, _, name = path.rpartition("/")
    for _ in range(3):
        row = FatCheck(fat.part[0], fat.part[1], "the boot partition", stick=isinstance(fat, Stick)).layout()["places"].get(folder.lower())
        if row is None or free_run(row, name)[0] is not None:       # a folder that is made next has room
            return
        grow(fat, folder)
    raise Failed(f"the folder {folder or '/'} has no room for {name}")


def make_room(fat, wanted):
    """Every folder gets the clusters that the update will need, before the first old entry or file goes. wanted: rehearse()"""
    for folder, clusters in sorted(wanted.items()):
        have = lambda: FatCheck(fat.part[0], fat.part[1], "the boot partition", stick=isinstance(fat, Stick)).layout()["long"].get(folder, clusters)
        while have() < clusters:
            grow(fat, folder)


class Fat:
    part = None                      # (read, length, write) of the partition itself, once it is written: see room()
    stay = frozenset()               # entries that somebody else made and the files that they start, in small letters

    def __init__(self, spec, tmp, fd=None):
        self.spec, self.tmp = spec, tmp
        self.pass_fds = (fd,) if fd is not None else ()
        self.blkfd = None            # a block device's held descriptor (Stick)

    def sync_drop(self):
        """mtools wrote through its own descriptor: flush the device, so the checks that follow read the disk"""
        if self.blkfd is not None:
            import fcntl
            os.fsync(self.blkfd)
            fcntl.ioctl(self.blkfd, 0x1261)  # BLKFLSBUF

    def ls(self, path):
        try:
            r = subprocess.run(["mdir", "-b", "-i", self.spec, "::" + path], capture_output=True, text=True,
                               errors="replace", timeout=FAT_LIMIT, env=dict(os.environ, MTOOLS_SKIP_CHECK="1"), pass_fds=self.pass_fds)
        except subprocess.TimeoutExpired:
            raise RuntimeError(f"mdir was not done with the boot partition after {FAT_LIMIT} s")
        if r.returncode:
            # mdir fails both for a missing directory and for I/O errors.
            # Only a readable parent can establish that e.g. /gbos is absent.
            parent, _, name = path.rstrip("/").rpartition("/")
            if name and all(item.casefold() != name.casefold() for item in self.ls(parent or "/")):
                return []
            raise Refuse(f"cannot list {path} on the boot partition")
        return [l.strip().rstrip("/").split("/")[-1] for l in r.stdout.splitlines() if l.strip().rstrip("/")]

    def exists(self, path):
        d, _, f = path.rpartition("/")
        return f in self.ls(d or "/")

    def read(self, path):
        return run(["mcopy", "-n", "-i", self.spec, "::" + path, "-"], pass_fds=self.pass_fds, limit=FAT_LIMIT)

    def write(self, path, data):
        """The file holds data afterwards. One that does already is left alone: replacing it deletes it first, and a
        power cut in between would lose it for nothing."""
        try:
            if self.exists(path) and self.read(path) == data:
                return
        except RuntimeError:                         # it cannot be read: write it
            pass
        self.replace(path, data)

    def replace(self, path, data):
        if path.lower() in self.stay:
            raise Failed(f"{path} is not the updater's to replace")
        d = path.rpartition("/")[0]
        if d:
            parts = d.strip("/").split("/")
            for i in range(len(parts)):
                sub = "/" + "/".join(parts[:i + 1])
                if not self.exists(sub):
                    room(self, sub)
                    run(["mmd", "-i", self.spec, "::" + sub], pass_fds=self.pass_fds, limit=FAT_LIMIT)
        if not self.exists(path):                    # else its places are free again before mtools looks for some
            room(self, path)
        run(["mcopy", "-o", "-i", self.spec, "-", "::" + path], data=data, pass_fds=self.pass_fds, limit=FAT_LIMIT)
        if self.read(path) != data:
            raise Failed(f"{path} on {self.spec} reads back different")

    def delete(self, path):
        if path.lower() in self.stay:
            raise Failed(f"{path} is not the updater's to delete")
        if self.exists(path):
            run(["mdel", "-i", self.spec, "::" + path], pass_fds=self.pass_fds, limit=FAT_LIMIT)

    def free(self):
        # the partition's name is in the output, in whatever characters somebody gave it
        said = lambda tool, at: run([tool, "-i", self.spec, at], pass_fds=self.pass_fds, limit=FAT_LIMIT).decode(errors="replace")
        out = said("minfo", "::")
        spc = int(re.search(r"cluster size:\s*(\d+) sectors", out).group(1))
        bps = int(re.search(r"sector size:\s*(\d+)", out).group(1))
        free = int(re.findall(r"([\d ]+) bytes free", said("mdir", "::/"))[-1].replace(" ", ""))     # a file may have that name
        return free, spc * bps


class PreviewFatError(Refuse):
    """A preview FAT observation failed; it is not a damaged boot entry."""


class PreviewFat:
    """Read-only mtools view of a private ESP snapshot, with shared resource limits."""
    part, stay = None, frozenset()   # as in Fat

    def __init__(self, spec, tmp, fd=None):
        self.spec = spec
        self.pass_fds = (fd,) if fd is not None else ()
        self.deadline = time.monotonic() + 120
        # A sealed shared ESP can remain open while a large source is hashed.
        # Charge only mtools execution time, not that unrelated waiting time.
        self.remaining_time = 120.0 if fd is not None else None
        self.remaining = 1024 * MIB
        self.calls = 0

    def _run(self, command, limit):
        started = time.monotonic()
        if self.remaining_time is not None:
            self.deadline = started + self.remaining_time
        self.calls += 1
        if self.calls > 4096:
            raise PreviewFatError("preview: too many FAT operations")
        limit = min(limit, self.remaining)
        if limit <= 0:
            raise PreviewFatError("preview: FAT output budget exhausted")
        proc = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                stderr=subprocess.DEVNULL, env=dict(os.environ, MTOOLS_SKIP_CHECK="1"),
                                pass_fds=self.pass_fds)
        try:
            out = bytearray()
            with selectors.DefaultSelector() as selector:
                selector.register(proc.stdout, selectors.EVENT_READ)
                while True:
                    remaining = self.deadline - time.monotonic()
                    if remaining <= 0 or not selector.select(remaining):
                        raise PreviewFatError("preview: mtools timed out")
                    part = os.read(proc.stdout.fileno(), min(1 << 20, limit + 1 - len(out)))
                    if not part:
                        break
                    out.extend(part)
                    if len(out) > limit:
                        raise PreviewFatError("preview: FAT output limit exceeded")
            remaining = self.deadline - time.monotonic()
            if remaining <= 0:
                raise PreviewFatError("preview: mtools timed out")
            try:
                status = proc.wait(timeout=remaining)
            except subprocess.TimeoutExpired:
                raise PreviewFatError("preview: mtools timed out")
            if status:
                raise PreviewFatError("preview: mtools failed")
            self.remaining -= len(out)
            return bytes(out)
        finally:
            proc.stdout.close()
            if proc.poll() is None:
                try:
                    proc.kill()
                except ProcessLookupError:
                    pass
            proc.wait()
            if self.remaining_time is not None:
                self.remaining_time -= max(0, time.monotonic() - started)

    @staticmethod
    def _path(path):
        if (not isinstance(path, str) or not path.startswith('/') or len(path) > 4096
                or any(c in path for c in '*?[]\\:')
                or any(p in ('.', '..') for p in path.split('/'))):
            raise PreviewFatError("preview: invalid FAT path")
        return path.rstrip('/') or '/'

    def ls(self, path):
        path = self._path(path)
        if path != '/':
            parent, _, name = path.rpartition('/')
            if name not in self.ls(parent or '/'):
                return []
        data = self._run(["mdir", "-b", "-i", self.spec, "::" + path], MIB)
        try:
            names = [line.strip().rstrip('/').split('/')[-1]
                     for line in data.decode('utf-8').splitlines() if line.strip().rstrip('/')]
        except UnicodeDecodeError:
            raise PreviewFatError("preview: invalid FAT directory output")
        if len(names) != len(set(names)):
            raise PreviewFatError("preview: ambiguous FAT names")
        return names

    def exists(self, path):
        path = self._path(path)
        parent, _, name = path.rpartition('/')
        return name in self.ls(parent or '/')

    def read(self, path):
        path = self._path(path)
        return self._run(["mcopy", "-n", "-i", self.spec, "::" + path, "-"], PREVIEW_ESP_MAX)

    def free(self):
        out = self._run(["minfo", "-i", self.spec, "::"], MIB).decode(errors="replace")     # the partition's name may be anything
        listing = self._run(["mdir", "-i", self.spec, "::/"], MIB).decode(errors="replace")
        try:
            spc = int(re.search(r"cluster size:\s*(\d+) sectors", out).group(1))
            bps = int(re.search(r"sector size:\s*(\d+)", out).group(1))
            free = int(re.findall(r"([\d ]+) bytes free", listing)[-1].replace(" ", ""))     # as in Fat.free
        except (AttributeError, IndexError, ValueError):
            raise PreviewFatError("preview: invalid FAT space output")
        if not spc or not bps:
            raise PreviewFatError("preview: invalid FAT cluster size")
        return free, spc * bps


class BoundedMutableFat(PreviewFat):
    """Strict bounded mtools access to a held writable target descriptor."""
    def __init__(self, spec, tmp, fd):
        super().__init__(spec, tmp, fd=fd)
        self.input_remaining = 1024 * MIB

    def _mutate(self, command, data=None):
        if data is not None and (not isinstance(data, bytes) or len(data) > PREVIEW_ESP_MAX
                                 or len(data) > self.input_remaining):
            raise Failed('target FAT input limit exceeded')
        self.calls += 1
        if self.calls > 4096 or self.remaining_time is None or self.remaining_time <= 0:
            raise Failed('target FAT operation budget exhausted')
        started = time.monotonic()
        try:
            result = subprocess.run(command, input=data, stdin=subprocess.DEVNULL if data is None else None,
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                    env=dict(os.environ, MTOOLS_SKIP_CHECK='1'), pass_fds=self.pass_fds,
                                    timeout=self.remaining_time)
            if result.returncode:
                raise Failed('target FAT operation failed')
            if data is not None:
                self.input_remaining -= len(data)
        except subprocess.TimeoutExpired as exc:
            raise Failed('target FAT operation timed out') from exc
        finally:
            self.remaining_time -= max(0, time.monotonic() - started)

    def write(self, path, data):
        path = self._path(path)
        if self.exists(path) and self.read(path) == data:
            return                                   # as in Fat.write
        directory = path.rpartition('/')[0]
        if directory:
            parts = directory.strip('/').split('/')
            for i in range(len(parts)):
                sub = '/' + '/'.join(parts[:i + 1])
                if not self.exists(sub):
                    room(self, sub)
                    self._mutate(['mmd', '-i', self.spec, '::' + sub])
        if path.lower() in self.stay:
            raise Failed(f"{path} is not the updater's to replace")
        if not self.exists(path):
            room(self, path)
        self._mutate(['mcopy', '-o', '-i', self.spec, '-', '::' + path], data)
        if self.read(path) != data:
            raise Failed(f'{path} on target FAT reads back different')

    def delete(self, path):
        path = self._path(path)
        if path.lower() in self.stay:
            raise Failed(f"{path} is not the updater's to delete")
        if self.exists(path):
            self._mutate(['mdel', '-i', self.spec, '::' + path])


# ------------------------------------------------------------------ sources (a release)

class Release:
    """What an update needs from a release: its GPT layout, its slot-a partitions, its super, its ESP files."""

    def __init__(self, layout, read_phys, super_rd, super_size, esp_fat, ident, preview=False, preview_tmp=None):
        self.layout, self.read_phys, self.super_rd, self.super_size, self.esp, self.ident = \
            layout, read_phys, super_rd, super_size, esp_fat, ident
        self.lp = LP.read(super_rd, super_size)
        self.dyn = {p["name"][:-2]: p for p in self.lp.parts if p["name"].endswith("_a") and p["extents"]}
        if "system" not in self.dyn or "vendor" not in self.dyn:
            raise Refuse("release: super has no system_a or vendor_a")
        self.kernel = esp_fat.read("/kernel.efi")
        initrd = esp_fat.read("/initrd.img")
        self.ramdisk, self.bc = split_initrd(initrd)
        if bc_get(self.bc, "androidboot.slot_suffix") != "_a":
            raise Refuse("release: its initrd is not for slot a")
        self.entries = {n: entry_parse(esp_fat.read("/loader/entries/" + n).decode()) for n in ENTRIES
                        if n in REQUIRED_ENTRIES or esp_fat.exists("/loader/entries/" + n)}
        self.loader = esp_fat.read("/loader/loader.conf").decode()
        self.vbmeta = b"".join(read_phys("vbmeta_a"))
        self.key = vbmeta_key(self.vbmeta)
        self.fingerprint = ramdisk_prop(self.ramdisk, "ro.bootimage.build.fingerprint", preview=preview, preview_tmp=preview_tmp)
        self.build = build_id(self.fingerprint)
        self.model = model_of(self.entries["lapis-quiet.conf"]["title"])
        if {model_of(e["title"]) for e in self.entries.values()} != {self.model}:
            raise Refuse("release: its entries name different models")


class SharedRelease(Release):
    """Release parsed from a catalog-backed shared source; requires its live binding."""


def image_release(path, tmp, check_sha=True):
    if check_sha:
        sp = path + ".sha256"
        if not os.path.isfile(sp):
            raise Refuse(f"{sp} is missing")
        with open(sp, "rb") as checksum:
            match = re.match(rb"([0-9a-f]{64})(?:\s|$)", checksum.readline(65))
        if not match:
            raise Refuse(f"{sp} does not start with a SHA-256 digest")
        want = match.group(1).decode("ascii")
        say(f"checking {os.path.basename(path)} against its .sha256 (reads the whole image)...")
        img = Disk(path)
        if img.sha(0, img.size) != want:
            raise Refuse(f"{path} does not match its .sha256")
    img = Disk(path)
    return image_release_from_reader(img, tmp, f"image {os.path.basename(path)}")



# Preview-only limits: observed base ESP 64 MiB, vbmeta 4 MiB; the miniature
# fixture uses 64 KiB LP metadata and three slots. Legacy update behavior is unchanged.
PREVIEW_ESP_MAX = 512 * MIB
PREVIEW_VBMETA_MAX = 16 * MIB
PREVIEW_LP_MAX = 1024 * 1024
PREVIEW_LP_SLOTS = 4
PREVIEW_LP_REFERENCES = 16384


def preview_resource_limits(img, lay):
    if (lay[ESP]["len"] > PREVIEW_ESP_MAX or
            any(lay[f"vbmeta_{slot}"]["len"] > PREVIEW_VBMETA_MAX for slot in "ab")):
        raise Refuse("preview: ESP or vbmeta exceeds resource limit")
    sp = lay["super"]
    def read(off, n):
        if off < 0 or n < 0 or off > sp["len"] or n > sp["len"] - off:
            raise Refuse("preview: LP metadata outside super")
        return img.pread(sp["start"] + off, n)
    g1, g2 = read(RESERVED, GEO_SIZE), read(RESERVED + GEO_SIZE, GEO_SIZE)
    mx, slots, lbs = LP.geometry(g1)
    if LP.geometry(g2) != (mx, slots, lbs) or not 128 <= mx <= PREVIEW_LP_MAX or not 1 <= slots <= PREVIEW_LP_SLOTS:
        raise Refuse("preview: LP geometry exceeds resource limits")
    if RESERVED + 2 * GEO_SIZE + 2 * slots * mx > sp["len"]:
        raise Refuse("preview: LP metadata exceeds super")
    # LP.parse materializes each partition's referenced extent list. Bound both
    # table lengths and the sum of references before allowing that expansion.
    for slot in range(slots):
        for base in (RESERVED + 2 * GEO_SIZE, RESERVED + 2 * GEO_SIZE + slots * mx):
            raw = read(base + slot * mx, mx)
            if len(raw) < 128:
                raise Refuse("preview: short LP metadata")
            hsz, tsize = struct.unpack_from("<I", raw, 8)[0], struct.unpack_from("<I", raw, 44)[0]
            if not 128 <= hsz <= 512 or hsz + tsize > mx:
                raise Refuse("preview: invalid LP metadata length")
            off, count, esz = struct.unpack_from("<III", raw, 80)
            if esz != 52 or count > 4096 or off + count * esz > tsize:
                raise Refuse("preview: invalid LP partition table")
            refs = 0
            for i in range(count):
                refs += struct.unpack_from("<I", raw, hsz + off + i * esz + 44)[0]
                if refs > PREVIEW_LP_REFERENCES:
                    raise Refuse("preview: excessive LP extent references")


def validate_preview_layout(img, lay):
    # GPT parsing above authenticates the primary table, not its extent bounds.
    hd = img.pread(512, 512)
    current, backup, first, last = struct.unpack_from("<QQQQ", hd, 24)
    table_lba, count, entry_size = struct.unpack_from("<QII", hd, 72)
    table_end = table_lba * 512 + count * entry_size
    if (img.size % 512 or current != 1 or backup != img.size // 512 - 1 or table_lba < 2
            or not count or table_end > first * 512 or first > last
            or (last + 1) * 512 > img.size - 33 * 512):
        raise Refuse(f"{img.path}: invalid GPT bounds")
    ranges = sorted((p["start"], p["start"] + p["len"], name) for name, p in lay.items())
    end = first * 512
    for start, stop, name in ranges:
        if start < end or stop <= start or stop > (last + 1) * 512:
            raise Refuse(f"{img.path}: invalid or overlapping extent {name}")
        end = stop



class PreviewMetadataSnapshot:
    """Bounded immutable GPT and LP metadata captured from an already-open reader.

    This captures individual ranges once, not an atomic point-in-time disk image.
    The caller must separately check target identity and concurrent modification.
    """
    def __init__(self, disk, tmp=None, sealed_esp=False):
        self.size, self.path = disk.size, disk.path
        self.ranges = []
        self._esp_fd = None
        self._esp_range = None
        if sealed_esp and tmp is None:
            raise Refuse('sealed target ESP requires a preview directory')

        def capture(off, length):
            if (type(off) is not int or type(length) is not int or off < 0 or length < 0
                    or off > self.size or length > self.size - off):
                raise Refuse("preview: snapshot range outside target")
            data = disk.pread(off, length)
            if len(data) != length:
                raise Refuse("preview: short snapshot read")
            self.ranges.append((off, data))
            return data

        header = capture(0, 1024)
        lba, count, size = struct.unpack_from("<QII", header, 512 + 72)
        length = count * size
        if not length or length > MIB:
            raise Refuse("preview: GPT table exceeds snapshot limit")
        capture(lba * SECTOR, length)
        self.gpt = gpt_read(self)
        validate_preview_layout(self, self.gpt)
        sup = self.gpt["super"]
        if sup["len"] < RESERVED + 2 * GEO_SIZE:
            raise Refuse("preview: super too small for geometry")
        geo = capture(sup["start"] + RESERVED, 2 * GEO_SIZE)
        mx, slots, lbs = LP.geometry(geo[:GEO_SIZE])
        if (LP.geometry(geo[GEO_SIZE:]) != (mx, slots, lbs) or not 128 <= mx <= PREVIEW_LP_MAX
                or not 1 <= slots <= PREVIEW_LP_SLOTS):
            raise Refuse("preview: LP geometry exceeds snapshot limits")
        total = 2 * slots * mx
        if RESERVED + 2 * GEO_SIZE + total > sup["len"]:
            raise Refuse("preview: LP metadata exceeds super")
        capture(sup["start"] + RESERVED + 2 * GEO_SIZE, total)
        preview_resource_limits(self, self.gpt)
        self.lp = LP.read(lambda off, n: self.pread(sup["start"] + off, n), sup["len"])
        if tmp is not None:
            for slot in "ab":
                vb = self.gpt[f"vbmeta_{slot}"]
                capture(vb["start"], vb["len"])
            esp = self.gpt[ESP]
            if esp["len"] > PREVIEW_ESP_MAX:
                raise Refuse("preview: ESP exceeds resource limit")
            if sealed_esp:
                self._capture_sealed_esp(disk, esp, tmp)
            else:
                dest = os.path.join(tmp, "installed-esp.img")
                with open(dest, "xb") as out:
                    for offset in range(0, esp["len"], MIB):
                        n = min(MIB, esp["len"] - offset)
                        data = disk.pread(esp["start"] + offset, n)
                        if len(data) != n:
                            raise Refuse("preview: short ESP read")
                        out.write(data)
                with open(dest, "rb") as source:
                    fat_fits(source.read(512), esp["len"], "preview target ESP")
                self.fat = PreviewFat(dest, tmp)

    def _capture_sealed_esp(self, disk, esp, tmp):
        try:
            import fcntl
            fd = os.memfd_create('gbos-target-esp', os.MFD_CLOEXEC | os.MFD_ALLOW_SEALING)
            self._esp_fd = fd
            for offset in range(0, esp['len'], MIB):
                n = min(MIB, esp['len'] - offset)
                data = disk.pread(esp['start'] + offset, n)
                if len(data) != n:
                    raise Refuse('preview: short ESP read')
                view = memoryview(data)
                while view:
                    written = os.write(fd, view)
                    if written <= 0:
                        raise Refuse('cannot populate sealed target ESP')
                    view = view[written:]
            seals = fcntl.F_SEAL_WRITE | fcntl.F_SEAL_GROW | fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL
            fcntl.fcntl(fd, fcntl.F_ADD_SEALS, seals)
            if fcntl.fcntl(fd, fcntl.F_GET_SEALS) & seals != seals:
                raise Refuse('cannot seal target ESP')
            fat_fits(os.pread(fd, 512, 0), esp['len'], 'preview target ESP')
            self._esp_range = (esp['start'], esp['len'])
            self.fat = PreviewFat(f'/proc/self/fd/{fd}', tmp, fd=fd)
        except BaseException:
            self.close()
            raise

    def close(self):
        if self._esp_fd is not None:
            fd, self._esp_fd = self._esp_fd, None
            os.close(fd)

    def verify_unchanged(self, disk):
        if self._esp_fd is None or self._esp_range is None or disk.size != self.size:
            raise Refuse('sealed target snapshot is unavailable or size changed')
        for offset, data in self.ranges:
            if disk.pread(offset, len(data)) != data:
                raise Refuse('target metadata changed after preview')
        start, length = self._esp_range
        for offset in range(0, length, MIB):
            n = min(MIB, length - offset)
            if disk.pread(start + offset, n) != os.pread(self._esp_fd, n, offset):
                raise Refuse('target ESP changed after preview')

    def pread(self, off, length):
        if type(off) is not int or type(length) is not int or off < 0 or length < 0:
            raise Refuse("preview: invalid snapshot read")
        for start, data in self.ranges:
            if start <= off and off + length <= start + len(data):
                return data[off - start:off - start + length]
        raise Refuse("preview: read outside captured metadata")


def image_release_from_reader(img, tmp, ident, validate_layout=False, bounded_fat=False, preview_tmp=None,
                              sealed_esp=False):
    """Parse an image from an owned pread reader. The caller owns its lifetime."""
    lay = gpt_read(img)
    if validate_layout:
        validate_preview_layout(img, lay)
        preview_resource_limits(img, lay)

    def read_phys(name):
        p = lay[name]
        for o in range(0, p["len"], 16 << 20):
            yield img.pread(p["start"] + o, min(16 << 20, p["len"] - o))

    sp = lay["super"]
    if sealed_esp:
        # The binding owns this fd even if later parsing fails.  Each byte is
        # supplied by its verified reader, and no writable ESP path exists.
        try:
            import fcntl
            fd = os.memfd_create('gbos-shared-esp', os.MFD_CLOEXEC | os.MFD_ALLOW_SEALING)
            img._esp_fd = fd
            for data in read_phys(ESP):
                view = memoryview(data)
                while view:
                    written = os.write(fd, view)
                    if written <= 0:
                        raise Refuse('cannot populate sealed ESP')
                    view = view[written:]
            seals = fcntl.F_SEAL_WRITE | fcntl.F_SEAL_GROW | fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL
            fcntl.fcntl(fd, fcntl.F_ADD_SEALS, seals)
            if fcntl.fcntl(fd, fcntl.F_GET_SEALS) & seals != seals:
                raise Refuse('cannot seal shared ESP')
        except (AttributeError, ImportError, OSError) as e:
            raise Refuse(f'sealed shared ESP unavailable: {e}') from e
        esp = PreviewFat(f'/proc/self/fd/{fd}', tmp, fd=fd)
    else:
        esp_t = os.path.join(tmp, "release-esp.img")
        with open(esp_t, "wb") as f:
            for b in read_phys(ESP):
                f.write(b)
        esp = PreviewFat(esp_t, tmp) if bounded_fat else Fat(esp_t, tmp)
    def read_super(o, n):
        if validate_layout and (o < 0 or n < 0 or o > sp["len"] or n > sp["len"] - o):
            raise Refuse("release: super read out of bounds")
        return img.pread(sp["start"] + o, n)

    release_type = SharedRelease if sealed_esp else Release
    return release_type(lay, read_phys, read_super, sp["len"], esp, ident,
                        preview=validate_layout, preview_tmp=preview_tmp)


def pristine_release(pdir, superdev, tmp):
    """The installer stick's data: manifest + pristine partition files (checked by SHA-256) + super on the stick."""
    lines = open(os.path.join(pdir, "manifest.txt")).read().splitlines()
    img = lines[0].split()
    lay, sha = {}, {}
    for line in lines[2:]:
        _, n, name, start, length, attrs, typ, s, kind = line.split()
        lay[name] = dict(n=int(n), start=int(start), len=int(length), type=typ, attrs=int(attrs, 16), kind=kind)
        sha[name] = s
    sdev = Disk(superdev)
    if sdev.size != lay["super"]["len"]:
        raise Refuse("the stick's super is not the size the installer data says")
    say("checking the release's super on this stick against the installer data...")
    if sdev.sha(0, sdev.size) != sha["super"]:
        raise Refuse("super on this stick does not match the installer data")

    def read_phys(name):
        p = subprocess.Popen(["zstd", "-q", "-dc", os.path.join(pdir, f"p{lay[name]['n']}.img.zst")], stdout=subprocess.PIPE)
        h, n = hashlib.sha256(), 0
        while True:
            b = p.stdout.read(16 << 20)
            if not b:
                break
            h.update(b)
            n += len(b)
            yield b
        if p.wait() or h.hexdigest() != sha[name] or n != lay[name]["len"]:
            raise Refuse(f"installer data for {name} is damaged")

    esp_t = os.path.join(tmp, "release-esp.img")
    with open(esp_t, "wb") as f:
        for b in read_phys(ESP):
            f.write(b)
    for name in [f"{p}_a" for p in SLOT_PHYS]:     # check every file now, before anything is written
        for _ in read_phys(name):
            pass
    return Release(lay, read_phys, lambda o, n: sdev.pread(o, n), sdev.size, Fat(esp_t, tmp), f"installer data {img[1]}")


# ------------------------------------------------------------------ the installed disk

SELECT = ("androidboot.vendor.apex.com.android.hardware.keymint", "androidboot.vendor.apex.com.android.hardware.gatekeeper",
          "androidboot.hypervisor.protected_vm.supported")



class SharedBinding:
    """Owned reader/release association; catalog selection is the caller's boundary."""

    def __init__(self, fd, item, catalog_sha256, source_fds, tmp, bounded_fat=False, preview_tmp=None):
        self._closed = False
        self._esp_fd = None
        image = item['image']
        self.fd = fd
        self.size = image['size']
        self.profile = item['profile']
        self.catalog_sha256 = catalog_sha256
        self.image_sha256 = image['sha256']
        self.source_fds = tuple(source_fds)
        if (self.profile not in ('kano', 'amd-hx370', 'rog-ally') or type(self.size) is not int or self.size <= 0
                or self.size > 128 * 1024 ** 3
                or not re.fullmatch('[0-9a-f]{64}', self.catalog_sha256)
                or not re.fullmatch('[0-9a-f]{64}', self.image_sha256)
                or fd not in self.source_fds):
            raise Refuse('invalid shared source identity')
        self.source_stat = self._signature(os.fstat(fd))
        self._chunk_hashes = None
        self._verify_source()
        try:
            self.release = image_release_from_reader(self, tmp, 'shared synthetic release', validate_layout=True,
                                                     sealed_esp=True,
                                                     **({"bounded_fat": True} if bounded_fat else {}),
                                                     **({"preview_tmp": preview_tmp} if preview_tmp is not None else {}))
            self._verify_source()
        except BaseException:
            self.close()
            raise

    def close(self):
        """Release our ESP snapshot; the caller retains ownership of catalog fds."""
        self._closed = True
        if self._esp_fd is not None:
            fd, self._esp_fd = self._esp_fd, None
            os.close(fd)

    @staticmethod
    def _signature(st):
        return st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns

    @property
    def path(self):
        return '<catalog-backed source>'

    def _read_exact(self, off, n):
        out = bytearray()
        while len(out) < n:
            data = os.pread(self.fd, n - len(out), off + len(out))
            if not data:
                raise Refuse('shared source short read')
            out.extend(data)
        return bytes(out)

    def pread(self, off, n):
        if self._closed:
            raise Refuse('shared binding is closed')
        if type(off) is not int or type(n) is not int or off < 0 or n < 0 or off > self.size or n > self.size - off:
            raise Refuse('shared source read out of bounds')
        if self._chunk_hashes is None:
            raise Refuse('shared source is not verified')
        out = bytearray()
        end = off + n
        while off < end:
            chunk_number = off // MIB
            chunk_start = chunk_number * MIB
            chunk = self._read_exact(chunk_start, min(MIB, self.size - chunk_start))
            digest_offset = chunk_number * hashlib.sha256().digest_size
            expected = self._chunk_hashes[digest_offset:digest_offset + hashlib.sha256().digest_size]
            if hashlib.sha256(chunk).digest() != expected:
                raise Refuse('shared source chunk changed')
            take = min(end - off, len(chunk) - (off - chunk_start))
            out.extend(chunk[off - chunk_start:off - chunk_start + take])
            off += take
        return bytes(out)

    def _verify_source(self):
        st = os.fstat(self.fd)
        if not stat.S_ISREG(st.st_mode) or self._signature(st) != self.source_stat or st.st_size != self.size:
            raise Refuse('shared source changed or is not a regular file')
        h = hashlib.sha256()
        chunk_hashes = bytearray() if self._chunk_hashes is None else None
        for off in range(0, self.size, MIB):
            n = min(MIB, self.size - off)
            chunk = self._read_exact(off, n) if chunk_hashes is not None else self.pread(off, n)
            h.update(chunk)
            if chunk_hashes is not None:
                chunk_hashes.extend(hashlib.sha256(chunk).digest())
        if h.hexdigest() != self.image_sha256 or self._signature(os.fstat(self.fd)) != self.source_stat:
            raise Refuse('shared source changed or hash differs')
        if chunk_hashes is not None:
            self._chunk_hashes = bytes(chunk_hashes)

    def verify(self, release, disk=None):
        if getattr(self, '_closed', True):
            raise Refuse('shared binding is closed')
        if release is not self.release:
            raise Refuse('release is not tied to this shared source')
        SharedBinding._verify_source(self)
        if disk is not None:
            target = os.fstat(disk.fd)
            for fd in self.source_fds:
                source = os.fstat(fd)
                if not stat.S_ISREG(source.st_mode):
                    raise Refuse('catalog payload is not a regular file')
                if (source.st_dev, source.st_ino) == (target.st_dev, target.st_ino):
                    raise Refuse('catalog payload and target are the same file')
        return {'profile': self.profile, 'catalog_sha256': self.catalog_sha256,
                'image_sha256': self.image_sha256, 'image_size': self.size}


def progress_fields(data):
    """The fields of a progress file, and its text under "text"; {} when it is damaged: it has other lines than an update
    writes, one of them cannot be, or the checksum in its last line is wrong. 0.3.6 and before wrote no checksum, no hashes
    of the boot files and not which entry was the default."""
    try:
        text = data.decode()
        lines = [l.split(" ", 1) for l in text.split("\n")]
        if any(l[0].startswith("shared-") for l in lines) and shared_state(text):    # strict itself; it refuses
            return dict(lines[:-1]) | {"text": text}
        kv = dict(lines[:-1])
    except ValueError:
        return {}
    fields = {"updating": "a|b", "from": "a|b", "build": "[0-9]{1,18}", "fingerprint": ".+", "key": "[0-9a-f]{64}", "model": ".+",
              "release": ".+", **{"select." + k: ".+" for k in SELECT}}
    if "check" in kv:
        fields |= {"default": r"\S+\.conf", "to": "[0-9]{1,18}", "ran": "[0-9]{1,18}", **{k: "[0-9a-f]{64}" for k in ("initrd", "kernel", "check")}}
        body = text[:-len(f"check {kv['check']}\n")]
        if text != body + f"check {hashlib.sha256(body.encode()).hexdigest()}\n":
            return {}
    if [l[0] for l in lines] != [*fields, ""] or any(not re.fullmatch(v, kv[k]) or not kv[k].isprintable() for k, v in fields.items()):
        return {}
    try:
        return kv | {"text": text} if kv["updating"] != kv["from"] and build_id(kv["fingerprint"]) == int(kv["build"]) else {}
    except Refuse:
        return {}


def shared_state(st):
    """Strictly parse shared state; absence is legacy state, never shared proof."""
    lines = st.splitlines()
    shared = [line for line in lines if line.split(' ', 1)[0].startswith('shared-')]
    if not shared:
        return None
    pairs = [line.split(' ', 1) for line in lines]
    required = ('updating', 'from', 'build', 'fingerprint', 'key', 'model', 'release',
                *("select." + k for k in SELECT), 'shared-version', 'shared-digest')
    if any(len(p) != 2 or not p[1] for p in pairs):
        raise Refuse('shared update state malformed')
    keys = [p[0] for p in pairs]
    if set(keys) != set(required) or len(keys) != len(set(keys)):
        raise Refuse('shared update state missing or duplicated fields')
    values = dict(pairs)
    if (values['shared-version'] != '1' or not re.fullmatch('[0-9a-f]{64}', values['shared-digest'])
            or values['updating'] not in ('a', 'b') or values['from'] not in ('a', 'b')
            or values['updating'] == values['from'] or not values['build'].isdigit()):
        raise Refuse('shared update state malformed')
    return values['shared-digest']


def shared_identity(disk, inst, source, mode, without_fallback, device_identity=None):
    """Consistency identifier only; does not authenticate a physical device."""
    header = disk.pread(512, 512)
    partitions = [{k: p[k] for k in ('n', 'start', 'len', 'type', 'guid', 'attrs')} | {'name': name}
                  for name, p in sorted(inst.gpt.items())]
    identity = {'v': 1, 'operation': 'keep-data-update', 'source': source,
                'mode': mode, 'without_fallback': without_fallback,
                'current': inst.current, 'target': inst.target,
                'disk_size': disk.size, 'disk_guid': str(uuid.UUID(bytes_le=header[56:72])),
                'partitions': partitions}
    if device_identity is not None:
        if not isinstance(device_identity, str) or not re.fullmatch('[0-9a-f]{64}', device_identity):
            raise Refuse('invalid shared block device identity')
        identity['v'] = 2
        identity['target_device_sha256'] = device_identity
    return hashlib.sha256(json.dumps(identity, sort_keys=True, separators=(',', ':')).encode()).hexdigest()


class Installed:
    """What is on the disk: partition table, super metadata, boot menu, which slot starts by default and the facts of
    that slot (Google build, AVB key, model, KeyMint/Gatekeeper selection). While an update is unfinished, the facts
    come from the progress file (/gbos/update-state.txt), written before its first change.

    Without a valid progress file the slot in use is the one that the default entry starts. When the progress file is
    damaged, when the boot partition is (the progress file may be what got lost), or when the default entry starts
    nothing, that slot has to be proved complete (unproved()); else the next entry that starts a proved one counts.
    done: the unfinished update is taken as finished, for an update that comes after it."""

    def __init__(self, disk, tmp, preview=False, snapshot=None, preview_tmp=None, done=False, what="update"):
        """what: "update", "rollback" or "inspect", for the words of a refusal; "inspect" only says it"""
        self.disk, self.repair, self.done, self.refusal = disk, None, done, ""
        self.gpt = snapshot.gpt if snapshot is not None else gpt_read(disk)
        self.super = self.gpt["super"]
        self.lp = snapshot.lp if snapshot is not None else LP.read(lambda o, n: disk.pread(self.super["start"] + o, n), self.super["len"])
        esp = self.gpt[ESP]
        if snapshot is not None:
            if not preview:
                raise Refuse("snapshot requires preview")
            self.fat, self.fatcheck = snapshot.fat, None
            fd = os.open(self.fat.spec, os.O_RDONLY | os.O_CLOEXEC)
            try:
                check = FatCheck(lambda o, n: os.pread(fd, n, o), esp["len"], "the disk's boot partition")
                (self.others, self.their_slots), self.layout = not_ours(check), check.layout()
            finally:
                os.close(fd)
        else:
            self.fatcheck = FatCheck(self._esp, esp["len"], "the disk's boot partition", need=("/EFI/BOOT/BOOTX64.EFI",))
            self.fat, check = Fat(disk.vol(esp["start"]), tmp, fd=disk.fd), self.fatcheck
            (self.others, self.their_slots), self.layout = not_ours(check), check.layout()
        self.dropped, self.holes, self.marked = check.dropped, check.holes, check.marked
        self.there = {p.lower() for p in (*check.files, *check.folders)}
        self.torn = bool(check.problems or check.marked)     # something may be lost, or an earlier repair was the last thing here
        if self.torn and preview:
            raise Refuse("the boot partition is damaged; update from the installer stick, which repairs it")
        if check.problems:
            # everything is read from a repaired copy until begin() repairs the partition itself
            self.repair = Repair(check, check.repair(), os.path.join(tmp, "boot-partition.img"))
            self.fat = self.repair.fat
        self.entries, self.slot_of, self.reserved = {}, {}, set()
        for name in self.fat.ls("/loader/entries"):
            if name not in OUR_ENTRIES | {UPDATER} or name in self.others:
                continue
            try:
                e = entry_parse(self.fat.read("/loader/entries/" + name).decode())
            except PreviewFatError:
                raise
            except (Refuse, RuntimeError, UnicodeDecodeError):
                self.slot_of[name] = None
                continue
            if name == UPDATER:                  # stays on the menu, and so do the files it starts (a damaged one goes: see above)
                self.reserved = {e["linux"], *e["initrd"]}
                continue
            self.entries[name] = e
            try:
                _, bc = split_initrd(self.fat.read(e["initrd"][-1]))
                self.slot_of[name] = bc_get(bc, "androidboot.slot_suffix").lstrip("_") if self.fat.exists(e["linux"]) else None
            except PreviewFatError:
                raise
            except (Refuse, RuntimeError):
                self.slot_of[name] = None        # file missing or damaged (an interrupted update)
        try:
            self.loader = self.fat.read(LOADER_CONF).decode("utf-8", "surrogateescape")
        except RuntimeError:
            self.loader = ""
        if re.search(r"[\0-\x08\x0b\x0c\x0e-\x1f\x7f]", self.loader):
            self.loader = ""                         # not a text any more: written anew
        # which entry starts by default. A line that names nothing on the menu is passed over, as the boot loader does it
        self.default, theirs, their_lines = None, "", []

        def id_of(name):
            """Without a boot counter, but one of our own names keeps it: ours without a counter is meant, and names_stop() stops for the other"""
            plain = without_counter(name)
            return name.lower() if plain in OUR_ENTRIES else plain
        for at, value in loader_default(self.loader):
            named = lambda names: sorted(n for n in names if fnmatch.fnmatchcase(id_of(n), value.lower()))
            mine, hit = named(self.slot_of), named(self.others)
            # "@saved", "auto-windows" or "*.efi" can be anything, and nobody can see here what it starts
            other = hit[:1] or [value] * (not named({*OUR_ENTRIES, UPDATER}) and not value.lower().endswith(".conf"))
            if other or not named({*OUR_ENTRIES, UPDATER}):          # an update changes this line, so it is shown to put it back
                their_lines.append(loader_lines(self.loader)[at][0].rstrip("\r\n").encode("utf-8", "backslashreplace").decode())
            if (other or mine) and not theirs and not self.default:
                theirs, self.default = (other[0], None) if other else ("", mine[0] if len(mine) == 1 else value)
        self.their_default = " and ".join(f'"{x}"' for x in their_lines)
        self.menu_default = self.default = self.default or theirs or next((v for _, v in loader_default(self.loader)), None)
        # a copy of one of our entries is the default: the slot that it starts is the best guess for the one in use
        copied = self.others.get(theirs, ())
        self.default = next((n for n in (*ENTRIES, *(PREV + n for n in ENTRIES)) if self.slot_of.get(n) and self.entries[n]["initrd"][-1] in copied), self.default)
        self.progress, st, damaged = {}, "", False
        for name in (STATE, STATE_NEW):              # the second one only counts when the first one is not valid
            if not st and self.fat.exists(name):
                self.progress = progress_fields(self.fat.read(name))
                st, damaged = self.progress.get("text", ""), damaged or not self.progress
        self.progress_damaged = damaged and not st
        self.shared_digest = shared_state(st) if st else None
        self.state_original = st
        # the default entry when the update began: loader.conf may have the new one already, or be lost, or name no entry
        told = self.progress.get("default")
        self.first_default = next((n for n in (None if done else told, self.default, told) if n and {n, PREV + n} & {*self.slot_of}), ENTRIES[0])
        # the default entry first, then in the order in which the menu's entries are written
        order = [n for n in (self.default, self.first_default, *ENTRIES, *(PREV + n for n in ENTRIES), *sorted(self.entries)) if self.slot_of.get(n) in ("a", "b")]
        self.lost_default = bool(order) and order[0] != self.default
        if st and not done:
            self.resume = self.progress["updating"]
            self.current = self.progress["from"]
            self.build, self.fingerprint = int(self.progress["build"]), self.progress["fingerprint"]
            self.key, self.model = self.progress["key"], self.progress["model"]
            self.select = {k: self.progress["select." + k] for k in SELECT}
            if self.lost_default:
                self.default = next((n for n in order if self.slot_of[n] == self.current), order[0])
        else:
            self.resume = None
            if theirs and order and not (done or check.lost and what != "rollback"):       # else it goes on, and says what happens to that line
                copy_, put = any(map(OUR_BOOT_FILE.fullmatch, copied)) or self.their_slots.get(theirs), f'write "default {ENTRIES[0]}" in {LOADER_CONF} in place of {self.their_default}'
                why = f"the boot menu starts {FatCheck.shown(theirs)} by default, which is not one of our own entries"
                self.refusal = (f"{why}, so it is not clear which version you use now. On the partition {ESP}, {put} and run the rollback again. "
                                "Your own line can go back there afterwards" if what == "rollback" else
                                f"{why} but a changed copy of one, and an update makes it start the previous version. On the partition {ESP}, {put} and run the "
                                f"update again. After the update make the copy anew from {ENTRIES[0]}, then set it as the default" if copy_ else
                                f"{why}, and an update makes one of ours the default. On the partition {ESP}, {put} and run the update again. "
                                "Then set your own default again")
                if what != "inspect":
                    raise Refuse(self.refusal)
            if done or damaged or self.lost_default or self.torn:
                if preview:
                    raise Refuse("cannot tell which slot starts by default (damaged boot menu or progress file)")
                default = next((n for n in order if not self.unproved(self.slot_of[n])), None)
                if default is None:
                    copies = [n for n, x in sorted(self.others.items()) if any(map(OUR_BOOT_FILE.fullmatch, x))]
                    raise Refuse("cannot tell which slot holds a complete version (" + "; ".join(f"slot {s}: {self.unproved(s)}" for s in "ab") + ")"
                                 + (f". {FatCheck.shown(copies[0])} starts Googlebook, but it is not one of our entries: copy it to lapis-quiet.conf, then run this again"
                                    if copies and not order else ""))
                self.lost_default, self.default = default != self.menu_default, default
            self.current = self.slot_of.get(self.default)
            if self.current not in ("a", "b"):
                raise Refuse("cannot tell which slot starts by default (damaged boot menu, no update in progress)")
            cur = self.entries[self.default]
            rd, bc = split_initrd(self.fat.read(cur["initrd"][-1]))
            self.fingerprint = ramdisk_prop(rd, "ro.bootimage.build.fingerprint", preview=preview, preview_tmp=preview_tmp)
            self.build = build_id(self.fingerprint)
            vb = self.gpt[f"vbmeta_{self.current}"]
            self.key = vbmeta_key((snapshot if snapshot is not None else disk).pread(vb["start"], vb["len"]))
            self.model = model_of(cur["title"])
            self.select = {k: bc_get(bc, k) for k in SELECT}
        self.lost_default, self.theirs = self.lost_default and not theirs, theirs      # theirs still starts: that line changes last, so a next run can still show it
        self.target = "b" if self.current == "a" else "a"

    def unproved(self, slot):
        """Why slot is not known to hold a complete version; "" when it is. An entry of it leads to its initrd, whose
        bootconfig (with its own checksum) has the SHA-256 of the slot's vbmeta, and vbmeta has those of boot, init_boot,
        vendor_boot, pvmfw and the hash tree of every partition in super. All of that is read and compared, the kernel
        with the one in boot. What vbmeta does not name is not proved. Not covered: recovery and ota_recovery, which no
        entry starts, and a ramdisk that is wrong somewhere but still unpacks; the progress file has its hash."""
        entries = [e for n, e in self.entries.items() if self.slot_of[n] == slot]
        if not entries:
            return "no entry of the boot menu starts it"
        if any(len(e["initrd"]) != 1 for e in entries):
            return "an entry has more than one initrd"
        try:
            boots = {(self.fat.read(k), self.fat.read(i)) for k, i in {(e["linux"], e["initrd"][-1]) for e in entries}}
            told = self.progress if self.progress.get("updating") == slot else {}
            if any(told.get(k, h) != h for b in boots for k, h in zip(("kernel", "initrd"), (hashlib.sha256(x).hexdigest() for x in b))):
                return "a boot file is not the one that the update wrote"
            seen = slot, self.lp.blob, *sorted(hashlib.sha256(x).digest() for b in boots for x in b)
            if seen not in self.disk.proved:
                self.disk.proved[seen] = self._unproved(slot, boots)
            return self.disk.proved[seen]
        except (Refuse, RuntimeError, struct.error, ValueError, OverflowError) as e:
            return str(e) or "it cannot be read"

    def named(self, name):
        """The slot that an entry is for, also when the files that it starts are damaged or gone"""
        m = re.fullmatch(r"/(?:gbos/([ab])/)?initrd\.img", self.entries[name]["initrd"][-1]) if name in self.entries else None
        return self.slot_of.get(name) or (m and (m.group(1) or "a"))

    def recorded(self, slot):
        """The Google build in that slot's release record"""
        build, fingerprint, _ = self.fat.read(f"/gbos/{slot}/release.txt").decode().split("\n", 2)
        if build != f"google build {build_id(fingerprint)}":
            raise Refuse("the record is damaged")
        return build_id(fingerprint)

    def build_in(self, slot):
        """The newest Google build that anything names for that slot: the progress file, its release record, its ramdisk, and
        vbmeta, which is not on the boot partition. 0: nothing was ever installed there. None: nothing that can be read"""
        vb = self.gpt[f"vbmeta_{slot}"]
        raw = self.disk.pread(vb["start"], vb["len"])
        entries = {e["initrd"][-1]: e for n, e in self.entries.items() if self.slot_of[n] == slot}.values()
        found = [int(self.progress[k]) for k, s in (("to", "updating"), ("build", "from")) if self.progress.get(s) == slot and k in self.progress]
        for read in (lambda: self.recorded(slot), lambda: avb_build(raw), *(lambda e=e: slot_build(self.fat, e) for e in entries)):
            try:
                found.append(read())
            except (Refuse, RuntimeError, ValueError, struct.error):
                pass
        return max(found) if found else 0 if (not any(raw) or avb_unused(raw)) and slot not in map(self.named, self.entries) else None

    def lost(self, path):
        """Whether path is not there and may have been: a repair drops it or a folder on the way to it, one of these folders
        lost an entry whose name cannot be read, or the last thing here was a repair, which does not say what it dropped."""
        ways = {path[:m.start()] or "/" for m in re.finditer("/", path)}
        return not self.fat.exists(path) and (self.marked or bool({path, *ways} & self.dropped.keys() or ways & self.holes))

    def ran_last(self):
        """The newest Google build that may have run here; None when that cannot be read. It may have changed /data, so no
        older one may follow. That of the slot in use, as long as both required entries are for it. Else the menu was being
        switched, or this slot was only found because the other one is damaged: then the other one counts as well. An
        unfinished update writes the record of its slot before the installer stick can start it: from then on it counts too,
        also when the record or the progress file is damaged or lost. Up to 0.3.6 that record came last, so the slot's initrd,
        which is written before, counts unless the progress file has what this said when it was written."""
        told = int(self.progress.get("ran", 0))
        if all(self.named(n) == self.current for n in REQUIRED_ENTRIES):
            if not (self.resume or self.progress_damaged or self.lost(STATE)):
                return self.build
            record = f"/gbos/{self.target}/release.txt"
            try:
                new = self.recorded(self.target) if self.fat.exists(record) or self.lost(record) else 0
                if "ran" not in self.progress:       # from 0.3.6, or it cannot be read
                    initrd = f"/gbos/{self.target}/initrd.img"
                    new = max(new, slot_build(self.fat, {"initrd": [initrd]}) if self.fat.exists(initrd) or self.lost(initrd) else 0)
            except (Refuse, RuntimeError, ValueError, struct.error):
                new = self.build_in(self.target)     # it is there and cannot be read
            # the progress file says what was in use when that update began, the slot itself what is there now
            return None if new is None else max(self.build, self.build_in(self.current) or 0, new, told)
        other = self.build_in(self.target)
        return None if other is None else max(self.build, other, told)

    def older(self):
        """What a person has to know when the disk starts an older version than the one that ran last; "" when it does not"""
        ran = self.ran_last()
        if ran == self.build or self.slot_of.get(self.default) != self.current:
            return ""
        return (f"this disk's boot menu starts Google build {self.build} (slot {self.current}) by default. "
                + (f"Build {ran}" if ran else "Another build, which cannot be read any more,")
                + " may have run here last and changed your data, so the older one may not start with it")

    def _unproved(self, slot, boots):
        def part(name):
            p = self.gpt.get(f"{name}_{slot}")
            return (lambda o, n: self.disk.pread(p["start"] + o, n)), p["len"]

        def logical(q):
            extents = [(self.super["start"] + a * SECTOR, n * SECTOR) for a, n in q["extents"]]
            return extent_reader(self.disk.pread, extents), sum(n for _, n in extents)
        if not self.lp.consistent:                   # Android reads one of them, this reads another
            return "the copies of the super metadata differ"
        read, size = part("vbmeta")
        vbmeta = read(0, size)
        for kernel, initrd in boots:
            ramdisk, bc = split_initrd(initrd)
            if bc_get(bc, "androidboot.slot_suffix") != "_" + slot:
                return "an initrd is for the other slot"
            if hashlib.sha256(vbmeta[:int(bc_get(bc, "androidboot.vbmeta.size"))]).hexdigest() != bc_get(bc, "androidboot.vbmeta.digest"):
                return "vbmeta is not the one the initrd was made for"
            if not cpio_whole(ramdisk_plain(ramdisk)):
                return "the ramdisk is damaged"
            head = part("boot")[0](0, 4096)
            if head[:8] != b"ANDROID!" or struct.unpack_from("<I", head, 8)[0] != len(kernel) or part("boot")[0](4096, len(kernel)) != kernel:
                return "the kernel is not the one in boot"
        hashes = avb_hashes(vbmeta)
        dynamic = {q["name"][:-2]: q for q in self.lp.parts if q["name"].endswith("_" + slot) and q["extents"]}
        for name in ("boot", "init_boot", "vendor_boot", "system", "vendor", *dynamic):
            if name not in hashes or (name in dynamic) != ("tree" in hashes[name]):
                return f"vbmeta says nothing about {name}"
        for name, h in hashes.items():
            if name not in dynamic and f"{name}_{slot}" not in self.gpt:
                return f"{name} is missing"
            read, size = logical(dynamic[name]) if name in dynamic else part(name)
            if h["size"] > size or "tree" in h and sum(h["tree"]) > size:
                return f"{name} is too small"
            if h["digest"] != (hash_tree(read, h) if "tree" in h else hash_of(read, h["size"], hashlib.sha256(h["salt"]))):
                return f"{name} is not what vbmeta says"
        return ""

    def state_text(self, release):
        return "".join(f"{k} {v}\n" for k, v in [("updating", self.target), ("from", self.current), ("build", self.build),
                                                 ("fingerprint", self.fingerprint), ("key", self.key), ("model", self.model),
                                                 ("release", release)] + [("select." + k, v) for k, v in self.select.items()])

    def _esp(self, off, n):
        return self.disk.pread(self.gpt[ESP]["start"] + off, n)

    def _write_boot_partition(self, sectors):
        """{place in the boot partition: bytes}, then a flush. Nothing outside it can be hit."""
        start, size, guard = self.gpt[ESP]["start"], self.gpt[ESP]["len"], self.disk.forbidden
        self.disk.guard([(0, start, "what lies before the boot partition"), (start + size, self.disk.size, "what lies after the boot partition")])
        try:
            for at, new in sorted(sectors.items()):
                self.disk.pwrite(start + at, new)
            self.disk.sync_drop()
        finally:
            self.disk.guard(guard)

    def settle(self):
        """The mark of a repair goes, once the disk says again which slot is in use and what ran last."""
        if self.torn:
            now = FatCheck(self._esp, self.gpt[ESP]["len"], "the disk's boot partition")
            self._write_boot_partition(dict(now.table_sector(copy, 0, now.fats[copy], True) for copy in (0, 1)))
            self.torn = False

    def begin(self):
        """The disk changes from here on: first the repair of its boot partition, then what a power cut took away from
        its boot menu."""
        if self.repair:
            self.repair.begin(self._write_boot_partition, "the boot partition")
            self.repair, self.fat = None, Fat(self.disk.vol(self.gpt[ESP]["start"]), self.fat.tmp, fd=self.disk.fd)
        WRITING.append(True)
        self.fat.part = self._esp, self.gpt[ESP]["len"], self._write_boot_partition
        self.fat.stay = {x for n, named in self.others.items() for x in ("/loader/entries/" + n.lower(), *named)}
        if self.lost_default:
            self.fat.write(LOADER_CONF, loader_with(self.loader or OUR_LOADERS[0], self.default).encode("utf-8", "surrogateescape"))
            self.disk.sync_drop()

    def save_progress(self, text):
        """The progress file, on the disk. Another one is never replaced at once: until the new one is there, either the
        old one or a copy of the new one is valid."""
        data = (text + f"check {hashlib.sha256(text.encode()).hexdigest()}\n").encode()
        if self.fat.exists(STATE) and self.fat.read(STATE) != data:
            self.fat.write(STATE_NEW, data)
            self.disk.sync_drop()
        self.fat.write(STATE, data)
        self.disk.sync_drop()
        self.settle()
        if self.fat.exists(STATE_NEW):               # the update flushes before it writes its next file
            self.fat.delete(STATE_NEW)

    def end_progress(self):
        self.settle()                                # an update that is only finished writes no progress file
        for name in (STATE_NEW, STATE):
            if self.fat.exists(name):
                self.fat.delete(name)
                self.disk.sync_drop()

    def facts(self):
        prev = {self.slot_of[n] for n in self.entries if n.startswith(PREV)} - {None}
        # During a retry, current and build come from the progress file. The
        # menu may already have switched, and self.default may be a proposed repair.
        slots = [f"current slot {self.current} ({self.default})"]
        build_label = "google build"
        if self.resume:
            slots = [f"slot before update {self.current}",
                     f"boot menu default {self.menu_default or 'unknown'} (slot {self.slot_of.get(self.menu_default) or 'unknown'})"]
            build_label = "google build before update"
        return [f"disk {self.disk.path}", f"model {self.model}", *slots,
                f"previous slot on the menu: {','.join(sorted(prev)) or 'none'}",
                *([f"entries that are not ours, and stay: {', '.join(map(FatCheck.shown, sorted(self.others)))}"] if self.others else []),
                f"{build_label} {self.build} ({self.fingerprint})",
                f"avb key sha256 {self.key}", f"super metadata copies consistent: {self.lp.consistent}",
                "update in progress: " + (shared_menu_problem(self) or self.resume or
                                          ("unknown, its progress file is damaged" if self.progress_damaged else "no")),
                *(["NOTE: an update is refused now: " + self.refusal] if self.refusal else []),
                *(["NOTE: " + self.older()] if self.older() else []), *self.boot_partition()]

    def boot_partition(self, then="the next update repairs it. Nothing was written now"):
        """What a repair of the boot partition would do, in plain words"""
        if self.fatcheck is None:
            return []
        return damage(self.fatcheck, "boot partition", then)


# ------------------------------------------------------------------ plan and apply

def shared_menu_problem(inst):
    # A matching shared source is not enough once either entry may have switched.
    if inst.resume and inst.shared_digest and any(inst.slot_of.get(n) != inst.current for n in REQUIRED_ENTRIES):
        return ("shared update cannot safely resume this late menu phase. "
                f"Keep {STATE} and check the boot menu and installed version. Do not repeat the update.")
    return None


def check(inst, rel, mode):
    """Every reason to refuse; nothing is written here."""
    problem = shared_menu_problem(inst)
    if problem:
        raise Refuse(problem)
    for name, p in rel.layout.items():
        q = inst.gpt.get(name)
        if q is None:
            raise Refuse(f"the disk has no {name}; this release needs a fresh install")
        same = (q["n"], q["type"]) == (p["n"], p["type"]) and (name == "userdata" or (q["start"], q["len"]) == (p["start"], p["len"]))
        if not same:
            raise Refuse(f"partition {name} differs between the disk and the release; this release needs a fresh install")
    if set(inst.gpt) != set(rel.layout):
        raise Refuse("the disk has partitions the release does not have; this release needs a fresh install")
    if rel.model != inst.model:
        raise Refuse(f"the release is for {rel.model}, the disk holds Googlebook for {inst.model}")
    if rel.key != inst.key:
        raise Refuse("the release is signed with another AVB key than the installed system. Build the update with the "
                     "same work directory (its base/keys/vbmeta.pem); otherwise only a fresh install works (data lost)")
    for k in SELECT:
        if bc_get(rel.bc, k) != inst.select[k]:
            raise Refuse(f"the release changes {k}; the lock screen and keystore keys would stop working")
    if rel.build < inst.build:
        raise Refuse(f"the release has an older Google build ({rel.build}) than the disk ({inst.build}); "
                     "going back needs a fresh install" + (". The last update here has not finished: run the same update again"
                                                           if inst.progress or inst.progress_damaged else ""))
    ran = inst.ran_last()                            # Android may have upgraded /data for it
    if ran is None and not ANY_BUILD:
        raise Refuse(f"slot {inst.target} is damaged. It may have run last, and its Google build cannot be read. An older release may "
                     "not start with your data. If you know that this one is not older, run the update again with --allow-build-change. "
                     "If it is older after all, only a fresh install helps then, and your data is lost")
    if ran is not None and rel.build < ran:
        raise Refuse(f"the release has an older Google build ({rel.build}) than " + (
            f"the unfinished update ({ran}), which may have been started already. Finish that one first: run the same update again" if inst.resume else
            f"the version that ran last ({ran}). That one is damaged, but it may have changed your data already; use a release "
            f"with Google build {ran} or newer"))
    keep = {p["name"] for p in inst.lp.parts if not p["name"].endswith("_" + inst.target)}
    sizes = {f"{b}_{inst.target}": sum(n for _, n in p["extents"]) * SECTOR for b, p in rel.dyn.items()}
    for b, p in rel.dyn.items():
        if inst.lp.part(f"{b}_{inst.target}") is None and inst.lp.part(f"{b}_{inst.current}") is None:
            raise Refuse(f"the release has a new dynamic partition {b}; this release needs a fresh install")
    gi = inst.lp.groups.index(f"google_dynamic_partitions_{inst.target}") if f"google_dynamic_partitions_{inst.target}" in inst.lp.groups else None
    if gi is None:
        raise Refuse("super has no group for the target slot")
    if sum(sizes.values()) > inst.lp.group_max[gi] and inst.lp.group_max[gi]:
        raise Refuse("the release's partitions are larger than the slot's group in super")
    ext = allocate(inst.lp, sizes, keep)
    return dict(sizes=sizes, extents=ext, group=gi)


def menu_phase(inst):
    """How far an unfinished update got with the boot menu: "" (not begun), "part", or "all": every entry and the default
    start the new slot, only the records are missing. That slot was complete on the disk before its first entry. A default
    that is somebody else's says nothing about it"""
    menu = {n: s for n, s in inst.slot_of.items() if not n.startswith(PREV)}
    if not inst.resume or inst.target not in menu.values():
        return ""
    return "all" if set(menu) >= {*REQUIRED_ENTRIES, *[inst.default] * (not inst.theirs)} and set(menu.values()) == {inst.target} else "part"


def differs(inst, rel, bf):
    """The first thing in the target slot that is not what this update writes there; "" when it is all there already"""
    t, disk = inst.target, inst.disk
    for name, p in rel.dyn.items():
        q = inst.lp.part(f"{name}_{t}") or dict(extents=[])
        size, have = (sum(n for _, n in x["extents"]) * SECTOR for x in (p, q))
        new = extent_reader(rel.super_rd, [(a * SECTOR, n * SECTOR) for a, n in p["extents"]])
        old = extent_reader(disk.pread, [(inst.super["start"] + a * SECTOR, n * SECTOR) for a, n in q["extents"]])
        if size != have or any(new(o, min(4 * MIB, size - o)) != old(o, min(4 * MIB, size - o)) for o in range(0, size, 4 * MIB)):
            return f"{name}_{t}"
    for name in SLOT_PHYS:
        at = inst.gpt[f"{name}_{t}"]["start"]
        for b in rel.read_phys(f"{name}_a"):
            if disk.pread(at, len(b)) != b:
                return f"{name}_{t}"
            at += len(b)
    if not inst.lp.consistent:
        return "the super metadata"
    return next((path for path, data in bf["files"].items() if not inst.fat.exists(path) or inst.fat.read(path) != data), "")


def after_a_stop(inst, rel, mode, tmp):
    """(what is on the disk, whole, before) for an update that comes after one that stopped once it had begun to change
    the boot menu; the new slot may have been started since.
    The same release, and all of it is there: whole, only the rest of the menu is missing.
    Another one, and the default entry starts the new slot, which is proved complete: then that is the slot in use, and
    this update goes into the older one. before: the stopped update, whose record is still missing.
    The progress file was lost, and the slot in use holds this very release: the same, as if the file were still there.
    Else the release would be written once more, over the previous version."""
    if not inst.resume and (inst.torn or inst.progress_damaged):
        was = copy.copy(inst)
        was.current, was.target, was.resume = inst.target, inst.current, inst.current
        try:
            check(was, rel, mode)
            if menu_phase(was) and not differs(was, rel, boot_files(was, rel, mode, tmp)):
                return was, True, None
        except Refuse:
            pass
    if inst.shared_digest or not menu_phase(inst):  # shared updates have their own retry check
        return inst, False, None
    try:
        check(inst, rel, mode)
        if not differs(inst, rel, boot_files(inst, rel, mode, tmp)):
            return inst, True, None
    except Refuse:                                   # the checks after this say why, for the slot that they are about
        pass
    if inst.slot_of.get(inst.default) == inst.target and not inst.unproved(inst.target):
        return Installed(inst.disk, tmp, done=True), False, inst
    return inst, False, None


def check_mode(inst, mode):
    """The caller's word against the running version's entries: those of a stick keep the internal disk's driver from
    starting, those of an internal disk do not. The wrong mode would make a disk that does not find itself."""
    for n, e in inst.entries.items():
        if inst.slot_of[n] == inst.current and ("stick" if LIFT in e["options"].split() else "nvme") != mode:
            raise Refuse("the installed system is on a stick, not an internal disk" if mode == "nvme" else
                         "the installed system is on an internal disk, not a stick")


def left_over(inst, rel):
    """/kernel.efi and /initrd.img, as far as they are a fresh image's. An update that stopped may have removed their entries
    already. Any other system can use these names, so what is in them decides: our initrd names its slot, and our kernel lies
    beside it, or is the one of a slot or of this release."""
    out = set()
    try:
        out = {"/initrd.img"} if bc_get(split_initrd(inst.fat.read("/initrd.img"))[1], "androidboot.slot_suffix") in ("_a", "_b") else out
    except (Refuse, RuntimeError):
        pass
    if inst.fat.exists("/kernel.efi"):
        kernel, slots = inst.fat.read("/kernel.efi"), [inst.gpt[f"boot_{s}"]["start"] + 4096 for s in "ab"]
        if out or kernel == rel.kernel or any(inst.disk.pread(at, len(kernel)) == kernel for at in slots):
            out.add("/kernel.efi")
    return out


def by_hand(device, names, there):
    """The commands that save entries of the boot menu and take them off it. Saved beside the folder and not in a home folder,
    which is lost with the power on a Linux that runs from a stick. there: what the partition has, in small letters"""
    out, quote = [], lambda x: shlex.quote(x) if x.isprintable() else "$'" + FatCheck.shown(x).replace("'", "\\'") + "'"
    for n in sorted(names):
        old, new = f"/mnt/loader/entries/{n}", next(f"/mnt/{n}.saved{k or ''}" for k in range(99) if f"/{n}.saved{k or ''}".lower() not in there)
        out.append(f"sudo cp {quote(old)} {quote(new)} && sudo rm {quote(old)}")
    return "\n".join("    " + x for x in [f"sudo mount {quote(device)} /mnt", *out, "sudo umount /mnt"])


def names_stop(others, names, where, commands):
    """One of our own entry names that starts something else, or that has a boot counter: it is theirs, and we have to write that
    name. With a counter both would be the same entry for the boot loader, and it could start the other one"""
    same = {n for n in others if without_counter(n) in names}
    if same:
        raise Refuse(f"on {where}, {' and '.join(sorted(map(FatCheck.shown, same)))} has the name of one of our own boot entries, but no release or update wrote it like that "
                     "(a counter such as +3 does not belong to the name). The updater "
                     f"does not replace what you made. Save it and take it off the menu with these commands:\n{commands(same)}\nThen run this again. "
                     "After it you can put it back under a name of its own")


def files_stop(hit, where, commands, source=ENTRIES[0]):
    """An entry that is not ours stays, and so does every file that it starts. When this update has to replace one of those, or
    the slot that it starts, it cannot go on: whoever made the entry decides. hit: {name: what it starts of that}"""
    if hit:
        them, one = "it" if len(hit) == 1 else "them", len(hit) == 1
        raise Refuse(f"on {where}, {' and '.join(sorted(map(FatCheck.shown, hit)))} {'is' if one else 'are'} not ours, but {'starts' if one else 'start'} "
                     f"{' and '.join(sorted(set().union(*hit.values())))}, which this update replaces. The updater does not delete what you made. Save {them} and "
                     f"take {them} off the menu with these commands:\n{commands(hit)}\nThen run the update again. After it, make {them} anew from {source}")


def disk_stop(inst, names, writes=()):
    """names: the entries that will be written, writes: the files that will be written or removed. Everything that Fat.stay
    would stop in the middle is found here, before the first write."""
    dev, where = inst.disk.path, "the boot menu of this disk"
    commands = lambda x: by_hand(f"{dev}{'p' if dev[-1].isdigit() else ''}{inst.gpt[ESP]['n']}", x, inst.there)
    names_stop(inst.others, names, where, commands)
    hit = {n: {*map(FatCheck.shown, x & {*writes}), *[f"the system in slot {inst.target}"] * (inst.target in inst.their_slots[n])} for n, x in inst.others.items()} if writes else {}
    files_stop({n: x for n, x in hit.items() if x}, where, commands)


def stick_stop(sb, update=True):
    """The same for the installer stick, whose copies of both versions are written anew: here no copy can stay"""
    where, commands = "the boot menu of the installer stick", lambda x: by_hand(sb.dev, x, {p.lower() for p in (*sb.check.files, *sb.check.folders)})
    names_stop(sb.others, STICK_ENTRIES, where, commands)
    hit = {n: {*map(FatCheck.shown, filter(STICK_BOOT_FILE.fullmatch, x))} for n, x in sb.others.items()} if update else {}
    files_stop({n: x for n, x in hit.items() if x}, where, commands, "gbos-nvme.conf")


def previous_now(inst, rel):
    """One line for each entry that is not ours and starts the version that runs now, which an update makes the previous one"""
    return [f"{FatCheck.shown(n)}, which is not ours, starts the previous version from now on"
            + (", which may not start with your data any more: this release has a newer Google build" if rel.build != inst.build else "")
            + ". The next update has to replace that version, and stops until you have deleted this entry"
            for n in sorted(inst.others) if inst.current in inst.their_slots[n]]


def boot_files(inst, rel, mode, tmp, preview=False, preview_tmp=None):
    """The target slot's ESP files and entries, the running slot's entries as prev-<entry>, and whether the ESP has
    room for both slots' files (otherwise the previous version cannot stay on this disk's menu)."""
    t, c = inst.target, inst.current
    bc = bc_set(rel.bc, "androidboot.slot_suffix", "_" + t)
    bc = bc_set(bc, "androidboot.boot_part_uuid", inst.gpt["boot_a"]["guid"])
    raw = os.path.join(tmp, "ramdisk.cpio")
    if preview:
        if preview_tmp is None:
            initrd = preview_ramdisk_compress(preview_ramdisk_plain(rel.ramdisk)) + bc_blob(bc)
        else:
            initrd = preview_ramdisk_compress(preview_ramdisk_plain(rel.ramdisk, preview_tmp), preview_tmp) + bc_blob(bc)
    else:
        with open(raw, "wb") as f:
            f.write(ramdisk_plain(rel.ramdisk))
        initrd = run(["lz4", "-l", "-12", "--favor-decSpeed", "-c", raw]) + bc_blob(bc)
    ks = hashlib.sha256(rel.kernel).hexdigest()
    running = {n: e for n, e in inst.entries.items() if inst.slot_of.get(n) == c}
    kernel_path = None
    for p in sorted({e["linux"] for e in running.values()}):   # the running slot's kernel, when it is the same
        if hashlib.sha256(inst.fat.read(p)).hexdigest() == ks:
            kernel_path = p
            break
    files = {f"/gbos/{t}/initrd.img": initrd}
    if kernel_path is None:
        kernel_path = f"/gbos/{t}/kernel.efi"
        files[kernel_path] = rel.kernel
    entries = {}
    for n, e in rel.entries.items():
        opts = lift(e["options"]) if mode == "nvme" else e["options"]
        entries[n] = entry_text(e["title"], kernel_path, [f"/gbos/{t}/initrd.img"], opts)
    loader = OUR_LOADERS[0] if mode == "nvme" else rel.loader
    first, new, kept = next((v for _, v in loader_default(loader)), ENTRIES[0]), {k: x for _, k, x in loader_lines(loader)}, []
    if inst.loader and inst.loader not in OUR_LOADERS:       # somebody changed it, or it is from an image with other settings: only the default does
        loader = loader_with(inst.loader, first)
        kept = [FatCheck.shown(x.strip()) + (f" (the release has {k} {new[k]})" if k in new else "") for x, k, value in loader_lines(loader) if k not in ("", "default") and value != new.get(k)]
    prev = {}
    for n in ENTRIES:
        e = running.get(n)
        if e is not None and n in rel.entries:
            prev[PREV + n] = entry_text(e["title"] + PREV_TITLE, e["linux"], e["initrd"], e["options"])
    # running-slot entries the release no longer has (the plain lapis.conf of releases before v0.2): off the menu
    stale = sorted(n for n in running if not n.startswith(PREV) and n not in rel.entries)
    keep_files = {x for e in running.values() for x in [e["linux"], *e["initrd"]]}
    drop_files = {x for n, e in inst.entries.items() if inst.slot_of.get(n) != c for x in [e["linux"], *e["initrd"]]}
    # leftovers of an unfinished update
    drop_files |= left_over(inst, rel) | {f"/gbos/{t}/{f}" for f in inst.fat.ls(f"/gbos/{t}") if f in SLOT_FILES}
    drop_files -= keep_files | inst.reserved
    if inst.reserved & set(files):
        raise Refuse(f"the updater's own boot entry uses a file of slot {t}, which this update writes")
    free, cl = inst.fat.free()
    rup = lambda n: -(-n // cl) * cl
    reclaim = sum(rup(len(inst.fat.read(x))) for x in drop_files if inst.fat.exists(x))
    need = sum(rup(len(v)) for v in files.values()) + rup(4096) * (len(entries) + len(prev) + 4)
    fits = free + reclaim >= need + 4 * cl
    if os.environ.get("GBOS_UPDATE_TEST") and os.environ.get("GBOS_UPDATE_TEST_NO_PREV_ROOM"):
        fits = False                                 # test hook: as if the ESP had no room for the previous version
    # without room for a previous version: can the new files still be written before the old ones are removed?
    new_first = free + reclaim >= sum(rup(len(v)) for v in files.values()) + rup(4096) * (len(entries) + 4) + 4 * cl
    old_files = set() if fits else keep_files - inst.reserved - set(files) - {kernel_path}     # as in apply()
    disk_stop(inst, {*entries, *prev}, {*files, f"/gbos/{t}/release.txt", *[f"/gbos/{c}/release.txt"] * inst.done, *(x for x in drop_files | old_files if inst.fat.exists(x))})
    # the same, step by step as apply() does it, and with the folders: some of it comes before anything is removed
    menu, most, away = "/loader/entries/", 4096 + len(inst.loader), lambda names: [(x, None) for x in sorted(names)]
    steps = [(LOADER_CONF, most)] * inst.lost_default + [(f"/gbos/{c}/release.txt", most)] * inst.done
    steps += [(STATE_NEW, most)] * inst.fat.exists(STATE) + [(STATE, most), (STATE_NEW, None)]
    steps += away(menu + n for n, s in inst.slot_of.items() if s != c) + away(drop_files)
    steps += [] if fits else away(menu + n for n in running if n.startswith(PREV)) + away(old_files if not new_first else ())
    steps += [(x, len(v)) for x, v in files.items()] + [(f"/gbos/{t}/release.txt", most)]
    steps += [(menu + n, len(x.encode())) for n, x in prev.items() if fits] + away(menu + n for n in stale)
    steps += [(menu + n, len(x.encode())) for n, x in entries.items()] + [(LOADER_CONF, len(loader.encode("utf-8", "surrogateescape")))]
    wanted, low = rehearse(inst.layout, steps)
    low -= 0 if inst.resume or inst.done else 16     # should it stop halfway, the next run has two progress files for a moment
    if low < 0:
        raise Refuse(f"the boot partition has too little free room for this update: {free // 1024} KiB are free, and at one moment "
                     f"{-(low * cl // 1024)} KiB more are needed. Remove files of your own from the partition {ESP}, then run the update again")
    return dict(files=files, entries=entries, prev=prev, stale=stale, loader=loader, starts=first, kept=kept, drop=sorted(drop_files), keep=sorted(keep_files - inst.reserved), wanted=wanted,
                fits=fits, new_first=new_first, free=free, reclaim=reclaim, need=need, cluster=cl, kernel=rel.kernel,
                initrd=initrd, running=running)


def plan_text(inst, rel, chk, bf):
    t = inst.target
    lines = [f"release: {rel.ident}, google build {rel.build}, model {rel.model}",
             f"update: slot {t} gets the release; slot {inst.current} (running) stays as it is",
             "super: " + ", ".join(f"{n} {s // MIB} MiB" for n, s in sorted(chk["sizes"].items())),
             "slot partitions: " + ", ".join(f"{p}_{t}" for p in SLOT_PHYS),
             f"boot files: {', '.join(bf['files'])} ({'kernel shared with the running slot' if len(bf['files']) == 1 else 'new kernel'})",
             "previous version kept on this disk's boot menu: " + ("yes" if bf["fits"] and bf["prev"] else
             "NO (the ESP has no room for both)" if bf["prev"] else "NO (the running version's boot files are gone)")
             + f" (free {bf['free'] // 1024} KiB, reclaimed {bf['reclaim'] // 1024} KiB, needed {bf['need'] // 1024} KiB)"
             + ("" if bf["fits"] else "; the new boot files are written " + ("before the old ones are removed" if bf["new_first"]
                else "only after the old ones are removed (the disk's own menu cannot start either version until the update finishes)")),
             "never written: " + ", ".join(NEVER) + ", the partition table, every other partition"]
    lines += [f"boot partition: the folder {FatCheck.shown(x or '/')} is full and gets longer by {(n - inst.layout['long'].get(x, 1)) * bf['cluster']} bytes; there is room for it"
              for x, n in sorted(bf["wanted"].items())]
    for name, named in sorted(inst.others.items()):
        starts = ", ".join(sorted(FatCheck.shown(x) for x in named if inst.fat.exists(x)))
        lines.append(f"stays on the boot menu: {FatCheck.shown(name)}, which is not ours" + (f", and what it starts: {starts}" if starts else ""))
    lines += ["NOTE: " + x for x in previous_now(inst, rel)]
    if inst.their_default:
        lines.append(f"NOTE: the boot menu starts {bf['starts']} by default after this update. {LOADER_CONF} says now: {inst.their_default}")
    elif inst.default in ENTRIES and inst.default != bf["starts"]:
        lines.append(f"NOTE: the boot menu starts {bf['starts']} by default after this update, no longer {inst.default}")
    if bf["kept"]:
        lines.append(f"NOTE: these lines of {LOADER_CONF} stay as they are: {', '.join(bf['kept'])}")
    if inst.older():
        lines.append("NOTE: " + inst.older())
    if rel.build != inst.build:
        lines.append(f"NOTE: new Google build {inst.build} -> {rel.build}. Once the new version has started, Android has"
                     " upgraded /data; the previous version may then not start with it")
    return lines


def write_stream(disk, ranges, chunks):
    """Write a stream of byte chunks across [(byte offset, length)] ranges; returns the SHA-256 of what was written."""
    h = hashlib.sha256()
    ri, roff = 0, 0
    try:
        iterator = iter(chunks)
    except Refuse as e:
        raise Failed(f"release source refused during write: {e}") from e
    while True:
        try:
            b = next(iterator)
        except StopIteration:
            break
        except Refuse as e:
            raise Failed(f"release source refused during write: {e}") from e
        h.update(b)
        mv = memoryview(b)
        while mv:
            if ri >= len(ranges):
                raise Failed("more data than room")
            off, ln = ranges[ri]
            n = min(len(mv), ln - roff)
            disk.pwrite(off + roff, mv[:n])
            mv, roff = mv[n:], roff + n
            if roff == ln:
                ri, roff = ri + 1, 0
    return h.hexdigest()


def readback(disk, ranges, total):
    h = hashlib.sha256()
    left = total
    for off, ln in ranges:
        n = min(ln, left)
        for o in range(0, n, 16 << 20):
            h.update(disk.pread(off + o, min(16 << 20, n - o)))
        left -= n
    return h.hexdigest()


def step(name):
    say(f"ok   {name}")
    if FAIL_AT and FAIL_AT == name.split(":")[0]:
        raise Failed(f"test hook: stopped after {name}")


def guard_ranges(inst):
    """Byte ranges an update never writes: the partition table areas and every partition except super, the ESP
    (written through mtools only) and the target slot's partitions."""
    g = inst.gpt
    first = min(p["start"] for p in g.values())
    last = max(p["start"] + p["len"] for p in g.values())
    out = [(0, first, "the partition table"), (last, inst.disk.size, "the backup partition table")]
    allowed = {"super"} | {f"{p}_{inst.target}" for p in SLOT_PHYS}
    out += [(p["start"], p["start"] + p["len"], name) for name, p in g.items() if name not in allowed]
    # inside super: the running slot's extents
    for q in inst.lp.parts:
        if not q["name"].endswith("_" + inst.target):
            out += [(inst.super["start"] + a * SECTOR, inst.super["start"] + (a + n) * SECTOR, q["name"]) for a, n in q["extents"]]
    return out


def stick_entries(sb):
    """{name: (entry or None, slot or None)} of the installer stick's internal-disk entries (STICK_ENTRIES); the slot
    comes from the androidboot.slot_suffix in the bootconfig of the initrd the entry starts."""
    out = {}
    for n in sb.ls("/loader/entries"):
        if n not in STICK_ENTRIES:
            continue
        try:
            e = entry_parse(sb.read("/loader/entries/" + n).decode())
        except (Refuse, RuntimeError, UnicodeDecodeError):
            out[n] = (None, None)
            continue
        try:
            _, bc = split_initrd(sb.read(e["initrd"][-1]))
            out[n] = (e, bc_get(bc, "androidboot.slot_suffix").lstrip("_") if sb.exists(e["linux"]) else None)
        except (Refuse, RuntimeError):
            out[n] = (e, None)
    return out


def stick_source(sb, inst, c, whole):
    """Where the stick's copy of the running slot c comes from: the internal disk's own running quiet entry (what slot
    c really holds; a copy on the stick may be older, after an update from another stick), or, when its files are
    gone (a rerun after a stop inside the --without-fallback window), the stick's entry for slot c that the first
    attempt wrote. Returns (entry, on_stick); refuses before anything is written when there is neither."""
    if whole and not inst.progress:                  # stopped at the last step: only the stick still says which entry it was
        e, s = stick_entries(sb).get("gbos-nvme-prev.conf", (None, None))
        d = inst.entries.get(PREV + REQUIRED_ENTRIES[0])
        if s == c and d and [sb.read(x) for x in (e["linux"], *e["initrd"])] == [inst.fat.exists(x) and inst.fat.read(x) for x in (d["linux"], *d["initrd"])]:
            return e, True
    for n in (inst.first_default, PREV + inst.first_default):     # the second one when the first starts slot t already, or is lost
        if inst.slot_of.get(n) == c:
            return inst.entries[n], False
    ents = stick_entries(sb)
    for n in ("gbos-nvme.conf", "gbos-nvme-prev.conf"):
        e, s = ents.get(n, (None, None))
        if e is not None and s == c:
            return e, True
    raise Refuse(f"the boot files of the version in slot {c}, which ran before the update, are on neither the internal disk "
                 "nor this installer stick. If another stick was used when the update stopped, start from that one. Otherwise finish the "
                 "update from another Linux, without a stick: gbos-update.py apply DISK --rdev MAJ:MIN --image IMAGE --mode nvme "
                 "--without-fallback. `lsblk -dno MAJ:MIN,SIZE,SERIAL DISK` shows the two numbers and which disk it is. "
                 "Your data stays, and this disk starts again once that is done")


def stick_copy(sb, inst, src, on_stick, c):
    """{path on the stick: data} of the copy of slot c under /gbos-nvme/<c>/ (src's files, read from where they are)"""
    read = sb.read if on_stick else inst.fat.read
    return {f"/gbos-nvme/{c}/{os.path.basename(x)}": read(x) for x in [src["linux"], *src["initrd"]]}


def stick_files(sb, t):
    """The files that an earlier update put into the stick's folder of slot t. A release.txt there is not ours."""
    return [x for x in (f"/gbos-nvme/{t}/{f}" for f in sb.ls(f"/gbos-nvme/{t}")) if STICK_BOOT_FILE.fullmatch(x)]


def stick_needs(sb, bf, t, copy):
    """Room on the stick's boot partition for the copy of the running slot (what is not there yet), and after it for the
    target slot's new files, whose old ones are removed in between. A file that is replaced gives its own room first:
    a stopped update leaves some that are not whole."""
    free, cl = sb.free()
    rup = lambda n: -(-n // cl) * cl
    copy_c = 0
    for y, d in copy.items():
        old = sb.read(y) if sb.exists(y) else b""
        copy_c += rup(len(d)) - rup(len(old)) if old != d else 0
    reclaim = sum(rup(len(sb.read(x))) for x in stick_files(sb, t))
    return min(free, free + reclaim - rup(len(bf["kernel"])) - rup(len(bf["initrd"]))) >= copy_c + 16 * cl


def stick_steps(sb, bf, t, c, copy):
    """What stick_prepare() and stick_menu() do to the names on the stick, for rehearse()"""
    menu, d = "/loader/entries/", f"/gbos-nvme/{t}/"
    return [*((y, len(x)) for y, x in copy.items()), (menu + "gbos-nvme-prev.conf", 4096), (menu + "gbos-nvme.conf", 4096),
            *((menu + n, None) for n, (_, s) in stick_entries(sb).items() if n not in ("gbos-nvme.conf", "gbos-nvme-prev.conf") and s != c),
            *((x, None) for x in stick_files(sb, t)), (d + "kernel.efi", len(bf["kernel"])), (d + "initrd.img", len(bf["initrd"])), (menu + "gbos-nvme-debug.conf", 4096)]


def stick_prepare(sb, t, c, src, copy):
    """Before any slot is written: the stick's 'Googlebook (internal disk)' and '(previous version)' entries start the
    running slot c from the stick's copy under /gbos-nvme/<c>/, and nothing there points at the target slot t (its
    entries and files are removed). Runs again unchanged after a stop at any later step: the stick's entries then
    start slot c again until the rerun has written slot t."""
    for y, data in copy.items():
        if not sb.exists(y) or sb.read(y) != data:
            sb.write(y, data)
    linux = f"/gbos-nvme/{c}/{os.path.basename(src['linux'])}"
    initrd = [f"/gbos-nvme/{c}/{os.path.basename(x)}" for x in src["initrd"]]
    sb.write("/loader/entries/gbos-nvme-prev.conf",
             entry_text("Googlebook (internal disk, previous version)", linux, initrd, src["options"]).encode())
    sb.write("/loader/entries/gbos-nvme.conf", entry_text("Googlebook (internal disk)", linux, initrd, src["options"]).encode())
    for n, (e, s) in stick_entries(sb).items():
        if n not in ("gbos-nvme.conf", "gbos-nvme-prev.conf") and s != c:
            sb.delete("/loader/entries/" + n)      # e.g. the serial-debug entry of slot t (rewritten at the stick step)
    for x in stick_files(sb, t):
        sb.delete(x)
    sb.sync_drop()
    left = stick_entries(sb)
    if (any(s != c for _, s in left.values()) or left.get("gbos-nvme.conf", (None, None))[1] != c
            or left.get("gbos-nvme-prev.conf", (None, None))[1] != c):
        raise Failed("the installer stick still points at the slot being written")


def stick_menu(sb, bf, t, c):
    """After the target slot is written and read back: the stick's 'Googlebook (internal disk)' entries start slot t
    from /gbos-nvme/<t>/; 'previous version' (written by stick_prepare) keeps starting slot c; files no entry uses any
    more are removed. Idempotent."""
    kp, ip = f"/gbos-nvme/{t}/kernel.efi", f"/gbos-nvme/{t}/initrd.img"
    sb.write(kp, bf["kernel"])
    sb.write(ip, bf["initrd"])
    for n, src, title in (("gbos-nvme.conf", "lapis-quiet.conf", "Googlebook (internal disk)"),
                          ("gbos-nvme-debug.conf", "lapis-debug.conf", "Googlebook (internal disk) serial-debug")):
        e = entry_parse(bf["entries"][src])
        sb.write("/loader/entries/" + n, entry_text(title, kp, [ip], e["options"]).encode())
    sb.sync_drop()
    ents = stick_entries(sb)
    if ents.get("gbos-nvme-prev.conf", (None, None))[1] != c or ents["gbos-nvme.conf"][1] != t:
        raise Failed("the installer stick's menu is not as written")
    used = {x for e, _ in ents.values() if e is not None for x in [e["linux"], *e["initrd"]]}
    for sub in ("", "/a", "/b"):
        for f in sb.ls("/gbos-nvme" + sub):
            x = f"/gbos-nvme{sub}/{f}"
            if STICK_BOOT_FILE.fullmatch(x) and x not in used:
                sb.delete(x)
    sb.sync_drop()


class Stick(Fat):
    """The installer stick's boot partition, held O_EXCL (nothing can mount it while mtools writes it) and checked as the
    disk's own is. Damaged, it is read from a repaired copy until begin(). It has to be repaired like the disk: when the disk
    has room for one version only, the stick may hold the only one that starts, and only an update from it can finish."""
    def __init__(self, stick_boot, tmp):
        dev, _, off = stick_boot.partition("@@")
        self.dev, self.off = os.path.realpath(dev), int(off or 0)     # a link could lead to another stick later
        super().__init__(f"{self.dev}@@{self.off}" if self.off else self.dev, tmp)
        if stat.S_ISBLK(os.stat(self.dev).st_mode):
            try:
                fd = os.open(self.dev, os.O_RDONLY | os.O_EXCL | os.O_CLOEXEC)
            except OSError as e:
                raise Refuse(f"the stick's boot partition {self.dev} is mounted or in use ({e.strerror})")
            self.blkfd = fd
        else:
            fd = os.open(self.dev, os.O_RDONLY | os.O_CLOEXEC)
        HOLD.append(fd)
        self.held = fd
        self.check = c = FatCheck(lambda o, n: os.pread(fd, n, self.off + o), os.lseek(fd, 0, os.SEEK_END) - self.off,
                                  "the installer stick's boot partition", stick=True)
        self.others, _ = not_ours(c, STICK_ENTRIES, STICK_BOOT_FILE)
        there = {x.lower() for x in c.files}
        for path in STICK_OWN if c.problems else ():     # a wiped folder looks like an empty one
            if path not in there:
                raise Refuse(f"{c.what} is damaged, and {path}, which the stick itself needs, is not there. {c.help}")
        # the mark of a repair says nothing here (the disk says which slot is in use), so the repair takes it away itself
        steps = (c.repair() if c.problems else []) + ([c.left_clean()] if c.problems or c.marked else [])
        self.repair = Repair(c, steps, os.path.join(tmp, "stick-boot-partition.img")) if steps else None
        if self.repair:
            self.spec = self.repair.fat.spec

    def begin(self):
        """The stick changes from here on"""
        if self.repair:
            self.repair.begin(self.write_sectors, "the installer stick's boot partition")
            self.repair, self.spec = None, f"{self.dev}@@{self.off}" if self.off else self.dev
        self.part = lambda o, n: os.pread(self.held, n, self.off + o), self.check.length, self.write_sectors
        self.stay = {x for n, named in self.others.items() for x in ("/loader/entries/" + n.lower(), *named)}

    def write_sectors(self, sectors):
        """{place in the partition: bytes}, then a flush"""
        fd = os.open(self.dev, os.O_RDWR | os.O_CLOEXEC)
        try:
            if any(getattr(os.fstat(fd), x) != getattr(os.fstat(self.held), x) for x in ("st_dev", "st_ino", "st_rdev")):
                raise Failed(f"{self.dev} is not the installer stick any more")
            for at, new in sorted(sectors.items()):
                if not 0 <= at <= self.check.length - len(new) or os.pwrite(fd, new, self.off + at) != len(new):
                    raise Failed("the installer stick's boot partition cannot be written")
            os.fsync(fd)
        finally:
            os.close(fd)
        self.sync_drop()


class SharedBlockOperation:
    """Own block-preview resources and bind one already-observed target.

    This association prevents accidental mixing of operations; trusted source,
    device confirmation and topology observations belong to its caller.
    """
    def __init__(self, disk, release, binding, tmp, device_identity, check_target):
        self._closed = False
        self._snapshots = []
        if (type(disk) is not Disk or type(release) is not SharedRelease or type(binding) is not SharedBinding
                or getattr(binding, '_closed', True) or getattr(binding, 'release', None) is not release
                or not disk.blk or not disk.write or not callable(check_target)
                or not isinstance(device_identity, str) or not re.fullmatch('[0-9a-f]{64}', device_identity)):
            raise Refuse('invalid shared block operation')
        st = os.fstat(disk.fd)
        if not stat.S_ISBLK(st.st_mode):
            raise Refuse('shared block target is not a block device')
        self.disk, self.release, self.binding, self.tmp = disk, release, binding, tmp
        self.device_identity, self.check_target = device_identity, check_target
        self._fd = disk.fd
        self._signature = (st.st_dev, st.st_ino, st.st_rdev, disk.size)
        try:
            self.snapshot = PreviewMetadataSnapshot(disk, tmp, sealed_esp=True)
            self._snapshots.append(self.snapshot)
            self.inst = Installed(disk, tmp, preview=True, snapshot=self.snapshot, preview_tmp=tmp)
        except BaseException:
            self.close()
            raise

    def verify(self, disk, release, binding):
        if (self._closed or disk is not self.disk or release is not self.release or binding is not self.binding
                or disk.fd != self._fd or getattr(binding, '_closed', True)
                or getattr(binding, 'release', None) is not release or not disk.blk or not disk.write):
            raise Refuse('shared block operation is closed or does not match')
        st = os.fstat(disk.fd)
        if (not stat.S_ISBLK(st.st_mode) or
                (st.st_dev, st.st_ino, st.st_rdev, disk.size) != self._signature or
                os.lseek(disk.fd, 0, os.SEEK_END) != disk.size):
            raise Refuse('shared block target changed')
        self.check_target()

    def before_write(self):
        self.verify(self.disk, self.release, self.binding)
        self.snapshot.verify_unchanged(self.disk)
        self.check_target()

    def writable_fat(self):
        self.verify(self.disk, self.release, self.binding)
        esp = self.inst.gpt[ESP]
        return BoundedMutableFat(self.disk.vol(esp['start']), self.tmp, self.disk.fd)

    def installed_after(self):
        self.verify(self.disk, self.release, self.binding)
        snapshot = PreviewMetadataSnapshot(self.disk, self.tmp, sealed_esp=True)
        self._snapshots.append(snapshot)
        installed = Installed(self.disk, self.tmp, preview=True, snapshot=snapshot, preview_tmp=self.tmp)
        self.verify(self.disk, self.release, self.binding)
        return installed

    def close(self):
        if self._closed:
            return
        self._closed = True
        while self._snapshots:
            self._snapshots.pop().close()


def write_slot(disk, inst, rel, chk, bf):
    """The target slot: its old boot entries and files go, then its partitions and the super metadata are written."""
    t, c = inst.target, inst.current
    orig = {q["name"]: list(q["extents"]) for q in inst.lp.parts}
    for n, s in list(inst.slot_of.items()):
        if s != c:                                   # the old previous version (slot t) or broken entries
            inst.fat.delete("/loader/entries/" + n)
    disk.sync_drop()                                 # nothing starts slot t any more before its files and partitions change
    for x in bf["drop"]:
        inst.fat.delete(x)
    if any(inst.slot_of.get(n) == t for n in inst.fat.ls("/loader/entries")):
        raise Failed("an entry of the disk's menu still starts the slot being written")
    step(f"removed: the boot entries and files of slot {t}")
    lp = inst.lp
    for b, p in rel.dyn.items():
        name = f"{b}_{t}"
        ext = chk["extents"][name]
        ranges = [(inst.super["start"] + a * SECTOR, n * SECTOR) for a, n in ext]
        src = [(a * SECTOR, n * SECTOR) for a, n in p["extents"]]

        def chunks(src=src):
            for off, ln in src:
                for o in range(0, ln, 16 << 20):
                    yield rel.super_rd(off + o, min(16 << 20, ln - o))
        want = write_stream(disk, ranges, chunks())
        disk.sync_drop()
        if readback(disk, ranges, chk["sizes"][name]) != want:
            raise Failed(f"{name} reads back different")
        q = lp.part(name)
        if q is None:
            lp.parts.append(dict(name=name, attrs=p["attrs"], group=chk["group"], extents=ext))
        else:
            q.update(attrs=p["attrs"], group=chk["group"], extents=ext)
    for q in lp.parts:                                   # target-slot partitions the release no longer has
        if q["name"].endswith("_" + t) and q["name"][:-2] not in rel.dyn:
            q["extents"] = []
    step(f"dynamic: partitions of slot {t} written and read back")
    for ph in SLOT_PHYS:
        d = inst.gpt[f"{ph}_{t}"]
        if rel.layout[f"{ph}_a"]["len"] != d["len"]:
            raise Failed(f"{ph}_{t} is not the size of the release's {ph}_a")
        want = write_stream(disk, [(d["start"], d["len"])], rel.read_phys(f"{ph}_a"))
        disk.sync_drop()
        if disk.sha(d["start"], d["len"]) != want:
            raise Failed(f"{ph}_{t} reads back different")
    step(f"physical: slot partitions of slot {t} written and read back")
    blob = lp.serialize()
    LP.parse(blob + bytes(lp.mx - len(blob)))
    disk.guard([g for g in disk.forbidden if not (inst.super["start"] <= g[0] < inst.super["start"] + inst.super["len"] and g[2] != "super")]
               + [(inst.super["start"] + lp.first * SECTOR, inst.super["start"] + inst.super["len"], "super data")])
    for off in lp.slot_offsets():
        disk.pwrite(inst.super["start"] + off, blob)
        disk.sync_drop()
        if disk.pread(inst.super["start"] + off, len(blob)) != blob:
            raise Failed("LP metadata reads back different")
    new = LP.read(lambda o, n: disk.pread(inst.super["start"] + o, n), inst.super["len"])
    if not new.consistent:
        raise Failed("LP metadata copies differ after the write")
    for q in new.parts:
        if not q["name"].endswith("_" + t) and q["extents"] != orig.get(q["name"]):
            raise Failed(f"LP metadata changed {q['name']} of the running slot")
    step("metadata: super metadata written (all copies) and read back")


def apply(disk, rel, mode, without_fallback, stick_boot, tmp, shared_binding=None, *, pre_write_check=None,
          block_operation=None):
    if isinstance(rel, SharedRelease) and shared_binding is None:
        raise Refuse('shared release requires a live catalog binding')
    if block_operation is not None and shared_binding is None:
        raise Refuse('shared block operation requires a live catalog binding')
    if shared_binding is not None:
        if type(shared_binding) is not SharedBinding:
            raise Refuse('shared update requires a live catalog binding')
        st = os.fstat(disk.fd)
        if (not disk.write or mode not in ('stick', 'nvme') or without_fallback or stick_boot is not None):
            raise Refuse('shared update only supports bounded synthetic regular files with fallback')
        if disk.blk:
            if type(block_operation) is not SharedBlockOperation or not stat.S_ISBLK(st.st_mode):
                raise Refuse('shared update only supports bounded synthetic regular files with fallback without a block operation')
            block_operation.verify(disk, rel, shared_binding)
        elif (block_operation is not None or not stat.S_ISREG(st.st_mode) or disk.size > 128 * MIB):
            raise Refuse('shared update only supports bounded synthetic regular files with fallback')
        source = SharedBinding.verify(shared_binding, rel, disk)
        if block_operation is None:
            validate_preview_layout(disk, gpt_read(disk))
            preview_resource_limits(disk, gpt_read(disk))
    inst = (block_operation.inst if block_operation is not None else
            Installed(disk, tmp, preview=True) if shared_binding is not None else Installed(disk, tmp))
    if inst.shared_digest and shared_binding is None:
        raise Refuse('shared update requires matching shared binding')
    if shared_binding is not None:
        if inst.resume and not inst.shared_digest:
            raise Refuse('shared update cannot resume unmarked legacy state')
        binding_digest = shared_identity(disk, inst, source, mode, without_fallback,
                                         block_operation.device_identity if block_operation is not None else None)
        if inst.resume and inst.shared_digest != binding_digest:
            raise Refuse('shared update identity differs from saved state')
    whole, before = False, None
    if shared_binding is None:
        inst, whole, before = after_a_stop(inst, rel, mode, tmp)
    chk = check(inst, rel, mode)
    bf = boot_files(inst, rel, mode, tmp, preview=True, preview_tmp=tmp) if shared_binding is not None else \
        boot_files(inst, rel, mode, tmp)
    odd = inst.boot_partition("this update repairs it first")
    for l in (odd if len(odd) > 1 else []) + plan_text(inst, rel, chk, bf):
        say("     " + l)
    OLDER[:] = [x for x in [inst.older()] if x]
    sb = Stick(stick_boot, tmp) if stick_boot else None
    if sb is not None:
        STICK.append(True)
        odd = damage(sb.check, "installer stick's boot partition", "this update repairs it first")
        for l in odd if len(odd) > 1 else []:
            say("     " + l)
    t, c = inst.target, inst.current
    if sb is not None:
        stick_stop(sb)
        stick_src, on_stick = stick_source(sb, inst, c, whole)
        copy = stick_copy(sb, inst, stick_src, on_stick, c)
        if not stick_needs(sb, bf, t, copy):
            raise Refuse("the installer stick's boot partition has no room for the internal disk's boot files")
    if not bf["fits"] and (bf["prev"] or bf["running"]) and not without_fallback and sb is None:
        raise Refuse("the ESP has no room to keep the previous version; run again with --without-fallback "
                     "(if the update stops, inspect the disk before retrying) or update from the installer stick")
    if shared_binding is not None and (not bf['fits'] or not bf['prev']):
        raise Refuse('shared update requires previous boot fallback')
    disk.guard(guard_ranges(inst))
    # Recheck an observed target after expensive source/boot preflight. This is
    # a discrete observation; the held fd, not this check, prevents redirection.
    if pre_write_check is not None:
        pre_write_check()
    if block_operation is not None:
        block_operation.before_write()
        inst.fat = block_operation.writable_fat()
    # ---- from here on the disk changes. First the state file: a rerun finishes this slot, never the running one.
    inst.begin()
    if inst.resume and not whole and not any(s == c and inst.fat.exists(inst.entries[n]["linux"]) for n, s in inst.slot_of.items()):
        # a rerun after a stop inside the window or later: the old boot files are gone already and slot t is written
        # again, so the disk's own menu cannot start any version until this run has switched it
        WINDOW.append(sb is not None)
    if before is not None:                           # the update before this one is finished: its record first
        inst.fat.write(f"/gbos/{c}/release.txt", f"google build {inst.build}\n{inst.fingerprint}\n{before.progress['release']}\n".encode())   # save_progress flushes it
    if shared_binding is None:
        more = f"default {inst.first_default}\nto {rel.build}\nran {inst.ran_last() or rel.build}\n" + "".join(f"{k} {hashlib.sha256(bf[k]).hexdigest()}\n" for k in ("initrd", "kernel"))
        inst.save_progress(inst.state_text(rel.ident) + more)    # on the disk before anything else changes
    elif not inst.resume:
        state = inst.state_text(rel.ident) + f'shared-version 1\nshared-digest {binding_digest}\n'
        inst.fat.write(STATE, state.encode())
        disk.sync_drop()
        if inst.fat.read(STATE) != state.encode():
            raise Failed('shared update state readback failed')
        step('sharedstate: synced and verified shared update state')
    make_room(inst.fat, bf["wanted"])                # as long as every old entry is there
    if sb is not None:
        sb.begin()
        make_room(sb, rehearse(sb.check.layout(), stick_steps(sb, bf, t, c, copy))[0])
        stick_prepare(sb, t, c, stick_src, copy)
        step(f"stickprep: the installer stick starts slot {c} only, from its own copy")
    if not whole:
        write_slot(disk, inst, rel, chk, bf)
    new_refs = {x for txt in bf["entries"].values() for en in [entry_parse(txt)] for x in [en["linux"], *en["initrd"]]}
    old_files = [x for x in bf["keep"] if x not in bf["files"] and x not in new_refs]   # e.g. a shared kernel stays
    if whole:
        say(f"     slot {t} is complete already: only the rest of the boot menu is missing")
    elif not bf["fits"]:
        for n, s in list(inst.slot_of.items()):
            if s == c and n.startswith(PREV):
                inst.fat.delete("/loader/entries/" + n)
        if not bf["new_first"]:
            # the ESP cannot hold the old and the new boot files together: from here until the menu is switched, the
            # disk's own menu cannot start either version (a rerun finishes it; the installer stick still starts one)
            WINDOW.append(sb is not None)
            for x in old_files:
                inst.fat.delete(x)
        # always between removing a file and writing another: a cut must not bring back a folder entry whose place is used again
        disk.sync_drop()
        if not bf["new_first"]:
            say("     the ESP holds one version only: the old boot files are removed before the new ones are written")
            step(f"oldremoved: the old boot files of slot {c} removed")
    for x, data in bf["files"].items():
        inst.fat.write(x, data)
    step(f"bootfiles: boot files of slot {t} written and read back")
    record = f"google build {rel.build}\n{rel.fingerprint}\n{rel.ident}\n".encode()
    if sb is not None:
        inst.fat.write(f"/gbos/{t}/release.txt", record)     # the stick may start slot t before the disk's own menu does
        disk.sync_drop()
        stick_menu(sb, bf, t, c)
        step("stick: the installer stick's menu for the internal disk")
    if bf["fits"]:
        for n, text in bf["prev"].items():
            inst.fat.write("/loader/entries/" + n, text.encode())
    for n in bf["stale"]:
        inst.fat.delete("/loader/entries/" + n)
    disk.sync_drop()                                 # slot t is complete on the disk before an entry starts it
    for n, text in bf["entries"].items():
        inst.fat.write("/loader/entries/" + n, text.encode())
        disk.sync_drop()                             # one at a time: the others start a complete version meanwhile
        if shared_binding is not None:
            step('sharedmenu-' + n + ': wrote new boot entry')
    inst.fat.write(LOADER_CONF, bf["loader"].encode("utf-8", "surrogateescape"))
    if shared_binding is not None:
        step('sharedmenu-loader: wrote boot default')
    disk.sync_drop()                                 # the new menu is on the disk before the old boot files and the state file go
    WINDOW.clear()                                   # the menu starts the new slot now
    if not bf["fits"] and bf["new_first"]:
        for x in old_files:                          # nothing on the menu uses them any more
            inst.fat.delete(x)
        disk.sync_drop()
        say("     the ESP holds one version only: the old boot files were removed after the switch")
    inst.fat.write(f"/gbos/{t}/release.txt", record)
    if block_operation is not None:
        block_operation.verify(disk, rel, shared_binding)
    disk.sync_drop()                                 # the release record is on the disk before the state file goes
    inst.end_progress()
    step(f"switched: the boot menu starts slot {t}")
    done = block_operation.installed_after() if block_operation is not None else Installed(disk, tmp)
    if done.current != t or done.resume:
        raise Failed("the boot menu does not start the new slot")
    if bf["fits"] and bf["prev"] and not any(n.startswith(PREV) and done.slot_of.get(n) == c for n in done.entries):
        raise Failed("the previous version is not on the boot menu")
    if any(done.slot_of.get(n) is None for n in done.entries):
        raise Failed("an entry of the boot menu starts files that are not there")
    say(f"UPDATE OK: slot {t} holds google build {rel.build} and starts by default"
        + (f"; '{rel.entries['lapis-quiet.conf']['title']}{PREV_TITLE}' starts slot {c}" if bf["fits"] and bf["prev"] else ""))
    for x in previous_now(inst, rel):
        say("NOTE: " + x)
    if inst.their_default:
        say(f"NOTE: the boot menu starts {bf['starts']} by default now. For your own default put back in {LOADER_CONF} on the partition {ESP}: {inst.their_default}")
    elif inst.default in ENTRIES and inst.default != bf["starts"]:
        say(f"NOTE: the boot menu starts {bf['starts']} by default now, no longer {inst.default}")


def slot_build(fat, e):
    rd, _ = split_initrd(fat.read(e["initrd"][-1]))
    return build_id(ramdisk_prop(rd, "ro.bootimage.build.fingerprint"))


def rollback(disk, tmp, stick_boot=None, allow_build_change=False, *, pre_write_check=None):
    inst = Installed(disk, tmp, what="rollback")
    if inst.resume:
        raise Refuse(shared_menu_problem(inst) or "an update stopped halfway; finish it first (run the update again)")
    prev = {n[len(PREV):]: n for n in inst.entries if n.startswith(PREV)}
    if "lapis-quiet.conf" not in prev or inst.slot_of.get(prev["lapis-quiet.conf"]) != inst.target:
        raise Refuse("there is no previous version on this disk's boot menu")
    if any(inst.slot_of.get(n) != inst.current for n in REQUIRED_ENTRIES):      # it could not be kept as "previous version"
        raise Refuse("an entry of this disk's boot menu is damaged or lost, so there would be no way back. To start the previous version "
                     "once, choose it in the boot menu. An update writes all entries again, and replaces the previous version")
    why = inst.unproved(inst.target)
    if why:
        raise Refuse(f"the previous version is damaged ({why})")
    pb = slot_build(inst.fat, inst.entries[prev["lapis-quiet.conf"]])
    if pb != inst.build and not allow_build_change:
        raise Refuse(f"the previous version has Google build {pb}, the running one {inst.build}: once the newer build has "
                     "started, Android has upgraded /data and the older one may not start with it. Run again with "
                     "--allow-build-change to switch anyway")
    sb = Stick(stick_boot, tmp) if stick_boot else None
    if sb is not None:
        stick_stop(sb, update=False)
    sents = stick_entries(sb) if sb is not None else {}
    if sb is not None and (sents.get("gbos-nvme.conf", (None, None))[1] != inst.current
                           or sents.get("gbos-nvme-prev.conf", (None, None))[1] != inst.target):
        raise Refuse("the installer stick's internal-disk entries do not match this disk's menu")
    for sn, dn in (("gbos-nvme.conf", inst.default), ("gbos-nvme-prev.conf", prev["lapis-quiet.conf"])) if sb is not None else ():
        se, de = sents[sn][0], inst.entries[dn]
        if [sb.read(x) for x in [se["linux"], *se["initrd"]]] != [inst.fat.read(x) for x in [de["linux"], *de["initrd"]]]:
            raise Refuse(f"the installer stick's {sn} starts other boot files than this disk's {dn} (the disk was updated "
                         "from another stick since); roll back without --stick-boot")
    swap = {}
    for n, pn in prev.items():
        e, pe = inst.entries.get(n), inst.entries[pn]
        swap[n] = entry_text(pe["title"][:-len(PREV_TITLE)] if pe["title"].endswith(PREV_TITLE) else pe["title"],
                             pe["linux"], pe["initrd"], pe["options"])
        if e is not None:
            swap[pn] = entry_text(e["title"] + PREV_TITLE, e["linux"], e["initrd"], e["options"])
    disk_stop(inst, swap)
    if pre_write_check is not None:
        pre_write_check()
    inst.begin()
    if sb is not None:
        sb.begin()
        # the stick: 'internal disk' <-> 'previous version'; its serial-debug entry follows the new running slot with
        # the options of this disk's (previous-version) serial-debug entry
        cur, pv = sents["gbos-nvme.conf"][0], sents["gbos-nvme-prev.conf"][0]
        sb.write("/loader/entries/gbos-nvme.conf", entry_text("Googlebook (internal disk)", pv["linux"], pv["initrd"], pv["options"]).encode())
        sb.write("/loader/entries/gbos-nvme-prev.conf", entry_text("Googlebook (internal disk, previous version)",
                                                                   cur["linux"], cur["initrd"], cur["options"]).encode())
        pd = inst.entries.get(prev.get("lapis-debug.conf", ""))
        if pd is not None:
            sb.write("/loader/entries/gbos-nvme-debug.conf", entry_text("Googlebook (internal disk) serial-debug",
                                                                        pv["linux"], pv["initrd"], pd["options"]).encode())
        else:
            sb.delete("/loader/entries/gbos-nvme-debug.conf")
    for n, text in sorted(swap.items(), key=lambda kv: not kv[0].startswith(PREV)):
        inst.fat.write("/loader/entries/" + n, text.encode())
        disk.sync_drop()                             # one at a time: the others start a complete version meanwhile
    inst.settle()
    done = Installed(disk, tmp)
    if done.current != inst.target:
        raise Failed("rollback did not switch the boot menu")
    if sb is not None:
        sb.sync_drop()
        after = stick_entries(sb)
        if after.get("gbos-nvme.conf", (None, None))[1] != inst.target or after.get("gbos-nvme-prev.conf", (None, None))[1] != inst.current:
            raise Failed("the installer stick's menu did not follow the rollback")
    say(f"ROLLBACK OK: slot {done.current} starts by default; slot {inst.current} is the previous version")


# ------------------------------------------------------------------ command line

def main(argv):
    import argparse
    ap = argparse.ArgumentParser(add_help=True)
    ap.add_argument("cmd", choices=("inspect", "plan", "apply", "rollback"))
    ap.add_argument("disk")
    ap.add_argument("--image")
    ap.add_argument("--no-image-sha", action="store_true", help=argparse.SUPPRESS)  # tests only
    ap.add_argument("--pristine")
    ap.add_argument("--super")
    ap.add_argument("--mode", choices=("stick", "nvme"))
    ap.add_argument("--rdev")
    ap.add_argument("--syspath")
    ap.add_argument("--bytes")
    ap.add_argument("--without-fallback", action="store_true")
    ap.add_argument("--stick-boot")
    ap.add_argument("--allow-build-change", action="store_true")
    a = ap.parse_args(argv)
    ANY_BUILD[:] = [True] * a.allow_build_change
    OLDER.clear()
    tmp = tempfile.mkdtemp(prefix="gbos-update-")
    try:
        if a.cmd == "inspect":
            for l in Installed(Disk(a.disk), tmp, what="inspect").facts():
                say(l)
            return 0
        if a.cmd == "rollback":
            disk = Disk(a.disk, write=True, rdev=a.rdev, syspath=a.syspath, nbytes=a.bytes)
            rollback(disk, tmp, a.stick_boot, a.allow_build_change)
            return 0
        if bool(a.image) == bool(a.pristine) or (a.pristine and not a.super):
            raise Refuse("give --image <release.img>, or --pristine <dir> with --super <device>")
        if a.cmd == "apply" and not a.mode:
            raise Refuse("apply needs --mode stick|nvme")
        if a.no_image_sha and not os.environ.get("GBOS_UPDATE_TEST"):
            raise Refuse("--no-image-sha is for tests")
        rel = image_release(a.image, tmp, not a.no_image_sha) if a.image else pristine_release(a.pristine, a.super, tmp)
        if a.cmd == "plan":
            inst, whole, _ = after_a_stop(Installed(Disk(a.disk), tmp), rel, a.mode or "stick", tmp)
            chk = check(inst, rel, a.mode or "stick")
            if whole:
                say(f"slot {inst.target} is complete already: only the rest of the boot menu is missing")
            if a.mode:
                check_mode(inst, a.mode)
            for l in inst.facts() + plan_text(inst, rel, chk, boot_files(inst, rel, a.mode or "stick", tmp)):
                say(l)
            say("PLAN OK (nothing written)")
            return 0
        disk = Disk(a.disk, write=True, rdev=a.rdev, syspath=a.syspath, nbytes=a.bytes)
        check_mode(Installed(disk, tmp), a.mode)
        apply(disk, rel, a.mode, a.without_fallback, a.stick_boot, tmp)
        return 0
    except Exception as e:
        if not WRITING and getattr(e, "errno", None) in (errno.ENOSPC, errno.EDQUOT, errno.EFBIG):
            # until then only tmp is written, and after that it never is
            say(f"REFUSED: no room in {tmp}, where everything is worked out on copies first ({e.strerror}). Set TMPDIR to a folder "
                "with more room, then run this again (nothing was written)")
            return 2
        label = "REFUSED" if isinstance(e, Refuse) else "FAILED"
        known = isinstance(e, (Refuse, Failed, RuntimeError, OSError))
        say(f"{label}: {'' if known else 'this is a fault of the updater itself, please report it: ' + type(e).__name__ + ' '}{e}" + ("" if WRITING else " (nothing was written)"))
        if not WRITING:
            return 2
        if a.cmd == "rollback":
            say("Rollback could not be verified. Check the boot menu with gbos-update.py inspect before retrying.")
            return 1
        if WINDOW:
            say("This disk's own boot menu cannot start Googlebook now."
                + (" Check the installer stick's 'Googlebook (internal disk)' entry." if WINDOW[0] else ""))
        else:
            if OLDER:
                say("Before this update: " + OLDER[0])
            say("The boot menu may have changed." + (" Check the installer stick's menu too." if STICK else ""))
        say("Run gbos-update.py inspect on this disk. Repeat the same update only if 'update in progress' shows a or b."
            " Otherwise check the installed version first. A retry could overwrite the previous version.")
        return 1
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

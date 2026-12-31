#!/usr/bin/env python3
"""Self-test of install/gbos-update.py on small synthetic Googlebook disks (no root, no QEMU, no real disk).

usage: tests/update/selftest.py <empty work dir>
Needs python3, mtools (mformat, mcopy, mdir, mmd, mdel, minfo, mtype), dosfstools (fsck.fat), lz4 and zstd.

A fake release has the real layout in miniature: a GPT with the slot partitions (a and b), super with Android LP
metadata (three metadata slots, groups for a and b, system_b holding "system_other" like the real images), an ESP with
kernel.efi, an initrd ending in a bootconfig, loader.conf and the three entries, a vbmeta with an AVB public key.
Every case checks the result byte for byte; every refusal checks that the disk did not change at all.
"""
import atexit, collections, contextlib, fcntl, hashlib, os, random, resource, re, shlex, shutil, struct, subprocess, sys, tempfile, types, uuid, zlib
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
ENGINE = Path(os.environ.get("GBOS_UPDATE_ENGINE") or ROOT / "install/gbos-update.py")   # tests/update/mutate.py sets it
UPDATE_FILE = os.environ.get("GBOS_UPDATE_FILE")   # or this, a changed gbos_update_file.py: then only its section runs
SECTION = os.environ.get("GBOS_UPDATE_SECTION", "")   # "power-loss" or "cuts": only that section; mutate.py runs the rest without them
CUTS_OF = SECTION.partition("cuts-")[2]              # "cuts-stick", "cuts-disk": only the cuts with the installer stick, or without it (mutate.py)
if CUTS_OF:                                          # "cuts-named": only the checks at one named place, not the many cuts and the random damage
    SECTION = "cuts"
CUTS = int(os.environ.get("GBOS_UPDATE_CUTS", "2"))   # how many cuts between two flushes
W = Path(sys.argv[1]).resolve()
if W.exists() and any(W.iterdir()):
    sys.exit(f"{W} must be empty")
MISSING_MTOOLS = [
    name for name in ("mformat", "mmd", "mcopy", "mdir", "mdel", "minfo", "mtype", "fsck.fat")
    if shutil.which(name) is None
]
if MISSING_MTOOLS:
    sys.exit(
        "needs mtools (package mtools: mformat, mmd, mcopy, mdir, mdel, minfo, mtype) and fsck.fat (package dosfstools); missing: "
        + ", ".join(MISSING_MTOOLS)
    )
W.mkdir(parents=True, exist_ok=True)
atexit.register(shutil.rmtree, W, True)
ENV = dict(os.environ, MTOOLS_SKIP_CHECK="1", GBOS_UPDATE_TEST="1", PYTHONDONTWRITEBYTECODE="1")
MIB = 1 << 20
RESULTS = []
# N1 and N2 have another loader.conf than N. The engine gets that text as it would get one of a new release, in one file for
# this process and for those that run it as a program
_list = 'auto-firmware no\\n",)'
assert ENGINE.read_text().count(_list) == 1
(W / "engine").mkdir()
(W / "engine/gbos-update.py").write_text(ENGINE.read_text().replace(_list, 'auto-firmware no\\n", "default lapis-quiet.conf\\ntimeout 4\\neditor no\\nauto-firmware no\\n")'))
ENGINE = W / "engine/gbos-update.py"


def ok(cond, what):
    RESULTS.append((bool(cond), what))
    print(("PASS " if cond else "FAIL ") + what, flush=True)
    if not cond and os.environ.get("GBOS_UPDATE_FIRST"):         # mutate.py: one failed check is enough
        sys.exit(1)
    return cond


def sh(*cmd, data=None):
    r = subprocess.run(list(map(str, cmd)), input=data, capture_output=True, env=ENV)
    if r.returncode:
        raise RuntimeError(f"{cmd} failed: {r.stderr.decode()[:300]}")
    return r.stdout


def rnd(seed, n):
    return random.Random(seed).randbytes(n)


def finish():
    bad = [w for c, w in RESULTS if not c]
    print(f"{len(RESULTS) - len(bad)}/{len(RESULTS)} passed")
    if bad:
        sys.exit("UPDATE SELFTEST FAILED")
    print("UPDATE SELFTEST OK")
    sys.exit(0)


def drop(*paths):
    for p in paths:
        for f in (Path(p), Path(str(p) + ".sha256"), Path(str(p) + ".x")):
            f.unlink(missing_ok=True)


# ------------------------------------------------------------------ fake release images

LAYOUT = [  # name, MiB (userdata last, at the tail)
    ("EFI-SYSTEM", 8), ("boot_a", 5), ("boot_b", 5), ("init_boot_a", 1), ("init_boot_b", 1), ("vendor_boot_a", 1),
    ("vendor_boot_b", 1), ("vbmeta_a", 1), ("vbmeta_b", 1), ("pvmfw_a", 1), ("pvmfw_b", 1), ("recovery_a", 1),
    ("recovery_b", 1), ("ota_recovery_a", 1), ("ota_recovery_b", 1), ("metadata", 1), ("misc", 1), ("frp_persist", 1),
    ("desktop_security_persist", 1), ("desktop_security_storage", 1), ("super", 40), ("userdata", 6)]
ESP_T = "c12a7328-f81f-11d2-ba4b-00a0c93ec93b"
LIN_T = "0fc63daf-8483-4772-8e79-3d69d8477de4"
VBM_T = "88434509-d9d1-487d-b82c-15ef964cbd4b"
DYN = {"system": 4, "vendor": 2, "product": 2, "system_ext": 1, "system_dlkm": 1, "vendor_dlkm": 1}  # MiB
LIFT = "initcall_blacklist=nvme_init,mei_me_driver_init"
OPTS = "root=/dev/ram0 bootconfig module_blacklist=cros_ec,tpm,spi_intel " + LIFT + " efi=noruntime"


def gpt_bytes(parts, size, disk_guid):
    """protective MBR + primary GPT (first MiB) and backup GPT (last 33 sectors) for parts [(name, first, last, type, guid, attrs)]"""
    ents = bytearray(128 * 128)
    for i, (name, first, last, typ, guid, attrs) in enumerate(parts):
        e = uuid.UUID(typ).bytes_le + uuid.UUID(guid).bytes_le + struct.pack("<QQQ", first, last, attrs) + name.encode("utf-16le").ljust(72, b"\0")
        ents[i * 128:(i + 1) * 128] = e
    ecrc = zlib.crc32(ents)
    last_lba = size // 512 - 1

    def hdr(my, alt, elba):
        h = bytearray(92)
        struct.pack_into("<8sIIIIQQQQ16sQIII", h, 0, b"EFI PART", 0x10000, 92, 0, 0, my, alt, 2048, last_lba - 33,
                         uuid.UUID(disk_guid).bytes_le, elba, 128, 128, ecrc)
        struct.pack_into("<I", h, 16, zlib.crc32(h))
        return bytes(h).ljust(512, b"\0")
    mbr = bytearray(512)
    mbr[446:462] = bytes([0, 0, 2, 0, 0xEE, 0xFF, 0xFF, 0xFF]) + struct.pack("<II", 1, min(last_lba, 0xFFFFFFFF))
    mbr[510:512] = b"\x55\xaa"
    head = bytes(mbr) + hdr(1, last_lba, 2) + bytes(ents)
    tail = bytes(ents) + hdr(last_lba, 1, last_lba - 32)
    return head, tail


def lp_super(size, data_by_part, other, group=None):
    """super with LP metadata (3 slots, groups default/a/b) holding <name>_a for each data_by_part and system_b=other."""
    mx, slots = 65536, 3
    geo = bytearray(52)
    struct.pack_into("<II32sIII", geo, 0, 0x616C4467, 52, bytes(32), mx, slots, 4096)
    geo[8:40] = hashlib.sha256(geo).digest()
    first = 2048
    parts, exts, pos = [], [], first
    order = list(data_by_part.items()) + [("system_b_other", other)]
    for name, data in order:
        nsec = len(data) // 512
        pname = name + "_a" if name != "system_b_other" else "system_b"
        parts.append((pname, pos, nsec, data))
        pos += -(-nsec // 2048) * 2048
    allnames = [n + "_a" for n in data_by_part] + [n + "_b" for n in data_by_part]
    ptab, etab = bytearray(), bytearray()
    for n in allnames:
        got = [p for p in parts if p[0] == n]
        gi = 1 if n.endswith("_a") else 2
        if got:
            ptab += n.encode().ljust(36, b"\0") + struct.pack("<IIII", 1, len(etab) // 24, 1, gi)
            etab += struct.pack("<QIQI", got[0][2], 0, got[0][1], 0)
        else:
            ptab += n.encode().ljust(36, b"\0") + struct.pack("<IIII", 1, len(etab) // 24, 0, gi)
    groups = b"".join(n.encode().ljust(36, b"\0") + struct.pack("<IQ", 0, m) for n, m in
                      (("default", 0), ("google_dynamic_partitions_a", group or size - MIB), ("google_dynamic_partitions_b", group or size - MIB)))
    bdev = struct.pack("<QIIQ", first, MIB, 0, size) + b"super".ljust(36, b"\0") + struct.pack("<I", 0)
    tables = bytes(ptab) + bytes(etab) + groups + bdev
    h = bytearray(256)
    struct.pack_into("<IHHI", h, 0, 0x414C5030, 10, 2, 256)
    struct.pack_into("<I", h, 44, len(tables))
    h[48:80] = hashlib.sha256(tables).digest()
    o = 0
    for at, num, esz in ((80, len(ptab) // 52, 52), (92, len(etab) // 24, 24), (104, 3, 48), (116, 1, 64)):
        struct.pack_into("<III", h, at, o, num, esz)
        o += num * esz
    struct.pack_into("<I", h, 128, 1)
    h[12:44] = hashlib.sha256(h).digest()
    blob = bytes(h) + tables
    sup = bytearray(size)
    sup[4096:4096 + 52] = geo
    sup[8192:8192 + 52] = geo
    base = 12288
    for s in range(slots):
        for off in (base + s * mx, base + slots * mx + s * mx):
            sup[off:off + len(blob)] = blob
    for name, a, nsec, data in parts:
        sup[a * 512:a * 512 + len(data)] = data
    return bytes(sup)


def newc(files):
    out = bytearray()
    for i, (name, data) in enumerate(files + [("TRAILER!!!", b"")]):
        nm = name.encode() + b"\0"
        fields = [i + 1, 0o100644 if data or name != "TRAILER!!!" else 0, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(nm), 0]
        out += b"070701" + b"".join(b"%08X" % v for v in fields) + nm
        out += b"\0" * ((-len(out)) % 4) + data + b"\0" * ((-len(data)) % 4)
    return bytes(out)


def bootconfig(lines):
    bc = ("\n".join(lines) + "\n").encode()
    return bc + struct.pack("<II", len(bc), sum(bc) & 0xFFFFFFFF) + b"#BOOTCONFIG\n"


def avb(key_seed, records):
    pk, desc = rnd("key" + key_seed, 520), b""
    for tag, body in records:
        body += bytes(-len(body) % 8)
        desc += struct.pack(">QQ", tag, len(body)) + body
    aux = desc + pk + bytes(-len(desc + pk) % 64)
    h = bytearray(256)
    h[:4] = b"AVB0"
    struct.pack_into(">II", h, 4, 1, 0)
    struct.pack_into(">QQIQQ", h, 12, 64, len(aux), 5, 0, 64)
    struct.pack_into(">QQ", h, 64, len(desc), len(pk))
    struct.pack_into(">QQ", h, 96, 0, len(desc))
    return bytes(h) + hashlib.sha512(bytes(h) + aux).digest() + aux


def make_release(path, build=16452207, key="k1", vendor="v1", kernel="kern1", model="KANO", keymint="rust_nonsecure",
                 super_mib=40, esp_mib=8, kernel_kib=256, big=None, dyn_extra=0, plain=True, new_dyn=None, group_mib=None, timeout=5, release="0.3.6", default="lapis-quiet.conf", editor="no"):
    def with_tree(data, name):
        """data with its dm-verity hash tree at the end, as in a real partition; its vbmeta record"""
        size, salt = len(data) - 64 * 1024, rnd("salt" + name, 32)
        blocks, levels = data[:size], []
        while len(blocks) > 4096:
            blocks = b"".join(hashlib.sha256(salt + blocks[i:i + 4096]).digest() for i in range(0, len(blocks), 4096))
            blocks += bytes(-len(blocks) % 4096)
            levels.insert(0, blocks)
        tree, root = b"".join(levels), hashlib.sha256(salt + blocks).digest()
        head = struct.pack(">IQQQIIIQQ32sIIII60x", 1, size, size, len(tree), 4096, 4096, 0, 0, 0, b"sha256", len(name), len(salt), 32, 0)
        return (data[:size] + tree).ljust(len(data), b"\0"), (1, head + name.encode() + salt + root)

    def with_hash(data, name):
        salt = rnd("salt" + name, 32)
        return 2, struct.pack(">Q32sIIII60x", len(data), b"sha256", len(name), len(salt), 32, 0) + name.encode() + salt + hashlib.sha256(salt + data).digest()

    lay = [(n, super_mib if n == "super" else esp_mib if n == "EFI-SYSTEM" else m) for n, m in LAYOUT]
    size = (2 + sum(m for _, m in lay)) * MIB
    guids = {n: str(uuid.UUID(bytes=rnd(f"guid{n}", 16), version=4)) for n, _ in lay}
    parts, pos = [], 2048
    for n, m in lay:
        typ = ESP_T if n == "EFI-SYSTEM" else VBM_T if n.startswith("vbmeta") else LIN_T
        parts.append((n, pos, pos + m * 2048 - 1, typ, guids[n], 0x010F000000000000 if n == "vbmeta_b" else 0))
        pos += m * 2048
    head, tail = gpt_bytes(parts, size, str(uuid.UUID(int=7)))
    img = bytearray(size)
    img[:len(head)] = head
    img[-len(tail):] = tail
    start = {n: a * 512 for n, a, *_ in parts}
    for n, m in lay:
        if n in ("EFI-SYSTEM", "super", "userdata", "vbmeta_a"):
            continue
        d = rnd(f"{n}-{vendor if n.endswith('_a') else 'stock'}", m * MIB)
        if n == "boot_a":                            # a boot image of version 4: 4096 bytes head, then the kernel
            k = rnd(kernel, kernel_kib * 1024)
            d = (struct.pack("<8sIII20xI", b"ANDROID!", len(k), 0, 0, 4).ljust(4096, b"\0") + k).ljust(m * MIB, b"\0")
        img[start[n]:start[n] + len(d)] = d
    dyn = {k: rnd(f"{k}-{vendor if k == 'vendor' else 'sys'}", (v + (dyn_extra if k == 'product' else 0)) * MIB) for k, v in DYN.items()}
    if big:
        dyn["product"] = rnd("big", big * MIB)
    if new_dyn:
        dyn[new_dyn] = rnd(new_dyn, MIB)
    dyn, trees = {k: with_tree(v, k)[0] for k, v in dyn.items()}, [with_tree(v, k)[1] for k, v in dyn.items()]
    sizes = dict(lay)
    prop = [x.encode() for x in ("com.android.build.system.fingerprint", f"Android/desktop_system/desktop:17/CL3B.260622.271.R1/{build}:user/release-keys")]
    vb = avb(key, [(0, struct.pack(">QQ", *map(len, prop)) + b"\0".join([*prop, b""]))] + [with_hash(bytes(img[start[n + "_a"]:start[n + "_a"] + sizes[n + "_a"] * MIB // 2]), n)
                   for n in ("boot", "init_boot", "vendor_boot", "pvmfw")] + trees)
    img[start["vbmeta_a"]:start["vbmeta_a"] + len(vb)] = vb
    # the other slot as in Google's image, where nothing is installed: whole, and only for the boot images
    unused = avb("google", [with_hash(bytes(img[start[n + "_b"]:start[n + "_b"] + sizes[n + "_b"] * MIB // 2]), n) for n in ("boot", "init_boot", "vendor_boot", "pvmfw")])
    img[start["vbmeta_b"]:start["vbmeta_b"] + MIB] = unused.ljust(MIB, b"\0")
    sup = lp_super(super_mib * MIB, dyn, rnd("other", 4 * MIB), group_mib * MIB if group_mib else None)
    img[start["super"]:start["super"] + len(sup)] = sup
    # ESP
    esp = W / "esp-build.img"
    esp.unlink(missing_ok=True)
    with open(esp, "wb") as f:
        f.truncate(esp_mib * MIB)
    sh("mformat", "-i", esp, "-v", "ESP", "-F", "-c", 1, "-T", esp_mib * 2048, "-h", 2, "-s", 32, "::")
    fp = f"ASUS/lapis/lapis:17/CL3B.260622.271.R1/{build}:user/release-keys"
    rd = newc([("system/etc/ramdisk/build.prop", f"ro.bootimage.build.fingerprint={fp}\n".encode()),
               ("lib/modules/x.ko", rnd("ko" + vendor, 300 * 1024))])
    bc = bootconfig(["androidboot.hardware=android-desktop", "androidboot.slot_suffix=_a",
                     f"androidboot.boot_part_uuid={guids['boot_a']}", f"androidboot.vbmeta.size={len(vb)}",
                     "androidboot.vbmeta.digest=" + hashlib.sha256(vb).hexdigest(),
                     "androidboot.hypervisor.protected_vm.supported=0",
                     f"androidboot.vendor.apex.com.android.hardware.keymint=com.android.hardware.keymint.{keymint}",
                     "androidboot.vendor.apex.com.android.hardware.gatekeeper=com.android.hardware.gatekeeper.nonsecure",
                     *([f"androidboot.gbos_release={release}"] if release else [])])
    tmp = W / "f"
    tmp.write_bytes(rd + bc); sh("mcopy", "-i", esp, tmp, "::/initrd.img")
    tmp.write_bytes(rnd(kernel, kernel_kib * 1024)); sh("mcopy", "-i", esp, tmp, "::/kernel.efi")
    sh("mmd", "-i", esp, "::/loader"); sh("mmd", "-i", esp, "::/loader/entries"); sh("mmd", "-i", esp, "::/EFI")
    sh("mmd", "-i", esp, "::/EFI/BOOT")
    tmp.write_bytes(rnd("systemd-boot", 5000)); sh("mcopy", "-i", esp, tmp, "::/EFI/BOOT/BOOTX64.EFI")
    tmp.write_text(f"default {default}\ntimeout {timeout}\neditor {editor}\nauto-firmware no\n"); sh("mcopy", "-i", esp, tmp, "::/loader/loader.conf")
    for n, title in (("lapis-quiet.conf", "quiet"), ("lapis-debug.conf", "safe serial-debug"), ("lapis.conf", "plain"))[:3 if plain else 2]:
        tmp.write_bytes(f"title Googlebook {model} {title}\nlinux /kernel.efi\ninitrd /initrd.img\noptions {OPTS} x={title}\n".encode())
        sh("mcopy", "-i", esp, tmp, f"::/loader/entries/{n}")
    e = esp.read_bytes()
    img[start["EFI-SYSTEM"]:start["EFI-SYSTEM"] + len(e)] = e
    Path(path).write_bytes(img)
    Path(str(path) + ".sha256").write_text(hashlib.sha256(img).hexdigest() + f"  {Path(path).name}\n")
    return dict(start=start, guids=guids, dyn=dyn, rd=rd, bc=bc, layout=dict(lay))


def run(*args, env=None):
    r = subprocess.run([sys.executable, str(ENGINE), *map(str, args)], capture_output=True, text=True, env=env or ENV)
    return r.returncode, r.stdout + r.stderr


def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


def esp_read(img, start, path):
    return sh("mtype", "-i", f"{img}@@{start}", "::" + path)


def esp_write(img, path, data):
    (U / "esp-file").write_bytes(data)
    sh("mcopy", "-o", "-i", f"{img}@@{E}", U / "esp-file", "::" + path)


def esp_has(img, start, path):
    return subprocess.run(["mdir", "-b", "-i", f"{img}@@{start}", "::" + path], capture_output=True, env=ENV).returncode == 0


def region(img, off, n):
    with open(img, "rb") as f:
        f.seek(off)
        return f.read(n)


def menu_slots(img, start):
    """{entry name: slot of the initrd it starts, or None} for the menu of a FAT at img@@start"""
    out = {}
    for line in subprocess.run(["mdir", "-b", "-i", f"{img}@@{start}", "::/loader/entries"], capture_output=True, text=True, env=ENV).stdout.splitlines():
        n = line.strip().rstrip("/").split("/")[-1]
        if not n.endswith(".conf"):
            continue
        e = gbu.entry_parse(esp_read(img, start, "/loader/entries/" + n).decode())
        try:
            _, bc = gbu.split_initrd(esp_read(img, start, e["initrd"][-1]))
            out[n] = gbu.bc_get(bc, "androidboot.slot_suffix").lstrip("_")
        except Exception:                   # noqa: BLE001 (a missing or damaged initrd)
            out[n] = None
    return out


def files_of(img, start, name):
    e = gbu.entry_parse(esp_read(img, start, "/loader/entries/" + name).decode())
    return [e["linux"], *e["initrd"]]


eng = {}
spec = __import__("importlib.util").util.spec_from_file_location("gbu", ENGINE)
gbu = __import__("importlib.util").util.module_from_spec(spec)
spec.loader.exec_module(gbu)


class Disk(gbu.Disk):
    """The engine opens one disk and ends; this process opens hundreds, and may have 1024 files"""
    def __del__(self):
        if hasattr(self, "fd"):
            os.close(self.fd)


gbu.Disk = Disk

# ------------------------------------------------------------------ cases
print("== building fake releases", flush=True)
N = W / "n.img"; info_n = make_release(N, vendor="v1", release="0.3.5")
N1 = W / "n1.img"; info_n1 = make_release(N1, vendor="v2", timeout=4)      # N1 and N2 have another loader.conf than N
N2 = W / "n2.img"; info_n2 = make_release(N2, vendor="v3", kernel="kern3", timeout=4, release="0.3.7")
# a signed update file (install/gbos_update_file.py; nothing installed uses it yet) leaves the disk that the release image
# it was made from leaves; everything is refused before the first write. Throwaway keys.
# mutate.py runs either this section (uf- and ue- mutants) or the cases below it (all others).
if UPDATE_FILE or SECTION == "cuts" or not os.environ.get("GBOS_UPDATE_ENGINE"):
    spec = __import__("importlib.util").util.spec_from_file_location("uf", UPDATE_FILE or ROOT / "install/gbos_update_file.py")
    uf = __import__("importlib.util").util.module_from_spec(spec)
    spec.loader.exec_module(uf)
    U = W / "uf"; U.mkdir()
    E = info_n["start"]["EFI-SYSTEM"]
    ukey, upub = uf.keygen(U / "keys")


    def uf_release(img, name):
        (U / name).mkdir()
        return gbu.image_release(str(img), str(U / name), check_sha=False)


    def uf_apply(disk, path, **kw):
        """(installed, message): the update file installed on the disk image; message is why it was refused or failed"""
        read, size = uf.file_reader(path)
        d = gbu.Disk(str(disk), write=True)
        tmp = tempfile.mkdtemp(dir=U)
        gbu.WRITING.clear(); gbu.WINDOW.clear(); gbu.STICK.clear()
        try:
            u = uf.Update(kw.pop("read", read), size, upub)
            u.key = kw.pop("key", u.key)
            uf.install(u, kw.pop("wrap", lambda x: x)(d), gbu, tmp)
            return True, ""
        except (uf.Refuse, gbu.Refuse, gbu.Failed) as e:
            return False, str(e)
        except Exception as e:                                         # a crash is not a refusal: the check below fails on it
            return False, f"crashed: {type(e).__name__}: {e}"


    def esp_files(img):
        """{path: content} of every file on the disk's ESP"""
        names = [l[2:] for l in sh("mdir", "-/", "-b", "-i", f"{img}@@{E}", "::/").decode().splitlines() if not l.endswith("/")]
        return {n: esp_read(img, E, n) for n in names}


    def same_disk(one, two):
        """Every byte outside the ESP is equal and the ESP has the same files (release.txt names its source)."""
        e_end = E + info_n["layout"]["EFI-SYSTEM"] * MIB
        size = os.path.getsize(one)
        fa, fb = esp_files(one), esp_files(two)
        drop_ident = lambda d: {n: b"\n".join(v.split(b"\n")[:2]) if n.endswith("/release.txt") else v for n, v in d.items()}
        return size == os.path.getsize(two) and region(one, 0, E) == region(two, 0, E) \
            and region(one, e_end, size - e_end) == region(two, e_end, size - e_end) and len(fa) > 5 and drop_ident(fa) == drop_ident(fb)


if UPDATE_FILE or not os.environ.get("GBOS_UPDATE_ENGINE"):
    DR, DU = W / "uf-ref.img", W / "uf.img"
    shutil.copy(N, DR)
    rc, out = run("apply", DR, "--image", N1, "--mode", "stick")
    rel_n, rel_n1 = uf_release(N, "n"), uf_release(N1, "n1")
    N7, N8 = W / "uf-n7.img", W / "uf-n8.img"
    make_release(N7, vendor="v1", release="0.3.7"); make_release(N8, vendor="v2", release="0.3.8")
    rel_n7, rel_n8 = uf_release(N7, "n7"), uf_release(N8, "n8")
    full, delta = U / "full.upd", U / "delta.upd"
    uf.write_update(rel_n1, ukey, full, gbu, b"engine")
    uf.write_update(rel_n1, ukey, delta, gbu, b"engine", against=rel_n)
    for name, path in (("full", full), ("delta", delta)):
        shutil.copy(N, DU)
        ok(not same_disk(DR, DU), f"update file ({name}): the disk differs before the update")
        rel_u, why = uf_apply(DU, path)
        ok(rc == 0 and rel_u and same_disk(DR, DU), f"update file ({name}): the same disk as an update from the image {why}")
    print(f"     full {full.stat().st_size} bytes, delta {delta.stat().st_size} bytes")
    ok(delta.stat().st_size < full.stat().st_size / 2, "update file: the delta leaves out what the running slot has")
    ok(uf.installed_release(gbu.Installed(gbu.Disk(str(DU)), tempfile.mkdtemp(dir=U)), gbu) == "0.3.6", "update file: the installed release is known")

    # back into slot a; an older release is refused
    next_u = U / "next.upd"
    uf.write_update(rel_n7, ukey, next_u, gbu, b"engine", against=rel_n1)
    rel_u, why = uf_apply(DU, next_u)
    ok(rel_u and menu_slots(DU, E).get("lapis-quiet.conf") == "a", f"update file: a second delta goes into slot a, read from slot b {why}")
    before = hashlib.sha256(DU.read_bytes()).hexdigest()
    rel_u, why = uf_apply(DU, full)
    ok(not rel_u and "older than this system" in why and hashlib.sha256(DU.read_bytes()).hexdigest() == before, f"update file: an older project release is refused, nothing written: {why}")

    # refused before the first write
    shutil.copy(N, DU)
    before = hashlib.sha256(DU.read_bytes()).hexdigest()
    blob = bytearray(delta.read_bytes())
    at = [c[3] for c in uf.Update(*uf.file_reader(delta), upub).manifest.items["phys", "init_boot"]["chunks"]]
    blob[at[0]] ^= 1                                               # not a file of the ESP: those are read before any write anyway
    (U / "bad.upd").write_bytes(blob)
    other = U / "other.upd"
    uf.write_update(rel_n1, ukey, other, gbu, b"engine", against=rel_n1)


    def inconsistent(name, omit=None, build=0, release="0.3.6"):
        """An update file with a good signature that does not fit together: an item left out, another Google build or release."""
        real, path, bc = uf.items_of, U / f"{name}.upd", rel_n1.bc
        rel_n1.bc = gbu.bc_set(bc, uf.RELEASE_KEY, release)
        uf.items_of = lambda *a: [i for i in real(*a) if i[:2] != omit]
        rel_n1.build += build
        try:
            uf.write_update(rel_n1, ukey, path, gbu, b"engine")
        finally:
            uf.items_of = real
            rel_n1.build -= build
            rel_n1.bc = bc
        return path


    for name, path, kw, want in (("a damaged slot partition", U / "bad.upd", {}, "is damaged"),
                                 ("a delta for another running system", other, {}, "the running system differs"),
                                 ("a file without a partition", inconsistent("nopart", ("dyn", "product")), {}, "do not match"),
                                 ("a file without a slot partition", inconsistent("nophys", ("phys", "pvmfw")), {}, "do not match"),
                                 ("a file without super metadata", inconsistent("nohead", ("head", "super")), {}, "no super metadata"),
                                 ("a file without a kernel", inconsistent("nokernel", ("esp", "/kernel.efi")), {}, "has no /kernel.efi"),
                                 ("a file whose content is another build", inconsistent("build", build=1), {}, "than its manifest says"),
                                 ("a file whose content is another release", inconsistent("release", release="0.3.7"), {}, "than its manifest says")):
        rel_u, why = uf_apply(DU, path, **kw)
        ok(not rel_u and want in why and hashlib.sha256(DU.read_bytes()).hexdigest() == before, f"update file: {name} is refused, nothing written: {why}")

    # the file changes after the first check: the update stops, the old version still starts, a rerun finishes it
    raw, reads = delta.read_bytes(), []


    def changing(off, n):
        b = raw[off:off + n]
        if off >= len(raw) // 2:
            reads.append(off)
            if reads.count(off) > 1 and gbu.WRITING:
                return bytes([b[0] ^ 1]) + b[1:]
        return b


    rel_u, why = uf_apply(DU, delta, read=changing)
    ok(not rel_u and "refused during write" in why and "is damaged" in why and gbu.WRITING and menu_slots(DU, E).get("lapis-quiet.conf") == "a", f"update file: a change after the check stops the update, slot a still starts: {why}")
    rel_u, why = uf_apply(DU, delta)
    ok(rel_u and same_disk(DR, DU), f"update file: the rerun finishes it {why}")

    # the running slot changes after the first check
    class Changing:
        """A disk whose running slot reads differently once the update writes."""
        def __init__(self, d):
            self.__dict__["d"] = d

        def __getattr__(self, name):
            return getattr(self.d, name)

        def pread(self, off, n):
            b = self.d.pread(off, n)
            return bytes([b[0] ^ 1]) + b[1:] if gbu.WRITING and n == uf.CHUNK and off == system_a else b


    system_a = info_n["start"]["super"] + gbu.LP.read(lambda o, n: region(N, info_n["start"]["super"] + o, n), 40 * MIB).part("system_a")["extents"][0][0] * 512
    shutil.copy(N, DU)
    rel_u, why = uf_apply(DU, delta, wrap=Changing)
    ok(not rel_u and "the running system differs" in why and "refused during write" in why and menu_slots(DU, E).get("lapis-quiet.conf") == "a",
       f"update file: a change of the running slot after the check stops the update: {why}")

    # an allocator that hands out the running slot's place: the guard stops the write
    shutil.copy(N, DU)
    real, was = gbu.allocate, region(DU, info_n["start"]["super"], 40 * MIB)
    gbu.allocate = lambda lp, sizes, keep: real(lp, sizes, keep) | {"vendor_b": lp.part("vendor_a")["extents"]}
    rel_u, why = uf_apply(DU, full)
    gbu.allocate = real
    vendor_a = gbu.LP.read(lambda o, n: was[o:o + n], 40 * MIB).part("vendor_a")["extents"][0][0] * 512
    ok(not rel_u and gbu.WRITING and "vendor_a" in why and region(DU, info_n["start"]["super"] + vendor_a, 2 * MIB) == was[vendor_a:vendor_a + 2 * MIB],
       f"update file: a write into the running slot is stopped: {why}")

    # other keys and layouts, through a file with a good signature
    for name, args, want in (("another AVB key", dict(key="k2"), "another AVB key"), ("another partition layout", dict(super_mib=48), "differs between"),
                             ("another KeyMint selection", dict(keymint="other"), "lock screen")):
        img, path = W / "uf-other.img", U / "uf-other.upd"
        make_release(img, vendor="v2", **args)
        uf.write_update(uf_release(img, name.replace(" ", "-")), ukey, path, gbu, b"engine")
        shutil.copy(N, DU)
        rel_u, why = uf_apply(DU, path)
        ok(not rel_u and want in why and hashlib.sha256(DU.read_bytes()).hexdigest() == before, f"update file: {name} is refused, nothing written: {why}")
        drop(img); path.unlink()
    rel_u, why = uf_apply(DU, full, key=rel_n.key)
    ok(not rel_u and "is the AVB key" in why and hashlib.sha256(DU.read_bytes()).hexdigest() == before, f"update file: the AVB key as update key is refused: {why}")

    # a disk with 0.3.6 in slot b; which release is installed
    D6 = W / "uf-036.img"
    shutil.copy(N, D6)
    ok(uf_apply(D6, full)[0], "update file: 0.3.6 installed in slot b")


    initrd = esp_read(D6, E, "/gbos/b/initrd.img")
    rd, bc = gbu.split_initrd(initrd)
    line = b"androidboot.gbos_release=0.3.6"
    for name, new, want in (("without a release", bc.replace(line + b"\n", b""), "update it from the installer stick once"),
                            ("with two releases", bc + line + b"\n", "update it from the installer stick once"),
                            ("with a malformed release", bc.replace(line, line[:-2]), "not X.Y.Z"),
                            ("of a newer release", bc.replace(line, line[:-1] + b"9"), "older than this system (0.3.9)")):
        shutil.copy(D6, DU); esp_write(DU, "/gbos/b/initrd.img", rd + gbu.bc_blob(new))
        was = hashlib.sha256(DU.read_bytes()).hexdigest()
        rel_u, why = uf_apply(DU, next_u)
        ok(not rel_u and want in why and hashlib.sha256(DU.read_bytes()).hexdigest() == was, f"update file: a system {name} is refused, nothing written: {why}")
    shutil.copy(D6, DU); esp_has(DU, E, "/gbos/a") or sh("mmd", "-i", f"{DU}@@{E}", "::/gbos/a"); esp_write(DU, "/gbos/a/initrd.img", rd + gbu.bc_blob(bc.replace(line, line[:-1] + b"5")))
    esp_write(DU, "/loader/entries/lapis-debug.conf", esp_read(DU, E, "/loader/entries/lapis-debug.conf").replace(b"/gbos/b/initrd.img", b"/gbos/a/initrd.img"))
    rel_u, why = uf_apply(DU, next_u)
    ok(not rel_u and "which release is installed" in why, f"update file: two releases on the menu for one slot are refused: {why}")
    old_system = W / "uf-old.img"
    make_release(old_system, vendor="v1", release=None)                  # an install from before the images carried it
    shutil.copy(old_system, DU)
    rel_u, why = uf_apply(DU, full)
    rc, out = run("apply", DU, "--image", N1, "--mode", "stick")
    second = uf_apply(DU, next_u)
    ok(not rel_u and "from the installer stick once" in why and rc == 0 and second[0], f"update file: an older install needs one update from the stick, then files work {second[1]}")
    drop(old_system)

    # from a release whose system_b was left empty: both updates give the disk that the image updates give, also after a stop
    NE, R1, R2 = W / "uf-empty.img", W / "uf-ref1.img", W / "uf-ref2.img"
    shutil.copy(N, NE)
    a, n = gbu.LP.read(lambda o, n: region(N, info_n["start"]["super"] + o, n), 40 * MIB).part("system_b")["extents"][0]
    with open(NE, "r+b") as f:
        f.seek(info_n["start"]["super"] + a * 512); f.write(bytes(n * 512))
    shutil.copy(NE, R1)
    rc, out = run("apply", R1, "--image", N1, "--mode", "stick")
    shutil.copy(R1, R2)
    rc2, out = run("apply", R2, "--image", N7, "--mode", "stick")
    ok(rc == rc2 == 0 and not same_disk(NE, N), "empty system_b: the reference disks, updated from the images")
    for name, path in (("full", full), ("delta", delta)):
        shutil.copy(NE, DU)
        gbu.FAIL_AT = "dynamic"
        rel_u, why = uf_apply(DU, path)
        gbu.FAIL_AT = ""
        ok(not rel_u and "test hook" in why and menu_slots(DU, E).get("lapis-quiet.conf") == "a", f"empty system_b ({name}): after a stopped first update slot a still starts")
        first, whole = uf_apply(DU, path), same_disk(R1, DU)
        second = uf_apply(DU, next_u)
        ok(first[0] and whole and second[0] and same_disk(R2, DU), f"empty system_b ({name}): the same disk as from the images after the first and the second update {first[1]}{second[1]}")
    drop(NE, R1, R2)

    # the end of an update: what is flushed when, and a stop before each write
    def traced(disk, path, stop=None):
        """(message, log): install with every real write, delete and flush logged; it stops before the first one named stop."""
        log, real = [], (gbu.Fat.replace, gbu.Fat.delete, gbu.Disk.sync_drop, gbu.write_stream)

        def note(name):
            if name == stop:
                raise gbu.Failed("stopped by the test")
            log.append(name)
        gbu.Fat.replace = lambda self, p, data: (note("write " + p), real[0](self, p, data))[1]
        gbu.Fat.delete = lambda self, p: (note("delete " + p), real[1](self, p))[1]
        gbu.Disk.sync_drop = lambda self: (note("flush"), real[2](self))[1]
        gbu.write_stream = lambda *a: (note("slot data"), real[3](*a))[1]
        try:
            return uf_apply(disk, path)[1], log
        finally:
            gbu.Fat.replace, gbu.Fat.delete, gbu.Disk.sync_drop, gbu.write_stream = real


    D7 = W / "uf-037.img"
    shutil.copy(D6, D7)
    why, log = traced(D7, next_u)
    menu = "write /loader/entries/"
    first = log.index(menu + "lapis-quiet.conf")
    ok(not why and log[log.index("write " + gbu.STATE) + 1] == "flush" and log.index("flush") < log.index("slot data"),
       f"flushed: the state file, before anything of the slot changes {why}")
    boot = log.index("write /gbos/a/initrd.img")
    ok(log[first - 1] == "flush" and boot < log.index(menu + "prev-lapis-quiet.conf") < first and not any("prev-" in x for x in log[first:]),
       "flushed: the boot files and the previous version, before its entries are replaced")
    ok(log[-2:] == ["delete " + gbu.STATE, "flush"] and "flush" in log[log.index("write /loader/loader.conf"):-2] and log.index("write /loader/loader.conf") > first,
       "flushed: the menu, before the state file goes")
    after_upd, older = U / "after.upd", U / "older.upd"
    uf.write_update(rel_n8, ukey, after_upd, gbu, b"engine", against=rel_n7)
    uf.write_update(rel_n1, ukey, older, gbu, b"engine")
    D8, DS = W / "uf-038.img", W / "uf-stopped.img"
    shutil.copy(D7, D8)
    ok(uf_apply(D8, after_upd)[0], "update file: 0.3.8 goes into slot b as a delta to 0.3.7")
    for stop, phase in ((menu + "prev-lapis-quiet.conf", ""), (menu + "lapis-quiet.conf", ""), (menu + "lapis-debug.conf", "part"),
                        ("write /loader/loader.conf", "all"), ("write /gbos/a/release.txt", "all"), ("delete " + gbu.STATE, "all")):
        where = "a stop before " + stop.replace("/loader/entries/", "").replace("write ", "").replace("delete ", "removing ")
        shutil.copy(D6, DS)
        why, _ = traced(DS, next_u, stop)
        got = gbu.menu_phase(gbu.Installed(gbu.Disk(str(DS)), tempfile.mkdtemp(dir=U)))
        slots = menu_slots(DS, E)
        ok("stopped by the test" in why and got == phase and slots["lapis-quiet.conf"] == ("a" if phase else "b"), f"{where}: the menu is {got or 'not begun'} {why}")
        shutil.copy(DS, DU)
        why, log = traced(DU, next_u)
        ok(not why and same_disk(D7, DU) and ("slot data" in log) == (phase == ""), f"{where}: the same file finishes it, slot a written again: {phase == ''} {why}")
        if phase:
            shutil.copy(DS, DU)
            why, log = traced(DU, older)
            ok("older than this system" in why if phase == "all" else "stopped while it changed" in why, f"{where}: an older file is refused: {why}")
            ok("slot data" not in log and menu_slots(DU, E)["lapis-quiet.conf"] == "a", f"{where}: the older file wrote nothing into a slot")
            shutil.copy(DS, DU)
            why, log = traced(DU, after_upd)
            ok((not why and same_disk(D8, DU)) if phase == "all" else ("stopped while it changed" in why and log == []), f"{where}: the next delta: {why or 'installed'}")
        if stop.endswith("release.txt"):                           # the new slot was damaged meanwhile: not declared finished
            for name, off in (("boot_a", info_n["start"]["boot_a"] + 9), ("system_a", system_a + 9)):
                shutil.copy(DS, DU)
                with open(DU, "r+b") as f:
                    f.seek(off); b = f.read(1); f.seek(off); f.write(bytes([b[0] ^ 1]))
                why, log = traced(DU, next_u)
                ok(f"{name} is not what this update writes" in why and log == [], f"{where}: a changed {name} is noticed: {why}")

    # found by a review of install()
    shutil.copy(D6, DU)
    was, real_disk = sha(DU), gbu.Disk
    gbu.Disk = lambda path, write=False: real_disk(path)
    rel_u, why = uf_apply(DU, next_u)
    gbu.Disk = real_disk
    ok(not rel_u and "open for reading only" in why and sha(DU) == was, f"update file: a disk opened for reading only is refused, nothing written: {why}")
    traced(DU, next_u, menu + "lapis-debug.conf")
    _, log = traced(DU, next_u)
    ok([x for x in log if x.startswith(menu)] == [menu + n for n in ("lapis-debug.conf", "lapis.conf")] and
       all(log[log.index(x) + 1] == "flush" for x in log if x.startswith(menu)), f"a half-changed menu: only the missing entries are written, each one flushed: {log}")
    shutil.copy(D6, DU); their_conf = "# M\xfcnchen\ndefault lapis-quiet.conf\ntimeout 9\n".encode("latin1"); esp_write(DU, gbu.LOADER_CONF, their_conf)
    traced(DU, next_u, menu + "lapis-debug.conf"); why, _ = traced(DU, next_u)
    ok(not why and esp_read(DU, E, gbu.LOADER_CONF) == their_conf and menu_slots(DU, E)["lapis-debug.conf"] == "a", f"a half-changed menu, a letter in loader.conf that is not UTF-8: finished, and the file is as it was {why}")
    for normal_there in (True, False):                             # a cut may have taken the normal entries: "previous version" is all that starts
        shutil.copy(D6, DU)
        traced(DU, next_u, menu + "lapis-quiet.conf")
        for n in () if normal_there else ("lapis-quiet.conf", "lapis-debug.conf", "lapis.conf"):
            sh("mdel", "-i", f"{DU}@@{E}", "::/loader/entries/" + n)
        os.environ.update(GBOS_UPDATE_TEST="1", GBOS_UPDATE_TEST_NO_PREV_ROOM="1")
        was = sha(DU)
        why, log = traced(DU, next_u)
        del os.environ["GBOS_UPDATE_TEST_NO_PREV_ROOM"]
        ok("no room to keep the previous version" in why and log == [] and sha(DU) == was,
           f"no room for two versions, {'all entries' if normal_there else 'only the previous version'} on the menu: refused, nothing written: {why}")
    shutil.copy(D6, DU)
    traced(DU, next_u, "delete /initrd.img")
    why, _ = traced(DU, next_u)
    ok(not why and not esp_has(DU, E, "/initrd.img") and same_disk(D7, DU), f"a stop between the old entries and their files: the rerun removes the files {why}")

    # the updater's own menu entry and files stay, also when the ESP has room for one version only
    def with_updater(src, dst, kernel):
        shutil.copy(src, dst)
        (U / "stub").write_bytes(rnd("stub", 5000))
        for folder in ("/gbos", "/gbos/update"):
            if not esp_has(dst, E, folder):
                sh("mmd", "-i", f"{dst}@@{E}", "::" + folder)
        esp_write(dst, "/gbos/update/initrd.img", rnd("stub", 5000) + bootconfig(["androidboot.updater=1"]))
        esp_write(dst, "/loader/entries/" + gbu.UPDATER, f"title Finish the update\nlinux {kernel}\ninitrd /gbos/update/initrd.img\noptions quiet\n".encode())


    def updater_files(img, kernel):
        return [esp_read(img, E, p) for p in ("/loader/entries/" + gbu.UPDATER, "/gbos/update/initrd.img", kernel) if esp_has(img, E, p)]


    new_kernel = U / "kernel.upd"
    uf.write_update(uf_release(N2, "n2"), ukey, new_kernel, gbu, b"engine")
    with_updater(N, DU, "/kernel.efi")
    was = updater_files(DU, "/kernel.efi")
    first, second = uf_apply(DU, full), uf_apply(DU, new_kernel)
    ok(first[0] and second[0] and len(was) == 3 and updater_files(DU, "/kernel.efi") == was, f"the updater's entry, initrd and kernel survive two updates {first[1]}{second[1]}")
    ok(gbu.UPDATER not in gbu.Installed(gbu.Disk(str(DU)), tempfile.mkdtemp(dir=U)).slot_of and esp_has(DU, E, "/loader/entries/" + gbu.UPDATER), "the updater's entry counts for no slot")
    ok(len(gbu.UPDATER) <= 13, "the updater's entry takes one place of the menu's folder less than a longer name")
    with_updater(N, DU, "/kernel.efi")
    why, _ = traced(DU, new_kernel, "slot data")
    rc, out = run("apply", DU, "--image", N2, "--mode", "stick", "--without-fallback", env=dict(ENV, GBOS_UPDATE_TEST_NO_PREV_ROOM="1"))
    ok(rc == 0 and updater_files(DU, "/kernel.efi") == was, "the updater's files survive an update without room for the previous version")
    with_updater(N, DU, "/gbos/b/kernel.efi"); esp_write(DU, "/kernel.efi", esp_read(N, E, "/kernel.efi"))
    was = hashlib.sha256(DU.read_bytes()).hexdigest()
    rel_u, why = uf_apply(DU, new_kernel)
    ok(not rel_u and "updater's own boot entry" in why and hashlib.sha256(DU.read_bytes()).hexdigest() == was, f"an updater that starts a file this update writes: refused, nothing written: {why}")

    # a power loss at any moment (power_loss.py): safe before every change, and the same file finishes the update
    from power_loss import Ledger
    shutil.copy(D6, DU)
    whole = Ledger(gbu, DU)
    ok(whole.run(lambda: int(not uf_apply(DU, next_u)[0])) == 0 and not whole.wrong, f"power loss, update file: safe before every change {whole.wrong}")
    for lost in range(1, whole.flushes + 1):
        for gone in (False, True):
            shutil.copy(D6, DU)
            first = Ledger(gbu, DU)
            rc = first.run(lambda: int(not uf_apply(DU, next_u)[0]), lost, gone)
            again, why = Ledger(gbu, DU), []
            rc2 = again.run(lambda: int(not why.append(uf_apply(DU, next_u)) and not why[0][0]))
            wrong = first.wrong + again.wrong + ([why[0][1]] if why[0][1] else [])
            ok(rc is None and rc2 == 0 and not wrong,
               f"power loss, update file: lost before flush {lost} of {whole.flushes}, {'the changed files are gone' if gone else 'nothing of it on the disk'}: the same file finishes it {wrong}")

    # an internal disk: its entries keep starting the NVMe driver
    def internal(img, names):
        """These entries of the disk image as on an internal disk."""
        for n in names:
            esp_write(img, n, esp_read(img, E, n).replace(LIFT.encode(), b"initcall_blacklist=mei_me_driver_init"))


    shutil.copy(N, DU)
    entries_n = [n for n in esp_files(DU) if n.startswith("/loader/entries/")]
    internal(DU, entries_n[:1])
    was = sha(DU)
    rel_u, why = uf_apply(DU, full)
    ok(len(entries_n) > 1 and not rel_u and "whether this is the internal disk" in why and sha(DU) == was,
       f"update file: entries of both kinds are refused, nothing written: {why}")
    internal(DU, entries_n[1:])
    was = sha(DU)
    rc, out = run("apply", DU, "--image", N1, "--mode", "stick")
    rc2, out2 = run("plan", DU, "--image", N1, "--mode", "stick")
    ok(rc == rc2 == 2 and "is on an internal disk, not a stick" in out and "is on an internal disk, not a stick" in out2 and sha(DU) == was,
       "an internal disk is not updated as a stick, nothing written")
    b = sha(N); rc, out = run("apply", N, "--image", N1, "--mode", "nvme")
    ok(rc == 2 and "is on a stick, not an internal disk" in out and sha(N) == b, "a stick is not updated as an internal disk, nothing written")
    rel_u, why = uf_apply(DU, full)
    opts = [gbu.entry_parse(esp_read(DU, E, "/loader/entries/" + n).decode())["options"].split() for n in ("lapis-quiet.conf", "lapis-debug.conf", "prev-lapis-quiet.conf")]
    ok(rel_u and all("initcall_blacklist=mei_me_driver_init" in o and LIFT not in o for o in opts), f"update file: the internal disk stays one {why}")
    drop(DR, DU, D6, D7, D8, DS, N7, N8)
if UPDATE_FILE:
    finish()

D = W / "disk.img"
shutil.copy(N, D)


# a power loss at any moment: power_loss.py checks before every change what the disk would be left with
if SECTION == "power-loss" or not os.environ.get("GBOS_UPDATE_ENGINE"):
    from power_loss import Ledger
    told = lambda *runs: "".join("; " + w for x in runs for w in x.wrong)
    os.environ["GBOS_UPDATE_TEST"] = "1"
    S, S1, P = W / "pl-small.img", W / "pl-small1.img", W / "pl-disk.img"
    make_release(S, vendor="v1", kernel_kib=3900)
    make_release(S1, vendor="v2", kernel_kib=3900, kernel="kern9")
    second = W / "pl-second.img"                 # a disk with a previous version on its menu
    shutil.copy(N, second)
    ok(run("apply", second, "--image", N1, "--mode", "stick")[0] == 0, "power loss: a disk with two versions")
    for name, start, image, extra, no_prev in (
            ("room for both versions", second, N2, (), False),
            ("room for one, new files first", N, N2, ("--without-fallback",), True),
            ("room for one, old files first", S, S1, ("--without-fallback",), False)):
        os.environ.pop("GBOS_UPDATE_TEST_NO_PREV_ROOM", None)
        if no_prev:
            os.environ["GBOS_UPDATE_TEST_NO_PREV_ROOM"] = "1"
        args = ("apply", P, "--image", image, "--mode", "stick", *extra)
        shutil.copy(start, P)
        whole = Ledger(gbu, P)
        rc = whole.run(args)
        ok(rc == 0 and not whole.wrong, f"power loss, {name}: safe before every change{told(whole)}")
        for lost in range(1, whole.flushes + 1):
            for gone in (False, True):
                shutil.copy(start, P)
                first = Ledger(gbu, P)
                rc = first.run(args, lost, gone)
                again = Ledger(gbu, P)
                rc2 = again.run(args)
                ok(rc is None and rc2 == 0 and not first.wrong + again.wrong,
                   f"power loss, {name}: lost before flush {lost} of {whole.flushes}, {'the changed files are gone' if gone else 'nothing of it on the disk'}: a rerun finishes{told(first, again)}")
    os.environ.pop("GBOS_UPDATE_TEST_NO_PREV_ROOM", None)
    third = W / "pl-third.img"; make_release(third, vendor="v4")
    shutil.copy(second, P)                       # stopped while its slot was written; then the default is lost, and another release comes
    first = Ledger(gbu, P)
    rc = first.run(("apply", P, "--image", N2, "--mode", "stick"), 3)
    sh("mdel", "-i", first.spec, "::/loader/loader.conf")
    other = Ledger(gbu, P)
    rc2 = other.run(("apply", P, "--image", third, "--mode", "stick"))
    ok(rc is None and rc2 == 0 and gbu.STATE in first.live and not first.wrong + other.wrong,
       f"power loss, another release after a stop, the default lost: safe before every change{told(first, other)}")
    drop(third)
    shutil.copy(second, P)                       # stopped in the menu, with the next progress file still there: only the menu is missing
    first = Ledger(gbu, P)
    args = ("apply", P, "--image", N2, "--mode", "stick")
    rc = first.run(args, 5)
    (W / "pl-next").write_bytes(first.durable[gbu.STATE])
    sh("mcopy", "-i", first.spec, W / "pl-next", "::" + gbu.STATE_NEW)
    again = Ledger(gbu, P)
    rc2 = again.run(args)
    ok(rc is None and rc2 == 0 and gbu.STATE_NEW not in again.live and not first.wrong + again.wrong,
       f"power loss, a stop in the menu, the next progress file left over: safe before every change{told(first, again)}")
    drop(W / "pl-next")
    shutil.copy(second, P)
    back = Ledger(gbu, P)
    rc = back.run(("rollback", P))
    ok(rc == 0 and not back.wrong, f"power loss, rollback: safe before every change{told(back)}")
    drop(S, S1, P, second)
    if SECTION:
        drop(D, N, N1, N2, W / "esp-build.img", W / "f")
        finish()

# the same with the sectors themselves, so that the boot partition is torn (cuts.py); the next update repairs and finishes it
if SECTION == "cuts" or not os.environ.get("GBOS_UPDATE_ENGINE"):
    from cuts import BESIDE, Cuts, Recorder, copy, replay, stick_of, windows
    from fat_damage import Vol, damage, one_damage
    os.environ["GBOS_UPDATE_TEST"] = "1"
    ESP_LEN = info_n["layout"]["EFI-SYSTEM"] * MIB
    N3 = W / "n3.img"; make_release(N3, vendor="v4", kernel="kern4", release="0.3.7")
    cuts = Cuts(gbu, E, ESP_LEN, W)
    real_limit, gbu.FAT_LIMIT = gbu.FAT_LIMIT, 20    # an engine that lets mtools hang fails sooner

    def quiet(*args, engine=gbu):
        """(done, why not) of an engine in this process; why not = everything from its REFUSED or FAILED line on"""
        said, real = [], engine.say
        engine.say = lambda *a: said.append(" ".join(map(str, a)))
        for flags in (engine.WRITING, engine.WINDOW, engine.STICK):
            flags.clear()
        try:
            rc = engine.main([str(a) for a in args])
        finally:
            engine.say = real
            while engine.HOLD:
                os.close(engine.HOLD.pop())
        end = max((n for n, s in enumerate(said) if s.startswith(("REFUSED", "FAILED"))), default=-2)
        return rc == 0, "" if rc == 0 else " ".join(said[end:])

    def from_image(rel, *extra):
        return lambda img: quiet("apply", img, "--image", rel, "--mode", "stick", *extra)

    def holds(rel):
        """good() for Cuts.check: rel starts by default, proved, and so is the previous version if the menu has one"""
        want = region(rel, info_n["start"]["vbmeta_a"], MIB)

        def good(img):
            i = gbu.Installed(gbu.Disk(str(img)), cuts.scratch())
            prev = [s for n, s in i.slot_of.items() if n.startswith(gbu.PREV)]
            return "the update is not finished" if i.resume or None in i.slot_of.values() else \
                "the default is another version" if region(img, info_n["start"][f"vbmeta_{i.current}"], MIB) != want else \
                i.unproved(i.current) or (prev and i.unproved(i.target)) or ""
        return good

    def on_stick(img):
        data = stick_of(img).read_bytes()
        c = gbu.FatCheck(lambda o, n: data[o:o + n], len(data), "the stick", stick=True)
        return {n: c.bytes_of(x)[:c.sizes[n]] for n, x in c.files.items()}

    def equals(after):
        def good(img):
            if not same_disk(after, img):
                return "not the disk that the update leaves without a cut"
            one, two = [on_stick(x) if stick_of(after).exists() else {} for x in (img, after)]
            wrong = [(n, one.get(n, b"")[-160:], two.get(n, b"")[-160:]) for n in sorted(one.keys() | two.keys()) if one.get(n) != two.get(n)]
            return f"the stick is not as after an update without a cut: {wrong}" if wrong else ""
        return good

    def recorded(before, after, fn, engine=gbu):
        copy(before, after)
        rec = Recorder(engine, after, E, ESP_LEN)
        res = rec.run(lambda: fn(after))
        ok(res[0] and not rec.elsewhere, f"cuts: the update without a cut; it needs no other file once it writes {res[1]} {rec.elsewhere[:3]}")
        return rec.events

    def report(name, *args, **kw):
        if CUTS_OF in ("named", "own", "folder") or CUTS_OF == "stick" and "installer stick" not in name:
            return
        had = len(cuts.failed)
        n, torn = cuts.check(name, *args, **kw)
        new = cuts.failed[had:]
        sticks = f", {cuts.sticks} with a torn stick" if cuts.sticks else ""
        ok(n and torn + cuts.sticks and not new, f"cuts, {name}: {n} disks, {torn} of them with a torn boot partition{sticks}; {len(new)} not finished {'; '.join(new[:3])}")
        print(*new[3:], sep="\n")

    rels = {n: uf_release(p, "cuts-" + n) for n, p in (("n1", N1), ("n3", N3))}
    first, after_first = U / "cuts-1.upd", U / "cuts-2.upd"
    uf.write_update(rels["n1"], ukey, first, gbu, b"engine")
    uf.write_update(rels["n3"], ukey, after_first, gbu, b"engine", against=rels["n1"])
    A1, A2, AS, S, S1, SA = (W / f"cuts-{n}.img" for n in ("a1", "a2", "as", "s", "s1", "sa"))
    ev = ev1 = recorded(N, A1, lambda d: uf_apply(d, first))
    refs = []
    finished = lambda i: not (i.resume or i.torn or i.progress_damaged)      # nothing says that an update stopped

    def again(fn, after, rel):
        """(then, good) for the same update again: the disk that the update leaves without a cut. When nothing on the disk
        says that an update stopped, it was finished, and this is the same update twice: again what that leaves without a cut."""
        twice = W / f"cuts-twice-{len(refs)}.img"
        refs.append(copy(after, twice))
        ok(fn(twice)[0], "cuts: the same update twice")

        def then(img):
            i = gbu.Installed(gbu.Disk(str(img)), cuts.scratch())
            then.good = equals(twice if finished(i) and holds(rel)(img) == "" else after)
            return fn(img)
        return then, lambda img: then.good(img)

    def keeps(rel):
        """(then, good) for an update to rel: rel starts by default, proved, and every slot that was proved before and is
        still on the menu is so afterwards"""
        def then(img):
            try:
                i = gbu.Installed(gbu.Disk(str(img)), cuts.scratch())
                then.whole = not i.unproved(i.current)
            except gbu.Refuse:
                then.whole = True                    # and the update has to refuse as well
            return from_image(rel)(img)

        def good(img):
            i, wrong = gbu.Installed(gbu.Disk(str(img)), cuts.scratch()), holds(rel)(img)
            return "" if wrong and wrong == i.unproved(i.target) and not then.whole and not i.unproved(i.current) else wrong
        return then, good

    report("update file, the same again", N, ev, *again(lambda d: uf_apply(d, first), A1, N1), CUTS)
    ev2 = recorded(A1, A2, lambda d: uf_apply(d, after_first))
    report("next update file as a delta, the same again", A1, ev2, *again(lambda d: uf_apply(d, after_first), A2, N3), CUTS)
    report("update file, then another release from an image", N, ev, from_image(N3), holds(N3), CUTS, seed=2)
    make_release(S, vendor="v1", kernel_kib=3900)
    make_release(S1, vendor="v2", kernel_kib=3900, kernel="kern9")
    small = from_image(S1, "--without-fallback")
    ev = evs = recorded(S, SA, small)
    report("image with room for one version, the same again", S, ev, *again(small, SA, S1), CUTS)
    # the internal disk with the installer stick beside it, as gbos-install.sh leaves both: the stick has its own files and
    # entries, which no update writes, and its copy of slot a
    def with_stick(img, start, default):
        shutil.copy(start, img)
        for n in gbu.ENTRIES[:3 if esp_has(img, E, "/loader/entries/lapis.conf") else 2]:
            esp_write(img, "/loader/entries/" + n, esp_read(img, E, "/loader/entries/" + n).replace(LIFT.encode(), b"initcall_blacklist=mei_me_driver_init"))
        esp_write(img, "/loader/loader.conf", esp_read(img, E, "/loader/loader.conf").replace(b"-quiet.conf", b"-%s.conf" % default.encode()))
        with open(x := stick_of(img), "wb") as f:
            f.truncate(16 * MIB)
        sh("mformat", "-i", x, "-v", "XBOOT", "-F", "-c", 1, "-T", 32768, "-h", 2, "-s", 32, "::")
        sh("mmd", "-i", x, "::/loader", "::/loader/entries", "::/gbos-nvme")
        entry = lambda title, k, i: f"title {title}\nlinux {k}\ninitrd {i}\noptions x\n".encode()
        for path, data in (("/vmlinuz-linux", rnd("own kernel", 90000)), ("/initramfs-linux.img", rnd("own initramfs", 300000)),
                           ("/gbos-nvme/kernel.efi", esp_read(img, E, "/kernel.efi")), ("/gbos-nvme/initrd.img", esp_read(img, E, "/initrd.img")),
                           *((f"/loader/entries/gbos-{n}.conf", entry(n, "/vmlinuz-linux", "/initramfs-linux.img")) for n in ("install", "update", "install-nomodule")),
                           *((f"/loader/entries/gbos-{n}.conf", entry(n, "/gbos-nvme/kernel.efi", "/gbos-nvme/initrd.img")) for n in ("nvme", "nvme-debug"))):
            sh("mcopy", "-i", x, "-", "::" + path, data=data)

    def starts(img, known, alone=False, whole=True):
        """An entry of the disk or of its stick (alone: of the disk) leads to a kernel and an initrd that belong together. Read
        as firmware does it, through the first file table. A folder whose clusters do not end in an end mark is empty for the
        firmware, and mtools reads no such file either: neither counts. whole=False: they count, for the checks that have to
        refuse something as soon as a version may start"""
        for v in (Vol(cuts.esp(img)), *(() if alone else (Vol(stick_of(img).read_bytes()),))):
            def read(path):
                at, c, _ = v.slot(path, whole)
                return b"".join(v.b[v.at(x):v.at(x) + 512] for x in v.chain(c, whole=whole))[:struct.unpack_from("<I", v.b, at + 28)[0]]
            for n in (*gbu.ENTRIES, *(gbu.PREV + n for n in gbu.ENTRIES), "gbos-nvme.conf", "gbos-nvme-prev.conf", "gbos-nvme-debug.conf"):
                try:
                    e = gbu.entry_parse(read("/loader/entries/" + n).decode())
                    if (read(e["linux"]), read(e["initrd"][-1])) in known:
                        return True
                except (KeyError, gbu.Refuse, UnicodeDecodeError):
                    pass
        return False

    # ---- the boot menu's folder and what somebody else put on it. Every start disk below is one that a release or an update leaves
    M, own = "/loader/entries/", lambda rel, d, *extra: quiet("apply", d, "--image", rel, "--mode", "stick", *extra)

    def put_there(img, files):
        """Somebody's own files, as mtools or another system writes them. Returns {path in small letters: content}"""
        files = {p: d(img) if callable(d) else d for p, d in files.items()}
        for p, d in files.items():
            for k in range(2, p.count("/") + 1):
                if not esp_has(img, E, "/".join(p.split("/")[:k])):
                    sh("mmd", "-i", f"{img}@@{E}", "::" + "/".join(p.split("/")[:k]))
            sh("mcopy", "-o", "-i", f"{img}@@{E}", "-", "::" + p, data=d)
        return {p.lower(): d for p, d in files.items()}

    def not_as_it_was(img, theirs):
        """What of somebody's own is not there any more, byte for byte; read with our own reader, a torn disk as well"""
        c = cuts.reader(img)[1]
        have = {p.lower(): (x, c.sizes[p]) for p, x in c.files.items()}
        return [p for p, d in theirs.items() if p not in have or c.bytes_of(have[p][0])[:have[p][1]] != d]

    def pairs_of(img):
        """The kernel and initrd that each of our entries starts"""
        out = set()
        for n in gbu.OUR_ENTRIES:
            with contextlib.suppress(gbu.Refuse, RuntimeError):
                e = gbu.entry_parse(esp_read(img, E, M + n).decode()); out.add((esp_read(img, E, e["linux"]), esp_read(img, E, e["initrd"][-1])))
        return out

    def places_of(img, folder="/loader/entries"):
        """(clusters of a folder, places in use)"""
        row = cuts.reader(img)[1].layout()["places"][folder]
        return len(row) // 16, sum(x is not None for x in row)

    def started(img, n):
        """What the files hold that an entry names, whatever letters and slashes it uses"""
        c = cuts.reader(img)[1]
        have = {p.lower(): c.bytes_of(x)[:c.sizes[p]] for p, x in c.files.items()}
        return {x: have.get(x) for x in gbu.named_files(have[M + n.lower()].decode(), have, gbu.OUR_BOOT_FILE)}

    quiet_of = lambda img: esp_read(img, E, M + "lapis-quiet.conf").replace(b"options ", b"options snd_hda_intel.blacklist=1 ")
    linux = lambda *lines: ("title Another system\n" + "\n".join(lines) + "\n").encode()
    kernel, ram = {"/vmlinuz-linux": rnd("their kernel", 90000)}, {"/initramfs-linux.img": rnd("their initramfs", 90000)}
    KINDS = {                                        # name: (files, at which update in a row it stops: 0 never)
        "another Linux": ({M + "arch.conf": linux("linux /vmlinuz-linux", "initrd /initramfs-linux.img", "options rw"), **kernel, **ram}, 0),
        "an efi entry": ({M + "tool.conf": linux("efi /EFI/tool/memtest.efi"), "/EFI/tool/memtest.efi": rnd("a tool", 60000)}, 0),
        "no initrd": ({M + "tiny.conf": linux("linux /vmlinuz-linux", "options quiet"), **kernel}, 0),
        "an entry that nobody can read": ({M + "odd.conf": rnd("odd", 700)}, 0),
        "long names, in a folder of their own": ({M + "another-linux-with-a-long-name-6.18.2-arch1-1.conf": linux("linux \\Arch Linux\\vmlinuz", "initrd /arch linux/intel ucode.img"),
                                                  "/Arch Linux/vmlinuz": rnd("v", 60000), "/Arch Linux/intel ucode.img": rnd("u", 9000)}, 0),
        "a menu folder without a free place": ({**{M + f"e{i}.conf": linux("linux /vmlinuz-linux", f"options x={i}") for i in range(4)}, **kernel}, 0),
        "a copy of ours": ({M + "nosound.conf": quiet_of}, 2),
        "a copy of ours with a long name": ({M + "googlebook-nosound.conf": quiet_of}, 2),
        "a copy of ours, other letters and slashes": ({M + "MINE.CONF": lambda i: quiet_of(i).replace(b"/kernel.efi", b"\\KERNEL.EFI").replace(b"/initrd.img", b"\\Initrd.img")}, 2),
        "a copy of ours with files of its own": ({M + "copy.conf": lambda i: re.sub(rb"(linux|initrd) \S*/(kernel\.efi|initrd\.img)", rb"\1 /mine/\2", quiet_of(i)),
                                                  "/mine/x/none.txt": b"x", **{f"/mine{p}": (lambda i, p=p: next(d for x, d in started(i, "lapis-quiet.conf").items() if x.endswith(p[-4:]))) for p in ("/kernel.efi", "/initrd.img")}}, 2),
        "two copies of ours": ({M + "a.conf": quiet_of, M + "b.conf": quiet_of}, 2),
    }

    if CUTS_OF in ("", "own", "folder"):
        # the start disks: as every image since v0.2.0 makes them, as v0.1.0 did, and after one and two updates by 0.3.6
        O1, O2, O3, O4 = (W / f"own-r{i}.img" for i in (1, 2, 3, 4))
        make_release(O1, vendor="v2", plain=False, timeout=4); make_release(O2, vendor="v3", kernel="kern3", plain=False, release="0.3.7"); make_release(O3, vendor="v4", plain=False)
        make_release(O4, vendor="v5", plain=False, build=16452999)
        START = {n: W / f"own-s{i}.img" for i, n in enumerate(("fresh", "v0.1.0", "0.3.6 updated once", "0.3.6 updated twice"))}
        make_release(START["fresh"], vendor="v1", plain=False); shutil.copy(N, START["v0.1.0"])
        old_engine = types.ModuleType("gbu036_own"); old_engine.__file__ = str(ROOT / "install/gbos-update.py")
        exec(compile((ROOT / "tests/update/fixtures/gbos-update-0.3.6.py.txt").read_bytes(), "gbos-update-0.3.6", "exec"), old_engine.__dict__)
        for name, before, rel in (("0.3.6 updated once", "fresh", O3), ("0.3.6 updated twice", "0.3.6 updated once", O2)):
            shutil.copy(START[before], START[name])
            done, why = quiet("apply", START[name], "--image", rel, "--mode", "stick", engine=old_engine)
            ok(done, f"own entries: a disk that 0.3.6 updated {why}")
        OW, OA, OB = W / "own-w.img", W / "own-a.img", W / "own-b.img"
        beside = lambda rel, d: quiet("apply", d, "--image", rel, "--mode", "nvme", "--stick-boot", stick_of(d))
        on_x = lambda img, files: [sh("mcopy", "-o", "-i", stick_of(img), "-", "::" + p, data=d) for p, d in files.items()]
        changed = lambda img, files: [p for p, d in files.items() if on_stick(img).get(p) != d]
        FULL = {M + f"mine-{i}.conf": linux("linux /vmlinuz-linux", f"options x={i}") for i in range(7)}
        FROM_NOW, NEXT, NO_DATA = "starts the previous version from now on", "The next update has to replace that version, and stops until you have deleted this entry", "may not start with your data any more"
        esp_device = lambda img: f"{os.path.realpath(img)}{'p' if str(img)[-1].isdigit() else ''}{gbu.gpt_read(gbu.Disk(str(img)))[gbu.ESP]['n']}"
        order_of = lambda said, *parts: [said.find(x) for x in parts]

        def typed(said, spec, device):
            """The commands in a message, run by a shell as they are. Only /mnt is another folder, and sudo, mount and umount are
            stand-ins: what they copy out of the partition and back is what the commands did. Returns what went wrong"""
            lines, at = [x.strip() for x in said.splitlines() if x.startswith("    sudo ")], Path(tempfile.mkdtemp(dir=W)) / "m"
            at.mkdir(); q = shlex.quote
            here = ("set -e\nsudo() { \"$@\"; }\nlist() { (cd \"$2\"; find . -type f | LC_ALL=C sort) > \"$2.$1\"; }\n"
                    f"mount() {{ [ \"$1\" = {q(device)} ] || {{ echo \"mounts $1\"; exit 9; }}; mcopy -s -n -i {q(str(spec))} '::/*' \"$2\"; list was \"$2\"; }}\n"
                    f"umount() {{ list now \"$1\"; LC_ALL=C comm -23 \"$1.was\" \"$1.now\" | while read -r x; do mdel -i {q(str(spec))} \"::/$x\"; done\n"
                    f"LC_ALL=C comm -13 \"$1.was\" \"$1.now\" | while read -r x; do mcopy -i {q(str(spec))} \"$1/$x\" \"::/$x\"; done; }}\n")
            r = subprocess.run(["sh", "-c", here + "\n".join(re.sub(r"(^|[ '])/mnt\b", lambda m: m[1] + str(at), x) for x in lines)], capture_output=True, text=True, env=ENV)
            shutil.rmtree(at.parent)
            return "" if r.returncode == 0 and len(lines) > 2 else f"{r.returncode} {r.stdout[-200:]} {r.stderr[-300:]} {lines}"

        def saved(img, theirs, entries):
            """After those commands: the entries lie beside the folder, byte for byte, and are off the menu; the other files are as they were"""
            moved = {f"/{n.lower()}.saved": theirs[(M + n).lower()] for n in entries}
            rest = {p: d for p, d in theirs.items() if p not in {(M + n).lower() for n in entries}}
            return not_as_it_was(img, {**moved, **rest}) + [n for n in entries if esp_has(img, E, M + n)]

    if CUTS_OF in ("", "own"):
        # over six updates: the same bytes, or a stop before the first write that names the entry and its files; then the commands of the message, as they are
        for name, (files, stop) in KINDS.items():
            for start in ("fresh", "0.3.6 updated once"):
                shutil.copy(START[start], OW); theirs = put_there(OW, files); entries = sorted(p.rsplit("/", 1)[1] for p in files if p.startswith(M)); ran, bad = [], []
                for k in range(6):
                    rel, was, copies = (O1, O2)[k % 2], sha(OW), stop and [started(OW, n) for n in entries]
                    rc, plan = run("plan", OW, "--image", rel, "--mode", "stick"); bad += [f"plan wrote {k}"] * (sha(OW) != was)
                    code, out = run("apply", OW, "--image", rel, "--mode", "stick"); ran.append(code)
                    bad += [f"{k}: {x}" for x in not_as_it_was(OW, theirs)] + [f"{k}: {n} is not named" for n in entries for x in (plan, out) if n.lower() not in x.lower()]
                    bad += [f"{k}: {rc} {code} {out[-300:]}"] * (rc != code) + ["not refused before the first write"] * (code == 2 and (sha(OW) != was or "nothing was written" not in out))
                    if not code:                         # what it says about the version that a copy starts from now on, before and at the end
                        want = len(entries) if stop else 0
                        bad += [f"{k}: says {x!r} {y.count(x)} times"  for y in (plan, out.partition("UPDATE OK")[2]) for x in (FROM_NOW, NEXT) if y.count(x) != want]
                        bad += [f"{k}: says that the data may not fit"] * (NO_DATA in plan + out)
                    if stop and not code:                # it starts what it did before, and that is the previous version now
                        now = [started(OW, n) for n in entries]
                        bad += [f"{k}: it starts something else"] * (now != copies or any(sorted(x.values()) != sorted(started(OW, "prev-lapis-quiet.conf").values()) or sorted(x.values()) == sorted(started(OW, "lapis-quiet.conf").values()) for x in now))
                    if code:
                        break
                want = [0] * 6 if not stop else [0] * (stop - 1) + [2]
                words = [*entries, "on the boot menu of this disk", "which this update replaces", "does not delete what you made", "run the update again", "anew from lapis-quiet.conf"] if stop else []
                words += sorted({x for n in entries for x in started(OW, n) if x.endswith(".img")}) if stop == 2 and "of its own" not in name else ["the system in slot "] if stop else []
                ok(ran == want and not bad and all(x.lower() in y.lower() for x in words for y in ((out, plan) if stop else ())) and cuts.fsck(OW) == "",
                   f"own entries, {name}, {start}: {ran}, the same bytes{', then a stop that names what it is about' if stop else ''} {bad[:3]} {out[-300:] if stop else ''}")
                if stop:
                    wrong = typed(out, f"{OW}@@{E}", esp_device(OW)) or saved(OW, theirs, entries)
                    done, why = own((O1, O2)[(stop - 1) % 2], OW)
                    ok(not wrong and done and holds((O1, O2)[(stop - 1) % 2])(OW) == "" and not saved(OW, theirs, entries) and cuts.fsck(OW) == "", f"own entries, {name}, {start}: the commands of the message save and delete, and the update goes on {wrong} {why}")
        # a name that is taken already is not written over
        shutil.copy(START["fresh"], OW); theirs = put_there(OW, {M + "lapis.conf": linux("linux /vmlinuz-linux"), **kernel, "/lapis.conf.saved": b"older\n", "/x y.conf": b"x"}); own(O1, OW)
        put_there(OW, {M + "it's mine.conf": quiet_of(OW)}); own(O2, OW)
        rc, out = run("plan", OW, "--image", O1, "--mode", "stick"); wrong = typed(out, f"{OW}@@{E}", esp_device(OW))
        ok(rc == 2 and not wrong and not not_as_it_was(OW, theirs) and esp_has(OW, E, "/it's mine.conf.saved") and not esp_has(OW, E, M + "it's mine.conf"), f"own entries: the commands work for a name with a blank and a quote {wrong} {out[-300:]}")
        shutil.copy(START["fresh"], OW); put_there(OW, {M + "nosound.conf": quiet_of(OW), "/nosound.conf.saved": b"older\n"}); own(O1, OW)
        rc, out = run("plan", OW, "--image", O2, "--mode", "stick"); wrong = typed(out, f"{OW}@@{E}", esp_device(OW))
        ok(rc == 2 and not wrong and esp_read(OW, E, "/nosound.conf.saved") == b"older\n" and esp_has(OW, E, "/nosound.conf.saved1"), f"own entries: the commands do not write over what is saved already {wrong} {out[-300:]}")
        said = gbu.by_hand("/dev/sdx1", ["a\x1b[31m'b.conf"], set()); r = subprocess.run(["bash", "-c", "sudo() { printf '%s\\n' \"$@\"; }\n" + said], capture_output=True, text=True)
        ok("\x1b" not in said and r.stdout.count("/mnt/loader/entries/a\x1b[31m'b.conf") == 2, f"own entries: a name with a control character is not printed as it is, and the command still means it {said!r} {r.stdout!r}")
        # a release with a newer Google build: the copy may not start any more, and plan and apply say so
        shutil.copy(START["fresh"], OW); put_there(OW, KINDS["a copy of ours"][0]); (rc, plan), (code, out) = (run(s, OW, "--image", O4, "--mode", "stick") for s in ("plan", "apply"))
        ok(rc == code == 0 and NO_DATA in plan and NO_DATA in out.partition("UPDATE OK")[2], f"own entries: a copy of ours and a newer Google build: it may not start with the data any more {out[-300:]}")
        # an update that stopped while the disk's own menu starts nothing, and then somebody makes a copy of the new entry
        shutil.copy(S, OW); gbu.FAIL_AT = "bootfiles"; stopped, _ = own(S1, OW, "--without-fallback"); gbu.FAIL_AT = ""
        theirs = put_there(OW, {M + "mine.conf": quiet_of(S).replace(b"/kernel.efi", b"/gbos/b/kernel.efi").replace(b"/initrd.img", b"/gbos/b/initrd.img")}); was = sha(OW)
        nothing = not starts(OW, pairs_of(S), alone=True); (rc, plan), (code, out) = (run(s, OW, "--image", S1, "--mode", "stick", *(["--without-fallback"] * (s == "apply"))) for s in ("plan", "apply"))
        same = sha(OW) == was; wrong = typed(out, f"{OW}@@{E}", esp_device(OW)) or saved(OW, theirs, ["mine.conf"]); done, why = own(S1, OW, "--without-fallback")
        ok(not stopped and nothing and rc == code == 2 and same and plan.count("    sudo ") == out.count("    sudo ") == 3 and not wrong and done and holds(S1)(OW) == "",
           f"own entries: a copy made while the disk starts nothing: the commands of the message, and the same update finishes {(stopped, nothing, rc, code, same)} {wrong} {why} {holds(S1)(OW)} {out[-300:]}")

        # files of somebody else that have the names of ours, or lie in our folders. Two updates later no entry of ours starts the first two any more
        for what, files in (("with an entry", {M + "debian.conf": linux("linux /kernel.efi", "initrd /initrd.img"), "/kernel.efi": rnd("their kernel.efi", 80000), "/initrd.img": rnd("their initrd.img", 80000)}),
                            ("without an entry", {"/kernel.efi": rnd("their kernel.efi", 80000), "/initrd.img": rnd("their initrd.img", 80000)}),
                            ("in the folders of the slots", {"/gbos/a/notes.txt": b"mine a\n", "/gbos/b/notes.txt": b"mine b\n", "/gbos/a/vmlinuz": rnd("v", 9000)})):
            shutil.copy(START["0.3.6 updated twice"], OW); own(O1, OW); gone = [esp_has(OW, E, x) for x in ("/kernel.efi", "/initrd.img")]
            theirs = put_there(OW, files); ran = [own((O1, O2)[k % 2], OW) for k in range(6)]
            ok(not any(gone) and all(r for r, _ in ran) and not not_as_it_was(OW, theirs) and cuts.fsck(OW) == "", f"files that are not ours, {what}: the same after six updates {gone} {[w for _, w in ran if w][:1]} {not_as_it_was(OW, theirs)}")
        # ours are still cleared away: a fresh image's two files, whose entries a stopped update has removed already
        shutil.copy(START["fresh"], OW); ran = [own(O1, OW)[0], own(O2, OW)[0]]
        ok(ran == [True, True] and not esp_has(OW, E, "/initrd.img"), "files of ours: a fresh image's initrd goes with the version that it started")
        # an entry that nobody can read under a name of ours, and what is left of a file in our folders, are ours: they would be in the way for good
        for left in (0, 16384):
            shutil.copy(START["fresh"], OW); put_there(OW, {M + "lapis.conf": rnd("odd 1", 700), M + "prev-lapis-debug.conf": b"", M + "lapis-debug.conf": rnd("odd 2", 700)})
            sh("mmd", "-i", f"{OW}@@{E}", "::/gbos", "::/gbos/b"); put_there(OW, {"/gbos/b/initrd.img": rnd("half", 300000), "/gbos/b/release.txt": b"googl"})
            free = gbu.Fat(f"{OW}@@{E}", W).free()[0]; left and sh("mcopy", "-i", f"{OW}@@{E}", "-", "::/mine.bin", data=bytes(free - left)); (rc, plan), (code, out) = (run(s, OW, "--image", O1, "--mode", "stick", *(["--without-fallback"] * (s == "apply"))) for s in ("plan", "apply"))
            ok(rc == code == 0 and holds(O1)(OW) == "" and cuts.fsck(OW) == "" and not esp_has(OW, E, M + "lapis.conf") and "not ours" not in plan + out, f"own entries: one of our names that nobody can read, half a file in our folder, {left or 'all the'} room: ours, and the update goes in {rc} {code} {out[-300:]}")
        # an entry of theirs under a name of ours: it stays when no update writes that name, else the stop, and the same for a rollback
        for n, want in (("lapis.conf", True), ("prev-lapis-quiet.conf", False)):
            shutil.copy(START["fresh"], OW); theirs = put_there(OW, {M + n: linux("linux /vmlinuz-linux"), **kernel}); was = sha(OW)
            tried = [run(s, OW, "--image", O1, "--mode", "stick") for s in ("plan", "apply")]; good = not not_as_it_was(OW, theirs)
            ok(good and all(rc == (0 if want else 2) for rc, _ in tried) and (want or sha(OW) == was and all(f"{n} has the name of one of our own boot entries, but no release or update wrote it like that" in o for _, o in tried)), f"own entries, somebody else's under our name {n}: {'stays' if want else 'refused'} {tried[1][1][-300:]}")
            if not want:
                wrong = typed(tried[1][1], f"{OW}@@{E}", esp_device(OW)) or saved(OW, theirs, [n]); done, why = own(O1, OW)
                ok(not wrong and done and holds(O1)(OW) == "", f"own entries, somebody else's under our name {n}: the commands of the message, and the update goes on {wrong} {why}")
        # blanks in a path: only the value of the line as a whole tells which file such an entry starts
        there = {x: x for x in ("/arch linux/vmlinuz", "/arch  linux/vmlinuz", "/a b.efi", "/a.img", "/b c.img", "/vmlinuz")}
        for line, want in (("linux /Arch Linux/vmlinuz", ["/arch linux/vmlinuz"]), ("linux \t  \\Arch Linux\\vmlinuz \t ", ["/arch linux/vmlinuz"]), ("  linux\t/Arch  Linux/vmlinuz", ["/arch  linux/vmlinuz"]),
                           ('efi "/a b.efi"', ["/a b.efi"]), ("efi '/a b.efi' ", ["/a b.efi"]), ("initrd /a.img /vmlinuz", ["/a.img", "/vmlinuz"]), ("initrd /a.img\ninitrd /b c.img", ["/a.img", "/b c.img"]),
                           ("options quiet initrd=\\a.img", ["/a.img"]), ("title /b c.img", []), ("# linux /b c.img", [])):
            got = sorted(gbu.named_files(line + "\n", there, gbu.OUR_BOOT_FILE)); ok(got == want, f"own entries, the files that {line!r} names: {got}")
        for n, want in (("lapis.conf", True), ("prev-lapis-quiet.conf", False)):
            for line, path in (("linux /Arch Linux/vmlinuz linux", "/Arch Linux/vmlinuz linux"), ("linux \t \\Arch  Linux\\vmlinuz \t", "/Arch  Linux/vmlinuz"), ('efi "/My OS/boot loader.efi"', "/My OS/boot loader.efi")):
                shutil.copy(START["fresh"], OW); theirs = put_there(OW, {M + n: linux(line), path: rnd("their kernel", 90000)}); was = sha(OW)
                tried = [run(s, OW, "--image", O1, "--mode", "stick") for s in ("plan", "apply")]
                ok(not not_as_it_was(OW, theirs) and all(rc == (0 if want else 2) for rc, _ in tried) and (want or sha(OW) == was and all(f"{n} has the name of one of our own boot entries" in o for _, o in tried)),
                   f"own entries, somebody else's under our name {n}, {line!r}: {'stays' if want else 'refused'} {[rc for rc, _ in tried]} {not_as_it_was(OW, theirs)} {tried[1][1][-300:]}")
        shutil.copy(START["fresh"], OW); theirs = put_there(OW, {M + "copy.conf": lambda i: re.sub(rb"(linux|initrd) \S*/(kernel\.efi|initrd\.img)", rb"\1 /my own copy/\2", quiet_of(i)),
                                                                 **{f"/my own copy{p}": (lambda i, p=p: next(d for x, d in started(i, "lapis-quiet.conf").items() if x.endswith(p[-4:]))) for p in ("/kernel.efi", "/initrd.img")}})
        first, why = own(O1, OW); was = sha(OW); rc, out = run("apply", OW, "--image", O2, "--mode", "stick")
        ok(first and rc == 2 and sha(OW) == was and not not_as_it_was(OW, theirs) and "copy.conf" in out and "the system in slot " in out, f"own entries, a copy of ours whose files lie in a folder with blanks: the system that it starts is not replaced {why} {rc} {out[-300:]}")
        shutil.copy(N, OW); done, why = own(N1, OW); theirs = put_there(OW, {M + "lapis.conf": linux("linux /vmlinuz-linux"), **kernel}); was = sha(OW); rc, out = run("rollback", OW)
        ok(done and rc == 2 and sha(OW) == was and "lapis.conf has the name of one of our own boot entries, but no release or update wrote it like that" in out and "nothing was written" in out, f"own entries, rollback: somebody else's under our name is refused before the first write {out[-300:]}")
        wrong = typed(out, f"{OW}@@{E}", esp_device(OW)) or saved(OW, theirs, ["lapis.conf"]); rc, out = run("rollback", OW)
        ok(not wrong and rc == 0, f"own entries, rollback: the commands of the message, and it goes on {wrong} {out[-200:]}")
        shutil.copy(START["0.3.6 updated once"], OW); theirs = put_there(OW, {**KINDS["another Linux"][0], **KINDS["a copy of ours"][0]}); rc, out = run("rollback", OW)
        ok(rc == 0 and not not_as_it_was(OW, theirs) and cuts.fsck(OW) == "", f"own entries, rollback: theirs stay {out[-200:]}")

        # ---- loader.conf. Read as systemd-boot 261 does it (line_get_key_value, config_defaults_load_from_file, config_select_default_entry)
        for text, want in (("default a.conf\n", ["a.conf"]), ("default a.conf\ndefault b.conf\n", ["b.conf"]), (" \t default \t a.conf \t\r\n", ["a.conf"]), ("default 'a b.conf'\n", ["a b.conf"]), ('default "a.conf"', ["a.conf"]),
                           ("default \"a.conf'\n", ["\"a.conf'"]), ("#default a.conf\n", []), ("  # default a.conf\n", []), ("default\n", []), ("defaults a.conf\n", []), ("default a.conf\rdefault b.conf", ["b.conf"]),
                           ("preferred p.conf\ndefault a.conf\n", ["p.conf", "a.conf"]), ("default a.conf\npreferred p.conf\npreferred q.conf\n", ["q.conf", "a.conf"]), ("default a.conf\ndefault @other\n", ["a.conf"]), ("default @SAVED\n", ["@SAVED"]), ("", [])):
            ok([x for _, x in gbu.loader_default(text)] == want and "".join(x for x, _, _ in gbu.loader_lines(text)) == text, f"loader.conf {text!r}: {want} {gbu.loader_default(text)}")
        written = re.findall(r'"loader\.conf"\)\.write_text\(f"(.*?)"\)', (ROOT / "builder/image.py").read_text())
        ok(len(written) == 1 and written[0].encode().decode("unicode_escape").replace("{DEFAULT_ENTRY}", "lapis-quiet.conf").replace("{EDITOR}", "no") in gbu.OUR_LOADERS, f"loader.conf: the updater knows the text that the image builder writes {written}")
        conf_of = lambda img: esp_read(img, E, gbu.LOADER_CONF).decode("latin1")
        rest_of = lambda text: [x for x in text.splitlines(True) if x.split()[:1] not in (["default"], ["preferred"])]

        def as_told(text, said):
            """loader.conf after what the message says: our default in place of the lines that it names"""
            place = re.search(r'write "default lapis-quiet\.conf" in /loader/loader\.conf in place of (.*?) and run the ', said); out, first = [], True
            for x in text.splitlines(True):
                if place and '"' + x.rstrip("\r\n") + '"' in place[1]:         # exactly as it stands there
                    out += ["default lapis-quiet.conf\n"] * first; first = False
                else:
                    out.append(x)
            return "" if first else "".join(out)
        # the entry that starts by default is somebody else's: refused as up to 0.3.6, and the way out that the message names works
        THEIRS = "which is not one of our own entries"
        for text in ("default arch.conf\ntimeout 9\n", "default arch*\ntimeout 9\n", "timeout 9\n default\tARCH.conf \nconsole-mode max\n", "timeout 9\r\ndefault \"arch.conf\"\r\neditor yes\r\n", "default lapis-quiet.conf\ntimeout 9\ndefault arch.conf",
                     "preferred arch.conf\ndefault lapis-quiet.conf\n# M\xfcnchen\n", "default lapis-quiet.conf\npreferred gone.conf\npreferred arch*\n", "preferred arch.conf\ntimeout 9\ndefault arch.conf\n", "default auto-windows\ntimeout 9\n", "default @saved\ntimeout 9\n"):
            shutil.copy(START["fresh"], OW); theirs = put_there(OW, KINDS["another Linux"][0]); esp_write(OW, gbu.LOADER_CONF, text.encode("latin1")); was = sha(OW)
            tried = [quiet(step, OW, "--image", O1, "--mode", "stick") for step in ("plan", "apply")]; new = as_told(text, tried[1][1])
            ok(all(not d and THEIRS in w and "Then set your own default again" in w and "nothing was written" in w for d, w in tried) and sha(OW) == was and new, f"loader.conf {text!r}: plan and apply refuse, nothing written: {tried[1][1]}")
            rc, out = run("inspect", OW); ok(rc == 0 and "NOTE: an update is refused now: the boot menu starts" in out and "slot a" in out and sha(OW) == was, f"loader.conf {text!r}: inspect says it and does not refuse {out[-300:]}")
            esp_write(OW, gbu.LOADER_CONF, new.encode("latin1")); done, why = own(O1, OW); now = conf_of(OW)
            ok(done and holds(O1)(OW) == "" and not not_as_it_was(OW, theirs) and rest_of(now) == rest_of(text) and [x.split() for x in now.splitlines() if x.split()[:1] in (["default"], ["preferred"])] == [["default", "lapis-quiet.conf"]],
               f"loader.conf {text!r}: changed as the message says, the update goes in and keeps the other lines {now!r} {why}")
        # systemd-boot leaves a boot counter out of the name. An mcopy that writes "+" as "_" would make another name, so the letter is changed on the disk
        def with_counter(img, name, data=None):
            theirs = put_there(img, {M + name.replace("+", "_"): data or linux("linux /vmlinuz-linux"), **kernel}); b = cuts.esp(img); one, two = name.split("+")
            old, new = next((x.replace("+", "_").encode("utf-16le"), x.encode("utf-16le")) for x in (one[-4:] + "+", "+" + two[:1]) if b.count(x.replace("+", "_").encode("utf-16le")) == 1)
            with open(img, "r+b") as fh:                 # a long name lies there in pieces of 5, 6 and 2 letters
                fh.seek(E); fh.write(b.replace(old, new))
            return {p.replace("_", "+") if p.startswith(M) else p: d for p, d in theirs.items()}
        for name, text, stops in (("arch+3.conf", "default arch.conf\ntimeout 9\n", True), ("arch+2-1.conf", "timeout 9\ndefault ARCH*\n", True), ("arch+0-3.conf", "preferred arch.conf\ndefault lapis-quiet.conf\n", True),
                                  ("arch+2-1.conf", "default arch+2-1.conf\ntimeout 9\n", False), ("arch+x.conf", "default arch.conf\ntimeout 9\n", False)):
            shutil.copy(START["fresh"], OW); theirs = with_counter(OW, name); esp_write(OW, gbu.LOADER_CONF, text.encode()); was = sha(OW); here = name in gbu.Fat(f"{OW}@@{E}", W).ls("/loader/entries")
            tried = [run(s, OW, "--image", O1, "--mode", "stick") for s in ("plan", "apply")]; good = all(rc == 2 and f"the boot menu starts {name} by default, " + THEIRS in o for rc, o in tried) and sha(OW) == was if stops else \
                all(rc == 0 for rc, _ in tried) and holds(O1)(OW) == ""
            if stops:
                esp_write(OW, gbu.LOADER_CONF, as_told(text, tried[1][1]).encode()); good = good and own(O1, OW)[0] and holds(O1)(OW) == ""
            ok(here and good and not not_as_it_was(OW, theirs), f"loader.conf {text!r}, {name}: {'refused, and the way out works' if stops else 'names nothing, as in the boot loader, and the update goes in'} {tried[1][1][-300:]}")
        # one of our names with a counter is the same entry as ours for the boot loader, and it could start that one: a stop, as for the name itself
        for what, start, name, renamed in (("somebody else's", "fresh", "lapis-quiet+3.conf", False), ("ours, renamed", "fresh", "lapis-quiet+3.conf", True), ("ours, renamed", "0.3.6 updated once", "prev-lapis-quiet+2-1.conf", True)):
            shutil.copy(START[start], OW); plain = name.partition("+")[0] + ".conf"; data = esp_read(OW, E, M + plain) if renamed else None
            renamed and sh("mdel", "-i", f"{OW}@@{E}", "::" + M + plain); theirs = with_counter(OW, name, data); was = sha(OW)
            tried = [run(s, OW, "--image", O1, "--mode", "stick") for s in ("plan", "apply")]; same = sha(OW) == was
            wrong = typed(tried[1][1], f"{OW}@@{E}", esp_device(OW)); kept = [esp_read(OW, E, p) for p in (f"/{name}.saved", f"/{name.replace('+', '_')}.saved") if esp_has(OW, E, p)] == [theirs[(M + name).lower()]]
            gone = not esp_has(OW, E, M + name); done, why = own(O1, OW)
            ok(same and all(rc == 2 and f"{name} has the name of one of our own boot entries, but no release or update wrote it like that" in o for rc, o in tried) and not wrong and kept and gone and done and holds(O1)(OW) == "" and cuts.fsck(OW) == "",
               f"own entries, {what} under the name {name}: refused before the first write, the commands save it, and then the update goes in {(same, kept, gone, done)} {wrong} {why} {tried[1][1][-300:]}")
        # ours is the default: an update goes in, one "default" line is left, and every other line is as it was
        for text, lines in (("default arch.conf\ntimeout 9\ndefault lapis-quiet.conf\n", 1), ("#default arch.conf\ndefault lapis-debug.conf\ntimeout 9\n", 1), ("default lapis-quiet.conf\ndefault @other\ntimeout 9\n", 1),
                            ("preferred gone.conf\ndefault lapis-quiet.conf\n# M\xfcnchen\n", 1), ("preferred lapis-debug.conf\ndefault lapis-quiet.conf\ntimeout 9\n", 1), ("timeout 9\nconsole-mode max", 1), ("default lapis-*\ntimeout 9\n", 1)):
            shutil.copy(START["fresh"], OW); esp_write(OW, gbu.LOADER_CONF, text.encode("latin1")); (rc, plan), (code, out) = (run(s, OW, "--image", O1, "--mode", "stick") for s in ("plan", "apply")); now = conf_of(OW)
            told = '"preferred gone.conf"'; said = [told in x for x in (plan, out.partition("UPDATE OK")[2])]
            ok(rc == code == 0 and holds(O1)(OW) == "" and rest_of(now + "\n" * (now[-1:] != "\n")) == rest_of(text + "\n" * (text[-1:] != "\n")) and [x.split() for x in now.splitlines() if x.split()[:1] in (["default"], ["preferred"])] == [["default", "lapis-quiet.conf"]] * lines and said == ["gone" in text] * 2,
               f"loader.conf {text!r}: the update goes in and leaves the other lines {now!r} {out[-300:]}")
        # an image that somebody built with another default entry or with the menu's editor on (GBOS_DEFAULT_ENTRY, GBOS_LOADER_EDITOR), on the disk
        # or as the release: from an image and from an update file, twice. The release's default starts; the disk's other lines stay, and it is said
        DEBUG, EDITOR = dict(default="lapis-debug.conf"), dict(editor="yes")
        for what, disk_has, release_has, stays in (("the disk's image has another default", DEBUG, {}, False), ("the disk's image has the editor on", EDITOR, {}, True), ("the disk's image has both", {**DEBUG, **EDITOR}, {}, True),
                                                   ("the release has another default", {}, DEBUG, False), ("the release has the editor on", {}, EDITOR, False), ("disk and release have another default", DEBUG, DEBUG, False)):
            X = [W / f"own-x{i}.img" for i in range(3)]
            for i, img in enumerate(X):
                make_release(img, vendor=f"v{i + 1}", plain=False, release=f"0.3.{6 + i}", **(release_has if i else disk_has))
            read_as, ways = [uf_release(img, f"x{len(list(U.iterdir()))}") for img in X], {}
            ways["an image"] = [lambda d, i=i: run("apply", d, "--image", X[i], "--mode", "stick") for i in (1, 2)]
            for way in ("a full update file", "a delta"):
                files = [U / f"x{len(list(U.iterdir())) + i}.upd" for i in (1, 2)]
                for i, path in enumerate(files):
                    uf.write_update(read_as[i + 1], ukey, path, gbu, b"engine", against=read_as[i] if way == "a delta" else None)

                def by_file(d, path):
                    said, real, gbu.say = [], gbu.say, lambda *a: said.append(" ".join(map(str, a)))
                    try:
                        done, why = uf_apply(d, path)
                    finally:
                        gbu.say = real
                    return int(not done), "\n".join([*said, why])
                ways[way] = [lambda d, path=path: by_file(d, path) for path in files]
            for way, steps in ways.items():
                shutil.copy(X[0], OW); bad = []; was_, now_ = (x.get("default", "lapis-quiet.conf") for x in (disk_has, release_has))
                for i, step in enumerate(steps, 1):
                    says = [f"NOTE: the boot menu starts {now_} by default {x}, no longer {was_}\n" for x in ("after this update", "now")]; plan = run("plan", OW, "--image", X[i], "--mode", "stick")[1]
                    rc, out = step(OW); told = [(plan + "\n").count(says[0]), *((out + "\n").count(x) for x in says)]; bad += [f"{i}: the new default is said {told} times"] * (told != [i == 1 and was_ != now_] * 3 or out.count("no longer") != 2 * told[0]); want = esp_read(X[i], E, gbu.LOADER_CONF); want = want.replace(b"editor no", b"editor yes") if stays else want; now = esp_read(OW, E, gbu.LOADER_CONF)
                    bad += [out[-300:]] * (rc != 0) + [f"{i}: {now}"] * (now != want) + [f"{i}: {holds(X[i])(OW)}"] * (holds(X[i])(OW) != "" or cuts.fsck(OW) != "")
                    note = "NOTE: these lines of /loader/loader.conf stay as they are: editor yes (the release has editor no)\n"; bad += [f"{i}: said {out.count(note)} times"] * (out.count(note) != stays or out.count("stay as they are") != stays)
                ok(not bad, f"loader.conf, {what}, two updates from {way}: the release's default, {'the line that stays is named' if stays else 'and nothing else stays'} {bad[:2]}")
            # an update file on such a disk, stopped after each write to the boot partition: the same file finishes it, and so does the next one, or it is refused before it writes
            if what.endswith(("has another default", "has the editor on")) and disk_has != release_has:
                full = recorded(X[0], OA, lambda d: uf_apply(d, files[0])); bad, n, refused = [], 0, 0; at = [k for k, (w, _) in enumerate(full) if w not in ("slot", "flush")]
                # every write by its name, in this order. loader.conf is not among them where the file on the disk is the right one already
                writes = ["mmd /gbos", "mcopy /gbos/update-state.txt", "mmd /gbos/b", "mcopy /gbos/b/initrd.img", *(f"mcopy {M}{x}" for x in ("prev-lapis-quiet.conf", "prev-lapis-debug.conf", "lapis-quiet.conf", "lapis-debug.conf")),
                          *["mcopy /loader/loader.conf"] * (not stays), "mcopy /gbos/b/release.txt", "mdel /gbos/update-state.txt"]
                for k in at:
                    for path, rel in ((files[0], X[1]), (files[1], X[2])):
                        replay(X[0], full[:k + 1], OW); n += 1
                        if path == files[0] and finished(gbu.Installed(gbu.Disk(str(OW)), cuts.scratch())) and holds(rel)(OW) == "":
                            continue                     # it was finished: the same file again would be one more update
                        was = sha(OW); done, why = uf_apply(OW, path)
                        if not done and path != files[0] and "stopped while it changed the boot menu; run that one again" in why and sha(OW) == was:
                            refused += 1; done, why = uf_apply(OW, files[0]); rel = X[1]
                        want = esp_read(rel, E, gbu.LOADER_CONF); want = want.replace(b"editor no", b"editor yes") if stays else want
                        if not done or holds(rel)(OW) or esp_read(OW, E, gbu.LOADER_CONF) != want or cuts.fsck(OW):
                            bad.append((full[k][0], path.name, why[-200:], holds(rel)(OW), esp_read(OW, E, gbu.LOADER_CONF)))
                ok([full[k][0] for k in at] == writes and n == 2 * len(writes) and refused and not bad, f"loader.conf, {what}, an update file stopped after each of its {len(writes)} writes to the boot partition: {n} disks, that file or the next one finishes "
                   f"({refused} times the next one is refused first, nothing written) {len(bad)} {bad[:2]} {[full[k][0] for k in at] if [full[k][0] for k in at] != writes else ''}")
            drop(*X)
        # as a release wrote it: written anew; not a text any more, or not there: the same
        for what, text in (("as a release wrote it", gbu.OUR_LOADERS[0].encode()), ("not a text", rnd("no text", 300)), ("empty", b"")):
            shutil.copy(START["fresh"], OW); esp_write(OW, gbu.LOADER_CONF, text); done, why = own(O1, OW)
            ok(done and esp_read(OW, E, gbu.LOADER_CONF) == esp_read(O1, E, gbu.LOADER_CONF), f"loader.conf {what}: written as the release has it {why}")
        # a changed copy of ours is the default
        shutil.copy(START["fresh"], OW); theirs = put_there(OW, KINDS["a copy of ours"][0]); esp_write(OW, gbu.LOADER_CONF, b"default nosound.conf\ntimeout 9\n"); was = sha(OW)
        tried = [quiet(step, OW, "--image", O1, "--mode", "stick") for step in ("plan", "apply")]; new = as_told(conf_of(OW), tried[1][1])
        ok(all(not d and "but a changed copy of one, and an update makes it start the previous version" in w and "After the update make the copy anew from lapis-quiet.conf, then set it as the default" in w for d, w in tried) and sha(OW) == was, f"the default is a copy of ours: refused with words of its own {tried[1][1]}")
        esp_write(OW, gbu.LOADER_CONF, new.encode()); done, why = own(O1, OW); ok(done and holds(O1)(OW) == "" and not not_as_it_was(OW, theirs), f"the default is a copy of ours: the way out works {why}")
        # rollback has words of its own
        shutil.copy(START["0.3.6 updated once"], OW); theirs = put_there(OW, KINDS["another Linux"][0]); esp_write(OW, gbu.LOADER_CONF, b"default arch.conf\ntimeout 9\n"); was = sha(OW); rc, out = run("rollback", OW)
        ok(rc == 2 and sha(OW) == was and THEIRS in out and "so it is not clear which version you use now" in out and "run the rollback again" in out and "update again" not in out, f"rollback, the default is somebody else's: refused with words of its own {out}")
        esp_write(OW, gbu.LOADER_CONF, as_told(conf_of(OW), out).encode()); rc, out = run("rollback", OW); ok(rc == 0 and not not_as_it_was(OW, theirs) and "timeout 9" in conf_of(OW), f"rollback, the default is somebody else's: the way out works {out[-200:]}")

        # an update file: the update stopped at its last step, and then somebody made another entry the default. The next file finishes the first one
        replay(N, ev1, OW, "mdel /gbos/update-state"); theirs = put_there(OW, KINDS["another Linux"][0]); esp_write(OW, gbu.LOADER_CONF, b"default arch.conf\ntimeout 9\n"); done, why = uf_apply(OW, after_first)
        ok(done and holds(N3)(OW) == "" and conf_of(OW) == "default lapis-quiet.conf\ntimeout 9\n" and not not_as_it_was(OW, theirs), f"update file, the default is somebody else's since the update stopped: finished, and the next one goes in {why} {conf_of(OW)!r}")

        # the one exception: an update is not finished, or something on the boot partition was lost, or its two tables differ
        def patched(img, change):
            v = Vol(cuts.esp(img)); change(v)
            with open(img, "r+b") as fh:
                fh.seek(E); fh.write(v.b)
        nobody = lambda v: next(c for c in range(v.n, 2, -1) if not v.link(0, c))
        entry_of = lambda v, n: v.slot(M + n)[1]
        def empty_end(v):                                # the menu folder gets longer, stopped before the last write
            c, last = nobody(v), v.chain(v.slot("/loader/entries")[1])[-1]
            v.b[v.at(c):v.at(c) + 512] = bytes(512); v.link(0, c, 0x0FFFFFFF); v.link(1, c, 0x0FFFFFFF); v.link(1, last, c)
        def old_mark(v):
            for t in (0, 1):
                v.link(t, 1, v.link(t, 1) & ~0x08000000)
        def lost_debug(v):
            for t in (0, 1):
                v.link(t, entry_of(v, "lapis-debug.conf"), 0)
        STATES = (("an update stopped", None, True), ("an entry is lost", lost_debug, True), ("the tables differ", lambda v: v.link(1, v.slot("/initrd.img")[1], 0), True),
                  ("the free count is wrong", lambda v: struct.pack_into("<I", v.b, 512 + 488, 7), False), ("a cluster belongs to nothing", lambda v: [v.link(t, c, 0x0FFFFFFF) for c in [nobody(v)] for t in (0, 1)], False),
                  ("the tables differ by a cluster that belongs to nothing", lambda v: v.link(1, nobody(v), 0x0FFFFFFF), False), ("an old mark alone", old_mark, False), ("an empty cluster at the end of a folder, in one table", empty_end, False))
        for text in ("default arch.conf\ntimeout 9\n", "preferred arch.conf\ntimeout 9\ndefault arch*\n", "  default \t 'arch.conf'  \ntimeout 9\n"):
            for what, change, goes_on in STATES:
                shutil.copy(START["fresh"], OW); theirs = put_there(OW, KINDS["another Linux"][0])
                if change is None:
                    gbu.FAIL_AT = "metadata"; own(O1, OW); gbu.FAIL_AT = ""
                esp_write(OW, gbu.LOADER_CONF, text.encode()); change and patched(OW, change); was, bad = sha(OW), cuts.fsck(OW)
                (rc, plan), (code, out) = (run(s, OW, "--image", O1, "--mode", "stick") for s in ("plan", "apply")); old_lines = [f'"{x}"' for x in text.splitlines() if "arch" in x]
                note = "NOTE: the boot menu starts lapis-quiet.conf by default "
                if goes_on:
                    before, end = out.partition("\nok ")[0], out.partition("UPDATE OK")[2]
                    want = "timeout 9\ndefault lapis-quiet.conf\n" if text.startswith("preferred") else "default lapis-quiet.conf\ntimeout 9\n"
                    ok(rc == code == 0 and all(note + "after this update" in x and all(y in x for y in old_lines) for x in (plan, before)) and note + "now" in end and all(y in end for y in old_lines) and conf_of(OW) == want,
                       f"the default is somebody else's, {what}, {text!r}: the update goes on, says it first and gives the lines back at the end {rc} {code} {conf_of(OW)!r} {out[-500:]}")
                    ok(holds(O1)(OW) == "" and cuts.fsck(OW) == "" and not not_as_it_was(OW, theirs), f"the default is somebody else's, {what}, {text!r}: the release starts, theirs is as it was {not_as_it_was(OW, theirs)}")
                else:
                    ok(rc == code == 2 and sha(OW) == was and bad and all(y in x for x in (plan, out) for y in (THEIRS, *old_lines)), f"the default is somebody else's, {what}, {text!r}: that is not enough, refused {rc} {code} {out[-300:]}")

        # a rollback has no such exception: it writes no default
        shutil.copy(START["0.3.6 updated once"], OW); put_there(OW, KINDS["another Linux"][0]); esp_write(OW, gbu.LOADER_CONF, b"default arch.conf\n"); patched(OW, lambda v: v.link(1, v.slot("/initrd.img")[1], 0)); was = sha(OW); rc, out = run("rollback", OW)
        ok(rc == 2 and sha(OW) == was and THEIRS in out and "nothing was written" in out, f"rollback, the default is somebody else's and the tables differ: refused before the first write {out[-300:]}")
        # ... also when that update is cut and a second one finishes it
        shutil.copy(START["fresh"], OW); put_there(OW, KINDS["another Linux"][0]); esp_write(OW, gbu.LOADER_CONF, b"default arch.conf\ntimeout 9\n"); patched(OW, lost_debug)
        gbu.FAIL_AT = "bootfiles"; stopped, _ = own(O1, OW); gbu.FAIL_AT = ""; still = conf_of(OW); rc, out = run("apply", OW, "--image", O1, "--mode", "stick")
        ok(not stopped and "default arch.conf" in still and rc == 0 and '"default arch.conf"' in out.partition("UPDATE OK")[2] and holds(O1)(OW) == "", f"the default is somebody else's, the update that goes on is cut: the next one still gives the line back {still!r} {out[-300:]}")

        # a partition more than the release has: refused, as always
        shutil.copy(START["fresh"], OW); table = gbu.gpt_read(gbu.Disk(str(OW))); end = os.path.getsize(OW) // 512 - 2048
        table = [(n, p["start"] // 512, (p["start"] + p["len"]) // 512 - 1, p["type"], p["guid"], p["attrs"]) for n, p in sorted(table.items(), key=lambda x: x[1]["n"])]
        head, tail = gpt_bytes([*table, ("arch", end, end + 2047, LIN_T, str(uuid.UUID(int=99)), 0)], (end + 4096) * 512, str(uuid.UUID(int=7)))
        with open(OW, "r+b") as fh:
            fh.write(head); fh.seek(end * 512); fh.write(bytes(4096 * 512 - len(tail)) + tail)
        was = sha(OW); done, why = own(O1, OW)
        ok(not done and "the disk has partitions the release does not have" in why and sha(OW) == was, f"a disk with one more partition is refused, nothing written: {why}")
        # the last line of defence: no code of the updater deletes or replaces what is not ours, whichever list it is on
        shutil.copy(START["fresh"], OW); theirs = put_there(OW, KINDS["another Linux"][0]); i = gbu.Installed(gbu.Disk(str(OW), write=True), cuts.scratch()); i.begin(); kept = []
        shared = gbu.BoundedMutableFat(i.fat.spec, cuts.scratch(), i.disk.fd); shared.part, shared.stay = i.fat.part, i.fat.stay
        for fat in (i.fat, shared):
            for p in (M + "arch.conf", "/VMLINUZ-LINUX", "/initramfs-linux.img"):
                for what, do in (("delete", fat.delete), ("replace", lambda p: fat.write(p, b"x"))):
                    try:
                        do(p); kept.append(p)
                    except gbu.Failed as e:
                        kept += [] if f"is not the updater's to {what}" in str(e) else [str(e)]
        ok(len(i.fat.stay) == 3 and not kept and not not_as_it_was(OW, theirs), f"own entries: neither class deletes or replaces them {kept}")

        # ---- the installer stick beside the internal disk: ours are three entries and two file names there, everything else stays, and a copy of ours is a stop
        nvme = lambda img: sh("mtype", "-i", stick_of(img), "::/loader/entries/gbos-nvme.conf").replace(b"options ", b"options quiet ")
        with_stick(OB, START["fresh"], "quiet")
        theirs = {**FULL, M + "gbos-nvme-mine.conf": linux("linux /vmlinuz-linux"), "/gbos-nvme/notes.txt": b"mine\n", "/gbos-nvme/other.img": rnd("other", 4000),
                  **{f"/gbos-nvme/{s}/{n}": f"mine {s}\n".encode() for s in "ab" for n in ("release.txt", "notes.txt")}}
        sh("mmd", "-i", stick_of(OB), "::/gbos-nvme/a", "::/gbos-nvme/b"); on_x(OB, theirs); theirs |= {p: d for p, d in on_stick(OB).items() if not re.match(r"/gbos-nvme/|/loader/entries/gbos-nvme", p)}
        copy(OB, OW); ran = [beside((O1, O2)[k % 2], OW) for k in range(4)]
        ok(all(d for d, _ in ran) and not changed(OW, theirs) and cuts.fsck(OW, stick=True) == "", f"installer stick: what is not ours is the same after four updates {[w for _, w in ran if w][:1]} {changed(OW, theirs)}")
        for name, files, words, after in (("a copy of ours", {M + "my-nvme.conf": nvme(OB)}, "my-nvme.conf is not ours, but starts /gbos-nvme/initrd.img and /gbos-nvme/kernel.efi, which this update replaces", "make it anew from gbos-nvme.conf"),
                                   ("a copy of ours that begins like ours", {M + "gbos-nvme-2.conf": nvme(OB)}, "gbos-nvme-2.conf is not ours, but starts", "make it anew from gbos-nvme.conf"),
                                   ("somebody else's under our name", {M + "gbos-nvme-debug.conf": linux("linux /vmlinuz-linux")}, "gbos-nvme-debug.conf has the name of one of our own boot entries, but no release or update wrote it like that", "put it back under a name of its own")):
            copy(OB, OW); on_x(OW, files); was = sha(OW), sha(stick_of(OW)); rc, out = run("apply", OW, "--image", O1, "--mode", "nvme", "--stick-boot", stick_of(OW))
            same = (sha(OW), sha(stick_of(OW))) == was; wrong = typed(out, stick_of(OW), os.path.realpath(stick_of(OW))); n = next(iter(files)).rsplit("/", 1)[1]
            ok(rc == 2 and same and "on the boot menu of the installer stick, " + words in out and after in out and not wrong and on_stick(OW).get(f"/{n}.saved") == files[M + n], f"installer stick, {name}: refused before the first write, and the commands save it {wrong} {out[-400:]}")
            done, why = beside(O1, OW); ok(done and not changed(OW, {p: d for p, d in theirs.items() if p not in files}), f"installer stick, {name}: and then the update goes on {why}")
        copy(OB, OW); beside(O1, OW); on_x(OW, {M + "gbos-nvme-debug.conf": linux("linux /vmlinuz-linux")}); was = sha(OW), sha(stick_of(OW)); rc, out = run("rollback", OW, "--stick-boot", stick_of(OW))
        ok(rc == 2 and (sha(OW), sha(stick_of(OW))) == was and "gbos-nvme-debug.conf has the name of one of our own" in out, f"installer stick, rollback: somebody else's under our name is refused before the first write {out[-300:]}")

    if CUTS_OF in ("", "folder"):
        # ---- the folder grows. First the order of the writes themselves, on a disk whose free clusters are full of old folder entries
        def dirty(img):
            """Every free cluster looks like a folder with a file in it"""
            v = Vol(cuts.esp(img)); d = (b"GHOST   TXT" + bytes([0x20]) + bytes(14) + b"\x00\x10\x09\0\0\0") * 16
            for c in range(2, v.n + 2):
                if not v.link(0, c):
                    v.b[v.at(c):v.at(c) + 512] = d
            with open(img, "r+b") as fh:
                fh.seek(E); fh.write(v.b)

        def growth(events):
            """[(what kind of sectors, number of the flush before them, {place: bytes})] of the writes with which a folder grew: our own ones"""
            v, out, last, now = Vol(cuts.esp(OB)), [], -1, {}
            table = lambda at: next((f"FAT {k + 1}" for k in (0, 1) if v.rsv + k * v.fsz <= at // 512 < v.rsv + (k + 1) * v.fsz), "information" if at // 512 == 1 else "cluster" if at >= v.data else "?")
            for k, (what, s) in enumerate(events):
                if what == "flush":
                    last, now = k, {}
                elif s:
                    now |= s
                    if what == "repair":
                        out = [x for x in out if x[1] != last] + [(sorted({table(at - E) for at in now}), last, now)]
            return out
        for name, fat_class in (("the update's own class", None), ("the shared update's class", gbu.BoundedMutableFat)):
            shutil.copy(START["fresh"], OB); put_there(OB, KINDS["a menu folder without a free place"][0]); dirty(OB); before = places_of(OB)

            def one(d):
                i = gbu.Installed(gbu.Disk(str(d), write=True), cuts.scratch())
                i.begin()
                fat = i.fat
                if fat_class:
                    fat = fat_class(i.fat.spec, cuts.scratch(), i.disk.fd); fat.part, fat.stay = i.fat.part, i.fat.stay
                i.fat.delete(M + "lapis-debug.conf")     # without a flush of its own: nothing may take that cluster yet
                fat.write(M + "a-name-that-needs-more-room-than-that.conf", b"title x\n"); i.disk.sync_drop()
                return True, ""
            ev = recorded(OB, OA, one); steps = growth(ev); told = [x for x, _, _ in steps]
            steps = steps or [([], 0, {})]               # no write of our own at all: the check below says so, instead of an IndexError
            flushed = any(w.startswith("mdel") for w, _ in ev[:steps[0][1]]) and all(ev[since + 1][0] == "repair" and next(w for w, _ in ev[since + 1:] if w != "repair") == "flush" for _, since, _ in steps)      # and no mtools in between
            ok(before == (1, 16) and told == [["FAT 2", "cluster"], ["FAT 1", "information"], ["FAT 2"], ["FAT 1"]] and flushed,
               f"a folder grows, {name}: a flush; the empty cluster and its end mark in FAT 2; that in FAT 1; the link in FAT 2; the link in FAT 1; a flush after each: {told} {flushed}")
            c = cuts.reader(OA)[1]; v, was = Vol(cuts.esp(OA)), Vol(cuts.esp(OB))
            ok(places_of(OA)[0] == 2 and cuts.fsck(OA) == "" and not c.problems and [v.link(t, 1) for t in (0, 1)] == [was.link(t, 1) for t in (0, 1)], f"a folder grows, {name}: two clusters, in order for both readers, the mark for clean as it was {cuts.fsck(OA)}")
            # every state on the way: at most one cluster belongs to nobody, no file is lost, both readers say the same. Then the bad ones: a sector that was
            # not on the disk yet is full of rubbish, one of them alone or every one of that step; from each the next update gets everything back
            odd, n, new = [], 0, set(cuts.reader(OA)[1].files) - set(cuts.reader(OB)[1].files)
            there = set(cuts.reader(OB)[1].files) - {M + "lapis-debug.conf"}; jobs, rng = [], random.Random(5)
            for kinds, since, pending in steps:
                for some in range(2 ** min(len(pending), 4)):
                    replay(OB, ev[:since], OW, patch={at: b for i, (at, b) in enumerate(sorted(pending.items())) if some >> i & 1}); c = cuts.reader(OW)[1]; n += 1
                    (W / "own-esp").write_bytes(cuts.esp(OW)); r = subprocess.run(["fsck.fat", "-n", W / "own-esp"], capture_output=True, text=True)
                    allowed = [p for p in c.problems if not re.fullmatch(r"1 KiB belong to no file|the two copies of the file table differ|the free space it says it has is wrong", p)]
                    if allowed or c.lost or c.dropped or not there <= set(c.files) or bool(c.problems) != bool(r.returncode):
                        odd.append((kinds, some, c.problems, r.returncode, r.stdout[-200:]))
                for bad in [[at] for at in pending] + [list(pending)]:
                    for rubbish in (rng.randbytes(512), b"\xff" * 512, bytes(512)):
                        for rest in (pending, {}):
                            jobs.append((kinds, len(bad), ev[:since], {**rest, **{at: rubbish for at in bad}}))
            ok(n == 12 and not odd, f"a folder grows, {name}: {n} states on the way, each at most a cluster that belongs to nobody, and fsck.fat says the same {odd[:2]}")
            theirs, lost = {p.lower(): esp_read(OB, E, p) for p in KINDS["a menu folder without a free place"][0]}, []
            work = [(lambda out, j=j: replay(OB, j[2], out, patch=j[3]), lambda img: own(O1, img), lambda img: holds(O1)(img) or " ".join(not_as_it_was(img, theirs))) for j in jobs]
            for j, (_, result, why) in zip(jobs, cuts.each(work)):
                lost += [] if result == "finished" else [(j[0], j[1], result, why[-200:])]
            ok(len(jobs) > 40 and not lost, f"a folder grows, {name}, sectors not yet flushed are full of rubbish, one alone or all of a step: {len(jobs)} disks, the next update finishes on each and theirs is as it was; not on {len(lost)} {lost[:2]}")
        # no free cluster: known before the first write, and never in the middle; a stopped one always has room to be finished
        low = gbu.rehearse(dict(size=512, free=20, places={"": [None] * 16}, long={}, clusters={"/old": 9}), [("/new", 4096), ("/old", 4608)])
        ok(low == ({}, 3), f"the room at the worst moment: a file that is replaced goes only when the new one is there: {low}")      # 20 - 8 - 9, not 20 - 8
        def room_left(img, left):
            n = gbu.Fat(f"{img}@@{E}", W).free()[0] - left
            sh("mcopy", "-i", f"{img}@@{E}", "-", "::/mine.bin", data=bytes(n))
        for name, start, files in (("another Linux with a long name", "fresh", {M + "another-linux-with-a-long-name.conf": linux("linux /vmlinuz-linux"), **kernel}), ("nothing of its own", "0.3.6 updated once", {}), ("v0.1.0 and a copy", "v0.1.0", {M + "my.conf": quiet_of})):
            seen, wrong, least = collections.Counter(), [], None
            for left in (0, 512, 1024, 4096, 9216, 12288, 16384, 17920, 18432, 18944, 24576, 32768, 409600):
                shutil.copy(START[start], OB); put_there(OB, files); room_left(OB, left); shutil.copy(OB, OW); was = sha(OW)
                step = [quiet(s, OW, "--image", O1, "--mode", "stick", *(("--without-fallback",) if s == "apply" else ())) for s in ("plan", "apply")]
                seen[tuple(d for d, _ in step)] += 1
                if not step[1][0] and (sha(OW) != was or not ("too little free room for this update" in step[1][1] or start == "v0.1.0" and "my.conf is not ours, but starts /initrd.img, which this update replaces" in step[1][1]) or "nothing was written" not in step[1][1] or step[0][0]):
                    wrong.append((left, step))
                if step[1][0] and least is None:
                    least = left; shutil.copy(OB, OA); full = recorded(OA, OW, lambda d: own(O1, d, "--without-fallback"))
                    for k in [k for k, (w, _) in enumerate(full) if w.startswith("m")]:
                        replay(OA, full[:k + 1], OW)
                        if finished(gbu.Installed(gbu.Disk(str(OW)), cuts.scratch())) and holds(O1)(OW) == "":
                            continue                     # not the same update any more: the next one replaces what a copy starts
                        done, why = own(O1, OW, "--without-fallback")
                        if not done or holds(O1)(OW):
                            wrong.append((left, f"stopped after {full[k][0]}", why[-200:]))
            ok(set(seen) == {(True, True), (False, False)} and not wrong, f"little room, {name}: refused before the first write, or it goes through, and after a stop as well; accepted from {least} bytes on {dict(seen)} {wrong[:2]}")
        # the plan says whether a folder has to grow, and the update does just that
        for name, start, files, want in (("fresh", "fresh", {}, 0), ("v0.1.0", "v0.1.0", {}, 0), ("a long name", "fresh", KINDS["a copy of ours with a long name"][0], 1), ("two copies", "fresh", KINDS["two copies of ours"][0], 1),
                                         ("no free place", "fresh", KINDS["a menu folder without a free place"][0], 1), ("a full main folder", "fresh", {f"/F{i}.TXT": b"x" for i in range(11)}, 1)):
            shutil.copy(START[start], OW); put_there(OW, files); clusters = lambda: sum(len(x) // 16 for p, x in cuts.reader(OW)[1].layout()["places"].items() if p in ("", "/loader/entries"))
            was = clusters(); rc, plan = run("plan", OW, "--image", O1, "--mode", "stick"); done, why = own(O1, OW); told = len(re.findall("is full and gets longer by 512 bytes", plan))
            ok(rc == 0 and done and told == clusters() - was == want, f"the plan names a folder that grows, {name}: {told}, and it grew by {clusters() - was} {why}")

        # when a folder grows: always by our own writes, before the first old name goes, and never while the disk's own menu starts nothing
        def unchained(before, events, known):
            """(how often a folder that was there got longer, [what is wrong with that])"""
            out, grew, gone = [], 0, False
            for side in (0, 1) if stick_of(before).exists() else (0,):
                data = bytearray(stick_of(before).read_bytes() if side else cuts.esp(before)); start = BESIDE if side else E

                def folders():
                    c = gbu.FatCheck(lambda o, n: bytes(data[o:o + n]), len(data), "a state on the way", stick=bool(side))
                    return {p: len(x) for p, x in {"/": c._pick(c.root, None)[0], **c.folders}.items()}
                was, gone, state = folders(), False, W / "own-state"
                wrote = False                            # mtools has written on the stick already
                for what, sectors in events:
                    hit = {at - start: b for at, b in (sectors or {}).items() if 0 <= at - start < len(data)}
                    if not hit:
                        continue
                    with open(state, "wb") as fh:
                        fh.truncate(E + ESP_LEN); fh.seek(E); fh.write(data if not side else cuts.esp(before))
                    for at, b in hit.items():
                        data[at:at + len(b)] = b
                    now = folders(); longer = [p for p in was if now.get(p, 0) != was[p]]; grew += len(longer)
                    out += [(what, longer, "by mtools")] * bool(longer and what.startswith("m")) + [(what, longer, "after the first old name went")] * bool(longer and gone)
                    out += [(what, longer, "while the disk starts nothing")] * bool(longer and not side and not starts(state, known, alone=True))
                    out += [(what, longer, "after mtools wrote on the stick")] * bool(longer and side and wrote)      # all of it up front, not one name at a time
                    wrote = wrote or what.startswith("m")
                    gone = gone or what.startswith("mdel ") and "update-state" not in what; was = now
            return grew, out
        full_menu = {**KINDS["a menu folder without a free place"][0], M + "X.TXT": b"x"}       # without our debug entry, which the update writes at the end
        # both main folders are exactly full: 16 places
        for name, start, rel, files, extra in (("room for one version", S, S1, full_menu, ["--without-fallback"]), ("a full main folder", START["fresh"], O1, {f"/F{i}.TXT": b"x" for i in range(11)}, []), ("both", S, S1, {**full_menu, **{f"/F{i}.TXT": b"x" for i in range(9)}}, ["--without-fallback"])):
            shutil.copy(start, OB); start == S and sh("mdel", "-i", f"{OB}@@{E}", "::" + M + "lapis-debug.conf"); put_there(OB, files); ev = recorded(OB, OA, lambda d: own(rel, d, *extra)); known = pairs_of(OB) | pairs_of(OA); grew, wrong = unchained(OB, ev, known)
            ok(grew == (2 if name == "both" else 1) and not wrong, f"a folder grows before the first old name goes, {name}: {grew} {wrong[:2]}")
        with_stick(OB, START["fresh"], "quiet"); on_x(OB, FULL); ev = recorded(OB, OA, lambda d: beside(O1, d)); grew, wrong = unchained(OB, ev, pairs_of(OB) | pairs_of(OA))
        ok(grew and not wrong, f"a folder of the installer stick grows before the first old name goes: {grew} {wrong[:2]}")
        stick_theirs = {p: d for p, d in on_stick(OB).items() if not re.match(r"/gbos-nvme/|/loader/entries/gbos-nvme", p)}; had = len(cuts.failed)
        n, _ = cuts.check("installer stick, own entries", OB, ev, lambda img: beside(O1, img), lambda img: holds(O1)(img) or " ".join(changed(img, stick_theirs)), CUTS * 4)
        ok(n > 30 * CUTS and cuts.sticks and len(cuts.failed) == had, f"cuts, installer stick with entries of its own: {n} disks, {cuts.sticks} with a torn stick; {len(cuts.failed) - had} not finished {cuts.failed[had:][:2]}")

        # ---- the recorded cuts: whole sectors lost, none damaged. After each: the disk itself starts a version, nothing of theirs is gone or changed, and the same update finishes
        dark = W / "own-cuts"
        # the second update after one by this updater, with what was there before the first. A copy of ours is a stop then; the update that is cut comes after the commands of its message
        SECOND = {}
        for i, (name, saves) in enumerate((("another Linux", []), ("a menu folder without a free place", []), ("a copy of ours", ["nosound.conf"]), ("two copies of ours", ["a.conf", "b.conf"]))):
            key, img = f"this updater once, {name}", W / f"own-t{i}.img"; START[key] = img; shutil.copy(START["fresh"], img); theirs = put_there(img, KINDS[name][0]); done, why = own(O1, img); bad = ""
            if saves:
                rc, out = run("plan", img, "--image", O2, "--mode", "stick"); bad = (rc != 2 and "no stop") or typed(out, f"{img}@@{E}", esp_device(img)) or saved(img, theirs, saves)
                theirs = {f"/{n}.saved": theirs[(M + n).lower()] for n in saves}
            ok(done and not bad and not not_as_it_was(img, theirs), f"a first update by this updater, {name} {why} {bad}"); SECOND[key] = theirs
        for name, start in (("nothing of its own", "fresh"), ("nothing of its own", "v0.1.0"), *((n, "fresh") for n in KINDS), ("a copy of ours", "v0.1.0"), ("two copies of ours", "v0.1.0"),
                            ("another Linux", "0.3.6 updated once"), ("a menu folder without a free place", "0.3.6 updated once"), ("long names, in a folder of their own", "0.3.6 updated twice"),
                            ("a copy of ours with a long name", "0.3.6 updated once"), *(("the second update", x) for x in SECOND)):
            shutil.copy(START[start], OB); theirs = SECOND.get(start) or put_there(OB, KINDS[name][0] if name in KINDS else {}); dirty(OB)
            rel = O2 if start in SECOND or start == "0.3.6 updated once" else O1; ev = recorded(OB, OA, lambda d: own(rel, d)); known = pairs_of(OB) | pairs_of(OA)
            dark.write_text("")

            def then(img):
                with open(dark, "a") as f:
                    f.write("dark " * (not starts(img, known, alone=True)) + "theirs " * bool(not_as_it_was(img, theirs)))
                return (True, "") if finished(gbu.Installed(gbu.Disk(str(img)), cuts.scratch())) and holds(rel)(img) == "" else own(rel, img)
            had = len(cuts.failed); n, torn = cuts.check(f"own entries, {name}", OB, ev, then, lambda img: equals(OA)(img) or " ".join(not_as_it_was(img, theirs)), CUTS * 4); new, seen = cuts.failed[had:], collections.Counter(dark.read_text().split())
            grew, wrong = unchained(OB, ev, known)
            ok(n > 30 * CUTS and torn and not new and not seen and not wrong and not not_as_it_was(OA, theirs), f"cuts, {start}, {name}: {n} disks with whole sectors lost, none damaged, {torn} torn; after {seen['dark']} the disk starts nothing, after {seen['theirs']} something of theirs is not as it was; {len(new)} not finished {new[:2]} {wrong[:2]}")
    if CUTS_OF in ("", "own", "folder"):
        drop(O1, O2, O3, O4, OW, OA, OB, W / "own-esp", W / "own-state", W / "own-cuts", *START.values(), *map(stick_of, (OW, OA, OB)))
    if CUTS_OF in ("own", "folder"):
        finish()

    DI, D1, DT, DR2, T, T1 = (W / f"cuts-{n}.img" for n in ("i", "i1", "it", "ir", "two", "two1"))
    if CUTS_OF in ("", "stick"):                     # two menu entries, as every image since v0.2.0 has them; the others here have three
        make_release(T, vendor="v1", plain=False); make_release(T1, vendor="v2", plain=False, timeout=4)
    for name, start, rel, default in (("both versions", N, N1, "quiet"), ("one version", S, S1, "quiet"), ("both versions, two entries, debug the default", T, T1, "debug")) if CUTS_OF in ("", "stick") else ():
        with_stick(DI, start, default)
        beside = lambda d: quiet("apply", d, "--image", rel, "--mode", "nvme", "--stick-boot", stick_of(d))
        name = "internal disk with the installer stick, room for " + name
        ev = ev0 = recorded(DI, D1, beside)
        known = {(esp_read(DI, E, "/kernel.efi"), esp_read(DI, E, "/initrd.img")), (esp_read(D1, E, "/gbos/b/kernel.efi") if esp_has(D1, E, "/gbos/b/kernel.efi") else esp_read(D1, E, "/kernel.efi"), esp_read(D1, E, "/gbos/b/initrd.img"))}
        ok(starts(DI, known) and starts(D1, known), "cuts: the disk starts before and after the update")
        again_, good = again(beside, D1, rel)
        dark = W / "nothing-starts"

        def then(img):
            if not starts(img, known, alone=True):
                with open(dark, "a") as f:
                    f.write("disk " if starts(img, known) else "all ")
            return again_(img)
        dark.write_text("")
        report(name + ", the same again", DI, ev, then, good, CUTS)
        until = collections.Counter(dark.read_text().split())
        ok(not until["all"] and (start != T or not until["disk"]), f"cuts, {name}: the disk or its stick starts a version after every cut"
           f"{', the disk alone as well' if start == T else ''} (the disk alone nothing: {until['disk'] + until['all']}, the stick neither: {until['all']})")
        if start != S:                               # the menu is switched, and the next run is made from another stick
            replay(DI, ev, DT, "mdel /gbos/update-state")
            shutil.copy(stick_of(DI), stick_of(DT))
            done, why = again_(DT)
            ok(done and not good(DT), f"{name}, the same again from a stick that was just written: {good(DT) if done else why}")
        if default == "debug":                       # cut while the file that knows the default entry is deleted: the second table still has it
            k = max(k for k, (w, _) in enumerate(ev0) if w == "mdel /gbos/update-state.txt")
            v = Vol(cuts.esp(DI)); second = range(E + (v.rsv + v.fsz) * 512, E + (v.rsv + 2 * v.fsz) * 512)
            replay(DI, ev0[:k], DT, patch={at: b for at, b in ev0[k][1].items() if at not in second})
            i = gbu.Installed(gbu.Disk(str(DT)), cuts.scratch()); lost = i.torn and not i.progress
            done, why = again_(DT)
            ok(lost and done and not good(DT), f"{name}, cut while the progress file is deleted: {good(DT) if done else why} {lost}")
        # the repair of the stick cut as well
        torn = [(what, base, c) for what, base, some in windows(ev, random.Random(9), 12) for c in some if cuts.torn(replay(DI, base, DT, patch=c), stick=True)]
        ok(len(torn) > 3, f"cuts: {len(torn)} torn sticks to repair")
        for k, (what, base, c) in enumerate(torn[::max(1, len(torn) // (1 + CUTS // 3))]):
            ev = recorded(replay(DI, base, DT, patch=c), DR2, beside)
            wrote = [w for w, _ in ev]
            ok("repair stick" in wrote and "mcopy /gbos-nvme/a/kernel.efi" not in wrote[:wrote.index("repair stick")], f"cuts: a stick cut at '{what[:60]}' is repaired before mtools writes it")
            report(f"{name}, during the repair of the stick ({k + 1})", DT, ev, again_, good, CUTS, seed=k, only="repair stick")
        # random damage of the stick, before the update and while the disk itself starts nothing or only the new version
        for what, until in (("before the update", None), ("a stopped update", "mcopy /loader/entries/lapis-quiet" if start != S else "mcopy /gbos/b/kernel")):
            copy(DI, DT) if until is None else replay(DI, ev0, DT, until)
            its_own = lambda img: {n: x for n, x in on_stick(img).items() if not re.match(r"/gbos-nvme/|/loader/entries/gbos-nvme", n, re.I)}
            before = its_own(DT)                     # undamaged: what our reader leaves out of a damaged one has to be missed here

            def then(img):
                try:
                    then.own = its_own(img)
                except gbu.Refuse:
                    then.own = None                  # and the update has to refuse as well
                return beside(img)

            def whole(img):
                now = on_stick(img)
                gone = [n for n, x in before.items() if n not in now and x not in now.values()]      # a wrong letter in a long name is a new name
                return holds(rel)(img) or ("" if then.own is not None and all(now.get(n) == x for n, x in then.own.items()) else "a file of the stick's own is not what it was") \
                    or (f"the stick's own {gone} are lost" if gone else "")
            seen = cuts.random(f"{name}, random damage of the stick, {what}", DT, damage, then, whole, some := int(os.environ.get("GBOS_UPDATE_DAMAGE", "40")), 3, stick=True)
            ok(not seen["failed"] and seen["finished"] and (seen["refused"] or some < 40), f"{name}, random damage of the stick, {what}: {dict(seen)} {'; '.join(cuts.failed[-3:]) if seen['failed'] else ''}")
        drop(DI, D1, DT, DR2)
    if CUTS_OF in ("", "stick"):
        drop(T, T1)

    @contextlib.contextmanager
    def as_block(img):
        """(path, MAJ:MIN) of a disk image as a block device, which the updater treats otherwise than a file: a loop device if root
        asks for it (GBOS_TEST_BLOCK_LOOP=1), else the file itself, of which the updater is told that it is one"""
        if os.environ.get("GBOS_TEST_BLOCK_LOOP") == "1" and os.geteuid() == 0:
            loop = sh("losetup", "--find", "--show", img).decode().strip()
            try:
                st = os.stat(loop)
                yield loop, f"{os.major(st.st_rdev)}:{os.minor(st.st_rdev)}"
            finally:
                sh("losetup", "--detach", loop)
            return
        real, own = {f: getattr(os, f) for f in ("stat", "fstat")}, os.stat(img)

        def told(f):
            def stat_(*a, **k):
                st = real[f](*a, **k)
                if (st.st_dev, st.st_ino) != (own.st_dev, own.st_ino):
                    return st
                return types.SimpleNamespace(st_mode=0o060660, st_dev=st.st_dev, st_ino=st.st_ino, st_rdev=os.makedev(259, 0))
            return stat_
        with mock.patch.object(os, "stat", told("stat")), mock.patch.object(os, "fstat", told("fstat")), mock.patch.object(fcntl, "ioctl"):
            yield img, "259:0"

    # the disk starts nothing, and the stick lost its copy of the version that ran: it says so. With another stick it says so too
    with_stick(DI, S, "quiet")
    ev = recorded(DI, D1, lambda d: quiet("apply", d, "--image", S1, "--mode", "nvme", "--stick-boot", stick_of(d)))
    replay(DI, ev, DT, "mcopy /gbos/b/kernel")
    for n in ("kernel.efi", "initrd.img", "both, and the disk lost the entry that starts by default"):
        if n[:4] == "both":                          # before any update: another entry still starts slot a, so there is no room beside it
            copy(DI, DT); v = Vol(cuts.esp(DT)); at, _, parts = v.slot("/loader/entries/lapis-quiet.conf")
            for p in (at, *parts):
                v.b[p] = 0xE5
            with open(DT, "r+b") as fh:
                fh.seek(E); fh.write(v.b)
            for f in ("kernel.efi", "initrd.img"):
                sh("mdel", "-i", stick_of(DT), "::/gbos-nvme/" + f)
        else:
            sh("mdel", "-i", stick_of(DT), "::/gbos-nvme/a/" + n)
        was = sha(DT), sha(stick_of(DT)); done, why = quiet("apply", DT, "--image", S1, "--mode", "nvme", "--stick-boot", stick_of(DT))
        ok(not done and "slot a, which ran before the update, are on neither the internal disk nor this installer stick" in why and "nothing was written" in why and was == (sha(DT), sha(stick_of(DT))), f"no copy of the version that ran, {n} is gone: {why}")
        # the way out that it names, word for word; then the stick is good for the next update again
        way = re.search(r"gbos-update\.py (apply DISK [^.]*)\.", why).group(1)
        with as_block(DT) as (disk, number):         # as on a real disk: without --rdev it writes nothing
            no, short = quiet("apply", disk, "--image", S1, "--mode", "nvme", "--without-fallback")
            ok(not no and "only written with --rdev" in short and sha(DT) == was[0], f"a block device without --rdev is refused: {short}")
            done, why = quiet(*({"DISK": disk, "MAJ:MIN": number, "IMAGE": S1}.get(x, x) for x in way.split()))
        ok(done and holds(S1)(DT) == "" and cuts.fsck(DT) == "", f"no copy of the version that ran, {n} is gone: the way out that the refusal names ends with a disk that starts {why}")
        done, why = quiet("apply", DT, "--image", S, "--mode", "nvme", "--stick-boot", stick_of(DT))
        ok(done and holds(S)(DT) == "" and cuts.fsck(DT, True) == "", f"no copy of the version that ran, {n} is gone: and the next update takes the stick again {why}")
        replay(DI, ev, DT, "mcopy /gbos/b/kernel")
    guides = [re.findall(r"gbos-update\.py (apply /dev/[^`]*--without-fallback)`", (ROOT / "docs" / g).read_text()) for g in ("UPGRADE.en.md", "UPGRADE.md")]
    ok([[re.sub("<[^>]*>", "IMAGE", re.sub("/dev/<[^>]*>", "DISK", x)) for x in g] for g in guides] == [[way]] * 2, f"both guides name the same way out: {guides}")
    # every record of the folder where the stick has its own entries beside ours: deleted, or an end of the folder too early
    own = lambda: [esp_has(stick_of(DT), 0, p) and esp_read(stick_of(DT), 0, p) for p in ("/loader/entries/gbos-%s.conf" % n for n in ("install", "update", "install-nomodule"))]
    copy(DI, DT); clean, mine, seen, bad = Vol(stick_of(DT).read_bytes()), own(), {True: 0, False: 0}, []
    for at in [clean.at(c) + i for c in clean.chain(clean.slot("/loader/entries")[1]) for i in range(0, 512, 32) if clean.b[clean.at(c) + i]]:
        for b in (0, 0xE5):
            copy(DI, DT)
            with open(stick_of(DT), "r+b") as fh:
                fh.seek(at); fh.write(bytes([b]))
            was = sha(DT), sha(stick_of(DT))
            done, why = quiet("apply", DT, "--image", S1, "--mode", "nvme", "--stick-boot", stick_of(DT))
            seen[done] += 1
            if not (holds(S1)(DT) == "" and own() == mine and cuts.fsck(DT, True) == "" if done else "REFUSED" in why and "nothing was written" in why and was == (sha(DT), sha(stick_of(DT)))):
                bad.append(f"{at:#x} is {b:#x}: {done} {why[-200:]}")
    ok(all(mine) and not bad and seen[True] > 3 and seen[False] > 10, f"the stick's own entries are never lost with a damaged one: {seen[True]} updated, {seen[False]} refused {bad[:3]}")
    # a folder that is wiped looks like an empty one: what the stick needs itself is missed all the same
    for what, first in (("main folder", clean.root), ("folder of the entries", clean.slot("/loader/entries")[1])):
        copy(DI, DT)
        with open(stick_of(DT), "r+b") as fh:
            for c in clean.chain(first):
                fh.seek(clean.at(c)); fh.write(bytes(512) if what[0] == "m" else bytes(clean.b[clean.at(first):clean.at(first) + 64] if c == first else b"").ljust(512, b"\0"))
        was = sha(DT), sha(stick_of(DT)); done, why = quiet("apply", DT, "--image", S1, "--mode", "nvme", "--stick-boot", stick_of(DT))
        ok(not done and "which the stick itself needs, is not there" in why and "nothing was written" in why and was == (sha(DT), sha(stick_of(DT))), f"the stick's {what} is wiped: refused: {why}")
    # an entry of somebody else behind ours, of which only the short name is left behind a folder end that is too early
    copy(DI, DT); sh("mcopy", "-i", stick_of(DT), "-", "::/loader/entries/zz-own.conf", data=b"title z\n")
    v = Vol(stick_of(DT).read_bytes()); at, _, parts = v.slot("/loader/entries/zz-own.conf")
    v.b[parts[0]], v.b[parts[0] - 32] = 0xE5, 0
    stick_of(DT).write_bytes(v.b); was = sha(DT), sha(stick_of(DT))
    done, why = quiet("apply", DT, "--image", S1, "--mode", "nvme", "--stick-boot", stick_of(DT))
    ok(len(parts) == 1 and not done and "a file in /loader/entries that an update does not write is damaged" in why and was == (sha(DT), sha(stick_of(DT))), f"the stick: a short name that is not ours is refused: {why}")
    # the stick starts the new version before the disk's own menu does. Wherever it stops: as soon as the stick starts it, no
    # older release may follow, and before that one may
    make_release(NEW := W / "cuts-new.img", vendor="v2", build=16452300); make_release(OLD := W / "cuts-old.img", vendor="v3")
    on = lambda rel, d: quiet("apply", d, "--image", rel, "--mode", "nvme", "--stick-boot", stick_of(d))
    def fill_esp(img, data):
        with open(img, "r+b") as fh:
            fh.seek(E); fh.write(data)
    R0, R1 = W / "cuts-r.img", W / "cuts-r1.img"      # DI stays what it is, the checks after this one need it
    with_stick(R0, N, "quiet"); ev_ = recorded(R0, R1, lambda d: on(NEW, d)); new = {(esp_read(R1, E, "/kernel.efi"), esp_read(R1, E, "/gbos/b/initrd.img"))}; let_in, seen = [], {True: 0, False: 0}
    # the reader of starts(): the folder of the entries has grown by a cluster, and that one is free in the first table. The
    # firmware takes the folder for empty (systemd-boot: "No loader found"), mtools does not read it
    copy(R1, DT); v, x = Vol(cuts.esp(DT)), Vol(stick_of(DT).read_bytes()); folder = v.chain(v.slot("/loader/entries")[1]); v.link(0, folder[-1], 0); fill_esp(DT, v.b)
    reads = [starts(R1, new, alone=True), starts(DT, new, alone=True), starts(DT, new, alone=True, whole=False), esp_has(DT, E, "/loader/entries/lapis-quiet.conf"), starts(DT, new)]
    x.link(0, x.chain(x.slot("/loader/entries")[1])[-1], 0); stick_of(DT).write_bytes(x.b)
    ok(len(folder) == 2 and reads == [True, False, True, False, True] and not starts(DT, new), f"cuts: a folder without an end mark starts nothing: {len(folder)} {reads}")
    for what, base, some in windows(ev_, random.Random(9), 1):
        replay(R0, base, DT, patch=some[0]); ran = starts(DT, new, whole=False)
        done, why = on(OLD, DT); seen[ran] += 1
        if ran and (done or "older Google build" not in why):
            let_in.append(f"{what[:80]}: {why[-200:]}")
    ok(min(seen.values()) > 3 and not let_in, f"ran last, started from the stick: an older release stays out ({seen}) {let_in[:3]}")
    # the same stopped by 0.3.6, which writes the slot's record last, and a progress file without the build that ran last
    def by_036(img):
        text = esp_read(img, E, "/gbos/update-state.txt"); esp_write(img, "/gbos/update-state.txt", text[:text.index(b"default ")])
        if esp_has(img, E, "/gbos/b/release.txt"):
            sh("mdel", "-i", f"{img}@@{E}", "::/gbos/b/release.txt")
    switched = "mcopy /loader/entries/(prev-|lapis-)"
    def tear_file(v): v.b[v.slot("/gbos/b/initrd.img")[0] + 26] ^= 0xFF
    def tear_state(v): v.b[v.at(v.slot("/gbos/update-state.txt")[1])] ^= 0xFF
    def lose_state(v): v.b[v.slot("/gbos/update-state.txt")[0] + 26] ^= 0xFF
    for what, until, harm, want in (("before the slot has its initrd", "mcopy /gbos/b/initrd", None, True), ("the stick starts the new version", switched, None, False),
                                    ("the stick starts the new version, whose initrd is damaged", switched, tear_file, False),
                                    ("the stick starts the new version and the progress file is damaged", switched, tear_state, False),
                                    ("the stick starts the new version and the progress file is lost", switched, lose_state, False)):
        replay(R0, ev_, DT, until); by_036(DT)
        if harm:
            v = Vol(cuts.esp(DT)); harm(v); fill_esp(DT, v.b)
        i = gbu.Installed(gbu.Disk(str(DT)), cuts.scratch()); seen = i.resume, i.current, i.build; was = sha(DT), sha(stick_of(DT)); done, why = on(OLD, DT)
        ok(seen == (None if harm in (tear_state, lose_state) else "b", "a", 16452207) and (done and holds(OLD)(DT) == "" if want else not done and "older Google build" in why and "(16452300)" in why and
            (seen[0] is None or "Finish that one first: run the same update again" in why) and was == (sha(DT), sha(stick_of(DT)))),
           f"ran last, stopped by 0.3.6, {what}: an older release {'may follow' if want else 'stays out'} {why}")
        if not want:
            done, why = on(NEW, DT); ok(done and holds(NEW)(DT) == "", f"ran last, stopped by 0.3.6, {what}: the same release finishes it {why}")
    # 0.3.6 let an older Google build in at 5 stops of the system's own disk and at 12 with the installer stick: the new version could
    # start already, and nobody asked. Here it runs as it was published (tag v0.3.6), and it still does that on these disks. Stopped
    # after every single write, its own and this updater's: refused by plan and apply, the old build and one between, with nothing
    # written; the same release finishes it. This updater has fewer such stops: it writes the slot's record before an entry starts the
    # slot, and loader.conf only when that changes. The control is the update without a stop
    replay(R0, ev_, DT, "mdel /gbos/update-state"); done, why = on(OLD, DT)
    ok(not done and "going back needs a fresh install. The last update here has not finished: run the same update again" in why, f"ran last, the whole menu is new, the update is not finished: an older release stays out, and it says what to do: {why}")
    copy(R1, DT); done, why = on(OLD, DT)
    ok(not done and "going back needs a fresh install" in why and "run the same update again" not in why, f"ran last, after the whole update: an older release stays out: {why}")
    make_release(MID := W / "cuts-mid.img", vendor="v4", build=16452250)
    e036 = __import__("types").ModuleType("gbu036"); src036 = (ROOT / "tests/update/fixtures/gbos-update-0.3.6.py.txt").read_bytes()
    ok(hashlib.sha256(src036).hexdigest() == "6ad3e709faa17e33b9d20397ca058af4dd4dcf347733735de1b91fda2da1987e", "ran last: the updater of 0.3.6 is the published one")
    e036.__file__ = str(ROOT / "install/gbos-update.py"); exec(compile(src036, "gbos-update-0.3.6", "exec"), e036.__dict__)
    own = lambda rel, d, engine=gbu, step="apply": quiet(step, d, "--image", rel, "--mode", "stick", engine=engine)
    both = lambda rel, d, engine=gbu, step="apply": quiet(step, d, "--image", rel, "--mode", "nvme", *(("--stick-boot", stick_of(d)) if step == "apply" else ()), engine=engine)
    for name, start, put, expected in (("the system's own disk", N, own, {"this updater": 4, "0.3.6": 5}), ("the internal disk with the installer stick", R0, both, {"this updater": 10, "0.3.6": 12})) if CUTS_OF != "named" else ():
        for writer, engine in (("this updater", gbu), ("0.3.6", e036)):
            events = recorded(start, R1, lambda d: put(NEW, d, engine), engine); stops, wrong, old_let_in, before = 0, [], 0, None
            for k in range(1, len(events) + 1):
                if not events[k - 1][1]:             # a flush: the same disk as one write earlier
                    continue
                replay(start, events[:k], DT); left = esp_has(DT, E, "/gbos/update-state.txt")
                if not (starts(DT, new, whole=False) if start == R0 else "b" in menu_slots(DT, E).values()):
                    continue
                stops += left; was = before = sha(DT), start == R0 and sha(stick_of(DT)); at = f"stop {k} after '{events[k - 1][0]}'"
                for rel, step in ((OLD, "plan"), (OLD, "apply"), (MID, "plan"), (MID, "apply")):
                    done, why = put(rel, DT, step=step)
                    if done or "older Google build" not in why or left and "run the same update again" not in why or \
                            was != (sha(DT), start == R0 and sha(stick_of(DT))):
                        wrong.append(f"{at}, {step} {rel.name}: {done} {why[-160:]}")
                done, why = put(NEW, DT)
                if not done or holds(NEW)(DT):
                    wrong.append(f"{at}, the same again: {why[-160:]}")
                if writer == "0.3.6":
                    replay(start, events[:k], DT); done, why = put(OLD, DT, e036); old_let_in += done and left
                    if not left and (done or "older Google build" not in why):
                        wrong.append(f"{at}, 0.3.6 itself after the whole update: {done} {why[-160:]}")
            ok(stops == expected[writer] and before and not left and old_let_in == (stops if writer == "0.3.6" else 0) and not wrong,
               f"ran last, {name}, written by {writer}: no older build at any stop where the new version can start: {stops} stops, 0.3.6 let it in at {old_let_in} {wrong[:3]}")
    replay(R0, ev_, DT, "mcopy /gbos/b/release"); done, why = on(OLD, DT)
    ok(done and holds(OLD)(DT) == "", f"ran last, the stick does not start it yet: an older release may follow {why}")
    replay(R0, ev_, DT, switched); esp = Vol(cuts.esp(DT)); esp.b[esp.slot("/gbos/b/release.txt")[0] + 26] ^= 0xFF; fill_esp(DT, esp.b)
    done, why = on(OLD, DT)
    ok(not done and "the unfinished update (16452300), which may have been started already" in why, f"ran last, started from the stick and its record is damaged: an older release stays out: {why}")
    # the record itself was being written: its entry is there, its data are not. The stick does not start the new version yet, but
    # nobody can know that from the disk, so it counts
    esp = Vol(cuts.esp(R1)); data = E + esp.at(esp.slot(rec := "/gbos/b/release.txt")[1])
    replay(R0, ev_, DT, "mcopy /gbos/b/release", {at: b for w, x in ev_ if w == "mcopy " + rec for at, b in x.items() if at != data}); was = sha(DT); done, why = on(OLD, DT)
    ok(not done and "which may have been started already" in why and sha(DT) == was, f"ran last, a cut while its record is written: an older release stays out: {why}")
    done, why = on(NEW, DT); ok(done and holds(NEW)(DT) == "", f"ran last, a cut while its record is written: the same release goes in {why}")
    # ST: the stick starts the new version, the disk's menu does not yet. Then the boot partition is damaged where that is written down:
    # the record, the progress file, a folder on the way to them, or a name there
    replay(R0, ev_, ST := W / "cuts-st.img", "mcopy /loader/entries/(prev-|lapis-)"); esp = Vol(cuts.esp(ST))
    def harmed(patch):
        def make(img):
            replay(ST, [], img, patch=sectors(patch))
        return make
    def sectors(patch, of=None):
        out, was = {}, (of or esp).b
        for at, b in patch.items():
            out.setdefault(E + at // 512 * 512, bytearray(was[at // 512 * 512:at // 512 * 512 + 512]))[at % 512] = b
        return {at: bytes(b) for at, b in out.items()}
    def places(path):
        at, first, parts = esp.slot(path)
        return at, esp.at(first), (parts or [at])[0]
    harm = {}
    for path in (rec, gbu.STATE, "/gbos/b", "/gbos"):
        at, data, name = places(path)
        harm |= {f"{path}, its place": {at + 26: esp.b[at + 26] ^ 0xFF}, f"{path}, an end of the folder before it": {name: 0},
                 f"{path}, its first byte": {data: 0}, f"{path}, its kind": {at + 11: 0x0F}}
        if path != "/gbos":                          # a folder in the main one may be anybody's
            harm[f"{path}, a letter of its name"] = {name + 1: esp.b[name + 1] ^ 4}
    if CUTS_OF != "named":                           # every record of these folders in turn
        for path in ("/gbos/b", "/gbos", ""):
            for c in esp.chain(esp.slot(path)[1] if path else esp.root):
                for at in range(esp.at(c), esp.at(c) + 512, 32):
                    for i, x in ((0, 0), (11, 0x0F), (11, esp.b[at + 11] ^ 0x10), (20, 0xFF), (26, esp.b[at + 26] ^ 0xFF), (28, esp.b[at + 28] ^ 0xFF)) if esp.b[at] not in (0, 0xE5) else ():
                        harm[f"{path or '/'}, byte {i} of the record at {at % 512}"] = {at + i: x}
    got = [(what, r, why) for what, (_, r, why) in zip(harm, cuts.each([(harmed(p), lambda d: on(OLD, d), lambda d: "let in") for p in harm.values()])) if r != "refused"]
    ok(len(harm) > 14 and not got, f"ran last, started from the stick, then one damaged place: an older release stays out ({len(harm)} places) {got[:4]}")
    # what one damage can still do, as docs/UPGRADE and the release notes say it: these and no others look as if somebody had deleted the record
    if not CUTS_OF:
        gap = ["/GBOS, deleted", "/GBOS, first letter", "/GBOS, second letter", "/gbos/B, deleted", "/gbos/b/RELEASE TXT, deleted"]
        for menu, until, known in (("the stick's menu", "mcopy /loader/entries/(prev-|lapis-)", gap), ("the disk's own menu", "mdel /gbos/update-state", [])):
            replay(R0, ev_, AW := W / "cuts-aw.img", until); v = Vol(cuts.esp(AW)); all_ = one_damage(v.b, ("/", "/gbos", "/gbos/b"), ("/gbos", "/gbos/b", rec, gbu.STATE))
            jobs = [(lambda img, p=sectors(p, v): replay(AW, [], img, patch=p), lambda d: on(OLD, d), lambda d: "") for _, p in all_]
            let = collections.defaultdict(list); [let[r].append(what) for (what, _), (_, r, _) in zip(all_, cuts.each(jobs))]
            ok(len(all_) == 182 and sorted(let["finished"]) == sorted(known) and not let["failed"],
               f"ran last, {menu} starts the new version, then one damage: an older release gets in at {len(known)} of 182, the known ones ({len(all_)}: {let['finished']} {let['failed'][:4]})")
    # the same release again, with that damage or without any, and it stops as well. It removes the record in its first step and writes
    # it in one of its last: all the way, something else says that the new version may have run
    for path in ("nothing", rec, "/gbos/b", "/gbos"):
        harmed(harm.get(f"{path}, its place", {}))(AW := W / "cuts-aw.img"); again = recorded(AW, R1, lambda d: on(NEW, d)); jobs = []
        for k, (what, base, some) in enumerate(windows(again, random.Random(11), 2)):
            if CUTS_OF != "named" or k < 12 or what.startswith("slot"):     # the repair, the progress file and what follows
                jobs += [(what, (lambda img, base=base, c=c: replay(AW, base, img, patch=c), lambda d: on(OLD, d), lambda d: "let in")) for c in some]
        got = [(what[:80], r, why[-200:]) for (what, _), (_, r, why) in zip(jobs, cuts.each([j for _, j in jobs])) if r != "refused" or "older Google build" not in why]
        ok(len(jobs) > 14 and not got, f"ran last, {path} was damaged, and the same release stopped again: an older one stays out ({len(jobs)} cuts) {got[:3]}")
    # a newer release still takes the place of the one that may have run, whose record is gone by now
    make_release(NEWER := W / "cuts-newer.img", vendor="v3", build=16452400); copy(ST, AW); replay(ST, recorded(AW, R1, lambda d: on(NEWER, d)), DT, "mcopy /gbos/b/release")
    done, why = on(OLD, DT)
    ok(not esp_has(DT, E, rec) and not done and "than the unfinished update (16452300), which may have been started already" in why, f"ran last, a newer release took over and stopped as well: one that is older than both stays out: {why}")
    drop(NEW, NEWER, OLD, MID, R0, R1, ST, AW)
    # the stick's path is a link that leads to another stick once the update has begun
    copy(DI, DT); link, twin = W / "stick-link", W / "twin.img"; shutil.copy(stick_of(DT), twin); was = sha(twin)
    link.symlink_to(stick_of(DT).name); real = gbu.stick_source   # called once the stick is open
    gbu.stick_source = lambda *a: (link.unlink(), link.symlink_to(twin.name), real(*a))[2]
    done, why = quiet("apply", DT, "--image", S1, "--mode", "nvme", "--stick-boot", link)
    gbu.stick_source = real
    ok(done and sha(twin) == was and menu_slots(DT, E)["lapis-quiet.conf"] == "b" and esp_has(stick_of(DT), 0, "/gbos-nvme/b/kernel.efi"), f"the stick's path leads elsewhere later: the first stick is written, the other one is not {why}")
    copy(DI, DT)
    with open(stick_of(DT), "r+b") as fh:
        fh.seek(6 * 512 + 100); fh.write(b"x")
    rc, out = run("apply", DT, "--image", S1, "--mode", "nvme", "--stick-boot", stick_of(DT))
    ok(rc == 0 and "installer stick's boot partition: in order" in out and "spare copy differ" in out, f"remarks: the stick's are printed as well {out[-200:]}")
    # the held stick is gone and another device has its name: nothing is written there
    copy(DI, DT); sb = gbu.Stick(str(stick_of(DT)), cuts.scratch()); stick_of(DT).unlink(); shutil.copy(twin, stick_of(DT))
    try:
        sb.write_sectors({0: bytes(512)}); why = "written"
    except gbu.Failed as e:
        why = str(e)
    ok("is not the installer stick any more" in why and sha(stick_of(DT)) == was, f"the stick's name belongs to another device: {why}")
    twin.unlink(); link.unlink()
    # no room in the temporary folder: refused, nothing written. Here the size of any file is limited
    for name, f, start, path, room, args in (("the disk's boot partition", DT, E, "/kernel.efi", 4, ("inspect", DT)),
                                             ("the release's boot partition", DT, E, "/kernel.efi", 4, ("apply", DT)),
                                             ("the stick's boot partition", stick_of(DT), 0, "/gbos-nvme/kernel.efi", 8, ("apply", DT))):
        args = args if args[0] == "inspect" else (*args, "--image", S1, "--mode", "nvme", "--stick-boot", stick_of(DT))
        copy(DI, DT)
        with open(f, "r+b") as fh:
            fh.seek(start); v = Vol(fh.read(16 * MIB if start == 0 else ESP_LEN)); v.link(1, v.chain(v.slot(path)[1])[3], 0); fh.seek(start); fh.write(v.b)
        was = sha(DT), sha(stick_of(DT))
        r = subprocess.run([sys.executable, ENGINE, *args], capture_output=True, text=True, env=ENV,
                           preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_FSIZE, (room * MIB, room * MIB)))
        ok(r.returncode == 2 and "REFUSED: no room in " in r.stdout and "Set TMPDIR" in r.stdout and "nothing was written" in r.stdout
           and was == (sha(DT), sha(stick_of(DT))), f"no room for a copy of {name}: {r.stdout[-300:]} {r.stderr[-200:]}")
        ok(run(*args)[0] == 0 and (args[0] == "inspect" or holds(S1)(DT) == ""), "and with room it works")
    # both partitions have a name with letters that are not ASCII, in the boot sector
    copy(DI, DT)
    for f, start in ((DT, E), (stick_of(DT), 0)):
        with open(f, "r+b") as fh:
            for sector in (0, 6):
                fh.seek(start + sector * 512 + 71); fh.write(b"\xb2\xcfNAME")
    done, why = quiet("apply", DT, "--image", S1, "--mode", "nvme", "--stick-boot", stick_of(DT))
    ok(done and holds(S1)(DT) == "", f"names with letters that are not ASCII {why if not done else ''}")
    # a copy on the stick that is not whole gives its room to the one that replaces it: there is none to spare here
    copy(DI, DT)
    sh("mmd", "-i", stick_of(DT), "::/gbos-nvme/a"); sh("mcopy", "-i", stick_of(DT), "-", "::/gbos-nvme/a/kernel.efi", data=bytes(3900 << 10))
    done, why = quiet("apply", DT, "--image", S1, "--mode", "nvme", "--stick-boot", stick_of(DT))
    ok(done and holds(S1)(DT) == "", f"a stick without room to spare, with a copy that is not whole {why if not done else ''}")
    # entries that were edited on Windows start all the same; so does a loader whose name has other letters
    copy(A1, DT)
    for n in ("lapis-quiet.conf", "prev-lapis-quiet.conf"):
        esp_write(DT, "/loader/entries/" + n, esp_read(DT, E, "/loader/entries/" + n).replace(b"\n", b"\r\n"))
    loader = esp_read(DT, E, "/EFI/BOOT/BOOTX64.EFI"); sh("mdel", "-i", f"{DT}@@{E}", "::/EFI/BOOT/BOOTX64.EFI"); esp_write(DT, "/EFI/BOOT/bootx64.efi", loader)
    i = gbu.Installed(gbu.Disk(str(DT)), cuts.scratch())
    ok((i.current, i.slot_of.get("prev-lapis-quiet.conf")) == ("b", "a") and "/EFI/BOOT/bootx64.efi" in i.fatcheck.files, f"entries with Windows line ends: slot {i.current} runs, {i.slot_of}, {[x for x in i.fatcheck.files if 'EFI' in x]}")
    done, why = from_image(N3)(DT)
    ok(done and holds(N3)(DT) == "", f"and the next update is as always {why}")
    # a default that is a pattern, as systemd-boot allows: a stopped update can be finished all the same
    copy(A1, DT)
    esp_write(DT, "/loader/loader.conf", b"default lapis-*\ntimeout 5\n")
    rc, out = run("apply", DT, "--image", N3, "--mode", "stick", env=dict(ENV, GBOS_UPDATE_TEST_FAIL_AT="metadata"))
    told = gbu.progress_fields(esp_read(DT, E, "/gbos/update-state.txt"))
    ok(rc and told.get("default") == "lapis-quiet.conf", f"a pattern as the default: the progress file is valid, {told.get('default')} {out[-200:]}")
    done, why = from_image(N3)(DT)
    ok(done and holds(N3)(DT) == "", f"and the same update finishes it {why}")
    drop(DI, D1, DT)
    if CUTS_OF == "stick":
        finish()
    ev = recorded(A2, W / "cuts-back.img", lambda d: quiet("rollback", d))
    report("rollback, then another release", A2, ev, from_image(N1), holds(N1), CUTS * 3)

    # cuts while the repair itself is written, then yet another release
    AT, AR = W / "cuts-at.img", W / "cuts-ar.img"
    torn = [(what, base, c) for what, base, some in windows(ev1, random.Random(5), 8) for c in some
            if re.search(r"update-state|mdel /loader/entries|loader.conf", what) and cuts.torn(replay(N, base, AT, patch=c))]
    ok(len(torn) > 5, f"cuts: {len(torn)} torn disks to repair")
    for k, (what, base, c) in enumerate(torn[::max(1, len(torn) // (1 + CUTS // 2))]):
        ev = recorded(replay(N, base, AT, patch=c), AR, from_image(N3))
        repair = [w for w, _ in ev[:next(i for i, e in enumerate(ev) if e[0].startswith("mcopy"))]]
        ok(repair.count("repair") >= 3, f"cuts: a disk cut at '{what[:50]}' is repaired before anything else changes ({repair.count('repair')} sectors, {repair.count('flush')} flushes)")
        report(f"during the repair ({k + 1})", AT, ev, from_image(N2), holds(N2), CUTS * 2, seed=k, only="repair|update-state|loader.conf")

    # which slot is in use: a row for each case. A1 has N1 in slot b (in use) and N in slot a
    def cased(name, img, want, rel=N3):
        """want: the slot in use, or the words of a refusal; then an update to rel has to go into the other slot"""
        was = sha(img)
        try:
            i = gbu.Installed(gbu.Disk(str(img)), cuts.scratch())
            got = i.current
        except gbu.Refuse as e:
            got = str(e)
        done, why = from_image(rel)(img) if want in ("a", "b") else (False, from_image(rel)(img)[1])
        if want in ("a", "b"):
            bad = "" if not done else cuts.fsck(img) or holds(rel)(img)
            i = gbu.Installed(gbu.Disk(str(img)), cuts.scratch()) if done and not bad else None
            ok(got == want and done and not bad and i.current != want, f"slot in use, {name}: {got}; the next update leaves it alone {why}{bad}")
        else:
            ok(want in got and want in why and sha(img) == was, f"slot in use, {name}: refused, nothing written: {got}")

    def flip(img, at):
        with open(img, "r+b") as f:
            f.seek(at); b = f.read(1); f.seek(at); f.write(bytes([b[0] ^ 1]))

    def fill(img, at, data):
        with open(img, "r+b") as f:
            f.seek(at); f.write(data)

    def tear(img, fn):
        """fn(Vol) on the disk's boot partition"""
        v = Vol(cuts.esp(img)); fn(v)
        replay(img, [], AR, patch={E: bytes(v.b)}); shutil.copy(AR, img)

    def drop_entry(path):
        def fn(v):
            at, _, parts = v.slot(path)
            for p in [at, *parts]:
                v.b[p] = 0xE5
        return fn

    lp = gbu.LP.read(lambda o, n: region(A1, info_n["start"]["super"] + o, n), 40 * MIB)
    data_of = {s: info_n["start"]["super"] + lp.part("system_" + s)["extents"][0][0] * 512 + 5000 for s in "ab"}
    late = lambda out, until: replay(N, ev1, out, until)        # the update N -> N1, stopped before that write
    state = "/gbos/update-state.txt"
    shutil.copy(A1, AT); cased("in order", AT, "b")
    shutil.copy(A1, AT); tear(AT, lambda v: v.link(1, 3000, 5)); cased("torn, the default proved", AT, "b")
    shutil.copy(A1, AT); tear(AT, lambda v: v.link(1, 3000, 5)); flip(AT, data_of["b"]); cased("torn, the default's super is wrong, the previous version proved", AT, "a")
    shutil.copy(A1, AT); tear(AT, lambda v: v.link(1, 3000, 5)); flip(AT, data_of["b"]); flip(AT, data_of["a"]); cased("torn, neither proved", AT, "cannot tell which slot holds a complete version")
    shutil.copy(A1, AT); tear(AT, drop_entry("/loader/loader.conf")); cased("loader.conf is lost", AT, "b")
    shutil.copy(A1, AT); tear(AT, lambda v: [v.link(i, 1, 0x07FFFFFF) for i in (0, 1)]); flip(AT, data_of["b"]); cased("only the mark of an earlier repair, the default not proved", AT, "a")
    late(AT, "loader/loader.conf"); cased("stopped before the default, the menu starts the new slot", AT, "a", N1)
    late(AT, "mdel " + state); esp_write(AT, state, b"updating b\nfrom"); rc, out = run("inspect", AT)
    ok(rc == 0 and "update in progress: unknown, its progress file is damaged" in out, "inspect says that the progress file is damaged")
    cased("damaged progress file, everything starts the new slot, which is complete", AT, "b")
    late(AT, "mdel " + state); esp_write(AT, state, b"updating b\nfrom"); flip(AT, data_of["b"]); cased("damaged progress file, good boot files, the new slot's super is wrong", AT, "a")
    late(AT, "^slot"); esp_write(AT, state, bytes(700)); cased("damaged progress file, nothing of the new slot written", AT, "a")
    late(AT, "mdel " + state); text = esp_read(AT, E, state); esp_write(AT, state, text.replace(b"updating b", b"updating a").replace(b"from a", b"from b")); cased("a progress file with another content than its checksum", AT, "b")
    late(AT, "^slot"); text = esp_read(AT, E, state); old = text[:text.index(b"default ")]; esp_write(AT, state, old); cased("a progress file of 0.3.6, without a checksum", AT, "a")
    late(AT, "^slot"); esp_write(AT, state, old.replace(b"build 1", b"build x")); cased("a progress file of 0.3.6 with a wrong build", AT, "a")
    late(AT, "mdel " + state); text = esp_read(AT, E, state); esp_write(AT, "/gbos/update-state.new", text); esp_write(AT, state, b"updating")
    i = gbu.Installed(gbu.Disk(str(AT)), cuts.scratch())
    ok((i.resume, i.current) == ("b", "a"), f"slot in use, the next progress file is there, the old one cut off: the update is unfinished ({i.resume}, {i.current})")
    done, why = from_image(N1)(AT)
    ok(done and not esp_has(AT, E, "/gbos/update-state.new") and holds(N1)(AT) == "", f"and the same update finishes it and leaves neither {why}")

    good = [n for n in range(len(text)) for bit in (1, 128) if gbu.progress_fields(text[:n] + bytes([text[n] ^ bit]) + text[n + 1:])]
    ok(gbu.progress_fields(text)["from"] == "a" and not good, f"progress file: one wrong bit anywhere is noticed {good[:9]}")
    cut = [n for n in range(len(text)) if gbu.progress_fields(text[:n]) or gbu.progress_fields(text[:n].ljust(len(text), b"\0"))]
    ok(gbu.progress_fields(old)["build"] == "16452207" and cut == [len(old)], f"progress file: one that is cut off is noticed {cut}")
    # up to 0.3.6 an updater reads it like this, and only the names that it knows: the new lines come after those, under names of their own
    by_036 = lambda t: dict(l.split(" ", 1) for l in t.decode().splitlines() if " " in l)
    more = {l.split()[0].decode() for l in text[len(old):].splitlines()}
    ok(text.startswith(old) and more == {"default", "to", "ran", "initrd", "kernel", "check"} and {k: v for k, v in by_036(text).items() if k not in more} == by_036(old),
       f"progress file: 0.3.6 reads in a new one what it reads in its own {sorted(more)}")
    lines = old.splitlines(keepends=True)
    for name, bad in ([(f"without {l.split()[0].decode()}", b"".join(x for x in lines if x is not l)) for l in lines]
                      + [("a line twice", old + lines[-1]), ("another line", old + b"more x\n"), ("both slots the same", old.replace(b"from a", b"from b")),
                         ("another build than the fingerprint's", old.replace(b"build 16452207", b"build 16452208")), ("no text", b"\xff" * 80), ("empty", b"")]):
        ok(gbu.progress_fields(bad) == {}, f"progress file of 0.3.6, {name}: damaged")
    limit, gbu.FAT_LIMIT, path = gbu.FAT_LIMIT, 0.2, os.environ["PATH"]
    (W / "slow").mkdir(); (W / "slow/mcopy").write_text("#!/bin/sh\nexec sleep 5\n"); (W / "slow/mcopy").chmod(0o755); os.environ["PATH"] = f"{W}/slow:{path}"
    try:
        gbu.Fat(f"{A1}@@{E}", W).read("/kernel.efi"); why = "no limit"
    except RuntimeError as e:
        why = str(e)
    os.environ["PATH"] = path
    gbu.run(["sleep", "0.5"])                    # anything else takes the time it needs
    gbu.FAT_LIMIT = limit
    ok("was not done with the boot partition after 0.2 s" in why and real_limit == 300, f"mtools that does not end is stopped, nothing else is: {why}")

    shutil.copy(A1, AT); tear(AT, drop_entry("/loader/loader.conf")); gbu.FAIL_AT = "metadata"
    done, why = from_image(N3)(AT)
    gbu.FAIL_AT = ""
    ok(not done and esp_has(AT, E, "/loader/loader.conf") and b"default lapis-quiet.conf" in esp_read(AT, E, "/loader/loader.conf") and menu_slots(AT, E)["lapis-quiet.conf"] == "b",
       f"a lost loader.conf is written before anything else, so a stop leaves a default: {why[:90]}")

    # the repair drops what was left of the progress file; a stop right after it must not look like a disk in order
    late(AT, "mdel " + state); tear(AT, drop_entry(state)); flip(AT, data_of["b"]); shutil.copy(AT, AS)
    ev = recorded(AT, AR, from_image(N3)); replay(AS, ev, AT, "mcopy")
    i = gbu.Installed(gbu.Disk(str(AT)), cuts.scratch())
    ok(not i.fatcheck.problems and i.fatcheck.marked and i.current == "a", f"a stop right after the repair: still known that something was lost, slot {i.current}")

    # the progress file is lost, and the slot in use holds this very release: it is finished, not written again over the previous version
    copy(A1, AT); v = Vol(cuts.esp(AT)); [v.link(t, 1, v.link(t, 1) & ~0x08000000) for t in (0, 1)]; fill(AT, E, v.b); done, why = from_image(N1)(AT)
    i = gbu.Installed(gbu.Disk(str(AT)), cuts.scratch())
    ok(done and i.current == "b" and cuts.fsck(AT) == "" and holds(N1)(AT) == "" and i.unproved("a") == "", f"a finished update, repaired since, then the same again: slot {i.current} stays, and so does the previous version {why}")
    # the menu is switched, and its default is the release's: only the progress file knows the one that was in use before
    copy(N, AT); esp_write(AT, "/loader/loader.conf", b"default lapis-debug.conf\ntimeout 5\n"); copy(AT, AS); ev = recorded(AS, AR, from_image(N3))
    replay(AS, ev, AT, "mdel " + state); i = gbu.Installed(gbu.Disk(str(AT)), cuts.scratch())
    ok((i.default, i.first_default) == ("lapis-quiet.conf", "lapis-debug.conf"), f"a finished menu: the default entry from before the update is known, {i.first_default}")

    # the menu starts the new slot, only the progress file is still there; then another release: the new slot is in use now
    late(AT, "mdel " + state); used = [region(AT, info_n["start"][n + "_b"], MIB) for n in ("boot", "vbmeta")]
    done, why = from_image(N3)(AT)
    i = gbu.Installed(gbu.Disk(str(AT)), cuts.scratch())
    ok(done and i.current == "a" and holds(N3)(AT) == "" and used == [region(AT, info_n["start"][n + "_b"], MIB) for n in ("boot", "vbmeta")]
       and b"release 0.3.6" in esp_read(AT, E, "/gbos/b/release.txt"), f"after a finished menu another release goes into the older slot, and the one in use gets its record: {i.current} {why}")

    # room for one version, stopped between the old version's kernel and its initrd: the entry is there and starts nothing
    replay(S, evs, AT, "mdel /(initrd.img|kernel.efi)"); sh("mdel", "-i", f"{AT}@@{E}", "::/kernel.efi"); done, why = small(AT)
    ok(done and holds(S1)(AT) == "", f"the old version's kernel is gone, its initrd is still there: the same update finishes {why}")

    # room for one version, stopped while nothing on the menu starts, then another release: until the new progress file is
    # whole the old one has to be, nothing else says which slot is good
    make_release(N3S := W / "cuts-s3.img", vendor="v3", kernel_kib=3900, kernel="kern8")
    other = from_image(N3S, "--without-fallback")
    replay(S, evs, AT, "mcopy /gbos/b/"); i = gbu.Installed(gbu.Disk(str(AT)), cuts.scratch())
    ok(i.resume == "b" and not [s for s in i.slot_of.values() if s], f"cuts: a disk that starts nothing, {i.slot_of}")
    ev = recorded(AT, AR, other); wrote = [w for w, _ in ev]
    ok(wrote.index("mcopy /gbos/update-state.new") < wrote.index("mdel /gbos/update-state.txt") if "mcopy /gbos/update-state.new" in wrote else False, f"another progress file: a copy of it is there before the old one goes {[w for w in wrote if 'update-state' in w]}")
    report("another progress file while nothing starts", AT, ev, other, holds(N3S), CUTS * 4, only="update-state")
    # the same with an unfinished update to a newer Google build. It never ran, so the older release may still follow
    make_release(NS := W / "cuts-ns.img", vendor="v4", kernel_kib=3900, kernel="kern9", build=16452300)
    replay(S, recorded(S, AR, from_image(NS, "--without-fallback")), AT, "mcopy /gbos/b/"); i = gbu.Installed(gbu.Disk(str(AT)), cuts.scratch())
    done, why = other(AT)
    ok(not [s for s in i.slot_of.values() if s] and done and holds(N3S)(AT) == "", f"ran last, a disk that starts nothing: the unfinished newer version never ran, an older one may follow {why}")
    drop(NS); N3S.unlink()

    # room for one version, stopped after its first entry, and then its slot was damaged: it is written again, and until the
    # menu is switched nothing starts. The message has to say so
    lps = gbu.LP.read(lambda o, n: region(SA, info_n["start"]["super"] + o, n), 40 * MIB)
    replay(S, evs, AT, "mcopy /loader/entries/lapis-debug"); flip(AT, info_n["start"]["super"] + lps.part("system_b")["extents"][0][0] * 512 + 5000)
    gbu.FAIL_AT = "metadata"
    done, why = small(AT)
    gbu.FAIL_AT = ""
    ok(not done and "boot menu cannot start Googlebook now" in why, f"room for one version, the new slot is damaged: while it is written again nothing starts, and it says so: {why}")
    done, why = small(AT)
    ok(done and same_disk(SA, AT) and not cuts.fsck(AT), f"and the same update finishes it {why}")

    # what else the repair must not do
    shutil.copy(A1, AT); tear(AT, lambda v: v.b.__setitem__(slice(v.slot("/EFI/BOOT/BOOTX64.EFI")[0] + 28, v.slot("/EFI/BOOT/BOOTX64.EFI")[0] + 32), b"\1\0\1\0"))
    was = sha(AT); done, why = from_image(N3)(AT)
    ok(not done and "BOOTX64.EFI is damaged" in why and "nothing was written" in why and sha(AT) == was, f"repair: a file that an update does not write is refused, nothing written: {why}")
    shutil.copy(A1, AT); tear(AT, lambda v: v.link(1, 3000, 5)); was = sha(AT)
    for cmd in (("inspect", AT), ("plan", AT, "--image", N3, "--mode", "stick")):
        rc, out = run(*cmd)
        ok(rc == 0 and "boot partition: damaged" in out and "the two copies of the file table differ" in out and "Nothing was written now" in out and sha(AT) == was, f"repair: {cmd[0]} says what is wrong and writes nothing: {out[-200:]}")
    real = gbu.plan_text                         # called between the last check and the first write
    content = E + Vol(cuts.esp(AT)).at(Vol(cuts.esp(AT)).slot("/kernel.efi")[1]) + 700
    gbu.plan_text = lambda *a: (flip(AT, content), real(*a))[1]
    done, why = from_image(N3)(AT)
    gbu.plan_text = real
    ok(not done and "changed while the update was prepared" in why and "nothing was written" in why, f"repair: a boot partition that changes meanwhile is left alone: {why}")
    shutil.copy(A1, AT)                          # the older slot's initrd: the end of its chain is gone in both tables
    def cut_short(v):
        c = v.chain(v.slot("/initrd.img")[1])
        for table in (0, 1):
            v.link(table, c[-2], 0)
    tear(AT, cut_short); was = sha(AT)
    for cmd in (("inspect", AT), ("plan", AT, "--image", N3, "--mode", "stick")):
        rc, out = run(*cmd)
        ok(rc == 0 and re.search(r"/initrd\.img: .*It would be dropped", out) and sha(AT) == was, f"repair: {cmd[0]} names the file that it would drop: {out[-300:]}")
    late(AT, "mdel " + state)
    newer = W / "cuts-newer.img"; make_release(newer, vendor="v2", build=16452300)
    ev = recorded(N, AR, from_image(newer)); replay(N, ev, AT, "mdel " + state); flip(AT, data_of["b"]); was = sha(AT)
    done, why = from_image(N3)(AT)
    ok(not done and "which may have been started already" in why and sha(AT) == was, f"slot in use: a release older than the unfinished update, whose slot is not proved, is refused: {why}")

    # the version in use is damaged and the disk goes on with the one before, whose Google build is older: /data may be
    # upgraded already, so no release may follow that is older than the damaged one. AN: newer in slot b, N in slot a
    AN, newest = W / "cuts-an.img", W / "cuts-newest.img"
    ev = recorded(N, AN, from_image(newer)); make_release(newest, vendor="v3", build=16452400)
    lpn = gbu.LP.read(lambda o, n: region(AN, info_n["start"]["super"] + o, n), 40 * MIB)
    system_n, vb_n = info_n["start"]["super"] + lpn.part("system_b")["extents"][0][0] * 512 + 5000, info_n["start"]["vbmeta_b"]
    def bad_entry(v): v.b[v.slot("/gbos/b/initrd.img")[0] + 26] ^= 0xFF
    def bad_chain(v):
        c = v.chain(v.slot("/gbos/b/initrd.img")[1])[5]
        for table in (0, 1):
            v.link(table, c, 0)
    harms = {"the entry of its initrd is damaged": lambda: tear(AT, bad_entry), "the clusters of its initrd are": lambda: tear(AT, bad_chain),
             "unequal tables, and a wrong bit in its system": lambda: (tear(AT, lambda v: v.link(1, 3000, 5)), flip(AT, system_n))}
    last = "the version that ran last (16452300)"
    for k, (what, harm) in enumerate(harms.items()):
        shutil.copy(AN, AT); harm(); was = sha(AT)
        done, why = from_image(N3)(AT)
        rc, out = run("plan", AT, "--image", N3, "--mode", "stick")
        ok(not done and last in why and rc == 2 and last in out and sha(AT) == was, f"ran last, {what}: an older release is refused: {why}")
        done, why = quiet("apply", AT, "--image", N3, "--mode", "stick", "--allow-build-change")
        ok(not done and last in why and sha(AT) == was, f"ran last, {what}: --allow-build-change does not let it in: {why}")
        for cmd in (("inspect", AT), ("plan", AT, "--image", newer, "--mode", "stick")):
            rc, out = run(*cmd)
            ok(rc == 0 and "NOTE: this disk's boot menu starts Google build 16452207 (slot a) by default. Build 16452300 may have run here last" in out, f"ran last, {what}: {cmd[0]} names both builds: {out[-300:]}")
        shutil.copy(AT, AS); gbu.FAIL_AT = "metadata"; done, why = from_image(newer)(AT); gbu.FAIL_AT = ""
        ok(not done and "starts Google build 16452207 (slot a) by default. Build 16452300 may have run here last" in why, f"ran last, {what}: a stop halfway names both: {why}")
        ev_ = recorded(AS, AR, from_image(newer))
        ok(holds(newer)(AR) == "", f"ran last, {what}: the same release goes in")
        shutil.copy(AS, AT); done, why = from_image(newest)(AT); ok(done and holds(newest)(AT) == "", f"ran last, {what}: a newer one as well {why}")
        n, let_in = 0, []
        for at, base, some in windows(ev_, random.Random(k), 1)[::1 if k == 0 else 5]:
            replay(AS, base, AT, patch=some[0]); was, n = sha(AT), n + 1
            done, why = from_image(N3)(AT)
            if done or "older Google build" not in why or sha(AT) != was:
                let_in.append(f"{at[:60]}: {why[-200:]}")
        ok(n > 3 and not let_in, f"ran last, {what}: and wherever the right release stops, an older one stays out ({n} disks) {let_in[:3]}")
    record = "/gbos/b/release.txt"
    lose = {"initrd": lambda: tear(AT, bad_entry), "record": lambda: tear(AT, drop_entry(record)), "vbmeta": lambda: flip(AT, vb_n)}
    for left in (*lose, "nothing"):
        shutil.copy(AN, AT); [f() for n, f in lose.items() if n != left]
        got = gbu.Installed(gbu.Disk(str(AT)), cuts.scratch()).build_in("b")
        ok(got == (None if left == "nothing" else 16452300), f"ran last, its build from its {left}: {got}")
    was = sha(AT); done, why = from_image(N3)(AT)
    ok(not done and "its Google build cannot be read" in why and "--allow-build-change" in why and sha(AT) == was, f"ran last, its build cannot be read: refused: {why}")
    esp_write(AT, record, esp_read(AN, E, record).replace(b"build 16452300", b"build 16452100")); done, why = from_image(N3)(AT)
    ok(not done and "its Google build cannot be read" in why, f"ran last, a record that contradicts itself does not count: {why}")
    done, why = quiet("apply", AT, "--image", N3, "--mode", "stick", "--allow-build-change")
    ok(done and holds(N3)(AT) == "", f"ran last, its build cannot be read: with --allow-build-change it goes in {why}")
    replay(N, ev, AT, "mcopy /loader/entries/lapis-debug"); tear(AT, bad_entry); was = sha(AT); done, why = from_image(N3)(AT)
    ok(not done and "the unfinished update (16452300), which may have been started already" in why and sha(AT) == was, f"ran last, stopped after the first entry, then its initrd was damaged: an older release is refused: {why}")
    replay(N, ev, AT, "mcopy /loader/entries/lapis-debug"); tear(AT, drop_entry(state)); flip(AT, system_n); was = sha(AT); done, why = from_image(N3)(AT)
    ok(not done and last in why and sha(AT) == was, f"ran last, the same without the progress file and with a damaged system: {why}")
    replay(N, ev, AT, "mcopy /loader/entries/lapis-quiet"); done, why = from_image(N3)(AT)
    ok(done and holds(N3)(AT) == "", f"ran last, stopped before the first entry: the new version never ran, an older one may follow {why}")
    replay(AS, ev_, AT, "^slot"); flip(AT, vb_n); was = sha(AT); done, why = from_image(N3)(AT)
    ok(not done and "the unfinished update (16452300)" in why and sha(AT) == was, f"ran last, only the progress file still knows the build: {why}")
    # a disk where slot b was never installed: Google's image has a vbmeta there, for the boot images only
    def unclean(v):                                  # the mark that a repair leaves until the disk says again what ran last
        for table in (0, 1):
            v.link(table, 1, v.link(table, 1) & ~0x08000000)
    lost_entry = lambda: tear(AT, drop_entry("/loader/entries/lapis-debug.conf"))
    one_system = avb("other", [(1, struct.pack(">IQQQIIIQQ32sIIII60x", 1, 4096, 4096, 4096, 4096, 4096, 0, 0, 0, b"sha256", 6, 0, 32, 0) + b"system" + bytes(32))]).ljust(MIB, b"\0")
    for what, harm, other, want in (("lost an entry", lost_entry, None, True), ("lost an entry, the other slot is empty", lost_entry, bytes(MIB), True),
                                    ("was repaired last", lambda: tear(AT, unclean), None, True), ("lost an entry, a wrong bit in the other vbmeta", lost_entry, 300, False),
                                    ("lost an entry, the other vbmeta has a system without a build", lost_entry, one_system, False)):
        shutil.copy(N, AT); harm(); flip(AT, vb_n + other) if other == 300 else other and fill(AT, vb_n, other); was = sha(AT); done, why = from_image(N3)(AT)
        ok(done and holds(N3)(AT) == "" and cuts.fsck(AT) == "" if want else not done and "its Google build cannot be read" in why and sha(AT) == was,
           f"ran last, a fresh install that {what}: {'nothing was ever in the other slot' if want else 'refused'} {why}")
    # a repair, then the update file only finishes the update: the mark of the repair goes as well
    for what, until, path, rel in (("between the entries", "mcopy /loader/entries/lapis-debug", "cuts-1.upd", N1), ("before the progress file goes", "mdel " + state, "cuts-1.upd", N1),
                                   ("before the progress file goes, then the next one", "mdel " + state, "cuts-2.upd", N3)):
        replay(N, ev1, AT, until); tear(AT, unclean); marked = cuts.fsck(AT); done, why = uf_apply(AT, U / path)
        ok("still marked" in marked and done and cuts.fsck(AT) == "" and holds(rel)(AT) == "", f"an update file finishes an update that stopped {what}, after a repair: no mark is left {cuts.fsck(AT)} {why}")
    # three faults at once: the menu names the slot, so something was there
    shutil.copy(AN, AT); [f() for f in lose.values()]; fill(AT, vb_n, bytes(MIB)); was = sha(AT); done, why = from_image(N3)(AT)
    ok(not done and "its Google build cannot be read" in why and sha(AT) == was, f"ran last, nothing of it can be read and its vbmeta is empty, but the menu names the slot: refused: {why}")
    # the complete progress file of an earlier update is back: slot a has another release since then, and the menu says so too
    old_state = esp_read(replay(N, recorded(N, AR, from_image(N3)), AS, "^slot"), E, state)
    shutil.copy(AN, AT); done, why = from_image(newest)(AT); esp_write(AT, state, old_state); was = sha(AT)
    i = gbu.Installed(gbu.Disk(str(AT)), cuts.scratch())
    ok(done and i.resume == "b" and i.build == 16452207 and i.ran_last() == 16452400, f"ran last, an old progress file: it says {i.build}, slot a holds {i.ran_last()}")
    done, why = from_image(newer)(AT)
    ok(not done and "older Google build" in why and sha(AT) == was, f"ran last, an old progress file does not let an older release in: {why}")
    # the other slot has a record of its own, from an earlier update: it says nothing about the unfinished one
    shutil.copy(A1, AT); done, why = from_image(N3)(AT); shutil.copy(AT, AS)
    ok(done and esp_has(AS, E, "/gbos/b/release.txt"), f"ran last, a disk with a record of both slots {why}")
    replay(AS, recorded(AS, AR, from_image(newest)), AT, "mcopy /loader/entries/lapis-quiet"); done, why = from_image(newer)(AT)
    ok(done and holds(newer)(AT) == "", f"ran last, an old record beside an unfinished update: a release between the two may follow {why}")
    replay(AS, recorded(AS, AR, from_image(newest)), AT, "mcopy /loader/entries/lapis-debug"); was = sha(AT); done, why = from_image(newer)(AT)
    ok(not done and "older Google build (16452300) than" in why and "(16452400)" in why and sha(AT) == was, f"ran last, the menu starts the newer one and its slot still has the old record: refused: {why}")
    # what is odd but no damage is said by every command that reads the boot partition
    shutil.copy(A1, AT); flip(AT, E + 6 * 512 + 100)
    for cmd in (("inspect", AT), ("plan", AT, "--image", N3, "--mode", "stick"), ("apply", AT, "--image", N3, "--mode", "stick")):
        rc, out = run(*cmd)
        ok(rc == 0 and "boot partition: in order" in out and "the boot sector and its spare copy differ where no one reads them" in out, f"remarks: {cmd[0]} prints them {out[-200:]}")
    # rollback: only from a whole menu to a whole version
    for what, harm, words in (("a lost entry", lambda: tear(AT, drop_entry("/loader/entries/lapis-quiet.conf")), "an entry of this disk's boot menu is damaged or lost"),
                              ("a wrong bit in the previous version", lambda: flip(AT, data_of["a"]), "the previous version is damaged (system is not what vbmeta says)")):
        shutil.copy(A1, AT); harm(); was = sha(AT); done, why = quiet("rollback", AT)
        ok(not done and words in why and sha(AT) == was, f"rollback, {what}: refused, nothing written: {why}")
    drop(AN, newest)
    if CUTS_OF == "named":
        finish()

    # random damage: it is repaired, or refused with the disk as it was
    CASES = int(os.environ.get("GBOS_UPDATE_DAMAGE", "40"))
    late(AT, "mcopy /gbos/b/initrd.img"); shutil.copy(AT, AS)
    for name, img in (("two versions", A1), ("a stopped update", AS)):
        had = len(cuts.failed)
        seen = cuts.random(name, img, damage, *keeps(N3), CASES, 20261223)
        new = cuts.failed[had:]
        print("     refused: " + "; ".join(f"{n}x {w.partition('REFUSED: ')[2][:170]}" for w, n in cuts.refusals.most_common(12)))
        ok(seen["finished"] > CASES // 4 and not new, f"random damage, {name}: {dict(seen)} {'; '.join(new[:3])}")
        print(*new[3:], sep="\n")
    drop(AT, AR, newer)
    drop(A1, A2, AS, S, S1, SA, N3, W / "cuts-back.img", *refs)
    if SECTION:
        drop(D, N, N1, N2, W / "esp-build.img", W / "f")
        finish()

rc, out = run("inspect", D)
ok(rc == 0 and "current slot a" in out and "google build 16452207" in out and "model KANO" in out, "inspect: a fresh install is slot a, build and model read")
before = sha(D)
rc, out = run("plan", D, "--image", N1)
ok(rc == 0 and "PLAN OK" in out and "previous version kept on this disk's boot menu: yes" in out and sha(D) == before,
   "plan: nothing written, previous version fits")

# refusals: nothing written
def refused(tag, rel, *extra, want="REFUSED"):
    b = sha(D)
    rc, out = run("apply", D, "--image", rel, "--mode", "stick", *extra)
    ok(rc == 2 and want in out and "nothing was written" in out and sha(D) == b, f"refuses {tag}; the disk is unchanged")
    return out

make_release(W / "key2.img", vendor="v2", key="k2"); refused("another AVB key", W / "key2.img")
make_release(W / "model.img", vendor="v2", model="OTHER"); refused("another model", W / "model.img")
make_release(W / "old.img", vendor="v2", build=16452100); refused("an older Google build", W / "old.img")
make_release(W / "km.img", vendor="v2", keymint="other"); refused("another KeyMint selection", W / "km.img")
make_release(W / "lay.img", vendor="v2", super_mib=48); refused("another partition layout", W / "lay.img")
drop(W / "key2.img", W / "model.img", W / "old.img", W / "km.img", W / "lay.img")
make_release(W / "big.img", vendor="v2", big=20); refused("a release that does not fit in super", W / "big.img")
make_release(W / "newdyn.img", vendor="v2", new_dyn="odm"); refused("a release with a new dynamic partition", W / "newdyn.img", want="new dynamic partition")
Dgrp = W / "grp.img"; make_release(Dgrp, vendor="v1", group_mib=8)
b = sha(Dgrp); rc, out = run("apply", Dgrp, "--image", N1, "--mode", "stick")
ok(rc == 2 and "larger than the slot's group" in out and sha(Dgrp) == b, "refuses a release larger than the slot's group in super; the disk is unchanged")
b = sha(D); rc, out = run("apply", D, "--image", N1, "--mode", "stick", "--bytes", str(os.path.getsize(D) + 512))
ok(rc == 2 and "not the confirmed" in out and sha(D) == b, "refuses a disk whose size is not the confirmed --bytes; the disk is unchanged")
Dbpb = W / "bpb.img"; shutil.copy(N, Dbpb)
with open(Dbpb, "r+b") as fh:             # the ESP's FAT claims more sectors than its partition has
    e0 = info_n["start"]["EFI-SYSTEM"]
    fh.seek(e0 + 19); fh.write(b"\0\0"); fh.seek(e0 + 32); fh.write(struct.pack("<I", 1 << 22))
b = sha(Dbpb); rc, out = run("apply", Dbpb, "--image", N1, "--mode", "stick")
ok(rc == 2 and "its FAT says" in out and sha(Dbpb) == b, "refuses an ESP whose FAT reaches past its partition; the disk is unchanged")
shutil.copy(N1, W / "bad.img"); shutil.copy(str(N1) + ".sha256", str(W / "bad.img") + ".sha256")
with open(W / "bad.img", "r+b") as f:
    f.seek(info_n1["start"]["vendor_boot_a"] + 5); f.write(b"X")
refused("a release that fails its .sha256", W / "bad.img")
os.unlink(str(W / "bad.img") + ".sha256"); refused("a release without .sha256", W / "bad.img")
drop(W / "big.img", W / "newdyn.img", Dgrp, Dbpb, W / "bad.img")
b = sha(D); rc, out = run("apply", D, "--image", N1)
ok(rc == 2 and sha(D) == b, "refuses apply without --mode")

# the update itself
keep_ranges = {n: (info_n["start"][n], info_n["layout"][n] * MIB) for n in
               ("userdata", "metadata", "misc", "frp_persist", "desktop_security_persist", "desktop_security_storage",
                "boot_a", "init_boot_a", "vendor_boot_a", "vbmeta_a", "pvmfw_a", "recovery_a", "ota_recovery_a")}
# a "user's /data": something in userdata and metadata that must survive
with open(D, "r+b") as f:
    f.seek(info_n["start"]["userdata"]); f.write(b"USERDATA-MARKER" * 100)
    f.seek(info_n["start"]["metadata"]); f.write(b"METADATA-MARKER" * 10)
keep_sha = {n: hashlib.sha256(region(D, a, l)).hexdigest() for n, (a, l) in keep_ranges.items()}
head_sha = hashlib.sha256(region(D, 0, MIB)).hexdigest()
tail_sha = hashlib.sha256(region(D, os.path.getsize(D) - 33 * 512, 33 * 512)).hexdigest()
lp0 = gbu.LP.read(lambda o, n: region(D, info_n["start"]["super"] + o, n), info_n["layout"]["super"] * MIB)
a_ext = {p["name"]: p["extents"] for p in lp0.parts if p["name"].endswith("_a")}
a_data = {n: hashlib.sha256(b"".join(region(D, info_n["start"]["super"] + x * 512, c * 512) for x, c in e)).hexdigest()
          for n, e in a_ext.items()}

rc, out = run("apply", D, "--image", N1, "--mode", "stick")
print(out)
ok(rc == 0 and "UPDATE OK: slot b" in out, "apply: same Google build, slot b updated")
ok(all(hashlib.sha256(region(D, a, l)).hexdigest() == keep_sha[n] for n, (a, l) in keep_ranges.items()),
   "data partitions (userdata, metadata, misc, frp_persist, desktop_security_*) and slot a's partitions untouched")
ok(hashlib.sha256(region(D, 0, MIB)).hexdigest() == head_sha and
   hashlib.sha256(region(D, os.path.getsize(D) - 33 * 512, 33 * 512)).hexdigest() == tail_sha, "partition table untouched")
S = info_n["start"]["super"]
lp1 = gbu.LP.read(lambda o, n: region(D, S + o, n), info_n["layout"]["super"] * MIB)
ok(lp1.consistent and all(lp1.part(n)["extents"] == e for n, e in a_ext.items()), "super: every metadata copy valid and equal; slot a's extents unchanged")
ok(all(hashlib.sha256(b"".join(region(D, S + x * 512, c * 512) for x, c in a_ext[n])).hexdigest() == h for n, h in a_data.items()),
   "super: slot a's data unchanged")
ok(all(b"".join(region(D, S + x * 512, c * 512) for x, c in lp1.part(f"{k}_b")["extents"]) == v for k, v in info_n1["dyn"].items()),
   "super: slot b holds the new release's dynamic partitions")
ok(all(region(D, info_n["start"][f"{p}_b"], MIB) == region(N1, info_n1["start"][f"{p}_a"], MIB) for p in gbu.SLOT_PHYS),
   "slot b's boot/init_boot/vendor_boot/vbmeta/pvmfw/recovery/ota_recovery = the release's slot a")
E = info_n["start"]["EFI-SYSTEM"]
q = esp_read(D, E, "/loader/entries/lapis-quiet.conf").decode()
pq = esp_read(D, E, "/loader/entries/prev-lapis-quiet.conf").decode()
ok("initrd /gbos/b/initrd.img" in q and "linux /kernel.efi" in q and "title Googlebook KANO quiet\n" in q,
   "menu: lapis-quiet.conf starts slot b (kernel shared: same kernel)")
ok("title Googlebook KANO quiet (previous version)" in pq and "initrd /initrd.img" in pq, "menu: prev-lapis-quiet.conf starts slot a")
ird = esp_read(D, E, "/gbos/b/initrd.img")
rd, bc = gbu.split_initrd(ird)
ok(rd[:4] == gbu.LZ4_LEGACY and gbu.ramdisk_plain(rd) == info_n1["rd"], "slot b initrd: the release's ramdisk, lz4 (legacy)")
ok(gbu.bc_get(bc, "androidboot.slot_suffix") == "_b" and gbu.bc_get(bc, "androidboot.boot_part_uuid") == info_n["guids"]["boot_a"]
   and gbu.bc_get(bc, "androidboot.vbmeta.digest") == hashlib.sha256(region(N1, info_n1["start"]["vbmeta_a"], int(gbu.bc_get(bc, "androidboot.vbmeta.size")))).hexdigest(),
   "slot b bootconfig: slot _b, this disk's boot_a, the release's vbmeta digest")
rc, out = run("inspect", D)
ok("current slot b" in out and "previous slot on the menu: a" in out, "inspect after the update: current b, previous a")

# a slot is proved complete only while everything that its vbmeta answers for is right
def proofs(at=None, value=None):
    """{slot: why it is not proved}, with one byte of the disk changed meanwhile"""
    with open(D, "r+b", buffering=0) as f:
        if at is not None:
            f.seek(at); old = f.read(1); f.seek(at); f.write(bytes([old[0] ^ 1]) if value is None else value)
        d = gbu.Disk(str(D)); tmp = tempfile.mkdtemp(dir=W)
        try:
            inst = gbu.Installed(d, tmp)
            return {s: inst.unproved(s) for s in "ab"}, inst
        finally:
            shutil.rmtree(tmp)
            if at is not None:
                f.seek(at); f.write(old)

before = sha(D)
why, inst = proofs()
ok(why == {"a": "", "b": ""}, f"proof: both slots are complete after an update {why}")
data = info_n["layout"]
for n in ("boot", "init_boot", "vendor_boot", "pvmfw"):
    why, _ = proofs(inst.gpt[f"{n}_b"]["start"] + 300 * 1024)
    ok(why == {"a": "", "b": f"{n} is not what vbmeta says"} or n == "boot" and why == {"a": "", "b": "the kernel is not the one in boot"}, f"proof: one wrong bit in {n}_b {why}")
for n in DYN:
    a, c = inst.lp.part(f"{n}_b")["extents"][-1]
    for what, at in (("the first byte", inst.lp.part(f"{n}_b")["extents"][0][0] * 512), ("the last block of data", (a + c) * 512 - 64 * 1024 - 1),
                     ("the hash tree", (a + c) * 512 - 64 * 1024)):
        why, _ = proofs(S + at)
        ok(why == {"a": "", "b": f"{n} is not what vbmeta says"}, f"proof: {n}_b, a wrong bit in {what} {why}")
why, _ = proofs(inst.gpt["vbmeta_b"]["start"] + 300)
ok(why == {"a": "", "b": "vbmeta is not the one the initrd was made for"}, f"proof: a wrong bit in vbmeta_b {why}")
why, _ = proofs(S + lp1.slot_offsets()[-1] + 200)
ok(set(why.values()) == {"the copies of the super metadata differ"}, f"proof: one copy of the super metadata is another one {why}")
c = inst.fatcheck.files["/initrd.img"]
why, _ = proofs(E + inst.fatcheck._at(c[0]))
ok(why == {"a": "the ramdisk is damaged", "b": ""}, f"proof: a damaged ramdisk {why}")
why, _ = proofs(E + inst.fatcheck._at(c[-1]) + 1)
ok(why == {"a": "no entry of the boot menu starts it", "b": ""}, f"proof: a damaged bootconfig {why}")
why, _ = proofs(E + inst.fatcheck._at(inst.fatcheck.files["/kernel.efi"][100]))
ok(set(why.values()) == {"the kernel is not the one in boot"}, f"proof: a damaged kernel, which both slots start {why}")
known = gbu.avb_hashes
for n in ("boot", "init_boot", "vendor_boot", "system", "vendor_dlkm"):
    gbu.avb_hashes = lambda raw, n=n: {k: v for k, v in known(raw).items() if k != n}
    why, _ = proofs()
    ok(set(why.values()) == {f"vbmeta says nothing about {n}"}, f"proof: a vbmeta that does not name {n} {why}")
gbu.avb_hashes = known
ok(gbu.cpio_whole(info_n1["rd"]) and gbu.cpio_whole(info_n1["rd"] + bytes(300) + info_n["rd"]) and not gbu.cpio_whole(info_n1["rd"][:-200])
   and not gbu.cpio_whole(info_n1["rd"] + b"x") and not gbu.cpio_whole(b""), "proof: a ramdisk is read to its end, and one after another")
ok(sha(D) == before, "proof: nothing was written")

# second update: back into slot a, new kernel
rc, out = run("apply", D, "--image", N2, "--mode", "stick")
print(out)
ok(rc == 0 and "UPDATE OK: slot a" in out, "second update (new kernel) goes into slot a")
q = esp_read(D, E, "/loader/entries/lapis-quiet.conf").decode()
pq = esp_read(D, E, "/loader/entries/prev-lapis-quiet.conf").decode()
ok("linux /gbos/a/kernel.efi" in q and "initrd /gbos/a/initrd.img" in q and "initrd /gbos/b/initrd.img" in pq,
   "menu: current a with its own kernel, previous b")
ok(not esp_has(D, E, "/initrd.img"), "the first release's /initrd.img (old slot a) is gone")
ok(esp_has(D, E, "/kernel.efi"), "/kernel.efi stays: slot b (previous) still uses it")
lp2 = gbu.LP.read(lambda o, n: region(D, S + o, n), info_n["layout"]["super"] * MIB)
ok(all(lp2.part(n)["extents"] == lp1.part(n)["extents"] for n in [p["name"] for p in lp1.parts if p["name"].endswith("_b")]),
   "second update: slot b's extents unchanged")
ok(all(hashlib.sha256(region(D, a, l)).hexdigest() == keep_sha[n] for n, (a, l) in keep_ranges.items() if not n.endswith("_a")),
   "second update: data partitions still untouched")

# rollback and back
rc, out = run("rollback", D)
ok(rc == 0 and "ROLLBACK OK: slot b" in out, "rollback: slot b starts by default again")
rc, out = run("inspect", D)
ok("current slot b" in out and "previous slot on the menu: a" in out, "inspect after rollback")
rc, out = run("rollback", D)
ok(rc == 0 and "ROLLBACK OK: slot a" in out, "rollback twice: back to slot a")

# interrupted updates finish on a rerun, the running slot stays bootable meanwhile
for stop in ("removed:", "dynamic:", "physical:", "metadata:", "bootfiles:"):
    shutil.copy(N, D)
    env = dict(ENV, GBOS_UPDATE_TEST_FAIL_AT=stop[:-1])
    rc, out = run("apply", D, "--image", N1, "--mode", "stick", env=env)
    q = esp_read(D, E, "/loader/entries/lapis-quiet.conf").decode()
    r2, o2 = run("inspect", D)
    ok(rc == 1 and "initrd /initrd.img" in q and "update in progress: b" in o2, f"stopped after '{stop}': slot a still the default, state says b")
    ok(not [n for n, sl in menu_slots(D, E).items() if sl == "b"], f"stopped after '{stop}': no entry of the menu starts slot b")
    if stop == "dynamic:":
        rr, ro = run("rollback", D)
        ok(rr == 2 and "stopped halfway" in ro, "rollback is refused while an update is unfinished")
    rc, out = run("apply", D, "--image", N1, "--mode", "stick")
    ok(rc == 0 and "UPDATE OK: slot b" in out, f"stopped after '{stop}': the rerun finishes the update")

# a release built with GBOS_EMPTY_SLOT_B=1: system_b keeps its place and size, its content is zeros. Updates leave the
# same disk as they do from the full release, also after a stop in the first one, which must leave slot a as it was.
sys.path.insert(0, str(ROOT / "builder/lib"))
import empty_slot_b  # noqa: E402
NE, DF, DE = W / "ne.img", W / "from-full.img", W / "from-empty.img"
shutil.copy(N, NE); empty_slot_b.empty(NE)
(other_lba, other_n), = lp0.part("system_b")["extents"]
OB, OE = S + other_lba * 512, S + (other_lba + other_n) * 512
ok(region(N, OB, OE - OB) != bytes(OE - OB) == region(NE, OB, OE - OB) and region(N, 0, OB) == region(NE, 0, OB)
   and region(N, OE, os.path.getsize(N) - OE) == region(NE, OE, os.path.getsize(NE) - OE), "empty slot b: only system_b's content differs")


def used(img):
    """What a disk holds: every byte outside the ESP and super, super's tables and partitions, and the ESP's files."""
    n = info_n["layout"]["super"] * MIB
    lp = gbu.LP.read(lambda o, k: region(img, S + o, k), n)
    names = [l[2:] for l in sh("mdir", "-/", "-b", "-i", f"{img}@@{E}", "::/").decode().splitlines() if not l.endswith("/")]
    e_end = E + info_n["layout"]["EFI-SYSTEM"] * MIB
    return dict(before_esp=region(img, 0, E), esp={x: esp_read(img, E, x) for x in names}, to_super=region(img, e_end, S - e_end),
                tables=region(img, S, lp.first * 512), after=region(img, S + n, os.path.getsize(img) - S - n),
                parts={q["name"]: b"".join(region(img, S + x * 512, c * 512) for x, c in q["extents"]) for q in lp.parts})


def differs(one, two):
    return [k for k in one if one[k] != two[k]]


shutil.copy(N, DF); shutil.copy(NE, DE)
ok(differs(used(DF), used(DE)) == ["parts"], "empty slot b: before the update the comparison sees the difference")
rc, out = run("apply", DF, "--image", N1, "--mode", "stick")
after1 = used(DF)
for stop in (None, "removed:", "dynamic:", "physical:", "metadata:", "bootfiles:"):
    shutil.copy(NE, DE)
    if stop:
        rc, out = run("apply", DE, "--image", N1, "--mode", "stick", env=dict(ENV, GBOS_UPDATE_TEST_FAIL_AT=stop[:-1]))
        now, m = used(DE), menu_slots(DE, E)
        ok(rc == 1 and m.get("lapis-quiet.conf") == "a" and "b" not in m.values()
           and all(esp_read(DE, E, x) == esp_read(N, E, x) for x in files_of(DE, E, "lapis-quiet.conf"))
           and all(hashlib.sha256(now["parts"][n]).hexdigest() == h for n, h in a_data.items())
           and all(region(DE, *keep_ranges[n]) == region(N, *keep_ranges[n]) for n in keep_ranges if n.endswith("_a")),
           f"empty slot b: first update stopped after '{stop}': slot a starts, with all its files and partitions")
    rc, out = run("apply", DE, "--image", N1, "--mode", "stick")
    ok(rc == 0 and "UPDATE OK: slot b" in out and not differs(after1, used(DE)),
       f"empty slot b: the first update{f' (rerun after {stop})' if stop else ''} leaves the same disk as from the full release")
for img in (DF, DE):
    rc, out = run("apply", img, "--image", N2, "--mode", "stick")
    ok(rc == 0 and "UPDATE OK: slot a" in out, f"empty slot b: second update of {img.name}")
ok(not differs(used(DF), used(DE)), "empty slot b: the second update leaves the same disk too")
rc, out = run("rollback", DE)
ok(rc == 0 and "ROLLBACK OK: slot b" in out, "empty slot b: rollback after two updates")
drop(NE, DF, DE)

# from a release with the plain lapis.conf (v0.1) to one without it (v0.2 and later)
D3 = W / "disk3.img"; shutil.copy(N, D3)
N3 = W / "n3.img"; make_release(N3, vendor="v4", plain=False)
rc, out = run("apply", D3, "--image", N3, "--mode", "stick")
ok(rc == 0 and "UPDATE OK: slot b" in out, "update to a release without lapis.conf: slot b updated")
q3 = esp_read(D3, E, "/loader/entries/lapis-quiet.conf").decode()
ok("initrd /gbos/b/initrd.img" in q3 and esp_has(D3, E, "/loader/entries/prev-lapis-quiet.conf")
   and esp_has(D3, E, "/loader/entries/prev-lapis-debug.conf"), "... quiet starts slot b; quiet and serial-debug of slot a are the previous version")
ok(not esp_has(D3, E, "/loader/entries/lapis.conf") and not esp_has(D3, E, "/loader/entries/prev-lapis.conf"),
   "... the old plain entry is gone from the menu (no lapis.conf, no prev-lapis.conf)")
rc, out = run("inspect", D3)
ok(rc == 0 and "current slot b" in out and "previous slot on the menu: a" in out, "... inspect: current b, previous a")
rc, out = run("rollback", D3)
ok(rc == 0 and "ROLLBACK OK: slot a" in out and not esp_has(D3, E, "/loader/entries/lapis.conf"), "... rollback to slot a works without lapis.conf")
drop(D3, N3)

# NVMe mode with the installer stick's boot partition
shutil.copy(N, D)
for n in ("lapis-quiet.conf", "lapis-debug.conf", "lapis.conf"):    # an internal disk: lifted entries, as gbos-install.sh writes them
    t = esp_read(D, E, "/loader/entries/" + n).decode().replace(LIFT, "initcall_blacklist=mei_me_driver_init")
    (W / "f").write_text(t); sh("mcopy", "-o", "-i", f"{D}@@{E}", W / "f", "::/loader/entries/" + n)
X = W / "xboot.img"
with open(X, "wb") as f:
    f.truncate(16 * MIB)
sh("mformat", "-i", X, "-v", "XBOOT", "-F", "-c", 1, "-T", 32768, "-h", 2, "-s", 32, "::")
sh("mmd", "-i", X, "::/loader"); sh("mmd", "-i", X, "::/loader/entries"); sh("mmd", "-i", X, "::/gbos-nvme")
(W / "f").write_bytes(esp_read(D, E, "/kernel.efi")); sh("mcopy", "-i", X, W / "f", "::/gbos-nvme/kernel.efi")
(W / "f").write_bytes(esp_read(D, E, "/initrd.img")); sh("mcopy", "-i", X, W / "f", "::/gbos-nvme/initrd.img")
(W / "f").write_text("title Googlebook (internal disk)\nlinux /gbos-nvme/kernel.efi\ninitrd /gbos-nvme/initrd.img\noptions x\n")
sh("mcopy", "-i", X, W / "f", "::/loader/entries/gbos-nvme.conf")
for path in gbu.STICK_OWN:                       # what every installer stick has of its own
    (W / "f").write_text(f"title {path}\nlinux /vmlinuz-linux\ninitrd /initramfs-linux.img\noptions x\n"); sh("mcopy", "-i", X, W / "f", "::" + path)
with open(X, "rb") as f:                         # the stick's own boot partition, with its two tables different
    b = bytearray(f.read(1 << 20))
fat2 = (struct.unpack_from("<H", b, 14)[0] + struct.unpack_from("<I", b, 36)[0]) * 512
Xbad = W / "xbad.img"; shutil.copy(X, Xbad)
with open(Xbad, "r+b") as f:
    f.seek(fat2 + 40); f.write(b"\5\0\0\0")
Dbad = W / "dbad.img"; shutil.copy(D, Dbad)
rc, out = run("apply", Dbad, "--image", N1, "--mode", "nvme", "--stick-boot", Xbad)
ok(rc == 0 and "installer stick's boot partition: damaged" in out and "the two copies of the file table differ" in out and "ok   repaired: the installer stick's boot partition" in out
   and subprocess.run(["fsck.fat", "-n", Xbad], capture_output=True).returncode == 0, f"a stick with two different tables is repaired, and the update goes on: {out[-300:]}")
# what no update writes there is not touched, and not repaired: the stick's own kernel, its own entries
from fat_damage import Vol
for path in ("/vmlinuz-linux", "/loader/entries/gbos-update.conf"):
    shutil.copy(X, Xbad); shutil.copy(D, Dbad)
    (W / "f").write_bytes(b"own " * 2000); sh("mcopy", "-o", "-i", Xbad, W / "f", "::" + path)
    v = Vol(Xbad.read_bytes()); [v.link(k, v.chain(v.slot(path)[1])[2], 0) for k in (1, 0)]; Xbad.write_bytes(v.b)
    b = sha(Dbad), sha(Xbad)
    rc, out = run("apply", Dbad, "--image", N1, "--mode", "nvme", "--stick-boot", Xbad)
    ok(rc == 2 and f"the installer stick's boot partition: {path} is damaged" in out and "write the stick again, then run the update again" in out and b == (sha(Dbad), sha(Xbad)),
       f"a damaged {path} of the stick is refused, nothing written: {out[-300:]}")
drop(Dbad, Xbad)
rc, out = run("apply", D, "--image", N1, "--mode", "nvme", "--stick-boot", X)
print(out)
ok(rc == 0 and "UPDATE OK: slot b" in out, "nvme mode: update OK")
q = esp_read(D, E, "/loader/entries/lapis-quiet.conf").decode()
ok("initcall_blacklist=mei_me_driver_init" in q and "nvme_init" not in q and "module_blacklist=cros_ec,tpm,spi_intel" in q,
   "nvme mode: the new entries lift only the NVMe initcall block")
xs = esp_read(X, 0, "/loader/entries/gbos-nvme.conf").decode()
xp = esp_read(X, 0, "/loader/entries/gbos-nvme-prev.conf").decode()
ok("initrd /gbos-nvme/b/initrd.img" in xs and "initrd /gbos-nvme/a/initrd.img" in xp and "previous version" in xp,
   "nvme mode: the stick's menu starts slot b, its previous-version entry slot a")
ok(esp_read(X, 0, "/gbos-nvme/a/initrd.img") == esp_read(N, E, "/initrd.img") and not esp_has(X, 0, "/gbos-nvme/initrd.img"),
   "nvme mode: the stick keeps a copy of slot a's files; the old top-level copy is gone")

# NVMe + installer stick, the SECOND update (slot b -> a): stop after every step, then rerun (review I1)
Dn1, Xn1 = W / "nvme-after1.img", W / "xboot-after1.img"
shutil.copy(D, Dn1); shutil.copy(X, Xn1)               # the state after the first update: running b, previous a
N2b = W / "n2b.img"; make_release(N2b, vendor="v5")
for stop in ("stickprep:", "removed:", "dynamic:", "physical:", "metadata:", "bootfiles:", "stick:"):
    Dw, Xw = W / "nvme-w.img", W / "xboot-w.img"
    shutil.copy(Dn1, Dw); shutil.copy(Xn1, Xw)
    rc, out = run("apply", Dw, "--image", N2b, "--mode", "nvme", "--stick-boot", Xw, env=dict(ENV, GBOS_UPDATE_TEST_FAIL_AT=stop[:-1]))
    dm, xm = menu_slots(Dw, E), menu_slots(Xw, 0)
    # before 'removed' slot a is untouched, so its previous-version entries may still be there; from 'removed' on none
    ok(rc == 1 and dm.get("lapis-quiet.conf") == "b"
       and not [n for n, sl in dm.items() if sl == "a" and (stop != "stickprep:" or not n.startswith("prev-"))],
       f"2nd internal-disk update stopped after '{stop}': the disk's menu starts b, nothing starts a (being written)")
    if stop == "stick:":
        ok(xm.get("gbos-nvme.conf") == "a" and xm.get("gbos-nvme-prev.conf") == "b",
           f"... stick after '{stop}': 'internal disk' starts the finished slot a, 'previous version' still b")
    else:
        ok(xm.get("gbos-nvme-prev.conf") == "b" and not [n for n, sl in xm.items() if sl == "a"],
           f"... stick after '{stop}': 'previous version' starts b, no stick entry starts a")
    rc, out = run("apply", Dw, "--image", N2b, "--mode", "nvme", "--stick-boot", Xw)
    dm, xm = menu_slots(Dw, E), menu_slots(Xw, 0)
    ok(rc == 0 and "UPDATE OK: slot a" in out and dm.get("lapis-quiet.conf") == "a" and dm.get("prev-lapis-quiet.conf") == "b"
       and xm.get("gbos-nvme.conf") == "a" and xm.get("gbos-nvme-debug.conf") == "a" and xm.get("gbos-nvme-prev.conf") == "b",
       f"... the rerun after '{stop}' finishes: disk and stick start a, '(previous version)' b on both")
    ok(all(esp_has(Xw, 0, x) for n in ("gbos-nvme.conf", "gbos-nvme-prev.conf") for x in files_of(Xw, 0, n))
       and esp_read(Xw, 0, "/gbos-nvme/b/initrd.img") == esp_read(Dn1, E, "/gbos/b/initrd.img"),
       f"... the stick keeps an exact copy of slot b's files for its previous-version entry")
drop(Dw, Xw)
# rollback with the stick: both menus swap
shutil.copy(Dn1, W / "rb.img"); shutil.copy(Xn1, W / "rbx.img")
rc, out = run("rollback", W / "rb.img", "--stick-boot", W / "rbx.img")
dm, xm = menu_slots(W / "rb.img", E), menu_slots(W / "rbx.img", 0)
ok(rc == 0 and dm.get("lapis-quiet.conf") == "a" and xm.get("gbos-nvme.conf") == "a" and xm.get("gbos-nvme-prev.conf") == "b"
   and xm.get("gbos-nvme-debug.conf") == "a", "rollback --stick-boot: the disk's and the stick's menus start a, previous version b")
drop(W / "rb.img", W / "rbx.img")
# two installer sticks: a stick's own copy of the running slot can be older than what the slot now holds (another
# stick updated the disk since); the copy for 'previous version' comes from the internal disk
Dts, Xold, Xnew = W / "two.img", W / "two-x1.img", W / "two-x2.img"
shutil.copy(Dn1, Dts); shutil.copy(Xn1, Xold)          # running b; Xold: 'internal disk' b, 'previous version' a (v1)
with open(Xnew, "wb") as fh:
    fh.truncate(16 * MIB)
sh("mformat", "-i", Xnew, "-v", "XNEW", "-F", "-c", 1, "-T", 32768, "-h", 2, "-s", 32, "::")
sh("mmd", "-i", Xnew, "::/loader"); sh("mmd", "-i", Xnew, "::/loader/entries")
r1, _ = run("apply", Dts, "--image", N2b, "--mode", "nvme", "--stick-boot", Xnew)     # the other stick: b -> a (v5)
# ... and that stick updates the disk once more (a -> b): the old stick's menu has the slots right, its files not
Dc, Yc, Xc = W / "two-c.img", W / "two-yc.img", W / "two-xc.img"
shutil.copy(Dts, Dc); shutil.copy(Xnew, Yc); shutil.copy(Xn1, Xc)
make_release(W / "n7.img", vendor="v7")
rc, _ = run("apply", Dc, "--image", W / "n7.img", "--mode", "nvme", "--stick-boot", Yc)
b = sha(Dc); rr, ro = run("rollback", Dc, "--stick-boot", Xc)
ok(rc == 0 and rr == 2 and "starts other boot files" in ro and sha(Dc) == b,
   "rollback --stick-boot with a stick whose copies are not the disk's boot files: refused, nothing written")
make_release(W / "n6.img", vendor="v6")
r2, out = run("apply", Dts, "--image", W / "n6.img", "--mode", "nvme", "--stick-boot", Xold)   # the old stick: a -> b
xm = menu_slots(Xold, 0)
ok(r1 == 0 and r2 == 0 and xm.get("gbos-nvme-prev.conf") == "a" and xm.get("gbos-nvme.conf") == "b"
   and esp_read(Xold, 0, "/gbos-nvme/a/initrd.img") == esp_read(Dts, E, "/gbos/a/initrd.img")
   and esp_read(Xn1, 0, "/gbos-nvme/a/initrd.img") != esp_read(Dts, E, "/gbos/a/initrd.img"),
   "a stick with an older copy of the running slot: its 'previous version' gets what the internal disk's slot holds")
drop(Dts, Xold, Xnew, Dc, Yc, Xc, W / "n7.img", W / "n6.img")
# internal disk + installer stick on an ESP without room for both versions (a Google build with a new kernel): stop
# inside the window, rerun with the same stick: the running version's files are gone from the disk, its copy comes
# from the stick (review round 2, N3 X1)
Dw2 = W / "nvme-small.img"; info_w2 = make_release(Dw2, vendor="v1", esp_mib=8, kernel_kib=3900)
Ew2 = info_w2["start"]["EFI-SYSTEM"]
for n in ("lapis-quiet.conf", "lapis-debug.conf", "lapis.conf"):
    t_ = esp_read(Dw2, Ew2, "/loader/entries/" + n).decode().replace(LIFT, "initcall_blacklist=mei_me_driver_init")
    (W / "f").write_text(t_); sh("mcopy", "-o", "-i", f"{Dw2}@@{Ew2}", W / "f", "::/loader/entries/" + n)
a_initrd = esp_read(Dw2, Ew2, "/initrd.img")
S1n = W / "small1n.img"; make_release(S1n, vendor="v2", esp_mib=8, kernel_kib=3900, kernel="kern9")
Xw2 = W / "xboot-small.img"
with open(Xw2, "wb") as fh:
    fh.truncate(16 * MIB)
sh("mformat", "-i", Xw2, "-v", "XW2", "-F", "-c", 1, "-T", 32768, "-h", 2, "-s", 32, "::")
sh("mmd", "-i", Xw2, "::/loader"); sh("mmd", "-i", Xw2, "::/loader/entries")
# its old files of slot b go only after the copy of slot a is there, so their room does not count for that copy
Xf = W / "xboot-full.img"; shutil.copy(Xw2, Xf); sh("mmd", "-i", Xf, "::/gbos-nvme", "::/gbos-nvme/b")
for path, n in (("/gbos-nvme/b/kernel.efi", 8 * MIB), ("/notes", 11 * MIB // 2)):
    (W / "f").write_bytes(bytes(n)); sh("mcopy", "-i", Xf, W / "f", "::" + path)
b = sha(Dw2), sha(Xf); rc, out = run("apply", Dw2, "--image", S1n, "--mode", "nvme", "--stick-boot", Xf)
ok(rc == 2 and "has no room for the internal disk's boot files" in out and b == (sha(Dw2), sha(Xf)), f"refuses a stick that gets room only later; nothing written: {out[-200:]}")
drop(Xf)
r1, o1 = run("apply", Dw2, "--image", S1n, "--mode", "nvme", "--stick-boot", Xw2,
             env=dict(ENV, GBOS_UPDATE_TEST_FAIL_AT="oldremoved"))
xm1 = menu_slots(Xw2, 0)
r2, o2 = run("apply", Dw2, "--image", S1n, "--mode", "nvme", "--stick-boot", Xw2)
xm2 = menu_slots(Xw2, 0)
ok(r1 == 1 and "cannot start Googlebook now" in o1 and "installer stick" in o1 and xm1.get("gbos-nvme.conf") == "a"
   and r2 == 0 and menu_slots(Dw2, Ew2).get("lapis-quiet.conf") == "b" and xm2.get("gbos-nvme.conf") == "b"
   and xm2.get("gbos-nvme-prev.conf") == "a" and esp_read(Xw2, 0, "/gbos-nvme/a/initrd.img") == a_initrd,
   "internal disk + stick, window: stopped after the old files went (stick still starts a), the rerun takes slot a's copy from the stick")
drop(Dw2, S1n, Xw2)
# a stick whose FAT claims more than its partition: refused before mtools touches either disk (N3 X5)
Xbpb = W / "xbpb.img"; shutil.copy(Xn1, Xbpb); Dbs = W / "nvme-bpb.img"; shutil.copy(Dn1, Dbs)
with open(Xbpb, "r+b") as fh:
    fh.seek(19); fh.write(b"\0\0"); fh.seek(32); fh.write(struct.pack("<I", 1 << 22))
b1, b2 = sha(Dbs), sha(Xbpb)
rc, out = run("apply", Dbs, "--image", N2b, "--mode", "nvme", "--stick-boot", Xbpb)
ok(rc == 2 and "its FAT says" in out and sha(Dbs) == b1 and sha(Xbpb) == b2,
   "refuses an installer stick whose FAT reaches past its partition; neither disk changed")
drop(Xbpb, Dbs)
# rollback --stick-boot: a stick whose entries are the other way round, and one whose copy has another kernel (N3 X3, N4)
Drb, Xrb = W / "rb2.img", W / "rbx2.img"
shutil.copy(Dn1, Drb); shutil.copy(Xn1, Xrb)
cur_t, prev_t = esp_read(Xrb, 0, "/loader/entries/gbos-nvme.conf"), esp_read(Xrb, 0, "/loader/entries/gbos-nvme-prev.conf")
(W / "f").write_bytes(prev_t); sh("mcopy", "-o", "-i", Xrb, W / "f", "::/loader/entries/gbos-nvme.conf")
(W / "f").write_bytes(cur_t); sh("mcopy", "-o", "-i", Xrb, W / "f", "::/loader/entries/gbos-nvme-prev.conf")
b1, b2 = sha(Drb), sha(Xrb)
rc, out = run("rollback", Drb, "--stick-boot", Xrb)
ok(rc == 2 and "do not match this disk's menu" in out and sha(Drb) == b1 and sha(Xrb) == b2,
   "rollback --stick-boot refuses a stick whose entries start the slots the other way round; nothing written")
shutil.copy(Xn1, Xrb)
(W / "f").write_bytes(b"not the kernel of slot a"); sh("mcopy", "-o", "-i", Xrb, W / "f", "::/gbos-nvme/a/kernel.efi")
b1, b2 = sha(Drb), sha(Xrb)
rc, out = run("rollback", Drb, "--stick-boot", Xrb)
ok(rc == 2 and "starts other boot files" in out and sha(Drb) == b1 and sha(Xrb) == b2,
   "rollback --stick-boot refuses a stick whose copy has another kernel than the disk's; nothing written")
drop(Drb, Xrb)
# a stick that has no room for the internal disk's files (review I2: M8)
Xt = W / "xtiny.img"
with open(Xt, "wb") as fh:
    fh.truncate(1 * MIB)
sh("mformat", "-i", Xt, "-v", "XT", "-F", "-c", 1, "-T", 2048, "-h", 2, "-s", 32, "::")
sh("mmd", "-i", Xt, "::/loader"); sh("mmd", "-i", Xt, "::/loader/entries")
b = sha(Dn1); rc, out = run("apply", Dn1, "--image", N2b, "--mode", "nvme", "--stick-boot", Xt)
ok(rc == 2 and "no room" in out and sha(Dn1) == b, "refuses a stick without room for the internal disk's boot files; nothing written")
drop(Xt, Dn1, Xn1, N2b, X, N2)
# rollback across Google builds needs --allow-build-change
Db = W / "build.img"; shutil.copy(N, Db)
make_release(W / "newbuild.img", vendor="v6", build=16452300)
rc, out = run("apply", Db, "--image", W / "newbuild.img", "--mode", "stick")
rr, ro = run("rollback", Db)
ok(rc == 0 and rr == 2 and "--allow-build-change" in ro and menu_slots(Db, E).get("lapis-quiet.conf") == "b",
   "rollback to an older Google build is refused without --allow-build-change")
rr, ro = run("rollback", Db, "--allow-build-change")
ok(rr == 0 and menu_slots(Db, E).get("lapis-quiet.conf") == "a", "... and done with it")
drop(Db, W / "newbuild.img")

# no room for both versions on the ESP
Dsmall = W / "small.img"; info_s = make_release(Dsmall, vendor="v1", esp_mib=8, kernel_kib=3900)
make_release(W / "small1.img", vendor="v2", esp_mib=8, kernel_kib=3900, kernel="kern9")
b = sha(Dsmall)
rc, out = run("apply", Dsmall, "--image", W / "small1.img", "--mode", "stick")
ok(rc == 2 and "no room to keep the previous version" in out and sha(Dsmall) == b, "no room on the ESP: refused without --without-fallback")
rc, out = run("apply", Dsmall, "--image", W / "small1.img", "--mode", "stick", "--without-fallback")
Es = info_s["start"]["EFI-SYSTEM"]
ok(rc == 0 and "UPDATE OK: slot b" in out and not esp_has(Dsmall, Es, "/loader/entries/prev-lapis-quiet.conf"),
   "--without-fallback: updated, no previous-version entry")
make_release(Dsmall, vendor="v1", esp_mib=8, kernel_kib=3900)
rc, out = run("apply", Dsmall, "--image", W / "small1.img", "--mode", "stick", "--without-fallback",
              env=dict(ENV, GBOS_UPDATE_TEST_FAIL_AT="oldremoved"))
ok(rc == 1 and "cannot start Googlebook now" in out, "--without-fallback, no room even for the new files first: a stop inside the window says so")
rc, out = run("apply", Dsmall, "--image", W / "small1.img", "--mode", "stick", "--without-fallback")
ok(rc == 0 and menu_slots(Dsmall, Es).get("lapis-quiet.conf") == "b" and all(esp_has(Dsmall, Es, x) for x in files_of(Dsmall, Es, "lapis-quiet.conf")),
   "... the rerun finishes it: the menu starts b and every file it names is there")
# the window lasts until the menu is switched: a stop after the new boot files says so too, and a rerun whose
# running files are gone is inside the window from its first write (review round 2, N1)
for stops in (("bootfiles",), ("oldremoved", "removed"), ("oldremoved", "dynamic")):
    make_release(Dsmall, vendor="v1", esp_mib=8, kernel_kib=3900)
    said = []
    for st in stops:
        rc, out = run("apply", Dsmall, "--image", W / "small1.img", "--mode", "stick", "--without-fallback",
                      env=dict(ENV, GBOS_UPDATE_TEST_FAIL_AT=st))
        said.append(rc == 1 and "cannot start Googlebook now" in out and "installer stick" not in out
                    and "still starts the version that ran before" not in out)
    rc, out = run("apply", Dsmall, "--image", W / "small1.img", "--mode", "stick", "--without-fallback")
    ok(all(said) and rc == 0 and menu_slots(Dsmall, Es).get("lapis-quiet.conf") == "b",
       f"window: a stop after {' then '.join(stops)} says the disk's own menu starts nothing (no stick named); the rerun finishes")
drop(Dsmall, W / "small1.img")
# new files first: the ESP has room for the new files next to the old ones, but not for a previous version
Dnf = W / "newfirst.img"; shutil.copy(N, Dnf)
for stop in ("bootfiles", None):
    env = dict(ENV, GBOS_UPDATE_TEST_NO_PREV_ROOM="1", **({"GBOS_UPDATE_TEST_FAIL_AT": stop} if stop else {}))
    rc, out = run("apply", Dnf, "--image", N1, "--mode", "stick", "--without-fallback", env=env)
    m = menu_slots(Dnf, E)
    if stop:
        ok(rc == 1 and m.get("lapis-quiet.conf") == "a" and all(esp_has(Dnf, E, x) for x in files_of(Dnf, E, "lapis-quiet.conf")),
           "no room for a previous version: stopped after the new boot files, the old version still starts with all its files")
ok(rc == 0 and m.get("lapis-quiet.conf") == "b" and not esp_has(Dnf, E, "/initrd.img") and esp_has(Dnf, E, "/kernel.efi")
   and all(esp_has(Dnf, E, x) for x in files_of(Dnf, E, "lapis-quiet.conf")) and not any(n.startswith("prev-") for n in m),
   "... rerun: the menu starts b; the old initrd is gone after the switch, the kernel both slots share stays")

# the write guard refuses a range outside what an update may write
g = gbu.Disk(str(W / "n1.img"), write=True)
g.guard([(0, MIB, "the partition table")])
try:
    g.pwrite(512, b"x"); ok(False, "write guard")
except gbu.Failed:
    ok(True, "write guard: a write into a forbidden range fails before it happens")
drop(Dnf, D, N, N1, W / "esp-build.img", W / "f")

finish()

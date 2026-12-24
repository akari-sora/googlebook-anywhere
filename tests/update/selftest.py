#!/usr/bin/env python3
"""Self-test of install/gbos-update.py on small synthetic Googlebook disks (no root, no QEMU, no real disk).

usage: tests/update/selftest.py <empty work dir>
Needs python3, mtools (mformat, mcopy, mdir, mmd, mdel, minfo, mtype), dosfstools (fsck.fat), lz4 and zstd.

A fake release has the real layout in miniature: a GPT with the slot partitions (a and b), super with Android LP
metadata (three metadata slots, groups for a and b, system_b holding "system_other" like the real images), an ESP with
kernel.efi, an initrd ending in a bootconfig, loader.conf and the three entries, a vbmeta with an AVB public key.
Every case checks the result byte for byte; every refusal checks that the disk did not change at all.
"""
import atexit, contextlib, fcntl, hashlib, os, random, resource, re, shutil, struct, subprocess, sys, tempfile, types, uuid, zlib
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
                 super_mib=40, esp_mib=8, kernel_kib=256, big=None, dyn_extra=0, plain=True, new_dyn=None, group_mib=None, timeout=5):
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
                     "androidboot.vendor.apex.com.android.hardware.gatekeeper=com.android.hardware.gatekeeper.nonsecure"])
    tmp = W / "f"
    tmp.write_bytes(rd + bc); sh("mcopy", "-i", esp, tmp, "::/initrd.img")
    tmp.write_bytes(rnd(kernel, kernel_kib * 1024)); sh("mcopy", "-i", esp, tmp, "::/kernel.efi")
    sh("mmd", "-i", esp, "::/loader"); sh("mmd", "-i", esp, "::/loader/entries"); sh("mmd", "-i", esp, "::/EFI")
    sh("mmd", "-i", esp, "::/EFI/BOOT")
    tmp.write_bytes(rnd("systemd-boot", 5000)); sh("mcopy", "-i", esp, tmp, "::/EFI/BOOT/BOOTX64.EFI")
    tmp.write_bytes(b"default lapis-quiet.conf\ntimeout %d\neditor no\nauto-firmware no\n" % timeout); sh("mcopy", "-i", esp, tmp, "::/loader/loader.conf")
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
N = W / "n.img"; info_n = make_release(N, vendor="v1")
N1 = W / "n1.img"; info_n1 = make_release(N1, vendor="v2", timeout=4)      # N1 and N2 have another loader.conf than N
N2 = W / "n2.img"; info_n2 = make_release(N2, vendor="v3", kernel="kern3", timeout=4)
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
            uf.install(u, kw.pop("wrap", lambda x: x)(d), gbu, tmp, unknown_release_ok=kw.pop("unknown", True))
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
    full, delta = U / "full.upd", U / "delta.upd"
    uf.write_update(rel_n1, ukey, "0.3.6", full, gbu, b"engine")
    uf.write_update(rel_n1, ukey, "0.3.6", delta, gbu, b"engine", against=rel_n)
    for name, path in (("full", full), ("delta", delta)):
        shutil.copy(N, DU)
        ok(not same_disk(DR, DU), f"update file ({name}): the disk differs before the update")
        rel_u, why = uf_apply(DU, path)
        ok(rc == 0 and rel_u and same_disk(DR, DU), f"update file ({name}): the same disk as an update from the image {why}")
    print(f"     full {full.stat().st_size} bytes, delta {delta.stat().st_size} bytes")
    ok(delta.stat().st_size < full.stat().st_size / 2, "update file: the delta leaves out what the running slot has")
    ok(uf.installed_release(gbu.Installed(gbu.Disk(str(DU)), tempfile.mkdtemp(dir=U))) == "0.3.6", "update file: the installed release is recorded")

    # back into slot a from the recorded release; an older one is refused
    next_u = U / "next.upd"
    uf.write_update(rel_n, ukey, "0.3.7", next_u, gbu, b"engine", against=rel_n1)
    rel_u, why = uf_apply(DU, next_u, unknown=False)
    ok(rel_u and menu_slots(DU, E).get("lapis-quiet.conf") == "a", f"update file: a second delta goes into slot a, read from slot b {why}")
    before = hashlib.sha256(DU.read_bytes()).hexdigest()
    rel_u, why = uf_apply(DU, full, unknown=False)
    ok(not rel_u and "older than this system" in why and hashlib.sha256(DU.read_bytes()).hexdigest() == before, f"update file: an older project release is refused, nothing written: {why}")

    # refused before the first write
    shutil.copy(N, DU)
    before = hashlib.sha256(DU.read_bytes()).hexdigest()
    blob = bytearray(delta.read_bytes())
    at = [c[3] for c in uf.Update(*uf.file_reader(delta), upub).manifest.items["phys", "init_boot"]["chunks"]]
    blob[at[0]] ^= 1                                               # not a file of the ESP: those are read before any write anyway
    (U / "bad.upd").write_bytes(blob)
    other = U / "other.upd"
    uf.write_update(rel_n1, ukey, "0.3.6", other, gbu, b"engine", against=rel_n1)


    def inconsistent(name, omit=None, build=0):
        """An update file with a good signature that does not fit together: an item left out, or another Google build."""
        real, path = uf.items_of, U / f"{name}.upd"
        uf.items_of = lambda *a: [i for i in real(*a) if i[:2] != omit]
        rel_n1.build += build
        try:
            uf.write_update(rel_n1, ukey, "0.3.6", path, gbu, b"engine")
        finally:
            uf.items_of = real
            rel_n1.build -= build
        return path


    for name, path, kw, want in (("a damaged slot partition", U / "bad.upd", {}, "is damaged"),
                                 ("a delta for another running system", other, {}, "the running system differs"),
                                 ("an unrecorded installed release", delta, dict(unknown=False), "does not say which release"),
                                 ("a file without a partition", inconsistent("nopart", ("dyn", "product")), {}, "do not match"),
                                 ("a file without a slot partition", inconsistent("nophys", ("phys", "pvmfw")), {}, "do not match"),
                                 ("a file without super metadata", inconsistent("nohead", ("head", "super")), {}, "no super metadata"),
                                 ("a file without a kernel", inconsistent("nokernel", ("esp", "/kernel.efi")), {}, "has no /kernel.efi"),
                                 ("a file whose content is another build", inconsistent("build", build=1), {}, "than its manifest says")):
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
        uf.write_update(uf_release(img, name.replace(" ", "-")), ukey, "0.3.6", path, gbu, b"engine")
        shutil.copy(N, DU)
        rel_u, why = uf_apply(DU, path)
        ok(not rel_u and want in why and hashlib.sha256(DU.read_bytes()).hexdigest() == before, f"update file: {name} is refused, nothing written: {why}")
        drop(img); path.unlink()
    rel_u, why = uf_apply(DU, full, key=rel_n.key)
    ok(not rel_u and "is the AVB key" in why and hashlib.sha256(DU.read_bytes()).hexdigest() == before, f"update file: the AVB key as update key is refused: {why}")

    # a disk with 0.3.6 in slot b; the record of the installed release
    D6 = W / "uf-036.img"
    shutil.copy(N, D6)
    ok(uf_apply(D6, full)[0], "update file: 0.3.6 installed in slot b")


    good = esp_read(D6, E, "/gbos/b/release.txt")
    for name, data, want in (("cut off", good[:-20], "is damaged"), ("of another build", good.replace(b"build 1", b"build 2"), "is damaged"),
                             ("empty", b"", "is damaged"), ("without a version", good.replace(b"0.3.6", b"0.3"), "not X.Y.Z"),
                             ("of an image", good.replace(b"signed update file, release 0.3.6", b"image 0.3.6"), "does not say which release")):
        shutil.copy(D6, DU); esp_write(DU, "/gbos/b/release.txt", data)
        was = hashlib.sha256(DU.read_bytes()).hexdigest()
        rel_u, why = uf_apply(DU, next_u, unknown=want == "is damaged")
        ok(not rel_u and want in why and hashlib.sha256(DU.read_bytes()).hexdigest() == was, f"update file: a release record {name} is refused: {why}")
    real, inst6 = gbu.Fat.ls, gbu.Installed(gbu.Disk(str(D6)), tempfile.mkdtemp(dir=U))
    gbu.Fat.ls = lambda self, path: [] if path == "/gbos/b" else real(self, path)
    got = uf.installed_release(inst6)
    gbu.Fat.ls = real
    ok(got == "0.3.6", f"update file: a folder that mtools cannot list is no missing record: {got}")

    # from a release whose system_b was left empty: both updates give the disk that the image updates give, also after a stop
    NE, R1, R2 = W / "uf-empty.img", W / "uf-ref1.img", W / "uf-ref2.img"
    shutil.copy(N, NE)
    a, n = gbu.LP.read(lambda o, n: region(N, info_n["start"]["super"] + o, n), 40 * MIB).part("system_b")["extents"][0]
    with open(NE, "r+b") as f:
        f.seek(info_n["start"]["super"] + a * 512); f.write(bytes(n * 512))
    shutil.copy(NE, R1)
    rc, out = run("apply", R1, "--image", N1, "--mode", "stick")
    shutil.copy(R1, R2)
    rc2, out = run("apply", R2, "--image", N, "--mode", "stick")
    ok(rc == rc2 == 0 and not same_disk(NE, N), "empty system_b: the reference disks, updated from the images")
    for name, path in (("full", full), ("delta", delta)):
        shutil.copy(NE, DU)
        gbu.FAIL_AT = "dynamic"
        rel_u, why = uf_apply(DU, path)
        gbu.FAIL_AT = ""
        ok(not rel_u and "test hook" in why and menu_slots(DU, E).get("lapis-quiet.conf") == "a", f"empty system_b ({name}): after a stopped first update slot a still starts")
        first, whole = uf_apply(DU, path), same_disk(R1, DU)
        second = uf_apply(DU, next_u, unknown=False)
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
            return uf_apply(disk, path, unknown=False)[1], log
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
    uf.write_update(rel_n1, ukey, "0.3.8", after_upd, gbu, b"engine", against=rel_n)
    uf.write_update(rel_n1, ukey, "0.3.6", older, gbu, b"engine")
    D8, DS = W / "uf-038.img", W / "uf-stopped.img"
    shutil.copy(D7, D8)
    ok(uf_apply(D8, after_upd, unknown=False)[0], "update file: 0.3.8 goes into slot b as a delta to 0.3.7")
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
    rel_u, why = uf_apply(DU, next_u, unknown=False)
    gbu.Disk = real_disk
    ok(not rel_u and "open for reading only" in why and sha(DU) == was, f"update file: a disk opened for reading only is refused, nothing written: {why}")
    traced(DU, next_u, menu + "lapis-debug.conf")
    _, log = traced(DU, next_u)
    ok([x for x in log if x.startswith(menu)] == [menu + n for n in ("lapis-debug.conf", "lapis.conf")] and
       all(log[log.index(x) + 1] == "flush" for x in log if x.startswith(menu)), f"a half-changed menu: only the missing entries are written, each one flushed: {log}")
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
    uf.write_update(uf_release(N2, "n2"), ukey, "0.3.7", new_kernel, gbu, b"engine")
    with_updater(N, DU, "/kernel.efi")
    was = updater_files(DU, "/kernel.efi")
    first, second = uf_apply(DU, full), uf_apply(DU, new_kernel, unknown=False)
    ok(first[0] and second[0] and len(was) == 3 and updater_files(DU, "/kernel.efi") == was, f"the updater's entry, initrd and kernel survive two updates {first[1]}{second[1]}")
    ok("gbos-self-update.conf" not in gbu.Installed(gbu.Disk(str(DU)), tempfile.mkdtemp(dir=U)).slot_of, "the updater's entry counts for no slot")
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
    drop(DR, DU, D6, D7, D8, DS)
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
    from cuts import Cuts, Recorder, copy, replay, stick_of, windows
    from fat_damage import Vol, damage
    os.environ["GBOS_UPDATE_TEST"] = "1"
    ESP_LEN = info_n["layout"]["EFI-SYSTEM"] * MIB
    N3 = W / "n3.img"; make_release(N3, vendor="v4", kernel="kern4")
    cuts = Cuts(gbu, E, ESP_LEN, W)
    real_limit, gbu.FAT_LIMIT = gbu.FAT_LIMIT, 20    # an engine that lets mtools hang fails sooner

    def quiet(*args, engine=gbu):
        """(done, why not) of an engine in this process"""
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
        return rc == 0, "" if rc == 0 else " ".join(said[-2:])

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
        if CUTS_OF == "named" or CUTS_OF == "stick" and "installer stick" not in name:
            return
        had = len(cuts.failed)
        n, torn = cuts.check(name, *args, **kw)
        new = cuts.failed[had:]
        sticks = f", {cuts.sticks} with a torn stick" if cuts.sticks else ""
        ok(n and torn + cuts.sticks and not new, f"cuts, {name}: {n} disks, {torn} of them with a torn boot partition{sticks}; {len(new)} not finished {'; '.join(new[:3])}")
        print(*new[3:], sep="\n")

    rels = {n: uf_release(p, "cuts-" + n) for n, p in (("n1", N1), ("n3", N3))}
    first, after_first = U / "cuts-1.upd", U / "cuts-2.upd"
    uf.write_update(rels["n1"], ukey, "0.3.6", first, gbu, b"engine")
    uf.write_update(rels["n3"], ukey, "0.3.7", after_first, gbu, b"engine", against=rels["n1"])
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
    ev2 = recorded(A1, A2, lambda d: uf_apply(d, after_first, unknown=False))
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
        for n in ("lapis-quiet.conf", "lapis-debug.conf", "lapis.conf"):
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

    def starts(img, known):
        """An entry of the disk or of its stick leads to a kernel and an initrd that belong together. Read as firmware
        does it, through the first file table"""
        for v in (Vol(cuts.esp(img)), Vol(stick_of(img).read_bytes())):
            def read(path):
                at, c, _ = v.slot(path)
                out, size = bytearray(), struct.unpack_from("<I", v.b, at + 28)[0]
                while len(out) < size and 2 <= c < v.n + 2:
                    out, c = out + v.b[v.at(c):v.at(c) + 512], v.link(0, c) & 0x0FFFFFFF
                return bytes(out[:size])
            for n in (*gbu.ENTRIES, *(gbu.PREV + n for n in gbu.ENTRIES), "gbos-nvme.conf", "gbos-nvme-prev.conf", "gbos-nvme-debug.conf"):
                try:
                    e = gbu.entry_parse(read("/loader/entries/" + n).decode())
                    if (read(e["linux"]), read(e["initrd"][-1])) in known:
                        return True
                except (KeyError, gbu.Refuse, UnicodeDecodeError):
                    pass
        return False

    DI, D1, DT, DR2 = (W / f"cuts-{n}.img" for n in ("i", "i1", "it", "ir"))
    for name, start, rel, default in (("both versions", N, N1, "quiet"), ("one version", S, S1, "quiet"), ("both versions, debug the default", N, N1, "debug")) if CUTS_OF in ("", "stick") else ():
        with_stick(DI, start, default)
        beside = lambda d: quiet("apply", d, "--image", rel, "--mode", "nvme", "--stick-boot", stick_of(d))
        name = "internal disk with the installer stick, room for " + name
        ev = ev0 = recorded(DI, D1, beside)
        known = {(esp_read(DI, E, "/kernel.efi"), esp_read(DI, E, "/initrd.img")), (esp_read(D1, E, "/gbos/b/kernel.efi") if esp_has(D1, E, "/gbos/b/kernel.efi") else esp_read(D1, E, "/kernel.efi"), esp_read(D1, E, "/gbos/b/initrd.img"))}
        ok(starts(DI, known) and starts(D1, known), "cuts: the disk starts before and after the update")
        again_, good = again(beside, D1, rel)
        dark = W / "nothing-starts"

        def then(img):
            if not starts(img, known):
                with open(dark, "a") as f:
                    f.write("x")
            return again_(img)
        dark.write_text("")
        report(name + ", the same again", DI, ev, then, good, CUTS)
        print(f"     nothing started until then: {len(dark.read_text())}")
        if start == N:                               # the menu is switched, and the next run is made from another stick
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
        torn = [(what, base, c) for what, base, some in windows(ev, random.Random(9), 6) for c in some if cuts.torn(replay(DI, base, DT, patch=c), stick=True)]
        ok(len(torn) > 3, f"cuts: {len(torn)} torn sticks to repair")
        for k, (what, base, c) in enumerate(torn[::max(1, len(torn) // (1 + CUTS // 3))]):
            ev = recorded(replay(DI, base, DT, patch=c), DR2, beside)
            wrote = [w for w, _ in ev]
            ok("repair stick" in wrote and "mcopy /gbos-nvme/a/kernel.efi" not in wrote[:wrote.index("repair stick")], f"cuts: a stick cut at '{what[:60]}' is repaired before mtools writes it")
            report(f"{name}, during the repair of the stick ({k + 1})", DT, ev, again_, good, CUTS, seed=k, only="repair stick")
        # random damage of the stick, before the update and while the disk itself starts nothing or only the new version
        for what, until in (("before the update", None), ("a stopped update", "mcopy /loader/entries/lapis-quiet" if start == N else "mcopy /gbos/b/kernel")):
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
    for what, base, some in windows(ev_, random.Random(9), 1):
        replay(R0, base, DT, patch=some[0]); ran = starts(DT, new)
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
                if not (starts(DT, new) if start == R0 else "b" in menu_slots(DT, E).values()):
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
    def sectors(patch):
        out = {}
        for at, b in patch.items():
            out.setdefault(E + at // 512 * 512, bytearray(esp.b[at // 512 * 512:at // 512 * 512 + 512]))[at % 512] = b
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

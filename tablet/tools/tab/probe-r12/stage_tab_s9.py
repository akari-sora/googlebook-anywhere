#!/usr/bin/env python3.14
"""Stage the full Quartz p29 guest root + the Tab overlay + Turnip KGSL as gzip parts for the Tab S9 rehost.

Unlike the S21+ (stage_full_r11.py, trimmed rel8 cache) nothing is trimmed: every one of the 5,304 manifest
files ships and guest_slot_r12.sh checks them all on the tablet before the first guest exec.

On a Mac: APFS is case-insensitive, so the 14 files whose names differ only in case come from the separate
collision tar (member names rewritten, never extracted on the Mac). The input tree lost its group/other mode bits
on the copy (umask 077); members get them back from the owner bits. AppleDouble `._*` files are never staged.
Parts stay small (PART_BYTES uncompressed) so the device needs little temporary space per part.
Google binaries never go into git: the stage directory is under build/ (gitignored).
"""
import argparse
from concurrent.futures import ProcessPoolExecutor
import gzip
import hashlib
import os
from pathlib import Path
import shutil
import tarfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
INPUTS = Path(os.environ.get("RH_INPUTS", Path.home() / "googlebook/rehost-inputs"))
ROOTSRC = INPUTS / "quartz-root-p29"
COLLISIONS = INPUTS / "quartz-root-p29-case-collisions.tar"
OVERLAY = ROOT / "build/tab-overlay/overlay"
APP_NATIVE = ROOT / "app/build-boot-tab/lib/arm64-v8a"
KGSL = Path(os.environ.get("RH_KGSL", Path.home() / "googlebook/rehost-build/turnip/vulkan.kgsl.so"))
PHONESKY = INPUTS / "restore/Phonesky.apk"
PHONESKY_SHA256 = "c05fae0e20e9226e2f491924a95386521c2c3fc4b2f25a591d47b133e109a0d5"
PART_BYTES = 480 * 1024 * 1024
TOP_PARTS = ("system", "apex", "system_ext", "product")


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def norm(ti):
    """Restore group/other bits from the owner bits; keep directories owner-writable for later parts."""
    ti.uid = ti.gid = 0
    ti.uname = ti.gname = ""
    if not ti.issym():
        m = ti.mode & 0o7777
        m |= ((m & 0o500) >> 3) | ((m & 0o500) >> 6)
        if ti.isdir():
            m |= 0o700
        ti.mode = m
    return ti


def write_part(job):
    out, base, names = job
    with gzip.open(out, "wb", compresslevel=1) as gz, tarfile.open(fileobj=gz, mode="w", format=tarfile.GNU_FORMAT) as tar:
        for rel in names:
            tar.add(str(base / rel), arcname=rel, recursive=False, filter=norm)
    return out


def collision_names():
    with tarfile.open(COLLISIONS) as t:
        return [m.name.split("/", 1)[1] for m in t.getmembers() if m.isfile()]


def plan_root(skip_lower):
    dirs, links, files = [], [], []
    for dirpath, dirnames, filenames in os.walk(ROOTSRC):
        dirnames.sort()
        rel_dir = os.path.relpath(dirpath, ROOTSRC)
        for d in list(dirnames):
            p = Path(dirpath, d)
            rel = os.path.normpath(os.path.join(rel_dir, d))
            if d.startswith("._"):
                dirnames.remove(d)
                continue
            if p.is_symlink():
                links.append(rel)
                dirnames.remove(d)
            else:
                dirs.append(rel)
        for f in sorted(filenames):
            if f.startswith("._") or f == ".DS_Store":
                continue
            rel = os.path.normpath(os.path.join(rel_dir, f))
            if rel == "sha-guest.txt" or rel.lower() in skip_lower:
                continue
            p = Path(dirpath, f)
            if p.is_symlink():
                links.append(rel)
            else:
                files.append((rel, p.stat().st_size))
    return dirs, links, files


def bins(files):
    groups = {}
    for rel, size in files:
        top = rel.split("/", 1)[0] if "/" in rel else "base"
        groups.setdefault(top if top in TOP_PARTS else "base", []).append((rel, size))
    out = []
    for idx, top in enumerate(("base",) + TOP_PARTS, start=1):
        cur, cur_bytes, n = [], 0, 0
        for rel, size in groups.get(top, []):
            if cur and cur_bytes + size > PART_BYTES:
                out.append((f"{idx:02d}-{top}-{n:03d}", cur))
                cur, cur_bytes, n = [], 0, n + 1
            cur.append(rel)
            cur_bytes += size
        if cur:
            out.append((f"{idx:02d}-{top}-{n:03d}", cur))
    return out


def copy_file(root, rel, src, mode):
    dst = root / rel
    dst.parent.mkdir(parents=True, exist_ok=True)
    if dst.is_symlink() or dst.exists():
        dst.unlink()
    shutil.copy2(src, dst)
    dst.chmod(mode)


def build_overlay(dest, apk_libs, display):
    o = dest / "overlay-root"
    if o.exists():
        shutil.rmtree(o)
    o.mkdir(parents=True)
    for sub in ("apex", "dev", "vendor"):
        if (OVERLAY / sub).exists():
            shutil.copytree(OVERLAY / sub, o / sub, symlinks=True)
    for need in ("vendor/bin/hw/rh-graphics", "vendor/lib64/hw/mapper.rehosttab.so",
                 "vendor/etc/vintf/manifest.xml", "vendor/etc/selinux/vendor_service_contexts"):
        if not (o / need).exists():
            raise FileNotFoundError(f"overlay lacks {need} (run tools/tab/prepare-overlay.sh)")
    if "mapper/rehosttab" not in (o / "vendor/etc/selinux/vendor_service_contexts").read_text():
        raise RuntimeError("vendor_service_contexts lacks mapper/rehosttab (Tab round 4 failure)")
    copy_file(o, "vendor/bin/rhlmkd", APP_NATIVE / "librhlmkd.so", 0o755)
    copy_file(o, "system/bin/rhinit", APP_NATIVE / "librhinit.so", 0o755)
    for lib in ("librhearly.so", "librhshim.so", "librhshim_binder.so"):
        copy_file(o, f"vendor/lib64/{lib}", apk_libs / lib, 0o755)
    if not KGSL.is_file():
        raise FileNotFoundError(f"Missing Turnip ICD at {KGSL}")
    copy_file(o, "vendor/lib64/hw/vulkan.kgsl.so", KGSL, 0o644)
    keymint = o / "vendor/bin/hw/android.hardware.security.keymint-service.nonsecure"
    print(f"keymint binary staged: {keymint.is_file()}")

    (o / "vendor/etc/init/rh-graphics.rc").write_text(
        "service vendor.graphics-rh /vendor/bin/hw/rh-graphics\n"
        "    class hal animation\n"
        "    user system\n"
        "    group graphics drmrpc\n"
        "    seclabel u:r:hal_graphics_allocator_default:s0\n"
        "    setenv RH_GRAPHICS_BACKEND ahb\n"
        "    setenv RH_LINEAR_AHB 1\n"
        f"    setenv RH_DISPLAY {display}\n"
    )
    (o / "vendor/etc/init/rh-r11log.rc").write_text(
        "service logdump /system/bin/logcat -v threadtime -f /data/rh/log/guest-logcat.txt\n"
        "    class core\n"
        "    user root\n"
        "    group log root\n"
        "    seclabel u:r:logd:s0\n"
    )
    sconf = o / "vendor/etc/rh/services.conf"
    lines = [ln for ln in sconf.read_text().splitlines() if ln.strip() != "allow rhdexopt"]
    if "allow logdump" not in lines:
        lines.append("allow logdump")
    if "allow zygote_next" not in lines:
        lines.extend(("allow zygote_next", "domain zygote_next u:r:zygote:s0"))
    sconf.write_text("\n".join(lines) + "\n")
    op = o / "vendor/etc/rh/override.prop"
    keep = [
        ln for ln in op.read_text().splitlines()
        if not ln.startswith(("ro.hardware.egl=", "ro.hardware.gralloc=", "ro.hardware.vulkan=",
                              "persist.graphics.egl=", "ro.sf.lcd_density=", "ro.surface_flinger.",
                              "debug.sf.vsync_reactor_ignore_present_fences=",
                              "dalvik.vm.finalizer-timeout-ms=", "import /vendor/etc/rh/tab-vulkan.prop"))
    ]
    keep.extend([
        "ro.hardware.egl=angle",
        "persist.graphics.egl=angle",
        "ro.hardware.vulkan=kgsl",
        "debug.sf.nobootanimation=0",
        "debug.sf.vsync_reactor_ignore_present_fences=true",
        "ro.surface_flinger.has_HDR_display=false",
        "ro.surface_flinger.has_wide_color_display=false",
        "ro.surface_flinger.protected_contents=false",
        "ro.surface_flinger.supports_background_blur=0",
        "ro.surface_flinger.use_color_management=false",
        "ro.sf.lcd_density=260",
        "dalvik.vm.finalizer-timeout-ms=120000",
    ])
    op.write_text("\n".join(keep) + "\n")
    for p in o.rglob("._*"):
        p.unlink()
    return o


def stage(dest, apk_libs, display, rro_b64=None, jobs=8):
    dest.mkdir(parents=True, exist_ok=True)
    parts = dest / "parts"
    if parts.exists():
        shutil.rmtree(parts)
    parts.mkdir()
    coll = collision_names()
    dirs, links, files = plan_root({c.lower() for c in coll})
    print(f"root plan: {len(dirs)} dirs, {len(links)} symlinks, {len(files)} files "
          f"({sum(s for _, s in files) / 2**30:.2f} GiB), {len(coll)} case-collision files from the tar")
    jobs_list = [(parts / "00-dirs.tar.gz", ROOTSRC, dirs + links)]
    for name, names in bins(files):
        jobs_list.append((parts / f"{name}.tar.gz", ROOTSRC, names))
    overlay = build_overlay(dest, apk_libs, display)
    ov_names = sorted(os.path.relpath(p, overlay) for p in overlay.rglob("*"))
    jobs_list.append((parts / "50-overlay.tar.gz", overlay, ov_names))
    with ProcessPoolExecutor(jobs) as pool:
        for out in pool.map(write_part, jobs_list):
            pass
    # Case collisions: rewrite member names without extracting on the case-insensitive Mac.
    with tarfile.open(COLLISIONS) as src, gzip.open(parts / "40-case-collisions.tar.gz", "wb", compresslevel=1) as gz, \
            tarfile.open(fileobj=gz, mode="w", format=tarfile.GNU_FORMAT) as tar:
        for m in src.getmembers():
            if not m.isfile():
                continue
            data = src.extractfile(m)
            m.name = m.name.split("/", 1)[1]
            tar.addfile(norm(m), data)
    if PHONESKY.is_file():
        digest = sha256_file(PHONESKY)
        if digest != PHONESKY_SHA256:
            raise RuntimeError(f"Phonesky.apk SHA-256 mismatch: {digest}")
        with gzip.open(parts / "70-phonesky.tar.gz", "wb", compresslevel=1) as gz, \
                tarfile.open(fileobj=gz, mode="w", format=tarfile.GNU_FORMAT) as tar:
            for d in ("product", "product/priv-app", "product/priv-app/Phonesky"):
                ti = tarfile.TarInfo(d)
                ti.type, ti.mode = tarfile.DIRTYPE, 0o755
                tar.addfile(ti)
            tar.add(str(PHONESKY), arcname="product/priv-app/Phonesky/Phonesky.apk", filter=lambda t: (setattr(t, "mode", 0o644), norm(t))[1])
        print(f"Phonesky.apk staged ({digest})")
    if rro_b64 is not None and rro_b64.is_file():
        import base64
        raw = base64.b64decode(rro_b64.read_bytes())
        digest = hashlib.sha256(raw).hexdigest()
        if digest != "23936a909cf3777539405f5c449cb3a3d28a65c92f0cef380f42fa4ce79ba236":
            raise RuntimeError(f"optional screen lock RRO mismatch {digest}")
        tmp = dest / "rro-tmp/product/overlay"
        tmp.mkdir(parents=True, exist_ok=True)
        (tmp / "GooglebookOptionalScreenLockOverlay.apk").write_bytes(raw)
        with gzip.open(parts / "80-optional-screen-lock.tar.gz", "wb", compresslevel=1) as gz, \
                tarfile.open(fileobj=gz, mode="w", format=tarfile.GNU_FORMAT) as tar:
            tar.add(str(tmp / "GooglebookOptionalScreenLockOverlay.apk"),
                    arcname="product/overlay/GooglebookOptionalScreenLockOverlay.apk",
                    filter=lambda t: (setattr(t, "mode", 0o644), norm(t))[1])
        shutil.rmtree(dest / "rro-tmp")
        print("optional screen lock RRO staged")
    for name in ("tab-gpu.sh", "tab-linkerconfig.awk"):
        shutil.copy2(ROOT / "tools/boot" / name, dest / name)
    shutil.copy2(ROOTSRC / "sha-guest.txt", dest / "sha-guest.txt")
    total = 0
    with open(dest / "parts.sha256", "w") as rec:
        for p in sorted(parts.glob("*.tar.gz")):
            total += p.stat().st_size
            rec.write(f"{sha256_file(p)}  {p.stat().st_size}  {p.name}\n")
    print(f"Staged {len(list(parts.glob('*.tar.gz')))} parts, {total / 2**30:.2f} GiB compressed in {parts}")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("destination", type=Path)
    ap.add_argument("libraries", type=Path, help="probe APK build lib dir (librhearly/librhshim/librhshim_binder)")
    ap.add_argument("--display", default="2560x1600@120")
    ap.add_argument("--rro-b64", type=Path, default=None)
    ap.add_argument("--jobs", type=int, default=8)
    a = ap.parse_args()
    stage(a.destination.resolve(), a.libraries.resolve(), a.display, a.rro_b64, a.jobs)

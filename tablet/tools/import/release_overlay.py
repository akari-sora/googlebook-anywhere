#!/usr/bin/env python3
"""The overlay of a release, made from the commit that is checked out: nothing staged earlier goes in.

  python3 tools/import/release_overlay.py APK OUT_DIR

APK is the release APK of the same commit (its native libraries are the ones the overlay starts with). Writes
OUT_DIR/overlay.zip and OUT_DIR/overlay.list (sha256, mode, path of every file).

Env: RH_INPUTS  folder laid out as the paths of inputs/manifest.toml (aidlsrc, libbinder_ndk.so, Turnip, KeyMint);
     ANDROID_HOME with NDK 28.2.13676358 and build-tools 36.0.0; python3.14 on PATH (the graphics check).
"""
import base64, hashlib, os, shutil, subprocess, sys, tempfile, zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
apk, out = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
inputs = Path(os.environ['RH_INPUTS']).resolve()
sdk = Path(os.environ.get('ANDROID_HOME', Path.home() / 'Library/Android/sdk'))
ndk_bin = next((sdk / 'ndk/28.2.13676358/toolchains/llvm/prebuilt').iterdir()) / 'bin'
DISPLAY = '2560x1600@120'
sys.path.insert(0, str(REPO / 'tools/inputs'))
from verify import check_list, load_manifest  # noqa: E402
sys.path.insert(0, str(REPO / 'tools/import'))
import bound_props  # noqa: E402
import import_only  # noqa: E402


def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


rows = {r['name']: r for r in load_manifest(str(REPO / 'inputs/manifest.toml'))}


def pinned(name):
    """The file of manifest row `name` from RH_INPUTS, only with the row's hash."""
    r = rows[name]
    p = inputs / r['path']
    if not p.is_file():
        sys.exit(f'release overlay: missing input {name}: {p}')
    if sha(p) != r['sha256']:
        sys.exit(f'release overlay: {name} is not the pinned file: {p}')
    return p


def derived(rel):
    """RH_INPUTS/rel, a file taken out of the image, only with the hash of tools/inputs/derive/from-root.txt."""
    table = (REPO / 'tools/inputs/derive/from-root.txt').read_text().splitlines()
    want = {l.split()[0]: l.split()[-1] for l in table if l and l[0] != '#'}
    p = inputs / rel
    if not p.is_file() or sha(p) != want[rel]:
        sys.exit(f'release overlay: {p} is missing or not the file of from-root.txt')
    return p


if subprocess.check_output(['git', '-C', str(REPO), 'status', '--porcelain', '--untracked-files=no'], text=True).strip():
    sys.exit('release overlay: the checkout has uncommitted changes')
keymint = pinned('keymint-own-binary')      # the guest does not boot without it
turnip = pinned('turnip-vulkan-kgsl')
libbinder = derived('scratch/research/rehost-boot/bin/libbinder_ndk.so')
aidlsrc = inputs / rows['aidlsrc']['path']
bad = check_list(str(aidlsrc), str(REPO / rows['aidlsrc']['list']))[1]
if bad:
    sys.exit(f"release overlay: aidlsrc is not the pinned tree: {'; '.join(bad[:4])}")

out.mkdir(parents=True, exist_ok=True)
work = Path(tempfile.mkdtemp(prefix='release-overlay.', dir=out))
src = work / 'src'
src.mkdir()
archive = subprocess.Popen(['git', '-C', str(REPO), 'archive', 'HEAD'], stdout=subprocess.PIPE)
subprocess.run(['tar', '-xf', '-', '-C', str(src)], stdin=archive.stdout, check=True)
assert archive.wait() == 0

# The work folder's name is new every time: without this it is in the programs, and two builds of one commit differ. The app
# compares the overlay's list with the one in the guest. As in build-release.sh; the last map wins.
clang = os.environ.get('CCC_OVERRIDE_OPTIONS', '#') + f' +-ffile-prefix-map={src}=.'
env = dict(os.environ, AIDLSRC=str(aidlsrc), LIBBINDER=str(libbinder), ANDROID_HOME=str(sdk),
           RH_TAB_VNDK_HEADERS=str(work / 'vndk33'), PYTHONDONTWRITEBYTECODE='1', CCC_OVERRIDE_OPTIONS=clang)


def run(*cmd):
    subprocess.run([str(c) for c in cmd], check=True, cwd=src, env=env)


vendor = src / 'guest/vendor'
for d in ('bin/hw', 'lib64/hw'):     # git keeps no empty folder
    (vendor / d).mkdir(parents=True, exist_ok=True)
run('zsh', 'guest/hal/power/build.sh', vendor / 'bin/hw/rh-power')
run('zsh', 'guest/hal/health/build.sh', vendor / 'bin/hw/rh-health')
run('zsh', 'guest/hal/graphics/build.sh', vendor)

staged = work / 'overlay'
shutil.copytree(vendor, staged / 'vendor', symlinks=True)
(staged / 'dev/__properties__').mkdir(parents=True)   # the importer writes property_info and the APEX list itself
(staged / 'apex').mkdir()
run('zsh', 'tools/tab/prepare-graphics.sh', staged / 'vendor')
for name in ('libhidlbase.so', 'libutils.so', 'libcutils.so', 'libc++.so'):
    lib = work / 'vndk33' / name
    want = dict(reversed(l.split()) for l in (REPO / 'tools/import/vndk33.sha256').read_text().splitlines())
    if sha(lib) != want[name]:
        sys.exit(f'release overlay: the downloaded VNDK library {name} is not the pinned one')
features = staged / 'vendor/etc/rh/tab-vulkan-features'
features.mkdir(parents=True, exist_ok=True)
for f in (staged / 'vendor/etc/permissions').glob('android.hardware.vulkan.*.xml'):
    f.rename(features / f.name)

apk_libs = work / 'apk-libs'
apk_libs.mkdir()
with zipfile.ZipFile(apk) as z:
    for name in ('librhinit.so', 'librhearly.so', 'librhshim.so', 'librhshim_binder.so'):
        (apk_libs / name).write_bytes(z.read(f'lib/arm64-v8a/{name}'))
    # built from guest/java, instead of the binary in git
    (staged / 'vendor/framework').mkdir(exist_ok=True)
    (staged / 'vendor/framework/rhapexd.jar').write_bytes(z.read('assets/rt/rhapexd.jar'))
run(ndk_bin / 'aarch64-linux-android29-clang', '-include', 'app/jni/rhcompat29.h', '-O2', '-fPIE', '-pie', '-Wall',
    '-Wextra', '-Werror', 'app/jni/rhlmkd.exe.c', '-llog', '-ldl', '-o', apk_libs / 'librhlmkd.so')

sys.path.insert(0, str(src / 'tools/tab/probe-r12'))
sys.dont_write_bytecode = True
import stage_tab_s9  # noqa: E402  (the same edits to the overlay as for the Tab)
stage_tab_s9.OVERLAY, stage_tab_s9.APP_NATIVE, stage_tab_s9.KGSL = staged, apk_libs, turnip
(work / 'staged').mkdir()
root = stage_tab_s9.build_overlay(work / 'staged', apk_libs, DISPLAY)
dst = root / 'vendor/bin/hw/android.hardware.security.keymint-service.nonsecure'
shutil.copyfile(keymint, dst)
dst.chmod(0o755)
(root / 'vendor/lib64/libcrypto.so').unlink(missing_ok=True)   # ours carries its own BoringSSL
skip = root / 'product/overlay/GooglebookOptionalScreenLockOverlay.apk'   # without it nobody gets past the setup's PIN page
skip.parent.mkdir(parents=True)
skip.write_bytes(base64.b64decode((src / 'guest/optional-screen-lock' / f'{skip.name}.base64').read_bytes()))
skip.chmod(0o644)
if sha(skip) != '23936a909cf3777539405f5c449cb3a3d28a65c92f0cef380f42fa4ce79ba236':
    sys.exit('release overlay: the optional screen lock overlay is not the pinned file')

zpath = out / 'overlay.zip'
subprocess.run([sys.executable, '-I', str(REPO / 'tools/import/make_overlay.py'), str(root), str(zpath)], check=True,
               env=dict(env, RH_IMPORT_KEYMINT='1'))
with zipfile.ZipFile(zpath) as z:
    modes = dict(reversed(l.split(' ', 1)) for l in z.read('.modes').decode().split('\n') if l)
    lines = [f'{hashlib.sha256(z.read(n)).hexdigest()}  {modes[n]}  {n}'
             for n in sorted(z.namelist()) if not n.endswith('/') and n != '.modes']
# KeyMint binds every key to these: a release that changes one locks every user's keys.
texts = [(root / f).read_text() for f in bound_props.FILES if (root / f).is_file()]
texts.append((REPO / 'tools/tab/probe-r12/tune.default').read_text())
if bad := bound_props.problems(texts, [(REPO / 'tools/tab/probe-r12/guest_slot_r12.sh').read_text()]):
    sys.exit(f'release overlay: values that keys are bound to: {bad}')
# A guest that an older version made gets none of these changes at an update.
packed = {l.split('  ', 2)[2]: l[:64] for l in lines}
if bad := import_only.problems(REPO, packed):
    sys.exit(f'release overlay: files that only an import brings: {bad}')
if new := import_only.differences(REPO, packed):
    print('release overlay: an installed guest gets these by the renewal alone:', *new, sep='\n  ')
# The overlay renewal (OverlayRenew.java) refuses the same; a release must not even carry it.
tree = REPO / 'tools/inputs/quartz/tree.txt'
image = {l.split('  ', 1)[1].removeprefix('./') for l in (REPO / 'guest/sha-guest.txt').read_text().splitlines()}
image |= {l[2:].split(' -> ')[0].removeprefix('./') for l in tree.read_text().splitlines() if l.startswith('l ')}
ours = [l.split('  ', 2)[2] for l in lines]
if clash := [p for p in ours if p in image or p == 'data' or p.startswith('data/')]:
    sys.exit(f'release overlay: paths of the image or of data/: {clash}')
# A renewal makes the folders its files need, not empty ones. apex/ and dev/ get files the device makes.
with zipfile.ZipFile(zpath) as z:
    names = z.namelist()
made_there = {'apex/', 'dev/', 'dev/__properties__/'}
if empty := [d for d in names if d.endswith('/') and d not in made_there
             and not any(n.startswith(d) and not n.endswith('/') for n in names)]:
    sys.exit(f'release overlay: empty folders, which a renewal would not make: {empty}')
assert any(l.endswith('keymint-service.nonsecure') and l.startswith(rows['keymint-own-binary']['sha256']) for l in lines)
(out / 'overlay.list').write_text('\n'.join(lines) + '\n')
print(f'{len(lines)} files, overlay.zip sha256 {sha(zpath)}')

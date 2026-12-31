#!/usr/bin/env python3.14
"""Build the Round 12 declared-service slot Quartz probe APK."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from zipfile import ZIP_STORED, ZipFile

PACKAGE = "dev.iml1s.googlebook.rehostboot"

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SDK = Path(os.environ.get("ANDROID_SDK_ROOT", Path.home() / "Library/Android/sdk"))
TOOLS = SDK / "build-tools/36.0.0"
ANDROID_JAR = SDK / "platforms/android-36/android.jar"
NDK = SDK / "ndk/28.2.13676358/toolchains/llvm/prebuilt"
CLANG = next(NDK.glob("*/bin/aarch64-linux-android35-clang"))
CXX = CLANG.with_name(CLANG.name + "++")
JAVA = (Path(os.environ["JAVA_HOME"]) if os.environ.get("JAVA_HOME") else
        Path(subprocess.check_output(("/usr/libexec/java_home", "-v", "17"), text=True).strip())) / "bin"

SYS_SLOTS = [
    ("SysBroker", "sys_broker"),
    ("SysInit", "sys_init"),
    ("SysSm", "sys_sm"),
    ("SysLogd", "sys_logd"),
    ("SysSf", "sys_sf"),
    ("SysGfx", "sys_gfx"),
    ("SysGpu", "sys_gpu"),
    ("SysKeystore", "sys_keystore"),
    ("SysKeymint", "sys_keymint"),
    ("SysSuspend", "sys_suspend"),
    ("SysInstalld", "sys_installd"),
    ("SysIdmap2d", "sys_idmap2d"),
    ("SysArtd", "sys_artd"),
    ("SysGatekeeper", "sys_gatekeeper"),
    ("SysAconfigSys", "sys_aconfig_sys"),
    ("SysAconfigMain", "sys_aconfig_main"),
    ("SysBootanim", "sys_bootanim"),
    ("SysHealth", "sys_health"),
    ("SysPower", "sys_power"),
    ("SysStandins", "sys_standins"),
    ("SysSs", "sys_ss"),
    # Option C (files/term-proc): the Terminal's Debian instance under its own, less important process.
    ("SysTerm", "sys_term"),
]
APP_SLOTS = [(f"Slot{i:02d}", f"slot{i:02d}") for i in range(60)]


def run(*args):
    env = os.environ.copy()
    env["JAVA_HOME"] = str(JAVA.parent)
    subprocess.run(args, check=True, env=env)


def compile_native(destination):
    destination.mkdir(parents=True, exist_ok=True)
    libraries = destination / "lib"
    libraries.mkdir(exist_ok=True)

    run(CXX, "-O2", "-fPIC", "-std=c++20", "-Wall", "-shared",
        HERE / "sf_present_r12.cpp", "-llog", "-landroid", "-lnativewindow", "-lsync",
        "-ldl", "-static-libstdc++", "-Wl,--no-undefined", "-o", libraries / "libr12present.so")

    # The guest's sound (ro.rh.sound=1): the player, a library of its own that only that switch loads.
    run(CXX, "-O2", "-fPIC", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-fvisibility=hidden", "-shared",
        HERE / "rhsound_host.cpp", "-laaudio", "-llog", "-static-libstdc++", "-Wl,--no-undefined",
        "-Wl,-z,max-page-size=16384", "-Wl,-s", "-o", libraries / "librhsound.so")

    run(CLANG, "-O2", "-fPIC", "-Wall", "-Wextra", "-Werror", "-DRHBROKER_NO_MAIN",
        "-I", ROOT / "app/jni", "-c", ROOT / "app/jni/rhbroker_fast.exe.c",
        "-o", destination / "rhbroker_domain.o")

    # The Terminal's launcher as threads of :sys_term (ro.rh.term_proc=1); the program is built below as before.
    run(CLANG, "-O2", "-fPIC", "-Wall", "-Wextra", "-Werror", "-DRHVM_LIB", "-c", ROOT / "terminal/jni/rhvmlaunch.c",
        "-o", destination / "rhvmlaunch_lib.o")
    run(CXX, "-O2", "-fPIC", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-shared",
        HERE / "slot_jni.cpp", HERE / "zygote_broker.cpp", destination / "rhbroker_domain.o",
        destination / "rhvmlaunch_lib.o",
        "-I", ROOT / "app/jni",
        "-I", ROOT / "third_party/tawcroot/include",
        "-llog", "-ldl", "-pthread", "-static-libstdc++", "-Wl,--no-undefined",
        "-o", libraries / "libprobe_r12_jni.so")

    safe = CLANG.with_name("aarch64-linux-android30-clang")
    run(safe, "-O2", "-fPIE", "-pie", "-Wall", "-Wextra", "-Werror",
        "-Wl,-z,max-page-size=16384",
        HERE / "r12launch.c", "-o", libraries / "libr12launch.so")

    run(CLANG, "-O2", "-fPIC", "-shared", "-Wall", "-Wextra", "-Werror",
        "-Wl,-z,max-page-size=16384",
        HERE / "rhslot_guest.c", "-o", libraries / "librhslot_guest.so")

    # gate helper (tab_s9_run.py sched): sched_getattr/uclamp/affinity per thread + permission probes.
    run(CLANG, "-O2", "-fPIE", "-pie", "-Wall", "-Wextra", "-Werror", "-Wl,-z,max-page-size=16384",
        HERE / "rhschedq.c", "-o", libraries / "librhschedq.so")

    safe29 = CLANG.with_name("aarch64-linux-android29-clang")
    run(safe29, "-include", ROOT / "app/jni/rhcompat29.h", "-O2", "-g", "-fPIE", "-pie",
        "-Wall", "-Wextra", "-Werror", ROOT / "app/jni/rhinit.exe.c",
        "-llog", "-ldl", "-o", libraries / "librhinit.so")

    run(safe29, "-include", ROOT / "app/jni/rhcompat29.h", "-O2", "-g", "-fPIE", "-pie",
        "-Wall", "-Wextra", "-Werror", ROOT / "app/jni/rhbroker_fast.exe.c",
        "-llog", "-pthread", "-o", libraries / "librhbroker_fast.so")

    shim_srcs = [ROOT / "app/jni/rhshim.shlib.c"] + sorted(
        p for p in (ROOT / "app/jni").glob("rhshim_*.c") if not p.name.endswith(".shlib.c")
    )
    run(safe29, "-include", ROOT / "app/jni/rhcompat29.h", "-O2", "-g", "-fPIC", "-shared",
        "-Wall", "-U_FORTIFY_SOURCE", "-D_FORTIFY_SOURCE=0",
        *shim_srcs, "-ldl", "-llog", "-o", libraries / "librhshim.so")

    run(safe29, "-include", ROOT / "app/jni/rhcompat29.h", "-O2", "-g", "-fPIC", "-shared",
        "-Wall", "-U_FORTIFY_SOURCE", "-D_FORTIFY_SOURCE=0",
        ROOT / "app/jni/rhshim_binder.shlib.c", "-ldl", "-llog",
        "-o", libraries / "librhshim_binder.so")

    run("zsh", ROOT / "guest/java/build.sh", destination / "rhapexd.jar")
    # Pass-through guest IME (ro.rh.ime=rh). RHIME_APK: the signed file, made where its key is (tools/tab/build-release.sh).
    if os.environ.get("RHIME_APK"):
        shutil.copy2(os.environ["RHIME_APK"], destination / "rhime.apk")
    else:
        run("zsh", ROOT / "guest/ime/build.sh", destination / "rhime.apk")

    # Guest power HAL with the opt-in ADPF bridge (ro.rh.hint_forward=1); pushed at run time over the staged one.
    inputs = Path.home() / "googlebook/rehost-inputs"
    env = dict(os.environ)
    env.setdefault("AIDLSRC", str(inputs / "gitignored/aidlsrc"))
    env.setdefault("LIBBINDER", str(inputs / "scratch/research/rehost-boot/bin/libbinder_ndk.so"))
    subprocess.run(("zsh", str(ROOT / "guest/hal/power/build.sh"), str(destination / "rh-power")), check=True, env=env)
    # Guest health HAL (ro.rh.battery=1: the battery of the device).
    subprocess.run(("zsh", str(ROOT / "guest/hal/health/build.sh"), str(destination / "rh-health")), check=True, env=env)
    # Guest audio HAL, loaded by rh-power when ro.rh.sound=1.
    subprocess.run(("zsh", str(ROOT / "guest/hal/audio/build.sh"), str(destination / "librhsoundhal.so")), check=True, env=env)
    # Guest composer/allocator HAL (dirty commits for debug.rh.present_dirty / early present); pushed at
    # run time over the staged one like rh-power. Behaves as before unless those guest properties are set.
    hal = destination / "rh-graphics-vendor"
    subprocess.run(("zsh", str(ROOT / "guest/hal/graphics/build.sh"), str(hal)), check=True, env=env)
    shutil.copy2(hal / "bin/hw/rh-graphics", destination / "rh-graphics")

    r14_seccomp = ROOT / "build/r14-seccomp"
    seccomp_dir = r14_seccomp if (r14_seccomp / "libtawcroot.so").is_file() else (ROOT / "build/seccomp")
    shutil.copy2(seccomp_dir / "libtawcroot.so", libraries / "libtawcroot.so")
    shutil.copy2(seccomp_dir / "libtawcroot_slot.so", libraries / "libtawcroot_slot.so")
    # measurement runtimes (TAWC_EXTRA_CFLAGS=-DTAWCROOT_STATS=1 tools/seccomp/build.sh --out
    # build/seccomp-stats), used only with the tune line tawc.stats=1; plus the trap microbenchmark.
    stats = ROOT / "build/seccomp-stats"
    if (stats / "libtawcroot.so").is_file() and (stats / "libtawcroot_slot.so").is_file():
        shutil.copy2(stats / "libtawcroot.so", libraries / "libtawcroot_stats.so")
        shutil.copy2(stats / "libtawcroot_slot.so", libraries / "libtawcroot_slot_stats.so")
    perf = ROOT / "tools/perf-syscall"
    run(CLANG, "-O2", "-Wall", "-Werror", perf / "trapbench.c", "-o", libraries / "libtrapbench.so")
    run(CLANG, "-O2", "-Wall", "-Werror", perf / "slothost.c", "-ldl", "-o", libraries / "libslothost.so")
    if (perf / "madvcheck.c").is_file():     # a test program for our own emulators; the public tree does not have it
        run(CLANG, "-O1", "-Wall", "-Werror", perf / "madvcheck.c", "-o", libraries / "libmadvcheck.so")

    # As app/build-boot.sh builds them; rhearly has no DT_NEEDED, so its constructor runs before the guest libc's.
    for name in ("rhsec", "rhbroker_ctl"):
        run(safe29, "-include", ROOT / "app/jni/rhcompat29.h", "-O2", "-g", "-fPIE", "-pie", "-Wall",
            ROOT / f"app/jni/{name}.exe.c", "-llog", "-ldl", "-o", libraries / f"lib{name}.so")
    run(safe29, "-include", ROOT / "app/jni/rhcompat29.h", "-O2", "-fPIC", "-shared", "-nostdlib", "-ffreestanding",
        "-fno-builtin", "-fno-stack-protector", "-Wall", ROOT / "app/jni/rhearly.c", "-o", libraries / "librhearly.so")
    # Measurement build of the runtime (-DTAWCROOT_STATS, tools/seccomp/build.sh --out build/seccomp-stats), if built:
    # only terminal/tools/forkprof.sh uses it; the guest keeps libtawcroot.so.
    stats = ROOT / "build/seccomp-stats/libtawcroot.so"
    if stats.is_file():
        shutil.copy2(stats, libraries / "libtawcroot_stats.so")
    # Original Terminal (opt-in at run time, files/term/enabled): crosvm stand-in and host-side Debian launcher.
    for source in sorted((ROOT / "terminal/jni").glob("*.c")):
        run(safe29, "-O2", "-static", "-Wall", "-Wextra", "-Werror", source, "-o", libraries / f"lib{source.stem}.so")
    # Its display helper (terminal/gui): dynamic, the guest's libbinder_ndk and libnativewindow (API 34: Surface parcel).
    run(CLANG.with_name("aarch64-linux-android34-clang"), "-O2", "-Wall", "-Wextra", "-Werror",
        ROOT / "terminal/gui/android/rhdisplay.c", "-o", libraries / "librhdisplay.so",
        "-lnativewindow", "-lbinder_ndk", "-llog", "-ldl")
    # Sound player for the instance (terminal/gui): host side, AAudio.
    run(safe29, "-O2", "-Wall", "-Wextra", "-Werror", ROOT / "terminal/gui/android/rhaudio.c",
        "-o", libraries / "librhaudio.so", "-laaudio", "-llog")
    return libraries


TERM_FILES = ("rh-vm-init", "rh-provision", "tcpstates-libbpf", "rh-term-page.html")   # guest_slot_r12.sh term_files


def runtime_assets(destination):
    """Everything the runner used to push before a boot, packed as APK assets (assets/rt/): SlotMain installs them
    into files/ on launch, so tapping the icon is enough to boot the guest (untethered: no adb, no runner).
    rt/MANIFEST lists "<sha256>  <name>"; SlotMain keeps a copy as files/rt.stamp and reinstalls when it changes."""
    rt = destination / "rt"
    shutil.rmtree(rt, ignore_errors=True)
    rt.mkdir()
    shutil.copy(ROOT / "guest/policy/rehost.table", rt / "own-policy.table")   # the rest: ImagePolicy.java, on the device
    shutil.copy(ROOT / "guest/policy/rehost.cil", rt / "own-policy.cil")
    for name in ("tools/boot/tab-gpu.sh", "tools/boot/tab-linkerconfig.awk", "guest/sha-guest.txt"):
        shutil.copy(ROOT / name, rt)
    shutil.copy(destination / "rhapexd.jar", rt / "rhapexd.jar")
    shutil.copy(destination / "rhime.apk", rt / "rhime.apk")
    shutil.copy(destination / "rh-power", rt / "rh-power")
    shutil.copy(destination / "rh-health", rt / "rh-health")
    shutil.copy(destination / "librhsoundhal.so", rt / "librhsoundhal.so")
    # Also in the APK (rounds push nothing, so these stayed at whatever an old `prep` had pushed; the early-present
    # arm then ran an rh-graphics without dirty marking - 8400 notifies, 0 applied - and gb-diet.sh switches never landed).
    # guest.sh copies both over the staged guest files at every boot.
    if (destination / "rh-graphics").is_file():
        shutil.copy(destination / "rh-graphics", rt / "rh-graphics")
    shutil.copy(ROOT / "guest/vendor/etc/gb-diet.sh", rt / "gb-diet.sh")
    shutil.copy(ROOT / "guest/hide-dead.xml", rt / "hide-dead.xml")
    shutil.copy(ROOT / "guest/vendor/etc/init/rh-diet.rc", rt / "rh-diet.rc")   # the services that call gb-diet.sh
    shutil.copy(ROOT / "guest/vendor/etc/init/rh-ss.rc", rt / "rh-ss.rc")
    standins = (ROOT / "guest/vendor/etc/init/rh-standins.rc").read_text()
    if "--netagent" not in standins:
        raise RuntimeError("rh-standins.rc lost --netagent")
    (rt / "rh-standins.rc").write_text(standins)
    # Our files in the Terminal's Debian tree: guest.sh (term_files) refreshes the tree from these at every start.
    for name in TERM_FILES:
        shutil.copy(ROOT / "terminal/debian" / name, rt / name)
    shutil.copy(HERE / "guest_slot_r12.sh", rt / "guest.sh")
    shutil.copy(HERE / "gsh_r12.sh", rt / "gsh_r12.sh")
    # Default profile: SlotMain seeds files/tune.prop from it when there is none (seeded once, files/tune.prop.auto).
    # An empty one changes nothing.
    sys.path.insert(0, str(ROOT / "tools/import"))
    import bound_props
    bound_props.check_build(ROOT / "guest", HERE)
    shutil.copy(HERE / "tune.default", rt / "tune.default")
    shutil.copy(destination / "uidump.jar", rt / "uidump.jar")
    lines = [f"{hashlib.sha256(f.read_bytes()).hexdigest()}  {f.name}" for f in sorted(rt.iterdir())]
    (rt / "MANIFEST").write_text("\n".join(lines) + "\n")
    return rt


def version():
    """(name, code) of the APK. A release is a commit with the tag tablet-vX.Y.Z; the code counts up with it. Any other
    commit is a test build: its hash, and code 2 as before."""
    def git(*a):
        return subprocess.run(["git", "-C", str(ROOT), *a], capture_output=True, text=True).stdout.strip()
    tag = git("describe", "--tags", "--exact-match", "--match", "tablet-v*")
    if not tag:
        return "test-" + (git("rev-parse", "--short=7", "HEAD") or "unknown"), 2
    m = re.fullmatch(r"tablet-v(\d+)\.(\d{1,3})\.(\d{1,3})", tag)
    if not m:
        raise RuntimeError(f"the tag {tag} is not tablet-vX.Y.Z")
    x, y, z = map(int, m.groups())
    return f"{x}.{y}.{z}", x * 1000000 + y * 1000 + z


def import_overlay():
    """The in-app importer is in the APK only when RH_IMPORT_OVERLAY is set and RH_IMPORT_FSCK names the Android
    fsck.erofs (tools/inputs/build-erofs.sh with RH_EROFS_CC). The overlay is either the overlay.zip of
    tools/import/release_overlay.py, or, in test builds only, a staged tree (stage_tab_s9.py's overlay-root)."""
    return os.environ.get("RH_IMPORT_OVERLAY")


def import_files(destination):
    if not import_overlay():
        return []
    overlay, fsck = Path(import_overlay()), Path(os.environ["RH_IMPORT_FSCK"])
    if os.environ.get("RH_PUBLIC") == "1":
        sys.path.insert(0, str(ROOT / "tools/inputs"))
        from verify import load_manifest
        rows = {r["name"]: r for r in load_manifest(str(ROOT / "inputs/manifest.toml"))}
        if overlay.suffix != ".zip":
            raise RuntimeError("a public build takes the overlay.zip of tools/import/release_overlay.py")
        if hashlib.sha256(fsck.read_bytes()).hexdigest() != rows["erofs-android-fsck"]["sha256"]:
            raise RuntimeError(f"{fsck} is not the pinned fsck.erofs")
    overlay_zip = overlay
    if overlay.suffix != ".zip":
        overlay_zip = destination / "overlay.zip"
        run(sys.executable, "-I", ROOT / "tools/import/make_overlay.py", overlay, overlay_zip)
    overlay_list = destination / "overlay.list"
    with ZipFile(overlay_zip) as z:
        modes = dict(reversed(line.split(" ", 1)) for line in z.read(".modes").decode().splitlines())
        overlay_list.write_text("".join(f"{hashlib.sha256(z.read(n)).hexdigest()}  {modes[n]}  {n}\n" for n in sorted(modes)))
    return [("assets/import/plan.txt", ROOT / "app/import/plan.txt"),
            ("assets/import/tree.txt", ROOT / "tools/inputs/quartz/tree.txt"),
            ("assets/import/sha-guest.txt", ROOT / "guest/sha-guest.txt"),
            ("assets/import/overlay.zip", overlay_zip),
            ("assets/import/overlay.list", overlay_list),
            ("lib/arm64-v8a/librhfsck.so", fsck)]


def licences(destination):
    """One text with the licence of everything the APK carries (docs/licences.md); LicencesActivity shows it."""
    own, keymint = ROOT / "app/licences", ROOT / "tools/keymint/NOTICES"
    parts = (("This app: GPL-3.0-or-later", own / "GPL-3.0.txt"),
             ("tawcroot, which runs the system's programs", ROOT / "third_party/tawcroot/LICENSE.MIT"),
             ("Mesa 26.2.6, Turnip: the graphics driver vulkan.kgsl.so (MIT)", own / "mesa.txt"),
             ("erofs-utils 1.9.4: the program fsck.erofs, which unpacks the system", own / "erofs-utils.txt"),
             ("GPL-2.0, for fsck.erofs", own / "GPL-2.0.txt"),
             ("lz4 1.11.1, in fsck.erofs. xxHash in Mesa has the same author and licence", own / "lz4.txt"),
             ("zstd 1.6.0, in fsck.erofs", own / "zstd.txt"),
             ("KeyMint. It also has the texts of Android's interfaces (Apache-2.0) and of LLVM's libc++, which are in other "
              "programs of this app too", keymint))
    out = destination / "licences.txt"
    out.write_text((own / "head.txt").read_text() + "".join(
        f"\n\n{'=' * 80}\n{title}\n{'=' * 80}\n\n{text.read_text().strip()}\n" for title, text in parts))
    return out


def manifest_xml():
    # RH_PUBLIC=1: the public variant. What the harness loses with it: README, "Release APK".
    debuggable = "false" if os.environ.get("RH_PUBLIC") == "1" else "true"
    name, code = version()
    services_xml = "\n".join(
        f'        <service android:name=".SlotService${cls}" android:process=":{proc}" android:exported="false"/>'
        for cls, proc in (SYS_SLOTS + APP_SLOTS)
    )
    import_permissions = import_components = ""
    if import_overlay():
        import_permissions = "".join(
            f'\n      <uses-permission android:name="android.permission.{p}"/>'
            for p in ("FOREGROUND_SERVICE_DATA_SYNC", "WAKE_LOCK"))   # the other two it needs are there for KeepService
        import_components = (
            '        <activity android:name=".ImportActivity" android:exported="false"/>\n'
            '        <service android:name=".ImportService" android:exported="false" '
            'android:foregroundServiceType="dataSync"/>\n')
    return f"""<manifest xmlns:android="http://schemas.android.com/apk/res/android"
        package="{PACKAGE}" android:versionCode="{code}" android:versionName="{name}">
      <uses-sdk android:minSdkVersion="35" android:targetSdkVersion="35"/>
      <uses-permission android:name="android.permission.INTERNET"/>
      <uses-permission android:name="android.permission.ACCESS_NETWORK_STATE"/>
      <!-- KeepService, only with ro.rh.keep=1. Its notification needs the user's yes in Android's settings; the app does not ask. -->
      <uses-permission android:name="android.permission.FOREGROUND_SERVICE"/>
      <uses-permission android:name="android.permission.FOREGROUND_SERVICE_SPECIAL_USE"/>
      <uses-permission android:name="android.permission.POST_NOTIFICATIONS"/>{import_permissions}
      <application android:label="Googlebook Anywhere" android:icon="@mipmap/ic_launcher" android:allowBackup="false"
          android:theme="@android:style/Theme.Black.NoTitleBar.Fullscreen"
          android:extractNativeLibs="true" android:debuggable="{debuggable}">
        <activity android:name=".SlotMain" android:exported="true" android:permission="android.permission.DUMP" android:launchMode="singleTask"
            android:label="Googlebook Anywhere" android:screenOrientation="landscape"
            android:configChanges="orientation|screenSize|smallestScreenSize|screenLayout|uiMode|locale|layoutDirection|fontScale|density|keyboard|keyboardHidden|navigation|touchscreen|mcc|mnc|colorMode|fontWeightAdjustment|grammaticalGender"/>
        <!-- The launcher icon. Open to every app, so SlotMain ignores what a start through it carries. -->
        <activity-alias android:name=".SlotMainIcon" android:targetActivity=".SlotMain" android:exported="true"
            android:label="Googlebook Anywhere">
          <intent-filter>
            <action android:name="android.intent.action.MAIN"/>
            <category android:name="android.intent.category.LAUNCHER"/>
          </intent-filter>
          <meta-data android:name="android.app.shortcuts" android:resource="@xml/shortcuts"/>
        </activity-alias>
        <activity android:name=".LicencesActivity" android:exported="false"/>
        <service android:name=".KeepService" android:exported="false" android:foregroundServiceType="specialUse">
          <property android:name="android.app.PROPERTY_SPECIAL_USE_FGS_SUBTYPE"
              android:value="A command, sound or a download the user started in the desktop goes on behind another app"/>
        </service>
{services_xml}
{import_components}      </application>
    </manifest>
    """


def build(destination):
    libraries = compile_native(destination)
    classes = destination / "classes"
    classes.mkdir(exist_ok=True)
    for old_class in classes.rglob("*.class"):
        old_class.unlink()
    run(JAVA / "javac", "--release", "17", "-classpath", ANDROID_JAR, "-d", classes,
        HERE / "SlotService.java", HERE / "SlotMain.java", HERE / "DeviceCheck.java",
        HERE / "GuestRestartLimiter.java", HERE / "GuestExit.java", HERE / "LastEnd.java", HERE / "RestPolicy.java", HERE / "NetPolicy.java", HERE / "ImagePolicy.java",
        HERE / "MouseJoin.java", HERE / "GuestBattery.java", HERE / "FirstStart.java", HERE / "TuneSeed.java",
        HERE / "KeepPolicy.java", HERE / "KeepService.java", HERE / "LicencesActivity.java",
        *(HERE / f"{n}.java" for n in ("Importer", "RootBuilder", "Ext4", "PropInfo", "ImportJob", "OverlayRenew", "ImportService",
                                       "ImportActivity")))
    run(TOOLS / "d8", "--min-api", "35", "--lib", ANDROID_JAR, "--output", destination,
        *sorted(classes.rglob("*.class")))

    # Guest UI dumper used by the walkthrough helpers (run with uiautomator.jar on the guest class path).
    ui_cls = destination / "uidump-classes"
    shutil.rmtree(ui_cls, ignore_errors=True)
    ui_cls.mkdir()
    run(JAVA / "javac", "--release", "11", "-classpath", ANDROID_JAR, "-d", ui_cls, HERE / "UiDump.java",
        HERE / "UiWhole.java", HERE / "UiLook.java", HERE / "NetCheck.java", HERE / "UiWait.java")
    ui_jar = destination / "uidump.jar"
    ui_jar.unlink(missing_ok=True)
    run(TOOLS / "d8", "--min-api", "33", "--lib", ANDROID_JAR, "--output", ui_jar, *sorted(ui_cls.rglob("*.class")))
    shutil.rmtree(ui_cls)

    manifest = destination / "AndroidManifest.xml"
    manifest.write_text(manifest_xml())
    unsigned = destination / "unsigned.apk"
    aligned = destination / "aligned.apk"
    apk = destination / "probe-r12.apk"
    res = destination / "res.zip"
    run(TOOLS / "aapt2", "compile", "--dir", HERE / "res", "-o", res)
    run(TOOLS / "aapt2", "link", "-I", ANDROID_JAR, "--manifest", manifest, "-o", unsigned, res)
    rt = runtime_assets(destination)
    with ZipFile(unsigned, "a", compression=ZIP_STORED) as archive:
        archive.write(destination / "classes.dex", "classes.dex")
        for f in sorted(rt.iterdir()):
            archive.write(f, f"assets/rt/{f.name}")
        for library in sorted(libraries.glob("*.so")):
            archive.write(library, f"lib/arm64-v8a/{library.name}")
        archive.write(licences(destination), "assets/licences.txt")
        for name, path in import_files(destination):
            archive.write(path, name)
    run(TOOLS / "zipalign", "-P", "16", "-f", "4", unsigned, aligned)
    if os.environ.get("RHBOOT_KS"):
        # Tab S9: the rehostboot debug key (app/build-boot.sh), so the package keeps one signer.
        run(TOOLS / "apksigner", "sign", "--ks", os.environ["RHBOOT_KS"], "--ks-pass", "pass:rhboot",
            "--key-pass", "pass:rhboot", "--out", apk, aligned)
    else:
        keystore = destination / "slot-probe-keystore.p12"
        if not keystore.exists():
            run(JAVA / "keytool", "-genkeypair", "-keystore", keystore, "-alias", "slotprobe12",
                "-keyalg", "RSA", "-keysize", "2048", "-validity", "7", "-dname", "CN=Rehost R12 Slot",
                "-storepass", "localtoykey")
        run(TOOLS / "apksigner", "sign", "--ks", keystore, "--ks-pass", "pass:localtoykey",
            "--out", apk, aligned)
    run(TOOLS / "apksigner", "verify", "--print-certs", apk)
    print(apk)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path)
    build(parser.parse_args().destination.resolve())

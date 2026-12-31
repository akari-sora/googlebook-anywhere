#!/usr/bin/env python3
"""Build our own android.hardware.security.keymint-service.nonsecure (arm64) from the pinned AOSP sources, without
Soong: NDK clang for BoringSSL, the SDK's aidl for the interfaces, cargo for the Rust HAL and TA.

Software KeyMint only: keys are protected by software, there is no hardware-backed or isolated key storage.

Usage: python3 -I build.py SRC_DIR OUT_DIR [--new-lock]     (SRC_DIR filled by fetch.sh)
The crate versions are those of Cargo.lock; only --new-lock lets cargo choose them and write a new one.
Env: ANDROID_NDK_HOME, AIDL (path of the aidl tool), CARGO_HOME/RUSTUP_HOME with rustc 1.90.0 and its
aarch64-linux-android target.
"""
import concurrent.futures, glob, hashlib, json, os, re, shutil, subprocess, sys

HERE = os.path.dirname(os.path.realpath(__file__))
SRC, OUT = (os.path.realpath(a) for a in sys.argv[1:3])
RUSTC_VERSION, BINDGEN_CLI, TARGET, API = '1.90.0', '0.71.1', 'aarch64-linux-android', '35'
NDK = os.environ['ANDROID_NDK_HOME']
LLVM = glob.glob(f'{NDK}/toolchains/llvm/prebuilt/*')[0]
SYSROOT = f'{LLVM}/sysroot'
CC, CXX, AR = f'{LLVM}/bin/{TARGET}{API}-clang', f'{LLVM}/bin/{TARGET}{API}-clang++', f'{LLVM}/bin/llvm-ar'
CARGO = f"{os.environ['CARGO_HOME']}/bin/cargo"
JOBS = int(os.environ.get('JOBS', '6'))
os.makedirs(OUT, exist_ok=True)
# Cargo puts the folder of a path package into its symbol names: the full path when the folder is outside the
# workspace, the relative one when it is inside. So the sources are copied in, and any machine gets the same binary.
FETCHED, SRC = SRC, f'{OUT}/ws/aosp'
shutil.rmtree(SRC, ignore_errors=True)
for row in open(f'{HERE}/sources.txt'):
    if row.strip() and not row.startswith('#'):
        name = row.split()[0]
        shutil.copytree(f'{FETCHED}/{name}', f'{SRC}/{name}', symlinks=True, ignore=shutil.ignore_patterns('.git'))
# Paths of this machine must not end up in the binary.
REMAP = [(SRC, '/src'), (OUT, '/out'), (os.environ['CARGO_HOME'], '/cargo'), (os.environ['RUSTUP_HOME'], '/rustup')]
# The second line: what Soong adds for device code (build/soong cc/config/global.go).
CFLAGS = ['-O2', '-fPIC', '-ffunction-sections', '-fdata-sections',
          '-DNDEBUG', '-fno-strict-aliasing', '-fstack-protector-strong', '-fstack-clash-protection',
          '-U_FORTIFY_SOURCE', '-D_FORTIFY_SOURCE=3', '-fvisibility=hidden', '-Wa,--noexecstack'] + [f'-ffile-prefix-map={a}={b}' for a, b in REMAP]


def run(cmd, **kw):
    subprocess.run(cmd, check=True, **kw)


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if not os.path.exists(path) or open(path).read() != text:
        open(path, 'w').write(text)


def compile_lib(name, root, sources):
    """One static library from a list of C, C++ and assembly files."""
    objs = []

    def one(rel):
        obj = f'{OUT}/obj/{name}/{rel}.o'
        os.makedirs(os.path.dirname(obj), exist_ok=True)
        cxx = rel.endswith('.cc')
        extra = ['-std=c++17', '-fno-exceptions', '-fno-rtti'] if cxx else []
        # always compiled: an object left from other flags must not survive
        run([CXX if cxx else CC, *CFLAGS, *extra, f'-I{root}/include', '-DBORINGSSL_ANDROID_SYSTEM',
             '-c', f'{root}/{rel}', '-o', obj])
        return obj
    with concurrent.futures.ThreadPoolExecutor(JOBS) as pool:
        objs = list(pool.map(one, sources))
    lib = f'{OUT}/bssl/lib{name}.a'
    os.makedirs(os.path.dirname(lib), exist_ok=True)
    if os.path.exists(lib):
        os.remove(lib)
    run([AR, 'rcsD', lib, *objs])


def boringssl():
    root = f'{SRC}/boringssl/src'
    s = json.load(open(f'{root}/gen/sources.json'))
    pick = lambda *k: [f for n in k for key in ('srcs', 'asm') for f in s[n].get(key, [])
                       if not f.endswith('.asm') and ('-win.' not in f) and ('-apple.' not in f)]
    compile_lib('crypto', root, pick('bcm', 'crypto'))
    compile_lib('ssl', root, pick('ssl'))


def bindings():
    """bindgen for bssl-sys, with the flags of its CMakeLists.txt."""
    root = f'{SRC}/boringssl/src'
    tool = f'{OUT}/tools/bin/bindgen'
    if not os.path.exists(tool):
        run([CARGO, 'install', '-q', '--locked', 'bindgen-cli', '--version', BINDGEN_CLI, '--root', f'{OUT}/tools'])
    d = f'{OUT}/bssl/rust/bssl-sys'
    os.makedirs(d, exist_ok=True)
    run([tool, f'{root}/rust/bssl-sys/wrapper.h', '-o', f'{d}/wrapper_{TARGET}.rs', '--no-derive-default',
         '--enable-function-attribute-detection', '--use-core', '--default-macro-constant-type=signed',
         '--rustified-enum=point_conversion_form_t', r'--allowlist-file=.*[[:punct:]]include[[:punct:]]openssl[[:punct:]].*\.h',
         '--experimental', '--wrap-static-fns', f'--wrap-static-fns-path={d}/wrapper.c', '--',
         f'-I{root}/include', f'--sysroot={SYSROOT}', f'--target={TARGET}{API}'], env=env())
    run([CC, *CFLAGS, f'-I{root}/include', f'-I{root}/rust/bssl-sys', '-Wno-missing-prototypes', '-c',
         f'{d}/wrapper.c', '-o', f'{d}/wrapper.o'])
    if os.path.exists(f'{d}/librust_wrapper.a'):
        os.remove(f'{d}/librust_wrapper.a')
    run([AR, 'rcsD', f'{d}/librust_wrapper.a', f'{d}/wrapper.o'])


def binder_stub():
    """A link-time libbinder_ndk.so with every symbol of the platform map; the guest has the real one."""
    names, variables = [], []
    for line in open(f'{SRC}/native/libs/binder/ndk/libbinder_ndk.map.txt'):
        m = re.match(r'\s+([A-Za-z_]\w*)\s*;', line)
        if m:
            names.append(m.group(1))
        for q in re.findall(r'"([^"]+)"', line):
            pass
    names = sorted(set(names))
    write(f'{OUT}/stub/binder.c', ''.join(f'void {n}(void) {{}}\n' for n in names))
    run([CC, '-shared', '-fPIC', '-Wno-everything', '-Wl,-soname,libbinder_ndk.so', f'{OUT}/stub/binder.c', '-o',
         f'{OUT}/stub/libbinder_ndk.so'])


AIDL = {'keymint': ('security/keymint/aidl', 5, ['android_hardware_security_secureclock']),
        'rkp': ('security/rkp/aidl', 3, []),
        'secureclock': ('security/secureclock/aidl', 1, []),
        'sharedsecret': ('security/sharedsecret/aidl', 1, [])}


def aidl_crates():
    api = lambda n: f"{SRC}/hardware/{AIDL[n][0]}/aidl_api/android.hardware.security.{n}/{AIDL[n][1]}"
    for name, (_, version, imports) in AIDL.items():
        root = api(name)
        gen = f'{OUT}/aidl/{name}'
        shutil.rmtree(gen, ignore_errors=True)
        files = sorted(glob.glob(f'{root}/**/*.aidl', recursive=True))
        digest = open(f'{root}/.hash').read().split()[-1]
        inc = [f'-I{root}'] + ([f'-I{api("secureclock")}'] if imports else [])
        run([os.environ['AIDL'], '--lang=rust', '--structured', '--stability=vintf', f'--version={version}',
             f'--hash={digest}', '--min_sdk_version=current', *inc, '-o', gen, *files])
        tree = {}
        for f in sorted(glob.glob(f'{gen}/**/*.rs', recursive=True)):
            node = tree
            parts = os.path.relpath(f, gen).split('/')
            for p in parts[:-1]:
                node = node.setdefault(p, {})
            node[parts[-1][:-3]] = f

        def emit(node, ind):
            out = ''
            for k, v in node.items():
                body = open(v).read() if isinstance(v, str) else emit(v, ind + '  ')
                out += f'{ind}pub mod {k} {{\n{body}{ind}}}\n'
            return out

        def mangled(node, prefix):
            out = ''
            for k, v in node.items():
                out += f'  pub use {prefix}::{k}::mangled::*;\n' if isinstance(v, str) else mangled(v, f'{prefix}::{k}')
            return out
        # The SDK's aidl writes repr(C) on enumerations although the binder macro adds it too; AOSP's aidl of the same
        # manifest writes the alignment only (generate_rust.cpp). Newer zerocopy refuses the doubled hint.
        emit_out = re.sub(r'(declare_binder_enum! \{\s*#\[repr\()C, (align)', r'\1\2', emit(tree, '  '))
        lib = ('#![allow(non_snake_case)]\n#![allow(missing_docs)]\nextern crate alloc;\npub use binder;\n'
               'pub mod aidl {\n' + emit_out + '}\npub mod mangled {\n' + mangled(tree, 'super::aidl')
               + ''.join(f'  pub(crate) use {i}::mangled::*;\n' for i in imports) + '}\n')
        write(f'{gen}/lib.rs', lib)


def crate(name, lib, deps, features='', build=None, extra=''):
    d = f'{OUT}/ws/{name}'
    text = f'[package]\nname = "{name}"\nversion = "0.1.0"\nedition = "2021"\n'
    if build is not None:
        write(f'{d}/build.rs', build)
        text += 'build = "build.rs"\n'
    text += f'\n[lib]\npath = "{lib}"\n{extra}\n[features]\n{features}\n[dependencies]\n{deps}'
    write(f'{d}/Cargo.toml', text)


def workspace():
    nat, km, hw = f'{SRC}/native/libs/binder/rust', f'{SRC}/keymint', f'{SRC}/hardware/security/keymint/aidl/default'
    inc = ', '.join(f'"-I{SRC}/native/libs/binder/ndk/{d}"' for d in ('include_platform', 'include_ndk', 'include_cpp'))
    clang = f'vec![{inc}, "--sysroot={SYSROOT}", "--target={TARGET}{API}", "-DANDROID_PLATFORM", "-D__ANDROID_VENDOR__", "-D__ANDROID_VNDK__"]'
    crate('android_binder_ndk_sys', f'{nat}/sys/lib.rs', 'libc = "0.2"\n',
          features='default = ["std"]\nstd = []\n', build=f'''fn main() {{
    bindgen::Builder::default().clang_args({clang})
        .header("{nat}/sys/BinderBindings.hpp")
        .default_enum_style(bindgen::EnumVariation::Rust {{ non_exhaustive: true }})
        .constified_enum("android::c_interface::consts::.*")
        .allowlist_type("android::c_interface::.*").allowlist_type("AStatus").allowlist_type("AIBinder_Class")
        .allowlist_type("AIBinder").allowlist_type("AIBinder_Weak").allowlist_type("AIBinder_DeathRecipient")
        .allowlist_type("AParcel").allowlist_type("binder_status_t").allowlist_function("A.*")
        .blocklist_type("sockaddr").raw_line("use libc::sockaddr;")
        .blocklist_item("AIBinder_Class_setTransactionCodeToFunctionNameMap")
        .blocklist_item("AIBinder_Class_getFunctionName")
        .use_core().ctypes_prefix("::core::ffi").layout_tests(false)
        .generate().expect("binder bindings")
        .write_to_file(std::path::Path::new(&std::env::var("OUT_DIR").unwrap()).join("bindings.rs")).unwrap();
    println!("cargo::rustc-link-search=native={OUT}/stub");
    println!("cargo::rustc-link-lib=binder_ndk");
}}
''', extra='\n[build-dependencies]\nbindgen = "0.71.1"\n')
    sys_dep = 'binder_ndk_sys = { package = "android_binder_ndk_sys", path = "../android_binder_ndk_sys" }\n'
    write(f'{OUT}/ws/binder_ndk_compat_bindgen/src/lib.rs',
          '#![no_std]\n#![allow(non_camel_case_types, non_upper_case_globals, non_snake_case)]\n'
          'include!(concat!(env!("OUT_DIR"), "/bindings.rs"));\n')
    crate('binder_ndk_compat_bindgen', 'src/lib.rs', sys_dep, build=f'''fn main() {{
    let out = std::env::var("OUT_DIR").unwrap();
    bindgen::Builder::default().clang_args({clang}).clang_arg("-xc++")
        .header("{nat}/src/cpp/include/binder_rust.hpp")
        .blocklist_type("AIBinder_Class").blocklist_type("AIBinder")
        .allowlist_function("Compat_AIBinder_.*")
        .raw_line("use binder_ndk_sys::AIBinder_Class;").raw_line("use binder_ndk_sys::AIBinder;")
        .use_core().ctypes_prefix("::core::ffi").layout_tests(false)
        .generate().expect("compat bindings")
        .write_to_file(std::path::Path::new(&out).join("bindings.rs")).unwrap();
}}
''', extra='\n[build-dependencies]\nbindgen = "0.71.1"\n')
    crate('binder_rs_ndk_compat', f'{nat}/src/cpp/lib.rs',
          sys_dep + 'binder_ndk_compat_bindgen = { path = "../binder_ndk_compat_bindgen" }\n', build=f'''fn main() {{
    cc::Build::new().cpp(true).cpp_link_stdlib(None).file("{nat}/src/cpp/binder_rust.cpp")
        .include("{SRC}/native/libs/binder/ndk/include_platform")
        .include("{SRC}/native/libs/binder/ndk/include_ndk")
        .include("{SRC}/native/libs/binder/ndk/include_cpp")
        .include("{nat}/src/cpp/include").define("ANDROID_PLATFORM", None).define("__ANDROID_VENDOR__", None).define("__ANDROID_VNDK__", None).compile("binder_rs_compat");
}}
''', extra='\n[build-dependencies]\ncc = "1"\n')
    crate('binder', f'{nat}/src/lib.rs',
          'binder_ndk_sys = { package = "android_binder_ndk_sys", path = "../android_binder_ndk_sys" }\n'
          'binder_rs_ndk_compat = { path = "../binder_rs_ndk_compat" }\ndowncast-rs = "2"\nlibc = { version = "0.2", features = ["extra_traits"] }\nlog = "0.4"\n'
          'static_assertions = "1"\nzerocopy = { version = "=0.8.39", features = ["alloc", "derive"] }\n',
          features='default = ["std", "kernel_ipc", "android_ndk_compat_symbols"]\nstd = []\nkernel_ipc = []\nandroid_ndk_compat_symbols = []\n',
          build='fn main() {\n    println!("cargo::rustc-cfg=android_vendor");\n    println!("cargo::rustc-cfg=android_vndk");\n}\n')
    b = 'binder = { path = "../binder" }\n'
    for name, (_, _, imports) in AIDL.items():
        deps = b + 'async-trait = "0.1"\nstatic_assertions = "1"\nzerocopy = { version = "=0.8.39", features = ["derive"] }\n'
        deps += ''.join(f'{i} = {{ path = "../{i}" }}\n' for i in imports)
        crate(f'android_hardware_security_{name}', f'{OUT}/aidl/{name}/lib.rs', deps, features='default = ["std"]\nstd = []\n',
              build='fn main() {\n    println!("cargo::rustc-cfg=android_vendor");\n    println!("cargo::rustc-cfg=android_vndk");\n}\n')
    k = lambda n: f'kmr-{n} = {{ path = "{km}/{ {"crypto-boring": "boringssl"}.get(n, n)}" }}\n'
    crate('kmr-crypto-boring', f'{km}/boringssl/src/lib.rs',
          'bssl-sys = "0.1.0"\nforeign-types = "0.3"\nlibc = "0.2"\nlog = "0.4"\n'
          'openssl = { version = "0.10", features = ["unstable_boringssl"] }\n' + k('common') + k('wire'),
          build='fn main() {\n    println!("cargo::rustc-cfg=soong");\n}\n')
    cb = 'kmr-crypto-boring = { path = "../kmr-crypto-boring" }\n'
    aidl = ''.join(f'android_hardware_security_{n} = {{ path = "../android_hardware_security_{n}" }}\n' for n in AIDL)
    hal_feat = 'default = ["hal_v2", "hal_v3", "hal_v4", "hal_v5"]\nhal_v2 = []\nhal_v3 = []\nhal_v4 = []\nhal_v5 = []\n'
    crate('kmr_hal', f'{km}/hal/src/lib.rs', aidl + b +
          'ciborium = "0.2"\nciborium-io = "0.2"\nhex = "0.4"\nlog = "0.4"\nregex = "1"\nthiserror = "2"\n'
          'rustutils = { path = "../rustutils" }\n' + k('wire') + k('derive'), features=hal_feat)
    hal = 'kmr_hal = { path = "../kmr_hal" }\n'
    crate('kmr_hal_nonsecure', f'{hw}/hal/lib.rs', b + 'hex = "0.4"\nlibc = "0.2"\nlog = "0.4"\n' + hal + k('wire'))
    crate('kmr_ta_nonsecure', f'{hw}/ta/lib.rs', 'hex = "0.4"\nlibc = "0.2"\nlog = "0.4"\n' + cb + k('common') + k('ta') + k('wire'))
    # AOSP's librustutils, only its system_properties module (the one the HAL calls): the files copied unchanged
    write(f'{OUT}/ws/system_properties_bindgen/src/lib.rs',
          '#![allow(non_camel_case_types, non_snake_case, non_upper_case_globals)]\n'
          'include!(concat!(env!("OUT_DIR"), "/bindings.rs"));\n')
    crate('system_properties_bindgen', 'src/lib.rs', 'libc = "0.2"\n', build=f'''fn main() {{
    bindgen::Builder::default().clang_args(["--sysroot={SYSROOT}", "--target={TARGET}{API}"])
        .header_contents("p.h", "#include <sys/system_properties.h>")
        .allowlist_function("__system_property.*").allowlist_type("prop_info").allowlist_var("PROP_.*")
        .blocklist_type("timespec").raw_line("use libc::timespec;")
        .layout_tests(false).generate().expect("property bindings")
        .write_to_file(std::path::Path::new(&std::env::var("OUT_DIR").unwrap()).join("bindings.rs")).unwrap();
}}
''', extra='\n[build-dependencies]\nbindgen = "0.71.1"\n')
    ru = f'{SRC}/rustutils/rustutils/src/android'
    for rel in ('system_properties.rs', 'system_properties/error.rs', 'system_properties/parsers_formatters.rs'):
        write(f'{OUT}/ws/rustutils/src/android/{rel}', open(f'{ru}/{rel}').read())
    write(f'{OUT}/ws/rustutils/src/lib.rs', 'pub mod android {\n    pub mod system_properties;\n}\n')
    crate('rustutils', 'src/lib.rs', 'libc = "0.2"\nlog = "0.4"\nthiserror = "2"\n'
          'system_properties_bindgen = { path = "../system_properties_bindgen" }\n')
    d = f'{OUT}/ws/rustutils/Cargo.toml'
    write(d, open(d).read().replace('edition = "2021"', 'edition = "2024"'))
    write(f'{OUT}/ws/service/Cargo.toml', f'''[package]
name = "service"
version = "0.1.0"
edition = "2021"

[[bin]]
name = "keymint-service"
path = "{hw}/main.rs"

[dependencies]
android_logger = "0.15"
log = "0.4"
binder = {{ path = "../binder" }}
kmr_hal = {{ path = "../kmr_hal" }}
kmr_hal_nonsecure = {{ path = "../kmr_hal_nonsecure" }}
kmr_ta_nonsecure = {{ path = "../kmr_ta_nonsecure" }}
''')
    patch = ''.join(f'kmr-{n} = {{ path = "{km}/{n}" }}\n' for n in ('derive', 'common', 'ta', 'wire'))
    patch += f'openssl = {{ path = "{SRC}/openssl" }}\n'
    patch += f'kmr-crypto-boring = {{ path = "kmr-crypto-boring" }}\nbssl-sys = {{ path = "{SRC}/boringssl/src/rust/bssl-sys" }}\n'
    members = sorted(os.path.basename(os.path.dirname(p)) for p in glob.glob(f'{OUT}/ws/*/Cargo.toml'))
    write(f'{OUT}/ws/Cargo.toml', f'''[workspace]
resolver = "3"
members = {json.dumps(members)}
exclude = ["aosp"]

[patch.crates-io]
{patch}
[profile.release]
opt-level = 3
lto = true
codegen-units = 1
strip = true
panic = "abort"
overflow-checks = true
''')


def env():
    e = dict(os.environ)
    u = TARGET.replace('-', '_')
    e.update({'LIBCLANG_PATH': f'{LLVM}/lib', 'CLANG_PATH': f'{LLVM}/bin/clang', f'CC_{u}': CC, f'CXX_{u}': CXX,
              f'AR_{u}': AR, f'CARGO_TARGET_{u.upper()}_LINKER': CXX, 'BORINGSSL_BUILD_DIR': f'{OUT}/bssl',
              'BORINGSSL_RUST_CPPLIB': 'c++_static', 'CARGO_INCREMENTAL': '0', 'SOURCE_DATE_EPOCH': '0',
              f'CARGO_TARGET_{u.upper()}_RUSTFLAGS': ' '.join(
                  [f'--remap-path-prefix={a}={b}' for a, b in REMAP]
                  + ['-Cforce-unwind-tables=yes', '-Clink-arg=-static-libstdc++', '-Clink-arg=-lc++abi', '-Clink-arg=-Wl,--build-id=sha1'])})
    e['PATH'] = f"{os.environ['CARGO_HOME']}/bin:{e['PATH']}"
    return e


def cargo():
    # cargo does not see a changed libcrypto.a (bssl-sys watches only the bindings file), so nothing is kept
    shutil.rmtree(f'{OUT}/ws/target', ignore_errors=True)
    lock, ours = f'{OUT}/ws/Cargo.lock', f'{HERE}/Cargo.lock'
    new = '--new-lock' in sys.argv[3:]
    if not new:
        if not os.path.exists(ours):
            sys.exit('tools/keymint/Cargo.lock is missing; only --new-lock makes a new one')
        shutil.copy(ours, lock)
    run([CARGO, 'build', '--release', '--target', TARGET, '-j', str(JOBS), '-p', 'service']
        + ([] if new else ['--locked']), cwd=f'{OUT}/ws', env=env())
    b = f'{OUT}/android.hardware.security.keymint-service.nonsecure'
    shutil.copy(f'{OUT}/ws/target/{TARGET}/release/keymint-service', b)
    run([f'{LLVM}/bin/llvm-readelf', '-d', b])
    print('sha256', hashlib.sha256(open(b, 'rb').read()).hexdigest(), os.path.getsize(b))


assert f' {RUSTC_VERSION} ' in subprocess.check_output([f"{os.environ['CARGO_HOME']}/bin/rustc", '-V'], text=True)
boringssl()
bindings()
binder_stub()
aidl_crates()
workspace()
cargo()

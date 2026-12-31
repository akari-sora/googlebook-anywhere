#!/bin/sh
# Build Turnip (Mesa 26.2.6 freedreno Vulkan, KGSL kernel interface) as vulkan.kgsl.so for Android arm64, API 34.
#
#   tools/inputs/build-turnip.sh OUTDIR [WORKDIR]
#   RH_TURNIP_VARIANT=early tools/inputs/build-turnip.sh OUTDIR [WORKDIR]
#
# RH_TURNIP_VARIANT=early applies turnip/rh-early-present.patch (early present, inert unless the guest
# sets debug.rh.early_present) to the same pinned source with the same recipe, and checks the output against the
# turnip-vulkan-kgsl-early pins (TURNIP_EARLY_OUT_SHA/SIZE) instead of the stock f91f8f52 build.
#
# Writes OUTDIR/vulkan.kgsl.so. Every input is fetched with a pinned SHA-256 (tools/inputs/turnip/pins.sh) into
# $RH_CACHE; Python, CMake, ninja, m4, bison, flex, glslang, patchelf and the NDK are unpacked or built under
# $RH_TOOLS/turnip. WORKDIR (default $RH_TOOLS/turnip/work) gets mesa-26.2.6/ and build/ as siblings, so the
# relative source paths compiled into the library do not depend on where WORKDIR is.
#
# Host: macOS (Command Line Tools: cc, c++, make, unzip) or Linux x86_64 (cc, c++, make, unzip, xz, curl). The NDK has
# no linux-arm64 build; on Linux arm64 it only runs with x86_64 user-mode emulation (binfmt_misc).
# Env: RH_JOBS (default: CPUs, at most 8), RH_CACHE, RH_TOOLS (see lib.sh).
#
# Recipe = the R11 S21+ build (f91f8f52...): release, android platform with Mesa's android_stub, freedreno/kgsl only,
# C++ without exceptions or unwind tables, debug sections stripped (symbol table kept), RUNPATH removed and SONAME set
# with patchelf. The darwin-hosted clang's ident is rewritten to the Linux-hosted spelling (turnip/normident.py).
. "$(dirname "$0")/lib.sh"
. "$INPUTS_DIR/turnip/pins.sh"

[ $# -ge 1 ] || die "usage: $0 OUTDIR [WORKDIR]"
OUTDIR=$1
T=$RH_TOOLS/turnip
WORK=${2:-$T/work}
JOBS=$(jobs_n)

# ---- host -------------------------------------------------------------------------------------------------------
os=$(uname -s) arch=$(uname -m)
case $os/$arch in
  Darwin/arm64)  py_asset=$PY_ASSET_DARWIN_ARM64  py_sha=$PY_SHA_DARWIN_ARM64  cm_asset=$CMAKE_ASSET_DARWIN cm_sha=$CMAKE_SHA_DARWIN
                 ndk_url=$NDK_URL_DARWIN ndk_sha=$NDK_SHA_DARWIN ndk_host=darwin-x86_64 ;;
  Darwin/x86_64) py_asset=$PY_ASSET_DARWIN_X86_64 py_sha=$PY_SHA_DARWIN_X86_64 cm_asset=$CMAKE_ASSET_DARWIN cm_sha=$CMAKE_SHA_DARWIN
                 ndk_url=$NDK_URL_DARWIN ndk_sha=$NDK_SHA_DARWIN ndk_host=darwin-x86_64 ;;
  Linux/x86_64)  py_asset=$PY_ASSET_LINUX_X86_64  py_sha=$PY_SHA_LINUX_X86_64  cm_asset=$CMAKE_ASSET_LINUX_X86_64 cm_sha=$CMAKE_SHA_LINUX_X86_64
                 ndk_url=$NDK_URL_LINUX ndk_sha=$NDK_SHA_LINUX ndk_host=linux-x86_64 ;;
  Linux/aarch64|Linux/arm64)
                 py_asset=$PY_ASSET_LINUX_AARCH64 py_sha=$PY_SHA_LINUX_AARCH64 cm_asset=$CMAKE_ASSET_LINUX_AARCH64 cm_sha=$CMAKE_SHA_LINUX_AARCH64
                 ndk_url=$NDK_URL_LINUX ndk_sha=$NDK_SHA_LINUX ndk_host=linux-x86_64 ;;
  *) die "unsupported host $os/$arch" ;;
esac
need_cc
for t in c++ make unzip curl tar; do command -v $t >/dev/null 2>&1 || die "missing host tool: $t"; done
if ! tar --version 2>/dev/null | grep -q bsdtar; then
  for t in xz bzip2; do command -v $t >/dev/null 2>&1 || die "missing host tool: $t (GNU tar needs it to unpack .tar.xz/.tar.bz2)"; done
fi

# Fixed environment: no user flags, no user site-packages, stable hashing/locale/time; PATH = our tools + system dirs.
umask 022
unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS PKG_CONFIG_PATH PKG_CONFIG_LIBDIR PYTHONPATH PYTHONHOME PYTHONSTARTUP \
      MESA_GIT_SHA1_OVERRIDE CC CXX AR MAKEFLAGS || true
export LC_ALL=C TZ=UTC PYTHONHASHSEED=0 PYTHONNOUSERSITE=1 PYTHONDONTWRITEBYTECODE=1 SOURCE_DATE_EPOCH=1761696000
BIN=$T/bin
export PATH="$BIN:/usr/bin:/bin:/usr/sbin:/sbin"
mkdir -p "$T" "$BIN"

stamp_ok() { [ -f "$1/.rh-ok" ] && [ "$(cat "$1/.rh-ok")" = "$2" ]; }  # stamp_ok DIR KEY
fresh() { rm -rf "$1"; mkdir -p "$1"; }
asset_name() { printf '%s\n' "$1" | sed 's/%2B/+/g'; }
logrun() {  # logrun LOG CMD... : quiet unless it fails
  log=$1; shift
  "$@" >"$log" 2>&1 || { tail -40 "$log" >&2; die "failed ($*), log: $log"; }
}

# ---- Python + packages ------------------------------------------------------------------------------------------
PYDIR=$T/cpython-$PY_VER+$PY_REL
key="$py_sha $MESON_SHA $MAKO_SHA $PACKAGING_SHA $MARKUPSAFE_SHA $PYYAML_SHA"
if ! stamp_ok "$PYDIR" "$key"; then
  say "python $PY_VER + meson, mako, packaging, markupsafe, pyyaml"
  py_tgz=$(fetch "$PY_BASE/$py_asset" "$py_sha" "$(asset_name "$py_asset")")
  meson_whl=$(fetch "$MESON_URL" "$MESON_SHA" "${MESON_URL##*/}")
  mako_whl=$(fetch "$MAKO_URL" "$MAKO_SHA" "${MAKO_URL##*/}")
  pkg_whl=$(fetch "$PACKAGING_URL" "$PACKAGING_SHA" "${PACKAGING_URL##*/}")
  ms_tgz=$(fetch "$MARKUPSAFE_URL" "$MARKUPSAFE_SHA" "${MARKUPSAFE_URL##*/}")
  yaml_tgz=$(fetch "$PYYAML_URL" "$PYYAML_SHA" "${PYYAML_URL##*/}")
  fresh "$PYDIR.tmp"
  tar -xzf "$py_tgz" -C "$PYDIR.tmp"
  rm -rf "$PYDIR"; mv "$PYDIR.tmp/python" "$PYDIR"; rm -rf "$PYDIR.tmp"
  site=$("$PYDIR/bin/python3" -I -c 'import sysconfig; print(sysconfig.get_paths()["purelib"])')
  "$PYDIR/bin/python3" -I "$INPUTS_DIR/turnip/pyinstall.py" "$site" \
    "wheel:$meson_whl" "wheel:$mako_whl" "wheel:$pkg_whl" \
    "sdist:$ms_tgz:markupsafe-3.0.4/src/markupsafe:markupsafe" "sdist:$yaml_tgz:pyyaml-6.0.5/lib/yaml:yaml"
  "$PYDIR/bin/python3" -I -c 'import mesonbuild, mako, yaml, markupsafe, packaging' || die "python packages broken"
  echo "$key" > "$PYDIR/.rh-ok"
fi
PY=$PYDIR/bin/python3
# Mesa's meson.build tries python3.16 .. python3.10, python3: every name resolves to the pinned interpreter.
for n in python3 python3.10 python3.11 python3.12 python3.13 python3.14 python3.15 python3.16; do
  printf '#!/bin/sh\nexec "%s" "$@"\n' "$PYDIR/bin/python3.12" > "$BIN/$n"; chmod 755 "$BIN/$n"
done
printf 'import sys\nfrom mesonbuild import mesonmain\nsys.exit(mesonmain.main())\n' > "$BIN/meson.py"
printf '#!/bin/sh\nexec "%s" -I "%s" "$@"\n' "$PY" "$BIN/meson.py" > "$BIN/meson"; chmod 755 "$BIN/meson"

# ---- ninja ------------------------------------------------------------------------------------------------------
NINJA_DIR=$T/ninja-$NINJA_VER
if ! stamp_ok "$NINJA_DIR" "$NINJA_SHA"; then
  say "ninja $NINJA_VER"
  b=$T/.build/ninja; fresh "$b"
  tar -xzf "$(fetch "$NINJA_URL" "$NINJA_SHA" "ninja-$NINJA_VER.tar.gz")" -C "$b"
  (cd "$b/ninja-$NINJA_VER" && logrun "$b/build.log" "$PY" configure.py --bootstrap)
  fresh "$NINJA_DIR"; cp "$b/ninja-$NINJA_VER/ninja" "$NINJA_DIR/ninja"; rm -rf "$b"
  echo "$NINJA_SHA" > "$NINJA_DIR/.rh-ok"
fi
ln -sf "$NINJA_DIR/ninja" "$BIN/ninja"

# ---- CMake (for glslang) ----------------------------------------------------------------------------------------
CMAKE_DIR=$T/cmake-$CMAKE_VER
if ! stamp_ok "$CMAKE_DIR" "$cm_sha"; then
  say "cmake $CMAKE_VER"
  b=$T/.build/cmake; fresh "$b"
  tar -xzf "$(fetch "$CMAKE_BASE/$cm_asset" "$cm_sha" "$cm_asset")" -C "$b"
  rm -rf "$CMAKE_DIR"; mv "$b/${cm_asset%.tar.gz}" "$CMAKE_DIR"; rm -rf "$b"
  echo "$cm_sha" > "$CMAKE_DIR/.rh-ok"
fi
if [ -x "$CMAKE_DIR/CMake.app/Contents/bin/cmake" ]; then CMAKE=$CMAKE_DIR/CMake.app/Contents/bin/cmake; else CMAKE=$CMAKE_DIR/bin/cmake; fi

# ---- m4, bison, flex (ir3 assembler parser/lexer are generated and linked into the driver) ----------------------
autotools() {  # autotools NAME VER URL SHA ARCHIVE CONFIGURE-ARGS...
  name=$1 ver=$2 url=$3 sha=$4 archive=$5; shift 5
  dir=$T/$name-$ver
  stamp_ok "$dir" "$sha" && return 0
  say "$name $ver"
  b=$T/.build/$name; fresh "$b"
  tar -xf "$(fetch "$url" "$sha" "$archive")" -C "$b"
  (cd "$b/$name-$ver" &&
    logrun "$b/configure.log" ./configure --prefix="$dir" --disable-nls "$@" &&
    logrun "$b/make.log" make -j"$JOBS" &&
    logrun "$b/install.log" make install)
  rm -rf "$b"; echo "$sha" > "$dir/.rh-ok"
}
autotools m4 "$M4_VER" "$M4_URL" "$M4_SHA" "m4-$M4_VER.tar.xz"
export M4=$T/m4-$M4_VER/bin/m4
autotools bison "$BISON_VER" "$BISON_URL" "$BISON_SHA" "bison-$BISON_VER.tar.xz" M4="$M4"
# _GNU_SOURCE: flex 2.6.4 otherwise calls an undeclared reallocarray() on glibc >= 2.26 and its bootstrap crashes.
autotools flex "$FLEX_VER" "$FLEX_URL" "$FLEX_SHA" "flex-$FLEX_VER.tar.gz" M4="$M4" CFLAGS="-O2 -D_GNU_SOURCE" --disable-shared
autotools patchelf "$PATCHELF_VER" "$PATCHELF_URL" "$PATCHELF_SHA" "patchelf-$PATCHELF_VER.tar.bz2"
for p in m4-$M4_VER/bin/m4 bison-$BISON_VER/bin/bison flex-$FLEX_VER/bin/flex patchelf-$PATCHELF_VER/bin/patchelf; do
  ln -sf "$T/$p" "$BIN/${p##*/}"
done

# ---- glslang ----------------------------------------------------------------------------------------------------
GL_DIR=$T/glslang-$GLSLANG_VER
if ! stamp_ok "$GL_DIR" "$GLSLANG_SHA"; then
  say "glslang $GLSLANG_VER"
  b=$T/.build/glslang; fresh "$b"
  tar -xzf "$(fetch "$GLSLANG_URL" "$GLSLANG_SHA" "glslang-$GLSLANG_VER.tar.gz")" -C "$b"
  logrun "$b/configure.log" "$CMAKE" -S "$b/glslang-$GLSLANG_VER" -B "$b/build" -G Ninja \
    -DCMAKE_MAKE_PROGRAM="$NINJA_DIR/ninja" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$GL_DIR" \
    -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF -DBUILD_TESTING=OFF -DBUILD_SHARED_LIBS=OFF -DENABLE_GLSLANG_BINARIES=ON \
    -DPython3_EXECUTABLE="$PY"
  logrun "$b/build.log" "$CMAKE" --build "$b/build" -j "$JOBS"
  rm -rf "$GL_DIR"; logrun "$b/install.log" "$CMAKE" --install "$b/build"
  rm -rf "$b"; echo "$GLSLANG_SHA" > "$GL_DIR/.rh-ok"
fi
ln -sf "$GL_DIR/bin/glslangValidator" "$BIN/glslangValidator"

# ---- NDK --------------------------------------------------------------------------------------------------------
NDK=$T/$NDK_DIR
if ! stamp_ok "$NDK" "$ndk_sha"; then
  say "NDK r28c ($ndk_host)"
  zip=$(fetch "$ndk_url" "$ndk_sha" "${ndk_url##*/}")
  b=$T/.build/ndk; fresh "$b"
  unzip -q "$zip" -d "$b"
  rm -rf "$NDK"; mv "$b/$NDK_DIR" "$NDK"; rm -rf "$b"
  echo "$ndk_sha" > "$NDK/.rh-ok"
fi
TC=$NDK/toolchains/llvm/prebuilt/$ndk_host
"$TC/bin/clang" --version >/dev/null 2>&1 ||
  die "NDK clang does not run on $os/$arch (r28c ships only $ndk_host binaries; on Linux arm64 register x86_64 user-mode emulation)"

# ---- Mesa -------------------------------------------------------------------------------------------------------
mkdir -p "$WORK" "$OUTDIR"
WORK=$(cd "$WORK" && pwd -P)
OUTDIR=$(cd "$OUTDIR" && pwd -P)
say "mesa $MESA_VER in $WORK (-j$JOBS)"
rm -rf "$WORK/mesa-$MESA_VER" "$WORK/build" "$WORK/pkgconfig-empty" "$WORK/crt" "$WORK/ndk-cc" "$WORK/vulkan.kgsl.so"
tar -xJf "$(fetch "$MESA_URL" "$MESA_SHA" "mesa-$MESA_VER.tar.xz")" -C "$WORK"
case ${RH_TURNIP_VARIANT:-} in
  '') ;;
  early) say "variant early: $INPUTS_DIR/turnip/rh-early-present.patch"
         (cd "$WORK/mesa-$MESA_VER" && patch -p1 -N < "$INPUTS_DIR/turnip/rh-early-present.patch") ||
           die "rh-early-present.patch does not apply to mesa-$MESA_VER"
         TURNIP_OUT_SHA=$TURNIP_EARLY_OUT_SHA TURNIP_OUT_SIZE=$TURNIP_EARLY_OUT_SIZE ;;
  *) die "unknown RH_TURNIP_VARIANT=$RH_TURNIP_VARIANT" ;;
esac
mkdir "$WORK/pkgconfig-empty" "$WORK/crt"

# Host-neutral compiler ident (see turnip/normident.py): every object clang writes, and the NDK's crtbegin_so.o
# (compiled per host; picked up from the -B directory ahead of the sysroot), carry the Linux-hosted spelling.
cat > "$WORK/ndk-cc" <<EOF
#!/bin/sh
# ndk-cc CLANG ARGS... : run the NDK compiler, then normalize the ident of the object it wrote
"\$@" || exit \$?
c=0 out= prev=
for a in "\$@"; do [ "\$prev" = -o ] && out=\$a; [ "\$a" = -c ] && c=1; prev=\$a; done
[ \$c = 1 ] && case \$out in *.o) exec "$PY" -I "$INPUTS_DIR/turnip/normident.py" "\$out" ;; esac
exit 0
EOF
chmod 755 "$WORK/ndk-cc"
cp "$TC/sysroot/usr/lib/aarch64-linux-android/34/crtbegin_so.o" "$TC/sysroot/usr/lib/aarch64-linux-android/34/crtend_so.o" "$WORK/crt/"
"$PY" -I "$INPUTS_DIR/turnip/normident.py" "$WORK/crt/crtbegin_so.o" "$WORK/crt/crtend_so.o"

pm="'-ffile-prefix-map=$WORK/=', '-ffile-prefix-map=$T/='"
cat > "$WORK/cross.txt" <<EOF
[constants]
ndk = '$TC'
[binaries]
c = ['$WORK/ndk-cc', ndk / 'bin/aarch64-linux-android34-clang']
cpp = ['$WORK/ndk-cc', ndk / 'bin/aarch64-linux-android34-clang++']
ar = ndk / 'bin/llvm-ar'
strip = ndk / 'bin/llvm-strip'
[built-in options]
c_args = ['-fPIC', $pm]
cpp_args = ['-fPIC', '-fno-exceptions', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', $pm]
c_link_args = ['-B$WORK/crt/']
cpp_link_args = ['-B$WORK/crt/', '-static-libstdc++']
[properties]
pkg_config_libdir = '$WORK/pkgconfig-empty'
[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'
EOF
cd "$WORK"
logrun "$WORK/meson-setup.log" meson setup build "mesa-$MESA_VER" --cross-file "$WORK/cross.txt" \
  --wrap-mode=nodownload --buildtype=release \
  -Dplatforms=android -Dplatform-sdk-version=34 -Dandroid-stub=true -Dandroid-libbacktrace=disabled \
  -Dgallium-drivers= -Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl \
  -Dllvm=disabled -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled \
  -Dvideo-codecs= -Dzstd=disabled -Dlibunwind=disabled -Dvalgrind=disabled -Dxmlconfig=disabled -Dspirv-tools=disabled
logrun "$WORK/ninja.log" ninja -C build -j "$JOBS" src/freedreno/vulkan/libvulkan_freedreno.so

so=$WORK/vulkan.kgsl.so
"$TC/bin/llvm-strip" --strip-debug build/src/freedreno/vulkan/libvulkan_freedreno.so -o "$so"
patchelf --remove-rpath "$so"
patchelf --set-soname vulkan.kgsl.so "$so"
got=$(sha256 "$so")
size=$(wc -c < "$so" | tr -d ' ')
[ "$got" = "$TURNIP_OUT_SHA" ] && [ "$size" = "$TURNIP_OUT_SIZE" ] ||
  die "output $so: sha256 $got, $size bytes; pinned $TURNIP_OUT_SHA, $TURNIP_OUT_SIZE bytes. Not copied to $OUTDIR. Compare: $PY -I $INPUTS_DIR/turnip/elfcmp.py <pinned copy> $so"
cp "$so" "$OUTDIR/vulkan.kgsl.so.tmp" && mv "$OUTDIR/vulkan.kgsl.so.tmp" "$OUTDIR/vulkan.kgsl.so"
say "vulkan.kgsl.so sha256 $got size $size -> $OUTDIR/vulkan.kgsl.so"

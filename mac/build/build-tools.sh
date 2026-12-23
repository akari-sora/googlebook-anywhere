#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# The Mac programs the build needs, from the files fetch-sources.sh has checked, without Homebrew or sudo: a Python environment
# (meson, ninja, mako, pyyaml, packaging from python.lock), pkgconf 2.5.1 as pkg-config, lz4, erofs-utils 1.9.4 (mkfs, dump, fsck, with
# lz4 1.11.1 and zstd 1.6.0) and e2fsprogs 1.47.4. Into $GOOGLEBOOK_WORK/env and $GOOGLEBOOK_WORK/tools.
set -euo pipefail
umask 022
W=${GOOGLEBOOK_WORK:?}
D=$W/downloads T=$W/tools S=$W/src B=$W/build
HERE=$(cd "$(dirname "$0")" && pwd)
PY=${GB_PYTHON:?}
JOBS=${GBOS_JOBS:-6}
mkdir -p "$T" "$S" "$B"

if [ ! -x "$W/env/bin/meson" ]; then
  echo "== python venv"
  "$PY" -m venv "$W/env"
  "$W/env/bin/pip" -q install --no-cache-dir --require-hashes --only-binary=:all: -r "$HERE/python.lock"
fi
export PATH="$W/env/bin:$PATH"

if [ ! -x "$T/pkgconf/bin/pkg-config" ]; then
  echo "== pkgconf 2.5.1"
  rm -rf "$S/pkgconf-pkgconf-2.5.1" "$B/pkgconf"; tar -xzf "$D/pkgconf-2.5.1.tar.gz" -C "$S"
  meson setup "$B/pkgconf" "$S/pkgconf-pkgconf-2.5.1" --prefix="$T/pkgconf" --buildtype=release \
    -Dtests=disabled -Ddefault_library=static >/dev/null
  ninja -C "$B/pkgconf" install >/dev/null
  ln -sf pkgconf "$T/pkgconf/bin/pkg-config"
fi

if [ ! -x "$T/erofs/bin/dump.erofs" ]; then
  echo "== erofs-utils 1.9.4 (mkfs, dump, fsck)"
  E=$S/erofs; rm -rf "$E" "$T/erofs"; mkdir -p "$E/obj" "$T/erofs/bin"
  for t in erofs-utils-1.9.4 lz4-1.11.1 zstd-1.6.0; do tar -xzf "$D/$t.tar.gz" -C "$E"; done
  EU=$E/erofs-utils-1.9.4 L=$E/lz4-1.11.1/lib Z=$E/zstd-1.6.0/lib
  {
    echo '#define PACKAGE_VERSION "1.9.4"'; echo '#define PACKAGE_NAME "erofs-utils"'
    for h in DIRENT FCNTL GETOPT INTTYPES LIMITS STDDEF STDINT STDLIB STRING SYS_IOCTL SYS_MMAN SYS_RESOURCE SYS_STAT \
             SYS_TIME SYS_UIO UNISTD SYS_XATTR EXECINFO; do echo "#define HAVE_${h}_H 1"; done
    for f in GETTIMEOFDAY REALPATH STRDUP MEMSET PWRITEV GETRLIMIT BACKTRACE STRERROR STRTOULL; do echo "#define HAVE_$f 1"; done
    echo '#define HAVE_STRUCT_STAT_ST_RDEV 1'
    echo '#define LZ4_ENABLED 1'; echo '#define LZ4HC_ENABLED 1'
    echo '#define HAVE_LIBZSTD 1'; echo '#define HAVE_ZSTD_GETFRAMECONTENTSIZE 1'
    echo '#define EROFS_MAX_BLOCK_SIZE 16384'
  } > "$E/obj/config.h"
  CFLAGS="-O2 -w -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -DHAVE_CONFIG_H -I$E/obj -I$EU/include -I$EU/lib -I$L -I$Z"
  libsrcs="$L/lz4.c $L/lz4hc.c"
  for f in "$Z"/common/*.c "$Z"/compress/*.c "$Z"/decompress/*.c; do libsrcs="$libsrcs $f"; done
  for f in config io cache super inode xattr exclude namei data compress compressor zmap decompress compress_hints \
           hashmap sha256 blobchunk dir fragments dedupe uuid_unparse uuid tar block_list rebuild diskbuf bitops \
           dedupe_ext vmdk metabox global importer base64 compressor_lz4 compressor_lz4hc kite_deflate \
           compressor_deflate compressor_libzstd xxhash gzran; do libsrcs="$libsrcs $EU/lib/$f.c"; done
  n=0 libobjs=""
  for s in $libsrcs; do
    n=$((n + 1)); o=$E/obj/$n.o; libobjs="$libobjs $o"
    cc $CFLAGS -DZSTD_DISABLE_ASM -DZSTD_MULTITHREAD=0 -c "$s" -o "$o" &
    [ $((n % JOBS)) -eq 0 ] && wait
  done
  wait
  for tool in mkfs dump fsck; do
    cc $CFLAGS -c "$EU/$tool/main.c" -o "$E/obj/$tool-main.o"
    cc -o "$T/erofs/bin/$tool.erofs" "$E/obj/$tool-main.o" $libobjs
  done
  "$T/erofs/bin/mkfs.erofs" --version 2>&1 | head -1 || true
fi

if [ ! -x "$T/lz4/bin/lz4" ]; then
  echo "== lz4 1.11.1 (command line: ramdisk legacy frames)"
  rm -rf "$S/lz4-1.11.1"; tar -xzf "$D/lz4-1.11.1.tar.gz" -C "$S"; mkdir -p "$T/lz4/bin"
  make -s -j "$JOBS" -C "$S/lz4-1.11.1/programs" lz4 >"$B/lz4.log" 2>&1 || { tail -20 "$B/lz4.log"; exit 1; }
  cp "$S/lz4-1.11.1/programs/lz4" "$T/lz4/bin/lz4"
fi

if [ ! -x "$T/e2fsprogs/sbin/debugfs" ]; then
  echo "== e2fsprogs 1.47.4"
  rm -rf "$S/e2fsprogs-1.47.4" "$B/e2fsprogs"; tar -xf "$D/e2fsprogs-1.47.4.tar.xz" -C "$S"
  mkdir -p "$B/e2fsprogs"
  (cd "$B/e2fsprogs" && "$S/e2fsprogs-1.47.4/configure" --prefix="$T/e2fsprogs" --disable-nls --disable-fuse2fs \
     >"$B/e2fsprogs.log" 2>&1 && make -j "$JOBS" >>"$B/e2fsprogs.log" 2>&1 && make install-progs-recursive \
     >>"$B/e2fsprogs.log" 2>&1) || { tail -30 "$B/e2fsprogs.log"; exit 1; }
  [ -x "$T/e2fsprogs/sbin/debugfs" ] || { echo "debugfs missing after e2fsprogs install" >&2; ls "$T/e2fsprogs" >&2; exit 1; }
fi

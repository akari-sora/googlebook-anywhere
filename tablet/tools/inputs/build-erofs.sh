#!/bin/sh
# Build fsck.erofs (erofs-utils, with lz4/lz4hc and zstd) from pinned upstream source tarballs with the host C compiler.
# No autotools, no Homebrew, no sudo: a hand-written config.h replaces ./configure. Output: $RH_TOOLS/erofs/bin/fsck.erofs
# Usage: tools/inputs/build-erofs.sh            (prints the fsck.erofs path; skips the build when it is already there)
# Needs: cc (macOS Command Line Tools or the Linux distribution's gcc/clang), curl, tar.
# RH_EROFS_CC=<NDK aarch64-linux-androidNN-clang> builds the fsck.erofs the app runs on the device instead.
. "$(dirname "$0")/lib.sh"

EROFS_VER=1.9.4
EROFS_URL=https://git.kernel.org/pub/scm/linux/kernel/git/xiang/erofs-utils.git/snapshot/erofs-utils-$EROFS_VER.tar.gz
EROFS_SHA=7d135aa2550326a5acf20f53c518aea5a8900015ce50700044e40f818c31dd80
LZ4_VER=1.11.1
LZ4_URL=https://github.com/lz4/lz4/releases/download/v$LZ4_VER/lz4-$LZ4_VER.tar.gz
LZ4_SHA=683fed08a844ad012196381e40badf80c0bbe4962959761416d41c9e67d77ec7
ZSTD_VER=1.6.0
ZSTD_URL=https://github.com/facebook/zstd/releases/download/v$ZSTD_VER/zstd-$ZSTD_VER.tar.gz
ZSTD_SHA=2ba599ae2a257976278e7e71e998433a387bfd18aa7b78678229fd5d84f5e9b8

D=$RH_TOOLS/erofs${RH_EROFS_CC:+-android}
STAMP=$D/.built-$EROFS_VER-$LZ4_VER-$ZSTD_VER
if [ -x "$D/bin/fsck.erofs" ] && [ -f "$STAMP" ]; then echo "$D/bin/fsck.erofs"; exit 0; fi
[ -n "${RH_EROFS_CC:-}" ] || need_cc
e=$(fetch "$EROFS_URL" "$EROFS_SHA" "erofs-utils-$EROFS_VER.tar.gz")
l=$(fetch "$LZ4_URL" "$LZ4_SHA" "lz4-$LZ4_VER.tar.gz")
z=$(fetch "$ZSTD_URL" "$ZSTD_SHA" "zstd-$ZSTD_VER.tar.gz")
rm -rf "$D"; mkdir -p "$D/src" "$D/obj" "$D/bin"
for t in "$e" "$l" "$z"; do tar -xzf "$t" -C "$D/src"; done
E=$D/src/erofs-utils-$EROFS_VER L=$D/src/lz4-$LZ4_VER/lib Z=$D/src/zstd-$ZSTD_VER/lib
OS=$(uname -s)
CC=${RH_EROFS_CC:-cc}
[ -z "${RH_EROFS_CC:-}" ] || OS=Android

# config.h: what ./configure would detect on the two supported host families.
{
  echo "#define PACKAGE_VERSION \"$EROFS_VER\""
  echo '#define PACKAGE_NAME "erofs-utils"'
  for h in DIRENT FCNTL GETOPT INTTYPES LIMITS STDDEF STDINT STDLIB STRING SYS_IOCTL SYS_MMAN SYS_RESOURCE SYS_STAT \
           SYS_TIME SYS_UIO UNISTD SYS_XATTR $([ "$OS" = Android ] || echo EXECINFO); do echo "#define HAVE_${h}_H 1"; done
  for f in GETTIMEOFDAY REALPATH STRDUP MEMSET PWRITEV GETRLIMIT $([ "$OS" = Android ] || echo BACKTRACE) STRERROR STRTOULL; do echo "#define HAVE_$f 1"; done
  echo '#define HAVE_STRUCT_STAT_ST_RDEV 1'
  if [ "$OS" = Linux ] || [ "$OS" = Android ]; then
    for h in ENDIAN LINUX_TYPES LINUX_FS LINUX_FALLOC LINUX_XATTR SYS_SYSMACROS SYS_STATFS SYS_SENDFILE SYS_RANDOM; do
      echo "#define HAVE_${h}_H 1"; done
    for f in FALLOCATE LGETXATTR LLISTXATTR LSETXATTR PREAD64 PWRITE64 POSIX_FADVISE FSTATFS SENDFILE GETRANDOM; do
      echo "#define HAVE_$f 1"; done
    echo '#define HAVE_STRUCT_STAT_ST_ATIM 1'; echo '#define HAVE_MEMRCHR 1'
  fi
  echo '#define LZ4_ENABLED 1'; echo '#define LZ4HC_ENABLED 1'
  echo '#define HAVE_LIBZSTD 1'; echo '#define HAVE_ZSTD_GETFRAMECONTENTSIZE 1'
  echo '#define EROFS_MAX_BLOCK_SIZE 16384'
} > "$D/obj/config.h"

CFLAGS="-O2 -w -ffile-prefix-map=$D=. -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -DHAVE_CONFIG_H -I$D/obj -I$E/include -I$E/lib -I$L -I$Z"
say "compile lz4 $LZ4_VER, zstd $ZSTD_VER, erofs-utils $EROFS_VER ($OS)"
srcs="$L/lz4.c $L/lz4hc.c"
for f in "$Z"/common/*.c "$Z"/compress/*.c "$Z"/decompress/*.c; do srcs="$srcs $f"; done
for f in config io cache super inode xattr exclude namei data compress compressor zmap decompress compress_hints \
         hashmap sha256 blobchunk dir fragments dedupe uuid_unparse uuid tar block_list rebuild diskbuf bitops \
         dedupe_ext vmdk metabox global importer base64 compressor_lz4 compressor_lz4hc kite_deflate \
         compressor_deflate compressor_libzstd xxhash gzran; do srcs="$srcs $E/lib/$f.c"; done
srcs="$srcs $E/fsck/main.c"
n=0 objs=""
for s in $srcs; do
  n=$((n + 1)); o=$D/obj/$n.o; objs="$objs $o"
  # zstd: no assembly (portable), single-threaded
  $CC $CFLAGS -DZSTD_DISABLE_ASM -DZSTD_MULTITHREAD=0 -c "$s" -o "$o" &
  [ $((n % $(jobs_n))) -eq 0 ] && wait
done
wait
for o in $objs; do [ -f "$o" ] || die "compile failed (see above)"; done
LIBS=""; [ "$OS" = Linux ] && LIBS="-lpthread"
$CC -o "$D/bin/fsck.erofs" $objs $LIBS
[ "$OS" = Android ] || "$D/bin/fsck.erofs" -V >&2 || true
touch "$STAMP"
echo "$D/bin/fsck.erofs"

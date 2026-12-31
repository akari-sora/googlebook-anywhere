#!/bin/bash
# Build rehost's ARM64 tawcroot runtime and standalone device test.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
TAWC="$ROOT/third_party/tawcroot"
NDK="${ANDROID_NDK_HOME:-$HOME/Library/Android/sdk/ndk/28.2.13676358}"
TOOLCHAIN="$NDK/toolchains/llvm/prebuilt/darwin-x86_64/bin"
CC="$TOOLCHAIN/aarch64-linux-android29-clang"
READELF="$TOOLCHAIN/llvm-readelf"
STRIP="$TOOLCHAIN/llvm-strip"
NM="$TOOLCHAIN/llvm-nm"
OBJDUMP="$TOOLCHAIN/llvm-objdump"
OUT="$ROOT/build/seccomp"
STAGE=""

while [ "$#" -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        --stage) STAGE="$2"; shift 2 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

[ -x "$CC" ] || { echo "missing NDK compiler: $CC" >&2; exit 1; }
rm -rf "$OUT"
mkdir -p "$OUT"

SOURCES=(
    src/sysv_sem.c src/sysv_shm.c src/proc_tcp.c src/namespace.c
    src/cgroup.c src/mounts.c src/uts.c src/netemu.c src/blocking.c
    src/ports.c src/main.c src/io.c src/strings.c src/filter.c
    src/filter_build.c src/handler.c src/dispatch.c src/rescue.c
    src/path.c src/path_scratch.c src/path_fold.c src/path_orchestrate.c
    src/path_resolve.c src/pathcache.c src/fdpath.c src/linkobjs.c
    src/fastpath.c src/stats.c src/proc_rewrite.c src/proc_shadow.c
    src/identity.c src/syscalls_fs.c src/syscalls_fd.c src/gamepad.c src/rhkbd.c
    src/binder.c src/owners.c src/linkstore.c src/dirent_filter.c
    src/syscalls_control.c src/chroot.c src/shm.c src/signal_shadow.c
    src/syscalls_socket.c src/vsock.c src/usercopy.c src/loader_elf.c src/loader_map.c
    src/loader_stack.c src/loader_io_prod.c src/loader_exec.c
    src/proctitle.c src/exec_state.c src/exec_handler.c
    src/syscalls_exec.c src/supervisor.c src/rehost.c src/tune.c src/vfork.c
)
ASSEMBLY=(
    src/arch/aarch64_stub.S
    src/arch/aarch64_loader_jump.S
    src/arch/aarch64_fastpath.S
)
CFLAGS=(
    -O2 -fno-strict-aliasing -fno-stack-protector -fvisibility=hidden
    -fno-exceptions -fno-asynchronous-unwind-tables -ffreestanding
    -Wall -Wextra -Werror -Wframe-larger-than=1024 -mno-outline-atomics
    -DTAWCROOT_EXTERNAL_BINDER=1 -I"$TAWC/include"
    -ffile-prefix-map="$ROOT/="
)
# Measurement builds only (e.g. TAWC_EXTRA_CFLAGS=-DTAWCROOT_STATS=1 --out build/seccomp-stats).
# A stats build keeps site rewriting off: rewritten sites skip the SIGSYS handler and would go uncounted.
STATS_BUILD=0
[ -z "${TAWC_EXTRA_CFLAGS:-}" ] || CFLAGS+=($TAWC_EXTRA_CFLAGS)
case "${TAWC_EXTRA_CFLAGS:-}" in *TAWCROOT_STATS*) STATS_BUILD=1 ;; esac
# TAWC_STATS_FASTPATH=1: keep rewriting in a stats build, so the counters show only what still traps.
[ "${TAWC_STATS_FASTPATH:-0}" = 0 ] || STATS_BUILD=0
LDFLAGS=(
    -static -nostdlib -nostartfiles -Wl,--build-id=none
    -Wl,-z,noexecstack -Wl,-z,relro -Wl,--image-base=0x2000000000
)

# The raw-syscall stub starts a page of its own (rehost.c tawcroot_svc_page_setup replaces that page), and besides it
# the library has only the svc of _start (exit_group) and of the unused sigreturn trampoline.
check_svc_page() {
    "$NM" "$1" | awk -v f="$1" '
        function hex(s,  i, v) { for (i = 1; i <= length(s); i++) v = v * 16 + index("0123456789abcdef", substr(s, i, 1)) - 1; return v }
        $3 ~ /^tawcroot_(svc_page|svc_page_end|raw_syscall|raw_syscall_insn|raw_syscall_ret)$/ { a[$3] = hex($1); n++ }
        { if ($2 ~ /[tT]/ && $3 !~ /^\$/ && $3 !~ /^tawcroot_(svc_page|raw_syscall)/) other[hex($1)] = $3 }
        END {
            p = a["tawcroot_svc_page"]
            if (n != 5 || p % 16384 || a["tawcroot_raw_syscall"] != p || a["tawcroot_svc_page_end"] - p > 4096 ||
                a["tawcroot_raw_syscall_ret"] != a["tawcroot_raw_syscall_insn"] + 4) bad = "layout"
            for (o in other) if (o + 0 >= p && o + 0 < p + 16384) bad = other[o]
            if (bad) { print f ": the syscall stub does not have its page to itself (" bad ")" > "/dev/stderr"; exit 1 }
        }'
    local n
    n=$("$OBJDUMP" -d --no-show-raw-insn "$1" | grep -cE '[[:space:]]svc[[:space:]]')
    [ "$n" = "$2" ] || { echo "$1: $n svc instructions, expected $2" >&2; exit 1; }
}

build_runtime() {
    local name="$1" fastpath="$2"
    local objdir="$OUT/obj-$name"
    local objects=() source object type entry interp
    mkdir -p "$objdir"
    for source in "${SOURCES[@]}" "${ASSEMBLY[@]}"; do
        object="$objdir/$(basename "$source").o"
        [ "$STATS_BUILD" = 0 ] || fastpath=0
        "$CC" "${CFLAGS[@]}" -DTAWCROOT_FASTPATH="$fastpath" \
            -c "$TAWC/$source" -o "$object"
        objects+=("$object")
    done
    "$CC" "${LDFLAGS[@]}" "${objects[@]}" -o "$OUT/$name"
    check_svc_page "$OUT/$name" 3
    "$STRIP" "$OUT/$name"
    type=$("$READELF" -h "$OUT/$name" | awk '/Type:/ {print $2}')
    entry=$("$READELF" -h "$OUT/$name" | awk '/Entry point address:/ {print $4}')
    interp=$("$READELF" -l "$OUT/$name" | awk '/INTERP/ {print "yes"; exit}')
    [ "$type" = EXEC ] || { echo "$name: expected ET_EXEC, got $type" >&2; exit 1; }
    [ -z "$interp" ] || { echo "$name: unexpected PT_INTERP" >&2; exit 1; }
    echo "$name: ET_EXEC entry=$entry no-PT_INTERP size=$(wc -c < "$OUT/$name")"
}

build_slot_runtime() {
    local name="$1"
    local objdir="$OUT/obj-$name"
    local objects=() source object type interp needed
    local slot_sources=("${SOURCES[@]}" src/slot_inproc.c)
    mkdir -p "$objdir"
    for source in "${slot_sources[@]}" "${ASSEMBLY[@]}"; do
        object="$objdir/$(basename "$source").o"
        # Site rewriting is compiled in but off until the `fastpath` tune switch (tune.h).
        "$CC" "${CFLAGS[@]}" -fPIC -DTAWCROOT_FASTPATH=$((1 - STATS_BUILD)) -DTAWCROOT_SLOT_INPROC=1 \
            -c "$TAWC/$source" -o "$object"
        objects+=("$object")
    done
    "$CC" -shared -nostdlib -nostartfiles -Wl,-Bsymbolic -Wl,--build-id=none \
        -Wl,-z,noexecstack -Wl,-z,relro -Wl,--no-undefined \
        "${objects[@]}" -o "$OUT/$name"
    check_svc_page "$OUT/$name" 2
    "$STRIP" --strip-unneeded "$OUT/$name"
    type=$("$READELF" -h "$OUT/$name" | awk '/Type:/ {print $2}')
    interp=$("$READELF" -l "$OUT/$name" | awk '/INTERP/ {print "yes"; exit}')
    needed=$("$READELF" -d "$OUT/$name" | awk '/NEEDED/ {print; exit}')
    [ "$type" = DYN ] || { echo "$name: expected ET_DYN, got $type" >&2; exit 1; }
    [ -z "$interp" ] || { echo "$name: unexpected PT_INTERP" >&2; exit 1; }
    [ -z "$needed" ] || { echo "$name: unexpected DT_NEEDED: $needed" >&2; exit 1; }
    "$READELF" --dyn-syms "$OUT/$name" | grep -q ' tawcroot_slot_enter$' || {
        echo "$name: missing exported tawcroot_slot_enter" >&2; exit 1; }
    echo "$name: ET_DYN no-PT_INTERP no-NEEDED size=$(wc -c < "$OUT/$name")"
}

build_runtime libtawcroot.so 1
build_runtime libtawcroot-sigsys.so 0
build_slot_runtime libtawcroot_slot.so

"$CC" -std=gnu11 -O2 -g -Wall -Wextra -Werror -pthread \
    -ffile-prefix-map="$ROOT/=" \
    "$ROOT/tools/seccomp/rhsec_test.c" "$ROOT/tools/seccomp/rhsec_probe.S" \
    -o "$OUT/rhsec-test"
"$STRIP" "$OUT/rhsec-test"

if [ -n "$STAGE" ]; then
    mkdir -p "$STAGE"
    cp "$OUT/libtawcroot.so" "$STAGE/libtawcroot.so"
    cp "$OUT/libtawcroot_slot.so" "$STAGE/libtawcroot_slot.so"
fi

sha256sum "$OUT/libtawcroot.so" "$OUT/libtawcroot-sigsys.so" "$OUT/libtawcroot_slot.so" "$OUT/rhsec-test"

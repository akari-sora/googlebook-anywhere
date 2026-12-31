#!/bin/sh
# The in-process slot runtime's signal demux, without the app: build it with
# the host gcc, enter it as a slot does (tools/perf-syscall/slothost.c) and
# run guest programs behind it. aarch64 Linux only.
#   sigmask: handler masks, natively (reference), with the `sigmask` switch
#            off and on. Exit status: reference and switch-on pass.
#   regs:    the register storm (../regs_storm) behind the demux.
set -e
here=$(cd "$(dirname "$0")" && pwd)
src=$(cd "$here/../../.." && pwd)
host=$src/../../tools/perf-syscall/slothost.c
[ "$(uname -s)-$(uname -m)" = Linux-aarch64 ] || { echo "skip: needs aarch64 Linux"; exit 0; }
out=$(mktemp -d)
echo "build in $out"
flags="-O2 -fno-strict-aliasing -fno-stack-protector -fvisibility=hidden -fno-exceptions
	-fno-asynchronous-unwind-tables -ffreestanding -mno-outline-atomics -Wall -D_GNU_SOURCE
	-DTAWCROOT_EXTERNAL_BINDER=1 -DTAWCROOT_SLOT_INPROC=1 -fPIC -I$src/include"
gcc $flags -shared -nostdlib -nostartfiles -Wl,-Bsymbolic -Wl,--build-id=none -Wl,-z,noexecstack \
	"$src"/src/*.c "$src"/src/arch/aarch64*.S -o "$out/slot.so" -lgcc
gcc -O2 -Wall "$host" -o "$out/slothost" -ldl
mkdir -p "$out/fs/tag"
echo x >"$out/fs/tag/file"
gcc -O2 -static -Wall "$here/sigmask.c" -o "$out/fs/sigmask"
gcc -O2 -static -Wall -pthread "$here/../regs_storm/regs.c" "$here/../regs_storm/call.S" -o "$out/fs/regs" -lrt

# slot NAME "TUNE LINES" /EXE ARGS... : output in $out/NAME
slot() {
	name=$1; printf '%s\n' "$2" >"$out/store-$name-tune"; shift 2
	timeout 900 "$out/slothost" "$out/slot.so" "$out/fs" "$out/store-$name" "$@" >"$out/$name" 2>&1 || echo "exit $?" >>"$out/$name"
	echo "== $name"; cat "$out/$name"
}
pass() { grep -q '^RESULT fails=0$' "$out/$1"; }

echo "== linux"; "$out/fs/sigmask" >"$out/linux" || true; cat "$out/linux"
slot mask-off "" /sigmask
slot mask-on tawc.sigmask=1 /sigmask
slot regs "" /regs "${1:-600000}"
slot regs-on "$(printf 'tawc.sigmask=1\ntawc.fastpath=1')" /regs "${1:-600000}"

rc=0
pass linux || { echo "FAIL: reference"; rc=1; }
pass mask-on || { echo "FAIL: switch on"; rc=1; }
grep -q '^RESULT fails=[1-9]' "$out/mask-off" || { echo "FAIL: switch off shows no gap, the test tests nothing"; rc=1; }
for r in regs regs-on; do
	for want in '^RESULT total_diffs=0$' '^planted-control seen=2/2$' ' SIGALRM=[1-9]' ' nested=[1-9]' ' at_call=[1-9]'; do
		grep -q -e "$want" "$out/$r" || { echo "FAIL: $r: not in output: $want"; rc=1; }
	done
done
grep -q 'PATCHED (fast path)' "$out/regs-on" || { echo "FAIL: regs-on: fast stub not used"; rc=1; }
[ $rc = 0 ] && echo PASS
exit $rc

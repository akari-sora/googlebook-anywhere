#!/bin/sh
# Build tawcroot and the register test with the host gcc, then run it
# (aarch64 Linux only). Usage: run.sh [iterations]
set -e
here=$(cd "$(dirname "$0")" && pwd)
src=$(cd "$here/../../.." && pwd)
[ "$(uname -s)-$(uname -m)" = Linux-aarch64 ] || { echo "skip: needs aarch64 Linux"; exit 0; }
out=$(mktemp -d)
mkdir -p "$out/fs/tag"
echo x >"$out/fs/tag/file"
gcc -O2 -fno-strict-aliasing -fno-stack-protector -fvisibility=hidden -fno-exceptions \
	-fno-asynchronous-unwind-tables -ffreestanding -mno-outline-atomics -Wall -D_GNU_SOURCE \
	-I"$src/include" -static -nostdlib -nostartfiles -Wl,--build-id=none -Wl,-z,noexecstack \
	-fuse-ld=bfd -Wl,-Ttext-segment=0x10000000 \
	"$src"/src/*.c "$src"/src/arch/aarch64*.S -o "$out/tawcroot" -lgcc
gcc -O2 -static -Wall -pthread "$here/regs.c" "$here/call.S" -o "$out/fs/regs" -lrt
echo "build in $out"
# Under timeout for two reasons: a hang must end, and tawcroot exits 0 at once
# when its parent is process 1 (orphan check in src/main.c), which a script
# that is a container's first process would be. That exit would look like a
# pass, so the verdict comes from the output, never from the exit status alone.
rc=0
timeout 900 "$out/tawcroot" -r "$out/fs" -- /regs "${1:-600000}" >"$out/result" 2>&1 || rc=$?
cat "$out/result"
for want in '^RESULT total_diffs=0$' '^planted-control seen=2/2$' 'PATCHED (fast path)' \
	'svc (SIGSYS path)' ' SIGQUIT=[1-9]' ' SIGALRM=[1-9]' ' nested=[1-9]' ' at_call=[1-9]'; do
	grep -q -e "$want" "$out/result" || { echo "FAIL: not in output: $want"; exit 1; }
done
[ "$rc" = 0 ] || { echo "FAIL: exit $rc"; exit 1; }
grep -q ' bad_ret=[1-9]' "$out/result" && { echo "FAIL: wrong return value"; exit 1; }
echo PASS

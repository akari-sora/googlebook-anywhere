#!/bin/bash
# Same workload for rehost-native Debian and Kernarium's Terminal VM. Uses only
# what the stock Terminal image ships (bash, coreutils, python3, xz, tar, gzip);
# gcc runs only if installed. Prints "bench <name> <seconds>" lines.
# usage: bash rterm-bench.sh [reps]
set -u
R=${1:-3}
W=${RB_DIR:-$HOME}/rterm-bench.$$   # not /tmp: tmpfs in a systemd VM, flash here
mkdir -p "$W" && cd "$W" || exit 1
now() { date +%s.%N; }
t() { local n=$1; shift; local a b rc; for i in $(seq "$R"); do a=$(now); "$@" >/dev/null 2>&1; rc=$?; b=$(now);
      echo "bench $n $(python3 -c "print(round($b-$a,3))") rc=$rc"; done; }
echo "info kernel $(uname -r) arch $(uname -m) nproc $(nproc) python $(python3 -V 2>&1 | cut -d' ' -f2) dir $W fs $(stat -f -c %T "$W" 2>/dev/null)"
PY=$(python3 -c 'import sys,sysconfig;print(sysconfig.get_paths()["stdlib"])')
cp -r "$PY" "$W/pystd" 2>/dev/null; find "$W/pystd" -name __pycache__ -prune -exec rm -rf {} + 2>/dev/null
pycpu() { python3 -c 'n=0
for i in range(10000000): n += i*i % 7
print(n)'; }
compileall() { find "$W/pystd" -name __pycache__ -prune -exec rm -rf {} + ; python3 -m compileall -f -q -j1 "$W/pystd"; }
forkexec() { for i in $(seq 1000); do /bin/true; done; }
smallfiles() { rm -rf s; mkdir s; for i in $(seq 2000); do echo "$i" > s/f$i; done; tar cf - s | gzip -1 | wc -c; }
xzpack() { tar cf - -C "$W" pystd 2>/dev/null | xz -T1 -6 | wc -c; }
seqio() { dd if=/dev/zero of=big bs=1M count=256 conv=fsync status=none; cat big > /dev/null; rm -f big; }
t pycpu_10M pycpu
t py_compileall compileall
t fork_exec_1000 forkexec
t smallfiles_2000 smallfiles
t xz_tar xzpack
t seq_write_read_256m seqio
if command -v gcc >/dev/null; then
    python3 - <<'PY' > gen.c
print("#include <stdio.h>")
for i in range(1500):
    print(f"static int f{i}(int x){{int s=0;for(int j=0;j<x;j++)s+=j*{i}%7;return s;}}")
print("int main(void){long s=0;")
for i in range(1500): print(f"s+=f{i}({i});")
print('printf("%ld\\n",s);return 0;}')
PY
    t gcc_O2_1500fn gcc -O2 -o gen gen.c
fi
cd / && rm -rf "$W"

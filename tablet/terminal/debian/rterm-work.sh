#!/bin/bash
# Short real workload in the original Terminal's Debian session (rehost). The round's terminal_work gate
# (tab_s9_run.py round --terminal-work) pushes this file as /usr/local/bin/rtw and types `rtw <budget_s>`.
# One line per step goes to /var/tmp/rt-work.txt as soon as the step ends; the host reads that file as
# files/term/deb/root/var/tmp/rt-work.txt (the tree's / is rehostboot's files/term/deb/root), so no OCR. The last
# line is "done ...": a run that was cut short shows the step it stopped in.
# Only what the stock Terminal image ships (bash, coreutils, findutils, util-linux, python3); the C steps run only when
# gcc is installed (this gate never uses the network). pycpu_10M, fork_exec_1000, smallfiles_2000 and
# seq_write_read_256m are rterm-bench.sh's bodies, so their numbers compare with its earlier runs.
#   rtw [budget_s]   default 45: a step that would start after the budget is listed as "skip NAME reason=budget"
# Lines:  info k=v ...   step NAME s=SECONDS rc=RC [k=v ...]   skip NAME reason=R   killed step=NAME   done k=v ...
set -u
B=${1:-${RTW_BUDGET:-45}}
R=${RTW_OUT:-/var/tmp/rt-work.txt}
W=${RTW_DIR:-/var/tmp/rt-work.d}   # flash, as the result file; removed on exit
export W
T0=${EPOCHREALTIME/./}
rm -rf "$W"; mkdir -p "$W" || exit 1
: > "$R" || exit 1
cd "$W" || exit 1
line() { echo "$*" >> "$R"; echo "rtw: $*"; }
secs() { local d=$1; printf -v S '%d.%03d' $((d / 1000000)) $((d % 1000000 / 1000)); }
cur=start tp=
finish() { [ -n "$tp" ] && kill -TERM -- "-$tp" 2>/dev/null; cd /; rm -rf "$W"; }
trap 'line "killed step=$cur"; finish; trap - EXIT; exit 143' TERM INT HUP
trap finish EXIT

# step NAME TIMEOUT_S FUNCTION: runs the exported function in a child bash under timeout (own process group, so the
# trap above can end a whole step); the function may append "k=v" lines to $W/extra.
step() {
    local n=$1 to=$2 fn=$3 a b rc now
    now=${EPOCHREALTIME/./}
    if (( (now - T0) / 1000000 >= B )); then line "skip $n reason=budget"; return; fi
    cur=$n; : > "$W/extra"
    a=${EPOCHREALTIME/./}
    timeout -k 2 "$to" bash -c "$fn" > "$W/out.$n" 2>&1 &
    tp=$!; wait "$tp"; rc=$?; tp=
    b=${EPOCHREALTIME/./}
    secs $((b - a))
    line "step $n s=$S rc=$rc $(tr '\n' ' ' < "$W/extra")"
}

pycpu() { python3 -c 'n=0
for i in range(10000000): n += i*i % 7
print(n)'; }
# The same loop on every allowed CPU at once; each worker reports the CPU it ended on. The host divides
# procs * pycpu_10M by this step's time: the cores the session really gets.
pycpu_par() {
    local n; n=$(nproc)
    seq "$n" | xargs -P "$n" -I{} python3 -c 'n=0
for i in range(10000000): n += i*i % 7
print("cpu", open("/proc/self/stat").read().rsplit(")", 1)[1].split()[36])' > "$W/par.txt"
    echo "procs=$n ok=$(grep -c '^cpu' "$W/par.txt") cpus_used=$(awk '{print $2}' "$W/par.txt" | sort -n | uniq | paste -sd, -)" >> "$W/extra"
}
# A tree of real Python sources (the stdlib, minus test suites) copied, then byte-compiled (rterm-bench.sh's
# py_compileall: one worker, -f).
stdlib_copy() {
    local py; py=$(python3 -c 'import sysconfig; print(sysconfig.get_paths()["stdlib"])')
    mkdir -p "$W/pystd" && tar cf - -C "$py" --exclude=test --exclude=tests --exclude=idle_test --exclude=__pycache__ \
        --exclude=site-packages --exclude=dist-packages . | tar xf - -C "$W/pystd"
    echo "files=$(find "$W/pystd" -type f | wc -l) kib=$(du -sk "$W/pystd" | cut -f1)" >> "$W/extra"
}
py_compileall() {
    python3 -m compileall -f -q -j1 "$W/pystd" > /dev/null; local rc=$? n
    n=$(find "$W/pystd" -name '*.pyc' | wc -l); echo "pyc=$n" >> "$W/extra"
    [ "$rc" = 0 ] && [ "$n" -gt 0 ]
}
# Python multiprocessing (ProcessPoolExecutor, Pool, Lock, Queue: compileall -j0, pytest -n, ...) needs POSIX named
# semaphores (glibc sem_open: a file in /dev/shm, then link()).
py_mp_pool() {
    python3 - >> "$W/extra" <<'PY'
import os, sys
try:
    from concurrent.futures import ProcessPoolExecutor
    def work(k):
        n = 0
        for i in range(2_000_000): n += (i ^ k) % 7
        return n
    w = os.cpu_count() or 1
    with ProcessPoolExecutor(w) as ex:
        r = list(ex.map(work, range(2 * w)))
    print(f"workers={w} tasks={len(r)}")
except Exception as e:
    print(f"err={type(e).__name__}:{getattr(e, 'errno', '')}")
    sys.exit(1)
PY
}
forkexec() { for i in $(seq 1000); do /bin/true; done; }
smallfiles() { rm -rf s; mkdir s; for i in $(seq 2000); do echo "$i" > s/f$i; done; tar cf - s | gzip -1 | wc -c; }
seqio() { dd if=/dev/zero of=big bs=1M count=256 conv=fsync status=none; cat big > /dev/null; rm -f big; }
# Phantom-process check: 96 jobs alive at once (a subshell and its sleep each, ~190 processes) for 3 s. A sampler
# counts this step's live processes (its process group: timeout made one); every job that lives leaves a marker.
storm() {
    local n=96 i
    mkdir -p "$W/ph"
    for i in $(seq "$n"); do ( sleep 3; : > "$W/ph/$i" ) & done
    python3 - >> "$W/extra" <<'PY'
import os, time
pg, me, peak, t = os.getpgrp(), os.getpid(), 0, time.time()
while time.time() - t < 2.0:
    c = 0
    for p in os.listdir("/proc"):
        if p.isdigit() and int(p) != me:
            try:
                if int(open(f"/proc/{p}/stat").read().rsplit(")", 1)[1].split()[2]) == pg:
                    c += 1
            except (OSError, ValueError, IndexError):
                pass
    peak = max(peak, c)
    time.sleep(0.2)
print(f"peak_live={peak}")
PY
    wait
    echo "started=$n finished=$(ls "$W/ph" | wc -l)" >> "$W/extra"
}
# C: one big file at -O2 (rterm-bench.sh's gcc_O2_1500fn), then 64 small units built in parallel and the program run.
gen_c() {
    python3 - <<'PY' > gen.c
print("#include <stdio.h>")
for i in range(1500):
    print(f"static int f{i}(int x){{int s=0;for(int j=0;j<x;j++)s+=j*{i}%7;return s;}}")
print("int main(void){long s=0;")
for i in range(1500): print(f"s+=f{i}({i});")
print('printf("%ld\\n",s);return 0;}')
PY
}
gcc_one() { gen_c && gcc -O2 -o gen gen.c && echo "ran=$(./gen | wc -c)" >> "$W/extra"; }
cc_par() {
    mkdir -p cc && cd cc || return 1
    python3 - <<'PY'
for u in range(64):
    with open(f"u{u}.c", "w") as f:
        f.write(f"int u{u}(int x){{int s=0;for(int j=0;j<x;j++)s+=(j^{u})%13;return s;}}\n" * 1 +
                "".join(f"static int h{u}_{k}(int x){{return x*{k}+{u};}}\n" for k in range(200)) +
                f"int v{u}(void){{return " + "+".join(f"h{u}_{k}({k})" for k in range(200)) + ";}\n")
with open("main.c", "w") as f:
    f.write("".join(f"int u{u}(int);int v{u}(void);" for u in range(64)) + "\n#include <stdio.h>\nint main(void){long s=0;" +
            "".join(f"s+=u{u}({u})+v{u}();" for u in range(64)) + 'printf("%ld\\n",s);return 0;}\n')
PY
    local n tool; n=$(nproc)
    if command -v make > /dev/null; then
        tool=make
        { printf 'OBJ := $(patsubst %%.c,%%.o,$(wildcard *.c))\nprog: $(OBJ)\n\tgcc -o $@ $^\n%%.o: %%.c\n\tgcc -O2 -c $<\n'; } > Makefile
        make -s -j"$n" prog
    else
        tool=xargs
        ls *.c | xargs -P "$n" -n1 gcc -O2 -c && gcc -o prog *.o
    fi
    echo "tool=$tool jobs=$n units=65 ran=$(./prog | wc -c)" >> "$W/extra"
}
export -f pycpu pycpu_par stdlib_copy py_compileall py_mp_pool forkexec smallfiles seqio storm gen_c gcc_one cc_par

ca=$(sed -n 's/^Cpus_allowed_list:[[:space:]]*//p' /proc/self/status)
mask=$(taskset -p $$ 2>/dev/null | sed 's/.*: //')
fmax=$(for f in /sys/devices/system/cpu/cpu[0-9]*/cpufreq/cpuinfo_max_freq; do c=${f#*/cpu/cpu}; echo "${c%%/*}:$(($(cat "$f") / 1000))"; done 2>/dev/null | paste -sd, -)
gccv=$(gcc -dumpfullversion 2>/dev/null || echo absent)
line "info start_epoch=$EPOCHREALTIME pid=$$ pgid=$(cut -d' ' -f5 /proc/$$/stat) user=$(id -un) arch=$(uname -m)" \
     "kernel=$(uname -r) nproc=$(nproc) cpus_allowed=$ca affinity_mask=${mask:-?} cpu_max_mhz=${fmax:-?}" \
     "python=$(python3 -c 'import platform; print(platform.python_version())') gcc=$gccv" \
     "make=$(command -v make > /dev/null && echo present || echo absent) debian=$(cat /etc/debian_version)" \
     "uid_procs=$(ls -d /proc/[0-9]* | wc -l) budget_s=$B"

step pycpu_10M 15 pycpu
step pycpu_par 15 pycpu_par
step stdlib_copy 20 stdlib_copy
step py_compileall 25 py_compileall
step py_mp_pool 15 py_mp_pool
step fork_exec_1000 15 forkexec
step smallfiles_2000 10 smallfiles
step seq_write_read_256m 15 seqio
step proc_storm_96 15 storm
if [ "$gccv" != absent ]; then
    step gcc_O2_1500fn 20 gcc_one
    step cc_par_64 25 cc_par
else
    line "skip gcc_O2_1500fn reason=no_gcc"
    line "skip cc_par_64 reason=no_gcc"
fi
cur=done
secs $((${EPOCHREALTIME/./} - T0))
line "done total_s=$S end_epoch=$EPOCHREALTIME"

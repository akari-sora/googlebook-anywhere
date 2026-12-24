#!/bin/bash
# usage: launcher-start.sh ADB-SERIAL [N]
# Launcher start time with the app code that is precompiled in the image (A) and without it (B), in the order A B B A,
# N starts per block (default 10). Stopping the launcher makes Android start it again at once; the time is Android's own
# "Displayed" line. Before: unlock the screen, finish the first setup. The app's compile state is reset at the end.
s=${1:?usage: launcher-start.sh ADB-SERIAL [N]}
n=${2:-10}
p=com.google.android.apps.nexuslauncher
out=launcher-start.$(date +%Y%m%d-%H%M%S).txt

S() { adb -s "$s" shell "$@" < /dev/null | tr -d '\r'; }
state() { S dumpsys package dexopt | grep -A3 "\[$p\]" | grep -oE 'status=[a-z-]+\] \[reason=[a-z-]+' | head -1; }
displayed() { S logcat -d -s ActivityTaskManager:I | grep "Displayed $p" | tail -1; }

block() { # NAME: N starts
    local l t
    echo "$1: $(state)"
    for _ in $(seq "$n"); do
        S logcat -c
        S am force-stop --user "$u" "$p"
        for _ in $(seq 40); do
            sleep 1
            l=$(displayed)
            [ -z "$l" ] || break
        done
        t=$(sed -nE 's/^[^+]*\+(([0-9]+)s)?([0-9]+)ms.*/\2 \3/p' <<< "$l" | awk '{print (NF == 2 ? $1 * 1000 + $2 : $1)}')
        echo "$1 ${t:-none}" | tee -a "$out"
        sleep 3
    done
}

u=$(S am get-current-user)
echo "Google build $(S getprop ro.build.version.incremental), project release $(S getprop ro.boot.gbos_release)"
S input keyevent HOME
sleep 5
S dumpsys activity activities | grep -q "topResumedActivity.*$p" ||
    { echo "the launcher is not in front: unlock the screen, finish the first setup, press Home"; exit 1; }
trap 'S cmd package compile --reset "$p" > /dev/null' EXIT
for b in A B B A; do
    if [ "$b" = A ]; then S cmd package compile --reset "$p"; else S cmd package compile -m verify -f "$p"; fi > /dev/null
    block "$b"
done
for b in A B; do
    awk -v b="$b" '$1 == b && $2 != "none" {print $2}' "$out" | sort -n |
        awk -v b="$b" '{v[NR] = $1} END {if (NR) print b ": " NR " starts, median " v[int((NR + 1) / 2)] " ms, " v[1] " to " v[NR]; else print b ": no start seen"}'
done

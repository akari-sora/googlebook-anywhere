#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 Aditya Salunkhe
# Android's boot progress on the kernel log (hvc0), for the host's timeline:
# boot events, crashes, errors and a status line every second until the
# home screen is up ("unkwatch: home screen"), then every 2 minutes.
# Started by zz-gbos.rc at post-fs-data.

k=/dev/kmsg
say() { echo "unkwatch: $*" > $k; }
lines() { while IFS= read -r l; do say "$1 $l"; done; }
say start
# logd may not answer yet: each logcat is restarted when it ends.
again() { while :; do "$@"; sleep 5; done; }
again logcat -b events -v monotonic -s boot_progress_start boot_progress_preload_start \
    boot_progress_preload_end boot_progress_system_run boot_progress_pms_start boot_progress_pms_ready \
    boot_progress_ams_ready boot_progress_enable_screen sf_stop_bootanim wm_boot_animation_done \
    am_crash am_anr uc_finish_user_unlocked uc_finish_user_unlocked_completed ssm_user_unlocked \
    2>&1 | lines ev &
again logcat -b crash -v monotonic 2>&1 | lines crash &
again logcat -b main,system -v monotonic '*:E' 2>&1 | lines err &
again logcat -b main,system -v monotonic -s ActivityTaskManager:I Watchdog:W GRALLOC-GBM:E AllocatorHal:E MESA:W libEGL:E 2>&1 | lines log &
home=
booted=
n=0
while :; do
    b=$(getprop sys.boot_completed)
    say "z=$(getprop init.svc.zygote) sf=$(getprop init.svc.surfaceflinger) boot=$b ce0=$(getprop sys.user.0.ce_available) anim=$(getprop init.svc.bootanim)"
    if [ "$b" = 1 ] && [ -z "$booted" ]; then
        booted=1
        grep -E 'MemTotal|MemFree|MemAvailable' /proc/meminfo | lines mem
    fi
    if [ "$b" = 1 ] && [ -z "$home" ]; then
        r=$(dumpsys activity activities | grep -m1 -E 'topResumedActivity|ResumedActivity')
        say "top $r"
        case "$r" in
        *auncher*)
            home=1
            say "home screen"
            dumpsys user | grep -m3 -E 'State:' | lines user
            grep -E 'MemTotal|MemFree|MemAvailable' /proc/meminfo | lines mem
            ;;
        esac
    fi
    n=$((n + 1))
    if [ -n "$home" ]; then sleep 120; else sleep 1; fi
done

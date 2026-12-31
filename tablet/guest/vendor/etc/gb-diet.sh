#!/system/bin/sh
# Googlebook Anywhere guest diet helper. Text only; not run by this packet.
# The guest starts `desktop` at each start, and pkgs, pkgs-revert, defer-end, suw and setup when their switch is on. It does NOT run
# these three: rhinit skips the service rhdiet_early, because guest.sh writes no allow line for it, and nothing calls the other two.
#   gb-diet.sh props   meant for the time before zygote starts (Kernarium: post-fs-data; rehost: override.prop.add instead)
#   gb-diet.sh early   meant to start with zygote and to write its limits for cached processes before boot_completed. As it does not
#                      run, none of them is set: explain no measured value with them
#   gb-diet.sh late    meant for sys.boot_completed=1: deferral of background work
#   gb-diet.sh pkgs    ro.rh.diet=1|2: disable / stop the background packages the desktop does not need (see below);
#                      switch off: undo the ledger. pkgs-revert: the same undo for the round's diet_revert gate, run by
#                      rhinit as service rhdiet_revert (ctl.start); pkgs-restore: that undo in the guest shell (fallback)
#   gb-diet.sh suw     ro.rh.suw_repair=1: finish a setup that was cut short, or no boot completes any more
# Every value is a device_config / settings / property key; undo lines are at the bottom.
# Packages started in the first minutes after boot and login (broker spawns in s1, s6, s7 round 2; process names
# mapped to their packages), for ro.rh.dexopt.pkgs=boot below.
BOOT_PKGS="com.android.chrome com.android.vending com.google.android.as com.google.android.gms
com.google.android.googlequicksearchbox com.qti.diagservices com.google.android.as.oss
com.google.android.permissioncontroller com.google.android.ext.services com.qualcomm.qti.services.systemhelper
com.google.android.inputmethod.latin com.google.android.apps.restore com.google.android.rkpdapp com.android.dynsystem
com.google.android.apps.wellbeing com.google.android.apps.photos com.android.settings com.android.devicelockcontroller
com.google.android.desktop.alai com.android.systemui com.google.android.providers.media.module
com.google.android.contacts com.android.phone com.google.android.photopicker com.google.android.partnersetup
com.google.android.healthconnect.controller com.google.android.desktop.repairmode
com.google.android.apps.nexuslauncher com.android.managedprovisioning com.android.keychain com.google.android.tts
com.google.android.snapshotservice com.google.android.settings.intelligence
com.google.android.ondevicepersonalization.services com.google.android.federatedcompute com.google.android.desktop.tips
com.google.android.desktop.gpointer.app com.google.android.desktop.feedback com.google.android.configupdater
com.google.android.apps.wallpaper com.google.android.apps.recorder com.google.android.apps.docs
com.google.android.apps.aiwallpapers com.android.shell com.android.providers.calendar com.android.devicediagnostics
com.google.android.setupwizard com.google.android.packageinstaller com.google.android.desktop.setupwizard
com.google.android.webview com.google.android.keep com.google.android.deskclock com.google.android.calendar
com.google.android.apps.setupwizard.searchselector com.google.android.apps.messaging com.google.ambient.streaming
com.android.se com.android.providers.partnerbookmarks com.android.printspooler com.google.android.networkstack
com.android.localtransport com.google.android.nfc com.google.android.factory.postmanufacturing
com.google.android.documentsui com.google.android.desktop.prewarm com.google.android.desktop.identity.login
com.google.android.desktop.growth com.google.android.adservices.api com.android.virtualization.terminal
com.android.traceur com.android.nfc com.android.externalstorage com.google.android.desktop.fauresetpreferences
com.google.android.avatarpicker com.google.android.apps.bard com.google.android.aicore com.android.providers.contacts
com.android.providers.media com.google.android.cellbroadcastreceiver"
# The guest's own limit for cached programs. Seen in starts on an emulator: with the limit at 6 no cached program ended in a minute, and
# with the key KEEP_KEY (Android's own value: 600000 ms after an unlock) at 0 beside it 14 ended in a second. And in most starts the limit
# that this script writes is gone again about a minute after the desktop; Android's own of 1024 counts then. Who takes it is not known.
# switch ro.rh.cached_limit=1: the limit is kept and works from the desktop on: written again when it is gone, and Android's 600 s are
# set to 0. The memory bridge does the same, but only while the tablet is short of memory. Both are off by default.
# The key lies on the disk and outlives a start. So a mark stands in KEEP_MARK before it is written, and every start with both switches
# off takes the key away again, once, by that mark, and only when it still says 0: another number is somebody else's and stays.
# While the switch is on, a value that somebody else has put there is replaced by 0 and is not put back later.
# keep_back stays in this script for good, also when the switch itself is gone one day: a disk can still carry the mark.
KEEP_KEY=no_kill_cached_processes_post_boot_completed_duration_millis
KEEP_MARK=/data/rh/cached-keep.set
CACHED_LOG=/data/rh/log/cached-limit.log
am_key() { cmd device_config get activity_manager "$1" 2>/dev/null </dev/null | tail -n 1; }
am_note() { echo "$(cut -d' ' -f1 /proc/uptime) $*" >> "$CACHED_LOG"; }
keep_back() {
    [ -e "$KEEP_MARK" ] || return 0
    now=$(am_key "$KEEP_KEY")
    if [ "$now" = 0 ]; then
        cmd device_config delete activity_manager "$KEEP_KEY" >/dev/null 2>&1 </dev/null
        now=$(am_key "$KEEP_KEY")
    fi
    case "$now" in
        ''|0) am_note "Android's 600 s are NOT back: ${now:-no answer}" ;;
        *) rm -f "$KEEP_MARK"; am_note "our 0 is gone, the key says: $now" ;;
    esac
}
# cached_hold LIMIT 1|0: the limit is LIMIT, and with 1 Android's 600 s are 0, with 0 they are Android's own. Writes only what is not so
cached_hold() {
    now=$(am_key max_cached_processes)
    if [ "$now" != "$1" ]; then
        cmd device_config put activity_manager max_cached_processes "$1" >/dev/null 2>&1 </dev/null
        am_note "limit was $now, written $1"
    fi
    if [ "$2" = 1 ]; then
        now=$(am_key "$KEEP_KEY")
        if [ "$now" != 0 ]; then
            if true > "$KEEP_MARK"; then
                cmd device_config put activity_manager "$KEEP_KEY" 0 >/dev/null 2>&1 </dev/null
                am_note "600 s were $now, written 0"
            else
                am_note "no mark, so the 600 s stay: $now"
            fi
        fi
    else
        keep_back
    fi
}
# every 5 s in the first 3 minutes, then once a minute
cached_limit_loop() {
    n=0
    while :; do
        cached_hold "$1" 1
        n=$((n + 1))
        [ "$n" -lt 36 ] && sleep 5 || sleep 60
    done
}
# Programs that ended together Android starts again one behind the other: 10 s apart, and with 10, 20 or 30 s more while its memory is
# moderate, low or critical. A new guest loses four at once when Google renews Play services; the keyboard was the last and away for 20 s.
# switch ro.rh.svc_restart_ms=N (1 to 9999): N ms apart, and SVC_STEPS more by memory level, so the brake stays and is smaller. Android's
# rule for a program that ends again and again (four times the last wait) stays too, but it begins from the smaller wait.
# N goes into Android's list SVC_LIST in the settings, beside what stands there, and stays on the disk. The steps are a key that can be taken
# away while the guest runs, as the limit above, so svc_loop writes them again. What somebody else has set for either stays: the log says so.
# SVC_MARK says what is ours and is written first. By it a start with the switch off, or with another number, takes ours away again.
# svc_start and svc_back stay in this script for good, as keep_back.
SVC_LIST=activity_manager_constants
SVC_GAP=service_min_restart_time_between
SVC_MORE=extra_delay_svc_restart_mem_pressure
SVC_STEPS=0,1000,3000,5000
SVC_MARK=/data/rh/svc-restart.set
svc_note() { echo "svc_restart: $* uptime=$(cut -d' ' -f1 /proc/uptime)" >> "$LOG"; }
# svc_gap = what the list says for the gap, svc_rest = the list without it. An empty entry makes Android drop the whole list: none is kept
svc_read() {
    svc_gap=""
    svc_rest=""
    svc_l=$(cmd settings get global "$SVC_LIST" 2>/dev/null </dev/null) || return 1
    [ "$svc_l" != null ] || svc_l=""
    while [ -n "$svc_l" ]; do
        svc_e=${svc_l%%,*}
        case "$svc_l" in *,*) svc_l=${svc_l#*,} ;; *) svc_l="" ;; esac
        case "$svc_e" in
            *"$SVC_GAP"*) svc_gap=${svc_e#*=} ;;
            ?*) svc_rest="${svc_rest:+$svc_rest,}$svc_e" ;;
        esac
    done
}
svc_set() {
    if [ -n "$1" ]; then cmd settings put global "$SVC_LIST" "$1"; else cmd settings delete global "$SVC_LIST"; fi >/dev/null 2>&1 </dev/null
}
svc_back() {
    [ -e "$SVC_MARK" ] || return 0
    svc_was=""
    svc_old=""
    read -r svc_was svc_old < "$SVC_MARK"
    # a power cut can leave the mark empty: then it is what this script usually lays
    svc_was=${svc_was:-1000}
    svc_old=${svc_old:-$SVC_STEPS}
    svc_read && [ "$svc_gap" = "$svc_was" ] && svc_set "$svc_rest"
    [ "$(am_key "$SVC_MORE")" != "$svc_old" ] || cmd device_config delete activity_manager "$SVC_MORE" >/dev/null 2>&1 </dev/null
    svc_now=$(am_key "$SVC_MORE")
    if svc_read && [ "$svc_gap" != "$svc_was" ] && [ -n "$svc_now" ] && [ "$svc_now" != "$svc_old" ]; then
        rm -f "$SVC_MARK"
        svc_note "ours is gone, the list says: ${svc_gap:-nothing}, the steps: $svc_now"
    else
        svc_note "ours is NOT gone, the list says: ${svc_gap:-nothing}, the steps: ${svc_now:-no answer}"
        return 1
    fi
}
svc_hold() {
    svc_now=$(am_key "$SVC_MORE")
    case "$svc_now" in
        ''|"$SVC_STEPS") ;;
        null)
            cmd device_config put activity_manager "$SVC_MORE" "$SVC_STEPS" >/dev/null 2>&1 </dev/null
            svc_note "no steps there, written $SVC_STEPS"
            ;;
        *)
            [ "$svc_now" = "$svc_said" ] || svc_note "somebody else's steps stay: $svc_now"
            svc_said=$svc_now
            ;;
    esac
}
# every 10 s in the first 10 minutes, in which Google's programs renew themselves, then once a minute
svc_loop() {
    svc_n=0
    while :; do
        svc_n=$((svc_n + 1))
        [ "$svc_n" -le 60 ] && sleep 10 || sleep 60
        svc_hold
    done
}
# svc_start N: once in a start, beside the rest of `desktop`; 0 only takes ours away
svc_start() {
    [ "$(cat "$SVC_MARK" 2>/dev/null)" = "$1 $SVC_STEPS" ] || svc_back || return 1
    [ "$1" != 0 ] || return 0
    svc_read || { svc_note "the settings do not answer, nothing is written"; return 1; }
    case "$svc_gap" in
        '') svc_own=$1 ;;
        "$1") [ -e "$SVC_MARK" ] && svc_own=$1 || svc_own=- ;;
        *) svc_own=- ;;
    esac
    [ "$svc_own" != - ] || svc_note "somebody else's gap stays: $svc_gap"
    if ! echo "$svc_own $SVC_STEPS" > "$SVC_MARK"; then
        svc_note "no mark, so nothing is written"
        return 1
    fi
    [ -n "$svc_gap" ] || svc_set "${svc_rest:+$svc_rest,}$SVC_GAP=$1"
    svc_said=""
    svc_hold
    # once in a start, here and in the guest's logcat: Android prints the gap that it works with, but not the steps, those are what the key holds
    svc_l=$(dumpsys activity settings 2>/dev/null </dev/null | grep "$SVC_GAP=")
    svc_l="gap ${svc_l#*=} ms by Android's own word, steps $(am_key "$SVC_MORE") by the key, wanted $1"
    svc_note "$svc_l"
    log -t RhRestart -p i "$svc_l" </dev/null
    svc_loop
}
# switch ro.rh.kbd_soon=1: the same wait, but for the keyboard alone. Android keeps a list of programs that never wait behind others and always
# come back after 1 s, and the keyboard's package goes on it; every other program waits as before. The list lies in the memory of Android's
# system server: nothing of it is on the disk. A force stop of the keyboard, a person's or an update's, takes it off the list again.
# So kbd_loop asks every 10 s for 10 minutes, then once a minute, and writes only when Android says "enabled" (= it waits) and a process of the
# keyboard is there that was not there at the last writing: the first at the start, then at most one for each new process. When the system
# server ends and comes back, its list is empty and the keyboard has a new process: written again. It gives up for this start after three wrong
# answers in a row, or thirty times none (five minutes). Every start has one line with Android's answer, or the line that it gave up.
KBD=com.google.android.inputmethod.latin
kbd_note() {
    echo "kbd_soon: $* uptime=$(cut -d' ' -f1 /proc/uptime)" >> "$LOG"
    log -t RhRestart -p i "keyboard: $*" </dev/null
}
kbd_ask() { kbd_says=$(cmd activity service-restart-backoff show "$KBD" 2>/dev/null </dev/null); }
# the keyboard's processes by Android's own word, one for each user that has one
kbd_procs() { dumpsys activity services "$KBD" 2>/dev/null </dev/null | sed -n 's/.* app=ProcessRecord{[^ ]* \([0-9][0-9]*\):.*/\1/p'; }
kbd_loop() {
    kbd_n=0
    kbd_sent=0
    kbd_bad=0
    kbd_had=""
    kbd_told=""
    while :; do
        kbd_ask
        if [ "$kbd_says" = enabled ]; then
            kbd_new=""
            kbd_now=$(kbd_procs)
            for p in $kbd_now; do
                case " $kbd_had " in *" $p "*) ;; *) kbd_new=$p ;; esac
            done
            if [ "$kbd_sent" = 0 ] || [ -n "$kbd_new" ]; then
                kbd_had=$(echo $kbd_now)
                kbd_sent=$((kbd_sent + 1))
                cmd activity service-restart-backoff disable "$KBD" >/dev/null 2>&1 </dev/null
                kbd_ask
                kbd_told=""
                [ "$kbd_says" = disabled ] || kbd_bad=$((kbd_bad + 10))
            fi
        elif [ -z "$kbd_says" ]; then
            kbd_bad=$((kbd_bad + 1))
        elif [ "$kbd_says" != disabled ]; then
            kbd_bad=$((kbd_bad + 10))
        fi
        if [ -z "$kbd_told" ] && { [ "$kbd_sent" != 0 ] || [ "$kbd_says" = disabled ]; }; then
            kbd_told=1
            kbd_note "never waits behind others: ${kbd_says:-no answer} by Android's own word (disabled = it never waits), command $kbd_sent, process ${kbd_had:-none}"
        fi
        [ "$kbd_says" != disabled ] || kbd_bad=0
        [ "$kbd_bad" -lt 30 ] || { kbd_note "given up in this start, Android's last word: ${kbd_says:-no answer}"; return 1; }
        kbd_n=$((kbd_n + 1))
        [ "$kbd_n" -le 60 ] && sleep 10 || sleep 60
    done
}
# switch ro.rh.ram_bridge=1: the slot broker samples host memory and writes a pressure level (0 normal,
# 1 low, 2 critical, with the sample) to /data/rh/ram-level. Here it becomes the guest's own memory pressure: the
# ActivityManager memory factor (so apps get onTrimMemory) and the cached-process cap (so the guest kills its oldest
# cached apps itself, before the host's memory is spent). Runs for the whole boot, at the end of `desktop`.
# With ro.rh.cached_limit=1 beside it Android's 600 s are 0 at level 0 too; this loop is then the only one that runs.
ram_bridge_loop() {
    base=$1
    L=/data/rh/log/ram-bridge.log
    last=""
    k=0
    n=0
    hold=$(getprop ro.rh.cached_limit)
    echo "$(cut -d' ' -f1 /proc/uptime) ram bridge start base_max_cached=$base" >> "$L"
    while :; do
        lv=$(cut -d' ' -f1 /data/rh/ram-level 2>/dev/null)
        case "$lv" in 0|1|2) ;; *) lv=0 ;; esac
        if [ "$lv" != "$last" ]; then
            case "$lv" in
                0) mc=$base; cmd activity memory-factor reset >/dev/null 2>&1 ;;
                1) mc=$((base / 2)); cmd activity memory-factor set MODERATE >/dev/null 2>&1 ;;
                2) mc=$((base / 4)); cmd activity memory-factor set LOW >/dev/null 2>&1 ;;
            esac
            [ "$mc" -lt 4 ] && mc=4
            [ "$lv" = 0 ] && [ "$hold" != 1 ] && zero=0 || zero=1
            cached_hold "$mc" "$zero"
            echo "$(cut -d' ' -f1 /proc/uptime) level=$lv max_cached=$mc host: $(cat /data/rh/ram-level 2>/dev/null)" >> "$L"
            last=$lv
            k=0
        fi
        # the limit can be taken away behind our back: look again every 10 s, and at level 0 once a minute after the first 3 minutes
        k=$((k + 1))
        n=$((n + 1))
        [ "$lv" = 0 ] && [ "$n" -gt 90 ] && every=30 || every=5
        [ $((k % every)) != 0 ] || cached_hold "$mc" "$zero"
        sleep 2
    done
}
# switch ro.rh.diet=1|2 (`pkgs`, service rhdiet_pkgs, written by guest.sh only while the switch is on
# or the ledger still lists changes): background packages the desktop product does not need never start.
# Why: from login to Chrome's page the guest starts its processes one after another through the slot pool, ~75 s of
# spawn latency per round (2.5-5.6 s per start once the 48-slot pool is full), and Chrome's own start
# waited behind 11-15 of them (tap -> Chrome process 17-30 s). The guest's own Start-proc reasons are
# mostly bound-service and content-provider starts, so app ops and standby buckets do not stop them (the app op
# only matters for pre-O targets; the setting defer_boot_completed_broadcast is only printed by this build's dump).
# Disabling the package does. Tiers:
#   off  `cmd package disable-user` (undo: default-state); token pkg, pkg@0 (system user only), pkg@u (other users)
#   stop `am force-stop` before the user starts = the package's stopped state: no broadcasts, alarms or jobs until it
#        is launched or bound (undo: `cmd package unstop`); for apps the demo opens (Play) and Settings' receivers.
#        Not the speech engine: stopped here, it was not stopped any more when a broadcast of the same start came (seen
#        for both users in two starts of an emulator; why is not known), so the entry saved nothing we could see
# Only what this script changed is written to the ledger (prior state checked first), so the undo restores exactly
# that, plus "sec" lines: secure settings that named a diet package (AVD: voice_recognition_service moved from tts to
# as and stayed). Not restored: the diet packages' scheduled jobs (the job scheduler drops them on disable; AVD: as 13,
# photos 3, as.oss 3, GSA 2, partnersetup 2, configupdater 1); an app schedules them again when it next runs. Switch off + ledger present -> undo at this boot; the round's diet_revert gate also undoes it before stop.
# ro.rh.diet_skip=a,b drops tokens (full name or last name part, e.g. keychain,photos), ro.rh.diet_users=10 limits
# the users (default every user under /data/system/users, non-system users first).
DIET_OFF1="com.google.android.googlequicksearchbox com.google.android.as com.google.android.as.oss
com.google.android.apps.aiwallpapers com.google.android.apps.restore
com.android.devicelockcontroller com.google.android.apps.wellbeing
com.google.android.apps.photos
com.android.devicediagnostics com.android.localtransport com.google.android.desktop.tips
com.google.android.desktop.repairmode com.android.dynsystem com.google.android.apps.docs
com.google.android.apps.messaging com.google.android.apps.recorder com.google.android.apps.setupwizard.searchselector
com.google.android.calendar com.google.android.contacts com.google.android.deskclock
com.google.android.desktop.feedback com.google.android.partnersetup
com.android.traceur com.android.providers.partnerbookmarks com.google.android.federatedcompute
com.google.android.ondevicepersonalization.services com.google.android.adservices.api
com.google.android.healthconnect.controller"
DIET_OFF2="com.google.android.rkpdapp com.google.android.settings.intelligence com.google.android.apps.wallpaper
com.android.vending@0"
DIET_STOP1="com.android.vending com.android.settings@u"
# Of the first list, not in the start in which the setup ended (ro.rh.diet_first): somebody who had apps and data put back in the setup may
# have to wait for that a long time after it, and these three belong to the setup. The next start switches them off, as without the switch.
DIET_LATER1="com.google.android.apps.restore com.google.android.apps.setupwizard.searchselector com.google.android.partnersetup"
# One of the first list can be on again during a start: com.android.devicelockcontroller. Android's own device lock service switches it
# on, at its start, at a user switch and at an unlock: for every user until the package has said once that it is done with the device,
# after that only for user 0, while another user's is on (read in the image). Seen on again, for user 0, after 1 of 4 starts on an
# emulator. The next start switches it off again. It stays in the list: left on, it is two more processes in every start.
# defer tier (ro.rh.diet_defer=1|2, with ro.rh.diet=1|2; not filtered by ro.rh.diet_skip, so DS can keep a package
# enabled and still defer it): `am force-stop` before the user starts, like stop, then defer-end starts it
# ro.rh.diet_defer_s after the deferred non-system users are unlocked (default 120; service rhdiet_defer, started by
# the desktop loop). A line leaves the ledger only once the package is seen out of the stopped state. defer-end sends an explicit broadcast with FLAG_INCLUDE_STOPPED_PACKAGES to the named receiver. The process
# then starts while the package is stopped, so the system sends it LOCKED_BOOT_COMPLETED and BOOT_COMPLETED at attach
# (AMS maybeSendBootCompletedLocked, stay-stopped). The package's boot work runs then, not in the login wave.
# AVD API 36, seen: Photos stopped across a reboot did not start at boot (it did before, for
# ExternalStorageStateChangeBroadcastReceiver); the defer-end broadcast started it and BOOT_COMPLETED followed.
# A user launch before that unstops it the same way. A bind unstops a package at once (bringUpServiceLocked), so a
# package the system binds at unlock (GSA: voice interaction service) is not deferred by this. Token: pkg/receiver,
# optional @0 / @u as above. Undo (switch off, revert): `cmd package unstop`.
DIET_DEFER1="com.google.android.apps.photos/.jobqueue.JobServiceBroadcastReceiver"
# ro.rh.diet_defer=2: these too. Android starts programs for BOOT_COMPLETED one at a time, and these four come before Google's
# own warm-up of Chrome; nobody needs them in the first two minutes, and each still starts at once when somebody opens it (a
# start by hand ends the stopped state). Not in it: the clock and the calendar (a missed alarm or reminder is worse than
# seconds), and Messages (Android delivers no push message to a stopped program; the same holds for Drive, whose push
# messages of the first two minutes may not come). Drive, Recorder and Contacts only for the desktop user: for user 0 they
# are not started today. Each receiver is the one seen at a start of the tablet's records.
DIET_DEFER2="com.google.android.apps.docs/.drive.androiddesktop.EntrypointConfigurationBroadcastReceiver@u
com.google.android.apps.recorder/.record.shortcut.impl.ShortcutUpdateReceiver@u
com.google.android.contacts/androidx.work.impl.background.systemalarm.RescheduleReceiver@u
com.google.android.desktop.feedback/.hats.HatsBootReceiver_Receiver"
# ro.rh.chrome_prep_first=1 (with ro.rh.diet=1|2; default off): Google's own program that prepares Chrome is held by the
# same tier, and defer-end releases it first: as soon as the desktop's taskbar is there, by a foreground message, so that it
# does not wait for its turn in the long row of BOOT_COMPLETED. Without the release Chrome is only not prepared.
DIET_PREP="com.google.android.desktop.prewarm/.ChromePrewarmBootCompletedReceiver@u"
# Not in the list, but in an older version of it, so diet_kept enables them again where that version left them off:
#   printspooler    the print service of system_server looks for it at every start and waits 10 s for each answer, on the
#                   thread that also switches the accessibility service to the desktop user
#   tts             Google's speech engine, the only one in the image
#   keychain        client certificates (websites, VPN, Wi-Fi): the chooser and the service that hands them to apps
#   configupdater   fetches Google's new lists: intent firewall rules, premium SMS numbers, emergency numbers, carriers, and
#                   the models for text selection and language detection
#   alai            Desktop System Intelligence, the Googlebook's own AI part: groups of files, sharing files to Gemini or to a
#                   notebook (it switches these on itself: a Google account, Google's flags)
#   streaming       Cross-Device Services, a phone's apps on the desktop; the image has a placeholder that Play replaces
#   systemhelper, diagservices   Qualcomm's: Android starts these two itself although they are switched off; memory not measured
# Still in the list: localtransport, the backup service's test target (AOSP: "For testing only"). Without it Google's target
# is there and chosen as before.
DIET_KEPT="com.android.printspooler com.google.android.tts com.android.keychain com.google.android.configupdater
com.google.android.desktop.alai com.google.ambient.streaming com.qualcomm.qti.services.systemhelper com.qti.diagservices"
DIET_LEDGER=/data/rh/diet.ledger
DIET_LOG=/data/rh/log/diet.log
up() { cut -d' ' -f1 /proc/uptime; }
dlog() { echo "$(up) $*" >> "$DIET_LOG"; }
diet_users() {
    u=$(getprop ro.rh.diet_users | tr ',' ' ')
    [ -n "$u" ] || u=$(ls /data/system/users 2>/dev/null | grep -E '^[0-9]+$' | sort -rn | tr '\n' ' ')
    echo $u
}
# The users of this start, in USERS, read once: in a new guest they appear while this script runs, and what it writes down, checks
# and changes has to be about the same ones. A guest with a ledger had the diet before: all of them, and nobody is asked.
# Without one a person has to be through the setup wizard first: until then the wizard may need a package of the list, and Android
# has not given the default apps yet, so the settings written down for the undo would lack them. User 0 is nobody's and is not
# asked; in a new guest he is there about a second before the person's user (seen on an emulator).
# Fails when there is nobody the diet is for. Setup not done: the rest of this start leaves it at that, the next one asks again.
# No answer: said in a line of its own, for that is a fault and not a new guest; boot_completed asks once more if the first try has
# ended by then.
# Known: a second person who is added to a guest with a ledger gets the diet at the next start, also in the middle of the wizard.
# The default apps that Android has not given that person yet are then missing in the undo.
diet_pick() {
    USERS=$(diet_users)
    [ -z "$(getprop ro.rh.diet_users)" ] && [ ! -s "$DIET_LEDGER" ] || return 0
    all=$USERS; USERS=""; mute=""
    for U in $all; do
        [ "$U" != 0 ] || { [ -z "$USERS" ] || USERS="$USERS 0"; continue; }
        diet_set_up "$U"
        case $? in
            0) USERS="$USERS $U" ;;
            1) dlog "diet u$U: the setup is not done" ;;
            *) mute=1; dlog "diet u$U: the settings did not answer whether the setup is done; the last answer: <$(echo $done_ | cut -c1-60)>, rc $rc" ;;
        esac
    done
    USERS=${USERS# }
    [ -z "$USERS" ] || return 0
    [ -z "$mute" ] || return 1
    ask="Nothing is switched off in this start, the next one asks again"
    [ "$(getprop ro.rh.diet_first)" != 1 ] || ask="It is asked again when the setup ends"
    dlog "diet waits: the setup of this guest is not done. $ask"
    echo waits > /data/rh/diet.ran
    return 1
}
# 0 done, 1 not done, 2 no answer for 20 s, or only others ($done_ has the last): early in a start the settings are not there yet.
# `cmd` itself and not `settings`: that is a script, and the end of its time would not reach the program it started
diet_set_up() {
    i=0
    while [ $i -lt 40 ]; do
        done_=$(timeout 5 cmd settings get --user "$1" secure user_setup_complete 2>/dev/null </dev/null); rc=$?
        case "$done_" in 1) return 0 ;; 0) return 1 ;; esac
        case $rc in 124|137) i=$((i+9)) ;; esac   # only these mean that the 5 s were over; `cmd` itself may end with 255 at once
        i=$((i+1)); sleep 0.5
    done
    return 2
}
# 0 when user $1 was removed: nothing can be put back for it, now or later. Only where user 0 is seen in the same folder,
# so a caller that may not look into it takes nobody for removed.
diet_gone() {
    [ -d /data/system/users/0 ] && [ ! -e "/data/system/users/$1" ] && [ ! -e "/data/system/users/$1.xml" ]
}
# 0 when token $1 applies to user $2 and ro.rh.diet_skip does not name it
diet_want() {
    p=${1%@*}
    case "$1" in
        *@0) [ "$2" = 0 ] || return 1 ;;
        *@u) [ "$2" != 0 ] || return 1 ;;
    esac
    case ",$DIET_SKIP," in *",$p,"*|*",${p##*.},"*) return 1 ;; esac
    return 0
}
# 0 when $1 is empty or ends with a line end. $(...) drops the zero bytes that a cut can leave at the end of a file, so ask wc.
diet_ends() { [ ! -s "$1" ] || [ "$(tail -c 1 "$1" | wc -l)" -eq 1 ]; }
# $1 takes the ledger's place and is whole after a power cut too. Which of the two is there then is open: with lines taken out
# that is wanted, for what they name is put back on the disk only seconds later, and the older ledger is worked off again.
# It has to have $2 lines, counted without a file, and a whole last one: a full disk cuts a file short, and not every program tells.
diet_put() {
    [ "$(grep -c . "$1")" = "$2" ] && diet_ends "$1" && chmod 644 "$1" && fsync "$1" && mv "$1" "$DIET_LEDGER" && return 0
    dlog "diet ledger: the new one could not be written, the old one stays"; rm -f "$1"; return 1
}
# What this start has to change for user $1, as ledger lines, and "end" when all of them are written. Changes nothing.
diet_plan_user() {
    U=$1; offs=" "
    en=" $(cmd package list packages -e --user "$U" 2>/dev/null | sed 's/^package://' | tr '\n' ' ') "
    st=" $(cmd package list packages --show-stopped --user "$U" 2>/dev/null |
           sed -n 's/^package:\([^ ]*\) .*stopped=true.*/\1/p' | tr '\n' ' ') "
    # secure settings naming a package about to be disabled, once per user and ledger ("-" marks the snapshot). A line
    # without the mark is one that an undo could not put back: its older value stays the wanted one
    if ! grep -q "^sec $U -\$" "$DIET_LEDGER" 2>/dev/null; then
        # early in boot the settings provider is not published yet (AVD: before ams_ready); wait up to 20 s for it
        i=0; secs=""
        while [ $i -lt 40 ]; do
            secs=$(settings list --user "$U" secure 2>/dev/null </dev/null); [ -n "$secs" ] && break
            i=$((i+1)); sleep 0.5
        done
        [ -n "$secs" ] || dlog "diet u$U secure settings unavailable: no snapshot"
        echo "$secs" | while IFS= read -r kv; do
            for tok in $DIET_OFF; do
                diet_want "$tok" "$U" || continue
                p=${tok%@*}
                case "$en" in *" $p "*) ;; *) continue ;; esac
                case "$kv" in *"$p"*) ;; *) continue ;; esac
                grep -q "^sec $U ${kv%%=*}=" "$DIET_LEDGER" 2>/dev/null || echo "sec $U $kv"
                break
            done
        done
        echo "sec $U -"
    fi
    for tok in $DIET_OFF; do
        diet_want "$tok" "$U" || continue
        p=${tok%@*}
        case " $DIET_LATER " in *" $p "*) continue ;; esac
        case "$en" in *" $p "*) echo "off $U $p"; offs="$offs$p " ;; esac
    done
    for tok in $DIET_STOP; do
        diet_want "$tok" "$U" || continue
        p=${tok%@*}
        case "$en" in *" $p "*) ;; *) continue ;; esac
        case "$st" in *" $p "*) ;; *) echo "stop $U $p" ;; esac
    done
    # Stopped already: by an earlier start whose defer-end never ran, or by someone else, then it is not ours to start later.
    for tok in $DIET_DEFER; do
        case "$tok" in *@0) [ "$U" = 0 ] || continue ;; *@u) [ "$U" != 0 ] || continue ;; esac
        c=${tok%@*}; p=${c%%/*}
        case "$en" in *" $p "*) ;; *) continue ;; esac
        case "$offs$st" in *" $p "*) ;; *) echo "defer $U $c" ;; esac
    done
    echo end
}
# The lines of the plans $1.USER that the ledger does not have go into it, before the first change they name: otherwise a kill or a
# power cut leaves a package off that no undo knows. A line whose change fails or never comes costs nothing: the undo sees
# the package as it was.
diet_new() {   # the lines, or with $2 only how many
    awk -v count="$2" 'FILENAME == ARGV[1] {have[$0]; next}
        $0 != "end" && !($0 in have) {n++; if (!count) print}
        END {if (count) print n + 0}' "$DIET_LEDGER" "$1".*
}
diet_note() {
    for U in $USERS; do [ "$(tail -n 1 "$1.$U")" = end ] || return 1; done
    [ -e "$DIET_LEDGER" ] || true > "$DIET_LEDGER" || return 1
    want=$(diet_new "$1" 1); have=$(grep -c . "$DIET_LEDGER"); [ -n "$want" ] && [ -n "$have" ] || return 1
    [ "$want" != 0 ] || return 0
    { cat "$DIET_LEDGER"; diet_new "$1"; } > "$DIET_LEDGER.new"
    diet_put "$DIET_LEDGER.new" $((have + want)) && fsync /data/rh
}
diet_apply_user() {
    n=0; f=0
    while read -r kind U p; do
        case "$kind" in
            off) out=$(cmd package disable-user --user "$U" "$p" 2>&1 </dev/null)
                 case "$out" in *"new state: disabled-user"*) n=$((n+1)); continue ;; esac ;;
            stop|defer) out=$(am force-stop --user "$U" "${p%%/*}" 2>&1 </dev/null) && { n=$((n+1)); continue; } ;;
            *) continue ;;
        esac
        f=$((f+1)); dlog "fail $kind u$U $p: $(echo $out | cut -c1-120)"
    done < "$1"
    dlog "diet user ${1##*.} changed=$n failed=$f"
}
# The package manager writes package-restrictions.xml (enabled and stopped state) about 10 s after a change, not at
# once: a guest stopped sooner keeps the old state (seen on the AVD: a restore 1 s before a reboot came back
# disabled). Root waits for the per-user file to be rewritten after $1 (epoch s.ns, taken after the last package
# change; a write in the middle of a burst does not count); the round gate checks the same file host-side against the
# pkgs_done instant pkgs-restore prints, since the guest shell may not read /data/system.
diet_mtime() {  # mtime with nanoseconds (toybox stat: %Y seconds, %y carries the fraction)
    y=$(stat -c '%Y %y' "$1" 2>/dev/null) || { echo 0; return; }
    f=${y#*.}; echo "${y%% *}.${f%% *}"
}
# $1 is one instant for every user, or "U=instant ..." when the users finished at different times: with one common
# instant a user whose file was written between its own last change and that instant never gets a newer write (nothing
# is left to write), and the wait times out on a restore that is on disk (AVD: 3 of 22 rounds).
diet_wait_persist() {
    [ "$(id -u)" = 0 ] || { echo "diet persist unchecked uid=$(id -u)"; return 0; }
    i=0
    while [ $i -lt 40 ]; do
        stale=0
        for U in $2; do
            m=$(diet_mtime "/data/system/users/$U/package-restrictions.xml")
            case "$1" in *=*) t_u=$(echo "$1" | tr ' ' '\n' | sed -n "s/^$U=//p") ;; *) t_u=$1 ;; esac
            awk -v a="$m" -v b="$t_u" 'BEGIN { exit !(b + 0 > 0 && a + 0 > b + 0) }' || stale=1
        done
        [ "$stale" = 0 ] && { echo "diet persist ok users=$2 after $i x0.5 s"; return 0; }
        i=$((i+1)); sleep 0.5
    done
    echo "diet persist timeout users=$2"
    return 1
}
# Undo one user's off/stop lines; prints "ok ..." / "fail ..." lines. Every cmd reads /dev/null: with the ledger as its
# stdin the binder call fails (seen on the AVD).
diet_restore_user() {
    if diet_gone "$1"; then
        echo "info u$1 was removed: its entries leave the ledger"
        grep -E "^(off|stop|defer) $1 " "$DIET_LEDGER" | sed 's/^/ok gone /'
        return
    fi
    # entries already back (a restore that reached disk before, Play unstopped by use) are no-ops: the package manager
    # writes nothing for them, so they must not hold the persistence wait ("noop" lines, counted as restored)
    # The shortcut is trusted only when the listing itself worked: t15's gate restore ran in the guest shell, where
    # the listing came back empty, so every entry read as "already back" and nothing was enabled again.
    ls_s=$(cmd package list packages --show-stopped --user "$1" 2>/dev/null </dev/null)
    ls_d=$(cmd package list packages -d --user "$1" 2>/dev/null </dev/null)
    case "$ls_s" in
        *package:*) listed=1 ;;
        *) listed=0; echo "info u$1 package listing failed: every entry is restored" ;;
    esac
    dis=" $(echo "$ls_d" | sed 's/^package://' | tr '\n' ' ') "
    stp=" $(echo "$ls_s" | sed -n 's/^package:\([^ ]*\) .*stopped=true.*/\1/p' | tr '\n' ' ') "
    grep -E "^(off|stop|defer) $1 " "$DIET_LEDGER" | while read -r kind U p; do
        pk=${p%%/*}  # defer lines name pkg/receiver
        if [ "$listed" = 1 ]; then
            case "$kind:$dis:$stp" in
                off:*" $pk "*:*|stop:*:*" $pk "*|defer:*:*" $pk "*) ;;
                *) echo "ok noop $kind $U $p"; continue ;;
            esac
        fi
        case "$kind" in
            off) out=$(cmd package default-state --user "$U" "$pk" 2>&1 </dev/null)
                 case "$out" in *"new state"*) ;; *) out=$(cmd package enable --user "$U" "$pk" 2>&1 </dev/null) ;; esac
                 case "$out" in *"new state"*) ok=1 ;; *) ok=0 ;; esac ;;
            stop|defer) out=$(cmd package unstop --user "$U" "$pk" 2>&1 </dev/null)
                  case "$out" in *"stopped state: false"*) ok=1 ;; *) ok=0 ;; esac ;;
        esac
        if [ "$ok" = 1 ]; then echo "ok $kind $U $p"; else echo "fail $kind $U $p: $(echo $out | cut -c1-120)"; fi
    done
}
# $1 = keep: never touch the ledger (round gate; the host deletes it once the restore is on disk). Otherwise (root, at
# boot) delete it when everything was restored and persisted, else keep only the failed lines, and all package lines where
# their file was not rewritten in time: a settings line that is back must not stay, the next undo would put its old value
# over what the person chose since.
diet_restore() {
    [ -s "$DIET_LEDGER" ] || { echo "diet restore nothing"; return 0; }
    users=$(awk '{print $2}' "$DIET_LEDGER" | sort -u | tr '\n' ' ')
    tmp=/data/local/tmp/diet-restore.$$
    for U in $users; do { diet_restore_user "$U" > "$tmp.$U" 2>&1; date +%s.%N > "$tmp-t.$U"; } & done
    wait
    # the last package change is done: a package-restrictions write after this instant carries all of them; per user,
    # a write after that user's own last change does (users_done)
    echo "diet restore pkgs_done=$(date +%s.%N)"
    t_users=$(for U in $users; do echo "$U=$(cat "$tmp-t.$U")"; done | tr '\n' ' ')
    rm -f "$tmp"-t.*
    echo "diet restore users_done $t_users"
    # secure settings that named a diet package before the diet (the system re-picks e.g. voice_recognition_service
    # when a package goes away and does not switch back): put back, after the packages are enabled again
    if grep -q '^sec ' "$DIET_LEDGER"; then
        sleep 2
        grep '^sec ' "$DIET_LEDGER" | while read -r kind U kv; do
            [ "$kv" = - ] && { echo "ok sec $U snapshot-marker"; continue; }
            k=${kv%%=*}; v=${kv#*=}
            diet_gone "$U" && { echo "ok gone sec $U $k"; continue; }
            cur=$(settings get --user "$U" secure "$k" </dev/null 2>/dev/null)
            if [ "$cur" = "$v" ]; then echo "ok sec $U $k"
            elif [ "$v" = null ]; then settings delete --user "$U" secure "$k" </dev/null >/dev/null 2>&1 && echo "ok sec $U $k" || echo "fail sec $U $k"
            else settings put --user "$U" secure "$k" "$v" </dev/null >/dev/null 2>&1 && echo "ok sec $U $k (was $cur)" || echo "fail sec $U $k"
            fi
        done > "$tmp.sec"
    fi
    res=$(cat "$tmp".* 2>/dev/null)
    rm -f "$tmp".*
    n=$(echo "$res" | grep -c '^ok ')
    f=$(echo "$res" | grep -c '^fail ')
    echo "$res" | grep -E '^fail |^info |^ok sec .*\(was' | sed 's/^/diet restore /'
    # only users with a real package change wait for the package-restrictions write
    changed=$(echo "$res" | sed -nE 's/^ok (off|stop|defer) ([0-9]+) .*/\2/p' | sort -u | tr '\n' ' ')
    cu=$(echo $changed | tr ' ' ',')
    echo "diet restore changed_users=${cu:-none} noop=$(echo "$res" | grep -c '^ok noop ')"
    pers=1
    [ -z "$changed" ] || diet_wait_persist "$t_users" "$changed" || pers=0
    echo "diet restore done restored=$n failed=$f"
    [ "$1" = keep ] && return 0
    # one answer for every line: where the answers could not be written (a full disk), nobody knows what is back. A line that
    # is not whole never gets one
    all=$(grep -cE '^(off|stop|defer|sec) [0-9]+ ' "$DIET_LEDGER")
    if [ $((n+f)) != "$all" ]; then
        echo "diet restore answers=$((n+f)) of $all: the ledger stays"
    elif [ "$f" = 0 ] && [ "$pers" = 1 ]; then
        rm -f "$DIET_LEDGER" "$DIET_LEDGER.hdr"
    else
        # of the packages those that failed, or all: what is not on the disk yet is off again after a restart
        {   if [ "$pers" = 1 ]; then echo "$res" | sed -nE 's/^fail (off|stop|defer) ([0-9]+) ([^:]*):.*/\1 \2 \3/p'
            else grep -E '^(off|stop|defer) [0-9]+ ' "$DIET_LEDGER"; fi
            echo "$res" | sed -nE 's/^fail (sec [0-9]+ [^ ]+)$/\1=/p' |
                while read -r k; do awk -v k="$k" 'index($0, k) == 1 { print; exit }' "$DIET_LEDGER"; done
        } > "$DIET_LEDGER.left"
        want=$f
        [ "$pers" = 1 ] || want=$(grep -E '^(off|stop|defer) [0-9]+ ' "$DIET_LEDGER" | { cat; echo "$res" | grep '^fail sec '; } | grep -c .)
        diet_put "$DIET_LEDGER.left" "$want"
    fi
    return 0
}
# Not every line of the ledger stays. Those of DIET_KEPT go. So do the settings lines, with their mark, of a user the ledger names
# no package for: an undo of an older script left them although all was back, and a second time they would go over what the person
# chose since. So do lines that are not whole: an older script wrote without a flush. Of a last line without its end a package's
# name may still be whole, and one that is not does no harm; a setting's value would be put back as it was cut.
diet_rest() {   # the lines that stay, or with $1 only how many
    awk -v count="$1" -v kept=" $(echo $DIET_KEPT) " -v cut="$(diet_ends "$DIET_LEDGER" || echo 1)" '
        function whole() {
            if ($2 !~ /^[0-9]+$/) return 0
            if ($1 == "sec") return $3 == "-" || ($3 ~ /=/ && (cut == "" || FNR < last))
            return $1 ~ /^(off|stop|defer)$/ && NF == 3
        }
        NR == FNR { last = FNR; if ($1 == "sec" && $3 == "-") mark[$2] = 1; else if ($1 != "sec" && NF == 3) named[$2] = 1; next }
        !whole() || ($1 == "off" && index(kept, " " $3 " ")) || ($1 == "sec" && ($2 in mark) && !($2 in named)) { next }
        { n++; if (!count) print }
        END { if (count) print n + 0 }' "$DIET_LEDGER" "$DIET_LEDGER"
}
# The ledger without zero bytes. A cut leaves them where a line was written but not flushed, and an older script wrote on behind them;
# grep, awk and read each see something else there, and `read` joins the two sides to one line. What stands before them is a line
# without its end: the value of a setting is not whole then. What follows them is a whole line, or one that diet_rest drops.
diet_no_zeros() {   # the lines, or with $1 only how many
    tr '\000' '\001' < "$DIET_LEDGER" | awk -v count="$1" -v open="$(diet_ends "$DIET_LEDGER" || echo 1)" '
        function put(last,   k, i, part) {
            k = split(line, part, /\001+/)
            for (i = 1; i <= k; i++) {
                if (part[i] == "" || (part[i] ~ /^sec / && (i < k || (last && open != "")))) continue
                n++; if (!count) print part[i]
            }
        }
        NR > 1 { put(0) }
        { line = $0 }
        END { if (NR) put(1); if (count) print n + 0 }'
}
# In some guests no ledger line names them. A person can switch the speech engine off in Settings; that stays as it is,
# so only a package whose last disabled caller is the shell (this script) comes back.
diet_kept() {
    for U in $USERS; do
        d=" $(cmd package list packages -d --user "$U" 2>/dev/null </dev/null | tr '\n' ' ')"
        for K in $DIET_KEPT; do
            case "$d" in *" package:$K "*) ;; *) continue ;; esac
            by=$(dumpsys package "$K" 2>/dev/null </dev/null |
                 awk -v u="$U:" '$1 == "User" {i = $2 == u} i && $1 == "lastDisabledCaller:" {print $2; exit}')
            case "$by" in
                shell*|"") dlog "diet kept u$U: $(cmd package default-state --user "$U" "$K" 2>&1 </dev/null)" ;;
                *) dlog "diet kept u$U: $K stays off, switched off by $by" ;;
            esac
        done
    done
    [ -s "$DIET_LEDGER" ] || { rm -f "$DIET_LEDGER" "$DIET_LEDGER.hdr"; return 0; }
    if [ -f "$DIET_LEDGER" ] && [ "$(tr -d '\000' < "$DIET_LEDGER" | wc -c)" != "$(wc -c < "$DIET_LEDGER")" ]; then
        want=$(diet_no_zeros 1); diet_no_zeros > "$DIET_LEDGER.new"
        diet_put "$DIET_LEDGER.new" "$want" || return 1
        dlog "diet ledger: it had zero bytes in it, $want lines or parts of lines are left"
    fi
    # a ledger that cannot be read stays: awk counts no lines in it and does not say why
    want=$(diet_rest 1); have=$(grep -c . "$DIET_LEDGER")
    if [ -n "$want" ] && [ "${have:-0}" != 0 ] && { [ "$want" != "$have" ] || ! diet_ends "$DIET_LEDGER"; }; then
        diet_rest > "$DIET_LEDGER.new"
        diet_put "$DIET_LEDGER.new" "$want" && [ "$want" != "$have" ] &&
            dlog "diet ledger: $((have - want)) of $have lines are dropped, not whole or not the diet's any more"
    fi
    [ -s "$DIET_LEDGER" ] || rm -f "$DIET_LEDGER" "$DIET_LEDGER.hdr"
    return 0
}
diet_pkgs() {
    mkdir -p /data/rh/log
    # started at zygote-start and again at boot_completed (fallback); guest.sh deletes diet.ran before every boot. With
    # ro.rh.diet_first=1 once more after the setup, and then the desktop step has written "setup-ended" into it
    DIET_LATER=""
    [ "$(cat /data/rh/diet.ran 2>/dev/null)" != setup-ended ] || DIET_LATER=$DIET_LATER1
    [ -f /data/rh/diet.ran ] && [ -z "$DIET_LATER" ] && { dlog "diet already ran this boot"; return 0; }
    # RH_DIET_LEVEL / _SKIP / _DEFER / _LATE: AVD test hooks (ro.* properties cannot change within one boot there)
    lv=${RH_DIET_LEVEL-$(getprop ro.rh.diet)}
    DIET_SKIP=${RH_DIET_SKIP-$(getprop ro.rh.diet_skip)}
    DEFER=${RH_DIET_DEFER-$(getprop ro.rh.diet_defer)}
    LATE=${RH_DIET_LATE-$(getprop sys.boot_completed)}
    dlog "diet start level=${lv:-0} late=${LATE:-0} skip=$DIET_SKIP users=$(diet_users) ledger_lines=$(cat "$DIET_LEDGER" 2>/dev/null | wc -l)"
    n=0
    # the package service comes up a few seconds after system_server starts; user 10 is not running before login,
    # so its changes write package-restrictions only (no kills, no broadcasts)
    until cmd package path android >/dev/null 2>&1; do
        n=$((n+1)); [ $n -gt 300 ] && { dlog "diet package service never answered"; exit 1; }; sleep 0.5
    done
    dlog "diet package service up after $n polls"
    case "$lv" in
        # the questions take their time, and somebody may be at the desktop by now
        1|2) diet_pick || return 0; LATE=${RH_DIET_LATE-$(getprop sys.boot_completed)} ;;
        *) USERS=$(diet_users) ;;
    esac
    diet_kept || { dlog "diet ledger with zero bytes in it: nothing is changed or undone before it can be mended"; return 0; }
    case "$lv" in
        1|2) ;;
        *) diet_restore >> "$DIET_LOG" 2>&1; dlog "diet off"; true > /data/rh/diet.ran; return 0 ;;
    esac
    # a ledger from another level, skip list or user set is undone first, so the ledger always matches this boot
    want_hdr="level=$lv skip=$DIET_SKIP users=$USERS"
    case "$DEFER" in 1|2) want_hdr="$want_hdr defer=$DEFER" ;; esac
    PREP=${RH_DIET_PREP-$(getprop ro.rh.chrome_prep_first)}
    [ "$PREP" != 1 ] || want_hdr="$want_hdr prep=1"
    if [ -s "$DIET_LEDGER" ] && [ "$(cat "$DIET_LEDGER.hdr" 2>/dev/null)" != "$want_hdr" ]; then
        diet_restore >> "$DIET_LOG" 2>&1
    fi
    echo "$want_hdr" > "$DIET_LEDGER.hdr"
    DIET_OFF="$DIET_OFF1"; DIET_STOP="$DIET_STOP1"; DIET_DEFER=""
    case "$DEFER" in 1) DIET_DEFER="$DIET_DEFER1" ;; 2) DIET_DEFER="$DIET_DEFER1 $DIET_DEFER2" ;; esac
    [ "$PREP" != 1 ] || DIET_DEFER="$DIET_PREP $DIET_DEFER"
    [ "$lv" = 2 ] && DIET_OFF="$DIET_OFF1 $DIET_OFF2"
    # stop and defer are for before the users start: now somebody may have that very app open. The next start stops them
    [ "$LATE" = 1 ] && { DIET_STOP=""; DIET_DEFER=""; }
    # non-system users (stopped until login) and the system user in parallel
    plan=/data/local/tmp/diet-plan.$$
    for U in $USERS; do diet_plan_user "$U" > "$plan.$U" & done
    wait
    if diet_note "$plan"; then
        for U in $USERS; do diet_apply_user "$plan.$U" & done
        wait
        # the desktop loop asks the ledger once, for a user that is set up: on a later boot that is user 0, at boot_completed, and
        # these lines may not be written yet. So the one who writes them starts defer-end too (a second start does nothing).
        [ -z "$DIET_DEFER" ] || ! grep -q '^defer ' "$DIET_LEDGER" 2>/dev/null || setprop ctl.start rhdiet_defer
    else
        dlog "diet ledger not written: nothing is changed at this start"
    fi
    rm -f "$plan".* "$DIET_LEDGER.new"
    t0=$(date +%s.%N)
    chmod 644 "$DIET_LEDGER" "$DIET_LEDGER.hdr" 2>/dev/null
    dlog "diet applied level=$lv ledger_lines=$(cat "$DIET_LEDGER" 2>/dev/null | wc -l)" \
         "off=$(grep -c '^off ' "$DIET_LEDGER" 2>/dev/null) stop=$(grep -c '^stop ' "$DIET_LEDGER" 2>/dev/null)" \
         "defer=$(grep -c '^defer ' "$DIET_LEDGER" 2>/dev/null)" \
         "sec=$(grep '^sec ' "$DIET_LEDGER" 2>/dev/null | grep -vc ' -$')" \
         "user10_stopped=$(am is-user-stopped 10 2>/dev/null | tr -d '\n')"
    true > /data/rh/diet.ran
    diet_wait_persist "$t0" "$(for U in $(awk '{print $2}' "$DIET_LEDGER" 2>/dev/null | sort -u); do
        diet_gone "$U" || echo "$U"; done | tr '\n' ' ')" >> "$DIET_LOG" 2>&1
}
# FA (ro.rh.dexopt.boot_filter=fa, an ART-cache build boot for tab_s9_run.py artvar): full AOT plus an
# app image. ART Service builds an app image only for a profile-guided filter with a profile (Dexopter
# getDexoptOptions), and speed-profile compiles only the profile's hot methods; so the package's reference profile
# gets every method as hot (profman --generate-test-profile, method share 100 %), merged into its own profile (whose
# classes stay the app image's: the startup classes of the baseline / earlier compile), then speed-profile -f. The
# reference profile is put back afterwards: only the artifacts are the variant. AVD (deskclock, no profile of its
# own, classes 100 %): status speed-profile, odex 19.2 MB vs 20.6 MB for speed, plus a 1.7 MB app image.
fa_compile() {
    pkg=$1
    PM=/apex/com.android.art/bin/profman
    T=/data/local/tmp/fa.$$
    mkdir -p "$T"
    apks=$(pm path --user 0 "$pkg" 2>/dev/null </dev/null | sed -n 's/^package://p')
    [ -n "$apks" ] || { echo "fa pkg=$pkg rc=9 no apk"; rm -rf "$T"; return 0; }
    args=""; for a in $apks; do args="$args --apk=$a --dex-location=$a"; done
    R=/data/misc/profiles/ref/$pkg/primary.prof
    if [ -s "$R" ]; then cls=0; cp -p "$R" "$T/ref.bak"; else cls=100; fi
    # shellcheck disable=SC2086
    $PM --generate-test-profile="$T/all.prof" $args --generate-test-profile-method-percentage=100 \
        --generate-test-profile-class-percentage=$cls --generate-test-profile-seed=1 </dev/null 2>"$T/err" ||
        { echo "fa pkg=$pkg rc=8 profman generate: $(head -c 120 "$T/err")"; rm -rf "$T"; return 0; }
    if [ -s "$T/ref.bak" ]; then
        # shellcheck disable=SC2086
        $PM --profile-file="$T/all.prof" --reference-profile-file="$R" --force-merge $args </dev/null 2>"$T/err"
        mrc=$?
    else
        mkdir -p "${R%/*}" && cp "$T/all.prof" "$R" && chmod 640 "$R"; mrc=$?
    fi
    out=$(cmd package compile -m speed-profile -f "$pkg" 2>&1 </dev/null); rc=$?
    st=$(pm art dump "$pkg" 2>/dev/null </dev/null | grep -m1 -oE 'status=[^]]*')
    if [ -s "$T/ref.bak" ]; then cp -p "$T/ref.bak" "$R"; else rm -f "$R"; fi
    echo "fa pkg=$pkg classes=$([ "$cls" = 0 ] && echo own-profile || echo all) merge_rc=$mrc rc=$rc $st out=$out"
    rm -rf "$T"
}
case "$1" in
fa-compile)
    # FA for the named packages now (AVD test entry; the build boot runs it from desktop)
    shift; for p in "$@"; do fa_compile "$p"; done
    ;;
pkgs)
    diet_pkgs
    ;;
pkgs-restore)
    # round gate diet_revert, fallback only (guest shell, uid 2000): on the Tab this context failed (t15: package
    # listing empty, settings put refused), so the gate starts rhdiet_revert (pkgs-revert below) first
    DIET_LOG=/dev/null
    diet_restore keep
    ;;
defer-end)
    # defer tier (DIET_DEFER1, DIET_DEFER2): start every deferred package that is still stopped. Run by service
    # rhdiet_defer (root), which the desktop loop starts. The wait counts from the unlock of the deferred non-system
    # users (the desktop login), then ro.rh.diet_defer_s; RH_DEFER_WAIT=0 skips both (AVD test).
    mkdir -p /data/rh/log
    grep -q '^defer ' "$DIET_LEDGER" 2>/dev/null || { dlog "defer-end: nothing deferred"; exit 0; }
    ds=${RH_DEFER_WAIT-$(getprop ro.rh.diet_defer_s)}
    case "$ds" in ''|*[!0-9]*) ds=120 ;; esac
    if [ "$ds" != 0 ]; then
        for U in $(grep '^defer ' "$DIET_LEDGER" | awk '$2 != 0 {print $2}' | sort -u); do
            i=0
            until am get-started-user-state "$U" 2>/dev/null </dev/null | grep -q RUNNING_UNLOCKED; do
                i=$((i+1)); [ $i -gt 600 ] && break; sleep 1
            done
            dlog "defer-end u$U unlocked after ${i}s of waiting"
        done
    fi
    done_l=/data/rh/diet.defer.done
    true > "$done_l"
    # wake U component [am option]: the explicit message to a stopped program; the line is done once it is seen out of the
    # stopped state. A message that is not taken (receiver switched off or gone) would leave it stopped for the whole start:
    # then it is only unstopped, and the log says so.
    # Android's own BOOT_COMPLETED lets its receiver start background services; an explicit message does not, and Google's
    # preparation of Chrome then ends with BackgroundServiceStartNotAllowedException. So the program is put on the system's
    # temporary allow list for 60 s just before its message.
    wake() {
        U=$1; c=$2; p=${c%%/*}
        ls_s=$(cmd package list packages --show-stopped --user "$U" "$p" 2>/dev/null </dev/null)
        case "$ls_s" in
            *"package:$p stopped=true"*)
                al=$(cmd deviceidle tempwhitelist -u "$U" -d 60000 "$p" 2>&1 </dev/null); dlog "defer-end u$U $p: allow list rc=$?: $al"
                out=$(am broadcast --user "$U" --include-stopped-packages $3 -a dev.iml1s.rh.DEFER_END -n "$c" \
                      2>&1 </dev/null | tail -1)
                sleep 3
                ls_s=$(cmd package list packages --show-stopped --user "$U" "$p" 2>/dev/null </dev/null)
                case "$ls_s" in *"package:$p stopped=true"*)
                    out="message not taken, unstop: $(cmd package unstop --user "$U" "$p" 2>&1 </dev/null | tail -1)"
                    ls_s=$(cmd package list packages --show-stopped --user "$U" "$p" 2>/dev/null </dev/null) ;;
                esac ;;
            *"package:$p stopped=false"*) out="not stopped any more" ;;
            *) dlog "defer-end u$U $p: package listing failed: kept"; return ;;
        esac
        case "$ls_s" in
            *"package:$p stopped=false"*) dlog "defer-end u$U $c: $out"; echo "defer $U $c" >> "$done_l" ;;
            *) dlog "defer-end u$U $c: still stopped or unlisted after the broadcast ($out): kept" ;;
        esac
    }
    pp=${DIET_PREP%%/*}
    if grep -q "^defer [0-9]* $pp/" "$DIET_LEDGER"; then
        if [ "$ds" != 0 ]; then
            # The sign that the desktop is there: the launcher's own line at the login, in this boot's log (logcat waits for it,
            # nothing is asked again and again). Not the window manager: asked for its windows it makes Android log a request to
            # show the keyboard each time, and typed keys were lost. Not ps: the guest's programs do not show their names there.
            t=$(up)
            if timeout 60 logcat -b all -s PerDisplayTaskbarResource:D -m 1 -e '^onUserUnlocked displayId=0' >/dev/null 2>&1 </dev/null; then
                dlog "defer-end prepare: desktop seen, waited from uptime $t"
            else
                dlog "defer-end prepare: desktop NOT seen within 60 s, released anyway, waited from uptime $t"
            fi
        fi
        grep "^defer [0-9]* $pp/" "$DIET_LEDGER" | while read -r kind u c; do wake "$u" "$c" --receiver-foreground; done
    fi
    if [ "$ds" != 0 ] && grep '^defer ' "$DIET_LEDGER" | grep -qv " $pp/"; then
        sleep "$ds"
    fi
    for U in $(grep '^defer ' "$DIET_LEDGER" | awk '{print $2}' | sort -u); do
        if ! am get-started-user-state "$U" 2>/dev/null </dev/null | grep -q RUNNING_UNLOCKED; then
            # nobody logged in within the wait: nothing would release these programs in this start, so they are only unstopped
            grep "^defer $U " "$DIET_LEDGER" | while read -r kind u c; do
                out=$(cmd package unstop --user "$U" "${c%%/*}" 2>&1 </dev/null | tail -1)
                case $(cmd package list packages --show-stopped --user "$U" "${c%%/*}" 2>/dev/null </dev/null) in
                    *"package:${c%%/*} stopped=false"*) dlog "defer-end u$U $c: not running unlocked, unstopped: $out"; echo "defer $U $c" >> "$done_l" ;;
                    *) dlog "defer-end u$U $c: not running unlocked, still stopped or unlisted ($out): kept" ;;
                esac
            done
            continue
        fi
        grep "^defer $U " "$DIET_LEDGER" | grep -v " $pp/" | while read -r kind u c; do wake "$u" "$c"; done
    done
    # the handled lines leave the ledger; the rest stay for the next boot (and for switch-off / revert)
    if [ -s "$done_l" ]; then
        want=$(grep -c -v -x -F -f "$done_l" "$DIET_LEDGER")
        if [ "$want" = 0 ]; then rm -f "$DIET_LEDGER" "$DIET_LEDGER.hdr"
        else grep -v -x -F -f "$done_l" "$DIET_LEDGER" > "$DIET_LEDGER.tmp"; diet_put "$DIET_LEDGER.tmp" "$want"; fi
    fi
    rm -f "$done_l"
    dlog "defer-end done ledger_lines=$(cat "$DIET_LEDGER" 2>/dev/null | wc -l)"
    ;;
pkgs-revert)
    # round gate diet_revert: `setprop ctl.start rhdiet_revert` from the guest shell; rhinit runs this as root in the
    # service context that restores at boot (t15/t16: every boot restore restored=70 failed=0, settings included).
    # The ledger stays: the host deletes it after its own persistence check.
    O=/data/rh/diet.revert.out
    rm -f "$O" "$O.tmp"
    { echo "$(up) diet revert start (rhdiet_revert, uid $(id -u))"; diet_restore keep; echo "diet revert exit"; } > "$O.tmp" 2>&1
    cat "$O.tmp" >> "$DIET_LOG" 2>/dev/null
    chmod 644 "$O.tmp"; mv "$O.tmp" "$O"
    ;;
props)
    # BroadcastConstants reads persist.sys.<namespace>.<key> before persist.device_config.<namespace>.<key>
    setprop persist.sys.activity_manager_native_boot.bcast_max_running_process_queues 1
    setprop persist.sys.activity_manager_native_boot.bcast_extra_running_urgent_process_queues 0
    # dex2oat never takes more than one core in the background, two otherwise (Quartz ships 4/4/4)
    setprop dalvik.vm.background-dex2oat-threads 1
    setprop dalvik.vm.dex2oat-threads 2
    setprop dalvik.vm.boot-dex2oat-threads 2
    # installs and updates (Play) verify only; no compile on the device
    setprop pm.dexopt.install verify
    setprop pm.dexopt.install-bulk verify
    setprop pm.dexopt.bg-dexopt verify
    setprop pm.dexopt.first-boot skip
    setprop pm.dexopt.boot-after-ota skip
    setprop pm.dexopt.boot-after-mainline-update skip
    ;;
early)
    n=0
    # the device_config shell service appears a few seconds after system_server starts
    until cmd device_config put activity_manager max_cached_processes 4 >/dev/null 2>&1; do
        n=$((n+1)); [ $n -gt 600 ] && exit 1; sleep 0.2
    done
    # stop Google Play services from syncing these back (persists across reboots)
    cmd device_config set_sync_disabled_for_tests persistent
    # AOSP default: no cached kill until boot_completed and for 600 s after it. Turn both off.
    cmd device_config put activity_manager no_kill_cached_processes_until_boot_completed false
    cmd device_config put activity_manager no_kill_cached_processes_post_boot_completed_duration_millis 0
    cmd device_config put activity_manager max_cached_processes 4
    echo "gb-diet early: applied after $n tries," \
         "uptime $(cut -d' ' -f1 /proc/uptime)" > /dev/kmsg 2>/dev/null
    ;;
late)
    # background dexopt job off (ART Service; the older spelling is kept as a fallback)
    pm art configure-batch-dexopt --no-dexopt 2>/dev/null || pm bg-dexopt-job --disable 2>/dev/null
    # the guest network is metered: Play's default is to auto-update on unmetered Wi-Fi only (rehost: RhNetAgent is
    # already metered). Kernarium: mark the VirtWifi network metered.
    cmd wifi list-networks 2>/dev/null | awk 'NR>1{print $1}' | while read id; do cmd wifi set-metered "$id" true 2>/dev/null; done
    # no Data Saver here on purpose: it would also block Chrome's own background fetches on a metered network
    ;;
suw)
    # ro.rh.suw_repair=1 (service rhsuwrepair, written by guest.sh, started when the boot animation ends). When
    # device_provisioned becomes 1, user 0's setup wizard stops being its HOME, and the package manager writes that up to
    # 10 s later. (The package itself was still on 80 s after the setup, seen on an emulator; perhaps only its HOME part is
    # switched off then, not looked up. suw-guard.sh switches the package off, in a later start.) A guest that ended before
    # the write starts into user 0, has the wizard as its HOME, refuses it (-88) and never completes a boot again. So do
    # those steps once more and start HOME. Any other boot is left alone.
    LOG=/data/rh/log/suw-repair.log
    W=com.google.android.setupwizard
    HOME_INTENT="-a android.intent.action.MAIN -c android.intent.category.HOME"
    for n in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
        sleep 1
        [ "$(getprop sys.boot_completed)" != 1 ] || break
        case "$(cmd settings get global device_provisioned 2>/dev/null </dev/null)" in 1) ;; 0|null) break ;; *) continue ;; esac
        h=$(cmd package resolve-activity --brief --user 0 $HOME_INTENT 2>/dev/null </dev/null | tail -n 1)
        case "$h" in $W/*) ;; */*) break ;; *) continue ;; esac
        {   echo "suw repair: $(date) uptime=$(up): the device is set up and user 0's HOME is $h"
            cmd settings put --user 0 secure user_setup_complete 1 </dev/null
            cmd package disable-user --user 0 $W </dev/null
            cmd activity start-activity --user 0 $HOME_INTENT </dev/null
        } >> "$LOG" 2>&1
        break
    done
    ;;
setup)
    # standins-one (ro.rh.standins_one=1, service rhsetup at boot_completed, both written by guest.sh): the settings and
    # the input method that guest.sh's key-injector block otherwise sets from outside, five processes per command.
    # /data/rh/setup holds the switches (conf) and the state files; guest.sh copies those from and back to files/.
    S=/data/rh/setup
    LOG=/data/rh/log/setup.log
    HWKBD=0; HWKBD_EARLY=0; RHIME=0
    . $S/conf || exit 1
    echo "setup start uptime=$(up) hwkbd=$HWKBD early=$HWKBD_EARLY rhime=$RHIME" > "$LOG"
    if [ "$HWKBD" = 1 ] || [ "$HWKBD" = 2 ]; then
        was=$(cmd settings get global hide_error_dialogs 2>/dev/null | tail -n 1)
        cmd settings put global hide_error_dialogs 1 >> "$LOG" 2>&1
        true > $S/hwkbd-hide-dialogs
        echo "hwkbd: hide_error_dialogs was $was, early=$HWKBD_EARLY uptime=$(up)" >> "$LOG"
        if [ "$HWKBD_EARLY" = 0 ] && [ "$HWKBD" = 1 ]; then
            true > /dev/input/event9 && echo "hwkbd: node created (late) uptime=$(up)" >> "$LOG"
        elif [ "$HWKBD_EARLY" = 0 ]; then
            echo mirror > $S/hwkbd-ready
            echo "hwkbd: mirror ready (late) uptime=$(up)" >> "$LOG"
        fi
    fi
    cmd settings put global stay_on_while_plugged_in 7 >> "$LOG" 2>&1
    cmd settings put system screen_off_timeout 1800000 >> "$LOG" 2>&1
    gget() { cmd settings get secure --user 10 "$1" 2>/dev/null | tail -n 1; }
    gput() { cmd settings put secure --user 10 "$1" "$2" >> "$LOG" 2>&1; }
    RHID=dev.iml1s.rehost.ime/.RhIme
    if [ "$RHIME" = 1 ]; then
        if [ -f $S/rhime.apk ]; then
            rhinst() { cmd package install -r -S "$(wc -c < $S/rhime.apk | tr -d ' ')" < $S/rhime.apk 2>&1 | tee -a "$LOG" | grep -q '^Success'; }
            if rhinst || { cmd package uninstall dev.iml1s.rehost.ime >> "$LOG" 2>&1; rhinst; }; then
                mv $S/rhime.want $S/rhime.installed
            fi
            rm -f $S/rhime.apk
        fi
        [ -f $S/rhime-prev ] || { gget default_input_method; gget enabled_input_methods; } > $S/rhime-prev
        en=$(sed -n 2p $S/rhime-prev)
        case "$en" in *"$RHID"*) ;; null|"") en=$RHID ;; *) en="$en:$RHID" ;; esac
        gput enabled_input_methods "$en"
        gput default_input_method "$RHID"
        echo "rhime: user 10 input method $(gget default_input_method) uptime=$(up)" >> "$LOG"
    elif [ -f $S/rhime-prev ]; then
        d=$(sed -n 1p $S/rhime-prev); en=$(sed -n 2p $S/rhime-prev)
        case "$d" in ""|null|"$RHID") d=com.google.android.inputmethod.latin/com.android.inputmethod.latin.LatinIME ;; esac
        en=$(printf '%s' "$en" | sed -e "s#:$RHID##g" -e "s#^$RHID:##" -e "s#^$RHID\$##")
        [ -n "$en" ] && [ "$en" != null ] && gput enabled_input_methods "$en"
        gput default_input_method "$d"
        rm -f $S/rhime-prev
        echo "rhime: user 10 input method restored to $d uptime=$(up)" >> "$LOG"
    fi
    echo "setup done uptime=$(up)" >> "$LOG"
    ;;
desktop)
    LOG=/data/rh/log/desktop-opt.log
    DONE=/data/rh/log/desktop-opt.done
    INPUT_READY=/data/rh/log/desktop-input-ready
    rm -f "$DONE" /data/rh/setup-done
    mkdir -p /data/rh/log
    echo "desktop-opt start uptime=$(cut -d' ' -f1 /proc/uptime)" > "$LOG"
    true > "$CACHED_LOG"
    [ "$(getprop ro.rh.ram_bridge)" = 1 ] || [ "$(getprop ro.rh.cached_limit)" = 1 ] || keep_back
    # Android names a new device after its model, and this guest has none: Files called the tablet's own storage "unknown". Files' storage
    # program first starts when Files is opened, after this. Only that word is replaced: a name that somebody gave stays.
    [ "$(cmd settings get global device_name 2>/dev/null </dev/null)" != unknown ] || cmd settings put global device_name Tablet </dev/null
    svc_ms=$(getprop ro.rh.svc_restart_ms)
    case "$svc_ms" in ''|0*|*[!0-9]*|?????*) svc_ms=0 ;; esac
    if [ "$svc_ms" != 0 ] || [ -e "$SVC_MARK" ]; then svc_start "$svc_ms" & fi
    if [ "$(getprop ro.rh.kbd_soon)" = 1 ]; then kbd_loop & fi
    cur_u=""
    n=0
    while :; do
        u=$(cmd activity get-current-user 2>/dev/null | tr -dc '0-9')
        if [ -n "$u" ]; then
            setup_done=$(cmd settings get secure --user "$u" user_setup_complete 2>/dev/null | tr -dc '0-9')
            if [ "$setup_done" = "1" ]; then
                cur_u="$u"
                break
            fi
        fi
        # no give-up: a user may take longer than 10 minutes in the setup wizard, and the apps below would then stay
        # uncompiled until the next boot. After 10 minutes ask every 5 s instead of every second.
        n=$((n+1))
        [ "$n" = 600 ] && echo "desktop-opt still waiting for user_setup_complete" >> "$LOG"
        [ "$n" -lt 600 ] && sleep 1 || sleep 5
    done
    echo "desktop-opt user_setup_complete=1 user=$cur_u uptime=$(cut -d' ' -f1 /proc/uptime)" >> "$LOG"
    # switch ro.rh.diet_first=1: the setup has ended in this start, so the diet that waited for it (diet_pick) comes now, 20 s later:
    # some of the list may still be at work, and what may be for long stays on up to the next start (DIET_LATER1). The same service as
    # at boot_completed: that late it stops no app and leaves the Play Store and Settings alone. The next start finds the ledger.
    if [ "$(getprop ro.rh.diet_first)" = 1 ] && [ "$cur_u" != 0 ] && [ "$(cat /data/rh/diet.ran 2>/dev/null)" = waits ]; then
        {
            sleep 20
            echo setup-ended > /data/rh/diet.ran
            setprop ctl.start rhdiet_pkgs
            echo "desktop-opt rhdiet_pkgs started: the setup ended in this start uptime=$(cut -d' ' -f1 /proc/uptime)" >> "$LOG"
        } &
    fi
    # ro.rh.zb.let_go: the pool may end the setup programs only when Android says that this user's setup is finished
    [ "$(getprop ro.rh.zb.let_go)" != 1 ] || echo "$cur_u" > /data/rh/setup-done
    # defer tier: its own service, so the wait outlives this script
    if grep -q '^defer ' "$DIET_LEDGER" 2>/dev/null; then
        setprop ctl.start rhdiet_defer
        echo "desktop-opt rhdiet_defer started (defer-end after $(getprop ro.rh.diet_defer_s) s)" >> "$LOG"
    fi
    # The touch injector looks its service up now and not at the first touch (MotionInjector.warmOnDesktop). No wait for the launcher's
    # focus: asking the window manager for it (dumpsys window) makes Android log a request to show the keyboard each time while the
    # keyboard is up, and the key hold (ImeShows.java) then kept typed keys back in the first 20 s of a start.
    if true > "$INPUT_READY"; then echo "desktop-input-ready uptime=$(cut -d' ' -f1 /proc/uptime)" >> "$LOG"; fi
    # Desktop cached-process cap 24, within the slot pool. Android's own is 1024: while 24 is in force more cached programs end, among
    # them can be the ones that serve files to Files (ExternalStorageProvider, MediaProvider, Terminal); they start again when asked.
    # switch ro.rh.max_cached=N: a lower cap makes the guest trim before the slot pool is full.
    mc=$(getprop ro.rh.max_cached)
    case "$mc" in ''|*[!0-9]*) mc=24 ;; esac
    cmd device_config put activity_manager max_cached_processes "$mc" >> "$LOG" 2>&1 || true
    # switch ro.rh.dexopt.force=0: compile only what is not already up to date (artd skips the rest).
    # With -f every boot recompiled the seven packages below although their odex were current: 63 s of dex2oat on
    # 2-3 cores in the first minute after the desktop (s6 ON guest log, 12:41:22-12:42:25).
    force=-f
    [ "$(getprop ro.rh.dexopt.force)" = "0" ] && force=""
    # switch ro.rh.dexopt.delay_s=N: start that work N s after the desktop, out of the first minute.
    delay=$(getprop ro.rh.dexopt.delay_s)
    case "$delay" in ''|*[!0-9]*) delay=0 ;; esac
    echo "desktop-opt max_cached=$mc force=${force:-none} delay_s=$delay ram_bridge=$(getprop ro.rh.ram_bridge)" >> "$LOG"
    if [ "$(getprop ro.rh.ram_bridge)" = "1" ]; then
        ram_bridge_loop "$mc" &
    else
        cmd activity memory-factor reset >/dev/null 2>&1
        [ "$(getprop ro.rh.cached_limit)" != "1" ] || cached_limit_loop "$mc" &
    fi
    [ "$delay" -gt 0 ] && sleep "$delay"
    # AOT-compile core user-facing desktop apps & providers once SUW finishes (zero boot/SUW contention).
    for pkg in \
        com.android.externalstorage \
        com.google.android.providers.media.module \
        com.google.android.documentsui \
        com.android.virtualization.terminal \
        com.android.chrome \
        com.android.settings \
        com.google.android.apps.nexuslauncher; do
        t0=$(cut -d' ' -f1 /proc/uptime)
        out=$(cmd package compile -m speed $force "$pkg" 2>&1)
        rc=$?
        t1=$(cut -d' ' -f1 /proc/uptime)
        echo "compile pkg=$pkg rc=$rc t0=$t0 t1=$t1 out=$out" >> "$LOG"
    done
    # switch ro.rh.dexopt.pkgs=boot: also compile the packages whose processes start in the first
    # minutes after boot and login (union of the broker's spawns in s1, s6 and s7 round 2). Nothing ships odex for
    # them and first-boot dexopt is skipped, so each of their process starts verifies and JITs at run time. Filter
    # ro.rh.dexopt.boot_filter (default speed-profile: the APKs' own baseline profiles). Never forced: after the
    # first pass artd skips them, so on a retained root this costs one pass; `tab_s9_run.py artcache pull` keeps the
    # result as a prep part for fresh stages.
    if [ "$(getprop ro.rh.dexopt.pkgs)" = "boot" ]; then
        bf=$(getprop ro.rh.dexopt.boot_filter)
        [ -n "$bf" ] || bf=speed-profile
        for pkg in $BOOT_PKGS; do
            t0=$(cut -d' ' -f1 /proc/uptime)
            if [ "$bf" = fa ]; then
                out=$(fa_compile "$pkg")
                rc=$(echo "$out" | sed -n 's/.* rc=\([0-9]*\) .*/\1/p' | tail -1)
            else
                out=$(cmd package compile -m "$bf" "$pkg" 2>&1)
                rc=$?
            fi
            t1=$(cut -d' ' -f1 /proc/uptime)
            echo "compile-boot pkg=$pkg filter=$bf rc=$rc t0=$t0 t1=$t1 out=$out" >> "$LOG"
        done
    fi
    # Bring MediaProvider back into the cached pool, should it have ended during the setup.
    cmd content query --user "$cur_u" --uri content://media/external/file --projection _id >/dev/null 2>&1 || true
    ls -lh /data/misc/apexdata/com.android.art/dalvik-cache/arm64 /data/dalvik-cache/arm64 >> "$LOG" 2>&1 || true
    echo "desktop-opt done uptime=$(cut -d' ' -f1 /proc/uptime)" >> "$LOG"
    echo "done" > "$DONE"
    # Stay as long as the RAM bridge's loop: one that outlives this script becomes init's child, and the broker takes its binder
    # calls for init's.
    wait
    ;;
esac
exit 0
# Undo: cmd device_config delete activity_manager <key> for the three keys; cmd device_config set_sync_disabled_for_tests none;
#       remove the persist.sys.activity_manager_native_boot.* properties (setprop to "" and delete /data/property entries).
# The two no_kill keys and max_cached_processes are handled in ActivityManagerConstants' properties-changed listener
# (AOSP main, raw source read 2026-12-09), so a runtime put takes effect in the same boot. Not verified on a device: the exact `pm art` and `cmd wifi set-metered`
# spellings on this build (run `pm art` and `cmd wifi` with no arguments to list them).

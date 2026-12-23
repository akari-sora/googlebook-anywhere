#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# gbos.setup=skip: what the setup wizard does when it is switched off (ro.setupwizard.mode=DISABLED), done through Android's
# own services before the first HOME: the device and its users count as set up, and the wizard's HOME activity is off. The
# wizard itself takes seconds on the emulated CPU to do only this. Any step that fails is left to the wizard, which still runs.
say() { echo "gbos-provision: $*" > /dev/kmsg; }
w=com.google.android.setupwizard/.SetupWizardActivity
users=0; [ "$(getprop ro.fw.mu.headless_system_user)" = true ] && users="10 0"
# again N COMMAND: until it succeeds, N times, 0.1 s apart (the service or the user may not exist yet)
again() { n=$1; shift; while [ $n -gt 0 ]; do o=$("$@" 2>&1) && return 0; n=$((n - 1)); sleep 0.1; done; say "$*: $o"; return 1; }
is() { cmd user list | grep -q "UserInfo{$1:"; }
# creating a user writes its package states: the state is set after that, and read back
off() { cmd package disable --user $1 $w > /dev/null && ! cmd package query-activities --user $1 --brief -a android.intent.action.MAIN -c android.intent.category.HOME | grep -q "$w"; }
set1() { cmd settings put $1 $2 $3 1 && [ "$(cmd settings get $1 $2 $3)" = 1 ]; }
cmd -w package help > /dev/null 2>&1; cmd -w user help > /dev/null 2>&1; cmd -w settings help > /dev/null 2>&1; say start
for u in $users; do
    again 300 is $u && again 100 set1 "--user $u" secure user_setup_complete && again 100 off $u && say "user $u: set up, wizard off"
done
again 100 set1 "" global device_provisioned && say "done"

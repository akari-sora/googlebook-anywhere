#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# The three things the page may ask the guest, each a fixed word on the console. The answer goes to the kernel log (page/gbos.ts, ask()):
#   desk   is the desktop drawn?   gbos-ask: Taskbar:HAS_DRAWN StatusBar:HAS_DRAWN ... | 1920x1920
#          the windows that have a surface, each with how far its picture is, and the size of the picture the wallpaper has loaded (-1x-1: none yet)
#   wake   draws everything once.  gbos-wake: Result: Parcel(NULL)   the answer comes only when what draws the screen is alive
#   load   the CPUs' times so far  gbos-load: cpu  1234 0 567 ...    the first line of /proc/stat
# Between questions this waits in read() and costs nothing, on later visits too. Whatever else comes is ignored: there is no shell behind it.

# This computer has no lid. Googlebook OS takes that for a closed one, and then switches the built-in keyboard off.
r=$(cmd device_state base-state 2 2>&1) || echo "gbos-lid: $r" > /dev/kmsg

exec 3<> /dev/hvc0 || exit 1
stty -echo <&3
while IFS= read -r q <&3; do
	case $q in
	desk)
		w=$(dumpsys window windows | awk '/Window #[0-9]+ Window\{/ { n = $0; sub(/.* Window\{/, "", n); sub(/\}.*/, "", n); k = split(n, a, /[ .\/]/); name = a[k] }
			match($0, /mDrawState=[A-Z_]+/) { d = substr($0, RSTART + 11, RLENGTH - 11); if (d != "NO_SURFACE") printf "%s:%s ", name, d }')
		p=$(dumpsys activity service com.android.systemui/.wallpapers.ImageWallpaper | sed -n 's/.*bitmap dimensions=\([^ ]*\).*/\1/p')
		echo "gbos-ask: $w| "$p > /dev/kmsg ;;
	wake) r=$(service call SurfaceFlinger 1004 2>&1); echo "gbos-wake: "$r > /dev/kmsg ;;
	load) read -r r < /proc/stat; echo "gbos-load: $r" > /dev/kmsg ;;
	esac
done

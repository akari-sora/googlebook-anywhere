#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# At post-fs-data, before any HAL starts: what the virtual vendor (LineageOS's virt vendor, not part of the official
# image) must give this image. Copies are made in memory and bound over the vendor's file; no image is written.
say() { echo "gbos-postfs: $*" > /dev/kmsg; }
d=/run/gbos-fix; mkdir -p $d
# The vendor's audio strategies name two vibration usages; this framework's AudioAttributes refuses them (Invalid usage
# 1005) and system_server ends in AudioService's constructor.
f=/apex/com.android.hardware.audio/etc/audio_policy_engine_product_strategies.xml
if [ -f $f ]; then
    grep -v '_VIBRATION"' $f > $d/strategies.xml && chmod 644 $d/strategies.xml && chcon u:object_r:vendor_configs_file:s0 $d/strategies.xml
    mount -o bind $d/strategies.xml $f && say "audio strategies without vibration usages"
fi
exit 0

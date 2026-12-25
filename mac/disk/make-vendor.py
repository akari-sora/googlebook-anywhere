#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Our vendor partition: Google's, with the parts for real hardware replaced by ones for the VM. gbos-vm's builder does the work;
this adapts it to this recovery build and adds our changes, each beside its reason."""
import os
import base64
import shutil
import subprocess
import sys
from pathlib import Path

work = Path(__file__).resolve().parent
src = work.parent
out = Path(sys.argv[1]).resolve()
out.mkdir()
scripts = out / "scripts"
shutil.copytree(src / "image", scripts)
artifacts = out / "artifacts"
(artifacts / "mica").mkdir(parents=True)
(artifacts / "graphics-port-review").mkdir()
link_paths = {
    "artifacts/mica-recovery.raw": work / "recovery/vendor.img",
    "artifacts/security-port-review": work / "cuttlefish/security",
    "artifacts/graphics-port-review/extracted": work / "cuttlefish/graphics/extracted",
    "artifacts/graphics-port-review/cf-composer": work / "cuttlefish/graphics/cf-composer",
    "artifacts/cuttlefish-audio-config": work / "cuttlefish/audio-config",
    "artifacts/cuttlefish-bluetooth": work / "cuttlefish/bluetooth",
    "experiments/erofs-utils/1.9.4/bin": Path(os.environ.get("GB_EROFS_BIN", work / "tools/erofs/bin")),
    "experiments/ext4-tools/e2fsprogs/1.47.4/sbin": work / "tools/e2fsprogs/sbin",
}
for relative, target in link_paths.items():
    assert target.exists(), target
    link = out / relative
    link.parent.mkdir(parents=True, exist_ok=True)
    link.symlink_to(target)

# Cuttlefish's allocator gives the colour planes of a YV12 video frame twice the row length Android allows, so a frame could not
# be used as a texture and the app that tried ended. The image gets a corrected copy (patch-minigbm.py).
graphics = out / "artifacts/graphics-port-review/extracted"
stock = graphics.resolve()
graphics.unlink()
shutil.copytree(stock, graphics)
subprocess.run([sys.executable, "-I", work / "patch-minigbm.py", stock / "libminigbm_gralloc.so",
                graphics / "libminigbm_gralloc.so"], check=True)

recipe = scripts / "make_mica_security_port.py"
text = recipe.read_text()
def replace(old, new):
    global text
    if text.count(old) != 1:
        raise ValueError(f"unexpected gbos-vm source at {old!r}")
    text = text.replace(old, new)

replace("off=5647630336;partsize=385949696", "off=0")
adb_key = (work / 'adb-home/adbkey.pub').read_text(encoding='ascii').split()[0]
if len(base64.b64decode(adb_key, validate=True)) != 524:
    raise ValueError('expected an ADB RSA public key')
replace("for n in ['keymint','secureclock','sharedsecret']:",
        f"add('etc/gb-hvf-adb.pub', {f'{adb_key} gb-hvf'+chr(10)!r}.encode(), 'vendor_configs_file')\n"
        "for n in ['keymint','secureclock','sharedsecret']:")
replace("for n in ['keymint','secureclock','sharedsecret']:", """# The Qualcomm ADB guard expects a physical ChromeOS GBB chip.
add('etc/init/init.adbd-killer.rc', b'# The HVF guest uses authenticated TCP ADB.\\n', 'vendor_configs_file')
# Android's USB manager waits 2.5 s for every sound card that was there before it: it learns of cards only from file events
# in /dev/snd and never looks at what is there already (UsbAlsaManager in services.jar). The launcher gives our
# card a USB controller of its own; without access to that bus the manager leaves it alone. Android's sound service opens
# the kernel's sound card 0 itself, as the built-in speaker. This file is read last and has rules for the same nodes.
add('etc/ueventd.qcom.rc', original('etc/ueventd.qcom.rc') + b'\\n/dev/bus/usb/003/*  0600 root root\\n/dev/bus/usb/004/*  0600 root root\\n', 'vendor_configs_file')
# Two waits of init that the VM does not need. The launcher picks with androidboot.gbos_init=fast or =wait.
# 1. 0.2 s for this script, which loads every module of the generic kernel: the list of those to leave out (the kernel's own
#    tests, for example) is on a partition the VM does not have. The same script runs beside init instead. /data is mounted
#    only after it is done: storage encryption may use what it loads. If it can not start, fails or takes more than 10 s, init
#    powers the VM off before the mount, as it does when vold fails.
n = 'bin/system_dlkm_modprobe.sh'
b = original(n)
assert b.startswith(b'#! /vendor/bin/sh\\n') and b.count(b'\\twait\\n\\n\\texit 0\\n') == 1
# Both ways say how many of this script's modules are loaded when it ends, to compare them. (Not all of
# /proc/modules: ueventd and the vendor's own services load others at the same time.)
b = b.replace(b'\\twait\\n\\n', b'''\\twait
\\tnow=" "; while read -r name rest; do now="$now$name "; done < /proc/modules
\\tgot=0; all=0; for module in ${load_modules}; do
\\t\\tname=${module##*/}; name=${name%.ko}; name=${name//-/_}; all=$((all+1))
\\t\\tcase "$now" in *" $name "*) got=$((got+1));; esac
\\tdone
\\techo "GB_HVF_MODULES $got of $all loaded ${1:-before init went on}" > /dev/kmsg

''')
m = metadata(raw, '/' + n, off)
modprobe_label = m['xattrs']['security.selinux'].decode().split(':')[2]
add(n, b.replace(b'\\n', b'\\n[ "$1" = late ] || [ "$(getprop ro.boot.gbos_init)" != fast ] || exit 0\\n', 1), modprobe_label, m['mode'] & 0o7777)
# 2. 0.15 s for six writes of queue/read_ahead_kb: the kernel stops the whole disk for each. bdi/read_ahead_kb is the same
#    value and needs no stop.
ahead = b''.join(b'    write /sys/block/dm-%d/queue/read_ahead_kb 2048\\n' % i for i in range(3))
for n in ('etc/init/hw/init.qti.kernel.rc', 'etc/init/hw/init.qcom.rc'):
    b, label, mode = files.get(n) or (original(n), 'vendor_configs_file', 0o644)
    assert b.count(ahead) == 1, n
    add(n, b.replace(ahead, b''), label, mode)
add('etc/permissions/gb-hvf-board.xml', b'''<?xml version="1.0" encoding="utf-8"?>
<permissions>
    <unavailable-feature name="android.hardware.biometrics.face" />
    <unavailable-feature name="android.hardware.fingerprint" />
</permissions>
''', 'vendor_configs_file')
# The VM has no battery; Android gets a full one on mains power. SystemUI has to find it that way when it starts: a change
# later is a charger being plugged in, and Android celebrates that with 1.5 s of sparkles over the finished login screen.
# (Only Android's own domains may read what init says about a service, so this one runs as `shell`.)
add('bin/gbos-modules-wait.sh', b'''#!/system/bin/sh
until [ "$(getprop init.svc.gbos.modprobe)" = stopped ]; do
  [ $SECONDS -lt 10 ] || exit 1   # init ends the VM: "Restarting system with command 'gbos-modules-late'"
  sleep 0.01
done
''', 'vendor_shell_exec', 0o755)
add('bin/vm-awake.sh', b'''#!/system/bin/sh
# Keep the guest CPU available to USB input after the display goes dark.
# Only restore disabled locks at boot. Never periodically wake the display.
if ! cmd power set-wakelock list | grep -q 'PARTIAL_WAKE_LOCK: .*held=true'; then
  cmd power set-wakelock acquire PARTIAL_WAKE_LOCK || exit 1
fi
if dumpsys power | grep -q 'mGlobalForceDisableWakelocks=true'; then
  cmd power wakeup --restore-wakelocks
fi
cmd power set-wakelock list
''', 'vendor_shell_exec', 0o755)
add('bin/vm-ac-power.sh', b'''#!/system/bin/sh
i=0; until service check battery | grep -q ": found" || [ $i = 500 ]; do i=$((i+1)); sleep 0.02; done
# A dock, not a charger: SystemUI spreads its "charging" sparkles over the screen for every power source but dock and wireless,
# and it can take the power it is born with for a charger being plugged in (it copies the state before its first broadcast).
[ "$(getprop ro.boot.gbos_power)" = early ] && s=dock || s=ac
cmd battery set $s 1
cmd battery set level 100
cmd battery set status 2
cmd battery set present 1
''', 'vendor_shell_exec', 0o755)
add('etc/init/quartz-vm.rc', b'''# The launcher (host/gbos-run.c) sets these two on the kernel command line, each with its own switch.
# Android waits up to 10 s for a security chip this VM does not have, but only for the path to exist. An empty directory
# ends the wait, and every program that opens the chip still fails, as it does without one.
on early-init && property:ro.boot.gbos_tpm0=none
    mkdir /dev/tpm0 0000 root root

# The lock screen is ready long before the animation has played its one still part 120 times and its last part once.
on init && property:ro.boot.gbos_bootanim=off
    setprop debug.sf.nobootanimation 1

on early-init && property:ro.boot.gbos_init=fast
    start gbos.modprobe

on post-fs && property:ro.boot.gbos_init=fast
    exec_start gbos.modprobe.wait
    write /sys/block/dm-0/bdi/read_ahead_kb 2048
    write /sys/block/dm-1/bdi/read_ahead_kb 2048
    write /sys/block/dm-2/bdi/read_ahead_kb 2048

on post-fs && property:ro.boot.gbos_init=wait
    write /sys/block/dm-0/queue/read_ahead_kb 2048
    write /sys/block/dm-1/queue/read_ahead_kb 2048
    write /sys/block/dm-2/queue/read_ahead_kb 2048

on post-fs-data && property:ro.boot.gbos_init=wait
    write /sys/block/dm-0/queue/read_ahead_kb 2048
    write /sys/block/dm-1/queue/read_ahead_kb 2048
    write /sys/block/dm-2/queue/read_ahead_kb 2048

service gbos.modprobe /vendor/bin/system_dlkm_modprobe.sh late
    disabled
    oneshot
    user root
    group root system
    stdio_to_kmsg
    seclabel u:r:vendor_modprobe:s0
    reboot_on_failure reboot,gbos-modules-failed

service gbos.modprobe.wait /system/bin/sh /vendor/bin/gbos-modules-wait.sh
    disabled
    oneshot
    user shell
    group shell
    stdio_to_kmsg
    seclabel u:r:shell:s0
    reboot_on_failure reboot,gbos-modules-late

on zygote-start && property:ro.boot.gbos_power=early
    start vm-ac-power

on init
    setprop sys.use_memfd true

on post-fs-data
    copy /vendor/etc/gb-hvf-adb.pub /data/misc/adb/adb_keys
    chown system shell /data/misc/adb/adb_keys
    chmod 0640 /data/misc/adb/adb_keys
    restorecon /data/misc/adb/adb_keys
    setprop service.adb.tcp.port 5555
    setprop service.adb.listen_addrs tcp:5555
    start adbd

on early-boot
    insmod /system/lib/modules/mii.ko
    insmod /system/lib/modules/usbnet.ko
    insmod /system/lib/modules/cdc_ether.ko

on property:sys.boot_completed=1
    write /dev/kmsg "<0>GB_HVF_BOOT_COMPLETED"
    start vm-ac-power
    setprop service.adb.tcp.port 5555
    setprop service.adb.listen_addrs tcp:5555
    restart adbd
    stop timberslide
    stop android.system.desktop.security.gscd
    stop trusty_security_protected_vm_launcher

on property:sys.boot_completed=1 && property:ro.boot.gbos_idle=guard
    start vm-awake

service vm-awake /system/bin/sh /vendor/bin/vm-awake.sh
    disabled
    oneshot
    user shell
    group shell
    seclabel u:r:shell:s0

service vm-ac-power /system/bin/sh /vendor/bin/vm-ac-power.sh
    disabled
    oneshot
    user shell
    group shell
    seclabel u:r:shell:s0
''', 'vendor_configs_file')
for n in ['keymint','secureclock','sharedsecret']:""")
replace("add(n,b,'vendor_configs_file')\nn='etc/selinux/vendor_file_contexts'", """b=b.replace(b'on property:vendor.all.modules.ready=1\\n   # Late attach', b'on property:vendor.all.modules.ready=1 && property:ro.boot.vm.qti_subsystems=1\\n   # Late attach')
add(n,b,'vendor_configs_file')
n='etc/fstab.android-desktop'
fstab=original(n).decode()
fstab='\\n'.join(line for line in fstab.splitlines() if not line.startswith(tuple('/dev/block/by-name/' + part + ' ' for part in ('persist','modem','dsp','bluetooth'))))+'\\n'
add(n,fstab.encode(),'vendor_configs_file')
n='etc/selinux/vendor_file_contexts'""")
replace("n='etc/selinux/vendor_file_contexts'", """n='etc/selinux/vendor_property_contexts'
b=original(n)
key=b'service.adb.listen_addrs'
if not any(line.split()[:1]==[key] for line in b.splitlines()):
 b+=b'\\nservice.adb.listen_addrs u:object_r:adbd_config_prop:s0 exact string\\n'
add(n,b,'vendor_configs_file')
n='etc/selinux/vendor_file_contexts'""")
replace("# APFS clone is a separate regular file; writes copy-on-write, not shared writes.", """# make-disk.py makes the disk, from partitions it has checked.
print(O / 'vendor.erofs')
sys.exit(0)
# APFS clone is a separate regular file; writes copy-on-write, not shared writes.""")
recipe.write_text(text)

control = scripts / 'guest_host_control.sh'
diag = r'''    VM_QUARTZ_DIAG)
      echo "GB_HVF boot=$(getprop sys.boot_completed) adb=$(getprop init.svc.adbd) adb_tcp=$(getprop service.adb.tcp.port) listen=$(getprop service.adb.listen_addrs) transport=$(getprop service.adb.transport) secure=$(getprop ro.adb.secure) memfd=$(getprop sys.use_memfd)"
      ip -brief addr 2>&1 | cut -c1-120
      ss -ltn 2>&1 | grep -E '5555|denied' | head -8
      grep -E '^(mii|usbnet|cdc_ether|virtio_net) ' /proc/modules
      settings get global device_provisioned
      ;;
    VM_TIME\ [0-9]*)
      # After a pause the guest's wall clock is behind: take the host's time now, then let Android ask its time server.
      timeout 5 cmd alarm set-time "${line#VM_TIME }"; echo "VM_CONTROL time $(date +%s.%N)"
      timeout 5 cmd network_time_update_service force_refresh >/dev/null ;;
    VM_LOCK)
      # The window was closed: show the lock screen before the VM is paused. Only a clear "no" from Android means that
      # there is no PIN; no answer or an odd one is treated like a PIN. 75 and 30 are IWindowManager's lockNow and
      # isKeyguardLocked in rel8 (17068098); that it is locked is believed only after asking.
      # First everything to the disk: the Mac may lose power while the VM is parked.
      timeout 1 sync
      user=$(timeout 2 cmd activity get-current-user)
      secure=$(timeout 2 locksettings is-user-secure --user "$user")
      if [ "$user" = 0 ] && [ "$secure" = false ]; then echo "VM_CONTROL lock-none login screen"   # nobody is logged in
      elif [ "$secure" != false ]; then
        service call window 75 i32 0 >/dev/null
        for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
          case "$(service call window 30)" in *"00000000 00000001"*) echo "VM_CONTROL locked"; return ;; esac
          sleep 0.05
        done
        echo "VM_CONTROL lock-failed"
      else echo "VM_CONTROL lock-none"; fi ;;
'''
text = control.read_text()
replace('    VM_STATUS)\n', diag + '    VM_STATUS)\n')
# The start picture on the host stands until this line: Android has drawn its first screen, the login or the setup.
replace('echo VM_CONTROL_READY\n', '''echo VM_CONTROL_READY
(logcat -b events -m 1 -s wm_activity_launch_time:I >/dev/null </dev/null && echo VM_LOGIN_READY) &
''')
control.write_text(text)

policy_src = (src / "tools-src/guest_graphics_memfd_policy.c").read_text()
policy_prefix = work / "src/libsepol-3.11"
set_properties = r''' const char *properties[]={"adbd_config_prop","use_memfd_prop"};
 type_datum_t *vendor_init=hashtab_search(p.p_types.table,"vendor_init");
 class_datum_t *property_service=hashtab_search(p.p_classes.table,"property_service");
 if(!vendor_init||!property_service)return 11;
 perm_datum_t *set=hashtab_search(property_service->permissions.table,"set");
 if(!set||!set->s.value||set->s.value>32)return 12;
 for(unsigned i=0;i<sizeof(properties)/sizeof(*properties);i++) {
  type_datum_t *property=hashtab_search(p.p_types.table,properties[i]);
  if(!property)return 13;
  avtab_key_t key={.source_type=vendor_init->s.value,.target_type=property->s.value,.target_class=property_service->s.value,.specified=AVTAB_ALLOWED};
  avtab_datum_t *old=avtab_search(&p.te_avtab,&key);
  avtab_datum_t val={.data=1U<<(set->s.value-1)};
  if(old)old->data|=val.data;else if(avtab_insert(&p.te_avtab,&key,&val))return 14;
  printf("allow vendor_init %s:property_service set;\n",properties[i]);
 }
 const struct { const char *class_name, *permission; } adb_key_rules[] = {
  {"dir", "getattr"}, {"dir", "search"}, {"dir", "write"}, {"dir", "add_name"},
  {"file", "create"}, {"file", "open"}, {"file", "write"},
  {"file", "getattr"}, {"file", "setattr"}, {"file", "relabelfrom"}, {"file", "relabelto"}
 };
 type_datum_t *adb_keys=hashtab_search(p.p_types.table,"adb_keys_file");
 if(!adb_keys)return 15;
 for(unsigned i=0;i<sizeof(adb_key_rules)/sizeof(*adb_key_rules);i++) {
  class_datum_t *cls=hashtab_search(p.p_classes.table,adb_key_rules[i].class_name);
  if(!cls)return 16;
  perm_datum_t *permission=hashtab_search(cls->permissions.table,adb_key_rules[i].permission);
  if(!permission&&cls->comdatum)permission=hashtab_search(cls->comdatum->permissions.table,adb_key_rules[i].permission);
  if(!permission||!permission->s.value||permission->s.value>32)return 17;
  avtab_key_t key={.source_type=vendor_init->s.value,.target_type=adb_keys->s.value,.target_class=cls->s.value,.specified=AVTAB_ALLOWED};
  avtab_datum_t *old=avtab_search(&p.te_avtab,&key);
  avtab_datum_t val={.data=1U<<(permission->s.value-1)};
  if(old)old->data|=val.data;else if(avtab_insert(&p.te_avtab,&key,&val))return 18;
 }
'''
needle = ' f.fp=fopen(argv[2],"wb");'
assert policy_src.count(needle) == 1
policy_c = scripts / "quartz_policy.c"
policy_c.write_text(policy_src.replace(needle, set_properties + needle))
tools = out / "tools"
tools.mkdir()
subprocess.run(["clang", "-O2", f"-I{policy_prefix / 'include'}", policy_c,
                policy_prefix / "src/libsepol.a", "-o", tools / "guest_graphics_memfd_policy"], check=True)
flags = ("--graphics", "--audio", "--vm-compat", "--locksettings", "--quiet-diagnostics",
         "--venus", "--vulkan-desktop", "--quiet-absent-hardware", "--host-control",
         "--bluetooth")
assert "--offline-desktop" not in flags
# "rel8" is only the name of the output folder. The comments inside the files above are part of the image and of its hash.
subprocess.run([sys.executable, recipe, "rel8", *flags], check=True,
               env=dict(os.environ, GOOGLEBOOK_GUEST_DIR=str(work / "guest"),
                        GOOGLEBOOK_TOOLS_DIR=str(tools)))

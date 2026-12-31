#!/system/bin/sh
# On headless system user 0, SetupWizard can remain in lifecycleName="default" after
# a full secondary user finishes provisioning, causing PairingBootReceiver to re-hold
# StatusBarManager mDisabled1=0x03A50000 across login. When u0 and device are already
# provisioned, finish u0's stale prefs in-place and disable/stop SetupWizard on user 0.
exec > /data/rh/log/rhsuwguard.log 2>&1
u0=$(settings --user 0 get secure user_setup_complete 2>/dev/null)
dp=$(settings get global device_provisioned 2>/dev/null)
echo "rhsuwguard: user_setup_complete=$u0 device_provisioned=$dp"
[ "$u0" = "1" ] && [ "$dp" = "1" ] || exit 0
f=/data/user_de/0/com.google.android.setupwizard/shared_prefs/SetupWizardLocalPrefs.xml
if [ -f "$f" ] && grep -q '>default<' "$f"; then
  updated=$(sed 's|>default<|>deferred-notification<|' "$f")
  [ -n "$updated" ] && printf '%s\n' "$updated" > "$f"
  echo "rhsuwguard: updated $f"
fi
pm disable-user --user 0 com.google.android.setupwizard
am force-stop --user 0 com.google.android.setupwizard
echo "rhsuwguard: done"

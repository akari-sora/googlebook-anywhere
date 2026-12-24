#!/usr/bin/env python3
"""launcher-start.sh against a stand-in adb: the order of the blocks, the times it reads, what it does when a start is not
seen, and that the app's compile state is reset however it ends. Nothing here reaches a device."""
import os, re, signal, subprocess, sys, tempfile, time, unittest
from pathlib import Path

SCRIPT = Path(os.environ.get("KANO_HARNESS_DIR") or Path(__file__).resolve().parents[2] / "tools/harness") / "launcher-start.sh"
APP = "com.google.android.apps.nexuslauncher"
ADB = r'''#!/bin/bash
# adb -s SERIAL shell WORDS...: every call is logged; the n-th start (force-stop) puts the n-th line of times into the log
[ "$1 $2 $3" = "-s emulator-1 shell" ] || { echo "unexpected: $*" >&2; exit 1; }
shift 3; echo "$*" >> "$STUB/calls"
starts=$(grep -c "^am force-stop" "$STUB/calls")
case "$*" in
    "am get-current-user") echo 10 ;;
    "getprop ro.build.version.incremental") echo 16452207 ;;
    "getprop ro.boot.gbos_release") echo 0.3.7 ;;
    "dumpsys activity activities") cat "$STUB/front" ;;
    "dumpsys package dexopt") printf '  [%s]\n    path: x\n      x86_64: [status=%s] [reason=%s] [primary-abi]\n' "$APP" $(cat "$STUB/state") ;;
    "cmd package compile --reset $APP") echo "speed-profile prebuilt" > "$STUB/state"; echo Success ;;
    "cmd package compile -m verify -f $APP") echo "verify cmdline" > "$STUB/state"; echo Success ;;
    "logcat -c") echo "$starts" > "$STUB/cleared" ;;
    "logcat -d -s ActivityTaskManager:I")
        head -n "$starts" "$STUB/times" | tail -n +$(($(cat "$STUB/cleared" 2>/dev/null || echo 0) + 1)) | while read -r t; do
            [ "$t" = none ] || printf 'I ActivityTaskManager: Displayed %s/.NexusLauncherActivity for user 10: %s\r\n' "$APP" "$t"
        done ;;
esac
'''


class LauncherStart(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory(); self.addCleanup(d.cleanup); self.d = Path(d.name)
        (self.d / "bin").mkdir()
        for name, text in (("adb", ADB), ("sleep", '#!/bin/bash\n[ ! -e "$STUB/slow" ] || exec /bin/sleep 0.2\n')):
            (self.d / "bin" / name).write_text(text); (self.d / "bin" / name).chmod(0o755)
        (self.d / "front").write_text(f"  topResumedActivity=ActivityRecord{{1 u10 {APP}/.NexusLauncherActivity t1}}\n")
        (self.d / "state").write_text("speed-profile prebuilt\n"); (self.d / "calls").write_text("")
        self.env = dict(os.environ, PATH=f"{self.d}/bin:{os.environ['PATH']}", STUB=str(self.d), APP=APP)

    def start(self, times, n=2):
        (self.d / "times").write_text("\n".join(times) + "\n")
        return subprocess.Popen(["bash", str(SCRIPT), "emulator-1", str(n)], cwd=self.d, env=self.env, text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True)

    def run_it(self, times, n=2):
        p = self.start(times, n); out = p.communicate(timeout=60)[0]
        return p.returncode, out, (self.d / "calls").read_text().splitlines()

    def test_order_times_and_medians(self):
        rc, out, calls = self.run_it(["+834ms", "+800ms", "+1s234ms", "+1s5ms", "+2s0ms", "+1s100ms", "+790ms", "+850ms (total +3s1ms)"])
        self.assertEqual(rc, 0, out)
        self.assertIn("Google build 16452207, project release 0.3.7", out)
        self.assertEqual(re.findall(r"^([AB]) (\d+|none)$", out, re.M), [("A", "834"), ("A", "800"), ("B", "1234"), ("B", "1005"),
                         ("B", "2000"), ("B", "1100"), ("A", "790"), ("A", "850")])
        self.assertEqual(re.findall(r"^([AB]): status=(\S+)\] \[reason=(\S+)$", out, re.M), [("A", "speed-profile", "prebuilt"),
                         ("B", "verify", "cmdline"), ("B", "verify", "cmdline"), ("A", "speed-profile", "prebuilt")])
        self.assertIn("A: 4 starts, median 800 ms, 790 to 850", out)
        self.assertIn("B: 4 starts, median 1100 ms, 1005 to 2000", out)
        self.assertEqual(sum(c == f"am force-stop --user 10 {APP}" for c in calls), 8)
        self.assertEqual(calls[-1], f"cmd package compile --reset {APP}")
        files = list(self.d.glob("launcher-start.*.txt"))
        self.assertEqual([len(f.read_text().splitlines()) for f in files], [8])

    def test_a_start_that_is_not_seen_is_no_time(self):
        rc, out, _ = self.run_it(["+834ms", "none", "none", "none", "none", "none", "+900ms", "+850ms"])
        self.assertEqual(rc, 0, out)
        self.assertEqual(out.count("A none"), 1); self.assertEqual(out.count("B none"), 4)
        self.assertIn("A: 3 starts, median 850 ms, 834 to 900", out)
        self.assertIn("B: no start seen", out)

    def test_launcher_not_in_front_changes_nothing(self):
        (self.d / "front").write_text("  topResumedActivity=ActivityRecord{1 u10 com.android.settings/.Settings t1}\n")
        rc, out, calls = self.run_it(["+834ms"] * 8)
        self.assertEqual(rc, 1); self.assertIn("the launcher is not in front", out)
        self.assertFalse([c for c in calls if "compile" in c or "force-stop" in c])

    def test_compile_state_is_reset_when_it_is_stopped(self):
        for sig in (signal.SIGINT, signal.SIGTERM):
            with self.subTest(sig=sig):
                (self.d / "calls").write_text(""); (self.d / "slow").write_text("")
                p = self.start(["+834ms"] * 2 + ["none"] * 6)
                end = time.time() + 40
                while time.time() < end and "compile -m verify" not in (self.d / "calls").read_text(): time.sleep(0.05)
                time.sleep(0.5); os.killpg(p.pid, sig); p.communicate(timeout=60)
                self.assertNotEqual(p.returncode, 0)
                self.assertEqual((self.d / "calls").read_text().splitlines()[-1], f"cmd package compile --reset {APP}")
                self.assertEqual((self.d / "state").read_text(), "speed-profile prebuilt\n")


if __name__ == "__main__":
    unittest.main()

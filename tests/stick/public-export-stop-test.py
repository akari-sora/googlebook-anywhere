#!/usr/bin/env python3
"""tests/stick/public-export-test.py leaves nothing behind when it is stopped or fails: no folder, no process. Linux, git."""
import os
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

TEST = Path(__file__).resolve().with_name("public-export-test.py")
# A copy that make-public.sh made. There the export test has nothing to scan and ends at once, before it could be stopped.
# In the private repository this file cannot switch the test off: the export test fails when it finds it there.
PUBLIC = TEST.parents[2] / "tools/release/PUBLIC-EXPORT"


def inside(top):
    """The processes that work in that folder"""
    out = []
    for p in Path("/proc").glob("[0-9]*"):
        try:
            if os.readlink(p / "cwd").startswith(str(top)):
                out.append((p / "cmdline").read_bytes().replace(b"\0", b" ").decode(errors="replace"))
        except OSError:
            pass                                                 # it ended, or it is not ours
    return out


class Stop(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory(prefix="export-stop-test.")
        self.addCleanup(d.cleanup)
        self.top = Path(d.name).resolve()

    def start(self, script=TEST):
        p = subprocess.Popen([sys.executable, "-I", str(script)], env=os.environ | {"TMPDIR": str(self.top)}, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True)
        self.addCleanup(p.stdout.close)
        self.addCleanup(p.kill)
        return p

    @unittest.skipIf(PUBLIC.is_file(), "the public tree: the export test ends at once here")
    def test_stopped(self):
        """at its first folder, inside its first clones, and while a test runs inside the test"""
        for name, num, there in (("SIGTERM", signal.SIGTERM, lambda: list(self.top.glob("gbos-public-run-*"))),
                                 ("SIGINT", signal.SIGINT, lambda: list(self.top.glob("gbos-public-run-*/gbos-public-*/*/.git/HEAD"))),
                                 ("SIGHUP", signal.SIGHUP, lambda: any("public-export-test.py" in x for x in inside(self.top))),
                                 ("SIGTERM later", signal.SIGTERM, lambda: any("public-export-test.py" in x for x in inside(self.top)))):
            with self.subTest(name):
                p = self.start()
                end = time.monotonic() + 120
                while not there():
                    self.assertIsNone(p.poll(), "it ended before it got that far")
                    self.assertLess(time.monotonic(), end, "it never got that far")
                    time.sleep(0.01)
                p.send_signal(num)
                self.assertEqual((p.wait(timeout=30), os.listdir(self.top), inside(self.top)), (128 + num, [], []))

    def test_a_failed_check(self):
        """a copy that lies in no repository: it fails, and its folder goes"""
        copy = self.top / "copy/tests/stick/public-export-test.py"
        copy.parent.mkdir(parents=True)
        copy.write_bytes(TEST.read_bytes())
        p = self.start(copy)
        self.assertEqual(p.wait(timeout=60), 1)
        self.assertIn("missing tools/release/private-patterns.txt", p.stdout.read())
        self.assertEqual(os.listdir(self.top), ["copy"])


if __name__ == "__main__":
    unittest.main()

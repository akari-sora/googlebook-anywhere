#!/usr/bin/env python3
"""builder/lib/project_release.py: the release number of the source tree, and its line in an initrd's bootconfig."""
import re
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "builder/lib"))
import project_release as pr


def initrd(config, ramdisk=b"ramdisk\0\1", checksum=0):
    return ramdisk + config + struct.pack("<II", len(config), (sum(config) + checksum) & 0xFFFFFFFF) + b"#BOOTCONFIG\n"


class ProjectReleaseTests(unittest.TestCase):
    def test_line_is_added_and_the_rest_is_unchanged(self):
        old = b"androidboot.slot_suffix=_a\nandroidboot.x=1\n"
        self.assertEqual(pr.add(initrd(old), "0.3.6"), initrd(old + b"androidboot.gbos_release=0.3.6\n"))

    def test_bad_bootconfig_is_refused(self):
        good = b"androidboot.slot_suffix=_a\n"
        for name, data in (("none", b"ramdisk"), ("only the magic", b"#BOOTCONFIG\n"), ("checksum", initrd(good, checksum=1)),
                           ("size", struct.pack("<II", 99, 0) + b"#BOOTCONFIG\n"), ("empty", initrd(b"")),
                           ("no final newline", initrd(good[:-1])), ("a release already", pr.add(initrd(good), "0.3.5"))):
            with self.subTest(name):
                self.assertRaises(ValueError, pr.add, data, "0.3.6")

    def test_version_file(self):
        with tempfile.TemporaryDirectory() as d:
            for text in ("0.3.6", "v0.3.6\n", "0.3\n", "0.3.06\n", "0.3.6-rc1\n", "0.3.6\n0.3.7\n", "\n", ""):
                (Path(d) / "VERSION").write_text(text)
                with self.subTest(text):
                    self.assertRaises(ValueError, pr.read, d)
            (Path(d) / "VERSION").write_text("1.20.3\n")
            self.assertEqual(pr.read(d), "1.20.3")

    def test_version_is_not_behind_the_release_notes(self):
        first = (ROOT / "docs/RELEASE-NOTES.md").read_text(encoding="utf-8").splitlines()[0]
        notes = re.fullmatch(r"# Googlebook Anywhere v(\d+\.\d+\.\d+)( .*)?", first).group(1)
        number = lambda text: tuple(int(part) for part in text.split("."))
        self.assertGreaterEqual(number(pr.read(ROOT)), number(notes), "VERSION must be raised after a release")

    def test_builder_adds_it(self):
        text = (ROOT / "builder/image.py").read_text()
        self.assertEqual(text.count("project_release.add(src, RELEASE)"), 1)
        self.assertLess(text.index("project_release.add(src, RELEASE)"), text.index('(OUT / "initrd.img").write_bytes('))


if __name__ == "__main__":
    unittest.main()

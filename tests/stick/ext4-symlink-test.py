#!/usr/bin/env python3
"""Exercise fast and extent-backed symlinks at the ext4 60-byte boundary."""
import importlib.util
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[2]
PATH = REPO / "install/stick/stick-ext4.py"
spec = importlib.util.spec_from_file_location("stick_ext4_symlink_test", PATH)
ext4 = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ext4)


class Ext4SymlinkBoundary(unittest.TestCase):
    @unittest.skipUnless(shutil.which("e2fsck"), "e2fsck is not installed")
    def test_59_60_61_byte_targets_roundtrip_and_clean_fs(self):
        with tempfile.TemporaryDirectory(prefix="gbos-ext4-symlink-") as tmp:
            base = Path(tmp)
            root = base / "root"
            root.mkdir()
            targets = {f"link-{n}": "x" * n for n in (59, 60, 61)}
            for name, target in targets.items():
                (root / name).symlink_to(target)
            image = base / "maint.img"
            fd = os.open(image, os.O_RDWR | os.O_CREAT | os.O_EXCL, 0o600)
            try:
                size = ext4.BLOCKS * ext4.BLOCK
                os.ftruncate(fd, size)
                ext4.write_tree(fd, 0, size, root)
                os.fsync(fd)
                for name, target in targets.items():
                    mode, uid, gid, data, is_link = ext4.read_path(fd, 0, size, name)
                    self.assertTrue(is_link)
                    self.assertTrue(stat.S_ISLNK(mode))
                    self.assertEqual((uid, gid), (0, 0))
                    self.assertEqual(data, target.encode())
            finally:
                os.close(fd)
            result = subprocess.run(["e2fsck", "-fn", str(image)],
                                    text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

            # A 60-byte link without EXTENTS_FL must be refused even if its
            # inode block happens to contain an otherwise valid extent header.
            fd = os.open(image, os.O_RDWR)
            try:
                inode = ext4.read_inode(fd, 0, 2)
                root_size = struct.unpack_from("<I", inode, 4)[0]
                runs = ext4.parse_extents(fd, 0, inode[40:100])
                blob = ext4.read_blocks(fd, 0, runs, root_size)
                numbers = [item[0] for item in ext4.dir_entries(blob) if item[2] == "link-60"]
                self.assertEqual(len(numbers), 1)
                number = numbers[0]
                group, index = divmod(number - 1, ext4.IPG)
                inode_table = ext4.group_fields(group)[-1]
                offset = inode_table * ext4.BLOCK + index * ext4.INODE_SIZE
                raw = ext4.read_inode(fd, 0, number)
                flags = struct.unpack_from("<I", raw, 32)[0]
                self.assertTrue(flags & ext4.EXTENTS_FL)
                os.pwrite(fd, struct.pack("<I", flags & ~ext4.EXTENTS_FL), offset + 32)
                with self.assertRaisesRegex(ext4.Ext4Error, "fast symlink"):
                    ext4.read_path(fd, 0, size, "link-60")
            finally:
                os.close(fd)


if __name__ == "__main__":
    unittest.main()

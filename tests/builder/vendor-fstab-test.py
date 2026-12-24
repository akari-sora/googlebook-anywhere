#!/usr/bin/env python3
"""builder/lib/vendor_fstab.py: every vold-managed fstab entry is removed and nothing else changes.

Every line below is made up. The three VOLD lines have the shape of an entry for vold: a pattern of device paths, "auto" as
mount point and as file system, mount options, and voldmanaged= among the flags, with uneven spaces in between.
"""
import contextlib
import io
import re
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "builder" / "lib"))
import vendor_fstab  # noqa: E402

VOLD = [
    "/devices/*/card_slot*   auto  auto    noexec voldmanaged=card7:auto",
    "/devices/*/disk/extra[2-5]*/*  auto auto   noexec voldmanaged=card8:auto",
    "/devices/*/stick_port*    auto   auto noexec voldmanaged=stick:auto",
]
OTHER = [
    "# stand-in header comment",
    "/dev/block/by-name/metadata /metadata ext4 noatime,nosuid,nodev wait,formattable,first_stage_mount",
    "",
    "/dev/block/by-name/userdata /data f2fs nodev,noatime,nosuid,discard latemount,wait,check,quota,formattable",
    "# voldmanaged=usb:auto in a comment is not an entry",
]


class DropVoldManaged(unittest.TestCase):
    def test_all_vold_entries_go_and_the_rest_is_unchanged(self):
        text = "\n".join(OTHER[:2] + VOLD[:2] + OTHER[2:4] + VOLD[2:] + OTHER[4:]) + "\n"
        out, removed = vendor_fstab.drop_voldmanaged(text)
        self.assertEqual(removed, VOLD)
        self.assertEqual(out, "\n".join(OTHER) + "\n")

    def test_flag_among_other_flags(self):
        line = "/devices/*/sata* auto auto defaults encryptable=userdata,voldmanaged=sata:auto,noemulatedsd"
        out, removed = vendor_fstab.drop_voldmanaged(OTHER[1] + "\n" + line + "\n")
        self.assertEqual(removed, [line])
        self.assertEqual(out, OTHER[1] + "\n")

    def test_unknown_device_class_is_removed_too(self):
        line = "/devices/platform/*/ufs* auto auto defaults voldmanaged=ufs:auto"
        _out, removed = vendor_fstab.drop_voldmanaged(line + "\n")
        self.assertEqual(removed, [line])

    def test_flag_outside_the_flags_field_stops_the_build(self):
        for bad in ("/devices/*/x auto auto voldmanaged=x:auto",          # 4 fields: no fs_mgr flags field
                    "/devices/*/x auto auto defaults,voldmanaged=x:auto"):  # glued into the mount options
            with self.assertRaises(ValueError, msg=bad):
                vendor_fstab.drop_voldmanaged(OTHER[1] + "\n" + bad + "\n")

    def test_no_entries_is_a_no_op(self):
        text = "\n".join(OTHER) + "\n"
        self.assertEqual(vendor_fstab.drop_voldmanaged(text), (text, []))

    def run_vendor_sh_block(self, fstab):
        """Run the fstab block of builder/vendor.sh as it is written there on a vendor tree with this fstab."""
        src = (Path(__file__).resolve().parents[2] / "builder" / "vendor.sh").read_text()
        start, end = 'fst = tree / "etc/fstab.android-desktop"\n', "fst.write_text(ft)\n"
        self.assertEqual((src.count(start), src.count(end)), (1, 1))
        block = src[src.index(start):src.index(end) + len(end)]
        with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(io.StringIO()) as out:
            tree = Path(tmp)
            (tree / "etc").mkdir()
            (tree / "etc/fstab.android-desktop").write_text(fstab)
            exec(compile(block, "vendor.sh fstab block", "exec"), {"tree": tree, "_re": re})
            return (tree / "etc/fstab.android-desktop").read_text(), out.getvalue()

    # a userdata entry with the words that the block looks for, the options it drops and made-up flags around them
    USERDATA = ("/dev/block/by-name/userdata /data ext4 rw,nodev,noatime,nosuid,errors=panic flag1,flag2,"
                "fileencryption=one:two,keydirectory=/some/folder,checkpoint=block,flag3")

    def test_vendor_sh_block_removes_every_vold_entry(self):
        fstab, log = self.run_vendor_sh_block("\n".join([OTHER[1], self.USERDATA] + VOLD) + "\n")
        self.assertEqual(fstab, OTHER[1] + "\n/dev/block/by-name/userdata /data f2fs nodev,noatime,nosuid,discard "
                         "flag1,flag2,flag3\n")
        self.assertIn("fstab: removed 3 vold-managed entries: ", log)

    def test_vendor_sh_block_stops_on_a_malformed_vold_entry(self):
        with self.assertRaisesRegex(SystemExit, "voldmanaged= is still present"):
            self.run_vendor_sh_block(self.USERDATA + "\n/devices/*/x auto auto voldmanaged=x:auto\n")


if __name__ == "__main__":
    unittest.main()

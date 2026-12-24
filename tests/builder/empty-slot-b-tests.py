#!/usr/bin/env python3
"""GBOS_EMPTY_SLOT_B: only system_b's content goes; the partition, its size and everything else stay. No Google data."""
import ast, hashlib, os, random, struct, sys, tempfile, unittest, uuid, zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "builder/lib"))
import empty_slot_b as e

# the fake disk layout and super of the updater's own tests
MIB = 1 << 20
wanted = {"LAYOUT", "ESP_T", "LIN_T", "VBM_T", "DYN", "gpt_bytes", "lp_super", "rnd"}
nodes = [n for n in ast.parse((ROOT / "tests/update/selftest.py").read_text()).body
         if getattr(n, "name", None) in wanted or isinstance(n, ast.Assign) and getattr(n.targets[0], "id", None) in wanted]
fake = dict(hashlib=hashlib, random=random, struct=struct, uuid=uuid, zlib=zlib, MIB=MIB)
exec(compile(ast.Module(body=nodes, type_ignores=[]), "selftest.py", "exec"), fake)
assert wanted <= set(fake), wanted - set(fake)


def image(path, other=4 * MIB, edit=lambda sup: sup):
    """A disk image like a release. Returns (super's offset, system_b's range in the image)."""
    size = (2 + sum(m for _, m in fake["LAYOUT"])) * MIB
    parts, pos = [], 2048
    for n, m in fake["LAYOUT"]:
        parts.append((n, pos, pos + m * 2048 - 1, fake["LIN_T"], str(uuid.UUID(bytes=fake["rnd"](n, 16), version=4)), 0))
        pos += m * 2048
    head, tail = fake["gpt_bytes"](parts, size, str(uuid.UUID(int=7)))
    start = {p[0]: p[1] * 512 for p in parts}
    data = {k: fake["rnd"](k, v * MIB) for k, v in fake["DYN"].items()}
    sup = fake["lp_super"](40 * MIB, data, fake["rnd"]("other", other))
    img = bytearray(fake["rnd"]("disk", MIB) * (size // MIB))        # nothing outside system_b is zero by chance
    img[:len(head)], img[-len(tail):] = head, tail
    img[start["super"]:start["super"] + len(sup)] = edit(bytearray(sup))
    path.write_bytes(img)
    at = start["super"] + MIB + sum(len(d) for d in data.values())   # after the slot a partitions, each whole MiB
    return start["super"], (at, other)


class EmptySlotB(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.img = Path(self.dir.name) / "x.img"
        self.open = os.listdir("/proc/self/fd") if os.path.isdir("/proc/self/fd") else None

    def tearDown(self):                                              # the update engine is loaded into this process
        if self.open is not None:
            self.assertEqual(len(os.listdir("/proc/self/fd")), len(self.open), "a file was left open")

    def test_option(self):
        self.assertFalse(e.enabled({}))
        self.assertFalse(e.enabled({"GBOS_EMPTY_SLOT_B": ""}))
        self.assertTrue(e.enabled({"GBOS_EMPTY_SLOT_B": "1"}))
        for value in ("0", "yes", " 1"):
            with self.assertRaises(ValueError):
                e.enabled({"GBOS_EMPTY_SLOT_B": value})

    def test_only_the_content_goes(self):
        for hole in (e.punch, lambda *a: False):       # a hole where the file system can, zeros where it cannot
            _, (off, length) = image(self.img)
            before = self.img.read_bytes()
            self.assertNotEqual(before[off:off + length], bytes(length))
            self.assertEqual(e.empty(self.img, hole), length)
            after = self.img.read_bytes()
            self.assertEqual(after[off:off + length], bytes(length))
            self.assertEqual((after[:off], after[off + length:]), (before[:off], before[off + length:]))
            self.assertEqual(e.empty(self.img, hole), length)      # again: nothing left to do, same result
            self.assertEqual(self.img.read_bytes(), after)

    def test_a_write_that_does_not_arrive_is_noticed(self):
        image(self.img)
        with self.assertRaisesRegex(SystemExit, "not empty"):
            e.empty(self.img, lambda *a: True)

    def refused(self, text, **kw):
        image(self.img, **kw)
        before = self.img.read_bytes()
        with self.assertRaisesRegex(SystemExit, text):
            e.empty(self.img)
        self.assertEqual(self.img.read_bytes(), before)

    def test_refusals_leave_the_image_alone(self):
        def damaged(sup):
            sup[12288 + 300] ^= 1                                  # one table copy of six
            return sup
        self.refused("copies of the partition table differ|damaged", edit=damaged)

        def renamed(sup):
            for at in range(12288, 12288 + 6 * 65536, 65536):      # the content belongs to another slot b partition
                hdr = bytearray(sup[at:at + 256])
                n = struct.unpack_from("<I", hdr, 44)[0]
                t = bytearray(sup[at + 256:at + 256 + n]).replace(b"system_b\0", b"systex_b\0").replace(
                    b"vendor_b\0", b"system_b\0")
                hdr[48:80] = hashlib.sha256(t).digest(); hdr[12:44] = bytes(32)
                hdr[12:44] = hashlib.sha256(hdr).digest()
                sup[at:at + 256], sup[at + 256:at + 256 + n] = hdr, t
            return sup
        self.refused("slot b holds .*systex_b", edit=renamed)

        def no_super(sup):
            return bytearray(len(sup))
        self.refused("GBOS_EMPTY_SLOT_B: super", edit=no_super)

    def test_image_step(self):
        """image.py empties the image before it takes the hash that the self-tests and the record use."""
        source = (ROOT / "builder/image.py").read_text()
        step, first_hash = source.index("empty_slot_b.empty(IMG)"), source.index("\nbefore = sha256(IMG)")
        self.assertLess(step, first_hash)
        self.assertEqual(source.count("empty_slot_b.empty("), 1)


if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
"""FatCheck of install/gbos-update.py: what it finds on a damaged boot partition, and what a repair would write. The other
readers are mtools and fsck.fat. usage: fat-check-test.py [cases of random damage [seed]]"""
import importlib.util
import multiprocessing
import os
import random
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cuts import Cuts
from fat_damage import ENV, FILES, SIZE, Vol, damage, sh, volume

spec = importlib.util.spec_from_file_location("gbu", os.environ.get("GBOS_UPDATE_ENGINE") or
                                              Path(__file__).resolve().parents[2] / "install/gbos-update.py")
gbu = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gbu)
NUMBERS = [int(sys.argv.pop(1)) for x in sys.argv[1:3] if x.isdigit()]
CASES, SEED = (NUMBERS + [600, 20261223][len(NUMBERS):])
LAST = 0x0FFFFFFF
if not all(map(shutil.which, ("mkfs.fat", "fsck.fat", "mcopy", "mmd", "mdir"))):
    sys.exit("needs dosfstools (mkfs.fat, fsck.fat) and mtools")      # not skipped: nobody would notice


def part(k):
    test, fn = NOW
    test.dir = Path(tempfile.mkdtemp(dir=test.dir))  # a process of its own: only its copy of the test changes
    return fn(lambda i: i % JOBS == k)


def spread(test, fn):
    """fn(mine) in several processes; mine(i): whether this one does case i. All their results"""
    global NOW
    NOW = test, fn
    with multiprocessing.get_context("fork").Pool(JOBS) as pool:
        return pool.map(part, range(JOBS), 1)


JOBS = min(4, os.cpu_count() or 1)


def check(data):
    return gbu.FatCheck(lambda o, n: bytes(data[o:o + n]), SIZE, "the test's boot partition", need=("/EFI/BOOT/BOOTX64.EFI",))


class FatCheckTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.dir = Path(cls.tmp.name)
        cls.data = volume(cls.dir / "base")

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def fsck(self, data):
        data = self.data[:512] + data[512:]          # its backup and the partition's name are not our business
        root = Vol(data).data
        if data[root + 11] & 0xD8 == 0x08:
            data = data[:root] + self.data[root:root + 32] + data[root + 32:]
        (self.dir / "fsck").write_bytes(data)
        return subprocess.run(["fsck.fat", "-n", self.dir / "fsck"], capture_output=True, text=True, timeout=60)

    def files(self, data):
        """{path: content}, read by mtools"""
        (self.dir / "read").write_bytes(data)
        names = [x.strip()[2:] for x in sh("mdir", "-/", "-a", "-b", "-i", self.dir / "read", "::/").decode().splitlines()]
        return {n: sh("mcopy", "-n", "-i", self.dir / "read", "::" + n, "-") for n in names if n and not n.endswith("/")}

    def same(self, one, two):
        """Without unittest's own comparison: it takes minutes for this much data"""
        self.assertEqual(sorted(one), sorted(two))
        self.assertEqual([n for n in one if one[n] != two[n]], [])

    def repaired(self, data):
        """(the check, the partition after the repair); after every step of it, whole or half written, the next run has to
        come to the same files, and it has to know that a repair was going on"""
        try:
            c, out, rng = check(data), bytearray(data), random.Random(1)
        except gbu.Refuse as e:
            self.fail(f"refused: {e}")
        self.assertTrue(c.problems)
        for step in c.repair():
            for part in (rng.sample(sorted(step), len(step) // 2), sorted(step)):
                for at in part:
                    self.assertEqual(len(step[at]), 512)
                    out[at:at + 512] = step[at]
                again = check(out)
                more = {n: x for n, x in again.files.items() if n not in c.files}     # the other one of two is gone already
                self.same({n: x for n, x in again.files.items() if n not in more}, c.files)
                self.assertTrue(all("claims" in c.dropped[n] for n in more), more)
        self.assertEqual((again.problems, again.marked, again.dropped), ([], True, {}))
        info = struct.unpack_from("<II", out, struct.unpack_from("<H", out, 48)[0] * 512 + 488)
        self.assertEqual(info, (again.free, 0xFFFFFFFF))     # counted, and "next free" unknown
        for copy in (0, 1):                          # as after the progress file is written
            v = Vol(out)
            v.link(copy, 1, v.link(copy, 1) | gbu.FAT_CLEAN)
            out = v.b
        r = self.fsck(out)
        self.assertEqual(r.returncode, 0, r.stdout)
        return c, bytes(out)

    def expect(self, vol, dropped=(), lost=None):
        """The repair drops exactly these; every other file is byte for byte what it was"""
        c, out = self.repaired(vol.b)
        self.assertEqual(sorted(c.dropped), sorted(dropped))
        self.same(self.files(out), {n: d for n, d in FILES.items() if n not in {*dropped, *(lost or ())}})
        return c

    def refused(self, vol, word):
        with self.assertRaisesRegex(gbu.Refuse, word):
            check(vol.b)

    def test_clean(self):
        c = check(self.data)
        self.assertEqual((c.problems, c.dropped, c.marked), ([], {}, False))
        self.same({n: c.bytes_of(x)[:c.sizes[n]] for n, x in c.files.items()}, FILES)
        self.same(self.files(self.data), FILES)

    def test_one_table_is_right(self):
        """The one that is right wins, for each file alone, also when both files' links lie in the same sector"""
        near = "/gbos/a/release.txt", "/gbos/a/initrd.img"
        for one, two in (("/gbos/b/kernel.efi", "/initrd.img"), near[::-1]):
            for wrong in ((one,), (two,), (one, two)):
                for first in (0, 1):
                    for value in (0, LAST, 5, 0x0FFFFFF7):
                        v = Vol(self.data)
                        for i, path in enumerate(wrong):
                            chain = v.chain(v.slot(path)[1])
                            v.link((first + i) % 2, chain[min(1, len(chain) - 1)], value)
                        if v.b != self.data:
                            self.expect(v)

    def test_whole_tables(self):
        for copy in (0, 1):
            v = Vol(self.data)
            v.b[(v.rsv + copy * v.fsz) * 512:(v.rsv + (copy + 1) * v.fsz) * 512] = bytes(v.fsz * 512)
            self.expect(v)

    def test_whole_in_both_but_different(self):
        """Two ways through one file, and no other file claims either: fine if both read the same, else nobody knows"""
        for same in (True, False):
            v = Vol(self.data)
            chain, spare = v.chain(v.slot("/gbos/b/initrd.img")[1]), v.n - 10
            v.link(1, spare, v.link(1, chain[5]))
            v.link(1, chain[4], spare)
            if same:
                v.b[v.at(spare):v.at(spare) + 512] = v.b[v.at(chain[5]):v.at(chain[5]) + 512]
            self.expect(v, () if same else ("/gbos/b/initrd.img",))

    def test_broken_in_both(self):
        for path in FILES:
            v = Vol(self.data)
            chain = v.chain(v.slot(path)[1])
            for copy in (0, 1):
                v.link(copy, chain[len(chain) // 2], 0)
            if path.startswith("/EFI"):
                self.refused(v, "BOOTX64.EFI is damaged .* does not write it")
            else:
                self.assertIn("clusters", self.expect(v, (path,)).dropped[path])

    def test_loop_and_shared(self):
        v = Vol(self.data)
        chain = v.chain(v.slot("/gbos/b/kernel.efi")[1])
        for copy in (0, 1):
            v.link(copy, chain[-1], chain[3])
        self.expect(v, ("/gbos/b/kernel.efi",))
        # a second file runs into the first: in both tables nobody knows whose it is; in one table the other file keeps it
        a, b = "/gbos/a/initrd.img", "/gbos/b/initrd.img"
        for copies, dropped in (((0, 1), (a, b)), ((0,), ())):
            v = Vol(self.data)
            x, y = (v.chain(v.slot(p)[1]) for p in (a, b))
            for copy in copies:
                v.link(copy, x[9], y[len(y) - (len(x) - 10)])
            self.expect(v, dropped)
        v.link(1, x[9], 0)                           # and the first has no way of its own left: the one in both tables stays
        self.expect(v, (a,))

    def test_claims_of_an_old_entry(self):
        """A deleted file whose folder entry is still there, whole in one table only, and the file that was written over it"""
        v = Vol(self.data)
        at, first, _ = v.slot("/gbos/a/initrd.img")
        chain, new = v.chain(first), v.slot("/gbos/b/initrd.img")
        struct.pack_into("<H", v.b, at + 26, new[1] & 0xFFFF)     # both start at the same place now, one with another size
        for copy in (0, 1):
            for c in chain:
                v.link(copy, c, 0)
        self.expect(v, ("/gbos/a/initrd.img",))

    def test_folders(self):
        # /loader/entries has two clusters: its second one missing in one table, then in both
        for copies, lost in (((0,), ()), ((1,), ()), ((0, 1), ("prev-lapis-debug.conf", "gbos-self-update.conf"))):
            for value in (0, 7):
                v = Vol(self.data)
                chain = v.chain(v.slot("/loader/entries")[1])
                self.assertEqual(len(chain), 2)
                for copy in copies:
                    v.link(copy, chain[0], value)
                if len(copies) > 1 and value:        # both tables lead it into another folder
                    self.refused(v, "/loader/entries is damaged .another file claims")
                    continue
                c, out = self.repaired(v.b)
                left = self.files(out)
                gone = {n for n in FILES if n not in left}
                self.assertTrue(all(left[n] == FILES[n] for n in left))
                self.assertEqual(bool(gone), bool(lost))
                self.assertTrue(all(n.startswith("/loader/entries/") for n in gone))
        # one table says the folder ended before: the entries there count, garbage does not
        for garbage in (False, True):
            v = Vol(self.data)
            chain = v.chain(v.slot("/loader/entries")[1])
            v.link(0, chain[0], LAST)
            v.link(0, chain[1], 0)
            if garbage:
                v.b[v.at(chain[1]):v.at(chain[1]) + 512] = b"\x01garbage" * 64
            self.assertEqual(len(check(v.b).folders["/loader/entries"]), 1 if garbage else 2)
            if not garbage:
                self.expect(v)
        for path, word in (("/loader", "/loader is damaged"), ("/EFI", "/EFI is damaged"), ("/loader/entries", "/loader/entries is damaged")):
            v = Vol(self.data)
            v.b[v.at(v.slot(path)[1])] = 0x41
            self.refused(v, word)
        v = Vol(self.data)
        v.b[v.at(v.slot("/gbos/b")[1])] = 0x41      # one of ours: goes with everything in it
        self.expect(v, ("/gbos/b",), [n for n in FILES if n.startswith("/gbos/b/")])

    def test_names(self):
        path = "/loader/entries/prev-lapis-quiet.conf"
        for change in ((0, 0x43), (13, 1), (3, 0), (11, 0x4F), (11, 0x8F)):      # order, checksum, a letter that cannot be, what it is
            v = Vol(self.data)
            v.b[v.slot(path)[2][0] + change[0]] = change[1]
            c, out = self.repaired(v.b)
            self.same(self.files(out), {n: d for n, d in FILES.items() if n != path})
        v = Vol(self.data)
        for at in v.slot(path)[2]:                       # the parts are gone, the entry is still there
            v.b[at] = 0xE5
        self.same(self.files(self.repaired(v.b)[1]), {n: d for n, d in FILES.items() if n != path})
        v = Vol(self.data)
        v.b[v.slot(path)[0]] = 0xE5                      # the entry is gone, the parts are still there
        self.same(self.files(self.repaired(v.b)[1]), {n: d for n, d in FILES.items() if n != path})
        v = Vol(self.data)                               # not ours: the parts of loader.conf's name
        v.b[v.slot("/loader/loader.conf")[2][0] + 13] ^= 1
        self.refused(v, "long name of /loader/")
        for at, n in ((26, 2), (28, 1)):                 # not ours: the partition's own name has no place and no size
            v = Vol(self.data)
            label = next(i for i in range(v.at(v.root), v.at(v.root) + 512, 32) if v.b[i + 11] == 8)
            v.b[label + at:label + at + n] = b"\5" * n
            self.refused(v, "ESP is damaged .its entry in the folder")
        v = Vol(self.data)                               # nothing starts without this one, and no update brings it back
        at, _, parts = v.slot("/EFI/BOOT/BOOTX64.EFI")
        for x in [at, *parts]:
            v.b[x] = 0xE5
        self.refused(v, "BOOTX64.EFI is not there")
        v = Vol(self.data)                               # twice the same name
        a, b = v.slot("/gbos/a/initrd.img")[0], v.slot("/gbos/a/release.txt")
        v.b[b[0]:b[0] + 11] = v.b[a:a + 11]
        v.b[b[0] + 12] = v.b[a + 12]
        c, out = self.repaired(v.b)
        self.assertEqual(self.files(out)["/gbos/a/initrd.img"], FILES["/gbos/a/initrd.img"])

    def test_a_folder_that_may_have_lost_an_entry(self):
        """holes: the folders where something is gone whose name nobody can read; what has a name is in dropped"""
        state, record = "/gbos/update-state.txt", "/gbos/b/release.txt"

        def seen(change):
            v = Vol(self.data)
            change(v)
            c = check(v.b)
            return c.holes, set(c.dropped)

        def put(path, off, value):
            return lambda v: v.b.__setitem__(v.slot(path)[0] + off, value)

        def lose(path):                              # the end of its chain in both tables
            return lambda v: [v.link(i, v.slot(path)[1], 0) for i in (0, 1)]
        self.assertEqual(seen(lambda v: None), (set(), set()))
        self.assertEqual(seen(lose(record)), (set(), {record}))
        self.assertEqual(seen(put(state, 11, 0x0F))[0], {"/gbos"})                                         # it is a part of a long name now
        self.assertEqual(seen(put(record, 0, 0))[0], {"/gbos/b"})                                          # the folder ends before it
        self.assertEqual(seen(lambda v: [v.b.__setitem__(x, 0xE5) for x in v.slot(state)[2]])[0], {"/gbos"})     # only its short name is left
        self.assertEqual(seen(put("/gbos/b", 0, ord("C"))), ({"/gbos", "/gbos/c"}, set()))                  # nothing of an update has that name
        self.assertEqual(seen(lambda v: [v.link(i, v.chain(v.slot("/loader/entries")[1])[0], 0) for i in (0, 1)])[0], {"/loader/entries"})   # its second half

        def half(v):                                 # the same, and nothing in the first half shows that there was more
            first = v.chain(v.slot("/loader/entries")[1])[0]
            for at in range(v.at(first) + 480, v.at(first), -32):
                if v.b[at + 11] != 0x0F:
                    break
                v.b[at] = 0xE5
            [v.link(i, first, 0) for i in (0, 1)]
        self.assertEqual(seen(half)[0], {"/loader/entries"})

    def test_free_space_and_mark(self):
        for free in (0, 1000, SIZE):
            v = Vol(self.data)
            struct.pack_into("<I", v.b, 512 + 488, free)
            self.assertEqual(self.expect(v).problems, ["the free space it says it has is wrong"])
        v = Vol(self.data)
        struct.pack_into("<I", v.b, 512 + 488, 0xFFFFFFFF)       # unknown is allowed
        self.assertEqual(check(v.b).problems, [])
        for copy in (0, 1):
            v = Vol(self.data)
            v.link(copy, 1, LAST & ~0x08000000)
            self.assertEqual((check(v.b).problems, check(v.b).marked), ([], True))

    def test_not_our_layout(self):
        for at, value in ((11, b"\0\4"), (13, b"\3"), (16, b"\1"), (17, b"\1\0"), (22, b"\1\0"), (32, b"\0\0\0\1"), (36, b"\1\0\0\0"),
                          (40, b"\1\0"), (44, b"\1\0\0\0"), (48, b"\0\0"), (510, b"\0\0")):
            v = Vol(self.data)
            v.b[at:at + len(value)] = value
            self.refused(v, "boot sector|not a FAT|its FAT says")
        with open(self.dir / "fat16", "wb") as f:
            f.truncate(SIZE)
        sh("mkfs.fat", "-F", 16, self.dir / "fat16")
        self.refused(Vol((self.dir / "fat16").read_bytes()), "boot sector")

    def test_notes(self):
        """What nobody reads is reported and left alone; a name with other letters is read as mtools reads it."""
        v = Vol(self.data)
        for at, bit, note in ((71, 1, "partition's name"), (66, 1, "partition's name"), (65, 1, "not unmounted"), (90, 1, "spare copy")):
            v = Vol(self.data)
            v.b[at] ^= bit
            c = check(v.b)
            self.assertEqual((c.problems, any(note in x for x in c.notes)), ([], True), at)
        for at, bit in ((20, 16), (21, 1), (32, 1), (36, 8), (44, 1), (48, 2), (50, 1), (51, 1)):
            v = Vol(self.data)                       # the layout: with another size good files would lie outside
            v.b[at] ^= bit
            if at < 50:
                self.refused(v, "do not say the same|boot sector|main folder|its FAT says")
            else:                                    # only where the spare copy lies
                self.assertEqual((check(v.b).problems, ["spare copy" in x for x in check(v.b).notes]), ([], [True]), at)
            v = Vol(self.data)                       # the spare one is the damaged one, and nothing else: no harm done
            v.b[6 * 512 + at] ^= bit
            c = check(v.b)
            self.assertEqual((c.problems, ["spare copy" in x for x in c.notes]), ([], [True]), at)
            v.link(0, v.chain(v.slot("/initrd.img")[1])[0], 0)       # and something else is wrong: nobody can tell
            self.refused(v, "do not say the same")
        v = Vol(self.data)                           # firmware finds the loader in any letters, and what is not ours needs a person
        at = v.slot("/EFI/BOOT/BOOTX64.EFI")[0]
        for name in ("/EFI/BOOT/BOOTX64.EFI", "/EFI/BOOT/bootx64.efi"):
            try:
                files = check(v.b).files
            except gbu.Refuse as e:
                self.fail(f"{name}: {e}")
            self.assertIn(name, files)
            v.b[at + 12] = 0x18                      # the mark for small letters in a short name
        v = Vol(self.data)
        v.link(0, v.slot("/EFI/BOOT/BOOTX64.EFI")[1], 0), v.link(1, v.slot("/EFI/BOOT/BOOTX64.EFI")[1], 0)
        self.refused(v, "BOOTX64.EFI is damaged.*Check the partition with fsck.fat from another Linux system, then run the update again")
        v = Vol(self.data)                           # a size with many bits: one wrong bit makes it larger or smaller
        for copy in (0, 6 * 512):
            struct.pack_into("<I", v.b, copy + 32, 131000)
        for step in check(v.b).repair():             # the free count is the only thing that this changes
            for at, data in step.items():
                v.b[at:at + 512] = data
        for copy in (0, 1):
            v.link(copy, 1, v.link(copy, 1) | gbu.FAT_CLEAN)
        odd = bytes(v.b)
        self.assertEqual((check(odd).problems, check(odd).notes), ([], []))
        for bit in range(32):
            v = Vol(odd)
            v.b[32 + bit // 8] ^= 1 << bit % 8
            self.refused(v, "do not say the same|boot sector|its FAT says")
        for flags in (0, 8):
            v = Vol(self.data)
            at = v.slot("/kernel.efi")[0]
            v.b[at], v.b[at + 12] = 0xD8, flags
            self.same(self.files(v.b), {n: check(v.b).bytes_of(x)[:check(v.b).sizes[n]] for n, x in check(v.b).files.items()})

    def test_the_installer_stick(self):
        """Its own entries lie beside those of an update, and only an update's are dropped"""
        (self.dir / "stick").write_bytes(self.data)
        for name in ("gbos-nvme-prev.conf", "gbos-update.conf"):
            sh("mcopy", "-i", self.dir / "stick", "-", "::/loader/entries/" + name, data=b"x" * 700)
        data = (self.dir / "stick").read_bytes()

        def stick(v):
            return gbu.FatCheck(lambda o, n: bytes(v.b[o:o + n]), SIZE, "the stick", stick=True)
        self.assertEqual(stick(Vol(data)).problems, [])
        for path, ours in (("/loader/entries/gbos-nvme-prev.conf", True), ("/loader/entries/gbos-update.conf", False), ("/kernel.efi", False), ("/loader/loader.conf", False)):
            short, long, bare = Vol(data), Vol(data), Vol(data)
            for copy in (0, 1):
                short.link(copy, short.slot(path)[1], 0)
            harmed = [short]
            if "gbos" in path:                       # a part of its long name is not there (the others are whole without one)
                long.b[long.slot(path)[2][0]] = 0xE5
                for at in bare.slot(path)[2]:        # and all of it: only GBOS-U~1.CON is left, and nothing beside it
                    bare.b[at] = 0xE5
                harmed += [long, bare]
            for v in harmed:
                if ours:
                    self.assertEqual([len(stick(v).dropped), sorted(stick(v).files)], [1, sorted(set(stick(Vol(data)).files) - {path})])
                else:
                    with self.assertRaisesRegex(gbu.Refuse, "damaged.*write the stick again, then run the update again"):
                        stick(v)

    def test_every_bit_of_the_boot_sector(self):
        """Refused, or our reader and fsck.fat say the same about it"""
        def some(mine):
            read, bad, refused, done = Cuts(gbu, 0, SIZE, self.dir), [], 0, 0
            for n, i in enumerate(range(0, 92 * 8, 1 if CASES >= 100 else 11)):          # after byte 89 there is only code
                if not mine(n):
                    continue
                at, bit = (i // 8, i % 8) if i < 90 * 8 else (510 + i // 8 - 90, i % 8)
                v = Vol(self.data)
                v.b[at] ^= 1 << bit
                (self.dir / "bit").write_bytes(v.b)
                done += 1
                try:
                    said = read.fsck(self.dir / "bit")
                except gbu.Refuse:
                    refused += 1
                    continue
                if said:
                    bad.append(f"byte {at} bit {bit}: {said}")
                if 11 <= at < 64 and not (24 <= at < 32 or 50 <= at):    # not: track, heads, sectors before it, spare copy, unused
                    bad.append(f"byte {at} bit {bit}: it says where things lie, and is not refused")
            return bad, refused, done
        bad, refused, done = zip(*spread(self, some))
        self.assertEqual(sum(bad, []), [])
        self.assertEqual(sum(done), 736 if CASES >= 100 else 67)
        self.assertGreater(sum(refused), 10)

    def test_random_damage(self):
        """Never a hang or a Python error. Called clean: fsck.fat and mtools find nothing either. Repaired: they find nothing
        afterwards, and what was whole is byte for byte the same."""
        def one(read, data):
            signal.alarm(30)
            try:
                c = check(data)
            except gbu.Refuse:
                return "refused"
            finally:
                signal.alarm(0)
            whole = {n: c.bytes_of(x)[:c.sizes[n]] for n, x in c.files.items()}
            if c.problems:
                _, data = self.repaired(data)
            elif c.marked:
                return "clean"
            (self.dir / "case").write_bytes(data)
            self.assertIn(read.fsck(self.dir / "case"), ("", "still marked as not clean"))
            self.same(self.files(data), whole)
            return "repaired" if c.problems else "clean"

        def late(*_):
            raise TimeoutError("the check did not end")

        def some(mine):
            signal.signal(signal.SIGALRM, late)
            read, rng, seen = Cuts(gbu, 0, SIZE, self.dir), random.Random(SEED), []
            for i in range(CASES):
                what, data = damage(self.data, rng)      # every process makes them all, so that the numbers mean the same
                if mine(i):
                    try:
                        seen.append(one(read, data))
                    except Exception as e:               # a failure of any kind, with the case that shows it
                        seen.append(f"case {i}, {what}: {type(e).__name__}: {str(e)[:300]}")
            return seen
        seen = sum(spread(self, some), [])
        count = {k: seen.count(k) for k in ("clean", "repaired", "refused")}
        print(f"random damage: {count}", file=sys.stderr)
        self.assertEqual([x for x in seen if x not in count], [])
        self.assertEqual(len(seen), CASES)
        self.assertGreater(min(count.values()), CASES // 20)


if __name__ == "__main__":
    unittest.main(failfast=bool(os.environ.get("GBOS_UPDATE_FIRST")))

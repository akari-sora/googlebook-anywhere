"""write-usb.sh --skip-zeros on regular files (any OS with python3): the target ends up with the image's bytes whatever it
held before, and zeros are written only where the target held something else."""
import contextlib, errno, hashlib, io, os, random, subprocess, sys, tempfile, types, unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "install/write-usb.sh"
text = SCRIPT.read_text()
w = types.ModuleType("writer")
exec(compile(text.split("# >>> write-usb.py", 1)[1].split("\n", 1)[1].split("# <<< write-usb.py", 1)[0], str(SCRIPT), "exec"), w.__dict__)
P = 4096                      # a small piece, four in a chunk
data = random.Random(1).randbytes
Z = bytes(P)
IMAGE = data(P) + Z + Z + data(P) + Z * 4 + (Z[:-1] + b"\1") + Z + data(P) + Z + Z[:1536]     # ends inside a piece


class SkipZeros(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.src, self.dst = Path(tmp.name) / "image", Path(tmp.name) / "disk"
        self.src.write_bytes(IMAGE)
        self.sha = hashlib.sha256(IMAGE).hexdigest()
        for name, value in (("CHUNK", 4 * P), ("PIECE", P), ("SYNC_EVERY", 4 * P), ("started", False),
                            ("drop_owned_cache", mock.Mock())):
            patch = mock.patch.object(w, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def copy(self, before, sha=None, **patches):
        """The offsets written; the disk held before and is longer than the image."""
        self.dst.write_bytes(before)
        ifd, fd = os.open(self.src, os.O_RDONLY), os.open(self.dst, os.O_RDWR)
        writes, real = [], os.pwrite

        def pwrite(f, b, off):
            writes.append((off, len(b)))
            return real(f, b, off)
        try:
            with mock.patch.object(w.os, "pwrite", patches.pop("pwrite", pwrite)), contextlib.redirect_stderr(io.StringIO()) as err:
                w.copy_skipping_zeros(ifd, fd, len(IMAGE), sha or self.sha, "fixture")
        finally:
            os.close(ifd)
            os.close(fd)
        self.said = err.getvalue()
        return writes

    def test_result_is_the_image_whatever_was_there(self):
        n = len(IMAGE) + 3 * P
        content = [i for i in range(0, len(IMAGE), P) if IMAGE[i:i + P].strip(b"\0")]
        one = bytearray(n)
        one[5 * P + 17] = 1                                        # one old byte inside the image's zeros
        for name, before, written in (("zeros", bytes(n), content), ("old data", data(n), list(range(0, len(IMAGE), P))),
                                      ("one old byte", bytes(one), sorted(content + [5 * P]))):
            with self.subTest(name):
                writes = self.copy(before)
                self.assertEqual([off for off, _ in writes], written)
                self.assertEqual(self.dst.read_bytes(), IMAGE + before[len(IMAGE):])
        self.assertTrue(w.drop_owned_cache.called)

    def test_a_piece_that_was_not_written_fails_the_read_back(self):
        """Even a disk that answers zeros first and old data later is noticed: the comparison reads everything again."""
        before = data(len(IMAGE))
        with mock.patch.object(w, "pread_full", lambda fd, n, off, what: bytes(n)):
            self.copy(before)
        ifd, fd = os.open(self.src, os.O_RDONLY), os.open(self.dst, os.O_RDONLY)
        try:
            with mock.patch.object(w, "open_uncached", lambda *a: os.dup(fd)), contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaisesRegex(w.Stop, "differs from the image at byte %d" % P):
                    w.verify(ifd, fd, "fixture", 0, len(IMAGE), self.sha)
        finally:
            os.close(ifd)
            os.close(fd)

    def test_a_place_that_cannot_be_read_is_written(self):
        real = os.pread

        def pread(f, n, off):
            if off in (2 * P, 9 * P):
                raise OSError(errno.EIO, "Input/output error")
            return real(f, n, off)
        with mock.patch.object(w.os, "pread", pread):
            writes = self.copy(bytes(len(IMAGE)))
        self.assertEqual([off for off, _ in writes], [i for i in range(0, len(IMAGE), P) if IMAGE[i:i + P].strip(b"\0") or i in (2 * P, 9 * P)])
        self.assertEqual(self.dst.read_bytes(), IMAGE)
        self.assertIn("; 2 places could not be read before they were written", self.said)
        self.copy(bytes(len(IMAGE)))
        self.assertNotIn("could not be read", self.said)

        def gone(*a):
            raise OSError(errno.EIO, "Input/output error")
        with mock.patch.object(w.os, "pread", gone), self.assertRaisesRegex(w.Stop, "writing fixture failed at byte 0"):
            self.copy(bytes(len(IMAGE)), pwrite=gone)

    def test_errors(self):
        with self.assertRaisesRegex(w.Stop, "image changed"):
            self.copy(bytes(len(IMAGE)), sha="0" * 64)
        self.assertTrue(w.started)
        with self.assertRaisesRegex(w.Stop, "writing fixture stopped"):
            self.copy(bytes(len(IMAGE)), pwrite=lambda *a: 0)
        with self.assertRaisesRegex(w.Stop, "ended early"):
            self.copy(b"")                                          # a disk shorter than the image

    def test_options(self):
        for args in (["--skip-zeros", "--skip-identical", "--no-grow"], ["--skip-zeros", "--keep-data"]):
            r = subprocess.run(["bash", str(SCRIPT), *args, "/nonexistent-image", "/nonexistent-disk"], capture_output=True, text=True)
            self.assertEqual(r.returncode, 2)
            self.assertIn("--skip-zeros", r.stdout)


if __name__ == "__main__":
    unittest.main()

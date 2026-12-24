#!/usr/bin/env python3
"""install/gbos_update_file.py: keys, round trip and every refusal of the signed update file. Throwaway keys, plain files,
no disk. Needs openssl."""
import base64
import hashlib
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "install"))
import gbos_update_file as uf

ENG = uf.engine_module()
MIB = 1 << 20
TYPE = "0fc63daf-8483-4772-8e79-3d69d8477de4"
GOLDEN = {                      # first 12 digits of the SHA-256 of every item in fixtures/golden.upd.b64
    ("head", "super"): "7bcf29418f52", ("dyn", "vendor"): "c5ad6c3f813a",
    ("phys", "boot"): "ad7facb2586f", ("esp", "/kernel.efi"): "6923dd1bc046",
    ("engine", "engine"): "a16e8c2cd340"}


def rnd(seed, n):
    return random.Random(seed).randbytes(n)


def openssl(*args):
    subprocess.run(["openssl", *map(str, args)], check=True, capture_output=True)


class Esp:
    def __init__(self, files):
        self.files = files

    def read(self, path):
        return self.files[path]


def release(vendor="v1", build=16452207, model="KANO", avb=None, version="0.3.6"):
    """What gbos-update.py's Release offers, with small data. vendor_a has two extents."""
    parts = {"system": rnd("sys", 5 * MIB), "vendor": rnd(vendor, uf.CHUNK) + bytes(uf.CHUNK) + rnd("tail", 4096)}
    first, sup, dyn = 2048, bytearray(2048 * 512), {}
    sup[4096:4100] = b"gDla"
    for name, data in parts.items():
        cut = len(data) if name == "system" else uf.CHUNK - 512    # the second extent starts inside a chunk
        extents = []
        for piece in filter(None, (data[:cut], data[cut:])):
            extents.append((len(sup) // 512, len(piece) // 512))
            sup += piece + bytes(8192)                              # a gap after every extent
        dyn[name] = dict(name=name + "_a", extents=extents)
    sup = bytes(sup)
    layout = {"boot_a": dict(n=1, start=1 << 20, len=8192, type=TYPE.upper()),
              "super": dict(n=2, start=2 << 20, len=len(sup), type=TYPE)}
    phys = {f"{n}_a": rnd(n, 8192) if n != "pvmfw" else bytes(8192) for n in ENG.SLOT_PHYS}
    esp = {"/kernel.efi": rnd("kernel", 5000), "/initrd.img": rnd("initrd" + vendor, 7001), "/loader/loader.conf": b"timeout 5\n",
           "/loader/entries/lapis-quiet.conf": b"title q\n", "/loader/entries/lapis-debug.conf": b"title d\n"}
    rel = SimpleNamespace(layout=layout, lp=SimpleNamespace(first=first), dyn=dyn, super_size=len(sup), key=avb or "0" * 64,
                          super_rd=lambda o, n: sup[o:o + n], read_phys=lambda n: iter((phys[n][:5], phys[n][5:])), esp=Esp(esp),
                          entries={"lapis-quiet.conf": 1, "lapis-debug.conf": 1}, model=model, build=build,
                          bc=f"androidboot.slot_suffix=_a\nandroidboot.gbos_release={version}\n".encode())
    want = {("dyn", k): v for k, v in parts.items()} | {("phys", n): phys[f"{n}_a"] for n in ENG.SLOT_PHYS} \
        | {("esp", k): v for k, v in esp.items()} | {("head", "super"): sup[:first * 512]}
    return rel, want


class UpdateFileTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.dir.cleanup)
        cls.top = Path(cls.dir.name)
        cls.key, cls.pub = uf.keygen(cls.top / "keys")
        cls.key2, cls.pub2 = uf.keygen(cls.top / "keys2")
        cls.rel, cls.want = release("v2")
        cls.old, cls.old_want = release("v1")
        cls.full, cls.delta = cls.top / "full.upd", cls.top / "delta.upd"
        uf.write_update(cls.rel, cls.key, cls.full, ENG, b"engine bytes")
        uf.write_update(cls.rel, cls.key, cls.delta, ENG, b"engine bytes", against=cls.old)
        cls.blob = cls.full.read_bytes()
        n = struct.unpack_from("<Q", cls.blob, 16)[0]
        cls.manifest = cls.blob[4096:4096 + n]
        cls.payload = cls.blob[4096 + uf.up(n):]

    def open(self, blob, pub=None):
        return uf.Update(lambda o, n: blob[o:o + n], len(blob), pub or self.pub)

    def signed(self, manifest, payload=None, key=None):
        """A file whose signature is good for any manifest text."""
        frame = uf.MAGIC + struct.pack("<Q", len(manifest)) + uf.sign(manifest, key or self.key)
        body = self.payload if payload is None else payload
        return frame.ljust(4096, b"\0") + manifest.ljust(uf.up(len(manifest)), b"\0") + body

    def refused(self, message, call, *args):
        with self.assertRaises(Exception) as e:
            call(*args)
        self.assertIsInstance(e.exception, uf.Refuse)
        self.assertIn(message, str(e.exception))

    # ---- keys
    def test_new_key_is_private_and_never_replaced(self):
        self.assertEqual(self.key.stat().st_mode & 0o777, 0o600)
        self.assertEqual(self.key.parent.stat().st_mode & 0o777, 0o700)
        self.assertEqual(uf.modulus(self.key, False), uf.modulus(self.pub, True))
        self.assertNotIn(b"PRIVATE", self.pub.read_bytes())
        before = self.key.read_bytes()
        self.refused("is not replaced", uf.keygen, self.key.parent)
        self.assertEqual(self.key.read_bytes(), before)

    def test_unsafe_or_weak_keys_are_refused(self):
        d = Path(tempfile.mkdtemp(dir=self.top))
        loose, link = d / "loose.pem", d / "link.pem"
        shutil.copyfile(self.key, loose)
        for mode in (0o640, 0o604, 0o660):
            loose.chmod(mode)
            self.refused("readable by you only", uf.private_key, loose)
        link.symlink_to(self.key)
        self.refused("readable by you only", uf.private_key, link)
        self.refused("cannot read", uf.private_key, d / "missing.pem")
        weak, odd, ec = d / "2048.pem", d / "exp3.pem", d / "ec.pem"
        openssl("genrsa", "-out", weak, "2048")
        openssl("genrsa", "-3", "-out", odd, "4096")
        openssl("ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", ec)
        for key in (weak, odd, ec):
            key.chmod(0o600)
            self.refused("not RSA-4096", uf.private_key, key)
        openssl("rsa", "-in", weak, "-pubout", "-out", d / "2048.pub")
        self.refused("not RSA-4096", self.open, self.blob, d / "2048.pub")

    def test_half_a_key_pair_is_not_left_behind(self):
        d = Path(tempfile.mkdtemp(dir=self.top)) / "k"
        real = os.open
        with mock.patch.object(uf.os, "open", side_effect=lambda p, *a: real(p, *a) if "pub" not in str(p) else (_ for _ in ()).throw(OSError("full"))):
            self.assertRaises(OSError, uf.keygen, d)
        self.assertEqual(list(d.iterdir()), [])
        uf.keygen(d)

    def test_key_that_appears_meanwhile_is_not_replaced(self):
        d = Path(tempfile.mkdtemp(dir=self.top))
        (d / "update.pem").write_bytes(b"other")
        with mock.patch.object(uf.os.path, "lexists", return_value=False):
            self.assertRaises(FileExistsError, uf.keygen, d)
        self.assertEqual([(p.name, p.read_bytes()) for p in d.iterdir()], [("update.pem", b"other")])

    def test_folder_or_key_of_others_is_refused(self):
        d = Path(tempfile.mkdtemp(dir=self.top))
        for mode in (0o777, 0o770, 0o702):
            d.chmod(mode)
            self.refused("writable by you only", uf.keygen, d)
        d.chmod(0o700)
        me = os.geteuid()
        with mock.patch.object(uf.os, "geteuid", return_value=me + 1):
            self.refused("your own folder", uf.keygen, d)
            self.refused("your own regular file", uf.private_key, self.key)
        self.assertEqual(list(d.iterdir()), [])

    def test_public_key_with_exponent_3_is_refused_for_its_own_signature(self):
        d = Path(tempfile.mkdtemp(dir=self.top))
        openssl("genrsa", "-3", "-out", d / "k.pem", "4096")
        openssl("rsa", "-in", d / "k.pem", "-pubout", "-out", d / "k.pub")
        blob = self.signed(self.manifest, key=d / "k.pem")
        self.refused("not RSA-4096", self.open, blob, d / "k.pub")
        with mock.patch.object(uf, "modulus", return_value=uf.modulus(self.pub, True)):     # it is only this check
            self.open(blob, d / "k.pub")

    def test_only_pkcs1_signatures(self):
        n = len(self.manifest)
        pss = subprocess.run(["openssl", "dgst", "-sha256", "-sigopt", "rsa_padding_mode:pss", "-sign", str(self.key)], input=uf.CONTEXT + self.manifest,
                             capture_output=True, check=True).stdout
        self.refused("not signed", self.open, self.blob[:24] + pss + self.blob[24 + 512:])
        with mock.patch.object(uf, "openssl", wraps=uf.openssl) as calls:
            self.open(self.signed(self.manifest))
        for c in calls.call_args_list:
            if c.args[0] == "dgst":
                self.assertIn("rsa_padding_mode:pkcs1", c.args)
        self.assertGreater(n, 0)

    def test_public_key_is_read_once_and_must_be_a_file(self):
        d = Path(tempfile.mkdtemp(dir=self.top))
        (d / "link").symlink_to(self.pub)
        read = lambda o, n: self.blob[o:o + n]
        for bad in (None, "", d / "missing", d / "link"):
            self.refused("cannot read the public update key", uf.Update, read, len(self.blob), bad)
        for bad in ("/dev/null", d):
            self.refused("is not a regular file", uf.Update, read, len(self.blob), bad)
        self.refused("is not a public key", self.open, self.blob, self.key)
        (d / "both").write_bytes(self.pub.read_bytes() + self.key.read_bytes())
        self.refused("is not a public key", self.open, self.blob, d / "both")
        shutil.copyfile(self.pub, d / "pub")
        real = uf.modulus

        def swap(path, public):
            got = real(path, public)
            shutil.copyfile(self.pub2, d / "pub")           # after the check another key is put in its place
            return got
        with mock.patch.object(uf, "modulus", side_effect=swap):
            self.refused("not signed", self.open, self.signed(self.manifest, key=self.key2), d / "pub")

    def test_openssl_settings_of_the_caller_are_ignored(self):
        with mock.patch.object(uf.subprocess, "run", wraps=subprocess.run) as calls:
            self.open(self.blob)
        self.assertEqual({k for c in calls.call_args_list for k in c.kwargs["env"] or ["everything"]}, {"PATH", "LC_ALL"})

    def test_avb_key_cannot_be_the_update_key(self):
        mod = uf.modulus(self.key, False)
        n = int.from_bytes(mod, "big")
        n0inv = next(x for x in [(1 << 32) - pow(n, -1, 1 << 32)] if (n * x + 1) % (1 << 32) == 0)
        blob = struct.pack(">II", 4096, n0inv) + mod + (2 ** 8192 % n).to_bytes(512, "big")
        vbmeta = bytearray(256) + blob                             # read back the way the engine reads a release's key
        vbmeta[:4] = b"AVB0"
        struct.pack_into(">QQ", vbmeta, 12, 0, len(blob))
        struct.pack_into(">QQ", vbmeta, 64, 0, len(blob))
        rel, _ = release(avb=ENG.vbmeta_key(bytes(vbmeta)))
        out = self.top / "avb.upd"
        self.refused("is the AVB key", uf.write_update, rel, self.key, out, ENG, b"e")
        self.assertFalse(out.exists())

    # ---- round trip
    def test_round_trip_returns_every_byte(self):
        u = self.open(self.blob)
        self.assertEqual((u.manifest.model, u.manifest.build, u.manifest.release), ("KANO", 16452207, "0.3.6"))
        self.assertEqual(u.manifest.gpt["boot_a"], dict(n=1, start=1 << 20, len=8192, type=TYPE))
        self.assertEqual({k: u.data(*k) for k in u.manifest.items}, self.want | {("engine", "engine"): b"engine bytes"})
        self.assertEqual({c[2] for i in u.manifest.items.values() for c in i["chunks"]}, {"file", "zero"})

    def test_delta_reads_unchanged_chunks_from_the_running_slot(self):
        blob = self.delta.read_bytes()
        u = self.open(blob)
        self.assertLess(len(blob), len(self.blob) - 5 * MIB)
        slot = lambda key: (lambda o, n: self.old_want[key][o:o + n])
        got = {k: b"".join(u.chunks(*k, slot=slot(k))) for k in u.manifest.items}
        self.assertEqual(got, self.want | {("engine", "engine"): b"engine bytes"})
        self.assertEqual([c[2] for c in u.manifest.items["dyn", "vendor"]["chunks"]], ["file", "zero", "slot"])
        self.assertTrue(all(c[2] == "file" for (k, _), i in u.manifest.items.items() if k == "esp" for c in i["chunks"]))
        self.refused("needs the running slot", u.data, "dyn", "system")
        other = lambda o, n: b"\1" * n
        self.refused("the running system differs", lambda: list(u.chunks("dyn", "system", slot=other)))
        self.refused("the running system differs", lambda: list(u.chunks("dyn", "system", slot=lambda o, n: b"")))

    # ---- refusals before the signature is known to be good: nothing is parsed
    def test_bad_frame_or_signature_is_refused_before_parsing(self):
        n = len(self.manifest)
        flip = lambda at: self.blob[:at] + bytes([self.blob[at] ^ 1]) + self.blob[at + 1:]
        length = lambda v: self.blob[:16] + struct.pack("<Q", v) + self.blob[24:]
        plain = subprocess.run(["openssl", "dgst", "-sha256", "-sign", str(self.key)], input=self.manifest, capture_output=True, check=True).stdout
        cases = {
            "empty": (b"", "wrong size"), "half a block": (self.blob[:-100], "wrong size"),
            "magic": (flip(0), "not an update file"), "frame padding": (flip(4000), "not an update file"),
            "length zero": (length(0), "manifest length"), "length over limit": (length(uf.MANIFEST_MAX + 1), "manifest length"),
            "length 2^64-1": (length(2 ** 64 - 1), "manifest length"), "length past the end": (length(5000)[:8192], "manifest length"),
            "length shorter": (length(n - 1), "not signed"), "length longer": (length(n + 1), "not signed"),
            "signature": (flip(30), "not signed"), "manifest": (flip(4096 + 7), "not signed"),
            "no context string": (self.blob[:24] + plain + self.blob[24 + 512:], "not signed"),
            "zero signature": (self.blob[:24] + bytes(512) + self.blob[24 + 512:], "not signed"),
            "another key": (self.signed(self.manifest, key=self.key2), "not signed"),
        }
        for name, (blob, message) in cases.items():
            with self.subTest(name), mock.patch.object(uf, "parse", side_effect=AssertionError("parsed")):
                self.refused(message, self.open, blob)
        with mock.patch.object(uf, "parse", side_effect=AssertionError("parsed")):
            self.refused("not signed", self.open, self.blob, self.pub2)

    # ---- the format itself: a file signed once with a key that is gone (fixtures/golden.upd.b64), and the numbers in words
    def test_golden_file(self):
        fixtures, golden = ROOT / "tests/update/fixtures", self.top / "golden.upd"
        golden.write_bytes(base64.b64decode((fixtures / "golden.upd.b64").read_text()))         # text: a release holds no binary files
        u = uf.Update(*uf.file_reader(golden), fixtures / "golden.pub")
        m = u.manifest
        self.assertEqual((m.model, m.build, m.release, m.super), ("KANO", 16452207, "0.3.6", 65536))
        self.assertEqual({k: hashlib.sha256(b"".join(u.chunks(*k, slot=lambda o, n: b"s" * n))).hexdigest()[:12] for k in m.items}, GOLDEN)
        self.assertEqual([c[2] for c in m.items["dyn", "vendor"]["chunks"]], ["slot"])

    def test_the_file_and_the_key_are_closed(self):
        here = "/dev/fd" if not os.path.isdir("/proc/self/fd") else "/proc/self/fd"
        opened = lambda: len(os.listdir(here))
        path, before = self.top / "closed.upd", opened()
        path.write_bytes(self.blob)
        read, size = uf.file_reader(path)
        self.assertEqual(opened(), before + 1)
        u = uf.Update(read, size, self.pub)
        self.assertEqual(opened(), before + 1, "the public key is closed once it is read")
        del read
        self.assertEqual(u.manifest.model, "KANO")
        self.assertEqual(opened(), before + 1, "the update still needs its file")
        del u
        self.assertEqual(opened(), before)
        self.refused("not a regular file", uf.file_reader, self.top)
        self.assertEqual(opened(), before)

    def test_numbers_of_the_format(self):
        self.assertEqual((uf.MAGIC, uf.CONTEXT), (b"GBOS update v1\n\0", b"GBOS update manifest v1\0"))
        self.assertEqual((uf.BLOCK, uf.CHUNK, uf.MANIFEST_MAX, uf.SIG_LEN), (4096, 4194304, 4194304, 512))
        blob = self.blob
        self.assertEqual(blob[:16], b"GBOS update v1\n\0")
        (self.top / "sig").write_bytes(blob[24:536])
        r = subprocess.run(["openssl", "dgst", "-sha256", "-sigopt", "rsa_padding_mode:pkcs1", "-verify", self.pub, "-signature", self.top / "sig"],
                           input=b"GBOS update manifest v1\0" + self.manifest, capture_output=True)
        self.assertEqual(r.stdout, b"Verified OK\n")

    # ---- signed, but not acceptable
    def test_wrong_file_length_or_padding_is_refused(self):
        self.refused("its manifest describes", self.open, self.blob + bytes(4096))
        self.refused("its manifest describes", self.open, self.blob[:-4096])
        at = 4096 + len(self.manifest)
        self.refused("data after its manifest", self.open, self.blob[:at] + b"x" + self.blob[at + 1:])

    def test_damaged_payload_is_refused_on_read(self):
        u = self.open(self.blob)
        _, _, _, at = u.manifest.items["esp", "/kernel.efi"]["chunks"][0]
        for off, message in ((at, "is damaged"), (at + 4999, "is damaged"), (at + 5000, "data after a chunk")):
            blob = self.blob[:off] + bytes([self.blob[off] ^ 1]) + self.blob[off + 1:]
            self.refused(message, self.open(blob).data, "esp", "/kernel.efi")
            self.assertEqual(self.open(blob).data("esp", "/initrd.img"), self.want["esp", "/initrd.img"])

    def test_short_read_and_wrong_zero_chunk_are_refused(self):
        u = uf.Update(lambda o, n: self.blob[o:o + n] if o < 8192 else self.blob[o:o + n - 1], len(self.blob), self.pub)
        self.refused("shorter than expected", u.data, "esp", "/kernel.efi")
        line = next(l for l in self.manifest.decode().split("\n") if l.endswith(" zero"))
        bad = self.manifest.replace(line.encode(), line.replace(line.split()[2], "1" * 64).encode(), 1)
        u = self.open(self.signed(bad))
        self.refused("is damaged", lambda: [u.data(*k) for k in u.manifest.items])

    def test_malformed_signed_manifests_are_refused(self):
        lines = self.manifest.decode().split("\n")[:-1]
        at = {k: next(i for i, l in enumerate(lines) if l.startswith(k)) for k in ("gpt", "item", "chunk", "item phys", "item esp")}

        def edit(i, new):
            return "\n".join(lines[:i] + new + lines[i + 1:]) + "\n"

        chunk, gpt, item, esp = (lines[at[k]] for k in ("chunk", "gpt", "item", "item esp"))
        add = lambda *new: "\n".join([*lines, *new]) + "\n"
        kernel = self.open(self.blob).manifest.items["esp", "/kernel.efi"]["chunks"][0]
        cut = kernel[3] - (len(self.blob) - len(self.payload))
        no_kernel = self.payload[:cut] + self.payload[cut + uf.up(kernel[0]):]
        zero = " " + "0" * 64 + " zero"
        record, place = "not a valid record", "is not in its place"
        cases = {
            "no final newline": ("\n".join(lines), "no final newline"), "empty line": (edit(3, [lines[3], ""]), record),
            "unknown record": (edit(3, [lines[3], "note x"]), record), "carriage return": (edit(0, [lines[0] + "\r"]), record),
            "trailing space": (edit(1, [lines[1] + " "]), record), "two spaces": (edit(1, ["build  5"]), record),
            "not ASCII": (edit(0, ["model KÄNO"]), "not ASCII"), "leading zero": (edit(1, ["build 016452207"]), record),
            "sign": (edit(1, ["build +1"]), record), "version": (edit(2, ["release 0.3"]), record),
            "version with suffix": (edit(2, ["release 0.3.6-rc1"]), record),
            "record order": ("\n".join([lines[1], lines[0], *lines[2:]]) + "\n", place), "missing model": (edit(0, []), place),
            "second model": (edit(3, [lines[3], lines[0]]), place), "partition before super": (edit(3, [gpt, lines[3]]), place),
            "no super size": (edit(3, []), place),
            "no partitions": ("\n".join(l for l in lines if not l.startswith("gpt ")) + "\n", place),
            "partition twice": (edit(at["gpt"] + 1, [lines[at["gpt"] + 1], gpt.replace("gpt 1 ", "gpt 9 ")]), place),
            "partition number twice": (edit(at["gpt"], [gpt, gpt.replace(" boot_a ", " other ")]), place),
            "partition order": (edit(at["gpt"] + 1, [lines[at["gpt"] + 1], gpt.replace(" boot_a ", " other ")]), place),
            "partition after items": (add("gpt 9 x 1 1 " + TYPE), place),
            "item twice": (add("item engine engine 12", "chunk 12" + zero), place),
            "kind order": (add("item dyn odm 4096", "chunk 4096" + zero), place),
            "unknown kind": (edit(at["item"], [item.replace("item head", "item exec")]), record),
            "chunk without item": (edit(at["item"], [chunk]), "wrong chunk length"),
            "item not complete": (edit(at["chunk"], []), "is not complete"),
            "one chunk too many": (edit(at["chunk"], [chunk] * 2), "wrong chunk length"),
            "chunk length": (edit(at["chunk"], [chunk.replace("chunk 1048576", "chunk 1048575")]), "wrong chunk length"),
            "chunk hash": (edit(at["chunk"], [chunk.replace(chunk.split()[2], chunk.split()[2].upper())]), record),
            "chunk source": (edit(at["chunk"], [chunk.rsplit(" ", 1)[0] + " url"]), record),
            "boot file from the slot": (edit(at["item esp"] + 1, [lines[at["item esp"] + 1].replace(" file", " slot")]),
                                        "only partitions can come", no_kernel),
            "ends inside an item": ("\n".join(lines[:-1]) + "\n", "ends inside an item"),
            "no engine": ("\n".join(lines[:-2]) + "\n", "no engine", self.payload[:-4096]),
            "second engine": (add("item engine second 12", "chunk 12" + zero), "unknown item second"),
            "head of something else": (edit(at["item"], [item.replace(" super ", " userdata ")]), "unknown item userdata"),
            "file outside the list": (edit(at["item esp"], [esp.replace("/kernel.efi", "/../../etc/x")]), "unknown item /../../etc/x"),
            "head from the slot": (edit(at["chunk"], [chunk.replace(" file", " slot")]), "only partitions can come"),
            "no items": ("\n".join(lines[:at["item"]]) + "\n", "ends inside an item", b""),
        }
        self.assertTrue(esp.startswith("item esp /kernel.efi "))
        for name, (text, message, *payload) in cases.items():
            with self.subTest(name):
                self.refused("manifest", self.open, self.signed(text.encode(), *payload))
                self.refused(message, self.open, self.signed(text.encode(), *payload))
        self.open(self.signed(self.manifest))

    def test_item_sizes_are_limited(self):
        lines = self.manifest.decode().split("\n")[:-1]
        size = {tuple(l.split()[1:3]): int(l.split()[3]) for l in lines if l.startswith("item ")}
        sup = int(lines[3].split()[1])
        for key, limit in ((("head", "super"), 16 * MIB), (("dyn", "system"), sup), (("phys", "vbmeta"), 16 * MIB),
                           (("phys", "boot"), 256 * MIB), (("esp", "/kernel.efi"), 64 * MIB), (("engine", "engine"), 256 * MIB)):
            old = f"item {key[0]} {key[1]} {size[key]}"
            for n, message in ((limit, "wrong chunk length"), (limit + 1, "is too large")):       # at the limit only the chunks are wrong
                with self.subTest(key=key, size=n):
                    self.refused(message, self.open, self.signed(self.manifest.replace(old.encode() + b"\n", f"item {key[0]} {key[1]} {n}\n".encode())))

    def test_wrong_model_older_build_and_older_release_are_refused(self):
        m = self.open(self.blob).manifest
        uf.check_installed(m, "KANO", 16452207, "0.3.6")
        uf.check_installed(m, "KANO", 16452206, "0.3.5")
        self.refused("this is OTHER", uf.check_installed, m, "OTHER", 16452207, "0.3.5")
        self.refused("older Google build", uf.check_installed, m, "KANO", 16452208, "0.3.5")
        for newer in ("0.3.7", "0.3.10", "0.10.0", "1.0.0"):
            self.refused("older than this system", uf.check_installed, m, "KANO", 16452207, newer)
        self.refused("not X.Y.Z", uf.check_installed, m, "KANO", 16452207, "unknown")

    # ---- writer
    def test_writer_leaves_no_file_when_it_refuses(self):
        d = Path(tempfile.mkdtemp(dir=self.top))
        for bad in ("0.3", "v0.3.6", "0.3.06"):
            self.refused("not X.Y.Z", uf.write_update, release(version=bad)[0], self.key, d / "x.upd", ENG, b"e")
        self.refused("does not say which release", uf.write_update, release(version="0.3.6\nandroidboot.gbos_release=0.3.7")[0], self.key, d / "x.upd", ENG, b"e")
        rel, _ = release(model="KANO\nbuild 1")
        self.refused("manifest line", uf.write_update, rel, self.key, d / "x.upd", ENG, b"e")
        reads = []

        def changing(o, n, real=self.rel.super_rd):
            reads.append(o)
            return real(o, n) if reads.count(o) < 2 else bytes(n)
        rel = SimpleNamespace(**{**vars(self.rel), "super_rd": changing})
        self.refused("changed while it was read", uf.write_update, rel, self.key, d / "x.upd", ENG, b"e")
        self.assertEqual(list(d.iterdir()), [])

    def test_writer_does_not_follow_or_replace_a_part_file(self):
        d = Path(tempfile.mkdtemp(dir=self.top))
        (d / "precious").write_bytes(b"precious")
        (d / "x.upd.part").symlink_to(d / "precious")
        self.assertRaises(FileExistsError, uf.write_update, self.rel, self.key, d / "x.upd", ENG, b"e")
        self.assertEqual((d / "precious").read_bytes(), b"precious")
        self.assertTrue((d / "x.upd.part").is_symlink())
        self.assertFalse((d / "x.upd").exists())

    def test_command_line_check(self):
        def run(*a):
            try:
                return subprocess.run([sys.executable, str(ROOT / "install/gbos_update_file.py"), *map(str, a)], capture_output=True, text=True, timeout=60)
            except subprocess.TimeoutExpired:
                self.fail(f"hangs: {a}")
        r = run("check", self.full, "--pub", self.pub)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("signature OK: KANO, Google build 16452207, release 0.3.6", r.stdout)
        r = run("check", self.full, "--pub", self.pub2)
        self.assertEqual((r.returncode, r.stdout), (2, ""))
        self.assertIn("REFUSED: the update file is not signed with your update key", r.stderr)
        r = run("check", self.top, "--pub", self.pub)
        self.assertEqual(r.returncode, 2)
        self.assertIn("is not a regular file", r.stderr)
        fifo, link = self.top / "fifo", self.top / "link.upd"
        os.mkfifo(fifo)
        link.symlink_to(self.full)
        self.assertIn("is not a regular file", run("check", fifo, "--pub", self.pub).stderr)
        self.assertIn("REFUSED", run("check", link, "--pub", self.pub).stderr)
        # a delta: what is in the file is checked, also next to chunks of the running system
        r = run("check", self.delta, "--pub", self.pub)
        self.assertIn("bytes come from the running system and are checked there", r.stdout)
        self.assertNotIn("running system", run("check", self.full, "--pub", self.pub).stdout)
        blob = bytearray(self.delta.read_bytes())
        _, _, source, at = self.open(bytes(blob)).manifest.items["dyn", "vendor"]["chunks"][0]
        self.assertEqual(source, "file")
        blob[at] ^= 1
        (self.top / "bad.upd").write_bytes(blob)
        r = run("check", self.top / "bad.upd", "--pub", self.pub)
        self.assertEqual((r.returncode, r.stdout), (2, ""))
        self.assertIn("vendor: the update file is damaged", r.stderr)


if __name__ == "__main__":
    unittest.main()

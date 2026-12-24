#!/usr/bin/env python3
"""Signed update file for an installed Googlebook: writer (on the PC), verifier and installer. Nothing uses it yet
(default off). Whoever starts an update on the device calls install() and nothing else, with the one public key it
was built with, and treats every exception as a failed update.

usage:
  gbos_update_file.py keygen <dir>                       a new update key: <dir>/update.pem (0600), <dir>/update.pub.pem
  gbos_update_file.py make --image <release.img> --key <update.pem> --release <X.Y.Z> --out <file>
                           --engine <file> [--against <older release.img>]
  gbos_update_file.py check <file> --pub <update.pub.pem>

The update key is the user's own and is not the AVB key: a leaked update key is replaced by one update from the
installer stick, a leaked AVB key only by a fresh install that loses the data. It never belongs in a release or a log.

File: 4096 bytes frame, manifest (zero-padded to 4096), then the chunks marked "file", each zero-padded to 4096.
  frame: magic (16), manifest length (u64 LE), RSA-4096 PKCS#1 v1.5 SHA-256 signature (512) over CONTEXT + manifest, zeros
  manifest, one record per line, exactly in this order:
    model <name> | build <number> | release <X.Y.Z> | super <bytes>
    gpt <number> <name> <start> <length> <type GUID>            one per partition, ascending number
    item <kind> <name> <length>                                 kind: head, dyn, phys, esp, engine (exactly one)
    chunk <length> <sha256> file|slot|zero                      the item's data in order, CHUNK bytes each but the last
A "slot" chunk is not in the file: it is read from the same place of the running slot. Every chunk is checked against
its SHA-256 on each read. The signature is checked before the manifest is parsed.
"""
import argparse, hashlib, importlib.util, os, re, stat, struct, subprocess, sys, tempfile, weakref
from pathlib import Path

MAGIC = b"GBOS update v1\n\0"
CONTEXT = b"GBOS update manifest v1\0"
BLOCK = 4096
CHUNK = 4 << 20
MANIFEST_MAX = 4 << 20
SIG_LEN = 512
KINDS = ("head", "dyn", "phys", "esp", "engine")
LIMITS = {"head": 16 << 20, "phys": 256 << 20, ("phys", "vbmeta"): 16 << 20, "esp": 64 << 20, "engine": 256 << 20}   # dyn: super
ESP_FILES = ("/kernel.efi", "/initrd.img", "/loader/loader.conf", "/loader/entries/lapis-quiet.conf",
             "/loader/entries/lapis-debug.conf", "/loader/entries/lapis.conf")
PKCS1 = ("-sigopt", "rsa_padding_mode:pkcs1")       # whatever kind of RSA key it is
VERSION = re.compile(r"(0|[1-9][0-9]{0,5})\.(0|[1-9][0-9]{0,5})\.(0|[1-9][0-9]{0,5})")
RECORDS = {
    "model": re.compile(r"model ([A-Za-z0-9][A-Za-z0-9 ._-]{0,63})"),
    "build": re.compile(r"build ([1-9][0-9]{0,11})"),
    "release": re.compile(rf"release ({VERSION.pattern})"),
    "super": re.compile(r"super ([1-9][0-9]{0,15})"),
    "gpt": re.compile(r"gpt ([1-9][0-9]{0,2}) ([A-Za-z0-9_-]{1,36}) ([1-9][0-9]{0,15}) ([1-9][0-9]{0,15}) ([0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12})"),
    "item": re.compile(rf"item ({'|'.join(KINDS)}) ([A-Za-z0-9_./-]{{1,128}}) ([1-9][0-9]{{0,15}})"),
    "chunk": re.compile(r"chunk ([1-9][0-9]{0,8}) ([0-9a-f]{64}) (file|slot|zero)"),
}


class Refuse(Exception):
    """The file, the key or the request is not acceptable."""


def up(n):
    return -(-n // BLOCK) * BLOCK


def version(text):
    if not VERSION.fullmatch(text):
        raise Refuse(f"release {text!r} is not X.Y.Z")
    return tuple(int(x) for x in text.split("."))


# ------------------------------------------------------------------ keys (openssl does the cryptography)

def openssl(*args, data=None):
    env = {"PATH": os.environ.get("PATH", os.defpath), "LC_ALL": "C"}        # no OPENSSL_CONF or the like
    r = subprocess.run(["openssl", *map(str, args)], input=data, capture_output=True, env=env)
    return r.returncode, r.stdout


def modulus(path, public):
    """The key's modulus. Only RSA-4096 with exponent 65537 is accepted."""
    rc, text = openssl("rsa", *(["-pubin"] if public else []), "-in", path, "-noout", "-text", "-modulus")
    text = text.decode(errors="replace")
    mod = re.findall(r"^Modulus=([0-9A-F]+)$", text, re.M)
    exp = re.findall(r"^(?:publicE|e|E)xponent: (\d+) ", text, re.M)
    if rc or len(mod) != 1 or len(mod[0]) != 1024 or int(mod[0], 16) >> 4095 != 1 or exp != ["65537"]:
        raise Refuse("the update key is not RSA-4096 with exponent 65537")
    return bytes.fromhex(mod[0])


def avb_key_sha256(mod):
    """SHA-256 of the key in the form vbmeta carries it (AvbRSAPublicKeyHeader, n, rr); Release.key is this value."""
    n, bits = int.from_bytes(mod, "big"), len(mod) * 8
    n0inv = -pow(n, -1, 1 << 32) % (1 << 32)
    return hashlib.sha256(struct.pack(">II", bits, n0inv) + mod + pow(2, 2 * bits, n).to_bytes(len(mod), "big")).hexdigest()


def private_key(path):
    try:
        st = os.lstat(path)
    except OSError as e:
        raise Refuse(f"cannot read the update key: {e.strerror}") from e
    if not stat.S_ISREG(st.st_mode) or st.st_uid != os.geteuid() or st.st_mode & 0o077:
        raise Refuse("the update key must be your own regular file, readable by you only (chmod 600)")
    return modulus(path, False)


def keygen(directory):
    d = Path(directory)
    d.mkdir(mode=0o700, parents=True, exist_ok=True)
    st = os.stat(d)
    if st.st_uid != os.geteuid() or st.st_mode & 0o022:
        raise Refuse(f"{d} must be your own folder, writable by you only (chmod 700)")
    key, pub = d / "update.pem", d / "update.pub.pem"
    if os.path.lexists(key) or os.path.lexists(pub):
        raise Refuse(f"{d} already has an update key; it is not replaced")
    rc, pem = openssl("genrsa", 4096)
    if rc or b"PRIVATE KEY" not in pem:
        raise Refuse("openssl could not make a key")
    rc, text = openssl("rsa", "-pubout", data=pem)
    if rc:
        raise Refuse("openssl could not write the public key")
    made = []
    try:
        for path, data, mode in ((key, pem, 0o600), (pub, text, 0o644)):
            with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_CLOEXEC, mode), "wb") as f:
                made.append(path)
                f.write(data)
        private_key(key)
    except BaseException:                            # no half a pair: it would block every later keygen here
        for path in made:
            os.unlink(path)
        raise
    return key, pub


def sign(manifest, key):
    rc, sig = openssl("dgst", "-sha256", *PKCS1, "-sign", key, data=CONTEXT + manifest)
    if rc or len(sig) != SIG_LEN:
        raise Refuse("openssl could not sign the manifest")
    return sig


def signature_ok(manifest, sig, pub):
    with tempfile.NamedTemporaryFile() as f:
        f.write(sig)
        f.flush()
        rc, out = openssl("dgst", "-sha256", *PKCS1, "-verify", pub, "-signature", f.name, data=CONTEXT + manifest)
    return rc == 0 and out.strip() == b"Verified OK"


# ------------------------------------------------------------------ manifest

class Manifest:
    def __init__(self):
        self.model = self.build = self.release = self.super = None
        self.gpt = {}       # name -> dict(n, start, len, type)
        self.items = {}     # (kind, name) -> dict(len, chunks=[(length, sha256, source, file offset or None)])


def parse(raw, payload, size):
    """The manifest of a file whose signature is good. payload: offset of the first chunk; size: length of the file."""
    try:
        text = raw.decode("ascii")
    except UnicodeDecodeError as e:
        raise Refuse("manifest: not ASCII") from e
    if not text.endswith("\n"):
        raise Refuse("manifest: no final newline")
    m, item, left, pos, order = Manifest(), None, 0, payload, []
    for no, line in enumerate(text[:-1].split("\n"), 1):
        kind = line.split(" ", 1)[0]
        got = RECORDS[kind].fullmatch(line) if kind in RECORDS else None
        if not got:
            raise Refuse(f"manifest line {no}: not a valid record")
        if left and kind != "chunk":
            raise Refuse(f"manifest line {no}: the item before it is not complete")
        order.append(kind)
        if kind in ("model", "build", "release", "super"):
            if order != ["model", "build", "release", "super"][:no]:
                raise Refuse(f"manifest line {no}: {kind} is not in its place")
            setattr(m, kind, got[1] if kind in ("model", "release") else int(got[1]))
        elif kind == "gpt":
            n, name = int(got[1]), got[2]
            if m.super is None or m.items or name in m.gpt or n <= max((p["n"] for p in m.gpt.values()), default=0):
                raise Refuse(f"manifest line {no}: partition {name} is not in its place")
            m.gpt[name] = dict(n=n, start=int(got[3]), len=int(got[4]), type=got[5])
        elif kind == "item":
            key, left = (got[1], got[2]), int(got[3])
            if not m.gpt or key in m.items or (m.items and KINDS.index(key[0]) < KINDS.index(next(reversed(m.items))[0])):
                raise Refuse(f"manifest line {no}: item {key[1]} is not in its place")
            if key[1] not in {"head": ("super",), "esp": ESP_FILES, "engine": ("engine",)}.get(key[0], (key[1],)):
                raise Refuse(f"manifest line {no}: unknown item {key[1]}")
            if left > LIMITS.get(key, LIMITS.get(key[0], m.super)):
                raise Refuse(f"manifest line {no}: item {key[1]} is too large")
            item = m.items[key] = dict(len=left, chunks=[])
        else:
            n = int(got[1])
            if not left or n != min(left, CHUNK):
                raise Refuse(f"manifest line {no}: wrong chunk length")
            if got[3] == "slot" and next(reversed(m.items))[0] not in ("dyn", "phys"):
                raise Refuse(f"manifest line {no}: only partitions can come from the running slot")
            item["chunks"].append((n, got[2], got[3], pos if got[3] == "file" else None))
            pos += up(n) if got[3] == "file" else 0
            left -= n
    if left or not m.items:
        raise Refuse("manifest: ends inside an item")
    if ("engine", "engine") not in m.items:
        raise Refuse("manifest: no engine")
    if pos != size:
        raise Refuse(f"the file has {size} bytes, its manifest describes {pos}")
    return m


class Update:
    """A verified update file. read(offset, length) supplies the file's bytes; pub is the trusted public key."""

    def __init__(self, read, size, pub):
        self._read = read
        try:
            pub_read, pub_size = file_reader(pub)
            pem = pub_read(0, min(pub_size, 1 << 16))
        except (OSError, TypeError) as e:
            raise Refuse("cannot read the public update key") from e
        if not pem.startswith(b"-----BEGIN PUBLIC KEY-----") or b"PRIVATE" in pem:       # OpenSSL takes a private one as well
            raise Refuse("the public update key is not a public key")
        with tempfile.NamedTemporaryFile() as key:       # a private copy: the key that is checked is the key that is used
            key.write(pem)
            key.flush()
            self.key = avb_key_sha256(modulus(key.name, True))
            self.manifest = self._open(size, key.name)

    def _open(self, size, pub):
        if size < 2 * BLOCK or size % BLOCK:
            raise Refuse("not an update file (wrong size)")
        frame = self._bytes(0, BLOCK)
        length, = struct.unpack_from("<Q", frame, len(MAGIC))
        head = len(MAGIC) + 8
        if frame[:len(MAGIC)] != MAGIC or any(frame[head + SIG_LEN:]):
            raise Refuse("not an update file")
        if not 0 < length <= MANIFEST_MAX or BLOCK + up(length) > size:
            raise Refuse("not an update file (manifest length)")
        raw = self._bytes(BLOCK, up(length))
        manifest, rest = raw[:length], raw[length:]
        if not signature_ok(manifest, frame[head:head + SIG_LEN], pub):
            raise Refuse("the update file is not signed with your update key")
        if any(rest):
            raise Refuse("the update file has data after its manifest")
        return parse(manifest, BLOCK + up(length), size)

    def _bytes(self, off, n):
        b = self._read(off, n)
        if len(b) != n:
            raise Refuse("the update file is shorter than expected")
        return b

    def chunk(self, kind, name, i, slot=None):
        """Chunk i of the item, checked. slot(offset, length) reads the same item of the running slot."""
        n, want, source, at = self.manifest.items[kind, name]["chunks"][i]
        if source == "zero":
            b = bytes(n)
        elif source == "file":
            b = self._bytes(at, up(n))
            if any(b[n:]):
                raise Refuse(f"{name}: data after a chunk")
            b = b[:n]
        elif slot is None:
            raise Refuse(f"{name}: needs the running slot")
        else:
            b = slot(i * CHUNK, n)
        if len(b) != n or hashlib.sha256(b).hexdigest() != want:
            raise Refuse(f"{name}: " + ("the running system differs from the release this update was made for"
                                        if source == "slot" else "the update file is damaged"))
        return b

    def chunks(self, kind, name, slot=None):
        for i in range(len(self.manifest.items[kind, name]["chunks"])):
            yield self.chunk(kind, name, i, slot)

    def data(self, kind, name):
        return b"".join(self.chunks(kind, name))


def check_installed(m, model, build, release):
    """Refusals that need no disk access: another model, an older Google build, an older project release."""
    if m.model != model:
        raise Refuse(f"the update is for {m.model}, this is {model}")
    if m.build < build:
        raise Refuse(f"the update has an older Google build ({m.build}) than this system ({build})")
    if version(m.release) < version(release):
        raise Refuse(f"the update is release {m.release}, older than this system ({release})")


# ------------------------------------------------------------------ an update file as the release of gbos-update.py

RELEASE_IDENT = "signed update file, release "


def installed_release(inst):
    """Project release of the running slot, from the record the last update left. None: there is no record, or it names
    an image, which does not say its release. A record that cannot be read or does not fit is refused, not ignored."""
    path = f"/gbos/{inst.current}/release.txt"
    if path not in inst.fatcheck.files:              # our own reader's list: mtools gives an empty one for an error as well
        return None
    text = inst.fat.read(path).decode(errors="replace")
    lines = text.splitlines()
    if len(lines) != 3 or not text.endswith("\n") or lines[:2] != [f"google build {inst.build}", inst.fingerprint]:
        raise Refuse(f"the record of the installed release ({path}) is damaged")
    if not lines[2].startswith(RELEASE_IDENT):
        return None
    version(lines[2][len(RELEASE_IDENT):])
    return lines[2][len(RELEASE_IDENT):]


class FileEsp:
    """The part of Fat that Release uses, from the update file."""

    def __init__(self, update):
        self.update = update

    def exists(self, path):
        return ("esp", path) in self.update.manifest.items

    def read(self, path):
        if not self.exists(path):
            raise Refuse(f"the update file has no {path}")
        return self.update.data("esp", path)


def release_of(update, disk, eng, tmp, unknown_release_ok=False):
    """What apply() of gbos-update.py takes as a release, read from a verified update file and the disk's running slot.
    Nothing is written. Every chunk is checked here once, so a damaged file or another running system is refused before
    the first write, and again whenever it is read. unknown_release_ok: go on when the installed project release was
    never recorded (systems installed from the stick), so that an older one cannot be told."""
    m = update.manifest
    inst = eng.Installed(disk, tmp)
    if update.key == inst.key:
        raise Refuse("the update key is the AVB key of this system")
    known = installed_release(inst)
    if known is None and not unknown_release_ok:
        raise Refuse("the installed system does not say which release it is, so an older update cannot be told")
    check_installed(m, inst.model, inst.build, known or "0.0.0")

    slots = {}
    for kind, name in m.items:
        if kind == "phys" and f"{name}_{inst.current}" in inst.gpt:
            p = inst.gpt[f"{name}_{inst.current}"]
            slots[kind, name] = eng.extent_reader(disk.pread, [(p["start"], p["len"])])
        q = inst.lp.part(f"{name}_{inst.current}") if kind == "dyn" else None
        if q is not None:
            slots[kind, name] = eng.extent_reader(disk.pread, [(inst.super["start"] + a * eng.SECTOR, n * eng.SECTOR) for a, n in q["extents"]])
    for key in m.items:
        for _ in update.chunks(*key, slot=slots.get(key)):
            pass

    if ("head", "super") not in m.items:
        raise Refuse("the update file has no super metadata")
    head = update.data("head", "super")
    lp = eng.LP.read(lambda off, n: head[off:off + n], m.super)      # refuses extents that overlap or leave super
    dyn = {p["name"][:-2]: [(a * eng.SECTOR, n * eng.SECTOR) for a, n in p["extents"]]
           for p in lp.parts if p["name"].endswith("_a") and p["extents"]}
    lengths = {("head", "super"): lp.first * eng.SECTOR} | {("dyn", n): sum(x for _, x in e) for n, e in dyn.items()}
    lengths |= {("phys", n): m.gpt.get(f"{n}_a", {}).get("len") for n in eng.SLOT_PHYS}
    if lengths != {k: i["len"] for k, i in m.items.items() if k[0] in ("head", "dyn", "phys")}:
        raise Refuse("the update file's partitions do not match its own super metadata and partition table")

    ranges, last = [(0, len(head), ("head", "super"), 0)], [None, b""]      # (start, end, item, offset in the item)
    for name, extents in dyn.items():
        at = 0
        for start, length in extents:
            ranges.append((start, start + length, ("dyn", name), at))
            at += length

    def chunk(key, i):
        try:
            return update.chunk(*key, i, slot=slots.get(key))
        except Refuse as e:                      # while apply() writes: its own type, so that it reports a stopped update
            raise eng.Refuse(str(e)) from e

    def super_rd(off, n):
        out = []
        while n:
            hit = next((r for r in ranges if r[0] <= off < r[1]), None)
            if hit is None:
                raise Refuse("the update file has no data for this part of super")
            start, end, key, at = hit
            i, skip = divmod(at + off - start, CHUNK)
            if last[0] != (key, i):
                last[:] = [(key, i), chunk(key, i)]
            piece = last[1][skip:skip + min(n, end - off)]
            out.append(piece)
            off, n = off + len(piece), n - len(piece)
        return b"".join(out)

    def read_phys(name):
        key = "phys", name[:-2]
        if not name.endswith("_a") or key not in m.items:
            raise Refuse(f"the update file has no {name}")
        return (chunk(key, i) for i in range(len(m.items[key]["chunks"])))

    rel = eng.Release(m.gpt, read_phys, super_rd, m.super, FileEsp(update), RELEASE_IDENT + m.release)
    if (rel.model, rel.build) != (m.model, m.build):
        raise Refuse("the update file's content is another model or Google build than its manifest says")
    return rel


# ------------------------------------------------------------------ installing it

def disk_mode(inst, eng):
    """stick or nvme: whether the installed entries keep the internal disk's driver from starting (on a stick)."""
    found = set()
    for name, e in inst.entries.items():
        if inst.slot_of[name]:
            block = [x for x in e["options"].split() if x.startswith("initcall_blacklist=")]
            found.add({eng.LIFT: "stick", "initcall_blacklist=mei_me_driver_init": "nvme"}.get(" ".join(block)))
    if len(found) != 1 or None in found:
        raise Refuse("cannot tell from the boot menu whether this is the internal disk")
    return found.pop()


def record(inst, disk, eng, build, fingerprint, ident):
    """The end of an update: the new slot's release, then the state file goes."""
    inst.fat.write(f"/gbos/{inst.target}/release.txt", f"google build {build}\n{fingerprint}\n{ident}\n".encode())
    disk.sync_drop()
    inst.end_progress()
    done = eng.Installed(disk, tempfile.mkdtemp(dir=inst.fat.tmp))
    if done.resume or (done.current, done.build, done.key) != (inst.target, build, inst.key):
        raise eng.Failed("the boot menu does not start the new slot")


def finish_menu(inst, disk, rel, eng, tmp, mode):
    """The rest of an update that stopped between its boot entries. The new slot may have been started since, so it is
    compared with the release and not written again."""
    t = inst.target
    eng.check(inst, rel, mode)
    bf = eng.boot_files(inst, rel, mode, tmp)
    other = eng.differs(inst, rel, bf)
    if other:
        raise Refuse(f"{other} is not what this update writes; update from the installer stick")
    if not any(n.startswith(eng.PREV) and s == inst.current for n, s in inst.slot_of.items()):
        raise Refuse("the previous version is not on the boot menu; update from the installer stick")
    inst.begin()
    for path, text in [*(("/loader/entries/" + n, x) for n, x in bf["entries"].items()), ("/loader/loader.conf", bf["loader"])]:
        inst.fat.write(path, text.encode())          # one at a time, and only what is missing: the others start the new slot
        disk.sync_drop()
    record(inst, disk, eng, rel.build, rel.fingerprint, rel.ident)


def finish_records(inst, disk, eng, ident):
    """The end of an update whose menu is complete, without its file: what is missing is known from the disk."""
    ramdisk, _ = eng.split_initrd(inst.fat.read(inst.entries[inst.default]["initrd"][-1]))
    fingerprint = eng.ramdisk_prop(ramdisk, "ro.bootimage.build.fingerprint")
    vbmeta = inst.gpt[f"vbmeta_{inst.target}"]
    if eng.vbmeta_key(disk.pread(vbmeta["start"], vbmeta["len"])) != inst.key:
        raise Refuse(f"slot {inst.target} is damaged; update from the installer stick")
    inst.begin()
    record(inst, disk, eng, eng.build_id(fingerprint), fingerprint, ident)
    eng.WRITING.clear()


def install(update, disk, eng, tmp, unknown_release_ok=False):
    """Install a verified update file, or finish the update that stopped halfway. An update that stopped after its first
    boot entry is only finished, never written over: by then the new slot may have been started, and Android may have
    upgraded /data for it."""
    if not disk.write:
        raise Refuse("the disk is open for reading only")
    inst = eng.Installed(disk, tmp)
    phase, ident = eng.menu_phase(inst), RELEASE_IDENT + update.manifest.release
    if phase:
        started = re.findall(r"^release (.*)$", inst.state_original, re.M)
        if inst.shared_digest or len(started) != 1:
            raise Refuse(f"{eng.STATE} is not from this kind of update; update from the installer stick")
        if started[0] != ident:
            if phase == "part":
                raise Refuse(f"another update ({started[0]}) stopped while it changed the boot menu; run that one again, or "
                             "update from the installer stick")
            if not inst.unproved(inst.target):       # else that slot did not get whole: it is written again
                finish_records(inst, disk, eng, started[0])
                inst = eng.Installed(disk, tmp)
            phase = ""
    rel, mode = release_of(update, disk, eng, tmp, unknown_release_ok), disk_mode(inst, eng)
    if phase:
        finish_menu(inst, disk, rel, eng, tmp, mode)
    else:
        eng.apply(disk, rel, mode, False, None, tmp)


# ------------------------------------------------------------------ writer

def engine_module():
    spec = importlib.util.spec_from_file_location("gbos_update", Path(__file__).resolve().parent / "gbos-update.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def items_of(rel, eng, engine):
    """(kind, name, length, reader(offset, length)) of everything an update takes from a release."""
    out = [("head", "super", rel.lp.first * eng.SECTOR, rel.super_rd)]

    for name, p in sorted(rel.dyn.items()):
        extents = [(a * eng.SECTOR, n * eng.SECTOR) for a, n in p["extents"]]
        out.append(("dyn", name, sum(n for _, n in extents), eng.extent_reader(rel.super_rd, extents)))
    for name in eng.SLOT_PHYS:
        data = b"".join(rel.read_phys(f"{name}_a"))
        out.append(("phys", name, len(data), lambda off, n, data=data: data[off:off + n]))
    for path in ("/kernel.efi", "/initrd.img", "/loader/loader.conf", *("/loader/entries/" + n for n in rel.entries)):
        data = rel.esp.read(path)
        out.append(("esp", path, len(data), lambda off, n, data=data: data[off:off + n]))
    return [*out, ("engine", "engine", len(engine), lambda off, n: engine[off:off + n])]


def write_update(rel, key, release, out, eng, engine, against=None):
    """Write the signed file. A chunk that the older release has at the same place is left out (source: slot)."""
    if avb_key_sha256(private_key(key)) == rel.key:
        raise Refuse("the update key is the AVB key; make a separate one (keygen)")
    version(release)
    old = {(k, n): (length, read) for k, n, length, read in items_of(against, eng, engine)} if against is not None else {}
    lines = [f"model {rel.model}", f"build {rel.build}", f"release {release}", f"super {rel.super_size}"]
    for name, p in sorted(rel.layout.items(), key=lambda x: x[1]["n"]):
        lines.append(f"gpt {p['n']} {name} {p['start']} {p['len']} {p['type'].lower()}")
    items = items_of(rel, eng, engine)
    payload = []                                       # (reader, offset, length) of the chunks that go into the file
    for kind, name, length, read in items:
        lines.append(f"item {kind} {name} {length}")
        same = old.get((kind, name)) if kind in ("dyn", "phys") else None
        for off in range(0, length, CHUNK):
            n = min(CHUNK, length - off)
            b = read(off, n)
            if len(b) != n:
                raise Refuse(f"release: {name} is shorter than expected")
            source = "zero" if not any(b) else "slot" if same and off + n <= same[0] and same[1](off, n) == b else "file"
            if source == "file":
                payload.append((read, off, n, hashlib.sha256(b).hexdigest()))
            lines.append(f"chunk {n} {hashlib.sha256(b).hexdigest()} {source}")
    manifest = ("\n".join(lines) + "\n").encode("ascii")
    if len(manifest) > MANIFEST_MAX:
        raise Refuse("the manifest is too large")
    size = BLOCK + up(len(manifest)) + sum(up(n) for _, _, n, _ in payload)
    parse(manifest, BLOCK + up(len(manifest)), size)   # the writer never signs what the reader would refuse
    frame = MAGIC + struct.pack("<Q", len(manifest)) + sign(manifest, key)
    part = Path(str(out) + ".part")
    fd = os.open(part, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW | os.O_CLOEXEC, 0o644)
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(frame.ljust(BLOCK, b"\0") + manifest.ljust(up(len(manifest)), b"\0"))
            for read, off, n, want in payload:
                b = read(off, n)
                if hashlib.sha256(b).hexdigest() != want:
                    raise Refuse("the release changed while it was read")
                f.write(b.ljust(up(n), b"\0"))
            f.flush()
            os.fsync(f.fileno())
        os.replace(part, out)
    except BaseException:
        os.unlink(part)
        raise
    return size


def file_reader(path):
    """(read(offset, length), size) of a regular file, which is closed as soon as nothing holds read any more"""
    fd = os.open(path, os.O_RDONLY | os.O_CLOEXEC | os.O_NONBLOCK | os.O_NOFOLLOW | os.O_NOCTTY)
    st = os.fstat(fd)
    if not stat.S_ISREG(st.st_mode):
        os.close(fd)
        raise Refuse(f"{path} is not a regular file")
    read = lambda off, n: os.pread(fd, n, off)
    weakref.finalize(read, os.close, fd)
    return read, st.st_size


def main(argv):
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("keygen").add_argument("dir")
    mk = sub.add_parser("make")
    for name in ("--image", "--key", "--release", "--out", "--engine"):
        mk.add_argument(name, required=True)
    mk.add_argument("--against")
    ck = sub.add_parser("check")
    ck.add_argument("file")
    ck.add_argument("--pub", required=True)
    a = ap.parse_args(argv)
    try:
        if a.cmd == "keygen":
            key, pub = keygen(a.dir)
            print(f"update key: {key} (keep it private), public key: {pub}")
        elif a.cmd == "make":
            eng = engine_module()
            with tempfile.TemporaryDirectory(prefix="gbos-update-file-") as tmp:
                rels = []
                for n, image in enumerate(filter(None, (a.image, a.against))):
                    os.mkdir(os.path.join(tmp, str(n)))
                    try:
                        rels.append(eng.image_release(image, os.path.join(tmp, str(n))))
                    except (eng.Refuse, RuntimeError) as e:
                        raise Refuse(str(e)) from e
                size = write_update(rels[0], a.key, a.release, a.out, eng, Path(a.engine).read_bytes(),
                                    rels[1] if a.against else None)
            print(f"wrote {a.out}: {size} bytes")
        else:
            read, size = file_reader(a.file)
            u = Update(read, size, a.pub)
            inside = elsewhere = 0
            for (kind, name), item in u.manifest.items.items():
                for i, (n, _, source, _) in enumerate(item["chunks"]):
                    if source == "slot":
                        elsewhere += n
                    else:
                        u.chunk(kind, name, i)
                        inside += n if source == "file" else 0
            m = u.manifest
            print(f"signature OK: {m.model}, Google build {m.build}, release {m.release}; {inside} bytes of data in the file, "
                  "all checked" + (f"; {elsewhere} bytes come from the running system and are checked there" if elsewhere else ""))
    except (Refuse, OSError) as e:
        print(f"REFUSED: {e}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

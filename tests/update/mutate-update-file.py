#!/usr/bin/env python3
"""Mutation check for install/gbos_update_file.py: each mutant takes one check away in a temp copy - never in place - and
tests/update/update-file-test.py must fail on the copy with a failed check, not with a crash. release_of(), install() and what
follows from them need a disk: their mutants are the uf- ones of mutate.py.

usage: tests/update/mutate-update-file.py [NAME ...]"""
import os, shutil, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOURCES = {n: (ROOT / "install" / n).read_text() for n in ("gbos_update_file.py", "gbos-update.py")}   # the engine's part of it too
OFF = "if False:"
MUTANTS = {
    # signature and keys
    "signature ignored": ("        if not signature_ok(manifest, frame[head:head + SIG_LEN], pub):", "        " + OFF),
    "signature result": ('    return rc == 0 and out.strip() == b"Verified OK"', "    return True"),
    "verify without context": ('"-signature", f.name, data=CONTEXT + manifest)', '"-signature", f.name, data=manifest)'),
    "context string": ('CONTEXT = b"GBOS update manifest v1\\0"', 'CONTEXT = b"GBOS update manifest v2\\0"'),
    "magic string": ('MAGIC = b"GBOS update v1\\n\\0"', 'MAGIC = b"GBOS update v2\\n\\0"'),
    "sha-1 signature": ('openssl("dgst", "-sha256"', 'openssl("dgst", "-sha1"'),
    "padding not fixed": ('PKCS1 = ("-sigopt", "rsa_padding_mode:pkcs1")', "PKCS1 = ()"),
    "public key not checked": ("            self.key = avb_key_sha256(modulus(key.name, True))\n", '            self.key = ""\n'),
    "public key type": ('        if not pem.startswith(b"-----BEGIN PUBLIC KEY-----") or b"PRIVATE" in pem:', "        " + OFF),
    "private part in public key": (' or b"PRIVATE" in pem:', ":"),
    "public key read twice": ("            self.manifest = self._open(size, key.name)", "            self.manifest = self._open(size, pub)"),
    "caller's openssl settings": ("capture_output=True, env=env)", "capture_output=True, env=None)"),
    "exponent": (' or exp != ["65537"]', ""),
    "modulus size": (" or len(mod[0]) != 1024 or int(mod[0], 16) >> 4095 != 1", ""),
    "key mode": (" or st.st_mode & 0o077", ""),
    "key owner": (" or st.st_uid != os.geteuid() or st.st_mode & 0o077", " or st.st_mode & 0o077"),
    "key symlink": ("        st = os.lstat(path)", "        st = os.stat(path)"),
    "key folder mode": ("    if st.st_uid != os.geteuid() or st.st_mode & 0o022:", "    if st.st_uid != os.geteuid():"),
    "key folder owner": ("    if st.st_uid != os.geteuid() or st.st_mode & 0o022:", "    if st.st_mode & 0o022:"),
    "key replaced": ("    if os.path.lexists(key) or os.path.lexists(pub):", "    " + OFF),
    "key replaced in a race": ("os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_CLOEXEC, mode)", "os.O_WRONLY | os.O_CREAT | os.O_CLOEXEC, mode)"),
    "half a key pair": ("        for path in made:\n            os.unlink(path)\n", ""),
    "avb key allowed": ("    if avb_key_sha256(private_key(key)) == rel.key:", "    private_key(key)\n    " + OFF),
    "avb raw key": ("    if avb_key_sha256(private_key(key)) == rel.key:", "    if private_key(key) == rel.key:"),
    "avb n0inv": ("n0inv = -pow(n, -1, 1 << 32)", "n0inv = pow(n, -1, 1 << 32)"),
    "avb rr": ("pow(2, 2 * bits, n)", "pow(2, bits, n)"),
    # frame
    "frame padding": ("        if frame[:len(MAGIC)] != MAGIC or any(frame[head + SIG_LEN:]):", "        if frame[:len(MAGIC)] != MAGIC:"),
    "magic": ("        if frame[:len(MAGIC)] != MAGIC or any(", "        if any("),
    "length limit": ("        if not 0 < length <= MANIFEST_MAX or", "        if not 0 < length <= size or"),
    "limit too high": ("MANIFEST_MAX = 4 << 20", "MANIFEST_MAX = 64 << 30"),
    "length bound": ("        if not 0 < length <= MANIFEST_MAX or BLOCK + up(length) > size:", "        if BLOCK + up(length) > size:"),
    "length in file": (" or BLOCK + up(length) > size:", ":"),
    "manifest padding": ("        if any(rest):", "        " + OFF),
    "file size": ("    if pos != size:", "    " + OFF),
    "file never closed": ("    weakref.finalize(read, os.close, fd)\n", ""),
    "short read": ('            raise Refuse("the update file is shorter than expected")', "            b = b.ljust(n, b'\\0')"),
    # chunks
    "chunk hash": ("        if len(b) != n or hashlib.sha256(b).hexdigest() != want:", "        if len(b) != n:"),
    "zero chunk hash": ("        if len(b) != n or hashlib", '        if source != "zero" and hashlib'),
    "chunk padding": ("            if any(b[n:]):", "            " + OFF),
    "chunk offset in slot": ("            b = slot(i * CHUNK, n)", "            b = slot(0, n)"),
    "several extents": ("                off, n = 0, n - take", "                off, n = 0, 0"),
    # manifest
    "order of head": ('            if order != ["model", "build", "release", "super"][:no]:', "            " + OFF),
    "item twice": ("or key in m.items or (", "or ("),
    "kind order": (" or (m.items and KINDS.index(key[0]) < KINDS.index(next(reversed(m.items))[0]))", ""),
    "unknown item": ('            if key[1] not in {"head"', '            if False and key[1] not in {"head"'),
    "item size": ("            if left > LIMITS.get(key, LIMITS.get(key[0], m.super)):", "            " + OFF),
    "vbmeta size": ("LIMITS.get(key, LIMITS.get(key[0], m.super))", "LIMITS.get(key[0], m.super)"),
    "no engine": ('    if ("engine", "engine") not in m.items:', "    " + OFF),
    "partition twice": (" or name in m.gpt or n <=", " or n <="),
    "partition order": (' or n <= max((p["n"] for p in m.gpt.values()), default=0)', ""),
    "partition late": ("            if m.super is None or m.items or name", "            if m.super is None or name"),
    "partition early": ("            if m.super is None or m.items or name", "            if m.items or name"),
    "slot for other items": ('            if got[3] == "slot" and', "            if False and"),
    "slot for the head": ('not in ("dyn", "phys"):\n', 'not in ("head", "dyn", "phys"):\n'),
    "chunk length": ("            if not left or n != min(left, CHUNK):", "            if not left:"),
    "item incomplete": ('        if left and kind != "chunk":', "        " + OFF),
    "end inside item": ("    if left or not m.items:", "    if not m.items:"),
    "no items": ("    if left or not m.items:", "    if left:"),
    "whole line": ("        got = RECORDS[kind].fullmatch(line) if", "        got = RECORDS[kind].match(line) if"),
    "final newline": ('    if not text.endswith("\\n"):\n        raise Refuse("manifest: no', '    if False:\n        raise Refuse("manifest: no'),
    # what is installed
    "model": ("    if m.model != model:", "    " + OFF),
    "older build": ("    if m.build < build:", "    " + OFF),
    "older release": ("    if version(m.release) < version(release):", "    if m.release < release:"),
    # writer and command line
    "writer signs junk": ("    parse(manifest, BLOCK + up(len(manifest)), size)   #", "    pass   #"),
    "zero not detected": ('            source = "zero" if not any(b) else ', "            source = "),
    "delta wrong place": (" and same[1](off, n) == b else", " else"),
    "changed release": ("                if hashlib.sha256(b).hexdigest() != want:\n", "                if False:\n"),
    "part file followed": ("os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW | os.O_CLOEXEC, 0o644)", "os.O_WRONLY | os.O_CREAT | os.O_CLOEXEC, 0o644)"),
    "part file left": ("    except BaseException:\n        os.unlink(part)\n        raise\n", "    finally:\n        pass\n"),
    "not a regular file": ("    if not stat.S_ISREG(st.st_mode):\n        os.close(fd)", "    if False:\n        os.close(fd)"),
    "file symlink": (" | os.O_NONBLOCK | os.O_NOFOLLOW", " | os.O_NONBLOCK"),
    "fifo": (" | os.O_NONBLOCK | os.O_NOFOLLOW", " | os.O_NOFOLLOW"),
    "check hashes nothing": ("                        u.chunk(kind, name, i)\n", "                        pass\n"),
    "check skips deltas": ('                    if source == "slot":', '                    if any(c[2] == "slot" for c in item["chunks"]):'),
}
# not here: only openssl's exit code used (it exits 1 on every bad signature), and signature length and manifest limit in the
# writer (parse() repeats them)


def run_one(name, work):
    old, new = MUTANTS[name]
    where = next((f for f, text in SOURCES.items() if old in text), "gbos_update_file.py")
    n = SOURCES[where].count(old)
    if n != (2 if name == "sha-1 signature" else 1):
        return name, "STALE", f"the original text occurs {n} times (update this list)"
    top = work / name.replace(" ", "-")
    for d in ("install", "tests/update"):
        (top / d).mkdir(parents=True)
    shutil.copy(ROOT / "tests/update/update-file-test.py", top / "tests/update")
    shutil.copytree(ROOT / "tests/update/fixtures", top / "tests/update/fixtures")
    for f, text in SOURCES.items():
        (top / "install" / f).write_text(text.replace(old, new) if f == where else text)
    try:
        r = subprocess.run([sys.executable, str(top / "tests/update/update-file-test.py")], capture_output=True, text=True, timeout=300)
    except subprocess.TimeoutExpired:
        return name, "killed", "timed out"
    lines = r.stderr.strip().splitlines() or [""]
    # an error counts only if it is the module's own refusal of something that must be accepted
    refusals = sum(l.startswith("gbos_update_file.Refuse: ") for l in lines)
    errors = sum(l.startswith("ERROR: ") for l in lines)
    checked = "failures=" in lines[-1] or errors and refusals >= errors
    return name, "SURVIVED" if r.returncode == 0 else "killed" if checked else "CRASH", lines[-1]


def main(names):
    if set(names) - set(MUTANTS):
        sys.exit(f"unknown: {sorted(set(names) - set(MUTANTS))}")
    bad = 0
    with tempfile.TemporaryDirectory(prefix="gbos-update-file-mutants-") as work:
        with ThreadPoolExecutor(min(4, os.cpu_count() or 1)) as ex:
            for name, verdict, detail in ex.map(lambda n: run_one(n, Path(work)), names or MUTANTS):
                if verdict != "killed":
                    print(f"{verdict:9} {name}: {detail}", flush=True)
                    bad += 1
    total = len(names or MUTANTS)
    print(f"{total - bad}/{total} mutants killed by a failed check")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

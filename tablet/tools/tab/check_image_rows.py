#!/usr/bin/env python3
"""No file of Google's image, and no table made out of its policy, in an APK or in a source tree.

  check_image_rows.py THING...      an APK (also inside the archives it carries), or a directory (its files in git)

Finds: a file whose sha256 is in guest/sha-guest.txt; more than MOST lines in one file that look like rows of the broker's
table, statements of Android's policy language or lines of a contexts file. Our own lists are short: guest/policy, and the two
contexts files in guest/vendor. Also finds a test tool that must stay out of a release (TEST_TOOL), in an archive or as a
program. Exit 1 and one line for each finding."""
import hashlib
import io
import re
import subprocess
import sys
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
MOST = 40
TEST_TOOL = b"rehost: emulator test tool, not for release"
ROW = re.compile(rb"^[\w.-]+ [\w.-]+ (?:binder|service_manager|hwservice_manager|keystore2|keystore2_key|property_service) [\w,]+$", re.M)
CIL = re.compile(rb"^\((?:allowx?|neverallowx?|typeattributeset|typeattribute|type|typetransition|roletype|expandtypeattribute) ", re.M)
CONTEXT = re.compile(rb"^\S+\s+(?:exact\s+)?u:object_r:\w+:s0", re.M)
KINDS = {"rows of a policy table": ROW, "policy statements": CIL, "lines of a contexts file": CONTEXT}


def image_files():
    lines = (REPO / "guest/sha-guest.txt").read_text().splitlines()
    files = dict(ln.split("  ", 1) for ln in lines if ln)
    files.pop(hashlib.sha256(b"").hexdigest(), None)
    return files


def scan(data, name, image):
    known = image.get(hashlib.sha256(data).hexdigest())
    if known:
        yield f"{name}: is the image's file {known}"
    if TEST_TOOL in data and (" > " in name or data.startswith(b"\x7fELF")):
        yield f"{name}: a test tool for emulators"
    for kind, shape in KINDS.items():
        n = sum(1 for _ in shape.finditer(data.replace(b"\r", b"")))
        if n > MOST:
            yield f"{name}: {n} {kind}"
    if data[:2] == b"PK" and zipfile.is_zipfile(io.BytesIO(data)):
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            for i in z.infolist():
                if not i.is_dir():
                    yield from scan(z.read(i), f"{name} > {i.filename}", image)


def things(path):
    if path.is_dir():
        for f in subprocess.run(["git", "-C", path, "ls-files", "-z"], check=True, capture_output=True, text=True).stdout.split("\0"):
            if f and (path / f).is_file() and not (path / f).is_symlink():
                yield f, (path / f).read_bytes()
    else:
        yield path.name, path.read_bytes()


def main(args):
    image = image_files()
    found = [line for a in args for name, data in things(Path(a)) for line in scan(data, name, image)]
    print("\n".join(found) if found else "no file or table of the image and no test tool in: " + ", ".join(args))
    return bool(found)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]) if len(sys.argv) > 1 else __doc__)

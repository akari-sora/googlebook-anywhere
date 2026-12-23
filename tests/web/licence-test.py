#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Every file of web/ has an SPDX line in its first lines, and it says what the table in web/LICENSES.md says. Exactly one row of
the table names each file. Texts and results have no such line: the table alone covers them."""
import fnmatch
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
UNTAGGED = ("*.md", "bench/results/*.json")
TAG = re.compile(r"SPDX-License-Identifier: ([\w.+-]+(?: (?:AND|OR|WITH) [\w.+-]+)*)")


def table(text):
    """[(patterns, licence or None)] of the section about the files in Git; a pattern that ends in / is a directory."""
    part = text.split("## Files in this directory", 1)[1].split("\n## ", 1)[0]
    rows = [[c.strip() for c in line.strip("|").split("|")] for line in part.splitlines() if line.startswith("| ")][1:]
    rows = [(re.findall(r"`([^`]+)`", r[0]), re.match(r"(?:GPL|MIT|OFL)[\w.+-]*(?: (?:AND|OR|WITH) [\w.+-]+)*", r[1])) for r in rows if "---" not in r[0]]
    return [(p, m and m[0]) for p, m in rows]


def wrong(files, rows):
    """What is wrong with files ({path in web/: text})."""
    out = []
    for path, text in files.items():
        if path.endswith(".license"):
            continue  # looked at with the file it stands beside
        hits = [lic for pats, lic in rows if any(path.startswith(p) if p.endswith("/") else fnmatch.fnmatchcase(path, p) for p in pats)]
        if len(hits) != 1:
            out.append(f"{path}: {len(hits)} rows of LICENSES.md name it")
            continue
        head = files.get(path + ".license", text)
        # a patch: everything before its first change (a commit message comes first); any other file: its first lines
        head = ("\n" + head).split("\ndiff --git ", 1)[0] if path.endswith(".patch") else "\n".join(head.splitlines()[:12])
        found = TAG.search(head)
        if found and found[1] != hits[0]:
            out.append(f"{path}: says {found[1]}, LICENSES.md says {hits[0]}")
        if not found and hits[0] and not any(fnmatch.fnmatchcase(path, p) for p in UNTAGGED):
            out.append(f"{path}: no SPDX line")
    return out


def main():
    ls = subprocess.run(["git", "-C", str(ROOT / "web"), "ls-files", "-z"], capture_output=True, text=True, check=True).stdout
    files = {f: (ROOT / "web" / f).read_text(encoding="utf-8", errors="replace") for f in ls.split("\0") if f}
    rows = table(files["LICENSES.md"])
    bad = wrong(files, rows)
    page, clean = files["page/snap.ts"], not bad
    for name, change, want in (  # the test itself, on files that are right
        ("a file without a line", {"page/snap.ts": page.replace("SPDX", "")}, "page/snap.ts: no SPDX line"),
        ("a file that contradicts the table", {"page/snap.ts": page.replace("GPL-3.0-or-later", "GPL-2.0-only")},
         "page/snap.ts: says GPL-2.0-only, LICENSES.md says GPL-3.0-or-later"),
        ("a patch with the line only among its changes", {"kernel/linux/y.patch": "diff --git a/x b/x\n+// SPDX-License-Identifier: GPL-2.0-only\n"},
         "kernel/linux/y.patch: no SPDX line"),
        ("a file that no row names", {"new.txt": page}, "new.txt: 0 rows of LICENSES.md name it"),
        ("a patch whose .license contradicts", {"kernel/linux/x.patch": "", "kernel/linux/x.patch.license": page},
         "kernel/linux/x.patch: says GPL-3.0-or-later, LICENSES.md says GPL-2.0-only"),
    ):
        if clean and want not in wrong({**files, **change}, rows):
            bad.append(f"this test does not see {name}")
    print("\n".join(f"FAIL {b}" for b in bad) or f"PASS {len(files)} files of web/ and their licences")
    return bool(bad)


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Build the next public commit as a three-way merge, so that what only the public repository has stays there.
usage: tools/release/merge-public.py [--base COMMIT] [--public COMMIT] [--allow FILE] <private commit> <public clone> <message file>

  base:   the export of the private commit that the public tree was last made from (its tools/release/PUBLIC-EXPORT, or
          --base when that file was not updated). It has to be an older commit in the history of <private commit>
  one side:   the public main (origin/main in the clone; fetch it first), or --public
  other side: the export of <private commit>, made and scanned by make-public.sh

Prints every file that the result adds, changes or deletes in the public tree, and every file that it keeps although the
export has it otherwise. A file that both sides changed, each in its own way, stops it: nobody has read a mix of the two.
Bring the public change into the private repository first: commit the public version of the file, as it is, on a branch
from the base, and merge that branch. Then the export's version goes out, once --allow names it as "merged PATH".
A file that the result adds or deletes stops it as well, and so does one that the export has and the public repository does
not, unless --allow names it: a text file with one line for each, "added PATH", "deleted PATH", "missing PATH" or "merged PATH",
written by somebody who looked at the file. A line without its file stops it too.
A --base that is too new stops it: a file that the public tree still has as PUBLIC-EXPORT's commit had it, but the export
has otherwise, never got there, and a result that keeps it would name the private commit as if it had.
The commit is put into the clone's object store and its id is printed. No branch, index or working tree is touched and
nothing is pushed. Exit code: 0 the commit is there, 1 stopped, 2 wrong use."""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
MARKER = "tools/release/PUBLIC-EXPORT"
ENV = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
# The address that the public commits carry already. private-patterns.txt finds the account name in it; on the commit it may
# stand, in the files and in the message it may not (in two pieces here, because this file is exported and scanned too).
PUBLISHER = "9571238-aa22396584" "@users.noreply.gitlab.com"


def stop(why, code=1):
    print(f"stopped: {why}")
    raise SystemExit(code)


def git(repo, *args, data=None, env=None, codes=(0,)):
    r = subprocess.run(["git", "-C", str(repo), *args], input=data, capture_output=True, env=ENV | (env or {}))
    if r.returncode not in codes:
        stop(f"git {args[0]} failed in {repo}: {r.stderr.decode(errors='replace').strip()}", 2)
    return r.stdout


def commit(repo, name):
    r = git(repo, "rev-parse", "--verify", "--quiet", "--end-of-options", name + "^{commit}", codes=(0, 1, 128)).decode().strip()
    return r or stop(f"{name} is not a commit in {repo}", 2)


def files(repo, tree):
    """{path: (mode, blob)}"""
    out = {}
    for item in git(repo, "ls-tree", "-r", "-z", "--full-tree", tree).split(b"\0")[:-1]:
        head, _, path = item.partition(b"\t")
        mode, _, blob = head.split()
        out[path] = mode, blob
    return out


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--base")
    p.add_argument("--public", default="origin/main")
    p.add_argument("--allow", type=Path, metavar="FILE")
    p.add_argument("private")
    p.add_argument("clone", type=Path)
    p.add_argument("message", type=Path)
    a = p.parse_args()
    new, public = commit(ROOT, a.private), commit(a.clone, a.public)
    marker = git(a.clone, "show", f"{public}:{MARKER}").decode()
    if not a.base and not re.fullmatch(r"[0-9a-f]{40}([0-9a-f]{24})?\n", marker):
        stop(f"{MARKER} of the public tree names no commit; name one with --base")
    base = commit(ROOT, a.base or marker.strip())
    if base == new:
        stop("the base is the private commit itself: the public tree was made from it already, or --base names the wrong one")
    if git(ROOT, "merge-base", base, new, codes=(0, 1)).decode().strip() != base:
        stop("the base is not in the history of the private commit")
    allowed = a.allow.read_text(encoding="utf-8").splitlines() if a.allow else []
    if wrong := [x for x in allowed if not re.fullmatch(r"(added|deleted|missing|merged) \S.*", x)]:
        stop(f"{a.allow}: not 'added PATH', 'deleted PATH', 'missing PATH' or 'merged PATH': {wrong[0]!r}", 2)
    who = {k: git(a.clone, "config", "--local", k, codes=(0, 1)).decode().strip() for k in ("user.name", "user.email")}
    if not all(who.values()):
        stop("the public clone has no user.name and user.email of its own; the commit would get those of this machine", 2)
    excluded = [os.fsencode(x) for x in re.search(r"^EXCLUDE=\((.+)\)$", (HERE / "make-public.sh").read_text(), re.M).group(1).split()]
    exported = lambda c: {x: v for x, v in files(ROOT, c).items() if not any(x == e or x.startswith(e + b"/") for e in excluded)}

    with tempfile.TemporaryDirectory(prefix="gbos-merge.") as tmp:
        tmp = Path(tmp)
        # the message and the name on the commit are public too: the same scan as for the files
        (tmp / "about").write_text("\n".join([a.message.read_text(), *(x for x in who.values() if x != PUBLISHER)]) + "\n")
        (tmp / "patterns").write_bytes(git(ROOT, "show", f"{new}:tools/release/private-patterns.txt"))
        hit = subprocess.run(["grep", "-inE", "-f", tmp / "patterns", tmp / "about"], capture_output=True).returncode
        if hit != 1:
            stop("personal data in the message, the name or the address" if hit == 0 else "the scan of the message failed")
        r = subprocess.run([HERE / "make-public.sh", new, tmp / "export"], capture_output=True, text=True)
        if r.returncode:
            stop(f"make-public.sh: {(r.stdout + r.stderr).strip()}")

        # everything is worked out in a repository of its own that reads the objects of the other two
        work = tmp / "work.git"
        subprocess.run(["git", "init", "-q", "--bare", work], check=True, env=ENV)
        stores = [git(x, "rev-parse", "--path-format=absolute", "--git-path", "objects").decode() for x in (ROOT, a.clone)]
        (work / "objects/info/alternates").write_text("".join(stores))

        def tree(entries, name):
            index = {"GIT_INDEX_FILE": str(tmp / (name + ".index"))}
            git(work, "update-index", "-z", "--index-info", env=index, data=b"".join(b"%s %s\t%s\0" % (m, b, x) for x, (m, b) in sorted(entries.items())))
            return git(work, "write-tree", env=index).decode().strip()

        names = sorted(str(f.relative_to(tmp / "export")) for f in (tmp / "export").rglob("*") if f.is_file())
        blobs = git(work, "hash-object", "-w", "--no-filters", "--stdin-paths", data="".join(f"{tmp / 'export' / n}\n" for n in names).encode()).split()
        theirs = {os.fsencode(n): (b"100755" if os.access(tmp / "export" / n, os.X_OK) else b"100644", b) for n, b in zip(names, blobs)}
        ours = files(a.clone, public)
        before = exported(base)
        before[os.fsencode(MARKER)] = ours[os.fsencode(MARKER)]          # it changes with every export, on this side only

        show = lambda x: x.decode(errors="replace")
        every = sorted({*before, *ours, *theirs})
        both = [x for x in every if ours.get(x) != before.get(x) != theirs.get(x) != ours.get(x)]
        # the public version of the file is in a commit that was made from the base, and somebody merged it. That merge may have
        # taken nothing on purpose (the notes of the last release and of the next one), so whoever writes "merged PATH" has looked
        had = lambda x: re.findall(rb":\d+ (\d+) \w+ (\w+) [A-Z]\0", git(ROOT, "--literal-pathspecs", "log", "--format=", "--raw", "--no-abbrev", "--no-renames",
                                                                         "--full-history", "--ancestry-path", "-z", f"{base}..{new}", "--", os.fsdecode(x)))
        merged = [x for x in both if x in ours and ours[x] in had(x)]
        before |= {x: ours[x] for x in merged}
        both = [x for x in both if x not in merged]
        if both:
            print("changed in the public repository and in the export, each in its own way:", *(f"  {show(x)}" for x in both), sep="\n")
            stop(f"{len(both)} files need a person: bring the public change into the private repository, commit, run this again")
        named = {}
        for name, entries in (("base", before), ("public", ours), ("export", theirs)):
            named[name] = git(work, "-c", "user.name=x", "-c", "user.email=x@localhost", "commit-tree", tree(entries, name), "-m", name).decode().strip()
        r = subprocess.run(["git", "-C", work, "-c", "merge.renames=false", "-c", "merge.directoryRenames=false", "merge-tree", "--write-tree",
                            f"--merge-base={named['base']}", named["public"], named["export"]], capture_output=True, text=True, env=ENV)
        if r.returncode:
            stop(f"git merge-tree: {(r.stdout + r.stderr).strip()}")
        result = r.stdout.split()[0]
        got = files(work, result)
        if any(got.get(x) != (ours if ours.get(x) != before.get(x) else theirs).get(x) for x in every) or not {*got} <= {*every}:
            stop("git merge-tree gave something else than one side or the other for a file")

        kept = [x for x in every if got.get(x) != theirs.get(x)]
        for word, some in (("added", [x for x in got if x not in ours]), ("changed", [x for x in got if x in ours and got[x] != ours[x]]),
                           ("DELETED", [x for x in ours if x not in got]), ("kept as the public repository has it", kept),
                           ("changed on both sides, the public version was merged into the private repository", merged)):
            print(f"{word}: {len(some)}", *(f"  {show(x)}" + ("" if x in got or word == "DELETED" else " (not there)") for x in sorted(some)), sep="\n")
        last = git(ROOT, "rev-parse", "--verify", "--quiet", "--end-of-options", marker.strip() + "^{commit}", codes=(0, 1, 128)).decode().strip()
        if last:
            last = exported(last)
            if late := [x for x in kept if ours.get(x) == last.get(x)]:
                print(f"still as the commit in {MARKER} had it, and otherwise in the export:", *(f"  {show(x)}" for x in late), sep="\n")
                stop("the base is too new: the public tree never got these; name the commit that it was really made from")
        else:
            print(f"not checked whether the base is too new: {MARKER} of the public tree names no commit of the private repository")
        if result == git(a.clone, "rev-parse", public + "^{tree}").decode().strip():
            stop("the public tree is up to date")
        happens = {f"added {show(x)}" for x in got if x not in ours} | {f"deleted {show(x)}" for x in ours if x not in got} | \
            {f"missing {show(x)}" for x in kept if x not in got} | {f"merged {show(x)}" for x in merged}
        if happens != {*allowed}:
            for what, some in (("not named with --allow", happens - {*allowed}), ("named with --allow, but it does not happen", {*allowed} - happens)):
                if some:
                    print(f"{what}:", *(f"  {x}" for x in sorted(some)), sep="\n")
            stop("look at every file that is added, deleted, missing or merged, then name exactly these with --allow")
        for k, v in who.items():
            git(work, "config", k, v)
        made = git(work, "commit-tree", result, "-p", public, "-F", str(a.message.resolve())).decode().strip()
        git(work, "update-ref", "refs/heads/next", made)
        git(a.clone, "fetch", "-q", "--no-tags", "--no-write-fetch-head", "--no-auto-maintenance", str(work), "refs/heads/next")
    print(f"base {base}\npublic {public}\nexport {new}\nby {who['user.name']} <{who['user.email']}>\ncommit {commit(a.clone, made)}")


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""tools/release/merge-public.py with two small throwaway repositories: what only the public side has survives, a file that
both sides changed stops it, a file that comes or goes has to be named, and nothing but objects gets into the public
clone. No network."""
import importlib.util
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
MARKER = "tools/release/PUBLIC-EXPORT"
TOOLS = ("make-public.sh", "merge-public.py", "png-ok.py")
spec = importlib.util.spec_from_file_location("merge_public", REPO / "tools/release/merge-public.py")
tool = importlib.util.module_from_spec(spec)
sys.dont_write_bytecode = True
spec.loader.exec_module(tool)
ENV = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")} | {"GIT_CONFIG_GLOBAL": os.devnull, "GIT_CONFIG_NOSYSTEM": "1"}


def git(repo, *args):
    return subprocess.run(["git", "-C", str(repo), *args], check=True, capture_output=True, text=True, env=ENV).stdout.strip()


def put(repo, changes, message="change"):
    """{path: text, or None to delete it}, committed; the commit"""
    for path, text in changes.items():
        f = repo / path
        if text is None:
            f.unlink()
        else:
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_text(text)
    git(repo, "add", "-A")
    git(repo, "commit", "-q", "-m", message)
    return git(repo, "rev-parse", "HEAD")


class MergePublic(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory(prefix="merge-public-test.")
        self.addCleanup(d.cleanup)
        self.dir = Path(d.name)
        self.private, self.public, self.clone, self.message = (self.dir / x for x in ("private", "public", "clone", "message"))
        for repo in (self.private, self.public):
            subprocess.run(["git", "init", "-q", "-b", "main", repo], check=True, env=ENV)
            git(repo, "config", "user.name", "Somebody")
            git(repo, "config", "user.email", "somebody@example.invalid")
        (self.private / "tools/release").mkdir(parents=True)
        for name in TOOLS:
            shutil.copy2(REPO / "tools/release" / name, self.private / "tools/release" / name)
        self.first = put(self.private, {"tools/release/private-patterns.txt": "PRIVATE-[0-9]{3}\n", "tools/release/published-images.sha256": "",
                                        "research/note": "PRIVATE-123\n", "README.md": "one\ntwo\nthree\nfour\nfive\nsix\nseven\n",
                                        "install/run.sh": "echo 1\n", "docs/old.md": "old\n", "docs/both.md": "x\n"})
        subprocess.run([self.private / "tools/release/make-public.sh", self.first, self.dir / "export"], check=True, capture_output=True, env=ENV)
        shutil.copytree(self.dir / "export", self.public, dirs_exist_ok=True)
        put(self.public, {}, "first export")
        self.message.write_text("next export\n")

    def merge(self, *args, allow=None, private="main"):
        """The public clone as somebody has it, with a file that is not committed; (exit code, output).
        allow: the lines of the --allow file"""
        if allow is not None:
            (self.dir / "allow").write_text("".join(x + "\n" for x in allow))
            args = (*args, "--allow", self.dir / "allow")
        if not self.clone.exists():
            subprocess.run(["git", "clone", "-q", self.public, self.clone], check=True, env=ENV)
            git(self.clone, "config", "user.name", "Publisher")
            git(self.clone, "config", "user.email", "publisher@example.invalid")
        else:
            git(self.clone, "fetch", "-q")
        (self.clone / "mine").write_text("not committed\n")
        state = lambda: (git(self.clone, "status", "--porcelain", "--ignored"), git(self.clone, "for-each-ref"), sorted(x.name for x in (self.clone / ".git").iterdir()),
                         (self.clone / ".git/index").read_bytes())
        before = state()
        r = subprocess.run([sys.executable, self.private / "tools/release/merge-public.py", *args, private, self.clone, self.message],
                           capture_output=True, text=True, env=ENV)
        self.assertEqual(state(), before, "the clone's branches, index and files stay as they are")
        return r.returncode, r.stdout + r.stderr

    def tree(self, out):
        """{path: text} of the commit that it printed"""
        c = out.rsplit("commit ", 1)[1].split()[0]
        self.assertEqual(git(self.clone, "rev-parse", c + "^@"), git(self.clone, "rev-parse", "origin/main"))
        git(self.clone, "fsck", "--strict", c)
        return {x: git(self.clone, "show", f"{c}:{x}") for x in git(self.clone, "ls-tree", "-r", "--name-only", c).splitlines()}

    def test_what_only_the_public_side_has_survives(self):
        put(self.public, {"web/index.html": "page\n", "tablet/README.md": "tablet\n", "docs/public.md": "p\n"})
        put(self.public, {"install/run.sh": "echo public\n"})
        new = put(self.private, {"README.md": "one\nTWO\n", "docs/old.md": None, "docs/new.md": "new\n", "research/more": "PRIVATE-456\n"})
        (self.private / "docs/new.md").chmod(0o755)
        new = put(self.private, {})
        rc, out = self.merge(allow=("added docs/new.md", "deleted docs/old.md"))
        self.assertEqual(rc, 0, out)
        got = self.tree(out)
        self.assertEqual({x: got.get(x) for x in ("web/index.html", "tablet/README.md", "docs/public.md", "install/run.sh", "README.md", "docs/old.md", "docs/new.md", MARKER)},
                         {"web/index.html": "page", "tablet/README.md": "tablet", "docs/public.md": "p", "install/run.sh": "echo public", "README.md": "one\nTWO",
                          "docs/old.md": None, "docs/new.md": "new", MARKER: new})
        self.assertFalse([x for x in got if x.startswith("research") or "private" in x])
        self.assertIn("added: 1\n  docs/new.md\n", out)
        self.assertIn(f"changed: 2\n  README.md\n  {MARKER}\n", out)
        self.assertIn("DELETED: 1\n  docs/old.md\n", out)
        self.assertIn("kept as the public repository has it: 4\n  docs/public.md\n  install/run.sh\n  tablet/README.md\n  web/index.html\n", out)
        c = out.rsplit("commit ", 1)[1].split()[0]
        self.assertEqual(git(self.clone, "log", "-1", "--format=%an %ae %cn %ce %B", c).strip(), "Publisher publisher@example.invalid Publisher publisher@example.invalid next export")
        self.assertIn("100755", git(self.clone, "ls-tree", c, "docs/new.md"))

    def test_a_file_that_both_sides_changed_stops_it(self):
        for public, private in (("one\nTWO\nthree\nfour\nfive\nsix\nseven\n", "one\n2\nthree\nfour\nfive\nsix\nseven\n"),       # the same line
                                ("ONE\ntwo\nthree\nfour\nfive\nsix\nseven\n", "one\ntwo\nthree\nfour\nfive\nsix\nSEVEN\n"),     # git would mix these
                                (None, "one\n"), ("eins\n", None)):                          # no text twice: the rounds share a history
            with self.subTest(public=public, private=private):
                put(self.public, {"README.md": public, "docs/x.md": f"{public}"})
                put(self.private, {"README.md": private, "docs/y.md": f"{private}"})
                rc, out = self.merge()
                self.assertEqual((rc, "commit " in out), (1, False), out)
                self.assertIn("each in its own way:\n  README.md\nstopped: 1 files need a person", out)
                for repo in (self.private, self.public):
                    put(repo, {"README.md": "one\ntwo\nthree\nfour\nfive\nsix\nseven\n"})

    def test_the_same_change_on_both_sides_is_none(self):
        put(self.public, {"docs/both.md": "y\n"})
        put(self.private, {"docs/both.md": "y\n", "docs/new.md": "new\n"})
        rc, out = self.merge(allow=["added docs/new.md"])
        self.assertEqual((rc, self.tree(out)["docs/both.md"]), (0, "y"), out)

    def test_a_folder_where_the_other_side_has_a_file(self):
        put(self.public, {"extra": "file\n"})
        put(self.private, {"extra/file": "file\n"})
        rc, out = self.merge()
        self.assertEqual((rc, "commit " in out), (1, False), out)
        self.assertIn("git merge-tree", out)

    def test_a_marker_that_was_not_updated(self):
        """The public tree got a private commit's files by hand, and its marker still names the commit before it. It is corrected there"""
        second = put(self.private, {"README.md": "second\n"})
        put(self.public, {"README.md": "second\n", "web/index.html": "page\n"})
        put(self.private, {"README.md": "third\n"})
        rc, out = self.merge()
        self.assertEqual((rc, "\ncommit " in out), (1, False), out)
        put(self.public, {MARKER: second + "\n"})
        rc, out = self.merge()
        self.assertEqual(rc, 0, out)
        self.assertEqual([self.tree(out)[x] for x in ("README.md", "web/index.html")], ["third", "page"])

    def test_the_marker_of_the_result_is_the_next_base(self):
        put(self.public, {"web/index.html": "page\n"})
        put(self.private, {"README.md": "second\n"})
        rc, out = self.merge()
        self.assertEqual(rc, 0, out)
        git(self.public, "fetch", "-q", str(self.clone), out.rsplit("commit ", 1)[1].split()[0])
        git(self.public, "reset", "-q", "--hard", "FETCH_HEAD")
        rc, out = self.merge()
        self.assertEqual((rc, "was made from this private commit already" in out), (1, True), out)
        put(self.private, {"research/more": "only here\n"})
        rc, out = self.merge()                                       # nothing for the public side, but a new commit to name
        self.assertEqual((rc, f"changed: 1\n  {MARKER}\n" in out), (0, True), out)
        put(self.private, {"README.md": "third\n"})
        rc, out = self.merge()
        self.assertEqual(rc, 0, out)
        self.assertEqual([self.tree(out)[x] for x in ("README.md", "web/index.html")], ["third", "page"])

    def test_personal_data(self):
        put(self.private, {"README.md": "new\n"})
        self.merge()
        self.message.write_text("made on PRIVATE-789\n")
        self.assertIn("personal data in the message", self.merge()[1])
        self.message.write_text("next\n")
        git(self.clone, "config", "user.name", "private-789")
        self.assertIn("personal data in the message, the name", self.merge()[1])
        git(self.clone, "config", "user.name", "Publisher")
        self.assertEqual(self.merge()[0], 0)
        put(self.private, {"README.md": "PRIVATE-789\n"})
        rc, out = self.merge()
        self.assertEqual((rc, "personal data found in the export" in out, "PRIVATE-789" in out), (1, True, False), out)
        git(self.clone, "config", "--unset", "user.email")
        self.assertEqual(self.merge()[0], 2)

    def test_the_address_that_the_public_commits_carry(self):
        """It may stand on the commit, whole and alone; not in the message, not in a file, and no other address of that account"""
        account = re.search(r"-(\w+@)", tool.PUBLISHER).group(1)
        put(self.private, {"tools/release/private-patterns.txt": f"PRIVATE-[0-9]{{3}}\n{account}\n", "README.md": "second\n"})
        self.merge()
        git(self.clone, "config", "user.email", tool.PUBLISHER)
        rc, out = self.merge()
        self.assertEqual(rc, 0, out)
        self.assertEqual(git(self.clone, "log", "-1", "--format=%ae %ce", out.rsplit("commit ", 1)[1].split()[0]), f"{tool.PUBLISHER} {tool.PUBLISHER}")
        for other in ("1" + tool.PUBLISHER, account + "example.invalid", tool.PUBLISHER + ".example.invalid"):
            git(self.clone, "config", "user.email", other)
            self.assertIn("personal data in the message, the name or the address", self.merge()[1], other)
        git(self.clone, "config", "user.email", tool.PUBLISHER)
        self.message.write_text(f"next\n\nCo-Authored-By: Somebody <{tool.PUBLISHER}>\n")
        self.assertIn("personal data in the message", self.merge()[1])
        self.message.write_text("next\n")
        put(self.private, {"README.md": tool.PUBLISHER + "\n"})
        self.assertIn("personal data found in the export", self.merge()[1])

    def test_the_list_of_personal_data_is_that_of_the_commit(self):
        """not the one that happens to lie in the working tree: neither a shorter nor a longer one there counts"""
        listed = self.private / "tools/release/private-patterns.txt"
        put(self.private, {"README.md": "PRIVATE-789\n"})
        listed.write_text("SOMETHING-ELSE\n")
        self.assertIn("personal data found in the export", self.merge()[1])
        self.message.write_text("made on PRIVATE-789\n")
        self.assertIn("personal data in the message", self.merge()[1])
        self.message.write_text("next\n")
        put(self.private, {"README.md": "second\n"})                 # commits the other list too
        listed.write_text("second\n")
        rc, out = self.merge()
        self.assertEqual(rc, 0, out)

    def test_the_base_is_an_older_commit_of_the_same_history(self):
        """With any other base the public files of the commits in between look deleted or changed back"""
        git(self.private, "switch", "-q", "-c", "side")
        side = put(self.private, {"docs/side.md": "side\n"})
        git(self.private, "switch", "-q", "main")
        new = put(self.private, {"README.md": "second\n"})
        put(self.public, {"docs/side.md": "side\n"})
        for base, private, why in ((new, self.first, f"{new}, which the public tree was made from, is not in the history"), (side, "main", "is not in the history"),
                                   (new, "main", "was made from this private commit already")):
            put(self.public, {MARKER: base + "\n"})
            rc, out = self.merge(allow=["deleted docs/side.md"], private=private)
            self.assertEqual((rc, why in out, "\ncommit " in out), (1, True, False), out)
            self.assertNotIn("DELETED", out)
        put(self.public, {MARKER: self.first + "\n"})
        self.assertEqual(self.merge()[0], 0)

    def test_no_other_base(self):
        """Older or newer than PUBLIC-EXPORT's commit, or the commit that brought a public change in: none can be named. With the right
        one everything goes out that the public tree never got, first after the first export, then after a merge"""
        for n in (1, 2):
            older = git(self.private, "rev-parse", "HEAD~1") if n == 2 else self.first
            public = put(self.public, {"install/run.sh": f"echo public {n}\n"})
            git(self.private, "switch", "-q", "-c", f"from-public-{n}", git(self.public, "show", f"{public}:{MARKER}"))
            brought = put(self.private, {"install/run.sh": f"echo public {n}\n"})
            git(self.private, "switch", "-q", "main")
            git(self.private, "merge", "-q", "--no-ff", "-m", "the public change", f"from-public-{n}")
            newer = put(self.private, {"install/run.sh": f"echo public {n}, repaired\n", f"docs/new{n}.md": "new\n"})
            put(self.private, {"README.md": f"next {n}\n"})
            allow = [f"added docs/new{n}.md", "merged install/run.sh"]
            for base in (older, newer, brought):
                rc, out = self.merge("--base", base, allow=allow)
                self.assertEqual((rc, "unrecognized arguments: --base" in out, "\ncommit " in out), (2, True, False), out)
            rc, out = self.merge(allow=allow[:1])
            self.assertEqual((rc, "not named with --allow:\n  merged install/run.sh\n" in out), (1, True), out)
            rc, out = self.merge(allow=allow)
            self.assertEqual(rc, 0, out)
            self.assertEqual([self.tree(out)[x] for x in ("install/run.sh", f"docs/new{n}.md", "README.md")], [f"echo public {n}, repaired", "new", f"next {n}"])
            git(self.public, "fetch", "-q", str(self.clone), out.rsplit("commit ", 1)[1].split()[0])
            git(self.public, "reset", "-q", "--hard", "FETCH_HEAD")

    def test_a_file_that_the_public_side_deleted_has_to_be_named(self):
        put(self.public, {"docs/old.md": None})
        put(self.private, {"README.md": "second\n"})
        for allow in (None, ["deleted docs/old.md"]):
            rc, out = self.merge(allow=allow)
            self.assertEqual((rc, "\ncommit " in out), (1, False), out)
            self.assertIn("not named with --allow:\n  missing docs/old.md\n", out)
        rc, out = self.merge(allow=["missing docs/old.md"])
        self.assertEqual((rc, "docs/old.md" in self.tree(out)), (0, False), out)
        self.assertIn("kept as the public repository has it: 1\n  docs/old.md (not there)\n", out)

    def test_a_public_change_that_was_brought_back(self):
        """Both sides changed README.md. Its public version comes into the private repository on a branch from the base and is merged
        there: the export's version, which has both changes, goes out. Without that, or with a newer public version, it stops"""
        text = "one\ntwo\nthree\nfour\nfive\nsix\nseven\n"
        put(self.public, {"README.md": text.replace("one", "PUBLIC")})
        put(self.private, {"README.md": text.replace("seven", "private")})
        stopped = "each in its own way:\n  README.md\nstopped: 1 files need a person"
        for allow in (None, ["merged README.md"]):                    # nobody brought it back
            rc, out = self.merge(allow=allow)
            self.assertEqual((rc, stopped in out), (1, True), out)
        both = text.replace("one", "PUBLIC").replace("seven", "private")
        put(self.private, {"README.md": both + "typed by hand\n"})   # looks like it, but the public version itself never was here
        self.assertIn(stopped, self.merge(allow=["merged README.md"])[1])
        put(self.private, {"README.md": text.replace("seven", "private")})
        git(self.private, "switch", "-q", "-c", "from-public", self.first)
        brought = put(self.private, {"README.md": text.replace("one", "PUBLIC")})
        git(self.private, "switch", "-q", "main")
        before = git(self.private, "rev-parse", "HEAD")
        git(self.private, "merge", "-q", "-s", "ours", "-m", "nothing of it is wanted in this file", "from-public")
        self.assertIn("not named with --allow:\n  merged README.md\n", self.merge()[1])
        rc, out = self.merge(allow=["merged README.md"])
        self.assertEqual((rc, self.tree(out)["README.md"] + "\n"), (0, text.replace("seven", "private")), out)
        git(self.private, "reset", "-q", "--hard", before)
        git(self.private, "merge", "-q", "-m", "the public change", "from-public")
        self.assertEqual((self.private / "README.md").read_text(), both)
        rc, out = self.merge()
        self.assertEqual((rc, "not named with --allow:\n  merged README.md\n" in out), (1, True), out)
        rc, out = self.merge(allow=["merged README.md"])
        self.assertEqual((rc, self.tree(out)["README.md"] + "\n"), (0, both), out)
        self.assertIn(f"changed on both sides, the public version was merged into the private repository: 1\n  README.md (the public version is in {brought})\n", out)
        again = put(self.private, {"README.md": text.replace("one", "PUBLIC")})      # a second commit that gives the file this version
        put(self.private, {"README.md": both})
        self.assertIn(f"  README.md (the public version is in {again}, {brought})\n", self.merge(allow=["merged README.md"])[1])
        put(self.public, {"README.md": text.replace("one", "PUBLIC 2")})
        rc, out = self.merge(allow=["merged README.md"])
        self.assertEqual((rc, stopped in out), (1, True), out)
        put(self.public, {"README.md": text.replace("one", "PUBLIC")})
        (self.public / "README.md").chmod(0o755)                      # its mode is part of it
        put(self.public, {})
        self.assertIn(stopped, self.merge(allow=["merged README.md"])[1])

    def test_only_what_was_made_from_the_base_counts_as_brought_back(self):
        """The public repository took a private change back out, so its file is as it was before that change. That old version
        stands in the private history too, but on commits that were not made from the base: one before it, and one on a branch
        that began before it and came in later. Neither of them brought anything back, and the change must not go out again"""
        text = "one\ntwo\nthree\nfour\nfive\nsix\nseven\n"
        bad = text.replace("one", "BAD")
        for name in ("before the base", "on a branch from before the base"):
            with self.subTest(name):
                if name != "before the base":
                    git(self.private, "switch", "-q", "-c", "old-branch", self.first)
                    put(self.private, {"README.md": text + "tried\n"})
                    put(self.private, {"README.md": text})            # the version that the public side has now, committed here
                    put(self.private, {"docs/side.md": "side\n"})
                    git(self.private, "switch", "-q", "main")
                    git(self.private, "merge", "-q", "-m", "an old branch", "old-branch")
                else:
                    base = put(self.private, {"README.md": bad})
                    put(self.public, {"README.md": bad, MARKER: base + "\n"})
                    put(self.public, {"README.md": text})             # taken back out
                    put(self.private, {"README.md": bad.replace("seven", "private")})
                rc, out = self.merge(allow=["merged README.md", *(["added docs/side.md"] if name != "before the base" else [])])
                self.assertEqual((rc, "\ncommit " in out), (1, False), out)
                self.assertIn("each in its own way:\n  README.md\nstopped: 1 files need a person", out)

    def test_a_marker_from_elsewhere(self):
        put(self.public, {MARKER: "1" * 40 + "\n"})
        put(self.private, {"README.md": "second\n"})
        rc, out = self.merge()
        self.assertEqual((rc, f"names {'1' * 40}, and this repository has no such commit" in out), (1, True), out)

    def test_what_comes_and_what_goes_has_to_be_named(self):
        put(self.private, {"notes/plan.md": "plan\n", ".tool/state.json": "{}\n", "docs/old.md": None})
        every = ["added .tool/state.json", "added notes/plan.md", "deleted docs/old.md"]
        for allow, unnamed, idle in ((None, every, []), (every[:2], every[2:], []), (every[1:], every[:1], []),
                                     ([*every[:2], "added docs/old.md"], every[2:], ["added docs/old.md"]),
                                     ([*every, "deleted README.md"], [], ["deleted README.md"]), (["added notes"], every, ["added notes"])):
            with self.subTest(allow=allow):
                rc, out = self.merge(allow=allow)
                self.assertEqual((rc, "\ncommit " in out), (1, False), out)
                for head, some in (("not named with --allow", unnamed), ("named with --allow, but it does not happen", idle)):
                    self.assertEqual("".join(f"  {x}\n" for x in some) in out and f"{head}:\n" in out, bool(some), out)
        rc, out = self.merge(allow=every)
        self.assertEqual(rc, 0, out)
        got = self.tree(out)
        self.assertEqual((got["notes/plan.md"], "docs/old.md" in got), ("plan", False))
        for bad in ("notes/plan.md", "added", "added  x", "", "changed README.md"):
            self.assertEqual(self.merge(allow=[*every, bad])[0], 2, bad)

    def test_wrong_names(self):
        self.assertEqual(self.merge("--public", "nothing")[0], 2)
        put(self.public, {MARKER: "not a commit\n"})
        rc, out = self.merge()
        self.assertEqual((rc, "names no commit" in out), (1, True), out)


if __name__ == "__main__":
    unittest.main()

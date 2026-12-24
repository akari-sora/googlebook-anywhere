#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Offline checks on the project's website: builds it with website/build.py into a temporary folder and reads every page of the result.

1. Every address in a page (links, pictures, clips, style sheets, scripts, and url() in the style sheets) is a file of the site, written
   with the same capitals, and a #fragment is an id of the page it points into. Nothing leaves the folder of the site, which is not the
   root of its host; an address elsewhere is https. Nothing is loaded from elsewhere.
2. Every page: one h1, a title, a description, no id twice, tags that close in order, a text for every picture (alt="" is allowed only
   where it is hidden from readers or stands beside a text), a picture to show until a clip plays, no {{slot}} left, and the language
   of its folder.
3. The language switch of a page leads to the same page in every language that has it, and marks this one. Every page is in the side list
   of every other one and in sitemap.xml; every file of the site is used somewhere.
4. Every heading of a Markdown file is on its page, in order, and every code block word for word.
5. Every time in website/numbers.json stands on the benchmarks page of every language, and no other time is written in the words of the
   start page. Its comparison boxes have as many bars and notes in every language as in English: a note that is missing is a condition
   that is missing.
6. The converter gives the HTML written here for small samples, and stops on what it does not know. The build stops on a slot or a word
   that does not exist, on a dead link, and on a folder that is not empty; an empty folder is
   filled, also through a link.
7. The build that gets published, without --draft, in a copy of this repository: it works there with and without the film, and stops
   while an address is only a placeholder, on a file that differs from the commit, and on a picture that Git does not know.

usage: python3 -I tests/stick/website-test.py [OUT]     (prints "website: clean" and exits 0, or lists every problem)
       with OUT it reads a site that is already built there, without 4 to 7
Outside a git checkout the script reports that and exits 0.
"""
import contextlib
import html
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import unquote

REPO = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(REPO / "website"))
import build  # noqa: E402
import markdown  # noqa: E402

VOID = {"meta", "link", "img", "br", "hr", "source", "input", "col", "wbr"}
ADDRESSES = {"href", "src", "poster", "srcset", "data-src"}
problems = []


def problem(where, what):
    problems.append(f"{where}: {what}")


class Reader(HTMLParser):
    def __init__(self, name, text):
        super().__init__(convert_charrefs=True)
        self.name, self.open, self.ids, self.addresses, self.headings, self.codes = name, [], set(), [], [], []
        self.lang = self.title = self.description = None
        self.languages, self.svg = {}, 0
        self.current, self.text = None, ""
        self.feed(text)
        self.close()
        if self.open:
            problem(name, f"<{self.open[-1]}> does not close")

    def handle_starttag(self, tag, attributes):
        a = dict(attributes)
        if len(a) != len(attributes):
            problem(self.name, f"an attribute twice in <{tag}>")
        if a.get("id") in self.ids:
            problem(self.name, f"id {a['id']} is there twice")
        if "id" in a:
            self.ids.add(a["id"])
        if tag == "script" and not (re.fullmatch(r"(?:\.\./)?assets/site\.js", a.get("src") or "") and "defer" in a):
            problem(self.name, "a script that is not assets/site.js")
        for key in a:
            if key.startswith("on") or key in ("srcdoc", "formaction", "http-equiv") or tag in ("iframe", "object", "embed", "base", "form"):
                problem(self.name, f"<{tag} {key}> has no place on this site")
        for key in ADDRESSES & set(a):
            for one in (a[key].split(",") if key == "srcset" else [a[key]]):
                self.addresses.append((tag, key, one.strip().split(" ")[0] if key == "srcset" else one, a))
        if tag == "html":
            self.lang = a.get("lang")
        if tag == "meta" and a.get("name") == "description":
            self.description = a.get("content")
        if tag == "meta" and a.get("property") == "og:image":
            self.addresses.append((tag, "content", a["content"], a))
        if tag == "img" and "alt" not in a:
            problem(self.name, f"no alt for {a.get('src')}")
        if tag == "video" and not a.get("aria-label") and not any("aria-hidden" in x for x in a):
            problem(self.name, f"no aria-label for the clip {a.get('src')}")
        if tag == "video" and not a.get("poster"):
            problem(self.name, f"nothing to show until the clip {a.get('src')} plays")
        if tag == "a" and a.get("hreflang"):
            self.languages[a["hreflang"]] = (a["href"], "aria-current" in a)
        if tag in ("title", "h1", "h2", "h3", "h4", "h5", "h6", "pre") and "svg" not in self.open:
            self.current, self.text = tag, ""
        if tag not in VOID:
            self.open.append(tag)

    def handle_startendtag(self, tag, attributes):
        self.handle_starttag(tag, attributes)
        if tag not in VOID:
            self.open.pop()

    def handle_endtag(self, tag):
        if not self.open or self.open[-1] != tag:
            problem(self.name, f"</{tag}> where <{self.open[-1] if self.open else 'nothing'}> is open, line {self.getpos()[0]}")
            if tag not in self.open:
                return
            while self.open[-1] != tag:
                self.open.pop()
        self.open.pop()
        if tag == self.current:
            if tag == "title":
                self.title = self.text.strip()
            elif tag == "pre":
                self.codes.append(self.text)
            else:
                self.headings.append((int(tag[1]), self.text.strip()))
            self.current = None

    def handle_data(self, data):
        if self.current:
            self.text += data


def look(out):
    """Checks 1, 2 and 3; returns the pages."""
    files = {str(p.relative_to(out)) for p in out.rglob("*") if p.is_file()}
    pages, used = {}, {"index.html", "sitemap.xml", ".nojekyll"}
    for name in sorted(f for f in files if f.endswith(".html")):
        text = (out / name).read_text(encoding="utf-8")
        pages[name] = Reader(name, text)
        for left in re.findall(r"\{\{[^{}]*\}\}|<!-- (?:if|end)\b", text):
            problem(name, f"{left} is still there")

    def find(name, address, loads):
        """The file of the site behind an address, or None for one elsewhere."""
        if address.startswith(build.SITE):    # the full address of a page or picture of this site
            name, address, loads = "index.html", address[len(build.SITE):] or "index.html", False
        if re.match(r"[a-zA-Z][\w+.-]*:|//", address):
            if loads:
                problem(name, f"loads {address[:80]} from elsewhere")
            elif not address.startswith("https://"):
                problem(name, f"{address[:80]} is no https address")
            return None
        path, _, fragment = address.partition("#")
        path = path.partition("?")[0]
        if path.startswith("/"):
            problem(name, f"{address} starts at the root of the host")
            return None
        target = os.path.normpath(os.path.join(os.path.dirname(name), unquote(path))) if path else name
        if path.endswith("/") or target == ".":
            target = os.path.normpath(os.path.join(target, "index.html"))
        if target not in files:
            problem(name, f"{address} leads to no file of the site")
            return None
        used.add(target)
        if fragment and target in pages and unquote(fragment) not in pages[target].ids:
            problem(name, f"{address}: no such place in {target}")
        return target

    for name, page in pages.items():
        code, _, short = name.rpartition("/")
        code = code or "en"
        if page.lang != code:
            problem(name, f"says it is in {page.lang}")
        if sum(level == 1 for level, _ in page.headings) != 1:
            problem(name, "needs exactly one h1")
        for before, after in zip(page.headings, page.headings[1:]):
            if after[0] > before[0] + 1:
                problem(name, f"jumps from h{before[0]} to h{after[0]} at “{after[1]}”")
        if not page.title or not page.description or not 20 <= len(page.description) <= 200:
            problem(name, f"title or description is missing, too short or too long: {page.title!r}, {page.description!r}")
        targets = set()
        for tag, key, address, attributes in page.addresses:
            loads = tag not in ("a", "meta") and attributes.get("rel") not in ("canonical", "alternate")
            targets.add(find(name, address, loads))
            if tag == "a" and attributes.get("target"):
                problem(name, f"{address} opens a new window")
        want = {c for c in build.LANGUAGES if ("" if c == "en" else c + "/") + short in pages}
        if set(page.languages) != want:
            problem(name, f"the language switch has {sorted(page.languages)}, there are {sorted(want)}")
        for other, (address, current) in page.languages.items():
            if find(name, address, False) != ("" if other == "en" else other + "/") + short or current != (other == code):
                problem(name, f"the language switch is wrong for {other}")
        if short != "index.html":
            for wanted in {n.rpartition("/")[2] for n in pages}:
                if not any(t and t.rpartition("/")[2] == wanted for t in targets):
                    problem(name, f"no way from here to {wanted}")
    for name in sorted(f for f in files if f.endswith(".css")):
        for address in re.findall(r"""url\(\s*["']?([^"')]+)""", (out / name).read_text(encoding="utf-8")):
            find(name, address, True)
    listed = set(re.findall(r"<loc>([^<]+)</loc>", (out / "sitemap.xml").read_text(encoding="utf-8")))
    wanted = {build.SITE + re.sub(r"(^|/)index\.html$", r"\1", name) for name in pages}
    for address in sorted(listed ^ wanted):
        problem("sitemap.xml", f"{address} is {'no page' if address in listed else 'missing'}")
    for name in sorted(f for f in files - used if re.sub(r"\.license$", "", f) not in used and f != "assets/OFL-1.1.txt"):
        problem(name, "nothing on the site uses it")
    return pages


def compare(pages):
    """Check 4: the headings and code blocks of a Markdown file against its page, read without the converter."""
    for _, name, base in build.PAGES:
        for code, file in build.versions(base).items():
            page = pages.get(("" if code == "en" else code + "/") + name + ".html")
            if not page:
                problem(file, "has no page")
                continue
            headings, codes, fence = [], [], None
            for line in (REPO / file).read_text(encoding="utf-8").split("\n"):
                mark = re.match(r"\s*(`{3,}|~{3,})", line)
                if fence and mark and mark[1][0] == fence[0] and len(mark[1]) >= len(fence):
                    fence = None
                elif fence:
                    codes[-1].append(line)
                elif mark:
                    fence = mark[1]
                    codes.append([])
                elif re.match(r"#{1,6} ", line):
                    title = re.sub(r"\[([^\]]*)\]\([^)]*\)|[`\\]|\*\*", lambda m: m[1] or "", line.lstrip("#").strip())
                    headings.append((len(line) - len(line.lstrip("#")), title))
            there = iter(page.headings)
            for heading in headings:
                if heading not in there:
                    problem(file, f"the heading “{heading[1]}” is not on its page, or not in its place")
                    break
            squeeze = [re.sub(r"\s+", " ", "\n".join(c)).strip() for c in codes]
            if squeeze != [re.sub(r"\s+", " ", c).strip() for c in page.codes]:
                problem(file, "a code block is not the same on its page")


def numbers():
    """Check 5."""
    times = json.loads((build.HERE / "numbers.json").read_text(encoding="utf-8"))
    for file in build.versions("docs/BENCHMARKS").values():
        text = (REPO / file).read_text(encoding="utf-8")
        for time in [time for race in times["races"] for lane in race for time in lane] + [times[name] for name in ("first_start", "later_off", "later_on")]:
            if not re.search(rf"(?<![\d.]){re.escape(time)}(?![\d.]*\d)", text):
                problem(file, f"the start page shows {time} s, this page does not")
    for file in build.versions("docs/BENCHMARKS").values():
        if not re.search(rf"(?<![\d.]){re.escape(times['chrome_after_boot'])} ?(?:s after|秒)", (REPO / file).read_text(encoding="utf-8")):
            problem(file, f"the start page starts Chrome {times['chrome_after_boot']} s after boot, this page does not")
    for code in build.LANGUAGES:
        for time in re.findall(r"(?<![\w.])\d[\d.]* ?(?:seconds|s\b|秒)", (build.HERE / f"words.{code}.json").read_text(encoding="utf-8")):
            problem(f"website/words.{code}.json", f"the time “{time}” belongs into numbers.json")
    words = {code: json.loads((build.HERE / f"words.{code}.json").read_text(encoding="utf-8")) for code in build.LANGUAGES}
    for code in other_boxes(words):
        problem(f"website/words.{code}.json", "a comparison box has not as many bars or notes as in English")
    for what, cut in (("one note", lambda box: box["notes"].pop()), ("all notes", lambda box: box.pop("notes")), ("a bar", lambda box: box["lanes"].pop())):
        less = json.loads(json.dumps(words))
        for box in [box for box in less["ja"]["races"] if box.get("notes")][:1]:
            cut(box)
            if "ja" not in other_boxes(less):
                problem("tests/stick/website-test.py", f"does not notice that a language lost {what}")


def other_boxes(words):
    """The languages whose comparison boxes are not built like the English ones."""
    built = {code: [(len(box["lanes"]), len(box.get("notes", ()))) for box in words[code]["races"]] for code in words}
    return [code for code in built if built[code] != built["en"]]


SAMPLES = (
    ("a **b** `c <d>`\ne", "<p>a <strong>b</strong> <code>c &lt;d&gt;</code>\ne</p>"),
    ("使用**粗體**字", "<p>使用<strong>粗體</strong>字</p>"),
    ("第一行，\n第二行\n`code`\nand 三", "<p>第一行，第二行\n<code>code</code>\nand 三</p>"),
    ("- a\n- b\n\n  c", "<ul>\n<li><p>a</p></li>\n<li><p>b</p>\n<p>c</p></li>\n</ul>"),
    ("3. a\n4. b\n   - c", '<ol start="3">\n<li>a</li>\n<li>b\n<ul>\n<li>c</li>\n</ul></li>\n</ol>'),
    ("| a | b |\n|---|--:|\n| `x \\| y` | 2 |", '<table>\n<thead><tr><th scope="col">a</th><th scope="col" style="text-align:right">b</th></tr></thead>\n'
     '<tbody>\n<tr><td><code>x | y</code></td><td style="text-align:right">2</td></tr>\n</tbody>\n</table>'),
    ("> a\n> b", "<blockquote>\n<p>a\nb</p>\n</blockquote>"),
    ("## Eins, zwei\n\n## Eins, zwei", '<h2 id="eins-zwei">Eins, zwei</h2>\n<h2 id="eins-zwei-1">Eins, zwei</h2>'),
    ("[a & b](c.md#d) <https://e.org/?f=1&g=2>", '<p><a href="c.md#d">a &amp; b</a> <a href="https://e.org/?f=1&amp;g=2">https://e.org/?f=1&amp;g=2</a></p>'),
    ("```sh\na <b>\n```", "<pre>a &lt;b&gt;</pre>"),
    ("<details><summary>a</summary>\n\nb\n\n</details>", "<details><summary>a</summary>\n<p>b</p>\n</details>"),
    ("tpm_tis* x < 3 \\* _", "<p>tpm_tis* x &lt; 3 * _</p>"),
)
UNKNOWN = ("*a*", "_a_ b", "~~a~~", "a\n===", "    code", "[a][b]", "see https://a.org", "<script>x</script>", "a <img src=x>", "```\nx", "a ** b",
           "**a", "`a", "| a | b |\n|---|---|\n| 1 |", "| a |", "> a\nb", "a[^1]", "<div>\na\n</div>",
           "<details>\n<script\n>document.title=1</script>\n</details>", "<details>\n<summary onclick=x>a</summary>", "<details><!-- a\n-->", "a <script\n>b", "a <b\nc",
           "<!-- a -->", "a <!-- b", "<?a?>", "</div", "<details>\na <b")


class Plain:
    link = staticmethod(lambda target: target)
    picture = staticmethod(lambda target, label: f'<img src="{target}" alt="{label}">')
    anchor = staticmethod(lambda target, inner, title: f'<a href="{html.escape(target)}">{inner}</a>')
    table = staticmethod(lambda text: text)
    code = staticmethod(lambda text, language: f"<pre>{html.escape(text, quote=False)}</pre>")


def convert(text):
    renderer = markdown.Renderer("sample", Plain)
    return renderer.join(renderer.blocks(list(enumerate(text.split("\n"), 1)))[0])


def samples():
    for text, want in SAMPLES:
        try:
            got = convert(text)
        except markdown.Unknown as error:
            got = str(error)
        if got != want:
            problem("website/markdown.py", f"{text!r} became {got!r}, not {want!r}")
    for text in UNKNOWN:
        try:
            problem("website/markdown.py", f"{text!r} became {convert(text)!r}, it should stop")
        except markdown.Unknown:
            pass


def stops(folder):
    """What must stop the build, tried on copies of website/."""
    start = build.HERE
    cases = (
        ("a slot that does not exist", "page.html", lambda t: t.replace("{{body}}", "{{body}}{{nobody}}")),
        ("a picture that does not exist", "page.html", lambda t: t.replace("{{body}}", '{{body}}<img src="{{up}}assets/nothing.webp" alt="">')),
        ("a word that one language does not have", "words.ja.json", lambda t: json.dumps({k: v for k, v in json.loads(t).items() if k != "lead"})),
        ("a description of a page that does not exist", "words.json", lambda t: t.replace('"describe_tablet"', '"describe_tablett"')),
    )
    for index, (what, name, change) in enumerate(cases):
        copy = folder / f"website-{index}"
        shutil.copytree(start, copy)
        text = (copy / name).read_text(encoding="utf-8")
        if change(text) == text:
            problem("website-test", f"the change for “{what}” changes nothing")
        (copy / name).write_text(change(text), encoding="utf-8")
        build.HERE = copy
        try:
            build.build(folder / f"out-{index}", True)
            problem("website/build.py", f"{what} does not stop the build")
        except build.Unknown:
            if (folder / f"out-{index}").exists() or list(folder.glob(f".out-{index}*")):
                problem("website/build.py", f"{what}: a stopped build leaves files")
        finally:
            build.HERE = start
    site = build.Site(folder / "none", True)
    page = build.Page(site, "browser", "en", "web/README.md")
    clip = build.REPO / "showcase/tablet-chrome.webp"    # it moves: a page shows its first picture, and only that, until the clip plays
    (folder / "first.webp").write_bytes(build.first_picture(clip))
    if b"ANMF" in (folder / "first.webp").read_bytes() or build.size(folder / "first.webp") != build.size(clip):
        problem("website/build.py", "the first picture of a moving picture is not one whole picture")
    try:
        build.first_picture(folder / "first.webp")
        problem("website/build.py", "a picture that does not move does not stop the build")
    except build.Unknown:
        pass
    for target in ("nothing.md", "../docs/nothing/", "../../outside.md", "javascript:alert(1)", "JavaScript:x", "data:text/html,x", "file:///etc/hosts", "http://a.org", "//a.org/x"):
        try:
            problem("website/build.py", f"the dead link {target} became {page.link(target)}")
        except build.Unknown:
            pass
    with contextlib.redirect_stderr(io.StringIO()):
        full = build.main(["--draft", str(folder)])
    if full != 2:
        problem("website/build.py", "it writes into a folder that is not empty")
    (folder / "empty").mkdir()
    (folder / "to-empty").symlink_to("empty")
    with contextlib.redirect_stdout(io.StringIO()):
        full = build.main(["--draft", str(folder / "to-empty")])
    if full or not (folder / "empty/index.html").is_file() or list(folder.glob(".empty*")):
        problem("website/build.py", "it does not fill an empty folder that a link names")


def published(folder):
    """Check 7."""
    copy = folder / "copy"
    names = subprocess.run(["git", "-C", str(REPO), "ls-files", "-z"], capture_output=True, text=True, check=True).stdout.split("\0")
    for name in names:
        if name and (REPO / name).is_file():
            (copy / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(REPO / name, copy / name)

    def git(*args):
        subprocess.run(["git", "-C", str(copy), "-c", "user.name=test", "-c", "user.email=test@example.org", *args], capture_output=True, check=True)

    def run(what, stops=None):
        out = folder / f"published-{len(list(folder.glob('published-*')))}"
        done = subprocess.run([sys.executable, "-I", str(copy / "website/build.py"), str(out)], capture_output=True, text=True, check=False)
        if stops:
            if done.returncode != 1 or stops not in done.stderr:
                problem("website/build.py", f"{what}: it should stop with “{stops}”, it said “{(done.stdout + done.stderr).strip()[-300:]}”")
        elif done.returncode:
            problem("website/build.py", f"{what}: {done.stderr.strip()[-300:]}")
        else:
            before = len(problems)
            look(out)
            problems[before:] = [f"{what}: {line}" for line in problems[before:]]
            return done.stdout.splitlines()[-1] + (out / "index.html").read_text(encoding="utf-8")
        return ""

    git("init", "-q")
    page, home_page = copy / "web/README.md", copy / "website/home.html"
    for file in copy.glob("web/README*.md"):    # as soon as the address is there, this changes nothing
        file.write_text(file.read_text(encoding="utf-8").replace("https://hosted-page.invalid/", build.OPEN), encoding="utf-8")
    for file in copy.glob("showcase/film*"):
        file.unlink()
    git("add", "-A", "-f")
    git("commit", "-q", "-m", "x")
    if run("without the film") != run("without the film"):
        problem("website/build.py", "two builds of one commit differ")
    if "<video controls" in run("without the film"):
        problem("website/home.html", "the part about the film is there without the film")
    for code in build.LANGUAGES:
        suffix = "" if code == "en" else f".{code}"
        shutil.copyfile(copy / "showcase/browser-first.mp4", copy / f"showcase/film{suffix}.mp4")
        shutil.copyfile(copy / "website/assets/browser-poster.webp", copy / f"showcase/film-poster{suffix}.webp")
    git("add", "-A")
    git("commit", "-q", "-m", "x")
    text = run("with the film")
    if not all(name in text for name in ("assets/film.en.mp4", "assets/film-poster.en.webp", 'href="#film"')):
        problem("website/home.html", "the film is in showcase/, but not on the start page")
    text = page.read_text(encoding="utf-8")
    page.write_text(text + "\nMore\n", encoding="utf-8")
    run("a page that is not committed", "differ from commit")
    page.write_text(text + "\n[x](https://hosted-page.invalid/)\n", encoding="utf-8")
    git("commit", "-q", "-a", "-m", "x")
    run("a placeholder", "only a placeholder")
    page.write_text(text, encoding="utf-8")
    home_page.write_text(home_page.read_text(encoding="utf-8").replace("</main>", '<img src="{{up}}assets/new.webp" alt=""></main>'), encoding="utf-8")
    git("commit", "-q", "-a", "-m", "x")
    shutil.copyfile(copy / "website/assets/browser-poster.webp", copy / "website/assets/new.webp")
    run("a picture that is not in Git", "there is no assets/new.webp")


def main(argv):
    if argv:
        pages = look(Path(argv[0]).resolve())
    else:
        if subprocess.run(["git", "-C", str(REPO), "rev-parse", "HEAD"], capture_output=True, check=False).returncode:
            print("website: not a git checkout, nothing to check")
            return 0
        with tempfile.TemporaryDirectory(prefix="website-test-") as folder:
            out = Path(folder).resolve() / "site"
            if build.main(["--draft", str(out)]):
                return 1
            pages = look(out)
            compare(pages)
            numbers()
            samples()
            stops(Path(folder).resolve())
            published(Path(folder).resolve())
    for line in problems:
        print(line)
    print(f"website: {len(problems)} problems" if problems else f"website: clean ({len(pages)} pages)")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

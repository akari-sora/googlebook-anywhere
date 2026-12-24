#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""The project's website, made from the Markdown pages of this repository. No network, nothing but Python's own library.

usage: python3 -I website/build.py [--draft] OUT        OUT is a folder that does not exist yet, or an empty one

  home.html          template of the start page            home.py      its parts that are more than words
  page.html          template of the pages from Markdown   markdown.py  the converter
  part.NAME.html     {{NAME}} in both of them              PAGES below  which file becomes which page
  words.LANG.json    every word of the start page          words.json   the words around the pages, in all languages
  numbers.json       every measured time on it             machines.json  the drawn machines (make/machines.mjs)
  assets/            style sheets, script, pictures; what is not there comes from the folders in ASSETS

A template names what it wants as {{name}}; slots() below has them all, and a name that does not exist stops the build. The end of a page
names the commit it was made from, so a file that differs from it, or that Git does not know, stops the build too. --draft allows both, puts
the later address where a page still has a placeholder, and says "draft" at the end of each page.
Test: python3 -I tests/stick/website-test.py
"""
import hashlib
import html
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path
from urllib.parse import quote, unquote

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.dont_write_bytecode = True
import home  # noqa: E402
from markdown import Unknown, plain, render  # noqa: E402

REPO = HERE.parent
SITE = "https://akari-sora.github.io/googlebook-anywhere/"
SOURCE = "https://gitlab.com/aa22396584/googlebook-anywhere"
OPEN = "https://akari-sora.github.io/gbos-web/"    # the browser version, ready to use
LANGUAGES = {"en": "English", "zh-TW": "繁體中文", "zh-CN": "简体中文", "ja": "日本語"}
INSTEAD = {"en": ("zh-TW",), "zh-TW": ("en",), "zh-CN": ("zh-TW", "en"), "ja": ("en", "zh-TW")}    # a page that a language does not have
# group in the side list, short name (its title there is in words.json), file without its language
PAGES = (
    ("ways", "browser", "web/README"), ("ways", "mac", "mac/README"), ("ways", "tablet", "tablet/README"), ("ways", "pc", "docs/PC"),
    ("computer", "compatibility", "docs/COMPATIBILITY"), ("computer", "safety", "docs/SAFETY"), ("computer", "firmware", "docs/FIRMWARE"),
    ("computer", "install-internal", "docs/INSTALL-INTERNAL"), ("computer", "upgrade", "docs/UPGRADE"),
    ("computer", "troubleshooting", "docs/TROUBLESHOOTING"), ("computer", "new-device", "docs/NEW-DEVICE"),
    ("project", "benchmarks", "docs/BENCHMARKS"), ("project", "build", "web/BUILD"), ("project", "contributing", "docs/CONTRIBUTING"),
)
MEDIA = (".webp", ".png", ".svg", ".mp4")
ASSETS = ("website/assets", "web/site/fonts", "showcase")


def git(*args):
    return subprocess.run(["git", "-C", str(REPO), *args], capture_output=True, text=True, check=True).stdout


def versions(base):
    """The languages of one page: X.en.md beside X.md means that X.md is the Chinese one, otherwise X.md is the English one."""
    chinese_first = (REPO / f"{base}.en.md").is_file()
    names = {code: f"{base}.{code}.md" for code in LANGUAGES}
    names["zh-TW" if chinese_first else "en"] = f"{base}.md"
    return {code: name for code, name in names.items() if (REPO / name).is_file()}


def size(path):
    """Width and height of a picture, read from its head, so that the text does not jump while it loads."""
    data = path.read_bytes()[:4096]
    if path.suffix == ".png":
        return struct.unpack(">II", data[16:24])
    if path.suffix == ".svg":
        box = re.search(rb'viewBox="[\d.-]+ [\d.-]+ ([\d.]+) ([\d.]+)"', data)
        return round(float(box[1])), round(float(box[2]))
    kind = data[12:16]
    if kind == b"VP8X":
        return 1 + int.from_bytes(data[24:27], "little"), 1 + int.from_bytes(data[27:30], "little")
    if kind == b"VP8L":
        bits = int.from_bytes(data[21:25], "little")
        return 1 + (bits & 0x3FFF), 1 + (bits >> 14 & 0x3FFF)
    return struct.unpack("<HH", data[26:30])[0] & 0x3FFF, struct.unpack("<HH", data[26:30])[1] & 0x3FFF


def first_picture(path):
    """The first picture of a moving WebP as a WebP of its own. A clip's moving picture begins with its result, see showcase/make/clip.sh."""
    data, at = path.read_bytes(), 12
    while at < len(data):
        kind, length = data[at:at + 4], int.from_bytes(data[at + 4:at + 8], "little")
        if kind == b"ANMF":
            corner, inside = data[at + 8:at + 14], data[at + 24:at + 8 + length]
            end = 8 + int.from_bytes(inside[4:8], "little")
            picture = b"WEBP" + inside[:end + end % 2]
            if not any(corner) and inside[:4] == b"VP8 " and struct.unpack("<HH", inside[14:18]) == size(path):
                return b"RIFF" + len(picture).to_bytes(4, "little") + picture
            break
        at += 8 + length + length % 2
    raise Unknown(f"{path.name}: it does not begin with a whole picture, so there is nothing to show until the clip plays")


class Site:
    def __init__(self, out, draft):
        self.out, self.draft = out, draft
        self.commit = git("rev-parse", "HEAD").strip()
        self.tracked = set(git("ls-files", "-z").split("\0")) - {""}
        self.folders = {str(p) for name in self.tracked for p in Path(name).parents}
        changed = git("status", "--porcelain", "--untracked-files=no").splitlines()
        if changed and not draft:
            raise Unknown(f"{len(changed)} files differ from commit {self.commit[:7]}, {changed[0][3:]} for example; commit them first, or use --draft")
        self.pages = {name: versions(base) for _, name, base in PAGES}
        self.of_file = {file: (name, code) for name, files in self.pages.items() for code, file in files.items()}
        self.of_file.update({f"README{'' if code == 'en' else '.' + code}.md": ("index", code) for code in LANGUAGES})
        self.assets, self.written = {}, []
        self.numbers = json.loads((HERE / "numbers.json").read_text(encoding="utf-8"))
        self.words = self.read_words()

    def read_words(self):
        """{language: {name: words}}; every language has the same names."""
        around = json.loads((HERE / "words.json").read_text(encoding="utf-8"))
        words = {code: {name: texts[code] for name, texts in around.items() if code in texts} for code in LANGUAGES}
        for code in LANGUAGES:
            file = HERE / f"words.{code}.json"
            text = file.read_text(encoding="utf-8")
            for name in ("first_start", "chrome_after_boot", "later_off", "later_on"):
                text = text.replace("{{" + name + "}}", self.numbers[name])
            words[code].update(json.loads(self.links(text, code, file.name)))
        for code in LANGUAGES:
            other = set(words["en"]) ^ set(words[code])
            if other:
                raise Unknown(f"website/words: not in both English and {LANGUAGES[code]}: {', '.join(sorted(other))}")
        lost = {name for name in around if name.startswith("describe_")} - {f"describe_{name}" for _, name, _ in PAGES}
        if lost:
            raise Unknown(f"website/words.json: describes a page that is not there: {', '.join(sorted(lost))}")
        return words

    def address(self, name, code):
        """Where a page is, seen from the root of the site."""
        return ("" if code == "en" else f"{code}/") + f"{name}.html"

    def nearest(self, name, code):
        """The page in this language, or in the one its readers understand best."""
        have = self.pages.get(name, LANGUAGES)
        return next(c for c in (code, *INSTEAD[code]) if c in have)

    def to(self, name, code, reader):
        """The address of a page for a reader who stands in the folder of another language, or of the same."""
        return f"{name}.html" if code == reader else ("" if reader == "en" else "../") + self.address(name, code)

    def links(self, text, code, where):
        """{{to.NAME}}: that page in this language, or in the nearest one that has it."""
        def link(match):
            if match[1] not in self.pages:
                raise Unknown(f"website/{where}: there is no page {match[1]}")
            return self.to(match[1], self.nearest(match[1], code), code)
        return re.sub(r"\{\{to\.([\w-]+)\}\}", link, text)

    def take(self, file):
        """Take a file of the repository along; its address, seen from the root."""
        if file not in self.tracked:
            raise Unknown(f"{file}: not a file of this repository")
        name = Path(file).name
        if self.assets.setdefault(name, file) != file and (REPO / file).read_bytes() != (REPO / self.assets[name]).read_bytes():
            raise Unknown(f"{file} and {self.assets[name]} have the same name")
        return f"assets/{quote(name)}"

    def still(self, name):
        """In place of a moving picture that is taken along: its first picture; the address, seen from the root."""
        self.assets[f"{name.removesuffix('.webp')}.still.webp"] = self.assets.pop(name)
        return f"assets/{quote(name.removesuffix('.webp'))}.still.webp"

    def find(self, name, wanted_by):
        """Take along what a template or a style sheet calls assets/NAME. NAME.en.webp is NAME.webp in showcase/."""
        for file in (f"{folder}/{name.replace('.en.', '.')}" for folder in ASSETS):
            if file in self.tracked or self.draft and (REPO / file).is_file():
                self.assets.setdefault(name, file)
                return self.assets[name]
        raise Unknown(f"{wanted_by}: there is no assets/{name}")

    def copy_assets(self):
        """Copy what the pages use, and what the style sheets among it use."""
        waiting = list(self.assets)
        (self.out / "assets").mkdir()
        while waiting:
            name = waiting.pop()
            file = REPO / self.assets[name]
            if name.endswith(".still.webp"):
                (self.out / "assets" / name).write_bytes(first_picture(file))
                continue
            shutil.copyfile(file, self.out / "assets" / name)
            if name.endswith(".css"):
                more = [n for n in re.findall(r"url\(([\w.-]+)\)", file.read_text(encoding="utf-8")) if n not in self.assets]
                waiting += [Path(self.find(n, name)).name for n in more]
            if (REPO / f"{self.assets[name]}.license").is_file():
                shutil.copyfile(f"{file}.license", self.out / "assets" / f"{name}.license")
                shutil.copyfile(REPO / "web/LICENSES/OFL-1.1.txt", self.out / "assets/OFL-1.1.txt")    # the only one of them so far

    def write(self, name, text):
        path = self.out / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        self.written.append(name)

    def fill(self, template, page, extra):
        """Put the slots into a template."""
        have = {**page.slots(), **extra}
        words = self.words[page.code]

        def slot(match):
            name = match[1]
            if name in have:
                return have[name]
            if (HERE / f"part.{name}.html").is_file():
                return self.fill(f"part.{name}.html", page, extra).rstrip("\n")
            if isinstance(words.get(name), str):
                return words[name]
            raise Unknown(f"website/{template}: there is no {{{{{name}}}}}")
        text = (HERE / template).read_text(encoding="utf-8")
        # <!-- if NAME --> ... <!-- end -->: the film waits until showcase/ has it in this language; a page without headings has no list of them
        there = {"film": f"showcase/film{'' if page.code == 'en' else '.' + page.code}.mp4" in self.tracked, "headings": bool(have.get("headings"))}
        text = re.sub(r"<!-- if (\w+) -->\n?(.*?)<!-- end -->\n?", lambda m: m[2] if there[m[1]] else "", text, flags=re.S)
        text = re.sub(r"\{\{([\w-]+)\}\}", slot, self.links(text, page.code, template))
        for name in re.findall(r"assets/([\w.-]+)", text):
            if name not in self.assets:
                self.find(name, f"website/{template}")
        return text


class Page:
    """One page in one language: what the converter asks for, and what the templates want."""

    def __init__(self, site, name, code, file=None, root=None):
        self.site, self.name, self.code, self.file = site, name, code, file
        self.root = root if root is not None else "" if code == "en" else "../"

    def word(self, name):
        return html.escape(self.site.words[self.code][name], quote=True)

    def to(self, name, code=None):
        return self.site.to(name, code or self.site.nearest(name, self.code), self.code)

    # --- for the converter

    def link(self, target):
        """A link of the Markdown, as it must be on the site."""
        if ".invalid/" in target:    # an address that does not exist yet; a draft shows the page as it will be
            if not self.site.draft:
                raise Unknown(f"{self.file}: {target} is only a placeholder")
            return OPEN
        if target.startswith(("https://", "#")):
            return target
        if re.match(r"[\w+.-]*:|//", target):
            raise Unknown(f"{self.file}: {target} is no https address")
        path, _, fragment = target.partition("#")
        file = os.path.normpath(Path(self.file).parent / unquote(path))
        after = f"#{fragment}" if fragment else ""
        if file in self.site.of_file:
            return self.to(*self.site.of_file[file]) + after
        if file in self.site.tracked and file.endswith(MEDIA):
            return self.root + self.site.take(file)
        if file in self.site.tracked:
            return f"{SOURCE}/-/blob/{self.site.commit}/{quote(file)}{after}"
        if file in self.site.folders:
            return f"{SOURCE}/-/tree/{self.site.commit}/{quote(file)}"
        raise Unknown(f"{self.file}: the link {target} leads nowhere")

    def picture(self, target, label):
        file = os.path.normpath(Path(self.file).parent / unquote(target))
        label = html.escape(plain(label.replace("`", "")), quote=True)
        if re.fullmatch(r"showcase/button-[\w.-]+\.svg", file):    # a drawn button: here it can be a real one
            return f'<span class="button">{label}</span>'
        address = self.root + self.site.take(file)
        width, height = size(REPO / file)
        return f'<img src="{address}" alt="{label}" width="{width}" height="{height}" loading="lazy" decoding="async">'

    def anchor(self, target, inner, title):
        address = html.escape(self.link(target), quote=True)
        button = re.fullmatch(r'<span class="button">(.*)</span>', inner)
        clip = re.fullmatch(r'<img src="([^"]*)" alt="([^"]*)" (width="\d+" height="\d+") .*>', inner)
        if button:
            return f'<a class="button" href="{address}">{button[1]}</a>'
        if clip and target.endswith(".mp4"):    # a moving picture that opens its video: here it can be the video
            still = self.root + self.site.still(Path(unquote(clip[1])).name)
            return f'<video src="{address}" poster="{still}" aria-label="{clip[2]}" {clip[3]} controls loop muted playsinline preload="metadata"></video>'
        extra = f' title="{html.escape(title, quote=True)}"' if title else ""
        return f'<a href="{address}"{extra}>{inner}</a>'

    def code_block(self, text, language):
        kind = f' class="language-{language}"' if language else ""
        return f'<div class="code"><pre tabindex="0"><code{kind}>{html.escape(text, quote=False)}\n</code></pre></div>'

    @staticmethod
    def table(text):
        return f'<div class="table">{text}</div>'

    # --- for the templates

    def slots(self):
        site, files = self.site, self.site.pages.get(self.name, LANGUAGES)
        languages = "".join(
            f'<li><a href="{self.to(self.name, code)}" lang="{code}" hreflang="{code}"' + (' aria-current="true"' if code == self.code else "") + f">{name}</a></li>"
            for code, name in LANGUAGES.items() if code in files)
        groups = []
        for group in dict.fromkeys(g for g, _, _ in PAGES):
            items = []
            for name in (n for g, n, _ in PAGES if g == group):
                code = site.nearest(name, self.code)
                other = "" if code == self.code else f' <span class="other" lang="{code}">{LANGUAGES[code]}</span>'
                here = ' aria-current="page"' if name == self.name else ""
                items.append(f'<li><a href="{self.to(name)}"{here}>{self.word("page_" + name)}</a>{other}</li>')
            groups.append(f'<section><h2>{self.word("group_" + group)}</h2><ul>{"".join(items)}</ul></section>')
        address = {code: SITE + site.address(self.name, code) for code in files}
        address = {code: re.sub(r"index\.html$", "", a) for code, a in address.items()}
        alternates = "".join(f'<link rel="alternate" hreflang="{code}" href="{a}">\n' for code, a in address.items())
        links = "".join(f'<li><a href="{address}">{text}</a></li>' for address, text in site.words[self.code]["foot_links"])
        return {"lang": self.code, "up": self.root, "page": self.name, "langs": languages, "lang_name": LANGUAGES[self.code], "pages": "\n".join(groups),
                "index": "" if self.name == "index" else self.to("index"), "site": SITE, "open": OPEN, "foot_links": links,
                **{f"on_{name}": ' aria-current="page"' if name == self.name else "" for name in site.pages},
                "alternates": f'<link rel="canonical" href="{address[self.code]}">\n{alternates}'.rstrip("\n")}


def summary(blocks, file):
    """One or two sentences for search engines: the first real paragraph of the page. A describe_NAME in words.json goes before it."""
    own = Path(file).name.replace(".en.md", ".md")
    for block in blocks:
        text = "" if isinstance(block, str) else re.sub(r"\s+", " ", plain(block[1]))
        if len(text) < 30 or own in text:
            continue
        if len(text) > 160:
            cut = max(text.rfind(end, 0, 160) for end in (". ", "。", "; ", "；", "：", ": "))
            text = text[:cut + 1] if cut > 50 else text[:157].rsplit(" ", 1)[0] + "…"
        return text
    raise Unknown(f"{file}: no paragraph that can describe the page")


def text_page(site, name, code, file):
    page = Page(site, name, code, file)
    page.code = code
    converter = type("Links", (), {"link": page.link, "picture": page.picture, "anchor": page.anchor, "table": staticmethod(page.table),
                                   "code": staticmethod(page.code_block)})
    blocks, headings, title, join = render((REPO / file).read_text(encoding="utf-8"), file, converter)
    names = "|".join(LANGUAGES.values())
    switch = [b for b in blocks[:3] if not isinstance(b, str) and re.fullmatch(rf"(?:{names})(?: [·|] (?:{names}))+", plain(b[1]))]
    if len(switch) != 1:
        raise Unknown(f"{file}: no line with the languages near the top")
    blocks.remove(switch[0])
    contents = "".join(f'<li class="h{level}"><a href="#{html.escape(anchor, quote=True)}">{re.sub(r"</?a[^>]*>", "", text)}</a></li>'
                       for level, anchor, text in headings if level in (2, 3))
    where = f'{file} · {"draft" if site.draft else site.commit[:7]}'
    source = f'<a href="{SOURCE}/-/blob/{site.commit}/{quote(file)}">{html.escape(where)}</a>'
    site.write(site.address(name, code), site.fill("page.html", page, {
        "title": html.escape(plain(title), quote=True), "description": html.escape(site.words[code].get(f"describe_{name}") or summary(blocks, file), quote=True),
        "headings": f"<ul>{contents}</ul>" if contents else "", "body": join(blocks), "source": source, "device": home.device(name, page.root)}))


def build(out, draft):
    """Write the whole site into OUT, or nothing at all."""
    out = out.resolve()    # also for "." and for a link to an empty folder
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=f".{out.name}-", dir=out.parent) as folder:
        site = write(Path(folder) / "site", draft)
        if out.exists():    # it is empty, main() has looked
            for file in sorted(site.out.iterdir()):
                file.rename(out / file.name)
        else:
            site.out.rename(out)
        site.out = out
    return site


def write(out, draft):
    out.mkdir()
    site = Site(out, draft)
    for name, files in site.pages.items():
        for code, file in files.items():
            text_page(site, name, code, file)
    for code in LANGUAGES:
        page = Page(site, "index", code)
        site.write(site.address("index", code), site.fill("home.html", page, home.slots(site.words[code], site.numbers)))
    site.copy_assets()
    places = "".join(f"<url><loc>{SITE}{re.sub(r'index.html$', '', name)}</loc></url>\n" for name in sorted(site.written))
    (out / "sitemap.xml").write_text(f'<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n{places}</urlset>\n')
    (out / ".nojekyll").touch()    # GitHub Pages: take the files as they are
    return site


def fingerprint(out):
    """One hash over all files of the site; the same as: cd OUT; find . -type f | LC_ALL=C sort | xargs shasum -a 256 | shasum -a 256"""
    names = sorted(p.relative_to(out).as_posix() for p in out.rglob("*") if p.is_file())
    lines = "".join(f"{hashlib.sha256((out / name).read_bytes()).hexdigest()}  ./{name}\n" for name in names)
    return hashlib.sha256(lines.encode()).hexdigest()


def main(argv):
    draft, rest = "--draft" in argv, [a for a in argv if a != "--draft"]
    if len(rest) != 1 or rest[0].startswith("-"):
        print(__doc__, file=sys.stderr)
        return 2
    out = Path(rest[0])
    if out.exists() and (not out.is_dir() or any(out.iterdir())):
        print(f"website: {out} exists and is not empty", file=sys.stderr)
        return 2
    try:
        site = build(out, draft)
    except Unknown as problem:
        print(f"website: {problem}", file=sys.stderr)
        return 1
    total = sum(p.stat().st_size for p in out.rglob("*") if p.is_file())
    print(f"website: {len(site.written)} pages, {len(site.assets)} files with them, {total / 1e6:.1f} MB, from {site.commit[:7]}{' (draft)' if draft else ''}\nsha256 of all: {fingerprint(out)}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

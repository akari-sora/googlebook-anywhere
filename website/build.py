#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""The project's website, made from the Markdown pages of this repository. No network, nothing but Python's own library.

usage: python3 -I website/build.py [--draft] OUT        OUT is a folder that does not exist yet, or an empty one

  landing.html    template of the start page          page.html    template of all pages made from Markdown
  words.json      every word of the two templates     static/      style sheet, script, fonts: copied as they are
  markdown.py     the converter                       PAGES below  which file becomes which page

A template names what it wants as {{name}}; slots() below has them all, and a name that does not exist stops the build. The footer of a page
names the commit it was made from, so a page that differs from it stops the build too; --draft allows that, and says "draft" there.
Test: python3 -I tests/stick/website-test.py
"""
import html
import json
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path
from urllib.parse import quote, unquote

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.dont_write_bytecode = True
from markdown import Unknown, plain, render  # noqa: E402

REPO = HERE.parent
SITE = "https://akari-sora.github.io/googlebook-anywhere/"
SOURCE = "https://gitlab.com/aa22396584/googlebook-anywhere"
LANGUAGES = {"en": "English", "zh-TW": "繁體中文", "zh-CN": "简体中文", "ja": "日本語"}
INSTEAD = {"en": ("zh-TW",), "zh-TW": ("en",), "zh-CN": ("zh-TW", "en"), "ja": ("en", "zh-TW")}    # a page that a language does not have
# group in the side list, short name (its title there is in words.json), file without its language
PAGES = (
    ("ways", "browser", "web/README"), ("ways", "tablet", "tablet/README"), ("ways", "pc", "docs/PC"),
    ("computer", "compatibility", "docs/COMPATIBILITY"), ("computer", "safety", "docs/SAFETY"), ("computer", "firmware", "docs/FIRMWARE"),
    ("computer", "install-internal", "docs/INSTALL-INTERNAL"), ("computer", "upgrade", "docs/UPGRADE"),
    ("computer", "troubleshooting", "docs/TROUBLESHOOTING"), ("computer", "new-device", "docs/NEW-DEVICE"),
    ("project", "benchmarks", "docs/BENCHMARKS"), ("project", "build", "web/BUILD"), ("project", "contributing", "docs/CONTRIBUTING"),
)
MEDIA = (".webp", ".png", ".svg", ".mp4")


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


class Site:
    def __init__(self, out, draft):
        self.out, self.draft = out, draft
        self.commit = git("rev-parse", "HEAD").strip()
        self.tracked = set(git("ls-files", "-z").split("\0")) - {""}
        self.folders = {str(p) for name in self.tracked for p in Path(name).parents}
        self.changed = {line[3:] for line in git("status", "--porcelain", "--untracked-files=no").split("\n") if line}
        self.words = json.loads((HERE / "words.json").read_text(encoding="utf-8"))
        for name, texts in self.words.items():
            if set(texts) != set(LANGUAGES):
                raise Unknown(f"website/words.json: {name} has {sorted(texts)}, not {sorted(LANGUAGES)}")
        self.pages = {name: versions(base) for _, name, base in PAGES}
        self.of_file = {file: (name, code) for name, files in self.pages.items() for code, file in files.items()}
        self.of_file.update({f"README{'' if code == 'en' else '.' + code}.md": ("index", code) for code in LANGUAGES})
        self.media, self.written = {}, []

    def address(self, name, code):
        """Where a page is, seen from the root of the site."""
        return ("" if code == "en" else f"{code}/") + f"{name}.html"

    def nearest(self, name, code):
        """The page in this language, or in the one its readers understand best."""
        have = self.pages.get(name, LANGUAGES)
        return next(c for c in (code, *INSTEAD[code]) if c in have)

    def take(self, file):
        """Take a picture or a clip along; its address, seen from the root."""
        if file not in self.tracked:
            raise Unknown(f"{file}: not a file of this repository")
        name = Path(file).name
        if self.media.setdefault(name, file) != file:
            raise Unknown(f"{file} and {self.media[name]} have the same name")
        return f"media/{quote(name)}"

    def write(self, name, text):
        path = self.out / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        self.written.append(name)

    def fill(self, template, page, extra):
        """Put the slots into a template."""
        have = {**page.slots(), **extra}
        suffix = "" if page.code == "en" else f".{page.code}"

        def wanted(match):
            """<!-- if FILE --> ... <!-- end -->: a part that needs a file of showcase/ is left out as long as the file is not there."""
            return match[2] if "showcase/" + match[1].replace("{lang}", suffix) in self.tracked else ""

        def slot(match):
            kind, _, rest = match[1].partition(".")
            if match[1] in have:
                return have[match[1]]
            if (HERE / f"part.{match[1]}.html").is_file():
                return self.fill(f"part.{match[1]}.html", page, extra).rstrip("\n")
            if kind == "w" and rest in self.words:
                return html.escape(self.words[rest][page.code], quote=True)
            if kind == "to" and (rest in self.pages or rest == "index"):
                return page.to(rest)
            if kind == "media" and rest:
                return page.root + self.take("showcase/" + rest.replace("{lang}", suffix))
            raise Unknown(f"website/{template}: there is no {{{{{match[1]}}}}}")
        text = (HERE / template).read_text(encoding="utf-8")
        text = re.sub(r"<!-- if (\S+) -->\n?(.*?)<!-- end -->\n?", wanted, text, flags=re.S)
        return re.sub(r"\{\{([^{}\s]+(?:\{lang\})?[^{}\s]*)\}\}", slot, text)


class Page:
    """One page in one language: what the converter asks for, and what the templates want."""

    def __init__(self, site, name, code, file=None, root=None):
        self.site, self.name, self.code, self.file = site, name, code, file
        self.root = root if root is not None else "" if code == "en" else "../"

    def word(self, name):
        return html.escape(self.site.words[name][self.code], quote=True)

    def to(self, name, code=None):
        return self.root + self.site.address(name, code or self.site.nearest(name, self.code))

    # --- for the converter

    def link(self, target):
        """A link of the Markdown, as it must be on the site."""
        if re.match(r"[a-zA-Z][a-zA-Z0-9+.-]*:", target) or target.startswith("#"):
            return target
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
            self.site.media.pop(Path(unquote(clip[1])).name, None)
            return f'<video src="{address}" aria-label="{clip[2]}" {clip[3]} controls loop muted playsinline preload="metadata"></video>'
        extra = f' title="{html.escape(title, quote=True)}"' if title else ""
        return f'<a href="{address}"{extra}>{inner}</a>'

    def code_block(self, text, language):
        kind = f' class="language-{language}"' if language else ""
        return (f'<div class="code"><button type="button" class="copy" data-done="{self.word("copied")}" hidden>{self.word("copy")}</button>'
                f'<pre><code{kind}>{html.escape(text, quote=False)}\n</code></pre></div>')

    @staticmethod
    def table(text):
        return f'<div class="table">{text}</div>'

    # --- for the templates

    def slots(self):
        site, files = self.site, self.site.pages.get(self.name, LANGUAGES)
        languages = "".join(
            f'<a href="{self.to(self.name, code)}" lang="{code}" hreflang="{code}"' + (' aria-current="true"' if code == self.code else "") + f">{name}</a>"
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
        return {"lang": self.code, "root": self.root, "page": self.name, "languages": languages, "pages": "\n".join(groups), "repo": SOURCE,
                "alternates": f'<link rel="canonical" href="{address[self.code]}">\n{alternates}'.rstrip("\n")}


def summary(blocks, file):
    """One or two sentences for search engines: the first real paragraph of the page."""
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
    if file in site.changed and not site.draft:
        raise Unknown(f"{file} differs from commit {site.commit[:7]}; commit it first, or use --draft")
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
        "title": html.escape(plain(title), quote=True), "description": html.escape(summary(blocks, file), quote=True),
        "headings": f"<ul>{contents}</ul>", "body": join(blocks), "source": source}))


def build(out, draft):
    """Write the whole site into OUT."""
    out.mkdir(parents=True, exist_ok=True)
    site = Site(out, draft)
    for name, files in site.pages.items():
        for code, file in files.items():
            text_page(site, name, code, file)
    for code in LANGUAGES:
        page = Page(site, "index", code)
        site.write(site.address("index", code), site.fill("landing.html", page, {}))
    for name, file in site.media.items():
        (out / "media").mkdir(exist_ok=True)
        shutil.copyfile(REPO / file, out / "media" / name)
    shutil.copytree(HERE / "static", out / "static")
    places = "".join(f"<url><loc>{SITE}{re.sub(r'index.html$', '', name)}</loc></url>\n" for name in sorted(site.written))
    (out / "sitemap.xml").write_text(f'<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n{places}</urlset>\n')
    (out / ".nojekyll").touch()    # GitHub Pages: take the files as they are
    return site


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
    print(f"website: {len(site.written)} pages, {len(site.media)} pictures and clips, {total / 1e6:.1f} MB, from {site.commit[:7]}{' (draft)' if draft else ''}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

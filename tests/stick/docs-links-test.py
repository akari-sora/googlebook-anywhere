#!/usr/bin/env python3
"""Offline checks on the Markdown files of this repository. No network, no devices, no root.

1. Every relative link of every tracked *.md file points at a file that exists, and a #fragment that points into a
   Markdown file names a heading of that file (GitLab/GitHub slug rules; also <a name="..."> / <a id="...">).
   The same goes for the pictures of <source> and <img>. Links inside fenced code blocks and inline code spans are
   examples, not links, and are skipped.
2. Each translated pair (docs/X.md with docs/X.en.md) keeps the same structure:
   the same sequence of heading levels, the same number of fenced code blocks, and in each code block the same
   command lines. Comments (from " #" or a leading "#") and <placeholders> may be translated; nothing else may differ.
   Both files of a docs pair carry the language switch line on line 3.
3. The front page, the pages of the browser, Mac and tablet modules and the benchmarks exist in all four languages of LANGUAGES. A missing
   one is an error.
   Each keeps the structure of the English one as in 2, and also the same pictures in the same order, the same tables
   (rows and columns; for the cards of the front page also their width and height) and the same links (each language
   may link to its own version of a page, and must link to its own version of the website), and it carries the switch line that links the other three.
4. No ** is left that a renderer would show as two asterisks. It happens where a closing ** follows a full-width mark and a letter
   comes next: put the mark behind the **.

usage: python3 -I tests/stick/docs-links-test.py        (prints "docs-links: clean" and exits 0, or lists every problem)
Outside a git checkout (the release package has only part of the tree) the script reports that and exits 0.
"""
import re
import subprocess
import sys
import unicodedata
from pathlib import Path
from urllib.parse import unquote

REPO = Path(__file__).resolve().parents[2]
LINK = re.compile(r'!?\[[^\]]*\]\(\s*<?([^)\s>]+)>?(?:\s+"[^"]*")?\s*\)')
LINKED_PICTURE = re.compile(r'\[(!\[[^\]]*\]\([^)]*\))\](?=\()')
FENCE = re.compile(r'^\s{0,3}(```|~~~)')
HEADING = re.compile(r'^\s{0,3}(#{1,6})\s+(.*?)\s*#*\s*$')
CODE_SPAN = re.compile(r'(`+)(?:(?!\1).)+?\1')
SOURCE = re.compile(r'<(?:source|img)\b[^>]*?\ssrc(?:set)?="([^"]+)"')
BLOCK = re.compile(r'^\s*(?:[-*+]\s|\d+[.)]\s|\||#{1,6}\s|>)')
CARD = re.compile(r'<(?:table|tr|th|td)\b[^>]*>')
PLACEHOLDER = re.compile(r'<[^<>\n]*>')
WEBSITE = "https://akari-sora.github.io/googlebook-anywhere/"    # English; the others are in zh-TW/, zh-CN/ and ja/
LANGUAGES = (("", "English"), (".zh-TW", "繁體中文"), (".zh-CN", "简体中文"), (".ja", "日本語"))
PAGES = ("README", "web/README", "web/BUILD", "mac/README", "tablet/README", "docs/BENCHMARKS")
# These folders are kept in the public repository only (tools/release/merge-public.py leaves them alone). A checkout without
# the marker of a public export may lack them, and links into them are not followed there; with the marker they must exist.
ELSEWHERE = () if (REPO / "tools/release/PUBLIC-EXPORT").exists() else \
    tuple(d for d in ("web", "tablet", "showcase", "mac", "website") if not (REPO / d).exists())


def tracked_markdown():
    out = subprocess.run(["git", "-C", str(REPO), "ls-files", "-z", "--", "*.md"], capture_output=True, check=False)
    if out.returncode != 0:
        return None
    return [name for name in out.stdout.decode("utf-8").split("\0") if name]


def unnest(line):
    """[![text](picture)](target), a picture that is a link, as a picture and a link side by side."""
    return LINKED_PICTURE.sub(r'\1 []', line)


def slug(title):
    """Heading text to anchor: code ticks and link targets dropped, lowercased, punctuation removed, spaces to '-'."""
    title = re.sub(r'\[([^\]]*)\]\([^)]*\)', r'\1', title.replace('`', ''))
    out = []
    for ch in title.strip().lower():
        if ch in '-_' or unicodedata.category(ch)[0] in 'LN' or unicodedata.category(ch) in ('Mn', 'Mc'):
            out.append(ch)
        elif ch == ' ':
            out.append('-')
    return ''.join(out)


def neutral(target):
    """A link target without its language and heading: docs/X.en.md is docs/X.md, README.ja.md is README.md."""
    path = target.partition('#')[0] if not re.match(r'^[A-Za-z][A-Za-z0-9+.-]*:', target) else target
    path = re.sub(rf'^({re.escape(WEBSITE)})(?:zh-TW|zh-CN|ja)/', r'\1', path)
    return re.sub(r'\.(?:en|zh-TW|zh-CN|ja)(?=\.(?:md|svg|webp|mp4)$)', '', path)


def shape(path):
    """Return (pictures in order, sorted other links, columns of each table row and the tags of cards) of one Markdown file."""
    pictures, others, tables, fenced = [], [], [], False
    for line in path.read_text(encoding="utf-8").split("\n"):
        if FENCE.match(line):
            fenced = not fenced
        if fenced:
            continue
        plain = unnest(CODE_SPAN.sub(lambda m: m.group(1) * 2, line))
        for match in LINK.finditer(plain):
            (pictures if match.group(0).startswith('!') else others).append(neutral(match.group(1)))
        pictures.extend(neutral(target) for target in SOURCE.findall(plain))
        tables.extend(CARD.findall(plain))
        if plain.startswith('|'):
            tables.append(plain.count('|'))
        elif tables and tables[-1]:
            tables.append(0)
    return pictures, sorted(others), tables


def scan(path):
    """Return (anchors, links, heading levels, fenced blocks) of one Markdown file."""
    anchors, seen, links, levels, blocks = set(), {}, [], [], []
    block = None
    for number, line in enumerate(path.read_text(encoding="utf-8").split("\n"), 1):
        if FENCE.match(line):
            if block is None:
                block = []
            else:
                blocks.append(block)
                block = None
            continue
        if block is not None:
            block.append(line)
            continue
        heading = HEADING.match(line)
        if heading:
            levels.append(len(heading.group(1)))
            anchor = slug(heading.group(2))
            count = seen.get(anchor, 0)
            seen[anchor] = count + 1
            anchors.add(anchor if count == 0 else f"{anchor}-{count}")
        for match in re.finditer(r'<a\s+(?:name|id)="([^"]+)"', line):
            anchors.add(match.group(1))
        plain = CODE_SPAN.sub(lambda m: m.group(1) * 2, line)
        links.extend((number, match.group(1)) for pattern in (LINK, SOURCE) for match in pattern.finditer(unnest(plain)))
    if block is not None:
        blocks.append(block)
    return anchors, links, levels, blocks


def command_lines(block):
    """The lines of a fenced block that must be identical in both languages."""
    out = []
    for line in block:
        line = re.sub(r'(^|\s)#.*$', '', line).rstrip()
        if line:
            out.append(PLACEHOLDER.sub('<>', line))
    return out


def stray_bold(line):
    """Is there a ** in the text that neither opens nor closes bold text, or one without its partner? The rules are those of CommonMark."""
    line = CODE_SPAN.sub(lambda match: "`" * len(match[0]), line)
    bold = False

    def kind(ch):
        return "space" if not ch or ch.isspace() else "mark" if unicodedata.category(ch)[0] in "PS" else "letter"
    for match in re.finditer(r"(?<![\\*])\*\*(?!\*)", line):
        before, after = kind(line[:match.start()][-1:]), kind(line[match.end():][:1])
        opens = after != "space" and (after != "mark" or before != "letter")
        closes = before != "space" and (before != "mark" or after != "letter")
        if bold and closes:
            bold = False
        elif opens and not bold:
            bold = True
        else:
            return True
    return bold


def main():
    names = tracked_markdown()
    if names is None:
        print("docs-links: not a git checkout, nothing checked")
        return 0
    problems = []
    scans = {name: scan(REPO / name) for name in names}

    for name in names:
        for number, target in scans[name][1]:
            if re.match(r'^[A-Za-z][A-Za-z0-9+.-]*:', target) or target.startswith('//'):
                continue
            path, _, fragment = target.partition('#')
            dest = (REPO / name).parent / unquote(path) if path else REPO / name
            try:
                rel = dest.resolve().relative_to(REPO).as_posix()
            except ValueError:
                problems.append(f"{name}:{number}: link leaves the repository: {target}")
                continue
            if rel.split("/")[0] in ELSEWHERE:
                continue
            if not dest.exists():
                problems.append(f"{name}:{number}: link target does not exist: {target}")
                continue
            if fragment and rel in scans and unquote(fragment).lower() not in scans[rel][0]:
                problems.append(f"{name}:{number}: no heading for the anchor: {target}")

    for name in (n for n in names if not n.startswith("research/")):      # notes that are never published
        fenced, start, block = False, 1, []    # bold text may go on in the next line, but not in the next paragraph, list item or table row
        for number, line in enumerate((REPO / name).read_text(encoding="utf-8").split("\n") + [""], 1):
            fence = FENCE.match(line)
            if fence or fenced or not line.strip() or BLOCK.match(line):
                if stray_bold("\n".join(block)):
                    problems.append(f"{name}:{start}: a ** that would be shown as it is, in this paragraph")
                start, block = number, []
            fenced ^= bool(fence)
            if not fenced and not fence:
                block.append(line)

    pairs = [(name[:-len(".en.md")] + ".md", name) for name in names
             if name.startswith("docs/") and name.endswith(".en.md")]
    pages = []
    for page in (p for p in PAGES if p.split("/")[0] not in ELSEWHERE):
        files = [f"{page}{code}.md" for code, _ in LANGUAGES]
        for name, (code, language) in zip(files, LANGUAGES):
            if name not in scans:
                problems.append(f"{name}: missing; every page of {page} exists in {len(LANGUAGES)} languages")
                continue
            want = " · ".join(f"**{label}**" if label == language else f"[{label}]({Path(other).name})"
                              for other, (_, label) in zip(files, LANGUAGES))
            if want not in (REPO / name).read_text(encoding="utf-8").split("\n")[:8]:
                problems.append(f"{name}: no language switch line near the top: {want}")
            for number, target in scans[name][1]:
                if target.startswith(WEBSITE) and target.partition("#")[0] != WEBSITE + (code[1:] + "/" if code else ""):
                    problems.append(f"{name}:{number}: leads to the website in another language: {target}")
            if code:
                pages.append((files[0], name))
    for source, translation in pages:
        if source in scans:
            for what, a, b in zip(("pictures", "links", "tables"), shape(REPO / source), shape(REPO / translation)):
                if a != b:
                    problems.append(f"{translation}: {what} differ from {source}: "
                                    f"only there {[x for x in a if x not in b]}, only here {[x for x in b if x not in a]}, "
                                    f"{len(b)} against {len(a)}")
    for source, translation in pairs + pages:
        if source not in scans or translation not in scans:
            problems.append(f"{translation}: its pair {source} is missing")
            continue
        _, _, levels_a, blocks_a = scans[source]
        _, _, levels_b, blocks_b = scans[translation]
        if levels_a != levels_b:
            problems.append(f"{translation}: heading levels differ from {source} "
                            f"({len(levels_b)} headings against {len(levels_a)}, or a different order of levels)")
        if len(blocks_a) != len(blocks_b):
            problems.append(f"{translation}: {len(blocks_b)} fenced code blocks, {source} has {len(blocks_a)}")
        else:
            for index, (a, b) in enumerate(zip(blocks_a, blocks_b), 1):
                if command_lines(a) != command_lines(b):
                    problems.append(f"{translation}: code block {index} has different command lines than in {source}")
        if (source, translation) in pairs:
            base = Path(source).name
            for name, want in ((source, f"**繁體中文** | [English]({Path(translation).name})"),
                               (translation, f"[繁體中文]({base}) | **English**")):
                lines = (REPO / name).read_text(encoding="utf-8").split("\n")
                if len(lines) < 3 or lines[2] != want:
                    problems.append(f"{name}: line 3 must be the language switch line: {want}")

    for problem in problems:
        print(f"docs-links: {problem}", file=sys.stderr)
    if problems:
        return 1
    checked = sum(len(scans[name][1]) for name in names)
    print(f"docs-links: {len(names)} files, {checked} links, {len(pairs)} translated pairs, "
          f"{len(PAGES)} pages in {len(LANGUAGES)} languages" + (f"; only in the public repository: {', '.join(ELSEWHERE)}" if ELSEWHERE else ""))
    print("docs-links: clean")
    return 0


if __name__ == "__main__":
    sys.exit(main())

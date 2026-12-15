#!/usr/bin/env python3
"""Offline checks on the Markdown files of this repository. No network, no devices, no root.

1. Every relative link of every tracked *.md file points at a file that exists, and a #fragment that points into a
   Markdown file names a heading of that file (GitLab/GitHub slug rules; also <a name="..."> / <a id="...">).
   Links inside fenced code blocks and inline code spans are examples, not links, and are skipped.
2. Each translated pair (docs/X.md with docs/X.en.md, README.zh-TW.md with README.md) keeps the same structure:
   the same sequence of heading levels, the same number of fenced code blocks, and in each code block the same
   command lines. Comments (from " #" or a leading "#") and <placeholders> may be translated; nothing else may differ.
   Both files of a docs pair carry the language switch line on line 3.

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
FENCE = re.compile(r'^\s{0,3}(```|~~~)')
HEADING = re.compile(r'^\s{0,3}(#{1,6})\s+(.*?)\s*#*\s*$')
CODE_SPAN = re.compile(r'(`+)(?:(?!\1).)+?\1')
PLACEHOLDER = re.compile(r'<[^<>\n]*>')
PAIRS_EXTRA = (("README.zh-TW.md", "README.md"),)


def tracked_markdown():
    out = subprocess.run(["git", "-C", str(REPO), "ls-files", "-z", "--", "*.md"], capture_output=True, check=False)
    if out.returncode != 0:
        return None
    return [name for name in out.stdout.decode("utf-8").split("\0") if name]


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
        for match in LINK.finditer(CODE_SPAN.sub(lambda m: m.group(1) * 2, line)):
            links.append((number, match.group(1)))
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
            if not dest.exists():
                problems.append(f"{name}:{number}: link target does not exist: {target}")
                continue
            if fragment and rel in scans and unquote(fragment).lower() not in scans[rel][0]:
                problems.append(f"{name}:{number}: no heading for the anchor: {target}")

    pairs = [(name[:-len(".en.md")] + ".md", name) for name in names
             if name.startswith("docs/") and name.endswith(".en.md")]
    for source, translation in pairs + list(PAIRS_EXTRA):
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
        if translation.startswith("docs/"):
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
    print(f"docs-links: {len(names)} files, {checked} links, {len(pairs) + len(PAIRS_EXTRA)} translated pairs")
    print("docs-links: clean")
    return 0


if __name__ == "__main__":
    sys.exit(main())

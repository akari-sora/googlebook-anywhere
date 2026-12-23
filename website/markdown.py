# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Markdown to HTML, for exactly the Markdown that the pages of this project use, with nothing but Python's own library.

It follows CommonMark and GitHub's tables, so a page reads the same here as on GitLab; only the space that a line end leaves between
two Chinese or Japanese letters is gone. What it does not know is an error with its line,
never a guess: single-star emphasis, setext headings, footnotes, task lists, reference links, bare addresses, and any HTML except
<details>, <summary>, <code>, <br> and <a id>.

    blocks, headings, title, join = render(text, name, page)        body = join(blocks)

A block is HTML, or ("p", HTML) for a paragraph. The page says where a link leads and what a picture, a table and a code block look
like: page.link, page.anchor, page.picture, page.table and page.code; build.py has them.
"""
import html
import re
import unicodedata

FENCE = re.compile(r'^( {0,3})(`{3,}|~{3,})\s*([\w+-]*)\s*$')
HEADING = re.compile(r'^(#{1,6})\s+(.*?)(?:\s+#+)?\s*$')
ITEM = re.compile(r'^( {0,3})([-*]|\d{1,9}\.)( +)(?=\S)')
RULE = re.compile(r'^ {0,3}([-*_])(?: *\1){2,}\s*$')
UNDERLINE = re.compile(r'^ {0,3}(=+|-+)\s*$')
DELIMITER = re.compile(r'^\|?\s*:?-+:?\s*(\|\s*:?-+:?\s*)*\|?\s*$')
HTML_LINE = re.compile(r'^</?(?:details|summary)\b')
LINK_TARGET = re.compile(r'\(\s*<?([^)\s>]+)>?(?:\s+"([^"]*)")?\s*\)')
PUNCTUATION = re.compile(r'[!-/:-@\[-`{-~]')
ALLOWED = re.compile(r'</?(?:details|summary|code)>|<br ?/?>|<a id="[\w-]+">|</a>|<details open>')


FULL_STOPS = tuple('，。、；：！？）」』')


def wide(character):
    """Whether this is a Chinese or Japanese letter or sign."""
    return unicodedata.east_asian_width(character) in ('W', 'F') if character else False


class Unknown(Exception):
    """Markdown that this converter does not know, with its file and line."""


def slug(title):
    """The anchor of a heading, as GitLab and GitHub make it (the same as in tests/stick/docs-links-test.py)."""
    title = re.sub(r'\[([^\]]*)\]\([^)]*\)', r'\1', title.replace('`', ''))
    out = []
    for ch in title.strip().lower():
        if ch in '-_' or unicodedata.category(ch)[0] in 'LN' or unicodedata.category(ch) in ('Mn', 'Mc'):
            out.append(ch)
        elif ch == ' ':
            out.append('-')
    return ''.join(out)


def plain(fragment):
    """The text of a piece of HTML."""
    return html.unescape(re.sub(r'<[^>]+>', '', fragment)).strip()


class Renderer:
    def __init__(self, name, page):
        self.name, self.page, self.headings, self.seen = name, page, [], {}

    def stop(self, number, what):
        raise Unknown(f"{self.name}:{number}: {what}")

    # --- blocks: lines are (number, text) pairs, so that an error can name its line

    def blocks(self, lines):
        """Return (list of HTML blocks, whether a blank line stands between two of them); a paragraph is ('p', html)."""
        out, i, gap, blank = [], 0, False, False
        while i < len(lines):
            number, line = lines[i]
            if not line.strip():
                blank = True
                i += 1
                continue
            if blank and out:
                gap = True
            blank = False
            fence, heading, item = FENCE.match(line), HEADING.match(line), ITEM.match(line)
            if fence:
                i = self.fence(lines, i, fence, out)
            elif heading:
                out.append(self.heading(number, heading))
                i += 1
            elif RULE.match(line):
                out.append('<hr>')
                i += 1
            elif line.startswith('>'):
                j = i
                while j < len(lines) and lines[j][1].startswith('>'):
                    j += 1
                if j < len(lines) and lines[j][1].strip():
                    self.stop(lines[j][0], "a quotation goes on without its >")
                inner, _ = self.blocks([(n, re.sub(r'^> ?', '', t)) for n, t in lines[i:j]])
                out.append('<blockquote>\n' + self.join(inner) + '\n</blockquote>')
                i = j
            elif item:
                i = self.list(lines, i, out)
            elif line.startswith('|'):
                i = self.table(lines, i, out)
            elif HTML_LINE.match(line):
                j = i
                while j < len(lines) and lines[j][1].strip():
                    j += 1
                self.tags(number, '\n'.join(t for _, t in lines[i:j]))
                out.append('\n'.join(t for _, t in lines[i:j]))
                i = j
            elif line.startswith('    '):
                self.stop(number, "an indented code block; use ```")
            else:
                j = i + 1
                while j < len(lines) and lines[j][1].strip() and not UNDERLINE.match(lines[j][1]) and not self.starts(lines[j][1]):
                    j += 1
                if j < len(lines) and UNDERLINE.match(lines[j][1]):
                    self.stop(lines[j][0], "a heading made by underlining; use #")
                out.append(('p', self.inline(number, '\n'.join(t.strip() if k else t.lstrip() for k, (_, t) in enumerate(lines[i:j])))))
                i = j
        return out, gap

    @staticmethod
    def starts(line):
        """Whether this line ends the paragraph before it."""
        item = ITEM.match(line)
        return bool(FENCE.match(line) or HEADING.match(line) or RULE.match(line) or line.startswith(('>', '|')) or HTML_LINE.match(line)
                    or item and item[2] in ('-', '*', '1.'))

    @staticmethod
    def join(blocks):
        return '\n'.join(b if isinstance(b, str) else b[1] if self_contained(b[1]) else f'<p>{b[1]}</p>' for b in blocks)

    def heading(self, number, match):
        level, title = len(match[1]), match[2]
        anchor = slug(title)
        count = self.seen.get(anchor, 0)
        self.seen[anchor] = count + 1
        if count:
            anchor = f'{anchor}-{count}'
        text = self.inline(number, title)
        self.headings.append((level, anchor, text))
        return f'<h{level} id="{html.escape(anchor)}">{text}</h{level}>'

    def fence(self, lines, i, match, out):
        number, body = lines[i][0], []
        close = re.compile(r'^ {0,3}' + re.escape(match[2][0]) + '{' + str(len(match[2])) + r',}\s*$')
        indent = len(match[1])
        i += 1
        while i < len(lines) and not close.match(lines[i][1]):
            text = lines[i][1]
            body.append(text[min(indent, len(text) - len(text.lstrip(' '))):])
            i += 1
        if i == len(lines):
            self.stop(number, "a code block without an end")
        out.append(self.page.code('\n'.join(body), match[3]))
        return i + 1

    def list(self, lines, i, out):
        first = ITEM.match(lines[i][1])
        ordered, items, loose, blank = first[2][-1] == '.', [], False, False
        while i < len(lines):
            match = ITEM.match(lines[i][1])
            if not match or (match[2][-1] == '.') != ordered or (not ordered and match[2] != first[2]):
                break
            if items and blank:
                loose = True
            if len(match[3]) > 4:
                self.stop(lines[i][0], "too many spaces after the mark of a list item")
            width = len(match[0])
            body, blank, i = [(lines[i][0], lines[i][1][width:])], False, i + 1
            while i < len(lines):
                number, text = lines[i]
                if not text.strip():
                    body.append((number, ''))
                    blank = True
                elif len(text) - len(text.lstrip(' ')) >= width:
                    body.append((number, text[width:]))
                    blank = False
                elif not blank and not self.starts(text) and not ITEM.match(text):
                    body.append((number, text.lstrip()))    # the paragraph goes on without its indent
                else:
                    break
                i += 1
            while body and not body[-1][1]:
                body.pop()
            blocks, gap = self.blocks(body)
            loose = loose or gap
            items.append(blocks)
        for index, blocks in enumerate(items):
            text = '\n'.join(b if isinstance(b, str) else f'<p>{b[1]}</p>' if loose else b[1] for b in blocks)
            items[index] = f'<li>{text}</li>'
        start = '' if not ordered or first[2] == '1.' else f' start="{int(first[2][:-1])}"'
        tag = 'ol' if ordered else 'ul'
        out.append(f'<{tag}{start}>\n' + '\n'.join(items) + f'\n</{tag}>')
        return i

    def table(self, lines, i, out):
        def cells(number, text):
            parts = re.split(r'(?<!\\)\|', text.strip().strip('|') if not text.strip().endswith('\\|') else text.strip().lstrip('|'))
            return [self.inline(number, p.strip().replace('\\|', '|')) for p in parts]

        number, head = lines[i]
        if i + 1 == len(lines) or not DELIMITER.match(lines[i + 1][1]):
            self.stop(number, "a line with | that is no table")
        top = cells(number, head)
        marks = [m.strip() for m in lines[i + 1][1].strip().strip('|').split('|')]
        if len(marks) != len(top):
            self.stop(number, f"a table with {len(top)} columns and {len(marks)} marks")
        align = [' style="text-align:' + {(True, True): 'center', (False, True): 'right', (True, False): 'left'}[m[0] == ':', m[-1] == ':'] + '"'
                 if ':' in m else '' for m in marks]
        rows, i = [], i + 2
        while i < len(lines) and lines[i][1].startswith('|'):
            row = cells(*lines[i])
            if len(row) != len(top):
                self.stop(lines[i][0], f"a table row with {len(row)} cells, its head has {len(top)}")
            rows.append('<tr>' + ''.join(f'<td{a}>{c}</td>' for a, c in zip(align, row)) + '</tr>')
            i += 1
        if i < len(lines) and lines[i][1].strip():
            self.stop(lines[i][0], "text directly below a table; leave a line free")
        row = ''.join(f'<th scope="col"{a}>{c}</th>' for a, c in zip(align, top))
        out.append(self.page.table(f'<table>\n<thead><tr>{row}</tr></thead>\n<tbody>\n' + '\n'.join(rows) + '\n</tbody>\n</table>'))
        return i

    # --- inside a line

    def tags(self, number, text):
        """Stop at every < that does not begin one of the few known tags; text may have several lines."""
        for place in re.finditer('<', text):
            if not ALLOWED.match(text, place.start()):
                self.stop(number + text.count('\n', 0, place.start()), f"HTML that is not known here: {text[place.start():place.start() + 40]!r}")

    def inline(self, number, text):
        out, runs, i = [], [], 0

        def flanks(start, end):
            before, after = text[start - 1] if start else ' ', text[end] if end < len(text) else ' '

            def kind(ch):
                return 's' if ch.isspace() else 'p' if unicodedata.category(ch)[0] in 'PS' else 'w'
            a, b = kind(before), kind(after)
            return (b != 's' and (b != 'p' or a in 'sp')), (a != 's' and (a != 'p' or b in 'sp'))

        while i < len(text):
            ch = text[i]
            if ch == '\\' and i + 1 < len(text) and PUNCTUATION.match(text[i + 1]):
                out.append(html.escape(text[i + 1], quote=False))
                i += 2
            elif ch == '\\' and text[i + 1:i + 2] == '\n':
                out.append('<br>\n')
                i += 2
            elif ch == '`':
                ticks = re.match('`+', text[i:])[0]
                end = re.compile('(?<!`)' + ticks + '(?!`)').search(text, i + len(ticks))
                if not end:
                    self.stop(number, "a ` without its partner")
                code = text[i + len(ticks):end.start()].replace('\n', ' ')
                if code[:1] == code[-1:] == ' ' and code.strip():
                    code = code[1:-1]
                out.append(f'<code>{html.escape(code, quote=False)}</code>')
                i = end.end()
            elif ch == '<':
                address = re.match(r'<(https?://[^\s<>]+)>', text[i:])
                tag = ALLOWED.match(text, i)
                if address:
                    shown = html.escape(address[1])
                    out.append(f'<a href="{html.escape(self.page.link(address[1]))}">{shown}</a>')
                    i += len(address[0])
                elif tag:
                    out.append(tag[0])
                    i += len(tag[0])
                elif re.match(r'[a-zA-Z/!?]', text[i + 1:i + 2]):    # the beginning of a tag or a comment, complete or not
                    self.tags(number, text[i:])
                else:
                    out.append('&lt;')
                    i += 1
            elif ch == '[' or text.startswith('![', i):
                picture = ch == '!'
                close = self.bracket(text, i + picture)
                target = LINK_TARGET.match(text, close + 1) if close else None
                if not target:
                    if close and text[close + 1:close + 2] in ('[', ':') or text.startswith('[^', i):
                        self.stop(number, "a link by reference, or a footnote")
                    out.append('![' if picture else '[')
                    i += 1 + picture
                    continue
                label = text[i + picture + 1:close]
                if picture:
                    out.append(self.page.picture(target[1], label))
                else:
                    out.append(self.page.anchor(target[1], self.inline(number, label), target[2]))
                i = target.end()
            elif ch in '*_':
                run = re.match(re.escape(ch) + '+', text[i:])[0]
                left, right = flanks(i, i + len(run))
                if ch == '_':
                    before, after = text[i - 1:i] if i else '', text[i + len(run):i + len(run) + 1]
                    if left and not re.match(r'\w', before) or right and not re.match(r'\w', after):
                        self.stop(number, "emphasis with _; use ** or `")
                    out.append(run)
                elif len(run) == 2:
                    if right and runs:
                        out[runs.pop()] = '<strong>'
                        out.append('</strong>')
                    elif left:
                        runs.append(len(out))
                        out.append('**')
                    else:
                        self.stop(number, "a ** that neither opens nor closes; it would be shown as it is")
                elif left:    # one that cannot open is an ordinary star, as in tpm_tis*
                    self.stop(number, f"emphasis with {run}; only ** is known here")
                else:
                    out.append(run)
                i += len(run)
            elif text.startswith('~~', i):
                self.stop(number, "struck-out text")
            elif re.match(r'https?://', text[i:]) and not re.search(r'\w$', text[:i]):
                self.stop(number, "an address without < > or a link text")
            elif ch == '&':
                entity = re.match(r'&(?:\w+|#\d+|#x[0-9a-fA-F]+);', text[i:])
                shown = html.unescape(entity[0]) if entity else '&'
                out.append(html.escape(shown, quote=False))
                i += len(entity[0]) if entity else 1
            elif ch == '\n':
                if text[max(0, i - 2):i] == '  ':
                    out.append('<br>')
                before, after = text[:i].rstrip(' *`)')[-1:] or text[i - 1:i], text[i + 1:].lstrip(' *`[')[:1]
                if not (wide(before) and wide(after) or text[i - 1:i] in FULL_STOPS):    # Chinese and Japanese have no space there
                    out.append('\n')
                i += 1
            else:
                out.append(html.escape(ch, quote=False))
                i += 1
        if runs:
            self.stop(number, "a ** without its partner")
        return ''.join(out)

    @staticmethod
    def bracket(text, i):
        """The place of the ] that belongs to the [ at i, or None."""
        depth = 0
        while i < len(text):
            if text[i] == '\\':
                i += 1
            elif text[i] == '`':
                ticks = re.match('`+', text[i:])[0]
                end = text.find(ticks, i + len(ticks))
                i = end + len(ticks) - 1 if end > 0 else i
            elif text[i] == '[':
                depth += 1
            elif text[i] == ']':
                depth -= 1
                if not depth:
                    return i
            i += 1
        return None


def self_contained(fragment):
    """A paragraph that is only a clip needs no <p> around it."""
    return re.fullmatch(r'<(figure|video)\b.*</\1>', fragment, re.S) is not None


def render(text, name, page):
    """Return (HTML of the page without its title, headings as (level, anchor, HTML), title as HTML)."""
    renderer = Renderer(name, page)
    lines = list(enumerate(text.split('\n'), 1))
    blocks, _ = renderer.blocks(lines)
    if not renderer.headings or renderer.headings[0][0] != 1 or sum(level == 1 for level, _, _ in renderer.headings) != 1:
        raise Unknown(f"{name}: a page needs exactly one # heading, as its first")
    title = renderer.headings.pop(0)
    blocks = [b for b in blocks if not (isinstance(b, str) and b.startswith('<h1'))]
    return blocks, renderer.headings, title[2], renderer.join

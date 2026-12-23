# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# buttons.py OUTDIR: draws the two buttons of the front page in every language. Text becomes outlines, so it looks the same
# everywhere. Run: uv run --no-project --with fonttools python buttons.py ../
import os, sys
from xml.sax.saxutils import quoteattr
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from glyphs import path, has
H, SIZE, PAD, ICON, GAP = 56, 20, 24, 28, 14
INK, ICE, EDGE = '#0b1420', '#8fe3dc', '#4d6a8c'
TEXT = {'': (None, 'Open in your browser', 'Install on a computer'), '.zh-TW': ('tc', '在瀏覽器裡打開', '安裝到電腦'),
        '.zh-CN': ('sc', '在浏览器里打开', '安装到电脑'), '.ja': ('jp', 'ブラウザーで開く', 'PC にインストール')}


def line(text, cjk, x):
    """One line of text from x: Latin letters from Instrument Sans, the others from the Noto font of the language."""
    out = []
    for c in text:
        latin = not cjk or (c != ' ' and has(c, 'instrument', wdth=100, wght=600))
        d, x = path(c, 'instrument' if latin else cjk, SIZE, x, H / 2 + SIZE * .355, **({'wdth': 100, 'wght': 600} if latin else {'wght': 600}))
        out.append(d)
    return ''.join(out), x


def window(c):
    y = (H - 24) / 2
    dots = ''.join(f'<circle cx="{PAD + x}" cy="{y + 4.6}" r="1.4" fill="{c}"/>' for x in (5.5, 10, 14.5))
    return (f'<path fill="none" stroke="{c}" stroke-width="2.2" stroke-linejoin="round" d="M{PAD + 4} {y}h20q3 0 3 3v18q0 3-3 3h-20q-3 0-3-3v-18q0-3 3-3z'
            f'M{PAD + 1} {y + 8.6}h26"/>{dots}')


def stick(c):
    y = (H - 24) / 2
    return (f'<path fill="none" stroke="{c}" stroke-width="2.2" stroke-linejoin="round" d="M{PAD + 6} {y + 9}h16v12q0 3-3 3h-10q-3 0-3-3z'
            f'M{PAD + 9.5} {y + 9}v-8.5h9v8.5"/><path fill="{c}" d="M{PAD + 11.4} {y + 3.4}h2v2.4h-2zM{PAD + 14.6} {y + 3.4}h2v2.4h-2z"/>')


def button(name, label, cjk, icon, back, front, edge):
    d, end = line(label, cjk, PAD + ICON + GAP)
    w = round(end + PAD)
    svg = (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {H}" width="{w}" height="{H}" role="img" aria-label={quoteattr(label)}>'
           f'<title>{label}</title><rect x="1" y="1" width="{w - 2}" height="{H - 2}" rx="12" fill="{back}" stroke="{edge}" stroke-width="2"/>'
           f'{icon(front)}<path fill="{front}" d="{d}"/></svg>\n')
    with open(os.path.join(sys.argv[1], name), 'w', encoding='utf-8') as f:
        f.write(svg)
    print(name, w, len(svg))


for code, (cjk, browser, pc) in TEXT.items():
    button(f'button-browser{code}.svg', browser, cjk, window, ICE, INK, ICE)
    button(f'button-pc{code}.svg', pc, cjk, stick, INK, '#f4fbfa', EDGE)

# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
# social.py HERO.svg OUT.svg: the 1280x640 picture for link previews: the drawing of the front page and two lines of text, as outlines.
# The website names ../social.png for link previews. GitHub takes it only by hand: repository settings, "Social preview". After a change, upload it again there.
# Run: uv run --no-project --with fonttools python social.py ../hero.svg social.svg; then take a picture of it in a browser, 1280x640
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from glyphs import measure, path
W, H, INK = 1280, 640, '#0b1420'
LINES = (('Run Googlebook OS on machines it was not made for', 42, '#f4fbfa', 500),
         ('a browser tab   /   a Mac   /   a PC   /   a tablet, in development', 27, '#8fe3dc', 500))
hero = open(sys.argv[1], encoding='utf-8').read()
inner = re.search(r'<svg[^>]*>(.*)</svg>', hero, re.S).group(1)
inner = re.sub(r'<title>.*?</title>', '', inner)
inner, n = re.subn(r'<rect x="\.5" y="\.5"[^>]*/>', '', inner)  # the card around it: here the whole picture is the card
assert n == 1
out = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}"><rect width="{W}" height="{H}" fill="{INK}"/>'
       f'<g transform="translate(51 54) scale(.92)">{inner}</g>']
y = 505
for text, size, colour, weight in LINES:
    w = measure(text, 'instrument', size, wdth=100, wght=weight)
    d, _ = path(text, 'instrument', size, (W - w) / 2, y, wdth=100, wght=weight)
    assert w < W - 120, (text, w)
    out.append(f'<path fill="{colour}" d="{d}"/>'); y += 58
open(sys.argv[2], 'w', encoding='utf-8').write(''.join(out) + '</svg>\n')

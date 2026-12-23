#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""The module pictures of the front page, cut to one shape: 960x600, round corners, a thin line around them.

usage: uv run --no-project --with pillow python cards.py OUT.webp SCREENSHOT LEFT TOP WIDTH
       WIDTH: the part of the screenshot to show, from (LEFT, TOP); its height follows, 16:10

module-pc       docs/images/kano-welcome.png 0 0 1920         a screenshot of the real machine, 1920x1200
module-browser  the last frame of a `return` run 172 0 1728    the screen in the page is 1920x1080, so its left edge is cut
module-mac      the app's window on the Mac 0 33 1492         a picture of the window, 1492x965; the guest has 1920x1200
module-tablet   the app's window on the tablet 0 0 2560        a screenshot of the tablet, 2560x1600
"""
import sys
from PIL import Image, ImageDraw
W, H, R, S = 960, 600, 22, 4
out, shot, left, top, width = sys.argv[1], sys.argv[2], *map(int, sys.argv[3:6])
im = Image.open(shot).convert("RGB")
assert left + width <= im.width and top + width * H // W <= im.height, f"{shot} is {im.width}x{im.height}"
im = im.crop((left, top, left + width, top + width * H // W)).resize((W, H), Image.LANCZOS).convert("RGBA")
mask = Image.new("L", (W * S, H * S)); ImageDraw.Draw(mask).rounded_rectangle((0, 0, W * S - 1, H * S - 1), R * S, fill=255)
line = Image.new("L", (W * S, H * S)); ImageDraw.Draw(line).rounded_rectangle((0, 0, W * S - 1, H * S - 1), R * S, outline=255, width=2 * S)
im.paste((110, 130, 155, 255), mask=line.resize((W, H), Image.LANCZOS)); im.putalpha(mask.resize((W, H), Image.LANCZOS))
im.save(out, "WEBP", quality=84, method=6)

#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""When is the desktop there? ready.py RUN X Y: the first recorded frame with the icon at (X, Y) of the screen.

An icon is "there" when the 24x24 square around its centre looks like it does in the last frame (mean difference below 12
of 255). Prints seconds since the page was opened. Run: uv run --no-project --with pillow python
"""
import json, sys
from pathlib import Path
from PIL import Image, ImageChops, ImageStat
run, x, y = Path(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3])
fr = json.loads((run / "run.json").read_text())["frames"]
def cut(f): return Image.open(run / f).convert("RGB").crop((x - 12, y - 12, x + 12, y + 12))
end = cut(fr[-1][1])
first = next(ms for ms, f in fr if sum(ImageStat.Stat(ImageChops.difference(cut(f), end)).mean) / 3 < 12)
print(f"{first / 1000:.2f}")

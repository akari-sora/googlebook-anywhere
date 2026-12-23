#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Describe a clip for compose.mjs from the runs that record.mjs wrote. Every time in it comes from the run itself.

usage: scenes.py return RUN END            a run at full size, in real time, up to END seconds
       scenes.py first RUN READY           a first visit at 10 times the speed, no clock; READY: when the desktop is there (s)
       scenes.py race OURS OTHER           two return visits side by side, in real time
       scenes.py tablet OFF ON             two screen recordings of the tablet side by side, in real time; sides.py makes the two folders
"""
import json, sys
from pathlib import Path
kind, a = sys.argv[1], sys.argv[2:]
def frames(run):
    d = json.loads((Path(run) / "run.json").read_text())
    return d, [[ms, str(Path(run).resolve() / f)] for ms, f in d["frames"]]
if kind == "return":
    d, fr = frames(a[0])
    s = dict(w=1920, h=1080, fps=30, seconds=float(a[1]), tail=1.5, panes=[dict(x=0, y=0, w=1920, h=1080, radius=0, frames=fr, crop=[0, 0, 1920, 1080], size=d["size"], **{"from": 0})])
elif kind == "first":
    d, fr = frames(a[0]); t0 = next(n[1] for n in d["notes"] if n[0] == "file"); stop = float(a[1]) * 1000 - t0
    s = dict(w=1280, h=796, fps=30, speed=10, seconds=(stop + 4000) / 10000, tail=2, text=24, clock=36, badge=dict(right=20, y=20, text="10x speed"),
             panes=[dict(x=0, y=76, w=1280, h=720, radius=0, hx=20, hy=20, hw=0, noclock=1, name="First visit", frames=fr, crop=[0, 0, 1920, 1080], size=d["size"], stop=stop, **{"from": t0})])
elif kind == "race":
    (d1, f1), (d2, f2) = frames(a[0]), frames(a[1]); x, y, w, h = d2["rect"][:4]
    s = dict(w=1280, h=612, fps=50, seconds=2, tail=3, text=24, clock=36,
             panes=[dict(x=24, y=92, w=880, h=495, hy=30, name="This project", sub="official desktop image", frames=f1, crop=[0, 0, 1920, 1080], size=d1["size"], stop=d1["first"], radius=6, **{"from": 0}),
                    dict(x=944, y=92, w=round(495 * w / h), h=495, hx=944, hw=312, hy=30, name="wasmdroid", frames=f2, crop=[x, y, w, h], size=d2["size"], stop=d2["first"], radius=6, **{"from": 0})])
else:
    def pane(run, x, name):
        r = Path(run).resolve(); zero, end, page, gone = (r / "clock.txt").read_text().split(); zero, end, gone = (float(v) * 1000 for v in (zero, end, gone)); late = gone > end # the clock stops when nothing covers the page any more
        fr = [[float(v) * 1000, str(r / f"f{i:05d}.png")] for i, v in enumerate((r / "pts.txt").read_text().split(), 1)]
        if late: marks.extend(dict(x=x, y=y, text=text, at=end - zero) for y, text in ((525, f"{page} s: page finished; a message from Chrome"), (558, "still covers its lowest visible lines")))
        return dict(x=x, y=96, w=640, h=400, frames=fr, crop=[0, 0, 640, 400], size=[640, 400], stop=gone - zero, final=f"{(gone - zero) / 1000:.2f}" if late else page, name=name, hy=26, device="slab", **{"from": zero})
    marks = []; p = [pane(a[0], 49, "Our speed settings off"), pane(a[1], 751, "Our speed settings on")]
    s = dict(w=1440, h=686, fps=15, seconds=(max(q["stop"] for q in p) // 200 + 1) / 5, tail=3, text=25, clock=40, panes=p, lines=[*marks,
        dict(x=49, y=603, text="Samsung Galaxy Tab S9. Real recordings, real time: the first start of Chrome after Googlebook OS boots."),
        dict(x=49, y=636, dim=1, text="The time runs from the launch command (pink picture) until the page is finished and no message covers it.")])
json.dump(s, sys.stdout)

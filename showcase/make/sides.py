#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Choose the two rounds of a tablet session that the clip shows, one from each side, and take their pictures out.

usage: sides.py READ ROUNDS OUT [--skip ROUND REASON]...
READ    the session's result, with a line for each side: every counted round in the order of the blocks, and the median
ROUNDS  a folder with one folder per round (AA1 ...: settings off, AB1 ...: settings on): page.json and chrome-vis.mp4
OUT     gets off/ and on/, which scenes.py tablet reads: f00001.png ..., pts.txt (their times in s) and
        clock.txt (first picture with the start mark, finished page, both in s of the recording; the time as READ prints it; first picture
        in which no message of Chrome covers the page any more, in s of the recording: the finished page itself, or later)

The rule chooses, not the looks: the round nearest to the median of its side. With an even number of rounds the median lies
between two of them and both are equally near: the earlier one is taken. A round is passed over only if it has no finished
page, if it is the repeat of a round that did not count (AA106 stands for AA6), if its recording cannot be read, or by --skip,
with the reason. If a recording and READ do not agree, everything stops:
that says something about the measurement, not only about the clip.
Then look at every picture in off/ and on/ between the first and the last of these times, and make the clip, at real speed:
    CRF=30 WEBP_QUALITY=84 clip.sh tablet-chrome 960 5 tablet OUT/off OUT/on
Needs ffmpeg (env FFMPEG).
"""
import json, os, re, subprocess, sys
from pathlib import Path
FF = [os.environ.get("FFMPEG", "ffmpeg"), "-v", "error", "-y"]; CAP = 8000
NOTE = (222, 296, 198, 34) # x, y, width, height of the place where Chrome shows its message at the bottom of its window, in a recording of 640x400
PLAIN = "format=rgb24,setparams=color_primaries=unknown:color_trc=unknown:colorspace=unknown" # with a colour profile in the picture the browser would change its colours
a = sys.argv[1:]; skip = {}
while "--skip" in a:
    i = a.index("--skip"); skip[a[i + 1]] = a[i + 2]; del a[i:i + 3]
if len(a) != 3: sys.exit(__doc__)
text, rounds, out = Path(a[0]).read_text(), Path(a[1]), Path(a[2]); cents = lambda s: int(s.replace(".", ""))
void = set(re.findall(r"(?:^|; )(A[AB]\d+): ", (re.search(r"^repeated, not counted: (.*)$", text, re.M) or [0, ""])[1]))

def side(arm):
    """[(distance, block, round, time as printed)], the nearest to the median first"""
    m = re.search(rf"^\s*\w+\s*\({arm}\) n=(\d+) .*?each: ([\d. ]+?) \| median ([\d.]+) s", text, re.M)
    if not m: sys.exit(f"sides.py: {a[0]} has no line for {arm}")
    each = m[2].split(); v = sorted(map(cents, each)); n = len(v); med = v[(n - 1) // 2] + v[n // 2] # twice the median, in 1/100 s: no rounding can break a tie
    names = {}
    for d in sorted(p.name for p in rounds.iterdir() if re.fullmatch(arm + r"\d+", p.name) and p.is_dir()): # a repeated round has the number of its block plus 100, 200, ...
        if d not in void: names.setdefault(int(d[2:]) % 100, d)
    if n != int(m[1]) or len(names) != n: sys.exit(f"sides.py: {arm}: {m[1]} rounds counted, {n} times, {len(names)} folders")
    if abs(med - 2 * cents(m[3])) > 2: sys.exit(f"sides.py: {arm}: the median of the times is {med / 200}, not {m[3]}")
    if med >= 2 * CAP: sys.exit(f"sides.py: {arm}: the median round has no finished page, there is nothing to show")
    for b, t in zip(sorted(names), each): # no page.json: look() says so if the round is needed
        p = rounds / names[b] / "page.json"
        if p.exists() and abs(json.loads(p.read_text())["counted_s"] - float(t)) > 0.0051: sys.exit(f"sides.py: {names[b]}: {p} does not belong to {a[0]}, which says {t} s")
    print(f"{arm}: median {m[3]} s of {n} rounds")
    return sorted((abs(2 * cents(t) - med), b, names[b], t) for (b, t) in zip(sorted(names), each))

def look(name, t):
    """times of the recorded pictures, that of the first one with the start mark, that of the finished page and that of the first one without a message; or why it cannot be shown"""
    if name in skip: return skip[name]
    if int(name[2:]) >= 100: return "it is a repeat, and a repeat is never shown"
    if cents(t) >= CAP: return "no finished page"
    try: page = json.loads((rounds / name / "page.json").read_text())
    except (OSError, ValueError) as e: return f"page.json: {e}"
    if page.get("page_s") is None: return "page.json has no finished page"
    rec = ["-copyts", "-i", str(rounds / name / "chrome-vis.mp4"), "-fps_mode", "passthrough", "-enc_time_base", "demux"] # every picture once, with its own time
    try:
        crc = subprocess.run(FF + rec + ["-f", "framecrc", "-"], capture_output=True, text=True, check=True).stdout
        size = [int(x) for x in re.search(r"^#dimensions 0: (\d+)x(\d+)", crc, re.M).groups()]; w, h = size
        cw, ch = max(4, w // 90) - 1, max(4, h // 60) - 1 # the start mark is looked for where the session's reader looks
        raw = subprocess.run(FF + rec + ["-vf", f"format=rgb24,crop={cw}:{ch}:1:{h - ch - 1}", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"], capture_output=True, check=True).stdout
    except (subprocess.CalledProcessError, AttributeError): return "the recording cannot be read"
    p, q = map(int, re.search(r"^#tb 0: (\d+)/(\d+)", crc, re.M).groups()); pts = [int(l.split(",")[2]) * p / q for l in crc.splitlines() if l and l[0] != "#"]
    k = cw * ch * 3; pics = [raw[i:i + k] for i in range(0, len(raw), k)]
    if len(pics) != len(pts): return f"{len(pts)} times for {len(pics)} pictures"
    marked = lambda b: all(abs(sum(b[c::3]) / (cw * ch) - x) < 60 for c, x in enumerate((255, 0, 255)))
    zero = next((s for s, b in zip(pts, pics) if marked(b)), None)
    if zero is None: sys.exit(f"sides.py: STOP: {name}: {t} s in {a[0]}, but no start mark in the recording")
    end = min(pts, key=lambda s: abs(s - zero - page["page_s"]))
    if abs(end - zero - page["page_s"]) > 0.002: sys.exit(f"sides.py: STOP: {name}: finished page at {page['page_s']} s, but the recording has no picture there, the nearest is at {end - zero:.3f} s")
    x, y, nw, nh = NOTE[0] * w // 640, NOTE[1] * h // 400, NOTE[2] * w // 640, NOTE[3] * h // 400; k = nw * nh * 3
    raw = subprocess.run(FF + rec + ["-vf", f"format=rgb24,crop={nw}:{nh}:{x}:{y}", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"], capture_output=True, check=True).stdout; last = raw[-k:]
    ground = sum(last[i + 2] - last[i + 1] > 6 and sum(last[i:i + 3]) > 600 for i in range(0, k, 3)) / (nw * nh) # the message is dark on light lilac, the page there is grey
    if ground > .005: sys.exit(f"sides.py: STOP: {name}: the recording ends while a message of Chrome still covers the page, so it does not show when the message is gone")
    gone = next(s for i, s in enumerate(pts) if s >= end and max(abs(p - q) for p, q in zip(raw[i * k:(i + 1) * k], last)) <= 12) # like the recording's last picture there: no trace of the message
    return pts, zero, end, gone, size

for arm, sub in (("AA", "off"), ("AB", "on")):
    todo = side(arm); print("  nearest first:", ", ".join(f"{n} {t}" for _, _, n, t in todo[:6]))
    for _, block, name, t in todo:
        got = look(name, t)
        if isinstance(got, str): print(f"  passed over: {name} ({t} s): {got}"); continue
        pts, zero, end, gone, size = got; d = out / sub; d.mkdir(parents=True)
        subprocess.run(FF + ["-i", str(rounds / name / "chrome-vis.mp4"), "-vf", PLAIN, "-fps_mode", "passthrough", "-enc_time_base", "demux", str(d / "f%05d.png")], check=True)
        if len(list(d.glob("f*.png"))) != len(pts): sys.exit(f"sides.py: {name}: not every picture came out")
        (d / "pts.txt").write_text("\n".join(f"{s:.6f}" for s in pts) + "\n"); (d / "clock.txt").write_text(f"{zero:.6f} {end:.6f} {t} {gone:.6f}\n")
        print(f"  shown: {name} (block {block}), {t} s, settings {sub}; {sum(zero <= s <= end for s in pts)} pictures from the start mark to the finished page, {size[0]}x{size[1]}; " + (f"the message is gone at {gone - zero:.2f} s" if gone > end else "no message over it")); break
    else: sys.exit(f"sides.py: {arm}: no round can be shown")

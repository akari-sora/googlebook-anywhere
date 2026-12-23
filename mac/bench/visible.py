#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""When did the guest's screen really show it? Reads the viewer's frame log (VM_FRAME_LOG), not the guest.

    visible.py LOG --t0 EPOCH_S                         timeline: every lasting change of the screen, seconds after t0
    visible.py LOG --t0 EPOCH_S --end EPOCH_S --thumbs DIR   the same up to a moment, with a small PNG per lasting change

The viewer writes one record per frame the guest shows: host clock and a 64x40 luma grid (see cocoaspice-frame-log.patch).
"Visible" is the first frame that looks like the settled screen: mean luma difference to the last frame of the window at
most MATCH grey levels (of 255) and no more than BAD cells further off than CELL. A clock tick or a cursor stays inside
that; a missing window, wallpaper or taskbar does not. The rule was fixed before the first measurement.
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import json
from pathlib import Path
import struct
import zlib

W, H = 64, 40
MATCH, CELL, BAD = 3.0, 24, 40          # grey levels, grey levels, cells of 2560
STILL = 1.0                             # a change lasts when nothing further off than MATCH follows for this long


@dataclass
class Frame:
    t: float
    grid: bytes


def read(path):
    """(frames, marks): guest frames, and (time, type) of every other record."""
    data, frames, marks, at = Path(path).read_bytes(), [], [], 0
    while at + 16 <= len(data):
        ns, kind = struct.unpack_from("<QB", data, at)
        at += 16
        if kind == ord("F"):
            if at + W * H > len(data):
                break
            frames.append(Frame(ns / 1e9, data[at:at + W * H]))
            at += W * H
        else:
            marks.append((ns / 1e9, chr(kind)))
    return frames, marks


def difference(a, b):
    deltas = [abs(x - y) for x, y in zip(a, b)]
    return sum(deltas) / len(deltas), sum(1 for d in deltas if d > CELL)


def same(a, b):
    if a == b:
        return True
    mean, bad = difference(a, b)
    return mean <= MATCH and bad <= BAD


def visible(frames, start, end):
    """First frame in [start, end] that already looks like the last one in it; None without frames."""
    window = [f for f in frames if start <= f.t <= end]
    if not window:
        return None
    settled, first = window[-1].grid, window[-1]
    for frame in reversed(window):      # walk back from the settled screen while it still looks settled
        if not same(frame.grid, settled):
            break
        first = frame
    return first.t


def first_match(frames, start, end, reference):
    """First frame in [start, end] that looks like `reference` (a grid of a screen seen settled before)."""
    return next((f.t for f in frames if start <= f.t <= end and same(f.grid, reference)), None)


def uncovered(frames, marks, start, end):
    """When the person in front of the Mac saw the settled screen: visible(), but not before the app took its own start
    picture away (records S and H), and not before the app's next drawing after that. None while it is still covered."""
    shown = visible(frames, start, end)
    covers = [(t, kind) for t, kind in marks if kind in "SH" and start <= t <= end]
    if shown is None or (covers and covers[-1][1] == "S"):
        return None
    if not covers or covers[-1][0] <= shown:
        return shown
    hidden = covers[-1][0]
    return next((t for t, kind in marks if kind in "Pp" and t >= hidden), hidden)


def timeline(frames, start, end):
    """Lasting states of the screen: [(first time, last time, grid)]."""
    states = []
    for frame in frames:
        if not start <= frame.t <= end:
            continue
        if states and same(states[-1][2], frame.grid):
            states[-1][1] = frame.t
        else:
            states.append([frame.t, frame.t, frame.grid])
    kept = []
    for i, state in enumerate(states):
        until = states[i + 1][0] if i + 1 < len(states) else end
        if until - state[0] >= STILL or i + 1 == len(states):
            kept.append((state[0], until, state[2]))
    return kept


def png(grid, path, scale=8):
    rows = b"".join((b"\0" + bytes(v for v in grid[y * W:(y + 1) * W] for _ in range(scale))) * scale for y in range(H))
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    Path(path).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W * scale, H * scale, 8, 0, 0, 0, 0))
                           + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("log", type=Path)
    parser.add_argument("--t0", type=float)
    parser.add_argument("--end", type=float)
    parser.add_argument("--thumbs", type=Path)
    args = parser.parse_args()
    frames, marks = read(args.log)
    if not frames:
        raise SystemExit("no guest frames in the log")
    t0 = args.t0 if args.t0 is not None else frames[0].t
    end = args.end if args.end is not None else frames[-1].t
    if args.thumbs:
        args.thumbs.mkdir(parents=True, exist_ok=True)
    for start, until, grid in timeline(frames, t0, end):
        line = {"s": round(start - t0, 3), "lasted_s": round(until - start, 3), "mean_luma": round(sum(grid) / len(grid))}
        if args.thumbs:
            name = args.thumbs / f"{start - t0:07.3f}.png"
            png(grid, name)
            line["png"] = str(name)
        print(json.dumps(line))
    settled = visible(frames, t0, end)
    shown = [t for t, kind in marks if kind in "Pp" and settled is not None and t >= settled]
    print(json.dumps({"settled_screen_first_visible_s": round(settled - t0, 3) if settled else None,
                      "viewer_drew_it_s": round(shown[0] - t0, 3) if shown else None,
                      "frames": len(frames), "on_screen": sum(1 for _, k in marks if k == "P"),
                      "off_screen": sum(1 for _, k in marks if k == "p")}))


if __name__ == "__main__":
    main()

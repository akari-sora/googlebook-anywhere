#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Times the app the way a person uses it: open the app (cold boot), close it (park), open it again (resume), power off.

  app-cycle.py WORK GOLDEN_DIR OUT_DIR --replace-my-disk [--runs N] [--env NAME=VALUE ...]

WARNING: this replaces WORK/image, your own disk, with a clone of GOLDEN_DIR in every round, and does nothing without
--replace-my-disk. GOLDEN_DIR is a copy of an image folder that you made yourself, with the setup done and the VM shut down. Times count from the `open` command to the app's own
frame log (see visible.py). `open` stands in for the double-click. Needs the app's settings (defaults domain
local.googlebook.viewer): KeepReady, Resolution, MemoryMiB, CPUs. Cold, three clocks:
  cold_login_s              the login screen stands and the app's own start picture is gone: what the user waits for
  cold_guest_login_s        the guest's login screen stands, covered or not (the clock of the numbers before the picture)
  cold_guest_first_drawn_s  the guest drew that screen for the first time; Android fades it out and in once more
After each cold start it also looks which TCP ports the app, the runner and QEMU wait on (tcp_listeners). None may: any port ends the
run with an error. Only the Android emulator's radio program, netsimd, has some, on this Mac's own addresses.
Resume is to the lock screen when the guest has a PIN (golden disk with one), else to the desktop: --to says which.
"""
import argparse
import json
import os
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ("work", "golden", "out"):
        parser.add_argument(name, type=lambda p: Path(p).resolve())
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--to", choices=("lock-screen", "desktop"), default="lock-screen",
                        help="what this golden disk's guest shows after a resume; only names the number")
    parser.add_argument("--env", action="append", default=[])
    parser.add_argument("--wait", type=float, default=14, help="seconds for a cold start before its pictures are read (with the changes switched off: 26)")
    parser.add_argument("--replace-my-disk", action="store_true", help="yes, WORK/image may be deleted and replaced")
    args = parser.parse_args()
    os.umask(0o077)
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import visible as screen
    app = args.work / "host/Googlebook VM.app"
    binary, image, mark = str(app / "Contents/MacOS/GooglebookViewer"), args.work / "image", args.work / ".resident"
    files = ("kernel.Image", "initrd.img", "cmdline.txt", "googlebook.raw")
    missing = [f for f in files if not (args.golden / f).is_file()]
    if missing:
        raise SystemExit(f"{args.golden} lacks {', '.join(missing)}: nothing was touched")
    mine = image.resolve()
    if args.golden == mine or mine in args.golden.parents or args.golden in mine.parents:
        raise SystemExit(f"GOLDEN_DIR must be a folder of its own, not {mine}: nothing was touched")
    if not args.replace_my_disk:
        raise SystemExit(f"this deletes {image} and everything you did in Android. If that is what you want, add --replace-my-disk")
    args.out.mkdir(parents=True, exist_ok=True)

    def viewers():
        rows = subprocess.run(["ps", "-axo", "pid=,stat=,command="], capture_output=True, text=True).stdout.splitlines()
        return [int(r.split()[0]) for r in rows if binary in r and not r.split()[1].startswith("Z")]

    def click(frames):
        frames.unlink(missing_ok=True)
        clicked = time.time()
        subprocess.run(["open", "-n", "-a", str(app), "--env", f"VM_FRAME_LOG={frames}",
                        *(x for pair in args.env for x in ("--env", pair))], check=True)
        return clicked

    def qemu():
        return subprocess.run(["pgrep", "-f", str(args.work / "host/qemu-interop")], capture_output=True).returncode == 0

    def listeners():
        pids = [str(p) for p in viewers()]
        for name in (args.work / "host/gbos-run", args.work / "host/qemu-interop"):
            pids += subprocess.run(["pgrep", "-f", str(name)], capture_output=True, text=True).stdout.split()
        for p in pids:                                  # and what they started
            pids += [c for c in subprocess.run(["pgrep", "-P", p], capture_output=True, text=True).stdout.split() if c not in pids]
        said = subprocess.run(["/usr/sbin/lsof", "-nP", "-a", "-p", ",".join(pids), "-iTCP", "-sTCP:LISTEN"], capture_output=True, text=True).stdout
        return len(pids), [f"{f[0]} {f[-2]}" for f in map(str.split, said.splitlines()[1:])]

    if viewers() or qemu():
        raise SystemExit("a viewer or VM is already running")
    rows = []
    for index in range(args.runs):
        shutil.rmtree(image, ignore_errors=True)
        image.mkdir()
        for file in files:
            subprocess.run(["cp", "-c", str(args.golden / file), str(image / file)], check=True)
            (image / file).chmod(0o600)
        mark.unlink(missing_ok=True)
        cold = args.out / f"cold-{index}.bin"
        clicked = click(cold)
        time.sleep(args.wait)
        frames, marks = screen.read(cold)
        end = time.time()
        since = lambda t: round(t - clicked, 3) if t else None
        row = {"cold_login_s": since(screen.uncovered(frames, marks, clicked, end)),
               "cold_guest_login_s": since(screen.visible(frames, clicked, end)),
               "cold_guest_first_drawn_s": since(screen.first_match(frames, clicked, end, frames[-1].grid) if frames else None),
               "start_picture_s": [since(t) for t, kind in marks if kind in "SH"]}
        row["processes_checked"], row["tcp_listeners"] = listeners()
        if index == 0 and frames:
            screen.png(frames[-1].grid, args.out / "cold-login.png")
        for pid in viewers():
            os.kill(pid, signal.SIGTERM)
        time.sleep(5)
        run = mark.read_text() if mark.is_file() else None
        # What the runner did after the window went: locked the guest, then paused it (RUN_DIR/window.log).
        did = [line.split(" ", 1) for line in Path(run, "window.log").read_text().splitlines()] if run else []
        closed = next((float(t) for t, what in did if what == "window closed"), None)
        row["after_close"] = [[what, round(float(t) - closed, 3)] for t, what in did if closed and float(t) >= closed]
        row["parked"] = bool(did) and did[-1][1] == "paused" and not viewers() and qemu()
        warm = args.out / f"warm-{index}.bin"
        clicked = click(warm)
        time.sleep(5)
        again, _ = screen.read(warm)
        back = screen.first_match(again, clicked, clicked + 5, frames[-1].grid) if frames else None
        row[f"resume_to_{args.to.replace('-', '_')}_s"] = since(back)
        if run:
            subprocess.run([str(args.work / "host/gbos-run"), "--tell", run, "VM_POWEROFF"])
        deadline = time.time() + 40
        while (qemu() or viewers()) and time.time() < deadline:
            time.sleep(0.2)
        row["powered_off"] = not qemu() and not viewers()
        rows.append(row)
        print(json.dumps(row), flush=True)
        if not row["powered_off"] or row["processes_checked"] < 3 or any(not p.startswith("netsimd ") for p in row["tcp_listeners"]):
            return 1
    (args.out / "cycle.json").write_text(json.dumps({"env": args.env, "rows": rows}, indent=2) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())

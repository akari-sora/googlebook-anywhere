#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""Mutation check for the guards of mac/: each mutation takes one guard out of a temporary copy of mac/ - never in place - and runs the
test that covers it against the copy (GBOS_MAC_DIR). A mutation that leaves the test green is a failure of this check, and so is one
whose text is no longer there exactly once (STALE), or a test that ends without a failed check (NO-FAIL: a crash proves nothing).
Before that, every test has to pass on an unchanged copy: a check that fails anyway would "catch" everything.

usage: tests/mac/mutate.py [-j N] [ID ...]      (default: all, 4 in parallel)
"""
import os, shutil, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
MAC = HERE.parent.parent / "mac"
SETUP, RUN = (["bash", str(HERE / f)] for f in ("setup-test.sh", "run-test.sh"))
DISK, WINDOW = ([sys.executable, "-I", str(HERE / f)] for f in ("disk-test.py", "window-test.py"))

# (id, file, original text, mutated text, test)
MUTATIONS = [
    ("recovery-size", "setup.sh", '[ "$(stat -f %z "$RECOVERY")" = "$(row recovery.zip 4)" ] ||', "true ||", SETUP),
    ("both-ways", "setup.sh", '[ -z "$RECOVERY" ] || [ "$DOWNLOAD" = 0 ] || die "--recovery and', 'true || die "--recovery and', SETUP),
    ("space-in-path", "setup.sh", "case $R in *[[:space:]]*)", "case $R in *::*)", SETUP),
    ("old-macos", "setup.sh", '-ge 14 ] 2>/dev/null ||', '-ge 1 ] 2>/dev/null ||', SETUP),
    ("free-space", "setup.sh", "[ -f \"$S/disk\" ] || room ||", "true ||", SETUP),
    ("free-space-goes-on", "setup.sh", "$((free + ${have:-0}))", "$free", SETUP),
    ("our-folder-has-our-name", "setup.sh", "S=$R/.googlebook-mac", "S=$R/.stamps", SETUP),
    ("another-macos-builds-again", "setup.sh", 'tools)      echo "$MACOS" && files', "tools)      files", SETUP),
    ("your-disk-is-away", "setup.sh", '[ ! -L "$W/image" ] || [ -e', 'true || [ -e', SETUP),
    ("old-app-is-gone-is-said", "setup.sh", '[ "$n" != host ] || [ ! -e', 'true || [ ! -e', SETUP),
    ("note-before-the-disk", "setup.sh", 'cp "$S/disk.is" "$S/your-disk.is"; mv "$W/image.part" "$W/image"', 'mv "$W/image.part" "$W/image"; cp "$S/disk.is" "$S/your-disk.is"', SETUP),
    ("check-writes-nothing", "setup.sh", '[ "$CHECK" = 0 ] || { echo "This Mac has', 'mkdir -p "$R"; [ "$CHECK" = 0 ] || { echo "This Mac has', SETUP),
    ("stamp-says-what", "setup.sh", '! fresh "$n" "$k" || return 0', '[ ! -f "$S/$n" ] || return 0', SETUP),
    ("stamp-has-the-stage", "setup.sh", 'declare -f "stage_$1" && inputs "$1"', 'inputs "$1"', SETUP),
    ("users-of-the-tool-chain", "setup.sh", "build/python.lock && after toolchain sources", "build/python.lock && after sources", SETUP),
    ("users-of-gbos-vm", "setup.sh", "rows cuttlefish && after toolchain checkout tools", "rows cuttlefish && after toolchain tools", SETUP),
    ("users-of-cuttlefish", "setup.sh", "after toolchain checkout carve tools cuttlefish guest", "after toolchain checkout carve tools guest", SETUP),
    ("users-of-the-recovery-file", "setup.sh", "after toolchain checkout carve tools cuttlefish guest", "after toolchain checkout tools cuttlefish guest", SETUP),
    ("a-file-is-forgotten", "setup.sh", "files build/host.sh host/*", "files build/host.sh host/*.c", SETUP),
    ("old-output-goes", "setup.sh", '|| { clean "$n"; echo', "|| { echo", SETUP),
    ("broken-off-goes-on", "setup.sh", 'fresh "$n.begun" "$k" || {', "{", SETUP),
    ("not-under-a-running-vm", "setup.sh", "! in_use || {", "true || {", SETUP),
    ("your-disk-is-older", "setup.sh", 'cmp -s "$S/disk.is" "$S/your-disk.is" ||', "true ||", SETUP),
    ("recovery-file-is-asked-for", "setup.sh", 'fresh carve "$carve_key" || [ -n', '[ -f "$S/carve" ] || [ -n', SETUP),
    ("git-source-hash", "build/host.sh", '|| { echo "${n%:*}: wrong hash" >&2; exit 1; }', "|| true", SETUP),
    ("gbos-vm-hash", "setup.sh", '[ "$(git -C "$C" archive HEAD | shasum -a 256 | cut -d\' \' -f1)" = "$(row gbos-vm 3)" ] ||', "true ||", SETUP),
    ("utm-signature", "setup.sh", 'codesign --verify --deep --strict "$m/UTM.app"', "true", SETUP),
    ("stage-stops", "setup.sh", '(set -e; "stage_$n") > "$L/$n.log" 2>&1; rc=$?', '"stage_$n" > "$L/$n.log" 2>&1 || true; rc=0', SETUP),
    ("wait-for-the-recovery-file", "setup.sh", "wait $carve; trap", "wait $carve || true; trap", SETUP),
    ("kernel-hash", "setup.sh", '[ "$(shasum -a 256 "$W/image-new/$f" | cut -d\' \' -f1)" = "$(row $f 3)" ] ||', "true ||", SETUP),
    ("vendor-hash-is-said", "setup.sh", 'grep \'^NOTE\' "$L/$n.log" || true', "true", SETUP),
    ("your-disk-stays", "setup.sh", '[ -e "$W/image" ] || {', 'rm -rf "$W/image"; true && {', SETUP),
    ("disk-only-yours", "setup.sh", 'chmod 600 "$W"/image.part/*', "true", SETUP),
    ("whole-disk-or-none", "setup.sh", 'rm -rf "$W/image.part"; mkdir -m 700 "$W/image.part"', 'rm -rf "$W/image.part"; mkdir -m 700 "$W/image.part"; ln -s image.part "$W/image"', SETUP),
    ("folder-of-others", "setup.sh", '[ -d "$S" ] || [ -z', "true || [ -z", SETUP),
    ("folder-behind-a-link", "setup.sh", 'find "$R/"', 'find "$R"', SETUP),
    ("long-path", "setup.sh", "-le 43 ]", "-le 430 ]", SETUP),
    ("download-ends-too", "setup.sh", "trap 'kill -- -$carve 2>/dev/null || true' EXIT", "trap 'kill $carve 2>/dev/null || true' EXIT", SETUP),
    ("adb-key-only-yours", "setup.sh", "(umask 077; mkdir -p \"$W/adb-home\"", "(mkdir -p \"$W/adb-home\"", SETUP),
    ("source-hash", "build/fetch-sources.sh", '[ "$(shasum -a 256 "$f" | cut -d\' \' -f1)" = "$want" ] ||', "true ||", SETUP),
    ("tool-hash", "build/toolchain.sh", '[ "$(shasum -a 256 "$f" | cut -d\' \' -f1)" = "$2" ] ||', "true ||", SETUP),
    ("no-port-by-default", "host/gbos-run.c", ': "user,id=googlebooknet,ipv6=off",', ': "user,id=googlebooknet,ipv6=off,hostfwd=tcp:127.0.0.1:15555-:5555",', RUN),
    ("adb-only-here", "host/gbos-run.c", "hostfwd=tcp:127.0.0.1:%ld-:5555", "hostfwd=tcp::%ld-:5555", RUN),
    ("adb-port-limits", "host/gbos-run.c", "adb < 1024", "adb < 1", RUN),
    ("host-pause", "host/gbos-run.c", "vm.hostPaused = true;", "vm.hostPaused = false;", WINDOW),
    ("host-pause-while-locking", "host/gbos-run.c", "if (vm.state == STOPPED || vm.hostPaused) return;", "if (vm.state != RUNNING || vm.hostPaused) return;", WINDOW),
    ("host-pause-not-parked", "host/gbos-run.c", "if (vm.state == STOPPED || vm.hostPaused) return;", "if (vm.hostPaused) return;", WINDOW),
    ("host-wake-not-parked", "host/gbos-run.c", "if (ok) vm.hostPaused = false;", "", WINDOW),
    ("lock-first", "host/gbos-run.c", "vm.state = LOCKING; vm.tries = 0; lock_guest();", "vm.state = LOCKING; vm.tries = 0; pause_guest();", WINDOW),
    ("ask-twice", "host/gbos-run.c", "(vm.locked || vm.tries++)", "true", WINDOW),
    ("cover-an-open-desktop", "host/gbos-run.c", 'if (!vm.locked) { vm.covered = true; say("cover\\n"); }', "", WINDOW),
    ("memory-pressure", "host/gbos-run.c", "&& level >= 2;", "&& level >= 99;", WINDOW),
    ("kept-for-a-while", "host/gbos-run.c", "bool old = now() >= vm.alone + vm.keep;", "bool old = false;", WINDOW),
    ("one-machine", "host/gbos-run.c", "flock(lock, LOCK_EX | LOCK_NB)", "0", WINDOW),
    ("orphan", "host/gbos-run.c", "if (orphan > 1 &&", "if (false &&", WINDOW),
    ("path-length", "host/gbos-run.c", '>= sizeof ((struct sockaddr_un *)0)->sun_path) die(', "> 9999) die(", WINDOW),
    ("wake-before-shutdown", "host/gbos-run.c", 'if (!gone && vm.state == STOPPED && monitor("cont"))', "if (false)", WINDOW),
    ("no-port-in-the-app", "host/viewer.m", " signal(SIGPIPE,SIG_IGN);", " signal(SIGPIPE,SIG_IGN);listen(3,1);", WINDOW),
    ("no-port-in-the-runner", "host/gbos-run.c", " umask(077);", " umask(077); listen(socket(2, SOCK_STREAM, 0), 1);", WINDOW),
    ("fast-init-switch", "host/gbos-run.c", 'on("GB_HVF_FAST_INIT", true)', "true", RUN),
    ("image-hash", "disk/carve.py", "need(stream.digest.hexdigest() == RAW_SHA256,", "need(True,", DISK),
    ("partition-hash", "disk/carve.py", "if hh.hexdigest() != want_sha or not tail_zero:", "if False:", DISK),
    ("table-header", "disk/carve.py", "need(zlib.crc32(head) & 0xffffffff == crc,", "need(True,", DISK),
    ("table", "disk/carve.py", "need(zlib.crc32(table) & 0xffffffff == crc,", "need(True,", DISK),
    ("inner-geometry", "disk/carve.py", "need(hashlib.sha256(geom[:size]).digest() == checksum,", "need(True,", DISK),
    ("inner-header", "disk/carve.py", "need(hashlib.sha256(header).digest() == checksum,", "need(True,", DISK),
    ("inner-tables", "disk/carve.py", "need(hashlib.sha256(tables).digest() == header[48:80],", "need(True,", DISK),
    ("cut-off", "disk/recovery_stream.py", "need(len(data) == count, 'truncated image')", "pass", DISK),
    ("our-table", "disk/gptdisk.py", "if read_exact(f, offset, len(want)) != want:", "if False:", DISK),
    ("outside-the-disk", "disk/gptdisk.py", "if first < 2 + geometry.table_sectors or last > geometry.sectors - 2 - geometry.table_sectors:", "if False:", DISK),
    ("dry-run", "disk/reset-disk.py", "            if not args.dry_run:\n                fcntl", "            if True:\n                fcntl", DISK),
    ("reset-in-use", "disk/reset-disk.py", "    if in_use(args.disk):", "    if False:", DISK),
    ("bench-asks", "bench/app-cycle.py", "    if not args.replace_my_disk:", "    if False:", DISK),
    ("bench-whole-copy", "bench/app-cycle.py", "    if missing:", "    if False:", DISK),
    ("bench-own-disk", "bench/app-cycle.py", "    if args.golden == mine or", "    if False and args.golden == mine or", DISK),
    ("reset-only-three", "disk/reset-disk.py", 'WIPE = ("misc", "metadata", "userdata")', 'WIPE = ("misc", "metadata", "userdata", "super")', DISK),
]


def one(m):
    """The first failed check of the test on a copy with this mutation; with old == "" on an unchanged copy."""
    name, file, old, new, test = m
    with tempfile.TemporaryDirectory(prefix="gbos-mac-mutate.") as t:
        copy = Path(t) / "mac"; shutil.copytree(MAC, copy, ignore=shutil.ignore_patterns("__pycache__"))
        if old:
            text = (copy / file).read_text()
            if text.count(old) != 1:
                return name, f"STALE ({text.count(old)} times in {file})"
            (copy / file).write_text(text.replace(old, new))
        r = subprocess.run(test, env={**os.environ, "GBOS_MAC_DIR": str(copy), "TMPDIR": t}, capture_output=True, text=True, stdin=subprocess.DEVNULL)
        failed = [l[5:] for l in r.stdout.splitlines() if l.startswith("FAIL")]
        return name, ("SURVIVED" if r.returncode == 0 else "caught: " + failed[0][:90] if failed else "NO-FAIL " + (r.stdout + r.stderr)[-200:])


def main():
    args = sys.argv[1:]; jobs = 4
    if args[:1] == ["-j"]:
        jobs, args = int(args[1]), args[2:]
    chosen = [m for m in MUTATIONS if not args or m[0] in args]
    if len(chosen) != (len(args) or len(MUTATIONS)):
        sys.exit("unknown mutation")
    tests = [t for t in (SETUP, RUN, WINDOW, DISK) if any(m[4] is t for m in chosen)]
    with ThreadPoolExecutor(jobs) as pool:
        for name, said in pool.map(one, [(Path(t[-1]).name, "", "", "", t) for t in tests]):
            if said != "SURVIVED":
                sys.exit(f"{name} fails without a mutation, so it proves nothing: {said}")
        rows = list(pool.map(one, chosen))
    for name, said in rows:
        print(f"{name:28} {said}")
    bad = [n for n, s in rows if not s.startswith("caught")]
    print(f"{len(rows) - len(bad)} of {len(rows)} caught"); return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())

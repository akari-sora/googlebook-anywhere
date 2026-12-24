"""Power cuts while install/gbos-update.py changes a disk, for tests/update/selftest.py: the sectors themselves, so the
boot partition's own tables and folders can be torn (power_loss.py looks at whole files).

A run of the engine is recorded: every sector it writes, itself or through mtools, and every flush. Everything before the
last finished flush is on the disk. Of the sectors written after it any may be there, in any order: a prefix in order of
place (the usual one), one missing, one alone, a random half, a suffix; where a sector was written twice, either version.

Each such disk gets the next update, and that one has to finish: never a refusal, a hang or a Python error. The boot
partition is then checked by fsck.fat, a reader that is not ours.

The installer stick beside a disk d.img is d.img.x. Its places count from BESIDE on, so that one list holds the writes to
both in their order; each has its own flushes, and a cut leaves something else of each."""
import collections
import hashlib
import multiprocessing
import os
import random
import re
import shutil
import signal
import subprocess
import sys
import tempfile
from pathlib import Path

NOW = []                                             # the jobs of Cuts.each()
FAULT = re.compile("crashed|fault of the updater|not done with|Traceback")      # no refusal says that
# what fsck.fat says and our reader calls a note: nobody reads these places and no update writes them, so no cut damages
# them, but random damage does. (fsck.fat's words, a word of our note)
NOTES = ((re.compile(r"There are differences between boot sector.*?Not automatically fixing this\.", re.S), "spare copy"),
         (re.compile(r"(?:Volume label '|Label '|Label in boot sector is '|There is no label in boot sector).{0,80}?"
                     r"(?:stored in boot sector and different|no volume label in root directory|stored in root directory|"
                     r"is not valid|lowercase characters)\.?\n(?:  Auto-[^\n]*\n)*", re.S), "partition's name"),
         (re.compile(r"Dirty bit is set\..*?Automatically removing dirty bit\.", re.S), "not unmounted"))
UNKNOWN = re.compile(r"Free cluster summary uninitialized \(should be (\d+)\)\n")
CLEAN = re.compile(r": \d+ files, \d+/\d+ clusters")
LIMIT = 240                                          # seconds for one run of the engine on a disk of 150 MB
BESIDE = 1 << 40


def stick_of(img):
    return Path(f"{img}.x")


def copy(img, out):
    """A disk, with its stick if there is one"""
    shutil.copy(img, out)
    stick_of(out).unlink(missing_ok=True)
    if stick_of(img).exists():
        shutil.copy(stick_of(img), stick_of(out))
    return out


def on_stick(event):
    return next(iter(event[1] or ()), 0) >= BESIDE


AFTER = []                                       # [(the engine, the files it may write)] while a run is recorded


def _opened(event, args):
    """Audit hook: whatever else is opened for writing once the engine has begun to write"""
    if event == "open" and AFTER and AFTER[0][0].WRITING and isinstance(args[2], int) and args[2] & (os.O_WRONLY | os.O_RDWR):
        if os.path.realpath(os.fsdecode(args[0]) if isinstance(args[0], (str, bytes, os.PathLike)) else "/dev/null") not in AFTER[0][1]:
            AFTER[0][2].append(str(args[0]))


sys.addaudithook(_opened)


class Recorder:
    """The engine's writes to img, and to the stick beside it, during fn(): [(what, {place: bytes})], ("flush", None) or
    ("flush stick", None)"""
    def __init__(self, gbu, img, start, size):
        self.gbu, self.img, self.start, self.size, self.events, self.elsewhere = gbu, img, start, size, [], []

    def seen(self):
        """[(place of its first byte, the bytes)]: the disk's boot partition, the stick"""
        with open(self.img, "rb") as f:
            f.seek(self.start)
            return [(self.start, f.read(self.size))] + ([(BESIDE, stick_of(self.img).read_bytes())] if stick_of(self.img).exists() else [])

    def run(self, fn):
        gbu, me, last = self.gbu, self, [self.seen()]
        real = gbu.run, gbu.Disk.pwrite, gbu.Disk.sync_drop, gbu.Fat.sync_drop

        def note(what):
            """What was written since the last note, to either"""
            now, old = me.seen(), last[0]
            last[0], changed = now, {}
            for (start, a), (_, b) in zip(now, old):
                if a != b:
                    pages = [p for p in range(0, len(a), 4096) if a[p:p + 4096] != b[p:p + 4096]]
                    changed |= {start + o: a[o:o + 512] for p in pages for o in range(p, p + 4096, 512) if a[o:o + 512] != b[o:o + 512]}
            if changed or not what.startswith("repair stick"):
                me.events.append((what, changed))

        def run(cmd, *a, **k):
            try:
                return real[0](cmd, *a, **k)
            finally:
                if cmd[0] in ("mmd", "mdel") or cmd[0] == "mcopy" and "-o" in cmd:
                    note(f"{cmd[0]} {str(cmd[-1])[2:]}")

        def pwrite(disk, off, data):
            real[1](disk, off, data)
            if me.start <= off < me.start + me.size:
                note("repair")
            else:
                me.events.append(("slot", {off + i: bytes(data[i:i + 65536]) for i in range(0, len(data), 65536)}))

        def sync(disk):
            me.events.append(("flush", None))
            return real[2](disk)

        def sync_stick(fat):
            note("repair stick")                     # what mtools wrote is noted already: this wrote the engine itself
            me.events.append(("flush stick", None))
            return real[3](fat)
        gbu.run, gbu.Disk.pwrite, gbu.Disk.sync_drop, gbu.Fat.sync_drop = run, pwrite, sync, sync_stick
        gbu.WRITING.clear()
        AFTER.append((gbu, {os.devnull, *(os.path.realpath(x) for x in (self.img, stick_of(self.img)))}, self.elsewhere))
        try:
            return fn()
        finally:
            AFTER.clear()
            gbu.run, gbu.Disk.pwrite, gbu.Disk.sync_drop, gbu.Fat.sync_drop = real


def one_cut(pending, rng):
    """{place: bytes}: what a cut leaves of the writes since the last flush"""
    versions = {}
    for _, sectors in pending[:len(pending) if rng.random() < .5 else rng.randrange(1, len(pending) + 1)]:
        for at, b in sectors.items():
            versions.setdefault(at, []).append(b)
    page = rng.choice((512, 4096, 4096))
    pages, how = sorted({at // page for at in versions}), rng.randrange(5)
    m = rng.randrange(len(pages) + 1)
    keep = set(pages[:m] if how == 0 else pages[m:] if how == 1 else [p for p in pages if rng.random() < .5] if how == 2 else pages)
    if how > 2 and pages:
        keep = {rng.choice(pages)} if how == 3 else keep - {rng.choice(pages)}
    return {at: (v[-1] if rng.random() < .8 else rng.choice(v)) for at, v in versions.items() if at // page in keep}


def windows(events, rng, samples):
    """[(what may be lost at this moment, everything before it, [cuts])], one for each flush after a write. A flush of the
    disk leaves the stick's writes in doubt, and the other way round."""
    done, pending, out, fresh = [], [], [], False
    for what, sectors in events + [("flush", None), ("flush stick", None)]:
        if sectors is not None:
            pending.append((what, sectors))
            fresh = fresh or bool(sectors)
            continue
        if fresh:
            names = "; ".join(dict.fromkeys(n for n, _ in pending))
            # a cut inside a slot's data leaves nothing special: one is enough
            cuts = {repr(sorted((k, hash(v)) for k, v in c.items())): c
                    for c in (one_cut(pending, rng) for _ in range(1 if names == "slot" else samples))}
            out.append((names, list(done), list(cuts.values())))
        stick, fresh = what == "flush stick", False
        done += [e for e in pending if on_stick(e) == stick]
        pending = [e for e in pending if on_stick(e) != stick]
    return out


def replay(before, events, out, until=None, patch=None):
    """out: the disk before with everything that was written before the first event that matches until, then patch"""
    copy(before, out)
    with open(out, "r+b") as disk, open(stick_of(out) if stick_of(out).exists() else os.devnull, "r+b") as stick:
        def put(sectors):
            for at, b in (sectors or {}).items():
                f = stick if at >= BESIDE else disk
                f.seek(at % BESIDE)
                f.write(b)
        for what, sectors in events:
            if until is not None and re.search(until, what):
                break
            put(sectors)
        put(patch)
    return out


class Cuts:
    def __init__(self, gbu, start, size, work, jobs=0):
        self.gbu, self.start, self.size, self.work, self.failed = gbu, start, size, work, []
        self.jobs, self.here, self.sticks = jobs or min(8, os.cpu_count() or 1), work, 0

    def scratch(self):
        """A new folder for the engine; for one of the disks of after() it goes with that disk"""
        return tempfile.mkdtemp(dir=self.here)

    def esp(self, img):
        with open(img, "rb") as f:
            f.seek(self.start)
            return f.read(self.size)

    def fsck(self, img, stick=False):
        """What is wrong with the boot partition: fsck.fat's words, then our own reader's; "" when both find nothing. Ours
        first: what it refuses has nothing to be compared, and fsck.fat can take minutes over it (file data read as a folder)"""
        data, c = self.reader(img, stick)
        with tempfile.NamedTemporaryFile(dir=self.work) as f:
            f.write(data)
            f.flush()
            r = subprocess.run(["fsck.fat", "-n", f.name], capture_output=True, text=True, errors="replace", timeout=60)
        said, same, noted = r.stdout.replace(f.name, ""), True, 0
        for words, ours in NOTES:                    # both readers have to say so, or neither
            said, n = words.subn("", said)
            same, noted = same and bool(n) == (any(ours in x for x in c.notes) or ours == "not unmounted" and c.marked), noted + n
        free = UNKNOWN.search(said)                  # the format has a value for "not counted", and a cut repair leaves it
        if free and int(free[1]) == c.free and data[c.info * 512 + 488:][:4] == b"\xff" * 4:
            said = said.replace(free[0], "")
        # nothing may be left but the version and the count of files: its exit code says nothing once there is a note as well
        left = [x for x in said.splitlines() if x.strip() and not (noted and x == "Leaving filesystem unchanged.")]
        if not same or r.returncode and not noted or len(left) != 2 or not (left[0].startswith("fsck.fat ") and CLEAN.fullmatch(left[1])):
            return "fsck.fat: " + " ".join((said if same else r.stdout).split())[-300:] + "; ".join(c.notes)
        return "; ".join(c.problems) or ("still marked as not clean" if c.marked else "")

    def reader(self, img, stick=False):
        """(the boot partition's bytes, what our own reader finds in them)"""
        data = stick_of(img).read_bytes() if stick else self.esp(img)
        return data, self.gbu.FatCheck(lambda o, n: data[o:o + n], len(data), "the boot partition", **({"stick": True} if stick else {}))

    def torn(self, img, stick=False):
        """Ours is asked first here as well: fsck.fat can take its whole minute over a disk where ours has found something"""
        try:
            return bool(self.reader(img, stick)[1].problems or self.fsck(img, stick))
        except (self.gbu.Refuse, subprocess.TimeoutExpired):
            return True

    def after(self, make, then, good):
        """One disk, made by make(path), and what then(path) -> (finished, why not) does with it: (torn before: the disk, the
        stick), "finished", "refused" or "failed", why. good(path): what is wrong with the result, or "". A refusal says that nothing was
        written, and nothing was; anything that is no plain refusal is a failure."""
        self.here = Path(tempfile.mkdtemp(dir=self.work))
        img = self.here / "d.img"
        signal.signal(signal.SIGALRM, _late)
        signal.alarm(LIMIT)
        try:
            make(img)
            both = [img] + [stick_of(img)] * stick_of(img).exists()
            torn, was = [self.torn(img, x != img) for x in both], [hashlib.sha256(x.read_bytes()).digest() for x in both]
            done, why = then(img)
            if done:
                wrong = "; ".join(filter(None, (self.fsck(img, x != img) for x in both))) or good(img)
                return torn, "failed" if wrong else "finished", wrong
            if [hashlib.sha256(x.read_bytes()).digest() for x in both] != was:
                return torn, "failed", "refused, but the disk is not as it was: " + why
            return torn, "failed" if FAULT.search(why) else "refused", why
        except Exception as e:                       # noqa: BLE001: every one is a failure of the test
            return [True], "failed", f"{type(e).__name__}: {e}"
        finally:
            signal.alarm(0)
            shutil.rmtree(self.here, True)
            self.here = self.work

    def each(self, jobs):
        """after() for each (make, then, good), several at a time; the workers are forked and find the list in NOW"""
        global NOW
        NOW = [(self, *j) for j in jobs]
        with multiprocessing.get_context("fork").Pool(self.jobs, maxtasksperchild=8) as pool:
            yield from pool.imap(_one, range(len(NOW)))

    def check(self, name, before, events, then, good, samples, seed=1, only=""):
        """Every cut of a recorded run on the disk before, each followed by the next update, which has to finish.
        How many cuts, how many tore the disk's boot partition; self.sticks: how many the stick's"""
        n = torn = self.sticks = 0
        for k, (what, base, cuts) in enumerate(windows(events, random.Random(seed), samples)):
            if not re.search(only, what):
                continue
            disk = replay(before, base, self.work / f"cut-{k}.img")
            for i, (bad, result, why) in enumerate(self.each([(lambda out, c=c: replay(disk, [], out, patch=c), then, good) for c in cuts])):
                n, torn, self.sticks = n + 1, torn + bad[0], self.sticks + any(bad[1:])
                if result != "finished":
                    self.failed.append(f"{name}, cut {k}.{i} ({what[:80]}): {result}: {why}")
            disk.unlink()
            stick_of(disk).unlink(missing_ok=True)
        return n, torn

    def random(self, name, before, damage, then, good, cases, seed, stick=False):
        """Random damage of the disk's boot partition, or of its stick's, then the next update: {"finished": n, "refused": n, "failed": n}"""
        rng, data, start = random.Random(seed), stick_of(before).read_bytes() if stick else self.esp(before), BESIDE if stick else self.start
        harm = []
        for _ in range(cases):                       # only the pages that are not the same: a whole partition for each is too much
            what, bad = damage(data, rng)
            harm.append((what, {start + p: bad[p:p + 4096] for p in range(0, len(data), 4096) if bad[p:p + 4096] != data[p:p + 4096]}))
        jobs = [(lambda out, b=b: replay(before, [], out, patch=b), then, good) for _, b in harm]
        seen, self.refusals = collections.Counter(), collections.Counter()
        for i, (_, result, why) in enumerate(self.each(jobs)):
            seen[result] += 1
            if result == "failed":
                self.failed.append(f"{name}, case {i} of seed {seed} ({harm[i][0]}): {why}")
            if result == "refused":
                self.refusals[why] += 1
        return seen


def _late(*_):
    raise TimeoutError(f"not done after {LIMIT} s")


def _one(i):
    me, *job = NOW[i]
    return me.after(*job)

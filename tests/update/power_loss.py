"""What a power loss would leave of a disk while install/gbos-update.py changes it, for tests/update/selftest.py.

Only what the engine has flushed (Disk.sync_drop) is surely on the disk; anything written or deleted since may be there,
not be there, or be damaged. The ledger keeps the boot partition's files as of the last flush, and the names changed
since. Before every change it checks what the disk would be left with:

- something still starts: an entry, its kernel and its initrd, none of them changed since the last flush. Without one, the
  state file must be there, so that a rerun can finish the update, and the engine must know it (WINDOW);
- the state file (or the next one, while it is replaced) is there from the first change to the last, and goes only when the new slot starts by default and
  everything else is on the disk;
- the running version's boot files go only when the new slot starts by default on the disk, or when the engine knows that
  nothing starts meanwhile (WINDOW);
- an entry is written only when everything it starts is on the disk;
- after a file was removed nothing is written before that is on the disk: its place may be used again, and a cut could
  bring back a folder entry that leads there;
- of the two progress files only one changes between two flushes, and loader.conf changes alone: it says what starts;
- a file that holds the right content already is not written again (that deletes it first);
- slot partitions are written only when no entry starts that slot;
- what is read back comes from the disk, not from the cache; nothing is left unflushed at the end.

Not modelled: a FAT whose own tables are torn, and the installer stick's boot partition."""
import os
import subprocess


class PowerLoss(BaseException):
    """Ends a run of the engine like a power loss: none of its own error handling runs."""


class Ledger:
    def __init__(self, gbu, image):
        self.gbu, self.image, self.wrong = gbu, image, []
        disk = gbu.Disk(str(image))
        self.esp = gbu.gpt_read(disk)[gbu.ESP]
        self.spec = f"{image}@@{self.esp['start']}"
        fat = gbu.Fat(self.spec, None)
        names = self.mtools("mdir", "-/", "-b", "-i", self.spec, "::/").decode().splitlines()
        self.live = {n.strip()[2:]: fat.read(n.strip()[2:]) for n in names if n.strip() and not n.strip().endswith("/")}
        self.durable, self.touched, self.dirty = dict(self.live), set(), []
        self.saved, self.flushes, self.updating, self.removed = self.esp_bytes(), 0, False, ""
        self.running = self.default_slot(self.durable)
        if gbu.STATE in self.durable:                # a rerun: the state file names the slot being written
            self.running = {"a": "b", "b": "a"}[self.durable[gbu.STATE].decode().split("\n", 1)[0].split()[1]]
        self.running_files = {x for n in self.entries(self.durable) if self.slot(self.durable, n) == self.running
                              for x in self.needs(self.durable, n) - {n}}

    @staticmethod
    def mtools(*cmd):
        return subprocess.run(cmd, check=True, capture_output=True, env=dict(os.environ, MTOOLS_SKIP_CHECK="1")).stdout

    def esp_bytes(self):
        with open(self.image, "rb") as f:
            f.seek(self.esp["start"])
            return f.read(self.esp["len"])

    # ---- what a menu starts

    def slot(self, files, entry):
        """The slot a boot entry starts, or None when a file is missing or it is no entry."""
        try:
            e = self.gbu.entry_parse(files[entry].decode())
            files[e["linux"]]
            _, bc = self.gbu.split_initrd(files[e["initrd"][-1]])
            return self.gbu.bc_get(bc, "androidboot.slot_suffix").lstrip("_")
        except (KeyError, self.gbu.Refuse):
            return None

    def entries(self, files):
        return [p for p in files if p.startswith("/loader/entries/") and p.endswith(".conf")]

    def needs(self, files, entry):
        e = self.gbu.entry_parse(files[entry].decode())
        return {entry, e["linux"], *e["initrd"]}

    def default_slot(self, files):
        for line in files.get("/loader/loader.conf", b"").decode().splitlines():
            if line.startswith("default "):
                return self.slot(files, "/loader/entries/" + line.split()[1])
        return None

    # ---- the checks

    def bad(self, what):
        if what not in self.wrong:
            self.wrong.append(what)

    def before_esp(self, path, data):
        """path is about to be written (data) or deleted (None)."""
        gbu, state = self.gbu, self.gbu.STATE
        safe = any(x in self.durable and x not in self.touched | {path} for x in (state, gbu.STATE_NEW))
        if data is None:
            self.removed = path
        elif self.removed:
            self.bad(f"{path} is written while the removal of {self.removed} is not on the disk")
        for a, others in ((state, {gbu.STATE_NEW}), (gbu.STATE_NEW, {state}), ("/loader/loader.conf", self.touched - {"/loader/loader.conf"})):
            if path == a and others & self.touched:
                self.bad(f"{path} changes while {', '.join(sorted(others & self.touched))} is not on the disk")
        if path != "/loader/loader.conf" and "/loader/loader.conf" in self.touched:
            self.bad(f"{path} changes while loader.conf is not on the disk")
        if self.updating and path not in (state, gbu.STATE_NEW) and not safe:
            self.bad(f"{path} changes while the state file is not on the disk")
        switched = self.default_slot({p: d for p, d in self.durable.items() if p not in self.touched}) not in (None, self.running)
        if data is None and path in self.running_files and not switched and not gbu.WINDOW:
            self.bad(f"{path} of the running version goes before the new slot starts by default on the disk")
        if path in (state, gbu.STATE_NEW) and data is None and not safe:
            if not switched:
                self.bad("the state file goes before the new slot starts by default on the disk")
            if self.touched:                         # nothing repairs it once the state file is gone
                self.bad(f"the state file goes while {', '.join(sorted(self.touched))} is not on the disk")
        if data is not None and path.startswith("/loader/entries/"):
            e = gbu.entry_parse(data.decode())
            for x in (e["linux"], *e["initrd"]):
                if x not in self.durable or x in self.touched:
                    self.bad(f"{path} is written while {x} is not on the disk")
            if self.dirty:
                self.bad(f"{path} is written while partitions are not on the disk")
        self.touched.add(path)
        good = [n for n in self.entries(self.durable) if self.slot(self.durable, n) and not self.needs(self.durable, n) & self.touched]
        if not good and not (gbu.WINDOW and safe):
            self.bad(f"nothing starts if the power goes while {path} is {'deleted' if data is None else 'written'}")

    def before_partition(self, off, n):
        if self.esp["start"] <= off < self.esp["start"] + self.esp["len"]:
            return                                   # the repair of a damaged boot partition: cuts.py
        for name in self.entries(self.durable):
            if self.slot(self.durable, name) not in (None, self.running):
                self.bad(f"slot partitions change while {name} on the disk starts that slot")
        if self.gbu.STATE not in self.durable or self.gbu.STATE in self.touched:
            self.bad("slot partitions change while the state file is not on the disk")
        self.dirty.append((off, off + n))

    def before_read(self, off, n):
        if any(off < b and off + n > a for a, b in self.dirty):
            self.bad("a partition is read back before it is on the disk")

    def flush(self, power_off, gone):
        """The engine flushes. power_off: the power goes just before this flush, when it is the one with that number (only
        flushes after a change of the boot partition count). Then the disk holds what it held after the last flush;
        gone: without the files that were changed since."""
        if self.touched:
            self.flushes += 1
            if self.flushes == power_off:
                with open(self.image, "r+b") as f:
                    f.seek(self.esp["start"])
                    f.write(self.saved)
                for path in sorted(self.touched & set(self.durable)) if gone else ():
                    self.mtools("mdel", "-i", self.spec, "::" + path)
                raise PowerLoss
        self.durable, self.touched, self.dirty, self.saved, self.removed = dict(self.live), set(), [], self.esp_bytes(), ""

    # ---- one run of the engine

    def run(self, argv, power_off=0, gone=False):
        """gbu.main(argv), or argv() for another user of the engine, with every change checked first. Returns the exit code,
        or None when the power went (see flush)."""
        gbu, me = self.gbu, self
        fat, disk = gbu.Fat, gbu.Disk
        old = fat.replace, fat.delete, disk.pwrite, disk.pread, disk.sync_drop
        mine = lambda f: f.spec.endswith("@@" + me.spec.rpartition("@@")[2])

        def write(f, path, data):
            if mine(f):
                if me.live.get(path) == bytes(data):
                    me.bad(f"{path} is written again although it is right")
                me.before_esp(path, data)
                me.live[path] = bytes(data)
            old[0](f, path, data)

        def delete(f, path):
            if mine(f) and path in me.live:
                me.before_esp(path, None)
                del me.live[path]
            old[1](f, path)

        def pwrite(d, off, data):
            me.before_partition(off, len(data))
            old[2](d, off, data)

        def pread(d, off, n):
            me.before_read(off, n)
            return old[3](d, off, n)

        def sync_drop(d):
            old[4](d)
            me.flush(power_off, gone)

        self.updating = callable(argv) or argv[0] == "apply"
        for flags in (gbu.WRITING, gbu.WINDOW, gbu.STICK):
            flags.clear()
        fat.replace, fat.delete, disk.pwrite, disk.pread, disk.sync_drop = write, delete, pwrite, pread, sync_drop
        try:
            rc = argv() if callable(argv) else gbu.main([str(a) for a in argv])
        except PowerLoss:
            return None
        finally:
            fat.replace, fat.delete, disk.pwrite, disk.pread, disk.sync_drop = old
            for flags in (gbu.WRITING, gbu.WINDOW, gbu.STICK):
                flags.clear()
        if rc == 0 and (self.touched or self.dirty):
            self.bad("changes are not on the disk at the end")
        if rc == 0 and self.default_slot(self.durable) in (None, self.running):
            self.bad("the other slot does not start by default at the end")
        return rc

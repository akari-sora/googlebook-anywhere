#!/usr/bin/env python3
"""Mutation check for the update engine's guards: each mutation reverts one guard of install/gbos-update.py (or, for the
uf- ones, of install() in install/gbos_update_file.py) in a temp copy - never in place - and runs
tests/update/selftest.py against the copy (GBOS_UPDATE_ENGINE or GBOS_UPDATE_FILE; the ue- ones change the engine and run
only the update-file section). A mutation that
leaves the self-test green is a failure of this check, and so is one that does not compile (STALE: the list is out
of date) or turns it red without a single failed check (NO-FAIL: a crash proves nothing).

usage: tests/update/mutate.py [-j N|auto] [--part K/N] [ID ...]      (default: all mutations, 3 in parallel)
Needs what selftest.py needs. Each run makes its own synthetic disks (up to 5 GB) under $TMPDIR.
--part K/N: only every Nth mutation, from the Kth on, so that N machines share the list.
-j auto: as many at once as $TMPDIR has room for (5 GiB each), at most 4 and at most the CPU count.

Not here: checks that only fire when the writing code itself is wrong (the read-back of every written range, the
running slot's extents after the LP metadata write, the repair writing one file table at a time: it matters only when a cut
garbles a sector, the stick's menu after stick_prepare/stick_menu), and the
/sys/dev/block realpath check, which needs a block device.

pl-...: what a power loss leaves (the self-test's power-loss section). Every flush in apply(), rollback() and what they
write with is taken away once; the list is made from the engine's source, so a new flush is tested as well.
ow-...: entries and files that somebody else made. fo-...: the menu's folder grows. Each has its own part of the self-test's cuts section.
fc-...: the reader of a damaged boot partition (fat-check-test.py). cu-...: which slot is in use, and the repair (the
self-test's cuts section).
"""
import os, re, shutil, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENGINE = HERE.parent.parent / "install" / "gbos-update.py"
UPDATE_FILE = HERE.parent.parent / "install" / "gbos_update_file.py"     # mutations whose ID starts with uf-

# (id, review finding, [(original text, mutated text), ...])
MUTATIONS = [
    ("removed-target-entries", "Opus I2 M5",
     [('''        if s != c:                                   # the old previous version (slot t) or broken entries
            inst.fat.delete("/loader/entries/" + n)''', '''        if False:
            inst.fat.delete("/loader/entries/" + n)''')]),
    ("rollback-while-resuming", "Opus I2 M7",
     [('''    if inst.resume:
        raise Refuse("an update stopped halfway; finish it first (run the update again)")''', "")]),
    ("stick-room", "Opus I2 M8",
     [("        if not stick_needs(sb, bf, t, copy):", "        if False:")]),
    ("new-dynamic-partition", "Opus I2 M14",
     [('''            raise Refuse(f"the release has a new dynamic partition {b}; this release needs a fresh install")''',
       "            pass")]),
    ("slot-group-size", "Opus I2 M15",
     [("    if sum(sizes.values()) > inst.lp.group_max[gi] and inst.lp.group_max[gi]:", "    if False:")]),
    ("stick-prepare-skipped", "Opus I1",
     [("        stick_prepare(sb, t, c, stick_src, copy)", "        pass")]),
    ("stick-cur-not-reset", "Opus I1 (case B)",
     [('''    sb.write("/loader/entries/gbos-nvme.conf", entry_text("Googlebook (internal disk)", linux, initrd, src["options"]).encode())''',
       "")]),
    ("stick-copy-before-disk", "stale stick copy",
     [('''    for n in (inst.first_default, PREV + inst.first_default):     # the second one when the first starts slot t already, or is lost
        if inst.slot_of.get(n) == c:
            return inst.entries[n], False
    ents = stick_entries(sb)
    for n in ("gbos-nvme.conf", "gbos-nvme-prev.conf"):
        e, s = ents.get(n, (None, None))
        if e is not None and s == c:
            return e, True''', '''    ents = stick_entries(sb)
    for n in ("gbos-nvme.conf", "gbos-nvme-prev.conf"):
        e, s = ents.get(n, (None, None))
        if e is not None and s == c:
            return e, True
    for n in (inst.first_default, PREV + inst.first_default):
        if inst.slot_of.get(n) == c:
            return inst.entries[n], False''')]),
    ("old-files-first", "Grok I2 / Opus m2",
     [('''        if not bf["new_first"]:\n            # the ESP cannot''', "        if True:\n            # the ESP cannot")]),
    ("window-not-reported", "Grok I2",
     [("            WINDOW.append(sb is not None)", "            pass")]),
    ("no-room-refusal", "v0.2 update path",
     [('''    if not bf["fits"] and (bf["prev"] or bf["running"]) and not without_fallback and sb is None:''', "    if False:")]),
    ("shared-kernel-deleted", "v0.2 integration",
     [('''    old_files = [x for x in bf["keep"] if x not in bf["files"] and x not in new_refs]''',
       '''    old_files = [x for x in bf["keep"] if x not in bf["files"]]''')]),
    ("stale-entry-kept", "v0.2 plain entry",
     [('''    for n in bf["stale"]:
        inst.fat.delete("/loader/entries/" + n)''', "")]),
    ("fat-size-field", "Opus m3",
     [("    if total * bps > length:", "    if False:")]),
    ("confirmed-bytes", "Opus m1",
     [("        if nbytes is not None and self.size != int(nbytes):", "        if False:")]),
    ("rollback-build-change", "Opus m4",
     [("    if pb != inst.build and not allow_build_change:", "    if False:")]),
    ("rollback-stick-ignored", "Opus m4",
     [("    sb = Stick(stick_boot, tmp) if stick_boot else None\n    if sb is not None:\n        stick_stop(sb, update=False)\n", "    sb = None\n")]),
    ("rollback-stick-content", "stale stick copy",
     [('''        if [sb.read(x) for x in [se["linux"], *se["initrd"]]] != [inst.fat.read(x) for x in [de["linux"], *de["initrd"]]]:''',
       "        if False:")]),
    ("window-cleared-early", "round 2 N1 / Grok n1",
     [('''        inst.fat.write(x, data)
    step(f"bootfiles: boot files of slot {t} written and read back")''', '''        inst.fat.write(x, data)
    WINDOW.clear()
    step(f"bootfiles: boot files of slot {t} written and read back")''')]),
    ("rerun-window-not-set", "round 2 N1",
     [('    if inst.resume and not whole and not any(s == c and inst.fat.exists(inst.entries[n]["linux"]) for n, s in inst.slot_of.items()):', "    if False:")]),
    ("stick-copy-from-stick", "round 2 N3 X1",
     [('''    ents = stick_entries(sb)
    for n in ("gbos-nvme.conf", "gbos-nvme-prev.conf"):
        e, s = ents.get(n, (None, None))
        if e is not None and s == c:
            return e, True
    raise Refuse(f"the boot files of the version''', '''    raise Refuse(f"the boot files of the version''')]),
    ("stick-fat-size", "round 2 N3 X5",
     [('''        fat_fits(b, length, what)''', "        pass")]),
    ("rollback-stick-slots", "round 2 N3 X3",
     [('''        raise Refuse("the installer stick's internal-disk entries do not match this disk's menu")''', "        pass")]),
    ("rollback-stick-kernel", "round 2 N4",
     [('''        if [sb.read(x) for x in [se["linux"], *se["initrd"]]] != [inst.fat.read(x) for x in [de["linux"], *de["initrd"]]]:''',
       '''        if [sb.read(x) for x in se["initrd"]] != [inst.fat.read(x) for x in de["initrd"]]:''')]),
    ("write-guard", "v0.1 write guard",
     [("            if off < b and off + len(data) > a:", "            if False:")]),
    ("uf-check-before-write", "signed update file",
     [("""        for _ in update.chunks(*key, slot=slots.get(key)):
            pass""", "        pass")]),
    ("uf-older-release", "signed update file",
     [("    check_installed(m, inst.model, inst.build, installed_release(inst, eng))", "")]),
    ("uf-one-entry-decides", "signed update file",
     [("    if len(found) != 1:\n", "    if not found:\n")]),
    ("uf-wrong-slot", "signed update file",
     [('            p = inst.gpt[f"{name}_{inst.current}"]', '            p = inst.gpt[f"{name}_{inst.target}"]')]),
    ("uf-own-metadata", "signed update file",
     [("""    if lengths != {k: i["len"] for k, i in m.items.items() if k[0] in ("head", "dyn", "phys")}:""", "    if False:")]),
    ("uf-content-build", "signed update file",
     [("    if (rel.model, rel.build, release_in(rel.bc, eng)) != (m.model, m.build, m.release):", "    if rel.model != m.model or release_in(rel.bc, eng) != m.release:")]),
    ("uf-content-release", "signed update file",
     [("    if (rel.model, rel.build, release_in(rel.bc, eng)) != (m.model, m.build, m.release):", "    if (rel.model, rel.build) != (m.model, m.build):")]),
    ("ue-write-guard-not-set", "signed update file",
     [("    disk.guard(guard_ranges(inst))\n", "")]),
    ("ue-write-guard-running-slot", "signed update file",
     [("""        if not q["name"].endswith("_" + inst.target):
            out += [(inst.super["start"] + a""", """        if False:
            out += [(inst.super["start"] + a""")]),
    ("ue-updater-entry-deleted", "signed update file",
     [("            if name == UPDATER:  ", "            if False:  ")]),
    ("ue-updater-files-dropped", "signed update file",
     [("keep=sorted(keep_files - inst.reserved),", "keep=sorted(keep_files),")]),
    ("ue-updater-files-overwritten", "signed update file",
     [("    if inst.reserved & set(files):", "    if False:")]),
    ("uf-read-only-disk", "signed update file",
     [("    if not disk.write:", "    if False:")]),
    ("ue-only-previous-left", "signed update file",
     [("""    if not bf["fits"] and (bf["prev"] or bf["running"]) and""", """    if not bf["fits"] and bf["prev"] and""")]),
    ("ue-image-files-left", "signed update file",
     [("    drop_files |= left_over(inst, rel) | {", "    drop_files |= {")]),
    ("ue-mode-unchecked", "signed update file",
     [("""LIFT in e["options"].split() else "nvme") != mode:""", """LIFT in e["options"].split() else "nvme") is None:""")]),
    ("uf-flush-before-state-goes", "signed update file",
     [("""{ident}\\n".encode())
    disk.sync_drop()
""", """{ident}\\n".encode())
""")]),
    ("ue-late-stop-ignored", "signed update file",
     [("    if not inst.resume or inst.target not in menu.values():", "    if True:")]),
    ("uf-other-file-in-half-menu", "signed update file",
     [("""            if phase == "part":""", "            if False:")]),
    ("ue-half-menu-counts-as-whole", "signed update file",
     [(""" and set(menu.values()) == {inst.target} else "part\"""", """ else "part\"""")]),
    ("ue-finish-without-looking", "signed update file",
     [("        if size != have or any(new(", "        if size != have or False and any(new("), ("            if disk.pread(at, len(b)) != b:\n                return", "            if False:\n                return")]),
    ("cu-stick-refused", "the installer stick", [("        steps = (c.repair() if", "        if c.problems:\n            raise Refuse(c.problems[0])\n        steps = (c.repair() if")]),
    ("cu-stick-not-repaired", "the installer stick", [("        if self.repair:\n            self.repair.begin(self.write_sectors", "        if False:\n            self.repair.begin(self.write_sectors")]),
    ("cu-stick-mark-stays", "the installer stick", [("([c.left_clean()] if c.problems or c.marked else [])", "[]")]),
    ("cu-stick-half-copy", "the installer stick", [("""lstrip("_") if sb.exists(e["linux"]) else None)""", """lstrip("_"))""")]),
    ("cu-windows-lines", "entries", [("""text.replace("\\r\\n", "\\n"), {"initrd": []}""", """text, {"initrd": []}""")]),
    ("fc-stick-rules", "the installer stick", [("(STICK_OURS, STICK_FOLDERS) if stick else (OURS, OUR_FOLDERS)", "(OURS, OUR_FOLDERS)")]),
    ("fc-stick-any-name", "the installer stick", [("""(item["named"] or self.stick or not OUR""", """(item["named"] or not OUR""")]),
    ("fc-need-letters", "what has to be there", [("            if path.lower() not in there:", "            if path not in self.files:")]),
    ("cu-other-options", "the installer stick", [("    for n in (inst.first_default, PREV + inst.first_default):", "    for n in (inst.first_default,):")]),
    ("cu-way-out", "the installer stick", [('"--without-fallback. `lsblk', '". `lsblk')]),
    ("cu-way-out-rdev", "the installer stick", [("apply DISK --rdev MAJ:MIN --image", "apply DISK --image")]),
    ("stick-room-later", "the installer stick", [("    return min(free, free + reclaim", "    return min(free + reclaim, free + reclaim")]),
    ("cu-stick-room-half", "the installer stick", [("rup(len(d)) - rup(len(old)) if", "rup(len(d)) if")]),
    ("cu-no-room", "entries", [("        if not WRITING and getattr(e, \"errno\", None) in", "        if False and getattr(e, \"errno\", None) in")]),
    ("cu-name-not-ascii", "entries", [('pass_fds=self.pass_fds, limit=FAT_LIMIT).decode(errors="replace")', "pass_fds=self.pass_fds, limit=FAT_LIMIT).decode()")]),
    ("cu-default-pattern", "entries", [(" if n and {n, PREV + n} & {*self.slot_of}), ENTRIES[0])", " if n), ENTRIES[0])")]),
    ("cu-default-from-disk", "the installer stick", [("    if whole and not inst.progress: ", "    if False: ")]),
    ("cu-default-forgotten", "the installer stick", [("(n for n in (None if done else told, self.default, told) if n", "(n for n in (self.default,) if n")]),
    ("cu-drop-unsaid", "what a repair drops", [("        self.problems += [f\"{self.shown(p)}: {why}. It would be dropped\"", "        self.problems += [f\"{why}\"")]),
    ("cu-lost-progress", "after a stop",
     [("    if not inst.resume and (inst.torn or inst.progress_damaged):\n        was", "    if False:\n        was")]),
    ("uf-avb-key", "signed update file",
     [("    if update.key == inst.key:", "    if False:")]),
    ("uf-mode-guessed", "signed update file",
     [("    if len(found) != 1 or None in found:", "    if not found:")]),
    ("uf-second-read-unchecked", "signed update file",
     [("            return update.chunk(*key, i, slot=slots.get(key))", """            n, _, source, _ = update.manifest.items[key]["chunks"][i]
            return slots[key](i * CHUNK, n) if source == "slot" else update.chunk(*key, i)""")]),
    ("uf-refuse-while-writing", "signed update file",
     [("            raise eng.Refuse(str(e)) from e", "            raise")]),
    ("pl-right-file-replaced", "power loss",
     [("            if self.exists(path) and self.read(path) == data:\n                return\n", "            pass\n")]),
    ("cu-rerun-window", "power loss",
     [('    if inst.resume and not whole and not any(s == c and inst.fat.exists(inst.entries[n]["linux"]) for n, s in inst.slot_of.items()):',
       "    if inst.resume and inst.slot_of.get(inst.default) is None:")]),
    ("pl-window-cleared-early", "power loss",
     [("            WINDOW.append(sb is not None)\n            for x in old_files:", "            for x in old_files:")]),
    # fc-: the reader and the repair it works out (fat-check-test.py)
    ("fc-size-unchecked", "chain length", [("want in (None, len(out))", "True")]),
    ("fc-end-unchecked", "chain end", [("return out, bool(out) and c >= FAT_END and", "return out, bool(out) and")]),
    ("fc-always-fat-1", "which table counts", [("return (a if a_ok else b), True, False", "return a, True, False")]),
    ("fc-both-differ", "which table counts", [("            elif self.bytes_of(ways[0]) != self.bytes_of(ways[1]):", "            elif False:")]),
    ("fc-free-way", "which table counts", [("            if len(free) == 1:", "            if False:")]),
    ("fc-folder-way", "which table counts", [("                return x, ok, False", "                return a, a_ok, False")]),
    ("fc-shared-cluster", "claims", [("            if len(claim) > 1:", "            if False:")]),
    ("fc-sure-loses", "claims", [("if e is not None and sure != [e]:", "if e is not None:")]),
    ("fc-not-ours", "what may be dropped", [("        if not self.ours.fullmatch(path) and (", "        if False and (")]),
    ("fc-long-name-sum", "names", [("p[13] == sums and p[12] == 0", "p[12] == 0")]),
    ("fc-name-twice", "names", [("""            if e["name"].lower() in names:""", "            if False:")]),
    ("fc-label", "names", [(" or label or any(d[20:22] + d[26:])):", " or label):")]),
    ("fc-loose-parts", "names", [("            self.erase += loose\n", "")]),
    ("fc-old-tail", "folders", [("            self.tails += tail\n", "")]),
    ("fc-hole-parts", "holes", [("        if loose or tail:\n            self.holes", "        if tail:\n            self.holes")]),
    ("fc-hole-tail", "holes", [("        if loose or tail:\n            self.holes", "        if loose:\n            self.holes")]),
    ("fc-hole-short", "holes", [("""        if not item["named"]:\n            self.holes""", "        if False:\n            self.holes")]),
    ("fc-hole-half", "holes", [("""                    self.holes.add(e["path"])\n""", "")]),
    ("fc-hole-name", "holes", [("""            if not KNOWN.fullmatch(e["path"]):""", "            if False:")]),
    ("fc-dots", "folders", [("""!= [".", ".."] or head[0]["first"]""", """!= [".", ".."] and head[0]["first"]""")]),
    ("fc-free-count", "free space", [("said not in (self.free, 0xFFFFFFFF)", "False")]),
    ("fc-free-count-stays", "free space", [("*tables, self._space(self.free)]", "*tables]")]),
    ("fc-tables-equal", "tables", [("have[0] != have[1] or self.raw[0][2:] != self.raw[1][2:]", "False")]),
    ("fc-no-mark", "repair", [("        return [mark | self._space(0xFFFFFFFF), ", "        return [self._space(0xFFFFFFFF), ")]),
    ("fc-mark-unseen", "repair", [("self.marked = any(f[1] & FAT_CLEAN != FAT_CLEAN for f in self.fats)", "self.marked = False")]),
    ("fc-name-latin", "names as mtools reads them", [('.decode("cp850") for b, small', '.decode("latin1") for b, small')]),
    ("fc-note-name", "remarks", [("        if self.label != (b[71:82] if b[66] == 0x29 else b\"NO NAME    \"):\n", "        if False:\n")]),
    ("fc-long-name-kind", "names as the others read them", [("all(p[11] == 0x0F and p[13] == sums", "all(p[13] == sums")]),
    ("fc-note-spare", "remarks", [("        if copy != b:\n", "        if False:\n")]),
    ("fc-note-unmounted", "remarks", [("        if b[65] & 1: ", "        if False: ")]),
    ("fc-layout-spare", "the boot sector", [("            if layout or not self.problems:\n", "            if True:\n")]),
    ("fc-need", "what has to be there", [("            if path.lower() not in there:\n                raise", "            if False:\n                raise")]),
    # cu-: which slot is in use, and the repair on the disk (the self-test's cuts section)
    ("cu-torn-trusted", "slot in use", [("if done or damaged or self.lost_default or self.torn:", "if done or damaged or self.lost_default:")]),
    ("cu-damaged-trusted", "slot in use", [("if done or damaged or self.lost_default or self.torn:", "if done or self.lost_default or self.torn:")]),
    ("cu-mark-ignored", "slot in use", [("self.torn = bool(check.problems or check.marked)", "self.torn = bool(check.problems)")]),
    ("cu-next-progress-ignored", "progress file", [("for name in (STATE, STATE_NEW):              #", "for name in (STATE,):              #")]),
    ("cu-progress-sum", "progress file", [("        if text != body + f\"check", "        if False and text != body + f\"check")]),
    ("cu-progress-lines", "progress file", [("""if [l[0] for l in lines] != [*fields, ""] or""", """if set(fields) - set(kv) or""")]),
    ("cu-progress-build", "progress file", [(""" and build_id(kv["fingerprint"]) == int(kv["build"]) else {}""", " else {}")]),
    ("cu-replaced-at-once", "progress file", [("        if self.fat.exists(STATE) and self.fat.read(STATE) != data:", "        if False:")]),
    ("cu-stopped-not-proved", "after a stop", [(" == inst.target and not inst.unproved(inst.target):", " == inst.target:")]),
    ("cu-stopped-forgotten", "after a stop", [("        return Installed(inst.disk, tmp, done=True), False, inst", "        return inst, False, None")]),
    ("cu-whole-not-compared", "after a stop", [("        if not differs(inst, rel, boot_files(inst, rel, mode, tmp)):", "        if True:")]),
    ("cu-mark-at-the-end", "repair", [("        self.settle()                                # an update that is only finished writes no progress file\n", "")]),
    ("cu-unused-slot", "ran last", [("(not any(raw) or avb_unused(raw)) and slot", "not any(raw) and slot")]),
    ("cu-unused-slot-empty", "ran last", [("(not any(raw) or avb_unused(raw)) and slot", "avb_unused(raw) and slot")]),
    ("cu-unused-slot-damaged", "ran last", [("    return own == raw[256 + at:256 + at + size] and \"system\"", "    return \"system\"")]),
    ("cu-unused-slot-system", "ran last", [(" and \"system\" not in avb_hashes(raw)", "")]),
    ("cu-ran-last-036", "ran last", [("                if \"ran\" not in self.progress:", "                if False:")]),
    ("cu-ran-last-036-damaged", "ran last", [("                if \"ran\" not in self.progress:", "                if self.progress and \"ran\" not in self.progress:")]),
    ("cu-ran-last-036-lost", "ran last", [("if self.fat.exists(initrd) or self.lost(initrd) else 0)", "if self.fat.exists(initrd) else 0)")]),
    ("cu-ran-last", "ran last", [("    if ran is not None and rel.build < ran:", "    if False:")]),
    ("cu-ran-last-what-to-do", "ran last", [(" Finish that one first: run the same update again\"", "\"")]),
    ("cu-ran-last-what-to-do-later", "ran last", [("if inst.progress or inst.progress_damaged else \"\"))", "if False else \"\"))")]),
    ("cu-ran-last-what-to-do-always", "ran last", [("if inst.progress or inst.progress_damaged else \"\"))", "if True else \"\"))")]),
    ("cu-ran-last-switch", "ran last", [("    if ran is not None and rel.build < ran:", "    if ran is not None and rel.build < ran and not ANY_BUILD:")]),
    ("cu-ran-last-unknown", "ran last", [("    if ran is None and not ANY_BUILD:", "    if False:")]),
    ("cu-ran-last-no-way-out", "ran last", [("    if ran is None and not ANY_BUILD:", "    if ran is None:")]),
    ("cu-ran-last-progress", "ran last", [("""(("to", "updating"), ("build", "from"))""", """(("build", "from"),)""")]),
    ("cu-ran-last-record", "ran last", [("        for read in (lambda: self.recorded(slot), lambda: avb", "        for read in (lambda: avb")]),
    ("cu-ran-last-record-sum", "ran last", [("""        if build != f"google build""", """        if False and build != f"google build""")]),
    ("cu-ran-last-vbmeta", "ran last", [("        for read in (lambda: self.recorded(slot), lambda: avb_build(raw), *", "        for read in (lambda: self.recorded(slot), *")]),
    ("cu-ran-last-ramdisk", "ran last", [("*(lambda e=e: slot_build(self.fat, e) for e in entries)):", "):")]),
    ("cu-ran-last-empty", "ran last", [("else 0 if (not any(raw) or avb_unused(raw)) and slot not in map(self.named, self.entries) else None", "else None")]),
    ("cu-ran-last-menu-names-it", "ran last", [("else 0 if (not any(raw) or avb_unused(raw)) and slot not in map(self.named, self.entries) else None", "else 0 if (not any(raw) or avb_unused(raw)) and not entries else None")]),
    ("cu-ran-last-old-progress", "ran last", [("max(self.build, self.build_in(self.current) or 0, new, told)", "max(self.build, new, told)")]),
    ("cu-ran-last-on-the-stick", "ran last", [("max(self.build, self.build_in(self.current) or 0, new, told)", "max(self.build, self.build_in(self.current) or 0, told)")]),
    ("cu-ran-last-record-lost", "ran last", [("if self.fat.exists(record) or self.lost(record) else 0", "if self.fat.exists(record) else 0")]),
    ("cu-ran-last-folder-lost", "ran last", [("bool({path, *ways} & self.dropped.keys() or", "bool({path} & self.dropped.keys() or")]),
    ("cu-ran-last-folder-hole", "ran last", [(" & self.dropped.keys() or ways & self.holes)", " & self.dropped.keys())")]),
    ("cu-ran-last-mark", "ran last", [("not self.fat.exists(path) and (self.marked or bool(", "not self.fat.exists(path) and (bool(")]),
    ("cu-ran-last-mark-early", "ran last", [("        if self.lost_default:\n            self.fat.write(", "        self.settle()\n        if self.lost_default:\n            self.fat.write(")]),
    ("cu-ran-last-progress-lost", "ran last", [("if not (self.resume or self.progress_damaged or self.lost(STATE)):", "if not (self.resume or self.progress_damaged):")]),
    ("cu-ran-last-progress-damaged", "ran last", [("if not (self.resume or self.progress_damaged or self.lost(STATE)):", "if not (self.resume or self.lost(STATE)):")]),
    ("cu-ran-last-told", "ran last", [("""        told = int(self.progress.get("ran", 0))""", "        told = 0")]),
    ("cu-ran-last-too-strict", "ran last", [("new = self.recorded(self.target) if self.fat.exists(record) or self.lost(record) else 0", "new = self.build_in(self.target)")]),
    ("cu-ran-last-record-late", "ran last", [("        inst.fat.write(f\"/gbos/{t}/release.txt\", record)     # the stick may", "        # the stick may")]),
    ("cu-ran-last-record-no-flush", "ran last", [("""own menu does
        disk.sync_drop()
        stick_menu(""", """own menu does
        stick_menu(""")]),
    ("cu-ran-last-files-gone", "ran last", [("""        return self.slot_of.get(name) or (m and (m.group(1) or "a"))""", "        return self.slot_of.get(name)")]),
    ("cu-ran-last-one-entry", "ran last", [("        if all(self.named(n) == self.current for n in REQUIRED_ENTRIES):", "        if any(self.named(n) == self.current for n in REQUIRED_ENTRIES):")]),
    ("cu-ran-last-not-said", "ran last", [("""        if ran == self.build or self.slot_of.get(self.default) != self.current:""", "        if True:")]),
    ("cu-ran-last-stop", "ran last", [("(OLDER[0][0].upper() + OLDER[0][1:] if OLDER else", "(OLDER[0][0].upper() + OLDER[0][1:] if False else")]),
    ("cu-remarks", "remarks", [("""    odd = inst.boot_partition("this update repairs it first")""", """    odd = inst.boot_partition("this update repairs it first") if inst.repair else []""")]),
    ("cu-remarks-stick", "the installer stick", [("""        odd = damage(sb.check, "installer stick's boot partition", "this update repairs it first")""", """        odd = damage(sb.check, "installer stick's boot partition", "this update repairs it first") if sb.repair else []""")]),
    ("cu-stick-own-lost", "the installer stick", [("""        if self.stick and path.lower() == "/loader/entries" and not all(""", "        if False and not all(")]),
    ("cu-stick-own-missing", "the installer stick", [("        for path in STICK_OWN if c.problems else ():", "        for path in ():")]),
    ("cu-stick-own-short", "the installer stick", [("""            return bool(re.fullmatch(rb"[G\\0]BOS-N~[0-9]CON", d[:11]))""", "            return True")]),
    ("cu-stick-link", "the installer stick", [("        self.dev, self.off = os.path.realpath(dev),", "        self.dev, self.off = dev,")]),
    ("cu-stick-other-device", "the installer stick", [("            if any(getattr(os.fstat(fd), x) != ", "            if False and any(getattr(os.fstat(fd), x) != ")]),
    ("cu-rollback-entry", "rollback", [("    if any(inst.slot_of.get(n) != inst.current for n in REQUIRED_ENTRIES):", "    if False:")]),
    ("cu-rollback-damaged", "rollback", [("    why = inst.unproved(inst.target)\n", "    why = \"\"\n")]),
    ("cu-kernel-missing", "slot in use", [("""if self.fat.exists(e["linux"]) else None""", "")]),
    ("cu-default-not-written", "slot in use", [("        if self.lost_default:\n            self.fat.write(", "        if False:\n            self.fat.write(")]),
    ("cu-mark-stays", "repair", [("        if self.torn:\n            now", "        if False:\n            now")]),
    ("cu-changed-meanwhile", "repair", [("                if f.read(len(data)) != data:", "                if False:")]),
    ("cu-no-limit", "repair", [("pass_fds=pass_fds, timeout=limit,", "pass_fds=pass_fds,")]),
    ("cu-no-repair", "repair", [("            self.fat = self.repair.fat\n", "            self.repair = None\n")]),
    # what somebody else put on the boot partition. The first three: the places where 0.3.6 removed it
    ("ow-files-by-name", "own entries", [("    drop_files |= left_over(inst, rel) | {", """    drop_files |= {"/kernel.efi", "/initrd.img"} | {""")]),
    ("ow-other-slots", "own entries", [("""    for n, s in list(inst.slot_of.items()):
        if s != c:                                   # the old""", """    for n, s in [*inst.slot_of.items(), *((n, None) for n in inst.others)]:
        if s != c:                                   # the old""")]),
    ("ow-running-slot", "own entries", [("    stale = sorted(n for n in running if not n.startswith(PREV) and n not in rel.entries)", "    stale = sorted([n for n in running if not n.startswith(PREV) and n not in rel.entries] + [n for n in inst.others if inst.others[n]])")]),
    ("ow-files-in-slot-folder", "own entries", [(" for f in inst.fat.ls(f\"/gbos/{t}\") if f in SLOT_FILES}", " for f in inst.fat.ls(f\"/gbos/{t}\")}")]),
    ("ow-taken-for-ours", "own entries", [("            if name not in OUR_ENTRIES | {UPDATER} or name in self.others:", """            if not name.endswith(".conf"):""")]),
    ("ow-name-is-enough", "own entries", [("        if name in names and all(map(ours.fullmatch, named)):", "        if name in names:")]),
    ("ow-unreadable-is-theirs", "own entries", [("        if name in names and all(map(ours.fullmatch, named)):", "        if name in names and named and all(map(ours.fullmatch, named)):")]),
    ("ow-half-a-file-stays", "own entries", [(" for f in inst.fat.ls(f\"/gbos/{t}\") if f in SLOT_FILES}", " for f in ()}")]),
    ("ow-not-stopped", "own entries", [("    files_stop({n: x for n, x in hit.items() if x}, where, commands)\n\n\ndef stick_stop", "\n\ndef stick_stop")]),
    ("ow-stopped-always", "own entries", [("{*map(FatCheck.shown, x & {*writes}), *", "{*map(FatCheck.shown, filter(OUR_BOOT_FILE.fullmatch, x)), *")]),
    ("ow-slot-of-its-initrd", "own entries", [(" * (inst.target in inst.their_slots[n])} for n, x", " * 0} for n, x")]),
    ("ow-same-name", "own entries", [("    if same:\n", "    if False:\n")]),
    ("ow-same-name-counter", "own entries", [("    same = {n for n in others if without_counter(n) in names}\n", "    same = {n for n in others if n.lower() in names}\n")]),
    ("ow-same-name-rollback", "own entries", [("    disk_stop(inst, swap)\n", "")]),
    ("ow-letters", "own entries", [('.strip("\\"\'").lower()):', '.strip("\\"\'")):')]),
    ("ow-slashes", "own entries", [('re.split(r"[\\\\/]+", word', 're.split(r"/+", word')]),
    ("ow-spaces", "own entries", [("        for word in (*line.split(None, 1)[1:], *re.split(", "        for word in (\"\", *re.split(")]),
    ("ow-guard-delete-disk", "own entries", [("""        if path.lower() in self.stay:
            raise Failed(f"{path} is not the updater's to delete")
        if self.exists(path):
            run(""", """        if self.exists(path):
            run(""")]),
    ("ow-guard-delete-shared", "own entries", [("""        if path.lower() in self.stay:
            raise Failed(f"{path} is not the updater's to delete")
        if self.exists(path):
            self._mutate(""", """        if self.exists(path):
            self._mutate(""")]),
    ("ow-guard-replace-disk", "own entries", [("""        if path.lower() in self.stay:
            raise Failed(f"{path} is not the updater's to replace")
        d = path""", """        d = path""")]),
    ("ow-guard-replace-shared", "own entries", [("""        if path.lower() in self.stay:
            raise Failed(f"{path} is not the updater's to replace")
        if not self.exists(path):
            room(""", """        if not self.exists(path):
            room(""")]),
    ("ow-guard-empty", "own entries", [("        self.fat.stay = {", "        self.fat.stay = frozenset() and {")]),
    ("ow-not-named", "own entries", [("""        lines.append(f"stays on the boot menu: """, """        lines[-1:] or lines.append(f"stays on the boot menu: """)]),
    ("ow-not-told-previous-plan", "own entries", [("""    lines += ["NOTE: " + x for x in previous_now(inst, rel)]\n""", "")]),
    ("ow-not-told-previous-end", "own entries", [("""    for x in previous_now(inst, rel):
        say("NOTE: " + x)
""", "")]),
    ("ow-not-told-data", "own entries", [("this release has a newer Google build\" if rel.build != inst.build else \"\")", "this release has a newer Google build\" if False else \"\")")]),
    ("ow-saved-over", "own entries", [("""for k in range(99) if f"/{n}.saved{k or ''}".lower() not in there)""", "for k in range(99))")]),
    ("ow-command-no-quotes", "own entries", [("{quote(old)} {quote(new)} && sudo rm {quote(old)}", "{old} {new} && sudo rm {old}")]),
    ("ow-command-other-disk", "own entries", [("""{'p' if dev[-1].isdigit() else ''}{inst.gpt[ESP]['n']}""", "")]),
    ("ow-stick-begins-like-ours", "own entries", [("        if n not in STICK_ENTRIES:\n", """        if not (n.startswith("gbos-nvme") and n.endswith(".conf")):\n""")]),
    ("ow-stick-slot-folder", "own entries", [(" for f in sb.ls(f\"/gbos-nvme/{t}\")) if STICK_BOOT_FILE.fullmatch(x)]", " for f in sb.ls(f\"/gbos-nvme/{t}\"))]")]),
    ("ow-stick-release-record", "own entries", [(" for f in sb.ls(f\"/gbos-nvme/{t}\")) if STICK_BOOT_FILE.fullmatch(x)]", " for f in sb.ls(f\"/gbos-nvme/{t}\") if f in SLOT_FILES)]")]),
    ("ow-stick-other-files", "own entries", [("            if STICK_BOOT_FILE.fullmatch(x) and x not in used:", """            if f.endswith((".efi", ".img")) and x not in used:""")]),
    ("ow-stick-not-stopped", "own entries", [("        stick_stop(sb)\n", "")]),
    ("ow-stick-rollback", "own entries", [("        stick_stop(sb, update=False)\n", "        pass\n")]),
    ("ow-default-theirs", "own entries", [("            if theirs and order and not (done or check.lost and what != \"rollback\"):", "            if False:")]),
    ("ow-default-after-loss", "own entries", [("            if theirs and order and not (done or check.lost and what != \"rollback\"):", "            if theirs and order and not done:")]),
    ("ow-default-any-problem", "own entries", [("            if theirs and order and not (done or check.lost and what != \"rollback\"):", "            if theirs and order and not (done or self.torn):")]),
    ("ow-default-rollback-after-loss", "own entries", [("(done or check.lost and what != \"rollback\"):", "(done or check.lost):")]),
    ("ow-default-while-resuming", "own entries", [("        if st and not done:\n            self.resume =", """        if theirs and not done:
            raise Refuse("the default is not ours")
        if st and not done:
            self.resume =""")]),
    ("ow-default-copy", "own entries", [("if copy_ else\n", "if False else\n")]),
    ("ow-default-rollback-words", "own entries", [("if what == \"rollback\" else\n", "if False else\n")]),
    ("ow-default-inspect-refuses", "own entries", [("                if what != \"inspect\":\n                    raise Refuse(self.refusal)", "                raise Refuse(self.refusal)")]),
    ("ow-default-inspect-silent", "own entries", [("[\"NOTE: an update is refused now: \" + self.refusal] if self.refusal else []", "[]")]),
    ("ow-default-not-told-first", "own entries", [("    if inst.their_default:\n        lines.append(", "    if False:\n        lines.append(")]),
    ("ow-default-not-given-back", "own entries", [("    if inst.their_default:\n        say(", "    if False:\n        say(")]),
    ("ow-default-changed-early", "own entries", [("self.lost_default and not theirs, theirs ", "self.lost_default, theirs ")]),
    ("ow-default-in-the-menu", "own entries", [("{*REQUIRED_ENTRIES, *[inst.default] * (not inst.theirs)}", "{*REQUIRED_ENTRIES, inst.default}")]),
    ("ow-old-line-trimmed", "own entries", [("[at][0].rstrip(\"\\r\\n\").encode(", "[at][0].strip().encode(")]),
    ("ow-loader-first-line", "own entries", [("    last = {key: (i, value) for i, (_, key, value) in enumerate(loader_lines(text)) if", "    last = {key: (i, value) for i, (_, key, value) in reversed(list(enumerate(loader_lines(text)))) if")]),
    ("ow-loader-preferred", "own entries", [("""    return [last[k] for k in ("preferred", "default") if k in last]""", """    return [last[k] for k in ("default", "preferred") if k in last]""")]),
    ("ow-loader-quotes", "own entries", [("        if value[:1] in (\"'\", '\"') and value[-1:] == value[:1]:", "        if False:")]),
    ("ow-loader-blanks", "own entries", [("line.strip(\"\\r\\n\").strip(\" \\t\"))\n        key", "line.strip(\"\\r\\n\"))\n        key")]),
    ("ow-loader-unknown-at", "own entries", [("""        out.append((line, key, "" if value[:1] == "@" and value.lower() != "@saved" else value))""", """        out.append((line, key, value))""")]),
    ("ow-loader-other-lines", "own entries", [("    if inst.loader and inst.loader not in OUR_LOADERS:", "    if False:")]),
    ("ow-default-counter", "own entries", [("            return name.lower() if plain in OUR_ENTRIES else plain\n", "            return name.lower()\n")]),
    ("ow-default-counter-of-ours", "own entries", [("            return name.lower() if plain in OUR_ENTRIES else plain\n", "            return plain\n")]),
    ("ow-default-of-ours-unsaid", "own entries", [("    elif inst.default in ENTRIES and inst.default != bf[\"starts\"]:\n        lines.append(", "    elif False:\n        lines.append(")]),
    ("ow-default-of-ours-unsaid-end", "own entries", [("    elif inst.default in ENTRIES and inst.default != bf[\"starts\"]:\n        say(", "    elif False:\n        say(")]),
    ("ow-loader-line-unsaid", "own entries", [("    if bf[\"kept\"]:\n", "    if False:\n")]),
    ("ow-loader-of-the-release", "own entries", [("    loader = OUR_LOADERS[0] if mode == \"nvme\" else rel.loader\n", "    loader = OUR_LOADERS[0]\n")]),
    ("uf-loader-not-utf-8", "signed update file", [("text.encode(\"utf-8\", \"surrogateescape\"))     # one at a time", "text.encode())     # one at a time")]),
    ("ow-loader-ours-kept", "own entries", [("    if inst.loader and inst.loader not in OUR_LOADERS:", "    if inst.loader:")]),
    ("ow-loader-two-defaults", "own entries", [("        if key == \"default\" and i != last or key", "        if key")]),
    ("ow-loader-preferred-stays", "own entries", [(" or key == \"preferred\" and value.lower() not in (\"\", entry):", ":")]),
    ("ow-loader-not-a-text", "own entries", [("            self.loader = \"\"                         # not a text", "            pass                                     # not a text")]),
    ("ow-more-partitions", "own entries", [("    if set(inst.gpt) != set(rel.layout):", "    if False:")]),
    # the menu's folder grows: each step of the order, each flush (every write() ends with one), when it happens, and the room for it
    ("fo-mtools-grows-it", "the folder", [("""        if not self.exists(path):                    # else its places are free again before mtools looks for some
            room(self, path)
""", ""), ("    make_room(inst.fat, bf[\"wanted\"])                # as long as every old entry is there\n", "")]),
    ("fo-mtools-grows-it-shared", "the folder", [("""        if not self.exists(path):
            room(self, path)
        self._mutate(""", """        self._mutate(""")]),
    ("fo-not-up-front", "the folder", [("    make_room(inst.fat, bf[\"wanted\"])                # as long as every old entry is there\n", "")]),
    ("fo-not-up-front-stick", "the folder", [("        make_room(sb, rehearse(sb.check.layout(), stick_steps(sb, bf, t, c, copy))[0])\n", "")]),
    ("fo-first-flush", "the folder", [("    write({})\n", "")]),
    ("fo-not-emptied", "the folder", [("    write({c._at(new) + i: bytes(SECTOR) for i in range(0, c.cs, SECTOR)} | entry(1, new, FAT_LAST))\n", "    write(entry(1, new, FAT_LAST))\n")]),
    ("fo-end-mark-FAT-2", "the folder", [(" for i in range(0, c.cs, SECTOR)} | entry(1, new, FAT_LAST))\n", " for i in range(0, c.cs, SECTOR)})\n")]),
    ("fo-end-mark-FAT-1", "the folder", [("    write(entry(0, new, FAT_LAST) | c._space(c.free - 1))\n", "    write(c._space(c.free - 1))\n")]),
    ("fo-link-FAT-2", "the folder", [("    write(entry(1, chain[-1], new))\n", "")]),
    ("fo-link-FAT-1", "the folder", [("    write(entry(0, chain[-1], new))\n", "")]),
    ("fo-free-count", "the folder", [("    write(entry(0, new, FAT_LAST) | c._space(c.free - 1))\n", "    write(entry(0, new, FAT_LAST))\n")]),
    ("fo-end-marks-the-other-way", "the folder", [(" for i in range(0, c.cs, SECTOR)} | entry(1, new, FAT_LAST))\n    write(entry(0, new,", " for i in range(0, c.cs, SECTOR)} | entry(0, new, FAT_LAST))\n    write(entry(1, new,")]),
    ("fo-links-the-other-way", "the folder", [("    write(entry(1, chain[-1], new))\n    write(entry(0, chain[-1], new))\n", "    write(entry(0, chain[-1], new))\n    write(entry(1, chain[-1], new))\n")]),
    ("fo-link-before-end-mark", "the folder", [("    write(entry(0, new, FAT_LAST) | c._space(c.free - 1))\n    write(entry(1, chain[-1], new))\n    write(entry(0, chain[-1], new))\n",
                                                "    write(entry(1, chain[-1], new))\n    write(entry(0, chain[-1], new))\n    write(entry(0, new, FAT_LAST) | c._space(c.free - 1))\n")]),
    # without the flush after a step: both steps in one write. entry() reads the disk, so the sectors are put together by hand
    ("fo-flush-after-empty", "the folder", [(" for i in range(0, c.cs, SECTOR)} | entry(1, new, FAT_LAST))\n    write(entry(0, new, FAT_LAST) | c._space(", " for i in range(0, c.cs, SECTOR)} | entry(1, new, FAT_LAST) | entry(0, new, FAT_LAST) | c._space(")]),
    ("fo-flush-after-end-marks", "the folder", [("    write(entry(0, new, FAT_LAST) | c._space(c.free - 1))\n    write(entry(1, chain[-1], new))\n",
                                                 "    write(entry(0, new, FAT_LAST) | c._space(c.free - 1) | entry(1, chain[-1], new))\n")]),
    ("fo-flush-between-links", "the folder", [("    write(entry(1, chain[-1], new))\n    write(entry(0, chain[-1], new))\n", "    write(entry(1, chain[-1], new) | entry(0, chain[-1], new))\n")]),
    ("fo-flush-after-link-FAT-1", "the folder", [("    write(entry(0, chain[-1], new))\n    now =", "    w = write.__self__\n    for at, b in entry(0, chain[-1], new).items():\n"
                                                  "        w.disk.pwrite(w.gpt[ESP][\"start\"] + at, b) if hasattr(w, \"disk\") else write({at: b})\n    now =")]),
    ("fo-no-flushes", "the folder", [("""                self.disk.pwrite(start + at, new)
            self.disk.sync_drop()""", """                self.disk.pwrite(start + at, new)""")]),
    ("fo-mark-changed", "the folder", [("        return {at // SECTOR * SECTOR: bytes(b)}\n    write({c._at", "        return {at // SECTOR * SECTOR: bytes(b), **dict([c.table_sector(table, 0, c.want, False)])}\n    write({c._at")]),
    ("fo-too-short", "the folder", [('    need = 1 + -(-len(name.encode("utf-16le")) // 26)', '    need = -(-len(name.encode("utf-16le")) // 26)')]),
    ("fo-room-unchecked", "the folder", [("    if low < 0:\n", "    if False:\n")]),
    ("fo-room-for-a-second-try", "the folder", [("    low -= 0 if inst.resume or inst.done else 16 ", "    low -= 0 ")]),
    ("fo-room-order", "the folder", [("            low = min(low, free - clusters) ", "            pass ")]),
    ("fo-not-told", "the folder", [('for x, n in sorted(bf["wanted"].items())]', "for x, n in ()]")]),
    # the hashes that prove a slot, and the stick's own partition (the self-test without its long sections)
    ("proof-vbmeta", "proof", [("""!= bc_get(bc, "androidboot.vbmeta.digest"):""", """is None:""")]),
    ("proof-kernel", "proof", [("""or part("boot")[0](4096, len(kernel)) != kernel:""", ":")]),
    ("proof-hashes", "proof", [("            if h[\"digest\"] != (hash_tree", "            if False and h[\"digest\"] != (hash_tree")]),
    ("proof-super-copies", "proof", [("        if not self.lp.consistent:                   #", "        if False:                   #")]),
    ("proof-unnamed", "proof", [("            if name not in hashes or (name in dynamic)", "            if name in hashes and (name in dynamic)")]),
]


def flush_mutations():
    """One mutation for each flush of the disk in apply() and rollback()."""
    lines, where, out = ENGINE.read_text().splitlines(keepends=True), "", []
    for i, line in enumerate(lines):
        if line.lstrip().startswith("def "):
            where = line.strip()[4:].partition("(")[0]
        if where not in ("apply", "write_slot", "rollback", "begin", "save_progress", "end_progress") \
                or line.partition("#")[0].strip() not in ("disk.sync_drop()", "self.disk.sync_drop()"):
            continue
        if "shared-digest" in lines[i - 2]:          # only the shared update runs this one: shared-block-engine-test.py
            continue
        if "stick_menu(" in lines[i + 1]:            # only an update with a stick runs this one: cu-ran-last-record-no-flush
            continue
        before, after = "".join(lines[i - 3:i]), "".join(lines[i + 1:i + 3])
        out.append((f"pl-flush-{len(out) + 1}", f"{where}() line {i + 1}", [(before + line + after, before + after)]))
    return out


# the cu- mutants whose fixed check is in another section than "cuts-named"
WIDE = {"cu-other-options": "cuts-stick", "cu-default-from-disk": "cuts-stick"}


def run_one(m, work):
    mid, finding, edits = m
    t = time.time()
    top = Path(tempfile.mkdtemp(prefix=mid + ".", dir=work))
    try:
        source, variable = (UPDATE_FILE, "GBOS_UPDATE_FILE") if mid.startswith("uf-") else (ENGINE, "GBOS_UPDATE_ENGINE")
        section = {"GBOS_UPDATE_FILE": str(UPDATE_FILE)} if mid.startswith("ue-") else \
            {"GBOS_UPDATE_SECTION": "power-loss"} if mid.startswith("pl-") else \
            {"GBOS_UPDATE_SECTION": {"ow-": "cuts-own", "fo-": "cuts-folder"}[mid[:3]], "GBOS_UPDATE_CUTS": "1"} if mid.startswith(("ow-", "fo-")) else \
            {"GBOS_UPDATE_SECTION": WIDE.get(mid, "cuts-named"), "GBOS_UPDATE_CUTS": "2", "GBOS_UPDATE_DAMAGE": "8"} \
            if mid.startswith("cu-") else {}
        test = ["fat-check-test.py", "20"] if mid.startswith("fc-") else ["selftest.py", str(top / "w")]
        src = source.read_text()
        for old, new in edits:
            if src.count(old) != 1:
                return mid, finding, "STALE", f"the original text occurs {src.count(old)} times (update this list)", 0
            src = src.replace(old, new)
        (top / source.name).write_text(src)
        try:
            compile(src, str(top / source.name), "exec")
        except SyntaxError as e:
            return mid, finding, "STALE", f"the mutated engine does not compile: {e}", 0
        try:
            r = subprocess.run([sys.executable, str(HERE / test[0]), test[1]], capture_output=True, text=True,
                               env={**os.environ, **section, "GBOS_UPDATE_FIRST": "1", variable: str(top / source.name)}, timeout=3600,
                               stdin=subprocess.DEVNULL)
        except subprocess.TimeoutExpired:
            return mid, finding, "killed", "the self-test timed out (counts as red)", time.time() - t
        fails = [l[5:] for l in (r.stdout + r.stderr).splitlines() if l.startswith(("FAIL ", "FAIL: "))]
        if r.returncode == 0:
            return mid, finding, "SURVIVED", "", time.time() - t
        if "No space left on device" in r.stdout + r.stderr:     # any check may fail then: use fewer -j or another $TMPDIR
            return mid, finding, "NO-ROOM", f"$TMPDIR ran full; {fails[:1]}"[:150], time.time() - t
        if not fails:          # red without a failed check (a crash of the self-test itself) proves nothing
            return mid, finding, "NO-FAIL", ((r.stderr.strip().splitlines() or [""])[-1])[:150], time.time() - t
        return mid, finding, "killed", f"FAIL: {fails[0]}"[:150], time.time() - t
    finally:
        shutil.rmtree(top, True)


AUTO_JOB_BYTES = 5 << 30   # the synthetic disks of one self-test run (see the usage note), so parallel runs fit in $TMPDIR
AUTO_MAX_JOBS = 4


def auto_jobs(work):
    """Parallel runs that fit: free bytes under work / AUTO_JOB_BYTES, at least 1, at most AUTO_MAX_JOBS and the CPUs."""
    free = shutil.disk_usage(work).free
    return max(1, min(AUTO_MAX_JOBS, os.cpu_count() or 1, free // AUTO_JOB_BYTES))


def main(argv):
    jobs = 3
    if argv[:1] == ["-j"]:
        if len(argv) < 2 or not (argv[1] == "auto" or argv[1].isdigit() and int(argv[1]) > 0):
            print("-j needs a positive job count or auto", file=sys.stderr)
            return 2
        jobs, argv = argv[1], argv[2:]
    part = 1, 1
    if argv[:1] == ["--part"]:
        m = re.fullmatch(r"([1-9]\d*)/([1-9]\d*)", argv[1]) if len(argv) > 1 else None
        if not m or int(m.group(1)) > int(m.group(2)):
            print("--part needs K/N, from 1/N to N/N", file=sys.stderr)
            return 2
        part, argv = (int(m.group(1)), int(m.group(2))), argv[2:]
    chosen = [m for m in MUTATIONS + flush_mutations() if not argv or m[0] in argv]
    todo = chosen[part[0] - 1::part[1]]
    if not todo:
        print("no such mutation", file=sys.stderr)
        return 2
    share = f"part {part[0]}/{part[1]}: {len(todo)} of {len(chosen)}"
    print(share, flush=True)
    work = Path(tempfile.mkdtemp(prefix="gbos-update-mutants-"))
    if jobs == "auto":
        jobs = auto_jobs(work)
        print(f"-j auto: {jobs} at once ({shutil.disk_usage(work).free >> 30} GiB free under {work.parent}, "
              f"{os.cpu_count()} CPUs)", flush=True)
    jobs = int(jobs)
    bad = 0
    # each kind of run with the engine as it is: were that red, a red mutant would prove nothing
    kinds = {(next((k for k in ("uf-", "ue-", "pl-", "cu-", "ow-", "fo-", "fc-") if m[0].startswith(k)), ""), WIDE.get(m[0], "")) for m in todo}
    same = [(k + "unchanged", wide, []) for k, wide in sorted(kinds)]
    try:
        with ThreadPoolExecutor(jobs) as ex:
            for mid, wide, verdict, detail, secs in ex.map(lambda m: run_one(m, work), same):
                print(f"{'green' if verdict == 'SURVIVED' else 'RED':9} {mid:26} {wide or 'must stay green':22} {secs:5.0f}s  {detail}", flush=True)
                bad += verdict != "SURVIVED"
            if bad:
                print("the tests fail without a mutation: nothing below would mean anything")
                return 1
            for mid, finding, verdict, detail, secs in ex.map(lambda m: run_one(m, work), todo):
                print(f"{verdict:9} {mid:26} {finding:22} {secs:5.0f}s  {detail}", flush=True)
                bad += verdict != "killed"
    finally:
        shutil.rmtree(work, True)
    print(f"{len(todo) - bad}/{len(todo)} mutations killed; {share}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

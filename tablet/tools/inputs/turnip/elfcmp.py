"""Section-level comparison of two ELF64 little-endian shared objects (no external tools; Python 3.9+).

usage: python3 -I elfcmp.py A.so B.so

Prints file hashes, SONAME/NEEDED/RUNPATH, GNU build-id, .comment strings, every section's size and content
hash side by side, the program headers, FUNC symbols whose sizes differ (when both keep .symtab), the number of
FDEs in .eh_frame_hdr, and strings that look like build paths.
"""
import collections
import hashlib
import re
import struct
import sys

DT = {1: "NEEDED", 14: "SONAME", 15: "RPATH", 29: "RUNPATH"}
PT = {0: "NULL", 1: "LOAD", 2: "DYNAMIC", 3: "INTERP", 4: "NOTE", 6: "PHDR", 7: "TLS",
      0x6474E550: "GNU_EH_FRAME", 0x6474E551: "GNU_STACK", 0x6474E552: "GNU_RELRO"}
PATHISH = re.compile(rb"(/Users/|/home/|/tmp/|/private/|/opt/|/mnt/|\.\./|[A-Za-z]:\\\\)[ -~]{2,}")


class Elf:
    def __init__(self, path):
        self.path = path
        self.data = d = open(path, "rb").read()
        if d[:4] != b"\x7fELF" or d[4] != 2 or d[5] != 1:
            sys.exit("%s: not ELF64 little-endian" % path)
        (self.phoff, self.shoff) = struct.unpack_from("<QQ", d, 0x20)
        (self.phentsize, self.phnum, self.shentsize, self.shnum, self.shstrndx) = struct.unpack_from("<HHHHH", d, 0x36)
        self.sections = []
        for i in range(self.shnum):
            f = struct.unpack_from("<IIQQQQIIQQ", d, self.shoff + i * self.shentsize)
            self.sections.append({"name_off": f[0], "type": f[1], "flags": f[2], "addr": f[3], "offset": f[4],
                                  "size": f[5], "link": f[6], "info": f[7], "align": f[8], "entsize": f[9]})
        strtab = self.sections[self.shstrndx]
        for s in self.sections:
            s["name"] = self.cstr(strtab["offset"] + s["name_off"])
        self.by_name = {s["name"]: s for s in self.sections}
        self.phdrs = [struct.unpack_from("<IIQQQQQQ", d, self.phoff + i * self.phentsize) for i in range(self.phnum)]

    def cstr(self, off):
        return self.data[off:self.data.index(b"\0", off)].decode("utf-8", "replace")

    def body(self, s):
        return b"" if s["type"] == 8 else self.data[s["offset"]:s["offset"] + s["size"]]  # SHT_NOBITS

    def dynamic(self):
        dyn, dynstr = self.by_name.get(".dynamic"), self.by_name.get(".dynstr")
        out = collections.defaultdict(list)
        if not dyn or not dynstr:
            return out
        for i in range(0, dyn["size"], 16):
            tag, val = struct.unpack_from("<qQ", self.data, dyn["offset"] + i)
            if tag == 0:
                break
            if tag in DT:
                out[DT[tag]].append(self.cstr(dynstr["offset"] + val))
        return out

    def build_id(self):
        s = self.by_name.get(".note.gnu.build-id")
        if not s:
            return None
        namesz, descsz, _ = struct.unpack_from("<III", self.data, s["offset"])
        off = s["offset"] + 12 + ((namesz + 3) & ~3)
        return self.data[off:off + descsz].hex()

    def comment(self):
        s = self.by_name.get(".comment")
        return [x.decode("utf-8", "replace") for x in self.body(s).split(b"\0") if x] if s else []

    def funcs(self):
        sym, strs = self.by_name.get(".symtab"), self.by_name.get(".strtab")
        if not sym or not strs:
            return None
        out = collections.defaultdict(list)
        for i in range(0, sym["size"], 24):
            name, info, _, shndx, value, size = struct.unpack_from("<IBBHQQ", self.data, sym["offset"] + i)
            if info & 0xF == 2 and shndx != 0:
                out[self.cstr(strs["offset"] + name)].append((value, size))
        return {k: [sz for _, sz in sorted(v)] for k, v in out.items()}

    def fde_count(self):
        s = self.by_name.get(".eh_frame_hdr")
        if not s or self.data[s["offset"] + 2] != 0x03:  # fde_count_enc = udata4
            return None
        return struct.unpack_from("<I", self.data, s["offset"] + 8)[0]

    def paths(self):
        found = set()
        for s in self.sections:
            if s["type"] == 8 or s["name"] in (".symtab", ".strtab", ".dynstr", ".dynsym"):
                continue
            for m in PATHISH.finditer(self.body(s)):
                found.add(m.group(0).decode("ascii", "replace"))
        return found


def main():
    a, b = Elf(sys.argv[1]), Elf(sys.argv[2])
    h = lambda x: hashlib.sha256(x).hexdigest()
    for e in (a, b):
        print("%s\n  sha256 %s  size %d" % (e.path, h(e.data), len(e.data)))
    print()
    for label, fa, fb in (("SONAME/NEEDED/RUNPATH", dict(a.dynamic()), dict(b.dynamic())),
                          ("build-id", a.build_id(), b.build_id()),
                          (".comment", a.comment(), b.comment()),
                          ("FDEs in .eh_frame_hdr", a.fde_count(), b.fde_count())):
        print("%-22s %s" % (label, "same" if fa == fb else "DIFFERENT"))
        print("    A: %s" % (fa,))
        if fa != fb:
            print("    B: %s" % (fb,))
    print("\nsections (A vs B): name, size, offset/addr, content")
    names = [s["name"] for s in a.sections] + [s["name"] for s in b.sections if s["name"] not in a.by_name]
    for n in names:
        sa, sb = a.by_name.get(n), b.by_name.get(n)
        if not sa or not sb:
            print("  %-22s only in %s" % (n or "(null)", "A" if sa else "B"))
            continue
        same_body = a.body(sa) == b.body(sb)
        size = "%#x" % sa["size"] if sa["size"] == sb["size"] else "%#x -> %#x (%+d)" % (sa["size"], sb["size"], sb["size"] - sa["size"])
        place = "" if (sa["offset"], sa["addr"]) == (sb["offset"], sb["addr"]) else \
            "  moved off %#x->%#x addr %#x->%#x" % (sa["offset"], sb["offset"], sa["addr"], sb["addr"])
        print("  %-22s %-34s %s%s" % (n or "(null)", size, "same bytes" if same_body else "bytes differ", place))
    print("\nprogram headers:", "same" if a.phdrs == b.phdrs else "DIFFERENT")
    if a.phdrs != b.phdrs:
        for e in (a, b):
            print("  %s" % e.path)
            for p in e.phdrs:
                print("    %-12s off %#08x vaddr %#010x filesz %#08x memsz %#08x align %#x"
                      % (PT.get(p[0], hex(p[0])), p[2], p[3], p[5], p[6], p[7]))
    fa, fb = a.funcs(), b.funcs()
    if fa is not None and fb is not None:
        diff = sorted(k for k in set(fa) | set(fb) if fa.get(k) != fb.get(k))
        print("\nFUNC symbols with different sizes (or present in one only): %d" % len(diff))
        for k in diff[:60]:
            print("  %s A=%s B=%s" % (k, fa.get(k), fb.get(k)))
    else:
        print("\nFUNC symbol comparison skipped: .symtab missing in %s" % ("A" if fa is None else "B"))
    pa, pb = a.paths(), b.paths()
    print("\npath-like strings outside symbol tables: A %d, B %d; only in A %d, only in B %d"
          % (len(pa), len(pb), len(pa - pb), len(pb - pa)))
    for p in sorted(pa - pb)[:10]:
        print("  A only: %s" % p)
    for p in sorted(pb - pa)[:10]:
        print("  B only: %s" % p)
    abs_paths = sorted(p for p in pa | pb if not p.startswith("../"))
    print("absolute paths: %s" % (abs_paths[:10] or "none"))


if __name__ == "__main__":
    main()

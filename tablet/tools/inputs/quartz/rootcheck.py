#!/usr/bin/env python3
"""Check a Quartz guest root against the committed lists, and write the case-collision tar.

  rootcheck.py ROOT SHA_GUEST TREE                      exact check (case-sensitive file system)
  rootcheck.py --case-insensitive-ok ROOT SHA_GUEST TREE COLLISIONS_TAR
                                                        check a copy on a case-insensitive file system: files whose
                                                        names differ only by case are checked from the tar
  rootcheck.py --collisions ROOT OUT_TAR                write the tar of those files (GNU format, byte-identical to
                                                        the reference copy of 2026-12-19)
  rootcheck.py --place-pairs ROOT COLLISIONS_TAR       on a case-insensitive copy, keep the same member of each case
                                                        pair as the 2026-12-19 copy (WINNERS), from the tar
  rootcheck.py --write-tree ROOT TREE                   write the dir/symlink listing (bootstrap only)

Identity of a root = regular files by path + sha256 (SHA_GUEST, `sha256  ./path`), plus directories and symlink
targets (TREE: `d ./path` and `l ./path -> target`). Permission bits and owners are not compared: copies on macOS
hosts are often flattened to 0600/0700. Extra entries allowed: ./sha-guest.txt and ./apex/.apex-info.json (checked
by their own pinned hashes elsewhere). Python 3.9+, standard library only.
"""
import hashlib
import os
import sys
import tarfile

EXTRA = {'./sha-guest.txt', './apex/.apex-info.json'}
# The member of each case pair that the reference copy kept (name and content agree); copy order decided it.
WINNERS = {'./product/media/audio/notifications/Vega.ogg', './product/media/audio/notifications/arcturus.ogg',
           './product/media/audio/ringtones/Andromeda.ogg', './product/media/audio/ringtones/CanisMajor.ogg',
           './product/media/audio/ringtones/Perseus.ogg', './product/media/audio/ringtones/UrsaMinor.ogg',
           './product/media/audio/ringtones/hydra.ogg'}
PREFIX = 'quartz-root-p29/'


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def scan(root):
    files, dirs, links = {}, set(), {}
    for dp, dn, fn in os.walk(root):
        rel = '.' + dp[len(root):] if dp != root else '.'
        for d in dn:
            p = os.path.join(dp, d)
            if os.path.islink(p):
                links[rel + '/' + d] = os.readlink(p)
            else:
                dirs.add(rel + '/' + d)
        for f in fn:
            p = os.path.join(dp, f)
            if os.path.islink(p):
                links[rel + '/' + f] = os.readlink(p)
            elif os.path.isfile(p):
                files[rel + '/' + f] = p
            else:
                raise SystemExit('special file in root: ' + p)
    return files, dirs, links


def load_lists(sha_guest, tree):
    want = {}
    for line in open(sha_guest, encoding='utf-8'):
        h, p = line.rstrip('\n').split('  ', 1)
        want[p] = h
    wdirs, wlinks = set(), {}
    for line in open(tree, encoding='utf-8'):
        line = line.rstrip('\n')
        if line.startswith('d '):
            wdirs.add(line[2:])
        elif line.startswith('l '):
            p, t = line[2:].split(' -> ', 1)
            wlinks[p] = t
    return want, wdirs, wlinks


def check(root, sha_guest, tree, collisions=None):
    root = os.path.abspath(root)
    want, wdirs, wlinks = load_lists(sha_guest, tree)
    files, dirs, links = scan(root)
    bad = []
    folded = {}
    for p in want:
        folded.setdefault(p.lower(), []).append(p)
    pairs = {k: v for k, v in folded.items() if len(v) > 1}
    from_tar = {}
    if collisions:
        with tarfile.open(collisions) as t:
            for m in t.getmembers():
                if m.isfile():
                    from_tar['./' + m.name[len(PREFIX):]] = hashlib.sha256(t.extractfile(m).read()).hexdigest()
    ok = 0
    for p, h in sorted(want.items()):
        if collisions and p.lower() in pairs:
            if from_tar.get(p) != h:
                bad.append('collision tar: %s' % p)
            continue
        if p not in files:
            bad.append('missing file %s' % p)
        elif sha256(files[p]) != h:
            bad.append('sha256 mismatch %s' % p)
        else:
            ok += 1
    if collisions:
        for k, names in pairs.items():  # the directory holds exactly one of each pair, with one of the two contents
            present = [p for p in files if p.lower() == k]
            if len(present) != 1 or sha256(files[present[0]]) not in {want[n] for n in names}:
                bad.append('collision pair in dir: %s' % names)
            else:
                ok += 1
    extra = sorted(set(files) - set(want) - EXTRA - ({p for p in files if p.lower() in pairs} if collisions else set()))
    bad += ['extra file %s' % p for p in extra]
    bad += ['missing dir %s' % p for p in sorted(wdirs - dirs)] + ['extra dir %s' % p for p in sorted(dirs - wdirs)]
    for p, t in sorted(wlinks.items()):
        if links.get(p) != t:
            bad.append('symlink %s: want %s, got %s' % (p, t, links.get(p)))
    bad += ['extra symlink %s' % p for p in sorted(set(links) - set(wlinks))]
    for b in bad[:50]:
        print('BAD ' + b)
    print('rootcheck %s: files ok=%d bad=%d dirs=%d symlinks=%d' % (root, ok, len(bad), len(dirs), len(links)))
    if bad:
        raise SystemExit(1)


def gnu_header(name, size, mtime):
    # GNU tar 1.35 header as written on Linux: uid/gid 1000 (iml1s), no device numbers, "ustar  \0" magic
    def octal(v, n):
        return ('%0*o' % (n - 1, v)).encode() + b'\0'
    h = bytearray(512)
    h[0:len(name)] = name.encode()
    h[100:108] = octal(0o644, 8)
    h[108:116] = octal(1000, 8)
    h[116:124] = octal(1000, 8)
    h[124:136] = octal(size, 12)
    h[136:148] = octal(mtime, 12)
    h[148:156] = b' ' * 8
    h[156:157] = b'0'
    h[257:265] = b'ustar  \0'
    h[265:270] = b'iml1s'
    h[297:302] = b'iml1s'
    h[148:156] = ('%06o' % sum(h)).encode() + b'\0 '
    return bytes(h)


def write_collisions(root, out):
    root = os.path.abspath(root)
    files, _, _ = scan(root)
    folded = {}
    for p in files:
        folded.setdefault(p.lower(), []).append(p)
    names = sorted((p for v in folded.values() if len(v) > 1 for p in v), key=lambda p: (p.lower(), p))
    if len(names) != 14:
        raise SystemExit('expected 14 case-colliding files, found %d (run this on a case-sensitive file system)' % len(names))
    data = bytearray()
    for p in names:
        st = os.stat(files[p])
        body = open(files[p], 'rb').read()
        data += gnu_header(PREFIX + p[2:], len(body), int(st.st_mtime))
        data += body + b'\0' * (-len(body) % 512)
    data += b'\0' * 1024
    data += b'\0' * (-len(data) % 10240)
    with open(out + '.part', 'wb') as f:
        f.write(data)
    os.replace(out + '.part', out)
    print('wrote %s (%d files, sha256 %s)' % (out, len(names), sha256(out)))


def place_pairs(root, collisions):
    root = os.path.abspath(root)
    with tarfile.open(collisions) as t:
        for m in t.getmembers():
            rel = './' + m.name[len(PREFIX):]
            if rel not in WINNERS:
                continue
            d, name = os.path.split(os.path.join(root, rel[2:]))
            for old in os.listdir(d):
                if old.lower() == name.lower():
                    os.unlink(os.path.join(d, old))
            p = os.path.join(d, name)
            with open(p, 'wb') as f:
                f.write(t.extractfile(m).read())
            os.chmod(p, m.mode)
            os.utime(p, (m.mtime, m.mtime))
    print('case pairs placed: %d' % len(WINNERS))


def write_tree(root, out):
    root = os.path.abspath(root)
    _, dirs, links = scan(root)
    lines = ['d ' + d for d in dirs] + ['l %s -> %s' % kv for kv in links.items()]
    with open(out, 'w', encoding='utf-8') as f:
        f.write(''.join(sorted(l + '\n' for l in lines)))


def main(a):
    if a[:1] == ['--collisions'] and len(a) == 3:
        write_collisions(a[1], a[2])
    elif a[:1] == ['--place-pairs'] and len(a) == 3:
        place_pairs(a[1], a[2])
    elif a[:1] == ['--write-tree'] and len(a) == 3:
        write_tree(a[1], a[2])
    elif a[:1] == ['--case-insensitive-ok'] and len(a) == 5:
        check(a[1], a[2], a[3], a[4])
    elif len(a) == 3:
        check(*a)
    else:
        raise SystemExit(__doc__)


if __name__ == '__main__':
    main(sys.argv[1:])

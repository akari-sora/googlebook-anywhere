# The imported tree against the staged parts (what the host scripts put on the device): path, type, mode, link, sha256.
import glob, hashlib, os, stat, sys, tarfile
root, parts = sys.argv[1], sys.argv[2]
want = {}
for p in sorted(glob.glob(parts + '/*.tar.gz')):
    if '80-optional' in p:
        continue
    with tarfile.open(p) as t:
        for m in t:
            n = os.path.normpath(m.name)
            if m.isdir():
                want[n] = ('d', m.mode & 0o777, '')
            elif m.issym():
                want[n] = ('l', 0, m.linkname)
            else:
                want[n] = ('f', m.mode & 0o777, hashlib.sha256(t.extractfile(m).read()).hexdigest())
got = {}
for dp, dn, fn in os.walk(root):
    for n in dn + fn:
        p = os.path.join(dp, n); s = os.lstat(p); r = os.path.relpath(p, root)
        if stat.S_ISLNK(s.st_mode):
            got[r] = ('l', 0, os.readlink(p))
        elif stat.S_ISDIR(s.st_mode):
            got[r] = ('d', s.st_mode & 0o777, '')
        else:
            got[r] = ('f', s.st_mode & 0o777, hashlib.sha256(open(p, 'rb').read()).hexdigest())
kinds = {}
for r in sorted(set(want) | set(got)):
    w, g = want.get(r), got.get(r)
    if w == g:
        continue
    k = 'missing' if g is None else 'extra' if w is None else 'type' if w[0] != g[0] else 'content' if w[2] != g[2] else 'mode'
    kinds.setdefault(k, []).append((r, w and w[:2], g and g[:2]))
print('staged', len(want), 'imported', len(got), {k: len(v) for k, v in kinds.items()})
for k, v in kinds.items():
    for x in v[:14]:
        print(' ', k, x)

"""Helper for fetch-aidlsrc.sh: reads pins.txt, assembles the aidlsrc tree, verifies it against aidlsrc.sha256.

Python >= 3.9, standard library only. Run with `python3 -I`. Downloaded archives are untrusted: members are written by
hand (regular files and directories only, no absolute paths, no '..'), never with tarfile.extractall.
"""
import base64, glob, gzip, hashlib, io, os, platform, re, stat, struct, subprocess, sys, tarfile, zipfile, zlib


def die(msg):
    sys.stderr.write('ERROR: %s\n' % msg)
    sys.exit(1)


def pins(path):
    p = {'project': {}, 'dir': [], 'file': [], 'tgz': [], 'empty': [], 'gen': [], 'gen-argv0': None, 'buildtools': {}}
    for line in open(path):
        w = line.split('#', 1)[0].split()
        if not w:
            continue
        k = w[0]
        if k == 'project':
            p['project'][w[1]] = (w[2], w[3])
        elif k in ('dir', 'file'):
            p[k].append((w[1], w[2], w[3]))
        elif k == 'tgz':
            p['tgz'].append((w[1], w[2]))
        elif k == 'empty':
            p['empty'].append(w[1])
        elif k == 'gen-argv0':
            p['gen-argv0'] = w[1]
        elif k == 'gen':
            p['gen'].append((w[1], w[2], w[3], w[4:]))
        elif k == 'buildtools':
            p['buildtools'][w[1]] = dict(zip(('url', 'sha1', 'sha256', 'aidl', 'libcxx', 'libcxx_sha256'), w[2:]))
        else:
            die('pins: unknown line: %s' % line.strip())
    return p


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def safe_join(root, name):
    name = name[2:] if name.startswith('./') else name
    parts = [x for x in name.split('/') if x not in ('', '.')]
    if name.startswith('/') or '..' in parts or not parts:
        die('unsafe archive member: %r' % name)
    return os.path.join(root, *parts)


def cmd_urls(pinsfile):
    """Print '<download name> <url>' for every gitiles download."""
    p = pins(pinsfile)
    for local, proj, path in p['dir']:
        repo, commit = p['project'][proj]
        print('dir-%s.tgz %s/+archive/%s/%s.tgz' % (local, repo, commit, path))
    for local, proj, path in p['file']:
        repo, commit = p['project'][proj]
        print('file-%s.b64 %s/+/%s/%s?format=TEXT' % (local, repo, commit, path))


# --- legacy tgz: gitiles +archive tars carry a per-entry PAX mtime (download time); everything else is content.
GZ_HEADER = b'\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\xff'  # gitiles (java.util.zip): no name, mtime 0, OS 255


def tar_entries(t):
    off, out = 0, []
    while off + 512 <= len(t):
        h = t[off:off + 512]
        if h == b'\0' * 512:
            break
        size = int(h[124:136].strip(b'\0 ') or b'0', 8)
        out.append((off, h[:100].rstrip(b'\0').decode(), h[156:157], size))
        off += 512 + (size + 511) // 512 * 512
    return out


def set_mtime(t, off, sec):
    h = bytearray(t[off:off + 512])
    h[136:148] = b'%011o ' % sec
    h[148:156] = b' ' * 8
    h[148:156] = b'%06o\0 ' % sum(h)
    t[off:off + 512] = h


def restamp(tgz, want, label):
    if tgz[:10] != GZ_HEADER:
        die('%s: gitiles gzip header changed (%s); the legacy tgz cannot be re-stamped' % (label, tgz[:10].hex()))
    t = bytearray(gzip.decompress(tgz))
    ents, i, pax = tar_entries(bytes(t)), 0, None
    for off, name, typ, size in ents:
        if typ == b'x':
            pax = (off, size)
            continue
        if i >= len(want) or want[i][0] != name or pax is None:
            die('%s: archive entry %d is %r, mtime list expects %r' % (label, i, name, want[i][0] if i < len(want) else None))
        mt = want[i][1]
        i += 1
        po, ps = pax
        pax = None
        m = re.search(rb'(\d+) mtime=([0-9.]+)\n', bytes(t[po + 512:po + 512 + ps]))
        if not m or len(m.group(2)) != len(mt):
            die('%s: PAX mtime record of %r has a different shape' % (label, name))
        s = po + 512 + m.start(2)
        t[s:s + len(mt)] = mt.encode()
        sec = int(mt.split('.')[0])
        set_mtime(t, po, sec)
        set_mtime(t, off, sec)
    if i != len(want):
        die('%s: archive has %d entries, mtime list %d' % (label, i, len(want)))
    t = bytes(t)
    c = zlib.compressobj(6, zlib.DEFLATED, -15)  # gitiles: java.util.zip default level; raw deflate, own header
    body = c.compress(t) + c.flush()
    return GZ_HEADER + body + struct.pack('<II', zlib.crc32(t) & 0xffffffff, len(t) & 0xffffffff)


def cmd_assemble(pinsfile, dl, stage):
    p = pins(pinsfile)
    here = os.path.dirname(os.path.abspath(pinsfile))
    os.makedirs(stage)
    raw = {}
    for local, proj, path in p['dir']:
        data = open(os.path.join(dl, 'dir-%s.tgz' % local), 'rb').read()
        raw[local] = data
        root = os.path.join(stage, local)
        os.makedirs(root)
        with tarfile.open(fileobj=io.BytesIO(data), mode='r:gz') as tf:
            for m in tf.getmembers():
                dest = safe_join(root, m.name)
                if m.isdir():
                    os.makedirs(dest, exist_ok=True)
                elif m.isfile():
                    os.makedirs(os.path.dirname(dest), exist_ok=True)
                    with open(dest, 'wb') as f:
                        f.write(tf.extractfile(m).read())
                else:
                    die('%s: unexpected archive member type %r (%s)' % (local, m.type, m.name))
    for local, proj, path in p['file']:
        data = open(os.path.join(dl, 'file-%s.b64' % local), 'rb').read()
        with open(safe_join(stage, local), 'wb') as f:
            f.write(base64.b64decode(data, validate=False))
    mt = {}
    for line in open(os.path.join(here, 'legacy-tgz-mtimes.txt')) if p['tgz'] else ():
        if line.startswith('#') or not line.strip():
            continue
        tgz, m, name = line.rstrip('\n').split(' ', 2)
        mt.setdefault(tgz, []).append((name, m))
    for tgz, local in p['tgz']:
        with open(safe_join(stage, tgz), 'wb') as f:
            f.write(restamp(raw[local], mt[tgz], tgz))
    for e in p['empty']:
        open(safe_join(stage, e), 'wb').close()


def cmd_buildtools(pinsfile):
    """Print '<url> <sha256> <cache name>' of the build-tools zip for this host."""
    p = pins(pinsfile)
    s, m = platform.system(), platform.machine()
    key = 'Darwin-any' if s == 'Darwin' else '%s-%s' % (s, m)
    bt = p['buildtools'].get(key)
    if not bt:
        die('no pinned build-tools aidl for %s (pinned: %s); set AIDL=<aidl 36.0.0 binary> to use your own'
            % (key, ' '.join(sorted(p['buildtools']))))
    print(bt['url'], bt['sha256'], os.path.basename(bt['url']), key)


def cmd_install_aidl(pinsfile, zpath, key, dest):
    """Extract aidl + its libc++ from the verified zip into dest; print the aidl path."""
    bt = pins(pinsfile)['buildtools'][key]
    aidl = os.path.join(dest, 'aidl')
    lib = os.path.join(dest, 'lib64', os.path.basename(bt['libcxx']))
    if not (os.path.isfile(aidl) and sha256(aidl) == bt['aidl'] and os.path.isfile(lib) and sha256(lib) == bt['libcxx_sha256']):
        os.makedirs(os.path.dirname(lib), exist_ok=True)
        with zipfile.ZipFile(zpath) as z:
            for member, out in (('android-16/aidl', aidl), (bt['libcxx'], lib)):
                with open(out + '.part', 'wb') as f:
                    f.write(z.read(member))
                os.chmod(out + '.part', 0o755)
                os.replace(out + '.part', out)
        for f, want in ((aidl, bt['aidl']), (lib, bt['libcxx_sha256'])):
            if sha256(f) != want:
                die('sha256 mismatch for %s' % f)
    print(aidl)


def cmd_gen(pinsfile, stage, aidl):
    p = pins(pinsfile)
    argv0 = p['gen-argv0']
    for version, hashfile, pattern, incs in p['gen']:
        flags = ['--lang=ndk', '--structured', '--stability=vintf', '--version=' + version]
        if hashfile != '-':
            flags.append('--hash=' + open(os.path.join(stage, hashfile)).read().strip())
        for d in incs:
            flags += ['-I', d]
        files = sorted(os.path.relpath(x, stage) for x in glob.glob(os.path.join(stage, pattern)))
        if not files:
            die('gen: no inputs for %s' % pattern)
        for f in files:
            # executable= runs the pinned binary while argv[0] (echoed into each output) stays the original path
            subprocess.run([argv0] + flags + ['-o', 'gen/src', '-h', 'gen/include', f], executable=aidl, cwd=stage,
                           check=True, stdout=subprocess.DEVNULL)


def cmd_verify(listfile, root):
    want = {}
    for line in open(listfile):
        h, path = line.rstrip('\n').split('  ', 1)
        want[path] = h
    have = {}
    for d, dirs, files in os.walk(root):
        for n in files:
            full = os.path.join(d, n)
            rel = './' + os.path.relpath(full, root).replace(os.sep, '/')
            have[rel] = sha256(full) if stat.S_ISREG(os.lstat(full).st_mode) else 'not-a-regular-file'
        for n in dirs:
            if os.path.islink(os.path.join(d, n)):
                have['./' + os.path.relpath(os.path.join(d, n), root)] = 'symlink'
    matched = [p for p in want if have.get(p) == want[p]]
    mism = [p for p in want if p in have and have[p] != want[p]]
    missing = [p for p in want if p not in have]
    extra = [p for p in have if p not in want]
    for tag, l in (('MISMATCH', mism), ('MISSING', missing), ('EXTRA', extra)):
        for x in sorted(l)[:20]:
            sys.stderr.write('%s %s\n' % (tag, x))
    if any(x.endswith('.tgz') for x in mism):
        sys.stderr.write('hint: the legacy .tgz files are re-gzipped with this Python\'s zlib %s at level 6; a zlib that does '
                         'not reproduce java.util.zip output byte-for-byte (e.g. zlib-ng) makes them differ\n'
                         % zlib.ZLIB_RUNTIME_VERSION)
    print('verify %s: %d files listed, matched %d, mismatched %d, missing %d, extra %d'
          % (root, len(want), len(matched), len(mism), len(missing), len(extra)))
    sys.exit(0 if len(matched) == len(want) and not extra else 1)


if __name__ == '__main__':
    cmds = {'urls': cmd_urls, 'assemble': cmd_assemble, 'buildtools': cmd_buildtools, 'install-aidl': cmd_install_aidl,
            'gen': cmd_gen, 'verify': cmd_verify}
    if len(sys.argv) < 2 or sys.argv[1] not in cmds:
        die('usage: aidlsrc.py {%s} ...' % '|'.join(cmds))
    cmds[sys.argv[1]](*sys.argv[2:])

#!/usr/bin/env python3
"""Check an inputs dir against inputs/manifest.toml. See tools/inputs/verify.sh. Python 3.9+, standard library only."""
import hashlib
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))


def load_manifest(path):
    try:
        import tomllib  # Python 3.11+
        with open(path, 'rb') as f:
            return tomllib.load(f)['input']
    except ImportError:
        pass
    rows, cur = [], None  # the subset this manifest uses: [[input]] tables of strings, integers and booleans
    for n, line in enumerate(open(path, encoding='utf-8'), 1):
        line = line.strip()
        if not line or line.startswith('#'):
            continue
        if line == '[[input]]':
            cur = {}
            rows.append(cur)
            continue
        m = re.match(r'([A-Za-z0-9_]+)\s*=\s*(.*)$', line)
        if not m or cur is None:
            raise SystemExit('%s:%d: unsupported line' % (path, n))
        k, v = m.groups()
        if v.startswith('"'):
            v = re.sub(r'\\(.)', lambda x: {'n': '\n', 't': '\t'}.get(x.group(1), x.group(1)), v[1:v.rindex('"')])
        elif v in ('true', 'false'):
            v = v == 'true'
        else:
            v = int(v)
        cur[k] = v
    return rows


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def check_list(base, listfile):
    bad, ok = [], 0
    for line in open(listfile, encoding='utf-8'):
        h, p = line.rstrip('\n').split('  ', 1)
        f = os.path.join(base, p)
        if not os.path.isfile(f):
            bad.append('missing ' + p)
        elif sha256(f) != h:
            bad.append('differs ' + p)
        else:
            ok += 1
    return ok, bad


def main():
    if len(sys.argv) < 2:
        raise SystemExit('usage: verify.py INPUTS_DIR [NAME ...]')
    d = os.path.abspath(sys.argv[1])
    rows = load_manifest(os.path.join(REPO, 'inputs', 'manifest.toml'))
    if sys.argv[2:]:
        unknown = set(sys.argv[2:]) - {r['name'] for r in rows}
        if unknown:
            raise SystemExit('unknown input(s): ' + ' '.join(sorted(unknown)))
        rows = [r for r in rows if r['name'] in sys.argv[2:]]
    fails = missing_required = 0
    print('%-34s %-7s %-9s %s' % ('input', 'class', 'status', 'detail'))
    for r in rows:
        kind, path, cls = r['check'], os.path.join(d, r['path']), r['reproducible']
        status, detail = 'OK', ''
        if kind == 'file':
            if not os.path.isfile(path):
                status = 'MISSING'
            else:
                got = sha256(path)
                if got != r['sha256']:
                    status, detail = 'DIFFERS', 'sha256 ' + got
        elif kind == 'list':
            lst = os.path.join(REPO, r['list'])
            if sha256(lst) != r['sha256']:
                raise SystemExit('%s: list %s does not match its pinned sha256' % (r['name'], r['list']))
            if not os.path.isdir(path):
                status = 'MISSING'
            else:
                ok, bad = check_list(path, lst)
                if bad:
                    status, detail = 'DIFFERS', '%d ok, %d differ/missing (%s)' % (ok, len(bad), '; '.join(bad[:4]))
                else:
                    detail = '%d files' % ok
        elif kind == 'derived':
            table = os.path.join(HERE, 'derive', 'from-root.txt')
            if sha256(table) != r['sha256']:
                raise SystemExit('derive/from-root.txt does not match its pinned sha256')
            bad, ok = [], 0
            for line in open(table, encoding='utf-8'):
                if line.startswith('#') or not line.strip():
                    continue
                dest, _, h = line.split()
                f = os.path.join(path, dest)
                if not os.path.isfile(f):
                    bad.append('missing ' + dest)
                elif sha256(f) != h:
                    bad.append('differs ' + dest)
                else:
                    ok += 1
            if ok == 0:
                status = 'MISSING'
            elif bad:
                status, detail = 'DIFFERS', '%d ok, %d differ/missing (%s)' % (ok, len(bad), '; '.join(bad[:4]))
            else:
                detail = '%d files' % ok
        elif kind == 'root':
            sg = os.path.join(REPO, 'guest', 'sha-guest.txt')
            if sha256(sg) != r['sha256']:
                raise SystemExit('guest/sha-guest.txt does not match the manifest')
            if not os.path.isdir(path):
                status = 'MISSING'
            else:
                coll = path + '-case-collisions.tar'
                args = [sys.executable, '-I', os.path.join(HERE, 'quartz', 'rootcheck.py')]
                args += ['--case-insensitive-ok', path, sg, os.path.join(HERE, 'quartz', 'tree.txt'), coll] \
                    if os.path.isfile(coll) else [path, sg, os.path.join(HERE, 'quartz', 'tree.txt')]
                p = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)
                detail = p.stdout.strip().splitlines()[-1] if p.stdout.strip() else ''
                if p.returncode:
                    status = 'DIFFERS'
        else:
            raise SystemExit('unknown check ' + kind)
        if status == 'DIFFERS' and cls in ('bit', 'secret'):
            fails += 1
        if status == 'MISSING' and r.get('required'):
            missing_required += 1
        if status == 'DIFFERS' and cls == 'recipe':
            status = 'RECIPE'  # expected: a rebuild is equivalent, not identical
        elif status == 'DIFFERS' and cls == 'gap':
            status = 'REPLACED'  # the gap's bytes are not here; something else (see notes) sits at that path
        print('%-34s %-7s %-9s %s' % (r['name'], cls, status, detail))
    print('verify %s: %d differ, %d required missing' % (d, fails, missing_required))
    sys.exit(1 if fails else 2 if missing_required else 0)


if __name__ == '__main__':
    main()

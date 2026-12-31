#!/usr/bin/env python3
# Flatten original APEX payloads (ext4 or erofs) into OUT/<module name>/ without mounting, record apex-info.
# Usage: apex_extract.py OUT ERofsFsck PARTITION:DIR [PARTITION:DIR...]
import json, os, struct, subprocess, sys, zipfile, hashlib, shutil
out, fsck = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
def pb_fields(b):
    i, f = 0, {}
    while i < len(b):
        k = 0; s = 0
        while True:
            c = b[i]; i += 1; k |= (c & 0x7f) << s; s += 7
            if c < 0x80: break
        fn, wt = k >> 3, k & 7
        if wt == 0:
            v = 0; s = 0
            while True:
                c = b[i]; i += 1; v |= (c & 0x7f) << s; s += 7
                if c < 0x80: break
            f.setdefault(fn, v)
        elif wt == 2:
            l = 0; s = 0
            while True:
                c = b[i]; i += 1; l |= (c & 0x7f) << s; s += 7
                if c < 0x80: break
            f.setdefault(fn, b[i:i + l]); i += l
        elif wt == 5: i += 4
        elif wt == 1: i += 8
        else: break
    return f
infos = []
for spec in sys.argv[3:]:
    part, d = spec.split(':', 1)
    for fn in sorted(os.listdir(d)):
        if not fn.endswith('.apex'): continue
        p = os.path.join(d, fn); z = zipfile.ZipFile(p)
        m = pb_fields(z.read('apex_manifest.pb'))
        name = m[1].decode(); ver = m.get(2, 0); vname = m.get(3, b'').decode() if isinstance(m.get(3), bytes) else ''
        dst = os.path.join(out, name)
        if os.path.exists(dst): print('skip dup', name, p); continue
        tmp = os.path.join(out, '.payload.img')
        with z.open('apex_payload.img') as src, open(tmp, 'wb') as o: shutil.copyfileobj(src, o, 1 << 20)
        with open(tmp, 'rb') as f: f.seek(1024); sb = f.read(64)
        os.makedirs(dst)
        if struct.unpack_from('<I', sb, 0)[0] == 0xE0F5E1E2:
            subprocess.run([fsck, '--extract=' + dst, '--force', tmp], check=True, stdout=subprocess.DEVNULL)
            fs = 'erofs'
        elif struct.unpack_from('<H', sb, 56)[0] == 0xEF53:
            subprocess.run(['debugfs', '-R', 'rdump / ' + dst, tmp], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            fs = 'ext4'
        else: raise SystemExit('unknown fs ' + p)
        os.remove(tmp)
        for junk in ('lost+found',):
            jp = os.path.join(dst, junk)
            if os.path.isdir(jp): shutil.rmtree(jp)
        sha = hashlib.sha256(open(p, 'rb').read()).hexdigest()
        infos.append(dict(name=name, version=ver, versionName=vname, partition=part, path='/' + part + '/apex/' + fn if part != 'system' else '/system/apex/' + fn,
                          fs=fs, sha256=sha, sharedLibs=bool(m.get(10, 0))))
        print(name, ver, fs, fn)
json.dump(infos, open(os.path.join(out, '.apex-info.json'), 'w'), indent=1)

#!/usr/bin/env python3
"""Copy named members out of a remote ZIP over HTTP Range requests, without downloading the whole archive.

Usage: remotezip.py URL OUTDIR MEMBER=SHA256 [MEMBER=SHA256 ...]
Each member is written as OUTDIR/<basename> and must match its pinned SHA-256, else the script fails and leaves
nothing behind. ci.android.com URLs redirect to a short-lived signed URL; that redirect is resolved once per run.
Python 3.9+, standard library only.
"""
import hashlib
import os
import struct
import sys
import urllib.request
import zlib


def opener_get(url, start, end):
    req = urllib.request.Request(url, headers={'Range': 'bytes=%d-%d' % (start, end), 'Accept-Encoding': 'identity'})
    for attempt in range(5):
        try:
            with urllib.request.urlopen(req, timeout=120) as r:
                if r.status != 206:
                    raise SystemExit('server ignored Range for %s' % url)
                data = r.read()
                if len(data) != end - start + 1:
                    raise IOError('short range read')
                return r.geturl(), r.headers.get('Content-Range', ''), data
        except (IOError, OSError) as e:
            if attempt == 4:
                raise
            print('retry %d: %s' % (attempt + 1, e), file=sys.stderr)


def main():
    if len(sys.argv) < 4:
        raise SystemExit(__doc__)
    url, out = sys.argv[1], sys.argv[2]
    want = dict(a.split('=', 1) for a in sys.argv[3:])
    final, crange, _ = opener_get(url, 0, 0)
    size = int(crange.rsplit('/', 1)[1])
    tail = min(size, 65536 + 22)
    _, _, buf = opener_get(final, size - tail, size - 1)
    eocd = buf.rfind(b'PK\x05\x06')
    if eocd < 0:
        raise SystemExit('no end of central directory')
    cd_size, cd_off = struct.unpack_from('<II', buf, eocd + 12)
    if cd_off == 0xFFFFFFFF or cd_size == 0xFFFFFFFF:  # ZIP64
        loc = buf.rfind(b'PK\x06\x07', 0, eocd)
        z64 = struct.unpack_from('<Q', buf, loc + 8)[0]
        _, _, rec = opener_get(final, z64, z64 + 55)
        cd_size, cd_off = struct.unpack_from('<QQ', rec, 40)
    _, _, cd = opener_get(final, cd_off, cd_off + cd_size - 1)
    entries, i = {}, 0
    while i < len(cd) and cd[i:i + 4] == b'PK\x01\x02':
        method = struct.unpack_from('<H', cd, i + 10)[0]
        crc, csize, usize = struct.unpack_from('<III', cd, i + 16)
        nlen, xlen, clen = struct.unpack_from('<HHH', cd, i + 28)
        loff = struct.unpack_from('<I', cd, i + 42)[0]
        name = cd[i + 46:i + 46 + nlen].decode('utf-8')
        extra = cd[i + 46 + nlen:i + 46 + nlen + xlen]
        j = 0
        while j + 4 <= len(extra):  # ZIP64 extended information
            tag, ln = struct.unpack_from('<HH', extra, j)
            if tag == 1:
                vals, k = [], j + 4
                for present in (usize == 0xFFFFFFFF, csize == 0xFFFFFFFF, loff == 0xFFFFFFFF):
                    if present:
                        vals.append(struct.unpack_from('<Q', extra, k)[0]); k += 8
                if usize == 0xFFFFFFFF: usize = vals.pop(0)
                if csize == 0xFFFFFFFF: csize = vals.pop(0)
                if loff == 0xFFFFFFFF: loff = vals.pop(0)
            j += 4 + ln
        entries[name] = (method, crc, csize, usize, loff)
        i += 46 + nlen + xlen + clen
    os.makedirs(out, exist_ok=True)
    for name, sha in want.items():
        if name not in entries:
            raise SystemExit('member not in archive: ' + name)
        method, crc, csize, usize, loff = entries[name]
        _, _, lh = opener_get(final, loff, loff + 29)
        nlen, xlen = struct.unpack_from('<HH', lh, 26)
        start = loff + 30 + nlen + xlen
        _, _, data = opener_get(final, start, start + csize - 1) if csize else (None, None, b'')
        if method == 8:
            data = zlib.decompress(data, -15)
        elif method != 0:
            raise SystemExit('unsupported compression %d for %s' % (method, name))
        if len(data) != usize or zlib.crc32(data) & 0xFFFFFFFF != crc:
            raise SystemExit('CRC/size mismatch for ' + name)
        got = hashlib.sha256(data).hexdigest()
        if sha != '-' and got != sha:  # '-' = discovery mode: print the hash to pin
            raise SystemExit('sha256 mismatch for %s: got %s, pinned %s' % (name, got, sha))
        dst = os.path.join(out, os.path.basename(name))
        with open(dst + '.part', 'wb') as f:
            f.write(data)
        os.replace(dst + '.part', dst)
        print('ok %s %s' % (name, got))


if __name__ == '__main__':
    main()

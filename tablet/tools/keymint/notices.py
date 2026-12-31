#!/usr/bin/env python3
"""The licence texts that must go with the KeyMint binary, read from its source archive (source.sh), the Rust
toolchain and the NDK. Nothing is unpacked. Identical texts are printed once, with everything they apply to.
Usage: notices.py SOURCE.tar.gz RUST_LICENSES_DIR NDK_NOTICE_TOOLCHAIN OUT"""
import html, os, re, sys, tarfile

source, rust, ndk, out = sys.argv[1:5]
AOSP = ('keymint/NOTICE', 'hardware/NOTICE', 'native/libs/binder/ndk/NOTICE', 'openssl/LICENSE', 'boringssl/NOTICE',
        'boringssl/src/LICENSE', 'boringssl/src/third_party/fiat/LICENSE')
NAMED = re.compile(r'(?i)(licen[cs]e|copying|copyright|notice|unlicense)')

texts = {}  # text -> what it applies to
def add(text, what):
    texts.setdefault('\n'.join(l.rstrip() for l in text.strip('\n').splitlines()), []).append(what)

crates, licensed, found = set(), set(), set()
with tarfile.open(source) as tar:
    for member in sorted(tar.getmembers(), key=lambda m: m.name):
        part = member.name.split('/')
        if len(part) >= 3 and part[1] == 'crates':
            crates.add(part[2])
        if not member.isfile() or len(part) < 3:
            continue
        inner = '/'.join(part[2:])
        if part[1] == 'aosp' and inner in AOSP:
            add(tar.extractfile(member).read().decode('utf-8', 'replace'), 'AOSP ' + inner)
            found.add(inner)
        elif part[1] == 'crates' and len(part) == 4 and NAMED.match(part[3]):
            add(tar.extractfile(member).read().decode('utf-8', 'replace'), f'crate {part[2]}: {part[3]}')
            licensed.add(part[2])
if missing := sorted(set(AOSP) - found):
    sys.exit(f'not in the source archive: {missing}')
if not crates or crates - licensed:
    sys.exit(f'crates without a licence file (of {len(crates)}): {sorted(crates - licensed)}')
for name in ('Apache-2.0', 'MIT', 'LLVM-exception'):
    with open(os.path.join(rust, name + '.txt'), encoding='utf-8') as f:
        add(f.read(), f'Rust standard library (Copyright The Rust Project contributors): {name}')
with open(os.path.join(os.path.dirname(rust), 'COPYRIGHT-library.html'), encoding='utf-8') as f:
    page = html.unescape(re.sub(r'<[^>]+>', '', f.read()))
add(re.sub(r'\n\s*\n+', '\n\n', page), "Rust standard library and its dependencies (the toolchain's COPYRIGHT-library.html)")
with open(ndk, encoding='utf-8', errors='replace') as f:
    lines = f.read().split('\n')
starts = [i for i, l in enumerate(lines) if l.startswith('The LLVM Project is under the Apache')]
add('\n'.join(lines[starts[0] - 1:starts[1] - 1]), 'LLVM libc++ and compiler runtime, from the Android NDK')

with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'NOTICE'), encoding='utf-8') as f:
    summary = f.read()
with open(out, 'w', encoding='utf-8', newline='\n') as f:
    f.write(summary)
    for text, what in texts.items():
        f.write('\n' + '=' * 100 + '\nApplies to:\n' + ''.join(f'  {w}\n' for w in what) + '=' * 100 + '\n' + text + '\n')
print(f'{len(crates)} crates, {len(texts)} distinct texts')

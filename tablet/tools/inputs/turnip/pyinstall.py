"""Install pinned Python packages into a site-packages directory without pip.

usage: python3 -I pyinstall.py SITE_DIR ITEM...
  ITEM = wheel:PATH                 unpack a pure-Python wheel (py3-none-any) as-is
  ITEM = sdist:PATH:MEMBER:NAME     copy directory MEMBER of sdist tarball PATH to SITE_DIR/NAME

Only the pure-Python parts are used (MarkupSafe and PyYAML fall back to their pure-Python code when the optional C
extension is absent), so the result is the same on every host and needs no compiler. Python 3.9+.
"""
import os
import shutil
import sys
import tarfile
import zipfile


def safe_join(root, name):
    path = os.path.normpath(os.path.join(root, name))
    if path != root and not path.startswith(root + os.sep):
        sys.exit("refusing path outside target: %r" % name)
    return path


def install_wheel(site, path):
    with zipfile.ZipFile(path) as z:
        for info in z.infolist():
            if info.is_dir():
                continue
            top = info.filename.split("/", 1)[0]
            if top.endswith(".data"):  # scripts/man pages: not needed, meson is started through its module
                continue
            dst = safe_join(site, info.filename)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with z.open(info) as src, open(dst, "wb") as out:
                shutil.copyfileobj(src, out)


def install_sdist_dir(site, path, member, name):
    member = member.rstrip("/") + "/"
    dst_root = safe_join(site, name)
    if os.path.exists(dst_root):
        shutil.rmtree(dst_root)
    found = 0
    with tarfile.open(path) as t:
        for info in t.getmembers():
            if not info.name.startswith(member) or not info.isfile():
                continue
            rel = info.name[len(member):]
            if not rel.endswith(".py"):  # skip C sources, stubs and type hints: pure-Python modules only
                continue
            dst = safe_join(dst_root, rel)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with t.extractfile(info) as src, open(dst, "wb") as out:
                shutil.copyfileobj(src, out)
            found += 1
    if not found:
        sys.exit("no Python files under %s in %s" % (member, path))


def main():
    site = os.path.realpath(sys.argv[1])
    os.makedirs(site, exist_ok=True)
    for item in sys.argv[2:]:
        kind, rest = item.split(":", 1)
        if kind == "wheel":
            install_wheel(site, rest)
        elif kind == "sdist":
            path, member, name = rest.rsplit(":", 2)
            install_sdist_dir(site, path, member, name)
        else:
            sys.exit("unknown item %r" % item)


if __name__ == "__main__":
    main()

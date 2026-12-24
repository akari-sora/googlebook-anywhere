"""The project's release number in an image: one line of the bootconfig at the end of the ESP's initrd. Every way to install or
update copies that file with the slot it belongs to, so the number always is the one of the slot that starts.
install/gbos_update_file.py reads it to refuse an older signed update."""
import re
import struct
from pathlib import Path

KEY = b"androidboot.gbos_release"
MAGIC = b"#BOOTCONFIG\n"


def read(root):
    """X.Y.Z from the source tree's VERSION: the release these sources are, or become."""
    text = (Path(root) / "VERSION").read_text()
    if not re.fullmatch(r"(0|[1-9][0-9]{0,5})(\.(0|[1-9][0-9]{0,5})){2}\n", text):
        raise ValueError("VERSION must be one line X.Y.Z")
    return text.strip()


def add(initrd, release):
    """initrd with the release line added to its bootconfig; everything before the bootconfig is unchanged."""
    end = len(initrd) - len(MAGIC) - 8
    if end < 0 or not initrd.endswith(MAGIC):
        raise ValueError("initrd has no bootconfig")
    size, checksum = struct.unpack_from("<II", initrd, end)
    config = initrd[end - size:end] if size <= end else b""
    if not config or sum(config) & 0xFFFFFFFF != checksum:
        raise ValueError("initrd bootconfig size or checksum")
    if KEY in config or not config.endswith(b"\n"):
        raise ValueError("initrd bootconfig has a release already or does not end with a line")
    config += KEY + b"=" + release.encode("ascii") + b"\n"
    return initrd[:end - size] + config + struct.pack("<II", len(config), sum(config) & 0xFFFFFFFF) + MAGIC

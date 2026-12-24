"""Vendor fstab edit that keeps Android's volume manager away from disks the system did not boot from.

drop_voldmanaged(text) removes every fstab entry that hands a block device to vold (the fs_mgr flag voldmanaged=).
Stock lapis 16452207 has three such entries in /vendor/etc/fstab.android-desktop: for USB, for SD/MMC readers and for
every NVMe disk after the first. With them, vold mounts
FAT/exFAT volumes read-write and offers to format any other file system as an "unsupported" card. On a PC or a
handheld that can be the owner's Windows data disk or game card, so one tap would erase it.

The image runs from its own disk and needs none of them. All entries go, not a list of known device patterns, so a
later Google build that adds another class is covered too. A voldmanaged= flag left anywhere outside a comment (for
example a malformed line) stops the build instead of shipping.
"""


def is_vold_entry(line):
    """True for an fstab entry whose fs_mgr flags (5th field) include voldmanaged=."""
    fields = line.split()
    if len(fields) < 5 or fields[0].startswith("#"):
        return False
    return any(flag.startswith("voldmanaged=") for flag in fields[4].split(","))


def drop_voldmanaged(text):
    """(new text, removed lines). Every other line, comments and blank lines included, is kept as it was."""
    kept, removed = [], []
    for line in text.splitlines():
        (removed if is_vold_entry(line) else kept).append(line)
    left = [line for line in kept if "voldmanaged=" in line and not line.lstrip().startswith("#")]
    if left:
        raise ValueError("fstab: voldmanaged= is still present outside a recognised entry: " + repr(left[0]))
    return "\n".join(kept) + "\n", removed

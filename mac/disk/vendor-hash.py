#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""The hash of our vendor image without this install's own adb key: vendor-hash.py WORK

Every install makes an adb key of its own and puts its public half into the vendor image. Those 700 bytes are the only ones
that differ from build to build, so they are zeroed before hashing. The expected value is in inputs.tsv."""
import hashlib, pathlib, sys

work = pathlib.Path(sys.argv[1])
key = (work / "adb-home/adbkey.pub").read_bytes().split()[0]
image = (work / "vendor/artifacts/mica/rel8/vendor.erofs").read_bytes()
if image.count(key) != 1:
    sys.exit("the image does not hold this install's adb key exactly once")
print(hashlib.sha256(image.replace(key, bytes(len(key)))).hexdigest())

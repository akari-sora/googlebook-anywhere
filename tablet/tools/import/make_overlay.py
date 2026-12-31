#!/usr/bin/env python3
"""The overlay the app ships: the staged overlay tree as a zip, without what the device makes itself (property_info,
apex-info-list.xml) and without KeyMint, which the public build does not carry until its source and review are settled.

  python3 tools/import/make_overlay.py OVERLAY_ROOT overlay.zip
"""
import os, sys, zipfile
root, out = sys.argv[1], sys.argv[2]
skip = {'dev/__properties__/property_info', 'apex/apex-info-list.xml', 'vendor/.gitignore',
        'vendor/bin/hw/android.hardware.security.keymint-service.nonsecure', 'vendor/lib64/libcrypto.so',
        'vendor/etc/rh/keystore2-policy.table', 'vendor/etc/rh/vendor-policy.table'}   # rows of Google's policy
# The guest does not boot without KeyMint. Test builds carry the staged binary; a public build needs our own AOSP one.
if os.environ.get('RH_IMPORT_KEYMINT') == '1':
    skip -= {'vendor/bin/hw/android.hardware.security.keymint-service.nonsecure', 'vendor/lib64/libcrypto.so'}
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
    modes = []
    for dp, dn, fn in os.walk(root):
        for n in sorted(dn):
            z.writestr(os.path.relpath(os.path.join(dp, n), root) + '/', '')
        for n in sorted(fn):
            r = os.path.relpath(os.path.join(dp, n), root)
            if r not in skip:
                mode = os.stat(os.path.join(dp, n)).st_mode & 0o777
                mode |= ((mode & 0o500) >> 3) | ((mode & 0o500) >> 6)   # as stage_tab_s9.norm
                modes.append('%o %s' % (mode, r))
                z.write(os.path.join(dp, n), r)
    z.writestr('.modes', '\n'.join(modes) + '\n')

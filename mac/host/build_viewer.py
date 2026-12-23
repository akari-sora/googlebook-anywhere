#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 Skylar Taylor-Barrick (gbos-vm)
# SPDX-FileCopyrightText: 2026 ImL1s (changes)
"""Build the app.  build_viewer.py COCOASPICE_SRC UTM_FRAMEWORKS VIEWER_M OUT_DIR WORK
Links the SPICE client libraries that ship inside the UTM app (nothing is copied out of it).
The app starts the VM itself with WORK/host/gbos-run; WORK is recorded in Info.plist."""
import plistlib, subprocess, sys
from pathlib import Path

src, frameworks, viewer_m, out, work = [Path(p).resolve() for p in sys.argv[1:6]]
S = src / 'Sources'
app = out / 'Googlebook VM.app/Contents'
build = out / 'viewer-build'
for p in (app / 'MacOS', app / 'Resources', build / 'modules', build / 'module-cache'):
    p.mkdir(parents=True, exist_ok=True)
(build / 'modules/module.modulemap').write_text(
    'module CocoaSpiceRenderer { umbrella "' + str(S / 'CocoaSpiceRenderer/include') + '" export * }\n')
shader = (S / 'CocoaSpiceRenderer/CSShaders.metal').read_text().replace(
    '#import "include/CSShaderTypes.h"', (S / 'CocoaSpiceRenderer/include/CSShaderTypes.h').read_text())
(app / 'Resources/VMShaders.metal').write_text(shader)
(app / 'Info.plist').write_bytes(plistlib.dumps({
    'CFBundleIdentifier': 'local.googlebook.viewer', 'CFBundleName': 'Googlebook VM', 'GBOSWork': str(work),
    'CFBundleExecutable': 'GooglebookViewer', 'CFBundlePackageType': 'APPL', 'LSMinimumSystemVersion': '14.0', 'NSHighResolutionCapable': True,
    # macOS shows this when it asks about the local network, which happens during Android's setup
    'NSLocalNetworkUsageDescription': 'Android uses this Mac\'s network. Without this it reaches no device on your local network, '
        'and may have no internet if your router is the DNS server.'}))
skip = {'CSUSBDevice.m', 'CSUSBManager.m', 'CSSession+Sharing.m', 'gst_ios_init.m'}
sources = [str(p) for p in sorted((S / 'CocoaSpice').glob('*.m')) if p.name not in skip]
sources += [str(S / 'CocoaSpiceRenderer/CSMetalRenderer.m'), str(viewer_m)]
cmd = ['clang', '-fobjc-arc', '-fblocks', '-fmodules', f'-fmodules-cache-path={build}/module-cache', '-O2',
       '-Wno-incomplete-implementation', '-w']
headers = S / 'CocoaSpice/ExternalHeaders'
for p in [build / 'modules', S / 'CocoaSpice/include', S / 'CocoaSpice', S / 'CocoaSpiceRenderer/include',
          S / 'CocoaSpiceRenderer', headers, *[headers / n for n in ('glib-2.0', 'gstreamer-1.0', 'spice-1', 'spice-client-glib-2.0')]]:
    cmd += ['-I', str(p)]
cmd += sources
for n in ('AppKit', 'QuartzCore', 'Metal', 'MetalKit', 'CoreGraphics', 'CoreImage', 'IOSurface', 'CoreVideo'):
    cmd += ['-framework', n]
for n in ('spice-client-glib-2.0.8', 'glib-2.0.0', 'gobject-2.0.0', 'gio-2.0.0', 'gstreamer-1.0.0'):
    cmd.append(str(frameworks / (n + '.framework') / n))
# Second rpath: relative to the app, so the whole work folder can be moved or copied elsewhere.
cmd += ['-Wl,-rpath,' + str(frameworks), '-Wl,-rpath,@executable_path/../../../../UTM-beta/UTM.app/Contents/Frameworks',
        '-o', str(app / 'MacOS/GooglebookViewer')]
subprocess.run(cmd, check=True)
subprocess.run(['codesign', '--force', '--sign', '-', str(app.parent)], check=True, capture_output=True)
print(app.parent)

#!/usr/bin/env python3
"""Exercise a host-built 0023 libcamera SoftISP with synthetic sensor frames.

The inputs are a patched libcamera 0.7.2 source tree, its Meson host build,
and the matching host libyuv static library. Activate the build's Python
environment before running ninja. The C++ compiler, ninja, libjpeg development
headers, and libyuv headers and static library must be available.

To include this test in tests/builder/run.sh, set GBOS_CAMERA_HOST_SOURCE,
GBOS_CAMERA_HOST_BUILD, and GBOS_CAMERA_HOST_LIBYUV to the respective paths.
It generates synthetic Bayer frames and temporary JPEGs, exercises the real
host-built SoftISP and checks padded NV12, color matrix, JPEG, and error paths.
Memfd cannot exercise device DMA synchronization or the Android camera HAL.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', required=True, type=Path)
    parser.add_argument('--build', required=True, type=Path)
    parser.add_argument('--libyuv-library', required=True, type=Path)
    args = parser.parse_args()
    source = args.source.resolve(strict=True)
    build = args.build.resolve(strict=True)
    libyuv = args.libyuv_library.resolve(strict=True)

    info = json.loads((build / 'meson-info/meson-info.json').read_text())
    if Path(info['directories']['source']).resolve() != source:
        parser.error('build directory is configured for a different source tree')
    if '#define HAVE_SOFTISP_LIBYUV 1' not in (build / 'config.h').read_text().splitlines():
        parser.error('host build does not enable SoftISP libyuv')
    include = source / 'subprojects/libyuv/include'
    if not (include / 'libyuv/convert_from_argb.h').is_file() or not libyuv.is_file():
        parser.error('matching host libyuv headers and library are required')

    subprocess.run(['ninja', '-C', str(build), '-j', '2'], check=True)
    test_source = Path(__file__).resolve().with_name('camera-softisp-frame-test.cpp')
    lib = build / 'src/libcamera'
    base = lib / 'base'
    with tempfile.TemporaryDirectory(prefix='camera-softisp-frame-') as tmp:
        exe = Path(tmp) / 'camera-softisp-frame-test'
        command = [
            os.environ.get('CXX', 'c++'), '-std=c++17', '-O2',
            '-DLIBCAMERA_BASE_PRIVATE',
            '-I', str(source / 'include'), '-I', str(build / 'include'),
            '-I', str(source / 'src/libcamera/software_isp'), '-I', str(include),
            str(test_source), '-L', str(lib), '-L', str(base),
            '-Wl,-rpath,' + str(lib), '-Wl,-rpath,' + str(base),
            '-l:libcamera.so.0.7.2', '-l:libcamera-base.so.0.7.2',
            str(libyuv), '-pthread', '-ljpeg', '-o', str(exe),
        ]
        subprocess.run(command, check=True)
        subprocess.run([str(exe)], cwd=tmp, check=True)


if __name__ == '__main__':
    main()

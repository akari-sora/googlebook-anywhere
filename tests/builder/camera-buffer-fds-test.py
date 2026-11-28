#!/usr/bin/env python3
"""Pins, failure guards and offline application of the KANO camera patches 0017-0023.

0017/0019 accept minigbm's one-descriptor-per-plane handles when every plane is the same dma-buf,
0018 lays internal NV12 source buffers out with the pipeline's stride, 0020 passes only controls the
camera supports, 0021 sets the measured KANO OV2740 black level and 0022 lets the pipeline write Android NV12
buffers directly (gralloc layout, planes compared as buffers, padded stride) and 0023 pads the pipeline's NV12 rows to
64 bytes like minigbm, so direct buffers and the JPEG/YUV readers of them share one pitch. They were verified on the KANO
through the developer hook (sensor colour bars through preview and a saved JPEG).

Set GBOS_CAMERA_PATCHED_SOURCE to a libcamera 0.7.2 tree that the builder has already patched up to
0016 (for example <workdir>/libcamera-v0.7.2 of a 0016 build) to also apply 0017-0021 to real source.
"""
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / 'builder/camera/build-libcamera.sh'
PATCHES = ROOT / 'builder/camera/patches'
SERIES = {
    '0017-multi-fd-source-buffer.patch': '0017 multi-fd source buffer patch',
    '0018-source-layout-stride.patch': '0018 source layout stride patch',
    '0019-buffer-plane-fds.patch': '0019 buffer plane descriptors patch',
    '0020-hal-supported-controls.patch': '0020 HAL supported controls patch',
    '0021-kano-ov2740-black-level.patch': '0021 KANO OV2740 black level patch',
    '0022-direct-nv12-output-buffers.patch': '0022 direct NV12 output buffers patch',
    '0023-nv12-stride-64.patch': '0023 NV12 64-byte stride patch',
}


def loop():
    script = SCRIPT.read_text()
    start = script.index('for p in "$HERE"/patches/*.patch; do')
    return script[start:script.index('\n# libyuv (static', start)]


def files_of(patch):
    """Split a unified diff into {path: [context+removed lines, context+added lines, added lines]} per file."""
    files, current = {}, None
    for line in patch.read_text().splitlines(keepends=True):
        if line.startswith('+++ b/'):
            current = files.setdefault(line[6:].strip(), [[], [], []])
        elif line.startswith(('--- ', '@@')) or current is None:
            continue
        elif line.startswith(' '):
            current[0].append(line[1:]); current[1].append(line[1:])
        elif line.startswith('-'):
            current[0].append(line[1:])
        elif line.startswith('+'):
            current[1].append(line[1:]); current[2].append(line[1:])
    return files


def run_loop(builder, source):
    env = {**os.environ, 'HERE': str(builder), 'S': str(source)}
    return subprocess.run(['bash', '-e', '-c', loop()], env=env, capture_output=True, text=True)


class CameraBufferPatches(unittest.TestCase):
    def test_pins_and_failure_guards(self):
        text = SCRIPT.read_text()
        for name, what in SERIES.items():
            digest = hashlib.sha256((PATCHES / name).read_bytes()).hexdigest()
            self.assertIn(f'echo "{digest}  $HERE/patches/{name}" | sha256sum -c --quiet', text)
            self.assertIn(f'[ "${{p##*/}}" = {name} ]', text)
            self.assertIn(f'echo "error: {what} is incompatible" >&2', text)

    def test_each_patch_applies_once_and_refuses_a_conflicting_tree(self):
        for name, what in SERIES.items():
            with self.subTest(patch=name), tempfile.TemporaryDirectory() as tmp:
                d = Path(tmp)
                builder, source = d / 'builder', d / 'source'
                (builder / 'patches').mkdir(parents=True)
                shutil.copyfile(PATCHES / name, builder / 'patches' / name)
                files = files_of(PATCHES / name)
                for rel, (before, _, _) in files.items():
                    (source / rel).parent.mkdir(parents=True, exist_ok=True)
                    (source / rel).write_text(''.join(before))
                fresh = run_loop(builder, source)
                self.assertEqual(fresh.returncode, 0, fresh.stderr)
                patched = {rel: (source / rel).read_text() for rel in files}
                for rel, (_, after, _) in files.items():
                    self.assertEqual(patched[rel], ''.join(after))
                again = run_loop(builder, source)
                self.assertEqual(again.returncode, 0, again.stderr)
                self.assertEqual({rel: (source / rel).read_text() for rel in files}, patched)
                # Change one distinctive added line: the patch neither applies nor is already applied.
                rel = next(iter(files))
                line = next(l for l in files[rel][2] if len(l.strip()) > 12 and patched[rel].count(l) == 1)
                (source / rel).write_text(patched[rel].replace(line, line.rstrip('\n') + ' /* conflict */\n'))
                bad = run_loop(builder, source)
                self.assertNotEqual(bad.returncode, 0)
                self.assertIn(f'error: {what} is incompatible', bad.stderr)

    def test_patch_content(self):
        text = {name: (PATCHES / name).read_text() for name in SERIES}
        # Plane descriptors are compared as buffers (inode), not as descriptor numbers.
        for name in ('0017-multi-fd-source-buffer.patch', '0019-buffer-plane-fds.patch'):
            self.assertIn('st_ino', text[name])
            self.assertIn('st_dev', text[name])
        self.assertIn('configuration().stride);', text['0018-source-layout-stride.patch'])
        self.assertIn('does not fit buffer', text['0018-source-layout-stride.patch'])
        self.assertEqual(len(re.findall(r'supported\.count\(&controls::', text['0020-hal-supported-controls.patch'])), 3)
        self.assertIn('supported.count(&controls::ScalerCrop)', text['0020-hal-supported-controls.patch'])
        p22 = text['0022-direct-nv12-output-buffers.patch']
        self.assertIn('PROT_READ,\n+\t\t\t pixelFormat == formats::NV12);', p22)
        self.assertNotIn('assuming a packed buffer', p22)
        self.assertIn('+ 63) & ~uint64_t(63);', text['0023-nv12-stride-64.patch'])
        self.assertIn('yBuffer.st_ino == uvBuffer.st_ino', p22)
        self.assertIn('int(nv12DstStride)', p22)
        self.assertIn('info.numPlanes() == 2 && layoutStride <= 65536', text['0018-source-layout-stride.patch'])
        script = SCRIPT.read_text()
        self.assertIn('rm -rf "$S"\ntar -C "$W" -xzf "$W/dl/libcamera-v0.7.2.tar.gz"\n', script)
        self.assertIn('+      blackLevel: 1024\n', text['0021-kano-ov2740-black-level.patch'])
        self.assertIn('-      blackLevel: 4096\n', text['0021-kano-ov2740-black-level.patch'])

    @unittest.skipUnless(os.getenv('GBOS_CAMERA_PATCHED_SOURCE'), 'requires a libcamera tree patched up to 0016')
    def test_series_on_real_source(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = Path(tmp)
            source = d / 'source'
            shutil.copytree(os.environ['GBOS_CAMERA_PATCHED_SOURCE'], source, symlinks=True,
                            ignore=shutil.ignore_patterns('subprojects', '.git'))
            builder = d / 'builder'
            (builder / 'patches').mkdir(parents=True)
            for name in SERIES:  # the tree already carries 0001-0016 as the builder left it
                shutil.copyfile(PATCHES / name, builder / 'patches' / name)
            self.assertNotIn('Layout stride', (source / 'src/android/mm/generic_frame_buffer_allocator.cpp').read_text(),
                             'the tree must not carry 0017-0023 yet')
            first = run_loop(builder, source)
            self.assertEqual(first.returncode, 0, first.stderr)
            for name in SERIES:
                with open(PATCHES / name) as patch:
                    applied = subprocess.run(['patch', '-d', str(source), '-p1', '-R', '-f', '--dry-run', '-s'],
                                             stdin=patch, capture_output=True, text=True)
                self.assertEqual(applied.returncode, 0, name + ': ' + applied.stdout + applied.stderr)
            self.assertIn('blackLevel: 1024', (source / 'src/ipa/simple/data/ov2740.yaml').read_text())
            self.assertIn('Layout stride', (source / 'src/android/mm/generic_frame_buffer_allocator.cpp').read_text())
            self.assertIn('st_ino', (source / 'src/android/mm/generic_camera_buffer.cpp').read_text())
            self.assertIn('supported.count(&controls::draft::TestPatternMode)',
                          (source / 'src/android/camera_device.cpp').read_text())
            self.assertIn('nv12DstStride', (source / 'src/libcamera/software_isp/debayer_cpu.cpp').read_text())
            self.assertIn('+ 63) & ~uint64_t(63);', (source / 'src/libcamera/software_isp/debayer_cpu.cpp').read_text())
            second = run_loop(builder, source)
            self.assertEqual(second.returncode, 0, second.stderr)


if __name__ == '__main__':
    unittest.main()

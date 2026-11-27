#!/usr/bin/env python3
"""Check the pinned Android metadata catalogs against actual libcamera 0.7.2 sources.

Set GBOS_CAMERA_SOURCE to the extracted, unmodified libcamera source and
GBOS_AOSP_CATALOG to a directory containing the two builder-cached catalogs.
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
PATCH = ROOT / 'builder/camera/patches/0016-metadata-diagnostic.patch'
CATALOGS = {
    'android17-camera_metadata_tag_info.c': 'fd6c3e9c54e1497c4f1ec937070a81e6335429abc6701ab2c843d8f0e3802335',
    'android17-camera_metadata_tags.h': 'bde84090ba7cb609ac4f52163f33c05c4a1d2ad54e46b9ca79fca1117e622613',
}

class CameraMetadata(unittest.TestCase):
    def test_pins_and_failure_guard(self):
        text = SCRIPT.read_text()
        self.assertIn('AOSP_MEDIA=440eb272fd3da0ca7bdae932e61e7fd9be1fd324', text)
        for name, digest in CATALOGS.items():
            self.assertIn(digest + ' ' + name, text)
        self.assertIn(hashlib.sha256(PATCH.read_bytes()).hexdigest() +
                      '  $HERE/patches/' + PATCH.name, text)
        self.assertIn('error: 0016 metadata diagnostic patch is incompatible', text)

    def test_synthetic_patch_application_and_refusal(self):
        # Exercise the builder's real loop offline, using the patch's original hunk context.
        original = ''.join(line[1:] for line in PATCH.read_text().splitlines(keepends=True)
                           if line.startswith((' ', '-')) and not line.startswith('--- '))
        script = SCRIPT.read_text()
        start = script.index('for p in "$HERE"/patches/*.patch; do')
        loop = script[start:script.index('\n# libyuv (static', start)]
        with tempfile.TemporaryDirectory() as tmp:
            d = Path(tmp)
            source = d / 'source'
            target = source / 'src/android/metadata/camera_metadata.c'
            target.parent.mkdir(parents=True)
            target.write_text(original)
            builder = d / 'builder'
            (builder / 'patches').mkdir(parents=True)
            shutil.copyfile(PATCH, builder / 'patches' / PATCH.name)
            env = {**os.environ, 'HERE': str(builder), 'S': str(source)}
            def apply():
                return subprocess.run(['bash', '-e', '-c', loop], env=env,
                                      capture_output=True, text=True)
            fresh = apply()
            self.assertEqual(fresh.returncode, 0, fresh.stderr)
            patched = target.read_text()
            self.assertIn('tag_section < VENDOR_SECTION', patched)
            self.assertIn('syslog(LOG_ERR', patched)
            self.assertIn('expected type %d actual type %u', patched)
            self.assertIn('return CAMERA_METADATA_VALIDATION_ERROR;', patched)
            again = apply()
            self.assertEqual(again.returncode, 0, again.stderr)
            self.assertEqual(target.read_text(), patched)
            target.write_text(patched.replace('expected type %d actual type %u', 'broken', 1))
            bad = apply()
            self.assertNotEqual(bad.returncode, 0)
            self.assertIn('0016 metadata diagnostic patch is incompatible', bad.stderr)

    @unittest.skipUnless(os.getenv('GBOS_CAMERA_SOURCE') and os.getenv('GBOS_AOSP_CATALOG'),
                         'requires extracted libcamera and pinned catalog cache')
    def test_real_metadata_and_existing_tag_compatibility(self):
        source = Path(os.environ['GBOS_CAMERA_SOURCE'])
        catalogs = Path(os.environ['GBOS_AOSP_CATALOG'])
        for name, digest in CATALOGS.items():
            self.assertEqual(hashlib.sha256((catalogs / name).read_bytes()).hexdigest(), digest)
        with tempfile.TemporaryDirectory() as tmp:
            d = Path(tmp)
            shutil.copytree(source / 'include/android/metadata', d / 'include')
            (d / 'src/android/metadata').mkdir(parents=True)
            for name in ('camera_metadata.c', 'camera_metadata_tag_info.c'):
                shutil.copyfile(source / 'src/android/metadata' / name, d / 'src/android/metadata' / name)
            builder = d / 'builder'
            (builder / 'patches').mkdir(parents=True)
            shutil.copyfile(PATCH, builder / 'patches' / PATCH.name)
            script = SCRIPT.read_text()
            start = script.index('for p in "$HERE"/patches/*.patch; do')
            loop = script[start:script.index('\n# libyuv (static', start)]
            env = {**os.environ, 'HERE': str(builder), 'S': str(d)}
            def apply():
                return subprocess.run(['bash', '-e', '-c', loop], env=env,
                                      capture_output=True, text=True)
            self.assertEqual(apply().returncode, 0)
            self.assertEqual(apply().returncode, 0)
            metadata_c = d / 'src/android/metadata/camera_metadata.c'
            saved = metadata_c.read_text()
            metadata_c.write_text(saved.replace('expected type %d actual type %u', 'broken', 1))
            bad = apply()
            self.assertNotEqual(bad.returncode, 0)
            self.assertIn('0016 metadata diagnostic patch is incompatible', bad.stderr)
            metadata_c.write_text(saved)
            old_info = (d / 'src/android/metadata/camera_metadata_tag_info.c').read_text()
            tags = sorted(set(re.findall(r'\[\s+(ANDROID_[A-Z0-9_]+)\s*-\s*ANDROID_[A-Z0-9_]+_START\s+\]\s*=', old_info)))
            self.assertEqual(len(tags), 235)
            compare = '#include <stdio.h>\n#include <system/camera_metadata.h>\nint main(void) {\n'
            compare += ''.join('printf("%s %%u %%d\\n", %s, get_camera_metadata_tag_type(%s));\n' % (t, t, t) for t in tags)
            (d / 'compare.c').write_text(compare + 'return 0;\n}\n')
            includes = ['-I' + str(d / 'include'), '-I' + str(source / 'include/android/system/core/include')]
            def build(name, main):
                subprocess.run(['cc', '-std=gnu11', *includes, str(d / 'src/android/metadata/camera_metadata.c'),
                                str(d / main), '-o', str(d / name)], check=True)
            build('old', 'compare.c')
            old = subprocess.check_output([str(d / 'old')])
            # The old reader only validates the packet. It must never clone or append it.
            (d / 'old-reader.c').write_text(r"""#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <system/camera_metadata.h>
int main(int argc, char **argv) {
 assert(argc == 3);
 unsigned long tag = strtoul(argv[2], 0, 10);
 assert(get_camera_metadata_tag_type((uint32_t)tag) == -1);
 assert(get_camera_metadata_tag_type(ANDROID_CONTROL_AE_MODE) == TYPE_BYTE);
 assert(get_camera_metadata_tag_type(ANDROID_CONTROL_AE_LOCK) == TYPE_BYTE);
 FILE *f = fopen(argv[1], "rb"); assert(f);
 assert(!fseek(f, 0, SEEK_END)); long n = ftell(f); assert(n > 0);
 rewind(f); void *packet = malloc((size_t)n); assert(packet);
 assert(fread(packet, 1, (size_t)n, f) == (size_t)n); assert(!fclose(f));
 size_t size = (size_t)n;
 assert(validate_camera_metadata_structure(packet, &size) == CAMERA_METADATA_VALIDATION_ERROR);
 puts("old catalog: unknown standard tag rejected by validator");
 free(packet); return 0;
}
""")
            build('old-reader', 'old-reader.c')
            shutil.copyfile(catalogs / 'android17-camera_metadata_tag_info.c', d / 'src/android/metadata/camera_metadata_tag_info.c')
            shutil.copyfile(catalogs / 'android17-camera_metadata_tags.h', d / 'include/system/camera_metadata_tags.h')
            build('new', 'compare.c')
            self.assertEqual(old, subprocess.check_output([str(d / 'new')]))
            # A target-catalog API writer creates one ordinary packet; both readers
            # consume those exact bytes. No old-catalog clone/append is attempted.
            (d / 'cross-catalog.c').write_text(r"""#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <system/camera_metadata.h>
int main(int argc, char **argv) {
 assert(argc == 3);
 if (argv[1][0] == 'w') {
  camera_metadata_t *m = allocate_camera_metadata(4, 64); assert(m);
  uint8_t ae = ANDROID_CONTROL_AE_MODE_ON, lock = ANDROID_CONTROL_AE_LOCK_OFF;
  int32_t color = ANDROID_SHARED_SESSION_COLOR_SPACE_SRGB;
  assert(get_camera_metadata_tag_type(ANDROID_SHARED_SESSION_COLOR_SPACE) == TYPE_INT32);
  assert(!add_camera_metadata_entry(m, ANDROID_CONTROL_AE_MODE, &ae, 1));
  assert(!add_camera_metadata_entry(m, ANDROID_CONTROL_AE_LOCK, &lock, 1));
  assert(!add_camera_metadata_entry(m, ANDROID_SHARED_SESSION_COLOR_SPACE, &color, 1));
  assert(!validate_camera_metadata_structure(m, 0));
  size_t n = get_camera_metadata_size(m); FILE *f = fopen(argv[2], "wb"); assert(f);
  assert(fwrite(m, 1, n, f) == n); assert(!fclose(f));
  printf("%u\n", (unsigned)ANDROID_SHARED_SESSION_COLOR_SPACE);
  free_camera_metadata(m); return 0;
 }
 FILE *f = fopen(argv[2], "rb"); assert(f);
 assert(!fseek(f, 0, SEEK_END)); long n = ftell(f); assert(n > 0);
 rewind(f); void *packet = malloc((size_t)n); assert(packet);
 assert(fread(packet, 1, (size_t)n, f) == (size_t)n); assert(!fclose(f));
 size_t size = (size_t)n; assert(!validate_camera_metadata_structure(packet, &size));
 camera_metadata_t *clone = clone_camera_metadata(packet); assert(clone);
 assert(!validate_camera_metadata_structure(clone, 0));
 assert(get_camera_metadata_entry_count(clone) == 3);
 puts("Android 17 catalog: same packet validates and clones");
 free_camera_metadata(clone); free(packet); return 0;
}
""")
            build('cross-catalog', 'cross-catalog.c')
            packet = d / 'valid-metadata.bin'
            tag = subprocess.check_output([str(d / 'cross-catalog'), 'write', str(packet)], text=True).strip()
            before = hashlib.sha256(packet.read_bytes()).digest()
            old_result = subprocess.check_output([str(d / 'old-reader'), str(packet), tag], text=True)
            new_result = subprocess.check_output([str(d / 'cross-catalog'), 'read', str(packet)], text=True)
            self.assertEqual(before, hashlib.sha256(packet.read_bytes()).digest())
            self.assertIn('unknown standard tag rejected', old_result)
            self.assertIn('same packet validates and clones', new_result)
            print(old_result.strip())
            print(new_result.strip())
            (d / 'valid.c').write_text('''#include <assert.h>
#include <system/camera_metadata.h>
int main(void) {
 camera_metadata_t *src = allocate_camera_metadata(4, 64);
 camera_metadata_t *dst = allocate_camera_metadata(4, 64);
 float zoom = 1.0f; uint8_t rotate = 0; uint8_t ae = 1;
 assert(src && dst);
 assert(!add_camera_metadata_entry(src, ANDROID_CONTROL_ZOOM_RATIO, &zoom, 1));
 assert(!add_camera_metadata_entry(src, ANDROID_SCALER_ROTATE_AND_CROP, &rotate, 1));
 assert(!add_camera_metadata_entry(src, ANDROID_CONTROL_AE_MODE, &ae, 1));
 assert(!validate_camera_metadata_structure(src, 0));
 assert(!append_camera_metadata(dst, src));
 assert(!validate_camera_metadata_structure(dst, 0));
 free_camera_metadata(src); free_camera_metadata(dst);
 return 0;
}
''')
            build('valid', 'valid.c')
            subprocess.run([str(d / 'valid')], check=True)

if __name__ == '__main__':
    unittest.main()

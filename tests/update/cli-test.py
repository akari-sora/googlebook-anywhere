#!/usr/bin/env python3
"""Offline error paths for the updater CLI and its installer wrappers."""
import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('gbos_update_cli', ROOT / 'install/gbos-update.py')
u = importlib.util.module_from_spec(spec)
spec.loader.exec_module(u)


class RecoveryAdvice(unittest.TestCase):
    def stopped(self, command, action):
        messages = []
        args = [command, 'fixture']
        if command == 'apply':
            args.extend(['--image', 'fixture.img', '--mode', 'stick'])

        def write(*args):
            u.WRITING.append(True)
            action()

        with patch.object(u, 'WRITING', []), patch.object(u, 'WINDOW', []), \
             patch.object(u, 'Disk'), patch.object(u, 'image_release'), \
             patch.object(u, 'Installed'), patch.object(u, 'check_mode'), \
             patch.object(u, command, side_effect=write), patch.object(u, 'say', messages.append):
            self.assertEqual(u.main(args), 1)
        return '\n'.join(messages)

    def test_after_switch_do_not_promise_the_old_slot_or_a_safe_retry(self):
        with patch.object(u, 'FAIL_AT', 'switched'):
            out = self.stopped('apply', lambda: u.step('switched: the boot menu starts slot b'))
        self.assertIn('starts slot b', out)
        self.assertNotIn('still starts the version that ran before', out)
        self.assertIn('inspect', out)
        self.assertIn('update in progress', out)

    def test_refusal_after_writing_keeps_the_earlier_build_warning(self):
        def fail():
            u.OLDER.append('build 123 may have run after build 122')
            raise u.Refuse('readback failed')
        out = self.stopped('apply', fail)
        self.assertIn('REFUSED: readback failed', out)
        self.assertIn('build 123 may have run after build 122', out)
        self.assertNotIn('nothing was written', out)
        self.assertIn('inspect', out)

    def test_failed_rollback_never_suggests_another_update(self):
        def fail():
            raise u.Failed('menu readback failed')
        out = self.stopped('rollback', fail)
        self.assertIn('rollback', out.lower())
        self.assertIn('inspect', out)
        self.assertNotIn('same update again', out)

    def test_no_fallback_window_keeps_specific_warning(self):
        def fail():
            u.WINDOW.append(False)
            raise u.Failed('write failed')
        out = self.stopped('apply', fail)
        self.assertIn('cannot start Googlebook now', out)
        self.assertIn('inspect', out)

    def test_wrappers_do_not_override_recovery_advice(self):
        for script in ('install/write-usb.sh', 'install/stick/gbos-install.sh'):
            with self.subTest(script=script):
                text = next(line for line in (ROOT / script).read_text().splitlines()
                            if 'again to finish' in line or 'update in progress' in line)
                self.assertNotIn('again to finish', text)
                self.assertIn('update in progress', text)


class ImageChecksum(unittest.TestCase):
    def test_invalid_checksum_refused_without_reading_image_or_target(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(u, 'Disk') as disk:
            path = str(Path(tmp) / 'fixture.img')
            for contents in (b'', b'  \n', b'short  fixture.img\n', b'x' * 64, b'a' * 65, b'\xff'):
                Path(path + '.sha256').write_bytes(contents)
                disk.reset_mock()
                messages = []
                with self.subTest(contents=contents), patch.object(u, 'say', messages.append):
                    self.assertEqual(u.main(['plan', 'target', '--image', path]), 2)
                    self.assertIn('.sha256', messages[-1])
                    self.assertIn('nothing was written', messages[-1])
                    disk.assert_not_called()

    def test_valid_checksum_with_filename_still_checks_image(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(u, 'Disk') as disk, \
             patch.object(u, 'image_release_from_reader') as release, patch.object(u, 'say'):
            path = str(Path(tmp) / 'fixture.img')
            digest = 'a' * 64
            Path(path + '.sha256').write_text(digest + '  fixture.img\n')
            disk.return_value.sha.return_value = digest
            self.assertIs(u.image_release(path, tmp), release.return_value)
            disk.return_value.sha.assert_called_once_with(0, disk.return_value.size)


if __name__ == '__main__':
    unittest.main()

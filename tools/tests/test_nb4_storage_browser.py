# SPDX-License-Identifier: GPL-2.0-only
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from nb4_storage_browser import RadioStorage, StorageBrowserError, path_parts


class StorageBrowserTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve() / 'radio'
        self.archive = self.root.parent / 'backups'
        for folder in ('SOUNDS/en', 'SOUNDS/es', 'MODELS'):
            (self.root / folder).mkdir(parents=True)
        (self.root / 'SOUNDS/es/hello.wav').write_bytes(b'Spanish audio')
        (self.root / 'SOUNDS/en/hello.wav').write_bytes(b'English audio')
        (self.root / 'MODELS/model.yml').write_bytes(b'car settings')
        self.identity = {'serial': '000000000001', 'target': 'nb4'}
        self.identify = Mock(return_value=self.identity)
        mount = patch.object(Path, 'is_mount', autospec=True, side_effect=lambda path: path == self.root)
        mount.start()
        self.addCleanup(mount.stop)
        self.volume = RadioStorage.find([{'path': str(self.root), 'radio': True}], self.identify)

    def test_lists_folder_sizes_and_protects_models(self):
        root = self.volume.list('')
        files = {entry['name']: entry for entry in root['entries']}
        self.assertEqual(root['radio'], self.identity)
        self.assertGreater(root['total'], root['free'])
        self.assertEqual(files['SOUNDS']['bytes'], 26)
        self.assertFalse(files['SOUNDS']['editable'])
        self.assertFalse(self.volume.list('MODELS')['entries'][0]['editable'])
        with self.assertRaisesRegex(StorageBrowserError, 'protected'):
            self.volume.remove('MODELS/model.yml', self.volume.list('MODELS')['entries'][0]['stamp'])

    def test_removing_an_unused_voice_folder_preserves_a_verified_copy(self):
        item = next(entry for entry in self.volume.list('SOUNDS')['entries'] if entry['name'] == 'es')
        backup = Path(self.volume.remove(item['path'], item['stamp'], backup_root=self.archive))
        self.assertEqual((backup / 'data/hello.wav').read_bytes(), b'Spanish audio')
        self.assertFalse((self.root / 'SOUNDS/es').exists())
        self.assertEqual((self.root / 'SOUNDS/en/hello.wav').read_bytes(), b'English audio')

    def test_upload_checks_space_and_refuses_to_replace_an_existing_file(self):
        with patch('nb4_storage_browser.shutil.disk_usage', return_value=SimpleNamespace(free=1)):
            with self.assertRaisesRegex(StorageBrowserError, 'free space'):
                self.volume.upload('SOUNDS/en', 'notice.wav', b'voice')
        self.assertFalse((self.root / 'SOUNDS/en/notice.wav').exists())
        self.volume.upload('SOUNDS/en', 'notice.wav', b'voice')
        with self.assertRaisesRegex(StorageBrowserError, 'file name'):
            self.volume.upload('SOUNDS/en', 'notice.wav', b'other')
        self.assertEqual((self.root / 'SOUNDS/en/notice.wav').read_bytes(), b'voice')

    def test_refuses_foreign_paths_links_stale_entries_and_changed_radio(self):
        for value in ('../MODELS', 'SOUNDS//en', '/private', 'SOUNDS/CON.txt', 'SOUNDS/en/../es', 'SOUNDS/.secret'):
            with self.subTest(value=value), self.assertRaises(StorageBrowserError):
                path_parts(value)
        link = self.root / 'SOUNDS/link'
        try:
            link.symlink_to(self.root.parent, target_is_directory=True)
        except OSError:
            pass  # The Windows runner can disable symlink creation for ordinary users.
        else:
            self.assertNotIn('link', [entry['name'] for entry in self.volume.list('SOUNDS')['entries']])
            with self.assertRaisesRegex(ValueError, 'Symbolic links'):
                self.volume.upload('SOUNDS/link', 'notice.wav', b'voice')
        item = self.volume.list('SOUNDS/en')['entries'][0]
        path = self.root / item['path']
        path.write_bytes(b'External edit')
        with self.assertRaisesRegex(StorageBrowserError, 'changed'):
            self.volume.remove(item['path'], item['stamp'], backup_root=self.archive)
        self.identify.return_value = {'serial': '000000000002', 'target': 'nb4'}
        with self.assertRaisesRegex(StorageBrowserError, 'volume changed'):
            self.volume.upload('SOUNDS/en', 'notice.wav', b'voice')
        self.assertFalse((self.root / 'SOUNDS/en/notice.wav').exists())


if __name__ == '__main__':
    unittest.main()

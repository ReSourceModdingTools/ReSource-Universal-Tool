"""Replacing an installed map mod: missing files are no obstacle, files of others are."""

import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'formats' / 'scripts'), str(ROOT / 'modules' / 'ReBuild' / 'scripts')]

import universal_map_delivery_run as delivery


def make_mod(root, files):
    rows = []
    for name, data in files.items():
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        rows.append({'path': name, 'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()})
    value = {'schema': 'resource-map-mod-v1', 'map': 'mp_test', 'map_version': '1', 'files': rows}
    (root / 'ReSourceMapMod.json').write_text(json.dumps(value), encoding='utf-8')


class Replacement(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        base = Path(folder.name)
        self.source, self.mod, self.cancel = base / 'built', base / 'game' / 'mods' / 'mp_test_mod', base / 'cancel'
        vdf = b'"Mod"\n{\n "id" "Test.Map"\n}\n'
        make_mod(self.source, {'mod.vdf': vdf, 'scripts/new.nut': b'new'})
        make_mod(self.mod, {'mod.vdf': vdf, 'scripts/old.nut': b'old'})
        closed = mock.patch.object(delivery, '_game_closed')
        closed.start()
        self.addCleanup(closed.stop)

    def replace(self):
        return delivery.install_existing(self.source, self.mod, 'mp_test', self.cancel)

    def test_missing_files_do_not_stop_a_replacement(self):
        (self.mod / 'scripts/old.nut').unlink()
        self.replace()
        self.assertEqual((self.mod / 'scripts/new.nut').read_bytes(), b'new')

    def test_files_of_others_stop_it_and_are_named(self):
        (self.mod / 'scripts/mine.nut').write_bytes(b'mine')
        with self.assertRaisesRegex(ValueError, 'did not make.*scripts/mine.nut'):
            self.replace()
        self.assertEqual((self.mod / 'scripts/mine.nut').read_bytes(), b'mine')

    def test_an_incomplete_build_is_not_installed(self):
        (self.source / 'scripts/new.nut').unlink()
        with self.assertRaisesRegex(ValueError, 'Missing files: scripts/new.nut'):
            self.replace()
        self.assertTrue((self.mod / 'scripts/old.nut').is_file())

    def test_level_settings_follow_the_name_of_the_installed_folder(self):
        vdf = b'"Mod"\n{\n "id" "Test.Map"\n}\n'
        name = 'mods/{}/scripts/levels/settings/mp_test.kv'
        make_mod(self.source, {'mod.vdf': vdf, name.format('built'): b'settings'})
        (self.source / 'scripts/new.nut').unlink()
        for _ in range(2):  # the installed mod is still RUT's own and can be replaced again
            self.replace()
            self.assertEqual((self.mod / name.format('mp_test_mod')).read_bytes(), b'settings')
            self.assertFalse((self.mod / 'mods/built').exists())
        self.assertTrue((self.source / name.format('built')).is_file())


if __name__ == '__main__':
    unittest.main()

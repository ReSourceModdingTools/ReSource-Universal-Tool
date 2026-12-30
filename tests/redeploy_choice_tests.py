"""ReDeploy: which conflicts are a choice, letting a mod win, and removing a mod. Usage: python tests/redeploy_choice_tests.py"""

from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/ReDeploy/scripts'))
import universal_bundled_mods as bundled  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402

VDF = '"Mod"\n{{\n\t"name"\t"{0}"\n\t"id"\t"{1}"\n\t"author"\t"a"\n\t"description"\t"d"\n\t"version"\t"1"\n}}\n'


class Choices(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.game = Path(folder.name)
        (self.game / 'platform/scripts').mkdir(parents=True)
        for patch in (mock.patch.object(redeploy, '_game_closed'), mock.patch.object(redeploy, 'refresh_voices', return_value=[])):
            patch.start()
            self.addCleanup(patch.stop)

    def mod(self, folder, files, ident=None):
        ident = ident or 'Test.' + folder
        root = self.game / 'mods' / folder
        for name, data in {'mod.vdf': VDF.format(folder, ident), **files}.items():
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data.encode() if isinstance(data, str) else data)
        listed = self.game / 'mods/mods.vdf'
        text = redeploy.status_text(listed.read_text() if listed.is_file() else None, ident, True)
        listed.write_bytes(text.encode())

    def choices(self):
        return {c['key']: (c['decide'], c['winner']) for c in redeploy.scan(self.game)['conflicts'] if c['decide']}

    def files(self):
        return {p.relative_to(self.game).as_posix(): p.read_bytes() for p in self.game.rglob('*')
                if p.is_file() and 'RUT-backups' not in p.parts}

    def test_only_files_the_game_reads_and_that_differ_are_a_choice(self):
        same = {'scripts/same.txt': 'x', 'notes/build.json': '1', 'vpk/enable.txt': '1', 'readme.txt': 'a'}
        self.mod('A', {**same, 'scripts/other.txt': 'a'})
        self.mod('B', {**same, 'scripts/other.txt': 'b', 'notes/build.json': '2', 'vpk/enable.txt': '0', 'readme.txt': 'b'})
        self.assertEqual(self.choices(), {'scripts/other.txt': ('file', 'A')})

    def test_shared_file(self):
        self.mod('A', {'scripts/x.txt': 'a', 'scripts/own.txt': 'a'})
        self.mod('B', {'scripts/x.txt': 'b'})
        before = self.files()
        self.assertFalse(redeploy.prefer(self.game, 'A', ['B'])['changed'])
        out = redeploy.prefer(self.game, 'B', ['A'])
        self.assertEqual(out['files_out'], ['mods/A/scripts/x.txt'])
        self.assertEqual(self.choices(), {})
        self.assertEqual({k: v for k, v in before.items() if k != 'mods/A/scripts/x.txt'}, self.files())
        redeploy.rollback(self.game, out['transaction'])
        self.assertEqual(self.files(), before)

    def test_changed_game_file(self):
        self.mod('A', {'overrides/materials/x.vmt': b'\x00a'})
        self.mod('B', {'overrides/materials/x.vmt': b'\x00b'})
        before = self.files()
        settled = lambda: [c['settled'] for c in redeploy.scan(self.game)['conflicts'] if c['decide']]
        self.assertEqual((self.choices(), settled()), ({'materials/x.vmt': ('priority', 'B')}, [False]))
        out = redeploy.prefer(self.game, 'A', ['B'])
        self.assertEqual((self.choices(), settled()), ({'materials/x.vmt': ('priority', 'A')}, [True]))
        redeploy.prefer(self.game, 'B', ['A'])
        self.assertEqual(self.choices(), {'materials/x.vmt': ('priority', 'B')})
        self.assertEqual((self.game / 'mods/B/mod.vdf').read_text().count('overridePriority'), 1)
        with self.assertRaises(FileNotFoundError):
            redeploy.rollback(self.game, 'redeploy-0')
        redeploy.rollback(self.game, redeploy.history(self.game)['transactions'][0]['id'])
        redeploy.rollback(self.game, out['transaction'])
        self.assertEqual(self.files(), before)

    def test_remove(self):
        self.mod('A', {'scripts/x.txt': 'a'})
        self.mod('B', {'scripts/x.txt': 'b'})
        before = self.files()
        out = redeploy.remove(self.game, 'A')
        self.assertFalse((self.game / 'mods/A').exists())
        self.assertEqual([m['folder'] for m in redeploy.scan(self.game)['mods']], ['B'])
        redeploy.rollback(self.game, out['transaction'])
        self.assertEqual(self.files(), before)

    def test_remove_of_a_second_copy_keeps_the_first_on(self):
        self.mod('A', {}, 'Test.Same')
        self.mod('B', {}, 'Test.Same')
        self.assertEqual(self.choices(), {'Test_Same': ('remove', 'A')})
        redeploy.remove(self.game, 'B')
        self.assertEqual([(m['folder'], m['load_state']) for m in redeploy.scan(self.game)['mods']], [('A', 'enabled')])

    def test_remove_of_a_mod_that_comes_with_rut_takes_all_of_it(self):
        self.mod('A', {})
        row = {'id': 'own', 'mods': ['Test.A']}
        with (mock.patch.object(bundled, '_receipt', return_value={'own': {'files': {}}}),
              mock.patch.object(bundled, 'catalog', return_value=({'own': row}, [])),
              mock.patch.object(bundled, 'remove', return_value={'ok': True}) as remove):
            redeploy.remove(self.game, 'A')
        remove.assert_called_once_with(self.game.resolve(), 'own')


if __name__ == '__main__':
    unittest.main()

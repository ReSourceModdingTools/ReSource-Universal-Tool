"""The map of installed mods and plugins. Usage: python tests/installed_map_tests.py"""

from pathlib import Path
import json
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/ReDeploy/scripts'))
import installed_map  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402

VDF = '"Mod"\n{{\n\t"name"\t"{0}"\n\t"id"\t"{1}"\n\t"author"\t"a"\n\t"description"\t"{2}"\n\t"version"\t"1.5"\n}}\n'


class InstalledMap(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.game, self.output = Path(folder.name) / 'game', Path(folder.name) / 'out'
        self.write('r5apex.exe', 'MZ')
        self.write('platform/scripts/x.txt', 'x')

    def write(self, name, text):
        path = self.game / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode())

    def mod(self, folder, ident, files=(), on=True, about=''):
        self.write(f'mods/{folder}/mod.vdf', VDF.format(folder, ident, about))
        for name in files:
            self.write(f'mods/{folder}/{name}', folder)
        listed = self.game / 'mods/mods.vdf'
        listed.write_bytes(redeploy.status_text(listed.read_text() if listed.is_file() else None, ident, on).encode())

    def files(self):
        return {p.relative_to(self.game).as_posix(): p.read_bytes() for p in self.game.rglob('*') if p.is_file()}

    def notes(self, **data):
        self.output.mkdir(exist_ok=True)
        (self.output / 'notes.json').write_text(json.dumps(data), encoding='utf-8')

    def make(self):
        before = self.files()
        out = installed_map.make(self.game, self.output)
        self.assertEqual(self.files(), before)
        return out, *((self.output / n).read_text(encoding='utf-8') for n in ('index.html', 'installed-map.md'))

    def test_every_folder_and_plugin_is_listed(self):
        self.mod('Alpha', 'Test.Alpha', ['scripts/weapons/mp_weapon_x.txt'], about='Says what it does.')
        self.mod('Beta', 'Test.Beta', on=False, about='d')
        self.mod('BetaCopy', 'Test.Beta', about='d')
        self.write('mods/NoMod/readme.txt', 'x')
        self.write('bin/x64_retail/plugin-packages/Unknown.dll', 'not a real plugin')
        out, page, text = self.make()
        counts = out['counts']
        self.assertTrue(out['complete'], out['warnings'])
        self.assertEqual(counts['mods'], 3)
        self.assertEqual(counts['plugins'], 1)
        for name in ('Alpha', 'Beta', 'BetaCopy', 'NoMod', 'Unknown.dll', 'Says what it does.'):
            self.assertIn(name, page)
            self.assertIn(name, text)
        sure = [g['place'] for g in out['could_go'] if g['level'] == 'sure']
        self.assertIn('mods/NoMod', sure)
        self.assertEqual(len([p for p in sure if p.startswith('mods/Beta')]), 1)

    def test_an_unknown_mod_is_described_by_its_content(self):
        self.mod('Fresh', 'Test.Fresh', about='d', files=['scripts/weapons/mp_weapon_x.txt', 'scripts/vscripts/x.nut'])
        out, page, text = self.make()
        self.assertEqual(out['unclear'], ['Fresh'])
        self.assertIn('1 weapon file', text)

    def test_notes_describe_a_mod_and_name_what_it_needs(self):
        self.mod('Fresh', 'Test.Fresh', about='d')
        self.mod('Base', 'Test.Base', on=False, about='d')
        self.notes(mods={'Test.Fresh': {'about': 'Written by hand.', 'group': 'weapons', 'needs': ['Test.Base']}})
        out, page, text = self.make()
        self.assertNotIn('Fresh', out['unclear'])
        self.assertIn('Written by hand.', page)
        self.assertIn('Needed by: Fresh', text)
        self.assertIn('Needs: Base (off)', text)

    def test_the_mod_that_wins_a_shared_file_is_named(self):
        for name in 'AB':
            self.mod(name, 'Test.' + name, ['scripts/x.txt'], about='d')
        winner = redeploy.scan(self.game)['conflicts'][0]['winner']
        self.assertIn(f'1 file, {winner} wins', self.make()[2])

    def test_a_backup_beside_game_files_is_never_called_safe(self):
        self.write('platform/scripts/x.txt.bak', 'the original')
        self.write('mods/mods.vdf', '"ModList"\n{\n}\n')
        rows = [g for g in self.make()[0]['could_go'] if g['place'].startswith('platform')]
        self.assertEqual([g['level'] for g in rows], ['ask'])

    def test_a_mod_with_broken_settings_is_not_called_safe_to_remove(self):
        self.mod('Broken', 'Test.Broken')
        out = self.make()[0]
        self.assertEqual((out['counts']['mods_skipped'], [g['level'] for g in out['could_go']]), (1, ['ask']))

    def test_a_game_without_mods(self):
        out = self.make()[0]
        self.assertEqual((out['counts']['mods'], out['counts']['plugins'], out['complete']), (0, 0, True))

    def test_names_cannot_add_markup(self):
        self.mod('Odd', 'Test.Odd', about='<script>alert(1)</script>')
        self.assertNotIn('<script>alert', self.make()[1])

    def test_output_inside_the_game_is_refused(self):
        before = self.files()
        with self.assertRaises(ValueError):
            installed_map.make(self.game, self.game / 'mods/map')
        self.assertEqual(self.files(), before)


if __name__ == '__main__':
    unittest.main()

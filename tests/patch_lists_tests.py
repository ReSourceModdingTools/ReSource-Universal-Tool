"""The shared patch list of ReDeploy. The lists are made with RePackage."""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
for folder in ('modules/ReDeploy/scripts', 'foundation/scripts'):
    sys.path.insert(0, str(ROOT / folder))
import universal_patch_lists as patch_lists  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402

GUID, PAKS = 0xCFEAD51C0F978EF7, 'paks/Win64'
STOCK = {'ui.rpak': 3, 'common.rpak': 1}


@unittest.skipUnless((ROOT / 'modules/RePackage/repackage/bin/RePackage.exe').is_file(), 'RePackage is not built')
class PatchLists(unittest.TestCase):
    version = 8

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.game = Path(folder.name).resolve() / 'game'
        (self.game / PAKS).mkdir(parents=True)
        (self.game / 'mods').mkdir()
        (self.game / 'mods/mods.vdf').write_text('"ModList"\n{\n\t"Test.One"\t\t"1"\n\t"Test.Two"\t\t"1"\n}\n')
        workspace = self.game.parent / 'workspace'
        workspace.mkdir()
        for tool, target, value in ((redeploy, '_home', Path), (redeploy, '_game_closed', lambda game: None),
                                    (patch_lists.rut_paths, 'WORKSPACE', workspace)):
            patch = mock.patch.object(tool, target, value)
            patch.start()
            self.addCleanup(patch.stop)
        self.made = 0
        self.write(self.game / PAKS / 'patch_master.rpak', STOCK)
        for name in ('ui(03).rpak', 'common(01).rpak'):
            (self.game / PAKS / name).write_bytes(b'patch')
        self.mod('One', {**STOCK, 'level.rpak': 1}, 'level(01).rpak')
        self.mod('Two', {**STOCK, 'common.rpak': 2, 'other.rpak': 1}, 'common(02).rpak', 'other(01).rpak')

    def write(self, path, entries, created=0):
        self.made = max(self.made, created)
        path.write_bytes(patch_lists.package({'route': path.name, 'guid': GUID, 'version': self.version, 'entries': entries, 'after': created}))

    def mod(self, name, entries, *patches, created=0):
        folder = self.game / 'mods' / name
        (folder / PAKS).mkdir(parents=True)
        (folder / 'mod.vdf').write_text(f'"Mod"\n{{\n"id" "Test.{name}"\n"name" "{name}"\n"author" "t"\n"version" "1"\n"description" "t"\n}}\n')
        self.write(folder / PAKS / f'{name.lower()}_patches.rpak', entries, created)
        (folder / PAKS / 'preload.rson').write_text(f'Paks:\n[\n\t"{name.lower()}_patches.rpak"\n]\n')
        for patch in patches:
            (folder / PAKS / patch).write_bytes(b'patch')

    def state(self):
        return {p.relative_to(self.game).as_posix(): p.read_bytes() for p in self.game.rglob('*')
                if p.is_file() and 'RUT-backups' not in p.parts}

    def seen(self):
        """What the game reads: the list that was made last, of the game and the mods that are on."""
        rows = [m['paks']['Win64']['patch_list'] for m in redeploy.scan(self.game)['mods'] if m['load_state'] == 'enabled']
        return patch_lists.used([patch_lists.read(self.game / PAKS / 'patch_master.rpak'), *filter(None, rows)])['entries']

    def told(self):
        return [row for row in redeploy.scan(self.game)['conflicts'] if row['kind'] == 'patch_list']

    def test_both_mods_keep_their_patches(self):
        before = self.state()
        self.assertNotIn('level.rpak', self.seen())  # Two was made last
        row, = self.told()
        self.assertEqual((row['severity'], row['mods']), ('warning', ['One', 'Two']))
        self.assertIn('only the one of Two', row['message'])
        self.assertEqual(redeploy.merge(self.game, dry_run=True)['patches'], {'level.rpak': 1, 'common.rpak': 2, 'other.rpak': 1})
        self.assertEqual(self.state(), before)
        redeploy.merge(self.game)
        both = {'ui.rpak': 3, 'common.rpak': 2, 'level.rpak': 1, 'other.rpak': 1}
        self.assertEqual(self.seen(), both)
        self.assertEqual([row['severity'] for row in self.told()], ['info'])
        self.assertFalse(redeploy.merge(self.game)['changed'])
        for route, data in before.items():
            if route != 'mods/mods.vdf':
                self.assertEqual((self.game / route).read_bytes(), data)

        redeploy.set_enabled(self.game, 'Test.Two', False)  # the list of One is enough
        self.assertEqual(self.seen(), {**STOCK, 'level.rpak': 1})
        self.assertFalse(list((self.game / 'mods').glob('ReSourcePatchLists/**/*.rpak')))
        redeploy.set_enabled(self.game, 'Test.Two', True)
        self.assertEqual(self.seen(), both)
        redeploy.remove(self.game, 'Test.One')
        self.assertEqual(self.seen(), {**STOCK, 'common.rpak': 2, 'other.rpak': 1})
        redeploy.remove(self.game, 'Test.Two')
        self.assertEqual(self.seen(), STOCK)

    def test_a_patch_that_is_gone_is_not_opened(self):
        redeploy.remove(self.game, 'Test.One')
        (self.game / 'mods/Two' / PAKS / 'common(02).rpak').unlink()
        redeploy.merge(self.game)
        self.assertEqual(self.seen(), {**STOCK, 'other.rpak': 1})

    def test_a_list_from_a_clock_that_is_ahead(self):
        self.mod('Late', {**STOCK, 'late.rpak': 1}, 'late(01).rpak', created=1 << 62)
        redeploy.set_enabled(self.game, 'Test.Late', True)
        self.assertEqual(self.seen(), {'ui.rpak': 3, 'common.rpak': 2, 'level.rpak': 1, 'other.rpak': 1, 'late.rpak': 1})

    def test_the_same_patch_file_twice(self):
        (self.game / 'mods/One' / PAKS / 'common(02).rpak').write_bytes(b'another')
        redeploy.merge(self.game)
        row, = [row for row in self.told() if row['severity'] == 'warning']
        self.assertEqual((row['winner'], row['key']), ('One', PAKS + '/common(02).rpak'))


class Titanfall2(PatchLists):
    version = 7


if __name__ == '__main__':
    unittest.main()

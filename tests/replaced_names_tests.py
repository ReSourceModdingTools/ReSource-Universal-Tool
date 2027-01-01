"""An install that gives effects and other assets new names: which other mods use the old ones, and what happens to those mods."""

import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'foundation/scripts'))
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import package_listings  # noqa: E402
import replaced_names  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402

OLD, NEW = 'resource/tf2/set/p_flash', 'resource/tf2/P_Flash_0123abcd'
WEAPON = '\ufeffWeaponData\r\n{\r\n\t"fx_muzzle_flash_view" "%s" // "%s"\r\n\t"x" "%s_big"\r\n}\r\n' % (OLD, OLD, OLD)


def guid(kind, name):
    return '0x' + hashlib.sha256(f'{kind}:{name}'.encode()).hexdigest()[:16]


def listed(host, paks, list_packages=None, folder=None, failed=None):
    """The test paks are lists of names."""
    rows = []
    for pak in paks:
        try:
            rows += [{**row, 'package': str(pak), 'guid': guid(row["type"], row["name"])} for row in json.loads(Path(pak).read_bytes())]
        except ValueError as error:
            if failed is None:
                raise
            failed[pak] = str(error)
    return rows


class Case(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.home = Path(folder.name)
        self.game = self.home / 'game'
        (self.game / redeploy.MODS_DIR).mkdir(parents=True)
        (self.game / redeploy.PAKS_DIR / 'Win64').mkdir(parents=True)
        (self.game / 'r5apex.exe').write_bytes(b'')
        for target, name, value in ((redeploy, '_home', lambda game: Path(game)), (redeploy, '_game_closed', lambda game: None),
                                    (package_listings, 'listed', listed)):
            patch = mock.patch.object(target, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def mod(self, name, assets=(), texts=None, root=None):
        folder = (root or self.game / redeploy.MODS_DIR) / name
        (folder / 'paks/Win64').mkdir(parents=True)
        (folder / 'mod.vdf').write_text(f'"Mod"\n{{\n"id" "{name}"\n"name" "{name}"\n"author" "t"\n"version" "1"\n"description" "t"\n}}\n')
        rows = [{'type': kind, 'name': text, 'dependencies': []} for kind, text in assets]
        (folder / 'paks/Win64/a.rpak').write_text(json.dumps(rows))
        (folder / 'paks/Win64' / redeploy.PAKS['preload_list']).write_text(f'{redeploy.PAKS["preload_key"]}:\n[\n\t"a.rpak"\n]\n')
        for route, text in (texts or {}).items():
            path = folder / route
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(text.encode() if isinstance(text, str) else text)
        return folder

    def sets(self, old=(('efct', OLD),), new=(('efct', NEW),)):
        self.mod('Pack', old)
        return self.mod('Pack', new, root=self.home / 'new')

    def find(self, source, **more):
        return [(r['mod'], r['line'], r['old'], r['new']) for r in replaced_names.find(self.game, {'Pack': source}, **more)]


class Found(Case):
    def test_whole_names_outside_comments_in_any_case(self):
        source = self.sets()
        self.mod('User', texts={'scripts/weapons/w.txt': WEAPON, 'scripts/vscripts/s.gnut': f'// $"{OLD}"\nPrecache( $"{OLD.upper()}" )\n'})
        self.assertEqual(sorted(self.find(source)), [('User', 2, OLD.upper(), NEW), ('User', 3, OLD, NEW)])

    def test_a_name_that_stays_or_that_another_enabled_mod_or_the_game_has_is_no_loss(self):
        user = {'scripts/weapons/w.txt': WEAPON}
        for case in ('stays', 'other', 'own', 'game'):
            with self.subTest(case):
                self.setUp()
                source = self.sets(new=(('efct', NEW), ('efct', OLD)) if case == 'stays' else (('efct', NEW),))
                self.mod('User', [('efct', OLD)] if case == 'own' else (), user)
                if case == 'other':
                    self.mod('Third', [('efct', OLD)])
                if case == 'game':
                    (self.game / redeploy.PAKS_DIR / 'Win64/common.rpak').write_text(json.dumps([{'type': 'efct', 'name': OLD}]))
                self.assertEqual(self.find(source), [])

    def test_an_update_of_the_assets_alone_takes_nothing_from_the_paks_that_stay(self):
        source = self.sets()
        self.mod('User', texts={'scripts/weapons/w.txt': WEAPON})
        self.assertEqual(self.find(source, assets_only=True), [('User', 3, OLD, NEW)])
        for name in ('a.rpak', redeploy.PAKS['preload_list']):
            path = source / 'paks/Win64' / name
            path.with_name(name.replace('a.rpak', 'b.rpak')).write_text(path.read_text().replace('a.rpak', 'b.rpak'))
        (source / 'paks/Win64/a.rpak').unlink()
        self.assertEqual(self.find(source, assets_only=True), [])
        self.assertEqual(self.find(source), [('User', 3, OLD, NEW)])

    def test_the_ways_a_text_names_other_kinds(self):
        self.assertEqual(replaced_names.written('ui', 'resource_a'), ['ui/resource_a.rpak', 'ui/resource_a'])
        self.assertEqual(replaced_names.written('matl', 'material/a/b_rgdu.rpak'), ['a/b_rgdu', 'a/b'])
        source = self.sets([('mdl_', 'mdl/ports/gun_00000001/gun.rmdl'), ('ui', 'resource_a_00000001')],
                           [('mdl_', 'mdl/ports/gun_00000002/gun.rmdl'), ('ui', 'resource_a_00000002')])
        self.mod('User', texts={'scripts/vscripts/s.gnut': 'f( $"mdl/ports/gun_00000001/gun.rmdl", $"ui/resource_a_00000001.rpak" )\n'})
        self.assertEqual({row[3] for row in self.find(source)}, {'mdl/ports/gun_00000002/gun.rmdl', 'ui/resource_a_00000002.rpak'})

    def test_no_new_name_when_it_could_be_several(self):
        source = self.sets(new=[('efct', NEW), ('efct', NEW[:-1] + 'e')])
        self.mod('User', texts={'scripts/weapons/w.txt': WEAPON})
        self.assertEqual(self.find(source), [('User', 3, OLD, '')])

    def test_the_mod_that_held_the_name_decides(self):
        source = self.sets()
        self.mod('Twin', [('efct', 'resource/tf2/twin/p_flash')])
        twin = self.mod('Twin', [('efct', NEW[:-1] + 'e')], root=self.home / 'new')
        self.mod('User', texts={'scripts/weapons/w.txt': WEAPON})
        rows = replaced_names.find(self.game, {'Pack': source, 'Twin': twin})
        self.assertEqual([r['new'] for r in rows], [NEW])

    def test_mods_that_are_made_again_next_and_generated_ones_are_left_out(self):
        source = self.sets()
        self.mod('User', texts={'scripts/weapons/w.txt': WEAPON})
        self.mod(redeploy.OVERRIDES['merge']['folder'], texts={'scripts/weapons/w.txt': WEAPON})
        self.assertEqual(self.find(source, without=['User']), [])

    def test_a_package_that_uses_it_is_named(self):
        source = self.sets()
        folder = self.mod('User')
        (folder / 'paks/Win64/a.rpak').write_text(json.dumps([{'type': 'mdl_', 'name': 'm', 'dependencies': [guid('efct', OLD)]}]))
        self.assertEqual(self.find(source), [('User', None, OLD, NEW)])


class Install(Case):
    def setUp(self):
        super().setUp()
        self.source = self.sets()
        self.user = self.mod('User', texts={'scripts/weapons/w.txt': WEAPON}) / 'scripts/weapons/w.txt'

    def test_a_damaged_pak_or_text_of_another_mod_is_named_and_the_rest_is_checked(self):
        self.user.with_name('bad.txt').write_bytes(b'\xff\xfe\x00')
        (self.mod('Damaged') / 'paks/Win64/a.rpak').write_bytes(b'RPak')
        result = redeploy.install(self.game, self.source, replace=True, other_mods='update', voices=False)
        self.assertTrue(result['ok'])
        self.assertEqual([row['mod'] for row in result['updated_mods']], ['User'])
        for name in ('mods/Damaged/paks/Win64/a.rpak', 'mods/User/scripts/weapons/bad.txt'):
            self.assertEqual(1, len([text for text in result['warnings'] if name in text and 'cannot be read' in text]), result['warnings'])

    def test_a_damaged_pak_of_the_mod_itself_is_not_installed(self):
        (self.source / 'paks/Win64/a.rpak').write_bytes(b'RPak')
        for turned_on in (True, False):
            with self.subTest(turned_on), self.assertRaises(ValueError):
                redeploy.install(self.game, self.source, replace=True, enable=turned_on, other_mods='update', voices=False)
        self.assertIn(OLD, (self.game / redeploy.MODS_DIR / 'Pack/paks/Win64/a.rpak').read_text())

    def state(self):
        return {p.relative_to(self.game).as_posix(): p.read_bytes() for p in (self.game / redeploy.MODS_DIR).rglob('*') if p.is_file()}

    def install(self, **more):
        return redeploy.install(self.game, self.source, replace=True, voices=False, **more)

    def test_nothing_changes_without_an_answer(self):
        before = self.state()
        with self.assertRaises(replaced_names.Question) as stop:
            self.install()
        self.assertEqual(self.state(), before)
        text = f'User, scripts/weapons/w.txt line 3: {OLD} becomes {NEW}'
        self.assertIn(text, str(stop.exception))
        self.assertEqual(redeploy.failed(stop.exception)['question']['lines'], [text])
        plan = self.install(dry_run=True)
        self.assertEqual((plan['ok'], [c['message'] for c in plan['collisions'] if c['kind'] == 'replaced_name']), (True, [text]))
        self.assertEqual(self.state(), before)

    def test_yes_changes_the_name_only_and_rollback_puts_it_back(self):
        before = self.state()
        done = self.install(other_mods='update')
        self.assertEqual(self.user.read_bytes(), WEAPON.replace(f'"{OLD}" //', f'"{NEW}" //').encode())
        self.assertTrue(any('User' in text for text in done['warnings']))
        redeploy.rollback(self.game, done['transaction'])
        self.assertEqual({k: v for k, v in self.state().items() if k in before}, before)

    def test_no_installs_and_names_what_stays(self):
        done = self.install(other_mods='keep')
        self.assertEqual(self.user.read_bytes(), WEAPON.encode())
        self.assertTrue(any(OLD in text for text in done['warnings']))

    def test_a_mod_rut_made_is_no_question_and_is_not_edited(self):
        with mock.patch.object(replaced_names, '_made_by_rut', return_value=True):
            self.install()
            self.assertEqual(self.user.read_bytes(), WEAPON.encode())


if __name__ == '__main__':
    unittest.main()

"""Overrides several mods share are merged into 1 generated mod. Usage: python tests/mod_merge_tests.py"""

from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/ReDeploy/scripts'))
import universal_mod_merge as modmerge  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402
from universal_transactions import keeping  # noqa: E402
from weapon_config import parse_keyvalues  # noqa: E402

BASE = 'classes\n{\n\timport\t"a.txt"\n\timport\t"b.txt" // keep\n}\n'
WEAPON = 'WeaponData\n{\n\t"damage" "10"\n\t"ammo" "5"\n\t"old" "1"\n\tMods\n\t{\n\t\tscope { "zoom" "2" }\n\t}\n}\n'


def values(text):
    def walk(nodes):
        return [(n.key.value, n.value.value if n.value is not None else walk(n.children)) for n in nodes]

    return walk(parse_keyvalues(text).nodes)


class Scripts(unittest.TestCase):
    def test_declarations_of_all_mods_come_before_all_functions(self):
        base = 'global function Init\r\n\r\nstruct\r\n{\r\n\tint a\r\n} file\r\n\r\n// Starts it.\r\nvoid function Init()\r\n{\r\n}\r\n'
        block = 'global function {0}\r\nvoid function {0}()\r\n{{\r\n\tprintt( "global }} {{" )\r\n}}\r\n'
        one = base.replace('} file\r\n', '} file\r\n' + block.format('One'))
        two = base + block.format('Two') + '#if CLIENT\r\nglobal enum eTwo\r\n{\r\n\tA,\r\n}\r\n#endif\r\n'
        three = base.replace('// Starts', block.format('Three') + '// Starts')
        data, clashes = modmerge.merge_files(base.encode(), [(n, t.encode()) for n, t in (('1', one), ('2', two), ('3', three))], False, True)
        text = data.decode()
        self.assertEqual(clashes, [])
        last = max(text.rindex('global function'), text.index('global enum'))
        self.assertLess(last, text.index('void function'))
        self.assertIn('#if CLIENT\r\nglobal enum eTwo\r\n{\r\n\tA,\r\n}\r\n#endif\r\n', text)
        self.assertEqual(sorted(text.replace('#if CLIENT\r\n#endif\r\n', '').split('\r\n')),
                         sorted((base + block.format('One') + block.format('Two') + block.format('Three')
                                 + '#if CLIENT\r\nglobal enum eTwo\r\n{\r\n\tA,\r\n}\r\n#endif\r\n').split('\r\n')))
        self.assertEqual(modmerge.globals_first(text, base), text)
        self.assertEqual(modmerge.globals_first(one, one), one)  # what the game's file has stays


class KeyValues(unittest.TestCase):
    def test_unchanged_side_gives_the_other(self):
        other = WEAPON.replace('"10"', '"20"').replace('\t"old" "1"\n', '')
        self.assertEqual(modmerge.merge_keyvalues(WEAPON, WEAPON, other), (other, []))
        self.assertEqual(modmerge.merge_keyvalues(WEAPON, other, WEAPON), (other, []))
        self.assertEqual(modmerge.merge_keyvalues(WEAPON, other, other), (other, []))

    def test_both_sides_are_kept(self):
        ours = WEAPON.replace('"5"', '"6"').replace('\tMods\n\t{\n', '\tMods\n\t{\n\t\tgrip { "kick" "1" }\n')
        theirs = WEAPON.replace('"10"', '"20"').replace('"zoom" "2"', '"zoom" "2" "fov" "3"').replace('\t"old" "1"\n', '')
        text, clashes = modmerge.merge_keyvalues(WEAPON, ours, theirs)
        self.assertEqual(clashes, [])
        self.assertEqual(values(text), [('WeaponData', [
            ('damage', '20'), ('ammo', '6'),
            ('Mods', [('grip', [('kick', '1')]), ('scope', [('zoom', '2'), ('fov', '3')])]),
        ])])

    def test_lists_keep_every_addition_and_their_order(self):
        ours = BASE.replace('// keep\n', '// keep\n\timport\t"ours.txt"\n')
        theirs = BASE.replace('\timport\t"b.txt"', '\timport\t"x.txt"\n\timport\t"y.txt"\n\timport\t"b.txt"')
        text, clashes = modmerge.merge_keyvalues(BASE, ours, theirs)
        self.assertEqual(clashes, [])
        self.assertEqual([v for _, v in values(text)[0][1]], ['a.txt', 'x.txt', 'y.txt', 'b.txt', 'ours.txt'])
        self.assertIn('// keep', text)

    def test_clash_goes_to_the_later_mod_and_is_reported(self):
        ours, theirs = WEAPON.replace('"10"', '"11"'), WEAPON.replace('"10"', '"12"')
        text, clashes = modmerge.merge_keyvalues(WEAPON, ours, theirs)
        self.assertEqual((text, clashes), (theirs, ['WeaponData/damage']))
        gone = WEAPON.replace('\t"damage" "10"\n', '')
        self.assertEqual(modmerge.merge_keyvalues(WEAPON, ours, gone), (gone, ['WeaponData/damage']))
        text, clashes = modmerge.merge_keyvalues(WEAPON, gone, theirs)
        self.assertEqual(clashes, ['WeaponData/damage'])
        self.assertIn(('damage', '12'), values(text)[0][1])


class Lines(unittest.TestCase):
    def test_separate_changes_and_clash(self):
        base = 'a\nb\nc\nd\ne\n'
        self.assertEqual(modmerge.merge_lines(base, 'a\nB\nc\nd\ne\n', 'a\nb\nc\nd\nE\nf\n'), ('a\nB\nc\nd\nE\nf\n', []))
        self.assertEqual(modmerge.merge_lines(base, 'a\nX\nc\nd\ne\n', 'a\nY\nc\nd\ne\n'), ('a\nY\nc\nd\ne\n', ['lines 2 to 2']))
        self.assertEqual(modmerge.merge_lines(base, base, 'a\n'), ('a\n', []))

    def test_bytes_survive(self):
        for raw in (b'\xef\xbb\xbfa\r\n', b'\xff\xfea\0', b'a\xff\n', b'plain'):
            self.assertEqual(modmerge.encode(*modmerge.decode(raw)), raw)


class Install(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.top = Path(folder.name).resolve()
        self.game = self.top / 'game'
        self.write(self.game / 'platform/scripts/classes.txt', BASE)
        self.write(self.game / 'platform/scripts/w.txt', WEAPON)
        self.write(self.game / 'mods/mods.vdf', '"ModList"\n{\n}\n')
        for target, value in (('_home', lambda p: Path(p)), ('_game_closed', lambda game: None)):
            patch = mock.patch.object(redeploy, target, value)
            patch.start()
            self.addCleanup(patch.stop)

    def write(self, path, text):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode())

    def mod(self, name, priority, files):
        self.write(self.top / name / 'mod.vdf', f'"Mod"\n{{\n"id" "{name}"\n"name" "{name}"\n"author" "t"\n"version" "1"\n'
                                                f'"description" "t"\n"overridePriority" "{priority}"\n}}\n')
        for route, text in files.items():
            self.write(self.top / name / 'overrides' / route, text)
        value = redeploy.install(self.game, self.top / name)
        self.assertTrue(value['ok'], value)
        return value

    def state(self):
        return {p.relative_to(self.game).as_posix(): p.read_bytes() for p in self.game.rglob('*')
                if p.is_file() and 'RUT-backups' not in p.parts}

    @keeping(True)
    def test_round_trip(self):
        merged = self.game / 'mods/ReSourceMergedOverrides'
        self.mod('ModOne', 5, {'scripts/w.txt': WEAPON.replace('"10"', '"20"'), 'scripts/new.txt': 'x { a 1 }'})
        self.assertFalse(merged.exists())
        before = self.state()
        value = self.mod('ModTwo', 1, {'scripts/w.txt': WEAPON.replace('"5"', '"6"'), 'scripts/new.txt': 'x { b 1 }'})
        rows = {row['path']: row for row in value['merged']}
        self.assertEqual(rows['scripts/w.txt']['mods'], ['ModTwo', 'ModOne'])
        self.assertFalse(rows['scripts/new.txt']['merged'])
        text = (merged / 'overrides/scripts/w.txt').read_text()
        self.assertEqual(text, WEAPON.replace('"10"', '"20"').replace('"5"', '"6"'))
        self.assertFalse((merged / 'overrides/scripts/new.txt').exists())
        scan = redeploy.scan(self.game)
        own = next(m for m in scan['mods'] if m['id'] == 'ReSource.MergedOverrides')
        self.assertEqual((own['enabled'], own['override_priority']), (True, 6))
        rows = {c['key']: c for c in scan['conflicts'] if c['kind'] == 'override_file'}
        self.assertEqual(rows['scripts/w.txt']['winner'], own['folder'])
        self.assertEqual((rows['scripts/w.txt']['severity'], rows['scripts/new.txt']['severity']), ('info', 'warning'))
        self.assertFalse(redeploy.merge(self.game)['changed'])

        off = redeploy.set_enabled(self.game, 'ModTwo', False)
        self.assertFalse((merged / 'mod.vdf').exists())
        self.assertEqual(off['merged'], [])
        redeploy.rollback(self.game, off['transaction'])
        self.assertEqual((merged / 'overrides/scripts/w.txt').read_text(), text)
        redeploy.rollback(self.game, value['transaction'])
        self.assertEqual(self.state(), before)

    def test_more_sound_files_than_the_game_opens_are_told_before_the_install(self):
        def bank(root, name):
            for tail in ('.mbnk', '.mbnk_digest', '_stream.mstr', '_english.mstr', '_french.mstr'):
                self.write(root / f'audio/ship/{name}{tail}', name)

        bank(self.game, 'general')
        self.write(self.game / 'audio/ship/general_stream_patch_1.mstr', '')
        self.write(self.game / 'platform/scripts/audio/banks.rson', '// name: "no"\n{\n    name: "general"\n}\n')
        self.assertEqual(redeploy.scan(self.game)['sound_files']['open'], 4)
        with mock.patch.dict(redeploy.SOUNDS, max_open_files=7):
            for name, told in (('ModOne', []), ('ModTwo', ['sound_files'])):
                pack = self.top / name
                bank(pack, 'general_' + name.lower())
                self.write(pack / f'mods/{name}/scripts/audio/banks.rson', f'{{\n    name: "general_{name.lower()}"\n}}\n')
                self.write(pack / f'mods/{name}/mod.vdf', f'"Mod"\n{{\n"id" "{name}"\n"name" "{name}"\n"author" "t"\n"version" "1"\n"description" "t"\n}}\n')
                plan = redeploy.install_plan(self.game, pack)
                self.assertEqual([c['kind'] for c in plan['collisions']], told)
                self.assertTrue(redeploy.install(self.game, pack)['ok'])
            state = redeploy.scan(self.game)
            self.assertEqual(state['sound_files']['open'], 10)
            self.assertIn('sound_files', [c['kind'] for c in state['conflicts']])
            redeploy.set_enabled(self.game, 'ModOne', False)
            self.assertNotIn('sound_files', [c['kind'] for c in redeploy.scan(self.game)['conflicts']])

    def test_game_file_change_is_picked_up(self):
        self.mod('ModOne', 0, {'scripts/classes.txt': BASE.replace('}\n', '\timport "one.txt"\n}\n')})
        self.mod('ModTwo', 0, {'scripts/classes.txt': BASE.replace('}\n', '\timport "two.txt"\n}\n')})
        text = (self.game / 'mods/ReSourceMergedOverrides/overrides/scripts/classes.txt').read_text()
        self.assertEqual(sorted(v for _, v in values(text)[0][1]), ['a.txt', 'b.txt', 'one.txt', 'two.txt'])
        self.write(self.game / 'mods/ModTwo/overrides/scripts/classes.txt', BASE)
        self.assertTrue(redeploy.merge(self.game, dry_run=True)['changed'])
        self.assertTrue(redeploy.merge(self.game)['changed'])
        self.assertNotIn('two.txt', (self.game / 'mods/ReSourceMergedOverrides/overrides/scripts/classes.txt').read_text())


if __name__ == '__main__':
    unittest.main()

"""Overrides several mods share are merged into 1 generated mod. Usage: python tests/mod_merge_tests.py"""

from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/ReDeploy/scripts'))
import universal_mod_merge as modmerge  # noqa: E402
import universal_mod_rebase as modrebase  # noqa: E402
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

    def test_a_change_that_holds_the_other_one_keeps_what_it_adds(self):
        base, short, full = 'a\nx\ny\nb\n', 'a\nX\ny\nb\n', 'a\nX\nguard\ny\nb\n'
        for first, last in ((short, full), (full, short)):
            self.assertEqual(modmerge.merge_lines(base, first, last), (full, []))
        for other in ('a\nX\nb\n', 'a\nZ\ny\nb\n'):  # takes a line out, or changes it in another way: the last mod wins
            self.assertEqual(modmerge.merge_lines(base, full, other), (other, ['lines 2 to 3' if 'y' not in other else 'lines 2 to 2']))


class Mods(unittest.TestCase):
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


class Install(Mods):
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
        record = values((merged / modmerge.MERGED_FOR).read_text())  # the plugin of the game leaves out a merge of other mods
        self.assertEqual(len(record), 1)
        self.assertEqual(record[0][0], 'MergedFor')
        ids = {m['folder'].rsplit('/', 1)[-1]: m['id'].casefold() for m in redeploy.scan(self.game)['mods']}
        self.assertEqual(record[0][1], [('scripts/w.txt', f"{ids['ModTwo']}|{ids['ModOne']}")])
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

    def test_a_merge_of_other_mods_is_made_again(self):
        """mods.vdf edited by hand, as the game's own menu and the user do it: the scripts of a mod that is off leave the merge."""
        for name in ('One', 'Two', 'Three'):
            self.mod('Mod' + name, 0, {'scripts/classes.txt': BASE.replace('}\n', f'\timport "{name.lower()}.txt"\n}}\n')})
        status, folder = self.game / 'mods/mods.vdf', self.game / 'mods/ReSourceMergedOverrides'
        merged, record = folder / 'overrides/scripts/classes.txt', folder / 'merged_for.vdf'
        whole, text, was = merged.read_bytes(), status.read_bytes(), record.read_bytes()

        def renewed(want):
            value = redeploy.renew(self.game)
            self.assertEqual((value['changed'], value['other_mods']), (bool(want), want))
            self.assertFalse(redeploy.renew(self.game)['changed'])

        renewed([])
        off = redeploy.status_text(text.decode(), 'ModTwo', False).encode()
        status.write_bytes(off)
        self.assertEqual([row for row in redeploy.scan(self.game)['older_scripts']], ['merged from other mods: scripts/classes.txt'])
        renewed(['scripts/classes.txt'])
        self.assertNotIn(b'two.txt', merged.read_bytes())
        self.assertIn(b'three.txt', merged.read_bytes())
        status.write_bytes(redeploy.status_text(status.read_text(), 'ModThree', False).encode())  # only 1 is left: nothing to share
        renewed(['scripts/classes.txt'])
        self.assertFalse(merged.exists())
        status.write_bytes(text)
        renewed(['scripts/classes.txt'])
        self.assertEqual((merged.read_bytes(), record.read_bytes()), (whole, was))
        for damage in (None, b'"MergedFor" {'):  # a merge from before the record, or a damaged one
            record.unlink() if damage is None else record.write_bytes(damage)
            renewed(['scripts/classes.txt'])
            self.assertEqual(record.read_bytes(), was)
        status.write_bytes(redeploy.status_text(text.decode(), 'ReSource.MergedOverrides', False).encode())
        renewed(['ReSourceMergedOverrides'])
        self.assertEqual(status.read_bytes(), text)

    def test_a_list_that_the_game_cannot_load_is_told_before_the_start(self):
        ai = 'scripts/aibehavior/'
        self.write(self.game / 'platform' / ai / 'behaviors.txt', 'behavior_own\n')
        self.write(self.game / 'platform' / ai / 'behavior_own.txt', 'x\n')
        self.assertEqual(redeploy.merge(self.game)['warnings'], [])
        told = self.mod('ModOne', 0, {ai + 'behaviors.txt': 'behavior_new\n'})['warnings']
        self.assertEqual([[name in line for name in ('behavior_new', 'behavior_own')] for line in told], [[True, False], [False, True]])
        self.assertEqual(redeploy.merge(self.game)['warnings'], told)
        self.assertEqual(redeploy.renew(self.game)['warnings'], told)
        redeploy.set_enabled(self.game, 'ModOne', False)
        self.assertEqual(redeploy.merge(self.game)['warnings'], [])
        redeploy.set_enabled(self.game, 'ModOne', True)
        self.write(self.game / 'mods/ModOne/overrides' / ai / 'behaviors.txt', 'behavior_own\nbehavior_new\n')
        self.write(self.game / 'mods/ModOne/overrides' / ai / 'behavior_new.txt', 'x\n')
        self.assertEqual(redeploy.merge(self.game)['warnings'], [])


class NameLists(Mods):
    """scripts/aibehavior/behaviors.txt and scripts/aisettings/classes.txt: the game ends on a listed name without its file."""

    AI, SETTINGS = 'scripts/aibehavior/', 'scripts/aisettings/'

    def setUp(self):
        super().setUp()
        self.write(self.game / 'platform' / self.AI / 'behaviors.txt', ''.join(f'behavior_{n}\n' for n in 'abc'))
        for name in 'abc':
            self.write(self.game / 'platform' / self.AI / f'behavior_{name}.txt', 'x\n')

    def brings(self, folder, *new, lost=''):
        """A mod made from this game with these behaviors added and some of the game's taken out."""
        listed = [f'behavior_{n}' for n in 'abc' if n not in lost] + [f'behavior_{n}' for n in new]
        self.mod(folder, 0, {self.AI + 'behaviors.txt': '\n'.join(listed) + '\n', **{f'{self.AI}behavior_{n}.txt': 'x\n' for n in new}})
        modrebase.carry(self.game / 'mods' / folder, self.game, redeploy.OVERRIDES)

    def listed(self, folder='ReSourceMergedOverrides', route=AI + 'behaviors.txt'):
        return (self.game / 'mods' / folder / 'overrides' / route).read_text().split()

    def test_the_lists_of_several_mods_become_1_with_each_name_once(self):
        self.brings('ModOne', 'd', 'e', lost='c')
        self.brings('ModTwo', 'e', 'f', 'g')
        self.brings('ModThree', 'd', 'g')
        said = redeploy.merge(self.game)
        self.assertEqual(said['warnings'], [])
        self.assertEqual(sorted(self.listed()), [f'behavior_{n}' for n in 'abcdefg'])
        self.assertIn('behavior_c', self.listed('ModOne'))  # a name of the game with a file is never lost, also from a mod made here
        self.assertFalse(redeploy.merge(self.game)['changed'])

    def test_a_mod_that_does_not_say_what_it_was_made_from_is_left_alone(self):
        self.brings('ModOne', 'd')
        self.mod('Foreign', 0, {self.AI + 'behaviors.txt': 'behavior_a\nbehavior_f\n', self.AI + 'behavior_f.txt': 'x\n'})
        root = self.game / 'mods/Foreign'
        before = {p: p.read_bytes() for p in root.rglob('*') if p.is_file()}
        self.write(self.game / 'platform' / self.AI / 'behaviors.txt', 'behavior_a\nbehavior_b\nbehavior_c\nbehavior_new\n')  # the game was updated
        self.write(self.game / 'platform' / self.AI / 'behavior_new.txt', 'x\n')
        redeploy.merge(self.game)
        self.assertEqual({p: p.read_bytes() for p in root.rglob('*') if p.is_file()}, before)
        self.assertEqual(sorted(self.listed()), sorted(f'behavior_{n}' for n in ('a', 'b', 'c', 'd', 'f', 'new')))

    def test_names_of_another_game_come_only_with_their_files(self):
        def classes(*found):
            return 'classes\n{\n' + ''.join(f'\timport {n}.txt\n' for n in found) + '}\n'

        other = self.game.parent / 'other'
        self.write(other / 'platform' / self.AI / 'behaviors.txt', 'behavior_a\nbehavior_x\n')
        for name in 'ax':
            self.write(other / 'platform' / self.AI / f'behavior_{name}.txt', 'x\n')
        for root, listed in ((other, ('npc_a', 'npc_x')), (self.game, ('npc_a',))):
            self.write(root / 'platform' / self.SETTINGS / 'classes.txt', classes(*listed))
            for name in listed:
                self.write(root / 'platform' / self.SETTINGS / f'{name}.txt', f'"BehaviorSelector" "behavior_{name[-1]}"\n')
        mod = {self.AI + 'behaviors.txt': 'behavior_a\nbehavior_x\nbehavior_mine\n', self.AI + 'behavior_mine.txt': 'x\n',
               self.SETTINGS + 'classes.txt': classes('npc_a', 'npc_x', 'npc_mine', 'npc_of_x', 'npc_lost'),
               self.SETTINGS + 'npc_mine.txt': '"BehaviorSelector" "behavior_mine"\n',
               self.SETTINGS + 'npc_of_x.txt': '#base "npc_mid.txt"\n', self.SETTINGS + 'npc_mid.txt': '"BehaviorSelector" "behavior_x"\n',
               self.SETTINGS + 'npc_lost.txt': '#base "npc_x.txt"\n'}
        for route, text in mod.items():
            self.write(self.top / 'ModOne/overrides' / route, text)
        modrebase.carry(self.top / 'ModOne', other, redeploy.OVERRIDES)
        said = ' '.join(self.mod('ModOne', 0, mod)['warnings'])
        self.assertEqual(sorted(self.listed('ModOne')), ['behavior_a', 'behavior_b', 'behavior_c', 'behavior_mine'])
        self.assertEqual([w for w in self.listed('ModOne', self.SETTINGS + 'classes.txt') if w.startswith('npc_')], ['npc_a.txt', 'npc_mine.txt'])
        for name in ('behavior_x', 'npc_x', 'npc_of_x', 'npc_lost'):
            self.assertIn(name, said)

class GameLacks(Mods):
    """What another build of the game has in another script, or not at all."""

    V = 'scripts/vscripts/'

    def test_an_added_function_brings_what_it_calls_and_only_that(self):
        route = self.V + 'sh_utility_all.gnut'
        self.write(self.game / 'platform' / route, 'globalize_all_functions\n\nvoid function ShUtilityAll_Init()\n{\n}\n')
        script = 'void function Mine_Init()\n{\n\tbool ok = SafeCallFunctionBool( "Other", false )\n}\n'
        self.write(self.top / 'ModOne' / self.V / 'sh_mine.gnut', script)
        self.write(self.top / 'ModOne/overrides/scripts/w.txt', WEAPON.replace('1', '2'))
        modrebase.carry(self.top / 'ModOne', self.game, redeploy.OVERRIDES)
        self.mod('ModOne', 0, {})
        made = modrebase.names.MAKES.findall((self.game / 'mods/ModOne/overrides' / route).read_text())
        self.assertEqual(sorted(made), ['ResourceCallByName', 'ResourceCallByNameText', 'SafeCallFunctionBool', 'ShUtilityAll_Init'])
        self.assertFalse(redeploy.merge(self.game)['changed'])

    def test_a_type_that_the_game_keeps_to_1_script_is_opened_for_the_mod_that_reads_it(self):
        route, other = self.V + 'sh_menu.gnut', self.V + 'sh_other.gnut'
        types = 'enum eKind\n{\n\tnone,\n\tone\n}\n\nstruct Option\n{\n\tint kind\n}\n'
        self.write(self.game / 'platform' / route, 'void function First()\n{\n}\n\n' + types + '\nconst int SPIN = 1\n\nOption function Make()\n{\n\tOption a\n\treturn a\n}\n')
        self.write(self.game / 'platform' / other, 'void function Other()\n{\n}\n')
        self.write(self.game / 'platform/scripts/vscripts/scripts.rson', 'When: "CLIENT"\nScripts:\n[\n\tsh_menu.gnut\n\tsh_other.gnut\n]\n')
        script = 'void function Mine()\n{\n\tOption a\n\ta.kind = eKind.one\n\tint SPIN = 2\n\ta.kind = SPIN\n}\n'
        self.write(self.top / 'ModOne' / self.V / 'sh_mine.gnut', script)
        self.write(self.top / 'ModOne' / self.V / 'scripts.rson', 'When: "CLIENT"\nScripts:\n[\n\tsh_mine.gnut\n]\n')
        modrebase.carry(self.top / 'ModOne', self.game, redeploy.OVERRIDES)
        (self.top / 'ModOne' / modrebase.BASES).exists() or (self.top / 'ModOne' / modrebase.BASES).write_bytes(modrebase.packed({}))
        self.mod('ModOne', 0, {})
        redeploy.merge(self.game)
        text = (self.game / 'mods/ModOne/overrides' / route).read_text()
        self.assertEqual((text.count('global enum eKind'), text.count('global struct Option'), text.count('global const')), (1, 1, 0))
        self.assertLess(text.index('global struct Option'), text.index('void function First'))
        self.assertFalse((self.game / 'mods/ModOne/overrides' / other).exists())
        self.assertFalse(redeploy.merge(self.game)['changed'])

    def test_names_that_the_game_does_not_register_come_once_and_in_1_order(self):
        route, body = self.V + '_remote_functions_mp.gnut', 'void function RemoteFunctions_Init_Begin()\n{\n\t_RegisteringFunctions = true\n%s\n}\n'
        self.write(self.game / 'platform' / route, body % '\tRegisterServerVar( "respawnAvailableBits", 0 )')
        reads = {'ModOne': 'a = GetSoulNet( "coreAvailableFrac" )', 'ModTwo': 'a = level.nv.titanAvailableBits', 'ModThree': 'a = coreAvailableFrac'}
        for mod, line in reads.items():
            self.write(self.top / mod / self.V / f'{mod}.nut', f'void function {mod}_Init()\n{{\n\t{line}\n\tb = "ServerCallback_EjectConfirmed"\n}}\n'
                       if mod == 'ModOne' else f'void function {mod}_Init()\n{{\n\t{line}\n}}\n')
            self.write(self.top / mod / 'overrides/scripts/w.txt', WEAPON.replace('1', '2'))
            modrebase.carry(self.top / mod, self.game, redeploy.OVERRIDES)
        with redeploy.batch(self.game):  # 1 merge for all
            for mod in reads:
                self.mod(mod, 0, {})
        self.assertFalse((self.game / 'mods/ModThree/overrides' / route).exists())
        merged = self.game / 'mods/ReSourceMergedOverrides/overrides' / route
        texts = [(self.game / f'mods/{mod}/overrides' / route).read_text() for mod in ('ModOne', 'ModTwo')] + ([merged.read_text()] if merged.exists() else [])
        for text in texts:
            self.assertEqual([text.count(f'( "{name}"') for name in ('coreAvailableFrac', 'titanAvailableBits', 'respawnAvailableBits', 'ServerCallback_EjectConfirmed')], [1, 1, 1, 0])
            self.assertEqual(text, texts[0])
        self.assertFalse(redeploy.merge(self.game)['changed'])

    def test_each_mod_brings_the_names_it_uses_itself_as_another_can_be_switched_off(self):
        route, line = self.V + '_remote_functions_mp.gnut', '\tRegisterNetworkedVariable( "coreAvailableFrac", SNDC_TITAN_SOUL, SNVT_FLOAT_RANGE, 0.0, 0.0, 1.0 )\n'
        body = 'void function RemoteFunctions_Init_Begin()\n{\n\t_RegisteringFunctions = true\n%s\n}\n'
        self.write(self.game / 'platform' / route, body % '')
        self.write(self.top / 'ModOne/overrides' / route, body % line)  # as an earlier install left it
        for mod in ('ModOne', 'ModTwo'):
            self.write(self.top / mod / self.V / f'{mod}.nut', f'void function {mod}_Init()\n{{\n\ta = GetSoulNet( "coreAvailableFrac" )\n}}\n')
            self.write(self.top / mod / 'overrides/scripts/w.txt', WEAPON.replace('1', '2'))
            modrebase.carry(self.top / mod, self.game, redeploy.OVERRIDES)
            self.mod(mod, 0, {})
        redeploy.merge(self.game)
        texts = [(self.game / f'mods/{mod}/overrides' / route).read_text() for mod in ('ModOne', 'ModTwo')]
        self.assertEqual(texts[0], texts[1])
        self.assertEqual([texts[0].count(f'( "{name}"') for name in ('coreAvailableFrac', 'titanAvailableBits')], [1, 1])
        self.assertFalse(redeploy.merge(self.game)['changed'])

    def test_an_override_equal_to_the_file_it_was_made_from_gives_the_files_of_the_game(self):
        route, other = self.V + 'sh_leech.gnut', self.top / 'other'
        made, own = 'void function Leech()\n{\n\tint pose = 1\n}\n', 'void function Leech()\n{\n\tint pose = 2\n\tint more = 3\n}\n'
        self.write(other / 'platform' / route, made)
        self.write(self.game / 'platform' / route, own)
        self.write(self.top / 'ModOne/overrides' / route, made)
        modrebase.carry(self.top / 'ModOne', other, redeploy.OVERRIDES)
        self.mod('ModOne', 0, {})
        redeploy.merge(self.game)
        path = self.game / 'mods/ModOne/overrides' / route
        self.assertEqual(path.read_text() if path.exists() else own, own)
        self.assertFalse(redeploy.merge(self.game)['changed'])

    def test_names_of_an_enum_that_the_game_lacks_come_once_at_the_end(self):
        route, own = self.V + 'sh_damage_types.nut', ['invalid', 'heatwave', 'mp_last']
        self.write(self.game / 'platform' / route, 'global enum eDamageSourceId\n{\n\t' + '\n\t'.join(own) + '\n}\n')
        for mod, name in (('ModOne', 'mp_titanweapon_meteor'), ('ModTwo', 'mp_titanweapon_sniper')):
            self.write(self.top / mod / self.V / f'{mod}.nut', f'void function {mod}_Init()\n{{\n\tint a = eDamageSourceId.{name}\n}}\n')
            self.write(self.top / mod / 'overrides' / route, 'global enum eDamageSourceId\n{\n\t' + '\n\t'.join(['invalid', mod, *own[1:]]) + '\n}\n')
            modrebase.carry(self.top / mod, self.game, redeploy.OVERRIDES)
            self.mod(mod, 0, {})
        redeploy.merge(self.game)
        text = (self.game / 'mods/ReSourceMergedOverrides/overrides' / route).read_text()
        found = [line.strip() for line in text.split('{')[1].split('}')[0].split('\n') if line.strip()]
        self.assertEqual(len(found), len(set(found)))
        self.assertEqual(sorted(found[:5]), sorted([*own, 'ModOne', 'ModTwo']))
        self.assertIn('mp_titanweapon_meteor', found[5:])
        self.assertIn('mp_titanweapon_sniper', found[5:])
        self.assertFalse(redeploy.merge(self.game)['changed'])

    def test_a_declaration_below_a_function_in_an_installed_mod_goes_up(self):
        route = self.V + 'cl_x.gnut'
        self.write(self.game / 'platform' / route, 'void function Own()\n{\n}\n')
        self.write(self.top / 'ModOne/overrides' / route, 'void function Own()\n{\n}\n\nglobal function Mine\n\nvoid function Mine()\n{\n}\n')
        modrebase.carry(self.top / 'ModOne', self.game, redeploy.OVERRIDES)
        self.mod('ModOne', 0, {})
        redeploy.merge(self.game)
        text = (self.game / 'mods/ModOne/overrides' / route).read_text()
        self.assertLess(text.index('global function Mine'), text.index('void function Own'))

    def test_a_shared_variable_that_the_game_moved_is_declared_once(self):
        old, new = self.V + 'cl_old.gnut', self.V + 'cl_new.gnut'
        base = 'global int Kept = 1\nglobal bool Moved = false\n\nvoid function Old()\n{\n\tif ( Moved )\n\t\treturn\n}\n'
        other = self.top / 'other'
        self.write(other / 'platform' / old, base)
        self.write(self.game / 'platform' / old, base.replace('global bool Moved = false\n', ''))
        self.write(self.game / 'platform' / new, 'global bool Moved = false\n')
        self.write(self.top / 'ModOne/overrides' / old, base.replace('false\n', 'false\nglobal array<int> Mine = []\n', 1))
        modrebase.carry(self.top / 'ModOne', other, redeploy.OVERRIDES)
        self.mod('ModOne', 0, {})
        text = (self.game / 'mods/ModOne/overrides' / old).read_text()
        self.assertNotIn('global bool Moved', text)
        self.assertIn('global array<int> Mine', text)
        self.assertIn('global int Kept', text)


class ScriptLists(unittest.TestCase):
    def test_no_side_loads_a_script_twice(self):
        import universal_script_names as names
        sides = ['SERVER', 'CLIENT', 'UI']
        block = 'When: "{}"\nScripts:\n[\n\t{}\n]\n'
        stock = block.format('SERVER', 'own.nut') + block.format('SERVER', 'own.nut')
        text = stock + block.format('CLIENT', 'a.nut') + block.format('CLIENT || UI', 'a.nut\n\tb.nut')
        self.assertEqual(names.listed_once(stock, stock, sides), stock)
        once = names.listed_once(text, stock, sides)
        blocks = [(when, [name for name, _ in rows]) for when, rows, _ in names._list_blocks(once)]
        self.assertEqual(blocks[2:], [('CLIENT', ['a.nut']), ('CLIENT||UI', ['b.nut']), ('UI', ['a.nut'])])
        self.assertEqual(names.listed_once(once, stock, sides), once)


class ScriptFaults(unittest.TestCase):
    """The check of a game's scripts with mods."""

    def setUp(self):
        sys.path.insert(0, str(ROOT / 'modules/ReWire/scripts'))
        import script_faults
        self.faults = script_faults
        top = tempfile.TemporaryDirectory()
        self.addCleanup(top.cleanup)
        self.game, self.mod = Path(top.name) / 'game', Path(top.name) / 'mod'
        self.listed('platform/scripts/vscripts/scripts.rson', 'stock.gnut', self.game)
        self.write(self.game, 'stock.gnut', 'global function Stock_Init\n\nvoid function Stock_Init()\n{\n\tint a = eMade.known\n\tint b = eMade.lost\n}\n')
        (self.game / 'r5apex.exe').write_bytes(b'\0EngineCall\0int\0')
        constants = self.game / 'platform/scripts/damage/damageflags.txt'
        constants.parent.mkdir(parents=True)
        constants.write_text('DF_LISTED\n')

    def listed(self, route, name, root):
        path = root / route
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(f'When: "SERVER"\nScripts:\n[\n\t{name}\n]\n', newline='\n')

    def write(self, root, name, text):
        path = root / ('platform/scripts/vscripts' if root == self.game else 'scripts/vscripts') / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, newline='\n')

    def found(self, text, now=('known', 'lost')):
        self.listed('scripts/vscripts/scripts.rson', 'mine.gnut', self.mod)
        self.write(self.mod, 'mine.gnut', text)
        rules = {**redeploy.OVERRIDES, 'mods_dir': redeploy.MODS_DIR, 'settings_file': redeploy.SETTINGS_FILE}
        rows = self.faults.compare(self.game, rules, [self.mod], values={'eMade': (set(now), {'known', 'lost'})},
                                   constants=[self.game / 'platform/scripts/damage/damageflags.txt'])
        return sorted((row['kind'], row['what']) for row in rows)

    def test_what_the_engine_has_is_no_fault_and_what_nobody_has_is_one(self):
        text = 'void function Mine_Init()\n{\n\tEngineCall()\n\tint a = DF_LISTED\n\tvector origin, angles\n\tangles = origin\n\tNobodyHasThis()\n}\n'
        self.assertEqual(self.found(text), [('undefined', 'NobodyHasThis')])

    def test_an_enum_of_the_engine_has_the_names_of_its_list(self):
        text = 'void function Mine_Init()\n{\n\tint a = eMade.known\n\tint b = eMade.never\n}\n'
        self.assertEqual(self.found(text), [('enum value', 'eMade.never')])
        self.assertEqual(self.found(text, ['known']), [('enum value', 'eMade.lost'), ('enum value', 'eMade.never')])  # the game's own script reads it

    def test_a_function_that_1_mod_changed_is_the_changed_one_in_every_mod_that_brings_it(self):
        import universal_mod_rebase as rebase
        stock = 'void function Head( entity m )\n{\n\tint n = m.Count()\n\tm.Set( RandomInt( n ) )\n}\n'
        guard = stock.replace('\tm.Set', '\tif ( n <= 0 )\n\t\treturn\n\tm.Set')
        news = [{'a.gnut': stock.encode()}, {'a.gnut': guard.encode()}, {'a.gnut': stock.replace('\n', '\r\n').encode()}]
        whole = [(str(i), 'a.gnut', new, b'', stock.encode(), b'', mine.encode()) for i, (new, mine) in enumerate(zip(news, (stock, guard, stock)))]
        rebase._shared_changes(whole, [{'script': 'A.gnut', 'function': 'Head'}])
        self.assertEqual([new['a.gnut'] for new in news], [guard.encode(), guard.encode(), guard.replace('\n', '\r\n').encode()])

    def test_a_network_name_that_no_script_registers_is_a_fault(self):
        text = ('void function Mine_Init()\n{\n\tRegisterNetworkedVariable( "made", 1 )\n\tforeach ( string name in [ "listed" ] )\n\t\tRegisterServerVar( name, 0 )\n}\n\n'
                'void function Mine_Use()\n{\n\tSetGlobalNetInt( "made", 1 )\n\tint a = level.nv.listed\n\tint b = level.nv.lost\n\tGetTitanSoulNetFloat( "gone" )\n}\n')
        self.assertEqual([row for row in self.found(text) if row[0] == 'not registered'], [('not registered', 'gone'), ('not registered', 'lost')])

    def test_a_place_that_no_recipe_filled_is_a_fault(self):
        text = 'global const array<string> MINE = [ @labels@ ] // @comment@\nvoid function Mine_Init()\n{\n\tprint( "@text@" )\n}\n'
        self.assertEqual([row for row in self.found(text) if row[0] == 'unfilled'], [('unfilled', '@labels@')])
        self.assertFalse([row for row in self.found(text.replace('@labels@', '"a"')) if row[0] == 'unfilled'])

    def test_a_method_that_the_engine_has_under_another_name_is_a_fault(self):
        import script_faults
        from universal_script_names import engine_names, engine_spelled
        old, new = next(iter(engine_names()[2].items()))
        text = f'void function Mine_Init()\n{{\n\tentity one\n\tone.{old}( 1, 2 )\n\tone.NoEngineHasThis()\n}}\n'
        fault = f'{old}, here {new}'
        self.assertEqual([row for row in self.found(text) if row[0] == 'misnamed method'], [('misnamed method', fault)])
        self.assertFalse([row for row in self.found(engine_spelled(text)[0]) if row[0] == 'misnamed method'])
        key, own, mine = ('SERVER', 'misnamed method', fault), ('game.gnut', 3), ('mine.gnut', 4)
        self.assertEqual(script_faults.beyond({key: [own, mine]}, {key: [own]}, b'', {}), {key: [mine]})
        self.assertEqual(script_faults.beyond({key: [own]}, {key: [own]}, b'', {}), {})

    def test_a_type_that_no_script_declares_is_a_fault(self):
        text = 'struct Mine\n{\n\tNoSuchStruct& held\n\tint n\n}\n\nvoid function Mine_Init( NoSuchOther given, plain )\n{\n}\n'
        self.assertEqual(self.found(text), [('undefined', 'NoSuchOther'), ('undefined', 'NoSuchStruct')])

    def test_declarations_stay_above_functions_after_several_edits(self):
        import json
        sys.path.insert(0, str(ROOT / 'modules/ReBuild/ai_authoring'))
        import npc_mods
        edits = [{'at': r'^global function Stock_Init$', 'do': 'after', 'text': [f'global function {n}', '', f'void function {n}()', '{', '}']} for n in ('One', 'Two')]
        path = self.mod / 'edits.json'
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps({'stock.gnut': edits}))
        npc_mods.edit_scripts(self.game, self.mod, path)
        lines = (self.mod / 'overrides/scripts/vscripts/stock.gnut').read_text().split('\n')
        self.assertLess(max(i for i, line in enumerate(lines) if line.startswith('global')), min(i for i, line in enumerate(lines) if line.startswith('void')))


if __name__ == '__main__':
    unittest.main()

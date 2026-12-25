"""The Titanfall 2 weapon and ordnance mods and the shared code below them. Small fixtures, no game needed."""

import json
import re
import sys
import tempfile
import types
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
from pilots import config_edits, script_edits  # noqa: E402
from weapon_config import parse_weapon_config  # noqa: E402
from weapons import assets, build, configs  # noqa: E402

BUNDLED = ROOT / 'modules/ReDeploy/bundled'
MODS = ('tf2-weapons', 'tf2-ordnance')
SOURCE = '''WeaponData
{
	"viewmodel" "models/gun/ptpov_gun.mdl"
	"damage" "30"
	"broken" "0
	"
	"fire_sound_1" "Gun_Fire"
	"impact_effect_table" "gun"
	Mods
	{
		fast { "fire_rate" "9" }
	}
}
'''
OWN = '''// my own note
WeaponData
{
	"viewmodel"	"mdl/stock.rmdl"
	"damage"	"14"
	"mine"	"1"
	Mods
	{
		fast { "fire_rate" "7" }
	}
}
'''


def tree():
    return config_edits.flat('gun', lambda route: SOURCE)


def values(text):
    def leaves(block, start=''):
        for name, (_, value) in block.items():
            yield from leaves(value, start + name + '/') if isinstance(value, dict) else [(start + name, value)]

    return dict(leaves(config_edits.block(parse_weapon_config(text).weapon.children)))


def names(**changes):
    spec = {'name': 'pack', 'namespace': 'ns', 'impacts': {'gun': 'pack_gun'}} | changes
    return assets.Names(spec, effects=['P_Muzzle'])


class Settings(unittest.TestCase):
    def test_only_the_named_settings_of_the_own_file_change(self):
        row = {'from': 'gun', 'copy': ['viewmodel', 'Mods/fast/fire_rate'], 'set': {'damage': '20'}, 'remove': ['absent']}
        text = configs.own_file(OWN, tree(), row, lambda key, value: value)
        found, before = values(text), values(OWN)
        self.assertEqual({k for k in found if found[k] != before[k]}, {'viewmodel', 'damage', 'mods/fast/fire_rate'})
        self.assertEqual((found['damage'], found['mods/fast/fire_rate'], found['mine']), ('20', '9', '1'))
        self.assertIn('// my own note', text)

    def test_the_same_edit_twice_changes_nothing_more(self):
        row = {'from': 'gun', 'copy': ['viewmodel'], 'remove': ['mine']}
        once = configs.own_file(OWN, tree(), row, lambda key, value: value)
        self.assertEqual(once, configs.own_file(once, tree(), row, lambda key, value: value))

    def test_a_value_without_a_closing_quote_ends_at_its_line(self):
        found = values(configs.own_file(OWN, tree(), {'from': 'gun', 'copy': ['broken']}, lambda key, value: value))
        self.assertEqual(found['broken'], '0')

    def test_a_setting_the_source_lacks_stops_the_job(self):
        with self.assertRaisesRegex(ValueError, 'gun has no absent'):
            configs.own_file(OWN, tree(), {'from': 'gun', 'copy': ['absent']}, lambda key, value: value)

    def test_a_new_weapon_takes_every_setting_of_the_source(self):
        found = values(configs.new_file(tree(), {'from': 'gun', 'change': {'damage': '5'}}, names().value))
        self.assertEqual((found['damage'], found['fire_sound_1'], found['impact_effect_table']), ('5', 'Gun_Fire', 'pack_gun'))


class NamesOfAssets(unittest.TestCase):
    def test_each_kind_of_name(self):
        table = names()
        self.assertEqual(table.value('fx_muzzle', 'p_muzzle'), 'ns/P_Muzzle')
        self.assertEqual(table.value('fire_sound', 'Gun_Fire'), 'Gun_Fire')
        self.assertEqual(table.value('fire_sound', 'Of_The_Target'), 'Of_The_Target')
        self.assertEqual(set(table.effects), {'p_muzzle'})
        table.made_models = {'models/gun.mdl': 'mdl/ports/gun.rmdl'}
        self.assertEqual(table.value('viewmodel', 'models/Gun.mdl'), 'mdl/ports/gun.rmdl')

    def test_a_text_tells_its_effects(self):
        table = names()
        table.harvest('Play( $"ns/P_Muzzle" )')
        self.assertEqual(set(table.effects), {'p_muzzle'})

    def test_an_impact_table_keeps_what_is_not_ours(self):
        text = '// note\n"default"\n{\n\t"effect"\t"P_Muzzle"\n\t"sound"\t"gun_tail"\n\t"decal"\t"scorch"\n}\n'
        self.assertEqual(names().impact_table(text), text.replace('P_Muzzle', 'ns/P_Muzzle'))


class Bundles(unittest.TestCase):
    def specs(self):
        for mod in MODS:
            for path in sorted((BUNDLED / mod / 'specs').glob('*.json')):
                yield mod, path, json.loads(path.read_text(encoding='utf-8'))

    def test_every_folder_has_its_operations(self):
        for mod in MODS:
            folders = {p.name for p in (BUNDLED / mod / 'payload/mods').iterdir()}
            self.assertEqual(folders, {p.stem for p in (BUNDLED / mod / 'specs').glob('*.json')})
            ids = {re.search(r'(?i)"id"\s+"([^"]+)"', (BUNDLED / mod / 'payload/mods' / f / 'mod.vdf').read_text(encoding='utf-8'))[1] for f in folders}
            self.assertEqual(ids, set(json.loads((BUNDLED / mod / 'mod.json').read_text(encoding='utf-8'))['mods']))

    def test_nothing_of_a_game_is_in_the_payload(self):
        for mod in MODS:
            for path in (BUNDLED / mod / 'payload').rglob('*'):
                if path.is_file():
                    self.assertIn(path.suffix, {'.vdf', '.rson', '.nut', '.gnut'}, path)
                    self.assertNotIn('/scripts/weapons/', path.as_posix())

    def test_no_path_of_a_computer(self):
        for mod in MODS:
            for path in (BUNDLED / mod).rglob('*'):
                if path.suffix in {'.json', '.py', '.nut', '.gnut', '.rson', '.vdf'}:
                    self.assertNotRegex(path.read_text(encoding='utf-8'), r'(?i)[a-z]:[\\/]+(users|program)')

    def test_script_edits_are_complete(self):
        for mod, path, spec in self.specs():
            for name in spec.get('scripts', {}).values():
                change = json.loads((path.parents[1] / 'edits' / name).read_text(encoding='utf-8'))
                self.assertTrue(change['source'].endswith(('.nut', '.gnut')))
                self.assertRegex(change['sha256'], r'^[0-9a-f]{64}$')
                self.assertTrue(change['edits'] or change.get('words'))
                ends = [0] + [index + count for index, count, _ in change['edits']]
                self.assertTrue(all(row[0] >= end for row, end in zip(change['edits'], ends)))

    def test_script_edits_need_the_script_they_were_made_for(self):
        source = 'void function A()\n{\n\tB( 1 )\n}\n'
        change = {'source': 'a.nut', 'sha256': script_edits.digest(source), 'words': {'A': 'Mod_A'}, 'edits': []}
        self.assertIn('Mod_A()', script_edits.apply(source, change))
        with self.assertRaises(ValueError):
            script_edits.apply(source.replace('1', '2'), change)


class Changes(unittest.TestCase):
    def test_a_change_leaves_the_converted_project_alone(self):
        with tempfile.TemporaryDirectory() as folder:
            run = Path(folder, 'run1')
            (run / 'assets').mkdir(parents=True)
            (run / 'assets/a.rseq').write_bytes(b'1')
            (run / 'build.json').write_text(json.dumps({'assetsDir': str(run / 'assets'), 'files': []}))
            made = build.changed_copy(run / 'build.json', '_events')
            place = Path(json.loads(made.read_text())['assetsDir'])
            (place / 'b').write_bytes(b'2')
            (place / 'b').replace(place / 'a.rseq')
            self.assertEqual(((run / 'assets/a.rseq').read_bytes(), (place / 'a.rseq').read_bytes()), (b'1', b'2'))
            self.assertEqual(made.parent.name, 'run1_events')


class Script(unittest.TestCase):
    def test_the_script_names_what_was_made(self):
        with tempfile.TemporaryDirectory() as folder:
            mod = types.SimpleNamespace(
                spec={'asset_script': {'prefix': 'X', 'file': 'a.nut', 'constants': {'GUN': 'models/gun.mdl'}}},
                routes={'models/gun.mdl': 'mdl/ports/gun.rmdl'}, document={'effects': [{'name': 'ns/P_Muzzle'}]}, folder=Path(folder),
                guns={'mp_weapon_gun': 'mp_weapon_resource_tf2_gun'})
            text = build.Mod.asset_script(mod)['a.nut'][0]
        self.assertIn('global const string GUN = "mdl/ports/gun.rmdl"', text)
        self.assertIn('$"ns/P_Muzzle"', text)
        self.assertRegex(text, r'array<string> function X_GetWeapons\(\)\n\{\n\treturn \[\n\t\t"mp_weapon_resource_tf2_gun"')


class Classes(unittest.TestCase):
    def tree(self, text):
        return config_edits.block(config_edits.parse_weapon_config(text).nodes)['weapondata'][1]

    def made(self, text, change=None, callbacks=None):
        return self.tree(configs.new_class(self.tree(text), change or {}, callbacks or {}, lambda key, value: value))

    def test_settings_get_the_names_the_target_engine_reads(self):
        made = self.made('WeaponData\n{\n"bolt_speed" "10000"\n"bolt_gravity_amount" "0.09"\nMods\n{\nfast { "bolt_speed" "*2" }\n'
                         's2s { "npc_lead_time_scale" "0.0004" "npc_lead_time_max_dist" "9000" }\nstill { "npc_lead_time_scale" "0" }\n}\n}\n')
        self.assertEqual(made['projectile_launch_speed'][1], '10000')
        self.assertEqual(made['projectile_gravity_scale'][1], '0.09')
        self.assertNotIn('bolt_speed', made)
        mods = made['mods'][1]
        self.assertEqual(mods['fast'][1]['projectile_launch_speed'][1], '*2')
        self.assertEqual({n: list(mods[n][1].values())[0][1] for n in ('s2s', 'still')}, {'s2s': '1', 'still': '0'})
        self.assertEqual(made['uses_ammo_pool'][1], '0')

    def test_an_unknown_meaning_is_refused(self):
        with self.assertRaises(ValueError):
            self.made('WeaponData\n{\n"projectile_damage_reduction_per_bounce" "0.5"\n}\n')

    def test_callbacks_amped_copies_and_changes(self):
        made = self.made('WeaponData\n{\n"OnWeaponPrimaryAttack" "Fire_Gun"\nMods\n{\nburn_mod_gun { "is_burn_mod" "1" "tracer_effect" "x" }\n}\n}\n',
                         {'damage': '5'}, {'Fire_Gun': 'Our_Fire'})
        self.assertEqual((made['onweaponprimaryattack'][1], made['damage'][1]), ('Our_Fire', '5'))
        self.assertEqual([*made['mods'][1]['burn_mod_gun_resource_suppressed'][1]], ['is_burn_mod'])

    def test_each_gun_is_made_by_1_folder(self):
        games = types.SimpleNamespace(pilot_guns={'a': 'x_a', 'b': 'x_b'}, work=Path(), effects=(), stock_images=(), label=str)
        rest = build.Mod(games, {'name': 'n', 'namespace': 'n', 'classes': {}}, 'f', taken={'b'})
        own = build.Mod(games, {'name': 'm', 'namespace': 'm', 'classes': {'guns': ['b']}}, 'f', taken={'b'})
        self.assertEqual((rest.guns, own.guns), ({'a': 'x_a'}, {'b': 'x_b'}))

    def test_the_scripts_have_every_function_the_specs_name(self):
        for folder in ('TFWeapons', 'ResourceRetailLstar'):
            base = BUNDLED / 'tf2-weapons'
            rules = json.loads((base / f'specs/{folder}.json').read_text(encoding='utf-8'))['classes']
            code = ''.join(p.read_text(encoding='utf-8') for p in (base / 'payload/mods' / folder).rglob('*nut'))
            for function in rules['callbacks'].values():
                self.assertIn(f'global function {function}\n', code)


if __name__ == '__main__':
    unittest.main()

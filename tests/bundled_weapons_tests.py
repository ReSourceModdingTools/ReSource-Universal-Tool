"""The Titanfall 2 weapon and ordnance mods and the shared code below them. Small fixtures, no game needed."""

import json
import re
import struct
import sys
import tempfile
import types
import unittest
import unittest.mock
from unittest import mock
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
from pilots import config_edits, script_edits  # noqa: E402
from weapon_config import parse_weapon_config  # noqa: E402
from resource_model import panels  # noqa: E402
import rui_fonts  # noqa: E402
from rui_engine_slots import provided_fonts  # noqa: E402
from weapons import assets, attachments, build, configs, keep, screens  # noqa: E402

PLUGIN = ROOT / 'plugins/npc_intellect'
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


def model(version, screen_names):
    """A model file with only a table of panels."""
    header, text = panels.TABLE[version]
    data, records = bytearray(400), 400 + 8 * len(screen_names)
    struct.pack_into('<i', data, 4, version)
    struct.pack_into('<2i', data, header, len(screen_names), len(data))
    body = b''
    for i, name in enumerate(screen_names):
        data += struct.pack('<Ii', 0, records + len(body) - (400 + 8 * i))
        body += bytes(text) + name.encode() + b'\0'
    return bytes(data) + body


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

    def test_a_model_with_a_long_name_is_found_under_the_name_the_porter_gives_it(self):
        from pilot_menu import catalog

        name, digest = 'models/weapons/shoulder_rocket_SRAM/w_shoulder_rocket_SRAM_v2.mdl', 'a7a8f3fc' + '0' * 56
        self.assertEqual(catalog.route(name, digest), 'mdl/ports/w_shoulder_rocket_sram_v2_a7a8f3fc/w_shoulder_rocket_sram_v2.rmdl')
        # An older version of the porter cut the name of the folder. The model in it is the same.
        cut = 'mdl/ports/w_shoulder_rocket_sram_v_a7a8f3fc/w_shoulder_rocket_sram_v2.rmdl'
        other = 'mdl/ports/w_shoulder_rocket_sram_v2_11111111/w_shoulder_rocket_sram_v2.rmdl'
        self.assertEqual(build.tf2port.ported_routes(build.tf2port.load_profile(), [other, cut], name, digest), [cut])

    def test_a_port_after_another_still_has_the_surface_list(self):
        import shutil
        import resource_model.surface_cache as cache

        def extract(package, name, folder):
            path = Path(folder) / Path(name).name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('')
            return path

        source = object.__new__(build.tf2port.Source)
        source._surfaces, source.data = {}, {'surfaces': 'scripts/list.txt', 'surface_file': 'x^'}
        source.tools = types.SimpleNamespace(extract=extract, locate=lambda index, names: {n: [{'package': 'p'}] for n in names})
        source._index = lambda: None
        with tempfile.TemporaryDirectory() as top, unittest.mock.patch.object(
                cache, 'create_surface_cache', lambda listed, out, engine_profile: Path(out).write_text('{}')), unittest.mock.patch.object(
                cache, 'resolve_titanfall2_surface_cache', lambda path: None):
            first, second = Path(top) / 'first', Path(top) / 'second'
            self.assertTrue(Path(source.surfaces(first)).is_file())
            shutil.rmtree(first)
            self.assertTrue(Path(source.surfaces(second)).is_file())

    def test_a_replacement_the_source_game_lacks_is_left_out(self):
        rows = {'a': 'ns/b', 'b': 'ns/gone'}
        convert = lambda files, wanted, namespace: {'effects': [{'elements': [{'fallback': rows[n]}]} for n in wanted]}  # noqa: E731
        with unittest.mock.patch.object(assets.effects, 'compiled', convert):
            made = assets.compiled(None, ['a'], 'ns', {'a', 'b'})
        self.assertEqual(sorted(e['elements'][0]['fallback'] for e in made['effects']), ['', 'ns/b'])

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

    def test_the_script_has_every_list_when_another_mod_carries_the_weapon_files(self):
        for classes, guns in (({'files': ['overrides/scripts/weapons/x_{weapon}.txt']}, {'mp_weapon_gun': 'mp_weapon_resource_tf2_gun'}), ({}, {})):
            mod = types.SimpleNamespace(spec={'asset_script': {'prefix': 'X', 'file': 'a.nut'}, 'classes': classes}, routes={},
                                        document={'effects': []}, guns=guns)
            text = build.Mod.asset_script(mod)['a.nut'][0]
            for kind in ('Models', 'Effects', 'Weapons'):
                self.assertIn(f'global function X_Get{kind}\n', text)
            self.assertIn('array<string> function X_GetWeapons()\n{\n\treturn []\n}', text)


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

    def rules(self, folder):
        return json.loads((BUNDLED / f'tf2-weapons/specs/{folder}.json').read_text(encoding='utf-8'))['classes']

    def made_mod(self, folder, files):
        """The mod with the real operations of a folder, over a small source game."""
        shown = types.SimpleNamespace(names={n.casefold() for n in files}, text=lambda route: files[route])
        guns = {'mp_weapon_defender': 'mp_weapon_resource_tf2_defender'}
        games = types.SimpleNamespace(pilot_guns=guns, work=Path(), effects=['P_Hit'], stock_images={'r2_ui/gun': 1}, label=str, files=shown)
        spec = {'name': 'pack', 'namespace': 'ns', 'images': 'own', 'classes': self.rules(folder) | {'guns': [*guns]}}
        return build.Mod(games, spec, 'f')

    def test_a_ported_weapon_takes_nothing_from_the_weapon_of_the_target_game_with_its_name(self):
        gun = ('WeaponData\n{\n"viewmodel" "models/gun/ptpov_gun.mdl"\n"playermodel" "models/gun/w_gun.mdl"\n"hud_icon" "r2_ui/gun"\n'
               '"impact_effect_table" "Exp_Gun"\n"OnWeaponPrimaryAttack" "OnWeaponPrimaryAttack_weapon_defender"\n}\n')
        mod = self.made_mod('TFWeapons', {'scripts/weapons/mp_weapon_defender.txt': gun, 'scripts/impacts/exp_gun.txt': 'FX\n{\n"C" "P_Hit"\n}\n'})
        mod.names.made_models = {'models/gun/ptpov_gun.mdl': 'mdl/ports/ptpov_gun.rmdl', 'models/gun/w_gun.mdl': 'mdl/ports/w_gun.rmdl'}
        made = mod.texts()
        text = made['overrides/scripts/weapons/mp_weapon_tf2_defender.txt'][0]
        self.assertNotIn('#base', text)
        found = values(text)
        self.assertEqual((found['viewmodel'], found['playermodel']), ('mdl/ports/ptpov_gun.rmdl', 'mdl/ports/w_gun.rmdl'))
        self.assertEqual((found['hud_icon'], found['impact_effect_table']), ('pack/r2_ui/gun', 'ns_exp_gun'))
        self.assertEqual((found['onweaponprimaryattack'], found['npc_max_range']), ('ResourceTF2_FireDefender', '4000'))
        self.assertIn('"ns/P_Hit"', made['scripts/impacts/ns_exp_gun.txt'][0])

    def test_every_ported_weapon_of_the_plugin_is_replaced_by_a_complete_one(self):
        place = 'overrides/scripts/weapons/mp_weapon_tf2_{weapon}.txt'
        for folder in ('TFWeapons', 'ResourceRetailLstar'):
            self.assertIn(place, self.rules(folder)['files'])
            self.assertIn(build.CLASS_FILE, self.rules(folder)['files'])
        listed = lambda path: re.findall(r'"(mp_weapon_tf2_\w+)",?\n', path.read_text(encoding='utf-8'))  # noqa: E731
        plugin = listed(PLUGIN / 'script/scripts/vscripts/sh_npc_intellect_weapons.gnut')
        self.assertEqual(set(plugin), {p.stem for p in (PLUGIN / 'script/scripts/weapons').glob('mp_weapon_tf2_*.txt')})
        self.assertEqual(listed(PLUGIN / 'dev/npc_squad_test.gnut'), plugin)

    def test_the_tuning_of_the_plugin_for_soldiers_stays(self):
        thin = dict(re.findall(r'"(npc_\w+)"\s+"([^"]*)"', (PLUGIN / 'script/scripts/weapons/mp_weapon_tf2_defender.txt').read_text(encoding='utf-8')))
        self.assertEqual(self.rules('TFWeapons')['change']['mp_weapon_defender'], thin)

    def test_installed_models_are_not_converted_again(self):
        mod = self.made_mod('TFWeapons', {})
        mod.games.profile = build.tf2port.load_profile()
        mod.reuse, route = True, 'mdl/ports/w_gun_abcdef01/w_gun.rmdl'
        mod.games.source = types.SimpleNamespace(named_models=lambda names: [('pak', n, 'abcdef0123') for n in names])
        mod.games.installed_models = {route: Path('there.rpak')}
        with tempfile.TemporaryDirectory() as folder:
            source, ours = Path(folder, 'source.mdl'), Path(folder, 'ours.rmdl')
            mod.games.source.files = lambda rows: [(source, None) for _ in rows]
            mod.games.tools = types.SimpleNamespace(extract=lambda *_: ours)
            source.write_bytes(model(53, ['gun_rui_upper']))
            ours.write_bytes(model(54, ['gun_rui_upper', 'another']))
            self.assertEqual(mod.models(['models/gun/w_gun.mdl'], 'pack', None), [])
            self.assertEqual((mod.routes, mod.packages), ({'models/gun/w_gun.mdl': route}, {'models/gun/w_gun.mdl': Path('there.rpak')}))
            # An older porter left the screens out: the model is made again.
            ours.write_bytes(model(54, []))
            said, mod.routes, mod.packages = [], {}, {}
            mod.games.report, mod.games.game, mod.games.root, mod.games.source_id = said.append, None, None, None
            with mock.patch.object(build.tf2port, 'port_models', lambda names, *_, **__: dict.fromkeys(names, 'made again')), \
                    mock.patch.object(build.Mod, 'link_events', None):
                mod.models(['models/gun/w_gun.mdl'], 'pack', None)
            self.assertIn('there.rpak has models/gun/w_gun.mdl without its screens', said[0])
            self.assertEqual(mod.routes, {'models/gun/w_gun.mdl': 'made again'})


class Screens(unittest.TestCase):
    TEXT = ('WeaponData\n{\n"UiData1"\n{\n"ui" "ui/Count"\n"mesh" "gun_rui_upper"\n}\n'
            '"Mods"\n{\n"sight"\n{\n"UiData2"\n{\n"ui" "ui/gone"\n"mesh" "gun_rui_lower"\n}\n}\n}\n}\n')

    def check(self, made, source, widgets):
        return screens.check(config_edits.flat('gun', lambda route: self.TEXT), made, source, widgets)

    def test_a_complete_weapon_has_no_blank_screen(self):
        both = {'gun_rui_upper', 'gun_rui_lower'}
        self.assertEqual(self.check(both, both, {'ui/count', 'ui/gone'}), [])

    def test_a_missing_panel_or_widget_is_told(self):
        found = self.check(set(), {'gun_rui_upper'}, {'ui/count'})
        self.assertEqual(len(found), 2)
        self.assertIn('mods/sight/uidata2/ui shows ui/gone', found[0].casefold())
        self.assertIn('gun_rui_upper, which the viewmodel does not have', found[1])

    def test_the_panels_of_a_model_of_each_game(self):
        for version in panels.TABLE:
            self.assertEqual(panels.panel_names(model(version, ['a', 'bc'])), {'a', 'bc'})


class Kept(unittest.TestCase):
    """What other mods use of a mod that is made again."""

    PAKS = {  # package: {GUID: what it uses}
        'old': {1: [2], 2: [3], 3: [], 4: [], 5: [], 6: []},
        'new': {3: [], 5: []},
        'other': {10: [1, 5], 11: [4], 4: []},
    }

    def setUp(self):
        self.tools = mock.Mock()
        self.tools.listed = lambda paks: [{'guid': hex(g), 'name': f'a/{g}', 'type': 'txtr', 'dependencies': [hex(d) for d in uses]}
                                          for p in paks for g, uses in self.PAKS[str(p)].items()]

    def lost(self, *others, names=()):
        rows, _ = keep.lost(self.tools, ['old'], ['new'], others, names)
        return {int(g, 16) for g in rows}

    def test_what_another_mod_uses_and_what_that_uses_is_kept(self):
        # 3 and 5 are in the new package, 4 is in the other mod itself, nobody uses 6.
        self.assertEqual(self.lost('other'), {1, 2})

    def test_what_a_text_names_is_kept(self):
        self.assertEqual(self.lost(names={keep.tf2port.guid_key('6')}), {6})
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'scripts/weapons/gun.txt'
            path.parent.mkdir(parents=True)
            path.write_text('"viewmodel" "mdl/a/gun.rmdl"')
            self.assertEqual(keep.named([folder]), {keep.tf2port.name_guid('mdl/a/gun.rmdl')})

    def test_nothing_is_kept_when_nothing_is_used(self):
        self.assertIsNone(keep.keep(self.tools, ['old'], ['new'], [], 'work', 'kept'))
        self.tools.porter.assert_not_called()

    def test_an_asset_that_cannot_be_kept_stops_the_build(self):
        self.tools.porter.return_value = {'status': 'failed', 'error': 'no'}
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(keep, 'created', return_value=0):
            with self.assertRaisesRegex(ValueError, 'could not be kept'):
                keep.keep(self.tools, ['old'], ['new'], ['other'], folder, 'kept')

    def test_the_receipt_beside_an_exported_rig_is_no_asset(self):
        import research_adapter
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'gun.references.json'
            path.write_text('{"schema": "resource-rig-references-v1"}')
            self.assertTrue(research_adapter.is_export_receipt(path))
            path.write_text('{"schema": "something else"}')
            self.assertFalse(research_adapter.is_export_receipt(path))


class FontPackage:
    """An open package with 1 font asset. A row of faces: (face id, glyphs, place of its first glyph box)."""

    def __init__(self, faces):
        table = bytearray(rui_fonts.FACE * len(faces))
        for i, (face, glyphs, box) in enumerate(faces):
            struct.pack_into('<H', table, i * rui_fonts.FACE + rui_fonts.FACE_ID, face)
            struct.pack_into('<I', table, i * rui_fonts.FACE + rui_fonts.GLYPHS, glyphs)
            struct.pack_into('<I', table, i * rui_fonts.FACE + rui_fonts.FIRST_BOX, box)
        self.data = struct.pack('<H', len(faces)).ljust(16, b'\0') + struct.pack('<Q', 1) + bytes(16) + table
        self.assets = {1: {'type': 'font', 'version': 7, 'header_size': rui_fonts.HEADER}}

    def asset_header(self, asset):
        return 0

    def resolve(self, field, size):
        return rui_fonts.HEADER, size

    def read(self, kind, at):
        return struct.unpack_from('<' + kind, self.data, at)


class Fonts(unittest.TestCase):
    FACES = [(16, 5, 0), (18, 7, 5), (30, 9, 12)]

    def test_the_glyph_boxes_of_the_chosen_faces_start_at_0_and_follow_each_other(self):
        native, _ = rui_fonts.font_data(FontPackage(self.FACES), {16})
        rows = bytes.fromhex(native['blocks'][1]['hex'])
        first = [struct.unpack_from('<I', rows, i * rui_fonts.FACE + rui_fonts.FIRST_BOX)[0] for i in range(2)]
        self.assertEqual(first, [0, 7])

    def test_a_face_whose_boxes_the_game_cannot_read_is_not_provided(self):
        self.assertEqual(set(provided_fonts(FontPackage(self.FACES))), {16, 18, 30})
        self.assertEqual(set(provided_fonts(FontPackage([(18, 7, 0), (30, 9, 12)]))), {18})

    def test_a_face_whose_place_has_another_font_gets_a_free_place_for_its_text_and_its_pak(self):
        source = {2: {65: .5}, 14: {65: .6, 66: .7}, 16: {65: .4}}
        target = {0: {65: .3}, 2: {65: .5, 66: .1}, 14: {65: .6, 66: .8}}
        with mock.patch.object(rui_fonts, 'all_advances', {'ours': source, 'theirs': target}.get):
            slots = rui_fonts.face_slots('ours', ['theirs'])
        self.assertEqual(slots, {2: 2, 14: 1, 16: 16})
        native, _ = rui_fonts.font_data(FontPackage([(2, 4, 0), (14, 5, 4), (16, 6, 9)]), {0, 2, 14}, slots)
        rows = bytes.fromhex(native['blocks'][1]['hex'])
        self.assertEqual([struct.unpack_from('<H', rows, i * rui_fonts.FACE + rui_fonts.FACE_ID)[0] for i in range(2)], [1, 16])


class Attachments(unittest.TestCase):
    CODE = '''global function Fire
global const SHELL = "shell2"
const asset NONE = $""
// weapon.PlayWeaponEffect( $"a", $"b", "in_a_note" )
void function Fire( entity weapon )
{
	Eject( weapon )
}

void function Eject( entity weapon )
{
	weapon.PlayWeaponEffect( $"a", $"b", SHELL )
	weapon.PlayWeaponEffectNoCull( NONE, $"b", "muzzle" )
}
'''

    def check(self, view, world, extra=''):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder, 'a.nut')
            path.write_text(self.CODE, encoding='utf-8')
            scripts = attachments.Scripts([path])
        text = 'WeaponData\n{\n"OnWeaponReload" "Fire"\n' + extra + '}\n'
        return attachments.check(config_edits.flat('gun', lambda route: text), {'viewmodel': view, 'playermodel': world}, scripts)

    def test_a_script_that_uses_a_missing_attachment_is_told(self):
        errors, notes = self.check(['shell'], ['Shell2', 'muzzle'])
        self.assertEqual(len(errors), 1)
        self.assertRegex(errors[0], 'Fire uses the attachment shell2 in Eject, which the viewmodel does not have')
        self.assertEqual((notes, self.check(['shell2'], ['shell2', 'muzzle'])), ([], ([], [])))

    def test_a_setting_that_names_a_missing_attachment_is_told(self):
        have = ['shell2', 'muzzle']
        extra = '"fx_shell_eject_attach" "gone"\n"fx_muzzle_flash_attach" "MUZZLE"\n"projectile_trail_attachment" "x"\n"some_attach" "1"\n'
        errors, notes = self.check(have, have, extra)
        self.assertEqual((errors, len(notes)), ([], 1))
        self.assertIn('fx_shell_eject_attach names the attachment gone', notes[0])

    def test_the_attachments_of_a_model_of_each_game(self):
        for version, row in attachments.ROW.items():
            data = bytearray(400 + 2 * row)
            struct.pack_into('<i', data, 4, version)
            struct.pack_into('<2i', data, attachments.HEADER, 2, 400)
            struct.pack_into('<i', data, 400, 2 * row)
            struct.pack_into('<i', data, 400 + row, row + 2)
            self.assertEqual(attachments.names(bytes(data) + b'a\0bc\0'), ['a', 'bc'])


if __name__ == '__main__':
    unittest.main()

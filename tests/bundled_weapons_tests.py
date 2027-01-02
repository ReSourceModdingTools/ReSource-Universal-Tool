"""The Titanfall 2 weapon and ordnance mods and the shared code below them. Small fixtures, no game needed."""

import json
import re
import struct
import symtable
import sys
import tempfile
import threading
import types
from types import SimpleNamespace
import unittest
import unittest.mock
from unittest import mock
from pathlib import Path
from typing import NamedTuple

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'foundation/scripts'), str(ROOT / 'modules/ReBuild/ai_authoring')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import ai_settings  # noqa: E402
import npc_mods  # noqa: E402
from pilots import config_edits, script_edits  # noqa: E402
import weapon_config  # noqa: E402
from weapon_config import parse_weapon_config  # noqa: E402
from resource_model import panels  # noqa: E402
import rui_fonts  # noqa: E402
from rui_engine_slots import provided_fonts  # noqa: E402
from weapons import assets, attachments, build, configs, damage_numbers, keep, lacking, material_twins, screens, sequence_effects, springs, stand_ins, status_effects  # noqa: E402

PLUGIN = ROOT / 'plugins/npc_intellect'
BUNDLED = ROOT / 'mods'
MODS = ('tf2-weapons', 'tf2-ordnance')
SOURCE = '''WeaponData
{
	"viewmodel" "models/gun/ptpov_gun.mdl"
	"playermodel" "models/gun/w_gun.mdl"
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
	"playermodel"	"mdl/w_stock.rmdl"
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


class NamedGame(NamedTuple):
    id: str


class DamageNumbers(unittest.TestCase):
    """A mod that gives its weapons damage numbers brings the scripts that let the numbers through."""

    def made(self, script):
        with tempfile.TemporaryDirectory() as root:
            game, mod = Path(root, 'game'), Path(root, 'mod')
            for path, text in ((game / 'platform/scripts/vscripts/_remote_functions_mp.gnut',
                                'void function Init()\r\n{\r\n\tint RT_EDAMAGESOURCE_MAX = eDamageSourceId.len() + 2 // old\r\n}\r\n'),
                               (game / 'platform/scripts/vscripts/sh_damage_types.nut', ''.join(
                                   f'string function {name}( int {arg} )\n{{\n\treturn file.damageSourceIDToString[{arg}]\n}}\n'
                                   for name, arg in (('DamageSourceIDToString', 'index'), ('GetRefFromDamageSourceID', 'damageSourceID')))),
                               (mod / 'scripts/vscripts/a.nut', script)):
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(text.encode())
            damage_numbers.add(game, mod)
            return {path.name: path.read_bytes().decode() for path in (mod / 'overrides').rglob('*nut')}

    def test_the_range_does_not_come_from_the_list_of_the_game(self):
        made = self.made('RegisterCustomWeaponDamageDef( "mp_weapon_a" )')
        self.assertIn('\tint RT_EDAMAGESOURCE_MAX = INT_MAX ', made['_remote_functions_mp.gnut'])
        self.assertNotIn('.len()', made['_remote_functions_mp.gnut'])
        self.assertEqual(made['_remote_functions_mp.gnut'].count('\r\n'), 4)
        self.assertIn('index in file.damageSourceIDToString ?', made['sh_damage_types.nut'])
        self.assertIn('return DamageSourceIDToString( damageSourceID )', made['sh_damage_types.nut'])

    def test_a_mod_without_own_numbers_changes_no_script(self):
        self.assertEqual(self.made('void function A() {}'), {})


class Settings(unittest.TestCase):
    def test_only_the_named_settings_of_the_own_file_change(self):
        row = {'from': 'gun', 'copy': ['viewmodel', 'playermodel', 'Mods/fast/fire_rate'], 'set': {'damage': '20'}, 'remove': ['absent']}
        text = configs.own_file(OWN, tree(), row, lambda key, value: value)
        found, before = values(text), values(OWN)
        self.assertEqual({k for k in found if found[k] != before.get(k)}, {'viewmodel', 'playermodel', 'bone_merge_world_model', 'damage', 'mods/fast/fire_rate'})
        self.assertEqual((found['damage'], found['mods/fast/fire_rate'], found['mine']), ('20', '9', '1'))
        self.assertIn('// my own note', text)

    def test_the_same_edit_twice_changes_nothing_more(self):
        row = {'from': 'gun', 'copy': ['viewmodel', 'playermodel'], 'remove': ['mine']}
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
    def test_a_text_that_is_not_ascii_names_no_asset(self):
        with tempfile.TemporaryDirectory() as folder:
            (texts := Path(folder, 'scripts')).mkdir()
            (texts / 'a.nut').write_text('a( $"mdl/a.rmdl" ); b( "Größe/Gewicht" )', encoding='utf-8')
            self.assertEqual(keep.named([folder]), {build.tf2port.name_guid('mdl/a.rmdl')})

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
        source._making_surfaces = threading.Lock()
        source.parts = [types.SimpleNamespace(bases=[], packages=['p'])]
        source._surfaces, source.loose, source.data = {}, False, {'surfaces': 'scripts/list.txt', 'surface_file': 'x^'}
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


class OtherClasses(unittest.TestCase):
    def test_a_weapon_that_is_not_of_a_pilot_gets_the_type_its_settings_tell(self):
        flag = lambda **row: configs.class_settings({k: [k, v] for k, v in row.items()}, 'titan')['weapon_type_flags']  # noqa: E731
        self.assertEqual(flag(fire_mode='semi-auto'), 'WPT_PRIMARY')
        self.assertEqual(flag(), 'WPT_PRIMARY')
        self.assertEqual(flag(fire_mode='offhand_instant'), 'WPT_TACTICAL')
        self.assertEqual(flag(fire_mode='offhand', core_duration='5'), 'WPT_ULTIMATE')
        self.assertEqual(flag(fire_mode='offhand_melee'), 'WPT_MELEE')

    def test_a_model_that_the_source_game_lacks_becomes_the_empty_model(self):
        names, said = assets.Names({'name': 'n', 'namespace': 'ours'}), []
        self.assertEqual(names.model('models//w\\there.mdl'), 'models/w/there.mdl')
        names.model('models/w/Gone.mdl')
        source = types.SimpleNamespace(data={'label': 'The game'}, named_models=lambda wanted: [[1] if 'there' in n else [] for n in wanted])
        build.Mod.without_model(types.SimpleNamespace(names=names, games=types.SimpleNamespace(source=source, report=said.append)))
        self.assertEqual(names.models, {'models/w/there.mdl': 'models/w/there.mdl'})
        self.assertEqual(names.model('models/w/gone.mdl'), assets.EMPTY_MODEL)
        self.assertEqual(len(said), 1)

    def test_an_interface_material_is_no_widget(self):
        self.assertTrue(assets.is_widget('ui/ammo.rpak'))
        self.assertFalse(assets.is_widget('ui/ammo'))
        self.assertFalse(assets.is_widget('menu/common/icon'))

    def test_a_crosshair_is_a_widget_without_the_ending_of_a_package(self):
        self.assertTrue(assets.is_widget('ui/crosshair_a', 'ui'))
        self.assertFalse(assets.is_widget('ui/menu/icon', 'hud_icon'))
        for images, wanted in (('own', 'ui/made_a'), ('', 'ui/crosshair_a')):
            names = assets.Names({'name': 'n', 'namespace': 'ns', 'images': images}, widgets={'crosshair_a': 'made_a'}, stock_widgets={'ui/crosshair_a'})
            self.assertEqual(names.value('ui', 'ui/crosshair_a'), wanted)
            self.assertEqual(names.script('$"ui/crosshair_a.rpak"'), '$"ui/made_a.rpak"')
            self.assertEqual(names.value('hud_icon', 'ui/menu/icon'), 'ui/menu/icon')

    def test_a_script_names_our_assets(self):
        found = assets.Names({'name': 'n', 'namespace': 'ours'}, effects=['P_Muzzle'])
        found.made_models = {'models/a/b.mdl': 'mdl/ours/b.rmdl'}
        text = 'PrecacheParticleSystem( $"P_muzzle" ); PrecacheModel( $"models/a/b.mdl" ); F( $"", $"other", "P_Muzzle" )'
        self.assertEqual(found.script(text), 'PrecacheParticleSystem( $"ours/P_Muzzle" ); PrecacheModel( $"mdl/ours/b.rmdl" ); F( $"", $"other", "P_Muzzle" )')
        self.assertEqual((list(found.effects), list(found.models)), (['p_muzzle'], ['models/a/b.mdl']))


class StatusEffects(unittest.TestCase):
    def test_a_full_list_gives_a_new_name_the_row_of_an_unused_one(self):
        names = [f'effect_{i}' for i in range(status_effects.LIMIT - 1)] + ['effect_3']
        text = '// list\n' + ''.join(f'\t{n}\n' for n in names) + '// end\n'
        rows = lambda text: [m[2] for m in status_effects.ROW.finditer(text)]  # noqa: E731
        used = lambda name: name != 'effect_9'  # noqa: E731
        new = rows(status_effects.with_names(text, ['effect_1', 'our_b', 'our_a'], used))
        self.assertEqual(new, [{'effect_9': 'our_b'}.get(n, n) for n in names[:-1]] + ['our_a'])
        with self.assertRaisesRegex(ValueError, 'our_c'):
            status_effects.with_names(text, ['our_a', 'our_b', 'our_c'], used)

    def test_a_list_with_room_grows_at_its_end(self):
        self.assertEqual(status_effects.with_names('\ta\n// end\n', ['b'], lambda name: False), '\ta\n\tb\n// end\n')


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

    def test_the_lifetime_of_a_projectile_is_set_through_its_function(self):
        made = script_edits.season3_methods('\tm.kv.lifetime = 10\n\tb.kv.lifetime = RandomFloatRange( 1.0, 2.0 ) // x\n\tm.kv.gravity = 1\n')
        self.assertEqual(made, '\tm.SetProjectileLifetime( 10.0 )\n\tb.SetProjectileLifetime( RandomFloatRange( 1.0, 2.0 ) ) // x\n\tm.kv.gravity = 1\n')

    def test_a_prop_with_a_team_is_ready_for_highlights_from_its_creation(self):
        made = '\tentity wall = CreatePropDynamic( MODEL, origin, angles )\n'
        team = '\tSetTeam( wall, team )\n'
        self.assertEqual(script_edits.highlightable_props(made + team), made + '\twall.Highlight_Enable()\n' + team)
        for kept in (made, made + '\twall.Highlight_Enable()\n' + team, made + '\tSetTeam( wallet, team )\n'):
            self.assertEqual(script_edits.highlightable_props(kept), kept)

    def test_a_method_has_the_name_of_season_3(self):
        self.assertEqual(script_edits.season3_methods('if ( a.HasPusherRootParent() )\n'), 'if ( a.HasPusherAncestor() )\n')

    def test_an_asset_that_a_shared_constant_names_comes_along(self):
        shared = script_edits.asset_constants(['global const FX_A = $"P_a"\n\tglobal const asset FX_B = $"P_b"\nconst FX_C = $"P_c"\n'])
        self.assertEqual(shared, {'FX_A': '$"P_a"', 'FX_B': '$"P_b"'})
        text = 'global const FX_B = $"P_b"\nF( FX_A, x.FX_A, FX_B, "FX_A" ) // FX_A\n'
        self.assertEqual(script_edits.with_constants(text, shared), text.replace('F( FX_A', 'F( $"P_a"'))

    def test_a_script_gets_the_value_of_a_constant_that_the_game_lacks(self):
        source = ['global const A = 0.5 // x\nglobal const float B = 2\nglobal const C = A * 2\nconst D = 3\n']
        lost = script_edits.lacking_constants(source, ['global const int B = 4\n'])
        self.assertEqual(lost, {'A': '0.5'})
        self.assertEqual(script_edits.with_constants('F( A, B )\n', lost), 'F( 0.5, B )\n')
        for own in ('global const float A = 0.5\nF( A )\n', 'const A = 0.5\nF( A )\n', 'const array<int> A = [1]\nF( A )\n'):
            self.assertEqual(script_edits.with_constants(own, lost), own)
        self.assertEqual(script_edits.with_constants('const float C = A\n', lost), 'const float C = 0.5\n')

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
            made = sequence_effects.changed_copy(run / 'build.json', '_events')
            place = Path(json.loads(made.read_text())['assetsDir'])
            (place / 'b').write_bytes(b'2')
            (place / 'b').replace(place / 'a.rseq')
            self.assertEqual(((run / 'assets/a.rseq').read_bytes(), (place / 'a.rseq').read_bytes()), (b'1', b'2'))
            self.assertEqual(made.parent.name, 'run1_events')


class SequenceEffectNames(unittest.TestCase):
    @staticmethod
    def sequence(*options, event=b'AE_CL_CREATE_PARTICLE_EFFECT'):
        data = bytearray(208 + 272 * len(options))
        struct.pack_into('<ii', data, 24, len(options), 208)
        for index, text in enumerate(options):
            at, name = 208 + 272 * index, len(data)
            data += event + b'\0'
            data[at + 12:at + 12 + len(text)] = text.encode()
            struct.pack_into('<i', data, at + 268, name - at)
        return bytes(data)

    def test_the_effects_of_a_sequence_are_read_and_renamed(self):
        from effect_event_links import rewrite, sequence_effects as started

        data = self.sequence('P_Swipe follow HAND', 'P_Gone follow HAND')
        self.assertEqual(started(data), {'P_Swipe', 'P_Gone'})
        changed, found = rewrite(data, {'P_Swipe': 'ns/P_Swipe'})
        self.assertEqual(started(changed), {'ns/P_Swipe', 'P_Gone'})
        self.assertEqual(found['unresolved'], ['P_Gone'])

    def test_a_control_point_goes_to_the_effect_under_its_new_name(self):
        from effect_event_links import rewrite, sequence_effects as started

        data = self.sequence('P_Rope 1 follow_attachment HAND', event=b'AE_CL_ADD_PARTICLE_EFFECT_CP')
        changed, _ = rewrite(data, {'P_Rope': 'ns/P_Rope'})
        self.assertEqual(started(changed), {'ns/P_Rope'})
        self.assertIn(b'ns/P_Rope 1 follow_attachment HAND\0', changed)

    def test_the_names_are_checked_once_for_all_sequences(self):
        import effect_event_links as links

        aliases = {f'P_{number}': f'ns/P_{number}' for number in range(50)}
        data, quiet = self.sequence('P_7 follow HAND'), self.sequence()
        checked = links.checked_aliases(aliases)
        with mock.patch.object(links, '_name', wraps=links._name) as asked:
            links.rewrite(quiet, aliases, checked=checked)
            self.assertEqual(asked.call_count, 0)
            made = [links.rewrite(data, aliases, checked=checked) for _ in range(9)]
            self.assertEqual(asked.call_count, 2 * len(aliases))
        self.assertEqual(made, [links.rewrite(data, aliases)] * 9)
        with self.assertRaises(ValueError):
            links.rewrite(data, {'P_7': 'a', 'p_7': 'b'})

    def test_a_started_effect_that_was_not_converted_is_refused(self):
        rows = {'edits': [{'changes': [{'source': 'P_Swipe'}]}], 'unresolved': ['P_Gone']}
        with mock.patch.object(sequence_effects, 'changed_copy', lambda path, suffix: path), \
                mock.patch.object(sequence_effects, 'relink_project', lambda path, aliases: rows):
            self.assertEqual(sequence_effects.linked(['a'], ['P_Swipe'], {'ns/p_swipe': 'ns/P_Swipe_12345678'}, 'ns'), ([Path('a')], {'P_Gone'}))
            with self.assertRaises(ValueError):
                sequence_effects.linked(['a'], ['P_Swipe'], {}, 'ns')


class Script(unittest.TestCase):
    def test_the_script_names_what_was_made(self):
        with tempfile.TemporaryDirectory() as folder:
            mod = types.SimpleNamespace(
                spec={'asset_script': {'prefix': 'X', 'file': 'a.nut', 'constants': {'GUN': 'models/gun.mdl'}}},
                routes={'models/gun.mdl': 'mdl/ports/gun.rmdl'}, document={'effects': [{'name': 'ns/P_Muzzle'}, {'name': 'ns/P_Child'}]}, folder=Path(folder),
                guns={'mp_weapon_gun': 'mp_weapon_resource_r2_gun'}, class_file=lambda route, name: 'scripts/weapons/mp_weapon_resource_r2_gun.txt')
            text = build.Mod.asset_script(mod, {'b.nut': 'StartParticleEffectInWorld( $"ns/P_Muzzle" )', 'a.nut': '$"ns/P_Child"'})['a.nut'][0]
        self.assertIn('global const string GUN = "mdl/ports/gun.rmdl"', text)
        self.assertIn('$"ns/P_Muzzle"', text)
        self.assertNotIn('P_Child', text)
        self.assertRegex(text, r'array<string> function X_GetWeapons\(\)\n\{\n\treturn \[\n\t\t"mp_weapon_resource_r2_gun"')

    def test_the_script_has_every_list_also_without_weapon_files(self):
        mod = types.SimpleNamespace(spec={'asset_script': {'prefix': 'X', 'file': 'a.nut'}}, routes={}, document={'effects': []}, guns={})
        text = build.Mod.asset_script(mod, {})['a.nut'][0]
        for kind in ('Models', 'Effects', 'Weapons'):
            self.assertIn(f'global function X_Get{kind}\n', text)
        self.assertIn('array<string> function X_GetWeapons()\n{\n\treturn []\n}', text)

    def test_the_script_names_a_weapon_under_every_file_it_has(self):
        # A weapon whose only file is an override was in no list, so the game never loaded it.
        mod = types.SimpleNamespace(spec={'asset_script': {'prefix': 'X', 'file': 'a.nut'}, 'classes': {'files': ['overrides/scripts/weapons/x_{weapon}.txt', build.CLASS_FILE]}},
                                    routes={}, document={'effects': []}, guns={'mp_weapon_gun': 'mp_weapon_resource_r2_gun'})
        mod.class_file = types.MethodType(build.Mod.class_file, mod)
        text = build.Mod.asset_script(mod, {})['a.nut'][0]
        self.assertIn('return [\n\t\t"mp_weapon_resource_r2_gun",\n\t\t"x_gun"\n\t]', text)

    def test_the_guns_of_the_game_itself_are_a_list_of_their_own(self):
        mod = types.SimpleNamespace(spec={'asset_script': {'prefix': 'X', 'file': 'a.nut', 'own_guns': True}}, routes={}, document={'effects': []}, guns={},
                                    games=types.SimpleNamespace(own_guns=['mp_weapon_gun']))
        text = build.Mod.asset_script(mod, {})['a.nut'][0]
        self.assertIn('array<string> function X_GetOwnWeapons()\n{\n\treturn [\n\t\t"mp_weapon_gun"\n\t]', text)
        self.assertIn('array<string> function X_GetWeapons()\n{\n\treturn []\n}', text)


class GunNames(unittest.TestCase):
    """A gun has the same class on every game, whichever variants of it a game adds."""

    @staticmethod
    def classes(name, *own):
        targets = types.SimpleNamespace(names=set(own), by_model={'weapons/gun/w_gun': sorted(own)})
        with mock.patch.dict(build.weapon_classes.__globals__, {'model_key': lambda model: 'weapons/gun/w_gun'}):
            return build.weapon_classes(name, {'playermodel': 'models/weapons/gun/w_gun.mdl'}, targets, True)

    def test_a_variant_of_the_game_is_no_new_name(self):
        plain = ['mp_weapon_resource_r2_car', 'mp_weapon_car']
        self.assertEqual(self.classes('mp_weapon_car', 'mp_weapon_car_r2'), plain)
        self.assertEqual(self.classes('mp_weapon_car', 'mp_weapon_car', 'mp_weapon_car_r2'), plain)

    def test_a_class_of_npcs_is_no_name_of_the_gun(self):
        found = self.classes('mp_weapon_hemlok_smg', 'mp_weapon_volt_smg', 'npc_weapon_turret_volt')
        self.assertEqual(found, ['mp_weapon_resource_r2_hemlok_smg', 'mp_weapon_resource_r2_volt_smg', 'mp_weapon_hemlok_smg'])



class Springs(unittest.TestCase):
    """A kick made for the spring of the source game must not swing on another spring with the same name."""

    SOURCE = 'WeaponSprings\n{\n\tlmg { "ADS_roll_damping" "25.0" }\n\tsame { "ADS_roll_damping" "5.0" }\n\tgone { "ADS_roll_damping" "9" }\n}\n'
    TARGET = 'WeaponSprings\r\n{\r\n// note\r\n\tLMG { "ADS_roll_damping" "15.0" }\r\n\tsame { "ads_roll_damping" "5" }\r\n}\r\n'

    def test_a_spring_that_is_another_one_gets_a_row_of_its_own(self):
        source = springs.table(self.SOURCE)
        found = springs.renamed(source, springs.table(self.TARGET))
        self.assertEqual(found, {name: springs.own_name(*source[name]) for name in ('lmg', 'gone')})
        self.assertEqual(springs.renamed(springs.table(self.SOURCE.replace('25.0', '25')), springs.table(self.TARGET)), found)
        self.assertNotEqual(springs.own_name(*springs.table(self.SOURCE.replace('25.0', '26'))['lmg']), found['lmg'])
        text = springs.with_rows(self.TARGET, source, {'lmg': 'src_lmg'})
        self.assertTrue(text.startswith(self.TARGET.removesuffix('}\r\n')))
        self.assertNotRegex(text, r'[^\r]\n')
        made = springs.table(text)
        self.assertEqual([*made], ['lmg', 'same', 'src_lmg'])
        self.assertEqual((made['lmg'][1], made['src_lmg'][1]), (springs.table(self.TARGET)['lmg'][1], source['lmg'][1]))

    def test_a_single_gun_brings_its_springs(self):
        config = 'WeaponData\n{\n"viewkick_spring" "LMG" // kick\nMods\n{\nm { "viewkick_spring_hot" "lmg" }\nn { "viewkick_spring" "same" }\n}\n}\n'
        made, listed = springs.brought(config, self.SOURCE, self.TARGET)
        (new,) = springs.table(listed).keys() - springs.table(self.TARGET).keys()
        self.assertEqual(made, config.replace('"LMG"', f'"{new}"').replace('"lmg"', f'"{new}"'))
        self.assertEqual(springs.table(listed)[new][1], springs.table(self.SOURCE)['lmg'][1])
        self.assertEqual(springs.brought(made, self.SOURCE, listed), (made, None))
        self.assertEqual(springs.brought(config, self.TARGET, self.TARGET), (config, None))

    def test_a_mod_has_only_settings_the_engine_knows(self):
        text = ('WeaponData\n{\n\t"crosshair_index" "0"\n\tMods\n\t{\n\t\ta\n\t\t{\n\t\t\t"crosshair_index" "1" // note\n\t\t\t"fire_rate" "2"\n'
                '\t\t\t"projectile_trail_effect_0_1p" "x"\n\t\t}\n\t\tb { "crosshair_index" "1" "ammo_clip_size" "3" }\n\t}\n}\n')
        made = configs.readable_mods(text)
        self.assertEqual(made.count('crosshair_index'), 1)
        self.assertIn('\t\t{\n\t\t\t"fire_rate" "2"\n\t\t\t"projectile_trail_effect_0_1p" "x"\n\t\t}', made)
        self.assertIn('"ammo_clip_size" "3"', made)
        self.assertEqual(configs.readable_mods(made), made)

    def test_the_limits_of_the_engine(self):
        source = springs.table(self.SOURCE)
        with self.assertRaisesRegex(ValueError, '31 characters'):
            springs.with_rows(self.TARGET, source, {'lmg': 'x' * 32})
        full = 'WeaponSprings\n{\n' + ''.join(f's{i} {{ }}\n' for i in range(springs.LIMIT)) + '}\n'
        with self.assertRaisesRegex(ValueError, 'room for 128'):
            springs.with_rows(full, source, {'lmg': 'src_lmg'})

    def test_a_weapon_names_the_spring_it_brings_in_its_mods_too(self):
        found = names()
        found.own_springs = {'lmg': 'src_lmg'}
        text = 'WeaponData\n{\n"viewkick_spring" "LMG"\nMods\n{\nm { "viewkick_spring_hot" "lmg" }\nn { "viewkick_spring" "same" }\n}\n}\n'
        tree = config_edits.flat('gun.txt', lambda route: text)
        made = config_edits.flat('gun.txt', lambda route: configs.new_class(tree, {}, {}, found.value))
        self.assertEqual(made['viewkick_spring'][1], 'src_lmg')
        self.assertEqual(made['mods'][1]['m'][1]['viewkick_spring_hot'][1], 'src_lmg')
        self.assertEqual(made['mods'][1]['n'][1]['viewkick_spring'][1], 'same')
        self.assertEqual(found.springs, {'lmg': 'src_lmg'})


class PilotGuns(unittest.TestCase):
    """The set of weapons is what the tables of the source game give a pilot."""

    def games(self, folder):
        fire = {'rifle': 'auto', 'pistol': 'semi-auto', 'smart': 'semi-auto', 'turret': 'offhand_hybrid', 'cover': 'offhand', 'secret': 'auto', 'fists': 'offhand_melee'}
        tables = {
            'pilot_weapons': [{'itemRef': f'mp_weapon_{n}', 'hidden': n == 'secret', 'type': kind}
                              for n, kind in (('rifle', 'PILOT_PRIMARY'), ('pistol', 'PILOT_SECONDARY'), ('secret', 'PILOT_PRIMARY'), ('fists', 'PILOT_MELEE'))],
            'burn_meter_rewards': [{'name': n, 'weaponName': 'mp_ability_card'} for n in ('#MAPHACK', '#COVER', '#TURRET', '#Smart')]}
        games = object.__new__(build.Games)
        games.game, games.tools, games.source, games.work = Path(folder), None, types.SimpleNamespace(data={'label': 'Source'}), Path(folder)
        files = {f'scripts/weapons/mp_weapon_{n}.txt': f'WeaponData\n{{\n"printname" "#{n.upper()}"\n"fire_mode" "{mode}"\n}}\n' for n, mode in fire.items()}
        # The campaign's variation of the boost's pistol, and a file that is no weapon.
        files['scripts/weapons/mp_weapon_smart_og.txt'] = '#base "mp_weapon_smart.txt"\nWeaponData\n{\n"damage" "1"\n}\n'
        files['scripts/weapons/springs.txt'] = 'springs\n{\n}\n'
        games.files = types.SimpleNamespace(names=files, text=files.get)
        return games, unittest.mock.patch.object(build, 'Tables', lambda *_: types.SimpleNamespace(table=tables.get))

    def test_guns_of_the_loadouts_and_of_the_boosts(self):
        with tempfile.TemporaryDirectory() as folder:
            games, tables = self.games(folder)
            with tables:
                self.assertEqual([*games.pilot_guns], ['mp_weapon_rifle', 'mp_weapon_pistol', 'mp_weapon_smart'])

    def test_a_job_with_fewer_guns_than_the_game_says_so(self):
        with tempfile.TemporaryDirectory() as folder:
            games, tables = self.games(folder)
            with tables:
                self.assertEqual(games.left_out([types.SimpleNamespace(kind='pilot', guns={'mp_weapon_rifle': ''}), types.SimpleNamespace(kind='pilot', guns={})]),
                                 ['mp_weapon_pistol', 'mp_weapon_smart'])
                said = []
                games.report = said.append
                stop = types.SimpleNamespace(kind='pilot', folder=Path('f'), guns={'mp_weapon_rifle': ''}, steps=lambda: [build.Step('content of f', unittest.mock.Mock(side_effect=InterruptedError)), build.Step('effect names of f', lambda: None)])
                with self.assertRaises(InterruptedError):
                    build.make_all(games, [stop], Path(folder), 'x')
        self.assertIn('2 of 3 pilot weapons of Source are not in this job: mp_weapon_pistol, mp_weapon_smart', said[0])


class Lacking(unittest.TestCase):
    """A finished mod that names something nobody has is not finished."""

    GUN = {
        'model': ('viewmodel', 'mdl/ports/gun_1/ptpov_gun.rmdl'), 'widget': ('ui', 'ui/ns_sight'), 'icon': ('hud_icon', 'ns/r2_ui/gun'),
        'effect': ('fx_muzzle_flash_view', 'ns/P_Muzzle'), 'impact table': ('impact_effect_table', 'ns_gun'),
        'script function': ('OnWeaponActivate', 'OnWeaponActivate_gun'),
    }

    def contents(self, *without):
        rows = ''.join(f'"{key}" "{value}"\n' for kind, (key, value) in self.GUN.items() if kind not in without)
        return {
            'scripts/weapons/gun.txt': 'WeaponData\n{\n"fx_muzzle_flash_attach" "muzzle_flash"\n"mesh" "models/part"\n' + rows + '}\n',
            'scripts/impacts/ns_gun.txt': '"impact"\n{\n"FX"\n{\n"default" "ns/P_Hit"\n"flesh" "none"\n}\n}\n',
            'scripts/vscripts/gun.gnut': '// $"mdl/old.rmdl"\nPrecacheParticleSystem( $"ns/P_Shot" ) // "a // b"\nPrecacheModel( $"mdl/drop.rmdl" )\n',
        }

    def have(self, lost=''):
        paths = {'mdl/ports/gun_1/ptpov_gun.rmdl', 'ui/ns_sight.rpak', 'effect/ns/P_Muzzle.rpak', 'effect/ns/P_Hit.rpak', 'effect/ns/P_Shot.rpak', 'mdl/drop.rmdl'}
        return lacking.Have([lacking.tf2port.name_guid(p) for p in paths if p != lost], {'ns/r2_ui/gun'} - {lost}, {'ns_gun'} - {lost},
                            {'OnWeaponActivate_gun'} - {lost})

    def test_a_complete_mod_has_no_fault(self):
        self.assertEqual(lacking.find(self.contents(), self.have(), lambda *_: True), ([], []))

    def test_each_kind_of_missing_name_is_a_fault(self):
        for lost, name in {
            'mdl/ports/gun_1/ptpov_gun.rmdl': 'model mdl/ports/gun_1/ptpov_gun.rmdl', 'ui/ns_sight.rpak': 'widget ui/ns_sight', 'ns/r2_ui/gun': 'icon ns/r2_ui/gun',
            'effect/ns/P_Muzzle.rpak': 'effect ns/P_Muzzle', 'effect/ns/P_Hit.rpak': 'effect ns/P_Hit', 'effect/ns/P_Shot.rpak': 'asset ns/P_Shot',
            'mdl/drop.rmdl': 'asset mdl/drop.rmdl', 'ns_gun': 'impact table ns_gun', 'OnWeaponActivate_gun': 'script function OnWeaponActivate_gun',
        }.items():
            with self.subTest(lost):
                errors, notes = lacking.find(self.contents(), self.have(lost), lambda *_: True)
                self.assertEqual(([e.partition(' (')[0] for e in errors], notes), ([name], []))

    def test_a_widget_of_the_target_game_is_a_fault_in_a_weapon_with_its_own(self):
        text = {'Mod/scripts/weapons/gun.txt': 'WeaponData\n{\n"hud_icon" "ui/menu/icon"\n"Rui"\n{\n"ui" "ui/crosshair_a"\n}\n}\n'}
        self.assertEqual(lacking.other_widgets(text, lambda kind, name: False), ['widget ui/crosshair_a (Mod/scripts/weapons/gun.txt) is the one of the target game'])
        self.assertEqual(lacking.other_widgets(text, lambda kind, name: True), [])
        self.assertEqual(lacking.other_widgets(text, lambda kind, name: False, lambda route: text[route]), [])

    def test_who_made_the_mistake(self):
        source = lacking.Source({'models/weapons/at_rifle/w_at_rifle.mdl', 'scripts/impacts/gun.txt'}, {'P_Muzzle'}, {'ns'})
        lost = [('model', 'models/weapons/at_rifle/w_at_rifle.mdl'), ('model', 'models/weapons/at_rifle/ptpov_at_rifle.rmdl'), ('model', 'mdl/ports/gun.rmdl'),
                ('effect', 'P_Muzzle'), ('effect', 'ns/P_Any'), ('impact table', 'gun'), ('impact table', 'ns_gun'), ('script function', 'OnWeaponActivate_gun')]
        self.assertEqual([row for row in lost if not source(*row)], [])
        for row in (('model', 'models/typo.mdl'), ('effect', 'P_Typo'), ('impact table', 'typo')):
            self.assertFalse(source(*row), row)

    def test_a_name_the_source_game_lacks_too_is_only_told(self):
        errors, notes = lacking.find(self.contents(), self.have('effect/ns/P_Muzzle.rpak'), lambda kind, name: name != 'ns/P_Muzzle')
        self.assertEqual((errors, len(notes)), ([], 1))

    def test_a_package_that_is_not_loaded_does_not_count(self):
        with tempfile.TemporaryDirectory() as folder:
            place = Path(folder) / 'paks/Win64'
            place.mkdir(parents=True)
            for name in ('a.rpak', 'b.rpak'):
                (place / name).touch()
            (place / 'preload.rson').write_text('Paks:\n[\n    a.rpak\n    gone.rpak\n]\n')
            self.assertEqual([p.name for p in lacking.loaded(folder)], ['a.rpak'])

    def test_sounds(self):
        fine = {'status': 'complete', 'blocked': {}, 'unknown': {}, 'exported': ['a'], 'unresolved': ['a name of the source game with a mistake']}
        self.assertEqual(lacking.sound_faults(fine), [])
        for change in ({'blocked': {'a': 'why'}}, {'unknown': {'a': 'gun.txt'}}, {'available': ['a']}, {'status': 'unavailable', 'reason': 'why'}):
            self.assertEqual(len(lacking.sound_faults(fine | change)), 1)

    def test_a_sound_nobody_has_is_found_where_games_put_sounds(self):
        names_ = lacking.port_sounds.sound_names
        with tempfile.TemporaryDirectory() as folder:
            game, port = Path(folder) / 'game', Path(folder) / 'port'
            for place, sounds in ((game, ('Gun_Fire', 'Old_Typo')), (port, ('Gun_Fire', 'Old_Typo', 'Our_Typo'))):
                place.mkdir()
                for number, sound in enumerate(sounds):
                    (place / f'{number}.txt').write_text(f'WeaponData\n{{\n"fire_sound" "{sound}"\n"printname" "Any"\n}}\n')
            read, known = names_.Texts([game]), {names_.event_key('Gun_Fire')}
            sounds = names_.Sounds(known, lambda: [read])
            self.assertEqual(names_.unknown([port], known, read.names, sounds), {'Our_Typo': '2.txt'})

    def test_a_quoted_block_name_of_the_target_game_is_no_lost_sound(self):
        names_ = lacking.port_sounds.sound_names
        with tempfile.TemporaryDirectory() as folder:
            for place, text in (('source', '"Gun_Fire"\n{\n}\n'), ('target', '"WeaponData"\n{\n}\n'), ('port', '"WeaponData"\n{\n}\n"Typo"\n{\n}\n')):
                (Path(folder) / place).mkdir()
                (Path(folder) / place / 'gun.txt').write_text(text)
            source, target = (names_.Texts([Path(folder) / place]) for place in ('source', 'target'))
            known = {names_.event_key('Gun_Fire')}
            sounds = names_.Sounds(known, lambda: [source, target])
            self.assertEqual(names_.unknown([Path(folder) / 'port'], known, names_.Origin(source, target).said, sounds), {'Typo': 'gun.txt'})

    def test_a_control_that_changes_nothing_does_not_hold_a_sound_back(self):
        bank = types.SimpleNamespace(event=lambda name: {'name': name, 'actions': [{'action': 'named_control', 'idle': name == 'Flak'}]}, idle=lambda action: action['idle'])
        ready, blocked = lacking.port_sounds._importable(bank, {'Flak', 'Duck'})
        self.assertEqual((ready, list(blocked)), (['Flak'], ['Duck']))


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

    def test_an_empty_number_is_a_number_for_scripts(self):
        """Titanfall 1 leaves numbers empty. The engine reads 0, but a script gets a text and ends (R5 Reloaded, 2027-01-02)."""
        made = self.made('WeaponData\n{\n"charge_cooldown_time" ""\n"burst_fire_count" " "\n"bolt_speed" ""\n"viewmodel" ""\n"fire_rate" "5"\n'
                         'Mods\n{\nslow { "charge_cooldown_time" "" }\n}\n}\n')
        self.assertEqual({n: made[n][1] for n in ('charge_cooldown_time', 'burst_fire_count', 'projectile_launch_speed', 'viewmodel', 'fire_rate')},
                         {'charge_cooldown_time': '0.0', 'burst_fire_count': '0', 'projectile_launch_speed': '0.0', 'viewmodel': '', 'fire_rate': '5'})
        self.assertEqual(made['mods'][1]['slow'][1]['charge_cooldown_time'][1], '0.0')

    def test_a_replaced_weapon_keeps_the_mods_that_only_the_game_gives_it(self):
        """The loot table of the game gives a weapon the mod crate, and a name that the file lacks is a script error."""
        game = self.tree('WeaponData\n{\nMods\n{\ncrate { }\nGOLD { }\nfinite { "ammo_stockpile_max" "200" }\n}\n}\n')
        made = 'WeaponData\n{\n\t"Mods"\n\t{\n\t\t"gold"\n\t\t{\n\t\t\t"zoom_fov"\t"40"\n\t\t}\n\t}\n}\n'
        for text in (made, made.replace('\n\t}\n}', '}}'), 'WeaponData\n{\n}\n', 'WeaponData\n{ "a" "b" }\n'):
            kept = configs.with_game_mods(text, game)
            mods = self.tree(kept)['mods'][1]
            self.assertEqual(set(mods), {'gold', 'crate', 'finite'})
            self.assertEqual(mods['finite'][1]['ammo_stockpile_max'][1], '200')
            self.assertEqual(mods['gold'][1].get('zoom_fov', ['', ''])[1], '40' if 'gold' in text else '')
            self.assertEqual(list(mods)[0] if 'gold' in text else 'gold', 'gold')
            self.assertEqual(configs.with_game_mods(kept, game), kept)
        self.assertEqual(configs.with_game_mods(made, {}), made)

    def test_npcs_get_the_lock_type_under_the_name_the_engine_reads(self):
        text = 'npc_titan\r\n{\r\n\tSmartAmmoLockType\t\tlarge [$mp] // big\r\n\t"smartammolocktype" "any"}\r\n'
        made = ai_settings.engine_names(text)
        self.assertIn('\tSmartAmmoLockType\t\tlarge [$mp] // big\r\n\teSmartAmmoLockType\t\tlarge [$mp] // big\r\n', made)
        self.assertEqual(ai_settings.engine_names(made), made)
        self.assertEqual(ai_settings.engine_names('a\n{\nHealth 5\n}\n'), 'a\n{\nHealth 5\n}\n')
        known = {row['name'] for row in json.loads((rut_paths.ROOT / 'foundation/profiles/ai/schema.json').read_text(encoding='utf-8'))['settings']}
        for old, new in ai_settings.RENAMED.items():
            self.assertNotIn(old, known)
            self.assertIn(new, known)

    def test_the_last_burst_of_a_clip_is_fired_to_the_end(self):
        def needed(burst, minimum):
            text = 'WeaponData\n{\n\t"projectilemodel" "a"\n\t"burst_fire_count" "%s"\n\t"ammo_min_to_fire" "%s"\n}\n' % (burst, minimum)
            return weapon_config.scalar_settings(weapon_config.adapt_s3_weapon_config(text))['ammo_min_to_fire']

        self.assertEqual(needed(4, 4), '1')
        self.assertEqual(needed(3, 3), '1')
        # without a burst the minimum is a rule of the weapon, not of its burst
        self.assertEqual(needed(0, 2), '2')

    def test_an_automatic_weapon_empties_a_clip_it_could_start_on(self):
        def relaxed(mode, minimum, spent):
            text = f'WeaponData\n{{\n"projectilemodel" "a"\n"fire_mode" "{mode}"\n"ammo_min_to_fire" "{minimum}"\n{spent}}}\n'
            return weapon_config.scalar_settings(weapon_config.adapt_s3_weapon_config(text)).get('rapid_fire_overrides_min_ammo')

        self.assertEqual(relaxed('auto', 9, ''), '1')
        # a shot that spends all it asks for, and weapons that fire once a pull, keep the check
        self.assertIsNone(relaxed('auto', 4, '"ammo_per_shot" "4"\n'))
        self.assertIsNone(relaxed('semi-auto', 2, ''))

    def test_the_weapon_in_the_hands_is_not_blurred(self):
        text = 'WeaponData\n{\n"projectilemodel" "a"\n"dof_nearDepthEnd" "6.6"\nMods\n{\nsight\n{\n"dof_zoom_nearDepthEnd" "9"\n}\n}\n}\n'
        made = weapon_config.adapt_s3_weapon_config(text)
        settings = weapon_config.scalar_settings(made)
        self.assertEqual({settings[name] for name in weapon_config.S3_NEAR_BLUR}, {'0'})
        self.assertNotIn('"9"', made)

    def test_the_weapon_in_the_world_is_held_by_the_bones_of_its_owner(self):
        # Titanfall 2 merges them unless the weapon is in the attachment of a hand, Season 3 only when the weapon asks for it.
        def held(more=''):
            return self.made('WeaponData\n{\n"playermodel" "models/w_gun.mdl"\n%s}\n' % more).get(weapon_config.BONE_MERGE, ['', None])[1]

        self.assertEqual(held(), '1')
        self.assertEqual(held('"projectile_adjust_to_hand" "0"\n'), '1')
        self.assertIsNone(held('"projectile_adjust_to_hand" "1"\n'))
        self.assertEqual(held('"bone_merge_world_model" "0"\n'), '0')
        self.assertNotIn(weapon_config.BONE_MERGE, self.made('WeaponData\n{\n"damage" "5"\n}\n'))
        based = '#base "other.txt"\nWeaponData\n{\n"playermodel" "a"\n}\n'
        self.assertEqual(weapon_config.adapt_s3_world_model(based), based)

        def own(more):
            row = {'from': 'gun', 'copy': ['viewmodel', 'playermodel']}
            return values(configs.own_file(OWN, tree() | more, row, lambda key, value: value))[weapon_config.BONE_MERGE]

        self.assertEqual(own({}), '1')
        self.assertEqual(own({'projectile_adjust_to_hand': ['projectile_adjust_to_hand', '1']}), '0')

    def test_a_finished_weapon_that_nothing_holds_is_told(self):
        ours = 'mdl/ports/w_gun.rmdl'
        loose = lambda **more: configs.loose_world_model({k: [k, v] for k, v in {'playermodel': ours, **more}.items()}, lambda m: m == ours)  # noqa: E731
        self.assertTrue(loose())
        self.assertTrue(loose(bone_merge_world_model='0'))
        self.assertFalse(loose(bone_merge_world_model='1'))
        self.assertFalse(loose(projectile_adjust_to_hand='1'))
        self.assertFalse(loose(playermodel='mdl/w_stock.rmdl'))

    def test_a_weapon_without_a_projectile_fires_bullets(self):
        # Season 3 fires a projectile when a weapon does not say, and ends the match when there is no model for it.
        self.assertEqual(self.made('WeaponData\n{\n"damage" "5"\n}\n')['ballistic_type'][1], 'hitscan')
        self.assertNotIn('ballistic_type', self.made('WeaponData\n{\n"projectilemodel" "models/bolt.mdl"\n"projectile_launch_speed" "5"\n}\n'))
        self.assertEqual(self.made('WeaponData\n{\n"ballistic_type" "projectile"\n}\n')['ballistic_type'][1], 'projectile')
        based = '#base "other.txt"\nWeaponData\n{\n"lifetime_shots_default" "1"\n}\n'  # the other file can name the model
        self.assertEqual(configs.adapt_s3_weapon_config(based), based)

    def test_a_core_an_npc_fires_gets_a_charge_for_the_npc_only(self):
        def made(charge, attack='"OnWeaponNpcPrimaryAttack" "Fire"\n'):
            return self.made('WeaponData\n{\n"core_duration" "1"\n"charge_time" "%s"\n%sMods\n{\n}\n}\n' % (charge, attack))

        core = made('0.0')
        self.assertEqual(core['charge_time'][1], '0.0')
        self.assertGreater(float(core['mods'][1][configs.NPC_CORE_MOD][1]['charge_time'][1]), 0)
        for other in (made('0.5'), made('0.0', '')):
            self.assertNotIn(configs.NPC_CORE_MOD, other['mods'][1])
        script = rut_paths.ROOT / 'mods/titan-systems/payload/mods/ResourceTitansCore/scripts/vscripts/sh_resource_tf2_titans.gnut'
        self.assertIn(f'NPC_CORE_MOD = "{configs.NPC_CORE_MOD}"', script.read_text(encoding='utf-8'))

    def test_an_unknown_meaning_is_refused(self):
        with self.assertRaises(ValueError):
            self.made('WeaponData\n{\n"projectile_damage_reduction_per_bounce" "0.5"\n}\n')

    def test_callbacks_amped_copies_and_changes(self):
        made = self.made('WeaponData\n{\n"OnWeaponPrimaryAttack" "Fire_Gun"\nMods\n{\nburn_mod_gun { "is_burn_mod" "1" "tracer_effect" "x" }\n}\n}\n',
                         {'damage': '5'}, {'Fire_Gun': 'Our_Fire'})
        self.assertEqual((made['onweaponprimaryattack'][1], made['damage'][1]), ('Our_Fire', '5'))
        self.assertEqual([*made['mods'][1]['burn_mod_gun_resource_suppressed'][1]], ['is_burn_mod'])

    def test_each_gun_is_made_by_1_folder(self):
        games = types.SimpleNamespace(class_guns=lambda kind: {'a': 'x_a', 'b': 'x_b'}, work=Path(), effects=(), stock_images=(), stock_widgets=(), label=str, own_springs={},
                                      source=types.SimpleNamespace(id='tf2'))
        rest = build.Mod(games, {'name': 'n', 'namespace': 'n', 'classes': {}}, 'f', taken={'b'})
        own = build.Mod(games, {'name': 'm', 'namespace': 'm', 'classes': {'guns': ['b']}}, 'f', taken={'b'})
        self.assertEqual((rest.guns, own.guns), ({'a': 'x_a'}, {'b': 'x_b'}))
        with self.assertRaisesRegex(ValueError, 'is empty'):
            build.Mod(games, {'name': 'm', 'namespace': 'm', 'classes': {'guns': []}}, 'f')
        with self.assertRaisesRegex(ValueError, 'same gun: b '):
            build.make_all(None, [own, own], None, '')

    def test_no_recipe_has_an_empty_list_of_guns(self):
        for path in BUNDLED.glob('*/specs/*.json'):
            classes = json.loads(path.read_text(encoding='utf-8')).get('classes', {})
            self.assertTrue(classes.get('guns', True), path)
        self.assertEqual(self.rules('ResourceRetailLstar')['guns'], ['mp_weapon_lstar'])

    def test_the_scripts_have_every_function_the_specs_name(self):
        for folder in ('TFWeapons', 'ResourceRetailLstar'):
            base = BUNDLED / 'tf2-weapons'
            rules = json.loads((base / f'specs/{folder}.json').read_text(encoding='utf-8'))['classes']
            code = ''.join(p.read_text(encoding='utf-8') for p in (base / 'payload/mods' / folder).rglob('*nut'))
            for function in rules['callbacks'].values():
                self.assertIn(f'global function {function}\n', code)

    def rules(self, folder):
        return json.loads((BUNDLED / f'tf2-weapons/specs/{folder}.json').read_text(encoding='utf-8'))['classes']

    def test_mods_of_1_game_share_its_impact_tables(self):
        made = assets.shared_tables({'gun_long': 'FX { "C" "a" } // note', 'gun': 'FX\n{\n"C" "A"\n}', 'other': 'FX { "C" "b" }'}, 'resource/tf2')
        self.assertEqual(made, {'gun': 'resource/tf2/gun', 'gun_long': 'resource/tf2/gun', 'other': 'resource/tf2/other'})

    def test_only_the_server_has_the_shots_of_npcs(self):
        """The engine stops at a weapon whose NPC shot is also in the client's scripts."""
        folder = Path(__file__).resolve().parents[1] / 'mods/tf1-weapons'
        named = set(re.findall(r'"OnWeaponNpcPrimaryAttack": "(\w+)"', (folder / 'edits/stand_ins.json').read_text('utf-8')))
        self.assertTrue(named)
        only = set()
        for script in (folder / 'payload').rglob('*.gnut'):
            for block in re.findall(r'^#if SERVER\n(.*?)^#endif', script.read_text('utf-8'), re.M | re.S):
                only.update(re.findall(r'^global function (\w+)', block, re.M))
        self.assertEqual(named - only, set())

    def made_mod(self, folder, files):
        """The mod with the real operations of a folder, over a small source game."""
        shown = types.SimpleNamespace(names={n.casefold() for n in files}, text=lambda route: files[route])
        guns = {'mp_weapon_defender': 'mp_weapon_resource_r2_defender'}
        tf2 = NamedGame('tf2')
        games = types.SimpleNamespace(class_guns=lambda kind: guns, work=Path(), effects=['P_Hit'], stock_images={'r2_ui/gun': 1}, stock_widgets=(), label=str, files=shown,
                                      source=tf2, by_game=lambda found: {tf2: found},
                                      replaced_settings=lambda place: {}, own_springs={})
        spec = {'name': 'pack', 'namespace': 'ns', 'images': 'own', 'classes': self.rules(folder) | {'guns': [*guns]}}
        return build.Mod(games, spec, 'f')

    def test_a_ported_weapon_takes_nothing_from_the_weapon_of_the_target_game_with_its_name(self):
        gun = ('WeaponData\n{\n"viewmodel" "models/gun/ptpov_gun.mdl"\n"playermodel" "models/gun/w_gun.mdl"\n"hud_icon" "r2_ui/gun"\n'
               '"impact_effect_table" "Exp_Gun"\n"OnWeaponPrimaryAttack" "OnWeaponPrimaryAttack_weapon_defender"\n"npc_max_range" "5000"\n}\n')
        mod = self.made_mod('TFWeapons', {'scripts/weapons/mp_weapon_defender.txt': gun, 'scripts/impacts/exp_gun.txt': 'FX\n{\n"C" "P_Hit"\n}\n'})
        mod.names.made_models = {'models/gun/ptpov_gun.mdl': 'mdl/ports/ptpov_gun.rmdl', 'models/gun/w_gun.mdl': 'mdl/ports/w_gun.rmdl'}
        made = mod.texts()
        text = made['overrides/scripts/weapons/mp_weapon_r2_defender.txt'][0]
        self.assertNotIn('#base', text)
        found = values(text)
        self.assertEqual((found['viewmodel'], found['playermodel']), ('mdl/ports/ptpov_gun.rmdl', 'mdl/ports/w_gun.rmdl'))
        self.assertEqual((found['hud_icon'], found['impact_effect_table']), ('pack/r2_ui/gun', 'resource/tf2/exp_gun'))
        self.assertEqual((found['onweaponprimaryattack'], found['npc_max_range']), ('ResourceTF2_FireDefender', '5000'))
        self.assertIn('"ns/P_Hit"', made['scripts/impacts/resource/tf2/exp_gun.txt'][0])

    def test_every_ported_weapon_of_the_plugin_is_replaced_by_a_complete_one(self):
        place = 'overrides/scripts/weapons/mp_weapon_r2_{weapon}.txt'
        for folder in ('TFWeapons', 'ResourceRetailLstar'):
            self.assertIn(place, self.rules(folder)['files'])
            self.assertTrue({build.CLASS_FILE, 'overrides/' + build.CLASS_FILE} & set(self.rules(folder)['files']))
        # The loadout menu mod sorts before TFWeapons and has older files of the same names.
        self.assertTrue(all(name.startswith('overrides/') for name in self.rules('TFWeapons')['files']))
        listed = lambda path: re.findall(r'"(mp_weapon_r2_\w+)",?\n', path.read_text(encoding='utf-8'))  # noqa: E731
        plugin = listed(PLUGIN / 'script/scripts/vscripts/sh_npc_intellect_weapons.gnut')
        self.assertEqual(set(plugin), {p.stem for p in (PLUGIN / 'script/scripts/weapons').glob('mp_weapon_r2_*.txt')})
        test = PLUGIN / 'dev/npc_squad_test.gnut'
        self.assertEqual(listed(test), plugin)
        # Weapons that soldiers do not carry come from the mods that load them.
        told = '"resourcePortedWeapons" in getroottable()'
        self.assertIn(told, test.read_text(encoding='utf-8'))
        for script in ('TFWeapons/scripts/vscripts/sh_TFWeapons.gnut', 'ResourceRetailLstar/scripts/vscripts/sh_resource_retail_lstar_init.gnut'):
            self.assertIn(told, (BUNDLED / 'tf2-weapons/payload/mods' / script).read_text(encoding='utf-8'))

    def test_soldiers_shoot_as_the_files_of_titanfall_2_say(self):
        own = ('burst', 'rest_time', 'range')
        for folder in ('TFWeapons', 'ResourceRetailLstar'):
            for gun, changes in self.rules(folder).get('change', {}).items():
                self.assertFalse([name for name in changes if name.startswith('npc_') and any(word in name for word in own)], gun)

    def test_installed_models_are_not_converted_again(self):
        mod = self.made_mod('TFWeapons', {})
        mod.games.profile = build.tf2port.load_profile()
        mod.reuse, route = True, 'mdl/ports/w_gun_abcdef01/w_gun.rmdl'
        mod.games.source = types.SimpleNamespace(id='tf2', paths=None, named_models=lambda names: [('pak', n, 'abcdef0123') for n in names])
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
            mod.games.report, mod.games.game = said.append, None
            with mock.patch.object(build.tf2port, 'port_models', lambda names, *_, **__: dict.fromkeys(names, 'made again')), \
                    mock.patch.object(build.Mod, 'link_events', None):
                mod.models(['models/gun/w_gun.mdl'], 'pack', None)
            self.assertIn('there.rpak has models/gun/w_gun.mdl without its screens', said[0])
            self.assertEqual(mod.routes, {'models/gun/w_gun.mdl': 'made again'})

    def test_both_models_of_a_weapon_come_from_the_same_game(self):
        ours = 'mdl/ports/gun.rmdl'
        tree = lambda view, world, **more: {'viewmodel': ['viewmodel', view], 'playermodel': ['playermodel', world], **more}  # noqa: E731
        split = lambda t: configs.split_pairs(t, lambda model: model == ours)  # noqa: E731
        self.assertEqual(split(tree(ours, 'mdl/w.rmdl')), [('', 'playermodel')])
        self.assertEqual(split(tree('mdl/v.rmdl', ours)), [('', 'viewmodel')])
        skin = lambda **models: {'mods': ['Mods', {'skin': ['skin', {k: [k, v] for k, v in models.items()}]}]}  # noqa: E731
        self.assertEqual(split(tree(ours, ours, **skin(viewmodel='mdl/v2.rmdl', playermodel='mdl/w2.rmdl'))), [])
        self.assertEqual(split(tree(ours, ours, **skin(viewmodel='mdl/v2.rmdl'))), [('Mods/skin', 'viewmodel')])
        self.assertEqual(split(tree(ours, 'mdl/w.rmdl', **skin(damage='5'))), [('', 'playermodel')])
        self.assertEqual(split({'viewmodel': ['viewmodel', ours]}), [])

    def test_no_weapon_takes_one_model_without_the_other(self):
        rows = [(path.name, route, row) for path in sorted(BUNDLED.glob('*/specs/*.json'))
                for route, row in json.loads(path.read_text(encoding='utf-8')).get('weapons', {}).items()]
        self.assertTrue(rows)
        for name, route, row in rows:
            taken = {*row.get('copy', ()), *row.get('set', {})} & set(configs.MODEL_PAIR)
            self.assertIn(len(taken), (0, 2), f'{name}: {route}')
        with self.assertRaises(ValueError):
            configs.own_file('WeaponData\n{\n}\n', {}, {'from': 'gun', 'copy': ['viewmodel']}, None)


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

    def test_a_mod_that_reuses_models_replaces_only_packages_of_the_same_name(self):
        mod = build.Mod.__new__(build.Mod)
        mod.games, mod.folder, mod.work, mod.ui_name = mock.Mock(game=Path('game')), Path('out/Guns'), Path('work'), 'guns'
        rows = [{'path': f'game/mods/{n}', 'valid': True, 'paks': {'Win64': {'preload': ['models.rpak', 'effects.rpak']}}} for n in ('Guns', 'Other')]
        there = [Path('models.rpak'), Path('effects.rpak'), Path('idle.rpak')]
        for reuse, old, new in ((False, there, []), (True, there[1:2], there[:1])):
            mod.reuse = reuse
            with mock.patch.object(build.redeploy, 'scan', return_value={'mods': rows}), mock.patch.object(keep, 'named'), \
                    mock.patch.object(keep, 'packages', return_value=there), mock.patch.object(keep, 'keep', return_value=None) as run:
                mod.kept([Path('work/effects.rpak')])
            self.assertEqual(run.call_args.args[1:3], (old, [Path('work/effects.rpak'), *new]))
            self.assertEqual(run.call_args.args[3], [*new, *there])

    def test_a_bank_makes_only_its_own_events_also_when_one_is_installed(self):
        with tempfile.TemporaryDirectory() as folder:
            game = Path(folder)
            (game / build.mod_banks.SHIP).mkdir(parents=True)
            (game / build.mod_banks.PROJECT).write_bytes(b'project')
            for there in (False, True):  # fit() joins it with the installed one, see shared_audio_tests
                if there:
                    (game / build.mod_banks.SHIP / 'guns_audio.mbnk').write_bytes(b'bank')
                with mock.patch('universal_map_audio_names.miles_inventory', return_value=[('guns_audio.mbnk', 'cloak_on')]), \
                        mock.patch.object(build.mod_banks, '_place', return_value=([], None, False)), \
                        mock.patch.object(build.mod_banks, 'bank_names', return_value=[]), \
                        mock.patch.object(build.port_sounds, 'deliver', return_value={'status': 'complete'}) as run:
                    build.mod_banks.add_bank(game, 'mod', game, game / 'work', 'guns', sources=[], events=['gun_fire'])
                self.assertEqual(run.call_args.kwargs['events'], ['gun_fire'])

    def test_a_finished_weapon_can_extend_a_file_of_the_game(self):
        mod = build.Mod.__new__(build.Mod)
        mod.games = mock.Mock(own_text=lambda route: ({'scripts/weapons/_base.txt': '"WeaponData" { "viewmodel" "theirs" "playermodel" "theirs" }'}[route], 'utf-8'))
        with tempfile.TemporaryDirectory() as folder:
            mod.folder, mod.routes = Path(folder), {'gun': 'ours'}
            place = 'overrides/scripts/weapons/gun.txt'
            (mod.folder / place).parent.mkdir(parents=True)
            (mod.folder / place).write_text('#base "_base.txt"\n"WeaponData" { "viewmodel" "ours" }')
            mod.check_models(place)
        mod.games.report.assert_called_once()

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


class DrivenModels(unittest.TestCase):
    def test_a_model_that_stays_in_a_package_in_use_gets_its_line(self):
        from weapons import material_models as listed
        with tempfile.TemporaryDirectory() as d:
            new, used = Path(d, 'mod/paks/Win64/new.rpak'), Path(d, 'installed/used.rpak')
            new.parent.mkdir(parents=True)
            new.touch()
            route = 'material/models/weapons/lstar/lstar_heat_charge_sknp.rpak'
            final = route.replace('_sknp', '_0123abcd_sknp')
            guid = listed.tf2port.name_guid
            wanted = [{'guid': guid('m.rmdl'), 'name': 'm.rmdl', 'type': 'mdl_', 'dependencies': [guid(final)]},
                      {'guid': guid(final), 'name': final, 'type': 'matl', 'dependencies': []}]
            with mock.patch.object(listed.tf2port, 'Tools'), \
                    mock.patch.object(listed.tf2port, 'listings', lambda _, paks, kept: {pak: wanted if pak == used else [] for pak in paks}), \
                    mock.patch.object(listed, '_row', lambda *_: (1, 2, 1, 3, 4, 5)):
                with self.assertRaises(ValueError):
                    listed.write(Path(d, 'mod'), 'm.rmdl', route)
                listed.write(Path(d, 'mod'), 'm.rmdl', route, [used])
                listed.write(Path(d, 'mod'), 'm.rmdl', route, [used])
            self.assertEqual(Path(d, 'mod', listed.NAME).read_text(), '1 2 1 3 4 5 m.rmdl\n')
            contracts = json.loads(Path(d, 'mod', listed.CONTRACTS).read_text())['contracts']
            self.assertEqual([(row['route'], int(row['material'], 16), int(row['model'], 16), row['properties']) for row in contracts], [(final, 2, 1, ['opacity'])])
            texts = {'m/a.gnut': f'x( "{final}" )\ny( "{route}" )', 'm/' + listed.CONTRACTS: json.dumps({'contracts': contracts})}
            have = lacking.Have([guid(final)])
            self.assertEqual(lacking.find(texts, have, lambda *_: True)[0], [f'material {route} (m/a.gnut)'])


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

    def faults(self, extra, view=(), was='', code=CODE, model='a.rmdl'):
        with tempfile.TemporaryDirectory() as folder:
            stock, own = Path(folder, 'stock'), Path(folder, 'mod')
            for place in (stock, own):
                place.mkdir()
            (stock / 'a.nut').write_text('void function Wait( entity e )\n{\n\te.EndSignal( "OnDestroy" )\n}\n', encoding='utf-8')
            (own / 'a.nut').write_text(code, encoding='utf-8')
            scripts = attachments.Scripts([stock / 'a.nut', own / 'a.nut'], stock)
        text = 'WeaponData\n{\n"projectilemodel" "' + model + '"\n' + extra + '}\n'
        return attachments.script_faults(config_edits.flat('gun', lambda route: text), scripts, view, was)

    def test_a_callback_that_no_script_has_is_told(self):
        errors, notes = self.faults('"OnWeaponReload" "Fire"\n"OnWeaponActivate" "Gone"\n"only_x" "Gone"\n')
        self.assertEqual((len(errors), notes), (1, []))
        self.assertIn('OnWeaponActivate names the function Gone', errors[0])

    def test_a_weapon_mod_that_a_script_gives_and_the_weapon_lacks_is_told(self):
        code = """global function Aim
void function Aim( entity weapon )
{
	array<string> mods = weapon.GetMods()
	mods.append( "wide" )
	mods.append( "small_lock" )
	weapon.SetMods( mods )
}
"""
        errors, notes = self.faults('"OnWeaponStartZoomIn" "Aim"\n"Mods" { "wide" { "spread" "1" } }\n', code=code)
        self.assertEqual((errors, len(notes)), ([], 1))
        self.assertIn('the mod small_lock in Aim', notes[0])

    def test_a_signal_that_nothing_registers_and_the_old_class_name_are_told(self):
        code = """global function Fire
void function Fire( entity weapon )
{
	RegisterSignal( "Own" )
	weapon.EndSignal( "OnDestroy" )
	weapon.Signal( "Own" )
	EndSignal( weapon, "Gone" )
	if ( weapon.GetWeaponClassName() == "mp_weapon_gun" )
		return
}
"""
        errors, notes = self.faults('"OnWeaponReload" "Fire"\n', was='mp_weapon_gun', code=code)
        self.assertEqual((errors, len(notes)), ([], 2))
        self.assertIn('the class name mp_weapon_gun', notes[0])
        self.assertIn('the signal Gone', notes[1])

    def test_a_projectile_weapon_without_a_projectile_is_told(self):
        self.assertEqual(self.faults(''), ([], []))
        self.assertEqual(len(self.faults('', model='')[0]), 1)
        self.assertEqual(self.faults('"ballistic_type" "hitscan"\n', model=''), ([], []))

    def test_a_lock_on_display_that_stays_empty_is_told(self):
        style = '"smart_ammo_hud_lock_style" "pilot_launcher"\n'
        self.assertIn('no smart_ammo_hud_type', self.faults(style)[1][0])
        self.assertIn('does not have', self.faults('"smart_ammo_hud_type" "pilot_launcher"\n')[1][0])
        made = weapon_config.adapt_s3_lock_display('WeaponData\n{\n' + style + '}\n')
        self.assertIn('"rocket_launcher"', made)
        self.assertEqual(weapon_config.adapt_s3_lock_display(made), made)
        self.assertEqual(len(self.faults('"smart_ammo_hud_type" "rocket_launcher"\n', ['scr_bl'])[1]), 1)
        self.assertEqual(self.faults(style + '"smart_ammo_hud_type" "rocket_launcher"\n', ['scr_bl', 'SCR_TR']), ([], []))
        self.assertLessEqual(set(weapon_config.S3_LOCK_DISPLAYS.values()), set(attachments.LOCK_DISPLAYS))

    def test_the_attachments_of_a_model_of_each_game(self):
        for version, row in attachments.ROW.items():
            data = bytearray(400 + 2 * row)
            struct.pack_into('<i', data, 4, version)
            struct.pack_into('<2i', data, attachments.HEADER, 2, 400)
            struct.pack_into('<i', data, 400, 2 * row)
            struct.pack_into('<i', data, 400 + row, row + 2)
            self.assertEqual(attachments.names(bytes(data) + b'a\0bc\0'), ['a', 'bc'])

    def test_no_local_name_hides_a_module(self):
        for path in Path(build.__file__).parent.glob('*.py'):
            top = symtable.symtable(path.read_text(encoding='utf-8'), str(path), 'exec')
            modules = {s.get_name() for s in top.get_symbols() if s.is_imported()}
            inner = list(top.get_children())
            while inner:
                table = inner.pop()
                inner += table.get_children()
                if table.get_type() == 'function':
                    hidden = {s.get_name() for s in table.get_symbols() if s.is_local() and not s.is_imported() and not s.is_parameter()} & modules
                    self.assertFalse(hidden, f'{path.name}: {table.get_name()}')


class MaterialTwinTests(unittest.TestCase):
    """A material that a script names is there under that name, also if the game only has the same one with another name."""

    ROPE = '"SplineRope"\n{\n"$basetexture" "cable\\\\hook_col"\n"$tint" "[16 8 4]"\n%s}\n'

    def files(self, folder, texts):
        files = mock.Mock(names=list(texts))
        paths = {}
        for name, text in texts.items():
            paths[name] = Path(folder, name.replace('/', '_'))
            paths[name].write_text(text, encoding='utf-8')
        files.unpack = lambda names: {n: paths[n] for n in names}
        return files

    def test_only_a_material_that_draws_the_same_is_taken(self):
        rows = [{'name': f'material/cable/{n}_rgdu.rpak', 'guid': g} for n, g in (('hook', '1'), ('other', '2'), ('hook_colpass', '3'))]
        with tempfile.TemporaryDirectory() as folder:
            files = self.files(folder, {
                'materials/cable/line.vmt': self.ROPE % '', 'materials/cable/hook.vmt': self.ROPE % '"$catmullRomSpline" "0"\n',
                'materials/cable/other.vmt': self.ROPE % '"$scale" "2"\n', 'materials/cable/odd.vmt': self.ROPE % '"$scale" "3"\n'})
            found = material_twins.find(['cable/line.vmt', 'cable/odd', 'cable/hook', 'cable/nowhere'], files, rows)
        self.assertEqual({'cable/line': rows[0]}, found)

    def test_the_check_knows_a_material_by_the_name_a_script_uses(self):
        have = lacking.Have([], materials=['material/cable/line_rgdu.rpak', 'material/cable/dark_colpass_rgdu.rpak'])
        self.assertTrue(have('asset', 'cable/line.vmt') and have('asset', 'cable/line'))
        self.assertFalse(have('asset', 'cable/dark') or have('effect', 'cable/line'))


class LackingRuleTests(unittest.TestCase):
    def test_a_package_may_only_ask_for_what_it_or_the_game_has(self):
        def row(guid, *needs, package='m/gun.rpak'):
            return {'type': 'mdl_', 'guid': guid, 'name': guid + '.rmdl', 'package': package, 'dependencies': list(needs)}
        ours, stock = [row('0x1', '0x2', '0x3'), row('0x2')], [row('0x3', package='common.rpak')]
        self.assertEqual([], lacking.unmet(ours, stock))
        self.assertEqual(['mdl_ 0x1.rmdl (gun.rpak) needs 0x3'], lacking.unmet(ours, []))

    """What the check of a finished mod blames on the port, and what it only tells."""

    def source(self):
        return lacking.Source(['materials/vgui/hud/there.vmt', 'scripts/impacts/hit.txt'], ['P_known'], {'my/mod'}, {'Fire'})

    def test_an_impact_table_is_known_by_its_path(self):
        self.assertEqual('my/mod_hit', lacking.table_name('Mod/scripts/impacts/my/mod_hit.txt'))
        have = lacking.Have([], tables=[lacking.table_name('Mod/scripts/impacts/my/mod_hit.txt')])
        self.assertTrue(have('impact table', 'my/mod_hit'))
        self.assertFalse(have('impact table', 'mod_hit'))

    def test_what_the_source_game_lacks_is_no_fault_of_the_port(self):
        has = self.source()
        for kind, there, absent in (('asset', 'vgui/hud/there', 'vgui/hud/absent'), ('script function', 'Fire', 'Nowhere'),
                                    ('effect', 'my/mod/P_x', 'other/P_x'), ('impact table', 'my/mod_x', 'absent')):
            self.assertTrue(has(kind, there), (kind, there))
            self.assertFalse(has(kind, absent), (kind, absent))
        self.assertTrue(has('widget', 'ui/lost.rpak') and has('asset', 'mdl/lost.rmdl'))

    def test_a_name_that_the_replaced_file_has_too_is_not_ours(self):
        texts = {'Mod/overrides/scripts/vscripts/a.nut': 'x = $"rui/old"\ny = $"rui/new"\n'}
        errors, _ = lacking.find(texts, lambda kind, name: False, self.source(), lambda route: 'x = $"rui/old"\n')
        self.assertEqual(['asset rui/new (Mod/overrides/scripts/vscripts/a.nut)'], errors)


class StandInTests(unittest.TestCase):
    """What takes the place of the sounds and effects of a game that has none."""

    PLAN = json.loads((BUNDLED / 'tf1-weapons/edits/stand_ins.json').read_text(encoding='utf-8'))

    def setUp(self):
        other = types.SimpleNamespace(sounds={'gun_fire', 'same'}, effects={'flash': 'flash', 'p_same': 'P_same'},
                                      source=types.SimpleNamespace(data={'label': 'Titanfall 2'}), weapon=lambda name: {
            'fire_sound_1': ['fire_sound_1', 'Gun.Fire'], 'sound_lost': ['sound_lost', 'Nowhere'], 'sound_count': ['sound_count', '1']})
        self.plan = {'sounds': {'Old_Fire': 'Gun_Fire'}, 'effects': {'old_flash': 'flash'}, 'keep_of': ['*sound*']}
        self.stand_ins = stand_ins.StandIns(self.plan, other)
        self.reports = []
        self.weapon = stand_ins.Weapon('mp_weapon_gun', {}, self.plan, self.stand_ins, {}, {'Fire'}, self.reports.append)

    def test_the_same_name_comes_before_a_row_and_nothing_is_guessed(self):
        self.assertEqual([self.stand_ins.sound(n) for n in ('Same', 'Old_Fire', 'Unknown')], ['Same', 'Gun_Fire', ''])
        self.assertEqual([self.stand_ins.effect(n) for n in ('P_same', 'old_flash', 'unknown')], ['P_same', 'flash', ''])
        self.assertEqual(self.stand_ins.used['sounds', 'Unknown'], '')

    def test_a_row_must_name_something_that_is_there(self):
        with self.assertRaisesRegex(ValueError, 'Nowhere'):
            stand_ins.StandIns({'sounds': {'Old': 'Nowhere'}}, self.stand_ins.other)

    def test_sounds_of_the_counterpart_that_its_game_lacks_are_left_empty(self):
        made = self.weapon._block({}, self.weapon.other)
        self.assertEqual({k: v for k, (_, v) in made.items()}, {'fire_sound_1': 'Gun.Fire', 'sound_lost': '', 'sound_count': '1'})

    def test_the_group_of_a_weapon_comes_from_the_list_of_its_game(self):
        script = self.PLAN['categories']['script']
        rows = ('\tCreateWeaponData( itemType.PILOT_SIDEARM, \tDEV_ENABLED,\t0, \tnull, \tnull, "mp_weapon_gun", "../ui/gun" )\n'
                '\t//CreateWeaponData( itemType.PILOT_PRIMARY, DEV_ENABLED, 0, null, null, "mp_weapon_old", "../ui/old" )\n')
        files = types.SimpleNamespace(names={script}, text=lambda route: rows)
        self.assertEqual(stand_ins.categories(self.PLAN, files), {'mp_weapon_gun': 'pilot_sidearm'})
        self.assertEqual(stand_ins.categories({}, files), {})
        self.assertEqual(stand_ins.categories(self.PLAN, types.SimpleNamespace(names=set(), text=None)), {})

    def test_a_weapon_outside_the_list_takes_the_group_of_weapons_like_it(self):
        def gun(kind, view, flags='WPT_PRIMARY'):
            return {'weaponclass': ['weaponClass', kind], 'viewmodel': ['viewmodel', view], 'weapon_type_flags': ['f', flags]}
        trees = {'listed': gun('titan', 'a.mdl'), 'shield': gun('titan', 'b.mdl', 'WPT_TACTICAL'), 'twin': gun('titan', 'B.mdl'),
                 'same_type': gun('titan', 'c.mdl'), 'turret': gun('other', 'a.mdl'), 'nothing': gun('human', 'a.mdl')}
        groups = stand_ins.grouped({'listed': 'guns', 'shield': 'specials'}, trees, {'other': 'turrets'})
        self.assertEqual(groups, {'listed': 'guns', 'shield': 'specials', 'twin': 'specials', 'same_type': 'guns', 'turret': 'turrets'})

    def test_a_weapon_without_a_text_shows_the_words_of_its_key(self):
        from weapons import assets
        self.assertEqual([assets.key_words(k) for k in ('#WPN_TITAN_SHOTGUN', '#WPN_PSS', '#WPN_PSS_DESC', 'Kraber')], ['Titan Shotgun', 'PSS', '', 'Kraber'])

    def test_what_the_source_engine_takes_for_a_setting_left_out_is_written(self):
        plan = self.plan | {'behaviours': {}, 'defaults': self.PLAN['defaults']}

        def locks(**tree):
            tree = {key: [key, value] for key, value in tree.items()}
            made = stand_ins.Weapon('mp_weapon_gun', tree, plan, self.stand_ins, {}, set(), self.reports.append).made()
            return [made.get(f'smart_ammo_allow_{way}_lock', ['', None])[1] for way in ('hip_fire', 'ads')]
        self.assertEqual(locks(resource_shot='smart', smart_ammo_search_angle='45', smart_ammo_allow_ads_lock='0'), ['1', '0'])
        self.assertEqual(locks(resource_shot='smart'), [None, None])
        self.assertEqual(locks(resource_shot='bolt', smart_ammo_search_angle='20'), [None, None])
        for humans, kind in (('1', 'small'), ('0', 'large')):
            tree = {'smart_ammo_humans_only': ['smart_ammo_humans_only', humans]}
            made = stand_ins.Weapon('mp_weapon_gun', tree, plan, self.stand_ins, {}, set(), self.reports.append).made()
            self.assertEqual(made['smart_ammo_lock_type'][1], kind)

    def test_every_class_has_a_name_of_its_own(self):
        self.assertEqual(stand_ins.own_name('mp_weapon_car', 'r1'), 'mp_weapon_r1_car')
        self.assertEqual(stand_ins.own_name('mp_titanweapon_40mm', 'r1'), 'mp_titanweapon_r1_40mm')

    def test_the_mod_holds_no_private_name(self):
        """The build makes them, so the files of the mod may not say one."""
        for path in (p for p in (BUNDLED / 'tf1-weapons').rglob('*') if p.suffix in ('.json', '.gnut', '.txt')):
            self.assertIsNone(re.search(r'ports/|_[0-9a-f]{8}\b(?<=[0-9a-f])(?=["/.])', path.read_text(encoding='utf-8')), path.name)

    def test_the_mod_starts_functions_that_its_scripts_have(self):
        scripts = BUNDLED / 'tf1-weapons/payload/mods/TitanfallOneWeapons/scripts/vscripts'
        have = stand_ins.script_functions([scripts])
        for name, row in self.PLAN['behaviours'].items():
            for value in row.get('callbacks', {}).values():
                if value.startswith('ResourceTF1_'):
                    self.assertIn(value, have, name)

    def test_each_kick_of_the_titan_sniper_has_its_weapon_mod(self):
        row = self.PLAN['behaviours']['mp_titanweapon_sniper']
        count = int(row['set']['resource_shot_kicks'])
        self.assertEqual(sorted(row['own_mods']), [f'resource_kick_{i}' for i in range(1, count + 1)])


class FireModeTests(unittest.TestCase):
    def test_an_empty_mode_is_no_mode(self):
        text = weapon_config.adapt_s3_fire_modes('WeaponData\n{\n\t"fire_mode" ""\n\t"damage" "1"\n}\n')
        self.assertEqual(weapon_config.scalar_settings(text), {'damage': '1'})

    def test_an_empty_projectile_model_means_bullets(self):
        shot = lambda value, more='': weapon_config.scalar_settings(  # noqa: E731
            weapon_config.adapt_s3_shot_type(f'WeaponData\n{{\n\t"projectilemodel" "{value}"\n{more}}}\n')).get('ballistic_type')
        self.assertEqual(shot(''), 'hitscan')
        self.assertEqual(shot('models/a.mdl', '"projectile_launch_speed" "900"\n'), None)
        for key in ('OnWeaponPrimaryAttack', 'OnWeaponNpcPrimaryAttack', 'server_vscript'):
            self.assertEqual(shot('models/a.mdl', f'"{key}" "a"\n'), None)

    def test_a_projectile_that_nothing_launches_means_bullets(self):
        made = weapon_config.adapt_s3_shot_type('WeaponData\n{\n"projectilemodel" "models/a.mdl"\n"damage_type" "bullet"\n}\n')
        self.assertEqual(weapon_config.scalar_settings(made)['ballistic_type'], 'hitscan')

    def modes(self, name):
        return weapon_config.adapt_s3_fire_modes('WeaponData\n{\n"fire_mode" "%s"\nMods\n{\na\n{\n"fire_mode" "%s"\n}\n}\n}\n' % (name, name))

    def test_every_titanfall_2_fire_mode_has_its_season_3_name(self):
        for old, new in {'auto': 'automatic', 'offhand': 'offhand', 'offhand_instant': 'offhandInstant', 'offhand_hybrid': 'offhandHybrid',
                         'offhand_melee': 'offhandMelee', 'offhand_melee_hybrid': 'offhandMeleeHybrid'}.items():
            self.assertEqual(self.modes(old).count('"fire_mode" "%s"' % new), 2, old)

    def test_the_range_of_the_kick_scale_is_written_for_both_axes(self):
        text = 'WeaponData\n{\n"viewkick_scale_valueLerpStart" "5"\nMods\n{\na\n{\n"viewkick_scale_valueLerpEnd" "150"\n}\n}\n}\n'
        text = weapon_config.adapt_s3_weapon_config(text)
        settings = weapon_config.scalar_settings(text)
        self.assertEqual([settings.get(f'viewkick_scale_{axis}_valueLerpStart') for axis in ('pitch', 'yaw')], ['5', '5'])
        self.assertEqual(
            weapon_config.config_mods(text)['a'],
            {'viewkick_scale_pitch_valueLerpEnd': '150', 'viewkick_scale_yaw_valueLerpEnd': '150'},
        )
        self.assertNotIn('scale_valueLerp', text)

    def test_an_unknown_fire_mode_is_an_error(self):
        with self.assertRaises(ValueError):
            self.modes('offhand_something')


class SingleBoneModels(unittest.TestCase):
    def result(self, flags, pose=(0, 0, 0, 0, 0, 0, 1, 0, 0, 0)):
        """What the reader says about a model with 1 bone and no geometry: the check that stops it."""
        import port_models

        data = bytes(32) + struct.pack('<10f', *pose) + bytes(200)
        fields = {'flags': flags, 'boneindex': 0, 'vvd_offset': 0, 'vvd_size': 0}
        with mock.patch.object(port_models, '_hdr', lambda _, field, version=None: fields[field]):
            with self.assertRaises(ValueError) as stopped:
                port_models._static_single_bone_source(data, [('root', -1)], [], 0, 0)
        return str(stopped.exception)

    def test_loose_physics_models_are_read_like_static_props(self):
        self.assertIn('lacks embedded VVD geometry', self.result(0x800011))
        self.assertEqual(self.result(0x800001), self.result(0x800011))

    def test_a_moved_root_is_still_refused(self):
        self.assertIn('identity rest root', self.result(0x800001, (1, 0, 0, 0, 0, 0, 1, 0, 0, 0)))


class PorterArgumentTests(unittest.TestCase):
    def test_the_porter_takes_every_argument_it_is_given(self):
        import porting_cli

        with tempfile.TemporaryDirectory() as work:
            tools, source = unittest.mock.Mock(), unittest.mock.Mock(root=Path(work), data={'patch_suffix': r'\((\d+)\)$', 'target': 'apex-s3'})
            tools.porter.return_value = {'status': 'complete'}
            port = build.tf2port.Port(tools, source, build.tf2port.load_profile(), (), work)
            port.run([{'type': 'mdl_', 'file': 'a.mdl', 'archive': 'a.vpk', 'packages': []}], 'omit', True, 'a')
        porting_cli.parser().parse_args([str(a) for a in tools.porter.call_args.args[0]])


class ScriptsOfAJobTests(unittest.TestCase):
    def test_functions_of_overrides_count_also_when_the_game_lacks_the_script(self):
        with tempfile.TemporaryDirectory() as temp:
            games, mod = object.__new__(build.Games), Path(temp) / 'mod'
            games.game = Path(temp) / 'game'
            for place, name in ((games.game / 'platform', 'Old'), (mod / 'overrides', 'New')):
                (place / 'scripts/vscripts/weapons').mkdir(parents=True)
                (place / 'scripts/vscripts/weapons/a.nut').write_text(f'global function {name}\n', encoding='utf-8')
            (mod / 'overrides/scripts/vscripts/weapons/b.nut').write_text('global function OnlyOurs\n', encoding='utf-8')
            self.assertEqual(set(games.scripts([mod]).public), {'New', 'OnlyOurs'})


class SharedBankTests(unittest.TestCase):
    def test_a_spec_can_name_the_bank_it_shares(self):
        mod = lambda **spec: types.SimpleNamespace(spec=spec)  # noqa: E731
        plain, own, shared = mod(), mod(sounds={'bank': True}), mod(sounds={'bank': 'other_mod'})
        for mods, wanted in (([plain], (plain, 'job')), ([plain, own], (own, 'job')), ([plain, shared], (shared, 'other_mod'))):
            self.assertEqual(build.bank_owner(mods, 'job'), wanted)


class TitanWithoutPlayerTests(unittest.TestCase):
    MODS = tuple(BUNDLED / name for name in ('tf2-titan-weapons', 'titan-basics'))

    def test_a_replaced_word_names_a_function_of_the_mod(self):
        own = ''.join(path.read_text(encoding='utf-8') for mod in self.MODS for path in mod.glob('payload/**/*.gnut'))
        for path in (path for mod in self.MODS for path in (mod / 'edits').glob('*.json')):
            for name in json.loads(path.read_text(encoding='utf-8')).get('words', {}).values():
                if name.startswith('ResourceTF2Titan_'):
                    self.assertIn(f'global function {name}\n', own, path.name)

    def test_a_gun_is_made_by_1_of_the_mods(self):
        rest, basics = (json.loads(next((mod / 'specs').glob('*.json')).read_text(encoding='utf-8'))['classes'] for mod in self.MODS)
        self.assertEqual(sorted(rest['without']), sorted(basics['guns']))
        self.assertNotIn('guns', rest)
        games = SimpleNamespace(class_guns=lambda of: dict.fromkeys(['a', 'b', 'c'], of), work=Path('.'), effects={}, stock_images=(), stock_widgets=(), label='', source=SimpleNamespace(id='tf2'),
                                own_springs=(), by_game=lambda found: {}, files=SimpleNamespace(names=()))
        spec = {'name': 'x', 'namespace': 'x', 'classes': {'of': 'titan', 'without': ['b']}}
        self.assertEqual(list(build.Mod(games, spec, '.', taken={'c'}).guns), ['a'])

    def test_passives_of_a_soul_never_reach_the_native_functions_of_a_player(self):
        edits = json.loads((self.MODS[1] / 'edits/scripts.json').read_text(encoding='utf-8'))['sh_passives.gnut']
        text = ''
        for name, body in (('GivePassive', 'bool didHavePassive = player.HasPassive( passive )'), ('TakePassive', 'bool didHavePassive = player.HasPassive( passive )'),
                           ('TakeAllPassives', 'if ( player.HasPassive( passiveIdx ) )'), ('GetAllPassivesForPlayer', 'if( player.HasPassive( i ) )'),
                           ('PlayerHasPassive', 'return player.HasPassive( passive )')):
            text += f'void function {name}( entity player )\n{{\n\t{body}\n}}\n\n'
        new = npc_mods.edit_script(text, [edit for edit in edits if edit['in']])
        parts = dict(zip(re.findall(r'function (\w+)', new), new.split('void function ')[1:]))
        for name in ('GivePassive', 'TakePassive', 'PlayerHasPassive'):
            self.assertLess(parts[name].index('ResourceTF2Titan_PassiveSoul( player )'), parts[name].index('player.HasPassive('))
        for name in ('TakeAllPassives', 'GetAllPassivesForPlayer'):
            self.assertNotIn('player.HasPassive(', parts[name])


if __name__ == '__main__':
    unittest.main()

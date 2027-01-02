"""The Titanfall 2 movement and pilot mods and the shared code below them. Small fixtures, no game needed."""

import importlib.util
import json
import re
import struct
import sys
import tempfile
import threading
import types
import unittest
import unittest.mock
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
from pilots import boosts, character_models, config_edits, effects, movement_profile, pilot_classes, player_settings, script_edits  # noqa: E402
from resource_model import concurrency  # noqa: E402

BUNDLED = ROOT / 'mods'
MODS = ('tf2-movement', 'tf2-pilots')


def recipe(name):
    spec = importlib.util.spec_from_file_location('recipe_' + name.replace('-', '_'), BUNDLED / name / 'recipe.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def field(name, value, kind='float', offset=0):
    return {'name': name, 'value': value, 'type': kind, 'offset': offset}


class Movement(unittest.TestCase):
    SETS = {
        'base.set': '"PlayerSettings" { "global" { "health" "100" "speed" "200" } "stand" { "height" "72" } }',
        'pilot_grapple_male.set': '#base "base.set"\n"PlayerSettings" { "global" { "speed" "250" "bodymodel" "models/a_light_m.mdl" "armsmodel" "models/arms.mdl" } }',
    }

    def test_a_class_overrides_its_base(self):
        chain = movement_profile.lineage(self.SETS.__getitem__, 'pilot_grapple_male.set')
        found = movement_profile.merged(chain, 'global')
        self.assertEqual((found['health'], found['speed']), ('100', '250'))

    def test_values_get_the_type_of_the_field(self):
        self.assertIs(movement_profile.convert('true', 'bool', 'x'), True)
        self.assertFalse(movement_profile.convertible('1 2', 'float3', 'x'))
        self.assertTrue(movement_profile.convertible('1 2 3', 'float3', 'x'))

    def test_1_sound_of_titanfall_2_fills_both_views(self):
        sets = {'a.set': '"PlayerSettings" { "global" { "sound_wallrunImpact" "wallrun_impact" "sound_wallrunSlip" "" } }'}
        names = ('sound_wallrunImpact_1p', 'sound_wallrunImpact_3p', 'sound_wallrunSlip')
        fields = [*(field(n, 'stock', 'string') for n in names), field('poseSettings', [[]] * len(movement_profile.POSES), 'array')]
        values, _, missing = movement_profile.profile(fields, movement_profile.lineage(sets.__getitem__, 'a.set'), ({}, {}))
        self.assertEqual([values[n] for n in names], ['wallrun_impact', 'wallrun_impact', ''])
        self.assertEqual([], missing)

    def test_changed_settings_keep_every_other_field(self):
        fields = [field('jumpHeight', 60.0), field('other', 5, 'int')]
        found = dict(player_settings.settings_object(fields, {'jumpHeight': 80.0}))
        self.assertEqual((found['jumpHeight'], found['other']), (80.0, 5))

    def test_unique_ids_never_repeat(self):
        taken = set()
        first, second = (pilot_classes.unique_id('settings/a.rpak', taken) for _ in range(2))
        self.assertNotEqual(first, second)
        self.assertEqual(taken, {first, second})


class Boosts(unittest.TestCase):
    ROW = {'itemRef': 'boost_a', 'selectable': True, 'name': '#A', 'description': 'One\\nTwo', 'image': 'rui/a', 'skinIndex': 3, 'activationCost': 0.5,
           'rewardAvailableFor': 'PILOT_ONLY', 'weaponName': 'mp_ability_burncardweapon', 'extraWeaponMod': 'boost_a'}

    def test_a_new_boost_is_a_row(self):
        rows = boosts.rewards([self.ROW, {**self.ROW, 'itemRef': 'boost_b', 'weaponName': 'mp_weapon_b'}],
                              {'boost_b': {'gives': 2, 'limit': 5}, 'boost_c': {**self.ROW, 'itemRef': 'boost_c', 'use': 'UseC', 'allowed': 'CanC'}}, {'mp_weapon_b': 'mp_weapon_ours'})
        self.assertEqual([(r['id'], r['ref'], r['works']) for r in rows], [(0, 'boost_a', False), (1, 'boost_b', True), (2, 'boost_c', True)])
        text = boosts.script(rows, {'mp_weapon_b': 'mp_weapon_ours'}, lambda value: value.replace('#A', 'Name of A'))
        for line in ('reward.weapon = "mp_weapon_ours"', 'reward.limit = 5', 'reward.label = "Name of A"', 'reward.description = "One\\nTwo"',
                     '#if SERVER\n        reward.use = UseC\n        reward.allowed = CanC\n#endif', 'weapons.append( "mp_weapon_ours" )'):
            self.assertIn(line, text)

    def test_a_wrong_row_is_named(self):
        with self.assertRaisesRegex(ValueError, 'boost_a.*sings'):
            boosts.rewards([self.ROW], {'boost_a': {'sings': 1}}, {})
        with self.assertRaisesRegex(ValueError, 'boost_new lacks'):
            boosts.rewards([self.ROW], {'boost_new': {'use': 'X'}}, {})

    def test_the_scripts_name_no_boost(self):
        scripts = BUNDLED / 'tf2-pilots/payload/mods/ResourcePilotAbilities/scripts/vscripts'
        text = (scripts / 'sh_resource_tf2_boosts.gnut').read_text(encoding='utf-8')
        self.assertEqual(set(re.findall(r'"(burnmeter_\w+)"', text)), {'burnmeter_amped_weapons'})  # the one a player starts with
        for row in json.loads((BUNDLED / 'tf2-pilots/edits/boosts.json').read_text(encoding='utf-8')).values():
            for name in {row.get('use'), row.get('allowed')} - {None}:
                self.assertTrue(any(f'global function {name}\n' in p.read_text(encoding='utf-8') for p in scripts.glob('*.gnut')), name)


class Configs(unittest.TestCase):
    FILES = {
        'scripts/weapons/a.txt': '#base "_base.txt"\nWeaponData\n{\n"name" "a"\n"MP_BASE"\n{\n"damage" "5"\n"kept" "<KEEP_DEFAULT>"\n}\n"Mods"\n{\n"burn_mod_a"\n{\n"damage" "9"\n"fx_x" "f"\n}\n}\n}\n',
        'scripts/weapons/_base.txt': 'WeaponData\n{\n"name" "base"\n"clip" "3"\n"kept" "1"\n}\n',
    }

    def test_a_config_is_joined_with_its_base_for_multiplayer(self):
        tree = config_edits.flat('scripts/weapons/a.txt', self.FILES.__getitem__)
        self.assertEqual([tree[k][1] for k in ('name', 'clip', 'damage', 'kept')], ['a', '3', '5', '1'])

    def test_edits_change_add_and_remove(self):
        tree = config_edits.flat('scripts/weapons/a.txt', self.FILES.__getitem__)
        new = config_edits.edited(tree, {'3': '4'}, {'damage': '7', 'clip': None, 'block': {'x': '1'}})
        self.assertNotIn('clip', new)
        self.assertEqual((new['damage'][1], new['block'][1]['x'][1]), ('7', '1'))
        self.assertEqual(config_edits.edited(tree, {}, config_edits.difference(tree, new)), new)

    def test_an_amped_mod_gets_a_silent_copy_without_effects(self):
        tree = config_edits.with_suppressed(config_edits.flat('scripts/weapons/a.txt', self.FILES.__getitem__))
        copy = tree['mods'][1]['burn_mod_a' + config_edits.SUPPRESSED][1]
        self.assertEqual({k: v[1] for k, v in copy.items()}, {'damage': '9'})

    def test_the_users_config_changes_only_in_named_values(self):
        own = 'WeaponData\n{\n\t"model" "old" // mine\n\t"Mods"\n\t{\n\t\t"burn_mod_a"\n\t\t{\n\t\t\t"damage" "1"\n\t\t\t"fx_x" "f"\n\t\t}\n\t}\n}\n'
        source = config_edits.flat('scripts/weapons/a.txt', self.FILES.__getitem__)
        new = config_edits.amped_config(own, {'old': 'new'}, source)
        self.assertIn('"model" "new" // mine', new)
        self.assertIn('"damage" "9"', new)
        self.assertEqual(new.count(config_edits.SUPPRESSED), 1)
        self.assertEqual(new.count('"fx_x"'), 1)

    def test_a_label_becomes_text_only_when_the_game_does_not_know_it(self):
        words = config_edits.translations('"lang" {\n"WPN_A" "Name \\"A\\""\n}'.encode('utf-16'))
        self.assertEqual(config_edits.labelled('#WPN_A', set(), words), 'Name "A"')
        self.assertEqual(config_edits.labelled('#WPN_A', {'wpn_a'}, words), '#WPN_A')
        self.assertEqual(config_edits.labelled('#WPN_B', set(), words), '#WPN_B')


class Scripts(unittest.TestCase):
    TEXT = 'global function Go\n\nvoid function Go( entity who, int state = 3 ) // note { a; b\n{\n\tPrint( "x" )\n}\n'

    def test_token_edits_ignore_comments_and_refuse_another_file(self):
        rows = [t for t, _, _ in script_edits.tokens(self.TEXT)]
        edits = {'source': 'x.nut', 'sha256': script_edits.digest(self.TEXT), 'words': {'Print': 'Say'}, 'edits': [[rows.index('"x"'), 1, '"y"']]}
        new = script_edits.apply(self.TEXT.replace('// note', '// another note'), edits)
        self.assertEqual([t for t, _, _ in script_edits.tokens(new)], [{'Print': 'Say', '"x"': '"y"'}.get(t, t) for t in rows])
        with self.assertRaises(ValueError):
            script_edits.apply(self.TEXT.replace('"x"', '"z"'), edits)

    def test_a_guard_uses_the_names_of_the_users_function(self):
        text = self.TEXT.replace(' // note { a; b', ' // note; more')
        new = script_edits.guarded(text, 'Go', ['if ( $1 )', '\treturn $2'])
        self.assertIn('{\n\tif ( who )\n\t\treturn state\n\n\tPrint( "x" )', new)
        self.assertEqual(new.replace('\tif ( who )\n\t\treturn state\n\n', ''), text)

    def test_a_script_without_the_place_is_an_error(self):
        with self.assertRaises(ValueError):
            script_edits.guarded(self.TEXT, 'Gone', ['return'])
        with self.assertRaises(ValueError):
            script_edits.replaced(self.TEXT, {'missing': 'x'})

    def test_the_edits_between_two_scripts_hold_only_what_is_new(self):
        wanted = self.TEXT.replace('"x"', '"y"') + '\nvoid function New()\n{\n}\n'
        made = script_edits.difference(self.TEXT, wanted, 'x.nut')
        self.assertEqual(script_edits.digest(script_edits.apply(self.TEXT, made)), script_edits.digest(wanted))
        self.assertNotIn('Print', str(made))


class Effects(unittest.TestCase):
    def test_materials_and_models_point_at_the_converted_assets(self):
        payload = b'models/a/b.mdl'.ljust(256, b'\0') + b'rest'
        element = dict.fromkeys(('initializers', 'operators', 'emitters', 'forces', 'constraints'), [])
        element = {**element, 'material': 'particle/x', 'renderers': [{'name': 'Render Models', 'payloadHex': payload.hex()}]}
        document = effects.bind({'effects': [{'elements': [element]}, {'elements': [element]}]},
                                {'materials/particle/x.vmt': ('own/particle/x', ['material/own/particle/x_rgdu.rpak'])},
                                {'models/a/b.mdl': 'mdl/own/b.rmdl'})
        for effect in document['effects']:
            self.assertEqual(effect['elements'][0]['material'], 'own/particle/x')
            data = bytes.fromhex(effect['elements'][0]['renderers'][0]['payloadHex'])
            self.assertEqual((data[:15], data[256:]), (b'mdl/own/b.rmdl\0', b'rest'))
            self.assertEqual(len(effect['dependencies']), 2)


class Characters(unittest.TestCase):
    def test_models_convert_together_and_wait_only_for_animations_they_share(self):
        needs = {'first': {'x', 'y'}, 'shares': {'x'}, 'other_options': {'x'}, 'alone': set(), 'shares_all': {'x', 'y'}}
        names, calls, lock = list(needs), {}, threading.Lock()
        together = threading.Barrier(2, timeout=20)

        class Port(character_models.Characters):
            def __init__(self, work):
                super().__init__(None, types.SimpleNamespace(data={'patch_suffix': '$^'}), {'port': {'collision': ['omit']}}, (), work)

            def run(self, units, mode, pack, name, number, extra):
                unit = units[0]['name']
                with lock:
                    calls[unit] = list(map(str, extra))
                if unit in ('other_options', 'alone'):  # both need the other one to run at the same time
                    together.wait()
                receipt = self.work / unit / 'job_1/assets/conversion.json'
                receipt.parent.mkdir(parents=True)
                receipt.write_text('{}')
                return {'status': 'complete', 'manifest': str(self.work / unit / 'build.json')}

        with tempfile.TemporaryDirectory() as temp, \
                mock.patch.object(concurrency, 'program_memory', lambda pid: [1]), \
                mock.patch.object(character_models, 'included', lambda path: needs[path]), \
                mock.patch.object(character_models, 'conversion_options', lambda path: path == 'other_options'):
            port = Port(Path(temp))
            runs = [port.new_run([{'type': 'mdl_', 'name': n, 'file': n}], 'omit') for n in names]
            blocked = []
            port.convert(runs, blocked, 'a')
            receipt = str(Path(temp) / 'first/job_1/assets/conversion.json')
        self.assertEqual(([], names), (blocked, [r.units[0]['name'] for r in runs]))
        self.assertEqual({n: ['--reuse-animation-project', receipt] if n.startswith('shares') else [] for n in names}, calls)


class Packing(unittest.TestCase):
    """What keeps a port from being packed is told at once or found in what is converted. Nothing is converted for nothing."""

    def port(self, units, porter, ends=lambda units, mode: None, **options):
        calls = []

        class Port(character_models.tf2port.Port):
            def prepare(self, units):
                return units, []

            def groups(self, units):
                return [{'collision': u['collision'], 'units': [u]} for u in units]

            def run(self, units, mode, pack, name, number, extra):
                calls.append(('convert', units[0]['name'], mode))
                (self.work / f'run{number}').mkdir(parents=True)
                return ends(units, mode) or {'status': 'complete', 'manifest': f'{units[0]["name"]}-{mode}', 'visual_only': set()}

        def record(args):
            calls.append((args[0], *map(str, args[1:args.index('--output')])) if args[0] == 'merge' else (args[0],))
            return porter(args)

        with tempfile.TemporaryDirectory() as temp:
            port = Port(types.SimpleNamespace(porter=record), types.SimpleNamespace(data={'patch_suffix': '$^'}, cockpits=set),
                        {'port': {'collision': ['map', 'omit']}}, (), temp, **options)
            try:
                done = port.port([{'type': 'mdl_', 'name': n, 'source': n} for n in units], 'a')
                # The folder of the finished pak is the only one a caller still reads.
                self.left = sorted(p.name for p in Path(temp).iterdir() if p.name.startswith('run'))
                return done, calls
            except RuntimeError as error:
                return error, calls

    def test_a_missing_packer_is_told_before_anything_is_converted(self):
        row = {'id': 'repak', 'description': 'the packer', 'path': '', 'exists': False}
        error, calls = self.port(['a'], lambda args: {'dependencies': [row]})
        self.assertIn('the packer', str(error))
        self.assertEqual([('dependencies',)], calls)

    def test_only_the_model_that_cannot_be_packed_is_converted_again(self):
        def porter(args):
            return {'status': 'failed', 'error': 'bad'} if 'b-map' in map(str, args) else {'status': 'complete', 'rpak': 'a.rpak'}

        (pak, ported, blocked), calls = self.port(['a', 'b', 'c'], porter)
        self.assertEqual((Path('a.rpak'), ['a', 'b', 'c'], []), (pak, [u['name'] for u in ported], blocked))
        self.assertEqual([('convert', n, m) for n, m in (('a', 'map'), ('b', 'map'), ('b', 'omit'), ('c', 'map'))],
                         sorted(c for c in calls if c[0] == 'convert'))
        self.assertEqual(('merge', 'a-map', 'b-omit', 'c-map'), calls[-1])
        self.assertEqual([], self.left)

    def test_a_fault_in_the_porter_stops_the_port_and_a_model_that_cannot_be_carried_is_tried_again(self):
        def ended(**extra):
            return lambda units, mode: {'status': 'failed', 'error': 'bad', **extra} if mode == 'map' else None

        error, calls = self.port(['a'], lambda args: {'status': 'complete', 'rpak': 'a.rpak'}, ended(fault=True))
        self.assertEqual(('a: bad', ['map']), (str(error), [c[2] for c in calls if c[0] == 'convert']))
        _, calls = self.port(['a'], lambda args: {'status': 'complete', 'rpak': 'a.rpak'}, ended())
        self.assertEqual(['map', 'omit'], [c[2] for c in calls if c[0] == 'convert'])

    def test_the_porter_tells_a_fault_of_its_own_from_a_file_it_refuses(self):
        import contextlib
        import io
        from unittest import mock

        import porting_cli

        for error, fault in ((NameError('limit'), True), (ValueError('bad hull'), None)):
            out = io.StringIO()
            with mock.patch.object(porting_cli, 'execute', side_effect=error), contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()):
                self.assertNotEqual(0, porting_cli.main(['dependencies', '--json']))
            self.assertEqual(fault, json.loads(out.getvalue()).get('fault'))

    def test_a_failure_of_no_single_model_is_reported_without_a_second_pass(self):
        (pak, _, blocked), calls = self.port(['a', 'b'], lambda args: {'status': 'failed' if '--pack' in args else 'complete', 'error': 'disk full'})
        self.assertEqual((None, ['disk full'] * 2), (pak, [u['reason'] for u in blocked]))
        self.assertEqual(2, sum(c[0] == 'convert' for c in calls))


class PhaseLook(unittest.TestCase):
    """Phase Shift shows the colours of Titanfall 2, and the phase of Season 3 keeps its own in the same match."""

    FOLDER = BUNDLED / 'tf2-pilots'
    SCRIPTS = FOLDER / 'payload/mods/ResourcePilotAbilities/scripts/vscripts'

    def test_season_3_hands_its_colours_over_instead_of_filling_the_slot_of_the_engine(self):
        entry = json.loads((self.FOLDER / 'edits/season3-scripts.json').read_text('utf-8'))['scripts/vscripts/weapons/sh_phase_shift.gnut']
        script = ('\tColorCorrection_RegisterPhaseShift( SHIFTER_COLORCORRECTION )\n'
                  '\tif ( localViewPlayer.IsPhaseShifted() && localViewPlayer.GetTeam() != 1 )\n')
        new = script_edits.replaced(script, entry['words'])
        self.assertNotIn('ColorCorrection_RegisterPhaseShift', new)
        self.assertIn('ResourceTF2Phase_SetSeason3Colors( SHIFTER_COLORCORRECTION )', new)
        self.assertIn('IsPhaseShifted() && !ResourceTF2Phase_IsMarked( localViewPlayer ) && localViewPlayer.GetTeam()', new)

    def test_the_ported_abilities_use_the_ported_phase(self):
        edits = json.loads((self.FOLDER / 'edits/scripts.json').read_text('utf-8'))
        self.assertIn('scripts/vscripts/weapons/resource_tf2_sh_phase_shift.gnut', edits)
        for word in ('PhaseShift', 'CancelPhaseShift'):
            words = edits['scripts/vscripts/weapons/resource_tf2_mp_ability_shifter.nut']['words']
            self.assertEqual(words[word], 'ResourceTF2Ability_' + word)
        boosts = (self.SCRIPTS / 'sh_resource_tf2_boosts.gnut').read_text('utf-8')
        self.assertNotRegex(boosts, r'(?<!\w)(Cancel)?PhaseShift\(')

    def test_the_ported_phase_shows_the_effects_of_titanfall_2_where_the_games_differ(self):
        edits = json.loads((self.FOLDER / 'edits/scripts.json').read_text('utf-8'))
        words = edits['scripts/vscripts/weapons/resource_tf2_sh_phase_shift.gnut']['words']
        namespace = recipe('tf2-pilots').NAMESPACE
        for name in ('P_phase_shift_main', 'P_phase_shift_player', 'P_phase_shift_screen', 'P_phase_shift_screen_start'):
            self.assertEqual(words[f'$"{name}"'], f'$"{namespace}/{name}"')
        # The phase of Season 3 keeps its own.
        self.assertNotIn(namespace, json.dumps(
            json.loads((self.FOLDER / 'edits/season3-scripts.json').read_text('utf-8'))['scripts/vscripts/weapons/sh_phase_shift.gnut']))

    def test_the_phase_script_meets_the_rules_of_the_season_3_compiler_and_engine(self):
        edits = json.loads((self.FOLDER / 'edits/scripts.json').read_text('utf-8'))
        texts = [text for _, _, text in edits['scripts/vscripts/weapons/resource_tf2_sh_phase_shift.gnut']['edits']]
        # A typed function that ends in if and else needs the keyword; the active weapon is asked for by slot.
        self.assertTrue(any(text.strip() == 'unreachable' for text in texts))
        self.assertIn('GetActiveWeapon( eActiveInventorySlot.mainHand )', texts)

    def test_the_scripts_load_and_the_colours_have_the_name_the_script_asks_for(self):
        listed = (self.SCRIPTS / 'scripts.rson').read_text('utf-8')
        self.assertLess(listed.index('resource_tf2_phase_look.gnut'), listed.index('resource_tf2_sh_phase_shift.gnut'))
        look = (self.SCRIPTS / 'weapons/resource_tf2_phase_look.gnut').read_text('utf-8')
        for name in recipe('tf2-pilots').COLORS.values():
            self.assertIn(f'"{name}"', look)

    def test_the_colour_table_is_converted_and_keeps_its_lack_of_colour(self):
        module = recipe('tf2-pilots')
        with tempfile.TemporaryDirectory() as temp:
            temp = Path(temp)
            source = temp / 'source.raw'
            # Red runs fastest; dark becomes bright, as in a phase.
            source.write_bytes(bytes(v for b in range(32) for g in range(32) for r in range(32)
                                     for v in [255 - (r + g + b) * 255 // 93] * 3))
            module.color_files(types.SimpleNamespace(unpack=lambda routes: {routes[0]: source}), temp / 'mod', temp / 'work')
            for name in module.COLORS.values():
                data = (temp / 'mod' / name).read_bytes()
                self.assertEqual(len(data), 4 + 33 ** 3 * 4)
                for (word,) in struct.iter_unpack('<I', data[4:]):
                    channels = [word >> shift & 1023 for shift in (0, 10, 20)]
                    self.assertLessEqual(max(channels) - min(channels), 2)


class LooseMaterials(unittest.TestCase):
    def test_a_material_is_found_in_another_archive_after_the_one_of_the_model(self):
        import universal_tf2port as tf2port

        with tempfile.TemporaryDirectory() as temp:
            own, other, third = (Path(temp) / 'vpk' / name for name in ('own_dir.vpk', 'other_dir.vpk', 'third_dir.vpk'))
            text = Path(temp) / 'b.vmt'
            text.write_text('"UnlitTwoTexture"\n{\n"$basetexture" "a\\none"\n"$Texture2" "effects/line"\n}\n')
            own.parent.mkdir()
            held = {own: {'materials/a.vmt'}, other: {'materials/a.vmt', 'materials/debug/b.vmt'}, third: {'materials/effects/line.vtf'}}
            for path in held:
                path.touch()

            def listed(archives, _, text):
                return [{'package': str(a), 'name': name} for a in archives for name in held[Path(a)] if text in name]

            source = tf2port.Source.__new__(tf2port.Source)
            source.loose, source._reading_loose = False, threading.Lock()
            source.root, source.folders, source.tools, source._loose = Path(temp), (Path(temp),), types.SimpleNamespace(list=listed), None
            source.files = lambda rows: [(text, '')]
            source.data = {'content': ['vpk'], 'loose_material': ['materials/', '.vmt'], 'loose_texture': ['materials/', '.vtf'], 'model_archives': 'vpk/*_dir.vpk'}
            self.assertEqual(source.loose_file('loose_material', own, 'A')[0], str(own))
            self.assertEqual(source.loose_file('loose_material', own, 'debug\\b')[0], str(other))
            self.assertEqual(source.loose_rows(own, 'debug\\b'), [(str(other), 'materials/debug/b.vmt'), (str(third), 'materials/effects/line.vtf')])
            self.assertIsNone(source.loose_rows(own, 'c'))

            # The porter finds the material by itself, but not the texture of it that lies in another archive.
            model = Path(temp) / 'work/models/1/models/m.mdl'
            row = {'path': str(model), 'draw_family': 'sknp', 'packaged_dependencies': [{'name': 'materials/debug/b.vmt'}, {'name': 'materials/effects/line.vtf'}]}
            source.data['material_suffixes'], source.packages_with = [], lambda names: dict.fromkeys(names)
            port = tf2port.Port(types.SimpleNamespace(porter=lambda args: {'rows': [row]}), source, {}, [], Path(temp) / 'work')
            (packed, loose, draws), = port.model_materials([(model, own)])
            self.assertEqual((packed, loose, draws), ([], ['vpk/other_dir.vpk', 'vpk/third_dir.vpk'], {'debug/b': 'sknp'}))


class Bundles(unittest.TestCase):
    def test_catalog_text_and_payload(self):
        for name in MODS:
            folder = BUNDLED / name
            mod = json.loads((folder / 'mod.json').read_text(encoding='utf-8'))
            self.assertNotRegex(mod['label'] + mod['about'], '[\u00b7\u2022\u2014|]|TF2')
            ids = {re.search(r'"id"\s*"([^"]+)"', p.read_text(encoding='utf-8'))[1] for p in folder.glob('payload/mods/*/mod.vdf')}
            self.assertEqual(ids, set(mod['mods']))
            for path in folder.rglob('*'):
                if path.is_file() and '__pycache__' not in path.parts:
                    data = path.read_bytes()
                    self.assertNotIn(b'\r\n', data, path)
                    self.assertNotRegex(data, rb'[A-Za-z]:[\\/]+Users', path)
                    self.assertNotIn(path.suffix, {'.rpak', '.starpak', '.mbnk', '.mstr'}, path)

    def test_every_token_edit_is_sorted_and_names_a_source(self):
        rows = json.loads((BUNDLED / 'tf2-pilots/edits/scripts.json').read_text(encoding='utf-8'))
        for place, row in rows.items():
            starts = [e[0] for e in row['edits']]
            self.assertEqual(starts, sorted(starts), place)
            self.assertTrue(row['source'].startswith('scripts/') and re.fullmatch('[0-9a-f]{64}', row['sha256']), place)

    def test_a_decoy_of_a_pilot_moves(self):
        """The last argument of the Season 3 function says whether the decoy moves; every decoy of Titanfall 2 does."""
        rows = json.loads((BUNDLED / 'tf2-pilots/edits/scripts.json').read_text(encoding='utf-8'))
        row = rows['scripts/vscripts/weapons/resource_tf2_mp_ability_holopilot.nut']
        ends = [e[2] for e in row['edits'] if 'SetScriptName( "resource_tf2_pilot_decoy"' in e[2]]
        self.assertEqual([e.split(')')[0].strip() for e in ends], [', true'])

    def test_the_decoy_switch_answers_both_abilities(self):
        rows = json.loads((BUNDLED / 'tf2-pilots/edits/season3-scripts.json').read_text(encoding='utf-8'))
        words = rows['scripts/vscripts/weapons/mp_ability_holopilot.nut']['words']
        new = words['weapon.GetWeaponClassName() != "mp_ability_holopilot"']
        self.assertIn('!= "mp_ability_holopilot" &&', new)
        self.assertIn('!= "mp_ability_resource_r2_holopilot"', new)

    def test_a_renamed_npc_type_keeps_its_entity_class(self):
        # BaseClass names an entity of the engine, not a type; scripts make the entity from it.
        for route, change in json.loads((BUNDLED / 'tf2-pilots/edits/scripts.json').read_text(encoding='utf-8')).items():
            if '/aisettings/' in route:
                with self.subTest(route=route):
                    self.assertNotIn('"' + Path(change['source']).stem + '"', change['words'])

    def test_a_weapon_calls_our_script_also_through_a_base_file(self):
        module = recipe('tf2-pilots')
        module.edits = lambda name: {
            'weapons.json': {'scripts/weapons/mine.txt': {'source': 'scripts/weapons/a.txt', 'change': {}}},
            'scripts.json': {'scripts/vscripts/mine.nut': {'source': 'a.nut', 'sha256': script_edits.digest('Fire()'), 'words': {'Fire': 'MyFire'}, 'edits': []}}}[name]
        read = {'scripts/weapons/a.txt': '#base "b.txt"\nWeaponData\n{\n}\n', 'scripts/weapons/b.txt': 'WeaponData\n{\n"OnFire" "Fire"\n}\n', 'a.nut': 'Fire()'}
        with tempfile.TemporaryDirectory() as folder:
            texts = module.ability_texts(types.SimpleNamespace(output=Path(folder)), types.SimpleNamespace(text=read.__getitem__))
        self.assertIn('"MyFire"', texts['scripts/weapons/mine.txt'][0])

    def test_a_weapon_starts_the_converted_effects(self):
        module = recipe('tf2-pilots')
        module.edits = lambda name: {'weapons.json': {'scripts/weapons/mine.txt': {'source': 'a.txt', 'change': {}}}, 'scripts.json': {}}[name]
        text = 'WeaponData\n{\n"flash" "p_flash"\n"other" "P_flash_big"\nMods\n{\nx\n{\n"flash" "P_Flash"\n}\n}\n}\n'
        with tempfile.TemporaryDirectory() as folder:
            made = module.ability_texts(types.SimpleNamespace(output=Path(folder)), types.SimpleNamespace(text=lambda name: text), ['P_Flash'])
        made = made['scripts/weapons/mine.txt'][0]
        self.assertEqual(made.count(f'"{module.NAMESPACE}/P_Flash"'), 2)
        self.assertIn('"P_flash_big"', made)

    def test_a_script_starts_the_converted_effects(self):
        # Season 3 can have another effect under the same name, or none.
        module = recipe('tf2-pilots')
        text = 'Start( $"p_flash" ); Start( $"P_other" ); Say( "P_Flash" )'
        module.edits = lambda name: {'weapons.json': {}, 'scripts.json': {
            'scripts/vscripts/mine.nut': {'source': 'a.nut', 'sha256': script_edits.digest(text), 'edits': []}}}[name]
        with tempfile.TemporaryDirectory() as folder:
            made = module.ability_texts(types.SimpleNamespace(output=Path(folder)), types.SimpleNamespace(text=lambda name: text), ['P_Flash'])
        self.assertEqual(made['scripts/vscripts/mine.nut'][0], f'Start( $"{module.NAMESPACE}/P_Flash" ); Start( $"P_other" ); Say( "P_Flash" )')

    def test_a_scan_starts_its_own_pulse(self):
        """The pulse and the mark of Season 3 have the same names and another look."""
        titan = BUNDLED / 'tf2-titan-weapons/edits'
        changes = [json.loads((titan / name).read_text(encoding='utf-8')) for name in (
            'mp_titanability_sonar_pulse.json', 'sh_resource_tf2_titan_sonar.json', 'sh_resource_tf2_titan_sonar_pulse.json')]
        scripts = recipe('tf2-pilots').edits('scripts.json')
        changes += [scripts[f'scripts/vscripts/weapons/{name}'] for name in ('resource_tf2_mp_weapon_grenade_sonar.nut', 'resource_tf2_sh_sonar.gnut')]
        written = '\n'.join(edit[2] for change in changes for edit in change['edits'])
        self.assertNotIn('"ServerCallback_SonarPulseFromPosition"', written)
        for name in ('Titan', 'Ability'):
            self.assertIn(f'ServerCallback_ResourceTF2{name}_SonarPulseFromPosition', written)

    def test_the_sentry_placement_asks_for_the_class_name_season_3_has(self):
        words = recipe('tf2-pilots').edits('scripts.json')['scripts/vscripts/weapons/resource_tf2_mp_ability_turretweapon.nut']['words']
        self.assertEqual(words['GetSignifierName'], 'GetNetworkedClassName')
        self.assertEqual(words['DispatchSpawn'], 'ResourceTF2Ability_DispatchSpawn')

    def test_a_card_ends_and_tells_the_players_as_in_titanfall_2(self):
        rows = recipe('tf2-pilots').edits('scripts.json')
        turret = rows['scripts/vscripts/weapons/resource_tf2_mp_ability_turretweapon.nut']
        self.assertFalse([e for e in turret['edits'] if 'if (' in e[2] and '_inf' in e[2]])  # the AI settings hold the lifetime, for every sentry
        self.assertIn([911, 9, 'ref )'], turret['edits'])
        trap = rows['scripts/vscripts/weapons/resource_tf2_mp_weapon_arc_trap.nut']
        self.assertEqual(trap['words']['Minimap_PingForPlayer'], 'ResourceTF2Boost_PingMinimapForPlayer')
        boosts = (BUNDLED / 'tf2-pilots/payload/mods/ResourcePilotAbilities/scripts/vscripts/sh_resource_tf2_boosts.gnut').read_text('utf-8')
        self.assertIn('RegisterSignal( %s )' % trap['words']['"BoostRefunded"'], boosts)
        for name in ('RadarJammerUsed', 'PingMinimap'):
            call = 'ServerCallback_ResourceTF2Boost_' + name
            self.assertIn(f'ScriptRemote_RegisterClientFunction( "{call}"', boosts)
            self.assertIn(f'"{call}", ', boosts)
            self.assertIn(f'global function {call}', boosts)
            self.assertIn(f'void function {call}(', boosts)

    def test_season_3_scripts_keep_their_line_ends_and_text(self):
        module = recipe('tf2-pilots')
        text = 'void function Go( entity a )\r\n{\r\n\tRun( a )\r\n}\r\n'
        new = module.season3_script(text, {'guards': {'Go': ['Stop( $1 )']}})
        self.assertEqual(new, 'void function Go( entity a )\r\n{\r\n\tStop( a )\r\n\r\n\tRun( a )\r\n}\r\n')

    def test_the_latest_revision_of_a_package_is_used(self):
        import universal_tf2port as tf2port

        with tempfile.TemporaryDirectory() as temp:
            for name in ('ui.rpak', 'ui(2).rpak', 'ui(11).rpak', 'ui_mp(20).rpak'):
                (Path(temp) / name).touch()
            source = tf2port.Source(None, tf2port.load_profile(), 'tf2', temp)
            self.assertEqual(source.package('ui').name, 'ui(11).rpak')
            with self.assertRaisesRegex(ValueError, 'common.rpak is not in'):
                source.package('common')


class EffectMaterials(unittest.TestCase):
    def test_each_material_is_made_in_the_forms_its_renderers_draw(self):
        def part(name, material, *renderers):
            return {'name': name, 'material': material, 'children': [], 'renderers': [{'name': r, 'payload': ''} for r in renderers]}

        document = {'schema': 'resource-efct-pack-v1', 'effects': [{'name': 'a', 'elements': [
            part('a', 'particle\\x\\spark.vmt', 'render_sprite_trail'), part('b', 'particle/x/spark.vmt', 'render_animated_sprites'),
            part('c', 'particle/x/glow.vmt', 'render_animated_sprites'), part('d', 'effects/undrawn.vmt')]}]}
        materials, models = effects.needs(document)
        self.assertEqual({'materials/particle/x/spark.vmt': ['ptcs', 'ptcu'], 'materials/particle/x/glow.vmt': ['ptcu']}, materials)
        self.assertEqual([], models)

    def test_a_map_keeps_both_forms_of_a_material_apart(self):
        from source_map_particles import add_material

        materials = {}
        for form in ('ptcu', 'ptcs'):
            add_material(materials, {'source_name': f'material/particle/x/spark_{form}.rpak'})
        self.assertEqual({('particle/x/spark', 'ptcu'), ('particle/x/spark', 'ptcs')}, set(materials))
        with self.assertRaisesRegex(ValueError, 'Ambiguous'):
            add_material(materials, {'source_name': 'material/particle/x/spark_ptcs.rpak'})


class RosterScriptTests(unittest.TestCase):
    def test_the_roster_registers_every_model_on_both_sides(self):
        module = recipe('tf2-pilots')
        with tempfile.TemporaryDirectory() as folder:
            module.roster_scripts(folder, module.ROSTER_ID, ['mdl/b.rmdl', 'mdl/a.rmdl', 'mdl/a.rmdl'], {'idcolor_ally': '1 1 1 8'})
            scripts = Path(folder) / 'scripts/vscripts'
            name, = [p.name for p in scripts.glob('*.gnut')]
            text = (scripts / name).read_text(encoding='utf-8')
            self.assertIn(name, (scripts / 'scripts.rson').read_text(encoding='utf-8'))
        for model in ('mdl/a.rmdl', 'mdl/b.rmdl'):
            self.assertEqual(text.count(f'PrecacheModel( $"{model}" )'), 2)
        for prefix in ('CodeCallback', 'ClientCodeCallback'):
            self.assertEqual(text.count(f'function {prefix}_ReSource_TitanfallPilotRoster_ModInit'), 2)
        server, client = text.split('#if CLIENT\nvoid')
        self.assertNotIn('SetConVarString', server)
        self.assertIn('SetConVarString( "idcolor_ally", "1 1 1 8" )', client)

    def test_the_glow_settings_come_from_the_source_and_only_those_the_game_has(self):
        import source_entity_colors

        start, code = 0x1000, 0x400
        strings = b'\0idcolor_a\0idcolor_b\0other\0' + b'1 1 1 8\0'
        at = {word: 0x100 + strings.index(word) for word in (b'idcolor_a', b'idcolor_b', b'other', b'1 1 1 8')}
        body = b''
        for word in (b'idcolor_a', b'idcolor_b', b'other'):
            here = len(body)
            body += b'\x4c\x8d\x05' + struct.pack('<i', at[b'1 1 1 8'] - here - 7) + b'\x48\x8d\x15' + struct.pack('<i', at[word] - here - 14)
        head = bytearray(code)
        struct.pack_into('<I', head, 60, 64)
        struct.pack_into('<HH', head, 64 + 6, 1, 0)
        struct.pack_into('<H', head, 64 + 20, 0)
        struct.pack_into('<III', head, 64 + 24 + 12, start, 0x200, code)
        with tempfile.TemporaryDirectory() as folder:
            client, game = Path(folder) / 'client.dll', Path(folder) / 'game.exe'
            client.write_bytes(head + body.ljust(0x100, b'\xcc') + strings.ljust(0x100, b'\0'))
            game.write_bytes(b'\0idcolor_a\0other\0')
            self.assertEqual({'idcolor_a': '1 1 1 8'}, source_entity_colors.entity_colors(client, game))
            game.write_bytes(b'\0')
            with self.assertRaises(ValueError):
                source_entity_colors.entity_colors(client, game)

    def test_a_staged_pak_opens_the_streams_of_its_own_mod(self):
        import universal_redeploy as redeploy
        import universal_tf2port as tf2port

        tables = b'paks\\Win64\\own.starpak\0paks/Win64/game.starpak\0', b'paks/Win64/own.opt.starpak\0'
        head = bytearray(128)
        size = 128 + sum(map(len, tables)) + 4
        struct.pack_into('<4sHH', head, 0, b'RPak', 8, 0)
        struct.pack_into('<Q', head, 24, size)
        struct.pack_into('<Q', head, 48, size)
        struct.pack_into('<HH', head, 72, *map(len, tables))
        with tempfile.TemporaryDirectory() as folder:
            pak = Path(folder) / 'own.rpak'
            pak.write_bytes(head + b''.join(tables) + b'BODY')
            for name in ('own.starpak', 'own.opt.starpak'):
                (Path(folder) / name).write_bytes(b'x')
            with unittest.mock.patch.object(tf2port, 'check_loading'), unittest.mock.patch.object(sys.modules[tf2port.same_content.__module__], 'sha256') as read:
                for platform in ('Win64', 'Win64_server'):
                    tf2port.stage_paks([pak], Path(folder) / 'Mod', platform)
            self.assertFalse(read.called, 'stream files are linked, so none is read to be copied or compared')
            # The server's pak names the same stream files, so there is no second copy.
            self.assertEqual({'own.rpak', 'preload.rson'}, {p.name for p in (Path(folder) / 'Mod/paks/Win64_server').iterdir()})
            self.assertEqual((Path(folder) / 'Mod/paks/Win64/own.rpak').read_bytes(), (Path(folder) / 'Mod/paks/Win64_server/own.rpak').read_bytes())
            made = Path(folder) / 'Mod/paks/Win64/own.rpak'
            info = redeploy.rpak_info(made)
            self.assertEqual(['mods/Mod/paks/Win64/own.starpak', 'paks/Win64/game.starpak', 'mods/Mod/paks/Win64/own.opt.starpak'],
                             [s['ref'] for s in info['streams']])
            self.assertEqual(made.stat().st_size, info['decompressed_bytes'])
            self.assertTrue(made.read_bytes().endswith(b'BODY'))
            # Staged again into another mod: the server's pak has no stream files beside it and must still name the new place.
            with unittest.mock.patch.object(tf2port, 'check_loading'):
                for platform in ('Win64', 'Win64_server'):
                    tf2port.stage_paks([Path(folder) / 'Mod/paks' / platform / 'own.rpak'], Path(folder) / 'Final', platform)
            for platform in ('Win64', 'Win64_server'):
                refs = [s['ref'] for s in redeploy.rpak_info(Path(folder) / 'Final/paks' / platform / 'own.rpak')['streams']]
                self.assertEqual(['mods/Final/paks/Win64/own.starpak', 'paks/Win64/game.starpak', 'mods/Final/paks/Win64/own.opt.starpak'], refs)
            self.assertEqual({'own.rpak', 'preload.rson'}, {p.name for p in (Path(folder) / 'Final/paks/Win64_server').iterdir()})


if __name__ == '__main__':
    unittest.main()

"""The generators of the Titanfall 2 pilot loadout menu. Small fixtures, no game needed."""

import json
import math
import re
import struct
import subprocess
import sys
import tempfile
import types
import unittest
from array import array
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
sys.path += [
    str(ROOT / f) if f else str(ROOT)
    for f in (
        '', 'app/scripts', 'modules/RePort/porting', 'modules/RePort/porting/shader_tool/converter-prototype', 'modules/ReInterface/rui',
        'modules/ReInterface', 'modules/ReDeploy/scripts', 'modules/ReAudition/audio_authoring',
    )
]
import miles_same_sound  # noqa: E402
import miles_v13_import  # noqa: E402
import miles_v40_occlusion as occlusion  # noqa: E402
import port_sounds  # noqa: E402
import sound_names  # noqa: E402
from formats.menu_scene_lighting import append_source_cubemap as cube  # noqa: E402
from pilot_menu import catalog, execution_events, kv, layouts, lighting, menu, scene, scripts, stock, widgets  # noqa: E402

BUNDLED = ROOT / 'mods/tf2-lobby-loadouts'
PAYLOAD = BUNDLED / 'payload/mods/ResourceTF2PilotLoadouts/scripts/vscripts'
GENERATED = {'sh_tf2_pilot_loadouts_catalog.gnut', 'cl_tf2_menu_lights.gnut', 'cl_tf2_preview_bodygroups.gnut', 'ui/ui_tf2_weapon_stats.gnut'}
CONFIG = """WeaponData
{
    "stat_damage" "40"
    "stat_accuracy" "10.0"
    "ammo_clip_size" "20"
    MP_BASE
    {
        "ammo_clip_size" "30"
    }
}
"""


def fake_game(config=CONFIG):
    scalars = {'stat_damage': 40, 'stat_accuracy': 10.0, 'ammo_clip_size': 20}
    return types.SimpleNamespace(config=lambda name: (config, scalars))


class Texts(unittest.TestCase):
    def test_layout_round_trip(self):
        text = '"a.menu"\n{\n    "menu"\n    {\n        "xpos" "5"\n        "labelText" "say \\"hi\\""\n    }\n}'
        self.assertEqual(kv.render(kv.parse(kv.render(kv.parse(text)))), kv.render(kv.parse(text)))

    def test_mod_vdf_is_readable(self):
        text = scripts.mod_vdf(dict(id='A.B', name='N'), [('saved', 'help', dict(default='', min=0))])
        (mod,) = kv.parse(text)
        self.assertEqual([n.key for n in mod.children], ['id', 'name', 'ConVars'])
        self.assertEqual(text.count('{'), text.count('}'))

    def test_mod_vdf_names_the_localization_files(self):
        (mod,) = kv.parse(scripts.mod_vdf(dict(id='A.B'), (), ['resource/localization/a_%language%.txt']))
        self.assertEqual([(n.key, n.value) for n in mod.children[-1].children], [('resource/localization/a_%language%.txt', '1')])

    def test_widgets_bring_the_text_season_3_lacks(self):
        game = types.SimpleNamespace(languages=lambda: {'english': dict(cost='Cost: %s1', ok='OK'), 'french': dict(cost='Prix : %s1'), 'data': {}})
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            stock_text = root / 'platform/resource/localization/base_english.txt'
            stock_text.parent.mkdir(parents=True)
            stock_text.write_text('"lang"\n{\n"Tokens"\n{\n"OK" "OK"\n}\n}\n', encoding='utf-16')
            pak = root / 'w.rpak'
            pak.write_bytes(b'\0#COST\0#OK\0#UNKNOWN\0')
            named = widgets.texts(game, root, [pak], root / 'mod', 'w')
            made = {f.name: f.read_text(encoding='utf-16') for f in (root / 'mod').rglob('*.txt')}
        self.assertEqual(named, ['resource/localization/w_%language%.txt'])
        self.assertEqual(sorted(made), ['w_english.txt', 'w_french.txt'])
        self.assertIn('"COST"', made['w_english.txt'])
        self.assertNotIn('"OK"', made['w_english.txt'])

    def test_the_pilot_text_is_below_the_last_used_row(self):
        rows = ''.join(f'"Button{i}"\n{{\n}}\n' for i in range(12))
        (standard,) = kv.parse('"m"\n{\n' + rows + '"ItemDetails"\n{\n}\n}')
        for pilots, button in ((0, 0), (1, 0), (7, 6), (8, 6), (9, 8), (40, 10)):
            details = layouts.child(layouts.pilot_select(standard, pilots), 'ItemDetails')
            self.assertEqual({n.key: n.value for n in details.children}['pin_to_sibling'], f'Button{button}')

    def test_every_loadout_is_saved(self):
        slots = [{'name': f's_{i}_name', 'data': f's_{i}_data'} for i in range(3)]
        rows = scripts.saved_choices({'_persistence': dict(active='active', slots=slots), '_defaults': [{'name': f'P{i}'} for i in range(3)]})
        self.assertEqual(rows[0][2], dict(default=0, min=0, max=2))
        self.assertEqual([r[2]['default'] for r in rows[1:]], ['P0', '', 'P1', '', 'P2', ''])


class Statistics(unittest.TestCase):
    def test_multiplayer_values_win(self):
        self.assertEqual(scripts.weapon_stats(fake_game(), 'gun'), [40, 10, 0, 0, 30])

    def test_a_gun_of_two_slots_is_listed_once(self):
        row = {'gun': {'sourceClass': 'mp_weapon_x'}}
        text = scripts.stats_script(fake_game(), dict(primary=row, secondary=row, weapon3=row))
        self.assertEqual(text.count('case "mp_weapon_x"'), 1)


class Catalog(unittest.TestCase):
    def test_the_camo_skins_come_from_the_source_game(self):
        text = 'global const int PILOT_SKIN_INDEX_CAMO = 3\nglobal const int TITAN_SKIN_INDEX_CAMO = 2\n global const int WEAPON_SKIN_INDEX_CAMO  =  4 // x'
        self.assertEqual(catalog.camo_rows(text), (3, 4))
        self.assertEqual([catalog.camo_row(1, n) for n in (1, 2, 5)], [-1, 1, 1])

    def test_1_function_puts_every_camo_on_and_no_script_counts_skins(self):
        text = {p.name: p.read_text(encoding='utf8') for p in PAYLOAD.rglob('*.*nut')}
        self.assertEqual([n for n, t in text.items() if 'RePaintCompanion_GetCamoIndex(' in t], ['sh_tf2_pilot_loadouts_precache.gnut'])
        self.assertFalse([n for n, t in text.items() if re.search(r'[cC]amoSkin\w*\s*[^\n]{0,4}\+|GetSourceCamoSkin|sourceIndex', t)])

    def test_a_pilot_without_a_row_takes_the_suit_with_its_body(self):
        rows = [dict(id=f'{f}_male', family=f, body=b) for f, b in (('a', 'models/x.mdl'), ('b', 'models/y.mdl'), ('c', 'models\\Y.mdl'), ('d', 'models/z.mdl'))]
        table = [dict(type='b', image='B'), dict(type='a', image='A')]
        self.assertEqual([(f, r['image']) for f, _, r in catalog.suits(rows, table)], [('b', 'B'), ('a', 'A'), ('c', 'B')])

    def test_the_boost_is_1_choice_of_the_player(self):
        saved = dict(active='active', slots=[], boost='chosen', firstBoost='x')
        self.assertEqual(scripts.saved_choices({'_persistence': saved, '_defaults': []})[-1][::2], ('chosen', dict(default='x')))


class Boosts(unittest.TestCase):
    def test_the_grid_has_1_button_for_each_boost(self):
        for count in (12, 5, 0):
            grid = kv.Entry('grid', children=[kv.entry(f'GridButton{r}x{c}', visible=0) for r in range(8) for c in range(8)])
            page = kv.entry('menu')
            page.children = [kv.entry('MatchmakingStatus'), kv.entry('MenuTitle', labelText='#OLD')]
            layouts.boost_select(page, grid, count)
            self.assertEqual([b.key for b in grid.children], [f'Button{i}' for i in range(count)])
            self.assertEqual({b.get(k) for b in grid.children for k in ('navUp', 'navDown', 'navLeft', 'navRight')} - {b.key for b in grid.children}, set())
            self.assertEqual(len({(b.get('xpos'), b.get('ypos')) for b in grid.children}), count)

    def test_every_menu_is_added_and_closed(self):
        text = (PAYLOAD / 'ui/ui_tf2_pilot_loadouts_integration.nut').read_text(encoding='utf-8')
        menus = set(re.findall(r'var (\w+) = AddMenu\(', text))
        for step in ('Init\\w+Menu|InitTF2PilotLoadoutsOverview', 'TF2PilotLoadouts_InitLateMenu', 'CloseMenu'):
            self.assertLessEqual(menus, set(re.findall(rf'^  (?:{step})\((\w+)\)', text, re.M)), step)


class Motes(unittest.TestCase):
    def test_the_effect_names_the_converted_material(self):
        element = {'name': 'ns/P_menu_motes', 'children': [], 'material': 'particle\\x.vmt',
                   'source': {'file': '2' * 64, 'id': '3', 'assets': ['particle\\x.vmt']}, **{k: [] for k in ('initializers', 'operators', 'renderers', 'emitters', 'forces', 'constraints')}}
        source = 'materials/particle/x.vmt'

        def convert(path, out, group, stem, target):
            (out / 'assets').mkdir(parents=True)
            row = {'_path': f'material/{stem}_{target}.rpak', '_type': 'matl'}
            (out / 'build.json').write_text(json.dumps({'assetsDir': str(out / 'assets'), 'files': [row]}), encoding='utf-8')

        with tempfile.TemporaryDirectory() as folder, mock.patch.object(scene, 'import_material', convert), \
                mock.patch.object(scene, 'pack'), mock.patch.object(scene.effects, 'write') as write, \
                mock.patch.object(scene.effects, 'needs', return_value=({source: ['ptcu']}, [])), \
                mock.patch.object(scene.effects, 'compiled', return_value={'effects': [{'name': 'ns/P_menu_motes', 'elements': [element]}]}):
            game = mock.Mock()
            game.files.source.id, game.files.names = 'tf2', {source}
            game.files.source.model_files.return_value = []
            game.files.source.named_models.return_value = []
            game.files.digests.return_value = {source: '1' * 64}
            game.files.materials.return_value = {source: Path(folder) / 'motes/source/materials/resource/tf2/particle/x_11111111.vmt'}
            _, names = scene.motes(game, Path(folder) / 'motes', 'motes')
        written = write.call_args.args[0]['effects'][0]
        self.assertEqual(written['elements'][0]['material'], 'resource/tf2/particle/x_11111111.vmt')
        self.assertEqual(len(written['dependencies']), 1)
        self.assertRegex(written['name'], r'^resource/tf2/P_menu_motes_[0-9a-f]{8}$')
        self.assertEqual(names['ns/p_menu_motes'], written['name'])


class Bloom(unittest.TestCase):
    def test_the_shader_goes_where_the_game_opens_it(self):
        def build(ours, stock, out):
            (out / 'shaders/fxc').mkdir(parents=True)
            (out / 'shaders/fxc/bloom.vcs').write_bytes(b'x')

        with tempfile.TemporaryDirectory() as folder, mock.patch.object(scene, 'shader'):
            with mock.patch.object(scene.source_bloom, 'build', build):
                scene.bloom(mock.MagicMock(), folder, Path(folder) / 'work', Path(folder) / 'mod')
            files = [p.relative_to(Path(folder) / 'mod').as_posix() for p in Path(folder, 'mod').rglob('*.vcs')]
        self.assertEqual(files, ['overrides/shaders/fxc/bloom.vcs'])


class Lighting(unittest.TestCase):
    def test_every_map_gets_the_light_of_one_package(self):
        def pack(command, **_):
            plan = json.loads(Path(command[1]).read_text())
            self.assertEqual([row['_path'] for row in plan['files']], [f'{lighting.FOLDER}/scene.json'])
            (Path(plan['outputDir']) / f'{plan["name"]}.rpak').write_bytes(b'pak')
            return subprocess.CompletedProcess(command, 0, '', '')

        with tempfile.TemporaryDirectory() as folder, mock.patch.object(lighting.subprocess, 'run', pack):
            folder = Path(folder)
            files = {'scene.json': b'{}'}
            with mock.patch.object(lighting, 'build_pack', lambda *_: files):
                lighting.write_lighting(folder, folder / 'work', folder / 'mod')
            data = json.loads((folder / 'mod/resource_requirements.json').read_text())
            (row,) = data['sceneLights']
            self.assertTrue((folder / 'mod/paks/Win64' / row['pak']).is_file())
            self.assertEqual(row['folder'], lighting.FOLDER)
            self.assertNotIn('files', data)  # nothing of it may answer for a file of a map


def cubemap(frames, first=0):
    """A small BC6H cubemap array of 1 mip. Every byte of a frame is its number."""
    header = bytearray(96)
    header[:4] = b'VTF\0'
    struct.pack_into('<3I2HIH', header, 4, 7, 5, 96, 4, 4, 0x4000, frames)
    struct.pack_into('<I', header, 52, 66)
    header[56] = 1
    struct.pack_into('<H', header, 63, 1)
    struct.pack_into('<I', header, 68, 2)
    struct.pack_into('<4I', header, 80, cube.IMAGE, 100 + 4 * frames, cube.CMA, 96)
    values = range(first, first + frames)
    return bytes(header) + struct.pack('<I', 4 * frames) + struct.pack(f'<{frames}f', *values) + b''.join(bytes([v]) * 96 for v in values)


class Cubemaps(unittest.TestCase):
    def test_frames_no_sample_names_make_room(self):
        merged = cube.append(cubemap(5), cubemap(2, 10), 3)
        found = cube.inspect(merged)
        self.assertEqual(struct.unpack('<5f', found['cma']), (0, 1, 2, 10, 11))
        self.assertEqual(list(merged[found['offset'] :: 96]), [0, 1, 2, 10, 11])
        self.assertEqual(cube.append(cubemap(3), cubemap(2, 10)), merged)

    def test_more_samples_than_frames_is_an_error(self):
        for keep in (0, 6):
            with self.assertRaises(ValueError):
                cube.append(cubemap(5), cubemap(1), keep)


class FakeBank:
    """A source bank: event -> its recordings, called events and stopped events."""

    ROWS = {
        'theme': (['music/theme_a'], [], []), 'steps': (['steps_01', 'steps_02'], [], []), 'gone': (['gone_01'], [], []),
        'outer': ([], ['theme'], ['theme']), 'halt': ([], [], ['theme']),
        'human_jog_dirt': (['dirt'], [], []), 'human_jog_snow': (['snow'], [], []), 'human_jog_mud': (['mud'], [], []),
    }

    def __init__(self, path):
        self.path = path
        self.events = {name: i for i, name in enumerate(self.ROWS)}
        self.sources = {n for row in self.ROWS.values() for n in row[0]}

    def event(self, name):
        plays, calls, stops = self.ROWS[name.casefold()]
        rows = [dict(selector=dict(kind='source', name=n), routes=[], prefix=bytes(0x90).hex()) for n in plays]
        return dict(name=name, actions=[
            *rows, *(dict(childEvent=n) for n in calls), *(dict(action='stop', target='/bank/' + n, fade_ms=0) for n in stops)])


class FakeSame:
    """theme and the snow step are other sounds in the target, steps and the dirt step are the same."""

    def __init__(self, *_):
        self.rows, self.failed = {name: None for name in Sounds.TARGET}, False

    def basis(self):
        return []

    def why(self, name):
        return 'other recordings' if name in ('theme', 'human_jog_snow') else ''

    def inputs(self, name):
        return ()


def package_of(settings, sequence=b''):
    """A small package: 1 settings asset with 2 names, and 1 animation."""
    field, steps = (v.encode() + b'\0' for v in settings)
    page = struct.pack('<QII', 7, 0, 16) + struct.pack('<IIII', 0, 32, 0, 32 + len(field)) + field + steps
    header = len(page)
    page += struct.pack('<II', 0, header + 8) + sequence
    head = bytearray(128)
    head[:6] = b'RPak\x08\x00'
    struct.pack_into('<5H', head, 72, 0, 0, 0, 1, 0)
    struct.pack_into('<6I', head, 84, 0, 2, 0, 0, 0, 0)
    row = bytearray(80)
    struct.pack_into('<Q', row, 0, 0x55)
    struct.pack_into('<II', row, 16, 0, 0)
    row[76:80] = b'stgs'
    animation = bytearray(80)
    struct.pack_into('<Q', animation, 0, 0xbb)
    struct.pack_into('<II', animation, 16, 0, header)
    animation[76:80] = b'aseq'
    data = head + struct.pack('<III', 0, 0, len(page)) + row + animation + page
    struct.pack_into('<Q', data, 24, len(data))
    struct.pack_into('<Q', data, 48, len(data))
    return bytes(data)


LAYOUT = {7: dict(fields=[
    dict(name='sound_dodge', offset=0, type='string'), dict(name='footstep_type', offset=8, type='string')])}


class Sounds(unittest.TestCase):
    TARGET = ('theme', 'steps', 'human_jog_dirt', 'human_jog_snow', 'human_jog_ice')
    STOCK = {'aa'}

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.top = Path(folder.name)
        self.mod = self.top / 'mods/Try'
        self.mod.mkdir(parents=True)
        for game, text in (('source', 'Play( "theme" )\nold line\n"alone"\n'), ('season', 'Ring( "theme" )\nother line\n')):
            (self.top / game).mkdir()
            (self.top / game / 'game.nut').write_text(text, encoding='ascii')

    def text(self, name, text):
        path = self.mod / name
        path.write_text(text, encoding='ascii', newline='\n')
        return path

    def deliver(self, **options):
        ship = self.top / 'audio/ship'
        texts = lambda root, _: sound_names.Texts([self.top / ('season' if Path(root) == self.top else 'source')])  # noqa: E731
        with (
            mock.patch.object(port_sounds, 'target_ship', lambda paths: ship),
            mock.patch.object(port_sounds, 'source_install', lambda paths: (self.top / 'source', self.top / 'source.mbnk')),
            mock.patch.object(port_sounds, 'source_tag', lambda bank: 'tf2'),
            mock.patch.object(port_sounds, 'stock_guids', lambda install: self.STOCK),
            mock.patch.object(port_sounds, 'settings_layouts', lambda *_: LAYOUT),
            mock.patch.object(sound_names, 'game_texts', texts),
            mock.patch.object(port_sounds, 'kept', lambda kind, roots, bound, make: make()),
            mock.patch('miles_v13_import.LegacyBank', FakeBank),
            mock.patch.object(port_sounds, '_export') as export,
            mock.patch('miles_same_sound.SameSounds', FakeSame),
            mock.patch('universal_map_audio_names.miles_inventory', lambda *_: [('general.mbnk', n) for n in self.TARGET]),
        ):
            return port_sounds.deliver('new', self.top / 'out', target=[self.top], banks=[ship / 'general.mbnk'], **options), export

    def test_another_sound_of_that_name_gets_a_new_name(self):
        path = self.text('a.nut', 'Play( "theme" )\nPlay( "steps" )\nPlay( "gone" )\n')
        report, export = self.deliver(scripts=[self.mod])
        self.assertEqual(report['renamed'], {'theme': 'tf2me'})
        self.assertEqual((report['exported'], report['stock']), (['gone', 'theme'], ['steps']))
        self.assertEqual(export.call_args.kwargs['renames'], {'theme': 'tf2me'})
        self.assertEqual(path.read_text(), 'Play( "tf2me" )\nPlay( "steps" )\nPlay( "gone" )\n')

    def test_a_name_with_a_part_of_the_running_game_brings_every_sound_that_fits(self):
        self.text('a.nut', 'Play( "human_" + pace + "_snow" )\n// "go" + x + "ne"\n')
        report, _ = self.deliver(scripts=[self.mod])
        self.assertEqual((report['requested'], report['joined']), (1, []))

    def test_the_second_port_is_the_same(self):
        self.text('a.nut', 'Play( "theme" )\nx.footstep_type "human"\n')
        first, _ = self.deliver(scripts=[self.mod])
        again, _ = self.deliver(scripts=[self.mod])
        self.assertEqual(again['changed'], {})
        self.assertEqual([again[k] for k in ('exported', 'renamed')], [first[k] for k in ('exported', 'renamed')])

    def test_the_sounds_command_leaves_the_input_files_alone(self):
        import types
        import porting_cli

        path = self.text('a.nut', 'Play( "theme" )\n')
        real = port_sounds.deliver
        args = types.SimpleNamespace(command='sounds', inputs=[str(self.mod)], name='new', output=str(self.top / 'out'),
                                     game=None, source_game=None, report_only=False)

        def deliver(name, out, *, copies, **_):
            with mock.patch.object(port_sounds, 'deliver', real):
                return self.deliver(scripts=[self.mod], copies=copies)[0]

        lines = []
        with mock.patch.object(port_sounds, 'deliver', deliver):
            _, code = porting_cli.execute(args, lines.append, None)
        self.assertEqual((code, path.read_text()), (0, 'Play( "theme" )\n'))
        self.assertEqual((self.top / 'out_renamed/Try/a.nut').read_text(), 'Play( "tf2me" )\n')
        self.assertIn('out_renamed', lines[-1]['message'])

    def test_a_name_that_another_port_gave_to_a_sound_of_a_family_stays(self):
        with mock.patch.dict(FakeBank.ROWS, {'human_wait': (['wait'], [], [])}):
            report, export = self.deliver(events=['tf2an_wait', 'tf2an_jog_mud'])
        self.assertEqual(report['renamed'], {'human_jog_mud': 'tf2an_jog_mud', 'human_wait': 'tf2an_wait'})
        self.assertEqual((report['unresolved'], report['exported']), ([], ['human_jog_mud', 'human_wait']))

    def test_a_called_or_stopped_sound_gets_a_new_name(self):
        for event in ('outer', 'halt'):
            report, export = self.deliver(events=[event])
            self.assertEqual((report['exported'], report['renamed']), ([event, 'theme'], {'theme': 'tf2me'}))
            self.assertEqual(export.call_args.kwargs['stock'], {})

    def season(self, name, text, game='season'):
        path = self.top / game / 'scripts' / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='ascii', newline='\n')

    def test_the_tables_of_the_game_that_a_weapon_names_are_followed(self):
        self.season('impacts/exp_blast.txt', '"Sound"\n{\n"default" "gone"\n"flesh" "theme"\n// "outer"\n}\n')
        self.season('impacts/default.txt', '"Sound"\n{\n"default" "halt"\n}\n')
        self.season('impacts/other.txt', '"Sound" "outer"\n')
        self.text('gun.txt', '"impact_effect_table" "EXP_Blast"\n')
        report, _ = self.deliver(scripts=[self.mod])
        self.assertEqual(report['followed'], ['impacts/default.txt', 'impacts/exp_blast.txt'])
        self.assertTrue({'gone', 'halt'} <= set(report['exported']))
        self.assertNotIn('outer', report['exported'])
        # The table is a file of the game: where it says a name of its own bank, it means that sound.
        self.assertIn('theme', report['kept'])

    def test_a_table_that_the_port_ships_is_read_from_the_port(self):
        self.season('impacts/exp_blast.txt', '"Sound" "outer"\n')
        (self.mod / 'scripts/impacts').mkdir(parents=True)
        self.text('scripts/impacts/exp_blast.txt', '"Sound" "gone"\n')
        self.text('gun.txt', '"impact_effect_table" "exp_blast"\n')
        report, _ = self.deliver(scripts=[self.mod])
        self.assertEqual((report['followed'], report['exported']), ([], ['gone']))

    def test_a_table_that_only_the_source_game_has_is_reported(self):
        self.season('impacts/exp_old.txt', '"Sound" "gone"\n', 'source')
        self.text('gun.txt', '"impact_effect_table" "exp_old"\n')
        report, _ = self.deliver(scripts=[self.mod])
        self.assertEqual(report['absent_tables'], ['exp_old'])
        self.assertTrue(any('exp_old' in text for warning, text in port_sounds.messages(report) if warning))

    def test_base_files_and_weapon_functions_are_followed(self):
        self.season('weapons/base_gun.txt', '"fire_sound_1" "gone"\n')
        self.season('vscripts/gun.nut', 'void function OnFire_gun( entity w )\n{\n    Play( "outer" )\n}\n')
        self.text('gun.txt', '#base "base_gun.txt"\n"OnWeaponPrimaryAttack" "OnFire_gun"\n')
        report, _ = self.deliver(scripts=[self.mod])
        self.assertEqual(report['followed'], ['vscripts/gun.nut', 'weapons/base_gun.txt'])
        self.assertTrue({'gone', 'outer'} <= set(report['exported']))

    def test_the_animations_of_a_model_of_the_game_are_heard(self):
        self.text('gun.txt', '"viewmodel" "mdl/Weapons/gun/ptpov_gun.rmdl"\n')
        with (
            mock.patch.object(port_sounds.sound_references, 'model_sounds', return_value=['gone', 'nowhere']) as asked,
            mock.patch.object(port_sounds, 'stock_packages', return_value=[]),
        ):
            report, _ = self.deliver(scripts=[self.mod])
        self.assertEqual(asked.call_args.args[0], {'weapons/gun/ptpov_gun'})
        self.assertEqual((report['exported'], report['indirect'], report['unresolved']), (['gone'], ['gone'], ['nowhere']))

    def test_the_same_sound_is_not_brought(self):
        report, export = self.deliver(events=['steps'])
        self.assertEqual((report['exported'], report['stock'], report['renamed']), ([], ['steps'], {}))
        export.assert_not_called()

    def test_a_text_that_means_season_3_keeps_its_name(self):
        path = self.text('a.nut', 'Ring( "theme" )\nother line\n')
        report, _ = self.deliver(scripts=[self.mod])
        self.assertEqual((report['kept'], report['exported']), (['theme'], []))
        self.assertEqual(path.read_text(), 'Ring( "theme" )\nother line\n')

    def test_a_link_to_a_file_of_the_game_is_not_written_through(self):
        source = self.top / 'game.nut'
        source.write_text('Play( "theme" )\n', encoding='ascii', newline='\n')
        (self.mod / 'a.nut').hardlink_to(source)
        self.deliver(scripts=[self.mod])
        self.assertEqual(source.read_text(), 'Play( "theme" )\n')
        self.assertEqual((self.mod / 'a.nut').read_text(), 'Play( "tf2me" )\n')

    def test_a_sequence_event_says_the_new_name(self):
        row = struct.pack('<fii', 0, 0, 0) + b'theme'.ljust(256, b'\0') + bytes(4)
        path = self.mod / 'a.rseq'
        path.write_bytes(b'head' + row)
        with mock.patch.object(port_sounds, 'sequence_rows', lambda data: [(4, len(row), 256, data[16:].split(b'\0')[0].decode())]):
            report, _ = self.deliver(sequences=[path])
        self.assertEqual(report['renamed'], {'theme': 'tf2me'})
        self.assertEqual(path.read_bytes(), b'head' + row.replace(b'theme', b'tf2me'))

    def test_a_sound_by_type_is_no_whole_name(self):
        rows = [('named', 0, 4, 9, 'a'), ('by_type', 4, 4, 9, 'jog'), ('footstep', 8, 4, 9, '')]
        with mock.patch.object(port_sounds, '_sound_rows', lambda data: rows):
            self.assertEqual([row[-1] for row in port_sounds.sequence_rows(b'')], ['a', ''])
            self.assertEqual(port_sounds.sounds_by_type(b''), {'jog'})
        self.assertEqual(port_sounds._sound_event('AE_CL_PLAYSOUND_FOR_TYPE', 0), 'by_type')

    def test_footstep_types_come_from_loose_settings_too(self):
        with tempfile.TemporaryDirectory() as folder:
            place = Path(folder) / 'game/scripts/aisettings'
            place.mkdir(parents=True)
            (place / 'base.txt').write_text('"base"\n{\n"footstep_type" "big"\n}\n')
            (place / 'npc.txt').write_text('"npc"\n{\n"BaseClass" "base"\n"model" "models/x/walker.mdl"\n}\n')
            self.assertEqual(port_sounds.footstep_types(Path(folder) / 'game', ['mdl/y/walker.rmdl'], Path(folder) / 'work'), {'big'})

    def test_a_package_says_the_new_names(self):
        row = struct.pack('<fii', 0, 0, 0) + b'theme'.ljust(256, b'\0') + bytes(4)
        paks = [self.mod / 'paks' / side / 'a.rpak' for side in ('Win64', 'Server')]
        for path in paks:
            path.parent.mkdir(parents=True)
            path.write_bytes(package_of(('theme', 'human'), row))
        with (
            mock.patch.object(port_sounds, 'sequence_rows', lambda data: [(0, len(row), 256, 'theme')]),
            mock.patch.object(port_sounds, '_inventory', lambda *_: [dict(type=kind, asset_name='a', file_name='a.rpak') for kind in ('aseq', 'stgs')]),
        ):
            report, _ = self.deliver(packages=paks[:1])
        for path in paks:
            data = path.read_bytes()
            self.assertEqual([v for _, _, v, _ in sound_names.Package(data).settings(LAYOUT)], ['tf2me', 'tf2an'])
            self.assertEqual((data.count(b'theme'), data.count(b'tf2me')), (0, 2))
        self.assertEqual(report['renamed']['human_jog_snow'], 'tf2an_jog_snow')

    def test_footsteps_move_together(self):
        """1 other surface moves them all: Titanfall 2's own ones are brought, those only Season 3 has are played by its event."""
        self.text('a.set', 'footstep_type "human"\n')
        report, export = self.deliver(scripts=[self.mod])
        self.assertEqual((self.mod / 'a.set').read_text(), 'footstep_type "tf2an"\n')
        self.assertEqual({n for n in report['exported']}, {'human_jog_dirt', 'human_jog_snow', 'human_jog_mud'} - set(report['stock']))
        made = {*export.call_args.kwargs['renames'].values(), *export.call_args.kwargs['aliases']}
        self.assertEqual(made, {'tf2an_jog_' + n for n in ('dirt', 'snow', 'mud', 'ice')})

    def test_copies_leave_the_files_alone(self):
        path = self.text('a.nut', 'Play( "theme" )\n')
        report, _ = self.deliver(scripts=[path], copies=self.top / 'made')
        self.assertEqual(path.read_text(), 'Play( "theme" )\n')
        self.assertEqual([Path(p).read_text() for p in report['changed']], ['Play( "tf2me" )\n'])

    def test_a_new_name_of_the_caller(self):
        report, export = self.deliver(events=['gone'], renames={'theme': 'my_theme'})
        self.assertEqual(report['exported'], ['gone', 'theme'])
        self.assertEqual(export.call_args.kwargs['renames'], {'theme': 'my_theme'})
        for used in ('steps', 'gone'):
            with self.assertRaises(ValueError):
                self.deliver(renames={'theme': used})

    def test_new_names_are_free_and_the_same_every_time(self):
        made = sound_names.new_names(['theme', 'a.b'], {'tf2me'}, 'tf2')
        self.assertEqual(made, sound_names.new_names(['a.b', 'theme'], {'tf2me'}, 'tf2'))
        self.assertEqual(len({*made.values(), 'tf2me', 'theme'}), 4)

    def test_a_new_name_is_as_long_as_the_old_one(self):
        """Also a start of footsteps that is as short as the tag: a package has no room for more."""
        steps = {'ion_walk', 'ion_run', 'legion_walk'}
        made = sound_names.new_names([*steps, 'ab', 'theme'], set(), 'tf2', {'ion': {'ion_walk', 'ion_run'}, 'legion': {'legion_walk'}})
        self.assertEqual({key: len(name) for key, name in made.items()}, {key: len(key) for key in made})
        self.assertEqual(len({*made.values(), *made}), 2 * len(made))
        self.assertEqual({made[key][3:] for key in ('ion_walk', 'ion_run')}, {'_walk', '_run'})

    def test_only_the_text_that_is_a_sound_changes(self):
        """The games' own texts tell what a place is for, also through a variable. A sound only the source has is always brought."""
        for game in ('source', 'season'):
            (self.top / game / 'uses.nut').write_text(
                'AddEvent( model, "run" )\nAddEvent( model, "jump" )\nAddEvent( model, "theme" )\nPlay( "steps" )\n'
                'row.loud = "nothing"\nPlay( row.loud )\n', encoding='ascii')
        path = self.text('a.nut', 'AddEvent( m, "theme", "x" )\nrow.loud = "theme" // "theme"\nAddEvent( m, "gone" )\n')
        report, _ = self.deliver(scripts=[self.mod])
        self.assertEqual(path.read_text(), 'AddEvent( m, "theme", "x" )\nrow.loud = "tf2me" // "theme"\nAddEvent( m, "gone" )\n')
        self.assertEqual(report['exported'], ['gone', 'theme'])

    def test_a_partly_shared_sound_is_another_sound(self):
        wave = lambda pitch: (1, 48000, array('h', (int(9000 * math.sin(i * pitch)) for i in range(4800))).tobytes())  # noqa: E731
        audio = {'a': wave(0.05), 'b': wave(0.09), 'A': wave(0.05), 'B': wave(0.09), 'C': wave(0.21)}

        class Same(miles_same_sound.SameSounds):
            def __init__(self, ours, theirs):
                self.rows, self.reasons, self.recordings = {}, {}, {}
                self._source = lambda name: (ours, [])
                self._heard = lambda a, b: miles_same_sound.same_audio(a[1], b[1])
                self._target = lambda name: ([(n, types.SimpleNamespace(catalog=types.SimpleNamespace(bank=''))) for n in theirs], [])

            def _encoded(self, name, reader):
                return name.encode(), audio[name]

        heard = lambda a, b, recording: None if recording(a, b) else 'other recordings'  # noqa: E731
        with mock.patch.object(miles_same_sound, 'differs', heard):
            self.assertIsNone(Same(['a', 'b'], ['B', 'A']).why('x'))
            self.assertEqual(Same(['a', 'b'], ['A', 'C']).why('x'), 'other recordings')
            self.assertEqual(Same(['a', 'b'], ['A']).why('x'), 'number of sounds')

    def test_calls_and_stops_follow_the_new_name(self):
        project = bytes(0x100)
        with (
            tempfile.TemporaryDirectory() as top,
            mock.patch.object(miles_v13_import, 'LegacyBank', FakeBank),
            mock.patch.object(miles_v13_import, 'bind_control_buses'),
            mock.patch.object(miles_v13_import, 'LegacyPlay', dict),
            mock.patch('reaudition_legacy_export.recordings', lambda _, names, **__: [(n, 'a', 'f') for n in names]),
            mock.patch('miles_s3_mod.export_mod', lambda ship, spec, *_, **__: spec['events']),
            mock.patch.object(miles_v13_import, 'u32', lambda data, at: 0),
        ):
            for name in ('audio.mprj', 'general.mbnk'):
                (Path(top) / name).write_bytes(project)
            FakeBank.ROWS['theme'][0].clear()
            try:
                made = miles_v13_import.export_map_events(
                    'bank', ['outer'], Path(top), 'new_audio', Path(top) / 'out', renames={'Theme': 'my_theme'})
            finally:
                FakeBank.ROWS['theme'][0].append('music/theme_a')
        self.assertEqual(set(made), {'outer', 'my_theme'})
        self.assertEqual(made['outer']['actions'], [dict(event='my_theme'), dict(action='stop', target='my_theme', fade_ms=0)])


class Mod(unittest.TestCase):
    def test_manifest(self):
        data = json.loads((BUNDLED / 'mod.json').read_text(encoding='utf-8'))
        self.assertEqual(data['mods'], [menu.MENU['id'], menu.LIGHT['id']])
        for name in data['needs']:
            self.assertIn(name, rut_paths.mod_entries())

    def test_every_listed_script_is_ours_or_generated(self):
        listed = {n for _, names in menu.GROUPS for n in names}
        ours = {p.relative_to(PAYLOAD).as_posix() for p in PAYLOAD.rglob('*') if p.is_file()}
        self.assertEqual(listed - ours, GENERATED)
        self.assertEqual(ours - listed, set())

    def test_both_sides_register_the_same_messages(self):
        for name in ('sh_tf2_pilot_loadouts_apply.gnut', 'cl_tf2_pilot_loadouts_init.gnut'):
            self.assertIn('TF2Loadout_InitAvailable()', (PAYLOAD / name).read_text(encoding='utf-8'), name)

    def test_the_music_of_the_script_is_brought(self):
        text = (PAYLOAD / 'ui/ui_tf2_menu_music.gnut').read_text(encoding='utf-8')
        self.assertEqual(set(re.findall(r'"(\w*music_\w+|\w+_music)"', text)), {*menu.MUSIC, *menu.MAIN_MENU.values()})

    def test_a_changed_game_script_stops_the_build(self):
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            for name in stock.SCRIPTS:
                path = folder / 'platform' / (stock.VSCRIPTS + name)
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text('// another game\n')
            with self.assertRaises(ValueError):
                stock.write_overrides(folder, lambda route: '', folder / 'mod')

    def test_the_events_go_where_every_game_registers_its_own(self):
        source = '\n'.join(f'void function {name}( entity e )\n{{\n}}' for name in stock.EVENTS.values())
        for listed in ('"gib", Gib', '"spawn_awall", Wall'):  # one game has no event that the other one has
            edit = stock.Edit('x', f'void function Anim_Init()\n{{\n\tAddGlobalAnimEvent( {listed} )\n\t#if SP\n\tAddGlobalAnimEvent( "pod", Pod )\n\t#endif\n}}\n')
            stock.animation_events(edit, source)
            self.assertLess(edit.text.index('"headshot_death"'), edit.text.index('#if SP'))
            self.assertGreater(edit.text.index('"headshot_death"'), edit.text.index(listed))
            self.assertEqual(edit.text.count('AddGlobalAnimEvent('), 2 + len(stock.EVENTS))

    def test_copied_events_bring_the_constants_they_read(self):
        source = ('const UNUSED = 1\nconst BLOOD = $"flesh"\nglobal const asset OIL = $"oil"\n\nvoid function Start()\n{\n\tPrecacheParticleSystem( BLOOD )\n'
                  '\tPrecacheParticleSystem( OIL )\n\tPrecacheParticleSystem( OTHER )\n}\n'
                  + '\n'.join(f'void function {name}( entity e )\n{{\n\tPlay( BLOOD, OIL )\n}}' for name in stock.EVENTS.values()))
        game = 'global function Anim_Init\n{has}\nvoid function Anim_Init()\n{{\n\tAddGlobalAnimEvent( "hide", Hide )\n}}\n'
        for has, brought in (('', ['BLOOD', 'OIL']), ('const OIL = $"oil"', ['BLOOD'])):
            edit = stock.Edit('x', game.format(has=has))
            stock.animation_events(edit, source)
            self.assertNotIn('UNUSED', edit.text)
            for name in ('BLOOD', 'OIL'):
                self.assertEqual(len(re.findall(rf'const [\w ]*{name} =', edit.text)), 1)
                self.assertLess(edit.text.index(f'{name} ='), edit.text.index('void function Anim_Init'))
            self.assertEqual(re.findall(r'PrecacheParticleSystem\( (\w+) \)', edit.text), brought)

    def test_code_for_typed_game_scripts_types_each_level(self):
        # The game's compiler refuses a.b.c when a is a table: a.b has no type until `expect` gives it one.
        code = re.sub(r'//[^\n]*', '', stock.EXECUTION)
        for name in re.findall(r'\btable (\w+) =', code):
            self.assertNotRegex(code, rf'\b{name}\.\w+[.\[]')
            for use in re.finditer(rf'(\w+)\( {name}\.\w+ \)|\b{name}\.\w+', code):
                self.assertTrue(use[1], use[0])

    def test_the_execution_script_gets_the_props_and_sounds(self):
        season = ('global const KNIFE = $"mdl/a.rmdl" // $"b"\nglobal const WALL = $"mdl/wall.rmdl"\nvoid function Make( entity e )\n{\n'
                  '\tCreatePropDynamic( $"mdl/wall.rmdl", e )\n\tPlay( "Theme" )\n}\nvoid function Own()\n{\n\tPlay( "Theme" )\n}\n')
        source = ('const KNIFE = $"models/Knife.mdl"\nvoid function Make( entity e )\n{\n'
                  '\tCreatePropDynamic( $"models/wall2.mdl", e )\n\tPlay( "theme" )\n}\n')
        edit = stock.Edit('x', season)
        stock.execution_assets(edit, source, {'models/knife.mdl': 'mdl/k.rmdl', 'models/wall2.mdl': 'mdl/w.rmdl'}, {'theme': 'tf2me'})
        self.assertEqual(edit.text, season.replace('mdl/a.rmdl', 'mdl/k.rmdl').replace('mdl/wall.rmdl', 'mdl/w.rmdl')
                         .replace('"Theme"', '"tf2me"', 1))

    def test_the_events_of_executions_come_from_titanfall_2(self):
        source = ('untyped\nconst KNIFE = $"models/knife.mdl"\nconst UNUSED = 1\nvoid function Start()\n{\n\tPrecacheModel( KNIFE )\n'
                  '\tRegisterSignal( "Done" )\n}\nvoid function Moves( x )\n{\n\te.eventName = "give"\n'
                  '\te.callback = Give\n\te.eventName = "known"\n\te.callback = Known\n\tx.attackerAnimation3p = "pt_stab"\n'
                  '\te.eventName = "give"\n\te.callback = GiveOther\n\tx.attackerAnimation3p = "pt_neck"\n}\nvoid function Give( entity e )\n{\n\te.Signal( "Done" )\n\tHelp( KNIFE, "Theme" )\n}\n'
                  'void function GiveOther( entity e )\n{\n}\nvoid function Help( asset a, string s )\n{\n}\nvoid function Known( entity e )\n{\n}\n')
        self.assertEqual(execution_events.bindings(source), {'give': {'Give': ['pt_stab'], 'GiveOther': ['pt_neck']}, 'known': {'Known': ['pt_stab']}})
        game = ['void function Init()\n{\n\tAddGlobalAnimEvent( "known", Own )\n}\n']
        text = execution_events.script(source, '', game, {'models/knife.mdl': 'mdl/k.rmdl'}, {'theme': 'tf2me'})
        self.assertEqual(text.splitlines()[0], 'untyped')  # without the word the game refuses the copied functions
        self.assertNotEqual(execution_events.script(source.removeprefix('untyped\n'), '', game, {'models/knife.mdl': 'mdl/k.rmdl'}, {}).splitlines()[0], 'untyped')
        for part in ('const KNIFE = $"mdl/k.rmdl"', 'PrecacheModel( KNIFE )', 'RegisterSignal( "Done" )', '"tf2me"', 'void function Help(',
                     'AddGlobalAnimEvent( "give", ResourceTF2ExecutionEvent_give )', 'move.find( "pt_neck" ) != -1', '\tGive( ent )'):
            self.assertIn(part, text)
        for part in ('UNUSED', 'Known', '"known"', 'models/'):
            self.assertNotIn(part, text)


def controller_project():
    """The controller part of an audio project: 2 values the game sets, 1 computed, 1 sampled, 1 time."""
    names = ['Occlusion', 'Angle', 'Muffle', 'AtStart', 'Clock']
    strings, refs = bytearray(), []
    for name in names:
        refs.append(len(strings))
        strings += name.encode() + b'\0'
    head, table = bytearray(0xF8), 0xF8
    text = table + 0x2C * len(names)
    expressions = text + len(strings) + -len(strings) % 4
    formula = expressions + 16
    rows = bytearray(0x2C * len(names))
    for i, (ref, kind) in enumerate(zip(refs, (0, 0, 7, 2, 5))):
        struct.pack_into('<I', rows, 0x2C * i, ref)
        rows[0x2C * i + 0x27] = kind
    for at, value in ((0x10, table), (0x18, text), (0x20, expressions), (0x90, formula), (0xE4, len(names))):
        struct.pack_into('<I', head, at, value)
    curve = struct.pack('<BBHIff', 0, 0, 0xFFFF, refs[0], 0, 1)
    # Occlusion, 5.0, operator, Angle, operator
    program = bytes([5, 0, 0, 0, 1, 0, 2, 1, 2, 0, 0, 0]) + struct.pack('<5I', 0, 0x40A00000, 3, 1, 2)
    return bytes(head + rows + strings).ljust(expressions, b'\0') + curve + program


class Occlusion(unittest.TestCase):
    CHAIN = (
        ('Lowpass', 0, ((0, ('Muffle', struct.pack('<BBHI', 1, 0, 0xFFFF, 0) + struct.pack('<5fBBH', 0, 24000, 800, 0, 0, 0, 0, 0)), 0), (128, None, 0xC2C00000))),
        ('Bandpass', 1, ((1, None, 0x44548000),)),
    )

    @staticmethod
    def bank(chain):
        """(bank, reference of the chain) with the 3 sections apart, as the game reads them."""
        from miles_v40_pack import append

        strings, expressions, chains = bytearray(b'\0'), bytearray(20), bytearray()

        def intern(name):
            strings.extend(name.encode() + b'\0')
            return len(strings) - len(name) - 1

        ref = occlusion.pack_filter_chain(chain, intern, expressions, chains, append)
        bank = bytearray(0xC8)
        for at, section in ((0x80, strings), (0x88, expressions), (0x90, chains or bytes(16))):
            struct.pack_into('<I', bank, at, len(bank))
            bank += section + bytes(-len(section) % 8)
        return bytes(bank), ref

    @staticmethod
    def plain(chain):
        return [
            (name, flags, [(i, (v[0], v[1][:4] + v[1][8:]) if v else None, word) for i, v, word in rows])
            for name, flags, rows in chain
        ]

    def test_a_chain_reads_back_from_the_filter_section(self):
        bank, ref = self.bank(self.CHAIN)
        self.assertEqual(self.plain(occlusion.filter_chain(bank, ref)), self.plain(self.CHAIN))
        self.assertLess(struct.unpack_from('<I', bank, 0x90)[0] + ref + 8, len(bank))

    def test_a_play_without_filters_has_no_chain(self):
        bank, ref = self.bank(())
        self.assertEqual((ref, occlusion.filter_chain(bank, ref)), (occlusion.NONE, []))
        self.assertLess(struct.unpack_from('<I', bank, 0x90)[0], len(bank))

    def test_a_chain_survives_the_project_file(self):
        rows = json.loads(json.dumps(occlusion.filters_to_json(self.CHAIN)))
        self.assertEqual(occlusion.filters_from_json(rows), self.CHAIN)
        rows[0]['properties'][0]['curve'] = '01'
        with self.assertRaises(ValueError):
            occlusion.filters_from_json(rows)

    def test_an_event_declares_what_the_game_sets(self):
        inputs = occlusion.controller_inputs(controller_project())
        self.assertEqual(
            inputs, dict(occlusion={'Occlusion'}, angle={'Angle'}, muffle={'Occlusion', 'Angle'}, atstart={'Occlusion'}, clock=set())
        )

    def test_a_gain_curve_moves_with_the_route_gain(self):
        raw = struct.pack('<BBHI2f', 2, 0, 0xFFFF, 0, 0, 100) + struct.pack('<4fBBH', -3, -9, 0, 0, 0, 0, 0) + struct.pack('<4fBBH', -9, -9, 0, 0, 0, 0, 0)
        _, raw = occlusion.shifted_gain(occlusion.shifted_gain(('Occlusion', raw), None), -2)
        self.assertEqual([struct.unpack_from('<2f', raw, at) for at in (16, 36)], [(-2, -8), (-8, -8)])
        self.assertEqual(struct.unpack_from('<2f', raw, 8), (0, 100))

    @staticmethod
    def curve(*knots):
        """Knots as (start, from, to), straight between them."""
        return struct.pack(f'<BBHI{len(knots)}f', len(knots), 0, 0xFFFF, 0, *(k[0] for k in knots)) + b''.join(
            struct.pack('<4fBBH', *k[1:], 0, 0, 0, 0, 0) for k in knots
        )

    @staticmethod
    def knots(raw):
        count = raw[0]
        return [
            (struct.unpack_from('<f', raw, 8 + 4 * i)[0], *struct.unpack_from('<2f', raw, 8 + 4 * count + 20 * i))
            for i in range(count)
        ]

    def test_a_curve_for_all_or_nothing_works_behind_any_wall(self):
        axes = occlusion.occlusion_axes(controller_project())
        self.assertEqual(axes['occlusion'], ('scale', 100.0))
        self.assertNotIn('angle', axes)
        raw = self.curve((0, 0, -12), (100, -12, -12))
        self.assertEqual(self.knots(occlusion.partial_occlusion(raw, axes['occlusion'])), [(0, 0, -12), (1, -12, -12)])
        self.assertEqual(occlusion.partial_occlusion(raw, None), raw)

    def test_the_part_behind_a_wall_moves_to_the_thinnest_wall(self):
        raw = self.curve((0, 0, -1), (0.5, -1, -20), (100, -20, -30), (200, -30, -30))
        found = self.knots(occlusion.partial_occlusion(raw, ('step', 1.0, 100.0)))
        self.assertEqual([k[0] for k in found], [0, 0.5, 1, 101])
        self.assertEqual(found[2], (1, -20, -30))


class OcclusionOfTheGame(unittest.TestCase):
    """Against an installed game: RUT_TEST_GAME names its folder."""

    @classmethod
    def setUpClass(cls):
        import os

        if 'RUT_TEST_GAME' not in os.environ:
            raise unittest.SkipTest('RUT_TEST_GAME is not set')
        cls.ship = Path(os.environ['RUT_TEST_GAME']) / 'audio/ship'
        cls.bank = (cls.ship / 'general.mbnk').read_bytes()
        cls.inputs = occlusion.controller_inputs((cls.ship / 'audio.mprj').read_bytes())

    def test_stock_chains_are_readable(self):
        names, known = set(), {}
        for _, play in occlusion.stock_plays(self.bank):
            ref = occlusion.u32(play, 0x30)
            if ref not in known:
                known[ref] = occlusion.filter_chain(self.bank, ref)
                names.update(row[0] for row in known[ref])
                for name in occlusion.chain_controllers(known[ref]):
                    self.assertIn(name.casefold(), self.inputs)
        self.assertIn('Lowpass', names)
        self.assertGreater(len(known), 1)

    def test_a_plain_positional_sound_is_muffled(self):
        import wave

        from miles_v40_pack import build_project

        with tempfile.TemporaryDirectory() as temp:
            temp = Path(temp)
            with wave.open(str(temp / 'a.wav'), 'wb') as w:
                w.setnchannels(1)
                w.setsampwidth(2)
                w.setframerate(48000)
                w.writeframes(bytes(9600))
            near = dict(layers=['a'], bus=23)
            events = dict(flat=near, open=dict(near, spatial={}, filters=[]), room=dict(near, spatial={}))
            spec = dict(bank='occlusion_test', sources=dict(a='a.wav'), events={k: dict(actions=[v]) for k, v in events.items()})
            build_project(self.ship, spec, temp, temp / 'out')
            bank = (temp / 'out/occlusion_test.mbnk').read_bytes()
        chains = {name: occlusion.filter_chain(bank, occlusion.u32(play, 0x30)) for name, play in occlusion.stock_plays(bank)}
        self.assertEqual((chains['flat'], chains['open']), ([], []))
        needs = set().union(*(self.inputs[n.casefold()] for n in occlusion.chain_controllers(chains['room'])))
        self.assertIn('Occlusion', needs)


if __name__ == '__main__':
    unittest.main()

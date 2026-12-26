"""The NPC mods that come with RUT: NPC types, script edits, weak spots, sound project rows and hack prompts.

Usage: python tests/bundled_npc_tests.py
"""

from pathlib import Path
from types import SimpleNamespace
import importlib.util
import json
import re
import struct
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('foundation/scripts', 'modules/ReDeploy/scripts', 'modules/ReBuild/ai_authoring', 'modules/ReAudition/audio_authoring')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import ai_data  # noqa: E402
import mod_banks  # noqa: E402
import model_states  # noqa: E402
import npc_mods  # noqa: E402
import port_native_converter as converter  # noqa: E402
from resource_model import project_execution  # noqa: E402
import universal_mod_merge  # noqa: E402
import universal_worker  # noqa: E402,F401  (every module of RUT is on the path, as in the app)

BUNDLED = ROOT / 'modules/ReDeploy/bundled'
MODS = ('tf2-human-npcs', 'tf2-robot-npcs', 'tf2-turrets', 'tf2-spectre-racks', 'tf2-leeching')
CLASSES = 'classes\n{\n\timport npc_one.txt\n\timport npc_two.txt\n}\n'
TYPE = 'npc_one\n{\n\tDefaultModelName\t"models/a/one.rmdl"\n\tHealth\t"10"\n\tHealth\t"20"\t[$mp]\n}\n'
SCRIPT = 'void function One()\n{\n\tint a = 1\n\tint b = 2\n}\n\nvoid function Two()\n{\n\tint a = 1\n}\n'


class Folder(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.top = Path(folder.name).resolve()
        self.game, self.mod = self.top / 'game', self.top / 'out/mods/Mod'

    def write(self, path, data):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data if isinstance(data, bytes) else data.encode())
        return path


class Types(Folder):
    def setUp(self):
        super().setUp()
        self.settings = f"platform/{ai_data.SETTINGS['folder']}"
        self.write(self.game / self.settings / 'classes.txt', CLASSES)
        self.write(self.game / self.settings / 'npc_one.txt', TYPE)
        self.write(self.game / self.settings / 'npc_two.txt', TYPE.replace('npc_one', 'npc_two').replace('a/one', 'a/two'))
        self.own = self.mod / 'overrides' / ai_data.SETTINGS['folder']
        self.write(self.mod / 'mod.vdf', '"Mod"\n{\n}\n')

    def test_types_are_added_in_name_order_behind_the_users_list(self):
        for name in ('npc_b.txt', 'npc_a.txt', 'NPC_TWO.txt'):
            self.write(self.own / name, TYPE)
        for _ in range(2):  # the second time changes nothing
            npc_mods.add_types(self.game, self.mod)
            self.assertEqual(ai_data.index_names([self.mod / 'overrides']), ['npc_one.txt', 'npc_two.txt', 'npc_a.txt', 'npc_b.txt'])
        self.assertEqual((self.game / self.settings / 'classes.txt').read_text(), CLASSES)

    def test_edit_types(self):
        edits = self.write(self.top / 'e.json', json.dumps({'npc_one.txt': [{'key': 'health', 'value': '50', 'when': '[$mp]'}]}))
        npc_mods.edit_types(self.game, self.mod, edits)
        self.assertEqual((self.own / 'npc_one.txt').read_text(), TYPE.replace('"20"', '"50"'))
        edits.write_text(json.dumps({'npc_one.txt': [{'key': 'NoSuchKey', 'value': '1'}]}))
        with self.assertRaisesRegex(ValueError, '0 rows'):
            npc_mods.edit_types(self.game, self.mod, edits)

    def test_routes_reach_settings_and_marks(self):
        routes = {'models/a/one.mdl': 'mdl/ports/one.rmdl'}
        self.assertEqual(npc_mods.route_settings(self.game, self.mod, routes), ['npc_one.txt'])
        self.assertIn('"mdl/ports/one.rmdl"', (self.own / 'npc_one.txt').read_text())
        script = self.write(self.mod / 'scripts/vscripts/a.gnut', 'const asset A = $"@models/a/one.mdl@"\n')
        self.assertEqual(npc_mods.marked_models(self.mod), ['models/a/one.mdl'])
        with self.assertRaisesRegex(ValueError, 'not ported'):
            npc_mods.fill_routes(self.mod, {})
        npc_mods.fill_routes(self.mod, routes)
        self.assertEqual(script.read_text(), 'const asset A = $"mdl/ports/one.rmdl"\n')


class Scripts(unittest.TestCase):
    def test_edit_stays_in_its_function_and_applies_once(self):
        edits = [{'in': 'Two', 'at': '^int a = 1$', 'do': 'after', 'text': ['\tint c = 3']},
                 {'in': 'One', 'at': '^int a', 'to': '^int b', 'do': 'replace', 'text': ['\tOurs()']}]
        want = 'void function One()\n{\n\tOurs()\n}\n\nvoid function Two()\n{\n\tint a = 1\n\tint c = 3\n}\n'
        self.assertEqual(npc_mods.edit_script(SCRIPT, edits), want)
        self.assertEqual(npc_mods.edit_script(want, edits), want)
        crlf = npc_mods.edit_script(SCRIPT.replace('\n', '\r\n'), edits)
        self.assertEqual(crlf, want.replace('\n', '\r\n'))

    def test_uncomment_restores_the_code_that_is_there(self):
        text = 'void function A()\n{\n\t//Old( a )\n\tLive()\n\t/*\t// why\n\tBlock( b )*/\n}\n// void function B()\n// {\n// \tC()\n// }\n'
        edits = [{'in': 'A', 'at': r'^Old\(', 'do': 'uncomment', 'words': {'Old': 'New'}},
                 {'in': 'A', 'at': '^// why', 'to': r'^\tBlock', 'do': 'uncomment'},
                 {'at': '^void function B', 'to': '^}', 'do': 'uncomment'}]
        want = 'void function A()\n{\n\tNew( a )\n\tLive()\n\t\t// why\n\tBlock( b )\n}\nvoid function B()\n{\n\tC()\n}\n'
        self.assertEqual(npc_mods.edit_script(text, edits), want)
        self.assertEqual(npc_mods.edit_script(want, edits[1:]), want)
        self.assertEqual(npc_mods.edit_script(text.replace('\n', '\r\n'), edits), want.replace('\n', '\r\n'))
        for edit in ({'at': '^Gone'}, {'at': r'^Old\(', 'in': 'A', 'words': {'x9': ''}}, {'at': '^void function B', 'to': '^Gone'}):
            with self.assertRaises(ValueError):
                npc_mods.edit_script(text, [{'do': 'uncomment', **edit}])

    def test_text_of_the_source_game_is_taken_from_it(self):
        theirs = 'void function Setup()\n{\n\tDefine( "a",\n\t\tpt( 0, 1 ) )  \n\tDefineBig( "b", 1 )\n\tDefine( "c", 2 )\n}\n'
        edit = {'in': '', 'at': '^last$', 'do': 'before', 'done': '"a"', 'text': {'script': 'x.gnut', 'call': r'Define\w*', 'names': ['a', 'b']}}
        want = 'first\n\tDefine( "a",\n\t\tpt( 0, 1 ) )\n\tDefineBig( "b", 1 )\nlast'
        self.assertEqual(npc_mods.edit_script('first\nlast', [edit], source={'x.gnut': theirs}.get), want)
        self.assertEqual(npc_mods.edit_script(want, [edit], source={'x.gnut': theirs}.get), want)
        edit['text']['names'] = ['gone']
        with self.assertRaisesRegex(ValueError, 'gone'):
            npc_mods.edit_script('first\nlast', [edit], source={'x.gnut': theirs}.get)

    def test_changed_script_is_refused(self):
        for edit, text in (({'in': 'One', 'at': '^int z'}, 'does not have line'), ({'in': '', 'at': '^int a'}, 'more than 1'),
                           ({'in': 'Three', 'at': '.'}, 'no function')):
            with self.subTest(text), self.assertRaisesRegex(ValueError, text):
                npc_mods.edit_script(SCRIPT, [{'do': 'after', 'text': ['x'], **edit}])


RIDE = """function GuyZiplinesToGround( guy, Table )
{
	guy.Anim_ScriptedPlay( landingAnim )
}
function GuyRidesZiplineToGround( entity guy, zipline, e, dropPos )
{
	local rideDist = Distance( guy.GetOrigin(), zipline.hookOrigin )
	zipline.pinTime <- Graph( rideDist, 0, 1000, 0, 0.4 )
	zipline.retractTime <- Graph( rideDist, 0, 1000, 0, 0.5 )
	float rideTime = Graph( rideDist, 0, 1000, 0, 2.5 )
	SpawnZiplineEntities( zipline )
	delaythread( zipline.pinTime ) ZiplineMoveCleanup( zipline )
	EmitSoundAtPosition( TEAM_UNASSIGNED, zipline.hookOrigin, "dropship_zipline_impact" )
	thread MoverMovesToGround( zipline, mover, rideTime )
	wait rideTime
}
function MoverMovesToGround( zipline, mover, timeTotal )
{
	local blendTime = 0.5
}
function CreateRopeEntities( Table )
{
	rope_mid.kv.NextKey = endpointName
	Table.start <- rope_start
}
function SpawnZiplineEntities( Table )
{
	return Table
}
"""


class Dropship(unittest.TestCase):
    edits = json.loads((BUNDLED / 'tf2-human-npcs/edits/scripts.json').read_text(encoding='utf-8'))['pilot/_zipline.gnut']
    ship = next((BUNDLED / 'tf2-human-npcs/payload').rglob('imc_fireteam_goblin.gnut')).read_text(encoding='utf-8')

    def test_ride_is_added_once_beside_the_games_own(self):
        new = npc_mods.edit_script(RIDE, self.edits)
        self.assertEqual(npc_mods.edit_script(new, self.edits), new)
        left = iter(line.strip() for line in new.split('\n'))
        self.assertTrue(all(line.strip() in left for line in RIDE.split('\n')))  # every line of the game stays, in order

    def test_merges_with_a_change_of_another_mod(self):
        ours = npc_mods.edit_script(RIDE, self.edits)
        both, lost = universal_mod_merge.merge_lines(RIDE, ours, RIDE.replace('0, 2.5 )', '0, 2.0 )'))
        self.assertEqual((both, lost), (ours.replace('0, 2.5 )', '0, 2.0 )'), []))

    def test_functions_the_ride_calls_are_global(self):
        called = set(re.findall(r'FireteamGoblin_\w+', npc_mods.edit_script(RIDE, self.edits)))
        self.assertTrue(called)
        self.assertLessEqual(called, set(re.findall(r'^global function (\w+)', self.ship, re.M)))
        for field in re.findall(r'"(fireteam\w+)" in', npc_mods.edit_script(RIDE, self.edits)):
            self.assertIn(f'.{field} <-', self.ship)


class WeakSpots(unittest.TestCase):
    """Every ported model with a weak spot marker gets skins that show it. The ones it had hide it."""

    MARKER = 'material/marker_sknp.rpak'

    def studio(self, guid, names=()):
        """A model with materials a and b, and 1 skin more for each name, where the materials change places."""
        head = bytearray(0x100)
        head[:8] = b'IDST\x36\0\0\0'
        table = len(head)
        skins = table + 32
        rows = b''.join(struct.pack('<2H', *((1, 0) if i % 2 else (0, 1))) for i in range(len(names) + 1))
        offsets = skins + len(rows)
        texts = offsets + 4 * len(names)
        text = b'a\0b\0' + b''.join(n.encode() + b'\0' for n in names)
        at = [texts + text.index(b'\0' + n.encode() + b'\0') + 1 for n in names]
        body = struct.pack('<iQiQ', texts - table, 1, texts + 2 - table - 12, guid) + b'\1\2'.ljust(8, b'\0')
        struct.pack_into('<III', head, model_states.TYPES, table + 24, 2, table)
        struct.pack_into('<III', head, model_states.SKINS, 2, len(names) + 1, skins)
        studio = head + body + rows + struct.pack(f'<{len(names)}i', *at) + text
        struct.pack_into('<I', studio, model_states.LENGTH, len(studio))
        return bytes(studio)

    def rows(self, studio):
        width, count, at = struct.unpack_from('<III', studio, model_states.SKINS)
        return [struct.unpack_from(f'<{width}H', studio, at + 2 * width * i) for i in range(count)]

    def test_each_skin_again_for_each_state(self):
        old = self.studio(2, ['elite'])
        new = model_states.with_states(old, [('red', {2: ('b_red', 3)}), ('pink', {2: ('b_pink', 4)})])
        self.assertEqual(model_states.textures(new), [('a', 1), ('b', 2), ('b_red', 3), ('b_pink', 4)])
        self.assertEqual(self.rows(new), [(0, 1), (1, 0), (0, 2), (2, 0), (0, 3), (3, 0)])
        self.assertEqual(model_states.skin_names(new), ['', 'elite', 'red', 'red_elite', 'pink', 'pink_elite'])
        types, = struct.unpack_from('<I', new, model_states.TYPES)
        self.assertEqual(new[types : types + 4], b'\1\2\2\2')
        self.assertEqual(new[0x100 : len(old)], old[0x100:])

    def test_camo_skins_have_names(self):
        import source_customization

        metadata = {f'0x{guid:016x}': {'glueFlags': '0x40000', 'shaderType': 'sknp'} for guid in (1, 2)}
        new = self.studio(2, ['elite'])
        for family in range(2):
            new, _ = source_customization.append_skin_families(new, metadata, layer_count=3, base_family=family)
        self.assertEqual(model_states.skin_names(new), ['', 'elite', 'skin2', 'skin3', 'skin4', 'skin5'])
        self.assertEqual(self.rows(new)[:2], [(0, 1), (1, 0)])
        self.assertEqual(len(set(self.rows(new))), 6)

    def test_a_port_with_a_marker(self):
        from porting_core import shader_module
        from resource_model.identity import asset_guid

        guid = asset_guid(self.MARKER)
        layers = [{'tint': [1, 0, 0]}, {'tint': [1, 0, 0]}]
        receipt = {'proxy_parameters': {'layers': layers, 'global_alpha': 0.0, 'weak_spot': {'alpha': 1.0, 'layers': [0]}},
                   'frame_atlas': {}, 'secondary_frame_atlas': {}, 'secondary_frames': 1, 'draw_family': 'sknp',
                   'vertex_profile': {'frame': 'float32', 'color': False}}
        written, profiles = [], []

        def wrapper(folder, values, *_, **__):
            written.append(values)
            profiles.append(shader_module('skinned_frame_policy').vertex_profile())
            return Path(folder) / f'0x{len(written)}.msw'

        with tempfile.TemporaryDirectory() as folder, mock.patch('port_vmt_proxies.write_wrapper', wrapper):
            run = Path(folder)
            files = {'assets/mdl/x.rmdl': self.studio(guid), 'assets/mdl/y.rmdl': self.studio(9), 'assets/material/marker_sknp.uber': b'u',
                     'assets/material/marker_sknp.json': json.dumps({'name': 'marker', 'shaderType': 'sknp', 'shaderSet': '0x0'}).encode(),
                     'job_1/material-conversion.json': json.dumps(receipt).encode(),
                     'job_1/build.json': json.dumps({'files': [{'_type': 'matl', '_path': self.MARKER}]}).encode()}
            for name, data in files.items():
                (run / name).parent.mkdir(parents=True, exist_ok=True)
                (run / name).write_bytes(data)
            data = {'assetsDir': str(run / 'assets'), 'files': [{'_type': 'matl', '_path': self.MARKER}, *({'_type': 'mdl_', '_path': f'mdl/{n}.rmdl'} for n in 'xy')]}
            with mock.patch('port_dedup.order_entries_for_packing', lambda entries, _: entries):
                self.assertEqual(model_states.add(run, run / 'build.json', data), ['mdl/x.rmdl'])
            studio = (run / 'assets/mdl/x.rmdl').read_bytes()
            self.assertEqual((run / 'assets/mdl/y.rmdl').read_bytes(), files['assets/mdl/y.rmdl'])
            red = json.loads((run / 'assets/material/marker_weakspot_red_sknp.json').read_bytes())
        self.assertEqual((red['name'], red['shaderSet']), ('marker_weakspot_red', '0x1'))
        self.assertEqual(model_states.skin_names(studio), ['', 'weakspot_red', 'weakspot_white', 'weakspot_pink'])
        self.assertIn(('marker_weakspot_red', asset_guid('material/marker_weakspot_red_sknp.rpak')), model_states.textures(studio))
        self.assertEqual([v['global_alpha'] for v in written], [1.0] * 3)
        self.assertEqual(profiles, [receipt['vertex_profile']] * 3)  # the colors are drawn on the same meshes
        self.assertEqual(written[1]['layers'], [{'tint': [1.0] * 3}, {'tint': [1, 0, 0]}])
        self.assertEqual(sum(e['_type'] == 'matl' for e in data['files']), 4)

    def test_the_marker_is_converted_hidden(self):
        """Without its proxy the material would keep the declared $alpha 1 and glow for everyone."""
        import port_vmt_proxies

        parsed = {'shader': 'unlittwotexture', 'values': {'$basetexture': 'a', '$texture2': 'b', '$additive': '1', '$translucent': '1', '$layercolor1': '[1 0.1 0.1]', '$layercolor2': '[1 0.1 0.1]'},
                  'proxies': [{'name': 'entityscript', 'values': {'scriptfuncname': 'VMTCallback_MPEntityARAlpha', 'resultvar': '$alpha'}},
                              {'name': 'basecritcolor', 'values': {'resultvar': '$layercolor1'}}]}
        values = port_vmt_proxies.inspect_proxies(parsed, draw_family='sknp')
        self.assertEqual((values['global_alpha'], values['weak_spot']), (0.0, {'alpha': 1.0, 'layers': [0]}))

    def test_the_marker_is_blended_as_in_titanfall_2(self):
        """UnlitTwoTexture has 1 Fresnel curve for all models, and takes the opacity of an additive pass from its brightest channel."""
        import port_vmt_proxies

        parsed = {'shader': 'unlittwotexture', 'proxies': [],
                  'values': {'$basetexture': 'a', '$texture2': 'b', '$additive': '1', '$translucent': '1', '$addlayers': '1', '$fresnel': '1', '$fresnelsharpness1': '1'}}
        values = port_vmt_proxies.inspect_proxies(parsed, draw_family='sknp')
        self.assertFalse([w for w in values['warnings'] if 'Fresnel' in w])
        sys.path[:0] = [str(port_vmt_proxies.SHADERS), str(port_vmt_proxies.HERE / 'shader_tool')]
        import windows_shader_compiler

        sources = []

        def compiled(path, profile, *, preamble=b''):
            sources.append(preamble)
            return real(path, profile, preamble=preamble)

        real = windows_shader_compiler.compile_hlsl
        with tempfile.TemporaryDirectory() as folder, mock.patch('windows_shader_compiler.compile_hlsl', compiled):
            port_vmt_proxies.write_wrapper(folder, values, {})
        self.assertTrue(any(b'#define PROXY_PEAK_ADDITIVE (1)' in s and b'#define PROXY_PEAK_SAMPLE_ALPHA (1)' in s for s in sources))


def project(banks, body=b'body'):
    """A sound project with these banks, in the order of the real one: stored data, then rows and names."""
    data = bytearray(0x100) + body
    data[:8] = struct.pack('<4sI', b'JRPC', 40)
    struct.pack_into('<I', data, mod_banks.BODY, len(data))
    names = b''.join(n.encode() + b'\0' for n in banks)
    strings = len(data)
    data += names + b'\0' * (-len(names) % 4)
    rows, at = len(data), 0
    for number, name in enumerate(banks):
        data += struct.pack('<II', at, number)
        at += len(name) + 1
    struct.pack_into('<I', data, 0x18, strings)
    struct.pack_into('<I', data, mod_banks.ROWS, rows)
    data[mod_banks.COUNT] = len(banks)
    return bytes(data)


class ImpactSounds(unittest.TestCase):
    OURS = ('ImpactTable\r\n{\r\n\tInfo\r\n\t{\r\n\t\t"ricochet"\t"Lost.One"\r\n\t}\r\n\tSound_victim_from_AI // of an NPC\r\n\t{\r\n'
            '\t\t"F" "Lost.One" // skin\r\n\t\t"P" "Kept.One"\r\n\t\t"H" "Lost.Two"\r\n\t\t//"F" "Lost.One"\r\n\t}\r\n}\r\n')
    THEIRS = ('ImpactTable\n{\n\tInfo\n\t{\n\t\t"ricochet"\t"Here.One"\n\t}\n\tSound\n\t{\n\t\t"F" "Other.One"\n\t}\n\tSound_victim_from_AI\n\t{\n'
              '\t\t"F" "Here.One"\n\t\t"P" "Here.Two"\n\t\t"H" "Gone.Too"\n\t}\n}\n')

    def heard(self, text):
        return npc_mods.heard_impacts(text, self.THEIRS, {'here_one', 'here_two', 'other_one', 'kept_one'}, lambda name: name.replace('.', '_').casefold())

    def test_only_a_lost_sound_takes_the_one_of_the_same_place(self):
        text, changes = self.heard(self.OURS)
        self.assertEqual(changes, [('Lost.One', 'Here.One')])
        self.assertEqual(text, self.OURS.replace('"F" "Lost.One" // skin', '"F" "Here.One" // skin'))

    def test_a_second_pass_changes_nothing(self):
        text, _ = self.heard(self.OURS)
        self.assertEqual(self.heard(text), (text, []))


class SoundProject(Folder):
    def test_only_a_longer_project_grows(self):
        old = self.write(self.top / 'old.mprj', project(['general', 'one_audio']))
        self.assertEqual(mod_banks.bank_names(old), ['general', 'one_audio'])
        for banks, body, result in ((['general', 'one_audio', 'two_audio'], b'body', True), (['general', 'two_audio'], b'body', False),
                                    (['general'], b'body', False), (['general', 'one_audio', 'two_audio'], b'BODY', False)):
            with self.subTest(banks=banks, body=body):
                self.assertEqual(mod_banks.grows(old, self.write(self.top / 'new.mprj', project(banks, body))), result)

    def test_the_project_before_a_bank(self):
        old = project(['general', 'one_audio', 'two_audio'])
        rows, = struct.unpack_from('<Q', old, mod_banks.ROWS)
        cut = self.write(self.top / 'cut.mprj', mod_banks._with_rows(old, rows, 1))
        self.assertEqual(mod_banks.bank_names(cut), ['general'])


class Leeching(Folder):
    def setUp(self):
        super().setUp()
        spec = importlib.util.spec_from_file_location('leeching_recipe', BUNDLED / 'tf2-leeching/recipe.py')
        self.recipe = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.recipe)

    def test_prompts_in_every_language(self):
        texts = self.game / 'platform' / self.recipe.TEXTS
        for language, text in (('english', 'Hold %use% to hack'), ('german', '%use% halten')):
            data = f'"lang"\n{{\n"Tokens"\n{{\n"{self.recipe.STOCK_TOKEN}" "{text}"\n}}\n}}\n'
            self.write(texts / f'base_{language}.txt', data.encode('utf-16'))
        self.recipe.prompts(self.game, self.mod)
        made = (self.mod / self.recipe.TEXTS / f'{self.recipe.PACK}_german.txt').read_bytes()
        self.assertEqual(made[:2], b'\xff\xfe')
        self.assertIn(f'"%use% %${self.recipe.ICON}% halten"', made.decode('utf-16'))
        (texts / 'base_english.txt').unlink()
        with self.assertRaisesRegex(ValueError, 'English'):
            self.recipe.prompts(self.game, self.top / 'other')


class Shipped(unittest.TestCase):
    def test_edits_are_ours_and_complete(self):
        for name in MODS:
            for path in (BUNDLED / name).glob('edits/scripts.json'):
                for script, edits in json.loads(path.read_text(encoding='utf-8')).items():
                    for edit in edits:
                        with self.subTest(mod=name, script=script, at=edit['at']):
                            re.compile(edit['at'])
                            self.assertIn(edit['do'], ('before', 'after', 'replace'))
                            if isinstance(edit['text'], str):
                                self.assertTrue((path.parent / edit['text']).is_file())

    def test_payload_holds_no_assets_of_a_game(self):
        ours = {'.gnut', '.nut', '.txt', '.rson', '.vdf', '.json'}
        for name in MODS:
            for path in (BUNDLED / name / 'payload').rglob('*'):
                if path.is_file():
                    with self.subTest(path=path.name):
                        self.assertIn(path.suffix, ours)
                        self.assertNotIn(b'\r', path.read_bytes())


class SharedLibraries(Folder):
    def plan(self, digest='a1', frame='packed', slide=False):
        core = dict(identity='models/a/core.mdl', role='library', source_sha256='c0', companions={}, dependencies=[])
        moves = dict(core, identity='models/a/moves.mdl', source_sha256=digest, dependencies=[{'identity': core['identity'], 'key': 'x'}])
        return SimpleNamespace(jobs=[core, moves, dict(core, identity='models/a/one.mdl', role='model')],
                               profile={'normal_tangent_profile': frame, 'adapt_slide': slide})

    def test_models_with_the_same_library_share_its_route(self):
        routes = converter._library_routes(self.plan())
        self.assertEqual(list(routes), ['models/a/core.mdl', 'models/a/moves.mdl'])
        self.assertEqual(routes, converter._library_routes(self.plan(frame='float32')))
        changed = converter._library_routes(self.plan(digest='a2'))
        self.assertEqual(routes['models/a/core.mdl'], changed['models/a/core.mdl'])
        self.assertNotEqual(routes['models/a/moves.mdl'], changed['models/a/moves.mdl'])
        self.assertNotEqual(routes, converter._library_routes(self.plan(slide=True)))

    def test_a_library_is_converted_once_in_a_port(self):
        plan = self.plan()
        routes = converter._library_routes(plan)
        for name, made in (('one', plan), ('two', plan), ('other', self.plan(digest='a2'))):
            proof = {'writer_fingerprint': converter.writer_fingerprint(), 'plan': vars(made), 'output_map': routes}
            self.write(self.top / name / 'assets/conversion.json', json.dumps(proof))
        jobs = [self.top / name for name in ('missing', 'other', 'one', 'two')]
        self.assertEqual(converter._converted_before(plan, jobs, routes), [self.top / 'one'])
        self.assertEqual(converter._converted_before(self.plan(slide=True), jobs, routes), [])

    def test_a_model_with_another_vertex_frame_shares_the_libraries(self):
        made, wanted = self.plan(frame='float32'), self.plan(frame='packed')
        routes = converter._library_routes(made)
        name = 'models/a/core.mdl'
        proof = {'schema': 1, 'target': 'Apex Season 3', 'writer_fingerprint': converter.writer_fingerprint(), 'plan': vars(made),
                 'output_map': routes, 'effective_options': made.profile, 'jobs': {name: {'outputs': {'a.rrig': {}}}}}
        self.write(self.top / 'one/assets/conversion.json', json.dumps(proof))
        self.assertEqual(converter._converted_before(wanted, [self.top / 'one'], routes), [self.top / 'one'])
        entry = {'outputs': {}, 'receipt': proof['jobs'][name], 'project_receipt': proof}
        # The proof has no files here: with another frame it gets as far as them, with other motion options it does not.
        with self.assertRaisesRegex(ValueError, 'cover exactly the recorded job outputs'):
            project_execution._admit_reuse(name, entry, wanted, routes, wanted.profile)
        with self.assertRaisesRegex(ValueError, 'target/profile differs'):
            project_execution._admit_reuse(name, entry, wanted, routes, wanted.profile | {'adapt_slide': True})


if __name__ == '__main__':
    unittest.main()

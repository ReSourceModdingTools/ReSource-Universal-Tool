"""The NPC mods that come with RUT: NPC types, script edits, model skins, sound project rows and hack prompts.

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
import model_skins  # noqa: E402
import npc_mods  # noqa: E402
import port_native_converter as converter  # noqa: E402
from resource_model import project_execution  # noqa: E402
import universal_mod_merge  # noqa: E402
import universal_worker  # noqa: E402,F401  (every module of RUT is on the path, as in the app)

BUNDLED = ROOT / 'modules/ReDeploy/bundled'
MODS = ('tf2-human-npcs', 'tf2-robot-npcs', 'tf2-turrets', 'tf2-spectre-racks', 'tf2-leeching',
        'tf2-pilot-health', 'tf2-damage-bloom', 'tf2-utility-wheel', 'tf2-utility-wheel-battery', 'tf2-melee', 'tf2-utility-wheel-melee')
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


class UtilityWheel(unittest.TestCase):
    folder = BUNDLED / 'tf2-utility-wheel'
    script = next(folder.rglob('sh_resource_utility_wheel.gnut')).read_text(encoding='utf-8')

    def test_functions_the_game_calls_are_global(self):
        called = set(re.findall(r'(UtilityWheel_\w+)\(', (self.folder / 'edits/scripts.json').read_text(encoding='utf-8')))
        self.assertTrue(called)
        self.assertLessEqual(called, set(re.findall(r'^global function (\w+)', self.script, re.M)))

    def test_only_pictures_of_the_loadout_are_listed(self):
        spec = importlib.util.spec_from_file_location('wheel_recipe', self.folder / 'recipe.py')
        recipe = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(recipe)
        text = recipe.icons({'rui/pilot_loadout/ordnance/frag': 'a/frag', 'rui/hud/other': 'a/other'})
        self.assertIn('images[ $"rui/pilot_loadout/ordnance/frag" ] <- $"a/frag"', text)
        self.assertNotIn('other', text)
        with self.assertRaises(ValueError):
            recipe.icons({})


class ModIds(unittest.TestCase):
    def test_the_game_accepts_every_id_and_finds_its_callbacks(self):
        """The SDK skips a mod whose ID has anything but letters, periods and underscores."""
        for settings in BUNDLED.glob('*/payload/mods/*/mod.vdf'):
            with self.subTest(settings.parent.name):
                name = re.search(r'^\s*"?id"?\s+"([^"]+)"', settings.read_text(encoding='utf-8'), re.M | re.I)[1]
                self.assertRegex(name, r'^[A-Za-z._]+$')
                scripts = ''.join(path.read_text(encoding='utf-8') for path in settings.parent.glob('scripts/vscripts/**/*nut'))
                for found in re.findall(r'^global function \w*CodeCallback_(\w+)_ModInit', scripts, re.M):
                    self.assertEqual(found, name.replace('.', '_'))


class Melee(unittest.TestCase):
    folder = BUNDLED / 'tf2-melee'

    def test_every_held_weapon_has_its_model_attack_and_damage_name(self):
        weapons = next(self.folder.rglob('scripts/weapons'))
        held = {path.stem: dict(re.findall(r'^\s*"([^"]+)"\s+"([^"]*)"', path.read_text(encoding='utf-8'), re.M)) for path in weapons.glob('mp_weapon_*.txt')}
        script = next(self.folder.rglob('sh_resource_tf2_melee.gnut')).read_text(encoding='utf-8')
        models = json.loads((self.folder / 'models.json').read_text(encoding='utf-8'))
        models = [row['name'] for row in models]
        names = (self.folder / 'edits/scripts.json').read_text(encoding='utf-8')
        self.assertEqual(len(held), 2)
        for name, keys in held.items():
            attack = keys['resource_melee_attack_weapon']
            self.assertIn(f'"{name}"', script)
            self.assertIn(keys['viewmodel'], models)
            self.assertTrue((weapons / f'{attack}.txt').is_file())
            self.assertIn(f'eDamageSourceId.{attack} ', names)

    def recipe(self):
        spec = importlib.util.spec_from_file_location('melee_recipe', self.folder / 'recipe.py')
        recipe = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(recipe)
        return recipe

    def test_a_widget_that_season_3_lacks_only_has_a_display(self):
        path = BUNDLED / 'tf2-hud/hud_scripts.py'
        spec = importlib.util.spec_from_file_location('tf2_hud_scripts', path)
        hud = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(hud)
        widgets = {'both': ['new_both'], 'dropped': ['new_dropped']}
        args = widgets, {name: {} for name in widgets}, {name: (1, 1) for name in widgets}, []
        body = hud.contracts(*args, {'ui/both.rpak'}).split('bool function HasOriginal(')[1].split('\n}')[0]
        self.assertIn('case $"ui/dropped.rpak":', body)
        self.assertNotIn('ui/both.rpak', body)
        self.assertNotIn('switch', hud.contracts(*args, {'ui/both.rpak', 'ui/dropped.rpak'}).split('bool function HasOriginal(')[1].split('\n}')[0])

    def test_the_damage_bloom_joins_the_hud_layout_once(self):
        path = BUNDLED / 'tf2-damage-bloom/recipe.py'
        spec = importlib.util.spec_from_file_location('tf2_damage_bloom_recipe', path)
        recipe = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(recipe)
        theirs = 'Hud\n{\n\tone\n\t{\n\t\timage\ta/one\n\t}\n\n\tTwo\n\t{\n\t\timage\ta/two\n\t}\n}\n'
        entries = {name: recipe.element(theirs, name) for name in ('ONE', 'Two')}
        ours = 'Hud\r\n{\r\n\tScreen\r\n\t{\r\n\t}\r\n}'
        made = recipe.with_elements(ours, entries)
        self.assertEqual(made, 'Hud\r\n{\r\n\tScreen\r\n\t{\r\n\t}\r\n\r\n\tone\r\n\t{\r\n\t\timage\ta/one\r\n\t}'
                               '\r\n\r\n\tTwo\r\n\t{\r\n\t\timage\ta/two\r\n\t}\r\n}')
        self.assertEqual(recipe.with_elements(made, entries), made)
        with self.assertRaisesRegex(ValueError, 'has no three'):
            recipe.element(theirs, 'three')

    def test_a_blade_that_points_the_other_way_is_turned(self):
        recipe = self.recipe()

        def model(blade):
            # a root bone, and a weapon bone at 1, 10, 2 that carries a blade along y, wide on z
            size = recipe.BONE_BYTES
            studio = bytearray(0x200 + 2 * size)
            struct.pack_into('<2i', studio, recipe.BONES, 2, 0x200)
            for bone, (name, parent, at) in enumerate(((b'root', -1, (0, 0, 0)), (b'weapon_bone', 0, (1, 10, 2)))):
                row, text = 0x200 + bone * size, len(studio)
                studio += name + b'\0'
                struct.pack_into('<2i', studio, row, text - row, parent)
                struct.pack_into('<12f', studio, row + 84, 1, 0, 0, -at[0], 0, 1, 0, -at[1], 0, 0, 1, -at[2])
            table = len(studio)
            struct.pack_into('<i', studio, recipe.LINEAR_BONES, table)
            studio += struct.pack('<7i', 2, 0, 0, 0, 0, 0, 28) + studio[0x200 + 84:0x200 + 132] + studio[0x200 + size + 84:0x200 + size + 132]
            rows = [(1.1, 10 + blade, 2.0), (0.9, 10 - blade / 4, 1.0), (1.0, 10.0, 3.0)]
            mesh = bytearray(200)
            mesh[:4] = b'0tVG'
            for at, value in ((32, 80), (40, 1), (64, 152)):
                struct.pack_into('<q', mesh, at, value)
            struct.pack_into('<Q3I', mesh, 80, 1, 0, 12, 3)
            struct.pack_into('<9f', mesh, 152, *(value for row in rows for value in row))
            return bytes(studio), bytes(mesh), table + 28

        (ours, mesh, table), (theirs, other, _) = model(-9.0), model(11.0)
        self.assertEqual(recipe.turned(theirs, other, theirs, other), theirs)
        new = recipe.turned(ours, mesh, theirs, other)
        _, m = recipe.matrix(new, 1)
        self.assertEqual(new[table + 48:table + 96], struct.pack('<12f', *m))
        self.assertEqual(recipe.matrix(new, 0), recipe.matrix(ours, 0))
        tip = recipe.points(mesh)[0]
        for got, want in zip((sum(m[4 * row + axis] * tip[axis] for axis in range(3)) + m[4 * row + 3] for row in range(3)), (-0.1, 9.0, 0.0)):
            self.assertAlmostEqual(got, want, 4)

    def test_a_renamed_model_is_complete(self):
        recipe = self.recipe()
        studio = bytearray(0x100)
        studio[:8] = b'IDST\x36\0\0\0'
        struct.pack_into('<I', studio, recipe.LENGTH, len(studio))
        new = recipe.named(bytes(studio), 'mdl/a/b.rmdl')
        at = struct.unpack_from('<I', new, recipe.NAME)[0]
        self.assertEqual(new[at:new.index(0, at)], b'mdl/a/b.rmdl')
        self.assertEqual(struct.unpack_from('<I', new, recipe.LENGTH)[0], len(new))
        with self.assertRaises(ValueError):
            recipe.named(bytes(studio[:-4]), 'mdl/a/b.rmdl')


class Skins(unittest.TestCase):
    def studio(self, guid=2):
        head = bytearray(0x100)
        head[:8] = b'IDST\x36\0\0\0'
        table = len(head)
        rows = table + 24
        body = struct.pack('<iQ', rows - table, 1) + struct.pack('<iQ', rows + 2 - table - 12, guid) + b'a\0b\0'
        types, skins = rows + 4, rows + 8
        body += b'\1\2\0\0' + struct.pack('<2H', 0, 1)
        struct.pack_into('<III', head, model_skins.TYPES, types, 2, table)
        struct.pack_into('<III', head, model_skins.SKINS, 2, 1, skins)
        studio = head + body
        struct.pack_into('<I', studio, model_skins.LENGTH, len(studio))
        return bytes(studio)

    def test_converted_files_stay_as_they_are(self):
        """The project records them: a merge refuses a changed one as stale."""
        from resource_model.identity import asset_guid

        entry = 'material/b.rpak'
        with tempfile.TemporaryDirectory() as folder:
            port = Path(folder) / 'port'
            files = {
                'assets/mdl/x.rmdl': self.studio(asset_guid(entry)), 'assets/material/b.json': b'{}', 'assets/material/b.uber': b'u',
                'job_1/assets/material/b.json': b'{}',
                'job_1/material-conversion.json': b'{"proxy_parameters": {"layers": [{}]}, "frame_atlas": 1, "secondary_frame_atlas": 2}',
                'build.json': json.dumps({'assetsDir': str(port / 'assets'), 'files': [{'_type': 'mdl_', '_path': 'mdl/x.rmdl'}, {'_type': 'matl', '_path': entry}]}).encode(),
            }
            for name, data in files.items():
                (port / name).parent.mkdir(parents=True, exist_ok=True)
                (port / name).write_bytes(data)
            (Path(folder) / 'other.json').write_text('{"assetsDir": "", "files": []}')
            plan = Path(folder) / 'skins.json'
            plan.write_text(json.dumps({'model': 'x.mdl', 'material': 'b', 'skins': [None, {'name': 'pink', 'tint': [1, 0, 1], 'alpha': 1.0}]}))
            with mock.patch('port_vmt_proxies.write_wrapper', return_value=Path('0x1.msw')):
                first, changed = model_skins.add_skins([Path(folder) / 'other.json', port / 'build.json'], plan)
            self.assertEqual({p.relative_to(port).as_posix(): p.read_bytes() for p in port.rglob('*') if p.is_file()}, files)
            build = json.loads(changed.read_text())
            studio = (Path(build['assetsDir']) / 'mdl/x.rmdl').read_bytes()
        self.assertEqual(first.name, 'other.json')
        self.assertEqual([name for name, _ in model_skins.textures(studio)], ['a', 'b', 'b_pink'])
        self.assertIn({'_type': 'matl', '_path': 'material/b_pink.rpak'}, build['files'])

    def test_skins_are_added_and_old_data_stays(self):
        studio = self.studio()
        new = model_skins.with_skins(studio, 1, [('b', 2), ('b_pink', 3), ('b', 2)])
        self.assertEqual(model_skins.textures(new), [('a', 1), ('b', 2), ('b_pink', 3)])
        width, count, at = struct.unpack_from('<III', new, model_skins.SKINS)
        self.assertEqual(struct.unpack_from(f'<{width * count}H', new, at), (0, 1, 0, 2, 0, 1))
        types, = struct.unpack_from('<I', new, model_skins.TYPES)
        self.assertEqual(new[types:types + 3], b'\1\2\2')
        self.assertEqual(new[0x100:len(studio)], bytes(studio[0x100:]))
        with self.assertRaisesRegex(ValueError, 'already has 3'):
            model_skins.with_skins(new, 1, [('b', 2)])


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

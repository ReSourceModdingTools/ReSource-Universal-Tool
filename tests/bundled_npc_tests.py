"""The NPC mods that come with RUT: NPC types, script edits, weak spots, sound project rows and hack prompts.

Usage: python tests/bundled_npc_tests.py
"""

from pathlib import Path
from types import SimpleNamespace
import importlib.util
from collections import Counter
import json
import re
import shutil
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

BUNDLED = ROOT / 'mods'
MODS = ('tf2-human-npcs', 'tf2-robot-npcs', 'tf2-turrets', 'tf2-spectre-racks', 'tf2-leeching',
        'tf2-pilot-health', 'tf2-utility-wheel', 'tf2-utility-wheel-battery', 'tf2-melee', 'tf2-utility-wheel-melee')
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

    def test_types_name_the_widgets_of_the_installed_hud(self):
        for made, want in (({'ui/plate': 'ui/plate_made'}, 'ui/plate_made'), ({}, 'ui/plate')):
            self.write(self.own / 'npc_a.txt', 'npc_a\n{\n\tui_targetinfo "ui/plate"\n\ticon "ui/other"\n}\n')
            with mock.patch('rui_hud.settings_names', lambda game: made):
                npc_mods.add_types(self.game, self.mod)
            self.assertEqual((self.own / 'npc_a.txt').read_text(), f'npc_a\n{{\n\tui_targetinfo "{want}"\n\ticon "ui/other"\n}}\n')

    def test_a_copy_of_a_type_gets_a_source_model(self):
        rows = {name: {'name': name + '_copy', 'model': 'models/b/three.mdl'} for name in ('npc_one', 'npc_gone')}
        self.assertEqual(npc_mods.variants(self.game, self.mod, rows), ['npc_one_copy'])
        self.assertEqual((self.own / 'npc_one_copy.txt').read_text(),
                         TYPE.replace('npc_one', 'npc_one_copy').replace('models/a/one.rmdl', '@models/b/three.mdl@'))

    def test_a_brought_type_brings_the_weapon_that_scripts_give_it(self):
        source = {'scripts/aisettings/npc_big.txt': 'npc_big\n{\n\tAdditionalScriptWeapon "mp_weapon_thrower"\n}\n',
                  'scripts/weapons/mp_weapon_thrower.txt': 'WeaponData\n{\n\t"viewmodel" "models/a/has.mdl"\n\t"projectilemodel" "models/A/Lacks.mdl"\n'
                  '\t"hud_icon" "ui/thrower"\n\t"menu_icon" "ui/thrower"\n}\n'}
        weapon = self.mod / 'scripts/weapons/mp_weapon_thrower.txt'
        self.write(self.mod / 'mod.vdf', '"Mod"\n{\n\t"id" "One"\n}\n')
        for there in (False, True):
            npc_mods.BASE_TYPES.clear(), npc_mods.BASE_WEAPONS.clear()
            self.write(self.own / 'npc_mine.txt', '#base "npc_big.txt"\nnpc_mine\n{\n}\n')
            if there:  # a game that has the weapon keeps its own
                weapon.unlink(), (self.own / 'npc_big.txt').unlink()
                self.write(self.game / 'platform/scripts/weapons/mp_weapon_thrower.txt', 'WeaponData\n{\n}\n')
            with mock.patch.object(npc_mods, '_game_lacks', lambda game, names: {n for n in names if 'lacks' in n}):
                npc_mods.base_types(self.game, self.mod, source.get)
            self.assertEqual(weapon.is_file(), not there)
            if not there:
                text = weapon.read_text()
                self.assertIn('"mdl/a/has.rmdl"', text)
                self.assertIn('"@models/a/lacks.mdl@"', text)
                self.assertNotIn('_icon', text)
                self.assertEqual(npc_mods.precache_types(self.game, self.mod)[1], ['mp_weapon_thrower'])
                shutil.rmtree(self.mod / npc_mods.SCRIPTS)

    def test_edit_types(self):
        edits = self.write(self.top / 'e.json', json.dumps({'npc_one.txt': [{'key': 'health', 'value': '50', 'when': '[$mp]'}]}))
        npc_mods.edit_types(self.game, self.mod, edits)
        self.assertEqual((self.own / 'npc_one.txt').read_text(), TYPE.replace('"20"', '"50"'))
        edits.write_text(json.dumps({'npc_one.txt': [{'key': 'NoSuchKey', 'value': '1'}]}))
        with self.assertRaisesRegex(ValueError, '0 rows'):
            npc_mods.edit_types(self.game, self.mod, edits)

    def test_a_model_of_another_installed_mod_stays_with_its_types(self):
        """2 mods with their own version of 1 model are variants: the later one does not take the types of the first."""
        import universal_tf2port as tf2port

        asked = []

        def installed(tools, game, without=()):
            asked.append(list(without))
            return {tf2port.name_guid('models/a/one.rmdl')}, []

        self.enterContext(mock.patch.object(tf2port, 'Tools'))
        self.enterContext(mock.patch.object(tf2port, 'installed_guids', installed))
        edits = self.write(self.top / 'e.json', json.dumps({'npc_one.txt': [
            {'key': 'DefaultModelName', 'value': '@models/b/two.mdl@'}, {'key': 'Health', 'value': '50', 'when': '[$mp]'}]}))
        npc_mods.edit_types(self.game, self.mod, edits)
        self.assertEqual((self.own / 'npc_one.txt').read_text(), TYPE.replace('"20"', '"50"'))
        self.assertEqual(npc_mods.route_settings(self.game, self.mod, {'models/a/one.mdl': 'mdl/ports/one.rmdl'}), [])
        self.assertEqual(asked, [['Mod'], ['Mod']])

    def test_a_type_gets_the_behavior_its_source_game_made_it_for(self):
        behaviors = f"platform/{ai_data.BEHAVIOR['folder']}"
        own = self.mod / 'overrides' / ai_data.BEHAVIOR['folder']
        rest = 'Selector Combat\n\tSelectSchedule_ChaseEnemy\nSelector_End\n'
        whole = ('Selector Common\n\tSelectSchedule_LayeredBehavior\nSelector_End\n'
                 'Selector Combat\n\tCAI_Combatant::SelectSchedule_ShootingCover\n\tSelectSchedule_ChaseEnemy health < 0.5\n'
                 '\tSelectSchedule_NoSuchRule\nSelector_End\nSelector NoSuchState\n\tSelectSchedule_Idle\nSelector_End\n')
        self.write(self.game / behaviors / 'behaviors.txt', 'behavior_one\nbehavior_two\n')
        self.write(self.game / behaviors / 'behavior_one.txt', rest)
        self.write(self.game / behaviors / 'behavior_two.txt', whole.replace('CAI_Combatant::', '') + '// its own\n')
        for name in ('one', 'two', 'three'):
            self.write(self.game / self.settings / f'npc_{name}.txt', f'npc_{name}\n{{\n\tBehaviorSelector\t"behavior_{name}"\n}}\n')
        source = {f"{ai_data.BEHAVIOR['folder']}/behavior_{name}.txt": whole.replace('\n', '\r\n') for name in ('one', 'two')}
        said = []
        done = npc_mods.source_behaviors(self.game, self.mod, ['npc_one.txt', 'npc_two.txt', 'npc_three.txt'], source.get, said.append)
        self.assertEqual(done, ['behavior_one'])  # 2 has every rule already, the source game has no 3
        text = (own / 'behavior_one.txt').read_text()
        self.assertIn('\tSelectSchedule_LayeredBehavior\n', text)
        self.assertIn('\tSelectSchedule_ShootingCover\n', text)  # as this game writes it
        self.assertIn('\tSelectSchedule_ChaseEnemy health < 0.5\n', text)
        self.assertIn('\t//SelectSchedule_NoSuchRule\n', text)
        self.assertIn('//Selector NoSuchState\n\t//SelectSchedule_Idle\n//Selector_End\n', text)
        self.assertNotIn('\r', text)
        self.assertEqual(ai_data.selector_rules(ai_data.LineText.read(own / 'behavior_one.txt', ai_data.COMMENT))[1], [])
        self.assertEqual(len(said), 1)
        self.assertRegex(said[0], 'behavior_one.txt.*SelectSchedule_NoSuchRule.*NoSuchState|behavior_one.txt.*NoSuchState.*SelectSchedule_NoSuchRule')
        self.assertFalse((own / 'behaviors.txt').exists())  # the game lists it already
        self.assertEqual(npc_mods.source_behaviors(self.game, self.mod, ['npc_one.txt'], source.get), [])  # nothing left to do

    def test_a_mod_gives_a_behavior_to_the_types_that_only_it_brings(self):
        self.write(self.own / 'npc_new.txt', 'npc_new\n{\n\tBehaviorSelector\t"behavior_new"\n}\n')
        self.write(self.own / 'npc_based.txt', '#base "npc_new.txt"\nnpc_based\n{\n\tHealth\t"5"\n}\n')
        self.assertEqual(npc_mods.types_with_behavior(self.mod), ['npc_new.txt'])

    def test_the_types_that_get_a_behavior_of_the_source_game_are_of_the_game_or_of_the_mod(self):
        brought = {path.name for path in (rut_paths.MODS).glob('*/payload/**/aisettings/npc_*.txt')}
        listed = json.loads((rut_paths.MODS / 'tf2-robot-behavior/edits/types.json').read_text(encoding='utf-8'))
        self.assertFalse(brought & set(listed), 'a type that another mod brings is not there yet in an empty game')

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

    def test_an_addition_brings_only_the_types_of_new_models_under_new_names(self):
        import universal_tf2port as tf2port

        self.write(self.mod / 'mod.vdf', '"Mod"\n{\n\t"id"\t\t"Soldiers"\n\t"name"\t\t"Soldiers of old"\n}\n')
        self.write(self.mod / 'scripts/vscripts/a.gnut', 'the installed mod has this\n')
        body = '#base "npc_one.txt"\n\n%s\n{\n\tDefaultModelName "@models/%s.mdl@"\n\tDefaultModelName_IMC "@models/old.mdl@"\n}\n'
        for name, model in (('npc_new', 'new'), ('npc_old', 'old')):
            self.write(self.own / f'{name}.txt', body % (name, model))
        self.write(self.game / self.settings / 'npc_new.txt', TYPE)
        packed = []

        def port_models(names, folder, pack, *, addition, **_):
            packed.append(pack)
            self.write(Path(folder) / 'paks/Win64' / f'{pack}.rpak', '')
            addition.routes['models/old.mdl'] = 'mdl/old.rmdl'
            return {'models/new.mdl': 'mdl/new.rmdl'}

        job = SimpleNamespace(game=self.game, work=self.top / 'work', sources={'one': self.top}, report=lambda text: None,
                              addition='MoreSoldiers', own_name=lambda name: name + '_more')
        with mock.patch.multiple(tf2port, Tools=mock.DEFAULT, Source=mock.DEFAULT, port_models=port_models,
                                 installed_assets=lambda *_: ({}, [])), mock.patch.object(npc_mods, '_effects', lambda *_: None):
            npc_mods.port(job, self.mod, 'pack')
        self.assertEqual(packed, ['pack_more'])
        self.assertEqual(sorted(p.name for p in self.own.iterdir()), ['classes.txt', 'npc_new_2.txt'])
        self.assertEqual((self.own / 'npc_new_2.txt').read_text(),
                         (body % ('npc_new_2', 'new')).replace('@models/new.mdl@', 'mdl/new.rmdl').replace('@models/old.mdl@', 'mdl/old.rmdl'))
        self.assertIn('npc_new_2.txt', ai_data.index_names([self.mod / 'overrides']))
        self.assertFalse((self.mod / 'scripts/vscripts/a.gnut').exists())
        settings = (self.mod / 'mod.vdf').read_text()
        self.assertIn('"MoreSoldiers"', settings)
        self.assertIn('"Soldiers of old, more variants"', settings)


class PortSteps(Folder):
    """What every NPC mod does to its models between the conversion and the pak."""

    def ported(self, routes_of_source, routes_of_other=None):
        import universal_tf2port as tf2port
        from weapons import sequence_effects, source_files

        made, calls = [], {}

        class Effects:
            def __init__(self, models, files, **options):
                made.append((models, options))

            def link(self, manifests):
                return [m + '+effects' for m in manifests]

            def paks(self, routes):
                return ['effects.rpak']

        def port_models(names, folder, pack, **options):
            calls.update(options, names=names)
            return {name: 'mdl/' + name for name in names}

        files = lambda tools, source, work: SimpleNamespace(names=source.routes)  # noqa: E731
        own, other = SimpleNamespace(routes=routes_of_source), routes_of_other and SimpleNamespace(routes=routes_of_other)
        job = SimpleNamespace(game=self.game, work=self.top / 'work', sources={'one': self.top}, report=lambda text: None,
                              addition=None, own_name=lambda name: name)
        self.write(self.mod / 'scripts/vscripts/a.gnut', '$"@models/a.mdl@"\n')
        with mock.patch.multiple(tf2port, Tools=mock.DEFAULT, Source=lambda *_: own, port_models=port_models), \
                mock.patch.object(sequence_effects, 'SequenceEffects', Effects), mock.patch.object(source_files, 'SourceFiles', files):
            npc_mods.port(job, self.mod, 'pack', change=lambda manifests: [m + '+first' for m in manifests], particles=other)
        return made, calls, own, other

    def test_the_sequences_start_converted_effects_and_only_a_client_loads_them(self):
        made, calls, own, _ = self.ported({'particles/a.pcf': 0})
        ((models, options),) = made
        self.assertEqual((models, options['source'], options['name']), (['models/a.mdl'], own, 'pack'))
        self.assertEqual(calls['change'](['m']), ['m+first+effects'])
        self.assertEqual(calls['drawn']({}), ['effects.rpak'])

    def test_a_game_without_effects_takes_those_of_the_other_one(self):
        made, _, own, other = self.ported({'models/a.mdl': 0}, {'particles/a.pcf': 0})
        self.assertEqual((made[0][1]['source'], made[0][1]['animated']), (other, own))
        made, calls, *_ = self.ported({'models/a.mdl': 0})
        self.assertEqual((made, calls['drawn'], calls['change'](['m'])), ([], None, ['m+first']))

    def test_what_is_installed_is_left_out_by_id(self):
        import universal_tf2port as tf2port

        profile, sha = tf2port.load_profile(), 'ab' * 32
        route = next(r for n in range(4, 17) if tf2port.ported_routes(profile, [r := f'mdl/ports/one_{sha[:n]}/one.rmdl'], 'models/one.mdl', sha))
        units = [{'name': n, 'source': n, 'sha256': h} for n, h in (('models/one.mdl', sha), ('models/two.mdl', sha), ('models/a/one.mdl', 'cd' * 32))]
        assets = {tf2port.name_guid(route): {'type': 'mdl_', 'name': route}}
        with mock.patch.object(tf2port, 'installed_assets', lambda *_: (assets, [])):
            there = tf2port.Installed(None, None, 'Own')
        self.assertEqual([u['name'] for u in there.new_units(profile, units)], ['models/two.mdl', 'models/a/one.mdl'])
        self.assertEqual(there.routes, {'models/one.mdl': route})
        files = [{'_type': 'mdl_', '_path': name} for name in (route, 'mdl/ports/two.rmdl')]
        manifest = self.write(self.top / 'm.json', json.dumps({'files': files}))
        old = self.write(self.top / 'o.json', json.dumps({'files': files[:1]}))
        said = []
        change = there.leaves_out(said.append)
        (new,) = change([manifest, old])
        self.assertEqual((said, change.reads()), (['1 assets come from the installed mods'], list(assets)))
        self.assertEqual(json.loads(new.read_text())['files'], files[1:])
        self.assertEqual(json.loads(manifest.read_text())['files'], files)


class PluginWeapons(unittest.TestCase):
    def test_no_weapon_of_a_plugin_copies_the_route_of_a_ported_model(self):
        # A route holds a hash and is made by the port. A copy goes stale, and the mod that has the model names it anyway.
        files = list((ROOT / 'plugins').rglob('scripts/weapons/*.txt'))
        self.assertTrue(files)
        self.assertEqual([p.name for p in files if 'mdl/ports/' in p.read_text(encoding='utf-8')], [])


class Scripts(unittest.TestCase):
    def test_an_edit_is_done_only_when_all_of_it_is_there(self):
        text = '#if SERVER\n#endif\nvoid function A()\n{\n\tfirst()\n\n\told()\n}'
        for edit, want in (({'do': 'before', 'in': '', 'at': '^void function A', 'text': ['#if SERVER', 'void function B()', '{', '}', '#endif']}, 'function B()'),
                           ({'do': 'replace', 'in': 'A', 'at': r'^old\(', 'text': ['\tfirst()', '\tnew()']}, 'first()\n\tnew()')):
            new = npc_mods.edit_script(text, [edit])
            self.assertIn(want, new)
            there = []
            self.assertEqual(npc_mods.edit_script(new, [edit], there=there), new)
            self.assertEqual(len(there), 1)  # a change that is there already is told
        gone = npc_mods.edit_script(text, [{'do': 'replace', 'in': 'A', 'at': r'^old\(', 'text': []}])
        self.assertNotIn('old()', gone)

    def test_our_names_go_into_code_that_a_game_has_live(self):
        edit = {'in': 'F', 'at': '^if \\( !Has\\(', 'do': 'uncomment', 'to': 'return$', 'words': {'Has( PAS_X )': 'Own( "x" )'}}
        made = 'void function F()\n{\n\tif ( !Own( "x" ) )\n\t\treturn\n}\n'
        for mark in ('//', ''):
            script = f'void function F()\n{{\n\t{mark}if ( !Has( PAS_X ) )\n\t{mark}\treturn\n}}\n'
            self.assertEqual(npc_mods.edit_script(script, [edit], ROOT), made)
        self.assertEqual(npc_mods.edit_script(made, [edit], ROOT), made)

    def test_a_changed_function_that_only_comments_call_is_named(self):
        with tempfile.TemporaryDirectory() as temporary:
            game, mod = Path(temporary, 'game'), Path(temporary, 'mod')
            for root, name, text in ((game / 'platform', 'a.gnut', 'void function Used()\n{\n}\nvoid function Dead()\n{\n}\nvoid function None()\n{\n}\n'),
                                     (game / 'platform', 'b.gnut', 'void function B()\n{\n\tUsed() // Used()\n\t// Dead()\n}\n')):
                path = root / npc_mods.SCRIPTS / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(text, encoding='utf-8', newline='\n')
            self.assertEqual(npc_mods.switched_off(game, mod, ['Used', 'Dead', 'None']), {'Dead': ['b.gnut']})
            path = mod / 'overrides' / npc_mods.SCRIPTS / 'b.gnut'
            path.parent.mkdir(parents=True)
            path.write_text('void function B()\n{\n\tDead()\n}\n', encoding='utf-8', newline='\n')
            self.assertEqual(npc_mods.switched_off(game, mod, ['Dead']), {})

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


class UtilityWheel(unittest.TestCase):
    folder = BUNDLED / 'tf2-utility-wheel'
    script = next(folder.rglob('sh_resource_utility_wheel.gnut')).read_text(encoding='utf-8')

    def test_functions_the_game_calls_are_global(self):
        called = set(re.findall(r'(UtilityWheel_\w+)\(', (self.folder / 'edits/scripts.json').read_text(encoding='utf-8')))
        self.assertTrue(called)
        self.assertLessEqual(called, set(re.findall(r'^global function (\w+)', self.script, re.M)))

    def test_every_converted_picture_is_listed(self):
        spec = importlib.util.spec_from_file_location('wheel_recipe', self.folder / 'recipe.py')
        recipe = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(recipe)
        text = recipe.icons({'rui/pilot_loadout/ordnance/frag': 'a/frag', 'rui/hud/other': 'a/other'})
        self.assertIn('images[ $"rui/pilot_loadout/ordnance/frag" ] <- $"a/frag"', text)
        self.assertIn('images[ $"rui/hud/other" ] <- $"a/other"', text)  # the Kunai shows the stock melee picture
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


class Looks(unittest.TestCase):
    def test_the_profile_and_the_recolor_rules_name_the_same_skins(self):
        """A name the model does not have would silently leave the original skin."""
        profile = ROOT / 'plugins/npc_intellect/profile/outfit.json'
        text = re.sub(r'(?m)^\s*//.*$', '', profile.read_text(encoding='utf-8'))
        rules = [json.loads(p.read_text(encoding='utf-8')) for p in (ROOT / 'modules/RePort/porting/recolor_rules').glob('*.json')]
        looks = {Path(m).stem: [v.get('skin', k) for k, v in r['variants'].items()] for r in rules for m in r['models']}
        rows = json.loads(text)['skins']
        self.assertTrue(rows)
        for row in rows:
            names = [name for name in row['shares'] if name]
            routes = [*row.get('swap', {}).values(), *(m for m in row['models'] if m.endswith('.rmdl'))]
            self.assertTrue(routes)
            for stem in {Path(route).stem for route in routes} & looks.keys():
                self.assertEqual(names, looks[stem], stem)
        for body in json.loads(text)['bodies']:  # a skin that says who its man is
            of = body.get('models') or [Path(m).stem for m in body.get('joins', {}).get('models', [])]  # without models it is only a look
            named = [names for stem, names in looks.items() if any(part in stem for part in of)]
            for skin in body.get('skins', []):
                self.assertTrue(any(skin in names for names in named), skin)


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
    def test_the_prompt_is_the_one_of_the_game(self):
        spec = importlib.util.spec_from_file_location('leeching_recipe', BUNDLED / 'tf2-leeching/recipe.py')
        recipe = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(recipe)
        output = self.top / 'output'
        shutil.copytree(BUNDLED / 'tf2-leeching/payload', output)
        with mock.patch.object(recipe.npc_mods, 'edit_scripts'):
            recipe.build(SimpleNamespace(game=self.game, output=output))
        script, = output.rglob('sv_resource_spectre_leeching.gnut')
        prompts = re.search(r'SetUsePrompts\((.*)\)', script.read_text(encoding='utf-8'))[1]
        self.assertEqual(set(re.findall(r'"(.*?)"', prompts)), {'#DEFAULT_HACK_HOLD_PROMPT'})
        self.assertFalse([p for p in output.rglob('*') if p.suffix in ('.txt', '.rpak')])
        self.assertNotIn('LocalizationFiles', (output / recipe.FOLDER / 'mod.vdf').read_text(encoding='utf-8'))


class Shipped(unittest.TestCase):
    PLACE = {'before', 'after', 'replace', 'uncomment', 'comment', 'has', 'lacks'}  # kinds that name a line of the script
    TEXT = {'before', 'after', 'replace', 'bring'}  # kinds with text of ours or of the source game
    FUNCTION = {'revive', 'live'}  # kinds for a whole function
    ALONE = {'bring', 'season'}

    @classmethod
    def plain(cls, edits):
        """Every edit, also those of each choice of "or" and those that come with a script that is brought."""
        for edit in edits:
            if 'or' in edit:
                yield from ((None, edit) if len(edit) > 1 or len(edit['or']) < 2 or not all(edit['or']) else row for form in edit['or'] for row in cls.plain(form))
                continue
            yield None, edit
            for script, more in edit.get('also', {}).items():
                yield from ((found or script, row) for found, row in cls.plain(more))

    def test_edits_are_ours_and_complete(self):
        mods = Counter()
        for path in sorted(BUNDLED.glob('*/edits/*.json')):
            held = json.loads(path.read_text(encoding='utf-8'))
            # The other files of this folder hold word edits of a script of the source game or the settings of a weapon.
            lines = [key.endswith('nut') and isinstance(rows, list) for key, rows in held.items()] if isinstance(held, dict) else []
            if not any(lines):
                continue
            self.assertTrue(all(lines), f'{path} mixes 2 kinds of edits')
            for script, edits in held.items():
                for other, edit in self.plain(edits):
                    mods[path.parent.parent.name] += 1
                    with self.subTest(mod=path.parent.parent.name, file=path.name, script=other or script, edit=str(edit)[:120]):
                        kind = edit['do']
                        self.assertIn(kind, self.PLACE | self.FUNCTION | self.ALONE)
                        if kind in self.FUNCTION:
                            self.assertTrue(edit['in'])
                        if kind in self.PLACE:
                            self.assertTrue(edit['at'])
                        for key in ('at', 'to', 'done'):
                            re.compile(edit.get(key, ''))
                        if kind == 'bring':   # text of ours, or 1 script of the source game
                            self.assertNotEqual('text' in edit, 'source' in edit)
                        else:
                            self.assertEqual('text' in edit, kind in self.TEXT)
                        if isinstance(edit.get('text'), str):
                            self.assertTrue((path.parent / edit['text']).is_file())
        self.assertLessEqual({'hud-elements', 'tf2-titan-weapons', 'titan-systems'} | {name for name in MODS if (BUNDLED / name / 'edits/scripts.json').is_file()}, mods.keys())

    def test_every_mod_with_npc_types_adds_them_to_the_class_list(self):
        # The engine reads only the files the class list imports: a type that is not in it is an invalid setting in a script.
        found = 0
        for recipe in sorted(BUNDLED.glob('*/recipe.py')):
            names = [p.as_posix() for p in (recipe.parent / 'payload').rglob('*.txt')]
            for path in recipe.parent.glob('edits/*.json'):
                names += json.loads(path.read_text(encoding='utf-8'))
            if any(ai_data.SETTINGS['folder'] + '/' in name for name in names):
                found += 1
                with self.subTest(mod=recipe.parent.name):
                    self.assertIn('npc_mods.add_types(', recipe.read_text(encoding='utf-8'))
        self.assertGreater(found, 1)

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
        core = dict(identity='models/a/core.mdl', role='library', source=str(self.top / 'models/a/core.mdl'), source_sha256='c0', companions={}, dependencies=[])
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


class HookListTests(unittest.TestCase):
    """NPC Intellect refuses a detour that hooks.json does not list for the module, or that 2 modules ask for."""

    PLUGIN = ROOT / 'plugins/npc_intellect'
    COMMENT = re.compile(r'("(?:\\.|[^"\\])*")|//[^\n]*')
    CALL = re.compile(r'\bsubscribe\(\s*(?:"(\w+)"|(\w+))')
    # A module may wrap subscribe: a function whose site parameter goes on to it.
    WRAPPER = re.compile(r'\bvoid (\w+)\([^)]*\bconst char\* site\b[^)]*\)\s*\{[^}]*\bsubscribe\(site\b')

    def asked(self, path):
        text = self.COMMENT.sub(lambda found: found[1] or '', path.read_text(encoding='utf-8'))
        constants = dict(re.findall(r'\bchar (\w+)\[\]\s*=\s*"(\w+)"', text))
        sites = set()
        for literal, name in self.CALL.findall(text):
            if literal or name != 'site':
                sites.add(literal or constants[name])
        for wrapper in self.WRAPPER.findall(text):
            sites.update(re.findall(rf'\b{wrapper}\((?:\w+,\s*)?"(\w+)"', text))
        return sites

    def test_every_detour_is_listed_for_its_module(self):
        listed = {row['name']: row.get('hooks', []) for row in json.loads(self.COMMENT.sub(
            lambda found: found[1] or '', (self.PLUGIN / 'profile/hooks.json').read_text(encoding='utf-8')))['modules']}
        owners = {}
        for path in sorted(self.PLUGIN.rglob('*.cpp')):
            if path.parent.name == 'core':
                continue
            module = path.stem.removesuffix('_module')
            if module not in listed:
                module = path.parent.name
            for site in self.asked(path):
                with self.subTest(module=module, site=site):
                    self.assertIn(site, listed.get(module, []))
                    self.assertEqual(owners.setdefault(site, module), module)
        self.assertGreater(len(owners), 0)


class EnergyWall(unittest.TestCase):
    def test_a_soldier_gets_the_energy_wall_by_his_settings(self):
        folder = BUNDLED / 'tf2-human-npcs/payload/mods/TFIMCRifleGrunt'
        script = (folder / 'scripts/vscripts/ai/tf2_human_npcs.gnut').read_text(encoding='utf-8')
        key = re.search(r'ENERGY_WALL_KEY = "(\w+)"', script)[1]
        settings = folder / 'overrides/scripts/aisettings'
        having = [p.stem for p in settings.glob('*.txt') if key in p.read_text(encoding='utf-8')]
        self.assertEqual(having, ['npc_soldier_tf2_shield_captain'])
        self.assertNotIn(having[0], script)


if __name__ == '__main__':
    unittest.main()

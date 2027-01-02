"""Script scaffolds: a menu and a HUD element in new and existing mods, refusals, bundles and the install checks.

Everything runs on folders made here; no game is needed.
"""

from pathlib import Path
import contextlib
import io
import json
import re
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/ReWire/scripts'))
import script_scaffold as scaffold  # noqa: E402

SCRIPTS = 'scripts/vscripts/'
NEW = dict(mod_id='Test.Scaffold', author='Tester')
UI_INIT = 'UICodeCallback_Test_Scaffold_ModInit'
CLIENT_INIT = 'ClientCodeCallback_Test_Scaffold_ModInit'


def tree(folder):
    return {p.relative_to(folder).as_posix(): p.read_bytes() for p in folder.rglob('*') if p.is_file()}


class ScriptScaffold(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.mod = self.root / 'mod'

    def text(self, path):
        return (self.mod / path).read_bytes().decode('utf-8')

    def write(self, path, text):
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(text.encode('utf-8'))
        return target

    def bundle(self, name, data=b'pak'):
        folder = self.root / name
        self.write(f'{name}/paks/Win64/widget.rpak', '').write_bytes(data)
        self.write(f'{name}/paks/Win64/preload.rson', 'Paks:\n[\n    widget\n]\n')
        return folder

    def game(self, stock=''):
        """An install whose scripts and scheme know everything the templates use."""
        used = [p.read_text(encoding='utf-8') for p in scaffold.SCAFFOLD.rglob('*.gnut')]
        used.append(scaffold.rui_script.generate(dict(name='x')))
        used += [part['call'] for kind in scaffold.scaffolds().values() for part in kind.get('parts', [])]
        surfaces = scaffold.scaffolds()['hud']['surfaces'].values()
        used += [row['drawGroup'] for row in surfaces]
        words = sorted(set(re.findall(r'(?<!@)\b[A-Za-z_]\w*', '\n'.join(used))))
        known = 'void function Stock()\n{\n' + ''.join(f'\t{word}\n' for word in words) + 'BUTTON_X\n}\n'
        self.write('game/platform/scripts/vscripts/stock.nut', known + stock)
        menus = '\n'.join(p.read_text(encoding='utf-8') for p in scaffold.SCAFFOLD.rglob('*.menu'))
        presets = sorted(set(re.findall(r'InheritProperties\s+(\w+)', menus)))
        self.write('game/platform/resource/scheme.res', ''.join(f'{name}\n{{\n}}\n' for name in presets))
        return self.root / 'game'

    def check_clean(self):
        for path, data in tree(self.mod).items():
            if path.endswith(('.gnut', '.menu', '.rson', '.vdf')):
                self.assertNotIn(b'\r', data, path)
                self.assertNotRegex(data.decode('utf-8'), r'@[A-Z_]+@', path)
        for path in scaffold.scripts_below(self.mod):
            code = scaffold.code_only(path.read_text(encoding='utf-8'))
            for pair in ('{}', '()', '[]'):
                self.assertEqual(code.count(pair[0]), code.count(pair[1]), path)
            declared = set(re.findall(r'^global function (\w+)', code, re.M))
            defined = re.findall(r'^\w+ function (\w+)\(', code, re.M)
            self.assertEqual(len(defined), len(set(defined)), path)
            self.assertLessEqual(declared, set(defined), path)

    def refused(self, call, *words):
        before = tree(self.root)
        with self.assertRaises(ValueError) as caught:
            call()
        for word in words:
            self.assertIn(word, str(caught.exception))
        self.assertEqual(tree(self.root), before)

    def test_new_menu(self):
        value = scaffold.new_menu(self.mod, 'MyMenu', title='My menu', **NEW)
        self.assertEqual(value['changed'], [])
        self.assertEqual(set(value['added']), set(tree(self.mod)))
        self.check_clean()
        self.assertEqual(scaffold.mod_files.read_mod_id(self.mod / 'mod.vdf'), 'Test.Scaffold')
        script = self.text(SCRIPTS + 'ui/ui_mymenu.gnut')
        layout = 'scripts/resource/ui/menus/mymenu.menu'
        self.assertIn(f'AddMenu( "MyMenu", $"{layout}", null, "My menu" )', script)
        self.assertTrue(self.text(layout).startswith(layout + '\n{'))
        self.assertNotIn('SetupDevFunc', script)
        self.assertNotIn('_AddFooterEntry', script)
        listed = self.text(SCRIPTS + 'scripts.rson')
        self.assertIn('When: "UI"', listed)
        order = re.findall(r'^\s+(\S+\.gnut)$', listed, re.M)
        self.assertEqual(order[0], 'ui/ui_mymenu.gnut')
        self.assertRegex(self.text(SCRIPTS + order[1]), rf'void function {UI_INIT}\(\)\n{{\n\tMyMenu_Init\(\)\n}}')

    def test_menu_entries(self):
        scaffold.new_menu(self.mod, 'MyMenu', open_from='InGameMPMenu', dev_menu=True, **NEW)
        self.check_clean()
        script = self.text(SCRIPTS + 'ui/ui_mymenu.gnut')
        start = script.index('void function MyMenu_Init()')
        init = script[start:script.index('\n}', start)]
        self.assertIn('\tthread MyMenu_AddFooterEntry( "InGameMPMenu", BUTTON_X, ', init)
        self.assertIn('\tthread MyMenu_AddFooterEntry( "DevMenu", BUTTON_X, ', init)
        self.assertEqual(init.count('BUTTON_X, "%[X_BUTTON|]% MyMenu" )'), 2)
        self.assertEqual(script.count('function MyMenu_AddFooterEntry('), 1)
        # Hooks that not every game of Season 3 has.
        self.assertNotRegex(script, 'AddUICallback_On(InitMenus|DevMenuLoaded)')

    def test_existing_mod(self):
        scaffold.new_menu(self.mod, 'First', **NEW)
        # The author's own entry point, with Windows line ends and a decoy in a comment.
        entry = self.mod / SCRIPTS / 'ui/test_scaffold_ui_init.gnut'
        own = f'// void function {UI_INIT}() {{\r\nvoid function {UI_INIT}()\r\n{{\r\n\tMine()\r\n}}\r\n'
        entry.write_bytes(own.encode())
        value = scaffold.new_menu(self.mod, 'Second')
        self.assertEqual(entry.read_bytes().decode(), own.replace('\r\n{\r\n', '\r\n{\r\n\tSecond_Init()\r\n'))
        self.assertEqual(set(value['changed']), {SCRIPTS + 'scripts.rson', SCRIPTS + 'ui/test_scaffold_ui_init.gnut'})
        listed = self.text(SCRIPTS + 'scripts.rson')
        self.assertLess(listed.index('ui_first.gnut'), listed.index('ui_second.gnut'))
        # The other script VM got its own entry point with the first scaffold, and the call goes there.
        scaffold.new_hud(self.mod, 'Third', asset='ui/widget.rpak')
        self.assertRegex(self.text(SCRIPTS + 'resource_start_test_scaffold.gnut'), CLIENT_INIT + r'\(\)\n\{\n\tThird_Init\(\)')

    def test_hud(self):
        surfaces = scaffold.scaffolds()['hud']['surfaces']
        for index, (surface, row) in enumerate(surfaces.items()):
            name = f'Element{index}'
            scaffold.new_hud(self.mod, name, asset='ui/widget', surface=surface, sort=7, **NEW)
            create = f'return RuiCreate( $"ui/widget.rpak", topology, {row["drawGroup"]}, 7 )'
            self.assertIn(create, self.text(f'{SCRIPTS}client/cl_element{index}_rui.gnut'))
            self.assertIn(f'{name}_Create( {row["topology"]} )', self.text(f'{SCRIPTS}client/cl_element{index}.gnut'))
        self.check_clean()

    def test_hud_arguments(self):
        values = ['label=string:Hello there', 'on=bool:true', 'count=int:3', 'scale=float:0.5', 'size=float2:1 2',
                  'color=float3:1 0.5 0', 'icon=image:rui/icon']
        tracks = ['health=float:RUI_TRACK_HEALTH']
        scaffold.new_hud(self.mod, 'Bar', asset='ui/bar.rpak', values=values, tracks=tracks, **NEW)
        self.check_clean()
        script = self.text(SCRIPTS + 'client/cl_bar.gnut')
        for line in ('Bar_SetString( rui, "label", "Hello there" )', 'Bar_SetBool( rui, "on", true )',
                     'Bar_SetInt( rui, "count", 3 )', 'Bar_SetFloat( rui, "scale", 0.5 )',
                     'Bar_SetFloat2( rui, "size", <1.0, 2.0, 0.0> )', 'Bar_SetFloat3( rui, "color", <1.0, 0.5, 0.0> )',
                     'Bar_SetImage( rui, "icon", $"rui/icon" )',
                     'Bar_TrackFloat( rui, "health", player, RUI_TRACK_HEALTH )'):
            self.assertIn('\t' + line + '\n', script)
        bindings = self.text(SCRIPTS + 'client/cl_bar_rui.gnut')
        for called in set(re.findall(r'\bBar_(?:Set|Track)\w+', script)):
            self.assertIn(f'global function {called}\n', bindings)
        for row in ('label', 'label=string', 'label=text:a', 'on=bool:maybe', 'size=float2:1', 'label=string:a"b'):
            self.refused(lambda: scaffold.new_hud(self.mod, 'Other', asset='ui/bar.rpak', values=[row]))

    def test_hud_project(self):
        project = self.write('control.json', json.dumps(dict(
            name='widget', script_placement=dict(mode='plane', asset='ui/other.rpak', sort_key=5))))
        scaffold.new_hud(self.mod, 'Bar', project=project, **NEW)
        self.assertIn('RuiCreate( $"ui/other.rpak", topology, RUI_DRAW_HUD, 5 )',
                      self.text(SCRIPTS + 'client/cl_bar_rui.gnut'))
        titanfall = self.write('tf2.json', json.dumps(dict(name='widget', native_version=30)))
        self.refused(lambda: scaffold.new_hud(self.mod, 'Two', project=titanfall), 'Titanfall 2')
        self.refused(lambda: scaffold.new_hud(self.mod, 'Two'), 'Choose either')

    def test_bundle(self):
        self.write('mod/paks/Win64/preload.rson', 'Paks:\r\n[\r\n    first // ]\r\n]\r\nOther: 1\r\n')
        self.write('mod/mod.vdf', '"Mod"\n{\n    "id" "Test.Scaffold"\n}\n')
        scaffold.new_hud(self.mod, 'Bar', asset='ui/bar.rpak', bundle=self.bundle('one'))
        merged = 'Paks:\r\n[\r\n    first // ]\r\n    widget\r\n]\r\nOther: 1\r\n'
        self.assertEqual(self.text('paks/Win64/preload.rson'), merged)
        self.assertEqual((self.mod / 'paks/Win64/widget.rpak').read_bytes(), b'pak')
        # The same RPAK again changes nothing, another one with its name is refused.
        scaffold.new_hud(self.mod, 'Bar2', asset='ui/bar.rpak', bundle=self.root / 'one')
        self.assertEqual(self.text('paks/Win64/preload.rson'), merged)
        other = self.bundle('two', b'other')
        self.refused(lambda: scaffold.new_hud(self.mod, 'Bar3', asset='ui/bar.rpak', bundle=other), 'widget.rpak')

    def test_refusals(self):
        self.refused(lambda: scaffold.new_menu(self.mod, 'MyMenu'), 'id and an author')
        self.refused(lambda: scaffold.new_menu(self.mod, 'MyMenu', mod_id='a1', author='Tester'), 'Mod id')
        for name in ('1menu', 'my menu', 'local', '../x', 'con', ''):
            self.refused(lambda: scaffold.new_menu(self.mod, name, **NEW), 'not a usable')
        self.refused(lambda: scaffold.new_menu(self.mod, 'MyMenu', title='a"b', **NEW), 'title')
        self.write('notes/readme.txt', 'x')
        self.refused(lambda: scaffold.new_menu(self.root / 'notes', 'MyMenu', **NEW), 'mod.vdf is missing')
        scaffold.new_menu(self.mod, 'MyMenu', **NEW)
        self.refused(lambda: scaffold.new_menu(self.mod, 'mymenu'), 'already has')
        self.refused(lambda: scaffold.new_menu(self.mod, 'Other', mod_id='Some.Other'), 'mod id is')
        self.refused(lambda: scaffold.new_hud(self.mod, 'Other', asset='ui/a.rpak', surface='nowhere'), 'HUD surface')
        twice = self.text(SCRIPTS + 'ui/test_scaffold_ui_init.gnut')
        self.write('mod/' + SCRIPTS + 'ui/second_init.gnut', twice)
        self.refused(lambda: scaffold.new_menu(self.mod, 'Other'), 'more than once')

    def test_failed_write_restores(self):
        scaffold.new_menu(self.mod, 'MyMenu', **NEW)
        changes = {'mod.vdf': b'changed', 'new/folder/file.txt': b'x', '../outside.txt': b'x'}
        self.refused(lambda: scaffold.commit(self.mod, changes), 'leave the mod folder')
        self.assertFalse((self.mod / 'new').exists())

    def test_game_checks(self):
        game = self.game()
        value = scaffold.new_menu(self.mod, 'MyMenu', open_from='Main', dev_menu=True, game=game, **NEW)
        self.assertEqual(value['warnings'], [])
        value = scaffold.new_hud(self.mod, 'Bar', asset='ui/a.rpak', tracks=['a=int:RUI_TRACK_NOWHERE'], game=game)
        self.assertEqual(len(value['warnings']), 1)
        self.assertIn('RUI_TRACK_NOWHERE', value['warnings'][0])

        self.write('game/mods/other/scripts/vscripts/a.gnut', 'global function Taken_Init\n')
        value = scaffold.new_menu(self.mod, 'Taken', game=game)
        self.assertIn('cannot be used together', value['warnings'][0])
        self.refused(lambda: scaffold.new_menu(self.mod, 'Other', game=self.root / 'notes'), 'not the game folder')

    def test_game_collisions(self):
        game = self.game('globalize_all_functions\nvoid function Stock_Open() {}\n'
                         'void function F() { AddMenu( "Main" ) }\n')
        self.write('game/platform/scripts/resource/ui/menus/used.menu', 'x')
        self.refused(lambda: scaffold.new_menu(self.mod, 'Stock', game=game, **NEW), 'Stock_Open')
        self.refused(lambda: scaffold.new_menu(self.mod, 'Main', game=game, **NEW), 'a menu Main')
        self.refused(lambda: scaffold.new_menu(self.mod, 'Used', game=game, **NEW), 'used.menu')

    def test_command_line(self):
        def run(*args):
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                code = scaffold.main(list(args))
            return code, json.loads(out.getvalue())

        code, value = run('list')
        self.assertEqual((code, {row['id'] for row in value['scaffolds']}), (0, {'menu', 'hud'}))
        new = ['--mod', str(self.mod), '--id', NEW['mod_id'], '--author', NEW['author']]
        self.assertEqual(run('menu', *new, '--name', 'MyMenu', '--dev-menu')[0], 0)
        code, value = run('hud', '--mod', str(self.mod), '--name', 'Bar', '--asset', 'ui/a.rpak', '--value', 'a=int:1')
        self.assertEqual((code, value['ok']), (0, True))
        code, value = run('menu', '--mod', str(self.mod), '--name', 'MyMenu')
        self.assertEqual((code, value['ok']), (1, False))
        self.assertIn('already has', value['errors'][0]['message'])


if __name__ == '__main__':
    unittest.main()

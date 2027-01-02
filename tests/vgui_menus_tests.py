"""The converter of VGUI menus and the translator of their scripts (modules/ReInterface/vgui). Small fixtures, no game needed."""

import json
import re
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/ReInterface/vgui'), str(ROOT / 'foundation/scripts')]
import vgui_menus  # noqa: E402
import vgui_script_port  # noqa: E402

MOD = ROOT / 'mods/tf1-menus'
SCHEME = '''Scheme
{
	Colors { "Blue" "0 0 255 255" }
	BaseSettings
	{
		HybridButton.Style 1 RowButton.Style 1 HybridButton.TextInsetX 2 HybridButton.TextColor "1 2 3 255" HybridButton.FocusColor "4 5 6 255"
		HybridButton.DisabledColor "7 8 9 255" HybridButton.SelectedColor "4 5 6 255" HybridButton.LockedColor "7 8 9 255"
	}
	Fonts { Default { "1" { "name" "My Font" "tall" "10" } } }
}'''
MENU = '''"any.menu"
{
	menu
	{
		ControlName Frame xpos 0 ypos 0 wide f0 tall f0 visible 1
		Go { ControlName BaseModHybridButton xpos 4 ypos 5 wide 10 tall 10 visible 1 labelText "#GO" style RowButton }
		Players
		{
			ControlName CPlayerList xpos 1 ypos 1 wide 50 tall 20 teamRelationshipFilter friendly
			listEntrySettings { wide 50 tall 10 style RowButton }
		}
		Other { ControlName OldControl xpos 1 ypos 1 wide 9 tall 9 }
		White { ControlName ImagePanel xpos 1 ypos 1 wide 9 tall 9 image "white" }
	}
}'''
KEYS = {'controlname', 'font', 'fontheight', 'auto_wide_tocontents', 'frame', 'imagepanel', 'basemodhybridbutton', 'cplayerlist', 'xpos', 'ypos', 'wide', 'tall', 'visible', 'labeltext', 'image', 'style',
        'teamrelationshipfilter', 'listentrysettings', '%s.style', 'textinsetx', '%s.textcolor', '%s.focuscolor', '%s.disabledcolor', '%s.selectedcolor', '%s.lockedcolor'}
CONSTS = 'const SIZE = 4\n'
ROOT_SCRIPT = '''
IncludeScript( "_consts" )
IncludeFile( "ui/one" )
function main()
{
	uiGlobal <- { menus = {} }
}
function AdvanceMenu( menu )
{
	One( menu )
}
function CloseAllMenus()
{
}
function UICodeCallback_NavigateBack()
{
}
function NobodyCalls()
{
}
'''
ONE = '''
function main()
{
	Globalize( One )
	file.found <- null
}
function One( menu )
{
	local parts = [ 1, 2 ]
	foreach ( part in parts )
		file.found = part + SIZE
	menu.GetChild( "Go" ).SetText( "#GO" )
	OldEngineFunction( 1 )
	if ( parts.find( 2 ) != null )
		return true
	ClientCommand( "GoAway" )
	menu.page = 1
	menu.Turn( menu.page )
}
'''
ELEMENTS = '''
CClientHudElement.page <- null
function CClientHudElement::Turn( by )
{
	this.page = this.page + by // the next one
}
function CClientHudElement::GetType()
{
}
'''


class Files:
    def __init__(self, **extra):
        self.texts = {'scripts/vscripts/_consts.nut': CONSTS, 'scripts/vscripts/root.nut': ROOT_SCRIPT, 'scripts/vscripts/ui/one.nut': ONE,
                      'scripts/vscripts/class/cclientscripthudelement.nut': ELEMENTS, 'resource/any.menu': MENU, 'materials/vgui/white.vmt': '"Basic" { "$vertexcolor" 1 }', **extra}
        self.names = dict.fromkeys(self.texts, 1)

    def text(self, route):
        return self.texts[route]


def converter(files):
    return vgui_menus.MenuConverter(files.text, SCHEME, lambda t: t.casefold() in KEYS, 'old', 480, {'vgui/white'})


class Layouts(unittest.TestCase):
    def setUp(self):
        self.made = converter(Files())
        self.text = self.made.result.layouts[self.made.menu('Any', 'resource/any.menu')]

    def test_measures_grow_to_the_height_of_the_game(self):
        self.assertRegex(self.text, r'"Go"\s*\{[^}]*"xpos" "9"')
        self.assertIn('"#OLD_GO"', self.text)

    def test_the_text_of_a_button_is_a_label_in_each_of_its_states(self):
        scheme = self.made.scheme_with('"s"\n{\n\tBaseSettings\n\t{\n\t}\n\tButtonChildGroups\n\t{\n\t}\n}\n')
        for state in ('Normal', 'Focused', 'Disabled', 'Selected', 'Locked'):
            found = re.search(rf'"Go"\s*\{{[^}}]*"childGroup{state}" "(\w+)"', self.text)
            self.assertTrue(found, state)
            self.assertRegex(scheme, rf'"{found[1]}"\s*\{{\s*"ButtonText{state}"\s*\{{[^}}]*"labelText" "#OLD_GO"')
        self.assertRegex(scheme, r'"ButtonTextNormal"\s*\{[^}]*"xpos" "4"[^}]*"fgcolor_override" "1 2 3 255"')

    def test_the_text_of_a_button_that_is_as_wide_as_its_text_is_too(self):
        made = converter(Files(**{'resource/any.menu': re.sub(r'("?Go"?\s*\{)', r'\1 "auto_wide_tocontents" "1" ', MENU, count=1)}))
        made.result.layouts[made.menu('Any', 'resource/any.menu')]
        scheme = made.scheme_with('"s"\n{\n\tBaseSettings\n\t{\n\t}\n\tButtonChildGroups\n\t{\n\t}\n}\n')
        self.assertRegex(scheme, r'"ButtonTextNormal"\s*\{[^}]*"auto_wide_tocontents" "1"')
        self.assertRegex(made.result.layouts[made.menu('Any', 'resource/any.menu')], r'"Go"\s*\{[^}]*"font" "[^}]*"fontHeight" "')  # and it measures with the font of the label

    def test_the_list_of_players_is_the_one_of_the_game_with_rows_that_are_buttons(self):
        self.assertIn('"CPlayerList"', self.text)
        self.assertRegex(self.text, r'"listEntrySettings"\s*\{[^}]*"style" "old_RowButton"')

    def test_a_control_the_game_lacks_is_named_and_keeps_its_place(self):
        self.assertTrue([w for w in self.made.result.problems if 'OldControl' in w])
        self.assertIn('"Other"', self.text)
        self.assertNotIn('OldControl', self.text)

    def test_a_picture_without_a_texture_is_the_one_of_the_game(self):
        self.assertIn('"vgui/white"', self.text)
        self.assertNotIn('vgui/old/white', self.made.result.images)

    def test_a_font_has_its_own_name_with_its_effects(self):
        fonts = 'Plain { "1" { "name" "My Font" "tall" "10" } } Glow { "1" { "name" "My Font" "tall" "10" "shadowglow" "1.5" "dropshadow" "1" } }'
        made = vgui_menus.MenuConverter(Files().text, SCHEME.replace('Fonts {', 'Fonts { ' + fonts), KEYS, 'old', 480)
        height = int(10 * made.factor)
        self.assertEqual(made.face('Plain', ''), ('old_My Font', height))
        self.assertEqual(made.face('Glow', ''), ('old_My Font_glow1.5', height))  # a glow is the shadow already
        self.assertEqual(made.looks, {'old_My Font': {'typeface': 'My Font'}, 'old_My Font_glow1.5': {'typeface': 'My Font', 'glow': 1.5 * made.factor}})

    def test_the_frame_of_a_menu_is_as_visible_as_in_its_source(self):
        frame = vgui_menus.parse(self.text)[0].children[0]
        self.assertEqual(frame.get('visible'), '1')

    def test_a_menu_that_fails_leaves_the_others(self):
        self.assertIsNone(self.made.menu('Gone', 'resource/gone.menu'))
        self.assertIn('Any', self.made.made)


class Scripts(unittest.TestCase):
    """A whole small game: what is not called stays out, and a name that is missing goes on with an empty value."""

    DATA = dict(scripts_first='scripts/vscripts/root.nut', code={'prefix': 'OldMenu', 'runtime': 'OldUI'}, setting='old_menus', title='Old', prefix='old',
                entries=[dict(stock='MainMenu', menu='Any', call='', close=False, fresh=False)], show='AdvanceMenu', close_all='CloseAllMenus', on_level={},
                values={}, constants={}, settings={}, stored={}, lists={}, counts={})

    def port(self, files):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        made, mod = converter(files), Path(folder.name) / 'OldMenus'
        made.menu('Any', 'resource/any.menu')
        counted = vgui_script_port.port_scripts(files, self.DATA, made, {'Any': vgui_menus.Menu('Any', 'resource/any.menu')}, mod)
        return counted, {p.name: p.read_text(encoding='utf-8') for p in mod.rglob('*') if p.is_file()}, made.result.problems

    def test_functions_are_followed_from_where_the_game_starts(self):
        counted, texts, problems = self.port(Files())
        one = texts['oldmenus_one.nut']
        self.assertIn('level.oldmenu.one_file.found', one)
        self.assertRegex(one, r'OldUI_Find\(')
        self.assertNotIn('NobodyCalls', ''.join(texts.values()))
        self.assertIn('GoAway', counted['leaves']['commands'])
        self.assertIn('OldEngineFunction', ' '.join(sum(map(list, problems.values()), [])))

    def test_what_the_source_adds_to_its_elements_comes_along(self):
        _, texts, _ = self.port(Files())
        self.assertIn('menu.s.page <- 1', texts['oldmenus_one.nut'].replace('l_menu', 'menu'))
        self.assertRegex(texts['oldmenus_one.nut'], r'OldMenu_Turn\( \w+, OldUI_Held\( \w+, "page" \) \)')
        self.assertRegex(texts['oldmenus_cclientscripthudelement.nut'], r'(\w+)\.s\.page <- OldUI_Held\( \1, "page" \) \+ \w+')
        self.assertNotIn('OldMenu_GetType', ''.join(texts.values()))  # Season 3 has it

    def test_every_script_is_listed_and_every_function_is_made_once(self):
        _, texts, _ = self.port(Files())
        self.assertEqual({f'{n}' for n in re.findall(r'ui/(\S+)', texts['scripts.rson'])}, {n for n in texts if n.endswith('.nut')})
        names = [n for text in texts.values() for n in re.findall(r'^(?:[\w<> ]+ )?function (\w+)\(', text, re.M)]
        self.assertEqual(len(names), len(set(names)))
        for name, text in texts.items():
            self.assertIsNone(re.search(r'~(KEYS|SETTING|MOD|TITLE|HOST|BUTTON_TEXTS)|[sS]ourceUI', text), name)

    def test_a_script_that_cannot_be_read_is_named_and_the_rest_goes_on(self):
        files = Files(**{'scripts/vscripts/ui/one.nut': 'function One( {{{'})
        _, texts, problems = self.port(files)
        self.assertTrue([w for w in problems if 'could not be translated' in w])
        self.assertIn('OldMenu_AdvanceMenu', texts['oldmenus_root.nut'])

    def one(self, body):
        """The translation of a function with this text."""
        script = ONE.replace('\tif ( parts.find( 2 )', body + '\n\tif ( parts.find( 2 )')
        return self.port(Files(**{'scripts/vscripts/ui/one.nut': script}))[1]['oldmenus_one.nut']

    def test_a_number_with_the_top_bit_set_is_a_signed_one(self):
        self.assertNotIn('0xFF000000', self.one('\tlocal color = 0xFF000000').replace('0xff', '0xFF'))

    def test_no_if_is_deeper_than_the_compiler_allows(self):
        rows = '\tif ( parts.len() == 0 )\n\t\tfile.found = 0\n' + ''.join(f'\telse if ( parts.len() == {n} )\n\t\tfile.found = {n}\n' for n in range(1, 60))
        deep = most = 0
        for char in self.one(rows):
            deep += (char == '{') - (char == '}')
            most = max(most, deep)
        self.assertLess(most, 32)

    def test_a_name_is_declared_once_in_a_scope(self):
        code = self.one('\tlocal again = 1\n\tlocal again = 2')
        self.assertEqual(len(re.findall(r'(?:local|var) l_again\b', code)), 1)

    def test_the_test_brings_a_menu_into_the_state_its_source_opens_it_in(self):
        data = dict(self.DATA, test_state={'Any': {'if': '@CloseAllMenus', 'set': {'uiGlobal.picked': 'uiGlobal.menus', 'uiGlobal.none': None}}})
        with unittest.mock.patch.object(self, 'DATA', data):
            text = self.port(Files())[1]['oldmenus_data.nut']
        self.assertRegex(text, r'if \( !\( OldMenu_CloseAllMenus\(\) \) \)\s+return false')
        self.assertIn('level.oldmenu.uiGlobal.picked = level.oldmenu.uiGlobal.menus', text)
        self.assertIn('level.oldmenu.uiGlobal.none = null', text)

    def test_the_test_can_ask_with_values_and_set_a_text(self):
        data = dict(self.DATA, test_state={'Any': {'if': '@CloseAllMenus( 1 ).len() > 0', 'set': {'uiGlobal.kind': '"pilot"'}}})
        with unittest.mock.patch.object(self, 'DATA', data):
            text = self.port(Files())[1]['oldmenus_data.nut']
        self.assertIn('if ( !( OldMenu_CloseAllMenus( 1 ).len() > 0 ) )', text)
        self.assertIn('level.oldmenu.uiGlobal.kind = "pilot"', text)

    def test_the_buttons_at_the_bottom_lead_back_to_season_3(self):
        ways = {'function': 'AdvanceMenu', 'buttons': [{'label': 'Back to it', 'stock': '', 'off': True, 'inLevel': False}]}
        with unittest.mock.patch.object(self, 'DATA', dict(self.DATA, ways_out=ways)):
            _, texts, problems = self.port(Files())
        self.assertRegex(texts['oldmenus_root.nut'], r'function OldMenu_AdvanceMenu\( (\w+) \)\n\{\n\tOldUI_AddWaysOut\( \1 \)')
        self.assertIn('Back to it', texts['oldmenus_data.nut'])
        self.assertNotIn('AddWaysOut', ' '.join(sum(map(list, problems.values()), [])))
        with unittest.mock.patch.object(self, 'DATA', dict(self.DATA, ways_out=dict(ways, function='NotThere'))):
            self.assertIn('NotThere', ' '.join(sum(map(list, self.port(Files())[2].values()), [])))

    def test_menus_have_a_name_that_the_engine_takes_for_a_menu(self):
        text = self.port(Files())[1]['oldmenus_runtime.nut']
        self.assertEqual(set(re.findall(r'CreateMenu\( "([a-z]+)_', text)), {'menu'})


class TheMod(unittest.TestCase):
    def test_its_setting_is_season_3s_menus_until_the_player_chooses(self):
        data, text = json.loads((MOD / 'menus.json').read_text(encoding='utf-8')), next(MOD.rglob('mod.vdf')).read_text(encoding='utf-8')
        self.assertRegex(text, rf'"{data["setting"]}"[\s\S]*?"default" ""')

    def test_a_menu_that_replaces_one_of_season_3_has_a_way_back(self):
        ways = json.loads((MOD / 'menus.json').read_text(encoding='utf-8'))['ways_out']['buttons']
        self.assertTrue([w for w in ways if w['off'] and not w['inLevel']])

    def test_it_needs_no_other_game_and_only_the_plugin_that_gives_scripts_to_mods(self):
        mod = json.loads((MOD / 'mod.json').read_text(encoding='utf-8'))
        self.assertEqual((mod['sources'], mod['needs']), (['tf1'], ['core-script-overrides']))


if __name__ == '__main__':
    unittest.main()

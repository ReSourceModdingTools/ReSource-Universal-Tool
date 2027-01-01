"""The converter of VGUI HUDs (modules/ReInterface/vgui). Small fixtures, no game needed."""

import json
import re
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/ReInterface/vgui'), str(ROOT / 'foundation/scripts')]
import vgui_hud  # noqa: E402
import vgui_port  # noqa: E402

SCHEME = '''Scheme
{
	Colors { "Blue" "0 0 255 255" }
	Fonts { HudFont { "1" { "name" "My Font" "tall" "20" } } }
}'''
LAYOUT = '''"scripts/screens/any.res"
{
	Bar { ControlName ImagePanel xpos 4 ypos 5 wide 10 tall 10 visible 1 image "HUD/bar" }
	Name { ControlName Label xpos 1 ypos 1 wide 50 tall 20 visible 1 labelText "#READY" font HudFont fgcolor_override "Blue" textAlignment center }
	Map { ControlName SomeOtherMap xpos 1 ypos 1 wide 9 tall 9 }
	Broken { ControlName Label font NoSuchFont labelText "x" }
}'''
KEYS = {'controlname', 'imagepanel', 'label', 'xpos', 'ypos', 'wide', 'tall', 'visible', 'image', 'labeltext', 'font', 'fgcolor_override', 'textalignment'}


class Hud(unittest.TestCase):
    def setUp(self):
        files = {'scripts/screens/any.res': LAYOUT}
        self.converter = vgui_hud.Converter(files.__getitem__, vgui_hud.SourceScheme(SCHEME), lambda t: t.casefold() in KEYS, 'old')
        self.route = self.converter.screen('any', 'scripts/screens/any.res')
        self.result = self.converter.result

    def test_parts_pictures_and_texts(self):
        parts = {p.path: p for p in self.result.parts['any']}
        self.assertEqual(set(parts), {'Bar', 'Name', 'Map'})
        self.assertEqual(self.result.images, {'vgui/old/hud/bar': 'vgui/hud/bar'})
        self.assertEqual(parts['Name'].text['color'], [0, 0, 255, 255])

    def test_places_count_from_the_middle_and_the_edge_of_the_own_panel(self):
        self.assertEqual([vgui_hud.Converter.place(v, 852) for v in ('c-64', 'c', 'r10', '5', '-3')], ['362', '426', '842', '5', '-3'])
        self.assertEqual(vgui_hud.Converter.place('c-64', None), 'c-64')

    def test_what_fails_is_named_and_left_out(self):
        problems = ' '.join(f'{what} {where}' for what, where in self.result.problems.items())
        self.assertIn('NoSuchFont', problems)
        self.assertIn('SomeOtherMap', problems)
        self.assertIsNone(self.converter.screen('gone', 'scripts/screens/gone.res'))
        self.assertIn('any', self.result.parts)

    def test_a_key_has_the_number_that_season_3_gives_its_slot(self):
        keys = vgui_port.slot_keys
        self.assertEqual(keys('%offhand1% %+offhand2% %scriptCommand1% offhand1', 1), '%offhand0% %+offhand1% %scriptCommand1% offhand1')
        self.assertEqual(keys('%offhand1%', 0), '%offhand1%')

    def test_no_label_shows_itself(self):
        self.assertEqual(vgui_hud.visible_labels(self.result.layouts[self.route]), [])
        self.assertEqual(vgui_hud.visible_labels(LAYOUT), ['Name', 'Broken'])

    def test_a_hud_is_a_row_of_data(self):
        problems = []
        sets = {'third': {'screens': ['any'], 'start': {'Name': {'text': '#READY', 'color': [1, 2, 3]}, 'Bar': {'image': 'HUD/other'}},
                          'parts': {'Bar': {'bar': ['health', 0, 1, 0.05, 1]}, 'Gone': {}}, 'replaces': ['health'], 'drivers': ['Move']}}
        calls = list(vgui_port.set_calls('old', sets, self.result.parts, {'ready': 'OLD_READY'}, self.converter.image, lambda *a: problems.append(a)))
        self.assertEqual(calls, [
            'ResourceHud_AddSet( "third", "old/any", [], "" )',
            'ResourceHud_SetInput( "third", "Name", "text", "#OLD_READY" )',
            'ResourceHud_SetInput( "third", "Name", "color", <1, 2, 3> )',
            'ResourceHud_SetInput( "third", "Bar", "image", $"vgui/old/hud/other" )',
            'ResourceHud_SetPart( "third", "Bar", "bar", "health", 0.0, 1.0, 0.05, 1.0 )',
            'ResourceHud_ReplaceGamePart( "third", "health" )',
            'ResourceHud_AddDriver( "third", "Move", Move )'])
        self.assertEqual(problems, [('A HUD names a part that no layout has', 'third: Gone')])


class Fonts(unittest.TestCase):
    def test_the_most_used_fonts_get_the_free_places(self):
        game = {0: {65: 1.0}, 1: {65: 2.0}}
        places, made, replaced = vgui_port.give_places({'A': 1, 'B': 5, 'None': 2}, {'A': {65: 1.9}, 'B': {65: 0.5}}, game, [3])
        self.assertEqual((places, made), ({'B': 3, 'None': 0, 'A': 1}, ['B']))
        self.assertEqual([name for name, _ in replaced], ['None', 'A'])


class Screens(unittest.TestCase):
    def test_the_list_of_the_game_keeps_its_rows(self):
        text = vgui_port.screen_rows('"VGUI_Screens"\n{\n\told\n\t{\n\t\tpixelswide\t1\n\t\tpixelshigh\t2\n\t\tresfile\t"a.res"\n\t}\n}\n', {'new': (3, 4, 'b.res')})
        self.assertEqual(vgui_hud.screens_of(text), {'old': (1, 2, 'a.res'), 'new': (3, 4, 'b.res')})


class TitanfallOne(unittest.TestCase):
    """The data of the mod tf1-hud against its script, and the Titans that use its HUD."""

    MODS = ROOT / 'mods'
    DATA = json.loads((MODS / 'tf1-hud/hud.json').read_text(encoding='utf-8'))
    SCRIPT = '\n'.join(path.read_text(encoding='utf-8') for path in sorted((MODS / 'tf1-hud/payload').rglob('cl_resource_tf1_hud*.gnut')))

    def test_each_function_of_a_set_is_in_the_script(self):
        named = [name for row in self.DATA['sets'].values() for name in row['drivers']]
        found = re.findall(r'(?m)^void function (ResourceTF1HUD_\w+)\( entity player, entity cockpit \)', self.SCRIPT)
        self.assertEqual(set(named), set(found))

    def test_each_text_and_number_of_the_script_is_asked_for(self):
        texts = {t.removeprefix('#TF1_') for t in re.findall(r'"(#TF1_\w+)"', self.SCRIPT)}
        self.assertEqual(texts, set(self.DATA['script_texts']))
        self.assertEqual(set(re.findall(r'\bTF1_(\w+)', self.SCRIPT)) - texts, set(self.DATA['constants']))

    def test_the_keys_are_those_of_the_slots(self):
        self.assertEqual(self.DATA['first_offhand'], 1)
        self.assertIn('ResourceHud_SlotKey( slot, others )', self.SCRIPT)

    def test_each_picture_that_the_script_names_is_asked_for(self):
        named = set(re.findall(r'"(HUD/[a-z_]+[a-z])"', self.SCRIPT))
        self.assertTrue(named and named <= set(self.DATA['pictures']), named - set(self.DATA['pictures']))

    def test_the_titans_of_titanfall_1_have_a_hud_that_exists(self):
        huds = json.loads((self.MODS / 'tf1-titan-gameplay/titans.json').read_text(encoding='utf-8'))['huds']
        self.assertLessEqual(set(huds.values()), set(self.DATA['sets']))


class Copies(unittest.TestCase):
    def setUp(self):
        import rui_copies
        self.copies = rui_copies

    def test_a_thing_in_the_corner_comes_to_the_middle(self):
        rows = [dict(offset=0, opcode=7, words=[0, 4, 4, 4, 4]), dict(offset=12, opcode=4, words=[3, 4, 4, 4, 4])]
        project = dict(transform_records=rows, argument_descriptors=[dict(type='Float', offset=0, editable=True)],
                       layout={}, preview_bindings={'geometry': {'4': {'size': [240, 160]}}})
        self.assertTrue(self.copies.fill(project, struct.pack('<3f', .5, 1, .5)))  # the first 0.5 is an argument
        self.assertEqual(project['transform_edits'], {'0': [0, 8, 8, 8, 8], '12': [3, 8, 8, 8, 8]})
        self.assertEqual((project['layout']['width'], project['layout']['height']), (240, 160))  # the engine scales with the size of the widget
        self.assertFalse(self.copies.fill(dict(project, transform_records=rows[:1]), struct.pack('<3f', .5, 1, .5)))

    def test_a_thing_without_a_size_stays_out(self):
        project = dict(transform_records=[dict(offset=12, opcode=4, words=[3, 4, 4, 4, 4])], argument_descriptors=[], layout={}, preview_bindings={})
        self.assertFalse(self.copies.fill(project, struct.pack('<3f', .5, 1, .5)))

    def test_a_strip_takes_its_ends_from_2_numbers(self):
        c = self.copies
        project = dict(layout=dict(job_records=[struct.pack('<24H', *[1] * 24).hex()], style_words=[[2] * 20]),
                       transform_records=[dict(offset=6, words=[0, c.STRIP_FROM, 3])])
        c.strip(project)
        words = struct.unpack('<24H', bytes.fromhex(project['layout']['job_records'][0]))
        self.assertEqual((words[9], words[11], words[c.JOB_FLAGS]), (c.STRIP_FROM, c.STRIP_TO, 1 | c.REPEAT_X))
        self.assertEqual(project['transform_edits'], {'6': [0, c.STRIP_ZERO, 3]})

    def test_a_hidden_widget_tells_its_sizes(self):
        from rui_static_callback import replay_parameters, shown_geometry

        listing = '''10: 90909090 cmp dword ptr [r9], 0
            14: 9090 jne 0x19
            16: 909090 jmp qword ptr [rcx + 8]
            19: 909090 mov rbx, r9
            1c: 909090 call qword ptr [rcx + 0x18]
            1f: 90909090 movss xmm0, dword ptr [rbx + 4]
            23: 90909090 shufps xmm0, xmm0, 0
            27: 90909090 movaps xmmword ptr [rax + 0x40], xmm0
            2b: c3 ret'''
        defaults = struct.pack('<if', 0, 240)
        self.assertEqual(replay_parameters(listing, None, defaults, 8, version=39)[2], {})
        self.assertEqual(shown_geometry(listing, None, defaults, 8), {4: {'size': [240.0, 240.0]}})
        never = listing.replace('jne 0x19', 'jne 0x16')
        self.assertEqual(shown_geometry(never, None, defaults, 8), {})


if __name__ == '__main__':
    unittest.main()

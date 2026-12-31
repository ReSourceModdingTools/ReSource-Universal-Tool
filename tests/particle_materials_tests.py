"""TF|2 particle materials: every setting is read on its own, and an unknown one is refused."""
import json
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(ROOT / 'app/scripts'), str(ROOT / 'modules/RePort/porting'), str(ROOT / 'modules/RePort/porting/shader_tool/converter-prototype')]

import import_basic_vmt as basic
import import_refract_vmt as refract
from import_spline_vmt import basic_spline_profile, spline_uber
from import_tf2_material import billboard_profile, describe_material_source
from pcf_to_efct import compile_header, load_root_profile
from particle_atlas_sheet import convert_sheet, create_atlas_sheet
from particle_vmt import card_channels, drawn_as, parse_spritecard, read_particle_vmt
from research_argv import command
from vtf_mips import NOMIP


class Materials(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def vmt(self, shader, **settings):
        path = self.folder / 'sample.vmt'
        rows = ''.join(f'\t"{key}" "{value}"\n' for key, value in settings.items())
        path.write_text(f'"{shader}"\n{{\n{rows}}}\n', encoding='utf-8')
        return path


class Basic(Materials):
    BASE = {'$basetexture': 'particle/sample', '$vertexcolor': '1', '$additive': '1'}

    def profile(self, **settings):
        return basic.basic_profile(self.vmt('Basic', **(self.BASE | settings)))

    def test_vertex_alpha_and_opacity_are_their_own_settings(self):
        self.assertFalse(self.profile().vertex_alpha)
        self.assertTrue(self.profile(**{'$vertexalpha': '1'}).vertex_alpha)
        self.assertEqual(0.27, self.profile(**{'$alpha': '.27'}).opacity)

    def test_a_turned_texture_reaches_the_material(self):
        profile = self.profile(**{'$basetexturetransform': 'center .5 .5 scale 1 1 rotate 180 translate 0 0'})
        rows = struct.unpack_from('<6f', basic.basic_uber(profile), 80)
        for wanted, found in zip((-1, 0, 0, -1), rows):
            self.assertAlmostEqual(wanted, found, 5)

    def sprite(self, **settings):
        return basic.basic_profile(self.vmt('Sprite', **({'$basetexture': 'sprites/sample'} | settings)))

    def test_a_sprite_is_an_unlit_card(self):
        glow = self.sprite(**{'$spriteorientation': 'vp_parallel', '$spriteorigin': '[ 0.50 0.50 ]', '$nosrgb': '1'})
        self.assertEqual((glow.route, glow.linear, glow.vertex_alpha, glow.brightness), (basic.BASIC_UNLIT, True, True, 1))
        beam = self.sprite(**{'$spriterendermode': '5', '$hdrColorScale': '15'})
        self.assertEqual((beam.translucent, struct.unpack_from('<f', basic.basic_uber(beam), 36)[0]), (False, 15))
        self.assertTrue(self.sprite(**{'$spriterendermode': '2'}).translucent)
        for bad in ({'$spriterendermode': '8'}, {'$spriteorigin': '[0 1]'}, {'$notasetting': '1'}):
            with self.assertRaises(ValueError):
                self.sprite(**bad)

    def test_an_unknown_setting_is_refused_by_name(self):
        with self.assertRaisesRegex(ValueError, r'\$notasetting'):
            self.profile(**{'$notasetting': '1'})

    def test_a_condition_decides_whether_a_setting_counts(self):
        self.assertEqual('.27', read_particle_vmt(self.vmt('Basic', **{'$alpha': '1', 'srgb?$alpha': '.27'}))[1]['$alpha'])
        self.assertEqual('1', read_particle_vmt(self.vmt('Basic', **{'$alpha': '1', '!srgb?$alpha': '.27'}))[1]['$alpha'])
        with self.assertRaisesRegex(ValueError, 'condition'):
            read_particle_vmt(self.vmt('Basic', **{'moon?$alpha': '1'}))


class Refraction(Materials):
    BASE = {
        '$normalmap': 'particle/sample_nml', '$refractamount': '.1', '$vertexcolor': '1', '$vertexalpha': '1',
        '$translucent': '1', '$forcerefract': '1', '$nofog': '1', '$vertexcolormodulate': '1',
    }

    def profile(self, **settings):
        return refract.refract_profile(self.vmt('Refract', **(self.BASE | settings)))

    def test_blur_is_a_whole_number_limited_to_one(self):
        for value, blur in (('0', False), ('.5', False), ('1', True), ('100', True)):
            self.assertEqual(blur, self.profile(**{'$bluramount': value}).blur, value)

    def test_trails_and_additive_drops_have_their_own_routes(self):
        self.assertEqual(refract.REFRACT_TRAIL, self.profile(**{'$splinetype': '1'}).route)
        self.assertEqual(refract.REFRACT_ADD, self.profile(**{'$additive': '1'}).route)

    def test_an_unknown_setting_is_refused_by_name(self):
        with self.assertRaisesRegex(ValueError, r'\$notasetting'):
            self.profile(**{'$notasetting': '1'})


    def test_a_normal_map_without_a_range_holds_all_3_components(self):
        def vtf(resources):
            data = bytearray(80 + 8 * len(resources)) + struct.pack('<I6f', 24, 1.5, 1.25, 0, -.5, -.75, 1) + bytes(8)
            struct.pack_into('<4sIII', data, 0, b'VTF\0', 7, 5, 80 + 8 * len(resources))
            struct.pack_into('<I', data, 68, len(resources))
            for i, (tag, offset) in enumerate(resources):
                struct.pack_into('<3sBI', data, 80 + 8 * i, tag, 0, offset)
            return bytes(data)

        self.assertEqual(refract.FULL_NORMAL, refract.nmc_range(vtf([(b'\x30\0\0', 116)])))
        self.assertEqual([1.5, 1.25, 0, -.5, -.75, 1], refract.nmc_range(vtf([(b'NMC', 96), (b'\x30\0\0', 124)])))


class Cards(Materials):
    BASE = {'$basetexture': 'particle/sample', '$vertexcolor': '1', '$vertexalpha': '1', '$translucent': '1'}

    def test_settings_combine_and_an_unknown_one_is_refused(self):
        both = self.BASE | {'$overbrightfactor': '3', '$startfadesize': '2', '$endfadesize': '4'}
        self.assertEqual(3, billboard_profile(self.vmt('SpriteCard', **both)).brightness)
        with self.assertRaisesRegex(ValueError, r'\$notasetting'):
            billboard_profile(self.vmt('SpriteCard', **(both | {'$notasetting': '1'})))


class Forms(Materials):
    """A trail and a rope draw the spline form (ptcs) of a material, every other renderer the card (ptcu)."""

    def forms(self, shader, **settings):
        path = self.vmt(shader, **settings)
        return {kind: describe_material_source(path, target=kind)[0][1].lower() for kind in ('ptcu', 'ptcs')}

    def test_every_shader_gives_the_form_that_is_asked_for(self):
        both = {'ptcu': 'ptcu', 'ptcs': 'ptcs'}
        for strip in ({}, {'$splinetype': '1'}):
            self.assertEqual(both, self.forms('SpriteCard', **(Cards.BASE | strip)))
            self.assertEqual(both, self.forms('Refract', **(Refraction.BASE | strip)))
        self.assertEqual(both, self.forms('Basic', **Basic.BASE))
        with self.assertRaisesRegex(ValueError, 'ptcu'):
            describe_material_source(self.vmt('Basic', **Basic.BASE), target='sknp')

    def test_without_a_wanted_form_the_material_decides(self):
        self.assertEqual('PTCU', describe_material_source(self.vmt('SpriteCard', **Cards.BASE))[0][1])
        self.assertEqual('PTCS', describe_material_source(self.vmt('SpriteCard', **(Cards.BASE | {'$splinetype': '1'})))[0][1])

    def test_a_basic_strip_keeps_every_setting_of_the_material(self):
        made = basic.basic_profile(self.vmt('Basic', **(Basic.BASE | {
            '$alpha': '.27', '$basetexturetransform': 'center .5 .5 scale 1 1 rotate 180 translate 0 0'})))
        strip = basic_spline_profile(made)
        self.assertEqual((False, .27), (strip.vertex_alpha, strip.opacity))
        self.assertEqual(struct.unpack_from('<6f', basic.basic_uber(made), 80), struct.unpack_from('<6f', spline_uber(strip), 80))

    def test_a_card_reads_none_of_the_strip_settings(self):
        parsed = parse_spritecard(self.vmt('SpriteCard', **(Cards.BASE | {'$splinetype': '1'})))
        self.assertNotIn('$splinetype', drawn_as(parsed, 'ptcu')[1])
        self.assertEqual(parsed, drawn_as(parsed, 'ptcs'))

    def test_data_in_the_alpha_of_an_a8_texture_is_read_from_red(self):
        # An A8 texture is kept as R8: alpha reads as 1 there, so a shader that takes its data from alpha draws a white sheet.
        for from_alpha in (False, True):
            self.assertFalse(card_channels(from_alpha, True, True)['COLOR_FROM_ALPHA'])
            self.assertTrue(card_channels(from_alpha, True, False)['ALPHA_IN_RED'])
            self.assertEqual({'COLOR_FROM_ALPHA': from_alpha, 'ALPHA_IN_RED': False}, card_channels(from_alpha, False, True))


def sheet_vtf(times, cells, mips=1, flags=0):
    """An 8x4 A8 VTF 7.5 with 1 sequence: the frame of cell 0 is the left half, that of cell 1 the right."""
    frames = b''.join(
        struct.pack('<17f', time, (4 * cell + 0.5) / 8, 0.5 / 4, (4 * cell + 3.5) / 8, 3.5 / 4, *[0.0] * 12)
        for time, cell in zip(times, cells)
    )
    sheet = struct.pack('<IIIf', 0, 1, len(times), sum(times)) + frames
    sheet = struct.pack('<3I', len(sheet) + 8, 1, 1) + sheet
    data = bytearray(96) + sheet + bytes(sum((8 >> i) * (4 >> i) for i in range(1, mips))) + bytes(range(32))
    struct.pack_into('<4sIIIHHIH', data, 0, b'VTF\0', 7, 5, 96, 8, 4, flags, 1)
    struct.pack_into('<IB', data, 52, 8, mips)
    struct.pack_into('<HxxxI', data, 63, 1, 2)
    struct.pack_into('<3sBI3sBI', data, 80, b'\x10\0\0', 0, 96, b'\x30\0\0', 0, 96 + len(sheet))
    return bytes(data)


class Sheets(unittest.TestCase):
    def test_a_frame_shown_longer_is_repeated_in_both_layouts(self):
        for times, slots in (((1, 1), [0, 1]), ((2, 2), [0, 1]), ((1, 3), [0, 1, 1, 1]), ((0.5, 0.75), [0, 0, 1, 1, 1])):
            for make in (convert_sheet, create_atlas_sheet):
                txan = make(sheet_vtf(times, (0, 1)))[1]
                start, count, span, _, _ = struct.unpack_from('<HHfHH', txan, 16)
                self.assertEqual((start, count, span, list(txan[28:])), (0, len(slots), sum(times), slots), (times, make))

    def test_a_sheet_the_game_draws_without_mips_gets_none(self):
        for make, pixels in ((convert_sheet, 32), (create_atlas_sheet, 64)):
            for flags, mips in ((0, 3), (NOMIP, 1)):
                dds = make(sheet_vtf((1, 1), (0, 1), 3, flags))[0]
                self.assertEqual(struct.unpack_from('<I', dds, 28)[0], mips)
                if flags:
                    self.assertEqual(len(dds) - 148, pixels)


class Refusals(Materials):
    def refusal(self, text):
        path = self.folder / 'sample.vmt'
        path.write_text(text, encoding='utf-8')
        with self.assertRaises(ValueError) as caught:
            describe_material_source(path)
        return str(caught.exception)

    def test_a_refusal_names_the_shader_its_proxies_and_the_texture(self):
        self.assertIn('tsaa', self.refusal('"TSAA"\n{\n"$basetexture" "a/b"\n}'))
        nested = self.refusal('"Refract"\n{\n"$normalmap" "a/b"\n"Proxies"\n{\n"Sine"\n{\n"sinemin" 0\n}\n}\n}')
        self.assertIn('refract with the proxies Sine', nested)
        self.assertIn('names no texture', self.refusal('"SpriteCard"\n{\n"$additive" "1"\n}'))


class LongCommands(unittest.TestCase):
    def test_a_command_too_long_for_windows_goes_through_a_file(self):
        with tempfile.TemporaryDirectory() as folder:
            response = Path(folder) / 'args.json'
            short = ['tool', 'worker', 'inspect', 'a']
            self.assertEqual(short, command(short, response, option='--worker-argv', program=2))
            self.assertFalse(response.exists())
            names = [f'materials/particle/sample_{index}.vmt' for index in range(4000)]
            sent = command(['tool', 'worker', 'inspect', *names], response, option='--worker-argv', program=2)
            self.assertEqual(['tool', 'worker', '--worker-argv', str(response)], sent)
            self.assertEqual(['inspect', *names], json.loads(response.read_text(encoding='utf-8')))

    def test_the_worker_reads_its_command_from_the_file(self):
        with tempfile.TemporaryDirectory() as folder:
            response = Path(folder) / 'args.json'
            response.write_text(json.dumps(['porting', '--help']), encoding='utf-8')
            worker = [sys.executable, str(ROOT / 'app/scripts/universal_worker.py')]
            plain = subprocess.run([*worker, 'porting', '--help'], capture_output=True, text=True)
            filed = subprocess.run([*worker, '--worker-argv', str(response)], capture_output=True, text=True)
            self.assertEqual((plain.returncode, plain.stdout), (filed.returncode, filed.stdout))
            self.assertTrue(plain.stdout)


class PhaseShift(unittest.TestCase):
    """An effect that its viewer sees while in a phase says so in its header, and Season 3 has a byte for each of both fields."""

    def header(self, **attributes):
        system = {'attributes': {name: {'type': 4, 'value': value} for name, value in attributes.items()}}
        header, _, _, issues = compile_header(system, load_root_profile())
        self.assertEqual(issues, [])
        return header

    def test_both_fields_arrive_and_are_off_by_default(self):
        self.assertEqual(bytes(self.header()[0x127:0x129]), b'\0\0')
        self.assertEqual(bytes(self.header(**{'phase shift - allowed': True})[0x127:0x129]), b'\1\0')
        self.assertEqual(bytes(self.header(**{'phase shift - only': True})[0x127:0x129]), b'\0\1')


if __name__ == '__main__':
    unittest.main()

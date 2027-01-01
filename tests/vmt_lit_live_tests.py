"""Lit model materials that follow the running game: which values, where they go in the buffer, and what is told."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'foundation/scripts')]
import port_materials  # noqa: E402
import port_vmt_live  # noqa: E402
from port_vmt_surface_model import inspect_surface  # noqa: E402

FIELDS = {'tint': (356, 12), 'emissiveTint': (372, 12)}


def lit(extra, proxies):
    return port_materials.parse_vmt(
        '"VertexLitGeneric"\n{\n"$basetexture" "a_col"\n"$selfillum" "1"\n"$selfillummask" "a_ilm"\n' + extra
        + '\n"Proxies"\n{\n' + proxies + '\n}\n}\n')


class LitLive(unittest.TestCase):
    def test_a_script_value_reaches_the_emissive_color(self):
        found = inspect_surface(lit('$charge "[1 1 1]"\n$chargeColor "[2 3 4]"', '''
            ScriptModify { scriptFuncName VMTCallback_Charge resultVar $charge }
            Multiply { srcVar1 $charge srcVar2 $chargeColor resultVar $selfillumtint }'''))
        placed, lacking = port_vmt_live.place(found['live'], FIELDS)
        self.assertEqual(lacking, [])
        data = port_vmt_live.attach(bytes(384), placed)
        values, sinks, text = port_vmt_live.read(data)
        self.assertEqual((len(values), sinks), (384, {'$selfillumtint': (372, 'vector')}))
        self.assertIn('VMTCallback_Charge', text)
        self.assertEqual(len(data) % 16, 0)

    def test_the_entity_color_alone_stays_with_the_shader(self):
        found = inspect_surface(lit('', 'EntityIDLightColor { resultVar $selfillumtint }'))
        self.assertIsNone(found['live'])
        self.assertIn('entity', found['features'])
        self.assertFalse([note for note in found['warnings'] if 'not run' in note])

    def test_a_flicker_on_the_entity_color_starts_from_the_declared_color_each_time(self):
        live = inspect_surface(lit('"$selfillumtint" "[3 3 3]"\n$mult 1', '''
            EntityIDLightColor { resultVar $selfillumtint }
            UniformNoise { minVal 0.25 maxVal 2 resultVar $mult }
            Multiply { srcVar1 $selfillumtint srcVar2 $mult resultVar $selfillumtint }'''))['live']
        self.assertIn('"$declared_selfillumtint" "[3 3 3]"', live['text'])
        self.assertLess(live['text'].index('"Equals"'), live['text'].casefold().index('"multiply"'))

    def test_the_cockpit_lights_scale_what_the_cockpit_shows(self):
        live = inspect_surface(lit('"$selfillumtint" "[1 1 1]"', 'CockpitLights { }'))['live']
        self.assertEqual(list(live['sinks']), ['$cockpit_light'])
        for name in port_vmt_live.COCKPIT_VALUES:
            self.assertEqual(live['text'].split('"Proxies"')[0].count(f'"{name}"'), 1)

    def test_a_value_without_a_place_is_named(self):
        found = inspect_surface(lit('', 'EntitySonarColor { resultVar $rimlighttint }'))
        self.assertIsNone(found['live'])
        self.assertTrue([note for note in found['warnings'] if '$rimlighttint' in note])
        placed, lacking = port_vmt_live.place({'sinks': {'$alpha': [['opacity'], 'float']}}, FIELDS)
        self.assertEqual((placed, lacking), (None, ['$alpha']))


class PanelLive(unittest.TestCase):
    def read(self, text, constants=368):
        parsed = port_materials.parse_vmt(text)
        found = port_materials._follow_game(
            {'supported': True, 'notes': [], 'parameters': {'PANEL_LAYERS': 1, 'opacity': .5}}, parsed)
        data, row = port_vmt_live.panel_uber(found['parameters']['live'], bytes(constants), found['parameters'])
        return found['parameters']['live'], row, port_vmt_live.read(data)

    def test_a_script_picks_the_frame_of_an_image(self):
        live, row, (values, sinks, text) = self.read('''"Basic" { "$basetexture" "a" "Proxies" {
            AnimatedTexture { animatedtexturevar $basetexture animatedtextureframenumvar $shot animatedtextureframerate 0 }
            ScriptModify { scriptFuncName VMTCallback_Shots resultVar $shot } } }''')
        self.assertEqual((live['shown'], row), (['LIVE_FRAME0'], 23))
        self.assertEqual((len(values), sinks), (368 + 96, {'$shot': (368 + 80, 'float')}))
        self.assertIn('"$shot" "0.000000"', text)
        self.assertNotIn('animatedtexture', text.casefold())

    def test_a_script_moves_an_image(self):
        live, row, (values, sinks, _) = self.read('''"UnlitTwoTexture" { "$basetexture" "a" "$texture2" "b" "$offset" "[0 0]" "Proxies" {
            ScriptModify { scriptFuncName VMTCallback_Move resultVar $offset }
            TextureTransform { translateVar $offset resultVar $basetexturetransform } } }''')
        self.assertEqual(sinks, {'$basetexturetransform': (368, 'matrix')})
        self.assertEqual(struct.unpack_from('<8f', values, 368), (1, 0, 0, 0, 0, 1, 0, 0))
        self.assertEqual(struct.unpack_from('<f', values, 368 + 76), (.5,))


class Names(unittest.TestCase):
    def digest(self, text):
        from port_preflight import _Proof

        with tempfile.TemporaryDirectory() as home:
            path = Path(home) / 'materials/a.vmt'
            path.parent.mkdir()
            path.write_text(text)
            return _Proof({}, None).source_digest(path, Path(home))

    def test_what_follows_the_game_is_part_of_the_name(self):
        text = '''"%s" { "$basetexture" "a" "$alpha" "1" "$translucent" "1" "Proxies" { %s { resultVar $alpha } } }'''
        for shader in ('UnlitTwoTexture', 'VertexLitGeneric'):
            vmt = text % (shader, 'WeaponChargeFraction')
            live = self.digest(vmt)
            self.assertEqual(self.digest(vmt), live)
            with mock.patch.object(port_vmt_live, 'identity', return_value=[]):
                self.assertNotEqual(self.digest(vmt), live)

    def test_a_material_without_such_values_keeps_its_name(self):
        for text in ('"VertexLitGeneric" { "$basetexture" "a" }',
                     '"VertexLitGeneric" { "$basetexture" "a" "Proxies" { EntityIDLightColor { resultVar $selfillumtint } } }',
                     '"UnlitTwoTexture" { "$basetexture" "a" "Proxies" { TextureScroll { textureScrollVar $basetexturetransform } } }'):
            self.assertEqual(port_vmt_live.identity(port_materials.parse_vmt(text)), [])


class Packages(unittest.TestCase):
    def test_a_package_with_a_program_module_is_read_and_a_compressed_one_is_not(self):
        with tempfile.TemporaryDirectory() as home:
            path = Path(home) / 'a.rpak'
            for flags, read in ((0, True), (1, True), (3, True), (1 << 8, False), (1 << 15, False)):
                head = bytearray(128)
                struct.pack_into('<4sHH', head, 0, b'RPak', 8, flags)
                struct.pack_into('<Q', head, 24, 128)
                struct.pack_into('<Q', head, 48, 128)
                path.write_bytes(head)
                with self.subTest(flags=flags):
                    if read:
                        self.assertEqual(port_vmt_live.packaged(path), {})
                    else:
                        self.assertRaises(AssertionError, port_vmt_live.packaged, path)


if __name__ == '__main__':
    unittest.main()

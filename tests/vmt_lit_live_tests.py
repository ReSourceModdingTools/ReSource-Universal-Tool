"""Lit model materials that follow the running game: which values, where they go in the buffer, and what is told."""
import struct
import sys
import unittest
from pathlib import Path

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


if __name__ == '__main__':
    unittest.main()

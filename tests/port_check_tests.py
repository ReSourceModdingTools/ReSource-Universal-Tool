"""What the port check says about the effects that installed mods start."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'modules/RePort/porting'))
import port_check  # noqa: E402
from resource_model.identity import asset_guid  # noqa: E402


def effect(name, material='', fallback='', model=''):
    renderers = [{'name': 'render_animated_sprites', 'payloadHex': ''}]
    if model:
        renderers.append({'name': 'Render models', 'payloadHex': model.encode().ljust(808, b'\0').hex()})
    return {'name': name, 'elements': [{'name': name, 'material': material, 'fallback': fallback, 'renderers': renderers}]}


def guids(*names):
    return {asset_guid(name) for name in names}


class Effects(unittest.TestCase):
    def causes(self, defined, provided, name='p_a'):
        return [(row['cause'], row['detail']) for row in port_check.undrawn({name: {'mod: a.rseq'}}, defined, provided)]

    def test_a_complete_effect_is_fine_in_every_way_to_name_a_material(self):
        for ending in ('.vmt', '.rson', ''):
            defined = {'p_a': (False, effect('P_a', 'fx\\glow' + ending))}
            self.assertEqual(self.causes(defined, guids('material/fx/glow_ptcu.rpak')), [])

    def test_the_games_own_effect_without_its_material(self):
        (cause, detail), = self.causes({'p_a': (False, effect('P_a', 'fx/glow.vmt'))}, set())
        self.assertIn("game's own effect", cause)
        self.assertEqual(detail, 'material/fx/glow_ptcu.rpak')

    def test_a_converted_effect_without_its_model(self):
        (cause, detail), = self.causes({'p_a': (True, effect('P_a', model='mdl/fx/wall.rmdl'))}, set())
        self.assertIn('converted effect', cause)
        self.assertEqual(detail, 'mdl/fx/wall.rmdl')

    def test_a_fallback_is_followed_and_an_effect_in_no_pak_is_named(self):
        defined = {'p_a': (True, effect('P_a', fallback='P_b')), 'p_b': (True, effect('P_b', 'fx/glow.vmt', fallback='P_a'))}
        self.assertEqual(self.causes(defined, set())[0][1], 'material/fx/glow_ptcu.rpak')
        self.assertEqual(self.causes({}, set()), [('effect is in no pak', 'p_a')])


if __name__ == '__main__':
    unittest.main()

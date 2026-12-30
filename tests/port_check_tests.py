"""What the port check says about the effects that installed mods start."""

from pathlib import Path
import sys
import types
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


class Materials(unittest.TestCase):
    def causes(self, port, original, sizes):
        return [cause for cause, _ in port_check.differences({'surface': 'metal', **port}, {'surface': 'metal', **original}, sizes)]

    def test_an_equal_material_is_fine_and_a_texture_that_the_new_shader_does_not_read_is_no_loss(self):
        old = {'textures': {'albedo': 1, 'cavity': 2}}
        self.assertEqual(self.causes({'textures': {'albedo': 3}}, old, {1: (512, 512, 10), 3: (512, 512, 10)}), [])

    def test_empty_small_and_short_textures_and_the_surface_are_named(self):
        old, sizes = {'textures': {'albedo': 1}}, {1: (512, 512, 10), 3: (256, 256, 9), 4: (512, 512, 1)}
        self.assertIn('empty', self.causes({'textures': {'albedo': 0}}, old, sizes)[0])
        self.assertIn('smaller', self.causes({'textures': {'albedo': 3}}, old, sizes)[0])
        self.assertIn('fewer mips', self.causes({'textures': {'albedo': 4}}, old, sizes)[0])
        self.assertIn('surface', self.causes({'textures': {'albedo': 1}, 'surface': 'default'}, old, sizes)[0])

    def test_the_original_is_the_closest_name_and_few_packages_hold_all(self):
        known = {port_check.key(port_check.tf2port.name_guid('material/models/a/gun_fix.rpak')): 1}
        found = port_check.originals(['material/ports/models/a/gun_sknp.rpak', 'material/other_sknp.rpak'], ['_fix'], known)
        self.assertEqual({name: row[0] for name, row in found.items()}, {'material/ports/models/a/gun_sknp.rpak': 'models/a/gun_fix'})
        self.assertEqual(port_check.few_packages({1: ['a', 'b'], 2: ['b'], 3: ['c']}, {1, 2, 3, 4}), {'b': {1, 2}, 'c': {3}})


class References(unittest.TestCase):
    def test_lost_assets_and_a_rig_that_kept_its_old_name_are_named(self):
        name = 'mdl/a/gun.rrig'
        good = {'type': 'arig', 'name': name, 'guid': port_check.tf2port.name_guid(name), 'dependencies': [], 'package': 'a.rpak'}
        installed = types.SimpleNamespace(known={port_check.key(good['guid']): good}, assets=[good, {**good, 'guid': '0x1'}, {**good, 'dependencies': ['0x2']}])
        self.assertEqual([row['cause'] for row in port_check.references(None, installed, None)[0]],
                         ['the game looks it up by a name that is not its own', 'asks for an asset that no pak has'])


class Images(unittest.TestCase):
    def test_slices_and_settings_are_compared_with_every_original_of_that_name(self):
        original = {'1': [({'flags': 48}, [1], 'a'), ({'flags': 0}, None, 'b')]}
        same = {'1': [({'flags': 48}, [1], 'c')], '2': [({'flags': 5}, None, 'd')]}
        self.assertEqual(port_check.image_differences(same, original), [])
        self.assertIn('stretches', port_check.image_differences({'1': [({'flags': 48}, [2], 'c')]}, original)[0][0])
        self.assertIn('flags 7 instead of 48', port_check.image_differences({'1': [({'flags': 7}, [1], 'c')]}, original)[0][1])

    def test_a_port_can_put_its_own_folder_before_the_name(self):
        from rui_retail_converter import sprite_hash

        image = sprite_hash('rui/borders/line')
        self.assertEqual(port_check.image_original('5', 'resource_hud/rui/borders/line', {image: []}), image)
        self.assertIsNone(port_check.image_original('5', 'resource_hud/other', {image: []}))


if __name__ == '__main__':
    unittest.main()

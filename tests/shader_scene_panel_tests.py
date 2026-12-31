"""A Titanfall 2 cockpit glass keeps the scene behind it: its shader tells it apart from an opaque surface."""

import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PORTING = ROOT / 'modules/RePort/porting'
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(PORTING), str(PORTING / 'shader_tool/converter-prototype')]

import import_unlit_trans_skn as unlit
import studio_skins


class Material(dict):
    interface = None


def material(resources, shader_type='skn'):
    data = Material(shaderType=shader_type)
    abi = {'resources': [{'name': name} for name in resources]}
    data.interface = {'stages': [{'stage': 'pixel', 'variants': [{'kind': 'standard', 'abi': abi}]}]}
    return data


class ScenePanels(unittest.TestCase):
    def test_a_shader_that_reads_the_scene_and_the_panel_mask_is_glass(self):
        glass = material([*unlit.SCENE_PANEL_INPUTS, 'normalTexture'])
        self.assertIs(unlit.unlit_trans_profile(glass), unlit.SCENE_PANEL)

    def test_one_of_the_two_inputs_is_not_enough(self):
        for name in unlit.SCENE_PANEL_INPUTS:
            self.assertIsNone(unlit.scene_panel_profile(material([name])))

    def test_other_materials_are_left_alone(self):
        self.assertIsNone(unlit.scene_panel_profile(material(unlit.SCENE_PANEL_INPUTS, 'wld')))
        self.assertIsNone(unlit.scene_panel_profile(Material(shaderType='skn')))

    def test_only_glass_that_hides_what_is_behind_it_is_drawn_first(self):
        glass = {'blendStates': unlit.TARGET_BLEND, 'glueFlags': '0x10000000', 'depthStencilFlags': '0x17'}
        self.assertTrue(unlit.keeps_scene_in_front(glass))
        for change in ({'blendStates': ['0xF0000000'] * 8}, {'glueFlags': '0x10000002'}, {'depthStencilFlags': '0x7'}):
            self.assertFalse(unlit.keeps_scene_in_front({**glass, **change}))
        self.assertFalse(unlit.keeps_scene_in_front({'shaderType': 'wldc'}))


class MeshOrder(unittest.TestCase):
    def model(self):
        """3 meshes; the 2 skins give slots 0 to 2 the materials 0 to 2, and 0, 1, 3."""
        S = studio_skins
        out = bytearray(1000)
        out[:8] = b'IDST\x36\0\0\0'
        parts, model, meshes, table, skins = 300, 316, 452, 740, 800
        struct.pack_into('<2i', out, S.PARTS, 1, parts)
        struct.pack_into('<i', out, parts + 4, 1)
        struct.pack_into('<i', out, parts + 12, model - parts)
        struct.pack_into('<2i', out, model + 76, 3, meshes - model)
        for at in range(3):
            struct.pack_into('<2i', out, meshes + 92 * at, at, model - meshes - 92 * at)
            struct.pack_into('<i', out, meshes + 92 * at + 32, at)
        struct.pack_into('<2I', out, S.TEXTURES, 4, table)
        for at in range(4):
            struct.pack_into(S.TEXTURE, out, table + 12 * at, 990 - table - 12 * at, 100 + at)
        struct.pack_into('<3I', out, S.SKINS, 3, 2, skins)
        struct.pack_into('<6H', out, skins, 0, 1, 2, 0, 1, 3)
        return bytes(out), model, meshes

    def test_the_glass_of_any_skin_comes_first_and_every_mesh_keeps_its_number(self):
        before, model, meshes = self.model()
        for glass in (102, 103):
            after = studio_skins.draw_first(before, {glass})
            rows = [struct.unpack_from('<2i', after, meshes + 92 * at) + struct.unpack_from('<i', after, meshes + 92 * at + 32) for at in range(3)]
            self.assertEqual([(slot, number) for slot, _, number in rows], [(2, 2), (0, 0), (1, 1)])
            self.assertEqual([meshes + 92 * at + back for at, (_, back, _) in enumerate(rows)], [model] * 3)
            self.assertEqual(studio_skins.draw_first(after, {glass}), after)

    def test_a_model_without_glass_stays_as_it_is(self):
        before, _, _ = self.model()
        self.assertEqual(studio_skins.draw_first(before, {7}), before)


if __name__ == '__main__':
    unittest.main()

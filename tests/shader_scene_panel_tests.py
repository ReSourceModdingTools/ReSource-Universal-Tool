"""A Titanfall 2 cockpit glass keeps the scene behind it: its shader tells it apart from an opaque surface."""

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PORTING = ROOT / 'modules/RePort/porting'
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(PORTING), str(PORTING / 'shader_tool/converter-prototype')]

import import_unlit_trans_skn as unlit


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


if __name__ == '__main__':
    unittest.main()

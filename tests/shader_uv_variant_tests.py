"""A Titanfall 2 shader that only differs in the UV set of its textures converts through the known layout."""

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PORTING = ROOT / 'modules/RePort/porting'
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(PORTING), str(PORTING / 'shader_tool/converter-prototype')]

import import_translucent_skn as translucent
from resource_model.identity import asset_guid


def guid(name):
    return asset_guid(f'shaderset/{name}.rpak')


def material(layout, shader):
    glue, rasterizer = sorted(layout.states)[0]
    return {
        **translucent.SHARED_STATE,
        **translucent.ZERO_LINKS,
        'shaderType': 'skn',
        'shaderSet': hex(shader),
        'features': '0x40D33E8F',
        'blendStates': translucent.SOURCE_BLEND,
        'glueFlags': glue,
        'rasterizerFlags': rasterizer,
        '$textures': dict.fromkeys(layout.source_roles, 'texture/a.rpak'),
        '$textureTypes': layout.source_roles,
    }


class UvVariants(unittest.TestCase):
    def test_the_known_guid_is_the_hash_of_its_name(self):
        for layout in translucent.LAYOUTS:
            self.assertEqual(guid(layout.wrapper.removesuffix('.msw')), layout.guid, layout.wrapper)

    def test_the_uv_set_of_each_texture_comes_from_the_name(self):
        layout = translucent.MASKED
        shader = guid('uberOpamTransUV210010Samp22222_skn')
        found = translucent.translucent_profile(material(layout, shader))[0]
        self.assertEqual(found.uv1_slots, {'0', '3'})
        self.assertEqual(found.slots, layout.slots)

    def test_a_known_shader_keeps_its_layout(self):
        layout = translucent.MASKED
        self.assertIs(translucent.translucent_profile(material(layout, layout.guid))[0], layout)

    def test_an_unknown_shader_that_fits_2_layouts_is_not_guessed(self):
        data = material(translucent.MASKED, 1) | {'glueFlags': '0x56000023', 'rasterizerFlags': '0x16'}
        self.assertIsNone(translucent.translucent_profile(data))

    def test_the_transform_is_carried_over(self):
        import struct

        source = struct.pack('<6f', 2, 0, 0, 2, 0.5, 0) + bytes(200)
        variant = translucent.uv_variant(translucent.MASKED, guid('uberOpamTransUV210010Samp22222_skn'))
        self.assertEqual(translucent.translucent_constants(source, 544, variant)[:24], source[:24])
        self.assertEqual(translucent.translucent_constants(source, 544, translucent.MASKED)[:24], bytes(24))


if __name__ == '__main__':
    unittest.main()

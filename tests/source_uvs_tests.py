"""The UVs of a source shader come from its own instructions."""

from pathlib import Path
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting/shader_tool'), str(ROOT / 'modules/RePort/porting/shader_tool/converter-prototype')]

import source_uvs

HEAD = '''//   float c_gameTime;                  // Offset:  300 Size:     4
//   float2 c_rcpRenderTargetSize;      // Offset:  464 Size:     8
// Input signature:
// TEXCOORD                 0   xy          0     NONE   float   xy
// TEXCOORD                 3   xyzw        1     NONE   float   xyzw
// SV_Position              0   xyzw        5      POS   float   xyz
// Output signature:
ps_5_0
dcl_temps 3
'''


class SourceUvTests(unittest.TestCase):
    def test_a_warp_is_added_to_a_scrolled_uv(self):
        found = source_uvs.translate(HEAD + '''dp2 r0.x, v0.xyxx, cb0[0].xyxx
mad r0.x, cb0[1].x, cb2[18].w, r0.x
mov r0.y, v0.y
sample_indexable(texture2d)(float,float,float,float) r0.zw, v0.xyxx, t19.zwxy, s2
mad r1.xy, r0.zwzz, cb0[5].xyxx, r0.xyxx
sample_indexable(texture2d)(float,float,float,float) r2.xyzw, r1.xyxx, t0.xyzw, s2
''', {'0', '19'})
        self.assertEqual(('input.uv.x', 'input.uv.y'), found['19'])
        self.assertEqual('(sampled19.x*sourceUvFields[5].x+(sourceUvFields[1].x*time+(input.uv.x*sourceUvFields[0].x+input.uv.y*sourceUvFields[0].y)))',
                         found['0'][0])
        self.assertEqual('(sampled19.y*sourceUvFields[5].y+input.uv.y)', found['0'][1])

    def test_a_screen_uv_keeps_the_divisor_of_each_axis(self):
        found = source_uvs.translate(HEAD + '''mul r2.xyzw, v5.xyxy, cb2[29].xxxy
sample_indexable(texture2d)(float,float,float,float) r1.xyz, r2.xyxx, t4.xyzw, s2
''', {'4'})
        self.assertEqual(('(input.position.x*inverseTargetSize.x)', '(input.position.y*inverseTargetSize.x)'), found['4'])

    def test_what_is_not_known_is_not_guessed(self):
        sample = 'sample_indexable(texture2d)(float,float,float,float) r1.xyz, r2.xyxx, t4.xyzw, s2\n'
        self.assertIsNone(source_uvs.translate(HEAD + 'mov r2.xy, v1.xyxx\n' + sample, {'4'}))
        self.assertIsNone(source_uvs.translate(HEAD + 'sincos r2.x, r2.y, v0.x\n' + sample, {'4'}))
        self.assertIsNone(source_uvs.translate(HEAD + 'mov r2.xy, v0.xyxx\nif_nz r0.x\n' + sample, {'4'}))
        self.assertIsNone(source_uvs.translate(HEAD + 'mov r2.xy, v0.xyxx\n' + sample, {'0', '4'}))

    def test_a_detail_texture_keeps_its_own_transform(self):
        text = HEAD + '''dp2 r1.x, v0.xyxx, cb0[3].xyxx
mad r1.x, cb0[4].x, cb2[18].w, r1.x
dp2 r1.y, v0.xyxx, cb0[3].zwzz
mad r1.y, cb0[4].y, cb2[18].w, r1.y
sample_indexable(texture2d)(float,float,float,float) r2.xyzw, v0.xyxx, t0.xyzw, s2
sample_indexable(texture2d)(float,float,float,float) r3.xyz, r1.xyxx, t14.xyzw, s2
'''
        with mock.patch.object(source_uvs, '_programs', lambda path: (text,)):
            lines = source_uvs.flags('detail', {'0': 'albedoTexture', '14': 'detailTexture'}, {'0': '0', '14': '14'}).decode()
        self.assertIn('#define RESOURCE_DETAIL_COLOR_UV sourceUv14', lines)
        self.assertIn('float2 sourceUv0 = float2(input.uv.x, input.uv.y);', lines)
        self.assertIn('sourceUvFields[4].y*time', lines)

    def test_a_transform_of_one_texture_does_not_move_the_others(self):
        text = HEAD + '''dp2 r1.x, v0.xyxx, cb0[0].xyxx
dp2 r1.y, v0.xyxx, cb0[0].zwzz
sample_indexable(texture2d)(float,float,float,float) r2.xyz, v0.xyxx, t0.xyzw, s2
sample_indexable(texture2d)(float,float,float,float) r3.xyz, r1.xyxx, t17.xyzw, s2
'''
        with mock.patch.object(source_uvs, '_programs', lambda path: (text,)):
            self.assertEqual([False, True, None], [source_uvs.moved('x', slot) for slot in ('0', '17', '4')])


class EntityTintTests(unittest.TestCase):
    HEAD = '''// cbuffer CBufModelInstance
//       float4 diffuseModulation;      // Offset:   96
// CBufModelInstance                 cbuffer      NA          NA            cb3      1
ps_5_0
sample_indexable(texture2d)(float,float,float,float) r0.xyz, v0.xyxx, t4.xyzw, s2
sample_indexable(texture2d)(float,float,float,float) r1.xyzw, v0.xyxx, t0.xyzw, s2
'''

    def test_the_textures_that_take_the_color_of_the_entity_are_found(self):
        both = 'mul r0.xyz, r0.xyzx, cb0[10].xyzx\nmul r0.xyz, r0.xyzx, cb3[6].xyzx\nmul r1.xyz, r1.xyzx, cb3[6].xyzx\n'
        self.assertEqual({'0', '4'}, source_uvs.entity_tints(self.HEAD + both))

    def test_the_opacity_of_the_entity_and_a_later_factor_are_no_tint(self):
        text = self.HEAD + '''mul r1.w, r1.w, cb3[6].w
mul r0.xyz, r0.xyzx, cb3[6].xyzx
mul r0.xyz, r0.xyzx, r1.wwww
mad r0.xyz, r1.xyzx, r2.xxxx, r0.xyzx
mul r0.xyz, r0.xyzx, r3.xxxx
'''
        self.assertEqual({'4'}, source_uvs.entity_tints(text))
        self.assertEqual(set(), source_uvs.entity_tints('ps_5_0\nmul r0.xyz, r0.xyzx, cb3[6].xyzx\n'))


class EmissiveRimTests(unittest.TestCase):
    def test_every_field_of_the_edge_fade_has_a_place_in_the_target_shader(self):
        from import_compatible_wld import EMISSIVE_RIM

        shader = (Path(source_uvs.__file__).parent / 'rigid-color-validation/rigid-color-ps.hlsl').read_text(encoding='utf-8').casefold()
        for name in EMISSIVE_RIM.values():
            self.assertIn(f'float {name} : packoffset(', shader)


if __name__ == '__main__':
    unittest.main()

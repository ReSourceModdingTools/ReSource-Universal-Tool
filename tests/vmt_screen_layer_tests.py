import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'foundation/scripts'))
import rut_paths  # noqa: E402

sys.path.insert(0, str(rut_paths.ROOT / 'modules/RePort/porting'))
import port_materials  # noqa: E402
import port_vmt_vgui as vgui  # noqa: E402

PANEL = '''UnlitTwoTexture { $basetexture "ui/icon" $texture2 "ui/haze" $translucent 1 $vertexalpha 1 %s
    Proxies { TextureScroll { textureScrollVar "$texture2transform" textureScrollRate 0.05 textureScrollAngle 135 texturescale 2 } } }'''


class ScreenLayer(unittest.TestCase):
    def read(self, more):
        return vgui.inspect_vgui(port_materials.parse_vmt(PANEL % more))

    def test_the_second_image_lies_on_the_screen(self):
        made = self.read('$screenspacecoordssquare2 1')
        self.assertEqual((made['SCREEN_OVERLAY'], made['MOVED_1']), (1, 1))

    def test_it_lies_on_the_panel_without_the_setting(self):
        for more in ('', '$screenspacecoordssquare2 0'):
            self.assertNotIn('SCREEN_OVERLAY', self.read(more))

    def test_both_kinds_compile(self):
        sys.path.insert(0, str(rut_paths.ROOT / 'modules/RePort/porting/shader_tool/converter-prototype'))
        from port_vmt_visual_math import shader_defines
        from windows_shader_compiler import compile_hlsl

        for more in ('', '$screenspacecoordssquare2 1'):
            values = self.read(more)
            program = values.pop('visual_program')
            values.pop('opacity')
            lines = ''.join(f'#define {k} ({v})\n' for k, v in {**values, 'GLOBAL_ALPHA': 1, 'TINT_R': 1, 'TINT_G': 1, 'TINT_B': 1}.items())
            self.assertTrue(compile_hlsl(vgui.SHADERS / 'vgui_layers_ps.hlsl', 'ps_5_0', preamble=(lines + shader_defines(program)).encode()))


if __name__ == '__main__':
    unittest.main()

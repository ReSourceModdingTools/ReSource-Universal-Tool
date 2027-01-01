"""A converted shader has the same name with every version of the Windows shader compiler."""

import ctypes as c
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(ROOT / 'modules/RePort/porting'),
                str(ROOT / 'modules/RePort/porting/shader_tool/converter-prototype')]

import import_compatible_wld  # noqa: E402
from shader_identity import shader_identity  # noqa: E402
import skinned_frame_policy as policy  # noqa: E402
import windows_shader_compiler as compiler  # noqa: E402

SOURCE = b'float4 main(float4 a : A) : SV_Target { float4 b = a * 2; return b + b * SCALE; }'
SKIP_OPTIMIZATION = 4  # D3DCOMPILE_SKIP_OPTIMIZATION: other bytes for the same source, like another version of the compiler


def other_compiler(library, data, profile):
    code, text = c.c_void_p(), c.c_void_p()
    compiler._d3d_compile(str(library))(c.create_string_buffer(data), len(data), None, None, None, b'main', profile.encode(),
                                        SKIP_OPTIMIZATION, 0, c.byref(code), c.byref(text))
    compiler.read_blob(text)
    return compiler.read_blob(code)


@unittest.skipUnless(sys.platform == 'win32', 'the shader compiler is a part of Windows')
class ShaderNames(unittest.TestCase):
    def other(self):
        return mock.patch.object(compiler, '_compile_bytes', other_compiler)

    def test_another_compiler_gives_the_same_name(self):
        make = lambda scale: compiler.compile_hlsl_bytes(SOURCE, 'ps_5_0', preamble=b'#define SCALE %d\n' % scale)
        here, changed = make(3), make(5)
        with self.other():
            there = make(3)
        self.assertNotEqual(bytes(here), bytes(there))
        self.assertEqual(shader_identity(here), shader_identity(there))
        self.assertNotEqual(shader_identity(here), shader_identity(changed))
        self.assertNotEqual(shader_identity(here, changed), shader_identity(changed, here))

    def test_a_define_of_the_mesh_counts_when_the_source_uses_it(self):
        used = b'#ifdef RESOURCE_MESH_NO_COLOR\nfloat4 main() : SV_Position { return 0; }\n#else\nfloat4 main(float4 c : COLOR0) : SV_Position { return c; }\n#endif\n'
        nested = b'#ifdef NEVER\n' + used + b'#endif\nfloat4 main() : SV_Position { return 1; }\n// RESOURCE_MESH_NO_COLOR\n'
        for source, counts in ((used, True), (nested, False)):
            plain = compiler.compile_hlsl_bytes(source, 'vs_5_0')
            with policy.vertex_color_profile(False) as noted:
                without = compiler.compile_hlsl_bytes(source, 'vs_5_0')
            self.assertEqual(shader_identity(plain) != shader_identity(without), counts)
            self.assertEqual(noted, ['vs_5_0'] * counts)

    def test_shader_files_have_the_same_names_in_every_folder(self):
        def files():
            with tempfile.TemporaryDirectory() as folder:
                for vsm in (False, True):
                    import_compatible_wld.write_world_depth(Path(folder), vsm)
                return sorted(p.relative_to(folder).as_posix() for p in Path(folder).rglob('*') if p.is_file())
        here = files()
        self.assertTrue(here)
        self.assertEqual(here, files())
        with self.other():
            self.assertEqual(here, files())


if __name__ == '__main__':
    unittest.main()

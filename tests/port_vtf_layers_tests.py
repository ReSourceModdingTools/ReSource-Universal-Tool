"""An animated texture ports with every frame and every mip, and the layer shaders read it as they read a still one."""

from pathlib import Path
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PORTING = ROOT / 'modules/RePort/porting'
sys.path[:0] = [str(p) for p in (ROOT / 'tests', ROOT / 'app/scripts', ROOT / 'foundation/scripts', PORTING, PORTING / 'shader_tool/converter-prototype')]

import port_vtf_atlas  # noqa: E402
from vtf_images_tests import vtf  # noqa: E402
from vtf_mips import NOMIP  # noqa: E402

PARAMETERS = dict(
    animation_fps=10, scroll_rate=0, scroll_angle=0, scroll_scale=1, noise_min=1, noise_max=1, layer_alpha=(1, 1),
    tint=(1, 1, 1), screenspace_square=False, secondary_animation_fps=4,
)


class Layers(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def build(self, *args, **more):
        data, images = vtf(*args, **more)
        source, target = self.folder / 'a.vtf', self.folder / 'a.dds'
        source.write_bytes(data)
        target.unlink(missing_ok=True)
        return port_vtf_atlas.build_atlas(source, target, srgb=True), target.read_bytes(), images

    def test_every_stored_mip_of_every_frame_is_kept(self):
        for fmt, dxgi in ((13, 72), (14, 75), (15, 78), (0, 29)):
            layout, dds, images = self.build(fmt, 16, 8, 5, frames=3)
            self.assertTrue(layout['layers'])
            self.assertEqual((layout['frame_count'], layout['atlas_mip_count']), (3, 5))
            self.assertEqual(struct.unpack_from('<5I', dds, 128), (dxgi, 3, 0, 3, 0))
            self.assertEqual(struct.unpack_from('<I', dds, 28)[0], 5)
            self.assertEqual(dds[148:], b''.join(images[frame, 0, 0, mip] for frame in range(3) for mip in range(5)))

    def test_a_texture_the_game_draws_without_mips_keeps_the_largest(self):
        layout, dds, images = self.build(13, 16, 8, 5, frames=3, flags=NOMIP)
        self.assertEqual((layout['atlas_mip_count'], struct.unpack_from('<I', dds, 28)[0]), (1, 1))
        self.assertEqual(dds[148:], b''.join(images[frame, 0, 0, 0] for frame in range(3)))

    def test_a_size_without_whole_blocks_is_decoded(self):
        layout, dds, _ = self.build(13, 6, 6, 3, frames=2)
        self.assertEqual(struct.unpack_from('<I', dds, 128)[0], 29)
        self.assertEqual(len(dds) - 148, 2 * 4 * (36 + 9 + 1))

    def test_more_frames_than_a_txtr_has_layers_become_an_atlas(self):
        layout, dds, _ = self.build(0, 2, 2, 1, frames=port_vtf_atlas.MAX_LAYERS + 1)
        self.assertNotIn('layers', layout)
        self.assertGreaterEqual(layout['columns'] * layout['rows'], layout['frame_count'])

    @unittest.skipUnless(sys.platform == 'win32', 'needs the Windows shader compiler')
    def test_the_layer_shaders_compile_for_both(self):
        from port_vmt_opaque_model import _color_wrapper, SHADERS
        from port_vmt_proxies import write_wrapper

        for frames in (3, port_vtf_atlas.MAX_LAYERS + 1):
            layout = self.build(0, 4, 4, 1, frames=frames)[0]
            for clamp in (False, True):
                layout = dict(layout, wrap_s=not clamp, wrap_t=clamp)
                write_wrapper(self.folder / 'shaderset', PARAMETERS, layout, secondary_atlas=layout)
                _color_wrapper(self.folder, SHADERS, dict(base_animation_fps=5), layout)


if __name__ == '__main__':
    unittest.main()

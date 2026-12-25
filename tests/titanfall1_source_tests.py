"""Models and lit materials of Source games that keep a model in several files, on made up data."""

from pathlib import Path
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'app/scripts'), str(ROOT / 'foundation/scripts')]
import port_materials  # noqa: E402
import porting_core  # noqa: E402
from resource_model.animations import encode_bone_section  # noqa: E402
from resource_model.companions import companion_files  # noqa: E402

LIT = '''"VertexLitGeneric" {
 "$basetexture" "a\\\\body_col"
 "$bumpmap" "a\\\\body_nml"
 "$reflectiontint" "a\\\\body_spc"
 "$selfillum" "%d"
 "$selfillummask" "a\\\\body_glw"
}'''


def vtf(fmt, data, width=4, height=4):
    head = bytearray(80)
    head[:4] = b'VTF\0'
    struct.pack_into('<III', head, 4, 7, 2, 80)
    struct.pack_into('<HHIH', head, 16, width, height, 0, 1)
    struct.pack_into('<I', head, 52, fmt)
    head[56] = 1
    struct.pack_into('<IBBH', head, 57, 0xFFFFFFFF, 0, 0, 1)
    return bytes(head) + data


class Titanfall1Source(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.dir = Path(temporary.name)

    def test_a_one_frame_section_holds_the_next_sample_too(self):
        track = (None, [[5], [-6], [7]])
        block = encode_bone_section(1, {0: {'rotation': track}})
        self.assertEqual(block, encode_bone_section(1, {0: {'rotation': (None, [[5, 5], [-6, -6], [7, 7]])}}))
        self.assertIn(struct.pack('<BBhh', 0, 2, 5, 5), block)

    def test_longer_sections_keep_their_samples(self):
        block = encode_bone_section(1, {0: {'rotation': (None, [[5, 6, 7]] * 3)}})
        self.assertEqual(block.count(struct.pack('<BBhhh', 0, 3, 5, 6, 7)), 3)

    def test_the_files_beside_a_model_are_found(self):
        for name in ('a.mdl', 'a.vvd', 'a.dx11.vtx', 'a.ani', 'a.phy', 'b.vvd', 'a.txt'):
            (self.dir / name).write_bytes(b'x')
        self.assertEqual({p.name for p in companion_files(self.dir / 'a.mdl')}, {'a.vvd', 'a.dx11.vtx', 'a.ani', 'a.phy'})

    def test_every_companion_is_an_input_not_an_unknown_file(self):
        for name in ('a.vvd', 'a.vvc', 'a.dx11.vtx', 'a.ani', 'a.phy'):
            (self.dir / name).write_bytes(b'x')
            row = porting_core.inspect_one(self.dir / name, 'apex-s3', root=self.dir)
            self.assertEqual((row['action'], row['status']), ('Companion', 'Ready'), name)

    def test_a_lit_material_names_every_map_it_reads(self):
        self.assertEqual(
            {name[-3:] for name in port_materials.vmt_references(LIT % 1)}, {'col', 'nml', 'spc', 'glw'}
        )
        self.assertEqual({name[-3:] for name in port_materials.vmt_references(LIT % 0)}, {'col', 'nml', 'spc'})

    def test_block_compressed_normal_maps_convert(self):
        for fmt, code, size in ((34, b'ATI2', 16), (35, b'ATI1', 8)):
            source = self.dir / f'{fmt}.vtf'
            source.write_bytes(vtf(fmt, bytes(range(size))))
            dds = porting_core.convert_vtf(source, self.dir / f'{fmt}.dds').read_bytes()
            self.assertEqual((dds[84:88], dds[128:]), (code, bytes(range(size))))


if __name__ == '__main__':
    unittest.main()

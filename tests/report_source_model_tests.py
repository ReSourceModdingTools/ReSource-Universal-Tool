"""Reading the models of older Source compilers, on made up data."""

import struct
import sys
import tempfile
import types
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'foundation/scripts')]
from resource_model.animations import AnimationError, _compressed_ik_sample_count  # noqa: E402
from resource_model.geometry import GeometryError, parse_vtx  # noqa: E402
from resource_model.material_search import model_material_names  # noqa: E402
from resource_model.rigs import _turned_box  # noqa: E402


def vtx(group_size, strip_size, *, used_flags=0, empty_flags=0):
    """1 mesh with 2 strip groups of 1 triangle, and 1 empty mesh."""
    head = struct.pack('<4iI4i', 7, 24, 0, 3, 5, 1, 0, 1, 36)
    out = bytearray(head + struct.pack('<2i', 1, 8) + struct.pack('<2i', 1, 8) + struct.pack('<2if', 2, 12, 0))
    out += struct.pack('<2iB', 2, 18, used_flags) + struct.pack('<2iB', 0, 0, empty_flags)
    groups = len(out)
    out += bytes(2 * group_size)
    for i in range(2):
        at = groups + i * group_size
        strip = len(out)
        out += struct.pack('<4ihB2i', 3, 0, 3, 0, 1, 1, 0, 0).ljust(strip_size, b'\0')
        vertices = len(out)
        for v in range(3):
            out += struct.pack('<4BH3B', 0, 0, 0, 1, 3 * i + v, 0, 0, 0)
        indices = len(out)
        out += struct.pack('<3H', 0, 1, 2)
        struct.pack_into('<6iB', out, at, 3, vertices - at, 3, indices - at, 1, strip - at, 0)
    return bytes(out)


class StripTables(unittest.TestCase):
    def test_both_record_sizes_in_version_49(self):
        for sizes in ((25, 27), (33, 35)):
            with self.subTest(sizes):
                used, empty = parse_vtx(vtx(*sizes), source_version=49).bodyparts[0][0][0].meshes
                self.assertEqual([group.vertex_ids for group in used], [(0, 1, 2), (3, 4, 5)])
                self.assertEqual(empty, [])

    def test_unset_flags_of_an_empty_mesh(self):
        parse_vtx(vtx(25, 27, used_flags=2, empty_flags=0x47), source_version=49)
        with self.assertRaises(GeometryError):
            parse_vtx(vtx(25, 27, used_flags=0x47), source_version=49)


class FootLocks(unittest.TestCase):
    def test_window_past_the_second_cycle(self):
        self.assertEqual(_compressed_ik_sample_count(23, 22, 1.0, 4.5), 78)
        for window in ((0.5, 0.25), (0.0, float('nan')), (0.0, 1e30)):
            with self.assertRaises(AnimationError):
                _compressed_ik_sample_count(23, 0, *window)


class Hitboxes(unittest.TestCase):
    @staticmethod
    def box(low, high, angles=(0, 0, 0), radius=0):
        return struct.pack('<2i3f3fi3ff4i', 0, 0, *low, *high, 0, *angles, radius, 0, 0, 0, 0)

    def test_plain_turned_and_capsule(self):
        self.assertIsNone(_turned_box(self.box((-1, -2, -3), (1, 2, 3))))
        low, high = _turned_box(self.box((-1, -2, -3), (1, 2, 3), (0, 90, 0)))
        for got, want in zip((*low, *high), (-2, -1, -3, 2, 1, 3)):
            self.assertAlmostEqual(got, want, places=5)
        self.assertEqual(_turned_box(self.box((0, 0, 0), (0, 0, 8), radius=2)), ((-2, -2, -2), (2, 2, 10)))


class Materials(unittest.TestCase):
    def test_missing_material_keeps_its_first_folder(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / 'materials/b').mkdir(parents=True)
            (root / 'materials/b/skin.vmt').write_text('"VertexLitGeneric" {}')
            model = types.SimpleNamespace(version=49, material_dirs=['', 'a\\', 'b\\'], materials=['skin', 'gone'])
            absent = []
            names = model_material_names(model, root / 'models/x.mdl', absent=absent)
            self.assertEqual((names, absent), (['b/skin', 'a/gone'], ['gone']))


if __name__ == '__main__':
    unittest.main()

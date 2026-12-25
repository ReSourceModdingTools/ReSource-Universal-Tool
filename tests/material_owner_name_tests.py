"""A material that is compiled differently for its owning meshes gets a name of its own."""

from itertools import product
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation' / 'scripts'), str(ROOT / 'modules' / 'RePort' / 'porting')]

from porting_core import _owner_suffix  # noqa: E402


class OwnerName(unittest.TestCase):
    def test_every_shader_variant_has_its_own_name(self):
        rows = [
            {'_material_frame_encoding': frame, '_material_vertex_color': color}
            for frame, color in product(('packed', 'float32'), (False, None))
        ]
        self.assertEqual(len({_owner_suffix(row) for row in rows}), len(rows))

    def test_a_plain_material_keeps_its_name(self):
        self.assertEqual(_owner_suffix({}), '')


if __name__ == '__main__':
    unittest.main()

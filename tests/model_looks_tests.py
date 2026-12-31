"""Looks as extra skins: old skin numbers stay, each look repeats all skins of the model, and every skin has a name.

Usage: python tests/model_looks_tests.py
"""

from pathlib import Path
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('foundation/scripts', 'modules/RePort/porting')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import bc7_blocks  # noqa: E402
import model_looks  # noqa: E402
import port_camos  # noqa: E402
import studio_skins  # noqa: E402


def studio(rows, names):
    """A model with the materials body (GUID 1), eye (2) and red eye (3)."""
    data = bytearray(0x100)
    data[:8] = b'IDST\x36\0\0\0'
    table = len(data)
    data += bytes(12)
    struct.pack_into(studio_skins.TEXTURE, data, table, len(data) - table, 1)
    data += b'body\0\0\0\0'
    types = len(data)
    data += b'\1\0\0\0'
    struct.pack_into('<III', data, studio_skins.TYPES, types, 1, table)
    struct.pack_into('<III', data, studio_skins.SKINS, 2, 0, len(data))
    struct.pack_into('<I', data, studio_skins.LENGTH, len(data))
    return studio_skins.set_skins(data, [('eye', 2, 0), ('red', 3, 0)], rows, names)


class Looks(unittest.TestCase):
    def test_each_look_repeats_every_skin(self):
        old = studio([(0, 1), (0, 2)], ['weak spot'])
        new = model_looks._with_looks(old, ['White', 'Black'], {1: {'White': ('body_w', 10), 'Black': ('body_b', 11)}})
        self.assertEqual(studio_skins.skins(new), [(0, 1), (0, 2), (3, 1), (3, 2), (4, 1), (4, 2)])
        self.assertEqual(studio_skins.skin_names(new), ['', 'weak spot', 'White', 'White, weak spot', 'Black', 'Black, weak spot'])
        self.assertEqual(studio_skins.textures(new), [('body', 1), ('eye', 2), ('red', 3), ('body_w', 10), ('body_b', 11)])

    def test_weak_spot_colors_stay_behind_all_looks(self):
        """The script that shows a color adds it to the skin the model wears, so each color has every look."""
        old = studio([(0, 1), (0, 2)], ['weakspot_red'])
        new = model_looks._with_looks(old, ['White'], {1: {'White': ('body_w', 10)}})
        self.assertEqual(studio_skins.skins(new), [(0, 1), (3, 1), (0, 2), (3, 2)])
        self.assertEqual(studio_skins.skin_names(new), ['', 'White', 'weakspot_red', 'weakspot_red_White'])

    def test_a_model_gets_the_rules_that_change_the_most_of_it(self):
        ion, prime = ({'models': {n}, 'looks': looks, 'materials': {}} for n, looks in (('ion', ['A', 'B']), ('prime', ['C'])))
        choose = model_looks._rules_of
        self.assertEqual(choose('mdl/x/prime.rmdl', [2, 1], [ion, prime]), [prime])
        self.assertEqual(choose('mdl/x/arms_ion.rmdl', [2, 1], [ion, prime]), [ion])
        self.assertEqual(choose('mdl/x/other.rmdl', [0, 0], [ion, prime]), [])
        with self.assertRaisesRegex(ValueError, 'Name it in one'):
            choose('mdl/x/hatch.rmdl', [1, 1], [ion, prime])
        together = [{'models/ion.mdl', 'models/Hatch.mdl'}, {'models/ion.mdl', 'models/hatch.mdl', 'models/prime.mdl'}]
        self.assertEqual(choose('mdl/x/hatch.rmdl', [1, 1], [ion, prime], together), [ion])
        self.assertEqual(choose('mdl/x/hatch.rmdl', [1, 2], [ion, prime], together), [prime])
        with self.assertRaisesRegex(ValueError, 'Name it in one'):
            choose('mdl/x/hatch.rmdl', [1, 1], [ion, prime], together[1:])

    def test_a_skin_without_a_name_is_refused(self):
        with self.assertRaisesRegex(ValueError, 'needs its own name'):
            studio([(0, 1), (0, 2)], [''])


class Camos(unittest.TestCase):
    def test_only_a_slot_that_a_mesh_draws_with_gets_camos(self):
        model = bytearray(studio([(0, 1), (1, 1)], ['camo']))
        part = len(model)
        model += struct.pack('<4i', 0, 1, 1, studio_skins.PART) + bytes(studio_skins.MODEL + studio_skins.MESH)
        struct.pack_into('<2i', model, part + studio_skins.PART + 76, 1, studio_skins.MODEL)  # 1 mesh, slot 0
        struct.pack_into('<2i', model, studio_skins.PARTS, 1, part)
        self.assertEqual(studio_skins.mesh_slots(model), {0})
        eye = '0x0000000000000002'
        self.assertEqual(port_camos.model_camo_family(bytes(model), {eye: {'glueFlags': '0x40000'}}), [(1, {eye})])


class Bc7(unittest.TestCase):
    def test_a_written_block_reads_back(self):
        flat = [(40, 90, 200, 255)] * 16
        ramp = [(i * 8, 40 + i * 8, 90, 255) for i in range(16)]
        for texels in (flat, ramp):
            packed = [int.from_bytes(bytes(t), 'little') for t in texels]
            back = [struct.unpack('4B', struct.pack('<I', t)) for t in bc7_blocks.decode_block(bc7_blocks.encode_block(packed))]
            self.assertLessEqual(max(abs(a - b) for x, y in zip(texels, back) for a, b in zip(x, y)), 6)


if __name__ == '__main__':
    unittest.main()

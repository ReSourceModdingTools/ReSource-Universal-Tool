"""RePort reads the header, surface tables and bind pose sequence of Apex studio layouts 12.1 to 12.3."""

from pathlib import Path
import struct
import sys
from types import SimpleNamespace
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'modules/RePort/porting'))
from resource_model.animations import Animation, blend_grid_size, parse_rseq, Sequence, write_rseq  # noqa: E402
from resource_model.bvh4_relocation import _surface_ids  # noqa: E402
from resource_model.modern_model import as_layout12_1, embed_sequences, studio_layout  # noqa: E402


def model(size, fields=()):
    data = bytearray(2048)
    struct.pack_into('<4si', data, 0, b'IDST', 54)
    struct.pack_into('<i', data, {520: 404, 524: 408}[size], size)
    for at, value in fields:
        struct.pack_into('<i', data, at, value)
    return bytes(data)


def bind_pose(blends):
    return Sequence(
        'ref', scalars={68: 1, 72: 1}, weights=[1.0], blends=blends,
        animations=[Animation('@ref', 30.0, 0x20000, 1, [bytes(2)])] if blends else [],
    )  # fmt: skip


class LaterApexModels(unittest.TestCase):
    def test_header_with_1_more_number(self):
        self.assertEqual(studio_layout(model(520)), '12.1')
        self.assertEqual(studio_layout(model(524)), '12.2 or 12.3')
        self.assertIsNone(studio_layout(model(524)[:300]))
        view, left_out = as_layout12_1(model(524, [(404, 7), (412, 1111), (520, 2222)]))
        self.assertEqual(struct.unpack_from('<i', view, 404)[0], 524)
        self.assertEqual(struct.unpack_from('<i', view, 408)[0], 1111)
        self.assertEqual(struct.unpack_from('<2i', view, 516), (2222, 0))
        self.assertEqual(left_out, {'unknown_header_number': 7})
        self.assertEqual(as_layout12_1(model(520)), (model(520), {}))

    def test_events_of_an_unknown_size_are_left_out(self):
        data = model(524, [(192, 1), (196, 1024), (1024 + 24, 3), (1024 + 28, 208)])
        view, left_out = as_layout12_1(data)
        self.assertEqual(left_out, {'events': 3})
        self.assertEqual(struct.unpack_from('<2i', view, 1024 + 24), (0, 0))

    def test_surface_ids_come_from_the_first_skin(self):
        surfaces = [{'surface_id': 1, 'flags': 0}, {'surface_id': 0, 'flags': 0}]
        table = [[(5, 5, 0), (6, 9, 2)], [(5, 5, 0), (7, 7, 2)], [(5, 5, 0), (6, 9, 2)]]
        ids, report = _surface_ids(SimpleNamespace(surfaces=surfaces, groups=[{'surface_rows': table}]))
        self.assertEqual(ids, [(6, 9, 2), (5, 5, 0)])
        self.assertEqual(report, {'variants': 3, 'variants_left_out': 1})
        ids, report = _surface_ids(SimpleNamespace(surfaces=surfaces, groups=[{'surface_rows': None}]))
        self.assertEqual((ids, report['variants']), ([(0, 0, 0)] * 2, 0))

    def test_bind_pose_that_counts_0_blends(self):
        data = bytearray(write_rseq(bind_pose([0])))
        struct.pack_into('<i', data, 56, 0)
        self.assertEqual(blend_grid_size(data), 1)
        read = parse_rseq(bytes(data), 1)
        self.assertEqual((read.blends, read.animations[0].frames), ([0], 1))

    def test_sequence_without_an_animation_keeps_a_valid_grid(self):
        blob = write_rseq(bind_pose([]))
        self.assertEqual(parse_rseq(blob, 1).blends, [])
        output = bytearray(1024)
        embed_sequences(output, [blob, blob], 1)
        count, table = struct.unpack_from('<2i', output, 192)
        self.assertEqual(count, 2)
        for base in (table, table + 208):
            grid = base + struct.unpack_from('<i', output, base + 60)[0]
            descriptor = base + struct.unpack_from('<i', output, grid)[0]
            self.assertEqual(output[descriptor : descriptor + 52], bytes(52))
            self.assertLessEqual(descriptor + 52, len(output))


if __name__ == '__main__':
    unittest.main()

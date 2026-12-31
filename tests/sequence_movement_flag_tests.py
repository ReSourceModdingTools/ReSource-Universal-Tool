"""The game reads the frame movement of an animation only with its flag. Without it, any value can stand in that field.
Usage: python tests/sequence_movement_flag_tests.py"""

import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/RePort/porting'))
from resource_model import animations  # noqa: E402

MOVE = ((1.0, 1.0, 1.0, 1.0), [[0, 1, 2, 3], [0] * 4, [0] * 4, [0] * 4])


def sequence(flags, movement):
    animation = animations.Animation('walk', 30.0, flags, 4, [bytes(4)], movement=movement)
    return animations.Sequence('walk', weights=[1.0], animations=[animation], blends=[0])


class MovementFlag(unittest.TestCase):
    def descriptor(self, data):
        return struct.unpack_from('<i', data, struct.unpack_from('<i', data, 60)[0])[0]

    def test_index_without_the_flag_is_not_read(self):
        data = bytearray(animations.write_rseq(sequence(0, None)))
        struct.pack_into('<i', data, self.descriptor(data) + 28, 0x7FFFFFF0)
        self.assertIsNone(animations.parse_rseq(bytes(data), 1).animations[0].movement)

    def test_index_with_the_flag_is_read(self):
        data = animations.write_rseq(sequence(0x40000, MOVE))
        scales, axes = animations.parse_rseq(data, 1).animations[0].movement
        self.assertEqual((scales, axes.interval), (MOVE[0], 128))

    def test_a_still_animation_of_0_frames_per_second_is_kept(self):
        still = animations.Animation('hold', 0.0, 0, 4, [bytes(4)])
        data = animations.write_rseq(animations.Sequence('hold', weights=[1.0], animations=[still], blends=[0]))
        self.assertEqual(animations.parse_rseq(data, 1).animations[0].fps, 0.0)

    def test_the_written_flag_follows_the_movement(self):
        for flags, movement in ((0, MOVE), (0x40000, None)):
            data = animations.write_rseq(sequence(flags, movement))
            written = struct.unpack_from('<i', data, self.descriptor(data) + 12)[0]
            self.assertEqual(bool(written & 0x40000), movement is not None)


if __name__ == '__main__':
    unittest.main()

"""Titanfall 2's cloak look in the shaders of the target game, on small made up programs. No game needed."""

import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import source_cloak as cloak  # noqa: E402

VALUES = {'brighten': 1.25, 'brighten_add': 0.5, 'desaturate': 0.75}
S3, TF2 = (tuple(map(cloak.bits, w)) for w in ((0.2126, 0.7152, 0.0722, 0.0), (0.299, 0.587, 0.114, 0.0)))


def row(opcode, *operands):
    return [opcode | (1 + len(operands)) << 24, *operands]


def program(rows, kind=0):
    words = [kind << 16 | 0x50, 0, *(w for r in rows for w in r)]
    words[1] = len(words)
    data = b'SHEX' + struct.pack('<I', 4 * len(words)) + struct.pack('<%dI' % len(words), *words)
    return b'DXBC' + bytes(16) + struct.pack('<4I', 1, 36 + len(data), 1, 36) + data


def constant(line, swizzle):
    return 0x208006 | swizzle << 4, 1, line


def post(weights):
    """strength = 1 - alpha; if (0 < strength) { grey = dot(colour, weights); the 3 constants }"""
    return program([
        row(cloak.TEMPS, 2),
        row(cloak.ADD, 0x100012, 1, 0x8010003A, 0x41, 0, 0x4001, cloak.bits(1)),
        row(cloak.LT, 0x100022, 1, 0x4001, 0, 0x10000A, 1),
        row(cloak.IF, 0x10001A, 1),
        row(cloak.DP3, 0x100042, 1, 0x100246, 0, 0x4002, *weights),
        row(cloak.MAD, 0x100072, 0, 0x100246, 0, *constant(4, 0xAA), *constant(4, 0xFF)),
        row(cloak.MUL, 0x100082, 1, 0x10002A, 1, *constant(5, 0xFF)),
        row(cloak.ENDIF),
        row(cloak.RET)])


def mask(scale=0.5, low=0.25):
    factor = 0x20800A, 1, 0
    return program([
        row(cloak.TEMPS, 1),
        row(cloak.MUL, 0x100012, 0, 0x10000A, 0, 0x10000A, 0),
        row(cloak.MAD, 0x100022, 0, *factor, 0x4001, cloak.bits(scale), 0x4001, cloak.bits(low)),
        row(cloak.MUL, 0x102082, 0, 0x10001A, 0, 0x10000A, 0),
        row(cloak.MOV, 0x102072, 0, 0x4002, 0, 0, 0, 0),
        row(cloak.RET)])


class Post(unittest.TestCase):
    def setUp(self):
        self.stock = cloak.code(post(S3))[2]
        self.made = cloak.code(cloak.patched_post(post(S3), VALUES, TF2))[2]

    def test_the_stock_step_stays_whole_behind_the_new_one(self):
        self.assertEqual(self.made[1], self.stock[1])
        self.assertEqual(self.made[-7:], self.stock[2:])

    def test_the_new_step_has_the_values_and_weights_of_the_source(self):
        new = self.made[2:-7]
        self.assertEqual([cloak.op(r) for r in new], [cloak.LT, cloak.IF, cloak.MOV, cloak.DP3, cloak.MAD, cloak.MUL, cloak.MOV, cloak.ENDIF])
        self.assertEqual(tuple(new[3][-4:]), TF2)
        self.assertEqual(cloak.setting_reads(new), [])
        self.assertEqual(new[4][-10:], [0x4002, *[cloak.bits(1.25)] * 4, 0x4002, *[cloak.bits(0.5)] * 4])
        self.assertEqual(new[5][-5:], [0x4002, *[cloak.bits(0.75)] * 4])

    def test_the_new_step_only_runs_for_a_negative_strength_in_its_own_register(self):
        flag = self.stock[0][1]
        self.assertEqual(self.made[0][1], flag + 1)
        self.assertEqual(self.made[2][1:], [0x100012, flag, 0x10000A, 1, 0x4001, 0])
        self.assertEqual(self.made[3][1:], [0x10000A, flag])

    def test_every_instruction_states_its_own_length(self):
        for r in self.made:
            self.assertEqual(r[0] >> 24 & 127, len(r))

    def test_a_program_without_a_cloak_step_keeps_its_bytes(self):
        plain = program([row(cloak.TEMPS, 1), row(cloak.RET)])
        self.assertIs(cloak.patched_post(plain, VALUES, TF2), plain)
        self.assertIsNone(cloak.luma(plain))
        self.assertEqual(cloak.luma(post(TF2)), TF2)


class Mask(unittest.TestCase):
    def test_a_marked_draw_mirrors_the_stock_alpha_above_1(self):
        stock, made = (cloak.code(p)[2] for p in (mask(), cloak.patched_mask(mask())))
        self.assertEqual(made[1:5], stock[1:5])
        test, branch, scaled, mirrored = made[5:9]
        self.assertEqual(cloak.number(test[4]), cloak.MARK / 2)
        self.assertEqual(branch[2], stock[0][1])
        for factor in (0.0, 0.3, 1.0):
            self.assertLessEqual(factor, cloak.MARK / 2)  # the test is a strict one
            self.assertAlmostEqual((factor + cloak.MARK) * cloak.number(scaled[7]) + cloak.number(scaled[9]), factor * 0.5 + 0.25)
        self.assertEqual(cloak.number(mirrored[-1]), 2.0)
        self.assertEqual(made[-1], stock[-1])

    def test_another_program_is_refused(self):
        with self.assertRaises(ValueError):
            cloak.patched_mask(post(S3))

    def test_the_1_pixel_program_of_the_exports_is_written(self):
        with tempfile.TemporaryDirectory() as held:
            folder, dest = Path(held), Path(held) / 'made'
            (folder / 'a.msw').write_bytes(b'head' + mask() + b'pad')
            (folder / 'b.msw').write_bytes(program([row(cloak.RET)], kind=1) + mask())
            cloak.build_mask(folder, dest)
            self.assertEqual(dest.read_bytes(), cloak.patched_mask(mask()))
            (folder / 'c.msw').write_bytes(mask(scale=0.75))
            with self.assertRaises(ValueError):
                cloak.build_mask(folder, dest)


if __name__ == '__main__':
    unittest.main()

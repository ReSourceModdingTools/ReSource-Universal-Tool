"""The skins the camo step adds to a model have names, as the engine follows the name of every skin without a check.

Usage: python tests/skin_name_tests.py
"""

from pathlib import Path
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('foundation/scripts', 'modules/RePort/porting')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import source_customization  # noqa: E402
from studio_skins import skin_names  # noqa: E402


def model(skins, names):
    out = bytearray(548)
    struct.pack_into('<4si', out, 0, b'IDST', 54)
    texture = len(out)
    out += bytes(24)
    for i in range(2):
        struct.pack_into('<iQ', out, texture + 12 * i, len(out) - texture - 12 * i, i + 1)
        out += b'body_sknp\0' if i else b'head_sknp\0'
    types = len(out)
    out += bytes([4, 4])
    out += bytes(-len(out) % 4)
    skin_at = len(out)
    for row in skins:
        out += struct.pack('<2H', *row)
    table = len(out)
    out += bytes(4 * len(names))
    for i, name in enumerate(names):
        struct.pack_into('<i', out, table + 4 * i, len(out))
        out += name.encode() + b'\0'
    struct.pack_into('<3i', out, 204, types, 2, texture)
    struct.pack_into('<3i', out, 224, 2, len(skins), skin_at)
    struct.pack_into('<i', out, 80, len(out))
    return bytes(out)


class CamoSkins(unittest.TestCase):
    def test_every_skin_has_a_name(self):
        metadata = {f'0x{guid:016x}': {'glueFlags': '0x40000', 'shaderType': 'sknp'} for guid in (1, 2)}
        new = model([(0, 1), (1, 0)], ['elite'])
        self.assertEqual(skin_names(new), ['', 'elite'])
        for family in range(2):
            new, _ = source_customization.append_skin_families(new, metadata, layer_count=3, namespace='test', base_family=family)
        self.assertEqual(skin_names(new), ['', 'elite', 'skin2', 'skin3', 'skin4', 'skin5'])
        at = struct.unpack_from('<i', new, 232)[0]
        rows = [struct.unpack_from('<2H', new, at + 4 * i) for i in range(6)]
        self.assertEqual(rows[:2], [(0, 1), (1, 0)])
        self.assertEqual(len(set(rows)), 6)


if __name__ == '__main__':
    unittest.main()

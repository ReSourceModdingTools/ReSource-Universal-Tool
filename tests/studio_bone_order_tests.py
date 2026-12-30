"""The bone name list of a compiled model is in the order both games search it in. Needs a built remdl.exe."""

from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from studio_break_tests import box, only, remdl  # noqa: E402

NAMES = ['root', 'jaw_end', 'jawB', 'jaw', 'JawA', 'j^b', 'jb', '[x', 'x_1', 'xa']
BONE_COUNT = 0xA0


def names_in_order(model, by_name, bone_bytes):
    data = model.read_bytes()
    count, table, order = (struct.unpack_from('<i', data, x)[0] for x in (BONE_COUNT, BONE_COUNT + 4, by_name))
    names = []
    for bone in range(table, table + count * bone_bytes, bone_bytes):
        start = bone + struct.unpack_from('<i', data, bone)[0]
        names.append(data[start : data.index(b'\0', start)])
    return [names[x] for x in data[order : order + count]]


class BoneOrder(unittest.TestCase):
    def test_lower_case_byte_order(self):
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            nodes = ''.join(f'{i} "{name}" {i - 1}\n' for i, name in enumerate(NAMES))
            pose = ''.join(f'{i} 0 0 0 0 0 0\n' for i in range(len(NAMES)))
            mesh = box().replace('0 "root" -1\n', nodes).replace('time 0\n0 0 0 0 0 0 0\n', 'time 0\n' + pose)
            (folder / 'box.smd').write_text(mesh, encoding='utf-8', newline='\n')
            lines = ['$modelname "test/box.mdl"', '$cdmaterials "test"', '$body "body" "box.smd"']
            lines += [f'$bonemerge "{name}"' for name in NAMES] + ['$sequence "idle" "box.smd"']
            (folder / 'box.qc').write_text('\n'.join(lines) + '\n', encoding='utf-8')
            result = remdl('compile', '--target', 'both', '--out', folder / 'built', folder / 'box.qc')
            self.assertEqual(result.returncode, 0, result.stderr)
            for suffix, by_name, bone_bytes in (('.mdl', 0x160, 244), ('.rmdl', 0x164, 184)):
                with self.subTest(suffix=suffix):
                    # bytes.lower folds A-Z only, as the games do.
                    found = names_in_order(only(folder / 'built', suffix), by_name, bone_bytes)
                    self.assertEqual(found, sorted((x.encode() for x in NAMES), key=bytes.lower))


if __name__ == '__main__':
    unittest.main()

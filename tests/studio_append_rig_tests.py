"""$append of a .rrig keeps its bones, IK chains and pose parameters, also those with an empty range. Needs a built remdl.exe."""

from pathlib import Path
import os
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
REMDL = Path(os.environ.get('REMDL', ROOT / 'modules/ReMDL/studio/bin/remdl.exe'))
LEG = ('root', 'thigh', 'knee', 'foot')
SKELETON = '\n'.join(['version 1', 'nodes', *(f'{i} "{name}" {i - 1}' for i, name in enumerate(LEG)), '%s',
                      'end', 'skeleton', 'time 0', *(f'{i} {8 if i else 0} {i % 2} 0 0 0 0' for i in range(len(LEG))),
                      '%s', 'end', ''])


def compile_rig(folder, name, qc):
    (folder / f'{name}.qc').write_text(f'$modelname "{name}.mdl"\n{qc}', encoding='utf-8')
    subprocess.run([REMDL, 'compile-rig', '--out', folder, folder / f'{name}.qc'], check=True, capture_output=True)
    return (folder / f'{name}.rrig').read_bytes()


def number(rig, at):
    return struct.unpack_from('<i', rig, at)[0]


class AppendRig(unittest.TestCase):
    def test_new_bone_on_existing_rig(self):
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            (folder / 'leg.smd').write_text((SKELETON % ('', '')).replace('\n\n', '\n'))
            (folder / 'more.smd').write_text(SKELETON % ('4 "blade" 3', '4 1 2 3 0 0 0'))
            original = compile_rig(folder, 'original', '$rig "leg.smd"\n$poseparameter "aim" -45 45\n$poseparameter "head_yaw" 0 0\n'
                                   '$ikchain "leg" "foot" knee 0 1 0\n')
            self.assertEqual(number(original, 0x124), 1)
            self.assertEqual(number(original, 0x134), 2)
            made = compile_rig(folder, 'made', '$rig "more.smd"\n$append "original.rrig"\n')
            self.assertEqual(number(made, 0xa0), len(LEG) + 1)
            self.assertEqual(number(made, 0x124), number(original, 0x124), 'IK chains')
            self.assertEqual(number(made, 0x134), number(original, 0x134), 'pose parameters')


if __name__ == '__main__':
    unittest.main()

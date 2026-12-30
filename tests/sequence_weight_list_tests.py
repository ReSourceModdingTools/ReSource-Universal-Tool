"""A written sequence tells how many bones its weight list has, like Respawn's. The QC test needs a built remdl.exe."""

from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/RePort/porting'))
from resource_model import animations  # noqa: E402

REMDL = Path(os.environ.get('REMDL', ROOT / 'modules/ReMDL/studio/bin/remdl.exe'))
SKELETON = ('version 1\nnodes\n0 "root" -1\n1 "middle" 0\n2 "tip" 1\nend\nskeleton\n'
            'time 0\n0 0 0 0 0 0 0\n1 8 0 0 0 0 0\n2 8 0 0 0 0 0\nend\n')


def listed_bones(data):
    weights, modifiers = (struct.unpack_from('<i', data, at)[0] for at in (156, 184))
    return (modifiers - weights) / 4


class WeightList(unittest.TestCase):
    @unittest.skipUnless(REMDL.is_file(), 'remdl.exe is not built')
    def test_compiled(self):
        for options, names in (('', []), ('activitymodifier first activitymodifier second', ['first', 'second'])):
            with self.subTest(options=options), tempfile.TemporaryDirectory() as temporary:
                folder = Path(temporary)
                (folder / 'rig.smd').write_text(SKELETON)
                (folder / 'a.qc').write_text('$modelname "a.mdl"\n$rig "rig.smd"\n'
                                             f'$sequence "move" "rig.smd" {{ fps 30 {options} }}\n')
                done = subprocess.run([REMDL, 'compile-animation', '--out', folder / 'out', folder / 'a.qc'],
                                      capture_output=True, text=True)
                self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
                data = next((folder / 'out').rglob('*.rseq')).read_bytes()
                self.assertEqual(listed_bones(data), 3)
                parsed = animations.parse_rseq(data, 3)
                self.assertEqual([name for name, _ in parsed.modifiers], names)

    @unittest.skipUnless(REMDL.is_file(), 'remdl.exe is not built')
    def test_ported(self):
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            (folder / 'rig.smd').write_text(SKELETON)
            (folder / 'a.qc').write_text('$modelname "a.mdl"\n$rig "rig.smd"\n$sequence "move" "rig.smd" { fps 30 }\n')
            subprocess.run([REMDL, 'compile-animation', '--out', folder / 'out', folder / 'a.qc'], check=True, capture_output=True)
            sequence = animations.parse_rseq(next((folder / 'out').rglob('*.rseq')).read_bytes(), 3)
        for modifiers in ([], [('first', False), ('second', True)]):
            with self.subTest(modifiers=modifiers):
                sequence.modifiers = modifiers
                sequence.pose_keys = [0.0, 1.0]
                data = animations.write_rseq(sequence)
                self.assertEqual(listed_bones(data), 3)
                again = animations.parse_rseq(data, 3)
                self.assertEqual((again.modifiers, list(again.weights)), (modifiers, list(sequence.weights)))


if __name__ == '__main__':
    unittest.main()

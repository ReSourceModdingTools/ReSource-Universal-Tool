"""The box of a compiled sequence covers what its poses move, because the game culls with it."""
import os
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
REMDL = os.environ.get('REMDL') or str(ROOT / 'modules/ReMDL/studio/bin/remdl.exe')
NODES = 'version 1\nnodes\n0 "root" -1\n1 "arm" 0\nend\nskeleton\n'
REST = 'time 0\n0 0 0 0 0 0 0\n1 0 0 10 0 0 0\n'
FAR = 'time 1\n0 0 0 0 0 0 0\n1 0 -100 10 0 0 0\n'
MESH = 'triangles\nskin\n' + ''.join(
    f'1 {x} {y} {z} 0 0 1 {u} {v} 1 1 1\n' for x, y, z, u, v in ((-3, 0, 10, 0, 0), (3, 0, 10, 1, 0), (0, 0, 14, 0, 1))) + 'end\n'


def box(data, sequence=0):
    values = struct.unpack_from('<6f', data, sequence + 0x20)
    return values[:3], values[3:]


@unittest.skipUnless(Path(REMDL).is_file(), 'build ReMDL first')
class SequenceBounds(unittest.TestCase):
    def build(self, command, qc, *options):
        folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        (folder / 'rest.smd').write_text(NODES + REST + 'end\n')
        (folder / 'mesh.smd').write_text(NODES + REST + 'end\n' + MESH)
        (folder / 'move.smd').write_text(NODES + REST + FAR + 'end\n')
        (folder / 'a.qc').write_text(qc)
        run = subprocess.run([REMDL, command, *options, '--out', str(folder / 'out'), str(folder / 'a.qc')],
                             capture_output=True, text=True)
        self.assertEqual(run.returncode, 0, run.stderr)
        return [path for path in (folder / 'out').rglob('*') if path.is_file()]

    def test_animation_only_source(self):
        files = self.build('compile-animation', '$modelname "a.mdl"\n$rig "rest.smd"\n$sequence "m" "move.smd" { fps 30 }\n')
        low, high = box(next(path for path in files if path.suffix == '.rseq').read_bytes())
        # SMD -Y is forward (+X) in the game; the joint moved 100 units there and reaches 10 around itself.
        for got, want in zip((*low, *high), (-10, -10, -10, 110, 10, 20)):
            self.assertAlmostEqual(got, want, places=2)

    def test_models_of_both_games_use_the_mesh(self):
        qc = '$modelname "a.mdl"\n$body "b" "mesh.smd"\n$sequence "m" "move.smd" { fps 30 }\n'
        for target, suffix, table in (('apex-s3', '.rmdl', None), ('tf2', '.mdl', 0xc4)):
            with self.subTest(target=target):
                data = next(p for p in self.build('compile', qc, '--target', target) if p.suffix == suffix).read_bytes()
                start = struct.unpack_from('<i', data, table or 0xc4)[0]
                low, high = box(data, start)
                for got, want in zip((*low, *high), (0, -3, 10, 100, 3, 14)):
                    self.assertAlmostEqual(got, want, places=2)


if __name__ == '__main__':
    unittest.main()

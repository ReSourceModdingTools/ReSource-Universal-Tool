"""The engine finds the animation of every compiled sequence, in a model and in its own file. Needs a built remdl.exe."""

from pathlib import Path
import os
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
REMDL = Path(os.environ.get('REMDL', ROOT / 'modules/ReMDL/studio/bin/remdl.exe'))
FRAMES = {'first': 31, 'second': 9}
NODES = 'version 1\nnodes\n0 "root" -1\n1 "tip" 0\nend\nskeleton\n'
CORNERS = ('0 0 0 0 0 0 1 0 0 1 0 1', '0 8 0 0 0 0 1 1 0 1 0 1', '0 0 8 0 0 0 1 0 1 1 0 1')


def skeleton(frames):
    return NODES + ''.join(f'time {i}\n0 0 0 {i * .25} 0 0 {i * .01}\n1 8 0 0 0 {i * .02} 0\n' for i in range(frames)) + 'end\n'


def text(data, at):
    return data[at:data.index(b'\0', at)].decode('latin-1')


def animation(data, sequence):
    """Season 3's lookup (r5apex 0x1401c8ad0): a base pointer means 16-bit indices into the model's animation table."""
    i32 = lambda place: struct.unpack_from('<i', data, place)[0]
    base, blend = i32(sequence), sequence + i32(sequence + 0x3c)
    if not base:
        return sequence + i32(blend)
    model = sequence + base
    index = struct.unpack_from('<h', data, blend)[0]
    return model + i32(model + 0xbc) + 0x34 * (index if 0 <= index < i32(model + 0xb8) else 0)


class EmbeddedSequence(unittest.TestCase):
    def compile(self, command, pattern):
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            (folder / 'rig.smd').write_text(skeleton(1))
            (folder / 'mesh.smd').write_text(skeleton(1) + 'triangles\nskin\n' + '\n'.join(CORNERS) + '\nend\n')
            for name, frames in FRAMES.items():
                (folder / f'{name}.smd').write_text(skeleton(frames))
            head = '$rig "rig.smd"\n' if command == 'compile-animation' else '$body "body" "mesh.smd"\n'
            (folder / 'a.qc').write_text('$modelname "a.mdl"\n' + head + ''.join(
                f'$sequence "{name}" "{name}.smd" {{ fps 30 }}\n' for name in FRAMES))
            target = ['--target', 'apex-s3'] if command == 'compile' else []
            run = subprocess.run([REMDL, command, *target, '--out', folder / 'out', folder / 'a.qc'], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            return [path.read_bytes() for path in sorted((folder / 'out').rglob(pattern))]

    def check(self, data, sequence):
        i32 = lambda place: struct.unpack_from('<i', data, place)[0]
        name = text(data, sequence + i32(sequence + 4))
        found = animation(data, sequence)
        self.assertEqual(i32(found + 16), FRAMES[name], f'{name}: the engine reads other data as its animation')
        return name

    def test_in_model(self):
        data, = self.compile('compile', '*.rmdl')
        count, start = struct.unpack_from('<2i', data, 0xc0)
        self.assertEqual({self.check(data, start + 0xd0 * i) for i in range(count)}, set(FRAMES))

    def test_in_own_file(self):
        files = self.compile('compile-animation', '*.rseq')
        self.assertEqual({self.check(data, 0) for data in files}, set(FRAMES))


if __name__ == '__main__':
    unittest.main()

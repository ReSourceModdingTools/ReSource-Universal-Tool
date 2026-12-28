"""Collision that moves with the animation, built the way the game's own animated models have it: the header lists the
bones, each has a physics solid with its name and a triangle tree in its own space. Needs a built remdl.exe."""

from pathlib import Path
import json
import os
import re
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
REMDL = Path(os.environ.get('REMDL', ROOT / 'modules/ReMDL/studio/bin/remdl.exe'))
CUBE = [(0, 2, 1), (1, 2, 3), (4, 5, 6), (5, 7, 6), (0, 1, 4), (1, 5, 4), (2, 6, 3), (3, 6, 7), (0, 4, 2), (2, 4, 6), (1, 3, 5), (3, 7, 5)]


def run(*arguments):
    return subprocess.run([REMDL, *arguments], capture_output=True, text=True)


def boxes(folder, parents, size=lambda bone: 8, flat=(), target='apex-s3', options=('--bvh', 'bones'), extra=''):
    """Compiles 1 box per bone, 100 units apart. parents: per bone its parent."""
    lines = ['version 1', 'nodes', *(f'{i} "b{i}" {parent}' for i, parent in enumerate(parents)), 'end', 'skeleton', 'time 0',
             *(f'{i} {(i - max(parent, 0)) * 100} 0 0 0 0 0' for i, parent in enumerate(parents)), 'end', 'triangles']
    for bone in range(len(parents)):
        for face in CUBE:
            lines.append('paint_sknp')
            for corner in face:
                x, y, z = (size(bone) * (corner >> axis & 1) for axis in range(3))
                lines.append(f'0 {bone * 100 + x} {y} {0 if bone in flat else z} 0 0 1 0 0 1 {bone} 1')
    (folder / 'mesh.smd').write_text('\n'.join([*lines, 'end', '']))
    (folder / 'm.qc').write_text('$modelname "test/m.mdl"\n$cdmaterials "models/test"\n$body "b" "mesh.smd"\n' + extra)
    return run('compile', '--target', target, *options, '--out', folder / 'out', folder / 'm.qc')


def followers(model, field=488):
    count, at = struct.unpack_from('<2i', model, field)
    return list(struct.unpack_from(f'<{count}i', model, at))


def solids(folder):
    text = next((folder / 'out').rglob('*.phy')).read_bytes().decode('latin1')
    return re.findall(r'solid \{\s*"index" "\d+"\s*"name" "([^"]+)"', text)


def tree(folder):
    path = next((folder / 'out').rglob('*.rmdl'))
    result = run('bvh-inspect', path)
    assert result.returncode == 0, result.stderr
    return path.read_bytes(), json.loads(result.stdout)


class BoneCollision(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)

    def built(self, *arguments, **options):
        result = boxes(self.folder, *arguments, **options)
        self.assertEqual(result.returncode, 0, result.stderr)
        return *tree(self.folder), result.stderr

    def test_each_bone_carries_its_part(self):
        for parents in ([-1, -1, -1], [-1, 0, 1], [-1]):
            with self.subTest(parents=parents), tempfile.TemporaryDirectory() as temporary:
                self.folder = Path(temporary)
                model, data, _ = self.built(parents)
                count = len(parents)
                self.assertEqual(followers(model), list(range(count)))
                self.assertEqual(sorted(solids(self.folder)), [f'b{i}' for i in range(count)])
                self.assertEqual(data['mainGroup'], 0 if count == 1 else -1)
                self.assertNotIn(b'bone_followers', model)
                bones, names = struct.unpack_from('<i', model, 0xa4)[0], solids(self.folder)
                for bone in range(count):
                    row = bones + 184 * bone
                    self.assertEqual(names[struct.unpack_from('<i', model, row + 0xa0)[0]], f'b{bone}')
                    group = data['native']['groups'][struct.unpack_from('<i', model, row + 0xb4)[0]]
                    self.assertEqual({round(value, 3) for value in group['floatVertices']}, {-8, 0, 8}, 'in the space of its bone, turned to the axes of the game')
                    self.assertEqual(len(group['floatVertices']), len(CUBE) * 9)

    def test_server_calculates_the_bones_it_uses(self):
        """The game reads the place of a followed bone without a check, so a bone the server skips is a crash."""
        chain = [-1, 0, 1, -1]
        cases = {'followers': (('--bvh', 'bones'), '', 0x80000, [0, 1, 2, 3]),
                 'hitbox': ((), '$hbox 0 b1 0 0 0 8 8 8\n', 0x100, [0, 1]),
                 'attachment': ((), '$attachment "spot" "b2" 0 0 0\n', 0x200, [0, 1, 2])}
        for target, stride, field in (('apex-s3', 184, 0x94), ('tf2', 244, 0xb8)):
            for name, (options, extra, flag, expected) in cases.items():
                if target == 'tf2' and options:
                    continue
                with self.subTest(target=target, use=name), tempfile.TemporaryDirectory() as temporary:
                    result = boxes(Path(temporary), chain, target=target, options=options, extra=extra)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    model = next(path for path in (Path(temporary) / 'out').rglob('*') if path.suffix in ('.rmdl', '.mdl')).read_bytes()
                    count, bones = struct.unpack_from('<2i', model, 0xa0)
                    flags = [struct.unpack_from('<I', model, bones + stride * bone + field)[0] for bone in range(count)]
                    self.assertEqual([bone for bone in range(count) if flags[bone] & flag], expected)

    def test_flat_part(self):
        model, data, _ = self.built([-1, -1], flat=[1])
        self.assertEqual(followers(model), [0, 1])

    def test_more_parts_than_the_engine_moves(self):
        parents = [-1, *([0] * 39)]
        model, data, notes = self.built(parents, size=lambda bone: 8 + bone)
        self.assertEqual(len(followers(model)), 32)
        self.assertEqual(sum(len(group['floatVertices']) for group in data['native']['groups']), 40 * len(CUBE) * 9, 'nothing is lost')
        self.assertIn('8 small parts', notes)

    def test_decompiled_and_compiled_again(self):
        first, data, _ = self.built([-1, 0, 0])
        result = run('decompile', '--out', self.folder / 'source', next((self.folder / 'out').rglob('*.rmdl')))
        self.assertEqual(result.returncode, 0, result.stderr)
        qc = next((self.folder / 'source').rglob('*.qc'))
        self.assertIn('$bonefollowers "b0" "b1" "b2"', qc.read_text())
        result = run('compile', '--target', 'apex-s3', '--out', self.folder / 'again', qc)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(followers(next((self.folder / 'again').rglob('*.rmdl')).read_bytes()), followers(first))
        result = run('compile', '--target', 'tf2', '--out', self.folder / 'titanfall2', qc)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(followers(next((self.folder / 'titanfall2').rglob('*.mdl')).read_bytes(), 468), followers(first))

    def test_refused(self):
        self.assertNotEqual(boxes(self.folder, [-1, 0], target='both').returncode, 0)
        self.assertNotEqual(boxes(self.folder, [-1] * 33).returncode, 0, '33 separate bones')


if __name__ == '__main__':
    unittest.main()

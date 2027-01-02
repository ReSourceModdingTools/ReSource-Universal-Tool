"""The collision a QC states reaches the tree inside the model, which stops players, shots and traces in Season 3.
Needs a built remdl.exe."""

from pathlib import Path
import json
import struct
import tempfile
import unittest

from studio_bone_collision_tests import CUBE, boxes, run, tree


def hulls(folder, parents, moved=(0, 0, 0), size=8, per_bone=1):
    """per_bone boxes on each bone, as the collision mesh of the model that boxes() makes."""
    lines = ['version 1', 'nodes', *(f'{i} "b{i}" {parent}' for i, parent in enumerate(parents)), 'end', 'skeleton', 'time 0',
             *(f'{i} {(i - max(parent, 0)) * 100} 0 0 0 0 0' for i, parent in enumerate(parents)), 'end', 'triangles']
    for bone in range(len(parents)):
        for part in range(per_bone):
            for face in CUBE:
                lines.append('hull')
                for corner in face:
                    x, y, z = (size * (corner >> axis & 1) + moved[axis] for axis in range(3))
                    lines.append(f'0 {bone * 100 + x} {y + part * 20} {z} 0 0 1 0 0 1 {bone} 1')
    (folder / 'hull.smd').write_text('\n'.join([*lines, 'end', '']))


def points(leaf):
    """The corners of a hull in the space of its tree, in units."""
    convex = leaf['convex']
    words = [value - 65536 if value > 32767 else value for value in convex['vertices']]
    return [tuple(words[i + axis] * convex['scale'] * 65536 + convex['origin'][axis] for axis in range(3)) for i in range(0, len(words), 3)]


class AuthoredCollision(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.top = Path(temporary.name)

    def built(self, parents, extra, options=(), **shape):
        self.folder = Path(tempfile.mkdtemp(dir=self.top))
        hulls(self.folder, parents, **shape)
        result = boxes(self.folder, parents, options=options, extra=extra)
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stderr

    def test_a_solid_belongs_to_the_whole_model(self):
        for parts in (1, 2, 9):
            with self.subTest(parts=parts):
                self.built([-1], '$staticprop\n$surfaceprop metal\n$contents grate\n$collisionmodel "hull.smd" {\n $concave\n}\n', per_bone=parts)
                model, data = tree(self.folder)
                self.assertEqual((data['mainGroup'], data['traceGroup']), (0, 0), 'shots on a static prop ask for the second')
                native = data['native']
                self.assertEqual(len(native['groups']), 1)
                self.assertEqual([leaf['kind'] for leaf in native['groups'][0]['leaves']], [8] * parts)
                self.assertEqual([row['name'] for row in native['surfaces']], ['metal'])
                self.assertEqual(native['contents'], [8])
                found = [point for leaf in native['groups'][0]['leaves'] for point in points(leaf)]
                self.assertEqual(len(found), 8 * parts)
                low, high = struct.unpack_from('<3f', model, 0x1f0), struct.unpack_from('<3f', model, 0x1fc)
                for axis in range(3):
                    self.assertAlmostEqual(min(point[axis] for point in found), low[axis], delta=0.01)
                    self.assertAlmostEqual(max(point[axis] for point in found), high[axis], delta=0.01)

    def test_a_solid_of_a_joint_moves_with_its_bone(self):
        self.built([-1, 0, 1], '$surfaceprop metal\n$jointsurfaceprop b1 flesh\n$jointcontents b2 grate\n$collisionjoints "hull.smd" {\n $concave\n}\n', per_bone=2)
        model, data = tree(self.folder)
        native = data['native']
        self.assertEqual((data['mainGroup'], data['traceGroup']), (-1, -1))
        self.assertEqual({row['bone']: row['group'] for row in native['boneGroups']}, {'b0': 0, 'b1': 1, 'b2': 2})
        bones = struct.unpack_from('<i', model, 0xa4)[0]
        self.assertEqual([struct.unpack_from('<i', model, bones + 184 * bone + 0xb4)[0] for bone in range(3)], [0, 1, 2])
        for bone, (surface, contents) in enumerate((('metal', 1), ('flesh', 1), ('metal', 8))):
            leaves = native['groups'][bone]['leaves']
            self.assertEqual(len(leaves), 2)
            row = native['surfaces'][leaves[0]['convex']['triangles'][0]['surface']]
            self.assertEqual((row['name'], native['contents'][row['contents']]), (surface, contents))
            self.assertLess(max(abs(value) for leaf in leaves for point in points(leaf) for value in point), 30, 'in the space of its bone')

    def test_collision_far_from_the_origin(self):
        self.built([-1], '$staticprop\n$collisionmodel "hull.smd"\n', moved=(5000, -3000, 900))
        model, _ = tree(self.folder)
        low, high = struct.unpack_from('<3f', model, 0x1f0), struct.unpack_from('<3f', model, 0x1fc)
        self.assertEqual([round(b - a, 2) for a, b in zip(low, high)], [8, 8, 8])

    def test_a_model_without_collision_is_named(self):
        self.assertIn('test/m.mdl has no collision', self.built([-1], ''))
        self.assertNotIn('has no collision', self.built([-1], '', options=('--bvh', 'none')))

    def test_a_tree_made_from_the_mesh(self):
        self.built([-1], '$staticprop\n$surfaceprop metal\n', options=('--bvh', 'render'))
        _, data = tree(self.folder)
        self.assertEqual((data['mainGroup'], data['traceGroup']), (0, 0))
        self.assertIn('metal', json.dumps(data))

    def test_decompiled_and_compiled_again(self):
        self.built([-1, 0], '$collisionjoints "hull.smd"\n')
        first = next((self.folder / 'out').rglob('*.rmdl'))
        result = run('decompile', '--out', self.folder / 'source', first)
        self.assertEqual(result.returncode, 0, result.stderr)
        result = run('compile', '--target', 'apex-s3', '--out', self.folder / 'again', next((self.folder / 'source').rglob('*.qc')))
        self.assertEqual(result.returncode, 0, result.stderr)
        again = json.loads(run('bvh-inspect', next((self.folder / 'again').rglob('*.rmdl'))).stdout)
        before = json.loads(run('bvh-inspect', first).stdout)
        self.assertEqual(again['native']['boneGroups'], before['native']['boneGroups'])
        self.assertEqual([points(leaf) for group in again['native']['groups'] for leaf in group['leaves']],
                         [points(leaf) for group in before['native']['groups'] for leaf in group['leaves']])


if __name__ == '__main__':
    unittest.main()

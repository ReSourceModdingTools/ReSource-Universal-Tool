"""Shapes that shipped Season 3 and TF|2 models have and that ReMDL's own output never has: a collision file with another
checksum or a damaged edge list, solids that hang on nothing, 2 slots with 1 material, an attachment without a name, a mesh that only a lower LOD draws,
and an empty animation in the middle of an additive blend. Each is made here by patching a compiled model. Needs a built
remdl.exe."""

from pathlib import Path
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


def smd(materials=(), angle=0.0):
    lines = ['version 1', 'nodes', '0 "root" -1', 'end', 'skeleton', 'time 0', f'0 0 0 0 0 0 {angle}', 'end']
    if materials:
        lines.append('triangles')
        for number, material in enumerate(materials):
            for face in CUBE:
                lines.append(material)
                for corner in face:
                    x, y, z = (8 * (corner >> axis & 1) for axis in range(3))
                    lines.append(f'0 {x + 20 * number} {y} {z} 0 0 1 0 0')
        lines.append('end')
    return '\n'.join([*lines, ''])


class ShippedModels(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)
        (self.folder / 'mesh.smd').write_text(smd(['a', 'b']))

    def build(self, extra='', target='apex-s3', qc=None, out='out'):
        if qc is None:
            qc = self.folder / 'm.qc'
            qc.write_text('$modelname "test/m.mdl"\n$cdmaterials "models/test"\n$body "b" "mesh.smd"\n' + extra)
        result = run('compile', '--target', target, '--out', self.folder / out, qc)
        self.assertEqual(result.returncode, 0, result.stderr)
        return next(path for path in (self.folder / out).rglob('*.*mdl'))

    def decompile(self, model):
        result = run('decompile', '--out', self.folder / 'again', model)
        self.assertEqual(result.returncode, 0, result.stderr)
        return next((self.folder / 'again').rglob('*.qc')), result.stderr

    def patch(self, path, change):
        data = bytearray(path.read_bytes())
        change(data)
        path.write_bytes(data)

    def test_collision_file_with_another_checksum(self):
        model = self.build('$collisionmodel "mesh.smd" {\n $mass 5\n}\n')
        physics = model.with_suffix('.phy')
        self.patch(physics, lambda data: struct.pack_into('<I', data, 12, 0x12345678))
        qc, notes = self.decompile(model)
        self.assertIn('$collisionmodel', qc.read_text())
        self.assertIn('checksum', notes)
        physics.write_bytes(physics.read_bytes() + bytes(16))
        result = run('decompile', '--out', self.folder / 'other', model)
        self.assertNotEqual(result.returncode, 0, 'a collision file of another size')
        self.assertIn('m.phy', result.stderr)

    def test_damaged_edge_list(self):
        for damage in ('values', 'range'):
            with self.subTest(damage), tempfile.TemporaryDirectory() as folder:
                self.folder = Path(folder)
                (self.folder / 'mesh.smd').write_text(smd(['a', 'b']))
                model = self.build('$collisionmodel "mesh.smd" {\n $mass 5\n}\n')
                body = 20

                def change(data):
                    found = 0
                    for at in range(body, len(data) - 0x40, 4):
                        points, faces, edges = (struct.unpack_from('<I', data, at + field)[0] for field in (0x18, 0x28, 0x38))
                        table, = struct.unpack_from('<Q', data, at + 0x30)
                        if points == 8 and 6 <= faces <= 12 and 12 <= edges <= 72 and body + table + 4 * edges <= len(data):
                            found += 1
                            if damage == 'values':
                                data[body + table:body + table + 4 * edges] = b'\xfe' * (4 * edges)
                            else:
                                struct.pack_into('<Q', data, at + 0x30, len(data) - 8)
                    self.assertGreater(found, 0)
                self.patch(model.with_suffix('.phy'), change)
                qc, notes = self.decompile(model)
                self.assertIn('edge list', notes)
                self.build(qc=qc, out='second')

    def test_solids_that_hang_on_nothing(self):
        lines = (self.folder / 'mesh.smd').read_text().replace('0 "root" -1', '0 "root" -1\n1 "arm" 0') \
            .replace('0 0 0 0 0 0 0.0', '0 0 0 0 0 0 0\n1 20 0 0 0 0 0').split('\n')
        lines = ['1' + line[1:] if line.startswith('0 2') and line.count(' ') == 8 else line for line in lines]
        mesh = '\n'.join(lines)
        for parent, constraints in (('', 1), (' $jointparent "arm" "arm"\n', 0)):
            for target in ('tf2', 'apex-s3'):
                with self.subTest(parent=parent, target=target), tempfile.TemporaryDirectory() as folder:
                    self.folder = Path(folder)
                    (self.folder / 'mesh.smd').write_text(mesh)
                    model = self.build('$collisionjoints "mesh.smd" {\n $mass 5\n $rootbone "root"\n' + parent + '}\n', target)
                    for step in range(2):
                        data = b''.join(path.read_bytes() for path in model.parent.glob('m.*'))
                        self.assertEqual((data.count(b'solid {'), data.count(b'ragdollconstraint {')), (2, constraints), step)
                        if step == 0:
                            model = self.build(qc=self.decompile(model)[0], target=target, out='second')

    def test_unstated_root_and_concave_joints_stay(self):
        lines = (self.folder / 'mesh.smd').read_text().replace('0 "root" -1', '0 "root" -1\n1 "arm" 0') \
            .replace('0 0 0 0 0 0 0.0', '0 0 0 0 0 0 0\n1 20 0 0 0 0 0').split('\n')
        mesh = '\n'.join('1' + line[1:] if line.startswith('0 2') and line.count(' ') == 8 else line for line in lines)
        # In the last case the root is below the other joint in the skeleton: only the parents say so.
        for options, root, concave, constraints in (
                (' $rootbone "root"\n', b'root', 0, 1), (' $concaveperjoint\n', b'', 1, 1),
                (' $concaveperjoint\n $jointparent "arm" "arm"\n', b'', 1, 0),
                (' $jointparent "arm" "arm"\n $jointparent "root" "arm"\n', b'', 0, 1)):
            for target in ('tf2', 'apex-s3'):
                with self.subTest(options=options, target=target), tempfile.TemporaryDirectory() as folder:
                    self.folder = Path(folder)
                    (self.folder / 'mesh.smd').write_text(mesh)
                    model, seen = self.build('$collisionjoints "mesh.smd" {\n $mass 5\n' + options + '}\n', target), []
                    for step in range(2):
                        data = b''.join(path.read_bytes() for path in model.parent.glob('m.*'))
                        seen.append(data[data.index(b'solid {'):].split(b'\0')[0])
                        self.assertIn(b'"rootname" "' + root + b'"', seen[-1])
                        self.assertEqual((seen[-1].count(b'"concave" "1"'), seen[-1].count(b'ragdollconstraint {')),
                                         (concave, constraints), step)
                        if step == 0:
                            model = self.build(qc=self.decompile(model)[0], target=target, out='second')
                    self.assertEqual(seen[0].split(b'"volume"')[0], seen[1].split(b'"volume"')[0])

    def test_solid_properties_stay(self):
        mesh = (self.folder / 'mesh.smd').read_text()
        for lines, wanted in (('$surfaceprop "metal"\n$collisionmodel "mesh.smd" { $mass 5 }\n', ('metal', 1, 0, 0)),
                              ('$surfaceprop "metal"\n$collisionmodel "mesh.smd" { $mass 5 $surfaceprop "wood" $inertia 10 '
                               '$damping 0.5 $rotdamping 2 }\n', ('wood', 10, .5, 2))):
            for target in ('tf2', 'apex-s3'):
                with self.subTest(wanted=wanted, target=target), tempfile.TemporaryDirectory() as folder:
                    self.folder = Path(folder)
                    (self.folder / 'mesh.smd').write_text(mesh)
                    model = self.build(lines, target)
                    for step in range(2):
                        data = b''.join(path.read_bytes() for path in model.parent.glob('m.*'))
                        text = data[data.index(b'solid {'):].split(b'}')[0].decode()
                        got = dict(re.findall(r'"([^"]*)" "([^"]*)"', text))
                        self.assertEqual((got['surfaceprop'], *(float(got[key]) for key in ('inertia', 'damping', 'rotdamping'))),
                                         wanted, step)
                        if step == 0:
                            model = self.build(qc=self.decompile(model)[0], target=target, out='second')

    def test_one_material_in_two_slots(self):
        model = self.build()

        def change(data):
            count, table = struct.unpack_from('<2i', data, 0xd0)
            self.assertEqual(count, 2)
            size = 16
            name = table + struct.unpack_from('<i', data, table)[0]
            struct.pack_into('<i', data, table + size, name - table - size)
            data[table + size + 4:table + 2 * size] = data[table + 4:table + size]
        self.patch(model, change)
        qc, _ = self.decompile(model)
        self.assertEqual(struct.unpack_from('<i', self.build(qc=qc, out='second').read_bytes(), 0xd0)[0], 2)

    def test_attachment_without_a_name(self):
        model = self.build('$attachment "eye" "root" 1 2 3\n')

        def change(data):
            count, table = struct.unpack_from('<2i', data, 0xf4)
            self.assertEqual(count, 1)
            data[table + struct.unpack_from('<i', data, table)[0]] = 0
        self.patch(model, change)
        qc, _ = self.decompile(model)
        again = self.build(qc=qc, out='second').read_bytes()
        count, table = struct.unpack_from('<2i', again, 0xf4)
        self.assertEqual((count, again[table + struct.unpack_from('<i', again, table)[0]]), (1, 0))

    def test_mesh_only_a_lower_lod_draws(self):
        (self.folder / 'low.smd').write_text(smd(['a', 'glow']))
        model = self.build('$lod 30 {\n replacemodel "mesh.smd" "low.smd"\n}\n')
        data = model.read_bytes()
        self.assertEqual(struct.unpack_from('<i', data, 0xd0)[0], 3)
        qc, _ = self.decompile(model)
        low = next((self.folder / 'again').rglob('*.lod1.smd')).read_text()
        self.assertEqual(low.count('glow'), 12)
        self.assertNotIn('glow', next(path for path in qc.parent.rglob('*.smd') if 'lod1' not in path.name).read_text())

    def test_empty_animation_inside_an_additive_blend(self):
        for target in ('apex-s3', 'tf2'):
            with self.subTest(target), tempfile.TemporaryDirectory() as folder:
                self.folder = Path(folder)
                (self.folder / 'mesh.smd').write_text(smd(['a', 'b']))
                for name, angle in (('low', -.5), ('rest', 0), ('high', .5)):
                    (self.folder / f'{name}.smd').write_text(smd(angle=angle))
                model = self.build('$sequence "aim" {\n "low.smd"\n "rest.smd"\n "high.smd"\n blendwidth 3\n'
                                   ' blend "aim_pitch" -1 1\n subtract "rest.smd" 0\n}\n', target, out=target)
                files = [path for path in (self.folder / target).rglob('*') if path.suffix in ('.rseq', '.mdl', '.rmdl')]
                patched = []

                def change(data, path):
                    if path.suffix == '.mdl':
                        animations, count, table = struct.unpack_from('<3i', data, 0xbc)
                        sequence = next(table + 232 * i for i in range(count)
                                        if struct.unpack_from('<i', data, table + 232 * i + 0x44)[0] == 3)
                        grid = sequence + struct.unpack_from('<i', data, sequence + 0x3c)[0]
                        cells = [animations + 92 * struct.unpack_from('<H', data, grid + 2)[0]]
                    else:
                        sequence = 0
                        if path.suffix == '.rmdl':
                            count, sequence = struct.unpack_from('<2i', data, 0xc0)
                            if count == 0 or struct.unpack_from('<i', data, sequence + 0x44)[0] != 3:
                                return
                        grid = sequence + struct.unpack_from('<i', data, sequence + 0x3c)[0]
                        cells = [sequence + struct.unpack_from('<i', data, grid + 4)[0]]
                    for cell in cells:
                        self.assertEqual(struct.unpack_from('<i', data, cell + 12)[0] & 4, 4)
                        struct.pack_into('<i', data, cell + 12, 0x20)
                        patched.append(path)
                for path in files:
                    self.patch(path, lambda data: change(data, path))
                self.assertTrue(patched)
                qc, _ = self.decompile(model)
                self.assertIn('"aim"', qc.read_text())
                self.assertIn('blendwidth 3', qc.read_text())

    def test_a_missing_companion_is_named_first(self):
        model = self.build()
        model.with_suffix('.vg').unlink()
        result = run('decompile', '--out', self.folder / 'again', model)
        self.assertEqual(result.returncode, 1)
        self.assertTrue(result.stderr.startswith('ReMDL: m.vg is missing. It should be in '), result.stderr)
        self.assertFalse(list(self.folder.glob('again/**/*.*')))


if __name__ == '__main__':
    unittest.main()

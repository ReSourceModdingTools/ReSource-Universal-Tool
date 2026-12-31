"""Vertices follow their own bones in game: the 2 stored weights leave no rest for the third bone slot unless 3 bones are used.
Material names hold their whole path, which the game looks them up by. Needs a built remdl.exe."""

from pathlib import Path
import os
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
REMDL = Path(os.environ.get('REMDL', ROOT / 'modules/ReMDL/studio/bin/remdl.exe'))
BONES = 5


def skinned(folder, influences, qc=''):
    """Compiles 1 triangle per entry of influences ({bone: weight}); returns the RMDL and the VG."""
    lines = ['version 1', 'nodes', *(f'{i} "b{i}" -1' for i in range(BONES)), 'end', 'skeleton', 'time 0',
             *(f'{i} {i * 10} 0 0 0 0 0' for i in range(BONES)), 'end', 'triangles']
    for number, weights in enumerate(influences):
        lines.append('paint_sknp')
        for x, y in ((0, 0), (8, 0), (0, 8)):
            links = ' '.join(f'{bone} {weight}' for bone, weight in weights.items())
            lines.append(f'0 {x} {y} {number} 0 0 1 {x / 8} {y / 8} {len(weights)} {links}')
    (folder / 'mesh.smd').write_text('\n'.join([*lines, 'end', '']))
    (folder / 'm.qc').write_text(f'$modelname "test/m.mdl"\n$cdmaterials "models/test"\n$body "b" "mesh.smd"\n{qc}')
    subprocess.run([REMDL, 'compile', '--target', 'apex-s3', '--out', folder / 'out', folder / 'm.qc'], check=True, capture_output=True)
    return (next((folder / 'out').rglob('*.rmdl')).read_bytes(), next((folder / 'out').rglob('*.vg')).read_bytes())


def drawn(vg):
    """What the shader reads per vertex in a model without extra weights: {bone: weight}."""
    meshes = struct.unpack_from('<q', vg, 32)[0]
    vertices = struct.unpack_from('<q', vg, 64)[0]
    flags, start, stride, count = struct.unpack_from('<Q3i', vg, meshes)
    result = []
    for number in range(count):
        at = vertices + start + stride * number + (8 if flags & 2 else 12)
        first, second = ((value + 1) / 32768 for value in struct.unpack_from('<2h', vg, at))
        found = {}
        for bone, weight in zip(vg[at + 4:at + 7], (first, second, 1 - first - second)):
            if abs(weight) > 1e-9:
                found[bone] = found.get(bone, 0) + weight
        result.append(found)
    return result


def material(rmdl):
    table = struct.unpack_from('<i', rmdl, 0xd4)[0]
    text = table + struct.unpack_from('<i', rmdl, table)[0]
    return rmdl[text:rmdl.index(b'\0', text)].decode()


class VertexWeights(unittest.TestCase):
    def test_1_2_and_3_bones(self):
        wanted = [{3: 1}, {1: 1}, {4: 0.75, 2: 0.25}, {2: 0.5, 3: 0.5}, {1: 0.5, 2: 0.3, 4: 0.2}]
        with tempfile.TemporaryDirectory() as temporary:
            found = drawn(skinned(Path(temporary), wanted)[1])
        self.assertEqual(len(found), len(wanted) * 3)
        for number, weights in enumerate(found):
            expected = wanted[number // 3]
            self.assertEqual(set(weights), set(expected), f'bones of vertex {number}')
            for bone, weight in expected.items():
                self.assertAlmostEqual(weights[bone], weight, delta=2 / 32768)

    def test_material_path(self):
        with tempfile.TemporaryDirectory() as temporary:
            self.assertEqual(material(skinned(Path(temporary), [{1: 1}])[0]).replace('\\', '/'), 'models/test/paint_sknp')
        with tempfile.TemporaryDirectory() as temporary:
            other = '$material "paint_sknp" 0x1122334455667788 4\n'
            self.assertEqual(material(skinned(Path(temporary), [{1: 1}], other)[0]), 'paint_sknp',
                             'the folder of a material with a GUID of its own is not known')

    def test_weights_the_target_cannot_hold_are_named(self):
        links = {0: 0.4, 1: 0.3, 2: 0.15, 3: 0.1, 4: 0.05}
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            skinned(folder, [links])
            for target, warns in (('tf2', True), ('apex-s3', False)):
                done = subprocess.run([REMDL, 'compile', '--target', target, '--out', folder / target, folder / 'm.qc'],
                                      check=True, capture_output=True, text=True)
                self.assertEqual('3 triangle corners follow more than 3 bones' in done.stderr, warns, done.stderr)
                self.assertEqual('up to 15% of a corner' in done.stderr, warns, done.stderr)


if __name__ == '__main__':
    unittest.main()

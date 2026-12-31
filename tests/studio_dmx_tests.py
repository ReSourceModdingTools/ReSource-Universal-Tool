"""The same skinned mesh as SMD and as every DMX form the reader names gives the same model. Needs a built remdl.exe."""

from math import cos, sin
from pathlib import Path
import struct
import tempfile
import unittest
import uuid

from studio_break_tests import REMDL, only, remdl

BONES = (('root', -1, (0, 0, 0), (0, 0, 0)), ('arm', 0, (3, 4, 5), (0.3, 0.2, 0.7)), ('hand', 1, (10, 0, 1), (0, -0.4, 0)))
POINTS = ((0, 0, 0), (9, 0, 1), (9, 8, 2), (0, 8, 3), (4, 4, 12))
FACES = ((0, 1, 4), (1, 2, 4), (2, 3, 4), (3, 0, 4))
WEIGHTS = ({0: 1.0}, {1: 1.0}, {1: 0.75, 2: 0.25}, {0: 0.5, 2: 0.5}, {0: 0.25, 1: 0.25, 2: 0.5})
NORMALS = ((0.6, 0, 0.8), (0, 0.6, 0.8), (0, 0, 1), (-0.6, 0, 0.8), (0, -0.8, 0.6))
UVS = ((0, 0), (1, 0.125), (0.75, 1), (0.25, 0.5), (0.5, 0.75))
TYPES = {'element': 1, 'int': 2, 'float': 3, 'bool': 4, 'string': 5, 'time': 7, 'vector2': 9, 'vector3': 10, 'quaternion': 13}


def smd():
    rows = ['version 1', 'nodes', *(f'{i} "{bone[0]}" {bone[1]}' for i, bone in enumerate(BONES)), 'end', 'skeleton', 'time 0',
            *(' '.join(map(str, (i, *bone[2], *bone[3]))) for i, bone in enumerate(BONES)), 'end', 'triangles']
    for face in FACES:
        rows.append('paint')
        for p in face:
            links = ' '.join(f'{bone} {weight}' for bone, weight in WEIGHTS[p].items())
            rows.append(' '.join(map(str, (0, *POINTS[p], *NORMALS[p], *UVS[p], len(WEIGHTS[p]), links))))
    return '\n'.join([*rows, 'end', ''])


def quaternion(turn):
    x, y, z = (angle / 2 for angle in turn)
    return (sin(x) * cos(y) * cos(z) - cos(x) * sin(y) * sin(z), cos(x) * sin(y) * cos(z) + sin(x) * cos(y) * sin(z),
            cos(x) * cos(y) * sin(z) - sin(x) * sin(y) * cos(z), cos(x) * cos(y) * cos(z) + sin(x) * sin(y) * sin(z))


def document(modern):
    """Elements in order: [type, name, {attribute: (kind, value)}]; a reference is the element itself."""
    elements = []

    def add(kind, name, **fields):
        elements.append([kind, name, fields])
        return elements[-1]
    root = add('DmElement', 'root')
    joints = []
    for name, _, position, turn in BONES:
        transform = add('DmeTransform', name, position=('vector3', position), orientation=('quaternion', quaternion(turn)))
        joints.append(add('DmeJoint', name, transform=('element', transform)))
    for number, joint in enumerate(joints):
        joint[2]['children'] = ('element_array', [joints[i] for i, bone in enumerate(BONES) if bone[1] == number])
    names = (('position$0', 'normal$0', 'texcoord$0', 'blendweights$0', 'blendindices$0') if modern else
             ('positions', 'normals', 'textureCoordinates', 'jointWeights', 'jointIndices'))
    order = [p for face in FACES for p in face]
    links = [list(weights.items()) + [(0, 0.0)] * (3 - len(weights)) for weights in WEIGHTS]
    data = add('DmeVertexData', 'bind', **{
        'vertexFormat': ('string_array', list(names)), 'flipVCoordinates': ('bool', 1), 'jointCount': ('int', 3),
        names[0]: ('vector3_array', POINTS), names[0] + 'Indices': ('int_array', order),
        names[1]: ('vector3_array', NORMALS), names[1] + 'Indices': ('int_array', order),
        names[2]: ('vector2_array', UVS), names[2] + 'Indices': ('int_array', order),
        names[3]: ('float_array', [weight for row in links for _, weight in row]),
        names[4]: ('int_array', [bone for row in links for bone, _ in row])})
    material = add('DmeMaterial', 'paint', mtlName=('string', 'paint'))
    faces = [value for start in range(0, len(order), 3) for value in (start, start + 1, start + 2, -1)]
    group = add('DmeFaceSet', 'paint', material=('element', material), faces=('int_array', faces))
    mesh = add('DmeMesh', 'mesh', bindState=('element', data), faceSets=('element_array', [group]))
    shape = add('DmeDag', 'mesh', shape=('element', mesh))
    model = add('DmeModel', 'model', jointList=('element_array', joints), children=('element_array', [joints[0], shape]))
    root[2].update(skeleton=('element', model), model=('element', model))
    for number, element in enumerate(elements):
        element.append(uuid.UUID(int=number + 1))
    return elements


def text(elements, version):
    def one(kind, value):
        if kind == 'element':
            return str(value[3])
        return ' '.join(map(str, value)) if isinstance(value, tuple) else str(value)
    rows = [f'<!-- dmx encoding keyvalues2 1 format model {version} -->']
    for kind, name, fields, key in elements:
        rows += [f'"{kind}"', '{', f'"id" "elementid" "{key}"', f'"name" "string" "{name}"']
        for field, (field_kind, value) in fields.items():
            if field_kind.endswith('_array'):
                part = field_kind[:-6]
                rows += [f'"{field}" "{field_kind}"', '[',
                         ',\n'.join(('"element" ' if part == 'element' else '') + f'"{one(part, item)}"' for item in value), ']']
            else:
                rows.append(f'"{field}" "{field_kind}" "{one(field_kind, value)}"')
        rows += ['}', '']
    return '\n'.join(rows).encode()


def binary(elements, version):
    words = []

    def word(value):
        if value not in words:
            words.append(value)
        return struct.pack('<h' if version == 3 else '<i', words.index(value))

    def one(kind, value, array):
        if kind == 'element':
            return struct.pack('<i', next(i for i, element in enumerate(elements) if element is value))
        if kind == 'string':
            return value.encode() + b'\0' if version == 3 or array else word(value)
        if kind == 'bool':
            return bytes([value])
        if kind == 'int':
            return struct.pack('<i', value)
        values = value if isinstance(value, tuple) else (value,)
        return struct.pack(f'<{len(values)}f', *values)
    body = struct.pack('<i', len(elements))
    for kind, name, _, key in elements:
        body += word(kind) + (name.encode() + b'\0' if version == 3 else word(name)) + key.bytes_le
    for _, _, fields, _ in elements:
        body += struct.pack('<i', len(fields))
        for field, (kind, value) in fields.items():
            array = kind.endswith('_array')
            part = kind.removesuffix('_array')
            body += word(field) + bytes([TYPES[part] + 14 * array])
            body += struct.pack('<i', len(value)) + b''.join(one(part, item, True) for item in value) if array else one(part, value, False)
    head = f'<!-- dmx encoding binary {version} format model 18 -->\n'.encode() + b'\0'
    return head + struct.pack('<h' if version == 3 else '<i', len(words)) + b''.join(w.encode() + b'\0' for w in words) + body


@unittest.skipUnless(REMDL.is_file(), 'remdl.exe is not built')
class DmxForms(unittest.TestCase):
    def read_back(self, folder, name, content, target):
        """Every number of the mesh and the bones after a compile."""
        folder.mkdir()
        (folder / name).write_bytes(content)
        (folder / 'm.qc').write_text(f'$modelname "m.mdl"\n$cdmaterials ""\n$body "b" "{name}"\n')
        done = remdl('compile', '--target', target, '--out', folder / 'out', folder / 'm.qc')
        self.assertEqual(done.returncode, 0, done.stderr)
        done = remdl('decompile', '--out', folder / 'again', only(folder / 'out', '.mdl' if target == 'tf2' else '.rmdl'))
        self.assertEqual(done.returncode, 0, done.stderr)
        rows = [line.split() for line in only(folder / 'again', '.smd').read_text().split('skeleton')[1].splitlines()]
        return [[float(value) for value in row] for row in rows if len(row) > 6]

    def test_every_form_gives_the_model_of_the_smd(self):
        forms = {'text18': text(document(False), 18), 'text22': text(document(True), 22),
                 'binary3': binary(document(False), 3), 'binary5': binary(document(False), 5)}
        for target in ('tf2', 'apex-s3'):
            with tempfile.TemporaryDirectory() as temporary:
                wanted = self.read_back(Path(temporary) / 'smd', 'mesh.smd', smd().encode(), target)
                self.assertGreaterEqual(len(wanted), len(BONES) + 3 * len(FACES))
                for name, content in forms.items():
                    with self.subTest(name, target=target):
                        found = self.read_back(Path(temporary) / name, 'mesh.dmx', content, target)
                        self.assertEqual(len(found), len(wanted))
                        for a, b in zip(found, wanted):
                            self.assertEqual(len(a), len(b))
                            for x, y in zip(a, b):
                                self.assertAlmostEqual(x, y, delta=2e-4)

    def test_another_form_is_named(self):
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary) / 'mesh.dmx'
            for head, said in (('<!-- dmx encoding binary 2 format model 1 -->', 'This DMX is binary 2, model 1.'),
                               ('<!-- dmx encoding binary 5 format model 22 -->', 'This DMX is binary 5, model 22.'),
                               ('hello', 'This is not a DMX model.')):
                source.write_text(head + '\n')
                done = remdl('qc', '--out', Path(temporary) / 'out', source)
                self.assertEqual(done.returncode, 1)
                self.assertIn(said, done.stderr)


if __name__ == '__main__':
    unittest.main()

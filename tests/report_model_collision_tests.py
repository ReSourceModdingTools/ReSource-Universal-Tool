"""The collision of a Source model that has it in its PHY only reaches the tree of the port, and the same code adds it to
the models of a finished package. Needs a built remdl.exe, which makes the source models."""

import json
import struct
import sys
import tempfile
import unittest
from unittest import mock
from dataclasses import astuple
from pathlib import Path

from studio_authored_collision_tests import hulls
from studio_bone_collision_tests import REMDL, ROOT, boxes, run

sys.path[:0] = [str(ROOT / name) for name in ('modules/RePort/porting', 'foundation/scripts', 'app/scripts', '.')]
from resource_model import collision_bvh2, package_collision as packed  # noqa: E402
from resource_model.bundle import convert_bundle  # noqa: E402
from resource_model.bvh import kept_table  # noqa: E402
from resource_model.collision import source_collision, studio, studio_shift_from  # noqa: E402
from resource_model.model import embedded_companions  # noqa: E402
import model_collision_cli as cli  # noqa: E402

WHOLE = '$surfaceprop metal\n$collisionmodel "hull.smd" {\n $concave\n}\n'
JOINTED = '$surfaceprop metal\n$collisionjoints "hull.smd" {\n $concave\n}\n'


def surface_list(folder, names=('default', 'metal')):
    """A game folder with the surface list of Season 3."""
    scripts = folder / 'scripts'
    scripts.mkdir(parents=True, exist_ok=True)
    listed = scripts / 'surfaceproperties_manifest.txt'
    listed.write_text('surfaceproperties_manifest\n{\n\t"file" "scripts/surfaceproperties.rson"\n}\n')
    (scripts / 'surfaceproperties.rson').write_text(''.join(f'"{name}"\n{{\n\t"id" {number}\n}}\n' for number, name in enumerate(names)))
    return listed


def package(rows):
    """Models of [(name, studio data, PHY)] in 1 RPAK: headers, then a page with every model and every PHY behind it."""
    heads, body, pointers = bytearray(0x60 * len(rows)), bytearray(), []

    def point(at, page, offset):
        struct.pack_into('<II', heads, at, page, offset)
        pointers.append((0, at))

    for i, (name, studio, physics) in enumerate(rows):
        while len(body) % 64:
            body.append(0)
        point(i * 0x60, 1, len(body))
        body += studio
        point(i * 0x60 + 16, 0, len(heads))
        heads += name.encode() + b'\0'
        if physics:
            point(i * 0x60 + 32, 1, len(body))
            body += physics
    head = bytearray(128)
    struct.pack_into('<4sH', head, 0, b'RPak', 8)
    struct.pack_into('<5H', head, 72, 0, 0, 2, 2, 0)
    struct.pack_into('<3I', head, 84, len(pointers), len(rows), 0)
    out = head + struct.pack('<IIQIIQ', 0, 8, len(heads), 1, 64, len(body)) + struct.pack('<6I', 0, 8, len(heads), 1, 64, len(body))
    out += b''.join(struct.pack('<II', *place) for place in pointers)
    for i in range(len(rows)):
        out += struct.pack('<QQIIII', i + 1, 0, 0, i * 0x60, 0xFFFFFFFF, 0) + bytes(40) + struct.pack('<I4s', 10, b'mdl_')
    out += heads + body
    for at in (24, 48):
        struct.pack_into('<Q', out, at, len(out))
    return bytes(out)


@unittest.skipUnless(REMDL.is_file(), 'remdl.exe is not built')
class ModelCollision(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.top = Path(temporary.name)
        self.listed = surface_list(self.top / 'game' / 'platform')

    def source(self, parents, extra, **shape):
        folder = Path(tempfile.mkdtemp(dir=self.top))
        hulls(folder, parents, **shape)
        made = boxes(folder, parents, target='tf2', options=(), extra=extra + '$sequence "idle" "mesh.smd"\n')
        self.assertEqual(made.returncode, 0, made.stderr)
        return next((folder / 'out').rglob('*.mdl'))

    def port(self, model, listed=None):
        """(a port without collision, the PHY of its source, the same port with the collision of that PHY)."""
        outputs, _ = convert_bundle(model, asset_name='mdl/test/m.rmdl', omit_physics=True)
        bare = next(data for name, data in outputs.items() if name.endswith('.rmdl'))
        physics = embedded_companions(model.read_bytes()).get('physics', b'')
        made, _ = packed.add_collision(bare, cli._surfaces(str(listed or self.listed), None), physics=physics)
        return bare, physics, made

    def tree(self, studio):
        file = Path(tempfile.mkdtemp(dir=self.top)) / 'm.rmdl'
        file.write_bytes(studio)
        seen = run('bvh-inspect', file)
        self.assertEqual(seen.returncode, 0, seen.stderr)
        return json.loads(seen.stdout)

    def test_a_model_gets_the_hulls_of_its_phy(self):
        data = self.tree(self.port(self.source([-1], WHOLE, per_bone=3))[2])
        self.assertEqual(data['mainGroup'], 0)
        self.assertEqual(data['traceGroup'], 0, 'a shot at a static prop asks for this one only')
        self.assertEqual([leaf['kind'] for leaf in data['native']['groups'][0]['leaves']], [8] * 3)
        self.assertEqual([row['name'] for row in data['native']['surfaces']], ['metal'])

    def test_source_and_titanfall_1_models_have_their_hulls_in_the_phy(self):
        """Versions 48, 49 and 52 name no hull of their own. Each has its own place for the surface and the contents."""
        physics = self.port(self.source([-1, 0], JOINTED))[1]
        for version in (48, 49, 52):
            with self.subTest(version=version):
                stride, first, names = studio('bone_stride', version), 1024, 4096
                data = bytearray(names + 64)
                struct.pack_into('<4si', data, 0, b'IDST', version)
                struct.pack_into('<2i', data, 160 - studio_shift_from(54, version), 2, first)
                data[names : names + 18] = b'b0\0b1\0flesh\0metal\0'
                struct.pack_into('<i', data, studio('surfaceprop_index', version), names + 12)
                for bone in range(2):
                    at = first + bone * stride
                    struct.pack_into('<i', data, at, names + 3 * bone - at)
                    struct.pack_into('<I', data, at + studio('bone_contents', version), 1 + 7 * bone)
                struct.pack_into('<i', data, first + stride + studio('bone_surfaceprop', version), names + 6 - first - stride)
                found = source_collision(bytes(data), physics)
                self.assertEqual(len(found.sections), 2)
                self.assertEqual([astuple(row) for row in found.bindings], [(0, (0,), 1, b'metal'), (1, (1,), 8, b'flesh')])

    def test_a_surface_the_game_lacks_does_not_cost_the_collision(self):
        listed = surface_list(self.top / 'bare', ('default',))
        data = self.tree(self.port(self.source([-1], WHOLE), listed)[2])
        self.assertEqual([row['name'] for row in data['native']['surfaces']], ['default'])

    def test_hulls_of_joints_stay_on_their_bones(self):
        data = self.tree(self.port(self.source([-1, 0, 1], JOINTED))[2])
        self.assertEqual(sorted(row['bone'] for row in data['native']['boneGroups']), ['b0', 'b1', 'b2'])

    def test_a_lone_bone_with_collision_gets_a_follower(self):
        # Measured in R5 Reloaded: without the list nothing stops players and shots at a prop of such a model.
        _, physics, made = self.port(self.source([-1], JOINTED))
        made = bytearray(made)
        struct.pack_into('<2h', made, 536, -1, -1)
        struct.pack_into('<2i', made, packed.FOLLOWERS, 0, 0)
        bone = struct.unpack_from('<i', made, 164)[0]
        struct.pack_into('<i', made, bone + 180, 0)
        struct.pack_into('<i', made, bone + 0xA0, 0)
        file = self.top / 'lone.rpak'
        file.write_bytes(package([('mdl/lone.rmdl', bytes(made), physics), ('mdl/lone2.rmdl', bytes(made), physics)]))
        self.assertEqual([m.state for m in packed.Package(file.read_bytes()).models()], ['no bone follower'] * 2)
        cli.check(file, repair=True)
        data = file.read_bytes()
        for model in packed.Package(data).models():
            content = data[model.at : model.at + model.size]
            count, place = struct.unpack_from('<2i', content, packed.FOLLOWERS)
            self.assertEqual((model.state, count, struct.unpack_from('<i', content, place)), ('whole', 1, (0,)))
        body = self.port(self.source([-1, 0, 1], JOINTED))[2]
        self.assertEqual(struct.unpack_from('<i', body, packed.FOLLOWERS), (0,))

    def test_a_package_gets_what_its_models_lack(self):
        rows, whole = [], {}
        for name, parents, extra in (('box', [-1], WHOLE), ('arm', [-1, 0], JOINTED), ('box2', [-1], WHOLE)):
            bare, physics, whole[f'mdl/test/{name}.rmdl'] = self.port(self.source(parents, extra))
            rows.append((f'mdl/test/{name}.rmdl', bare, physics))
        bare, physics, made = self.port(self.source([-1], '$surfaceprop metal\n'))
        self.assertEqual((physics, made), (b'', None))
        rows.insert(1, ('mdl/test/bare.rmdl', bare, b''))
        unnamed = bytearray(whole['mdl/test/box.rmdl'])
        struct.pack_into('<h', unnamed, 538, -1)
        rows.append(('mdl/test/unnamed.rmdl', bytes(unnamed), b''))
        file = self.top / 'm.rpak'
        file.write_bytes(package(rows))
        before = {model.name: model for model in packed.Package(file.read_bytes()).models()}
        self.assertEqual([model.state for model in before.values()], ['none'] * 4 + ['no shot tree'])
        linked = self.top / 'linked.rpak'
        linked.hardlink_to(file)
        old = linked.read_bytes()
        done = cli.check(file, True, {}, str(self.listed))
        self.assertEqual(done['error'], '')
        self.assertEqual([bool(row.get('repaired')) for row in done['models']], [True, False, True, True, True])
        self.assertEqual(linked.read_bytes(), old, 'another game has the same file')
        new = file.read_bytes()
        for (name, _, physics), model in zip(rows, packed.Package(new).models(), strict=True):
            self.assertEqual((model.name, model.physics), (name, before[name].physics))
            self.assertEqual(model.state, 'none' if 'bare' in name else 'whole')
            self.assertEqual(model.offset % 64, 0, 'a tree is read from aligned places')
            if name in whole:  # the same tree as a new port has
                content = new[model.at : model.at + model.size]
                self.assertEqual(kept_table(content).raw[:64], kept_table(whole[name]).raw[:64])
        self.assertEqual(cli.check(file, True, {}, str(self.listed))['written'], False, 'a second run finds nothing to do')

    def test_an_existing_shot_tree_stays(self):
        """Titanfall's own props have faces for shots next to the hulls of players. Old ports kept only the faces."""
        _, physics, made = self.port(self.source([-1], WHOLE))
        data = bytearray(made)
        struct.pack_into('<h', data, 536, -1)
        file = self.top / 'm.rpak'
        file.write_bytes(package([('mdl/test/m.rmdl', bytes(data), physics)]))
        self.assertEqual(next(packed.Package(file.read_bytes()).models()).state, 'no solid tree')
        cli.check(file, True, {}, str(self.listed))
        after = next(packed.Package(file.read_bytes()).models())
        self.assertEqual((after.state, after.trees), ('whole', 2))
        self.assertNotEqual(after.solid, after.shot)
        self.tree(file.read_bytes()[after.at : after.at + after.size])

    def test_shot_faces_turn_with_the_first_sequence(self):
        """The file keeps the faces like the mesh. Where the first sequence turns the root, the game turns the model with it."""
        model = self.source([-1], WHOLE)
        bare, _, _ = self.port(model)
        raw, half = bytearray(model.read_bytes()), 0.5**0.5
        struct.pack_into('<6f', raw, 104 + studio('header_shift', 53), 1, -5, 2, 9, -3, 6)
        corners = ((1.0, 2.0, 3.0), (9.0, 2.0, 3.0), (1.0, 6.0, 3.0), (1.0, 2.0, 5.0))
        faces = [collision_bvh2.DecodedBVH2Triangle(f, 0, 0, n) for n, f in enumerate(((0, 2, 1), (0, 1, 3), (0, 3, 2), (1, 2, 3)))]
        stored = collision_bvh2.DecodedSourceBVH2(corners, tuple(faces), (), 1, b'default', '', 53, True)
        surfaces = cli._surfaces(str(self.listed), None)

        def box(data):
            table = kept_table(data)
            return [tuple(round(x) for x in corner) for corner in packed._tree_box(table, table.shot)]

        def turned(root):
            return mock.patch('resource_model.driven_bones.Library.rotations', lambda self, clip, names: {names[0]: [root]})

        with mock.patch.object(packed, 'decode_source_bvh2', lambda tree: stored), mock.patch.object(collision_bvh2, 'decode_source_bvh2', lambda tree: stored):
            with turned((0.0, 0.0, 0.0, 1.0)):
                old, _ = packed.add_collision(bare, surfaces, source=raw)
                self.assertEqual(box(old), [(1, 2, 3), (9, 6, 5)])
                self.assertFalse(packed.unturned_shot_tree(old, raw))
            with turned((half, 0.0, 0.0, half)):  # a quarter around x: y to z, z to -y
                self.assertTrue(packed.unturned_shot_tree(old, raw))
                new, _ = packed.add_collision(packed.without_shot_tree(old), surfaces, source=raw)
                self.assertEqual(box(new), [(1, -5, 2), (9, -3, 6)])
                self.assertFalse(packed.unturned_shot_tree(new, raw))
                struct.pack_into('<6f', raw, 104 + studio('header_shift', 53), 1, 2, 3, 9, 6, 5)
                self.assertFalse(packed.unturned_shot_tree(old, raw), 'the box of the model says that the faces fit')
                self.assertEqual(kept_table(new).solid, kept_table(old).solid, 'the hulls stand that way already')
        self.tree(new)


if __name__ == '__main__':
    unittest.main()

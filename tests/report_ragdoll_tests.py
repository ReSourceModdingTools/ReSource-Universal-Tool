"""RePort keeps the ragdoll of a TF|2 model in a visual-only port, and nothing else of its physics.

Needs a built remdl.exe, which makes the source models.
"""

import re
import struct
import sys
import tempfile
import unittest
from pathlib import Path

from studio_break_tests import CORNERS, FACES, NORMALS, REMDL, ROOT, box, only, remdl

sys.path.insert(0, str(ROOT / 'modules/RePort/porting'))
from resource_model.bundle import convert_bundle  # noqa: E402
from resource_model.model import embedded_companions  # noqa: E402
from resource_model.physics import PhysicsError, _write_s3_groups, parse_s3_physics, ragdoll_physics  # noqa: E402
from model_break_pieces import property_text, ragdoll_joints  # noqa: E402


def limb():
    """2 boxes on 2 bones, one above the other."""
    lines = ['version 1', 'nodes', '0 "root" -1', '1 "limb" 0', 'end', 'skeleton', 'time 0',
             '0 0 0 0 0 0 0', '1 0 0 20 0 0 0', 'end', 'triangles']
    for bone in (0, 1):
        for face, normal in zip(FACES, NORMALS):
            for corners in ((face[0], face[1], face[2]), (face[0], face[2], face[3])):
                lines.append('box')
                for uv, corner in zip(((0, 0), (1, 0), (1, 1)), corners):
                    x, y, z = CORNERS[corner]
                    lines.append(' '.join(map(str, (bone, x, y, z + 20 * bone, *normal, *uv))))
    return '\n'.join(lines + ['end', ''])


def bones(studio, *, stride, to_bone, physics):
    """[(name, parent, position, rotation, pose to bone, solid)] of a model."""
    count, start = struct.unpack_from('<2i', studio, 160)
    found = []
    for at in range(start, start + count * stride, stride):
        name = at + struct.unpack_from('<i', studio, at)[0]
        found.append((studio[name:studio.index(0, name)], struct.unpack_from('<i', studio, at + 4)[0],
                      struct.unpack_from('<3f', studio, at + 32), struct.unpack_from('<4f', studio, at + 44),
                      struct.unpack_from('<12f', studio, at + to_bone),
                      struct.unpack_from('<i', studio, at + physics)[0]))
    return found


@unittest.skipUnless(REMDL.is_file(), 'remdl.exe is not built')
class Ragdolls(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.dir = Path(temporary.name)

    def source(self, collision, mesh=limb()):
        (self.dir / 'limb.smd').write_text(mesh)
        qc = self.dir / 'limb.qc'
        qc.write_text('$modelname "test/limb.mdl"\n$cdmaterials "test"\n$body "body" "limb.smd"\n'
                      '$sequence "idle" "limb.smd"\n' + collision)
        out = self.dir / 'out'
        done = remdl('compile', '--target', 'tf2', '--out', out, qc)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        model = only(out, '.mdl')
        return model, embedded_companions(model.read_bytes()).get('physics', b'')

    def port(self, model):
        outputs, manifest = convert_bundle(model, asset_name='mdl/test/limb.rmdl', omit_physics=True)
        studio = next(data for name, data in outputs.items() if name.endswith('.rmdl'))
        return [data for name, data in outputs.items() if name.endswith('.phy')], studio, manifest['report']

    def test_ragdoll_is_kept(self):
        model, physics = self.source(
            '$collisionjoints "limb.smd" {\n$mass 80\n$rootbone "root"\n$jointconstrain "limb" x limit -30 30 0\n}\n')
        self.assertEqual(ragdoll_joints(physics), 1)
        kept, studio, report = self.port(model)
        # Season 3's own form with the source's parts, masses, joints and text.
        read = parse_s3_physics(kept[0], expected_checksum=struct.unpack_from('<I', studio, 8)[0])
        self.assertEqual(len(kept), 1)
        self.assertEqual(len(read['groups']), struct.unpack_from('<i', physics, 8)[0])
        self.assertEqual(property_text(kept[0]), property_text(physics))
        self.assertTrue(report['ragdoll_native_form'], report['ragdoll_form_problem'])
        self.assertTrue(report['ragdoll_kept'])
        self.assertNotEqual(struct.unpack_from('<i', studio, 460)[0], 0)
        self.assertEqual(struct.unpack_from('<i', studio, 476)[0], len(kept[0]))

    def test_every_solid_finds_its_bone_as_in_the_source(self):
        """The game looks the bone of a solid up by name, in the sorted name table of the converted model."""
        model, physics = self.source(
            '$collisionjoints "limb.smd" {\n$mass 80\n$rootbone "root"\n$jointconstrain "limb" x limit -30 30 0\n}\n')
        _, studio, _ = self.port(model)
        names = re.findall(rb'solid\s*\{[^}]*?"name"\s+"([^"]+)"', physics)
        self.assertEqual(len(names), struct.unpack_from('<i', physics, 8)[0])
        original = bones(model.read_bytes(), stride=244, to_bone=120, physics=196)
        ported = bones(studio, stride=184, to_bone=84, physics=160)
        start = struct.unpack_from('<i', studio, 0x164)[0]
        table = list(studio[start:start + len(ported)])
        self.assertEqual(table, sorted(range(len(ported)), key=lambda index: ported[index][0].lower()))
        for solid, name in enumerate(names):
            before, after = (next(bone for bone in side if bone[0].lower() == name.lower())
                             for side in (original, ported))
            self.assertEqual(after, before)
            self.assertEqual(after[-1], solid)

    def test_rigid_body_is_left_out(self):
        model, physics = self.source('$collisionjoints "limb.smd" {\n$mass 10\n}\n', mesh=box())
        self.assertTrue(physics)
        self.assertEqual(ragdoll_joints(physics), 0)
        kept, _, report = self.port(model)
        self.assertEqual(kept, [])
        self.assertFalse(report['ragdoll_kept'])
        self.assertIsNone(report['ragdoll_problem'])

    def test_what_cannot_be_kept_is_named(self):
        _, physics = self.source('$collisionjoints "limb.smd" {\n$mass 80\n$rootbone "root"\n}\n')
        checksum = struct.unpack_from('<I', physics, 12)[0]
        self.assertEqual(ragdoll_physics(physics, physics, expected_checksum=checksum), (physics, None))
        # Titanfall files hold ragdolls whose checksum differs from the model, and the game uses them.
        self.assertEqual(ragdoll_physics(physics, b'', expected_checksum=checksum ^ 1), (physics, None))
        kept, problem = ragdoll_physics(physics, physics + b'\0', expected_checksum=checksum)
        self.assertIsNone(kept)
        self.assertIn('ragdoll', problem)


class NativeForm(unittest.TestCase):
    """The game's own PHY form with 1 group per body part."""

    def part(self, low, high):
        corners = [tuple(high[i] if c[i] > 0 else low[i] for i in range(3)) for c in CORNERS]
        return [{'vertices': corners, 'sides': [tuple(face) for face in FACES]}]

    def test_every_part_holds_its_inertia_about_its_own_origin(self):
        # A stock body part turns about its bone, where its joint is: the file holds the inertia there, not at the mass centre.
        parts = [((-2, -3, -1), (2, 3, 1)), ((0, -1, -1), (12, 1, 1)), ((-1, -1, 4), (1, 1, 10))]
        text = b'solid {\n"index" "0"\n}\n\0'
        written = _write_s3_groups([(self.part(low, high), None) for low, high in parts], checksum=7, properties=text)
        read = parse_s3_physics(written, expected_checksum=7)
        self.assertEqual(len(read['groups']), len(parts))
        self.assertTrue(written.endswith(text))
        for group, (low, high) in zip(read['groups'], parts):
            size = [high[i] - low[i] for i in range(3)]
            centre = [(high[i] + low[i]) / 2 for i in range(3)]
            self.assertEqual(len(group['solids']), 1)
            self.assertAlmostEqual(group['unit_mass'], 1.0)
            for i in range(3):
                a, b = (i + 1) % 3, (i + 2) % 3
                about_centre = (size[a] ** 2 + size[b] ** 2) / 12
                self.assertAlmostEqual(group['mass_center'][i], centre[i], places=4)
                self.assertAlmostEqual(group['origin_inertia_rows'][i][i], about_centre + centre[a] ** 2 + centre[b] ** 2,
                                       places=3)

    def test_edges_without_their_sides_are_read_like_those_with_them(self):
        # Stock R5 Reloaded packages hold both forms, and nothing in the file tells them apart.
        text = b'solid {\n"index" "0"\n}\n\0'
        written = bytearray(_write_s3_groups([(self.part((-2, -3, -1), (2, 3, 1)), None)], checksum=7, properties=text))
        hull = parse_s3_physics(written)['groups'][0]['solids'][0]
        whole = b''.join(bytes(edge) for edge in hull['edges'])
        at = written.index(whole)
        corners = b''.join(bytes(edge[:2]) for edge in hull['edges'])
        written[at : at + len(whole)] = corners.ljust(len(whole), b'\xff')
        short = parse_s3_physics(written)['groups'][0]['solids'][0]
        self.assertEqual([(set(e[:2]), set(e[2:])) for e in short['edges']],
                         [(set(e[:2]), set(e[2:])) for e in hull['edges']])
        written[at] = 200
        with self.assertRaises(PhysicsError):
            parse_s3_physics(written)


if __name__ == '__main__':
    unittest.main()

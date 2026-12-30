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
from resource_model.physics import ragdoll_physics  # noqa: E402
from model_break_pieces import ragdoll_joints  # noqa: E402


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
        self.assertEqual(kept, [physics])
        self.assertTrue(report['ragdoll_kept'])
        self.assertNotEqual(struct.unpack_from('<i', studio, 460)[0], 0)
        self.assertEqual(struct.unpack_from('<i', studio, 476)[0], len(physics))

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


if __name__ == '__main__':
    unittest.main()

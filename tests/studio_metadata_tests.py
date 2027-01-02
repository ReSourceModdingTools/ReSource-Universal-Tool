"""Decompile keeps the settings of a model: compile, decompile and compile again give the same settings."""

from math import cos, pi, sin
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from studio_break_tests import REMDL, ROOT  # noqa: E402

EXAMPLES = ROOT / 'app/tutorials/examples/remdl'
SETTINGS = [
    '$surfaceprop "metal"',
    '$contents solid grate 0x2000',
    '$opaque',
    '$noforcedfade',
    '$ambientboost',
    '$eyeposition 1 2 64',
    '$bbox -10 -11 -12 13 14 15',
    '$cbox -20 -21 -22 23 24 25',
    '$hboxset "body"',
    '$hboxset "empty"',
    '"prop_data" {',
    '"base" "Metal.Medium"',
]


def lines(qc):
    return [line.strip() for line in qc.read_text(encoding='utf-8').splitlines()]


class ModelSettings(unittest.TestCase):
    def setUp(self):
        self.folder = Path(tempfile.mkdtemp(prefix='rut-remdl-'))
        self.addCleanup(shutil.rmtree, self.folder)
        for name in ('arm.smd', 'arm_idle.smd'):
            shutil.copy(EXAMPLES / name, self.folder)
        self.bones = [line.split('"')[1] for line in (self.folder / 'arm.smd').read_text().split('end')[0].splitlines()
                      if '"' in line]

    def tool(self, *args):
        run = subprocess.run([REMDL, *map(str, args)], capture_output=True, text=True, timeout=120)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        return run.stdout + run.stderr

    def test_settings_come_back(self):
        root, tip = self.bones[0], self.bones[-1]
        own = [
            f'$jointsurfaceprop "{tip}" "glass"',
            f'$jointcontents "{tip}" notsolid',
            f'$illumposition 1 2 3 "{tip}"',
            f'$bonemerge "{root}"',
            f'$hbox 2 "{root}" -1 -2 -3 4 5 6 "chest" force_crit hitdata_group "torso"',
            f'$hbox 0 "{tip}" -1 -1 -1 1 1 1',
        ]
        order = SETTINGS[:9] + own[4:] + SETTINGS[9:10] + own[:4]
        source = self.folder / 'model.qc'
        source.write_text('\n'.join([
            '$modelname "props/model.mdl"', '$body "arm" "arm.smd"', '$cdmaterials ""',
            '$attachment "tip" "%s" 5 0 0' % tip, '$sequence "idle" "arm_idle.smd" fps 30', *order,
            '$includemodel "props/anims.mdl"', '$keyvalues {', *SETTINGS[10:], '}', '}', '']))
        self.tool('compile', '--target', 'both', '--out', self.folder / 'first', source)
        for suffix in ('.mdl', '.rmdl'):
            with self.subTest(suffix=suffix):
                model = next((self.folder / 'first').rglob('*' + suffix))
                again = self.folder / ('again' + suffix)
                self.tool('decompile', '--out', again, model)
                found = lines(next(again.rglob('*.qc')))
                for line in SETTINGS + own + (['$includemodel "props/anims.mdl"'] if suffix == '.mdl' else []):
                    self.assertIn(line, found)

                self.tool('compile', '--target', 'both', '--out', again / 'second', next(again.rglob('*.qc')))
                twice = self.folder / ('twice' + suffix)
                self.tool('decompile', '--out', twice, next((again / 'second').rglob('*' + suffix)))
                self.assertEqual(found, lines(next(twice.rglob('*.qc'))))

    def test_lower_lods_come_back(self):
        """A level with its own mesh, one that shows it again further away, and one without a mesh."""
        arm = (self.folder / 'arm.smd').read_text()
        head, triangles = arm.split('triangles\n')
        rows = triangles.split('end')[0].splitlines()
        (self.folder / 'low.smd').write_text(head + 'triangles\n' + '\n'.join(rows[:len(rows) // 8 * 4]) + '\nend\n')
        (self.folder / 'cap.smd').write_text(head + 'triangles\n' + '\n'.join(rows[-4:]) + '\nend\n')
        source = self.folder / 'model.qc'
        source.write_text(
            '$modelname "props/model.mdl"\n$body "arm" "arm.smd"\n$body "cap" "cap.smd"\n$cdmaterials ""\n'
            '$lod 10 {\n replacemodel "arm.smd" "low.smd"\n}\n'
            '$lod 25.5 {\n replacemodel "arm.smd" "low.smd"\n removemodel "cap.smd"\n}\n')
        self.tool('compile', '--target', 'both', '--out', self.folder / 'first', source)
        for suffix in ('.mdl', '.rmdl'):
            with self.subTest(suffix=suffix):
                again = self.folder / ('again' + suffix)
                self.tool('decompile', '--out', again, next((self.folder / 'first').rglob('*' + suffix)))
                found = lines(next(again.rglob('*.qc')))
                start = next(i for i, line in enumerate(found) if line.startswith('$lod'))
                self.assertEqual(found[start:start + 7], [
                    '$lod 10 {', 'replacemodel "model.smd" "model.lod1.smd"', '}',
                    '$lod 25.5 {', 'replacemodel "model.smd" "model.lod1.smd"',
                    'removemodel "model.body-001-000.smd"', '}'])
                low = next(again.rglob('model.lod1.smd')).read_text().split('triangles\n')[1]
                self.assertEqual(len(low.split('end')[0].splitlines()), len(rows) // 8 * 4)
        # 1 streaming row for each mesh of a LOD, not for each mesh of all LODs: the engine frees as many as there are rows.
        group = next((self.folder / 'first').rglob('*.vg')).read_bytes()
        count, start, lods = struct.unpack_from('<3Q', group, 104)
        self.assertEqual([struct.unpack_from('<H', group, start + 8 * lod + 2)[0] for lod in range(lods)], [count] * 3)

    def test_an_animation_without_a_sequence_stays_one(self):
        source = self.folder / 'two.qc'
        source.write_text('$modelname "props/two.mdl"\n$body "arm" "arm.smd"\n$cdmaterials ""\n'
                          '$sequence "idle" "arm_idle.smd" fps 30\n$sequence "walk" "arm_idle.smd" fps 24\n')
        self.tool('compile', '--target', 'tf2', '--out', self.folder / 'two', source)
        model = next((self.folder / 'two').rglob('*.mdl'))
        data = bytearray(model.read_bytes())
        walk = struct.unpack_from('<i', data, 0xc4)[0] + 232
        struct.pack_into('<H', data, walk + struct.unpack_from('<i', data, walk + 0x3c)[0], 0)
        model.write_bytes(data)
        self.tool('decompile', '--out', self.folder / 'back', model)
        qc = next((self.folder / 'back').rglob('*.qc'))
        text = '\n'.join(lines(qc))
        self.assertEqual((text.count('$sequence "'), text.count('$animation "')), (2, 1), text)
        self.tool('compile', '--target', 'tf2', '--out', self.folder / 'again', qc)
        again = next((self.folder / 'again').rglob('*.mdl')).read_bytes()
        self.assertEqual(struct.unpack_from('<i', again, 0xc0)[0], 2)

    def test_nothing_is_invented(self):
        source = self.folder / 'plain.qc'
        source.write_text('$modelname "props/plain.mdl"\n$body "arm" "arm.smd"\n$cdmaterials ""\n')
        self.tool('compile', '--target', 'tf2', '--out', self.folder / 'plain', source)
        self.tool('decompile', '--out', self.folder / 'back', next((self.folder / 'plain').rglob('*.mdl')))
        text = '\n'.join(lines(next((self.folder / 'back').rglob('*.qc'))))
        for command in ('$surfaceprop', '$contents', '$opaque', '$includemodel', '$bonemerge', '$hbox', '$lod'):
            self.assertNotIn(command, text)

    def test_a_model_without_hitboxes_has_1_empty_set(self):
        # The engine reads set 0 without a look at the count: with offset 0 it takes the file header as the set.
        source = self.folder / 'plain.qc'
        source.write_text('$modelname "props/plain.mdl"\n$body "arm" "arm.smd"\n$cdmaterials ""\n')
        for target in ('tf2', 'apex-s3'):
            with self.subTest(target):
                out = self.folder / target
                self.tool('compile', '--target', target, '--out', out, source)
                model = next(path for path in out.rglob('*.*mdl')).read_bytes()
                count, at = struct.unpack_from('<2i', model, 0xb0)
                self.assertEqual(count, 1)
                self.assertGreater(at, 0)
                name, boxes, _ = struct.unpack_from('<3i', model, at)
                self.assertEqual(boxes, 0)
                self.assertEqual(model[at + name:].split(b'\0')[0], b'default')

    def test_a_round_hull_keeps_its_corners(self):
        # Rings of a dome: every 4 neighbours are flat but for the rounding of the file, which is not a clean hull.
        corners = [(240 * cos(ring * pi / 12) * cos(turn * pi / 6), 230 * cos(ring * pi / 12) * sin(turn * pi / 6),
                    288 * sin(ring * pi / 12)) for ring in range(-2, 3) for turn in range(12)]
        corners = [tuple(round(axis, 2) for axis in corner) for corner in corners]
        fan = [corners[0], *(corner for i in range(1, 59) for corner in corners[i:i + 2] + corners[:1])][:-1]
        smd = (self.folder / 'arm.smd').read_text().split('triangles')[0] + 'triangles\n'
        for i, corner in enumerate(fan):
            smd += ('hull\n' if i % 3 == 0 else '') + '0 %s %s %s 0 0 1 0 0\n' % corner
        (self.folder / 'dome.smd').write_text(smd + 'end\n')
        source = self.folder / 'dome.qc'
        source.write_text('$modelname "props/dome.mdl"\n$body "arm" "arm.smd"\n$cdmaterials ""\n'
                          '$collisionmodel "dome.smd" {\n  $concave\n}\n')
        self.tool('compile', '--target', 'both', '--out', self.folder / 'dome', source)
        for suffix in ('.mdl', '.rmdl'):
            with self.subTest(suffix=suffix):
                back = self.folder / ('back' + suffix)
                self.tool('decompile', '--out', back, next((self.folder / 'dome').rglob('*' + suffix)))
                rows = next(back.rglob('*.collision.smd')).read_text().split('triangles')[1].splitlines()
                kept = {tuple(round(float(axis), 1) for axis in row.split()[1:4]) for row in rows if len(row.split()) > 8}
                self.assertEqual(len(kept), len(corners))


if __name__ == '__main__':
    unittest.main()

"""Decompile keeps the settings of a model: compile, decompile and compile again give the same settings."""

from pathlib import Path
import shutil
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

    def test_nothing_is_invented(self):
        source = self.folder / 'plain.qc'
        source.write_text('$modelname "props/plain.mdl"\n$body "arm" "arm.smd"\n$cdmaterials ""\n')
        self.tool('compile', '--target', 'tf2', '--out', self.folder / 'plain', source)
        self.tool('decompile', '--out', self.folder / 'back', next((self.folder / 'plain').rglob('*.mdl')))
        text = '\n'.join(lines(next((self.folder / 'back').rglob('*.qc'))))
        for command in ('$surfaceprop', '$contents', '$opaque', '$includemodel', '$bonemerge', '$hbox'):
            self.assertNotIn(command, text)


if __name__ == '__main__':
    unittest.main()

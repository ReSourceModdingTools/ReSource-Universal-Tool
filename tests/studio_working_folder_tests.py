"""ReMDL works in the folder of its input file, whatever follows the input on the command line."""

import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'app/scripts'))
import universal_worker  # noqa: E402

universal_worker.configure_paths()
import universal_studio_artifacts  # noqa: E402


class WorkingFolder(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        for name in ('model/base.qc', 'meshes/extra.smd', 'meshes/last.smd'):
            (self.root / name).parent.mkdir(exist_ok=True)
            (self.root / name).touch()
        self.input = str(self.root / 'model/base.qc')
        self.tail = [str(self.root / 'meshes' / x) for x in ('extra.smd', 'last.smd')]

    def run_studio(self, *args):
        with mock.patch.object(universal_studio_artifacts, 'run_studio', return_value=0) as run:
            universal_worker._dispatch('studio', ['--universal-cli', sys.executable, *args])
        return run.call_args.args[1], run.call_args.kwargs['working']

    def test_input_before_the_appended_files(self):
        for command in ('append', 'compile', 'sequence-create', 'bodygroup-create'):
            with self.subTest(command=command):
                line = [command, '--out', 'build', self.input, '--', *self.tail]
                args, working = self.run_studio(*line)
                self.assertEqual(working, self.root / 'model')
                self.assertEqual(args, line)

    def test_options_after_the_input(self):
        for line in (
            ['compile', self.input, '--target', 'tf2', '--out', 'build'],
            ['compile', '--collision-file', self.tail[0], '--animation-assets', self.input, '--out', 'build'],
            ['--target', 'tf2', '--out', 'build', self.input],
            ['qc', '--out', 'build', '--collision', self.tail[0], self.input],
        ):
            with self.subTest(line=line[:3]):
                self.assertEqual(self.run_studio(*line)[1], self.root / 'model')

    def test_release_without_source(self):
        # A release has the catalog in place of the C# source.
        actions = universal_worker.studio_actions()
        catalog = {'schema': 'resource-universal-catalog-v1', 'tools': [{'id': 'studio', 'actions': actions}]}
        (self.root / 'build').mkdir()
        (self.root / 'build/catalog.json').write_text(json.dumps(catalog), encoding='utf-8')
        with mock.patch.object(universal_worker.rut_paths, 'ROOT', self.root):
            line = ['append', '--collision-file', self.tail[0], self.input, '--', *self.tail]
            self.assertEqual(self.run_studio(*line)[1], self.root / 'model')

    def test_normalize_animation_takes_the_options_of_the_program(self):
        import universal_studio_native

        seen = []
        with mock.patch.object(universal_studio_native, 'main', side_effect=lambda args: seen.append((args, Path.cwd()))):
            line = ['--universal-cli', sys.executable, '--universal-working', str(self.root / 'model')]
            universal_worker._dispatch('studio', ['normalize-animation', *line, '--out', 'build', 'model.rmdl'])
        self.assertEqual(seen, [(['--out', 'build', 'model.rmdl'], self.root / 'model')])

    def test_no_input(self):
        self.assertIsNone(self.run_studio('--help')[1])
        self.assertIsNone(self.run_studio('compile', '--out', 'build')[1])


if __name__ == '__main__':
    unittest.main()

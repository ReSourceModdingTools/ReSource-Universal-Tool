"""Normalize animations writes a result: it stays however often the same model is normalized into other folders, and a run
that fails while writing leaves no folder. Needs a built remdl.exe."""

from pathlib import Path
import json
import os
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(Path(__file__).resolve().parent), str(ROOT / 'app/scripts')]
from studio_shipped_model_tests import run, smd  # noqa: E402
import universal_worker  # noqa: E402

universal_worker.configure_paths()
import universal_studio_native  # noqa: E402


class Normalize(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)
        (self.folder / 'mesh.smd').write_text(smd(['a']))
        qc = self.folder / 'm.qc'
        qc.write_text('$modelname "test/m.mdl"\n$cdmaterials "models/test"\n$body "b" "mesh.smd"\n$sequence "idle" "mesh.smd"\n')
        result = run('compile', '--target', 'tf2', '--out', self.folder / 'model', qc)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.model = next((self.folder / 'model').rglob('*.mdl'))

    def test_every_result_stays(self):
        # A cleanup that is always due: the shared one waits a minute between 2 passes.
        home = self.folder / 'cleanup'
        home.mkdir()
        (home / 'settings.json').write_text(json.dumps({'interval_seconds': 0}))
        with mock.patch.dict(os.environ, RESOURCE_CLEANUP_HOME=str(home)):
            for number in range(4):
                out = self.folder / f'n{number}'
                self.assertEqual(universal_studio_native.main(['--out', str(out), str(self.model)]), 0)
            for number in range(4):
                names = [path.name for path in (self.folder / f'n{number}').iterdir()]
                self.assertIn('m.rrig', names)
                self.assertFalse([name for name in names if name.startswith('.')], 'only the results are in the folder')

    def test_a_model_as_the_rig_is_not_written_as_a_rig(self):
        apex = run('compile', '--target', 'apex-s3', '--out', self.folder / 'apex', self.folder / 'm.qc')
        self.assertEqual(apex.returncode, 0, apex.stderr)
        rig = next((self.folder / 'apex').rglob('*.rmdl'))
        first = self.folder / 'first'
        universal_studio_native.main(['--out', str(first), str(self.model)])
        out = self.folder / 'n'
        universal_studio_native.main(['--rig', str(rig), '--out', str(out), str(next(first.glob('*.rseq')))])
        self.assertTrue(list(out.glob('*.rseq')))
        self.assertFalse(list(out.glob('*.rrig')))
        self.assertEqual(json.loads(next(out.glob('*.json')).read_text())['rig'], str(rig))

    def test_a_failed_write_leaves_no_folder(self):
        out = self.folder / 'n'
        with mock.patch.object(Path, 'write_bytes', side_effect=OSError('disk full')), self.assertRaises(OSError):
            universal_studio_native.main(['--out', str(out), str(self.model)])
        self.assertFalse(out.exists())


if __name__ == '__main__':
    unittest.main()

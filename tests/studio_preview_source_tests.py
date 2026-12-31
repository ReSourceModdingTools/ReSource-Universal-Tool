"""The preview build of a QC makes what the QC holds: a static model without a rig, a moving one with its sequences."""

from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from studio_break_tests import ROOT, only, remdl  # noqa: E402

EXAMPLES = ROOT / 'app/tutorials/examples/remdl'


def built(source, *flags):
    """The file types the preview of a source leaves in its folder."""
    folder = Path(tempfile.mkdtemp(prefix='rut-remdl-'))
    try:
        run = subprocess.run(
            [sys.executable, ROOT / 'app/scripts/universal_worker.py', 'studio', 'preview-source', *flags, folder, source],
            capture_output=True, text=True, timeout=300)
        return run.returncode, run.stdout + run.stderr, {path.suffix for path in folder.rglob('*') if path.is_file()}
    finally:
        shutil.rmtree(folder)


class PreviewSource(unittest.TestCase):
    def test_every_example_has_a_model(self):
        for source in sorted(EXAMPLES.glob('*.qc')):
            with self.subTest(source=source.name):
                code, text, made = built(source)
                self.assertEqual(code, 0, text)
                self.assertIn('.rmdl', made)

    def test_sequences_and_rigs_without_a_mesh(self):
        with tempfile.TemporaryDirectory() as folder:
            for name in ('arm.smd', 'arm_idle.smd'):
                shutil.copy(EXAMPLES / name, folder)
            source = Path(folder) / 'moving.qc'
            sequence = '$sequence "idle" "arm_idle.smd" fps 30 loop\n'
            source.write_text('$modelname "props/moving.mdl"\n$body "arm" "arm.smd"\n$cdmaterials ""\n' + sequence)
            code, text, made = built(source)
            self.assertEqual(code, 0, text)
            self.assertLessEqual({'.rmdl', '.rseq'}, made)
            source.write_text('$modelname "props/moving.mdl"\n$body "arm" "arm.smd"\n$cdmaterials ""\n')
            code, text, made = built(source)
            self.assertEqual(code, 0, text)
            self.assertLessEqual({'.rmdl', '.rrig'}, made)
            source.write_text('$modelname "props/moving.mdl"\n' + sequence)
            code, text, made = built(source)
            self.assertEqual(code, 0, text)
            self.assertLessEqual({'.rrig', '.rseq'}, made)

    def test_a_model_gives_the_sequences_it_holds(self):
        with tempfile.TemporaryDirectory() as folder:
            for target, kind in (('tf2', '.mdl'), ('apex-s3', '.rmdl')):
                for name, wanted in (('arm', {'.rrig', '.rseq'}), ('crate_plain', set())):
                    with self.subTest(target=target, name=name):
                        out = Path(folder) / target / name
                        done = remdl('compile', '--target', target, '--out', out, EXAMPLES / f'{name}.qc')
                        self.assertEqual(done.returncode, 0, done.stderr)
                        code, text, made = built(only(out, kind), '--animation')
                        self.assertEqual(code, 0, text)
                        self.assertEqual(made & {'.rrig', '.rseq'}, wanted)


if __name__ == '__main__':
    unittest.main()

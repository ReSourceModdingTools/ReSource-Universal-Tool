"""Native animation banks and output lists of any size: only the format and the memory set a limit.

Needs a built remdl.exe.
"""

import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
from studio_break_tests import ROOT, box, only, remdl  # noqa: E402

sys.path[:0] = [str(ROOT / x) for x in ('modules/ReMDL/scripts', 'modules/RePort/porting')]
import universal_studio_native  # noqa: E402
from universal_studio_artifacts import run_studio  # noqa: E402

SEQUENCES = 1100


class LargeInput(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        records = mock.patch.dict(os.environ, RESOURCE_CLEANUP_HOME=str(self.root / 'records'))
        records.start()
        self.addCleanup(records.stop)

    def test_bank_with_many_sequences(self):
        (self.root / 'box.smd').write_text(box())
        lines = ['$modelname "test/box.mdl"', '$cdmaterials "test"', '$body "body" "box.smd"']
        lines += [f'$sequence "s{i}" "box.smd"' for i in range(SEQUENCES)]
        (self.root / 'box.qc').write_text('\n'.join(lines) + '\n')
        # A model that keeps its sequences inside: always in TF|2, by choice in Season 3.
        for suffix, target in (('.mdl', ['tf2']), ('.rmdl', ['apex-s3', '--outputs', 'rmdl,rrig'])):
            result = remdl('compile', '--target', *target, '--out', self.root / 'built', self.root / 'box.qc')
            self.assertEqual(result.returncode, 0, result.stderr)
            with self.subTest(suffix=suffix), contextlib.redirect_stdout(io.StringIO()):
                out = self.root / ('bank' + suffix)
                rig = ['--rig', str(only(self.root / 'built', '.rrig'))] if suffix == '.rmdl' else []
                model = str(only(self.root / 'built', suffix))
                universal_studio_native.main(['--out', str(out), *rig, model])
                self.assertEqual(len(list(out.glob('*.rseq'))), SEQUENCES)

    def test_every_written_file_is_listed(self):
        count = 10050
        script = self.root / 'write.py'
        script.write_text(
            'import pathlib, sys\n'
            'for i in range(int(sys.argv[2])):\n'
            '    path = pathlib.Path(sys.argv[1], f"{i}.smd"); path.touch(); print(path)\n'
        )
        captured = io.StringIO()
        with contextlib.redirect_stdout(captured):
            run_studio(sys.executable, [str(script), str(self.root), str(count)])
        self.assertEqual(len(json.loads(captured.getvalue().splitlines()[-1])['artifacts']), count)


if __name__ == '__main__':
    unittest.main()

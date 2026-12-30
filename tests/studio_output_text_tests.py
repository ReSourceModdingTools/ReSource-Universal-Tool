"""Paths and messages of remdl.exe reach the window whole, whatever letters they hold. Needs a built remdl.exe."""

import contextlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from studio_break_tests import REMDL, ROOT, write_qc  # noqa: E402

sys.path.insert(0, str(ROOT / 'modules/ReMDL/scripts'))
from universal_studio_artifacts import run_studio  # noqa: E402

# Letters inside and outside the Windows code page of most systems.
FOLDER = 'M\u00fcller \u043c\u043e\u0434\u0435\u043b\u044c \u6a21\u578b'


class OutputText(unittest.TestCase):
    def run_window(self, *args):
        captured = io.StringIO()
        with contextlib.redirect_stdout(captured):
            code = run_studio(REMDL, [str(x) for x in args])
        return code, captured.getvalue()

    def test_window_gets_every_written_file(self):
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder).resolve() / FOLDER
            qc = write_qc(Path(folder).resolve() / 'source', '')
            code, text = self.run_window('compile', '--target', 'both', '--out', out, qc)
            self.assertEqual(code, 0, text)
            records = [json.loads(x) for x in text.splitlines() if x.startswith('{')]
            self.assertEqual(len(records), 1, 'The window was told about no files:\n' + text)
            told = {Path(x['path']) for x in records[0]['artifacts']}
            self.assertEqual(told, {x for x in out.rglob('*') if x.is_file()})

    def test_worker_passes_the_paths_on(self):
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder).resolve() / FOLDER
            qc = write_qc(Path(folder).resolve() / 'source', '')
            worker = ROOT / 'app/scripts/universal_worker.py'
            command = [sys.executable, '-B', worker, 'studio', '--universal-cli', REMDL, 'compile']
            result = subprocess.run(
                [*map(str, command), '--target', 'tf2', '--out', str(out), str(qc)],
                capture_output=True,
                timeout=300,
                env={**os.environ, 'PYTHONUTF8': '0', 'PYTHONIOENCODING': ''},
            )
            text = result.stdout.decode('utf-8')
            self.assertEqual(result.returncode, 0, text + result.stderr.decode('utf-8', 'replace'))
            self.assertIn(FOLDER, text)

    def test_error_names_the_file(self):
        with tempfile.TemporaryDirectory() as folder:
            missing = Path(folder).resolve() / FOLDER / 'none.qc'
            code, text = self.run_window('compile', '--target', 'both', '--out', folder, missing)
            self.assertEqual(code, 1)
            self.assertIn(FOLDER, text)


if __name__ == '__main__':
    unittest.main()

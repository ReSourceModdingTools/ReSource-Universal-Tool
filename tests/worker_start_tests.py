"""A script RUT starts keeps its compiled code in the workspace: no start compiles it again, no source folder gets files."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CODE = 'import sys; sys.path.insert(0, sys.argv[1]); import rut_paths; sys.path.insert(0, sys.argv[2]); import part; print(part.VALUE)'


class CompiledCode(unittest.TestCase):
    def test_kept_in_the_workspace_and_renewed_with_the_script(self):
        with tempfile.TemporaryDirectory() as work:
            code, space = Path(work, 'code'), Path(work, 'space')
            code.mkdir()
            script = code / 'part.py'

            def start():
                return subprocess.run(
                    [sys.executable, '-B', '-c', CODE, str(ROOT / 'foundation/scripts'), str(code)],
                    env={**os.environ, 'RUT_WORKSPACE': str(space)}, capture_output=True, text=True, check=True,
                ).stdout.strip()

            script.write_text('VALUE = 1\n')
            self.assertEqual(start(), '1')
            kept = list(space.rglob('part.*.pyc'))
            self.assertEqual(len(kept), 1)
            self.assertEqual([p.name for p in code.iterdir()], ['part.py'])
            script.write_text('VALUE = 234\n')
            self.assertEqual(start(), '234')
            self.assertEqual(list(space.rglob('part.*.pyc')), kept)


if __name__ == '__main__':
    unittest.main()

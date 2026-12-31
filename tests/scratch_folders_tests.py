"""A scratch folder of a script is written down while it is used, so that a killed run leaves nothing for good."""

import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / 'foundation/scripts'
WORK = """
import os, sys
sys.path.insert(0, sys.argv[1])
from rut_scratch import TemporaryDirectory
try:
    with TemporaryDirectory(prefix='rut-scratch-tests-', dir=sys.argv[2]) as folder:
        open(os.path.join(folder, 'file'), 'w').close()
        print(folder, flush=True)
        if sys.argv[3] == 'killed':
            sys.stdin.read()
        if sys.argv[3] == 'failed':
            raise ValueError('failed')
except ValueError:
    pass
"""


@unittest.skipUnless(os.name == 'nt', 'The records are read on Windows')
class Scratch(unittest.TestCase):
    def run_script(self, how):
        """(the scratch folder, the records of it)."""
        with subprocess.Popen(
            [sys.executable, '-c', WORK, str(SCRIPTS), str(self.root), how],
            env={**os.environ, 'RUT_WORKSPACE': str(self.root / 'workspace')},
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
        ) as process:
            folder = Path(process.stdout.readline().strip())
            if how == 'killed':
                process.kill()
        records = [x.read_text('utf-8').splitlines() for x in (self.root / 'workspace/scratch').glob(f'{process.pid}-*.txt')]
        return folder, [line.partition(' ') for lines in records for line in lines]

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()

    def test_a_finished_or_failed_run_removes_its_folder(self):
        for how in ('finished', 'failed'):
            with self.subTest(how):
                self.assertFalse(self.run_script(how)[0].exists())

    def test_a_killed_run_leaves_a_record(self):
        """formats/scratch.cpp removes the folder with it: the time tells it apart from a later folder of that name."""
        folder, records = self.run_script('killed')
        self.assertTrue((folder / 'file').is_file())
        found = folder.stat()
        created = getattr(found, 'st_birthtime_ns', found.st_ctime_ns) // 100 + 116444736000000000
        self.assertEqual([(int(time), Path(path)) for time, _, path in records], [(created, folder)])

    def test_the_porter_makes_no_folder_that_is_not_recorded(self):
        unrecorded = re.compile(r'tempfile\.(TemporaryDirectory|mkdtemp)|from tempfile import .*(TemporaryDirectory|mkdtemp)')
        found = [
            f'{file.relative_to(ROOT).as_posix()}:{number}'
            for file in (ROOT / 'modules/RePort').rglob('*.py')
            for number, line in enumerate(file.read_text('utf-8-sig').splitlines(), 1)
            if unrecorded.search(line)
        ]
        self.assertEqual(found, [])


if __name__ == '__main__':
    unittest.main()

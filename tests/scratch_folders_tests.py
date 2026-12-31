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
        """formats/scratch.cpp and sweep() remove the folder with it: the time tells it apart from a later folder of that name."""
        folder, records = self.run_script('killed')
        self.assertTrue((folder / 'file').is_file())
        found = folder.stat()
        created = getattr(found, 'st_birthtime_ns', found.st_ctime_ns) // 100 + 116444736000000000
        self.assertEqual([(int(time), Path(path)) for time, _, path in records], [(created, folder)])

    def test_the_next_run_of_a_script_removes_what_a_killed_one_left(self):
        killed, _ = self.run_script('killed')
        records = self.root / 'workspace/scratch'
        elsewhere = self.root / 'not recorded'
        elsewhere.mkdir()
        self.assertFalse(self.run_script('finished')[0].exists())
        self.assertFalse(killed.exists())
        self.assertTrue(elsewhere.is_dir())
        self.assertEqual(len(list(records.iterdir())), 1)  # of the finished run, which could not remove its own

    def test_a_later_folder_of_the_same_name_and_a_running_process_are_left_alone(self):
        folder, _ = self.run_script('killed')
        record = next((self.root / 'workspace/scratch').iterdir())
        text = record.read_text('utf-8')
        record.write_text(text.replace(text.split(' ')[0], '1'), 'utf-8')
        self.run_script('finished')
        self.assertTrue(folder.is_dir())
        with subprocess.Popen(
            [sys.executable, '-c', WORK, str(SCRIPTS), str(self.root), 'killed'],
            env={**os.environ, 'RUT_WORKSPACE': str(self.root / 'workspace')},
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
        ) as process:
            running = Path(process.stdout.readline().strip())
            self.run_script('finished')
            self.assertTrue(running.is_dir())
            process.stdin.close()
            process.wait()
        self.assertFalse(running.exists())

    def test_a_folder_that_cannot_be_deleted_is_named_and_goes_later(self):
        code = WORK.replace("        if sys.argv[3] == 'killed':", "        kept = open(os.path.join(folder, 'file'))\n        if sys.argv[3] == 'killed':")
        done = subprocess.run(
            [sys.executable, '-c', code, str(SCRIPTS), str(self.root), 'finished'],
            env={**os.environ, 'RUT_WORKSPACE': str(self.root / 'workspace')}, capture_output=True, text=True)
        folder = Path(done.stdout.strip())
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertTrue(folder.exists())  # Windows refuses while a reader without delete sharing has it
        self.assertIn(str(folder), done.stderr)
        self.run_script('finished')
        self.assertFalse(folder.exists())

    def test_no_script_makes_a_folder_that_is_not_recorded(self):
        unrecorded = re.compile(r'\btempfile\.(TemporaryDirectory|mkdtemp)\(|from tempfile import .*(TemporaryDirectory|mkdtemp)')
        # What a user never runs: tests, and the tools that make a release or a plugin. The add-on runs in Blender, without RUT.
        tools = re.compile(r'(^|/)(tests?|tools|repackage/source)/|^(plugins|blender)/')
        names = subprocess.run(['git', 'ls-files', '*.py'], cwd=ROOT, capture_output=True, text=True, check=True).stdout.split('\n')
        found = [
            f'{name}:{number}'
            for name in names if name and not tools.search(name)
            for number, line in enumerate((ROOT / name).read_text('utf-8-sig').splitlines(), 1)
            if unrecorded.search(line)
        ]
        self.assertEqual(found, [])


if __name__ == '__main__':
    unittest.main()

"""Many programs take the same new lock at the same moment: each gets it, 1 at a time, and none fails.
Usage: python tests/lock_start_tests.py"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PROGRAMS, ROUNDS = 12, 15
CHILD = '''
import sys, time
from pathlib import Path
root, which, folder, begin = Path(sys.argv[1]), sys.argv[2], Path(sys.argv[3]), float(sys.argv[4])
sys.path[:0] = [str(root / p) for p in ('foundation/scripts', 'app/scripts', 'formats/scripts')]
import universal_project, universal_resources
def lock(at):
    if which == 'pool':
        universal_resources.ROOT = at
        return universal_resources._locked()
    return universal_project._locked(at / 'project.json')
while time.time() < begin:
    pass
for number in range(int(sys.argv[5])):
    with lock(folder / str(number)):
        count = folder / f'{number}.count'
        count.write_text(str(int(count.read_text() if count.exists() else 0) + 1))
'''


class Start(unittest.TestCase):
    def take(self, which):
        import time

        with tempfile.TemporaryDirectory() as folder:
            words = [sys.executable, '-c', CHILD, str(ROOT), which, folder, str(time.time() + 6), str(ROUNDS)]
            with ThreadPoolExecutor(PROGRAMS) as jobs:
                done = list(jobs.map(lambda _: subprocess.run(words, capture_output=True, text=True), range(PROGRAMS)))
            self.assertEqual([d.stderr[-300:] for d in done if d.returncode], [])
            self.assertEqual({Path(folder, f'{n}.count').read_text() for n in range(ROUNDS)}, {str(PROGRAMS)})

    def test_the_pool_of_resources(self):
        self.take('pool')

    def test_a_project(self):
        self.take('project')


if __name__ == '__main__':
    unittest.main()

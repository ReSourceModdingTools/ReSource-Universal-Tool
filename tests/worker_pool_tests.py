"""No worker, and nothing a worker started, stays when the program that made the pool is stopped."""

import os
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'app/scripts'))
import universal_resources as resources  # noqa: E402

PROGRAM = """
import os, subprocess, sys, time
sys.path.insert(0, sys.argv[1])
from universal_resources import WorkerPool

def work(folder):
    child = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(120)'])
    open(os.path.join(folder, f'{os.getpid()} {child.pid}'), 'w').close()
    time.sleep(1)

if __name__ == '__main__':
    with WorkerPool(3) as pool:
        list(pool.map(work, [sys.argv[2]] * 3))
        print('waiting', flush=True)
        time.sleep(120)
"""


def alive(pid):
    return resources._process(pid) is not None


class Pool(unittest.TestCase):
    def test_nothing_outlives_a_stopped_program(self):
        with tempfile.TemporaryDirectory() as folder:
            program, notes = Path(folder) / 'program.py', Path(folder) / 'notes'
            program.write_text(PROGRAM, encoding='utf-8')
            notes.mkdir()
            command = [sys.executable, program, ROOT / 'app/scripts', notes]
            with subprocess.Popen(command, stdout=subprocess.PIPE) as owner:
                self.assertEqual(owner.stdout.readline().strip(), b'waiting')
                started = {int(pid) for note in os.listdir(notes) for pid in note.split()}
                self.assertGreaterEqual(len(started), 4)
                self.assertTrue(all(map(alive, started)))
                owner.kill()
            end = time.monotonic() + 20
            while (left := [pid for pid in started if alive(pid)]) and time.monotonic() < end:
                time.sleep(0.1)
            self.assertEqual(left, [])

    def test_a_pool_gives_its_results_and_starts_with_what_it_is_told(self):
        with resources.WorkerPool(2, initializer=os.putenv, initargs=('RUT_POOL_TEST', '1')) as pool:
            self.assertEqual(list(pool.map(abs, [-1, -2, -3])), [1, 2, 3])


if __name__ == '__main__':
    unittest.main()

"""A busy cleanup database must delay a cache lease, never take the cache away."""

import os
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'app/scripts'), str(ROOT / 'foundation/scripts')]
import rut_file_lock  # noqa: E402
import universal_cleanup as cleanup  # noqa: E402


class CacheLease(unittest.TestCase):
    def test_lease_waits_for_a_running_cleanup(self):
        with tempfile.TemporaryDirectory() as folder:
            before = cleanup.store, cleanup.config
            cleanup.store = lambda: Path(folder) / 'store'
            cleanup.config = lambda: {'enabled': True, 'cache_gib': 1}
            try:
                cleanup.db().close()
                held = threading.Event()

                def hold():
                    c = sqlite3.connect(Path(folder) / 'store/retention.sqlite')
                    c.execute('BEGIN IMMEDIATE')
                    held.set()
                    time.sleep(1)
                    c.rollback()
                    c.close()

                holder = threading.Thread(target=hold)
                holder.start()
                held.wait()
                with cleanup.cache_session(Path(folder) / 'cache') as available:
                    self.assertTrue(available)
                holder.join()
            finally:
                cleanup.store, cleanup.config = before


class FileLock(unittest.TestCase):
    def test_a_stopped_program_leaves_no_lock(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'key.lock'
            code = (
                'import sys, time; sys.path.insert(0, sys.argv[1]); import rut_file_lock\n'
                "with rut_file_lock.file_lock(sys.argv[2]): print('held', flush=True); time.sleep(60)"
            )
            holder = subprocess.Popen(
                [sys.executable, '-c', code, str(ROOT / 'foundation/scripts'), str(path)], stdout=subprocess.PIPE
            )
            try:
                holder.stdout.readline()
                self.assertEqual(rut_file_lock._state(path), 'held')
            finally:
                holder.kill()
                holder.communicate()
            with rut_file_lock.file_lock(path):
                self.assertTrue(path.exists())
            self.assertFalse(path.exists())

    def test_the_old_lock_folder_of_a_stopped_program_goes(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'key.lock'
            path.mkdir()
            os.utime(path, (0, 0))
            with rut_file_lock.file_lock(path):
                self.assertTrue(path.is_file())


if __name__ == '__main__':
    unittest.main()

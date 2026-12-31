"""A busy cleanup database must delay a cache lease, never take the cache away."""

import json
import os
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock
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

    def test_nothing_is_trimmed_before_the_install_ends(self):
        key, receipt = 'a' * 64, {'schema': 'resource-work-cache-v1', 'namespace': 'jobs'}
        with tempfile.TemporaryDirectory() as folder:
            root, jobs = Path(folder).resolve() / 'cache', Path(folder).resolve() / 'cache/jobs'
            jobs.mkdir(parents=True)
            (jobs / f'{key}.bin').write_bytes(bytes(3000))
            (jobs / f'{key}.json').write_text(json.dumps({'key': key, 'identity': receipt}))
            settings = {'enabled': True, 'cache_gib': 1000 / 1024**3}
            with mock.patch.object(cleanup, 'store', lambda: Path(folder) / 'store'), mock.patch.object(cleanup, 'config', lambda: settings):
                with cleanup.cache_session(root):  # the install
                    with cleanup.cache_session(root):  # 1 of its programs
                        pass
                    self.assertTrue((jobs / f'{key}.bin').exists())
                self.assertFalse((jobs / f'{key}.bin').exists())


class TaggedFolders(unittest.TestCase):
    def test_oldest_files_go_and_untagged_folders_stay(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder).resolve()
            for name in ('pictures', 'other'):
                (root / name / 'inner').mkdir(parents=True)
                (root / name / 'inner/kept').write_bytes(bytes(500))
                for age in range(4):
                    file = root / name / f'{age}.png'
                    file.write_bytes(bytes(100))
                    os.utime(file, (1000 - age, 1000 - age))
            (root / 'pictures' / cleanup.CACHE_TAG).write_text(cleanup.CACHE_TAG_TEXT)
            self.assertEqual(cleanup.trim_tagged(root, lambda folder, held: 250), 200)
            self.assertEqual(sorted(p.name for p in (root / 'pictures').glob('*.png')), ['0.png', '1.png'])
            self.assertTrue((root / 'pictures/inner/kept').exists())
            self.assertEqual(len(list((root / 'other').glob('*.png'))), 4)
            self.assertEqual(cleanup.trim_tagged(root, lambda folder, held: 250), 0)
            self.assertEqual(cleanup.trim_tagged(root / 'missing', lambda folder, held: 250), 0)

    def test_a_cache_may_fill_the_disk_up_to_the_space_that_stays_free(self):
        disk = mock.Mock(free=30 * 1024**3)
        with mock.patch.object(cleanup.shutil, 'disk_usage', return_value=disk):
            self.assertEqual(cleanup.cache_limit({'cache_gib': None, 'min_free_gib': 20}, '.', 5 * 1024**3), 15 * 1024**3)
            self.assertEqual(cleanup.cache_limit({'cache_gib': 1, 'min_free_gib': 20}, '.', 5 * 1024**3), 1024**3)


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

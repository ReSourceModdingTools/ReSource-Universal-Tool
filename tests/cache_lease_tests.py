"""A busy cleanup database must delay a cache lease, never take the cache away."""

import sqlite3
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'app/scripts'))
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


if __name__ == '__main__':
    unittest.main()

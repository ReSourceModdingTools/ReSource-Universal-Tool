"""The hash of a file is read once, and never kept for a file that changed."""
import hashlib
import os
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
for folder in ('foundation/scripts', 'modules/RePort/porting'):
    sys.path.insert(0, str(ROOT / folder))
import port_packages


class Digest(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.file = Path(self.folder.name) / 'a.bin'

    def wait(self):
        time.sleep(3 * port_packages._file_clock_tick() / 1e9)

    def reads(self, path):
        with mock.patch.object(port_packages.hashlib, 'sha256', wraps=hashlib.sha256) as made:
            value = port_packages._sha256(path)
        self.assertEqual(hashlib.sha256(Path(path).read_bytes()).hexdigest(), value)
        return made.call_count

    def test_moved_and_linked_files_are_read_once(self):
        self.file.write_bytes(b'one')
        self.wait()
        self.assertEqual(1, self.reads(self.file))
        other = self.file.with_name('b.bin')
        os.link(self.file, other)
        self.assertEqual(0, self.reads(other))
        self.assertEqual(0, self.reads(self.file.rename(self.file.with_name('c.bin'))))

    def test_a_changed_file_is_read_again(self):
        self.file.write_bytes(b'one')
        self.wait()
        self.reads(self.file)
        self.file.write_bytes(b'two')
        self.assertEqual(1, self.reads(self.file))

    def test_quick_rewrites_of_the_same_size_are_never_missed(self):
        for number in range(300):
            self.file.write_bytes(b'%04d' % number)
            self.reads(self.file)


if __name__ == '__main__':
    unittest.main()

"""Finished exports go to their place with 1 rename, or file by file when that cannot work."""
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(ROOT / 'modules/RePort/porting')]
import port_packages  # noqa: E402


class PublishTree(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        self.source, self.target = self.root / 'work/export', self.root / 'out/run'
        (self.source / 'a/b').mkdir(parents=True)
        (self.source / 'a/b/one.txt').write_bytes(b'1')
        (self.source / 'two.txt').write_bytes(b'2')

    def files(self):
        return {p.relative_to(self.target).as_posix(): p.read_bytes() for p in self.target.rglob('*') if p.is_file()}

    def test_a_new_place_takes_the_whole_folder(self):
        with mock.patch.object(port_packages.rut_scratch, 'by_folder', side_effect=AssertionError('file by file')):
            made = port_packages._publish_tree(self.source, self.target)
        self.assertEqual({self.target / 'a/b/one.txt', self.target / 'two.txt'}, set(made))
        self.assertEqual({'a/b/one.txt': b'1', 'two.txt': b'2'}, self.files())
        self.assertFalse(self.source.exists())

    def test_files_beside_it_stay(self):
        self.target.mkdir(parents=True)
        (self.target / 'old.txt').write_bytes(b'0')
        port_packages._publish_tree(self.source, self.target)
        self.assertEqual({'a/b/one.txt': b'1', 'two.txt': b'2', 'old.txt': b'0'}, self.files())

    def test_an_existing_file_is_never_replaced(self):
        self.target.mkdir(parents=True)
        (self.target / 'two.txt').write_bytes(b'mine')
        with self.assertRaises(FileExistsError):
            port_packages._publish_tree(self.source, self.target)
        self.assertEqual(b'mine', (self.target / 'two.txt').read_bytes())

    def test_a_refused_rename_goes_file_by_file(self):
        rename = os.rename

        def refuse(old, new):
            if os.path.isdir(old):
                raise PermissionError(old)
            rename(old, new)

        with mock.patch.object(port_packages.os, 'rename', refuse):
            port_packages._publish_tree(self.source, self.target)
        self.assertEqual({'a/b/one.txt': b'1', 'two.txt': b'2'}, self.files())

    def test_the_readers_cache_is_left_behind(self):
        (self.source / 'rsx_cache_db.bin').write_bytes(b'x')
        port_packages._publish_tree(self.source, self.target)
        self.assertEqual({'a/b/one.txt': b'1', 'two.txt': b'2'}, self.files())


if __name__ == '__main__':
    unittest.main()

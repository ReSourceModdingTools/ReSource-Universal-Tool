"""rut_scratch.remove deletes all of a folder RUT made and nothing outside it."""

import os
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'foundation/scripts'))
import rut_scratch  # noqa: E402


class Remove(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.top = Path(temp.name)

    def test_read_only_files_and_folders_in_folders_are_removed(self):
        work = self.top / 'work'
        for index in range(50):
            file = work / str(index % 5) / 'deep' / f'{index}.bin'
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(b'x')
            if index % 2:
                os.chmod(file, 0o444)
        rut_scratch.remove(work)
        self.assertFalse(work.exists())

    def test_links_to_the_same_read_only_file_are_removed(self):
        work = self.top / 'work'
        shared = self.top / 'shared'
        shared.write_bytes(b'x')
        for index in range(400):
            folder = work / str(index % 40)
            folder.mkdir(parents=True, exist_ok=True)
            os.link(shared, folder / str(index))
        os.chmod(shared, 0o444)
        rut_scratch.remove(work)
        self.assertFalse(work.exists())
        self.assertEqual(shared.read_bytes(), b'x')
        os.chmod(shared, 0o666)

    @unittest.skipUnless(os.name == 'nt', 'folder links of Windows')
    def test_what_a_folder_link_leads_to_stays(self):
        import _winapi

        kept, work = self.top / 'kept', self.top / 'work'
        kept.mkdir()
        work.mkdir()
        (kept / 'file').write_text('kept')
        _winapi.CreateJunction(str(kept), str(work / 'link'))
        rut_scratch.remove(work)
        self.assertFalse(work.exists())
        self.assertEqual((kept / 'file').read_text(), 'kept')

    def test_a_missing_folder_is_an_error(self):
        with self.assertRaises(FileNotFoundError):
            rut_scratch.remove(self.top / 'none')



class ByFolder(unittest.TestCase):
    def test_a_folder_is_never_worked_on_by_2_threads_and_results_keep_their_order(self):
        import threading
        import time

        busy, clashes = set(), []

        def work(item):
            folder = item.split('/')[0]
            if folder in busy:
                clashes.append(item)
            busy.add(folder)
            time.sleep(0.001)
            busy.discard(folder)
            return item, threading.get_ident()

        items = [f'{i % 5}/{i}' for i in range(100)]
        results = rut_scratch.by_folder(work, items, str)
        self.assertEqual([r[0] for r in results], items)
        self.assertEqual(clashes, [])

    def test_an_error_reaches_the_caller(self):
        with self.assertRaises(ZeroDivisionError):
            rut_scratch.by_folder(lambda item: 1 // item, [1, 0], str)


if __name__ == '__main__':
    unittest.main()

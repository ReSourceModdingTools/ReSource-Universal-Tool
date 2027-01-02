"""rut_scratch: its folders have the rights of their parent, and remove deletes all of one and nothing outside it."""

import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
import threading
import time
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
        # They share 1 flag: the file it is a link to, in a cache for example, must stay protected.
        self.assertFalse(os.stat(shared).st_mode & stat.S_IWRITE)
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

    def test_the_folder_of_a_process_is_deleted_when_it_ends(self):
        made = subprocess.run([sys.executable, '-c', 'import sys; sys.path.insert(0, sys.argv[1])\n'
                               'import rut_paths; rut_paths.bootstrap()\nimport rut_scratch\n'
                               "folder = rut_scratch.folder('rut-', sys.argv[2])\n"
                               "(folder / 'in').mkdir(); (folder / 'in/file').write_text('x'); print(folder)",
                               str(Path(rut_scratch.__file__).parent), str(self.top)], capture_output=True, text=True)
        self.assertEqual((made.returncode, made.stderr), (0, ''))
        self.assertFalse(Path(made.stdout.strip()).exists())

    def test_a_missing_folder_is_an_error(self):
        with self.assertRaises(FileNotFoundError):
            rut_scratch.remove(self.top / 'none')


@unittest.skipUnless(os.name == 'nt', 'rights of Windows')
class Rights(unittest.TestCase):
    """What is moved or linked out of a scratch folder keeps the rights it got there, so they must be those of the parent."""

    def setUp(self):
        import shutil
        import uuid

        # Not a folder of tempfile: what is in one of those is locked in any case.
        self.top = Path(tempfile.gettempdir(), 'rut-rights-' + uuid.uuid4().hex)
        self.top.mkdir()
        self.addCleanup(shutil.rmtree, self.top)
        (self.top / 'plain').write_bytes(b'x')
        (self.top / 'plain folder').mkdir()

    def rights(self, path):
        import ctypes
        from ctypes import wintypes

        security, kernel = ctypes.WinDLL('advapi32', use_last_error=True), ctypes.WinDLL('kernel32')
        needed, text = wintypes.DWORD(), wintypes.LPWSTR()
        security.GetFileSecurityW(str(path), 4, None, 0, ctypes.byref(needed))  # 4: the access list
        found = ctypes.create_string_buffer(needed.value)
        if not security.GetFileSecurityW(str(path), 4, found, needed, ctypes.byref(needed)):
            raise ctypes.WinError(ctypes.get_last_error())
        if not security.ConvertSecurityDescriptorToStringSecurityDescriptorW(found, 1, 4, ctypes.byref(text), None):
            raise ctypes.WinError(ctypes.get_last_error())
        try:
            return text.value
        finally:
            kernel.LocalFree(text)

    def check(self, scratch):
        scratch, out = Path(scratch), self.top / 'out'
        out.mkdir()
        self.assertEqual(scratch.parent, self.top)
        (scratch / 'mod').mkdir()
        for name in ('moved', 'linked', 'mod/inside'):
            (scratch / name).write_bytes(b'x')
        os.replace(scratch / 'moved', out / 'moved')
        os.link(scratch / 'linked', out / 'linked')
        (scratch / 'mod').rename(out / 'mod')
        for name in ('moved', 'linked', 'mod/inside'):
            self.assertEqual(self.rights(out / name), self.rights(self.top / 'plain'), name)
        self.assertEqual(self.rights(out / 'mod'), self.rights(self.top / 'plain folder'))
        self.assertNotIn('D:P', self.rights(out / 'mod'))

    def test_a_folder_that_lasts_as_long_as_the_process(self):
        self.check(rut_scratch.folder('rut-', self.top))

    def test_a_folder_that_lasts_as_long_as_a_block(self):
        with rut_scratch.TemporaryDirectory(dir=self.top) as scratch:
            self.check(scratch)
            os.chmod(scratch, 0o555)
            Path(scratch, 'left').write_bytes(b'x')
            os.chmod(Path(scratch, 'left'), 0o444)
        self.assertFalse(Path(scratch).exists())

    def test_the_workspace_of_a_package_job(self):
        from unittest import mock

        sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'modules/RePort/porting'))
        import port_packages

        with mock.patch.object(port_packages.tempfile, 'gettempdir', return_value=str(self.top)):
            with port_packages._short_workspace() as scratch:
                self.check(scratch)


class Dropped(unittest.TestCase):
    def test_python_may_delete_it_while_this_thread_holds_the_lock_of_all_pools(self):
        """weakref.finalize runs in the middle of other work. A make stood still for good: the folder went through a pool, in submit()."""
        code = """
import concurrent.futures.thread as pools, faulthandler, gc, os, pathlib, sys, weakref
sys.path[:0] = sys.argv[1:3]
import rut_scratch, universal_resources
faulthandler.dump_traceback_later(20, exit=True)
class Owner: pass
owner, store = Owner(), rut_scratch.TemporaryDirectory()
owner.self = owner
for n in range(3):
    (pathlib.Path(store.name) / str(n)).mkdir()
    (file := pathlib.Path(store.name) / str(n) / 'a').write_text('a')
    file.chmod(0o444)
weakref.finalize(owner, store.dropped)
with pools._global_shutdown_lock:
    del owner
    gc.collect()
print(os.path.exists(store.name))
"""
        root = Path(__file__).resolve().parents[1]
        done = subprocess.run([sys.executable, '-c', code, str(root / 'foundation/scripts'), str(root / 'app/scripts')], capture_output=True, text=True)
        self.assertEqual((done.returncode, done.stdout.strip()), (0, 'False'), done.stderr[-2000:])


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


class Replace(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.old, self.new = Path(temp.name) / 'old', Path(temp.name) / 'new'
        self.old.write_bytes(b'old')
        self.new.write_bytes(b'new')

    @unittest.skipUnless(os.name == 'nt', 'Windows only')
    def test_a_file_that_is_being_read_is_replaced_once_the_reader_is_done(self):
        reader = open(self.old, 'rb')
        self.assertRaises(PermissionError, os.replace, self.new, self.old)
        threading.Timer(0.3, reader.close).start()
        rut_scratch.replace(self.new, self.old)
        self.assertEqual(self.old.read_bytes(), b'new')

    @unittest.skipUnless(os.name == 'nt', 'Windows only')
    def test_a_reader_that_never_ends_is_an_error_and_the_old_file_stays(self):
        with open(self.old, 'rb') as reader:
            self.assertRaises(PermissionError, rut_scratch.replace, self.new, self.old, patience=0.1)
            self.assertEqual(reader.read(), b'old')

    @unittest.skipUnless(os.name == 'nt', 'Windows only')
    def test_a_read_only_file_is_refused_at_once(self):
        os.chmod(self.old, 0o444)
        started = time.monotonic()
        self.assertRaises(PermissionError, rut_scratch.replace, self.new, self.old)
        self.assertLess(time.monotonic() - started, 5)
        os.chmod(self.old, 0o666)


if __name__ == '__main__':
    unittest.main()

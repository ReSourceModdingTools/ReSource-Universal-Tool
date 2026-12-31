"""Scratch folders of RUT's scripts.

They are written down while they exist, so what a cancelled, crashed or killed run leaves behind is removed by a later
run. formats/scratch.cpp reads the records and removes the folders. Never record the only copy of something, e.g. an old
version kept to be put back on failure.
"""

import atexit
import ctypes
import os
import secrets
import shutil
import stat
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from contextvars import copy_context
from ctypes import wintypes
from pathlib import Path

import rut_paths

EPOCH = 116444736000000000  # 1970 as a Windows file time


def _process_start():
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.GetCurrentProcess.restype = wintypes.HANDLE
    kernel.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
    times = [wintypes.FILETIME() for _ in range(4)]
    if not kernel.GetProcessTimes(kernel.GetCurrentProcess(), *map(ctypes.byref, times)):
        raise ctypes.WinError(ctypes.get_last_error())
    return times[0].dwHighDateTime << 32 | times[0].dwLowDateTime


def own(path):
    """Record a scratch file or folder this process created. Returns the path."""
    if os.name == 'nt':
        try:
            # An unrecorded folder is still removed by its owner in every case but a crash.
            found = os.stat(path)
            created = getattr(found, 'st_birthtime_ns', found.st_ctime_ns) // 100 + EPOCH
            journal = rut_paths.WORKSPACE / 'scratch'
            journal.mkdir(parents=True, exist_ok=True)
            with (journal / f'{os.getpid()}-{_process_start()}.txt').open('ab') as out:
                out.write(f'{created} {Path(path).resolve().as_posix()}\n'.encode())
        except OSError:
            pass
    return path


def by_folder(work, items, place):
    """Run work on every item, each folder on 1 thread. place(item) is the file it makes or removes. Results keep the order.

    Threads that make files in the same folder wait for each other: Windows then
    places about 200 a second, and 15,000 when every thread has its own folder.
    """
    items = list(items)
    folders = {}
    for index, item in enumerate(items):
        folders.setdefault(os.path.normcase(os.path.dirname(place(item))), []).append(index)
    results = [None] * len(items)

    def run(indexes):
        for index in indexes:
            results[index] = work(items[index])

    from universal_resources import pool_workers

    with ThreadPoolExecutor(max(1, pool_workers(None, len(folders), worker_mib=16))) as pool:
        jobs = [pool.submit(copy_context().run, run, indexes) for indexes in folders.values()]
        try:
            for job in jobs:
                job.result()
        finally:
            for job in jobs:
                job.cancel()
    return results


def _delete_read_only(path):
    """Delete a file whose links elsewhere stay read-only: they share the flag, so it must not be cleared for this."""
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateFileW.restype = wintypes.HANDLE
    kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    kernel.SetFileInformationByHandle.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    # DELETE access, shared with everyone, an existing file, the link itself and not what it leads to
    handle = kernel.CreateFileW(str(path), 0x10000, 7, None, 3, 0x200000, None)
    if handle == wintypes.HANDLE(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        flags = wintypes.DWORD(0x1 | 0x2 | 0x10)  # delete, at once, also when read-only (FILE_DISPOSITION_INFO_EX)
        if not kernel.SetFileInformationByHandle(handle, 21, ctypes.byref(flags), ctypes.sizeof(flags)):
            raise ctypes.WinError(ctypes.get_last_error())
    finally:
        kernel.CloseHandle(handle)


def delete(path):
    """Delete 1 file, also a read-only one. Its links in other folders keep their flag."""
    try:
        os.unlink(path)
    except PermissionError:
        try:
            _delete_read_only(path)
        except (AttributeError, OSError):  # another system or file system
            os.chmod(path, stat.S_IREAD | stat.S_IWRITE)
            os.unlink(path)


def _files(folder):
    """The files in a folder and its own folders. A link to a folder is not entered."""
    folders = [folder]
    while folders:
        with os.scandir(folders.pop()) as entries:
            for entry in entries:
                if entry.is_symlink() or entry.is_junction():
                    continue
                if entry.is_dir(follow_symlinks=False):
                    folders.append(entry.path)
                else:
                    yield entry.path


def remove(folder):
    """Delete a folder RUT made, many files at a time. Its caches are read-only, so that nothing changes them by accident.
    A link to another folder is removed, never what is in that folder."""
    def writable(again, path, _error):
        os.chmod(path, stat.S_IRWXU)
        again(path)

    by_folder(delete, _files(folder), str)
    shutil.rmtree(folder, onexc=writable)


def _when_free(step, staged, hopeless, patience):
    """Windows refuses a rename while a scanner, indexer or other reader has the file open: wait for it."""
    end, delay = time.monotonic() + patience, 0.01
    while True:
        try:
            step()
            return
        except OSError as error:
            if getattr(error, 'winerror', None) not in {5, 32, 33} or hopeless() or not staged.exists() or time.monotonic() >= end:
                raise
        time.sleep(delay)
        delay = min(delay * 2, 0.5)


def publish(staged, destination, patience=30):
    """Give a finished file or folder its name, which nothing has yet."""
    staged, destination = Path(staged), Path(destination)
    _when_free(lambda: staged.rename(destination), staged, destination.exists, patience)


def replace(staged, destination, patience=30):
    """Put a finished file in the place of an older one. Readers see the old or the new file."""
    staged, destination = Path(staged), Path(destination)

    def hopeless():
        try:
            info = destination.stat()
        except OSError:
            return False
        return stat.S_ISDIR(info.st_mode) or not info.st_mode & stat.S_IWRITE

    _when_free(lambda: os.replace(staged, destination), staged, hopeless, patience)


def make(prefix='rut-', parent=None):
    """A new empty folder with the rights of the folder it is in. The caller removes it, and records it with own().

    tempfile.mkdtemp and tempfile.TemporaryDirectory lock theirs to the account that made them. A file keeps its rights
    when it is moved or linked, so what leaves such a folder that way stays locked for everybody else.
    """
    parent = Path(parent or tempfile.gettempdir()).absolute()
    while True:
        path = parent / (prefix + secrets.token_hex(4))
        try:
            path.mkdir()
            return path
        except FileExistsError:
            pass


class TemporaryDirectory:
    """The scratch folder of a with block, for all scripts of RUT. Unlike tempfile.TemporaryDirectory it is recorded, so
    a killed run leaves nothing for good, and has the rights of its parent folder, so files can be moved out of it."""

    def __init__(self, prefix='rut-', dir=None):
        self.name = str(own(make(prefix, dir)))

    def __enter__(self):
        return self.name

    def __exit__(self, kind, error, trace):
        if os.path.exists(self.name):
            remove(self.name)


def folder(prefix, parent=None):
    """A new scratch folder that is removed when this process ends."""
    path = own(make(prefix, parent))
    atexit.register(shutil.rmtree, path, ignore_errors=True)
    return path

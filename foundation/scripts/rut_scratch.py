"""Scratch folders of RUT's scripts.

They are written down while they exist, so what a cancelled, crashed or killed run leaves behind is removed by a later
run. formats/scratch.cpp reads the records and removes the folders. Never record the only copy of something, e.g. an old
version kept to be put back on failure.
"""

import atexit
import ctypes
import os
import shutil
import tempfile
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


def folder(prefix, parent=None):
    """A new scratch folder that is removed when this process ends."""
    path = Path(own(tempfile.mkdtemp(prefix=prefix, dir=parent)))
    atexit.register(shutil.rmtree, path, ignore_errors=True)
    return path

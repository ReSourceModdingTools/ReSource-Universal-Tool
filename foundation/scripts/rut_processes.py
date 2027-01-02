"""The running programs of this PC, read from Windows itself: no other program is started for it."""

import ctypes as C
from ctypes import wintypes as W
import time

NO_MORE_FILES, INVALID_PARAMETER = 18, 87  # the end of a list; no process has this number
SETTLES = 1.0  # seconds in which a program that starts or ends gets a path or is gone; measured: under 0.3


class ProcessEntry(C.Structure):
    _fields_ = [
        ('size', W.DWORD),
        ('usage', W.DWORD),
        ('pid', W.DWORD),
        ('heap', C.c_size_t),
        ('module', W.DWORD),
        ('threads', W.DWORD),
        ('parent', W.DWORD),
        ('priority', W.LONG),
        ('flags', W.DWORD),
        ('name', W.WCHAR * 260),
    ]


class ModuleEntry(C.Structure):
    _fields_ = [
        ('size', W.DWORD),
        ('module_id', W.DWORD),
        ('pid', W.DWORD),
        ('global_usage', W.DWORD),
        ('process_usage', W.DWORD),
        ('base', C.c_void_p),
        ('bytes', W.DWORD),
        ('module', W.HMODULE),
        ('name', W.WCHAR * 256),
        ('path', W.WCHAR * 260),
    ]


def entries(api, flag, pid, record, first, following):
    """Each row of a snapshot. The same record is filled again for the next row. A list that breaks off raises OSError."""
    snapshot = api.k.CreateToolhelp32Snapshot
    snapshot.argtypes, snapshot.restype = [W.DWORD, W.DWORD], W.HANDLE
    handle = snapshot(flag, pid)
    if handle in (None, C.c_void_p(-1).value):
        raise C.WinError(C.get_last_error())
    try:
        row = record()
        row.size = C.sizeof(record)
        for func in (first, following):
            func.argtypes, func.restype = [W.HANDLE, C.POINTER(record)], W.BOOL
        valid = first(handle, C.byref(row))
        while valid:
            yield row
            valid = following(handle, C.byref(row))
        if (error := C.get_last_error()) != NO_MORE_FILES:
            raise C.WinError(error)
    finally:
        api.k.CloseHandle(handle)


def process_entries(api):
    return entries(api, 2, 0, ProcessEntry, api.k.Process32FirstW, api.k.Process32NextW)


def named(names, api=None):
    """Process numbers of the running programs with one of these file names."""
    from native_runtime import API

    wanted = {name.casefold() for name in names}
    return [row.pid for row in process_entries(api or API()) if row.name.casefold() in wanted]


def _look(api, pid):
    """(whether the program runs, its path or None when Windows does not tell it)."""
    # The right to wait tells an ended program from a running one. Without it the program counts as running.
    for rights in (0x101000, 0x1000):
        if handle := api.k.OpenProcess(rights, False, pid):
            break
        error = C.get_last_error()
    if not handle:
        return error != INVALID_PARAMETER, None
    try:
        try:
            path = api.image(handle)
        except OSError:
            path = None
        return bool(api.k.WaitForSingleObject(handle, 0)), path  # 0: it has ended and somebody still holds it
    finally:
        api.k.CloseHandle(handle)


def running(names):
    """[(process number, path of the program)] of those that still run. The path is None when Windows does not tell it.
    Raises OSError with the code of Windows when the programs cannot be listed."""
    from native_runtime import API

    api, found, until = API(), [], time.monotonic() + SETTLES
    for pid in named(names, api):
        # A program that is just starting or ending has no path for a moment, so such a one is asked again.
        while (now := _look(api, pid)) == (True, None) and time.monotonic() < until:
            time.sleep(0.02)
        if now[0]:
            found.append((pid, now[1]))
    return found

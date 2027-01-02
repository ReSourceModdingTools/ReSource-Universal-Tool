"""Scratch folders of RUT's scripts.

They are written down while they exist, so what a cancelled, crashed or killed run leaves behind is removed by a later
run: by sweep() here or by formats/scratch.cpp, which reads the same records by the same rules. Never record the only copy of something, e.g. an old
version kept to be put back on failure.
"""

import atexit
import ctypes
import os
import re
import secrets
import shutil
import stat
import sys
import tempfile
import threading
import time
from contextlib import contextmanager, suppress
from contextvars import copy_context
from ctypes import wintypes
from pathlib import Path

import rut_paths

EPOCH = 116444736000000000  # 1970 as a Windows file time
RECORD = re.compile(r'(\d+)-(\d+)\.txt')  # process id and its start
_sweeping, _swept = threading.Lock(), False


def _start_of(kernel, process):
    kernel.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
    times = [wintypes.FILETIME() for _ in range(4)]
    if not kernel.GetProcessTimes(process, *map(ctypes.byref, times)):
        raise ctypes.WinError(ctypes.get_last_error())
    return times[0].dwHighDateTime << 32 | times[0].dwLowDateTime


def _process_start():
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.GetCurrentProcess.restype = wintypes.HANDLE
    return _start_of(kernel, kernel.GetCurrentProcess())


def _runs(process, start):
    """Whether the process that began at start still runs. Anything that cannot be told for certain counts as running."""
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.OpenProcess(0x101000, False, process)  # limited information, and wait for its end
    if not handle:
        return ctypes.get_last_error() != 87  # 87: there is no such process
    try:
        return kernel.WaitForSingleObject(handle, 0) != 0 and _start_of(kernel, handle) == start
    except OSError:
        return True
    finally:
        kernel.CloseHandle(handle)


def _created(path):
    found = os.stat(path)
    return getattr(found, 'st_birthtime_ns', found.st_ctime_ns) // 100 + EPOCH


def sweep():
    """Remove the scratch of processes that no longer run. Only what is still the very file or folder they recorded."""
    journal = rut_paths.WORKSPACE / 'scratch'
    for record in list(journal.iterdir()) if journal.is_dir() else ():
        named = RECORD.fullmatch(record.name)
        if not named or _runs(int(named[1]), int(named[2])):
            continue
        try:
            lines = record.read_text(encoding='utf-8', errors='replace').splitlines()
        except OSError:
            continue  # another sweep has it
        clean = True
        for created, _, path in (line.partition(' ') for line in lines):
            try:
                if created.isdigit() and os.path.isabs(path) and _created(path) == int(created):
                    remove(path) if os.path.isdir(path) else delete(path)
            except FileNotFoundError:
                pass
            except OSError:
                clean = False  # something still reads it: the record stays for the next sweep
        if clean:
            try:
                record.unlink(missing_ok=True)
            except OSError:
                pass


def _sweep_once():
    global _swept
    with _sweeping:
        first, _swept = not _swept, True
    if first:
        sweep()


def own(path):
    """Record a scratch file or folder this process created. Returns the path."""
    if os.name == 'nt':
        try:
            _sweep_once()
            # An unrecorded folder is still removed by its owner in every case but a crash.
            created = _created(path)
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

    if not threading.main_thread().is_alive():
        # Python starts no more threads while it ends, which is when folder() deletes its folder.
        for indexes in folders.values():
            run(indexes)
        return results

    from universal_resources import file_threads

    with file_threads() as pool:
        jobs = [pool.submit(copy_context().run, run, indexes) for indexes in folders.values()]
        try:
            for job in jobs:
                job.result()
        finally:
            for job in jobs:
                job.cancel()
    return results


def link_files(pairs, what):
    """The same files in a second place: [(file, its new path)], many folders side by side. Replace such a file, never write
    into it. Where 2 files have 1 new path the first counts, as does a file that is there. what: for the log. Returns how many."""
    places = {}
    for source, target in pairs:
        places.setdefault(os.path.normcase(target), (source, target))
    for folder in {os.path.dirname(target) for _, target in places.values()}:
        os.makedirs(folder, exist_ok=True)

    def link(pair):
        try:
            os.link(*pair)
        except FileExistsError:
            pass
        except OSError:  # a drive without hard links
            if not os.path.exists(pair[1]):
                shutil.copyfile(*pair)

    import rut_job_log

    with rut_job_log.item('links', what) as row:
        by_folder(link, places.values(), lambda pair: pair[1])
        row.note(f'{len(places)} files')
    return len(places)


def files_in(folder):
    """Every file in a folder and the folders in it, as paths in text: many times as fast as Path.rglob."""
    return [os.path.join(place, name) for place, _, names in os.walk(folder) for name in names]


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


def hold(stream):
    """Lock an open file until it is closed. The system also closes it when the program is stopped. False: another program holds it."""
    stream.seek(0)
    try:
        if os.name == 'nt':
            import msvcrt

            msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl

            fcntl.flock(stream.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        return False
    return True


@contextmanager
def alone(path):
    """Only 1 program at a time does what is inside; the others wait for it. What a program did before it was stopped stays."""
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        stream = open(path, 'a+b')
    except OSError:
        yield  # A folder nobody can write in has nothing to share either.
        return
    with stream:
        while not hold(stream):
            time.sleep(0.05)
        yield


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
        self.cleanup()

    def cleanup(self):
        """Delete the folder. The records of this process keep one that cannot be deleted for the next sweep."""
        if not os.path.exists(self.name):
            return
        try:
            remove(self.name)
        except OSError as problem:
            # The work itself is done or has an error of its own, and neither may be lost for this.
            print(f'Warning: the temporary folder {self.name} could not be deleted now: {problem}. The next run of RUT deletes it.',
                  file=sys.stderr, flush=True)

    def dropped(self):
        """Delete the folder for weakref.finalize. Python may call it in the middle of any work of this thread, also while that holds the
        lock of a pool, so it takes no lock and starts no thread: a run stood still for good when it did. What stays is in the records."""
        shutil.rmtree(self.name, onexc=_writable_or_later)


def _writable_or_later(again, path, _error):
    with suppress(OSError):
        os.chmod(path, stat.S_IRWXU)
        again(path)


def folder(prefix, parent=None):
    """A new scratch folder that is removed when this process ends."""
    made = TemporaryDirectory(prefix, parent)
    atexit.register(made.cleanup)
    return Path(made.name)

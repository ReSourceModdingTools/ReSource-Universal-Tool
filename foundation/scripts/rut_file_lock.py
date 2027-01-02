"""A lock between programs that ends with the program that holds it, however that program ends."""

from contextlib import contextmanager
import os
from pathlib import Path
import time

# The pause between 2 looks at a lock someone else holds.
PAUSE = 0.025
# How long a state no running program explains may last: a program can be between creating and opening the file.
ABANDONED = 5
# Older versions made a folder, gave up on it after this time, and left it when they were stopped.
OLD_WAIT = 120
# Windows removes a file opened this way when its last handle closes, also when the program is killed.
_FLAGS = os.O_CREAT | os.O_EXCL | os.O_RDWR | getattr(os, 'O_TEMPORARY', 0) | getattr(os, 'O_NOINHERIT', 0)


class Abandoned(RuntimeError):
    pass


def _state(path):
    """held: a running program has the file open, which denies others an ordinary open."""
    try:
        with open(path, 'rb'):
            return 'left'
    except FileNotFoundError:
        return 'absent'
    except PermissionError:
        return 'folder' if path.is_dir() else 'held'


def _take(path):
    odd_since = waits = None
    while True:
        try:
            handle = os.open(path, _FLAGS)
            if waits:
                waits.end()
            return handle
        except (FileExistsError, PermissionError) as error:
            state, now = _state(path), time.monotonic()
            if state == 'folder':
                try:
                    if time.time() - path.stat().st_mtime > OLD_WAIT:
                        path.rmdir()
                except FileNotFoundError:
                    pass
            if state in ('held', 'folder'):
                odd_since = None
            elif odd_since is None:
                odd_since = now
            elif now - odd_since > ABANDONED:
                if state == 'absent':
                    raise
                raise Abandoned(f'A stopped program left this lock. Delete it and start again: {path}') from error
            if waits is None:
                import rut_job_log  # only who waits needs it

                waits = rut_job_log.Waiting(f'the lock {path}')
            waits.look(lambda: rut_job_log.holders(path))
            time.sleep(PAUSE)


@contextmanager
def file_lock(path):
    """Wait as long as the holder lives. While held, the path exists."""
    path = Path(path)
    handle = _take(path)
    try:
        yield
    finally:
        os.close(handle)
        if not hasattr(os, 'O_TEMPORARY'):
            path.unlink()

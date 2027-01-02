"""What was found out about a file, so that it is read once: its SHA-256 and what else follows from its content.

A fact counts for the file itself, also when it was moved or has more names, and only as long as its size and time are the same.
Every process keeps what it found. A folder lets all processes of a run keep it together."""

from functools import lru_cache
import hashlib
import json
import os
from pathlib import Path
import time

DIGESTS = {}  # {(drive, file id): ((size, time), SHA-256)}
_FACTS = {}  # {((drive, file id), name of the fact): ((size, time), value)}


@lru_cache(maxsize=1)
def clock_tick():
    """Nanoseconds between 2 different file times: Windows stamps files with its tick clock, not the precise one."""
    if os.name != 'nt':
        return int(1e9 / os.sysconf('SC_CLK_TCK'))
    import ctypes

    adjustment, step, disabled = ctypes.c_ulong(), ctypes.c_ulong(), ctypes.c_int()
    if not ctypes.windll.kernel32.GetSystemTimeAdjustment(
        ctypes.byref(adjustment), ctypes.byref(step), ctypes.byref(disabled)
    ):
        raise ctypes.WinError()
    return step.value * 100


def state(info):
    return (info.st_dev, info.st_ino), (info.st_size, info.st_mtime_ns)


def settled(info, started):
    """A file written in the same clock tick as its read could change again under the same time stamp."""
    return bool(info.st_ino) and started - info.st_mtime_ns > clock_tick()


def known_digest(info):
    key, stamp = state(info)
    known = DIGESTS.get(key)
    return known[1] if known is not None and known[0] == stamp else None


def sha256(path, folder=None):
    """The file's hash. folder: where the processes of a run share what they know."""
    return fact(path, 'sha256', None, folder)


def _place(folder, key, name):
    return Path(folder) / 'facts' / (hashlib.sha256(json.dumps([key, name]).encode()).hexdigest() + '.json') if folder else None


def find(path, name, folder=None):
    """What is known of this file already, without reading it, or None."""
    return _find(*state(os.stat(path)), name, folder)


def _find(key, stamp, name, folder):
    known = DIGESTS.get(key) if name == 'sha256' else _FACTS.get((key, name))
    if known is not None and known[0] == stamp:
        return known[1]
    if folder:
        try:
            row = json.loads(_place(folder, key, name).read_bytes())
            if row['stamp'] == list(stamp) and row['file'] == list(key) and row['name'] == name:
                _keep(key, stamp, name, row['value'])
                return row['value']
        except (OSError, ValueError, KeyError, TypeError):
            pass  # not known yet, or damaged: found out again
    return None


def fact(path, name, work, folder=None, *, data=None):
    """work(bytes of the file), from memory when it was done for this file before. The value must be plain JSON data to be shared.

    data: the bytes, when the caller has just read them from this unchanged file."""
    # Asking for the size and time does not open the file, so that nothing has to check it again.
    key, stamp = state(os.stat(path))
    if (known := _find(key, stamp, name, folder)) is not None:
        return known
    hashes = name == 'sha256'
    started = time.time_ns()
    if data is not None:
        value, after = hashlib.sha256(data).hexdigest() if hashes else work(data), os.stat(path)
    else:
        with Path(path).open('rb') as source:
            before = os.fstat(source.fileno())
            value = hashlib.file_digest(source, 'sha256').hexdigest() if hashes else work(source.read())
            after = os.fstat(source.fileno())
        key, stamp = state(before)
    if (key, stamp) == state(after) and settled(after, started):
        _keep(key, stamp, name, value)
        if folder:
            _share(_place(folder, key, name), dict(file=key, stamp=stamp, name=name, value=value, path=os.path.abspath(path)))
    return value


def made(path, name, value, folder=None):
    """Keep what the writer of a finished file knows of it, so that nobody reads it for that. Only for a file that is never written again."""
    key, stamp = state(os.stat(path))
    if key[1]:
        _keep(key, stamp, name, value)
        if folder:
            _share(_place(folder, key, name), dict(file=key, stamp=stamp, name=name, value=value, path=os.path.abspath(path)))


def _keep(key, stamp, name, value):
    if name == 'sha256':
        DIGESTS[key] = stamp, value
    else:
        _FACTS[key, name] = stamp, value


def _share(place, row):
    """A fact that cannot be written is found out again by the next process."""
    row = json.dumps(row).encode()
    try:
        # In 1 write to its place: who reads it half written takes it as not known.
        try:
            place.write_bytes(row)
        except FileNotFoundError:
            place.parent.mkdir(parents=True, exist_ok=True)
            place.write_bytes(row)
    except OSError:
        pass


def drop_gone(folder):
    """Delete the shared facts of files that are gone or changed. Returns how many."""
    dropped = 0
    for place in (Path(folder) / 'facts').glob('*.json'):
        try:
            row = json.loads(place.read_bytes())
            key, stamp = state(os.stat(row['path']))
            if [list(key), list(stamp)] == [row['file'], row['stamp']]:
                continue
        except (OSError, ValueError, KeyError, TypeError):
            pass
        try:
            place.unlink()
            dropped += 1
        except OSError:
            continue  # in use
    return dropped

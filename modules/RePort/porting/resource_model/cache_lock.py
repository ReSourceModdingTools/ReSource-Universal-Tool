"""Bounded cross-process single-producer cache lock using an owned directory."""

from contextlib import contextmanager
from pathlib import Path
import time


@contextmanager
def producer_lock(cache_root, key, timeout=30):
    if len(key) != 64 or any(c not in '0123456789abcdef' for c in key):
        raise ValueError('Invalid cache lock identity')
    root = Path(cache_root).absolute()
    root.mkdir(parents=True, exist_ok=True)
    lock = root / ('.' + key + '.lock')
    deadline = time.monotonic() + timeout
    while True:
        try:
            lock.mkdir()
            break
        except FileExistsError:
            if time.monotonic() >= deadline:
                raise ValueError('Cache producer is busy or a previous run left a lock; no cached assets were changed')
            time.sleep(0.05)
    try:
        yield
    finally:
        # Never recursively remove or follow anything placed into a lock path.
        lock.rmdir()

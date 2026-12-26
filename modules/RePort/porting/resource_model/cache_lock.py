"""One producer per cache key, also between programs."""

from contextlib import contextmanager
from pathlib import Path

from rut_file_lock import file_lock


@contextmanager
def producer_lock(cache_root, key):
    if len(key) != 64 or any(c not in '0123456789abcdef' for c in key):
        raise ValueError('Invalid cache lock identity')
    root = Path(cache_root).absolute()
    root.mkdir(parents=True, exist_ok=True)
    with file_lock(root / ('.' + key + '.lock')):
        yield

"""Compressed copies of files, each checked by its SHA-256. Used for the backups of an install (universal_transactions.py).

Zstandard with all cores when this Python has it (3.14 and later), else gzip. The end of the name says which one it is.
"""

import gzip
import hashlib
import os

try:
    from compression import zstd
except ImportError:
    zstd = None

CHUNK = 1 << 20


def _reader(path):
    if path.suffix != '.zst':
        return gzip.open(path, 'rb')
    if zstd is None:
        raise ValueError(f'Python 3.14 or later is needed to read {path.name}')
    return zstd.open(path, 'rb')


def _writer(path, threads):
    if zstd is None:
        return gzip.open(path, 'wb', compresslevel=1)
    workers = min(threads, zstd.CompressionParameter.nb_workers.bounds()[1]) if threads > 1 else 0
    return zstd.open(path, 'wb', options={zstd.CompressionParameter.nb_workers: workers, zstd.CompressionParameter.checksum_flag: 1})


class Packed:
    """A compressed copy of 1 file. sha256: that of the file itself."""

    def __init__(self, path, sha256):
        self.path, self.sha256 = path, sha256

    def write(self, out=None):
        """Write the file into the open stream out, or only read it; damaged data is refused."""
        digest = hashlib.sha256()
        try:
            with _reader(self.path) as stream:
                while chunk := stream.read(CHUNK):
                    digest.update(chunk)
                    if out is not None:
                        out.write(chunk)
        except (EOFError, OSError, *((zstd.ZstdError,) if zstd else ())) as exc:
            raise ValueError(f'The compressed copy is damaged: {self.path}: {exc}') from exc
        if digest.hexdigest() != self.sha256:
            raise ValueError(f'The compressed copy is damaged: {self.path}')

    def copy_to(self, path):
        with open(path, 'wb') as out:
            self.write(out)


def pack(source, place, sha256, threads=1):
    """Write the compressed copy of source as the file place with the ending of its format, read it back, and return it."""
    target = place.with_name(place.name + ('.zst' if zstd else '.gz'))
    target.parent.mkdir(parents=True, exist_ok=True)
    try:
        with open(source, 'rb') as stream, _writer(target, threads) as out:
            while chunk := stream.read(CHUNK):
                out.write(chunk)
        packed = Packed(target, sha256)
        packed.write()
        with open(target, 'r+b') as stream:  # the original goes next, so this has to be on the disk
            os.fsync(stream.fileno())
    except BaseException:
        target.unlink(missing_ok=True)
        raise
    return packed

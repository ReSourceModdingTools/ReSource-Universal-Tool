"""Unpacks any compressed archive into a folder: .zip and .tar.* with Python, every other kind (.7z, .rar and so on) with the
archive reader that comes with Windows.

Windows' tar.exe only turns the archive into a plain tar stream; it writes nothing to disk. All files go through
rut_archive.unpack, so every kind shares 1 check for paths that lead outside and for free disk space.
"""

import contextlib
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import zipfile
import zlib

from rut_archive import unpack


# The first bytes of the archives that are neither .zip nor .tar: 7-Zip, RAR 4 and 5 (https://www.rarlab.com/technote.htm), Windows cabinet.
SIGNATURES = b'7z\xbc\xaf\x27\x1c', b'Rar!\x1a\x07', b'MSCF\0\0\0\0'


def _reader():
    path = Path(os.environ.get('SystemRoot', r'C:\Windows'), 'System32', 'tar.exe')
    if not path.is_file():
        raise ValueError('This Windows has no reader for this kind of archive. Unpack it yourself and choose the folder, or use a .zip')
    return path


class _Entry:
    def __init__(self, member):
        self.filename, self.file_size, self._folder = member.name, member.size, member.isdir()

    def is_dir(self):
        return self._folder


class _Archive:
    """What rut_archive.unpack needs of a ZipFile. The archive can only be read from front to back: once for the list, once for the files."""

    def __init__(self, path, folder):
        self.path, self.folder, self.stream = path, folder, None

    @contextlib.contextmanager
    def _members(self):
        if tarfile.is_tarfile(self.path):
            with tarfile.open(self.path, 'r|*') as stream:
                yield stream
            return
        with open(self.path, 'rb') as source, tempfile.TemporaryFile() as errors:
            # The archive goes in as stdin: tar.exe cannot open names with letters outside the Windows code page.
            process = subprocess.Popen([_reader(), '-cf', '-', '--format', 'pax', '@-'], stdin=source, stdout=subprocess.PIPE, stderr=errors,
                                       creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
            try:
                try:
                    with tarfile.open(fileobj=process.stdout, mode='r|') as stream:
                        yield stream
                except (tarfile.TarError, EOFError) as exc:
                    if process.wait() == 0:
                        raise ValueError(str(exc)) from exc
                while process.stdout.read(1 << 20):
                    pass
                if process.wait():
                    errors.seek(0)
                    lines = errors.read().decode('utf-8', 'replace').strip().splitlines()
                    raise ValueError(lines[0].removeprefix('tar.exe: ') if lines else 'it could not be read')
            finally:
                process.kill()
                process.stdout.close()
                process.wait()

    def infolist(self):
        entries, size = [], 0
        free = shutil.disk_usage(next(p for p in (self.folder, *self.folder.parents) if p.exists())).free
        with self._members() as stream:
            for member in stream:
                if not (member.isreg() or member.isdir()):
                    raise ValueError(f'The archive has a link in it: {member.name}')
                entries.append(_Entry(member))
                size += member.size
                if size > free:  # unpack refuses it; no need to read the rest first
                    break
        if not entries:
            raise ValueError('it is empty or not an archive')
        return entries

    def open(self, entry):
        """The next entries are asked for in the order of infolist."""
        for member in self.stream:
            if member.isreg() and member.name == entry.filename:
                return self.stream.extractfile(member)
        raise ValueError(f'The archive changed while it was read: {entry.filename}')


def readable(path):
    """True when the file is an archive extract can open: by what is in it, not by its name."""
    path = Path(path)
    if not path.is_file():
        return False
    if zipfile.is_zipfile(path) or tarfile.is_tarfile(path):
        return True
    with path.open('rb') as file:
        head = file.read(max(map(len, SIGNATURES)))
    return head.startswith(SIGNATURES)


def extract(archive, folder, wanted=lambda name: True):
    """Unpack archive into folder, which is new. wanted: which names of the archive. An archive that is refused or damaged raises
    ValueError with its name."""
    archive, folder = Path(archive), Path(folder)
    try:
        if zipfile.is_zipfile(archive):
            with zipfile.ZipFile(archive) as z:
                unpack(z, folder, wanted)
            return
        other = _Archive(archive, folder.absolute())
        entries = other.infolist()
        other.infolist = lambda: entries
        with other._members() as other.stream:
            unpack(other, folder, wanted)
    except (ValueError, zipfile.BadZipFile, zlib.error, EOFError, FileExistsError, RuntimeError, tarfile.TarError) as exc:
        # RuntimeError: a password, or a way of packing Python cannot read. FileExistsError: 2 files with the same name.
        raise ValueError(f'{archive.name} could not be unpacked: {exc}') from exc

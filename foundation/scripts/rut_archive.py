"""Unpacks a .zip into a folder. The 1 place in RUT that writes the files of an archive to disk."""

import errno
import os
from pathlib import Path
import shutil


def unpack(archive, folder, wanted=lambda name: True, rewrite=None):
    """Write the files of an open ZipFile below folder. wanted: which entry names. rewrite: returns the reader of a changed file's
    bytes, or None to copy it as it is. An entry that leads outside folder refuses the archive before anything is written."""
    folder = Path(folder)
    root = folder.resolve()
    entries = []
    for entry in archive.infolist():
        target = folder / entry.filename
        # A colon would name a hidden stream of another file.
        if ':' in entry.filename or not target.resolve().is_relative_to(root):
            raise ValueError(f'The archive has a file that leads outside its folder: {entry.filename}')
        if wanted(entry.filename):
            entries.append((entry, target))
    folder.mkdir(parents=True, exist_ok=True)
    if (needed := sum(entry.file_size for entry, _ in entries)) > shutil.disk_usage(folder).free:
        raise OSError(errno.ENOSPC, f'{os.strerror(errno.ENOSPC)}, {needed} bytes are needed to unpack', str(folder))
    for entry, target in entries:
        if entry.is_dir():
            target.mkdir(parents=True, exist_ok=True)
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        change = rewrite(target) if rewrite else None
        with archive.open(entry) as src, target.open('xb') as out:
            if change:
                out.write(change(src.read()))
            else:
                shutil.copyfileobj(src, out)

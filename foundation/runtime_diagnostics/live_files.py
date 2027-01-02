"""How the live tool writes into a game folder. Such a file can be a hard link of the file of another game folder, as in a test
copy that shares its files: written over in place, it would change in both. A new file takes the name instead."""

from __future__ import annotations

import os
from pathlib import Path
import secrets


def write(path, data):
    """Put a new file with this text or these bytes in the place of the old one."""
    path = Path(path)
    part = path.with_name(f'{path.name}.{os.getpid()}-{secrets.token_hex(4)}.rut-part')
    try:
        part.write_bytes(data.encode('utf-8') if isinstance(data, str) else data)
        part.replace(path)
    finally:
        part.unlink(missing_ok=True)


def append(path, text):
    """Add text to a file of this folder; one it shares with another folder becomes its own first."""
    path = Path(path)
    if path.is_file() and path.stat().st_nlink > 1:
        write(path, path.read_bytes())
    with path.open('ab') as out:
        out.write(text.encode('utf-8'))

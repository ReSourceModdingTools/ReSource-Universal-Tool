"""What a model, material or texture file is made from, for its name.

Scripts name ported models and animations, so their names are made from the file of the source game and never from what RUT makes of
it. A file that a step of RUT changed before the port (other animation models, labels, looks) is recorded beside the models folder:
the files of the source game and the options that went in.
Materials and textures that RUT writes for a port (looks, other names) are recorded the same way, in the folder that holds `materials`. The names then stay when that step writes other bytes in a later RUT.
"""

import hashlib
import json
from pathlib import Path

FILE = 'source-identities.json'


def root_of(path):
    """The folder that holds the models folder of this file, or None."""
    models = next((p for p in Path(path).parents if p.name.casefold() == 'models'), None)
    return models.parent if models else None


def _place(root, path):
    return Path(path).relative_to(root).as_posix().casefold()


def _read(root):
    path = Path(root) / FILE
    return json.loads(path.read_text(encoding='utf-8')) if path.is_file() else {}


def identities(root):
    """Lookup for many files below 1 folder: (path, SHA-256 of the file) -> source_identity."""
    rows = _read(root)

    def identity(path, sha256):
        row = rows.get(_place(root, path))
        return row['identity'] if row and row['sha256'] == sha256 else sha256

    return identity


def source_identity(path, sha256=None):
    """The SHA-256 of an untouched file, else the digest of what it was made from. sha256: that of the file, when it is known."""
    sha256 = sha256 or hashlib.sha256(Path(path).read_bytes()).hexdigest()
    root = root_of(path)
    row = _read(root).get(_place(root, path)) if root else None
    return row['identity'] if row and row['sha256'] == sha256 else sha256


def carry(copies):
    """Take the records of (file, copy of it) along to the folder of the copies."""
    known, taken = {}, {}
    for path, copy in copies:
        root, home = root_of(path), root_of(copy)
        if not root or not home or root == home:
            continue
        if root not in known:
            known[root] = _read(root)
        if row := known[root].get(_place(root, path)):
            taken.setdefault(home, {})[_place(home, copy)] = row
    for home, rows in taken.items():
        _write(home, _read(home) | rows)


def _write(root, rows):
    (root / FILE).write_text(json.dumps(rows, indent=1, sort_keys=True) + '\n', encoding='utf-8', newline='\n')


def record(path, *made_from):
    """Say what the file, as it is now, was made from: text, bytes or JSON values."""
    record_all(root_of(path), {path: made_from})


def record_all(root, made_from):
    """The same for many files below 1 folder: {path: what it was made from}."""
    from private_names import digest

    if made_from:
        _write(root, _read(root) | {
            _place(root, path): {'sha256': hashlib.sha256(Path(path).read_bytes()).hexdigest(), 'identity': digest(*parts)}
            for path, parts in made_from.items()})


def take_over(root, other):
    """The records of another folder whose files were copied into this one."""
    if rows := _read(other):
        _write(root, _read(root) | rows)

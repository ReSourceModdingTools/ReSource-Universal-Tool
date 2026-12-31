"""The files a job made in the folders it was given, and the same files put in another folder.

A command that is asked for again with another output folder has the same result, but its files have to be in that
folder. The project keeps the list of every file a job made with its digest. The files are copied from there and
compared with the digests on the way. Text that names the first folder gets the new one. When any of this is not
possible, the caller makes the result again.
"""

import hashlib
import json
import os
import re
import shutil
import sys
import uuid
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402, F401  (finds every scripts folder and the workspace)

import universal_cleanup
import universal_project as graph

CHUNK = 8 * 1024**2
# What can follow the path of a folder in a text: a separator, a quote, a space or the end.
NAME_END = rb'(?=[\\/"\'\s<>|:*?,;)\]}]|\Z)'
DIGEST = re.compile(rb'(?<![0-9a-fA-F])[0-9a-fA-F]{64}(?![0-9a-fA-F])')


class NotReusable(Exception):
    """Why the files of an earlier job cannot serve this request."""


def _walk(root, project):
    """Every file below a folder, without caches, the mark of the folder's owner and the project's own files."""
    project = os.path.normcase(str(project))
    pending = [str(root)]
    while pending:
        folder = pending.pop()
        with os.scandir(folder) as entries:
            entries = list(entries)
        if any(entry.name == universal_cleanup.CACHE_TAG for entry in entries):
            continue
        for entry in entries:
            if os.path.normcase(entry.path).startswith(project):
                continue
            if entry.is_symlink() or entry.is_junction():
                raise NotReusable('it holds a link: ' + entry.path)
            if entry.is_dir():
                pending.append(entry.path)
            elif entry.name != universal_cleanup.MARKER:
                yield entry


def _state(entry):
    info = entry.stat()
    return [info.st_size, info.st_mtime_ns]


def _beside(root, project):
    """What is in the folder of a single output file."""
    try:
        with os.scandir(root.parent) as entries:
            return {
                entry.name: _state(entry)
                for entry in entries
                if not os.path.normcase(entry.path).startswith(os.path.normcase(str(project)))
            }
    except OSError:
        return {}


def before(roots, project):
    """What is in the output folders before a job runs."""
    state = {}
    for root in map(Path, roots):
        try:
            files = {entry.path: _state(entry) for entry in _walk(root, project)} if root.is_dir() else {}
        except (OSError, NotReusable):
            files = None
        state[str(root)] = dict(files=files, beside=_beside(root, project), existed=root.is_file())
    return state


def made(roots, earlier, project):
    """The files a job made: rows for its record, or None when they cannot be listed.

    `whole` says that these are all files of the result. A job that ran in a folder with files in it may have left
    out a file that was there already, and one that writes a single file may have made others beside it."""
    rows = []
    whole = True
    listed = set()
    roots = list(map(Path, roots))
    # A report asked for inside the output folder belongs to its own option.
    for index, root in sorted(enumerate(roots), key=lambda item: -len(item[1].parts)):
        prior = earlier.get(str(root))
        if prior is None or prior['files'] is None:
            return None
        try:
            if root.is_dir():
                whole = whole and not prior['files'] and not prior['existed']
                found = [(entry.path, _state(entry)) for entry in _walk(root, project)]
                paths = [path for path, state in found if prior['files'].get(path) != state]
            elif root.is_file():
                paths = [str(root)]
                now = _beside(root, project)
                changed = {name for name in now.keys() | prior['beside'].keys() if now.get(name) != prior['beside'].get(name)}
                inside = any(other.is_dir() and other in root.parents for other in roots)
                whole = whole and not prior['existed'] and (inside or changed <= {root.name})
            else:
                continue
            for path in sorted(paths):
                if os.path.normcase(path) in listed:
                    continue
                listed.add(os.path.normcase(path))
                digest, size, identity = graph._fingerprint(Path(path))
                rows.append([index, os.path.relpath(path, root), digest, size, identity[3]])
        except (OSError, ValueError, NotReusable):
            return None
    return dict(whole=whole, rows=rows)


def paths(roots, files):
    """The full path of every row."""
    return [os.path.normpath(os.path.join(roots[row[0]], row[1])) for row in (files or {}).get('rows', ())]


def unchanged(roots, files):
    """Is every file a job made still there as it was made?"""
    for path, (_, _, digest, size, modified) in zip(paths(roots, files), (files or {}).get('rows', ())):
        try:
            info = os.stat(path)
            if info.st_size != size or info.st_mtime_ns != modified and graph._fingerprint(Path(path))[0] != digest:
                return False
        except (OSError, ValueError):
            return False
    return True


class Renamer:
    """The path of the first folder, in every spelling a file can have, to that of the new one."""

    def __init__(self, pairs):
        self.names = {}
        self.wide = []
        for old, new in sorted(pairs, key=lambda pair: -len(pair[0])):
            for spell in (str, lambda p: json.dumps(p)[1:-1], lambda p: json.dumps(p, ensure_ascii=False)[1:-1],
                          lambda p: p.replace('\\', '/'), lambda p: json.dumps(p.replace('\\', '/'))[1:-1]):
                self.names.setdefault(spell(old).encode(), spell(new).encode())
                self.wide.append(spell(old).encode('utf-16-le'))
        ordered = sorted(self.names, key=len, reverse=True)
        self.pattern = re.compile(b'(?:' + b'|'.join(map(re.escape, ordered)) + b')' + NAME_END, re.I)
        self.names = {name.lower(): new for name, new in self.names.items()}
        self.anywhere = re.compile(b'|'.join(map(re.escape, [*ordered, *dict.fromkeys(self.wide)])), re.I)
        self.overlap = max(map(len, [*ordered, *self.wide]), default=0)

    def bytes(self, data):
        return self.pattern.sub(lambda found: self.names[found[0].lower()], data)

    def value(self, value):
        """The same for a result document."""
        if isinstance(value, dict):
            return {key: self.value(item) for key, item in value.items()}
        if isinstance(value, list):
            return [self.value(item) for item in value]
        return self.bytes(value.encode()).decode() if isinstance(value, str) else value


def _copy(source, target, digest, renamer):
    """Copy 1 file and compare it with its digest. Returns whether it names the folder, and the digests in a text."""
    hashed = hashlib.sha256()
    named = False
    digests = set()
    tail = b''
    text = True
    with open(source, 'rb') as reader, open(target, 'xb') as writer:
        while block := reader.read(CHUNK):
            hashed.update(block)
            writer.write(block)
            window = tail + block
            named = named or renamer.anywhere.search(window) is not None
            text = text and b'\0' not in block
            if text:
                digests.update(found.lower() for found in DIGEST.findall(window))
            tail = window[-max(renamer.overlap, 66):]
    if hashed.hexdigest() != digest:
        raise NotReusable('it was changed: ' + source)
    return named, digests


def _empty(root):
    return not root.exists() or root.is_dir() and not any(root.iterdir())


def place(old_roots, new_roots, files):
    """Put the files of a job into other folders. Returns (new path of each old one, renamer, their list)."""
    if not files or not files['whole']:
        raise NotReusable('the project has no whole list of its files')
    old_roots, new_roots = [str(p) for p in old_roots], [str(p) for p in new_roots]
    moved = {i for i, (old, new) in enumerate(zip(old_roots, new_roots)) if os.path.normcase(old) != os.path.normcase(new)}
    for index in moved:
        if not _empty(Path(new_roots[index])):
            raise NotReusable('there are files already in ' + new_roots[index])
    renamer = Renamer([(old_roots[i], new_roots[i]) for i in moved])
    stages = {}
    outer = []
    finished = []
    try:
        for index in sorted(moved, key=lambda i: len(Path(new_roots[i]).parts)):
            target = Path(new_roots[index])
            above = next((i for i in outer if Path(new_roots[i]) in target.parents), None)
            if above is None:
                target.parent.mkdir(parents=True, exist_ok=True)
                stages[index] = target.with_name(f'.{target.name}.{uuid.uuid4().hex}.tmp')
                outer.append(index)
            else:
                stages[index] = stages[above] / target.relative_to(new_roots[above])
        rename = []
        digests = {}
        rows = [list(row) for row in files['rows']]
        for row, source in zip(rows, paths(old_roots, files)):
            index, relative, digest, _, _ = row
            if index not in moved:
                if renamer.anywhere.search(Path(source).read_bytes()):
                    raise NotReusable('a file outside the folder names it: ' + source)
                continue
            target = os.path.normpath(os.path.join(stages[index], relative))
            os.makedirs(os.path.dirname(target), exist_ok=True)
            named, digests[source] = _copy(source, target, digest, renamer)
            if named:
                rename.append((row, source, target))
        for row, source, target in rename:
            data = Path(target).read_bytes()
            try:
                data.decode('utf-8-sig')
            except UnicodeDecodeError:
                raise NotReusable('a file that is no text names the folder: ' + source) from None
            if b'\0' in data:
                raise NotReusable('a file that is no text names the folder: ' + source)
            if any(row[2].encode() in known for known in digests.values()):
                raise NotReusable('another file holds the digest of a file that names the folder: ' + source)
            data = renamer.bytes(data)
            Path(target).write_bytes(data)
            row[2:4] = hashlib.sha256(data).hexdigest(), len(data)
        for index in outer:
            target = Path(new_roots[index])
            if not stages[index].exists():
                continue
            if target.is_dir():
                target.rmdir()  # refuses a folder that got files meanwhile
            os.rename(stages[index], target)
            finished.append(target)
        for row, path in zip(rows, paths(new_roots, dict(rows=rows))):
            row[4] = os.stat(path).st_mtime_ns
    except (OSError, NotReusable) as error:
        for path in [*stages.values(), *finished]:
            if path.is_dir():
                shutil.rmtree(path, ignore_errors=True)
            elif path.exists():  # a name Windows does not take was never made
                path.unlink()
        raise error if isinstance(error, NotReusable) else NotReusable(str(error)) from error
    names = dict(zip(map(os.path.normcase, paths(old_roots, files)), paths(new_roots, dict(rows=rows))))
    return names, renamer, dict(whole=True, rows=rows)

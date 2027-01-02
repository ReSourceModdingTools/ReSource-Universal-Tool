"""Results of work on scripts that stay between runs, by the content they were made from.

A result is kept under a key of everything that it depends on: the texts, the options, the code and Python. So nothing has to
be told that it is old: other content has another key, and a game, its copy and a mod that came back find the same result.
An entry that is damaged is made again. Each game names what its last full work used; drop_unused() deletes what no game uses.
"""

import functools
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import zlib

import rut_paths
import rut_scratch

MISSING = object()
ENDING = '.json.z'
GAMES = 'games'
_used = {}  # folder: {names of the entries this run used}


def folder():
    return rut_paths.WORKSPACE / 'cache/merged-scripts'


def digest(data):
    return hashlib.sha256(data if isinstance(data, bytes) else data.encode('utf-8', 'surrogatepass')).hexdigest()


@functools.lru_cache(None)
def _of_file(path, size, stamp):
    return digest(Path(path).read_bytes())


def of_file(path):
    """The digest of a file's content, read again only when its size or time is another."""
    stat = os.stat(path)
    return _of_file(str(path), stat.st_size, stat.st_mtime_ns)


@functools.lru_cache(None)
def _text_of_file(path, size, stamp, read):
    return digest(read(path))


def of_text(path, read):
    """The digest of the text that read(path) gives, which is that of the same text held in memory."""
    stat = os.stat(path)
    return _text_of_file(str(path), stat.st_size, stat.st_mtime_ns, read)


def code(*files):
    """What the results of the code in these files depend on besides their input."""
    return [sys.version, *(of_file(path) for path in files)]


def key(kind, *parts):
    """The name of an entry. parts: values that JSON can hold."""
    return f'{kind}-{digest(json.dumps(parts, separators=(",", ":")))[:40]}'


def get(name):
    """The kept value of this name, or MISSING."""
    place = folder()
    try:
        document = json.loads(zlib.decompress((place / f'{name}{ENDING}').read_bytes()))
        if document['name'] == name and digest(json.dumps(document['value'], separators=(',', ':'))) == document['digest']:
            _used.setdefault(place, set()).add(name)
            return document['value']
        cause = 'its content is not what was written'
    except FileNotFoundError:
        return MISSING
    except (OSError, ValueError, KeyError, TypeError, zlib.error) as error:
        cause = str(error) or type(error).__name__
    print(f'The kept result {name} cannot be used and is made again: {cause}', file=sys.stderr, flush=True)
    return MISSING


def put(name, value):
    """Keep a complete value that JSON can hold. Only saves time: a full or read-only drive does not stop the work."""
    place = folder()
    _used.setdefault(place, set()).add(name)
    try:
        place.mkdir(parents=True, exist_ok=True)
        text = json.dumps(value, separators=(',', ':'))
        _write(place / f'{name}{ENDING}', zlib.compress(f'{{"name":{json.dumps(name)},"digest":"{digest(text)}","value":{text}}}'.encode(), 1))
    except OSError as error:
        print(f'The result {name} could not be kept: {error}', file=sys.stderr, flush=True)


def _write(path, data):
    handle, temporary = tempfile.mkstemp(dir=path.parent, suffix='.tmp')
    try:
        with os.fdopen(handle, 'wb') as out:
            out.write(data if isinstance(data, bytes) else data.encode())
        rut_scratch.replace(temporary, path)
    except BaseException:
        os.unlink(temporary)
        raise


def drop_unused(game, since):
    """After the full work on a game that began at `since` (time.time()): note what it used, and delete the entries that no game uses.
    The note of a game that is gone goes too. Gives the number of deleted entries."""
    place, game, gone = folder(), os.path.normcase(os.path.abspath(game)), 0
    try:
        (place / GAMES).mkdir(parents=True, exist_ok=True)
        _write(place / GAMES / f'{digest(game)[:32]}.json', json.dumps({'game': game, 'entries': sorted(_used.get(place, ()))}).encode())
        needed = set()
        for note in (place / GAMES).glob('*.json'):
            row = json.loads(note.read_bytes())
            if os.path.isdir(row['game']):
                needed.update(row['entries'])
            else:
                note.unlink(missing_ok=True)
        for path in place.iterdir():
            # One that is newer than this work can be of a game whose work still runs.
            if path.is_file() and not (path.name.endswith(ENDING) and path.name.removesuffix(ENDING) in needed) and path.stat().st_mtime < since:
                path.unlink(missing_ok=True)
                gone += 1
    except (OSError, ValueError, KeyError, TypeError) as error:
        print(f'The kept results were not cleaned up: {error}', file=sys.stderr, flush=True)
    return gone


def tree(top, leave=()):
    """[(route, size, time)] of all files below a folder, without reading them. leave: folders directly in it to skip, lower case."""
    rows, open_folders = [], [(str(top), '')]
    while open_folders:
        place, before = open_folders.pop()
        try:
            entries = list(os.scandir(place))
        except FileNotFoundError:
            continue
        for entry in entries:
            route = before + entry.name
            if entry.is_dir():
                if before or entry.name.casefold() not in leave:
                    open_folders.append((entry.path, route + '/'))
                    rows.append((route + '/', 0, 0))
            else:
                stat = entry.stat()
                rows.append((route, stat.st_size, stat.st_mtime_ns))
    return sorted(rows)

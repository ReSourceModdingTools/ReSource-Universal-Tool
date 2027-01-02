"""Finds and reads the language text of game and mod folders wherever it is kept: loose KeyValues files, entries of
directory VPKs, and locl assets of RPAKs. Every source is recognised by its content, so no path, file name or list of
files is assumed. Nothing here raises for missing, locked or damaged game data: what cannot be read is named in
`problems`, and a token without text stays unresolved. Read only; package text is kept in RUT's cache.
"""

from __future__ import annotations

from contextlib import contextmanager
from contextvars import ContextVar
from dataclasses import dataclass, field
from functools import lru_cache
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import time

import rut_paths
import rut_scratch
from formats.localization.language_text import FORMAT, decode_bytes, string_to_guid
from formats.resource_kv.resource_kv import Entry, parse
from formats.resource_kv.vpk_reader import decode_entries, host_executable, package_chunks, package_entries, run_host

RULE, KV, SRC, LOCL = FORMAT['discovery'], FORMAT['keyvalues'], FORMAT['sources'], FORMAT['locl']
DEFAULT_LANGUAGE = FORMAT['compare']['default_reference_language']
TEXT_SUFFIXES = {s.casefold() for s in SRC['text_suffixes']}
PACKAGE_SUFFIXES = {s.casefold() for s in RULE['package_suffixes']}
_HASH = re.compile(LOCL['hash_key_pattern'])
_ESCAPE = re.compile(r'\\([nt])')
_LINE = re.compile(r'^[ \t]*"((?:[^"\\\n]|\\.)*)"[ \t]*"((?:[^"\\\n]|\\.)*)"[ \t]*(\[[^\]\n]*\])?', re.M)


@dataclass
class LanguageText:
    """Text of one language. `get` takes a token with or without its # and returns None when no source has it."""

    language: str = ''
    sources: list = field(default_factory=list)
    problems: list = field(default_factory=list)
    names: dict = field(default_factory=dict)
    hashes: dict = field(default_factory=dict)

    def __bool__(self):
        return bool(self.names or self.hashes)

    def get(self, token, default=None):
        token = token.removeprefix('#')
        text = self.names.get(token.casefold())
        if text is None and self.hashes:
            text = self.hashes.get(f'{string_to_guid(token):016x}')
        return default if text is None else text

    def add(self, other):
        for key, text in other.names.items():
            self.names.setdefault(key, text)
        for key, text in other.hashes.items():
            self.hashes.setdefault(key, text)


# ---------------------------------------------------------------- one language file


def _suffix_language(name):
    _, mark, tail = name.rpartition('_')
    return tail.casefold() if mark and tail.isalpha() else ''


def _blocks(text):
    """(language named by the text, KeyValues entries of its text) or None when the text is not a language file."""
    try:
        roots = parse(text)
    except ValueError:
        return _damaged_blocks(text)
    for root in roots:
        for block in root.children:
            if block.children and block.key.casefold() == KV['tokens_block'].casefold():
                named = next((e.value for e in root.children if e.key.casefold() == KV['language_key'].casefold() and e.value), '')
                return named.casefold(), root.key, block.children
        scalars = [e for e in root.children if e.value is not None]
        if scalars and all(_HASH.fullmatch(e.key.casefold()) for e in scalars):
            return '', root.key, scalars
    return None


def _damaged_blocks(text):
    """_blocks for a file the parser rejects (a missing brace or quote): the lines that are whole still count."""
    start = re.search(r'"%s"\s*\{' % re.escape(KV['tokens_block']), text, re.I)
    if not start:
        return None
    language = re.search(r'"%s"\s*"([^"\n]*)"' % re.escape(KV['language_key']), text[: start.start()], re.I)
    unquote = lambda raw: re.sub(r'\\(["\\])', r'\1', raw)  # noqa: E731
    entries = [Entry(unquote(m[1]), unquote(m[2]), condition=m[3] or '') for m in _LINE.finditer(text, start.end())]
    return (language[1].casefold() if language else ''), '', entries


@lru_cache(maxsize=None)
def _read_state(path, _size, _mtime):
    found = _blocks(decode_bytes(Path(path).read_bytes())[0])
    if found is None:
        return None
    named, root, entries = found
    out = LanguageText(language=named or _suffix_language(root) or _suffix_language(Path(path).stem))
    # A platform variant ("TOKEN" "text"[$NX]) only counts when the token has no plain text.
    for entry in sorted((e for e in entries if e.value is not None), key=lambda e: bool(e.condition)):
        key = entry.key.casefold()
        if key.startswith(KV['reference_entry_prefix']):
            continue
        table = out.hashes if _HASH.fullmatch(key) else out.names
        table.setdefault(key, _ESCAPE.sub(lambda m: {'n': '\n', 't': '\t'}[m[1]], entry.value))
    return out


def read_file(path):
    """LanguageText of one file, or None when its content is not language text. Raises ValueError or OSError."""
    stat = os.stat(path)
    return _read_state(str(path), stat.st_size, stat.st_mtime_ns)


def _looks_like_language(head):
    """Whether the first bytes of a file can open a language file, so other text is not read whole."""
    if not head:
        return False
    wide = head[: len(head) // 2 * 2]
    try:
        text = decode_bytes(wide)[0]
    except ValueError:
        text = wide.decode('utf-8', 'replace')
    folded = text.casefold()
    return any('"%s"' % KV[k].casefold() in folded for k in ('tokens_block', 'language_key')) or bool(
        re.search(r'\{\s*"' + LOCL['hash_key_pattern'] + '"', text)
    )


def _head(path):
    with open(path, 'rb') as handle:
        return handle.read(RULE['head_bytes'])


# ---------------------------------------------------------------- cache


def _cache_folder():
    return rut_paths.SHARED_CACHE / Path(RULE['cache_folder']).name  # 1 for all: what is kept names the package and its state


def _load_json(path):
    try:
        value = json.loads(path.read_text(encoding='utf-8'))
        return value if isinstance(value, dict) else {}
    except (OSError, ValueError):
        return {}


def _save_json(path, value):
    """Whole-file replace; a cache that cannot be written only costs time."""
    partial = path.with_name(f'{path.name}.{os.getpid()}.tmp')
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        partial.write_text(json.dumps(value), encoding='utf-8')
        rut_scratch.replace(partial, path, patience=2)
    except OSError:
        partial.unlink(missing_ok=True)


@lru_cache(maxsize=1)
def _version():
    """Changes with this reader and its format data, so remembered results never outlive the rules that made them."""
    here = Path(__file__)
    return hashlib.sha1(here.read_bytes() + json.dumps(FORMAT, sort_keys=True).encode()).hexdigest()[:12]


def _digest(*parts):
    return hashlib.sha1('|'.join(map(str, parts)).encode('utf-8', 'surrogateescape')).hexdigest()


def _state(path):
    stat = os.stat(path)
    return [stat.st_size, stat.st_mtime_ns]


# ---------------------------------------------------------------- finding


def _walk(root):
    """Folder states and the text and package files below root; links are not followed."""
    folders, files, pending = {}, [], [str(root)]
    while pending:
        folder = pending.pop()
        try:
            folders[folder] = os.stat(folder).st_mtime_ns
            with os.scandir(folder) as entries:
                for entry in entries:
                    if entry.is_dir(follow_symlinks=False) and not entry.is_junction():
                        pending.append(entry.path)
                    elif os.path.splitext(entry.name)[1].casefold() in TEXT_SUFFIXES | PACKAGE_SUFFIXES:
                        files.append(entry.path)
        except OSError:
            continue
    return folders, files


def _folder_current(path, mtime):
    try:
        return os.stat(path).st_mtime_ns == mtime
    except OSError:
        return False


def _folders_current(folders):
    """Whether every folder still has its time. Windows answers many threads at once, and an install has thousands."""
    from universal_resources import file_threads, pool_workers

    count = max(1, pool_workers(None, len(folders), worker_mib=1))
    with file_threads() as pool:
        return all(pool.map(lambda at: all(_folder_current(*item) for item in folders[at::count]), range(count)))


_looked = ContextVar('looked', default=None)


@contextmanager
def one_look():
    """The searches inside belong to 1 request: each folder tree is checked for changes once for all of them."""
    token = _looked.set({})
    try:
        yield
    finally:
        _looked.reset(token)


def _index(root, progress):
    """_find_index, once for each root of a request (see one_look)."""
    seen, key = _looked.get(), os.path.normcase(root)
    if seen is None:
        return _find_index(root, progress)
    if key not in seen:
        seen[key] = _find_index(root, progress)
    return seen[key]


def _find_index(root, progress):
    """What the root holds: loose language files with their language, directory VPKs and RPAKs. Remembered until a
    folder of the tree changes."""
    store = _cache_folder() / f'index-{_version()}-{_digest(os.path.normcase(root))}.json'
    known = _load_json(store)
    if known and _folders_current(list(known['folders'].items())):
        # Files that could not be read are looked at again: they may be free or repaired by now.
        out, files = known, list(known['problems'])
        out['problems'] = {}
    else:
        folders, files = _walk(root)
        out = dict(folders=folders, text={}, vpk=[], rpak=[], problems={})

    def check(path):
        try:
            head = _head(path)
            if head.startswith(bytes.fromhex(RULE['vpk_magic'])):
                return 'vpk', None
            if head.startswith(bytes.fromhex(RULE['rpak_magic'])):
                return 'rpak', None
            if os.path.splitext(path)[1].casefold() in TEXT_SUFFIXES and _looks_like_language(head):
                found = read_file(path)
                return ('text', found.language) if found else (None, None)
        except (OSError, ValueError) as error:
            return 'problem', f'{path}: {error}'
        return None, None

    from universal_resources import file_threads

    with file_threads() as pool:
        for done, (path, (kind, value)) in enumerate(zip(files, pool.map(check, files)), 1):
            if kind == 'text':
                out['text'][path] = value
            elif kind == 'problem':
                out['problems'][path] = value
            elif kind:
                out[kind].append(path)
            progress('Finding language files', done, len(files))
    if files:
        _save_json(store, out)
    return out


def _keep(folder, name, data):
    """Stores package text as a cache file and returns (path, language), or None when it is not language text."""
    target = folder / (_digest(name) + '_' + re.sub(r'[^\w.]+', '_', Path(name).name))
    folder.mkdir(parents=True, exist_ok=True)
    target.write_bytes(data)
    try:
        found = read_file(target)
    except ValueError:
        found = None
    if found is None:
        target.unlink()
        return None
    return str(target), found.language


def _vpk_text(packages, folder_of, progress):
    """{package: {cached file: language}} for directory VPKs, plus problems."""
    out, problems, read, wanted = {}, [], {}, {}
    for done, package in enumerate(packages, 1):
        progress('Reading language text in VPKs', done, len(packages))
        try:
            entries, embedded = package_entries(Path(package), lambda _folder, suffix: suffix.casefold() in TEXT_SUFFIXES)
            package_chunks(Path(package), entries, embedded)
            read[package] = entries
        except (OSError, ValueError) as error:
            problems.append(f'{package}: {error}')
            continue
        for number, entry in enumerate(entries):
            wanted[package, number] = entry
    failure = None
    if wanted:
        _cache_folder().mkdir(parents=True, exist_ok=True)
        decoded, failure = decode_entries(wanted, _cache_folder())
    for package, entries in read.items():
        kept, whole = {}, True
        for number, entry in enumerate(entries):
            data = decoded.get((package, number))
            if data is None:
                whole = False
            elif _looks_like_language(data[: RULE['head_bytes']]):
                if row := _keep(folder_of(package), entry['name'], data):
                    kept[row[0]] = row[1]
        if not whole:
            problems.append(f'{package}: {failure or "some text entries could not be read"}')
        out[package] = (kept, whole)
    return out, problems


def _rpak_holders(packages):
    """Of these RPAKs the ones with locl assets, and problems. One unreadable package never hides the others."""
    try:
        listed = json.loads(run_host(['list', *packages, '--type', SRC['export_type'], '--format', 'json']))
        return {os.path.normcase(os.path.normpath(a['package'])) for a in listed['assets']}, []
    except (OSError, ValueError, KeyError) as error:
        if len(packages) == 1:
            return set(), [f'{packages[0]}: {error}']
        half = len(packages) // 2
        a, b = _rpak_holders(packages[:half]), _rpak_holders(packages[half:])
        return a[0] | b[0], a[1] + b[1]


def _rpak_candidates(packages):
    """Those of these RPAKs whose asset table names a locl asset or cannot be read. The tables alone are unpacked for it."""
    from universal_resources import find_runner

    find_runner()
    from research_argv import command  # a command line holds only so many names

    host = host_executable()
    if not host.is_file():
        return packages  # who reads them says what is missing
    with rut_scratch.TemporaryDirectory() as folder:
        call = command([host, 'list', *packages, '--type', SRC['export_type'], '--format', 'guids'], Path(folder) / 'list.json')
        done = subprocess.run(call, capture_output=True, text=True, encoding='utf-8', errors='replace',
                              creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    rows = done.stdout.splitlines()
    if not rows:
        return packages
    names = {row.split(',', 2)[2].casefold() for row in rows[1:]}
    unread = tuple(line.removeprefix('Not read: ') for line in done.stderr.splitlines() if line.startswith('Not read: '))
    return [p for p in packages if os.path.basename(p).casefold() in names or any(line.startswith(f'{p}: ') for line in unread)]


def _rpak_language(package, folder_of):
    """{cached file: language} of the locl assets of 1 RPAK."""
    kept = {}
    _cache_folder().mkdir(parents=True, exist_ok=True)
    with rut_scratch.TemporaryDirectory(dir=_cache_folder()) as work:
        run_host(['export', package, '--type', SRC['export_type'], '--out', Path(work) / 'out'])
        for file in sorted(Path(work, 'out').rglob('*' + SRC['locl_suffix'])):
            if row := _keep(folder_of(package), file.name, file.read_bytes()):
                kept[row[0]] = row[1]
    return kept


def _rpak_text(packages, folder_of, progress):
    from universal_resources import file_threads

    progress('Looking for language text in RPAKs', 0, len(packages))
    candidates = _rpak_candidates(packages)
    holders, problems = _rpak_holders(candidates) if candidates else (set(), [])
    bad = {line.split(': ', 1)[0] for line in problems}
    out = {package: ({}, True) for package in packages if package not in bad}
    holding = [package for package in out if os.path.normcase(os.path.normpath(package)) in holders]

    def read(package):
        try:
            return _rpak_language(package, folder_of), None
        except (OSError, ValueError) as error:
            return None, f'{package}: {error}'

    with file_threads() as pool:
        for done, (package, (kept, problem)) in enumerate(zip(holding, pool.map(read, holding)), 1):
            progress('Reading language text in RPAKs', done, len(holding))
            if problem:
                problems.append(problem)
                del out[package]
            else:
                out[package] = (kept, True)
    return out, problems


def _package_text(packages, reader, progress):
    """{cached file: language} of every package, reading only packages whose state is new."""
    store = _cache_folder() / f'packages-{_version()}.json'
    out, problems, pending, states = _known_text(packages, _load_json(store))
    if pending:
        # Workers that start together miss the same packages: 1 of them reads, the others take what it found.
        failures, asked = store.with_name('failed-' + store.name), time.time()
        with rut_scratch.alone(store.with_suffix('.lock')):
            out, problems, pending, states = _known_text(packages, _load_json(store))
            failed = _load_json(failures)
            for package in [p for p in pending if p in failed]:
                state, line, tried = failed[package]
                if state == states[package] and tried > asked:  # tried while this one waited
                    problems.append(line)
                    pending.remove(package)
            if pending:
                known = _read_text(pending, states, store, reader, progress, out, problems)
                lines = {line.split(': ', 1)[0]: line for line in problems}
                now = {p: [states[p], lines[p], time.time()] for p in pending if known.get(p, [None])[0] != states[p] and p in lines}
                if now or failed:
                    _save_json(failures, now)
    return out, problems


def _known_text(packages, known):
    """({cached file: language}, problems, packages to read, their states)."""
    out, problems, pending, states = {}, [], [], {}
    for package in packages:
        try:
            states[package] = _state(package)
        except OSError as error:
            problems.append(f'{package}: {error}')
            continue
        old = known.get(package)
        if old and old[0] == states[package] and all(os.path.isfile(f) for f in old[1]):
            out.update(old[1])
        else:
            pending.append(package)
    return out, problems, pending, states


def _read_text(pending, states, store, reader, progress, out, problems):
    folder_of = lambda package: _cache_folder() / _digest(package, *states[package])  # noqa: E731
    found, failed = reader(pending, folder_of, progress)
    problems += failed
    known = _load_json(store)
    for package, (kept, whole) in found.items():
        out.update(kept)
        if whole:
            known[package] = [states[package], kept]
    _save_json(store, known)
    return known


def _pending(packages):
    known = _load_json(_cache_folder() / f'packages-{_version()}.json')
    return [p for p in packages if p not in known]


def load(roots, language=None, wanted=(), search=True, progress=lambda *_: None):
    """LanguageText of the folders in roots, earlier roots first and loose files before packages, as the game resolves
    them. Packages are opened only when the looser sources leave the language or a token of `wanted` without text.
    search=False uses what earlier looks into packages found and opens a new one only when there is no text at all.
    When the language is absent everywhere, the installed language with the most files stands in."""
    language = (language or DEFAULT_LANGUAGE).casefold()
    wanted = [w for w in dict.fromkeys(wanted) if w]
    out = LanguageText(language=language)
    others = {}

    def take(files):
        for path, name in files.items():
            if name != language:
                others.setdefault(name, []).append(path)
                continue
            try:
                found = read_file(path)
            except (OSError, ValueError) as error:
                out.problems.append(f'{path}: {error}')
                continue
            if found:
                out.add(found)
                out.sources.append(path)

    indexes = []
    for root in dict.fromkeys(str(Path(r).expanduser()) for r in roots or () if r):
        if os.path.isfile(root):
            try:
                found = read_file(root)
                take({root: found.language or language} if found else {})
            except (OSError, ValueError) as error:
                out.problems.append(f'{root}: {error}')
        elif os.path.isdir(root):
            indexes.append(_index(root, progress))
        else:
            out.problems.append(f'{root}: not found')
    for index in indexes:
        out.problems += index['problems'].values()
        take(index['text'])
    for kind, reader in (('vpk', _vpk_text), ('rpak', _rpak_text)):
        packages = list(dict.fromkeys(p for index in indexes for p in index[kind]))
        if not packages or (out and all(out.get(w) is not None for w in wanted)):
            continue
        if out and not search:
            new = set(_pending(packages))
            packages = [p for p in packages if p not in new]
        files, problems = _package_text(packages, reader, progress)
        out.problems += problems
        take(files)
    if not out and others:
        language = out.language = max(others, key=lambda name: len(others[name]))
        take({path: language for path in others[language]})
    return out


def owner_roots(path):
    """Folders whose language text applies to a file, nearest first: the mod or game content folder it is in and the
    install above that. A file outside any of them only has its own folder."""
    path, out = Path(path), []
    for folder in path.parents:
        try:
            names = {entry.name.casefold() for entry in os.scandir(folder)}
        except OSError:
            continue
        if any(name.endswith(RULE['program_suffix']) for name in names):
            return [*out, folder]
        if not out and names & set(RULE['content_markers']):
            out.append(folder)
    return out or [path.parent]

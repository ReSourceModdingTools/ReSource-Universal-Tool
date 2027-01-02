"""What each RPAK holds, kept between runs: a package is listed once, until its files or the code that reads
them change. That the reader cannot read one is kept the same way.

A row has type, guid, name, package and dependencies. What else a listing says depends on the packages listed with it.
"""

import functools
import hashlib
import json
import marshal
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import rut_paths
import rut_scratch

SCHEMA = 'resource-package-listing-v2'
PATCH_LIST = 'patch_master.rpak'  # the engine opens its patch list by this name
FIELDS = ('type', 'guid', 'name', 'dependencies')


class Unread(RuntimeError, ValueError):
    """Some packages cannot be read. rows: the assets of the others. failed: {package: cause}."""

    def __init__(self, rows, failed):
        super().__init__('\n'.join(f'{package}: {cause}' for package, cause in failed.items()))
        self.rows, self.failed = rows, failed


def assets(document):
    """The rows of a listing of ReSearch. Unread, with the rows there are, when it could not read every package.

    A patch made for another version of its files gives only its asset table, without names, dependencies or contents.
    Nothing can be taken from it, so it counts as not read."""
    bare = {row['package']: row['cause'] for row in document.get('tables_only', ())}
    if failed := bare | {row['package']: row['error'] for row in document.get('unread', ())}:
        raise Unread([row for row in document['assets'] if row['package'] not in bare], failed)
    if document.get('passed') is False:
        raise RuntimeError(document.get('error') or '; '.join(document.get('errors', [])) or 'ReSearch could not list the package')
    return document['assets']


def reader(host):
    """list_packages(paths) of this ReSearch program for listed(). It ends with a code when it could not read every package, and its
    answer still has the rows of the others."""
    def list_packages(paths):
        porting = str(rut_paths.ROOT / 'modules/RePort/porting')
        if porting not in sys.path:
            sys.path.append(porting)
        from research_argv import command  # a command line holds only so many names

        with rut_scratch.TemporaryDirectory() as folder:
            done = subprocess.run(command([host, 'list', *paths, '--format', 'json'], Path(folder) / 'research.json'), capture_output=True, text=True,
                                  encoding='utf-8', errors='replace', creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        try:
            document = json.loads(done.stdout)
        except ValueError:
            raise RuntimeError((done.stderr or done.stdout).strip()[-4000:] or f'ReSearch stopped with code {done.returncode}') from None
        return assets(document)
    return list_packages


def _found(list_packages, paths, pool, apart):
    """(rows, {package: cause}) of these packages. The reader lists one package after the other, so several of them share the list, each
    with about as many bytes. apart: a listing that gives nothing is done again for each package alone."""
    def run(some):
        try:
            return some, list_packages(some), {}, None
        except Unread as error:
            return some, error.rows, error.failed, None
        except (RuntimeError, ValueError, OSError) as error:
            return some, [], {}, error

    from universal_resources import pool_workers

    count = pool_workers(None, len(paths), worker_mib=512)
    by_size = sorted(paths, key=lambda path: (-os.stat(path).st_size, path))
    parts = list(pool.map(run, [by_size[at::count] for at in range(count)]))
    again = [path for some, _, _, error in parts if error and len(some) > 1 for path in some]
    if again and apart:
        parts = [part for part in parts if not (part[3] and len(part[0]) > 1)] + list(pool.map(run, [[path] for path in again]))
    rows, failed = [], {}
    for some, more, causes, error in parts:
        if error and not apart:
            raise error
        rows += more
        failed |= causes | ({some[0]: str(error)} if error else {})
    return rows, failed


def together(list_packages, packages):
    """list_packages(packages) by several readers side by side, for packages of which nothing is kept."""
    from universal_resources import program_jobs

    packages = list(dict.fromkeys(map(str, packages)))
    if len(packages) < 2:
        return list_packages(packages) if packages else []
    with program_jobs('list') as pool:
        rows, _ = _found(list_packages, packages, pool, False)
    place = {os.path.normcase(package): at for at, package in enumerate(packages)}
    return sorted(rows, key=lambda row: place.get(os.path.normcase(str(row['package'])), len(place)))


def never_opened(package, lists):
    """Whether the game never opens this package: its patch list names another number of it, or none, which means the file
    without a number. False without a patch list beside it. lists: {folder: its patch list}, filled here."""
    folder = package.parent
    if folder not in lists:
        scripts = str(rut_paths.ROOT / 'modules/ReDeploy/scripts')
        if scripts not in sys.path:
            sys.path.append(scripts)
        import universal_patch_lists

        # A dedicated server has its own package folder and reads the list of the game beside it.
        files = [folder / PATCH_LIST, *sorted(folder.parent.glob(f'*/{PATCH_LIST}'))]
        found = next((file for file in files if file.is_file()), None)
        lists[folder] = universal_patch_lists.read(found) if found else None
    if not (known := lists[folder]):
        return False
    number = re.search(r'\((\d+)\)$', package.stem)
    family = re.sub(r'\(\d+\)$', '', package.stem)
    opened = known['entries'].get(f'{family}.rpak'.lower(), 0)
    name = f'{family}({opened:02}).rpak' if opened else f'{family}.rpak'
    return int(number[1] if number else 0) != opened and (folder / name).is_file()


def opened(folder, *patterns):
    """The packages in a folder of a game that the game opens, by pattern and name. An update can leave files of older patches behind.

    Their assets are not in the game, and some of them cannot be read."""
    lists = {}
    found = dict.fromkeys(path for pattern in patterns or ('*.rpak',) for path in sorted(Path(folder).glob(pattern)))
    return [path for path in found if path.name.casefold() != PATCH_LIST and not never_opened(path, lists)]


def _state(path):
    stat = os.stat(path)
    return [os.path.normcase(str(path)), stat.st_size, stat.st_mtime_ns, stat.st_ino]


TAG = 'CACHEDIR.TAG', 'Signature: 8a477f597d28d172789f06886806bc55\n'  # universal_cleanup trims a folder with it, oldest files first


def _file(folder, package, kind=''):
    """Where what is kept of a package lies: by its name, size and time, so that a copy of a game made of hard links finds it too."""
    stat = os.stat(package)
    return folder / (hashlib.sha256(f'{package.name.casefold()}|{stat.st_size}|{stat.st_mtime_ns}|{kind}'.encode()).hexdigest()[:32] + '.json')


def _place(folder):
    """The folder of what is kept. One without the tag holds entries by path, of an older RUT: nothing finds them any more."""
    place = Path(folder or rut_paths.WORKSPACE / 'cache/source-content') / 'listings'
    try:
        if not (place / TAG[0]).is_file():
            for old in (*place.glob('*.json'), *place.glob('*/*.json')):
                old.unlink(missing_ok=True)
            place.mkdir(parents=True, exist_ok=True)
            (place / TAG[0]).write_text(TAG[1], encoding='ascii', newline='\n')
    except OSError:
        pass  # only saves room
    return place


def copied(host, pairs, kinds=('', 'atlases'), folder=None):
    """What is kept of packages counts for their copies, [(package, copy)]: a copy has the same content with another time. A patch
    counts only when its whole chain was copied."""
    pairs = {Path(a): Path(b) for a, b in pairs if Path(a).suffix.casefold() == '.rpak'}
    place, sources, targets = _place(folder), {}, {}
    for source, target in pairs.items():
        try:
            before, after = _identity(host, source, sources), _identity(host, target, targets)
            if [row[:2] for row in before[2:]] != [row[:2] for row in after[2:]] or len(before) > 3 and any(
                    pairs.get(source.parent / path.name) != path for path in target.parent.glob('*.rpak')
                    if path.name.casefold() in {row[0] for row in after[2:]}):
                continue
            for kind in kinds:
                file = _file(place, source, kind)
                try:
                    kept = _kept(file)
                except (OSError, ValueError):
                    continue  # nothing is kept of this kind
                # Whatever code read the package, it would read the same in the copy.
                made_by = kept['identity'][0]
                for what in ('rows', 'cause'):
                    if (rows := _read(file, [made_by, *before[1:]], what)) is not None:
                        _keep(_file(place, target, kind), [made_by, *after[1:]], rows, what)
        except OSError:
            continue  # it is listed when somebody asks


@functools.lru_cache(None)
def _families(folder, stamp):
    """{name without a patch number: its packages} of a folder, whose time is another after a file came or went."""
    files = {}
    for path in sorted(folder.glob('*.rpak')):
        files.setdefault(re.sub(r'\(\d+\)$', '', path.stem).casefold(), []).append(path)
    return files


_versions = {}  # state of a program: {part: version}


def _program_part(host, part, place):
    """The version of the code in the program that reads packages for this part (foundation/part_version.hpp). A new program asks for
    nothing to be read again when that code is the same. A program that does not tell counts as a whole."""
    state = _state(host)
    key = tuple(state)
    if key not in _versions:
        file = place / (hashlib.sha256(json.dumps(['part-versions', *state]).encode()).hexdigest()[:32] + '.json')
        known = _read(file, state)
        if known is None:
            try:
                done = subprocess.run([str(host), 'part-versions'], capture_output=True, text=True, encoding='utf-8', errors='replace',
                                      creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
                known = json.loads(done.stdout) if done.returncode == 0 else {}
            except (OSError, ValueError):
                known = {}
            if known:
                _keep(file, state, known)
        _versions[key] = known
    return [part, _versions[key][part]] if part in _versions[key] else state


@functools.lru_cache(None)
def _python_part(file, name):
    """The version of the code here that a function of this file can reach."""
    porting = rut_paths.ROOT / 'modules/RePort/porting'
    if str(porting) not in sys.path:
        sys.path.append(str(porting))
    from code_version import code_version

    files = [porting / 'research_argv.py', *(rut_paths.ROOT / 'modules/ReInterface/rui').glob('*.py')]
    return code_version([(file, name)], files, rut_paths.WORKSPACE / 'cache/code-versions')


def _reader(host, folder, read=None):
    """What made a list: the program's own, or that of read(), which goes through a package the program unpacked."""
    if read is None:
        return [*_program_part(host, 'list', folder), _python_part(__file__, 'reader')]
    code = read.__code__
    return [*_program_part(host, 'decode', folder), _python_part(code.co_filename, code.co_qualname.split('.')[0])]


def _identity(host, package, folders, reader=None):
    """The reader, the package and every file of its patch chain. The folder does not count: a hard link of a file is the same file.
    Without a reader the whole program is it."""
    family = re.sub(r'\(\d+\)$', '', package.stem).casefold()
    if package.parent not in folders:
        folders[package.parent] = _families(package.parent, os.stat(package.parent).st_mtime_ns)
    return [reader or _state(host), package.name.casefold(), *([path.name.casefold(), *_state(path)[1:]] for path in folders[package.parent].get(family, ()))]


_parsed = {}  # file of what is kept: (size and time, its content in the form that is read fastest)


def _kept(file):
    """What a file of the listings holds, a new copy for each caller. It is read and parsed once for as long as it stays the same."""
    stat = os.stat(file)
    stamp = stat.st_size, stat.st_mtime_ns, stat.st_ino
    if (known := _parsed.get(file)) is None or known[0] != stamp:
        value = json.loads(file.read_bytes())
        _parsed[file] = stamp, marshal.dumps(value)
        return value
    return marshal.loads(known[1])


def _read(file, identity, what='rows'):
    try:
        kept = _kept(file)
        if kept['schema'] == SCHEMA and kept['identity'] == identity:
            return kept[what]
    except (OSError, ValueError, KeyError, TypeError):
        pass  # Not listed yet, or not readable: it is listed again.
    return None


def _keep(file, identity, rows, what='rows'):
    try:
        file.parent.mkdir(parents=True, exist_ok=True)
        handle, name = tempfile.mkstemp(dir=file.parent, suffix='.tmp')
        try:
            with os.fdopen(handle, 'w', encoding='utf-8') as out:
                out.write(json.dumps({'schema': SCHEMA, 'identity': identity, what: rows}, separators=(',', ':')))
            rut_scratch.replace(name, file)
        except BaseException:
            os.unlink(name)
            raise
    except OSError:
        pass  # Only saves time: a full or read-only drive must not stop the work.


def _sure(list_packages, paths, causes):
    """Those of these packages that the reader refuses again, each for the same cause. One that was in use, or for which there was no
    memory, is not among them."""
    again = {}
    try:
        list_packages(paths)
    except Unread as error:
        again = error.failed
    except (RuntimeError, ValueError, OSError):
        pass
    return [path for path in paths if path in again and again[path] == causes[path]]


def listed(host, packages, list_packages, folder=None, failed=None):
    """The rows of these RPAKs in their order. list_packages(paths) lists those that are not known yet, in 1 run.

    failed: a dict that gets {package: cause} of those that cannot be read, and the others are returned. Without it they
    raise Unread, after the others are kept for the next time.
    """
    folder = _place(folder)
    packages, folders = [Path(p).resolve(strict=True) for p in packages], {}
    unique = list(dict.fromkeys(packages))
    made_by = _reader(host, folder) if unique else None
    before = {p: _identity(host, p, folders, made_by) for p in unique}
    files = {p: _file(folder, p) for p in unique}
    from universal_resources import file_threads

    with file_threads() as pool:
        rows = dict(zip(unique, pool.map(lambda p: _read(files[p], before[p]), unique)))
        unread = {p: cause for p in unique if rows[p] is None and (cause := _read(files[p], before[p], 'cause'))}
        known = set(unread)
        if lacking := [p for p in unique if rows[p] is None and p not in known]:
            by_name = {os.path.normcase(str(p)): p for p in lacking}
            found = {p: [] for p in lacking}
            read, causes = _found(list_packages, list(map(str, lacking)), pool, failed is not None)
            unread |= {by_name[os.path.normcase(str(p))]: cause for p, cause in causes.items()}
            for row in read:
                found[by_name[os.path.normcase(str(row['package']))]].append([row.get(f) for f in FIELDS])
            rows.update(found)
            folders = {}
            # One that changed while it was read is not kept. One without rows is empty: what the reader could not read has its cause.
            keep = [p for p in lacking if p not in unread and _identity(host, p, folders, made_by) == before[p]]
            list(pool.map(lambda p: _keep(files[p], before[p], found[p]), keep))
            new = {str(p): cause for p, cause in unread.items() if p not in known}
            for p in map(Path, _sure(list_packages, list(new), new) if new else ()):
                if _identity(host, p, folders, made_by) == before[p]:
                    _keep(files[p], before[p], unread[p], 'cause')
    lists = {}  # an old patch that the game does not open any more can lack the files it was made for
    for p in [p for p in unread if never_opened(p, lists)]:
        cause = unread.pop(p)
        if p not in known:
            print(f'{p.name} is not used by the game and is left out: {cause}', file=sys.stderr, flush=True)
    if failed is not None:
        failed.update(unread)
    result = [{**dict(zip(FIELDS, row)), 'package': str(p)} for p in packages for row in rows[p] or ()]
    if unread and failed is None:
        raise Unread(result, unread)
    return result


def remembered(host, package, kind, read, folder=None):
    """read(package), a value JSON can hold, kept between runs under this kind until the package, its patch chain
    or the code that reads it changes."""
    package = Path(package).resolve(strict=True)
    folder = _place(folder)
    file = _file(folder, package, kind)
    made_by = _reader(host, folder, read)
    before = _identity(host, package, {}, made_by)
    if (kept := _read(file, before)) is None:
        kept = read(package)
        if _identity(host, package, {}, made_by) == before:  # one that changed while it was read is not kept
            _keep(file, before, kept)
    return kept

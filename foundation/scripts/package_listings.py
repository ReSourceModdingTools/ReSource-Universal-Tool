"""What each RPAK holds, kept between runs: a package is listed once, until its files or RUT change.

A row has type, guid, name, package and dependencies. What else a listing says depends on the packages listed with it.
"""

from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import tempfile

import rut_paths
import rut_scratch

SCHEMA = 'resource-package-listing-v1'
FIELDS = ('type', 'guid', 'name', 'dependencies')


class Unread(RuntimeError, ValueError):
    """Some packages cannot be read. rows: the assets of the others. failed: {package: cause}."""

    def __init__(self, rows, failed):
        super().__init__('\n'.join(f'{package}: {cause}' for package, cause in failed.items()))
        self.rows, self.failed = rows, failed


def assets(document):
    """The rows of a listing of ReSearch. Unread, with the rows there are, when it could not read every package."""
    if unread := document.get('unread'):
        raise Unread(document['assets'], {row['package']: row['error'] for row in unread})
    if document.get('passed') is False:
        raise RuntimeError(document.get('error') or '; '.join(document.get('errors', [])) or 'ReSearch could not list the package')
    return document['assets']


def _found(list_packages, paths, pool, apart):
    """(rows, {package: cause}) of these packages. apart: a listing that gives nothing is done again for each package alone."""
    try:
        return list_packages(paths), {}
    except Unread as error:
        return error.rows, error.failed
    except (RuntimeError, ValueError, OSError) as error:
        if not apart:
            raise
        if len(paths) == 1:
            return [], {paths[0]: str(error)}
    rows, failed = [], {}
    for more, causes in pool.map(lambda path: _found(list_packages, [path], pool, True), paths):
        rows += more
        failed |= causes
    return rows, failed


def _state(path):
    stat = os.stat(path)
    return [os.path.normcase(str(path)), stat.st_size, stat.st_mtime_ns, stat.st_ino]


def _identity(host, package, folders):
    """The reader, the package and every file of its patch chain."""
    family = re.sub(r'\(\d+\)$', '', package.stem).casefold()
    if package.parent not in folders:
        folders[package.parent] = files = {}
        for path in sorted(package.parent.glob('*.rpak')):
            files.setdefault(re.sub(r'\(\d+\)$', '', path.stem).casefold(), []).append(path)
    return [_state(host), str(package), *map(_state, folders[package.parent].get(family, ()))]


def _read(file, identity):
    try:
        kept = json.loads(file.read_bytes())
        if kept['schema'] == SCHEMA and kept['identity'] == identity:
            return kept['rows']
    except (OSError, ValueError, KeyError, TypeError):
        pass  # Not listed yet, or not readable: it is listed again.
    return None


def _keep(file, identity, rows):
    try:
        file.parent.mkdir(parents=True, exist_ok=True)
        handle, name = tempfile.mkstemp(dir=file.parent, suffix='.tmp')
        try:
            with os.fdopen(handle, 'w', encoding='utf-8') as out:
                out.write(json.dumps({'schema': SCHEMA, 'identity': identity, 'rows': rows}, separators=(',', ':')))
            rut_scratch.replace(name, file)
        except BaseException:
            os.unlink(name)
            raise
    except OSError:
        pass  # Only saves time: a full or read-only drive must not stop the work.


def listed(host, packages, list_packages, folder=None, failed=None):
    """The rows of these RPAKs in their order. list_packages(paths) lists those that are not known yet, in 1 run.

    failed: a dict that gets {package: cause} of those that cannot be read, and the others are returned. Without it they
    raise Unread, after the others are kept for the next time.
    """
    folder = Path(folder or rut_paths.WORKSPACE / 'cache/source-content') / 'listings'
    packages, folders = [Path(p).resolve(strict=True) for p in packages], {}
    unique = list(dict.fromkeys(packages))
    before = {p: _identity(host, p, folders) for p in unique}
    files = {p: folder / (hashlib.sha256(os.path.normcase(str(p)).encode()).hexdigest()[:32] + '.json') for p in unique}
    from universal_resources import pool_workers

    with ThreadPoolExecutor(max_workers=max(1, pool_workers(None, len(unique), worker_mib=16))) as pool:
        rows = dict(zip(unique, pool.map(lambda p: _read(files[p], before[p]), unique)))
        if lacking := [p for p in unique if rows[p] is None]:
            by_name = {os.path.normcase(str(p)): p for p in lacking}
            found = {p: [] for p in lacking}
            read, causes = _found(list_packages, list(map(str, lacking)), pool, failed is not None)
            unread = {by_name[os.path.normcase(str(p))]: cause for p, cause in causes.items()}
            for row in read:
                found[by_name[os.path.normcase(str(row['package']))]].append([row.get(f) for f in FIELDS])
            rows.update(found)
            folders = {}
            # A package that changed while it was read is not kept.
            keep = [p for p in lacking if found[p] and p not in unread and _identity(host, p, folders) == before[p]]
            list(pool.map(lambda p: _keep(files[p], before[p], found[p]), keep))
            if failed is not None:
                failed.update(unread)
    result = [{**dict(zip(FIELDS, row)), 'package': str(p)} for p in packages for row in rows[p]]
    if lacking and unread and failed is None:
        raise Unread(result, unread)
    return result


def remembered(host, package, kind, read, folder=None):
    """read(package), a value JSON can hold, kept between runs under this kind until the package, its patch chain or RUT changes."""
    package = Path(package).resolve(strict=True)
    file = Path(folder or rut_paths.WORKSPACE / 'cache/source-content') / 'listings' / kind / (
        hashlib.sha256(os.path.normcase(str(package)).encode()).hexdigest()[:32] + '.json')
    before = _identity(host, package, {})
    if (kept := _read(file, before)) is None:
        kept = read(package)
        if _identity(host, package, {}) == before:  # one that changed while it was read is not kept
            _keep(file, before, kept)
    return kept

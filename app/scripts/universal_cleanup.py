"""Owned-output retention and bounded disposable caches for RUT workers.

No directory-name guessing or workspace crawls. Only a folder that RUT itself made
in the cache of a project can be registered, and it is marked when it is made; a
folder that the user named is never deleted. Cleanup also requires a dead lease.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import file_facts
import rut_paths
import rut_scratch
from pathlib import Path
from contextlib import contextmanager
from contextvars import ContextVar
from functools import partial, wraps
import argparse, json, os, re, shutil, sqlite3, stat, sys, tempfile, time, uuid

HOME = Path(__file__).resolve().parents[2]
MARKER = '.resource-managed-output.json'
MARKER_SCHEMA = 'resource-managed-output-v2'
# Written up to RUT 1.6.0, also into folders that the user had named. Only its scratch folders were always made by RUT.
OLD_MARKER_SCHEMA = 'resource-managed-output-v1'
# The common mark of a cache folder (bford.info/cachedir): backup and copy programs leave such a folder out.
CACHE_TAG = 'CACHEDIR.TAG'
CACHE_TAG_TEXT = 'Signature: 8a477f597d28d172789f06886806bc55\n'
DEFAULTS = {
    'enabled': True,
    'keep_builds': 2,
    'keep_failed': 1,
    'failed_hours': 24,
    'cache_gib': None,  # None: all that leaves min_free_gib of the disk free
    'min_free_gib': 20,
    'interval_seconds': 60,
}
_OWNED = ContextVar('resource_owned_outputs', default=None)


def store():
    return Path(os.environ.get('RESOURCE_CLEANUP_HOME', (rut_paths.WORKSPACE / '.resource-cache/cleanup'))).absolute()


def config():
    value = dict(DEFAULTS)
    try:
        value.update(json.loads((store() / 'settings.json').read_text()))
    except (OSError, ValueError):
        pass
    value['keep_builds'] = max(1, min(20, int(value['keep_builds'])))
    value['keep_failed'] = max(0, min(20, int(value['keep_failed'])))
    value['failed_hours'] = max(0, min(720, float(value['failed_hours'])))
    if value['cache_gib'] is not None:
        value['cache_gib'] = max(0.001, min(1024, float(value['cache_gib'])))
    value['min_free_gib'] = max(0, min(1024, float(value['min_free_gib'])))
    return value


def cache_limit(cfg, folder, held):
    """Bytes that a cache folder may hold, of which it holds `held` now."""
    if cfg['cache_gib'] is not None:
        return int(cfg['cache_gib'] * 1024**3)
    return held + shutil.disk_usage(folder).free - int(cfg['min_free_gib'] * 1024**3)


def identity(pid):
    from universal_project import _process_identity

    return _process_identity(pid)


def live(pid, birth):
    current = identity(pid)
    return current is None or (current != 'missing' and current == birth)


def checked(raw):
    path = Path(raw).expanduser().absolute()
    if '..' in path.parts:
        raise ValueError('Cleanup paths cannot contain parent traversal')
    for p in (path, *path.parents):
        if p.is_symlink() or (hasattr(p, 'is_junction') and p.is_junction()):
            raise ValueError('Cleanup refuses linked paths')
    resolved = path.resolve()
    if resolved == Path(resolved.anchor):
        raise ValueError('Cleanup refuses a volume root')
    return resolved


def input_path(raw):
    """Physical location of a read-only input (a lease pin, never a cleanup target).

    Inputs may live behind junctions, symlinks or substituted drives (a game install reached
    through a link); they are resolved, not refused, so leases compare against the same physical
    paths that checked() yields for outputs.
    """
    return Path(raw).expanduser().absolute().resolve()


def db():
    root = checked(store())
    root.mkdir(parents=True, exist_ok=True)
    c = sqlite3.connect(root / 'retention.sqlite', timeout=0.25)
    c.row_factory = sqlite3.Row
    c.execute(
        'CREATE TABLE IF NOT EXISTS outputs(path TEXT PRIMARY KEY, token TEXT, family TEXT, kind TEXT, project TEXT, producer TEXT, pid INTEGER, birth TEXT, status TEXT, created REAL, finished REAL)'
    )
    c.execute('CREATE TABLE IF NOT EXISTS leases(token TEXT PRIMARY KEY,path TEXT,pid INTEGER,birth TEXT,inputs TEXT)')
    return c


def atomic(path, value):
    temp = path.with_name(path.name + '.' + uuid.uuid4().hex + '.tmp')
    try:
        temp.write_text(json.dumps(value, indent=2))
        rut_scratch.replace(temp, path)
    finally:
        temp.unlink(missing_ok=True)


def cache_root(project):
    """The folder of a project that holds only what RUT makes for itself."""
    project = Path(project)
    return project.with_name(project.name + '.cache')


def _in_cache(path, project):
    """Whether a path is inside the cache of its project, the only place where anything may be deleted."""
    if not project:
        return False
    root = checked(cache_root(project))
    return path != root and path.is_relative_to(root)


def _disposable(row):
    """Whether a registered folder may be deleted at all; older versions registered folders of the user too."""
    try:
        path = checked(row['path'])
        if not _in_cache(path, row['project']):
            return False
        schema = json.loads((path / MARKER).read_text()).get('schema')
    except ValueError:
        return False
    except OSError:
        return True  # it cannot be read now; without its marker it is not deleted either
    return schema == MARKER_SCHEMA or (schema == OLD_MARKER_SCHEMA and row['kind'] == 'scratch')


def begin(path, family, *, project, kind='build', inputs=()):
    """Make a folder in the cache of the project and claim it. A folder that is there already is never claimed."""
    path = checked(path)
    if not _in_cache(path, project):
        raise ValueError('Only a folder in the cache of the project can be disposable')
    path.parent.mkdir(parents=True, exist_ok=True)
    path.mkdir()
    if not config()['enabled']:
        return None
    token = uuid.uuid4().hex
    pid = os.getpid()
    birth = identity(pid)
    if birth in (None, 'missing'):
        return None
    c = db()
    try:
        with c:
            c.execute('BEGIN IMMEDIATE')
            atomic(
                path / MARKER, {'schema': MARKER_SCHEMA, 'path': str(path), 'token': token, 'kind': kind}
            )
            c.execute(
                'INSERT INTO outputs VALUES(?,?,?,?,?,?,?,?,?,?,?)',
                (
                    str(path),
                    token,
                    str(family),
                    kind,
                    str(project),
                    os.environ.get('RESOURCE_PRODUCER_JOB_ID', ''),
                    pid,
                    birth,
                    'running',
                    time.time(),
                    None,
                ),
            )
            c.execute(
                'INSERT INTO leases VALUES(?,?,?,?,?)',
                (token, str(path), pid, birth, json.dumps([str(input_path(p)) for p in inputs])),
            )
        handle = (str(path), token)
        if _OWNED.get() is not None:
            _OWNED.get().append(handle)
        return handle
    finally:
        c.close()


def finish(handle, success):
    if not handle:
        return
    c = db()
    try:
        with c:
            c.execute(
                'UPDATE outputs SET status=?,finished=? WHERE path=? AND token=?',
                ('passed' if success else 'failed', time.time(), *handle),
            )
            c.execute('DELETE FROM leases WHERE token=?', (handle[1],))
    finally:
        c.close()


def make_output(path, family, *, project, **kwargs):
    """Make a disposable folder. One that cannot be registered is still made, and then stays."""
    try:
        return begin(path, family, project=project, **kwargs)
    except (OSError, ValueError, TypeError, sqlite3.Error):
        Path(path).mkdir(parents=True, exist_ok=True)
        return None


def resume_output(path):
    """Reacquire a registered output before an explicit resume."""
    try:
        path = checked(path)
        marker = json.loads((path / MARKER).read_text())
        c = db()
        try:
            with c:
                row = c.execute('SELECT * FROM outputs WHERE path=?', (str(path),)).fetchone()
                if row is None or marker.get('token') != row['token']:
                    return None
                pid = os.getpid()
                birth = identity(pid)
                c.execute('UPDATE outputs SET pid=?,birth=?,status=? WHERE path=?', (pid, birth, 'running', str(path)))
                c.execute(
                    'INSERT OR REPLACE INTO leases VALUES(?,?,?,?,?)', (row['token'], str(path), pid, birth, '[]')
                )
                handle = (str(path), row['token'])
                if _OWNED.get() is not None:
                    _OWNED.get().append(handle)
                return handle
        finally:
            c.close()
    except (OSError, ValueError, TypeError, sqlite3.Error):
        return None


def tracked(success=lambda result: bool(result)):
    """Finish producer ownership even when an in-process caller catches errors."""

    def decorate(function):
        @wraps(function)
        def call(*args, **kwargs):
            handles = []
            token = _OWNED.set(handles)
            passed = False
            try:
                result = function(*args, **kwargs)
                passed = success(result)
                return result
            finally:
                for handle in handles:
                    try:
                        finish(handle, passed)
                    except (OSError, sqlite3.Error):
                        pass
                _OWNED.reset(token)
                best_effort_prune(force=True)

        return call

    return decorate


def _unlink_shared(path):
    """Remove 1 name of a read-only file that has other names; the file and its attribute stay as they are."""
    import ctypes
    from ctypes import wintypes

    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateFileW.restype = wintypes.HANDLE
    kernel.CreateFileW.argtypes = [
        wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE
    ]  # fmt: skip
    kernel.SetFileInformationByHandle.argtypes = [wintypes.HANDLE, ctypes.c_int, wintypes.LPVOID, wintypes.DWORD]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    # DELETE; share read, write and delete; OPEN_EXISTING; FILE_FLAG_OPEN_REPARSE_POINT
    handle = kernel.CreateFileW(str(path), 0x10000, 7, None, 3, 0x200000, None)
    if handle == wintypes.HANDLE(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        # FileDispositionInfoEx: delete, POSIX semantics, ignore the read-only attribute
        flags = wintypes.DWORD(0x1 | 0x2 | 0x10)
        if not kernel.SetFileInformationByHandle(handle, 21, ctypes.byref(flags), ctypes.sizeof(flags)):
            raise ctypes.WinError(ctypes.get_last_error())
    finally:
        kernel.CloseHandle(handle)


def _unlink(path):
    # Never change read-only attributes on an inode shared with retained files.
    path = checked(path)
    s = path.stat(follow_symlinks=False)
    if getattr(s, 'st_file_attributes', 0) & 1:
        if s.st_nlink != 1:
            _unlink_shared(path)
            return 0
        path.chmod(s.st_mode | stat.S_IWRITE)
    path.unlink()
    return s.st_size if s.st_nlink == 1 else 0


def _remove(path):
    """Preflight every descendant before deleting; refuse reparse trees."""
    path = checked(path)
    entries = []
    directories = []
    for folder, dirs, files in os.walk(path, followlinks=False):
        for name in dirs:
            checked(Path(folder) / name)
        for name in files:
            p = Path(folder) / name
            checked(p)
            if name == '.resource-keep':
                raise ValueError('Pinned descendant retained')
            if not p.is_file():
                raise ValueError('Unexpected cleanup file type')
            entries.append(p)
        directories.append(Path(folder))
    freed = 0
    for p in entries:
        if p != path / MARKER:
            freed += _unlink(p)
    # Keep ownership intact on a partial failure so the next run can retry.
    for p in reversed(directories):
        if p == path:
            (p / MARKER).unlink()
            p.rmdir()
        else:
            p.rmdir()
    return freed


def _above(key):
    """The folders that hold this path, from the nearest up."""
    while (folder := os.path.dirname(key)) != key:
        yield folder
        key = folder


class _Paths:
    """Answers which paths are in a set, inside one of it or above one of it, without comparing every pair."""

    def __init__(self, paths):
        self.exact, self.above = {os.path.normcase(str(p)) for p in paths}, set()
        for key in self.exact:
            for folder in _above(key):
                if folder in self.above:
                    break  # the folders above it are known too
                self.above.add(folder)

    def hold(self, path):
        key = os.path.normcase(str(path))
        return key in self.exact or any(folder in self.exact for folder in _above(key))

    def touch(self, path):
        return os.path.normcase(str(path)) in self.above or self.hold(path)


def _project_pins(rows, retired, initial=()):
    """Inputs of live/successful jobs, pinned rows and their ancestry (indexed project store).

    A project with no row at, inside or above a retired path cannot pin one, so it is not read.
    """
    import universal_project as graph

    pins = []
    for project in {r['project'] for r in rows if r['project']}:
        p = Path(project)
        if not p.is_file():
            continue
        retired_ids = {r['producer'] for r in retired if r['project'] == project and r['producer']}
        with graph.query(p) as view:
            if not view.touches([r['path'] for r in retired]):
                continue
            seeds = []
            for job in view.jobs(status='running') + view.jobs(status='passed'):
                if job.get('id') not in retired_ids:
                    seeds.extend(job.get('inputs', []))
            for row in view.under([Path(q) for q in initial]):
                seeds.append(row['id'])
            for data in view.iter_documents('artifacts', containing='"pinned":'):
                row = json.loads(data)
                if row.get('pinned'):
                    seeds.append(row['id'])
            visited = set()
            while seeds:
                found = view.artifacts(key for key in dict.fromkeys(seeds) if key not in visited)
                seeds = []
                for key, row in found.items():
                    visited.add(key)
                    pins.append(Path(row['path']).absolute())
                    seeds.extend(row.get('inputs', []))
    return pins


def prune(*, force=False):
    cfg = config()
    if not cfg['enabled']:
        return {'enabled': False}
    previous = store() / 'last-cleanup.json'
    now = time.time()
    if not force and previous.exists() and now - previous.stat().st_mtime < cfg['interval_seconds']:
        return {'throttled': True}
    c = db()
    result = {'removed_outputs': 0, 'reclaimed_bytes': 0, 'retained_dependencies': 0, 'blocked_outputs': 0, 'time': now}
    try:
        with c:
            c.execute('BEGIN IMMEDIATE')
            rows = list(c.execute('SELECT * FROM outputs ORDER BY COALESCE(finished,created) DESC'))
            for row in [row for row in rows if Path(row['path']).exists() and not _disposable(row)]:
                c.execute('DELETE FROM outputs WHERE path=?', (row['path'],))
                rows.remove(row)
            leases = list(c.execute('SELECT * FROM leases'))
            pins = []
            active = set()
            for row in leases:
                if live(row['pid'], row['birth']):
                    active.add(row['path'])
                    pins.append(Path(row['path']).absolute())
                    pins.extend(Path(p).absolute() for p in json.loads(row['inputs']))
                else:
                    c.execute('DELETE FROM leases WHERE token=?', (row['token'],))
            pressured = shutil.disk_usage(store()).free < cfg['min_free_gib'] * 1024**3
            counts = {}
            failures = {}
            retired = []
            pins.extend(Path(row['path']) for row in rows if (Path(row['path']) / '.resource-keep').exists())
            for row in rows:
                if not Path(row['path']).exists():
                    c.execute('DELETE FROM outputs WHERE path=?', (row['path'],))
                    continue
                if row['path'] in active or (row['status'] == 'running' and live(row['pid'], row['birth'])):
                    continue
                if row['kind'] == 'scratch' and row['status'] == 'passed':
                    retired.append(row)
                    continue
                if row['status'] != 'passed':
                    ended = row['finished'] if row['finished'] is not None else row['created']
                    key = (row['project'], row['family'])
                    failures[key] = failures.get(key, 0) + 1
                    if pressured or failures[key] > cfg['keep_failed'] or now - ended >= cfg['failed_hours'] * 3600:
                        retired.append(row)
                    continue
                key = (row['project'], row['family'])
                counts[key] = counts.get(key, 0) + 1
                if counts[key] > (1 if pressured else cfg['keep_builds']):
                    retired.append(row)
            # Retiring a whole workflow retires its inactive owned child jobs,
            # rather than making every historical child pin its parent forever.
            retired_paths = _Paths(row['path'] for row in retired)
            retired_tokens = {row['token'] for row in retired}
            for row in rows:
                if row['token'] in retired_tokens or row['path'] in active:
                    continue
                if row['status'] == 'running' and live(row['pid'], row['birth']):
                    continue
                if retired_paths.hold(row['path']):
                    retired.append(row)
            if retired:  # reading every project store is only needed when something can be removed
                pins += _project_pins(rows, retired, pins)
            pinned = _Paths(pins)
            for row in retired:
                path = Path(row['path'])
                if not path.exists():
                    c.execute('DELETE FROM outputs WHERE path=?', (str(path),))
                    continue
                if pinned.touch(path):
                    result['retained_dependencies'] += 1
                    continue
                try:
                    path = checked(path)
                    if (path / '.resource-keep').exists():
                        result['retained_dependencies'] += 1
                        continue
                    marker = json.loads((path / MARKER).read_text())
                    if (
                        not _disposable(row)
                        or marker.get('path') != str(path)
                        or marker.get('token') != row['token']
                    ):
                        raise ValueError('Ownership mismatch')
                    result['reclaimed_bytes'] += _remove(path)
                    for child in rows:
                        if Path(child['path']).is_relative_to(path):
                            c.execute('DELETE FROM outputs WHERE path=?', (child['path'],))
                    result['removed_outputs'] += 1
                except (OSError, ValueError):
                    result['blocked_outputs'] += 1
        caches = {rut_paths.WORKSPACE / 'cache', rut_paths.SHARED_CACHE}
        result['reclaimed_cache_bytes'] = sum(trim_tagged(root, partial(cache_limit, cfg)) for root in caches)
        atomic(previous, result)
        return result
    finally:
        c.close()


def best_effort_prune(*, force=False):
    try:
        return prune(force=force)
    except (OSError, ValueError, TypeError, sqlite3.Error):
        return {'deferred': True}


@contextmanager
def session(project, tool, args):
    """All CLI/desktop workers get owned temporary storage and input leases."""
    state = {'success': True}
    if not config()['enabled']:
        yield state
        return
    scratch = cache_root(project) / 'staging' / ('job-' + uuid.uuid4().hex)
    inputs = [str(input_path(a)) for a in args if isinstance(a, str) and not a.startswith('-') and Path(a).exists()]
    handle = make_output(scratch, 'temporary:' + tool, project=project, kind='scratch', inputs=inputs)
    best_effort_prune()
    old = {key: os.environ.get(key) for key in ('TMP', 'TEMP', 'TMPDIR')}
    old_temp = tempfile.tempdir
    success = False
    try:
        if handle:
            os.environ.update({key: str(scratch) for key in old})
            tempfile.tempdir = str(scratch)
        yield state
        success = state['success']
    except SystemExit as error:
        success = error.code in (None, 0)
        raise
    finally:
        tempfile.tempdir = old_temp
        for key, value in old.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value
        try:
            finish(handle, success)
        except (OSError, sqlite3.Error):
            pass
        best_effort_prune(force=True)


def _when_free(statement, values):
    """Run 1 change, waiting for as long as another live process holds the database.

    A cleanup holds it while it deletes files. Giving up would silently take the
    cache from the job, which then names its shared textures differently. Windows
    drops the lock of a process that ends, so the wait always ends too.
    """
    while True:
        try:
            c = db()
            try:
                with c:
                    c.execute(statement, values)
                return
            finally:
                c.close()
        except sqlite3.OperationalError as error:
            if (error.sqlite_errorcode & 0xFF) not in (sqlite3.SQLITE_BUSY, sqlite3.SQLITE_LOCKED):
                raise


@contextmanager
def cache_session(root):
    """Register a cache lease; trim only after the final cooperating user exits."""
    if root is not None:
        try:
            Path(root).mkdir(parents=True, exist_ok=True)
            if not (Path(root) / CACHE_TAG).exists():
                (Path(root) / CACHE_TAG).write_text(CACHE_TAG_TEXT, encoding='ascii', newline='\n')
        except OSError:
            pass  # the cache reports a folder it cannot use itself
    if root is None or not config()['enabled']:
        yield True
        return
    try:
        root = checked(root)
        root.mkdir(parents=True, exist_ok=True)
        token = uuid.uuid4().hex
        pid = os.getpid()
        birth = identity(pid)
        _when_free('INSERT INTO leases VALUES(?,?,?,?,?)', (token, str(root), pid, birth, '[]'))
    except (OSError, ValueError, sqlite3.Error):
        yield False
        return
    try:
        yield True
    finally:
        try:
            _when_free('DELETE FROM leases WHERE token=?', (token,))
        except (OSError, sqlite3.Error):
            pass
        try:
            trim_cache(root)
        except (OSError, ValueError, sqlite3.Error):
            pass


def _cache_candidate(receipt, info):
    """Check a direct child of a checked namespace without following links."""
    if not stat.S_ISREG(info.st_mode) or info.st_size > 256 * 1024:
        return None
    if getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        return None
    blob = receipt.with_suffix('.bin')
    try:
        # Windows DirEntry.stat does not reliably supply a link count.
        s = blob.stat(follow_symlinks=False)
        if not stat.S_ISREG(s.st_mode) or s.st_nlink != 1:
            return None
        if getattr(s, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            return None
        if receipt.with_suffix('.lock').exists():
            return None
        with receipt.open('rb') as stream:
            data = stream.read(256 * 1024 + 1)
        if len(data) != info.st_size:
            return None
        record = json.loads(data)
    except (OSError, ValueError):
        return None
    if not isinstance(record, dict) or record.get('key') != receipt.stem:
        return None
    identity_record = record.get('identity')
    if (
        not isinstance(identity_record, dict)
        or identity_record.get('schema') != 'resource-work-cache-v1'
        or identity_record.get('namespace') != receipt.parent.name
    ):
        return None
    access = record.get('last_access_utc_seconds', info.st_mtime)
    if type(access) not in (int, float):
        return None
    # A later read only touches the receipt's date.
    return max(access, info.st_mtime), s.st_size, blob, receipt


def drop_replaced(root):
    """Delete the kept jobs that newer results of the same step replaced, and those for game folders that are gone.
    Returns (jobs deleted, bytes freed). Only for a cache that nobody uses now."""
    removed = freed = 0
    for path in sorted((root / 'places').glob('*.json')):
        try:
            row = json.loads(path.read_bytes())
            gone = not Path(row['game']).is_dir()
            if not gone and not row['now']:
                continue  # No run used this step since the last time.
            for key in (*row['before'], *(row['now'] if gone else ())):
                if not re.fullmatch('[a-f0-9]{64}', key):
                    raise ValueError(key)
                if (receipt := root / 'jobs' / (key + '.json')).is_file():
                    freed += _unlink(receipt.with_suffix('.bin'))
                    receipt.unlink()
                    removed += 1
            if gone:
                path.unlink()
            else:
                fresh = path.with_suffix('.new')
                fresh.write_text(json.dumps({**row, 'now': [], 'before': row['now']}), encoding='utf-8', newline='\n')
                os.replace(fresh, path)
        except (OSError, ValueError, KeyError, TypeError):
            continue  # in use or damaged; the size limit still counts what it names
    return removed, freed


def trim_cache(root):
    """Evict oldest independent cache blobs; linked assets do not count as extra copies."""
    root = checked(root)
    c = db()
    removed = 0
    freed = 0
    try:
        with c:
            c.execute('BEGIN IMMEDIATE')
            if any(
                row['path'] == str(root) and live(row['pid'], row['birth']) for row in c.execute('SELECT * FROM leases')
            ):
                return {'active': True}
            if root.is_dir():
                removed, freed = drop_replaced(root)
                file_facts.drop_gone(root)
            entries = []
            total = 0
            for folder in root.iterdir():
                if not folder.is_dir() or not re.fullmatch('[a-z][a-z0-9_-]{0,31}', folder.name):
                    continue
                checked(folder)
                # Inventory direct children once under the lease transaction.
                # Defer the full ancestor walk to actual eviction candidates.
                with os.scandir(folder) as files:
                    for item in files:
                        if not re.fullmatch(r'[a-f0-9]{64}\.json', item.name):
                            continue
                        candidate = _cache_candidate(Path(item.path), item.stat(follow_symlinks=False))
                        if candidate is None:
                            continue
                        total += candidate[1]
                        entries.append(candidate)
            limit = cache_limit(config(), root, total)
            if total > limit:
                entries.sort()
            for candidate in entries:
                if total <= limit:
                    break
                access, size, blob, receipt = candidate
                try:
                    # Re-check paths, ownership, lock and hardlinks immediately
                    # before eviction. _unlink also guards read-only attributes.
                    checked(receipt)
                    checked(blob)
                    if candidate != _cache_candidate(receipt, receipt.stat(follow_symlinks=False)):
                        continue
                    freed += _unlink(blob)
                    receipt.unlink()
                    total -= size
                    removed += 1
                except OSError:
                    pass
        return {'removed': removed, 'reclaimed_bytes': freed, 'independent_bytes': total, 'limit_bytes': limit}
    finally:
        c.close()


def trim_tagged(root, allowed):
    """Bring each tagged folder in a cache root, or in a folder of it, down to what `allowed` says for it and its size, oldest files first; returns the bytes freed.

    The tag says that every file directly in the folder can be made again. Folders inside it are left alone.
    """
    freed = 0
    for tag in sorted({*Path(root).glob('*/' + CACHE_TAG), *Path(root).glob('*/*/' + CACHE_TAG)}):
        try:
            folder = checked(tag.parent)
            with os.scandir(folder) as found:
                files = [
                    (item.stat(), item.path)
                    for item in found
                    if item.name != CACHE_TAG and item.is_file(follow_symlinks=False)
                ]
        except (OSError, ValueError):
            continue
        total = sum(info.st_size for info, _ in files)
        limit = allowed(folder, total)
        for info, path in sorted(files, key=lambda entry: (entry[0].st_mtime, entry[1])):
            if total <= limit:
                break
            try:
                freed += _unlink(path)
                total -= info.st_size
            except (OSError, ValueError):
                pass  # in use; the next cleanup takes it
    return freed


def main(args):
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='action', required=True)
    sub.add_parser('status')
    sub.add_parser('prune')
    for action in ('pin', 'unpin'):
        p = sub.add_parser(action)
        p.add_argument('--path', required=True)
    p = sub.add_parser('configure')
    p.add_argument('--keep-builds', type=int)
    p.add_argument('--keep-failed', type=int)
    p.add_argument('--failed-hours', type=float)
    p.add_argument('--cache-gib', type=float)
    p.add_argument('--min-free-gib', type=float)
    p.add_argument('--enabled', choices=('true', 'false'))
    a = parser.parse_args(args)
    if a.action in ('pin', 'unpin'):
        path = checked(a.path)
        c = db()
        try:
            row = c.execute('SELECT * FROM outputs WHERE path=?', (str(path),)).fetchone()
            marker = json.loads((path / MARKER).read_text())
            if row is None or marker.get('token') != row['token']:
                raise ValueError('Not an owned output')
            pin = path / '.resource-keep'
            if a.action == 'pin':
                pin.touch()
            else:
                pin.unlink(missing_ok=True)
            print(json.dumps({'path': str(path), 'pinned': a.action == 'pin'}))
            return 0
        finally:
            c.close()
    if a.action == 'configure':
        cfg = config()
        for key in ('keep_builds', 'keep_failed', 'failed_hours', 'cache_gib', 'min_free_gib'):
            value = getattr(a, key)
            if value is not None:
                cfg[key] = value
        if a.enabled is not None:
            cfg['enabled'] = a.enabled == 'true'
        store().mkdir(parents=True, exist_ok=True)
        atomic(store() / 'settings.json', cfg)
        print(json.dumps(config()))
        return 0
    if a.action == 'prune':
        print(json.dumps(prune(force=True)))
        return 0
    c = db()
    try:
        print(
            json.dumps(
                {
                    'settings': config(),
                    'owned_outputs': c.execute('SELECT COUNT(*) FROM outputs').fetchone()[0],
                    'registry': str(store() / 'retention.sqlite'),
                }
            )
        )
    finally:
        c.close()
    return 0

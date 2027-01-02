"""Typed, persisted asset lineage shared by the ReSource Universal Tool modules.

The graph routes files to compatible inputs; it never executes commands from a
project document. Ready means available/current, not native or visual parity.
Successful converters retain responsibility for their existing format checks.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402


from pathlib import Path
from contextlib import contextmanager
from contextvars import ContextVar
import argparse
import datetime
import hashlib
import json
import os
import re
import stat
import time
import uuid
import target_games
import universal_project_store as store

SCHEMA = 'resource-project-v1'


def _ram_bytes():
    # JSON control/project/metadata files are read whole: the only real bound
    # is the RAM the device has available right now (no fixed byte or count caps).
    from universal_resources import memory

    return memory()[1]


_ACTIVE_PROJECT = ContextVar('resource_active_project', default=None)
ASSET_EXTENSIONS = {
    '.rmdl',
    '.rrig',
    '.rseq',
    '.rseq_extn',
    '.mdl',
    '.vg',
    '.phy',
    '.rson',
    '.vvd',
    '.vtx',
    '.qc',
    '.qci',
    '.smd',
    '.dmx',
    '.cast',
    '.rmax',
    '.obj',
    '.stl',
    '.dds',
    '.raw',
    '.raw_hdr',
    '.vtf',
    '.vmt',
    '.png',
    '.tga',
    '.jpg',
    '.jpeg',
    '.bmp',
    '.json',
    '.csv',
    '.msw',
    '.uber',
    '.rpreview',
    '.ruip',
    '.rpak',
    '.starpak',
    '.mbnk',
    '.mstr',
    '.vpk',
    '.txan',
    '.wav',
    '.ogg',
    '.pcf',
    '.map',
    '.rmap',
    '.bsp',
    '.ent',
    '.rscm',
    '.rattrs',
    '.rscwb',
    '.rscbr',
    '.rswct',
}


def _now():
    return datetime.datetime.now(datetime.timezone.utc).isoformat()


def active_project_path():
    value = _ACTIVE_PROJECT.get() or os.environ.get('RESOURCE_UNIVERSAL_PROJECT')
    return _canonical(value) if value else None


@contextmanager
def project_context(path):
    """Share the selected project with existing modules and their child jobs."""
    path = _canonical(path) if path is not None else active_project_path()
    previous = os.environ.get('RESOURCE_UNIVERSAL_PROJECT')
    token = _ACTIVE_PROJECT.set(path)
    if path is not None:
        os.environ['RESOURCE_UNIVERSAL_PROJECT'] = str(path)
    try:
        yield path
    finally:
        _ACTIVE_PROJECT.reset(token)
        if previous is None:
            os.environ.pop('RESOURCE_UNIVERSAL_PROJECT', None)
        else:
            os.environ['RESOURCE_UNIVERSAL_PROJECT'] = previous


def cache_path(namespace, *, fallback=None):
    if not isinstance(namespace, str) or not re.fullmatch('[a-z][a-z0-9_-]{0,47}', namespace):
        raise ValueError('Invalid project cache namespace')
    project = active_project_path()
    if project is not None:
        return project.with_name(project.name + '.cache') / namespace
    return Path(fallback).expanduser().resolve() if fallback is not None else None


def _process_identity(pid):
    """PID plus kernel creation identity, without trusting PID reuse."""
    if os.name == 'nt':
        import ctypes
        from ctypes import wintypes

        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        kernel.OpenProcess.restype = wintypes.HANDLE
        kernel.CloseHandle.argtypes = [wintypes.HANDLE]
        kernel.GetProcessTimes.argtypes = [wintypes.HANDLE, *([ctypes.POINTER(wintypes.FILETIME)] * 4)]
        handle = kernel.OpenProcess(0x1000, False, pid)
        if not handle:
            return 'missing' if ctypes.get_last_error() in (6, 87, 1168) else None
        try:
            creation, exit_time, kernel_time, user_time = (wintypes.FILETIME() for _ in range(4))
            if not kernel.GetProcessTimes(handle, creation, exit_time, kernel_time, user_time):
                return None
            if exit_time.dwLowDateTime or exit_time.dwHighDateTime:
                return 'missing'
            return str((creation.dwHighDateTime << 32) | creation.dwLowDateTime)
        finally:
            kernel.CloseHandle(handle)
    try:
        # proc start ticks disambiguate a reused PID where procfs is available.
        raw = Path('/proc') / str(pid) / 'stat'
        if raw.exists():
            return raw.read_text().rsplit(')', 1)[1].split()[19]
        os.kill(pid, 0)
        return 'alive'
    except ProcessLookupError:
        return 'missing'
    except OSError:
        return None


def _canonical(raw):
    if not isinstance(raw, (str, Path)) or not str(raw) or '\0' in str(raw) or len(str(raw)) > 32768:
        raise ValueError('Invalid project artifact path')
    path = Path(raw).expanduser().absolute()
    try:
        entry = os.lstat(path)  # 1 question to the disk for both kinds of link
    except OSError:
        entry = None
    if entry and (stat.S_ISLNK(entry.st_mode) or getattr(entry, 'st_reparse_tag', 0) == stat.IO_REPARSE_TAG_MOUNT_POINT):
        raise ValueError('Project artifacts must not be symbolic links or junctions')
    return path.resolve()


def _path_id(path):
    return hashlib.sha256(os.path.normcase(str(path)).encode('utf-8')).hexdigest()[:24]


def _identity(path):
    s = path.stat()
    if not stat.S_ISREG(s.st_mode):
        raise ValueError('Artifact is not a regular file: ' + str(path))
    return (s.st_dev, s.st_ino, s.st_size, s.st_mtime_ns, s.st_ctime_ns)


def _fingerprint(path):
    before = _identity(path)
    with path.open('rb') as source:
        digest = hashlib.file_digest(source, 'sha256').hexdigest()
    if _identity(path) != before:
        raise ValueError('Artifact changed while hashing: ' + str(path))
    return digest, before[2], list(before)


def _json(path):
    if path.stat().st_size > _ram_bytes():
        return None
    try:
        value = json.loads(path.read_text(encoding='utf-8-sig'))
        return value if isinstance(value, dict) else None
    except (ValueError, UnicodeError):
        return None


def classify(path):
    """Recognize asset containers, not just executable or arbitrary JSON names."""
    suffix = path.suffix.lower()
    if suffix == '.raw' and path.stat().st_size == 32**3 * 3:
        return 'color-correction-lut'
    if suffix == '.raw_hdr' and path.stat().st_size == 4 + 33**3 * 4:
        return 'color-correction-lut-hdr'
    with path.open('rb') as stream:
        head = stream.read(256)
    if suffix == '.rmap':
        # Native writer places these two keys first; avoid decoding a large
        # terrain merely to route it. The editor performs full validation.
        if re.match(rb'\s*\{\s*"schema"\s*:\s*"resource-map-project-v1"\s*,\s*"target"\s*:\s*"apex-s3"\s*[,}]', head):
            return 'map-project'
        value = _json(path)
        return (
            'map-project'
            if value and value.get('schema') == 'resource-map-project-v1' and value.get('target') == 'apex-s3'
            else 'file'
        )
    if suffix == '.map':
        return 'map-source'
    if suffix == '.bsp' and head[:4] == b'rBSP' and len(head) >= 8:
        # Versions from the format profiles: the TF|2 source map, and every header version the Season 3
        # loader accepts.
        from tfc_container import SOURCE_FORMAT, TARGET_FORMAT

        version = int.from_bytes(head[4:8], 'little')
        if version == SOURCE_FORMAT['version']:
            return 'source-compiled-map'
        if version in TARGET_FORMAT['header']['accepted_versions']:
            return 'compiled-map'
    if suffix == '.rscm' and head[:8] == b'RSCMIR1\0':
        return 'source-map-collision'
    if suffix == '.rswct' and head[:8] == b'RSWCT01\0':
        return 'map-collision-components'
    if suffix == '.rattrs' and head[:8] == b'RSERATTR':
        return 'source-map-render-attributes'
    if suffix == '.rscwb' and head[:8] == b'RSCWBP1\0':
        return 'map-collision-packet'
    if suffix == '.rscbr' and head[:8] == b'RSCBR01\0':
        return 'map-brush-components'
    if suffix == '.json':
        schema = re.match(rb'\s*\{\s*"schema"\s*:\s*"([^"]+)"', head)
        if schema:
            kind = {
                b'resource-map-source-inventory-v1': 'map-source-inventory',
                b'resource-source-map-test-profile-v1': 'source-map-profile',
                b'resource-map-color-correction-assets-v1': 'map-color-correction-assets',
                b'resource-color-correction-conversion-v1': 'color-correction-conversion',
                b'resource-color-correction-profile-v1': 'color-correction-profile',
                b'resource-map-source-color-correction-v1': 'map-color-correction-control',
                b'resource-explorer-export-v1': 'source-export-receipt',
                b'resource-port-export-v1': 'source-export-receipt',
                b'resource-port-source-evidence-v1': 'source-export-evidence',
                b'resource-map-asset-isolation-v1': 'asset-isolation-receipt',
                b'resource-map-workflow-stage-v1': 'map-workflow-receipt',
                b'resource-map-material-bindings-v1': 'map-material-bindings',
                b'resource-map-model-handoff-v1': 'map-model-handoff',
                b'resource-map-model-bindings-v1': 'map-model-bindings',
                b'resource-map-source-entity-inventory-v1': 'map-entity-inventory',
                b'resource-map-entity-bindings-v1': 'map-entity-bindings',
                b'resource-source-render-bindings-v1': 'source-map-render-bindings',
                b'resource-static-prop-serialization-v1': 'static-prop-serialization',
                b'resource-pcf-interchange-v1': 'particle-interchange',
                b'resource-efct-pack-v1': 'compiled-effects',
                b'resource-shader-design-v1': 'shader-design',
            }.get(schema[1])
            if kind:
                return kind
        value = _json(path)
        if value:
            if value.get('schema') == 'resource-atlas-v1':
                return 'atlas'
            if (
                isinstance(value.get('files'), list)
                and 'assetsDir' in value
                and all(
                    isinstance(row, dict) and isinstance(row.get('_type'), str) and isinstance(row.get('_path'), str)
                    for row in value['files']
                )
            ):
                return 'build-manifest'
            if isinstance(value.get('layers'), list) and ('width' in value or 'canvas' in value):
                return 'rui-project'
            if value.get('project_format') == 'classic-rui-v39' and isinstance(value.get('sections'), dict):
                return 'native-rui-project'
            if 'shaderSet' in value or 'shaderType' in value or '$textures' in value:
                return 'material'
            if value.get('_type') == 'uimg' or (
                isinstance(value.get('atlas'), str) and isinstance(value.get('images'), list)
            ):
                return 'ui-image'
            if 'texture' in value and ('frames' in value or 'sequences' in value):
                return 'texture-animation'
        return 'metadata'
    if suffix in ('.rmdl', '.rrig', '.mdl') and head[:4] == b'IDST':
        return {'.rmdl': 'model', '.rrig': 'rig', '.mdl': 'source-model'}[suffix]
    if suffix == '.rseq' and len(head) >= 208:
        return 'sequence'
    if suffix == '.dds' and head[:4] == b'DDS ':
        return 'texture'
    if suffix == '.vtf' and head[:4] == b'VTF\0':
        return 'source-texture'
    if suffix == '.msw' and head[:4] == b'MSW\x03':
        return 'shader'
    if suffix == '.rpak' and head[:4] == b'RPak':
        return 'package'
    if suffix == '.starpak' and head[:4] == b'SRPk':
        return 'stream'
    if suffix == '.vpk' and head[:4] == bytes.fromhex('3412aa55'):
        return 'source-package'
    if suffix == '.ruip':
        return 'native-rui-project'
    if suffix == '.pcf' and re.match(rb'<!-- dmx encoding binary \d+ format pcf \d+ -->', head):
        return 'source-particles'
    return {
        '.qc': 'qc',
        '.qci': 'qc-include',
        '.smd': 'smd',
        '.dmx': 'dmx',
        '.uber': 'material-buffer',
        '.vmt': 'source-material',
        '.rpreview': 'preview-settings',
        '.png': 'image',
        '.tga': 'image',
        '.jpg': 'image',
        '.jpeg': 'image',
        '.bmp': 'image',
        '.csv': 'datatable',
        '.rson': 'relationships',
        '.vg': 'geometry',
        '.phy': 'physics',
        '.txan': 'texture-animation',
        '.mbnk': 'sound-bank',
        '.wav': 'audio',
        '.ogg': 'audio',
        '.rmax': 'model-interchange',
        '.cast': 'model-interchange',
        '.obj': 'mesh',
        '.stl': 'mesh',
        '.rseq_extn': 'sequence-data',
        '.mstr': 'sound-stream',
    }.get(suffix, 'file')


def _binding_table():
    def bind(tool, page, field, action):
        return dict(tool=tool, page=page, field=field, action=action)

    common = {
        # ReBuild is page 14 (MapEditorPage) in resource_universal.exe.
        'map-project': [bind('map-editor', 14, 'source', 'open')],
        'map-source': [bind('map-editor', 14, 'source', 'open')],
        'source-compiled-map': [
            bind('maps', -2, 'input', 'inspect'),
            bind('maps', -2, 'input', 'recover'),
            bind('maps', -2, 'input', 'resolve'),
        ],
        'source-model': [bind('porting', 0, 'inputs', 'port'), bind('models', 2, 'source', 'convert')],
        'model': [
            bind('models', 2, 'source', 'convert'),
            bind('porting', 0, 'inputs', 'port'),
            bind('retriever', -1, 'packages', 'open'),
        ],
        'rig': [bind('models', 2, 'source', 'convert'), bind('retriever', -1, 'packages', 'open')],
        'sequence': [bind('models', 2, 'source', 'convert')],
        'qc': [bind('studio', 1, 'input', 'compile')],
        'material': [bind('materials', 5, 'source', 'convert'), bind('porting', 0, 'inputs', 'port')],
        'source-material': [bind('porting', 0, 'inputs', 'port')],
        'source-particles': [bind('particles', -2, 'input', 'inspect')],
        'particle-interchange': [bind('particles', -2, 'manifest', 'convert')],
        'compiled-effects': [bind('particles', -2, 'manifest', 'pack')],
        # ShadersPage 4 = ReShader shader designer, MaterialsPage 5 = ReDesign material designer.
        'shader-design': [bind('shader-design', 4, 'source', 'compose')],
        'shader': [bind('shaders', 4, 'shader', 'convert'), bind('material-buffer', 6, 'shader', 'inspect')],
        'material-buffer': [bind('material-buffer', 6, 'buffer', 'inspect')],
        'texture': [
            bind('atlas', 10, 'input', 'add'),
            bind('porting', 0, 'inputs', 'port'),
            bind('retriever', -1, 'packages', 'open'),
        ],
        'source-texture': [
            bind('atlas', 10, 'input', 'add'),
            bind('porting', 0, 'inputs', 'port'),
            bind('retriever', -1, 'packages', 'open'),
        ],
        'image': [bind('atlas', 10, 'input', 'add')],
        'build-manifest': [bind('packing', 7, 'manifest', 'open')],
        'rui-project': [bind('rui-project', 8, 'input', 'open')],
        'native-rui-project': [bind('rui', 3, 'path', 'recompile')],
        'package': [bind('retriever', -1, 'packages', 'open'), bind('rui', 3, 'path', 'decompile')],
        'source-package': [bind('retriever', -1, 'packages', 'open')],
        'sound-bank': [bind('retriever', -1, 'packages', 'open')],
        'audio': [bind('retriever', -1, 'packages', 'open')],
        'preview-settings': [bind('retriever', -1, 'packages', 'open')],
    }
    return common


_BINDINGS = _binding_table()


def bindings_for(kind):
    # Rows are independently editable even when a batch shares one kind.
    return [binding.copy() for binding in _BINDINGS.get(kind, ())]


def _validate(project):
    if (
        not isinstance(project, dict)
        or project.get('schema') != SCHEMA
        or not isinstance(project.get('artifacts'), list)
        or not isinstance(project.get('jobs'), list)
    ):
        raise ValueError('Invalid ReSource project graph')
    artifacts = {}
    jobs = {}
    for row in project['artifacts']:
        if not isinstance(row, dict) or not isinstance(row.get('id'), str) or row['id'] in artifacts:
            raise ValueError('Duplicate or invalid project artifact')
        if (
            not isinstance(row.get('path'), str)
            or not isinstance(row.get('inputs', []), list)
            or any(not isinstance(key, str) for key in row.get('inputs', []))
        ):
            raise ValueError('Invalid project artifact path or edges')
        stored = Path(row['path'])
        if not stored.is_absolute() or '..' in stored.parts or _path_id(stored) != row['id']:
            raise ValueError('Project artifact identity differs from its path')
        artifacts[row['id']] = row
    for row in project['jobs']:
        if not isinstance(row, dict) or not isinstance(row.get('id'), str) or row['id'] in jobs:
            raise ValueError('Duplicate or invalid project job')
        if (
            row.get('status') not in ('running', 'passed', 'failed')
            or not isinstance(row.get('inputs', []), list)
            or not isinstance(row.get('outputs', []), list)
            or not isinstance(row.get('inputSnapshots', {}), dict)
        ):
            raise ValueError('Invalid project job state or edges')
        jobs[row['id']] = row
    visited = set()
    active = set()

    def visit(root):
        # Iterative DFS: depth comes from the graph itself; cycles are refused.
        if root in visited:
            return
        if root not in artifacts:
            raise ValueError('Missing artifact dependency')
        active.add(root)
        stack = [(root, iter(artifacts[root].get('inputs', [])))]
        while stack:
            key, parents = stack[-1]
            parent = next(parents, visit)
            if parent is visit:
                stack.pop()
                active.remove(key)
                visited.add(key)
                continue
            if parent in active:
                raise ValueError('Cyclic artifact dependency graph')
            if parent in visited:
                continue
            if parent not in artifacts:
                raise ValueError('Missing artifact dependency')
            active.add(parent)
            stack.append((parent, iter(artifacts[parent].get('inputs', []))))

    for key in artifacts:
        visit(key)
    for row in project['artifacts']:
        if row.get('producer') is not None and row['producer'] not in jobs:
            raise ValueError('Missing producer job')
    return project


def _expand_document(project):
    """Expand a legacy whole-document graph (inputJob factoring) and validate it."""
    jobs = (
        {row.get('id'): row for row in project.get('jobs', []) if isinstance(row, dict)}
        if isinstance(project, dict)
        else {}
    )
    for row in project.get('artifacts', []) if isinstance(project, dict) else ():
        if not isinstance(row, dict) or 'inputJob' not in row:
            continue
        owner = row['inputJob']
        job = jobs.get(owner)
        if (
            owner != row.get('producer')
            or job is None
            or not isinstance(row.get('inputs'), list)
            or not isinstance(job.get('inputs'), list)
        ):
            raise ValueError('Invalid generated artifact input reference')
        row['inputs'] = [key for key in job['inputs'] if key != row.get('id')] + row['inputs']
        del row['inputJob']
    return _validate(project)


# ---- incremental store --------------------------------------------------
# The project path keeps its identity but holds a small stable manifest; the
# graph lives in an SQLite (WAL) database beside it. Operations touch only the
# records they change inside one short transaction (universal_project_store).


def _document_meta(document):
    return {k: v for k, v in document.items() if k not in ('artifacts', 'jobs')}


def _store_files(path):
    pattern = re.compile(re.escape(path.name) + r'\.[0-9a-f]{32}\.(?:sqlite(?:-wal|-shm|-journal)?|tmp)')
    try:
        entries = list(os.scandir(path.parent))
    except OSError:
        return []
    return [Path(entry.path) for entry in entries if pattern.fullmatch(entry.name)]


def _cleanup_store_files(path, keep):
    """Under the project lock: remove crashed temporaries and retired databases."""
    for candidate in _store_files(path):
        if keep is not None and candidate.name.startswith(keep.name):
            continue
        try:
            candidate.unlink()
        except OSError:
            pass


def _backup_legacy(path):
    import shutil

    backup = path.with_name(path.name + '.v1-backup')
    if backup.exists():
        backup = path.with_name(path.name + '.v1-backup-' + uuid.uuid4().hex[:12])
    try:
        os.link(path, backup)
    except OSError:
        shutil.copy2(path, backup)
    return backup


def _write_store(path, document, *, backup):
    """Caller holds _locked(path). Build a fresh database, then publish the manifest."""
    database = path.with_name(path.name + '.' + uuid.uuid4().hex + '.sqlite')
    try:
        con = store.create_database(database, {})
        try:
            store.import_document(con, document, _document_meta(document))
        finally:
            con.close()
        if backup and path.is_file():
            _backup_legacy(path)
        manifest = dict(
            schema=store.MANIFEST_SCHEMA,
            graph=SCHEMA,
            name=document.get('name'),
            createdUtc=document.get('createdUtc'),
            database=database.name,
        )
        # The game it is made for; changed only when the user says so (foundation/target_game.hpp).
        if game := _game_of(path) or document.get('game') or (target_games.current().game or {}).get('id'):
            manifest['game'] = game
        store.write_atomic(path, (json.dumps(manifest, indent=1, ensure_ascii=True) + '\n').encode())
    except BaseException:
        store.remove_database(database)
        raise
    _cleanup_store_files(path, database)
    return database


def _game_of(path):
    try:
        kind, value = store.read_manifest(path, _ram_bytes)
    except (OSError, ValueError):
        return None
    return value.get('game') if kind else None


def _resolve(path, *, create, name=None):
    """Project manifest -> database. Legacy documents are migrated exactly once."""
    path = _canonical(path)
    kind, value = store.read_manifest(path, _ram_bytes)
    if kind == 'manifest':
        database = path.with_name(value['database'])
        if not database.is_file():
            raise ValueError('Project store database is missing: ' + str(database))
        return path, database
    if kind is None and not create:
        raise FileNotFoundError('Project does not exist: ' + str(path))
    with _locked(path) as path:
        kind, value = store.read_manifest(path, _ram_bytes)
        if kind == 'manifest':
            return path, path.with_name(value['database'])
        if kind is None:
            document = dict(
                schema=SCHEMA,
                name=str(name or path.stem)[:256],
                createdUtc=_now(),
                updatedUtc=_now(),
                artifacts=[],
                jobs=[],
            )
        else:
            document = _expand_document(value)
        return path, _write_store(path, document, backup=kind == 'legacy')


@contextmanager
def _graph(path, *, write, create=False, name=None):
    path, database = _resolve(path, create=create, name=name)
    with store.session(database, write=write) as view:
        view.path = path
        view.database = database
        view.name = view.meta('name')
        yield view
        if write:
            _settle(view)
            view.set_meta('updatedUtc', _now())


@contextmanager
def query(path):
    """Lock-free, read-only snapshot of a project graph (indexed lookups)."""
    with _graph(path, write=False) as view:
        yield view


@contextmanager
def update(path):
    """Short write transaction; changed records are validated and propagated."""
    with _graph(path, write=True) as view:
        yield view


def revision(path):
    """Changes whenever any tool commits to this project."""
    with _graph(path, write=False) as view:
        return (str(view.database), view.meta('storeRevision', 0))


def job_input_paths(path, job_id):
    with _graph(path, write=False) as view:
        job = view.job(job_id)
        if job is None:
            raise ValueError('Unknown project job')
        rows = view.artifacts(job['inputs'])
        return [Path(rows[key]['path']) for key in job['inputs'] if key in rows]


def _delta(view):
    artifacts, jobs = view.loaded()
    return dict(schema=SCHEMA, name=view.name, partial=True, artifacts=artifacts, jobs=jobs)


def _check(view, changed, jobs, edges, edge_jobs):
    for row in view.jobs_by_id(jobs).values():
        if (
            row.get('status') not in ('running', 'passed', 'failed')
            or not isinstance(row.get('inputs', []), list)
            or any(not isinstance(key, str) for key in row.get('inputs', []))
            or not isinstance(row.get('outputs', []), list)
            or not isinstance(row.get('inputSnapshots', {}), dict)
        ):
            raise ValueError('Invalid project job state or edges')
    rows = view.artifacts(changed)
    parents = set()
    for row in rows.values():
        if (
            not isinstance(row.get('path'), str)
            or not isinstance(row.get('inputs', []), list)
            or any(not isinstance(key, str) for key in row.get('inputs', []))
        ):
            raise ValueError('Invalid project artifact path or edges')
        stored = Path(row['path'])
        if not stored.is_absolute() or '..' in stored.parts or _path_id(stored) != row['id']:
            raise ValueError('Project artifact identity differs from its path')
        if row.get('producer') is not None and view.job(row['producer']) is None:
            raise ValueError('Missing producer job')
        parents.update(row.get('inputs', []))
    if parents - set(view.artifacts(parents)):
        raise ValueError('Missing artifact dependency')
    # A new cycle must pass through a changed edge, so only the changed rows
    # and their descendants can hold one: topologically sort that region.
    seeds = set(edges) | (set(view.produced_by(edge_jobs)) if edge_jobs else set())
    if not seeds:
        return
    region = set(seeds)
    frontier = list(seeds)
    while frontier:
        frontier = [key for key in view.children(frontier) if key not in region]
        region.update(frontier)
    rows = view.artifacts(region)
    indegree = dict.fromkeys(rows, 0)
    children = {}
    shared = {}
    for key, row in rows.items():
        owner, own = view.pack(row)
        if owner is not None:
            if owner not in shared:
                shared[owner] = [p for p in view.job(owner)['inputs'] if p in rows]
            linked = [p for p in shared[owner] if p != key] + [p for p in own if p in rows]
        else:
            linked = [p for p in own if p in rows]
        for parent in set(linked):
            indegree[key] += 1
            children.setdefault(parent, []).append(key)
    ready = [key for key, count in indegree.items() if count == 0]
    seen = 0
    while ready:
        key = ready.pop()
        seen += 1
        for child in children.get(key, ()):
            indegree[child] -= 1
            if indegree[child] == 0:
                ready.append(child)
    if seen != len(rows):
        raise ValueError('Cyclic artifact dependency graph')


def _settle(view):
    """Flush, validate and propagate exactly the records this transaction changed."""
    changed, jobs, edges, edge_jobs = view.flush()
    _check(view, changed, jobs, edges, edge_jobs)
    _propagate(view, changed, jobs)
    view.flush()


def load_project(path):
    """Materialize the complete graph (explicit whole-project readers only)."""
    with _graph(path, write=False) as view:
        meta = {k: v for k, v in view.all_meta().items() if k != 'storeRevision'}
        jobs = json.loads('[' + ','.join(view.iter_documents('jobs')) + ']')
        artifacts = json.loads('[' + ','.join(view.iter_documents('artifacts')) + ']')
    by_id = {row['id']: row for row in jobs}
    for row in artifacts:
        if 'inputJob' not in row:
            continue
        owner = row.pop('inputJob')
        row['inputs'] = [key for key in by_id[owner]['inputs'] if key != row['id']] + row['inputs']
    return dict(meta, artifacts=artifacts, jobs=jobs)


def read_project(path):
    """Read-only whole graph for viewers: store projects are materialized from
    their database, legacy documents are expanded in memory and never migrated."""
    path = _canonical(path)
    kind, value = store.read_manifest(path, _ram_bytes)
    if kind is None:
        raise FileNotFoundError('Project does not exist: ' + str(path))
    if kind == 'legacy':
        if not isinstance(value, dict) or value.get('schema') != SCHEMA:
            raise ValueError('Choose a ReSource project graph')
        return _expand_document(value)
    return load_project(path)


def resolve_export_receipts(roots=(), limit=128):
    """Resolve producer-owned exports from the selected project's existing graph.

    Legacy jobs retain declared output destinations even when old observation
    skipped metadata. Read only the exporter's exact receipt routes there;
    never crawl source directories or infer native provider identities.
    """
    if not 1 <= limit <= 128:
        raise ValueError('Export receipt budget must be1..128')
    selected = active_project_path()
    if selected is None or not selected.is_file():
        return []
    candidates = []
    with _graph(selected, write=False) as view:
        pending = [_path_id(_canonical(p)) for p in roots]
        ancestors = set()
        producers = set()
        while pending:
            rows = view.artifacts(key for key in dict.fromkeys(pending) if key not in ancestors)
            pending = []
            for key, row in rows.items():
                ancestors.add(key)
                pending.extend(row.get('inputs', []))
                producer = view.job(row.get('producer'))
                if producer:
                    producers.add(producer['id'])
                    pending.extend(producer.get('inputs', []))
        receipts = view.artifacts(view.ids_where(kind='source-export-receipt', status='ready'))
        for row in receipts.values():
            producer = view.job(row.get('producer'))
            if producer is None or producer.get('status') == 'passed':
                candidates.append(
                    (
                        0 if row['id'] in ancestors or row.get('producer') in producers else 1,
                        Path(row['path']),
                        row.get('sha256'),
                    )
                )
        for job in view.jobs(module='retriever', action='export', status='passed'):
            priority = 0 if job['id'] in producers or ancestors.intersection(job.get('inputs', [])) else 1
            for raw in job.get('declaredOutputs', []):
                root = Path(raw)
                for path in (
                    [root]
                    if root.is_file()
                    else [root / 'resource-export.json', root / '.port-reports/exported-assets.json']
                ):
                    candidates.append((priority, path, None))
    result = []
    seen = set()
    total = 0
    selected_priority = None
    for priority, raw, expected in sorted(candidates, key=lambda row: (row[0], str(row[1]))):
        if selected_priority == 0 and priority > 0:
            break
        try:
            path = _canonical(raw)
            if str(path) in seen or not path.is_file():
                continue
            seen.add(str(path))
            size = path.stat().st_size
            if total + size > _ram_bytes():
                continue
            data = path.read_bytes()
            if expected and hashlib.sha256(data).hexdigest() != expected:
                continue
            document = json.loads(data.decode('utf-8-sig'))
            if (
                not isinstance(document, dict)
                or document.get('schema') not in ('resource-explorer-export-v1', 'resource-port-export-v1')
                or document.get('passed') is False
                or not isinstance(document.get('assets'), list)
            ):
                continue
            if not any(row.get('type') == 'txtr' for row in document['assets'] if isinstance(row, dict)):
                continue
            result.append(str(path))
            total += size
            selected_priority = priority
            if len(result) >= limit:
                break
        except (OSError, ValueError, UnicodeError):
            continue
    return result


@contextmanager
def _locked(path):
    """OS-held one-byte lock; crashes release it without a stale lock owner."""
    path = _canonical(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    lock = path.with_name(path.name + '.lock')
    if lock.is_symlink() or lock.is_junction():
        raise ValueError('Invalid project lock')
    with lock.open('a+b') as stream:
        deadline = time.monotonic() + 60
        while True:
            try:
                stream.seek(0)
                if os.name == 'nt':
                    import msvcrt

                    msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
                else:
                    import fcntl

                    fcntl.flock(stream.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except OSError:
                if time.monotonic() >= deadline:
                    raise ValueError('Project is busy in another tool')
                time.sleep(0.025)
        try:
            yield path
        finally:
            stream.seek(0)
            if os.name == 'nt':
                msvcrt.locking(stream.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                fcntl.flock(stream.fileno(), fcntl.LOCK_UN)


def _save(path, project):
    """Replace the whole graph from a complete document (caller holds _locked)."""
    project['updatedUtc'] = _now()
    _validate(project)
    _write_store(_canonical(path), project, backup=False)


def initialize(path, name='ReSource project'):
    with _locked(path) as path:
        if path.exists():
            raise FileExistsError('Project already exists: ' + str(path))
        project = dict(schema=SCHEMA, name=str(name)[:256], createdUtc=_now(), updatedUtc=_now(), artifacts=[], jobs=[])
        _write_store(path, project, backup=False)
    return project


def _checked_route(raw):
    if (
        not isinstance(raw, str)
        or not raw
        or ':' in raw
        or raw.startswith('/')
        or any(part in ('', '.', '..') for part in raw.split('/'))
    ):
        raise ValueError('Unsafe project companion route')


def _bounded_member(root, raw):
    raw = raw.replace('\\', '/') if isinstance(raw, str) else raw
    _checked_route(raw)
    result = _canonical(root.joinpath(*raw.split('/')))
    if not result.is_relative_to(root):
        raise ValueError('Project companion leaves its declared root')
    return result


def _related(path, kind=None):
    """Exact declared companions only; never infer texture/rig GUID meanings."""
    if kind is None:
        kind = classify(path)
    related = []
    if kind == 'model':
        related.extend(
            p for p in (path.with_suffix('.vg'), path.with_suffix('.phy'), path.with_suffix('.rson')) if p.is_file()
        )
    elif kind == 'rig':
        if path.with_suffix('.rson').is_file():
            related.append(path.with_suffix('.rson'))
    elif kind == 'sequence':
        if path.with_suffix('.rseq_extn').is_file():
            related.append(path.with_suffix('.rseq_extn'))
    elif kind == 'material':
        sibling = path.with_suffix('.uber')
        if sibling.is_file():
            related.append(sibling)
    elif kind in ('texture', 'datatable'):
        sibling = path.with_suffix('.json')
        if sibling.is_file():
            related.append(sibling)
    elif kind == 'ui-image':
        data = _json(path)
        if not data or not isinstance(data.get('atlas'), str):
            raise ValueError('UI image metadata changed while reading its atlas reference')
        # The uimg namespace itself identifies the export asset root. Resolve
        # only its declared engine-relative texture route, never a GUID guess.
        namespace = next((parent for parent in path.parents if parent.name.casefold() == 'ui_image'), None)
        atlas = data['atlas'].replace('\\', '/')
        if namespace is not None and not atlas.lower().startswith('0x'):
            texture = _bounded_member(namespace.parent, atlas).with_suffix('.dds')
            if not texture.is_file():
                raise FileNotFoundError('Missing UI atlas texture: ' + str(texture))
            related.append(texture)
    elif kind == 'native-rui-project':
        data = _json(path)
        if not data or not isinstance(data.get('sections'), dict):
            raise ValueError('Native RUI project changed while reading its section references')
        for section in data.get('sections', {}).values():
            if not isinstance(section, dict) or not isinstance(section.get('file'), str):
                raise ValueError('Invalid native RUI section reference')
            child = _bounded_member(path.parent, section['file'])
            if not child.is_file():
                raise FileNotFoundError(child)
            related.append(child)
    elif kind == 'build-manifest':
        data = _json(path)
        if not data or not isinstance(data.get('files'), list) or not isinstance(data.get('assetsDir'), str):
            raise ValueError('Build manifest changed while reading its asset references')
        raw_root = Path(data['assetsDir'])
        root = _canonical(raw_root if raw_root.is_absolute() else path.parent / raw_root)
        suffixes = {
            'mdl_': '.rmdl',
            'arig': '.rrig',
            'aseq': '.rseq',
            'matl': '.json',
            'txtr': '.dds',
            'shds': '.msw',
            'shdr': '.msw',
            'stgs': '.json',
            'stlt': '.json',
            'dtbl': '.csv',
            'uimg': '.json',
            'txan': '.txan',
            'ui': '.ruip',
            'txls': '.json',
            'mt4a': '.json',
            'rlcd': '.json',
            'Ptch': '.json',
            'anir': '.anir',
        }
        # A manifest names thousands of files in few folders: each folder is resolved once.
        folders = {}
        for entry in data['files']:
            route = entry['_path'].replace('\\', '/') if isinstance(entry['_path'], str) else entry['_path']
            _checked_route(route)
            folder, _, name = route.rpartition('/')
            if folder not in folders:
                folders[folder] = _bounded_member(root, folder) if folder else root
            child = (folders[folder] / name).with_suffix(suffixes.get(entry['_type'], Path(name).suffix))
            try:
                found = child.lstat()
            except (FileNotFoundError, NotADirectoryError):
                found = None
            if found is not None and stat.S_ISLNK(found.st_mode):
                raise ValueError('Project artifacts must not be symbolic links or junctions')
            if found is None or not stat.S_ISREG(found.st_mode):
                raise FileNotFoundError('Missing manifest asset: ' + str(child))
            related.append(child)
    return related


def _ui_image_references(path, data):
    namespace = next((parent for parent in path.parents if parent.name.casefold() == 'ui_image'), None)
    atlas = data.get('atlas')
    if namespace is None or not isinstance(atlas, str) or atlas.lower().startswith('0x'):
        return
    target = _bounded_member(namespace.parent, atlas.replace('\\', '/')).with_suffix('.dds')
    yield data, 'atlas', target, namespace.parent, bool(Path(atlas).suffix)


def _rui_section_references(path, data):
    for section in (data.get('sections') or {}).values():
        if isinstance(section, dict) and isinstance(section.get('file'), str):
            yield section, 'file', _bounded_member(path.parent, section['file']), path.parent, True


# Files that name other files by a path that can point somewhere else. The other companions
# _related() finds share a file name, or are part of what a build manifest packs under that name.
REFERENCES = {'ui-image': _ui_image_references, 'native-rui-project': _rui_section_references}


def relink(path, artifact_id, old, new):
    """Make a source file name another file of the same kind, and record what it reads now."""
    with query(path) as view:
        row = view.artifact(artifact_id)
    if row is None:
        raise ValueError('Unknown project artifact')
    file, old, new = _canonical(row['path']), _canonical(old), _canonical(new)
    kind = classify(file)
    if kind not in REFERENCES:
        raise ValueError(file.name + ' does not name other files that can be changed')
    if row.get('producer'):
        raise ValueError(file.name + ' is written by a tool. Change the inputs of that tool instead')
    if not new.is_file():
        raise FileNotFoundError(new)
    if new.suffix.casefold() != old.suffix.casefold() or (old.is_file() and classify(new) != classify(old)):
        raise ValueError(new.name + ' is not the same kind of file as ' + old.name)
    raw = file.read_bytes()
    text = raw.decode('utf-8-sig')
    data = json.loads(text)
    changed = 0
    for holder, key, target, root, suffix in list(REFERENCES[kind](file, data)):
        if target != old:
            continue
        if not new.is_relative_to(root):
            raise ValueError(new.name + ' must be inside ' + str(root) + ' so that ' + file.name + ' can name it')
        value = new.relative_to(root)
        value = (value if suffix else value.with_suffix('')).as_posix()
        # Replace only this text, so the rest of the file keeps its layout.
        pattern = re.escape(json.dumps(key)) + r'(\s*:\s*)"(?:[^"\\]|\\.)*"'
        before = holder[key]

        def swap(match, key=key, value=value, before=before):
            if json.loads('{' + match.group(0) + '}')[key] != before:
                return match.group(0)
            return json.dumps(key) + match.group(1) + json.dumps(value, ensure_ascii=False)

        text = re.sub(pattern, swap, text)
        holder[key] = value
        changed += 1
    if not changed:
        raise ValueError(file.name + ' does not name ' + old.name)
    if json.loads(text) != data:
        text = json.dumps(data, indent=2, ensure_ascii=False) + '\n'
    temporary = file.with_name(file.name + '.' + uuid.uuid4().hex + '.tmp')
    try:
        temporary.write_bytes((b'\xef\xbb\xbf' if raw.startswith(b'\xef\xbb\xbf') else b'') + text.encode('utf-8'))
        if file.read_bytes() != raw:
            raise ValueError(file.name + ' changed while it was being edited')
        rut_scratch.replace(temporary, file)
    finally:
        temporary.unlink(missing_ok=True)
    try:
        return import_artifacts(path, [file], released={artifact_id: {_path_id(old)}})
    except Exception:
        file.write_bytes(raw)
        raise


def declared_companions(path):
    """Return only exact existing companions declared by this typed artifact."""
    return _related(_canonical(path))


def ordered_io(function, paths):
    """Bound queued file work. Graph insertion and exceptions stay in input order."""
    from itertools import chain, islice
    from universal_resources import file_threads, staging_workers

    jobs = len(paths) if hasattr(paths, "__len__") else float("inf")
    paths = iter(paths)
    first = list(islice(paths, 32))
    if len(first) < 32:
        yield from map(function, first)
        return
    workers = staging_workers(jobs)
    pending = chain(first, paths)
    if workers < 2:
        yield from map(function, pending)
        return
    with file_threads() as pool:
        while batch := list(islice(pending, workers * 4)):
            yield from pool.map(function, batch)


def _inspect_artifact(path):
    digest, size, identity = _fingerprint(path)
    kind = classify(path)
    companions = _related(path, kind)
    if list(_identity(path)) != identity:
        raise ValueError('Artifact changed while inspecting companions: ' + str(path))
    return digest, size, identity, kind, companions


def _collect(paths, *, outputs=False, checked_outputs=None):
    selected = {}
    queue = []
    scopes = []
    # finish_job has already canonicalized and scope-checked each explicit output.
    roots = paths if outputs and checked_outputs is not None else ordered_io(_canonical, paths)
    for path in dict.fromkeys(roots):
        if path.is_file():
            queue.append(path)
            scopes.append(path)
            continue
        if not path.is_dir():
            raise FileNotFoundError('Artifact does not exist: ' + str(path))
        scopes.append(path)
        if outputs and not any(
            (path / name).is_file()
            for name in (
                'build.json',
                'conversion.json',
                'model-conversion.json',
                'report.json',
                'conversion-report.json',
                'control.json',
                'batch-report.json',
            )
        ):
            raise ValueError('Generated output folder needs a known manifest or receipt: ' + str(path))
        # os.walk is iterative; links/junctions are skipped, so no traversal cycles.
        for base, dirs, files in os.walk(path, followlinks=False):
            base = Path(base)
            dirs[:] = [
                name
                for name in dirs
                if name not in {'.git', '__pycache__', '.cache'}
                and not (base / name).is_symlink()
                and not (base / name).is_junction()
            ]
            for name in files:
                candidate = base / name
                if candidate.suffix.lower() not in ASSET_EXTENSIONS:
                    continue
                resolved = _canonical(candidate)
                if not resolved.is_relative_to(path):
                    raise ValueError('Imported artifact leaves selected root')
                if outputs and classify(resolved) == 'metadata':
                    continue
                queue.append(resolved)
    # Set lookup over the child and its parents: O(depth) per child instead of O(scopes),
    # which was quadratic for whole-map outputs.
    scope_keys = {os.path.normcase(str(root)) for root in scopes}

    def in_scope(child):
        return any(os.path.normcase(str(p)) in scope_keys for p in (child, *child.parents))

    if outputs and checked_outputs is not None:
        # Keep the original depth-first companion ordering. Reuse these exact
        # observations only for the current locked finish_job transaction.
        unique = list(dict.fromkeys(queue))
        checked_outputs.update(zip(unique, ordered_io(_inspect_artifact, unique)))
    while queue:
        path = queue.pop()
        key = _path_id(path)
        if key in selected:
            continue
        selected[key] = path
        info = checked_outputs.get(path) if checked_outputs is not None else None
        for child in (info[-1] if info is not None else _related(path)):
            if not outputs or in_scope(child):
                queue.append(child)
    return list(selected.values())


def _inspected(files):
    """Hash and type files before the write transaction (short lock hold)."""
    return dict(zip(files, ordered_io(_inspect_artifact, files)))


def _upsert(view, paths, *, producer=None, input_ids=(), checked_outputs=None):
    result = []
    edges = []

    def inspect_one(path):
        if checked_outputs is not None and path in checked_outputs:
            return checked_outputs[path]
        return _inspect_artifact(path)

    inspections = map(inspect_one, paths) if checked_outputs is not None else ordered_io(inspect_one, paths)
    view.artifacts(_path_id(p) for p in paths)
    for path, (digest, size, identity, kind, companions) in zip(paths, inspections):
        key = _path_id(path)
        if companions:
            edges.append((key, companions))
        previous = view.artifact(key)
        if previous is None:
            previous = dict(id=key, path=str(path), name=path.name, createdUtc=_now(), producer=None, inputs=[])
            view.add_artifact(previous)
        elif producer is None and previous.get('producer') is not None:
            # Importing/selecting an old generated file cannot certify changed
            # bytes as a successful producer run or discard its upstream edges.
            previous.update(
                observedSha256=digest, observedSize=size, status='ready' if digest == previous['sha256'] else 'stale'
            )
            result.append(key)
            continue
        previous.update(
            kind=kind,
            sha256=digest,
            size=size,
            identity=identity,
            status='ready',
            observedSha256=digest,
            updatedUtc=_now(),
            bindings=bindings_for(kind),
        )
        if producer is not None:
            previous.update(producer=producer, inputs=[p for p in input_ids if p != key])
        result.append(key)
    # Model/manifest/control metadata depends on its exact local payload files.
    # These edges let a changed VG or native RUI section invalidate a handoff.
    view.artifacts(_path_id(related) for _, companions in edges for related in companions)
    for asset_id, companions in edges:
        row = view.artifact(asset_id)
        known = set(row['inputs'])
        for related in companions:
            key = _path_id(related)
            if view.artifact(key) is not None and key != row['id'] and key not in known:
                row['inputs'].append(key)
                known.add(key)
    return result


def _propagate(view, changed, jobs=()):
    """Same status rules as _propagate_document, applied only downstream of
    changed records. Stored graphs are always at this fixed point, so the
    rules (idempotent, monotone toward not-ready) converge to the same result
    a whole-graph pass would give."""
    work = set(changed) | (set(view.produced_by(jobs)) if jobs else set())
    forced = set(changed)

    def ready(key):
        row = view._a.get(key)
        return row is not None and row['status'] == 'ready'

    while work:
        rows = view.artifacts(work)
        producers = view.jobs_by_id({r.get('producer') for r in rows.values() if r.get('producer')})
        packs = {key: view.pack(row) for key, row in rows.items()}
        view.artifacts(
            {k for owner, own in packs.values() for k in own}
            | {k for job in producers.values() for k in job.get('inputs', [])}
        )
        unready = {}
        unmatched = {}
        moved = set()
        for key, row in rows.items():
            owner, own = packs[key]
            status = row['status']
            if status not in ('missing', 'stale'):
                if owner is not None and owner not in unready:
                    unready[owner] = {k for k in view.job(owner)['inputs'] if not ready(k)}
                if (owner is not None and unready[owner] - {key}) or any(not ready(k) for k in own):
                    status = 'stale'
            producer = producers.get(row.get('producer'))
            if producer:
                if producer['status'] != 'passed':
                    status = 'failed' if producer['status'] == 'failed' else 'pending'
                elif status not in ('missing', 'stale'):
                    if producer['id'] not in unmatched:
                        snapshots = producer.get('inputSnapshots', {})
                        unmatched[producer['id']] = {
                            k
                            for k in producer.get('inputs', [])
                            if not ready(k) or view._a[k]['sha256'] != snapshots.get(k)
                        }
                    if unmatched[producer['id']] - {key}:
                        status = 'stale'
            if status != row['status']:
                row['status'] = status
                moved.add(key)
        moved |= forced & set(rows)
        forced = set()
        work = set(view.children(moved)) if moved else set()


def import_artifacts(path, paths, producer=None, input_ids=(), released=None):
    # released: {asset id: ids it no longer names}; one it still names is added back below.
    files = _collect(paths)
    checked = _inspected(files)
    with _graph(path, write=True, create=True) as view:
        if producer is not None and view.job(producer) is None:
            raise ValueError('Unknown producer job')
        for key, gone in (released or {}).items():
            row = view.artifact(key)
            row['inputs'] = [x for x in row['inputs'] if x not in gone]
        _upsert(view, files, producer=producer, input_ids=input_ids, checked_outputs=checked)
    return _delta(view)


def start_job(path, module, action, argv, input_paths=(), output_paths=()):
    if (
        not isinstance(module, str)
        or not module
        or len(module) > 80
        or not isinstance(argv, list)
        or any(not isinstance(x, str) or '\0' in x or len(x) > 32768 for x in argv)
    ):
        raise ValueError('Invalid project job invocation')
    files = _collect(input_paths)
    checked = _inspected(files)
    declared = [str(_canonical(p)) for p in output_paths]
    with _graph(path, write=True, create=True) as view:
        inputs = _upsert(view, files, checked_outputs=checked)
        _settle(view)
        rows = view.artifacts(inputs)
        if any(rows[key]['status'] != 'ready' for key in inputs):
            raise ValueError('Job input is stale or unavailable')
        key = uuid.uuid4().hex
        view.add_job(
            dict(
                id=key,
                module=module,
                action=str(action)[:256],
                argv=argv,
                status='running',
                startedUtc=_now(),
                inputs=inputs,
                outputs=[],
                workerPid=os.getpid(),
                workerIdentity=_process_identity(os.getpid()),
                inputSnapshots={x: rows[x]['sha256'] for x in inputs},
                declaredOutputs=declared,
            )
        )
    return key


def attach_job_inputs(path, job_id, paths, *, expected_hashes=None):
    """Attach exact dependency files declared by a converter's native receipts."""
    files = _collect(paths)
    expected = {}
    if expected_hashes is not None:
        if not isinstance(expected_hashes, dict):
            raise ValueError('Expected dependency hashes must be a mapping')
        allowed = {_path_id(p): p for p in files}
        for raw, digest in expected_hashes.items():
            candidate = _canonical(raw)
            key = _path_id(candidate)
            if key not in allowed or not isinstance(digest, str) or not re.fullmatch('[0-9a-fA-F]{64}', digest):
                raise ValueError('Invalid or undeclared expected dependency hash')
            expected[key] = digest.lower()
            if _fingerprint(candidate)[0] != digest.lower():
                raise ValueError('Source changed since native preview/conversion: ' + str(candidate))
    checked = _inspected(files)
    with _graph(path, write=True) as view:
        job = view.job(job_id)
        if job is None or job['status'] != 'running':
            raise ValueError('Job is not running')
        for key, digest in expected.items():
            if key in job['inputSnapshots'] and job['inputSnapshots'][key] != digest:
                raise ValueError('Receipt source hash differs from the job input snapshot')
        ids = _upsert(view, files, checked_outputs=checked)
        _settle(view)
        rows = view.artifacts(ids)
        known = set(job['inputs'])
        for key in ids:
            if rows[key]['status'] != 'ready':
                raise ValueError('Dependency input is stale or unavailable')
            if key in expected and rows[key]['sha256'] != expected[key]:
                raise ValueError('Source changed while recording native evidence')
            if key not in known:
                job['inputs'].append(key)
                known.add(key)
            job['inputSnapshots'].setdefault(key, rows[key]['sha256'])
    return _delta(view)


def _verify_atlas_record(path, job_id, inputs, outputs):
    evidence = [_canonical(p) for p in outputs if Path(p).name == '.atlas-source-evidence.json']
    if not evidence:
        return
    if len(evidence) != 1 or evidence[0].stat().st_size > _ram_bytes():
        raise ValueError('Invalid atlas source-evidence file')
    data = _json(evidence[0])
    if (
        not data
        or data.get('schema') != 'resource-native-source-evidence-v1'
        or not isinstance(data.get('inputs'), list)
    ):
        raise ValueError('Invalid atlas source-evidence schema')
    rows = data['inputs']
    admitted = {_path_id(_canonical(p)): str(_canonical(p)) for p in inputs}
    expected = {}
    for row in rows:
        if not isinstance(row, dict) or not isinstance(row.get('path'), str):
            raise ValueError('Invalid atlas source-evidence input')
        source = str(_canonical(row['path']))
        key = _path_id(Path(source))
        if key not in admitted or key in expected:
            raise ValueError('Atlas evidence claims an undeclared or duplicate source')
        expected[key] = row.get('sha256')
    if set(expected) != set(admitted):
        raise ValueError('Atlas source evidence does not cover every declared source')
    hashes = {admitted[key]: digest for key, digest in expected.items()}
    attach_job_inputs(path, job_id, list(hashes), expected_hashes=hashes)


def _report_paths(report):
    """Only explicit well-known output fields, never arbitrary nested strings."""
    if not isinstance(report, dict):
        return []
    values = []
    for key in ('output', 'output_dir', 'assets_dir', 'manifest', 'rpak', 'build'):
        value = report.get(key)
        if isinstance(value, str):
            values.append(value)
    for key in ('outputs', 'files'):
        value = report.get(key)
        if isinstance(value, list):
            values.extend(p for p in value if isinstance(p, str))
    return values


def _destination_update(artifact, roots, job_id):
    candidate = Path(artifact['path'])
    if candidate in roots:
        return dict(status='failed')
    if job_id is not None and artifact.get('producer') == job_id:
        return dict(status='failed')
    try:
        if not candidate.is_file():
            return dict(status='missing')
        if list(_identity(candidate)) == artifact.get('identity'):
            return {}
        digest, size, _ = _fingerprint(candidate)
        update = dict(observedSha256=digest, observedSize=size)
        if digest != artifact['sha256']:
            update['status'] = 'stale'
        return update
    except (OSError, ValueError):
        return dict(status='stale')


def _destination_basis(artifact):
    return (artifact.get('sha256'), artifact.get('identity'), artifact.get('producer'), artifact.get('status'))


def _inside(artifact, roots):
    candidate = Path(artifact['path'])
    return candidate in roots or not roots.isdisjoint(candidate.parents)


def _observe_failed_destinations(path, roots, job_id=None):
    """Read and hash outside the write transaction; applied only if unchanged."""
    roots = set(roots)
    observed = {}
    try:
        with _graph(path, write=False) as view:
            rows = [r for r in view.under(roots) if _inside(r, roots)]
    except FileNotFoundError:
        rows = []
    for artifact in rows:
        observed[artifact['id']] = (_destination_basis(artifact), _destination_update(artifact, roots, job_id))
    return roots, observed


def _invalidate_failed_destinations(view, observation, job_id=None):
    """A failed broad destination cannot poison unrelated successful siblings."""
    roots, observed = observation
    for artifact in view.under(roots):
        if not _inside(artifact, roots):
            continue
        seen = observed.get(artifact['id'])
        artifact.update(
            seen[1]
            if seen and seen[0] == _destination_basis(artifact)
            else _destination_update(artifact, roots, job_id)
        )


def finish_job(path, job_id, exit_code, output_paths=(), report=None):
    with _graph(path, write=False) as view:
        job = view.job(job_id)
        if job is None:
            raise ValueError('Unknown project job')
        if job['status'] != 'running':
            raise ValueError('Project job is already finished')
        declared_outputs = list(job['declaredOutputs'])
    checked = {}
    files = []
    observation = None
    if exit_code == 0:
        declared = {_canonical(p) for p in declared_outputs}
        candidates = []
        for candidate in ordered_io(_canonical, output_paths):
            if declared and candidate not in declared and declared.isdisjoint(candidate.parents):
                raise ValueError('Generated artifact leaves the declared job output: ' + str(candidate))
            if candidate.exists():
                candidates.append(candidate)
        for raw in _report_paths(report) if declared else []:
            candidate = _canonical(raw)
            if candidate.exists() and (candidate in declared or not declared.isdisjoint(candidate.parents)):
                candidates.append(candidate)
        files = _collect(candidates, outputs=True, checked_outputs=checked)
    else:
        observation = _observe_failed_destinations(path, [_canonical(p) for p in declared_outputs], job_id)
    with _graph(path, write=True) as view:
        job = view.job(job_id)
        if job is None:
            raise ValueError('Unknown project job')
        if job['status'] != 'running':
            raise ValueError('Project job is already finished')
        job.update(status='passed' if exit_code == 0 else 'failed', exitCode=int(exit_code), finishedUtc=_now())
        if exit_code == 0:
            job['outputs'] = _upsert(view, files, producer=job_id, input_ids=job['inputs'], checked_outputs=checked)
        else:
            job['unpublishedOutputs'] = [str(_canonical(p)) for p in output_paths]
            _invalidate_failed_destinations(view, observation, job_id)
        if isinstance(report, dict):
            job['reportSummary'] = {
                k: report[k]
                for k in ('schema', 'passed', 'valid', 'status', 'asset_count')
                if k in report and isinstance(report[k], (str, int, bool))
            }
    return _delta(view)


def record_failure(path, module, action, input_paths=(), output_paths=(), exit_code=2):
    """Persist a failed native attempt even if its inputs vanished meanwhile."""
    if type(exit_code) is not int or exit_code == 0 or not isinstance(module, str) or not module:
        raise ValueError('Failure records need a module and nonzero exit code')
    inputs = list(input_paths)
    roots = [_canonical(p) for p in output_paths]
    observation = _observe_failed_destinations(path, roots)
    observations = []
    with _graph(path, write=True, create=True) as view:
        known = []
        candidates = []
        for raw in inputs:
            try:
                candidates.append((raw, _canonical(raw)))
            except (OSError, ValueError) as error:
                candidates.append((raw, error))
        view.artifacts(_path_id(c) for _, c in candidates if isinstance(c, Path))
        for raw, candidate in candidates:
            try:
                if not isinstance(candidate, Path):
                    raise candidate
                key = _path_id(candidate)
                row = view.artifact(key)
                status = 'present' if candidate.is_file() else 'missing'
                if row is not None:
                    known.append(key)
                    if status == 'missing':
                        row['status'] = 'missing'
                    else:
                        digest, size, _ = _fingerprint(candidate)
                        row.update(observedSha256=digest, observedSize=size)
                        if digest != row['sha256']:
                            row['status'] = 'stale'
                observations.append(dict(path=str(candidate), status=status))
            except (OSError, ValueError) as error:
                observations.append(dict(path=str(raw)[:32768], status='unavailable', error=str(error)[:1024]))
        _invalidate_failed_destinations(view, observation)
        rows = view.artifacts(known)
        view.add_job(
            dict(
                id=uuid.uuid4().hex,
                module=module,
                action=str(action)[:256],
                argv=[],
                status='failed',
                exitCode=exit_code,
                startedUtc=_now(),
                finishedUtc=_now(),
                inputs=known,
                outputs=[],
                inputSnapshots={key: rows[key]['sha256'] for key in known},
                inputObservations=observations,
                declaredInputs=[str(p)[:32768] for p in inputs],
                declaredOutputs=[str(p) for p in roots],
                unpublishedOutputs=[str(p) for p in roots],
            )
        )
    return _delta(view)


def _refresh_scope(view, artifact_ids):
    if artifact_ids is None:
        return view.ids_where()
    selected = set(artifact_ids)
    frontier = list(selected)
    while frontier:
        rows = view.artifacts(frontier)
        if set(frontier) - set(rows):
            raise ValueError('Unknown artifact identity')
        frontier = [p for row in rows.values() for p in row.get('inputs', []) if p not in selected]
        selected.update(frontier)
    return selected


def _refresh_observe(basis):
    raw, expected = basis
    try:
        candidate = _canonical(raw)
        digest, size, identity = _fingerprint(candidate)
        if _path_id(candidate) != _path_id(Path(raw)):
            raise ValueError('Artifact path changed its physical target')
        return dict(observedSha256=digest, status='ready' if digest == expected else 'stale', observedSize=size)
    except (OSError, ValueError):
        return dict(status='missing')


def refresh(path, *, artifact_ids=None):
    # Hash outside the write transaction; apply only to rows still unchanged.
    with _graph(path, write=False) as view:
        rows = view.artifacts(_refresh_scope(view, artifact_ids))
        basis = {key: (row['path'], row.get('sha256')) for key, row in rows.items()}
    observed = dict(zip(basis, ordered_io(_refresh_observe, list(basis.values()))))
    with _graph(path, write=True) as view:
        for job in view.jobs(status='running'):
            if type(job.get('workerPid')) is int:
                live = _process_identity(job['workerPid'])
                if live is not None and (live == 'missing' or live != job.get('workerIdentity')):
                    job.update(
                        status='failed',
                        exitCode=130,
                        finishedUtc=_now(),
                        interrupted=True,
                        error='Producer process ended before reporting completion',
                    )
        rows = view.artifacts(_refresh_scope(view, artifact_ids))
        for key, row in rows.items():
            current = (row['path'], row.get('sha256'))
            row.update(observed[key] if basis.get(key) == current else _refresh_observe(current))
    return _delta(view)


def resolve_binding(path, artifact_id, tool, action=None):
    project = refresh(path, artifact_ids=[artifact_id])
    artifact = next(a for a in project['artifacts'] if a['id'] == artifact_id)
    if artifact['status'] != 'ready':
        raise ValueError('Artifact is ' + artifact['status'] + '; refresh its producer before handoff')
    if classify(_canonical(artifact['path'])) != artifact['kind']:
        raise ValueError('Artifact type differs from its current file')
    if tool == 'retriever' and artifact['kind'] == 'model' and not Path(artifact['path']).with_suffix('.vg').is_file():
        raise ValueError('Model preview requires its matching VG geometry file')
    binding = next(
        (b for b in bindings_for(artifact['kind']) if b['tool'] == tool and (action is None or b['action'] == action)),
        None,
    )
    if binding is None:
        raise ValueError('This artifact has no compatible ' + tool + ' input')
    return dict(schema='resource-project-binding-v1', artifact=artifact, binding=binding, path=artifact['path'])


def adopt(path, artifact_id):
    """Explicitly accept deliberate local edits, never silently on import.

    This records a user revision, not proof from a converter/native validator.
    Known parents must already be current; downstream old snapshots go stale.
    """
    with _graph(path, write=True) as view:
        row = view.artifact(artifact_id)
        if row is None:
            raise ValueError('Unknown artifact identity')
        previous = view.job(row.get('producer'))
        if row['status'] in ('failed', 'pending') or (previous and previous['status'] != 'passed'):
            raise ValueError('Failed or pending producer outputs cannot be adopted as success')
        source = _canonical(row['path'])
        if not source.is_file() or _path_id(source) != artifact_id:
            raise ValueError('Edited artifact is missing or changed its physical target')
        initial_identity = _identity(source)
        kind = classify(source)
        if kind != row['kind']:
            raise ValueError('Edited artifact changed its type; import a separate artifact instead')
        related = _collect(_related(source))
        related_ids = [_path_id(p) for p in related if _path_id(p) != artifact_id]
        if any(view.artifact(key) is None for key in related_ids):
            raise ValueError('Import newly declared companion files before accepting this revision')
        provenance = list(previous.get('provenanceInputs', previous.get('inputs', []))) if previous else []
        parents = list(dict.fromkeys([key for key in provenance if key != artifact_id] + related_ids))
        ancestors = set()
        pending = list(parents)
        while pending:
            key = pending.pop()
            if key == artifact_id:
                raise ValueError('Manual revision would create a dependency cycle')
            if key in ancestors:
                continue
            ancestors.add(key)
            pending.extend(view.artifact(key).get('inputs', []))
        for key in ancestors:
            parent = view.artifact(key)
            try:
                candidate = _canonical(parent['path'])
                digest, size, _ = _fingerprint(candidate)
                if _path_id(candidate) != key:
                    raise ValueError('Parent physical target changed')
                parent.update(
                    observedSha256=digest, observedSize=size, status='ready' if digest == parent['sha256'] else 'stale'
                )
            except (OSError, ValueError):
                parent['status'] = 'missing'
        _settle(view)
        if any(view.artifact(key)['status'] != 'ready' for key in parents):
            raise ValueError('Accept edits to stale parents first; all revision dependencies must be ready')
        digest, size, identity = _fingerprint(source)
        if tuple(identity) != initial_identity:
            raise ValueError('Edited artifact changed while accepting its revision')
        if digest == row['sha256'] and row['status'] == 'ready':
            raise ValueError('No edits need to be accepted')
        previous_hash = row['sha256']
        previous_producer = row.get('producer')
        job_id = uuid.uuid4().hex
        revision = dict(
            previousSha256=previous_hash,
            previousProducer=previous_producer,
            acceptedSha256=digest,
            acceptedUtc=_now(),
            manual=True,
        )
        view.add_job(
            dict(
                id=job_id,
                module='project',
                action='manual-edit',
                argv=[],
                status='passed',
                startedUtc=_now(),
                finishedUtc=_now(),
                exitCode=0,
                inputs=parents,
                outputs=[artifact_id],
                inputSnapshots={key: view.artifact(key)['sha256'] for key in parents},
                provenanceInputs=[key for key in provenance if key != artifact_id],
                declaredOutputs=[str(source)],
                revision=revision,
            )
        )
        row.update(
            sha256=digest,
            size=size,
            identity=identity,
            observedSha256=digest,
            status='ready',
            producer=job_id,
            inputs=parents,
            updatedUtc=_now(),
            bindings=bindings_for(kind),
            revision=revision,
        )
    return _delta(view)


def main(args):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--file', dest='global_file', type=Path)
    commands = parser.add_subparsers(dest='command', required=True)
    for name in (
        'init',
        'import',
        'inspect',
        'refresh',
        'bindings',
        'record',
        'adopt',
        'relink',
        'workflow-plan',
        'workflow-run',
    ):
        p = commands.add_parser(name)
        p.add_argument('--file', type=Path)
        if name == 'init':
            p.add_argument('--name', default='ReSource project')
        if name in ('import', 'record'):
            p.add_argument('--input', action='append', default=[])
        if name == 'import':
            p.add_argument('paths', nargs='*')
        if name == 'record':
            p.add_argument('--module')
            p.add_argument('--action', default='record')
            p.add_argument('--request', type=Path)
            p.add_argument('--output', action='append', default=[])
            p.add_argument('--exit-code', type=int, default=0)
        if name == 'bindings':
            p.add_argument('--artifact', required=True)
            p.add_argument('--tool', required=True)
            p.add_argument('--action')
        if name == 'adopt':
            p.add_argument('--artifact', required=True)
        if name == 'relink':
            p.add_argument('--artifact', required=True)
            p.add_argument('--from', dest='old', required=True)
            p.add_argument('--to', dest='new', required=True)
        if name == 'workflow-plan':
            p.add_argument('--input', action='append', required=True)
            p.add_argument('--steps', required=True)
            p.add_argument('--output-root', required=True)
            p.add_argument('--out', required=True)
        if name == 'workflow-run':
            p.add_argument('--workflow', required=True)
            p.add_argument('--workers', default='auto')
            p.add_argument('--timeout', type=int, default=86400)
    opt = parser.parse_args(args)
    path = opt.file or opt.global_file
    if path is None:
        parser.error('--file PROJECT is required')
    if opt.command in ('workflow-plan', 'workflow-run'):
        import universal_pipeline, universal_worker

        if opt.command == 'workflow-plan':
            forwarded = ['plan', '--steps', opt.steps, '--output-root', opt.output_root, '--out', opt.out]
            for source in opt.input:
                forwarded += ['--input', source]
        else:
            forwarded = ['run', '--workflow', opt.workflow, '--workers', opt.workers, '--timeout', str(opt.timeout)]
        return universal_pipeline.main(forwarded, universal_worker.HOST, project=path)
    if opt.command == 'init':
        result = initialize(path, opt.name)
    elif opt.command == 'import':
        result = import_artifacts(path, [*opt.input, *opt.paths])
    elif opt.command == 'inspect':
        result = read_project(path)
    elif opt.command == 'refresh':
        result = refresh(path)
    elif opt.command == 'bindings':
        result = resolve_binding(path, opt.artifact, opt.tool, opt.action)
    elif opt.command == 'adopt':
        result = adopt(path, opt.artifact)
    elif opt.command == 'relink':
        result = relink(path, opt.artifact, opt.old, opt.new)
    else:
        module = opt.module
        action = opt.action
        inputs = opt.input
        outputs = opt.output
        code = opt.exit_code
        if opt.request:
            if opt.request.stat().st_size > _ram_bytes():
                raise ValueError('Project record request exceeds available RAM')
            request = json.loads(opt.request.read_text(encoding='utf-8-sig'))
            if request.get('schema') != 'resource-project-record-v1':
                raise ValueError('Invalid project record request')
            module = request.get('module')
            action = request.get('action', 'record')
            inputs = request.get('inputs', [])
            outputs = request.get('outputs', [])
            code = request.get('exitCode', request.get('exit_code', 0))
            if not isinstance(inputs, list) or not isinstance(outputs, list) or type(code) is not int:
                raise ValueError('Invalid project record paths')
        if not module:
            parser.error('record needs --module or --request')
        if code != 0:
            result = record_failure(path, module, action, inputs, outputs, code)
            print(json.dumps(result, separators=(',', ':'), ensure_ascii=True))
            return 0
        job = start_job(path, module, action, [], input_paths=inputs, output_paths=outputs)
        try:
            if module == 'atlas' and code == 0:
                _verify_atlas_record(path, job, inputs, outputs)
        except (OSError, ValueError) as error:
            finish_job(path, job, 2, output_paths=outputs, report={'status': 'failed'})
            raise ValueError('Atlas graph publication rejected: ' + str(error)) from error
        result = finish_job(path, job, code, output_paths=outputs)
    print(json.dumps(result, separators=(',', ':'), ensure_ascii=True))
    return 0


if __name__ == '__main__':
    raise SystemExit(main(__import__('sys').argv[1:]))

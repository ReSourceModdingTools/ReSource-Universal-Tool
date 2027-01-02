"""Cache immutable converter projects before downstream editing and packing."""

from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import shutil
import time
from zipfile import ZipFile, ZipInfo, BadZipFile

from batch_work_cache import _atomic, _identity, _lock, _receipt, _sha, held_dds, stage_shared_dds
from code_version import code_version
from material_creator import publish_project
import rut_job_log
import rut_paths
import rut_reads
from rut_archive import unpack
from rut_scratch import TemporaryDirectory, remove, replace


def fingerprint(files, root):
    # Hashing releases the GIL; bounded threads keep the mapping in input order.
    from porting_core import _ordered_io

    files = [p for p in files if p.is_file()]
    return dict(zip((p.relative_to(root).as_posix() for p in files), _ordered_io(_sha, files)))


_ASKED = {}  # key: (what it is for, its parts), until project() tells the log


def asked(key, name, inputs):
    """key, and the log can name the part of it that differs when nothing is kept for it. name: the same in each run."""
    _ASKED[key] = name, inputs
    return key


def converter_version(cache=None):
    """What the conversion of a model or material can reach. Other changes to RUT keep the finished jobs."""
    version = _converter_version(cache)
    rut_reads.version('converter', version)
    return version


@rut_reads.unseen
def _converter_version(cache):
    root = Path(__file__).resolve().parent
    code = [*root.rglob('*.py'), *(root.parents[1] / 'RePackage/packing').glob('*.py')]
    code += [p for p in Path(rut_paths.__file__).parent.glob('*.py') if p.name not in ('rut_job_log.py', 'rut_trace.py', 'rut_trace_report.py', 'rut_reads.py')]  # they only write down what happens
    core = root / 'porting_core.py'
    version = {'code': code_version([(core, '_material_worker'), (core, '_model_worker')], code, cache and Path(cache) / 'versions')}
    data = (p for name in ('resource_model', 'shader_tool') for p in (root / name).rglob('*'))
    version.update(fingerprint([p for p in data if p.suffix.lower() in {'.hlsl', '.hlsli', '.msw', '.uber', '.json'}], root))
    if os.name == 'nt':
        compiler = Path(os.environ['SystemRoot']) / 'System32/d3dcompiler_47.dll'
        if compiler.is_file():
            version['d3dcompiler_47.dll'] = _sha(compiler)
    return _identity('converter', version)[1]


class JobKeys:
    def __init__(self, cache, options):
        self.cache = cache
        self.options = options
        self.version = converter_version(cache) if cache else None
        self.trees = {}
        self.external = None

    def tree(self, path):
        path = Path(path).resolve()
        if path not in self.trees:
            if path.is_file():
                value = _sha(path)
            else:
                files = fingerprint(path.rglob('*'), path)
                # The staging root changes on every run. Its evidence keys are
                # absolute paths, while the actual files are keyed by route.
                evidence = '.port-reports/source-evidence.json'
                if evidence in files:
                    records = json.loads((path / evidence).read_bytes())['files']
                    files[evidence] = {Path(k).relative_to(path).as_posix(): v for k, v in records.items()}
                value = _identity('tree', files)[1]
            self.trees[path] = value
        return self.trees[path]

    def surfaces(self, path):
        if path not in self.trees:
            from resource_model.surface_cache import surface_identity

            self.trees[path] = surface_identity(path)
        return self.trees[path]

    def library_key(self, libraries, profile):
        """The key of animation files {identity: path} that are converted for several models."""
        if not self.cache:
            return None
        from resource_model.companions import companion_files
        from resource_model.source_identity import source_identity

        data = dict(
            version=self.version,
            action='Convert shared animations',
            route=min(libraries),
            libraries={name: [_sha(path), source_identity(path), {file.suffix.casefold(): _sha(file) for file in companion_files(path)}]
                       for name, path in libraries.items()},
            profile=profile,
        )
        key = _identity('jobs', json.dumps(data, sort_keys=True, default=str).encode())[1]
        return asked(key, f'{data["action"]} {data["route"]}', data)

    def kept(self, key):
        """Whether a finished job is there for the key. project() still checks it."""
        return bool(self.cache and key and (self.cache / 'jobs' / (key + '.json')).is_file())

    def key(self, row, index, *, libraries=None):
        if not self.cache or '_preflight_source_key' not in row:
            return None
        source = Path(row['path'])
        root = Path(row['_root'])
        data = dict(
            version=self.version,
            action=row['action'],
            route=source.relative_to(root).as_posix(),
            source=row['_preflight_source_key'],
        )
        if row.get('_incomplete_closure'):
            # No narrow proof available. Bind the entire source tree once.
            data['tree'] = self.tree(root)
        if row['action'] == 'Convert model':
            from resource_model.break_pieces import source_pieces
            from resource_model.companions import companion_files
            from resource_model.source_identity import source_identity
            from resource_model.source_project import resolve_libraries

            if libraries is None:
                libraries = resolve_libraries(source, absent=[])
            data['libraries'] = {name: _sha(path) for name, path in libraries.items()}
            data['companions'] = fingerprint(
                (file for path in (source, *libraries.values()) for file in companion_files(path)),
                root,
            )
            # The ported physics text holds the ported piece paths, which follow the content of each piece.
            pieces = source_pieces(source, ragdoll_only=self.options.get('physics_mode', 'omit') == 'omit')[0]
            data['break_pieces'] = {name: _sha(path) if path else None for name, path in pieces.items()}
            # Files with the same bytes get other names when a recipe made them from other files.
            data['identities'] = {
                name: source_identity(path) for name, path in {'': source, **libraries, **pieces}.items() if path
            }
            data['model'] = {
                k: v for k, v in self.options.items() if k.startswith('model_') or k == 'animation_projects'
            }
            # A job writes these files again in a new folder each time: what they hold counts, not where they are.
            files = {k for k, v in data['model'].items() if v and k.endswith(('_manifest', '_cache', '_projects'))}
            if row.get('_surfaces'):
                data['surfaces'] = {name: self.surfaces(path) for name, path in row['_surfaces'].items()}
            if self.external is None:
                from resource_model.surface_catalog import load_surface_catalog

                external = []
                for k, v in data['model'].items():
                    if v and k.endswith('_manifest'):
                        engine = 'titanfall2' if 'source' in k else 'apex-s3'
                        inputs = load_surface_catalog(v, engine_profile=engine)['inputs']
                        external.append([{**row, 'path': Path(row['path']).name} for row in inputs])
                    elif v and k.endswith('_cache'):
                        external.append(self.surfaces(v))
                for path in self.options.get('animation_projects', []):
                    path = Path(path)
                    external.append(self.tree(path))
                    if path.name == 'build.json':
                        external.append(self.tree(path.parent / json.loads(path.read_bytes())['assetsDir']))
                    elif path.name == 'conversion.json':
                        external.append(self.tree(path.parent))
                self.external = external
            data['external'] = self.external
            data['model'].update(dict.fromkeys(files, True))
        elif row['action'] in MATERIALS:
            data['package'] = f'port_material_{index}'
            data['profile'] = {
                k: row[k]
                for k in row
                if k.startswith(('_material_', '_vmt_'))
                or k in ('_runtime_proxy_contract', '_owner_family', '_map_material_reason')
            }
            if row.get('_resolved_target'):
                template = row['_resolved_target']
                data['template'] = self.tree(template['assets_root'])
                data['selected'] = Path(template['material_json']).relative_to(template['assets_root'])
        key = _identity('jobs', json.dumps(data, sort_keys=True, default=str).encode())[1]
        return asked(key, f'{data["action"]} {data["route"]}', data)


MATERIALS = {'Convert material', 'Convert hologram', 'Use target equivalent', 'Resolve map material'}


def data_key(host, package, options):
    """What an export of data can depend on: ReSearch, what is asked, and the package with those beside it."""
    def state(path):
        info = os.stat(path)
        return [os.path.normcase(str(path)), info.st_size, info.st_mtime_ns, info.st_ino]

    package = Path(package).resolve(strict=True)
    beside = sorted(p for p in package.parent.iterdir() if p.suffix == package.suffix)
    inputs = dict(host=state(host), package=str(package), options=list(map(str, options)), files=list(map(state, beside)))
    return asked(_identity('jobs', inputs)[1], f'data {package}', inputs)


@contextmanager
def project_workers(workers):
    """Borrow the run's spawn pool. Standalone callers own and drain theirs."""
    if workers == 1:
        yield None
        return
    from resource_model.concurrency import process_pool

    pool, shared = process_pool(workers)
    try:
        yield pool
    finally:
        if not shared:
            pool.shutdown(wait=True, cancel_futures=True)


def material_groups(tasks, *, worker_limit=None):
    """All jobs together on every core. The pool itself measures memory while they run."""
    from resource_model.concurrency import resolve_execution

    tasks = list(tasks)
    if tasks:
        workers = resolve_execution(None, 'process', len(tasks))['workers']
        yield workers if worker_limit is None else min(workers, worker_limit), tasks


def rebase(raw, old, new):
    # Preserve whitespace, encoding and line endings in converter-authored JSON.
    for a, b in ((Path(old), Path(new)), (Path(old).parent, Path(new).parent)):
        for fmt in (str, Path.as_posix):
            raw = raw.replace(json.dumps(fmt(a))[1:-1].encode(), json.dumps(fmt(b))[1:-1].encode())
    return raw


def lacking(folder, job, result):
    """The files that a converted job names as its own and that are not in the folder: those of its result and of its build.json.

    A manifest names an asset by the path of its package, and its files have the same name with their own endings."""
    folder, job = Path(folder), Path(job)
    files = {p.relative_to(folder).as_posix().casefold() for p in folder.rglob('*') if p.is_file()}
    stems = {name.rpartition('.')[0] for name in files}

    def own(path):
        path = Path(path)
        return path.relative_to(job).as_posix() if path.is_relative_to(job) else None

    named = [own(p) for p in (result.get('files') or () if isinstance(result, dict) else ()) if isinstance(p, str)]
    missing = {name for name in named if name and name.casefold() not in files}
    manifest = folder / 'build.json'
    if manifest.is_file():
        build = json.loads(manifest.read_bytes())
        assets = own(build.get('assetsDir') or '')
        for path in (row['_path'] for row in build.get('files', ()) if row.get('_path')) if assets else ():
            name = f'{assets}/{path}'.casefold()
            if name not in files and not (name.endswith('.rpak') and name.removesuffix('.rpak') in stems):
                missing.add(f'{assets}/{path}')
    return sorted(missing)


def _held_by(cache, before):
    """{(name, file id): where the cache keeps it} for the files of finished jobs: [(job folder, its key)]."""
    found = {}
    for folder, key in before:
        try:
            with ZipFile(cache / 'jobs' / (key + '.bin')) as archive:
                rows = {name: dict(key=key, crc=info.CRC, bytes=info.file_size) for name, info in archive.NameToInfo.items()}
                rows |= json.loads(archive.read('result.json')).get('held', {})
            for name, row in rows.items():
                if name != 'result.json' and (file := Path(folder) / name).is_file():
                    found[name, file.stat().st_ino] = row
        except (OSError, BadZipFile, KeyError, ValueError):
            continue  # That job is not kept, so its files are kept here.
    return found


def _take_held(cache, held, stage):
    """Write the files that other kept jobs hold."""
    root = stage.resolve()
    jobs = {}
    for name, row in held.items():
        jobs.setdefault(row['key'], []).append((name, row))
    for key, rows in jobs.items():
        with ZipFile(cache / 'jobs' / (key + '.bin')) as archive:
            for name, row in rows:
                info, dest = archive.getinfo(name), stage / name
                if (info.CRC, info.file_size) != (row['crc'], row['bytes']) or not dest.resolve().is_relative_to(root):
                    raise ValueError('A file that another kept project holds has changed')
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(archive.read(info))  # reading checks the CRC
        # Used now: cleanup removes what went unused the longest first.
        os.utime(cache / 'jobs' / (key + '.json'))


class _Hashed:
    """A file that is hashed while it is written, so that nothing has to read it again. It has no tell(): an archive then writes
    its entries 1 after the other and goes back to none."""

    def __init__(self, stream):
        self.stream, self.sha, self.flush = stream, hashlib.sha256(), stream.flush

    def write(self, data):
        self.sha.update(data)
        return self.stream.write(data)


def _store(cache, job, result, temporary, before=()):
    """Keep a finished job. What the shared files of the cache hold already is named, not kept a 2nd time; so are files that
    are the same file as one of an earlier job.

    Returns (its digest, the files it names and lacks). A job that lacks one is not kept."""
    if missing := lacking(job, job, result):
        return None, missing
    shared, held, others = {}, {}, _held_by(cache, before)
    with open(temporary, 'wb', buffering=0) as stream, ZipFile(hashed := _Hashed(stream), 'w') as archive:
        for path in job.rglob('*'):
            name = path.relative_to(job).as_posix()
            info = path.stat()
            size = info.st_size
            if others and (row := others.get((name, info.st_ino))) and row['bytes'] == size:
                held[name] = row
            elif path.is_file() and path.suffix.lower() == '.dds' and held_dds(cache, digest := _sha(path), size):
                shared[name] = dict(sha256=digest, bytes=size)
            elif path.is_dir():
                archive.write(path, name)
            else:
                with path.open('rb') as source, archive.open(ZipInfo.from_file(path, name, strict_timestamps=False), 'w') as target:
                    shutil.copyfileobj(source, target, 1 << 20)
        archive.writestr('result.json', json.dumps(dict(job=str(job), result=result, shared=shared, held=held)))
    return hashed.sha.hexdigest(), []


def project(cache, key, job, produce, pool=None, before=()):
    """Stream large jobs to disk. Publish a receipt only after a successful conversion. The pool also writes the cache.

    before: [(job folder, its key)] of the finished jobs whose files this one can share."""
    if not key:
        return produce(), False
    began = time.monotonic()
    name, inputs = _ASKED.pop(key, (Path(job).name, {'key': key}))
    result, hit = _project(cache, key, Path(job), produce, pool, before)
    rut_job_log.kept('conversions', name, inputs, hit, time.monotonic() - began)
    return result, hit


def _project(cache, key, job, produce, pool, before):
    folder = cache / 'jobs'
    folder.mkdir(parents=True, exist_ok=True)
    blob = folder / (key + '.bin')
    receipt = folder / (key + '.json')
    with _lock(folder / (key + '.lock')):
        previous = _receipt(receipt)
        hit = False
        # The cache can be on another drive than the job, and only a file on the same drive takes its place in 1 step.
        job.parent.mkdir(parents=True, exist_ok=True)
        with TemporaryDirectory(dir=job.parent) as beside:
            stage = Path(beside) / 'project'
            if previous.get('key') == key and blob.is_file() and _sha(blob) == previous.get('sha256'):
                try:
                    with ZipFile(blob) as archive:
                        info = json.loads(archive.read('result.json'))
                        old = info['job']
                        stage_root = stage.resolve()
                        unpack(archive, stage, lambda name: name != 'result.json',
                               lambda path: (lambda raw: rebase(raw, old, str(job))) if path.suffix == '.json' else None)
                        _take_held(cache, info.get('held', {}), stage)
                        for name, held in info.get('shared', {}).items():
                            dest = stage / name
                            planned = held_dds(cache, held['sha256'], held['bytes'])
                            if not planned or not dest.resolve().is_relative_to(stage_root):
                                raise ValueError('A shared file of the cached project is gone')
                            dest.parent.mkdir(parents=True, exist_ok=True)
                            stage_shared_dds(planned, dest)
                            os.utime(planned['owned'].with_suffix('.json'))  # used now: cleanup removes what went unused the longest first
                        result = json.loads(rebase(json.dumps(info['result']).encode(), old, str(job)))
                        if missing := lacking(stage, job, result):
                            rut_job_log.warn(f'{job.name}: the kept conversion lacks {", ".join(missing)}, so it is made again')
                            raise ValueError('The kept project is not whole')
                except (BadZipFile, KeyError, ValueError, TypeError, FileNotFoundError):
                    if stage.exists():
                        remove(stage)
                else:
                    if stage.exists():
                        publish_project(stage, job)
                    hit = True
            if not hit:
                result = produce()
                with TemporaryDirectory(dir=folder) as temp:
                    temporary = Path(temp) / 'job.bin'
                    store = (cache, Path(job), result, temporary, before)
                    digest, missing = pool.submit(_store, *store).result() if pool else _store(*store)
                    if missing:
                        rut_job_log.warn(f'{job.name}: not kept for later, because it names files that it lacks: {", ".join(missing)}')
                        for path in (receipt, blob):
                            path.unlink(missing_ok=True)
                        return result, False
                    replace(temporary, blob)
            record = dict(
                identity=dict(schema='resource-work-cache-v1', namespace='jobs'),
                key=key,
                bytes=blob.stat().st_size,
                sha256=previous['sha256'] if hit else digest,
                last_access_utc_seconds=time.time(),
            )
            for name, increment in [('hits', hit), ('misses', not hit), ('invalidations', bool(previous) and not hit)]:
                count = previous.get(name, 0)
                record[name] = (count if type(count) is int else 0) + int(increment)
            _atomic(receipt, json.dumps(record).encode())
            return result, hit

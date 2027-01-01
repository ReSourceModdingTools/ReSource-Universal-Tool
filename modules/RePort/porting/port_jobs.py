"""Cache immutable converter projects before downstream editing and packing."""

from contextlib import contextmanager
import json
import os
from pathlib import Path
import time
from zipfile import ZipFile, BadZipFile

from batch_work_cache import _atomic, _identity, _lock, _receipt, _sha, held_dds, stage_shared_dds
from code_version import code_version
from material_creator import publish_project
import rut_paths
from rut_archive import unpack
from rut_scratch import TemporaryDirectory, remove, replace


def fingerprint(files, root):
    # Hashing releases the GIL; bounded threads keep the mapping in input order.
    from porting_core import _ordered_io

    files = [p for p in files if p.is_file()]
    return dict(zip((p.relative_to(root).as_posix() for p in files), _ordered_io(_sha, files)))


def converter_version(cache=None):
    """What the conversion of a model or material can reach. Other changes to RUT keep the finished jobs."""
    root = Path(__file__).resolve().parent
    code = [*root.rglob('*.py'), *(root.parents[1] / 'RePackage/packing').glob('*.py')]
    code += [p for p in Path(rut_paths.__file__).parent.glob('*.py') if p.name != 'rut_job_log.py']  # it only writes the log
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
        return _identity('jobs', json.dumps(data, sort_keys=True, default=str).encode())[1]


MATERIALS = {'Convert material', 'Convert hologram', 'Use target equivalent', 'Resolve map material'}


def data_key(host, package, options):
    """What an export of data can depend on: ReSearch, what is asked, and the package with those beside it."""
    def state(path):
        info = os.stat(path)
        return [os.path.normcase(str(path)), info.st_size, info.st_mtime_ns, info.st_ino]

    package = Path(package).resolve(strict=True)
    beside = sorted(p for p in package.parent.iterdir() if p.suffix == package.suffix)
    return _identity('jobs', dict(host=state(host), package=str(package), options=list(map(str, options)), files=list(map(state, beside))))[1]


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


def _store(cache, job, result, temporary):
    """Keep a finished job. What the shared files of the cache hold already is named, not kept a 2nd time."""
    shared = {}
    with ZipFile(temporary, 'w') as archive:
        for path in job.rglob('*'):
            name = path.relative_to(job).as_posix()
            size = path.stat().st_size
            if path.is_file() and path.suffix.lower() == '.dds' and held_dds(cache, digest := _sha(path), size):
                shared[name] = dict(sha256=digest, bytes=size)
            else:
                archive.write(path, name)
        archive.writestr('result.json', json.dumps(dict(job=str(job), result=result, shared=shared)))
    return _sha(temporary)


def project(cache, key, job, produce, pool=None):
    """Stream large jobs to disk. Publish a receipt only after a successful conversion. The pool also writes the cache."""
    if not key:
        return produce(), False
    job = Path(job)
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
                        for name, held in info.get('shared', {}).items():
                            dest = stage / name
                            planned = held_dds(cache, held['sha256'], held['bytes'])
                            if not planned or not dest.resolve().is_relative_to(stage_root):
                                raise ValueError('A shared file of the cached project is gone')
                            dest.parent.mkdir(parents=True, exist_ok=True)
                            stage_shared_dds(planned, dest)
                            os.utime(planned['owned'].with_suffix('.json'))  # used now: cleanup removes what went unused the longest first
                        result = json.loads(rebase(json.dumps(info['result']).encode(), old, str(job)))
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
                    store = (cache, Path(job), result, temporary)
                    digest = pool.submit(_store, *store).result() if pool else _store(*store)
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

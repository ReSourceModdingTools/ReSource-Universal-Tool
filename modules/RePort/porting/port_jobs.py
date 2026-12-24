"""Cache immutable converter projects before downstream editing and packing."""

from contextlib import contextmanager
import json
import os
from pathlib import Path
import shutil
from tempfile import TemporaryDirectory
import time
from zipfile import ZipFile, BadZipFile

from batch_work_cache import _atomic, _identity, _lock, _receipt, _sha


def fingerprint(files, root):
    # Hashing releases the GIL; bounded threads keep the mapping in input order.
    from porting_core import _ordered_io

    files = [p for p in files if p.is_file()]
    return dict(zip((p.relative_to(root).as_posix() for p in files), _ordered_io(_sha, files)))


def converter_version():
    root = Path(__file__).resolve().parent
    files = list(root.glob('port*.py'))
    for folder in ('resource_model', 'shader_tool', 'packing_tool'):
        files.extend(
            p
            for p in (root / folder).rglob('*')
            if p.suffix.lower() in {'.py', '.hlsl', '.hlsli', '.msw', '.uber', '.json'}
        )
    version = fingerprint(files, root)
    if os.name == 'nt':
        compiler = Path(os.environ['SystemRoot']) / 'System32/d3dcompiler_47.dll'
        if compiler.is_file():
            version['d3dcompiler_47.dll'] = _sha(compiler)
    return _identity('converter', version)[1]


class JobKeys:
    def __init__(self, cache, options):
        self.cache = cache
        self.options = options
        self.version = converter_version() if cache else None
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
            from resource_model.source_project import resolve_libraries

            if libraries is None:
                libraries = resolve_libraries(source)
            data['libraries'] = {name: _sha(path) for name, path in libraries.items()}
            data['companions'] = fingerprint(
                (
                    path.with_suffix(ext)
                    for path in (source, *libraries.values())
                    for ext in ('.dx11.vtx', '.dx90.vtx', '.vtx', '.vvd', '.vvc', '.ani', '.phy')
                ),
                root,
            )
            # The ported physics text holds the ported piece paths, which follow the content of each piece.
            data['break_pieces'] = (
                {
                    name: _sha(path) if path else None
                    for name, path in source_pieces(
                        source, ragdoll_only=self.options.get('physics_mode', 'omit') == 'omit'
                    )[0].items()
                }
            )
            data['model'] = {
                k: v for k, v in self.options.items() if k.startswith('model_') or k == 'animation_projects'
            }
            if self.external is None:
                from resource_model.surface_catalog import load_surface_catalog

                external = []
                for k, v in data['model'].items():
                    if v and k.endswith('_manifest'):
                        engine = 'titanfall2' if 'source' in k else 'apex-s3'
                        external.append(load_surface_catalog(v, engine_profile=engine)['inputs'])
                    elif v and k.endswith('_cache'):
                        external.append(self.tree(v))
                for path in self.options.get('animation_projects', []):
                    path = Path(path)
                    external.append(self.tree(path))
                    if path.name == 'build.json':
                        external.append(self.tree(path.parent / json.loads(path.read_bytes())['assetsDir']))
                    elif path.name == 'conversion.json':
                        external.append(self.tree(path.parent))
                self.external = external
            data['external'] = self.external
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
    """Group jobs ending in input byte count by their safe process grant."""
    from resource_model.concurrency import resolve_execution

    # Keep outliers out of the regular batch so they cannot serialize all other work.
    groups = {}
    grants = {}
    for task in tasks:
        workers = resolve_execution(None, 'process', len(tasks), task[-1])['workers']
        if worker_limit is not None:
            workers = min(workers, worker_limit)
        if os.name == 'nt':
            workers = min(workers, 61)  # Windows ProcessPoolExecutor limit.
        # Bucket similar sizes for pool reuse, but retain the smallest real
        # CPU/RAM grant in each group (e.g. 12 available workers can use 12).
        bucket = workers.bit_length()
        groups.setdefault(bucket, []).append(task)
        grants[bucket] = min(grants.get(bucket, workers), workers)
    for bucket, group in groups.items():
        yield min(grants[bucket], len(group)), group


def rebase(raw, old, new):
    # Preserve whitespace, encoding and line endings in converter-authored JSON.
    for a, b in ((Path(old), Path(new)), (Path(old).parent, Path(new).parent)):
        for fmt in (str, Path.as_posix):
            raw = raw.replace(json.dumps(fmt(a))[1:-1].encode(), json.dumps(fmt(b))[1:-1].encode())
    return raw


def project(cache, key, job, produce):
    """Stream large jobs to disk. Publish a receipt only after a successful conversion."""
    if not key:
        return produce(), False
    folder = cache / 'jobs'
    folder.mkdir(parents=True, exist_ok=True)
    blob = folder / (key + '.bin')
    receipt = folder / (key + '.json')
    with _lock(folder / (key + '.lock')):
        previous = _receipt(receipt)
        hit = False
        with TemporaryDirectory(dir=folder) as temp:
            stage = Path(temp) / 'project'
            if previous.get('key') == key and blob.is_file() and _sha(blob) == previous.get('sha256'):
                try:
                    with ZipFile(blob) as archive:
                        info = json.loads(archive.read('result.json'))
                        old = info['job']
                        stage_root = stage.resolve()
                        for member in archive.infolist():
                            if member.filename == 'result.json':
                                continue
                            dest = stage / member.filename
                            if not dest.resolve().is_relative_to(stage_root):
                                raise ValueError('Unsafe cached project path')
                            if member.is_dir():
                                dest.mkdir(parents=True, exist_ok=True)
                                continue
                            dest.parent.mkdir(parents=True, exist_ok=True)
                            with archive.open(member) as src, dest.open('xb') as out:
                                if dest.suffix == '.json':
                                    out.write(rebase(src.read(), old, str(job)))
                                else:
                                    shutil.copyfileobj(src, out)
                        result = json.loads(rebase(json.dumps(info['result']).encode(), old, str(job)))
                except (BadZipFile, KeyError, ValueError, TypeError):
                    pass
                else:
                    if stage.exists():
                        stage.rename(job)
                    hit = True
            if not hit:
                result = produce()
                temporary = Path(temp) / 'job.bin'
                with ZipFile(temporary, 'w') as archive:
                    archive.writestr('result.json', json.dumps(dict(job=str(job), result=result)))
                    for path in job.rglob('*'):
                        archive.write(path, path.relative_to(job).as_posix())
                os.replace(temporary, blob)
            record = dict(
                identity=dict(schema='resource-work-cache-v1', namespace='jobs'),
                key=key,
                bytes=blob.stat().st_size,
                sha256=previous['sha256'] if hit else _sha(blob),
                last_access_utc_seconds=time.time(),
            )
            for name, increment in [('hits', hit), ('misses', not hit), ('invalidations', bool(previous) and not hit)]:
                count = previous.get(name, 0)
                record[name] = (count if type(count) is int else 0) + int(increment)
            _atomic(receipt, json.dumps(record).encode())
            return result, hit

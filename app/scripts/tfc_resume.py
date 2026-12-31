"""Ordered checkpoints for the TF|2 recipe route. Only driver-owned paths are cleared."""

from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from hashlib import sha256
import json
import os
from pathlib import Path
import shutil
import stat
from uuid import uuid4
import sys
from time import perf_counter

from tfc_pipeline import RESUME_STAGES
from universal_cleanup import atomic
from universal_pipeline import producer_recipe, producer_source, read, recipe_fingerprint

# Helpers used indirectly by the route, outside the producer's dispatch module.
_INDIRECT = {
    'convert-materials': (
        'modules/RePort/porting/shader_tool/converter-prototype/import_compatible_wld.py',
        'modules/RePort/porting/shader_tool/converter-prototype/import_cut_color_wld.py',
    ),
    'convert-tf2-s3-entities': ('map_world_collision_convex.py', 'tfc_volumes.py'),
    'assemble-entities': (
        'tfc_gameplay.py',
        'tfc_volumes.py',
        'universal_map_tf2_s3_entities.py',
        'map_world_collision_partition.py',
        'map_world_collision_convex.py',
        'map_rebuild_collision_provider.py',
    ),
    'prepare-audio': ('tfc_volumes.py',),
}
_COLLISION = (
    'map_world_collision_target.py',
    'map_world_collision_convex.py',
    'map_world_collision_props.py',
    'map_world_collision_bsp.py',
    'map_rebuild_collision_provider.py',
    'map_collision_contents_policy.py',
)


def _remove_read_only(function, path, _error):
    # Shared textures are hardlinked read-only; clear the flag and retry the delete.
    os.chmod(path, 0o666)
    function(path)


# Serialize disk cleanup alongside conversion and drain it at normal interpreter exit.
# Detached Python processes can outlive the workspace or fail silently in a bundled host.
_CLEANUP = ThreadPoolExecutor(max_workers=1, thread_name_prefix='rut-cleanup')


def _discard(target):
    try:
        shutil.rmtree(target, onexc=_remove_read_only)
    except FileNotFoundError:
        pass  # The owning workspace may already have been removed.
    except OSError as exc:
        print(f'[RUT] Unable to remove retired stage {target}: {exc}', file=sys.stderr, flush=True)


def checksum(value):
    return sha256(json.dumps(value, sort_keys=True, separators=(',', ':')).encode()).hexdigest()


def manifest(paths):
    """Fold sorted file identities into a compact manifest without rereading GB of payloads."""
    result = {}
    for path in paths:
        if path.name in result:
            raise ValueError(f'Duplicate stage output name {path.name}')
        try:
            info = path.stat(follow_symlinks=False)
        except FileNotFoundError as exc:
            raise ValueError(f'Missing stage output {path}') from exc
        if stat.S_ISLNK(info.st_mode) or getattr(info, 'st_file_attributes', 0) & 0x400:
            raise ValueError(f'Redirected stage output {path}')
        if stat.S_ISREG(info.st_mode):
            result[path.name] = [info.st_size, info.st_mtime_ns]
            continue
        if not stat.S_ISDIR(info.st_mode):
            raise ValueError(f'Missing stage output {path}')
        tree = sha256()
        count = size = 0

        def visit(folder, prefix=''):
            nonlocal count, size
            with os.scandir(folder) as entries:
                for entry in sorted(entries, key=lambda e: e.name):
                    info = entry.stat(follow_symlinks=False)
                    if stat.S_ISLNK(info.st_mode) or getattr(info, 'st_file_attributes', 0) & 0x400:
                        raise ValueError(f'Redirected stage output {entry.path}')
                    name = prefix + entry.name
                    if stat.S_ISDIR(info.st_mode):
                        visit(entry.path, name + os.sep)
                    elif stat.S_ISREG(info.st_mode):
                        count += 1
                        size += info.st_size
                        # Keep json.dumps([name, size, mtime_ns]) byte-compatible.
                        quoted = json.encoder.encode_basestring_ascii(name)
                        tree.update(f'[{quoted}, {info.st_size}, {info.st_mtime_ns}]'.encode('ascii'))
                    else:
                        raise ValueError(f'Unsupported stage output {entry.path}')

        visit(path)
        if not count:
            raise ValueError(f'Empty stage output {path}')
        result[path.name] = dict(files=count, bytes=size, sha256=tree.hexdigest())
    return result


class Checkpoints:
    def __init__(self, root, inputs, host, force):
        self.root = root
        self.host = host
        self.inputs = inputs
        self.force = RESUME_STAGES.index(force) if force else len(RESUME_STAGES)
        self.previous = None
        self.directory = root / '.tfc'
        self.directory.mkdir(exist_ok=True)
        self.check(self.directory)
        self.versions = {}
        self.verbose = False

    def check(self, path):
        if self.root not in path.parents or path.resolve() != path:
            raise ValueError(f'Unsafe conversion output {path}')

    def clear(self, path):
        self.check(path)
        if path.is_dir():
            # Large stage outputs (multi-GB porting trees) take minutes to delete file by file.
            # Move them aside instantly and queue cleanup under a unique name.
            trash = self.root / '.tfc' / 'trash'
            trash.mkdir(exist_ok=True)
            self.check(trash)
            target = trash / uuid4().hex
            try:
                os.replace(path, target)
            except OSError:
                shutil.rmtree(path, onexc=_remove_read_only)
                return
            _CLEANUP.submit(_discard, target)
        else:
            if path.exists():
                os.chmod(path, 0o666)
            path.unlink(missing_ok=True)

    def version(self, tool, action):
        key = tool, action
        if key not in self.versions:
            self.versions[key] = producer_recipe(tool, [action], self.host)['sha256']
        return self.versions[key]

    def reusable(self, marker, name, fingerprint, outputs, temporary):
        try:
            saved = read(marker)
            if (
                not isinstance(saved, dict)
                or saved.get('stage') != name
                or saved.get('status') != 'done'
                or saved.get('fingerprint') != fingerprint
                or saved.get('retained', saved.get('outputs')) != manifest(outputs)
            ):
                return False
            if temporary:
                candidate, cleanup = temporary
                if candidate.exists():
                    if saved.get('temporary') != manifest([candidate]):
                        return False
                else:
                    self.check(cleanup)
                    receipt = read(cleanup) if cleanup.is_file() else None
                    if not isinstance(receipt, dict) or receipt.get('status') != 'removed':
                        return False
            self.previous = checksum([self.previous, name, saved['outputs'], saved.get('temporary')])
            return True
        except (OSError, ValueError):
            return False

    def release(self, name, outputs, paths, consumers):
        """Delete a finished producer's payloads once its listed consumers are done.

        The checkpoint keeps the original output manifest for the resume chain and
        records what remains, so later resumes still reuse the producer. A consumer
        that must rerun against released payloads fails loudly instead of guessing."""
        marker = self.directory / (name + '.json')
        saved = read(marker) if marker.is_file() else None
        if not isinstance(saved, dict) or saved.get('status') != 'done':
            return 0
        targets = [p for p in paths if p.exists()]
        if not targets:
            return 0
        freed = 0
        for path in targets:
            self.check(path)
            if path.is_file():
                freed += path.stat().st_size
            else:
                freed += sum(f.stat().st_size for f in path.rglob('*') if f.is_file())
            self.clear(path)
        released = saved.get('released') or dict(paths=[], consumers=[])
        released['paths'] = sorted({*released['paths'], *(str(p.relative_to(self.root)) for p in targets)})
        released['consumers'] = sorted({*released['consumers'], *consumers})
        saved.update(retained=manifest(outputs), released=released)
        atomic(marker, saved)
        print(f'[RUT] {name} released {freed/2**30:.2f} GiB after {", ".join(consumers)}', file=sys.stderr, flush=True)
        return freed

    def _released_inputs(self, name):
        index = RESUME_STAGES.index(name)
        for marker in self.directory.glob('*.json'):
            try:
                saved = read(marker)
            except (OSError, ValueError):
                continue
            if (
                isinstance(saved, dict)
                and saved.get('status') == 'done'
                and saved.get('stage') in RESUME_STAGES
                and RESUME_STAGES.index(saved['stage']) < index
                and name in (saved.get('released') or {}).get('consumers', ())
            ):
                raise ValueError(
                    f'{name} must rerun but {saved["stage"]} outputs it reads were released; '
                    f'resume with --from-stage {saved["stage"]}'
                )

    @contextmanager
    def stage(self, name, outputs, *, clean=(), tool='maps', argv=(), code=(), complete=None, temporary=None):
        """Report checkpoint work on stderr while preserving the original boolean yield."""
        started = perf_counter()
        print(f'[RUT] {name} started', file=sys.stderr, flush=True)
        status = 'failed'
        try:
            if name in _INDIRECT:
                code = (*code, *_INDIRECT[name])
            if tool == 'native-analysis' and argv and argv[0] == 'bsp-collision':
                code = (*code, *_COLLISION)
            if getattr(self, 'verbose', False) and all(
                isinstance(seq, (list, tuple)) for seq in (argv, outputs, clean, code)
            ):
                self._details(name, tool, argv, code, outputs, clean, temporary)
            status = yield from self._stage(name, outputs, clean, tool, argv, code, complete, temporary)
        finally:
            elapsed = perf_counter() - started
            print(f'[RUT] {name} {status} ({elapsed:.2f}s)', file=sys.stderr, flush=True)

    def _details(self, name, tool, argv, code, outputs, clean, temporary):
        # Diagnostics must not change admission, consume iterators or invalidate a checkpoint.
        try:
            from universal_resources import cpu_count, handed_down

            capacity = cpu_count()
            threads = handed_down(os.environ.get('RESOURCE_UNIVERSAL_CPU_LIMIT'), capacity, 'Inherited CPU limit', capacity)
            selectors = sum(
                isinstance(arg, str)
                and arg.partition('=')[0] in ('--guid', '--match', '--name-exact', '--conversion-receipt')
                for arg in argv
            )
            print(
                f'[RUT] {name} tool={tool} CPU allowance={threads} '
                f'arguments={len(argv)} selectors={selectors} dependency files={len(code)} '
                f'outputs={len(outputs)}',
                file=sys.stderr,
                flush=True,
            )
            for path in outputs:
                print(f'[RUT] {name} output {path}', file=sys.stderr, flush=True)
            if temporary:
                print(f'[RUT] {name} staging {temporary[0]}', file=sys.stderr, flush=True)
            for path in clean:
                if str(path).lower().endswith('.log'):
                    print(f'[RUT] {name} log {path}', file=sys.stderr, flush=True)
        except (AttributeError, ImportError, OSError, TypeError, ValueError):
            pass

    def _stage(self, name, outputs, clean, tool, argv, code, complete, temporary):
        """Yield True to run and return the checkpoint disposition."""
        index = RESUME_STAGES.index(name)
        marker = self.directory / (name + '.json')
        paths = [*outputs, *clean]
        if temporary:
            paths.append(temporary[0])
        for path in paths:
            self.check(path)
        version = self.version(tool, argv[0] if argv else name)
        extra = recipe_fingerprint(map(producer_source, code))['sha256'] if code else None
        fingerprint = checksum([self.inputs, name, version, extra, argv, self.previous])
        if (
            index < self.force
            and marker.is_file()
            and self.reusable(marker, name, fingerprint, outputs, temporary)
        ):
            yield False
            return 'reused'
        # Fold all earlier outputs into the chain. An unchanged intervening stage
        # must not hide a changed input still consumed by a later stage.
        self._released_inputs(name)
        marker.unlink(missing_ok=True)
        (self.root / 'conversion.json').unlink(missing_ok=True)
        for path in paths:
            self.clear(path)
        yield True
        if complete and not complete():
            return 'partial'
        outputs = manifest(outputs)
        record = dict(stage=name, status='done', fingerprint=fingerprint, outputs=outputs)
        if temporary:
            record['temporary'] = manifest([temporary[0]])
        atomic(marker, record)
        self.previous = checksum([self.previous, name, outputs, record.get('temporary')])
        return 'finished'

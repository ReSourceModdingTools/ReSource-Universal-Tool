"""External RePak and ReSource ReSearch adapters; no dependency source is bundled.

Uses the authored ReSource Asset Packing Tool backend. Structural validation
does not establish in-game compatibility. ReSource ReSearch/RePak authors retain all
credit for their external tools.
"""

from pathlib import Path
import collections
import concurrent.futures as futures
import copy
from contextlib import contextmanager
from contextvars import copy_context
from functools import lru_cache
import csv
import errno
import hashlib
from itertools import islice
import json
import os
import queue
import re
import shutil
import struct
import subprocess
import threading
import tempfile
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402
from rut_paths import extended_path  # noqa: E402
import rut_job_log  # noqa: E402

if (_packing := str(rut_paths.ROOT / 'modules/RePackage/packing')) not in sys.path:
    sys.path.insert(0, _packing)
from resource_model.format_profiles import rpak_header
import time
import zlib

import asset_inspection
import manifest_core
import rut_scratch
import rut_streams


def _emit(callback, message, verbose=False):
    if callback:
        callback({'kind': 'log', 'message': str(message), 'verbose': verbose})


def _cancelled(cancel):
    return cancel is not None and cancel.is_set()


def _executable(path, label):
    if not path or not Path(path).is_file():
        raise ValueError('Locate ' + label + ' in Dependencies before continuing.')
    return str(Path(path).resolve())


@lru_cache(maxsize=None)
def _packer_name(path, modified):
    result = subprocess.run(
        [path, '--version'],
        capture_output=True,
        text=True,
        errors='replace',
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )
    return result.stdout.split(' ')[0].strip() if result.returncode == 0 else ''


def _reads_only(exe):
    """Whether this packer is RUT's own, which only reads its inputs. Any other one gets its own copies."""
    try:
        return _packer_name(str(exe), Path(exe).stat().st_mtime_ns) == 'RePackage'
    except OSError:
        return False


@contextmanager
def _short_workspace():
    parent = Path(tempfile.gettempdir()).resolve()
    root = rut_scratch.own(rut_scratch.make('rpt-', parent)).resolve()
    if root.parent != parent or not root.name.startswith('rpt-'):
        raise RuntimeError('Could not establish an owned temporary workspace.')
    try:
        yield root
    finally:
        if root.exists():
            if root.resolve() != root or root.parent != parent:
                raise RuntimeError('Temporary workspace changed; recursive cleanup refused.')
            rut_scratch.remove(root)


def _map_io(operation, items):
    """Keep ordered results and a bounded queue within the worker's CPU grant.

    A thread takes its share of a batch at once: handing over 1 file costs more than asking Windows about it."""
    workers = _io_workers()
    pending = iter(items)
    batch = list(islice(pending, workers * 8))
    if workers == 1 or len(batch) < 8:
        yield from map(operation, batch)
        yield from map(operation, pending)
        return
    context = copy_context()

    def run(share):
        results = []
        for item in share:
            try:
                results.append((operation(item), None))
            except Exception as error:
                results.append((None, error))
                break  # The caller stops at this item.
        return results

    with futures.ThreadPoolExecutor(max_workers=workers) as pool:
        while batch:
            shares = [batch[first::workers] for first in range(min(workers, len(batch)))]
            done = list(pool.map(lambda share: context.copy().run(run, share), shares))
            for index in range(len(batch)):
                result, error = done[index % workers][index // workers]
                if error is not None:
                    raise error
                yield result
            batch = list(islice(pending, workers * 8))


def real_paths():
    """A function like Path.resolve() for the many files of a tree. Asking Windows about 1 file costs about as much as
    listing its folder: a folder that is asked about again is listed once, and says which of its entries are links."""
    folders = {}

    def real(path):
        path = Path(path)
        if not path.name or path.name == '..':
            return path.resolve()
        parent = str(path.parent)
        if parent not in folders:
            folders[parent] = [path.parent.resolve(), None]
            linked = path.is_symlink() or path.is_junction()
        else:
            folder = folders[parent]
            if folder[1] is None:
                folder[1] = _links(parent)
            linked = os.path.normcase(path.name) in folder[1]
        return path.resolve() if linked else folders[parent][0] / path.name

    return real


def _links(folder):
    try:
        with os.scandir(folder) as entries:
            return {os.path.normcase(entry.name) for entry in entries if entry.is_symlink() or entry.is_junction()}
    except FileNotFoundError:
        return set()


def tree_files(folder, *, without=(), links='refuse'):
    """Every file below a folder, except in the folders named in without. A link is refused, or left out with 'skip'."""
    folders = [str(folder)]
    while folders:
        with os.scandir(folders.pop()) as entries:
            for entry in entries:
                if entry.is_symlink() or entry.is_junction():
                    if links == 'skip':
                        continue
                    raise ValueError('A link is not accepted here: ' + entry.path)
                if entry.is_dir():
                    if entry.name not in without:
                        folders.append(entry.path)
                else:
                    yield Path(entry.path)


def _publish_whole(source, target):
    """Move a finished folder to a place that does not exist yet with 1 rename. None: it has to go file by file."""
    if os.path.lexists(target):
        return None
    files, folders = [], [source]
    while folders:
        with os.scandir(folders.pop()) as entries:
            for entry in entries:
                if entry.is_symlink() or entry.is_junction():
                    raise ValueError('Generated output leaves its temporary directory.')
                if entry.is_dir():
                    folders.append(entry.path)
                elif entry.name == 'rsx_cache_db.bin':
                    return None
                else:
                    files.append(entry.path)
    if not files:
        return None
    target.parent.mkdir(parents=True, exist_ok=True)
    try:
        os.rename(source, target)
    except OSError:
        return None  # Another drive, or something still has a file open.
    return [target / os.path.relpath(path, source) for path in files]


def _publish_tree(source, target):
    """Move only generated workspace output and never replace an existing file."""
    source, target = Path(source).resolve(), Path(target).resolve()
    moved = _publish_whole(source, target)
    if moved is not None:
        return moved
    created = []
    lock = threading.Lock()

    def planned_files():
        # Create each parent once on the coordinator. Resolving a missing
        # directory while another thread creates it races on Windows.
        ready = set()
        for path in source.rglob('*'):
            if path.is_symlink() or not path.resolve().is_relative_to(source):
                raise ValueError('Generated output leaves its temporary directory.')
            if not path.is_file() or path.name == 'rsx_cache_db.bin':
                continue
            destination = target / path.relative_to(source)
            parent = destination.parent
            if parent not in ready:
                if not parent.resolve().is_relative_to(target):
                    raise ValueError('Published output leaves its selected directory.')
                parent.mkdir(parents=True, exist_ok=True)
                ready.add(parent)
            yield path, destination

    def publish(item):
        path, destination = item
        if not destination.resolve().is_relative_to(target):
            raise ValueError('Published output leaves its selected directory.')
        if destination.exists():
            raise FileExistsError('Published file already exists: ' + str(destination))
        try:
            # The workspace is deleted next, so its files move there whole.
            os.rename(path, destination)
            with lock:
                created.append(destination)
            return destination
        except FileExistsError:
            raise
        except OSError:
            pass  # Another drive: copy, then compare.
        expected = hashlib.sha256()
        with path.open('rb') as original, destination.open('xb') as output:
            with lock:
                created.append(destination)
            for data in iter(lambda: original.read(1024 * 1024), b''):
                output.write(data)
                expected.update(data)
        if _sha256(destination) != expected.hexdigest():
            raise RuntimeError('Published file hash mismatch: ' + str(destination))
        return destination

    try:
        return rut_scratch.by_folder(publish, planned_files(), lambda item: item[1])
    except Exception:
        # Worker shutdown completes before cleanup, including failed writes.
        for path in created:
            if path.resolve().is_relative_to(target):
                path.unlink(missing_ok=True)
        raise


def run_external(args, cwd, log_path, emit=None, cancel=None, timeout=None, argv0=None, environment=None, answer=False):
    """Run only the specified executable, without a shell or visible console. answer: it prints data, not messages."""
    if _cancelled(cancel):
        raise RuntimeError('Port cancelled.')
    args = [str(a) for a in args]
    cwd = Path(cwd).resolve()
    cwd.mkdir(parents=True, exist_ok=True)
    log_path = Path(log_path)
    log_path.parent.mkdir(parents=True, exist_ok=True)
    _emit(emit, 'Starting ' + Path(args[0]).name)
    _emit(emit, subprocess.list2cmdline(args), True)
    flags = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
    messages = queue.Queue()
    started = time.monotonic()
    launch_args = list(args)
    if argv0 is not None:
        launch_args[0] = argv0
    process = subprocess.Popen(
        launch_args,
        executable=args[0] if argv0 is not None else None,
        cwd=str(cwd),
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        creationflags=flags,
        env=environment,
    )

    def reader():
        try:
            for line in iter(lambda: process.stdout.readline(65536), b''):
                messages.put(line)
        finally:
            messages.put(None)

    thread = threading.Thread(target=reader, daemon=True)
    thread.start()
    output, printed, characters = [], 0, 0
    done = False
    try:
        with log_path.open('wb') as log:
            while not done or process.poll() is None:
                if _cancelled(cancel):
                    raise RuntimeError('Port cancelled.')
                if timeout is not None and time.monotonic() - started > timeout:
                    raise RuntimeError(Path(args[0]).name + ' timed out. See ' + str(log_path))
                try:
                    line = messages.get(timeout=0.1)
                except queue.Empty:
                    continue
                if line is None:
                    done = True
                else:
                    log.write(line)
                    log.flush()
                    text = line.decode('utf-8', errors='replace').rstrip()
                    output.append(text)
                    printed += 1
                    if not answer:
                        # A line longer than 1 read, or JSON, is an answer for a program: its size is enough.
                        whole = line.endswith(b'\n')
                        if characters or not whole and len(line) == 65536 or rut_job_log.is_data(text):
                            characters += len(text)
                            if whole:
                                rut_job_log.write('out', f'{characters} characters of data', process.pid, visible=False)
                                characters = 0
                        elif text:
                            rut_job_log.write('out', text, process.pid, visible=False)
                    with rut_job_log.quiet():
                        _emit(emit, text, True)
        if answer or characters:
            size = f'{printed} lines of data' if answer else f'{characters} characters of data'
            rut_job_log.write('out', size, process.pid, visible=False)
        result = process.wait(timeout=5)
        if result:
            tail = '\n'.join(output[-8:])[-4000:]
            raise RuntimeError(
                Path(args[0]).name
                + ' failed (exit '
                + str(result)
                + '). See '
                + str(log_path)
                + ('\n' + tail if tail else '')
            )
        return '\n'.join(output)
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=3)
        thread.join(timeout=2)
        if process.stdout:
            process.stdout.close()


def inspect_file(path, pak_version=8):
    return asset_inspection.inspect(path, pak_version)


def discover_manifest(asset_root, files, output_dir, name, pak_version=8):
    """Return a validated build map plus explicit unresolved-reference warnings."""
    state = manifest_core.initial()
    state.update(
        name=name,
        version=pak_version,
        assetsDir=str(Path(asset_root).resolve()),
        outputDir=str(Path(output_dir).resolve()),
        **{k: v.format(name=name) for k, v in manifest_core.RPAK['stream_files'].items()},
    )
    manifest_core.add(state, [str(Path(p).resolve()) for p in files])
    manifest_core.discover(state, map_io=_map_io)
    if state['messages']:
        raise ValueError('Some selected assets could not be included:\n' + '\n'.join(state['messages']))
    data = manifest_core.manifest(state, map_io=_map_io)
    warnings = list(state['messages'])
    for entry in state['entries']:
        warnings.extend(entry['_path'] + ': ' + warning for warning in entry['warnings'])
    return data, warnings


_packing_validation_cache = collections.OrderedDict()
_packing_validation_lock = threading.Lock()


def _packing_validation_key(manifest_path, root):
    document = json.loads(Path(manifest_path).read_text(encoding='utf-8-sig'))
    return (str(root), hashlib.sha256(json.dumps(document, sort_keys=True, separators=(',', ':')).encode()).hexdigest())


def _file_identity(path):
    s = path.stat()
    return (s.st_dev, s.st_ino, s.st_size, s.st_mtime_ns, s.st_ctime_ns)


def _packing_directories(paths, root, discovery_dirs=()):
    directories = {root}
    for raw in discovery_dirs:
        parent = Path(raw).resolve()
        if not parent.is_relative_to(root):
            continue
        while not parent.is_dir():
            parent = parent.parent
        directories.add(parent)
    for path in paths:
        parent = path.parent
        # Ancestors of an already recorded directory were validated with it.
        while parent != root and parent not in directories:
            if not parent.is_relative_to(root):
                raise ValueError('Packing directory leaves the declared root')
            directories.add(parent)
            parent = parent.parent
    return {path: _file_identity(path) for path in directories}


def _io_workers():
    # This adapter also ships standalone without the Universal scheduler.
    cpus = getattr(os, 'process_cpu_count', os.cpu_count)() or 1
    limit = os.environ.get('RESOURCE_UNIVERSAL_CPU_LIMIT', 'auto')
    if limit not in ('', 'auto'):
        cpus = min(cpus, int(limit))
    return max(1, cpus)


def _packing_identities(paths):
    """What each checked file is: volume, file number, size and times. A write changes them."""
    return dict(zip(paths, _map_io(_file_identity, paths)))


def _cached_packing_sources(key):
    with _packing_validation_lock:
        entry = _packing_validation_cache.get(key)
    if entry is None:
        return None
    try:
        files, directories = entry
        if any(_file_identity(path) != identity for path, identity in directories.items()):
            raise ValueError('Packing source directory changed')
        if _packing_identities(files) != files:
            raise ValueError('Packing source files changed')
        return sorted(files)
    except (OSError, ValueError):
        with _packing_validation_lock:
            _packing_validation_cache.pop(key, None)
        return None  # Changed inputs receive the complete checks again.


def prepare_packing_inputs(manifest_path, asset_root, *, view=None):
    """Validate once and remember in-process evidence for immediate packing.

    No on-disk receipt can enable this fast path. Reuse requires identical
    manifest and file identities, plus unchanged companion dirs. view: what the
    caller already read of this project since its files were written.
    """
    return _packing_sources(manifest_path, Path(asset_root).resolve(strict=True), _remember=True, view=view)


def _packing_sources(manifest_path, asset_root, *, _remember=False, _usage=None, view=None):
    """Select declared assets, discovered references and their known companions.

    Never crawl an arbitrary asset root just because it was chosen in a manifest.
    Settings sublayouts are source companions rather than separately packed assets.
    """
    key = _packing_validation_key(manifest_path, asset_root)
    if not _remember:
        cached = _cached_packing_sources(key)
        if cached is not None:
            if _usage is not None:
                _usage.update(validationReused=True, checkedInputFiles=len(cached))
            return cached
    if _usage is not None:
        _usage['validationReused'] = False
    paths = view or manifest_core.View()  # the identities below prove that nothing changed meanwhile
    state = manifest_core.open_manifest(manifest_core.initial(), manifest_path, map_io=_map_io, view=paths)
    manifest_core.discover(state, map_io=_map_io, view=paths)
    selected = set()

    def resolve_source(raw):
        try:
            return paths.inside(raw, asset_root)
        except ValueError:
            raise ValueError('Packing source leaves its declared asset root: ' + str(raw)) from None

    def add(resolved):
        selected.add(resolved)
        return resolved

    def entry_sources(entry):
        main = resolve_source(entry['source'])
        files = [main, *(resolve_source(source) for source in entry['companions'])]
        for suffix in manifest_core.SIDECAR_OF:  # Profiled sidecar extensions (scan.sidecar_of).
            neighbor = main.with_suffix(suffix)
            if neighbor != main and paths.is_file(neighbor):
                files.append(resolve_source(neighbor))
        return files, entry['_type'] == 'stlt'

    layouts = []
    for files, layout in map(entry_sources, state['entries']):  # The view already listed their folders.
        for file in files:
            add(file)
        if layout:
            layouts.append(files[0])
    visited = set()
    while layouts:
        main = layouts.pop()
        if main in visited:
            continue
        visited.add(main)
        document = json.loads(main.read_text(encoding='utf-8-sig'))
        for reference in document.get('subLayouts', []):
            if not isinstance(reference, str):
                raise ValueError('Settings sublayout reference is not a path.')
            relative = reference.replace('\\', '/')
            if relative.startswith('/') or ':' in relative or '..' in relative.split('/'):
                raise ValueError('Unsafe settings sublayout source path.')
            child = add(resolve_source((asset_root / relative).with_suffix('.json')))
            add(resolve_source(child.with_suffix('.csv')))
            layouts.append(child)
    selected = sorted(selected)
    identities = _packing_identities(selected) if _remember else None
    directories = _packing_directories(selected, asset_root, state.get('_discovery_dirs', ())) if _remember else None
    errors = manifest_core.problems(state, map_io=_map_io, view=paths)
    if state['messages'] or errors:
        raise ValueError('Packing inputs did not validate:\n' + '\n'.join(state['messages'] + errors))
    # manifest(state) would run every typed inspection a second time here.
    validate_material_texture_slots(manifest_core._manifest_data(state), view=paths)
    validate_models_draw(manifest_core._manifest_data(state), view=paths)
    if _remember:
        from porting_core import validate_dds

        textures = (Path(e['source']) for e in state['entries'] if e['_type'] == 'txtr')
        for _ in _map_io(validate_dds, textures):
            pass
        if _packing_identities(selected) != identities or any(
            _file_identity(p) != identity for p, identity in directories.items()
        ):
            raise ValueError('Packing inputs changed during validation')
        with _packing_validation_lock:
            _packing_validation_cache[key] = (identities, directories)
            _packing_validation_cache.move_to_end(key)
            while len(_packing_validation_cache) > 4:
                _packing_validation_cache.popitem(last=False)
    return selected


def validate_material_texture_slots(manifest, *, view=None):
    """Reject handle arrays shorter than a locally available shader contract.

    RePak reserves the greater of textureSlotCount and highest bind point+1.
    The S3 shader-set loader combines vertex and pixel material inputs. Reading
    beyond that reservation can reinterpret adjacent surface-name bytes as
    texture handles. External shaders remain subject to dependency validation.
    """
    state, paths = {'assetsDir': manifest['assetsDir']}, view or manifest_core.View()
    shaders = {
        _entry_guid(e): manifest_core.source_for(state, e['_path'], 'shds', paths)
        for e in manifest['files']
        if e['_type'] == 'shds'
    }
    cache, capable, present = {}, set(), {}
    checked = 0
    validate_capabilities = None

    def read_material(entry):
        source = manifest_core.source_for(state, entry['_path'], 'matl', paths)
        return source, paths.read_json(source)

    materials = (e for e in manifest['files'] if e['_type'] == 'matl')
    # A caller's view has read them already.
    for source, metadata in (map if view else _map_io)(read_material, materials):
        reference = metadata.get('shaderSet')
        if not reference:
            continue
        if isinstance(reference, int) and not isinstance(reference, bool):
            guid = reference
        elif isinstance(reference, str) and re.fullmatch(r'0x[0-9a-fA-F]{1,16}', reference):
            guid = int(reference, 16)
        elif isinstance(reference, str):
            guid = asset_path_guid(reference)
        else:
            raise ValueError(source.name + ': invalid material shaderSet reference.')
        shader = shaders.get(guid)
        if shader is None:
            route = (
                '%s/0x%016X%s' % (manifest_core.rule('shds', 'root_dir'), guid, manifest_core.RPAK['logical_extension'])
                if isinstance(reference, int) or re.fullmatch(r'0x[0-9a-fA-F]{1,16}', str(reference))
                else reference
            )
            shader = manifest_core.source_for(state, route, 'shds', paths)
        if shader not in present:
            present[shader] = paths.is_file(shader)
        if not present[shader]:
            continue
        # The compiler output, rather than a recipe name, must support both
        # native model draw modes. World/particle contracts are not model ABI.
        if validate_capabilities is None:
            import sys

            converter = str(Path(__file__).parent / 'shader_tool' / 'converter-prototype')
            if converter not in sys.path:
                sys.path.insert(0, converter)
            from model_material_capabilities import validate_model_material_capabilities as validate_capabilities

        # The answer depends on the shader and the material's type only, and many materials share a shader.
        kind = shader, str(metadata.get('shaderType', '')).lower()
        if kind not in capable:
            validate_capabilities(metadata, shader)
            capable.add(kind)
        if shader not in cache:
            with shader.open('rb') as stream:
                header = stream.read(37)
            if len(header) < 37 or header[:5] != b'MSW\x03\x01':
                raise ValueError(str(shader) + ': invalid/truncated shader-set contract.')
            pixel, vertex = struct.unpack_from('<HH', header, 21)
            # RePak stores both stage counts and their S3 sum in bytes.
            if pixel > 255 or vertex > 255 or (manifest.get('version') == 8 and pixel + vertex > 255):
                raise ValueError(str(shader) + ': shader texture-input count exceeds the RePak target field.')
            cache[shader] = pixel + vertex if manifest.get('version') == 8 else max(pixel, vertex)
        textures = metadata.get('$textures', {})
        if not isinstance(textures, dict):
            raise ValueError(str(source) + ': material $textures must be an object.')
        slots = []
        for key in textures:
            if not isinstance(key, str) or not re.fullmatch(r'(?:0[xX][0-9a-fA-F]+|0|[1-9][0-9]*)', key):
                raise ValueError(str(source) + ': invalid texture bind point.')
            slots.append(int(key, 16 if key.lower().startswith('0x') else 10))
        reservation = metadata.get('textureSlotCount', 0)
        if type(reservation) is not int or not 0 <= reservation <= 0xFFFF:  # u16 handle count of the material asset
            raise ValueError(str(source) + ': textureSlotCount must be a whole number from 0 to 65535.')
        allocated = max(reservation, max(slots, default=0) + 1)
        required = cache[shader]
        if allocated < required:
            raise ValueError(
                str(source)
                + ': material allocates %d texture handle slots but its shader set requires %d; set textureSlotCount '
                    'to at least %d.'
                % (allocated, required, required)
            )
        checked += 1
    return {'materials_checked': checked, 'shader_sets_checked': len(cache)}


LINKED_MATERIALS = tuple(f'${name}Material' for name in ('colpass', 'depthShadow', 'depthPrepass', 'depthVSM', 'depthShadowTight'))


def validate_models_draw(manifest, *, view=None):
    """Refuse a model its materials would draw torn: see resource_model.draw_check.

    A material, shader set or rig that is not in the project keeps its part of the model unchecked.
    """
    models = [e for e in manifest['files'] if e['_type'] == 'mdl_']
    if manifest.get('version') != 8 or not models:
        return {'models_checked': 0}
    from resource_model import concurrency, draw_check

    state, paths = {'assetsDir': manifest['assetsDir']}, view or manifest_core.View()
    by_type = {kind: {_entry_guid(e): e for e in manifest['files'] if e['_type'] == kind} for kind in ('matl', 'shds', 'arig')}

    def find(kind, value):
        # 0 is no reference, as a number and as text.
        return by_type[kind].get(_entry_guid({'_path': value})) if value and value != '0x0' else None

    def source(kind, entry):
        path = manifest_core.source_for(state, entry['_path'], kind, paths)
        return path if paths.is_file(path) else None

    materials, shaders = {}, {}

    def material(guid):
        """(what the material's own shader set reads, the materials of its other passes)"""
        if guid not in materials:
            entry = by_type['matl'].get(guid)
            path = source('matl', entry) if entry else None
            data = paths.read_json(path) if path else {}
            shader = find('shds', data.get('shaderSet'))
            path = source('shds', shader) if shader else None
            if path and path not in shaders:
                shaders[path] = draw_check.shader_reads(_shader_abi(path))
            passes = [found for found in (find('matl', data.get(key)) for key in LINKED_MATERIALS) if found]
            materials[guid] = shaders.get(path, {}), [_entry_guid(e) for e in passes]
        return materials[guid]

    def reads(guid):
        own, passes = material(guid)
        found = {name: set(kinds) for name, kinds in own.items()}
        for other in passes:
            for name, kinds in material(other)[0].items():
                found.setdefault(name, set()).update(kinds)
        return found

    jobs, clips = [], {}
    for entry in models:
        model = source('mdl_', entry)
        if model is None or not paths.is_file(model.with_suffix('.vg')):
            continue
        rigs = []
        for rig in filter(None, (find('arig', name) for name in entry.get('$animrigs', ()))):
            guid = _entry_guid(rig)
            if guid not in clips:
                clips[guid] = tuple(manifest_core.source_for(state, name, 'aseq', paths) for name in rig.get('$sequences', ()))
            path = source('arig', rig)
            if path:
                rigs.append((path, clips[guid]))
        wanted = {guid: reads(guid) for guid in draw_check.material_guids(model)}
        jobs.append((model, model.with_suffix('.vg'), wanted, rigs))
    problems = (concurrency.spread(draw_check.problem, jobs) or map(draw_check.problem, jobs)) if jobs else ()
    problems = [text for text in problems if text]
    if problems:
        raise ValueError('\n'.join(problems))
    return {'models_checked': len(jobs)}


def _shader_abi(path):
    converter = str(Path(__file__).parent / 'shader_tool' / 'converter-prototype')
    if converter not in sys.path:
        sys.path.insert(0, converter)
    from shader_abi import inspect_shader_abi

    return inspect_shader_abi(path)


def _pad_static_vertex_groups(staged_models, emit):
    for model in staged_models:
        vg = model.with_suffix('.vg')
        if not vg.is_file():
            continue
        with model.open('rb') as source:
            header = source.read(0xA0)
        if len(header) < 0xA0 or header[:8] != b'IDST\x36\0\0\0':
            continue
        if not struct.unpack_from('<I', header, 0x9C)[0] & 0x10:  # STUDIOHDR_FLAGS_STATIC_PROP
            continue
        with vg.open('r+b') as source:
            if source.read(4) != b'0tVG':
                continue
            length = source.seek(0, os.SEEK_END)
            # RePak declares the aligned stream size for the engine's resident copy.
            padding = -length % 4096
            if padding:
                source.write(bytes(padding))
                _emit(emit, f'Padded staged vertex group {vg.name} by {padding} bytes.', True)


def _publish_packed(source, target, published, cancel):
    """Publish without overwrite; retain inode identity on same-volume moves.

    A moved file needs one final digest, not a copy plus two complete reads.
    Cross-volume publication retains the original streamed copy/readback proof.
    """
    before = source.stat()
    if target.exists():
        raise FileExistsError(target)
    try:
        if os.name == 'nt':
            os.rename(source, target)  # Windows rename never replaces a target.
        else:
            os.link(source, target)  # Atomic no-overwrite publication on POSIX.
            published.append(target)
            source.unlink()
    except OSError as error:
        if error.errno != errno.EXDEV and getattr(error, 'winerror', None) != 17:
            raise
    else:
        if target not in published:
            published.append(target)
        after = target.stat()
        if (before.st_dev, before.st_ino, before.st_size) != (after.st_dev, after.st_ino, after.st_size):
            raise RuntimeError('Moved packed output identity changed: ' + target.name)
        return {'path': target, 'method': 'same-volume-move', 'bytes': after.st_size, 'expectedHash': None}
    expected = hashlib.sha256()
    with source.open('rb') as original, target.open('xb') as destination:
        published.append(target)
        for block in iter(lambda: original.read(1024 * 1024), b''):
            if _cancelled(cancel):
                raise RuntimeError('Port cancelled.')
            destination.write(block)
            expected.update(block)
    return {
        'path': target,
        'method': 'cross-volume-copy',
        'bytes': before.st_size,
        'expectedHash': expected.hexdigest(),
    }


@rut_job_log.tracked('pack', name=lambda manifest, *a, **k: manifest['name'])
def pack(
    manifest,
    repak_exe,
    manifest_path,
    emit=None,
    cancel=None,
    rsx_exe=None,
    *,
    owned_staging=False,
    staging_workers=None,
):
    """Pack with substage timings and bounded parallel staging.

    owned_staging is opt-in ONLY for disposable generated inputs: RePak and
    static-VG alignment may modify them. Original/exported inputs must use the
    default isolated copies. Long paths fall back to isolated short staging.
    """
    if staging_workers is None:
        staging_workers = _io_workers()
    if type(owned_staging) is not bool or type(staging_workers) is not int or staging_workers < 1:
        raise ValueError('Packing requires Boolean staging ownership and at least 1 worker.')
    started = time.perf_counter()
    timings = {'schema': 'resource-packing-timings-v1', 'status': 'running', 'stages': []}

    @contextmanager
    def stage(name):
        at = time.perf_counter()
        row = {'name': name, 'status': 'running'}
        try:
            with rut_job_log.item('packing', name):
                yield
        except BaseException as error:
            row.update(status='failed', error=str(error))
            timings.update(status='failed', error=str(error))
            raise
        else:
            row['status'] = 'passed'
        finally:
            row['seconds'] = time.perf_counter() - at
            timings['stages'].append(row)
            timings['totalSeconds'] = time.perf_counter() - started
            (manifest_path.parent / 'packing-timings.json').write_text(
                json.dumps(timings, indent=2) + '\n', encoding='utf-8'
            )
            _emit(emit, f"Packing: {name}: {row['seconds']:.3f}s ({row['status']})", True)

    exe = _executable(repak_exe, 'RePak.exe')
    manifest_path = Path(manifest_path).resolve()
    manifest_path.parent.mkdir(parents=True, exist_ok=True)
    output = Path(manifest['outputDir']).resolve()
    output.mkdir(parents=True, exist_ok=True)
    name = manifest['name']
    if not re.fullmatch(r'[A-Za-z0-9_-]+', name):
        raise ValueError('Invalid package name.')
    package = output / (name + manifest_core.RPAK['package_extension'])
    asset_root = Path(manifest['assetsDir']).resolve(strict=True)
    if not asset_root.is_dir():
        raise ValueError('Manifest asset root is not a directory.')
    # A port always uses a fresh output set; never confuse old outputs with success.
    candidates = [output / (name + ext) for ext in manifest_core.RPAK['build_outputs']]
    for key in ['streamFileMandatory', 'streamFileOptional']:
        if manifest.get(key):
            candidates.append(output / Path(manifest[key].replace('\\', '/')).name)
    if manifest.get('streamFileMandatory'):
        candidates.append(
            (output / Path(manifest['streamFileMandatory'].replace('\\', '/')).name).with_suffix('.starmap')
        )
    if any(p.exists() for p in candidates):
        raise ValueError('Packing output already exists. Choose a fresh output folder or package name.')
    for key in ['streamFileMandatory', 'streamFileOptional']:
        reference = str(manifest.get(key, '')).replace('\\', '/')
        if reference and (reference.startswith('/') or ':' in reference or '..' in reference.split('/')):
            raise ValueError('STARPAK references must be engine-relative paths.')
    if len({p.name.casefold() for p in candidates}) != len(candidates):
        # The usual .starmap derived from the mandatory stream shares the package
        # stem, so duplicates of that same expected path are harmless.
        unique = {p.name.casefold(): p for p in candidates}
        candidates = list(unique.values())
    manifest_path.write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    with stage('input-discovery-and-validation'):
        selected_sources = _packing_sources(manifest_path, asset_root, _usage=timings)
    # Staging needs short paths; a nested TEMP (e.g. set by a host app) can exceed them, so use the
    # shorter of TEMP and the user's standard temp folder.
    temp_roots = [Path(tempfile.gettempdir()).resolve()]
    if os.environ.get('LOCALAPPDATA'):
        standard = (Path(os.environ['LOCALAPPDATA']) / 'Temp').resolve()
        if standard.is_dir():
            temp_roots.append(standard)
    temporary_parent = min(temp_roots, key=lambda p: len(str(p)))
    temporary = rut_scratch.own(rut_scratch.make('rpt-', temporary_parent)).resolve()
    if temporary.parent != temporary_parent or not temporary.name.startswith('rpt-'):
        raise RuntimeError('Could not establish an owned temporary packing directory.')
    published = []
    try:
        short_assets, short_output = temporary / 'a', temporary / 'o'
        short_output.mkdir()
        staged_models = []
        # RePackage never writes its inputs, pads vertex groups in memory and has no path limit.
        direct = _reads_only(exe) or owned_staging and all(len(str(p)) < 240 for p in selected_sources)
        with stage('input-staging'):
            if direct:
                short_assets = asset_root
                staged_models = [p for p in selected_sources if p.suffix.lower() == '.rmdl']
            else:
                short_assets.mkdir()

                def stage_source(source):
                    if _cancelled(cancel):
                        raise RuntimeError('Port cancelled.')
                    if source.is_symlink() or not source.resolve().is_relative_to(asset_root):
                        raise ValueError('Asset staging refuses symbolic links outside the asset root.')
                    target = extended_path(short_assets / source.relative_to(asset_root))
                    target.parent.mkdir(parents=True, exist_ok=True)
                    # RePak only reads staged inputs: hard-link them instead of duplicating every
                    # texture. Models and vertex groups are copied because alignment pads them in place.
                    if source.suffix.lower() in ('.rmdl', '.vg'):
                        shutil.copyfile(extended_path(source), target)
                    else:
                        try:
                            os.link(extended_path(source), target)
                        except OSError:
                            shutil.copyfile(extended_path(source), target)
                    return target

                with futures.ThreadPoolExecutor(max_workers=staging_workers) as executor:
                    for target in executor.map(stage_source, selected_sources):
                        if target.suffix.lower() == '.rmdl':
                            staged_models.append(target)
            timings.update(
                inputFiles=len(selected_sources),
                directOwnedStaging=direct,
                stagingWorkers=0 if direct else staging_workers,
            )
        with stage('static-vertex-group-alignment'):
            if manifest.get('version', 8) == 8 and not _reads_only(exe):
                _pad_static_vertex_groups(staged_models, emit)
        staged = copy.deepcopy(manifest)
        if not _reads_only(exe) and any(
            len(str(short_assets / p.relative_to(asset_root))) >= 240 for p in selected_sources
        ):
            short_assets = extended_path(short_assets, force=True)
        staged.update(assetsDir=str(short_assets), outputDir=str(short_output))
        staged_path = temporary / 'build.json'
        staged_path.write_text(json.dumps(staged, indent=2) + '\n', encoding='utf-8')
        _emit(emit, 'Packing in a short temporary workspace to avoid RePak path limits.', True)
        with stage('repak-process'):
            run_external([exe, staged_path], temporary, manifest_path.parent / 'repack.log', emit, cancel)
        short_package = short_output / package.name
        if not short_package.is_file():
            raise RuntimeError('RePak returned success without creating the expected RPAK.')
        with stage('package-structure-check'):
            inspect_rpak(short_package, check_resident_geometry=True)
        if rsx_exe:
            with stage('native-payload-validation'):
                validate_package(
                    short_package,
                    rsx_exe,
                    manifest_path.parent / 'packing-validation',
                    expected_assets=staged,
                    emit=emit,
                    cancel=cancel,
                )
        with stage('stream-deduplication'):
            for note in rut_streams.deduplicate([short_package], short_output.glob('*.starmap')):
                _emit(emit, note)
        allowed = {p.name.casefold() for p in candidates}
        produced = sorted(path for path in short_output.iterdir() if path.is_file())
        if any(path.is_symlink() or path.resolve().parent != short_output for path in produced):
            raise RuntimeError('RePak produced an output outside its temporary directory.')
        if any(path.name.casefold() not in allowed for path in produced):
            raise RuntimeError('RePak produced unexpected output filenames; nothing was published.')
        publications = []
        with stage('output-publication'):
            for source in produced:
                if _cancelled(cancel):
                    raise RuntimeError('Port cancelled.')
                target = (output / source.name).resolve()
                if target.parent != output:
                    raise RuntimeError('Packed output leaves the selected output directory.')
                publications.append(_publish_packed(source, target, published, cancel))
        with stage('output-hash-verification'):
            with futures.ThreadPoolExecutor(max_workers=staging_workers) as executor:
                hashes = list(executor.map(_sha256, [p['path'] for p in publications]))
            for row, digest in zip(publications, hashes):
                if row['expectedHash'] is not None and row['expectedHash'] != digest:
                    raise RuntimeError('Copied packed output failed hash verification: ' + row['path'].name)
                row.update(path=str(row['path']), sha256=digest)
            timings['outputs'] = publications
        if not package.is_file():
            raise RuntimeError('Packed RPAK was not published.')
        timings['status'] = 'passed'
    except BaseException as error:
        timings.update(status='failed', error=str(error))
        for created in published:
            if created.resolve().parent == output:
                created.unlink(missing_ok=True)
        raise
    finally:
        # Only recursively remove the exact owned directory created above, after
        # verifying its resolved absolute location remains under the temp root.
        try:
            with stage('temporary-cleanup'):
                if temporary.exists():
                    if temporary.resolve() != temporary or temporary.parent != temporary_parent:
                        raise RuntimeError('Temporary packing path changed; cleanup was refused.')
                    rut_scratch.remove(temporary)
        finally:
            timings['totalSeconds'] = time.perf_counter() - started
            (manifest_path.parent / 'packing-timings.json').write_text(
                json.dumps(timings, indent=2) + '\n', encoding='utf-8'
            )
    _emit(emit, 'Packed ' + package.name)
    return package


def inspect_rpak(path, *, check_resident_geometry=False):
    """Bounded standalone RPAK structural check, including raw v8 tables."""
    path = Path(path)
    size = path.stat().st_size
    with path.open('rb') as source:
        header = source.read(8)
        if len(header) < 8 or header[:4] != b'RPak':
            raise ValueError('Invalid or truncated RPAK header: ' + str(path))
        version, flags = struct.unpack_from('<HH', header, 4)
        try:
            header_size = rpak_header('size', version)
        except ValueError:
            raise ValueError('Unsupported output RPAK version: ' + str(version)) from None
        header += source.read(header_size - len(header))
        if len(header) < header_size:
            raise ValueError('Truncated RPAK version-specific header.')
        packed = struct.unpack_from('<Q', header, rpak_header('compressed_size', version))[0]
        unpacked = struct.unpack_from('<Q', header, rpak_header('decompressed_size', version))[0]
        if packed != size or unpacked < header_size:
            raise ValueError('RPAK file size differs from its header.')
        compressed = bool(flags & 0x8300)
        result = {
            'version': version,
            'bytes': size,
            'compressed': compressed,
            'asset_count': None,
            'assets': [],
            'stream_files': [],
        }
        if version != 8:
            return result  # Older package tables are validated by ReSource ReSearch below.
        streams, optional, segments, pages = struct.unpack_from('<HHHH', header, 72)
        patch_count = struct.unpack_from('<H', header, 80)[0]
        pointers, assets, guids, dependents, external, external_bytes = struct.unpack_from('<iiiiii', header, 84)
        if any(n < 0 for n in [pointers, assets, guids, dependents, external, external_bytes]):
            raise ValueError('RPAK contains negative metadata counts.')
        if not segments or not pages or segments > rpak_header('max_segments', version) or patch_count:
            raise ValueError('Expected a standalone RPAK with valid segments and pages.')
        result['asset_count'] = assets
        if compressed:
            return result
        if unpacked != size:
            raise ValueError('Raw RPAK decoded size differs from file size.')
        metadata = (
            header_size
            + streams
            + optional
            + segments * 16
            + pages * 12
            + pointers * 8
            + assets * 80
            + guids * 8
            + dependents * 4
            + external * 4
            + external_bytes
        )
        if metadata > size:
            raise ValueError('RPAK metadata extends beyond the package.')
        stream_data = source.read(streams + optional)
        result['stream_files'] = [part.decode('utf-8', errors='strict') for part in stream_data.split(b'\0') if part]
        source.seek(header_size + streams + optional + segments * 16)
        payload = 0
        page_spans = []
        for _ in range(pages):
            segment, alignment, count = struct.unpack('<iiI', source.read(12))
            if segment < 0 or segment >= segments or alignment <= 0 or alignment & (alignment - 1):
                raise ValueError('Invalid RPAK page descriptor.')
            page_spans.append((metadata + payload, count))
            payload += count
        if metadata + payload != size:
            raise ValueError('RPAK metadata and page sizes do not cover the complete package.')
        source.seek(pointers * 8, 1)
        seen = set()
        for _ in range(assets):
            asset = source.read(80)
            guid = struct.unpack_from('<Q', asset)[0]
            kind = asset[76:80].decode('ascii', errors='replace').rstrip('\0')
            if guid in seen:
                raise ValueError('RPAK contains duplicate asset GUIDs.')
            seen.add(guid)
            asset_version = struct.unpack_from('<I', asset, 72)[0]
            result['assets'].append({'guid': f'0x{guid:016x}', 'type': kind, 'version': asset_version})
            if check_resident_geometry and kind == 'mdl_' and asset_version == 10:
                next_asset = source.tell()
                _check_resident_vertex_group(source, asset, page_spans, guid)
                source.seek(next_asset)
    return result


def _check_resident_vertex_group(source, asset, page_spans, guid):
    header_page, header_offset = struct.unpack_from('<II', asset, 16)
    if header_page >= len(page_spans):
        raise ValueError(f'Model 0x{guid:016x} references a missing RPAK header page.')
    start, length = page_spans[header_page]
    if header_offset + 0x4C > length:
        raise ValueError(f'Model 0x{guid:016x} has a truncated RPAK header.')
    source.seek(start + header_offset)
    header = source.read(0x4C)
    vg_page, vg_offset = struct.unpack_from('<II', header, 0x30)
    if (vg_page, vg_offset) == (0, 0):
        return
    copy_size = struct.unpack_from('<I', header, 0x48)[0]
    available = page_spans[vg_page][1] - vg_offset if vg_page < len(page_spans) else -1
    if copy_size > available:
        raise ValueError(
            f'Model 0x{guid:016x} declares a {copy_size}-byte resident vertex group, '
            f'but its RPAK page has only {max(available, 0)} bytes available.'
        )


def package_revision(path):
    """((folder, name without the patch number), patch number) of an RPAK: name.rpak, then name(01).rpak and so on.

    A patch lists the assets of its base again, and the game loads the newest package of the name in place of the others.
    """
    path = Path(path)
    match = re.fullmatch(r'(.+?)(?:\((\d+)\))?', path.stem)
    return (str(path.parent).casefold(), match[1].casefold()), int(match[2] or 0)


def _inventory(path):
    path = Path(path)
    if not path.is_file():
        raise RuntimeError('ReSource ReSearch did not produce the requested inventory.')
    if path.suffix == '.json':
        document = json.loads(path.read_bytes())
        if document.get('schema') != 'resource-explorer-inventory-v1':
            raise RuntimeError('ReSource ReSearch inventory has an unsupported schema.')
        if not document['assets']:
            raise RuntimeError('ReSource ReSearch loaded no assets; package validation did not succeed.')
        return [
            {
                'type': row['type'],
                'guid': format(int(row['guid'], 16), 'x'),
                'file_name': Path(row['package']).name,
                'asset_name': row['name'],
                'dependencies': row['dependencies'],
            }
            for row in document['assets']
        ]
    with path.open(encoding='utf-8-sig', newline='') as source:
        reader = csv.reader(source)
        if next(reader, None) != ['type', 'guid', 'file_name', 'asset_name']:
            raise RuntimeError('ReSource ReSearch inventory has an unsupported schema.')
        rows = []
        for row in reader:
            if len(row) < 4:
                raise RuntimeError('ReSource ReSearch inventory contains a malformed row.')
            # ReSource ReSearch's CSV writer does not quote commas in asset names.
            rows.append({'type': row[0], 'guid': row[1], 'file_name': row[2], 'asset_name': ','.join(row[3:])})
    if not rows:
        raise RuntimeError('ReSource ReSearch loaded no assets; package validation did not succeed.')
    return rows


def asset_path_guid(route):
    """RTech route hash, reused from the authored Shader and Material Tool helper.

    Its format-convention provenance is retained in import_cut_color_skn.py;
    no external application's source is incorporated here.
    """
    try:
        data = str(route).encode('ascii').replace(b'\\', b'/')
    except UnicodeEncodeError as error:
        raise ValueError(
            'Target asset routes currently require ASCII for verified GUID validation; source filesystem paths may '
            'contain Unicode.'
        ) from error
    mask = (1 << 64) - 1
    state = 0
    for offset in range(0, len(data) + 1, 4):
        word = int.from_bytes(data[offset : offset + 4], 'little') & 0xDFDFDFDF
        mix = ((0xFB8C4D96501 * word) & mask) >> 24
        total = (0x633D5F1 * state + mix) & mask
        state = total ^ (total >> 61)
    return (total - 0xAE502812AA7333 * len(data)) & mask


def _entry_guid(entry):
    value = entry.get('$guid', entry['_path'])
    if isinstance(value, bool):
        raise ValueError('Invalid boolean asset GUID override.')
    if isinstance(value, int):
        guid = value
    elif isinstance(value, str) and re.fullmatch(r'0x[0-9a-fA-F]{1,16}', value):
        guid = int(value, 16)
    elif isinstance(value, str) and value:
        guid = asset_path_guid(value)
    else:
        raise ValueError('Invalid asset GUID declaration.')
    if not 0 < guid <= 0xFFFFFFFFFFFFFFFF:
        raise ValueError('Asset GUID is zero or out of range.')
    return guid


def expected_asset_graph(manifest):
    """Include exact embedded shaders and UI atlas textures auto-added by RePak.

    RePak ui_image_atlas.cpp hashes `atlas` with StringToGuid and calls
    Texture_AutoAddTexture(..., true). It is an implicit resident TXTR, not an
    unexplained extra asset to exempt from strict inventory validation.
    """
    entries = manifest.get('files')
    if not isinstance(entries, list):
        raise ValueError('Expected a complete RePak build manifest.')
    root = Path(manifest['assetsDir']).resolve(strict=True)
    expected = {}

    def add(guid, kind):
        if guid in expected and expected[guid] != kind:
            raise ValueError('Expected assets reuse a GUID with incompatible types.')
        expected[guid] = kind

    for entry in entries:
        add(_entry_guid(entry), entry['_type'])
    explicit_count = len(expected)
    for entry in entries:
        if entry['_type'] == 'uimg':
            route = entry.get('atlas')
            # ReSearch-exported atlases are {_path, $guid} objects; RePak also accepts a bare route.
            guid = _entry_guid(route) if isinstance(route, dict) else None
            if isinstance(route, dict):
                route = route.get('_path')
            if (
                not isinstance(route, str)
                or not route
                or ':' in route
                or route.replace('\\', '/').startswith('/')
                or '..' in route.replace('\\', '/').split('/')
            ):
                raise ValueError('UI atlas texture must have an engine-relative path.')
            if guid is None:
                guid = asset_path_guid(route)
            if guid not in expected:
                texture = (root / route.replace('\\', '/')).with_suffix('.dds').resolve(strict=True)
                if not texture.is_relative_to(root):
                    raise ValueError('UI atlas texture leaves the manifest asset root.')
            add(guid, 'txtr')
            continue
        if entry['_type'] != 'shds':
            continue
        relative = entry['_path'].replace('\\', '/')
        wrapper = (root / relative).with_suffix('.msw').resolve(strict=True)
        if not wrapper.is_relative_to(root):
            raise ValueError('Shaderset wrapper leaves the manifest asset root.')
        with wrapper.open('rb') as source:
            header = source.read(37)
        if len(header) != 37 or header[:5] != b'MSW\x03\x01':
            raise ValueError('Unsupported shaderset wrapper while validating implicit shaders.')
        pixel, vertex = struct.unpack_from('<QQ', header, 5)
        pixel_offset, vertex_offset = struct.unpack_from('<II', header, 29)
        for guid, offset in [(pixel, pixel_offset), (vertex, vertex_offset)]:
            if not offset:
                continue  # A GUID reference alone does not embed an asset.
            if offset < 37 or offset + 16 > wrapper.stat().st_size or not guid:
                raise ValueError('Invalid embedded shader GUID or descriptor offset.')
            add(guid, 'shdr')
    return expected, explicit_count


def implicit_asset_counts(manifest, expected):
    explicit = {_entry_guid(entry) for entry in manifest['files']}
    counts = collections.Counter(kind for guid, kind in expected.items() if guid not in explicit)
    return dict(
        implicit_assets=sum(counts.values()),
        implicit_shader_assets=counts['shdr'],
        implicit_texture_assets=counts['txtr'],
    )


def _validate_package_direct(rpak, rsx_exe, report_dir, expected_assets=None, emit=None, cancel=None):
    exe = _executable(rsx_exe, 'ReSource ReSearch executable')
    rpak = Path(rpak).resolve()
    report_dir = Path(report_dir).resolve()
    report_dir.mkdir(parents=True, exist_ok=True)
    report = inspect_rpak(rpak)
    for reference in report['stream_files']:
        sibling = rpak.parent / Path(reference.replace('\\', '/')).name
        if sibling.is_file() and sibling.stat().st_size < 4104:
            raise ValueError('Truncated companion STARPAK: ' + str(sibling))
    inventory = report_dir / 'inventory.csv'
    dependencies = report_dir / 'dependencies.csv'
    for stale in [inventory, dependencies]:
        if stale.exists():
            raise ValueError('Validation report already exists: ' + str(stale))
    log = run_external(
        [
            exe,
            '-nogui',
            '-validate',
            '--list',
            inventory,
            '--listformat',
            'csv',
            '--depfilepath',
            dependencies,
            '--depfileformat',
            'adjlist',
            rpak,
        ],
        report_dir,
        report_dir / 'rsx-validation.log',
        emit,
        cancel,
    )
    summary = re.findall(r'Found\s+(\d+)\s+problems:', log)
    if not summary:
        raise RuntimeError(
            'ReSource ReSearch did not report a validation result. Use a compatible ReSource ReSearch build.'
        )
    if any(int(value) for value in summary):
        raise RuntimeError('ReSource ReSearch reported package validation problems. See rsx-validation.log.')
    rows = _inventory(inventory)
    if report['asset_count'] is not None and len(rows) != report['asset_count']:
        raise RuntimeError('ReSource ReSearch inventory count differs from the RPAK asset table.')
    if expected_assets is not None:
        if isinstance(expected_assets, dict):
            expected, explicit_count = expected_asset_graph(expected_assets)
            actual = {int(row['guid'], 16): row['type'] for row in rows}
            if len(actual) != len(rows) or actual != expected:
                raise RuntimeError(
                    'Packed GUIDs or asset types differ from the build manifest and automatically added assets.'
                )
            report.update(declared_assets=explicit_count, **implicit_asset_counts(expected_assets, expected))
        else:
            expected = list(expected_assets)
            if len(rows) != len(expected):
                raise RuntimeError('Packed asset count differs from the build manifest.')
            if all(isinstance(item, dict) and '_type' in item for item in expected):
                counts = collections.Counter(item['_type'] for item in expected)
                if counts != collections.Counter(row['type'] for row in rows):
                    raise RuntimeError('Packed asset types differ from the build manifest.')
        for asset in report['assets']:
            supported = asset_inspection.asset_versions(report['version']).get(asset['type'])
            if supported is not None and asset['version'] != supported:
                raise RuntimeError('Packed asset version differs from the selected RePak schema: ' + asset['type'])
    unresolved = []
    if not dependencies.is_file():
        raise RuntimeError('ReSource ReSearch did not produce the dependency validation report.')
    with dependencies.open(encoding='utf-8-sig', errors='replace') as source:
        for line in source:
            if re.search(r'(?:^|,)[0-9a-fA-F]{16}\*(?:,|\s*$)', line):
                unresolved.append(line.rstrip())
    report.update(
        valid=True,
        inventory=str(inventory),
        assets_loaded=len(rows),
        dependency_report=str(dependencies),
        external_references=unresolved,
        warning='External dependencies require matching target packages; offline validation does not prove in-game '
            'behavior.',
    )
    (report_dir / 'package-validation.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    _emit(emit, 'Validated RPAK: ' + str(len(rows)) + ' assets loaded.')
    if unresolved:
        _emit(emit, 'Some references are external; matching target game packages must supply them.')
    return report


def validate_package(rpak, rsx_exe, report_dir, expected_assets=None, emit=None, cancel=None):
    """Keep vendor parser arguments and working directories below MAX_PATH."""
    if isinstance(expected_assets, dict) and expected_assets.get('assetsDir'):
        import port_camos

        port_camos.check(expected_assets['files'], expected_assets['assetsDir'])
    rpak, report_dir = Path(rpak).resolve(), Path(report_dir).resolve()
    if max(len(str(rpak)), len(str(report_dir)) + 40) < 240:
        return _validate_package_direct(rpak, rsx_exe, report_dir, expected_assets, emit, cancel)
    with _short_workspace() as workspace:
        inputs, reports = workspace / 'i', workspace / 'v'
        inputs.mkdir()
        inspected = inspect_rpak(rpak)
        sources = [rpak]
        for reference in inspected['stream_files']:
            sources.append(rpak.parent / Path(reference.replace('\\', '/')).name)
        for source in sources:
            if not source.is_file():
                raise ValueError('Missing companion during short-path validation: ' + str(source))
            destination = inputs / source.name
            try:  # The validator only reads its input: share the bytes (a hard link is the same file).
                os.link(source, destination)
            except OSError:
                shutil.copyfile(source, destination)
                if _sha256(source) != _sha256(destination):
                    raise RuntimeError('Short-path validation input copy differs.')
        result = _validate_package_direct(inputs / rpak.name, rsx_exe, reports, expected_assets, emit, cancel)
        _publish_tree(reports, report_dir)
        result['inventory'] = str(report_dir / 'inventory.csv')
        result['dependency_report'] = str(report_dir / 'dependencies.csv')
        result['validated_package_sha256'] = _sha256(rpak)
        (report_dir / 'package-validation.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
        return result


RAW_FORMATS = 'mdl_=RMDL,arig=RRIG,aseq=RSEQ,txtr=DDS (Mipmapped),matl=Uber (Raw),shdr=MSW,shds=MSW (Packed)'


_DIGESTS = {}


@lru_cache(maxsize=1)
def _file_clock_tick():
    """Nanoseconds between 2 different file times: Windows stamps files with its tick clock, not the precise one."""
    if os.name != 'nt':
        return int(1e9 / os.sysconf('SC_CLK_TCK'))
    import ctypes

    adjustment, step, disabled = ctypes.c_ulong(), ctypes.c_ulong(), ctypes.c_int()
    if not ctypes.windll.kernel32.GetSystemTimeAdjustment(
        ctypes.byref(adjustment), ctypes.byref(step), ctypes.byref(disabled)
    ):
        raise ctypes.WinError()
    return step.value * 100


def _known_digest(info):
    known = _DIGESTS.get((info.st_dev, info.st_ino))
    return known[1] if known is not None and known[0] == (info.st_size, info.st_mtime_ns) else None


def _sha256(path):
    """The file's hash. The same unchanged file, also moved or under a 2nd name, is read once per run."""
    # Asking for the size and time does not open the file, so that nothing has to check it again.
    known = _known_digest(os.stat(path)) if _DIGESTS else None
    if known is not None:
        return known
    with Path(path).open('rb') as source:
        before = os.fstat(source.fileno())
        known = _known_digest(before)
        if known is not None:
            return known
        key = before.st_dev, before.st_ino
        stamp = before.st_size, before.st_mtime_ns
        started = time.time_ns()
        digest = hashlib.sha256()
        for data in iter(lambda: source.read(1024 * 1024), b''):
            digest.update(data)
        after = os.fstat(source.fileno())
    value = digest.hexdigest()
    # A file written in the same clock tick as this read could change again under the same time stamp.
    if stamp == (after.st_size, after.st_mtime_ns) and before.st_ino and started - before.st_mtime_ns > _file_clock_tick():
        _DIGESTS[key] = stamp, value
    return value


def _digest_record(path):
    """(file identity, its entry in _DIGESTS or None), for the process that asked."""
    _sha256(path)
    info = os.stat(path)
    key = info.st_dev, info.st_ino
    return key, _DIGESTS.get(key)


def hash_ahead(files):
    """Hash many files on every core of the port run, so that each later _sha256 of them needs no read."""
    from resource_model.concurrency import spread

    for key, record in spread(_digest_record, [str(file) for file in files]) or ():
        if record is not None:
            _DIGESTS[key] = record


def load_source_evidence(output_dir):
    """Read the receipt from this extraction, and re-bind every hash."""
    output_dir = Path(output_dir).resolve()
    path = output_dir / '.port-reports' / 'source-evidence.json'
    if not path.is_file():
        raise ValueError('Missing ReSource ReSearch source-version evidence.')
    document = json.loads(path.read_text(encoding='utf-8'))
    if document.get('schema') != 'resource-port-source-evidence-v1' or not isinstance(document.get('files'), dict):
        raise ValueError('Unsupported ReSource ReSearch source-version evidence.')

    real = real_paths()

    def verify(item):
        raw, metadata = item
        asset = real(raw)
        if not asset.is_relative_to(output_dir) or not asset.is_file():
            raise ValueError('ReSource ReSearch version evidence leaves the extraction directory.')
        if metadata.get('sha256') != _sha256(asset):
            raise ValueError('Exported asset changed after source-version evidence was generated.')
        return str(asset), metadata

    return dict(_map_io(verify, document['files'].items()))


def _write_source_evidence(output_dir, metadata_report):
    document = json.loads(Path(metadata_report).read_text(encoding='utf-8-sig'))
    if document.get('schema') != 'resource-port-export-v1' or not isinstance(document.get('assets'), list):
        raise ValueError('ReSource ReSearch did not supply supported export source-version metadata.')
    extensions = manifest_core.EXT  # Raw export extension per type (shared RePackage profile).
    rows = []
    for entry in document['assets']:
        kind, name = entry.get('type'), str(entry.get('name', '')).replace('\\', '/')
        if kind not in extensions:
            continue
        if not name or name.startswith('/') or ':' in name or '..' in name.split('/'):
            raise ValueError('Unsafe exported asset metadata path.')
        file = (output_dir / name).with_suffix(extensions[kind]).resolve()
        if not file.is_relative_to(output_dir):
            raise ValueError('Export metadata leaves the extraction directory.')
        # Some exporters use additional naming conventions; do not guess identity.
        if not file.is_file():
            continue
        version = entry.get('version')
        if not isinstance(version, int) or isinstance(version, bool) or version < 0:
            raise ValueError('Invalid exported source asset version.')
        rows.append((file, {'type': kind, 'version': version, 'guid': entry.get('guid')}))
    files = {}
    # Hash in parallel; merge in metadata order so ambiguity checks stay deterministic.
    for (file, evidence), digest in zip(rows, _map_io(lambda row: _sha256(row[0]), rows)):
        evidence['sha256'] = digest
        if str(file) in files and files[str(file)] != evidence:
            raise ValueError('Ambiguous exported asset identity.')
        files[str(file)] = evidence
    path = output_dir / '.port-reports' / 'source-evidence.json'
    path.write_text(
        json.dumps({'schema': 'resource-port-source-evidence-v1', 'files': files}, indent=2) + '\n', encoding='utf-8'
    )
    return files


def _short_providers(inputs, work):
    """Preserve sibling lookup for legacy readers using short directory links."""
    if os.name != 'nt' or (all(len(str(p)) < 240 for p in inputs) and len(subprocess.list2cmdline(inputs)) < 20000):
        return inputs
    aliases = {}
    result = []
    for path in inputs:
        if path.parent not in aliases:
            alias = work / ('p' + str(len(aliases)))
            # The workspace owns only aliases. Never copy or mutate source packages.
            try:
                os.symlink(path.parent, alias, target_is_directory=True)
            except OSError:
                # A directory junction does not require the symlink privilege.
                import _winapi

                _winapi.CreateJunction(str(path.parent), str(alias))
            aliases[path.parent] = alias
        result.append(aliases[path.parent] / path.name)
    return result


def _extract_selection_direct(rsx_exe, packages, guid, output_dir, emit=None, cancel=None):
    exe = _executable(rsx_exe, 'ReSource ReSearch executable')
    output_dir = Path(output_dir).resolve()
    if output_dir.exists() and any(output_dir.iterdir()):
        raise ValueError('ReSource ReSearch extraction requires a fresh empty output directory.')
    output_dir.mkdir(parents=True, exist_ok=True)
    inputs = [str(Path(package).absolute()) for package in packages]
    if not inputs or any(not Path(package).is_file() for package in inputs):
        raise ValueError('ReSource ReSearch selection contains a missing package.')
    value = int(str(guid), 0) if isinstance(guid, str) else int(guid)
    if value < 0 or value > 0xFFFFFFFFFFFFFFFF:
        raise ValueError('Invalid selected asset GUID.')
    reports = output_dir / '.port-reports'
    reports.mkdir()
    capabilities = reports / 'capabilities.json'
    run_external(
        [exe, '-nogui', '--porting-capabilities', capabilities], reports, reports / 'rsx-capabilities.log', emit, cancel
    )
    if not capabilities.is_file():
        raise RuntimeError(
            'This ReSource ReSearch build does not support exact asset selection for porting. Locate the updated '
            'ReSource ReSearch executable.'
        )
    data = json.loads(capabilities.read_text(encoding='utf-8-sig'))
    if not data.get('exact_export_guid'):
        raise RuntimeError('This ReSource ReSearch build cannot export an exact selected GUID.')
    selected = reports / 'selected.csv'
    metadata = reports / 'exported-assets.json'
    run_external(
        [
            exe,
            '-nogui',
            '-export',
            '-exportdependencies',
            '-exportfullpaths',
            '-matltextures',
            '-exportrigsequences',
            '--exportguid',
            f'0x{value:016x}',
            '--exportformats',
            RAW_FORMATS,
            '--exportdir',
            output_dir,
            '--list',
            selected,
            '--listformat',
            'csv',
            '--porting-export-report',
            metadata,
            *inputs,
        ],
        reports,
        reports / 'rsx-extract.log',
        emit,
        cancel,
    )
    rows = _inventory(selected)
    if len(rows) != 1 or int(rows[0]['guid'], 16) != value:
        raise RuntimeError('ReSource ReSearch did not export exactly the selected asset GUID.')
    assets = [path for path in output_dir.rglob('*') if path.is_file() and reports not in path.parents]
    if not assets:
        raise RuntimeError('ReSource ReSearch returned success without exporting any asset files.')
    if not metadata.is_file():
        raise RuntimeError(
            'ReSource ReSearch omitted exported source-version metadata. Locate the updated ReSource ReSearch '
            'executable.'
        )
    # extract_selection writes the source evidence once, against the published files.
    _emit(emit, 'Extracted selected asset and available dependencies: ' + str(len(assets)) + ' files.')
    return output_dir


def extract_selections(rsx_exe, packages, guids, output_dir, emit=None, cancel=None, inventory=None):
    """Batch exact named selections through ReSource ReSearch's existing vector export path.

    Full names are proven to select exactly the requested GUIDs against the
    inventory before execution, then the exported selection is checked again.
    Only Windows command-line size can split a normal named-asset batch.
    """
    exe = _executable(rsx_exe, 'ReSource ReSearch executable')
    inputs = [Path(p).resolve(strict=True) for p in packages]
    if not inputs or any(not p.is_file() for p in inputs):
        raise ValueError('Choose readable source package paths for ReSource ReSearch batch export.')
    values = set()
    for raw in guids:
        if isinstance(raw, bool):
            raise ValueError('Invalid batch asset GUID.')
        value = int(raw, 0) if isinstance(raw, str) else int(raw)
        if not 0 < value <= 0xFFFFFFFFFFFFFFFF:
            raise ValueError('Invalid batch asset GUID.')
        values.add(value)
    if not values:
        raise ValueError('Choose at least one batch export GUID.')
    output = Path(output_dir).resolve()
    if output.exists() and any(output.iterdir()):
        raise ValueError('ReSource ReSearch batch export requires a fresh empty output directory.')
    with _short_workspace() as work:
        inputs = _short_providers(inputs, work)
        reports = work / 'reports'
        reports.mkdir()
        caps = reports / 'capabilities.json'
        run_external(
            [exe, '-nogui', '--porting-capabilities', caps], reports, reports / 'capabilities.log', emit, cancel
        )
        if not caps.is_file() or not json.loads(caps.read_text(encoding='utf-8-sig')).get('exact_export_guid'):
            raise RuntimeError('Choose a compatible ReSource ReSearch with raw export metadata support.')
        if inventory is None:
            listing = reports / 'inventory.csv'
            run_external(
                [exe, '-nogui', '--list', listing, '--listformat', 'csv', *inputs],
                reports,
                reports / 'inventory.log',
                emit,
                cancel,
            )
            inventory = _inventory(listing)
        lookup = {}
        for row in inventory:
            guid = int(row['guid'], 16)
            if guid in values:
                if guid in lookup and lookup[guid] != row:
                    raise ValueError('Ambiguous requested GUID in supplied package inventory.')
                lookup[guid] = row
        if set(lookup) != values:
            raise ValueError('Some requested batch GUIDs are absent from supplied packages.')
        ordered = [lookup[g] for g in sorted(values)]
        for row in ordered:
            name = row['asset_name']
            if (
                not name
                or name != name.strip()
                or name.startswith('-')
                or ',' in name
                or any(ord(ch) < 32 for ch in name)
            ):
                raise ValueError(
                    'Asset name cannot be selected safely by the existing ReSource ReSearch batch filter: '
                    + repr(name)
                )
        # Stay below the Windows CreateProcess UTF-16 argument limit.
        overhead = len(subprocess.list2cmdline([exe, *inputs]).encode('utf-16-le')) // 2 + 2500
        batches = []
        current = []
        length = overhead
        for row in ordered:
            added = len(row['asset_name'].encode('utf-16-le')) // 2 + 1
            if length + added > 32766:  # OS fact: CreateProcess command line is 32767 UTF-16 units incl. NUL
                if not current:
                    raise ValueError('Asset name exceeds the bounded batch command-line size.')
                batches.append(current)
                current = []
                length = overhead
            current.append(row)
            length += added
        if current:
            batches.append(current)
        union = work / 'union'
        union.mkdir()
        metadata = {}
        for number, selected_rows in enumerate(batches):
            names = [r['asset_name'] for r in selected_rows]
            types = {r['type'] for r in selected_rows}
            expected = {int(r['guid'], 16) for r in selected_rows}
            matched = {
                int(r['guid'], 16)
                for r in inventory
                if r['type'] in types and any(name.lower() in r['asset_name'].lower() for name in names)
            }
            if matched != expected:
                raise ValueError(
                    'Full-name ReSource ReSearch batch filter is ambiguous; refine supplied package selection.'
                )
            chunk = work / f'e{number}'
            chunk.mkdir()
            info = chunk / '.port-reports'
            info.mkdir()
            listed = info / 'selected.csv'
            exported = info / 'exported-assets.json'
            _emit(
                emit,
                f'Batch exporting {len(expected)} selected assets and their dependency closure '
                'in one ReSource ReSearch load.',
            )
            run_external(
                [
                    exe,
                    '-nogui',
                    '-export',
                    '-exportdependencies',
                    '-exportfullpaths',
                    '-matltextures',
                    '-exportrigsequences',
                    '--exporttypes',
                    ','.join(sorted(types)),
                    '--exportfilter',
                    ','.join(names),
                    '--exportformats',
                    RAW_FORMATS,
                    '--exportdir',
                    chunk,
                    '--list',
                    listed,
                    '--listformat',
                    'csv',
                    '--porting-export-report',
                    exported,
                    *inputs,
                ],
                reports,
                reports / f'export-{number}.log',
                emit,
                cancel,
            )
            actual = _inventory(listed)
            if {int(r['guid'], 16) for r in actual} != expected or len(actual) != len(expected):
                raise RuntimeError('ReSource ReSearch batch selection differs from the exact requested GUID set.')
            doc = json.loads(exported.read_text(encoding='utf-8-sig'))
            if doc.get('schema') != 'resource-port-export-v1':
                raise RuntimeError('Missing supported batch source-version metadata.')
            for entry in doc['assets']:
                key = entry['guid'].lower()
                if key in metadata and metadata[key] != entry:
                    raise ValueError('Conflicting batch exported source identity.')
                metadata[key] = entry
            count = 0
            for source in list(chunk.rglob('*')):
                if not source.is_file() or info in source.parents:
                    continue
                if source.is_symlink():
                    raise ValueError('Unexpected linked ReSource ReSearch batch output.')
                relative = source.relative_to(chunk)
                target = union / relative
                target.parent.mkdir(parents=True, exist_ok=True)
                if target.exists():
                    if _sha256(source) != _sha256(target):
                        raise ValueError('Conflicting batch export output: ' + str(relative))
                else:
                    rut_scratch.replace(source, target)  # Chunks are disposable: move, never duplicate.
                count += 1
            if not count:
                raise RuntimeError('ReSource ReSearch exported no files for the requested batch.')
            shutil.copytree(info, union / '.port-reports' / f'chunk-{number}')
        report = union / '.port-reports'
        report.mkdir(exist_ok=True)
        (report / 'exported-assets.json').write_text(
            json.dumps({'schema': 'resource-port-export-v1', 'assets': list(metadata.values())}, indent=2) + '\n',
            encoding='utf-8',
        )
        (report / 'batch-selection.json').write_text(
            json.dumps(
                {
                    'requested_guids': [f'0x{g:016X}' for g in sorted(values)],
                    'batch_export_processes': len(batches),
                    'selected_assets': len(values),
                    'selection': 'Existing ReSource ReSearch full-name filter, checked against exact GUID inventory '
                        'before and after export.',
                },
                indent=2,
            )
            + '\n',
            encoding='utf-8',
        )
        # Evidence is written once, against the published files (a union receipt would be overwritten).
        created = _publish_tree(union, output)
        # The receipt hashes the published bytes; _publish_tree already proved them equal to the export.
        try:
            _write_source_evidence(output, output / '.port-reports/exported-assets.json')
        except Exception:
            created.append(output / '.port-reports' / 'source-evidence.json')
            for path in created:
                if path.resolve().is_relative_to(output):
                    path.unlink(missing_ok=True)
            raise
    return output


def extract_selection(rsx_exe, packages, guid, output_dir, emit=None, cancel=None):
    output_dir = Path(output_dir).resolve()
    if output_dir.exists() and any(output_dir.iterdir()):
        raise ValueError('ReSource ReSearch extraction requires a fresh empty output directory.')
    inputs = [Path(path).resolve(strict=True) for path in packages]
    with _short_workspace() as workspace:
        inputs = _short_providers(inputs, workspace)
        staged = workspace / 'e'
        _extract_selection_direct(rsx_exe, inputs, guid, staged, emit, cancel)
        if _cancelled(cancel):
            raise RuntimeError('Port cancelled.')
        created = _publish_tree(staged, output_dir)
        # The receipt hashes the published bytes; _publish_tree already proved them equal to the export.
        try:
            _write_source_evidence(output_dir, output_dir / '.port-reports' / 'exported-assets.json')
        except Exception:
            created.append(output_dir / '.port-reports' / 'source-evidence.json')
            for path in created:
                if path.resolve().is_relative_to(output_dir):
                    path.unlink(missing_ok=True)
            raise
    return output_dir


def unpack_vpk(rsx_exe, package, output_dir, emit=None, cancel=None):
    """Unpack every file of a VPK into a new folder. The host checks each file's CRC while it reads it."""
    rsx = _executable(rsx_exe, 'ReSource ReSearch executable')
    package, output_dir = Path(package).resolve(), Path(output_dir).resolve()
    if not package.is_file():
        raise ValueError('VPK does not exist.')
    if output_dir.exists() and any(output_dir.iterdir()):
        raise ValueError('VPK extraction requires a fresh empty output directory.')
    reports = output_dir.with_name(output_dir.name + '.port-reports')
    reports.mkdir(parents=True, exist_ok=True)
    run_external(
        [rsx, 'export', '--all', '--no-auto-dependencies', '--out', output_dir, package],
        reports,
        reports / 'vpk-unpack.log',
        emit,
        cancel,
    )
    _emit(emit, 'Unpacked VPK: ' + package.name)
    return output_dir

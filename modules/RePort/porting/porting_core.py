"""Experimental, profile-driven ReSource asset porting. Sources are never edited.



Reuses the authored Shader and Material Tool and Asset Packing Tool backends.

RePackage remains an external program; the Universal Tool supplies its bundled ReSearch. Model/animation conversion

uses original in-process writers in this uninstalled integration candidate.

"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402
import rut_job_log  # noqa: E402
import material_identity  # noqa: E402
from vtf_mips import drawn_mips  # noqa: E402


from pathlib import Path

import concurrent.futures as futures

import functools

import hashlib

import importlib

import json

import os

import re

import shutil

from contextvars import copy_context

import struct

import sys

import threading

import time

import uuid

HERE = Path(__file__).resolve().parent

TARGETS = {'apex-s3': 'Apex Legends — Season 3 (RPAK v8)'}

NAMES = {
    'mdl_': 'Model',
    'arig': 'Animation rig',
    'aseq': 'Animation sequence',
    'txtr': 'Texture',
    'matl': 'Material',
    'shdr': 'Shader',
    'shds': 'Shaderset',
    'stgs': 'Settings',
    'stlt': 'Settings layout',
    'dtbl': 'Datatable',
}

BASIC_MODEL_PROFILES = {'basic-opaque-model-defaults', 'basic-translucent-model-scroll'}

COMPANIONS = {'.vg', '.phy', '.rson', '.uber', '.vvd', '.vvc', '.vtx', '.ani', '.dxbc', '.hlsl', '.skins'}

sys.path.insert(0, str(rut_paths.ROOT / 'modules/RePackage/packing'))
# A worker process that began with other work finds the modules of a conversion only if importing this file is enough.
sys.path[:0] = [folder for folder in (str(HERE / 'shader_tool/converter-prototype'), str(HERE / 'shader_tool')) if folder not in sys.path]
# RUT root holds the shared helpers (universal_resources) used by every
# bounded-I/O and memory query here, whatever the importer's cwd/sys.path.
if str(Path(__file__).resolve().parents[3]) not in sys.path:
    sys.path.append(str(Path(__file__).resolve().parents[3]))
    sys.path.append(str(rut_paths.ROOT / 'foundation/scripts'))


# What the jobs of a port run import when they need it. Its workers load these as they start.
WORKER_MODULES = (
    'asset_inspection',
    'port_models',
    'port_materials',
    'port_dependencies',
    'convert_shader',
    'import_tf2_material',
    'resource_model.inspection',
)


def check_cancel(cancel):

    if cancel is not None and cancel.is_set():
        raise InterruptedError('Port cancelled. Partial outputs are retained in this run only.')


def event(emit, message, verbose=False):

    if emit:
        emit({'kind': 'log', 'message': str(message), 'verbose': verbose})


def append_material_receipt_warnings(report, receipt):
    """Promote bounded converter diagnostics without discarding their order."""
    receipt = Path(receipt)
    data = json.loads(receipt.read_text(encoding='utf-8-sig'))
    if not isinstance(data, dict):
        raise ValueError('Invalid material conversion receipt.')
    warnings = data.get('warnings', [])
    if type(warnings) is not list or any(type(w) is not str or not w for w in warnings):
        raise ValueError('Invalid material conversion warnings.')
    seen = set(report['warnings'])
    for warning in warnings:
        if warning not in seen:
            report['warnings'].append(warning)
            seen.add(warning)


def fingerprint(path):

    st = path.stat()
    return {'size': st.st_size, 'mtime_ns': st.st_mtime_ns}


def read_files(rows):
    """What a job declares about the files it read, for the project cache: path -> size and time when it was read."""
    return {row['path']: row['fingerprint'] for row in rows if row.get('fingerprint')}


def searched_folders(rows):
    """Folders where a new file would change the result: those the user chose, and those that lacked something."""
    return sorted({
        row['_root'] for row in rows
        if row.get('_root') and (row.get('_chosen_folder') or row.get('missing_dependencies') or row.get('_fallback_materials'))
    })


def _read_prefix(path, size):
    """Read at most ``size`` leading bytes without loading the whole file."""
    with Path(path).open('rb') as stream:
        return stream.read(size)


def digest(path):
    import port_packages
    return port_packages._sha256(path)


def host_executable():
    """RUT native host: the worker-published RESOURCE_RESEARCH_HOST, else the build output beside this install."""
    return Path(os.environ.get('RESOURCE_RESEARCH_HOST') or (rut_paths.ROOT / 'build/resource_universal.exe'))


def available_memory_bytes():
    """Available physical RAM (shared RUT query): the real bound for whole-file in-memory reads."""
    from universal_resources import memory
    return memory()[1]


def fits_in_memory(byte_count, expansion=4):
    """True when data of byte_count bytes, expanded by ``expansion`` once parsed/decoded, fits in available RAM."""
    return byte_count * expansion <= available_memory_bytes()


# Material route roots: 'materials/' is the Source loose-material directory,

# 'material/' the Apex RPak material route root. Both name the same material key.

MATERIAL_ROUTE_ROOTS = ('materials/', 'material/')


def material_route_key(value, suffixes=(), fold=True):
    """Shared material route normaliser: backslashes to '/', strip one leading material

    route root and then the first matching suffix from ``suffixes`` (both matched

    case-insensitively). ``fold`` casefolds the result; pass False where the caller

    keeps source spelling (e.g. identity hashes derived from the raw name)."""
    value = str(value).replace('\\', '/')
    for root in MATERIAL_ROUTE_ROOTS:
        if value.casefold().startswith(root):
            value = value[len(root) :]
            break
    for suffix in suffixes:
        if suffix and value.casefold().endswith(suffix.casefold()):
            value = value[: -len(suffix)]
            break
    return value.casefold() if fold else value


def vmt_texture_route(reference):
    """The file that a texture name of a VMT means, as VPKs list it."""
    route = material_route_key(reference)
    if not route or ':' in route or route.startswith('/') or '..' in route.split('/'):
        raise ValueError('Unsafe VMT texture route.')
    return 'materials/' + str(Path(route).with_suffix('.vtf')).replace('\\', '/')


def material_name(relative):
    """Generate a deterministic supported output name; retain source aliases."""
    parts = []
    for raw in relative.replace('\\', '/').split('/'):
        value = re.sub('[^a-z0-9_]', '_', raw.casefold())
        if not value or not value[0].isalnum():
            value = 'asset_' + value
        if value != raw.casefold():
            value += '_' + hashlib.sha256(raw.encode()).hexdigest()[:8]
        parts.append(value)
    return '/'.join(parts)


def own_material_name(relative, row):
    """The name of a converted material: its route and a digest of its source, so mods with other files under 1 route each keep their
    own. Models find it by the link that the port writes, texts of a mod through material_identity."""
    name = material_name(relative) + ('_frame_float32' if row.get('_material_frame_encoding') == 'float32' else '') + row.get('_material_variant', '')
    return material_identity.own_name(name, row.get('_material_source_digest'))


def own_target_name(row):
    """The name of a copy of a target material that stands in for one of the source, or None for the target material itself."""
    rename = row.get('_target_rename')
    return rename and material_identity.own_name(rename, row.get('_material_source_digest'))


def validate_dds(path):
    """Check the DDS layout and every stored mip/face/slice extent; returns its description."""
    return shader_module('dds_header').validate(path)


def shader_module(name):

    location = str(HERE / 'shader_tool' / 'converter-prototype')
    if location not in sys.path:
        sys.path.insert(0, location)
        sys.path.insert(0, str(HERE / 'shader_tool'))
    return importlib.import_module(name)


# The Source engine reads each of these types from below 1 folder of the game.
SOURCE_FOLDERS = {'.vtf': 'materials', '.vmt': 'materials', '.mdl': 'models'}


def infer_root(path):

    import manifest_core
    # materials/models/a.vtf: the folder of the type counts, not one below it with the name of another type.
    own = SOURCE_FOLDERS.get(path.suffix.casefold())
    if folder := next((parent for parent in path.parents if own and parent.name.casefold() == own), None):
        return folder.parent
    root = manifest_core.infer_root(path)
    if root == path.parent:
        for parent in path.parents:
            if parent.name.lower() in {'models', 'materials', 'textures'}:
                return parent.parent
    return root


def companion_format(path):
    """Kind of a file that belongs to a model or shader, with the version its header states."""
    path = Path(path)
    kind = path.suffix.lstrip('.').upper()
    with path.open('rb') as handle:
        head = handle.read(8)
    if len(head) == 8 and head[:4] in (b'IDSV', b'IDCV'):
        return f'{kind} v{struct.unpack_from("<i", head, 4)[0]}'
    if kind == 'VTX' and len(head) >= 4:
        return f'{kind} v{struct.unpack_from("<i", head)[0]}'
    return kind


def inspect_one(path, target, dependencies=None, root=None, evidence=None, options=None):

    import asset_inspection
    path = Path(path).resolve(strict=True)
    if target not in TARGETS:
        raise ValueError('No verified conversion profile for this target.')
    row = {
        'id': hashlib.sha256(str(path).casefold().encode()).hexdigest()[:20],
        'path': str(path),
        '_root': str(root or infer_root(path)),
        'type': path.suffix.lstrip('.').upper() or 'Unknown',
        'source_version': 'Unknown',
        'target_version': '',
        'action': 'Unsupported',
        'status': 'Unsupported',
        'note': '',
        'fingerprint': fingerprint(path),
    }
    ext = path.suffix.lower()
    options = options or {}
    try:
        if ext in COMPANIONS:
            row.update(
                part_file=True,
                source_version=companion_format(path),
                target_version='Part of its asset',
                action='Companion',
                status='Ready',
                note='Retained with its owning asset; not packed as a separate asset.',
            )
            return row
        if ext == '.vtf':
            info = inspect_vtf(path)
            row.update(
                type='Texture (VTF)',
                source_version=info['version'],
                target_version='Texture v8 / DDS',
                action='Convert VTF',
                status='Ready',
                note=vtf_note(info),
            )
            return row
        if ext == '.mdl':
            import port_models
            # Automatic maps perform the full hull inspection in the per-model worker.
            mode = options.get('physics_mode', 'omit')
            info = port_models.inspect_model(
                path,
                root=root or infer_root(path),
                physics_mode='omit' if mode == 'map' else mode,
                # A port allows what the hulls themselves are off; the reader still refuses a broken hull.
                collision_tolerance=sys.float_info.max,
            )
            row.update(
                type='Model (MDL)',
                source_version=str(info.get('version', 'Unknown')),
                target_version='Model v10 / RMDL 54',
                note=info.get('note', ''),
            )
            if info.get('supported'):
                row.update(action='Convert model', status='Ready')
                row['physics_bytes'] = info.get('physics_bytes', 0)
                row['has_collision'] = bool(row['physics_bytes'] or info.get('has_collision_tree'))
                if (
                    options.get('physics_mode', 'omit') == 'preserve'
                    and row['physics_bytes']
                    and not info.get('physics_preservable', False)
                ):
                    row.update(
                        status='Unsupported',
                        note='Preserving unconverted source collision requires a verified native route. Select '
                            'explicit visual-only physics omission.',
                    )
            return row
        if ext == '.vmt':
            import port_materials
            profile = port_materials.inspect_material_use(
                path,
                owned=bool(options.get('vmt_owned') or options.get('vmt_draw_family')),
                source_root=root or infer_root(path),
                policy=options.get('material_policy', 'compatible'),
                draw_family=options.get('vmt_draw_family'),
                vertex_color_stream=options.get('vmt_vertex_color_stream'),
                runtime_proxy_contract=options.get('runtime_proxy_contract'),
            )
            if profile.get('supported'):
                if profile.get('runtime_proxy_contract'):
                    row['_runtime_proxy_contract'] = profile['runtime_proxy_contract']
                if profile['profile'] == 'rgdu-projected-impact':
                    row.update(
                        type='Material (VMT)',
                        source_version='UnlitTwoTexture / projected impact',
                        target_version='Material v15 (RGDU)',
                        action='Convert material',
                        status='Ready',
                        note=' '.join(profile['notes']),
                        _vmt_profile=profile['profile'],
                    )
                    return row
                if profile['profile'] == 'rgdu-vgui-two-layer':
                    row.update(
                        type='Material (VMT)',
                        source_version='UnlitTwoTexture / VGUI',
                        target_version='Material v15 (RGDU)',
                        action='Convert material',
                        status='Ready',
                        note=' '.join(profile['notes']),
                        _vmt_profile=profile['profile'],
                        _vgui_template=profile['template'],
                    )
                    if not options.get('target_packages'):
                        row.update(
                            status='Needs dependency',
                            _ready_note=row['note'],
                            note=row['note'] + ' It is made from a panel material of Season 3. Set the Season 3 game folder, or add its '
                                'common_early.rpak to the target packages.',
                        )
                    return row
                if profile['profile'] == 'opaque-rigid-two-layer':
                    family = profile.get('draw_family', 'rgdp')
                    row.update(
                        type='Material (VMT)',
                        source_version='UnlitTwoTexture / opaque model',
                        target_version=f'Material v15 ({family.upper()})',
                        action='Convert material',
                        status='Ready',
                        note=' '.join(profile['notes']),
                        _vmt_profile=profile['profile'],
                        _vmt_draw_family=family,
                    )
                    return row
                if profile['profile'] == 'vmt-lit-surface':
                    row.update(
                        type='Material (VMT)',
                        source_version='Lit model surface',
                        target_version=f"Material v15 ({profile['draw_family'].upper()})",
                        action='Convert material',
                        status='Ready',
                        note=' '.join(profile['notes']),
                        _vmt_profile=profile['profile'],
                        _vmt_draw_family=profile['draw_family'],
                    )
                    return row
                if profile['profile'] == 'wldu-unlit-grid':
                    row.update(
                        type='Material (VMT)',
                        source_version='UnlitTwoTexture / BSP world grid',
                        target_version='Material v15 (WLDU)',
                        action='Convert material',
                        status='Ready',
                        note=' '.join(profile['notes']),
                        _vmt_profile=profile['profile'],
                    )
                    return row
                model_proxy_labels = {
                    'translucent-rigid-vmt-proxy': 'rigid proxies',
                    'opaque-skinned-znear-proxy': 'opaque skin proxies',
                    'skinned-damage-arrow-proxy': 'skinned damage arrow',
                    'skinned-mesh-decal-proxy': 'additive skinned mesh decal',
                    'sknp-camera-monitor': 'bound opaque camera monitor',
                }
                if label := model_proxy_labels.get(profile['profile']):
                    row.update(
                        type='Material (VMT)',
                        source_version='UnlitTwoTexture / ' + label,
                        target_version=f"Material v15 ({profile['draw_family'].upper()})",
                        action='Convert material',
                        status='Ready',
                        note=' '.join(profile['notes']),
                        _vmt_profile=profile['profile'],
                        _vmt_draw_family=profile['draw_family'],
                        _vmt_vertex_color_stream=options.get('vmt_vertex_color_stream'),
                    )
                    return row
                row.update(
                    type='Material (VMT)',
                    source_version='UnlitTwoTexture / nested proxies',
                    target_version='Material v15 (SKNP)',
                    action='Convert hologram',
                    status='Ready',
                    note=' '.join(profile.get('notes', [])),
                    _vmt_draw_family=profile.get('draw_family') or 'sknp',
                )
                if profile.get('profile') in BASIC_MODEL_PROFILES:
                    row['source_version'] = 'Basic / model surface'
                    row['_vmt_draw_family'] = profile.get('draw_family', 'sknp')
                    row['target_version'] = f"Material v15 ({row['_vmt_draw_family'].upper()})"
                return row
            if profile.get('parsed', {}).get('shader') == 'unlittwotexture':
                row.update(
                    type='Material (VMT)',
                    status='Unsupported',
                    note=profile.get('error', 'Unsupported VMT proxy profile.'),
                )
                return row
        info = asset_inspection.inspect(path, 8)
        if ext == '.dds' and info.get('verified'):
            validate_dds(path)
            row['texture'] = info['texture']
        if ext == '.json' and not info.get('verified') and path.with_suffix('.dds').is_file():
            if info.get('damaged'):
                row.update(type='Texture metadata', status='Unsupported', note=info['error'])
                return row
            row.update(
                type='Texture metadata',
                action='Companion',
                status='Ready',
                note='DDS metadata retained beside its texture.',
            )
            return row
        row.update(
            type=NAMES.get(info.get('type'), info.get('type') or row['type']),
            source_version=info.get('file_version_label', 'Unknown'),
            target_version=info.get('version_label', 'Unsupported'),
            _type=info.get('type'),
            note=info.get('source_note', ''),
        )
        verified_source = (evidence or {}).get(str(path))
        if verified_source and verified_source.get('sha256') == digest(path):
            row['source_version'] = (
                f'Asset v{verified_source["version"]}; file {info.get("file_version_label","unstamped")}'
            )
            expected = asset_inspection.asset_versions().get(verified_source.get('type'))
            if expected == verified_source.get('version') and verified_source.get('type') == info.get('type'):
                row['_source_guid'] = verified_source.get('guid')
            if (
                expected == verified_source.get('version')
                and verified_source.get('type') == info.get('type')
                and info.get('verified')
                and ext != '.rmdl'
            ):
                row.update(
                    action='Validate and copy',
                    status='Ready',
                    note='Source asset version supplied by the current ReSource ReSearch export and bound to this '
                        'file hash.',
                )
                return row
            if ext not in {'.dds', '.json', '.csv', '.vtf', '.vmt'}:
                row.update(
                    status='Unsupported',
                    note='The source asset version differs from the S3 target; no verified conversion is available '
                        'for this binary layout.',
                )
                return row
        if ext == '.vmt' or (
            ext == '.json'
            and info.get('type') == 'matl'
            and json.loads(path.read_text(encoding='utf-8-sig')).get('shaderType') in {'fix', 'skn', 'wld', 'gen'}
        ):
            geometry_target = options.get('model_json_geometry_target')
            route, name, refs = shader_module('import_tf2_material').describe_material_source(
                path, target=geometry_target, policy=options.get('material_policy', 'compatible')
            )
            if geometry_target is not None:
                row['_material_geometry_target'] = geometry_target
            frame = options.get('model_json_frame_encoding', 'packed')
            if frame not in ('packed', 'float32'):
                raise ValueError('Conflicting or unknown model frame layout')
            row['_material_frame_encoding'] = frame
            row.update(
                type='Material',
                source_version='VMT (text)' if ext == '.vmt' else 'TF|2 material metadata',
                target_version='Material v15',
                action='Convert material',
                status='Ready',
                note=str(route[0]) + ' conversion; resolves original textures and shader dependencies.',
            )
            return row
        if ext == '.msw':
            converter = shader_module('convert_shader')
            if converter.standalone_plan(converter.analyze(path)) is None:
                row.update(
                    status='Unsupported',
                    note='This shader requires material context or a compatible Season 3 reflection target.',
                )
            else:
                row.update(action='Convert shader', status='Ready', target_version='Shaderset v11 / Shader v12')
            return row
        if not info.get('verified'):
            row['note'] = info.get('error', 'Unrecognized format')
            return row
        if info.get('output_version') is None:
            row['note'] = 'This asset is not supported by the S3 RePackage profile.'
            return row
        row.update(action='Validate and copy', status='Ready')
        if ext == '.rmdl':
            vg = path.with_suffix('.vg')
            if not vg.is_file() or _read_prefix(vg, 8) != b'0tVG\x01\0\0\0':
                row.update(
                    status='Unsupported',
                    note='A matching VG v1 companion is required. A v54 stamp alone does not establish a supported '
                        'model layout.',
                )
            header = _read_prefix(path, 480)
            if len(header) >= 480:
                physics = struct.unpack_from('<I', header, 476)[0]
                phy = path.with_suffix('.phy')
                if physics and (not phy.is_file() or phy.stat().st_size != physics):
                    row.update(
                        status='Unsupported',
                        note='Native RMDL declares physics but its matching-size PHY companion is missing.',
                    )
        return row
    except (
        OSError,
        ValueError,
        KeyError,
        TypeError,
        IndexError,
        struct.error,
        ImportError,
        RuntimeError,
        AssertionError,
    ) as error:
        from port_dependencies import _DEPENDENCY_NOTE
        if ext in {'.json', '.vmt'} and (isinstance(error, FileNotFoundError) or _DEPENDENCY_NOTE.search(str(error))):
            row.update(
                type='Material',
                action='Resolve dependency',
                status='Ready',
                note='Search selected exports/packages before conversion: ' + str(error),
                missing_dependencies=[str(error)],
                _type='matl',
            )
            return row
        if (
            ext == '.json'
            and options.get('material_policy', 'compatible') == 'compatible'
            and options.get('target_packages')
            and not options.get('source_materials_only')
        ):
            try:
                metadata = json.loads(path.read_text(encoding='utf-8-sig'))
                if (
                    metadata.get('version') == 12
                    and metadata.get('shaderSet')
                    and metadata.get('name')
                    and isinstance(metadata.get('$textures'), dict)
                ):
                    row.update(
                        type='Material',
                        action='Use target equivalent',
                        status='Ready',
                        target_version='Material v15',
                        note='Source profile unavailable. Verify and bundle the target material with the same '
                            'complete original route; appearance may differ. Source error: '
                        + str(error),
                        _type='matl',
                    )
                    return row
            except (OSError, ValueError, TypeError):
                pass
        row.update(status='Unsupported', note=str(error))
        return row


def _ordered_io(function, items, *, cancel=None, worker_mib=256, limit=None):
    """Bound concurrent file reads and keep results in deterministic selection order."""
    if not items:
        return
    from contextvars import copy_context
    from universal_resources import file_threads, pool_workers
    workers = pool_workers(None, len(items), worker_mib=worker_mib)
    if limit is not None:
        workers = min(workers, limit)
    if workers <= 1:
        for item in items:
            check_cancel(cancel)
            yield function(item)
        return
    # Keep only a grant's worth of work queued. In particular, never allocate
    # one Future per file in a large asset tree. Propagate scoped cache leases.
    from collections import deque
    pending = deque()
    with file_threads() as executor:
        try:
            for item in items:
                check_cancel(cancel)
                pending.append(executor.submit(copy_context().run, function, item))
                if len(pending) == workers:
                    yield pending.popleft().result()
            while pending:
                check_cancel(cancel)
                yield pending.popleft().result()
        finally:
            for future in pending:
                future.cancel()


def _inspect_all(items, target, dependencies, options, cancel, limit=None):
    """inspect_one of each (file, root, evidence, options) in order, on every core."""
    import port_packages
    from resource_model.concurrency import spread

    tasks = []
    for file, root, evidence, own in items:
        # Only this file's own record is read, so only that one travels to the worker.
        path = str(file)
        known = (evidence or {}).get(path)
        tasks.append((path, target, dependencies, str(root), {path: known} if known else {}, own,
                      port_packages.digest_record(path) if known else None))
    if (options or {}).get('model_backend') != 'serial' and len(tasks) > 1:
        found = spread(_inspect_task, tasks)
        if found is not None:
            for row in found:
                check_cancel(cancel)
                yield row
            return
    yield from _ordered_io(_inspect_task, tasks, cancel=cancel, limit=limit)


def _inspect_task(task):
    import port_packages
    path, target, dependencies, root, evidence, options, hashed = task
    port_packages.learn_digest(hashed)
    return inspect_one(path, target, dependencies, Path(root), evidence, options)


def _inspection_limit(paths, options):
    """Honor model admission limits during concurrent inspection as well."""
    from resource_model.concurrency import resolve_execution
    paths = list(paths)
    if not paths:
        return None
    if options.get('model_backend') == 'serial':
        return 1
    largest = max(path.stat().st_size for path in paths)
    limit = resolve_execution(None, 'thread', len(paths), largest)['workers']
    requested = options.get('model_workers')
    return min(limit, requested) if requested is not None else limit


def _discover_models(models, options, cancel, evidence=None, discovery_cache=None):
    """Warm the evidence and route indices once per root before parallel readers.

    The route-index cache lives for this batch only (or the caller's batch when
    ``discovery_cache`` is supplied): a later scan sees added/removed files."""
    import port_models

    if discovery_cache is None:
        discovery_cache = {}

    def discover(row):
        return port_models.discover_model_materials(
            row['path'],
            row['_root'],
            material_policy=(options or {}).get('material_policy', 'compatible'),
            source_evidence=evidence,
            discovery_cache=discovery_cache,
        )
    first = {}
    remaining = []
    for row in models:
        check_cancel(cancel)
        root = os.path.normcase(row['_root'])
        if root in first:
            remaining.append(row)
        else:
            first[root] = discover(row)
    limit = _inspection_limit((Path(row['path']) for row in remaining), options or {})
    rest = _ordered_io(discover, remaining, cancel=cancel, limit=limit)
    for row in models:
        root = os.path.normcase(row['_root'])
        yield row, first.pop(root) if root in first else next(rest)


def _add_break_pieces(rows, rows_by_path, target, dependencies, evidence, options, cancel):
    """Queue the models that kept physics text breaks into, and the pieces of those pieces."""
    from resource_model.break_pieces import source_pieces

    ragdoll_only = (options or {}).get('physics_mode', 'omit') == 'omit'
    pending = [row for row in rows if row['action'] == 'Convert model' and row['status'] == 'Ready']
    while pending:
        found = {}
        for row, (pieces, problem) in zip(pending, _ordered_io(
            lambda r: source_pieces(r['path'], ragdoll_only=ragdoll_only), pending, cancel=cancel
        )):
            absent = [name for name, file in pieces.items() if file is None]
            if problem:
                row['note'] += f' {problem}.'
            if absent:
                row['note'] += ' Break pieces not found: ' + ', '.join(absent) + '.'
            for file in pieces.values():
                if file is not None and str(file).casefold() not in rows_by_path:
                    root = Path(row['_root'])
                    found.setdefault(str(file).casefold(), (file, root if root in file.parents else infer_root(file)))
        added = _ordered_io(
            lambda item: inspect_one(item[0], target, dependencies, item[1], evidence, options),
            list(found.values()),
            cancel=cancel,
        )
        pending = []
        for key, row in zip(found, added):
            rows.append(row)
            rows_by_path[key] = row
            if row['action'] == 'Convert model' and row['status'] == 'Ready':
                pending.append(row)


def relative_route(path, root):
    return path.relative_to(root).as_posix() if path.is_relative_to(root) else path.name


def scan(paths, target, dependencies=None, emit=None, cancel=None, evidence=None, options=None, *, model_results=None):

    rows, seen, chosen = [], set(), set()
    inspections = []
    particle_types = (options or {}).get('particle_types') or {}
    from port_packages import real_paths, tree_files
    real = real_paths()
    automatic_evidence = {}
    scanned = set()
    for raw in paths:
        check_cancel(cancel)
        path = Path(raw).expanduser().resolve(strict=True)
        if path in scanned:
            continue
        scanned.add(path)
        root = path if path.is_dir() else infer_root(path)
        if evidence is None and str(root) not in automatic_evidence:
            import port_packages
            receipt = root / '.port-reports/source-evidence.json'
            automatic_evidence[str(root)] = port_packages.load_source_evidence(root) if receipt.is_file() else {}
        local_evidence = evidence if evidence is not None else automatic_evidence[str(root)]
        # The path is resolved and the walk leaves links out: every file in it is at its real place.
        files = sorted(tree_files(path, without={'.port-reports'}, links='skip')) if path.is_dir() else [path]
        for resolved in files:
            check_cancel(cancel)
            file = resolved
            if '.port-reports' in file.parts:
                continue
            key = str(resolved).casefold()
            if key in seen:
                continue
            if file != path:
                import research_adapter
                if research_adapter.is_export_receipt(file):
                    continue
            seen.add(key)
            if file != path:
                chosen.add(key)
            # Particle effects ask for a material as a card, as a strip or as both: each form is a conversion of its own.
            forms = particle_types.get(material_route_key(relative_route(resolved, root), ('.vmt',)), ()) if file.suffix.casefold() == '.vmt' else ()
            for form in forms or (None,):
                own = {**options, 'model_json_geometry_target': form} if form else options
                inspections.append((resolved, root, local_evidence, own))
    # A large model must not serialize the independent texture and shader checks.
    models = []
    other = []
    for index, item in enumerate(inspections):
        (models if item[0].suffix.casefold() == '.mdl' else other).append((index, item))
    rows = [None] * len(inspections)
    for batch, limit in ((models, _inspection_limit((item[0] for _, item in models), options or {})), (other, None)):
        for (index, _), row in zip(
            batch, _inspect_all([item for _, item in batch], target, dependencies, options, cancel, limit)
        ):
            if inspections[index][3] is not options:
                row['id'] += ':form:' + inspections[index][3]['model_json_geometry_target']
            rows[index] = row
            if row['path'].casefold() in chosen:
                row['_chosen_folder'] = True
    del inspections, models, other
    if evidence is None:
        evidence = {key: value for item in automatic_evidence.values() for key, value in item.items()}
    # Follow original material routes inside the selected root. Converter input
    # textures/shaders are context, not separate guessed shader conversions.
    model_context, direct_materials = set(), set()
    rows_by_path = {r['path'].casefold(): r for r in rows}
    model_material_families = {}
    model_material_colors = {}
    model_material_frames = {}
    model_mesh_colors = {}
    _add_break_pieces(rows, rows_by_path, target, dependencies, evidence, options, cancel)
    models = [row for row in rows if row['action'] == 'Convert model']
    companions = {}
    resolved_files = {}

    def known(raw):
        """(path, key) of a file that many models name."""
        if raw not in resolved_files:
            source = real(raw)
            resolved_files[raw] = source, str(source).casefold()
        return resolved_files[raw]

    for row, found in _discover_models(models, options, cancel, evidence):
        check_cancel(cancel)
        direct = {known(p)[1] for p in found['direct_materials']}
        direct_materials.update(direct)
        for key in direct:
            model_material_families.setdefault(key, set()).add(found['draw_family'])
            model_material_colors.setdefault(key, set()).add(found.get('packed_vertex_color'))
            model_material_frames.setdefault(key, set()).add(found.get('normal_tangent_profile', 'packed'))
            model_mesh_colors.setdefault(key, set()).add(found.get('mesh_vertex_color'))
        row['missing_dependencies'] = found['missing']
        row['_packaged_routes'] = found['packaged_routes']
        row['draw_family'], row['direct_materials'] = found['draw_family'], sorted(direct)
        if model_results is not None:
            model_results[row['path']] = found
        if found['missing']:
            row['note'] += ' Missing references: ' + ', '.join(found['missing'])
        for raw in found['files']:
            source, key = known(raw)
            model_context.add(key)
            if key not in rows_by_path and key not in companions:
                companions[key] = (source, Path(row['_root']), evidence, options)
    # Companion files first seen through a model are independent reads; inspect
    # them concurrently and append in discovery order.
    for key, item in zip(
        companions, _inspect_all(list(companions.values()), target, dependencies, options, cancel)
    ):
        rows.append(item)
        rows_by_path[key] = item
    del companions

    def owner_options(item):
        """The options of each inspection that this file needs again for the models that use it."""
        key = item['path'].casefold()
        ext = Path(item['path']).suffix.lower()
        own = options or {}
        if ext == '.vmt':
            families, colors = model_material_families[key], model_material_colors[key]
            family = next(iter(families)) if len(families) == 1 and families <= {'rgdp', 'rgdc', 'sknp'} else None
            color_stream = next(iter(colors)) if len(colors) == 1 else None
            if not own.get('vmt_owned') or (family, color_stream) != (own.get('vmt_draw_family'), own.get('vmt_vertex_color_stream')):
                return [{**own, 'vmt_owned': True, 'vmt_draw_family': family, 'vmt_vertex_color_stream': color_stream}]
        elif ext == '.json' and len(model_material_families[key]) == 1:
            (family,) = model_material_families[key]
            if family in ('rgdc', 'sknp'):
                frames = sorted(model_material_frames[key])
                if not set(frames) <= {'packed', 'float32'}:
                    raise ValueError('Unknown owner-derived normal/tangent profile')
                geometry = {'model_json_geometry_target': 'rgdc'} if family == 'rgdc' else {}
                return [{**own, 'model_json_frame_encoding': frame, **geometry} for frame in frames]
        return []

    def owner_context(item, again):
        key = item['path'].casefold()
        ext = Path(item['path']).suffix.lower()
        if ext == '.vmt' and key in model_material_families:
            families = model_material_families[key]
            family = next(iter(families)) if len(families) == 1 and families <= {'rgdp', 'rgdc', 'sknp'} else None
            if again:
                (item,) = again
            if family == 'sknp' and item['action'] == 'Convert hologram':
                # The shader must read the vertex frame each owning model was written with.
                return [
                    dict(item, id=f"{item['id']}:frame:{frame}", _material_frame_encoding=frame)
                    for frame in sorted(model_material_frames[key])
                ]
        if ext == '.json' and key in model_material_families:
            # Packed material metadata needs the same actual output-geometry
            # context as VMTs. A Source rigid model is written as float RGDC;
            # its material must not silently take a packed-position RGDP route.
            families = model_material_families[key]
            if len(families) == 1 and families <= {'rgdc', 'sknp'}:
                variants = []
                for frame, variant in zip(sorted(model_material_frames[key]), again):
                    variant['_owner_family'] = next(iter(families))
                    variant['_material_frame_encoding'] = frame
                    variant['id'] += ':frame:' + frame
                    variant['note'] += ' Owner-derived ' + frame + ' NORMAL/TANGENT material variant.'
                    variants.append(variant)
                return variants
            elif len(families) > 1:
                item.update(
                    status='Unsupported',
                    note='Packed material has conflicting model output geometry families; distinct source-qualified '
                        'material routes are required.',
                )
        return [item]
    # Re-inspect only files with an actual owner-dependent variant. Keep
    # secondary frame variants after all primary rows, in the same order.
    owned = [(i, r) for i, r in enumerate(rows) if r['path'].casefold() in model_material_families]
    plans = [owner_options(row) for _, row in owned]
    again = _inspect_all(
        [(row['path'], row['_root'], evidence, own) for (_, row), plan in zip(owned, plans) for own in plan],
        target,
        dependencies,
        options,
        cancel,
    )
    for (index, row), plan in zip(owned, plans):
        variants = owner_context(row, [next(again) for _ in plan])
        rows[index] = variants[0]
        rows.extend(variants[1:])
    textures = None
    for item in rows:
        key = item['path'].casefold()
        ext = Path(item['path']).suffix.lower()
        colors = model_mesh_colors.get(key, set())
        if False in colors:
            # A mesh without the stream cannot draw a material that requires it.
            item['_material_vertex_color'] = False
            if True in colors:
                item['note'] += (
                    ' Shared by models with and without vertex colors; vertex color modulation is not used.'
                )
        if key in model_context and (ext not in {'.json', '.vmt'} or key not in direct_materials):
            item.update(
                action='Companion',
                status='Ready',
                note='Original dependency consumed by the model/material conversion; not ported independently.',
            )
            # Nothing draws it: an animation model can name preview materials that its game never shipped.
            item.pop('missing_dependencies', None)
        elif ext == '.vmt' and key not in model_material_families and item['action'] in ('Convert material', 'Convert hologram'):
            from port_materials import missing_textures
            if textures is None:
                textures = {
                    vmt_texture_route(relative_route(Path(r['path']), Path(r['_root'])))
                    for r in rows if r['path'].casefold().endswith('.vtf')
                }
            if missing := missing_textures(item['path'], item['_root'], textures):
                item.update(missing_dependencies=list(missing), _packaged_routes=missing)
                item['note'] += ' Missing references: ' + ', '.join(missing)
    from port_dependencies import classify_material_shader_context
    rows = classify_material_shader_context(rows, evidence=evidence)
    if (options or {}).get('material_policy', 'compatible') == 'compatible' and not (options or {}).get('source_materials_only'):
        from weapons.material_twins import use_game_materials
        use_game_materials(rows)
        for row in rows:
            families = model_material_families.get(row['path'].casefold(), ()) if row['status'] == 'Unsupported' else ()
            if len(families) == 1 and row['path'].casefold().endswith('.vmt'):
                use_placeholder(row, *families)
    event(emit, f'Inspected {len(rows)} files. Review the queue before starting.')
    return rows


def load_request(path, target, dependencies=None, emit=None, cancel=None, options=None):

    path = Path(path).resolve(strict=True)
    request = json.loads(path.read_text(encoding='utf-8-sig'))
    if request.get('schema') != 'resource-port-selection-v1':
        raise ValueError('Unsupported ReSource ReSearch selection message.')
    rows = scan(request['files'], target, dependencies, emit, cancel, options=options) if request.get('files') else []
    packages = [str(Path(p).resolve(strict=True)) for p in request.get('packages', [])]
    if not packages and request.get('assets', request.get('asset')):
        raise ValueError('ReSource ReSearch selection has no source packages.')
    for asset in request.get('assets', [request['asset']] if request.get('asset') else []):
        check_cancel(cancel)
        guid = str(asset.get('guid', ''))
        if not re.fullmatch(r'0x[0-9a-fA-F]{1,16}', guid):
            raise ValueError('ReSource ReSearch asset GUID is invalid.')
        row = {
            'id': hashlib.sha256((str(path) + guid).encode()).hexdigest()[:20],
            'path': str(asset.get('name', guid)),
            'type': NAMES.get(asset.get('type'), asset.get('type', 'Unknown')),
            'source_version': str(asset.get('version', 'Not stored')),
            'target_version': 'S3 profile',
            'action': 'Export and inspect',
            'status': 'Ready',
            'note': 'Selected in ReSource ReSearch; dependencies are exported and inspected before conversion.',
            '_request': request,
            '_asset': asset,
            '_packages': packages,
        }
        if asset.get('container_type') == 'VPK':
            ext = Path(asset.get('name', '')).suffix.lower()
            row.update(
                type=ext.lstrip('.').upper(),
                source_version=str(asset.get('file_version', 'Not stamped')) + ' (inside VPK)',
                action='Extract VPK dependencies and inspect',
                note='The source archive is unpacked to staging. This can use substantial disk space; only the '
                    'selected asset and resolved dependencies are ported.',
            )
            if ext not in {'.mdl', '.vmt', '.vtf', '.dds', '.json', '.csv'}:
                row.update(status='Unsupported', note='No verified conversion for this packed file type.')
            if ext == '.mdl':
                if asset.get('file_version') not in {None, 48, 49, 52, 53}:
                    row.update(
                        status='Unsupported',
                        note='Source48/49/52/53 profiles are supported; native54 requires an explicit separate '
                            'profile after extraction.',
                    )
        elif asset.get('type') not in __import__('asset_inspection').asset_versions():
            row.update(
                status='Unsupported',
                target_version='Unsupported',
                note='No S3 porting or packing adapter for this asset type.',
            )
        rows.append(row)
    if not rows:
        raise ValueError('ReSource ReSearch selection contains no assets or loose files.')
    event(emit, f'Received {len(rows)} selected assets from ReSource ReSearch. No export has started.')
    return rows


# VTF image format -> (DDS code, bytes per 4x4 block) of the block compressed formats: DXT1, DXT3, DXT5, DXT1 with
# 1 bit alpha, ATI2N (normal maps, X and Y) and ATI1N.
VTF_BLOCKS = {
    13: (b'DXT1', 8),
    14: (b'DXT3', 16),
    15: (b'DXT5', 16),
    20: (b'DXT1', 8),
    34: (b'ATI2', 16),
    35: (b'ATI1', 8),
}


# The other formats: VTF image format -> (stored bytes per pixel, DXGI format of the same pixels, and where each byte of
# an RGBA pixel stands in the stored one; None copies the bytes as they are and 0xFF is a channel that is not stored).
VTF_PIXELS = {
    0: (4, 28, None),  # RGBA8888
    1: (4, 28, (3, 2, 1, 0)),  # ABGR8888
    2: (3, 28, (0, 1, 2, 0xFF)),  # RGB888
    3: (3, 28, (2, 1, 0, 0xFF)),  # BGR888
    8: (1, 65, None),  # A8
    12: (4, 87, None),  # BGRA8888
    24: (8, 10, None),  # RGBA16161616F
}
VTF_DXGI = {b'DXT1': 71, b'DXT3': 74, b'DXT5': 77, b'ATI2': 83, b'ATI1': 80}
TEXTURE_SLICES = 0xFF  # a Season 3 texture stores its slice count in 1 byte


def inspect_vtf(path):
    """The images of a VTF: frames x faces images per mip, each depth slices deep; sizes are those of 1 image.
    Only the mips the game draws are given."""
    with Path(path).open('rb') as stream:
        h = stream.read(96)
    if len(h) < 65 or h[:4] != b'VTF\0':
        raise ValueError('Invalid VTF header.')
    major, minor, header_size = struct.unpack_from('<III', h, 4)
    width, height, flags, frames, first_frame = struct.unpack_from('<HHIHH', h, 16)
    fmt = struct.unpack_from('<I', h, 52)[0]
    mips = h[56]
    depth = max(1, struct.unpack_from('<H', h, 63)[0]) if minor >= 2 else 1
    if (
        major != 7
        or minor > 5
        or not width
        or not height
        or not frames
        or not 1 <= mips <= max(width, height, depth).bit_length()
    ):
        raise ValueError('Unsupported VTF version, frame count, dimensions or mip count.')
    # Before 7.5 a cubemap can end with a 7th face, a sphere map; first frame 0xFFFF says that it has none.
    cube = bool(flags & 0x4000)
    faces = (7 if minor < 5 and first_frame != 0xFFFF else 6) if cube else 1
    if cube and (width != height or depth != 1):
        raise ValueError('A cubemap VTF needs square faces without depth.')
    if fmt not in {*VTF_PIXELS, *VTF_BLOCKS}:
        raise ValueError(f'No verified DDS translation for VTF image format {fmt}.')
    if header_size > Path(path).stat().st_size or header_size < (65 if minor >= 2 else 64):
        raise ValueError('VTF header size exceeds the file.')
    if minor >= 3:
        if len(h) < 80:
            raise ValueError('Truncated VTF resource header.')
        count = struct.unpack_from('<I', h, 68)[0]
        if 80 + count * 8 > header_size:
            raise ValueError('Invalid VTF resource table.')
        with Path(path).open('rb') as stream:
            stream.seek(80)
            resources = stream.read(count * 8)
        matches = [
            struct.unpack_from('<I', resources, i + 4)[0]
            for i in range(0, len(resources), 8)
            if resources[i : i + 3] == b'\x30\0\0' and not resources[i + 3] & 2
        ]
        if len(matches) != 1:
            raise ValueError('VTF high-resolution image resource is missing or ambiguous.')
        offset = matches[0]
    else:
        lowfmt = struct.unpack_from('<I', h, 57)[0]
        lw, lh = h[61], h[62]
        if lw and lh and lowfmt != 13:
            raise ValueError('Unsupported VTF thumbnail format.')
        offset = header_size + (((lw + 3) // 4) * ((lh + 3) // 4) * 8 if lw and lh else 0)
    sizes = []
    for mip in range(mips):
        w, hh, d = (max(1, size >> mip) for size in (width, height, depth))
        sizes.append(
            ((w + 3) // 4) * ((hh + 3) // 4) * d * VTF_BLOCKS[fmt][1]
            if fmt in VTF_BLOCKS
            else w * hh * d * VTF_PIXELS[fmt][0]
        )
    stored = Path(path).stat().st_size
    if cube and faces == 7 and offset + sum(sizes) * frames * 7 > stored >= offset + sum(sizes) * frames * 6:
        faces = 6  # the file ends after 6
    if offset < header_size or offset + sum(sizes) * frames * faces > stored:
        raise ValueError('VTF image data is truncated or overlaps the header.')
    if depth > 1 and fmt in VTF_BLOCKS and VTF_BLOCKS[fmt][0] in {b'ATI1', b'ATI2'}:
        raise ValueError('Season 3 has no volume texture in this block compressed format; nothing was converted.')
    drawn = drawn_mips(flags, mips)
    offset += sum(sizes[drawn:]) * frames * faces  # a VTF stores its mips smallest first
    return dict(
        version=f'{major}.{minor}',
        width=width,
        height=height,
        depth=depth,
        frames=frames,
        faces=faces,
        cube=cube,
        fmt=fmt,
        mips=drawn,
        offset=offset,
        sizes=sizes[:drawn],
    )


def inspect_still_vtf(path):
    """inspect_vtf for a caller that uses 1 flat image."""
    info = inspect_vtf(path)
    if info['frames'] * info['faces'] * info['depth'] != 1:
        raise ValueError('This use needs a VTF of 1 flat image, not an animated, cubemap or volume one.')
    return info


def vtf_parts(info):
    """The textures a VTF becomes, as (first frame, frames): 1, unless Season 3 cannot hold all its frames in 1."""
    faces = 6 if info['cube'] else 1
    each = 1 if info['depth'] > 1 else TEXTURE_SLICES // faces  # a volume texture cannot be an array
    return [(first, min(each, info['frames'] - first)) for first in range(0, info['frames'], each)]


def vtf_part_path(dest, part):
    dest = Path(dest)
    return dest.with_name(f'{dest.stem}_part{part + 1}{dest.suffix}') if part else dest


def vtf_note(info):
    """What becomes of the frames, faces and slices, for the job's report; empty for 1 flat image."""
    notes = []
    parts = vtf_parts(info)
    if info['cube']:
        notes.append(
            'Cubemap' if info['frames'] == 1 else f'{info["frames"]} frames of a cubemap, stored as a cubemap array'
        )
        if info['faces'] == 7:
            notes.append('Season 3 has no place for the sphere map that old hardware used instead of the 6 faces')
    elif info['depth'] > 1:
        notes.append(f'Volume texture of {info["depth"]} slices')
        if info['fmt'] in VTF_BLOCKS:
            notes.append('Season 3 has no block compressed volumes, so it is stored as RGBA8 with the same pixels')
    elif info['frames'] > 1:
        notes.append(f'{info["frames"]} animation frames, stored as the slices of a texture array')
    if len(parts) > 1:
        notes.append(f'More frames than 1 Season 3 texture holds: split over {len(parts)} textures')
    return '. '.join(notes) + '.' if notes else ''


@rut_job_log.tracked('texture', note=lambda r, source, dest, *a: rut_job_log.dds(dest))
def convert_vtf(source, dest, part=0):
    """Write 1 of the textures of vtf_parts, with every frame, face, slice and mip of it."""
    info = inspect_vtf(source)
    first, frames = vtf_parts(info)[part]
    width, height, depth, mips, fmt = (info[key] for key in ('width', 'height', 'depth', 'mips', 'fmt'))
    faces = 6 if info['cube'] else 1
    compressed = fmt in VTF_BLOCKS and depth == 1
    decode = fmt in VTF_BLOCKS and not compressed
    dxgi = VTF_DXGI[VTF_BLOCKS[fmt][0]] if compressed else 28 if decode else VTF_PIXELS[fmt][1]
    pixel = 4 if decode or compressed else 4 if VTF_PIXELS[fmt][2] else VTF_PIXELS[fmt][0]
    flat = info['frames'] == faces == depth == 1
    h = bytearray(128)
    h[:4] = b'DDS '
    struct.pack_into(
        '<7I',
        h,
        4,
        124,
        0x1 | 0x2 | 0x4 | 0x1000 | (0x80000 if compressed else 8) | (0x20000 if mips > 1 else 0) | (0x800000 if depth > 1 else 0),
        height,
        width,
        info['sizes'][0] if compressed else width * pixel,
        depth if depth > 1 else 0,
        mips,
    )
    if flat and compressed:
        struct.pack_into('<II4s', h, 76, 32, 4, VTF_BLOCKS[fmt][0])
    elif flat and dxgi in {28, 87}:
        masks = (0xFF, 0xFF00, 0xFF0000, 0xFF000000) if dxgi == 28 else (0xFF0000, 0xFF00, 0xFF, 0xFF000000)
        struct.pack_into('<7I', h, 76, 32, 0x41, 0, 32, *masks[:3])
        struct.pack_into('<I', h, 104, masks[3])
    else:
        struct.pack_into('<II4s', h, 76, 32, 4, b'DX10')
        h += struct.pack('<5I', dxgi, 4 if depth > 1 else 3, 4 if info['cube'] else 0, frames if depth == 1 else 1, 0)
    struct.pack_into(
        '<II',
        h,
        108,
        0x1000 | (0x400008 if mips > 1 else 0) | (0 if flat else 8),
        0xFE00 if info['cube'] else 0x200000 if depth > 1 else 0,
    )
    # A VTF stores its mips smallest first and all images of a mip together; a DDS stores each image with its mips.
    images = info['frames'] * info['faces']
    offsets = [info['offset'] + sum(info['sizes'][mip + 1 :]) * images for mip in range(mips)]
    dest = Path(dest)
    dest.parent.mkdir(parents=True, exist_ok=True)
    with Path(source).open('rb') as stream, dest.open('wb') as out:
        out.write(h)
        for frame in range(first, first + frames):
            for face in range(faces):
                for mip, size in enumerate(info['sizes']):
                    stream.seek(offsets[mip] + (frame * info['faces'] + face) * size)
                    chunk = stream.read(size)
                    if len(chunk) != size:
                        raise ValueError('VTF image payload changed or was truncated during conversion.')
                    if decode:
                        from port_vtf_atlas import decode_frame

                        one = size // max(1, depth >> mip)
                        chunk = b''.join(
                            decode_frame(chunk[at : at + one], max(1, width >> mip), max(1, height >> mip), fmt)
                            for at in range(0, size, one)
                        )
                    elif not compressed and VTF_PIXELS[fmt][2]:
                        stride = VTF_PIXELS[fmt][0]
                        rgba = bytearray(b'\xff' * (size // stride * 4))
                        for channel, at in enumerate(VTF_PIXELS[fmt][2]):
                            if at != 0xFF:
                                rgba[channel::4] = chunk[at::stride]
                        chunk = bytes(rgba)
                    out.write(chunk)
    return dest


def safe_copy(source, root, destination, link_textures=False, link_all=False):

    source = Path(source).resolve(strict=True)
    root = Path(root).resolve(strict=True)
    relative = source.relative_to(root)
    target = Path(destination) / relative
    target.parent.mkdir(parents=True, exist_ok=True)
    copy_into(source, target, relative, link=link_all or link_textures and source.suffix.lower() == '.dds')
    return target


def copy_into(source, target, relative, link=False):
    """Place 1 asset file. A 2nd file for the same place must hold the same bytes."""
    if target.exists():
        if not os.path.samefile(source, target) and digest(target) != digest(source):
            raise ValueError('Conflicting asset output path: ' + str(relative))
    elif link:
        # Merged textures are never edited in place: share the job's bytes instead of a 2nd copy.
        try:
            os.link(source, target)
        except OSError:
            shutil.copy2(source, target)
    else:
        shutil.copy2(source, target)


def convert_map_material(original, source, root, job, package, name, family, normal_tangent_profile='packed'):
    # Standard routes already ran during inspection. Only try the reflected
    # backend for the float-position owner it supports.
    if family == 'rgdc' and original['shaderType'] == 'fix':
        try:
            route = shader_module('import_compatible_fix').import_reflected_fix(
                original, source, root, job, package, name, normal_tangent_profile=normal_tangent_profile
            )
            return route, None
        except ValueError as error:
            if job.exists():
                raise
            return 'Basic', str(error)
    return 'Basic', f"No additional {original['shaderType']} to {family} shader route."


def use_placeholder(row, family):
    """A material without a conversion does not stop the model that uses it: the model shows a visible pattern in its place."""
    row.update(
        type='Material (VMT)',
        target_version=f'Material v15 ({family.upper()})',
        action='Placeholder material',
        status='Ready',
        _placeholder_reason=row['note'],
        note='The model shows a pink and black pattern in the place of this material. ' + row['note'],
        _fallback_materials=[(material_route_key(Path(row['path']).relative_to(row['_root']), ('.vmt',)), family)],
    )


def fallback_warning(row, route, family):
    if reason := row.get('_placeholder_reason'):
        return f'{route}: {reason} The model shows a pink and black pattern in its place.'
    return f'{route}: no source material provider. Using the visible Basic {family} placeholder.'


def apply_map_material_fallback(row, found, absent):
    """Only forgive direct slots absent from both local and packaged sources."""
    removed = set()
    for issue, key in found['absent_direct'].items():
        if 'material/' + key + '.rpak' in absent:
            removed.add(issue)
            route, _ = key.rsplit('_', 1)
            row.setdefault('_fallback_materials', []).append((route, found['draw_family']))
    if removed:
        row['missing_dependencies'] = [item for item in row['missing_dependencies'] if item not in removed]


def material_texture(row, reference, roots):
    """(file, its asset folder) of a texture that a VMT names: from its own asset folder, else from the others."""
    from port_materials import _texture_path
    for root in dict.fromkeys((Path(row['_root']), *roots)):
        try:
            source = _texture_path(Path(row['path']), reference, root)
        except ValueError:
            continue
        # It also looks beside the VMT, which can be in none of these folders.
        return source, root if source.is_relative_to(root.resolve()) else infer_root(source)
    return None


def prepare_model_dependencies(rows, run, target, dependencies, options, emit, cancel, reads, refusals, start_models=None):
    """Unify selected loose exports, then batch-fetch only absent dependencies.

    start_models(rows) is told of the models as soon as all that their own conversion reads is in its place."""
    import port_models, port_materials, port_resolution, port_packages
    from resource_model import source_identity

    models = [r for r in rows if r['action'] == 'Convert model']
    materials = [
        r
        for r in rows
        if r['action'] in {'Convert material', 'Convert hologram', 'Use target equivalent', 'Resolve dependency'}
    ]
    if not models and not materials:
        return rows
    shared = run / 'source_inputs' / 'batch'
    shared.mkdir(parents=True)
    origins = {}
    selection_ids = {}
    asked_by_name = set()
    evidence = {}
    copied = {}
    model_paths, staged_models = [], []
    root_evidence = {}

    def copy(source, root, owner_ids):
        source = Path(source).resolve(strict=True)
        root = Path(root).resolve(strict=True)
        key = str(source).casefold()
        stamp = fingerprint(source)
        if key in copied:
            target_file, prior = copied[key]
            if prior != stamp:
                raise ValueError('Source dependency changed during local resolution: ' + str(source))
        else:
            target_file = safe_copy(source, root, shared, link_all=True)
            copied[key] = (target_file, stamp)
            reads[str(source)] = stamp
        origins.setdefault(str(target_file), set()).update(owner_ids)
        if source.suffix.casefold() == '.json':
            uber = source.with_suffix('.uber')
            if uber.is_file():
                reads[str(uber)] = fingerprint(uber)
                safe_copy(uber, root, shared, link_all=True)
        return target_file
    # All explicitly selected/automatically discovered local files are context.
    # No package reader is needed when this local union is complete.
    for row in rows:
        check_cancel(cancel)
        source = Path(row['path'])
        root = Path(row['_root'])
        owners = row.get('_origin_ids') or [row['id']]
        try:
            if fingerprint(source) != row.get('fingerprint'):
                raise ValueError('Source changed; inspect again: ' + str(source))
            staged = copy(source, root, owners)
        except Exception as error:
            refusals.refuse(row, error)
            continue
        selection_ids.setdefault(str(staged), set()).update(owners)
        if row.get('_asked_by_name'):
            asked_by_name.add(str(staged))
        if row['action'] == 'Convert model':
            model_paths.append(staged)
            staged_models.append({**row, 'path': str(staged.resolve()), '_root': str(shared.resolve()), 'fingerprint': fingerprint(staged)})
        report = root / '.port-reports/source-evidence.json'
        if report.is_file():
            identity = str(root.resolve())
            if identity not in root_evidence:
                root_evidence[identity] = port_packages.load_source_evidence(root)
    discovery_cache = {}
    models = refusals.wanted(models)
    for row, local in _discover_models(models, options, cancel, discovery_cache=discovery_cache):
        owner = row.get('_origin_ids') or [row['id']]
        for file in local['files']:
            copy(file, row['_root'], owner)
    source_identity.carry((source, staged) for source, (staged, _) in copied.items())
    texture_roots = tuple(dict.fromkeys(Path(r['_root']) for r in rows))
    texture_providers = {}
    if len(texture_roots) > 1 and any(Path(r['path']).suffix.lower() == '.vmt' for r in materials):
        for root in texture_roots:
            files, _ = port_models._material_index(root, discovery_cache)
            for route in files:
                if route.endswith('.vtf'):
                    for alias in {route, material_route_key(route, fold=False)}:
                        texture_providers.setdefault(alias, []).append(root)
    for row in materials:
        if Path(row['path']).suffix.casefold() != '.vmt':
            continue
        shown = port_materials.shown_vmt(row['path'], row['_root'])
        if shown != Path(row['path']):
            copy(shown, Path(row['_root']), row.get('_origin_ids') or [row['id']])
        for reference in port_materials.material_texture_references(shown.read_text(encoding='utf-8-sig')):
            relative = Path(reference.replace('\\', '/')).with_suffix('.vtf').as_posix().casefold()
            if found := material_texture(row, reference, (*texture_roots[:1], *texture_providers.get(relative, ()))):
                copy(*found, row.get('_origin_ids') or [row['id']])
    # Relocate each unique local export receipt only once after local discovery.
    for identity, items in root_evidence.items():
        root = Path(identity)
        for original, meta in items.items():
            destination = shared / Path(original).relative_to(root)
            if destination.is_file() and port_packages._sha256(destination) == meta['sha256']:
                if str(destination) in evidence and evidence[str(destination)] != meta:
                    raise ValueError('Conflicting local source identity.')
                evidence[str(destination)] = meta
    packages = options.get('source_packages', [])
    cache = (
        port_resolution.ResolutionCache(run / 'source_cache') if packages and options.get('deduplicate', True) else None
    )
    if models:
        for skins in port_resolution.place_runtime_skins(model_paths, packages, dependencies.get('rsx'), run, emit, cancel, cache):
            event(emit, f'{skins.name}: skins of the source game added.')
        if start_models:
            start_models(refusals.wanted(staged_models))
        resolved = port_resolution.resolve_vpk_materials_batch(
            model_paths, shared, packages, dependencies.get('rsx'), emit, cancel, cache=cache
        )
        for path, meta in resolved['evidence'].items():
            if path in evidence and evidence[path] != meta:
                raise ValueError('Local/package dependency identity conflict.')
            evidence[path] = meta
    filled = port_resolution.resolve_missing_material_files(
        shared, packages, dependencies.get('rsx'), emit, cancel, cache=cache
    )
    evidence.update(filled.get('evidence', {}))
    port_resolution.resolve_vmt_textures(shared, packages, dependencies.get('rsx'), emit, cancel, cache=cache)
    reports = shared / '.port-reports'
    reports.mkdir(exist_ok=True)
    (reports / 'source-evidence.json').write_text(
        json.dumps({'schema': 'resource-port-source-evidence-v1', 'files': evidence}, indent=2) + '\n'
    )
    if cache is not None:
        (run / 'dependency-deduplication.json').write_text(json.dumps(cache.summary(), indent=2) + '\n')
        rut_scratch.remove(cache.workspace)  # what was found in it is in the shared folder now
    model_results = {}
    prepared = scan(
        [shared], target, dependencies, emit, cancel, evidence=evidence, options=options, model_results=model_results
    )
    # Map newly resolved materials to their owning selected model jobs.
    direct_materials = set()
    resolved_names = {}

    def real_name(raw):
        if raw not in resolved_names:
            resolved_names[raw] = str(real(raw))
        return resolved_names[raw]

    real = port_packages.real_paths()
    for model in models:
        source = shared / Path(model['path']).relative_to(model['_root'])
        found = model_results.get(str(source.resolve()))
        if found is None:  # The scan refused the staged copy: its row says why.
            notes = [row['note'] for row in prepared if row['path'] == str(source.resolve())]
            prepared = [row for row in prepared if row['path'] != str(source.resolve())]
            refusals.refuse(model, ValueError('; '.join(filter(None, notes)) or 'not found among the staged files'))
            continue
        direct_materials.update(real_name(file) for file in found['direct_materials'])
        owners = model.get('_origin_ids') or [model['id']]
        for file in [str(source), *found['files']]:
            origins.setdefault(real_name(file), set()).update(owners)
    absent = set(resolved['missing']) if models and options.get('map_material_fallback') and packages else set()
    for row in prepared:
        if absent and row['path'] in model_results:
            apply_map_material_fallback(row, model_results[row['path']], absent)
        row['_origin_ids'] = sorted(origins.get(row['path'], set())) or [row['id']]
        row['_selection_ids'] = sorted(selection_ids.get(row['path'], set()))
        row['_drawn_by_model'] = row['path'] in direct_materials and row['path'] not in asked_by_name
        if (
            row['path'] not in selection_ids
            and row['path'] not in direct_materials
            and row['action'] != 'Convert model'
        ):
            row.update(
                action='Companion',
                status='Ready',
                note='Fetched dependency closure input; owned model/material conversion generates target assets.',
            )
            row.pop('missing_dependencies', None)
        elif row.get('missing_dependencies'):
            row['status'] = 'Missing dependencies'
    return prepared


def leave_for_merge(run, active):
    """Delete what a finished run made on the way. The merge and what changes the project before it use the project itself
    and the source models, and another run can take the animations of a converted model."""
    from resource_model.companions import companion_files
    from resource_model.source_identity import FILE

    run, sources = Path(run), Path(run) / 'source_inputs'
    made = [*(run / f'job_{index:04d}' for index, row in enumerate(active) if row['action'] != 'Convert model'),
            *(run / name for name in ('source_cache', 'target_cache', 'camo-source-assets')), *run.glob('export_*')]
    for folder in made:
        if folder.is_dir():
            rut_scratch.remove(folder)
    files = [path for path in sources.rglob('*') if path.is_file()]
    models = {path for model in files if model.suffix.lower() == '.mdl' for path in (model, *companion_files(model))}
    for path in files:
        if path not in models and path.name != FILE and path.parent.name != '.port-reports':
            rut_scratch.delete(path)


def _unresolved(warning):
    if warning.startswith(('Unresolved ', 'External GUID reference:')) and not re.fullmatch(
        r'External GUID reference: 0x0+', warning
    ):
        return 'Unresolved dependency: ' + warning + '. Supply the asset or explicitly allow external dependencies.'
    return None


def _refused_natives(files, state, listed, allow_external):
    """The files that cannot be packed, each with its reason."""
    import manifest_core

    refused = {}
    if state['messages'] or manifest_core.problems(state):
        for file in files:
            alone = listed([file])
            if reasons := [*alone['messages'], *manifest_core.problems(alone)]:
                refused[file] = '\n'.join(reasons)
    for entry in state['entries'] if not allow_external else ():
        if reasons := list(filter(None, map(_unresolved, entry['warnings']))):
            refused.setdefault(Path(entry['source']), '\n'.join(reasons))
    return {file: refused[file] for file in files if file in refused}


def stage_native(rows, destination, package_name, emit, warnings=None, allow_external=False, refuse=None):
    """refuse(path, error) is told of each file that cannot be packed; without it the first one ends the staging."""

    import manifest_core
    projects = []
    groups = {}
    for row in rows:
        groups.setdefault(row['_root'], []).append(Path(row['path']))
    source_guids = {str(Path(r['path']).resolve()): r['_source_guid'] for r in rows if r.get('_source_guid')}
    for index, (root, files) in enumerate(groups.items()):
        def listed(files):
            state = manifest_core.initial()
            state.update(name=package_name, assetsDir=root, outputDir=str(destination / 'output'))
            manifest_core.add(state, [str(p) for p in files])
            manifest_core.discover(state)
            return state

        state = listed(files)
        # What a refused file leaves unresolved in another one is found by the next look.
        while refuse and (refused := _refused_natives(files, state, listed, allow_external)):
            for file, reason in refused.items():
                refuse(file, ValueError(reason))
            files = [file for file in files if file not in refused]
            if not files:
                break
            state = listed(files)
        if not files:
            continue
        for entry in state['entries']:
            if str(Path(entry['source']).resolve()) in source_guids:
                entry['fields']['$guid'] = source_guids[str(Path(entry['source']).resolve())]
        if state['messages']:
            raise ValueError('Input discovery did not accept every asset:\n' + '\n'.join(state['messages']))
        errors = manifest_core.problems(state)
        if errors:
            raise ValueError('\n'.join(errors))
        if not state['entries']:
            raise ValueError('No packable native assets were found.')
        stage = destination / f'native_{index}' / 'assets'
        stage.mkdir(parents=True)
        for entry in state['entries']:
            for source in [entry['source'], *entry['companions']]:
                safe_copy(source, root, stage)
            main = Path(entry['source'])
            for suffix in ('.json', '.csv'):
                side = main.with_suffix(suffix)
                if side.is_file():
                    safe_copy(side, root, stage)
            for warning in entry['warnings']:
                if not allow_external and (reason := _unresolved(warning)):
                    raise ValueError(reason)
                event(emit, warning)
                if warnings is not None:
                    warnings.append(warning)
        state['assetsDir'] = str(stage)
        for entry in state['entries']:
            entry['source'] = str(stage / Path(entry['source']).relative_to(root))
        build = manifest_core.manifest(state)
        path = stage.parent / 'build.json'
        path.write_text(json.dumps(build, indent=2), encoding='utf-8')
        projects.append(path)
    return projects


def merge_projects(projects, destination, name, *, deduplicate=True, resume=False, link=False, view=None, emit=None):
    """1 project with the files of several. link shares the files with the projects instead of copying them. That is for
    projects nobody edits by hand; RUT itself replaces a changed file and never writes into it. view: a new manifest_core.View that remembers what is
    read of the finished project, for the packing check after it."""

    import manifest_core
    import port_camos
    if type(deduplicate) is not bool:
        raise ValueError('Deduplication selection must be Boolean.')
    destination = Path(destination).resolve()
    assets = destination / 'assets'

    def prepare(project):
        project = Path(project).resolve(strict=True)
        data = json.loads(project.read_text(encoding='utf-8-sig'))
        if data.get('version') != 8:
            raise ValueError('Converted project does not target RPAK v8.')
        root = Path(data['assetsDir'])
        if not root.is_absolute():
            root = project.parent / root
        root = root.resolve(strict=True)
        if not root.is_dir() or assets.is_relative_to(root) or root.is_relative_to(assets):
            raise ValueError('Merged asset staging must be separate from each input asset root.')
        return data, root
    prepared = list(_ordered_io(prepare, list(projects)))
    if not prepared:
        raise ValueError('Choose at least one converted project to merge.')
    assets.mkdir(exist_ok=resume)
    entries = {}
    input_declarations = 0
    copy_jobs = {}

    def gather(item):
        project_index, (data, root) = item
        files = []
        lists = [entry for entry in data['files'] if port_camos.is_camo_list(entry)]
        data = {**data, 'files': [entry for entry in data['files'] if entry not in lists]}
        lists = [root / Path(entry['_path']).with_suffix('.json') for entry in lists]
        inside_lists = {os.path.normcase(source.relative_to(root).as_posix()) for source in lists}
        for folder, _, names in os.walk(root):
            folder = Path(folder)
            inside = folder.relative_to(root)
            # A linked folder may lead out of the project; its files are then refused.
            if not folder.resolve(strict=True).is_relative_to(root):
                raise ValueError('Asset folder leaves its project: ' + str(folder))
            for file in names:
                source = folder / file
                if source.is_symlink() and not source.resolve(strict=True).is_relative_to(root):
                    raise ValueError('Asset file leaves its project: ' + str(source))
                relative = (inside / file).as_posix()
                if relative == 'conversion.json':
                    receipt = json.loads(source.read_text(encoding='utf-8'))
                    declared = any(
                        str(Path(entry['_path']).with_suffix('.json')).replace('\\', '/') == 'conversion.json'
                        for entry in data['files']
                    )
                    native_receipt = all(
                        key in receipt for key in ('writer_fingerprint', 'outputs', 'packaging_entries')
                    ) or all(key in receipt for key in ('rig', 'packaging_contract', 'sequences', 'outputs'))
                    if not declared and receipt.get('schema') == 1 and native_receipt:
                        # Model conversion provenance is not an engine asset.
                        # Keep each receipt independently instead of colliding
                        # at the shared payload root during multi-model merge.
                        provenance = destination / 'provenance' / f'project-{project_index:04d}.json'
                        provenance.parent.mkdir(parents=True, exist_ok=True)
                        shutil.copyfile(source, provenance)
                        continue
                if os.path.normcase(relative) not in inside_lists:
                    files.append((os.path.normcase(relative), source, relative))
        return data, files, [port_camos.list_patterns(source) for source in lists]
    camo_lists = []
    for data, files, lists in _ordered_io(gather, list(enumerate(prepared))):
        camo_lists += lists
        for key, source, relative in files:
            copy_jobs.setdefault(key, []).append((source, relative))
        for entry in data['files']:
            input_declarations += 1
            key = (entry['_type'], entry['_path'].replace('\\', '/').casefold())
            if (known := entries.get(key)) and (whole := next((e for e in (known, entry) if e.get('disableStreaming')), None)):
                # 1 project needs the texture without streaming, so the shared one does not stream.
                if {**known, 'disableStreaming': True} == {**entry, 'disableStreaming': True}:
                    entries[key] = entry = whole
            if key in entries and entries[key] != entry:
                raise ValueError('Conflicting asset declarations: ' + entry['_path'])
            entries[key] = entry

    def place(group):
        # All files for 1 place stay together for the exact-byte check.
        for source, relative in group:
            copy_into(source, assets / relative, relative, link=link or source.suffix.lower() == '.dds')
    for folder in sorted({(assets / group[0][1]).parent for group in copy_jobs.values()}):
        folder.mkdir(parents=True, exist_ok=True)
    with rut_job_log.item('merging', f'{len(copy_jobs)} files of {len(prepared)} projects'):
        rut_scratch.by_folder(place, copy_jobs.values(), lambda group: assets / group[0][1])
    from port_dedup import deduplicate_assets, order_entries_for_packing

    # Every package goes through here, so this is where the camos of all of its projects come together.
    with rut_job_log.item('merging', 'camo materials'):
        ready = port_camos.use_camo_slot(list(entries.values()), assets, emit)
    if camo_lists:
        ready = port_camos.put_list(ready, assets, name, port_camos.join_lists(camo_lists))
    with rut_job_log.item('merging', f'what is the same in {len(ready)} assets') as row:
        deduplicated, report = deduplicate_assets(ready, assets, texture_content=deduplicate)
        row.note(f'{len(deduplicated)} left')
    with rut_job_log.item('merging', 'the order of the materials'):
        deduplicated = order_entries_for_packing(deduplicated, assets, view=view)
    report['dependency_first_material_order'] = True
    report['source_manifest_declarations'] = input_declarations
    report['same_path_duplicates_removed'] = input_declarations - len(entries)
    (destination / 'deduplication.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    result = {
        'name': name,
        'version': 8,
        'assetsDir': str(assets),
        'outputDir': str(destination / 'output'),
        'keepDevOnly': True,
        'streamFileMandatory': f'paks/Win64/{name}.starpak',
        'streamFileOptional': f'paks/Win64/{name}.opt.starpak',
        'files': sorted(deduplicated, key=lambda e: manifest_core.ORDER.get(e['_type'], 999)),
    }
    if decals := [row for data, _ in prepared for row in data.get('decals', ())]:
        import runtime_skins

        runtime_skins.link_decals(result, decals)
    path = destination / 'build.json'
    path.write_text(json.dumps(result, indent=2), encoding='utf-8')
    if camo_lists:
        port_camos.describe(result['files'], assets, name, destination, emit)
    return path, result


def _textures_to_plan(active):
    """1 DDS per content, in the order of the materials."""
    unique = {}
    for row in active:
        for binding in row.get('_preflight_texture_bindings', ()):
            if Path(binding['path']).suffix.casefold() == '.dds':
                unique.setdefault(binding['sha256'], binding)
    return list(unique.values())


def _plan_shared_dds(textures, cancel):
    """Populate immutable DDS entries once per admitted digest, in source order."""
    from batch_work_cache import shared_dds

    def plan(binding):
        path = Path(binding['path'])
        planned = shared_dds(path)
        if planned is None:
            return None
        if planned['sha256'] != binding['sha256'] or planned['bytes'] != binding['bytes']:
            raise ValueError('DDS source changed after preflight: ' + str(path))
        return dict(source=str(path), route=planned['route'], sha256=planned['sha256'], bytes=planned['bytes'])
    # Admission covers concurrent whole-file reads and SHA validation.
    largest = max((t['bytes'] for t in textures), default=0)
    worker_mib = 64 + ((2 * largest + (1 << 20) - 1) >> 20)
    return [
        result
        for result in _ordered_io(plan, textures, cancel=cancel, worker_mib=worker_mib)
        if result is not None
    ]


def _material_worker(index, row, job, options, cache):
    # The parent leases this cache for the lifetime of the pool.
    from batch_work_cache import worker_scope
    with worker_scope(cache):
        return _convert_material_job(index, row, job, options)


def _convert_material_job(index, row, job, options):
    policy = shader_module('skinned_frame_policy')
    color, frame = row.get('_material_vertex_color'), row.get('_material_frame_encoding', 'packed')
    with policy.frame_profile(frame), policy.vertex_color_profile(color) as without_color:
        report = _convert_material_row(index, row, job, options)
        if without_color:
            # Another shader than for meshes with vertex colors, so another name: runs merged later can hold both.
            rut_scratch.remove(job)
            report = _convert_material_row(index, dict(row, _material_variant='_no_vertex_color'), job, options)
        return report


def _convert_material_row(index, row, job, options):
    source = Path(row['path'])
    report = {'warnings': [], 'events': []}
    emit = report['events'].append
    cancel = None
    if row.get('_map_material_reason'):
        root = Path(row['_root'])
        relative = material_route_key(source.relative_to(root).with_suffix('').as_posix(), fold=False)
        report['fallback'] = convert_map_material(
            json.loads(source.read_bytes()),
            source,
            root,
            job,
            f'port_material_{index}',
            own_material_name(relative, row),
            row['_owner_family'],
            row.get('_material_frame_encoding', 'packed'),
        )
        return report
    relative = source.relative_to(row['_root']).with_suffix('').as_posix()
    relative = material_route_key(relative, fold=False)
    source_relative = relative
    relative = own_material_name(relative, row)
    if row.get('_material_frame_encoding', 'packed') == 'float32':
        report['normal_tangent_profile'] = 'float32'
    selected_route = None
    if row['action'] == 'Convert hologram':
        import port_materials
        profile = port_materials.inspect_material(
            source,
            row['_root'],
            options.get('material_policy', 'compatible'),
            draw_family=row.get('_vmt_draw_family'),
            runtime_proxy_contract=row.get('_runtime_proxy_contract'),
        )
        if profile.get('profile') in BASIC_MODEL_PROFILES:
            from port_vmt_basic_model import convert_basic
            convert_basic(
                source,
                job,
                f'port_material_{index}',
                relative,
                row['_root'],
                options.get('material_policy', 'compatible'),
                draw_family=row.get('_vmt_draw_family', 'sknp'),
            )
        else:
            port_materials.convert_material(
                source,
                job,
                f'port_material_{index}',
                relative,
                source_root=row['_root'],
                policy=options.get('material_policy', 'compatible'),
                emit=emit,
                cancel=cancel,
                draw_family=row.get('_vmt_draw_family') or 'sknp',
                runtime_proxy_contract=row.get('_runtime_proxy_contract'),
            )
            if port_materials.APPROXIMATION not in report['warnings']:
                report['warnings'].append(port_materials.APPROXIMATION)
        append_material_receipt_warnings(report, job / 'material-conversion.json')
    elif row['action'] == 'Use target equivalent':
        import port_materials
        original = row.get('_target_name') or json.loads(source.read_text(encoding='utf-8-sig'))['name']
        template = row['_resolved_target']
        port_materials.stage_target_material(
            template, job, f'port_material_{index}', rename=own_target_name(row), emit=emit, cancel=cancel
        )
        selected = Path(template['material_json']).relative_to(template['assets_root'])
        if renamed := own_target_name(row):
            selected = port_materials.renamed_material(selected, renamed)
        selected_route = selected.with_suffix('.rpak').as_posix()
        if row.get('_source_material'):
            body = json.loads((job / 'assets' / selected).read_text(encoding='utf-8-sig'))
            if tuple(row['_source_size']) != (body['width'], body['height']):
                raise ValueError(f'{source.name} shows only a part of {row["_source_material"]}. Only a whole image can be converted.')
        else:
            report['warnings'].append(
                f'{original}: the Season 3 version of this material is used, which can look different.'
            )
    elif row.get('_vmt_profile') == 'rgdu-projected-impact':
        from port_vmt_projected import convert_projected
        convert_projected(source, job, f'port_material_{index}', relative, Path(row['_root']), cancel=cancel)
        report.setdefault('projection_contracts', []).append(
            json.loads((job / 'projection-contract.json').read_text(encoding='utf-8'))
        )
        append_material_receipt_warnings(report, job / 'material-conversion.json')
    elif row.get('_vmt_profile') == 'rgdu-vgui-two-layer':
        from port_vmt_vgui import convert_vgui
        convert_vgui(
            source,
            job,
            f'port_material_{index}',
            relative,
            Path(row['_root']),
            Path(row['_resolved_target']['material_json']),
            policy=options.get('material_policy', 'compatible'),
            cancel=cancel,
        )
        append_material_receipt_warnings(report, job / 'material-conversion.json')
    elif row.get('_vmt_profile') == 'opaque-rigid-two-layer':
        from port_vmt_opaque_model import convert_opaque
        convert_opaque(
            source,
            job,
            f'port_material_{index}',
            relative,
            Path(row['_root']),
            draw_family=row.get('_vmt_draw_family', 'rgdp'),
            policy=options.get('material_policy', 'compatible'),
            emit=emit,
            cancel=cancel,
            runtime_proxy_contract=row.get('_runtime_proxy_contract'),
        )
        append_material_receipt_warnings(report, job / 'material-conversion.json')
    elif row.get('_vmt_profile') == 'vmt-lit-surface':
        from port_vmt_surface_model import convert_surface
        convert_surface(
            source,
            job,
            f'port_material_{index}',
            relative,
            Path(row['_root']),
            draw_family=row['_vmt_draw_family'],
            policy=options.get('material_policy', 'compatible'),
            normal_tangent_profile=row.get('_material_frame_encoding', 'packed'),
        )
        append_material_receipt_warnings(report, job / 'material-conversion.json')
    elif row.get('_vmt_profile') == 'wldu-unlit-grid':
        from port_vmt_world_grid import convert_world_grid
        convert_world_grid(
            source,
            job,
            f'port_material_{index}',
            relative,
            Path(row['_root']),
            policy=options.get('material_policy', 'compatible'),
            cancel=cancel,
        )
        append_material_receipt_warnings(report, job / 'material-conversion.json')
    elif row.get('_vmt_profile') == 'sknp-camera-monitor':
        from port_vmt_camera_monitor import convert_camera_monitor
        convert_camera_monitor(source, job, f'port_material_{index}', relative, Path(row['_root']), cancel=cancel)
        append_material_receipt_warnings(report, job / 'material-conversion.json')
    elif row.get('_vmt_profile') in {
        'translucent-rigid-vmt-proxy',
        'opaque-skinned-znear-proxy',
        'skinned-mesh-decal-proxy',
        'skinned-damage-arrow-proxy',
    }:
        import port_materials
        port_materials.convert_material(
            source,
            job,
            f'port_material_{index}',
            relative,
            None,
            source_root=row['_root'],
            policy=options.get('material_policy', 'compatible'),
            emit=emit,
            cancel=cancel,
            draw_family=row['_vmt_draw_family'],
            vertex_color_stream=row.get('_vmt_vertex_color_stream'),
            runtime_proxy_contract=row.get('_runtime_proxy_contract'),
        )
        append_material_receipt_warnings(report, job / 'material-conversion.json')
    else:
        from import_tf2_material import import_material
        import_material(
            source,
            job,
            f'port_material_{index}',
            relative,
            target=row.get('_material_geometry_target'),
            policy=options.get('material_policy', 'compatible'),
            normal_tangent_profile=row.get('_material_frame_encoding', 'packed'),
        )
    generated = json.loads((job / 'build.json').read_text(encoding='utf-8-sig'))
    main = []
    for entry in generated['files']:
        if entry['_type'] != 'matl':
            continue
        metadata = Path(generated['assetsDir']) / Path(entry['_path']).with_suffix('.json')
        material = json.loads(metadata.read_text(encoding='utf-8-sig'))
        if (entry['_path'] == selected_route) if selected_route else (material.get('name') == relative):
            main.append((entry, material))
    if len(main) != 1:
        raise ValueError('The material converter did not identify one unambiguous main material.')
    entry, material = main[0]
    from import_unlit_trans_skn import keeps_scene_in_front
    report.update(entry=entry, shader_type=material['shaderType'], source_relative=source_relative)
    if keeps_scene_in_front(material):
        report['draws_first'] = True
    return report


def _model_options(options):
    return dict(
        physics_mode=options.get('physics_mode', 'omit'),
        animation_projects=options.get('animation_projects', []),
        workers=options.get('model_workers', 1),
        backend=options.get('model_backend'),
        collision_mapping=options.get('model_collision_mapping'),
        surface_manifest=options.get('model_surface_manifest'),
        collision_tolerance=options.get('model_collision_tolerance', 0.001),
        surface_cache=options.get('model_surface_cache'),
        source_surface_manifest=options.get('model_source_surface_manifest'),
        source_surface_cache=options.get('model_source_surface_cache'),
    )


def _collision_surfaces(rows, options, folder, selected=()):
    """Give every model row the surface lists its collision needs: the one of Season 3 and the one of its own game.

    The triangles of a model name their surface by a number of the game it comes from. A list next to the unpacked
    models counts first, else that of the installed Titanfall 2 for its own models. Lists chosen by the caller stay.
    `selected` are the rows as chosen: a port works on copies, which are no longer next to their list."""
    chosen = ('model_collision_mapping', 'model_surface_manifest', 'model_surface_cache')
    if options.get('physics_mode', 'omit') == 'omit' or any(options.get(key) for key in chosen):
        return
    models = [row for row in rows if row['action'] == 'Convert model' and Path(row['path']).suffix.lower() == '.mdl']
    if not any(row.get('has_collision') or row.get('physics_bytes') for row in models):
        return
    import port_sounds
    from source_folders import folders
    import tfc_route

    ship = port_sounds.target_ship([])
    if not ship:
        raise ValueError(
            'Collision needs the surface list of Season 3, and no Season 3 install was found. '
            'Choose the game folder in Settings, or port without collision.'
        )
    target = tfc_route.model_target_surfaces({'target_install': str(ship.parents[1])}, folder)
    made = {}
    origins = {row['id']: row['_root'] for row in selected if row.get('_root')}

    def source(row):
        roots = [origins[name] for name in (*row.get('_origin_ids', ()), row['id']) if name in origins]
        root = Path(roots[0] if roots else row['_root'])
        own = tfc_route.surface_manifest(root, 'source')
        if own is None and row.get('source_version') != '53':
            return None
        key = root if own else None
        if key not in made:
            install = None if own else port_sounds.source_install([])[0]
            recipe = {'source_surface_manifest': str(own)} if own else {'source_install': [*map(str, folders(install))] if len(folders(install)) > 1 else str(install)}
            made[key] = (
                tfc_route.model_source_surfaces(recipe, folder / f'source_{len(made)}', host_executable())
                if own or install else None
            )
        return made[key]

    for row in models:
        row['_surfaces'] = {'surface_cache': target}
        if found := source(row):
            row['_surfaces']['source_surface_cache'] = found


def _shared_libraries(found, physics_mode):
    """[({identity: animation file}, profile, [model])]: the files that more than 1 model includes, apart for each group of models
    that has any in common. A file that one of them includes itself is then in the same group."""
    from port_native_converter import shared_profile

    users = {}
    for index, _, _, libraries, _ in found:
        for path in set(libraries.values()):
            users.setdefault(path, []).append(index)
    groups = []
    for index, row, _, libraries, absent in found:
        shared = {name: path for name, path in libraries.items() if len(users[path]) > 1}
        if not shared:
            continue
        group = [shared, shared_profile(row['path'], physics_mode, absent), [index]]
        for other in list(groups):
            if other[1] == group[1] and not set(other[0].values()).isdisjoint(group[0].values()):
                groups.remove(other)
                group = [{**other[0], **group[0]}, group[1], other[2] + group[2]]
        groups.append(group)
    # Of the models that share a file, some can ask other things of it. Alone with its files, a model converts them itself.
    return [group for group in groups if len(group[2]) > 1]


def _model_worker(index, row, job, policy, cache):
    import port_models
    from batch_work_cache import worker_scope
    with worker_scope(cache):
        if 'shared' in row:
            from port_native_converter import convert_libraries

            return convert_libraries(row['shared'], job, row['profile'], workers=policy.get('workers', 1), backend=policy.get('backend'))
        return port_models.convert_model(Path(row['path']), job, converted_before=row.get('converted_before', ()), **{**policy, **row.get('policy', {}), **row.get('surfaces', {})})


class _EarlyModels:
    """The models of a run that convert while its materials are still looked up, because a model reads none of them.

    take() gives a result only for a model that the finished plan asks for with the same key. All others convert as usual."""

    def __init__(self, scope, cancel, run, options, keys, emit, selected):
        self.scope, self.cancel, self.run, self.options, self.keys, self.emit, self.selected = scope, cancel, run, options, keys, emit, selected
        self.rows, self.asked, self.results, self.errors = [], {}, {}, {}
        self.known, self.lock, self.told, self.listener = threading.Event(), threading.Lock(), [], None
        self.wait, self.failed = None, set()

    def start(self, rows):
        self.wait = _in_background(self.scope, self.cancel, lambda stop: self._work(rows, stop))

    def _work(self, rows, stop):
        from port_preflight import deduplicate_conversion_rows
        try:
            keys = self.keys()
            if not keys.cache:  # without keys nothing tells later whether a result is still the right one
                return
            rows, _ = deduplicate_conversion_rows(rows, self.options, cancel=stop)
            _collision_surfaces(rows, self.options, self.run / 'surfaces', self.selected)
            self.rows = rows
            self.known.set()
            self.results = _model_batch(
                rows, self.run, self.options, keys, self.emit, stop, self._ended, self.errors.__setitem__, name='job_model_{:04d}', asked=self.asked
            )
        except InterruptedError:
            raise
        except Exception as error:
            rut_job_log.warn(f'The models convert after the materials are known, not beside that: {error}')
        finally:
            self.known.set()

    def _ended(self, index):
        with self.lock:
            self.told.append(index)
            if self.listener:
                self.listener(index)

    def surfaces(self, active):
        """Give the models the surface lists that their early conversion used. Returns the models without one."""
        if self.wait:
            self.known.wait()
        known = {row['path']: row for row in self.rows}
        late = []
        for row in active:
            if row['action'] == 'Convert model' and (early := known.get(row['path'])):
                if '_surfaces' in early:
                    row['_surfaces'] = early['_surfaces']
            else:
                late.append(row)
        return late

    def take(self, active, finished, refuse):
        """{index: result} of the active models that are converted, after the last one has ended."""
        if not self.wait:
            return {}
        places = {row['path']: index for index, row in enumerate(active) if row['action'] == 'Convert model'}
        found = {number: places[row['path']] for number, row in enumerate(self.rows) if row['path'] in places}
        same = {}

        def is_same(number):
            """Whether the plan asks the same of this model as its early conversion did."""
            if number not in same:
                index = found.get(number)
                same[number] = index is not None and self.asked.get(number) == self.keys().key(active[index], index)
            return same[number]

        def told(number):
            if is_same(number):
                finished(found[number])

        with self.lock:
            self.listener = told
            for number in self.told:
                told(number)
        self.wait()
        for number, error in self.errors.items():
            if is_same(number):
                refuse(found[number], error)
        self.failed = {found[number] for number in self.errors if is_same(number)}
        return {found[number]: result for number, result in self.results.items() if is_same(number)}


def _model_batch(active, run, options, keys, emit, cancel, finished=None, refuse=None, *, name='job_{:04d}', asked=None, without=()):
    """{index: (result, whether it was kept)}. name: of the folder of a job. asked: gets {index: key}. without: indices that are done."""
    # Map props normally form hundreds of independent, single-model projects.
    # A process grant above one can serve independent single-model projects.
    # Each child still runs the original serial converter, never a nested pool.
    requested = options.get('model_workers', 1)
    if requested == 1 or options.get('model_backend') not in (None, 'process'):
        return {}
    if options.get('animation_projects'):
        return {}
    candidates = [(i, r) for i, r in enumerate(active) if r['action'] == 'Convert model' and i not in without]
    if len(candidates) < 2:
        return {}
    from resource_model.companions import companion_files
    from resource_model.source_project import resolve_libraries

    def size(path):
        return path.stat().st_size + sum(file.stat().st_size for file in companion_files(path))

    found = []
    for index, row in candidates:
        check_cancel(cancel)
        path = Path(row['path'])
        if path.suffix.lower() != '.mdl':
            continue
        with path.open('rb') as stream:
            if stream.read(8) not in (struct.pack('<4sI', b'IDST', v) for v in (48, 49, 52, 53)):
                continue
        try:
            libraries = resolve_libraries(path, absent=(absent := []))
            key = keys.key(row, index, libraries=libraries)
        except Exception as error:
            if not refuse:
                raise
            refuse(index, error)
            continue
        found.append((index, row, key, libraries, absent))
    if len(found) < 2:
        return {}
    # The animations that several models include are work of their own, so that all these models then convert side by side.
    # Models that are all kept from before need none.
    shared, folders = [], {}
    for libraries, profile, models in _shared_libraries(found, options.get('physics_mode', 'omit')):
        if all(keys.kept(key) for index, _, key, _, _ in found if index in models):
            continue
        number = -1 - len(shared)
        folders[number] = run / name.format(-number).replace('job', 'libraries', 1)
        shared.append((number, {name: str(path) for name, path in libraries.items()}, profile, models))
    found = [(index, row, key, sorted(set(libraries.values()))) for index, row, key, libraries, _ in found]
    # Should that fail, or ask other things than a model does, the first model in order that needs a library and can be converted
    # converts it. Only the others that need it wait for that one; they read what it converted.
    users = {}
    for number, libraries, _, models in shared:
        for path in map(Path, libraries.values()):
            for model in models:
                users.setdefault((path, model), []).append(number)
    for path in {path for *_, libraries in found for path in libraries}:
        needed = [index for index, _, _, libraries in found if path in libraries]
        for model in needed:
            users.setdefault((path, model), []).extend(needed)
    job_keys = {index: key for index, _, key, _ in found}
    if asked is not None:
        asked.update(job_keys)
    made, failed = set(), set()

    def ready(task):
        """The task with what it reads from other models, or None while one of those still works."""
        index, row, job, key, weight = task
        if 'shared' in row:
            return task
        before, converts = set(), False
        for path in row['libraries']:
            first = next(user for user in users[path, index] if user == index or user not in failed)
            if first == index:
                converts = True
            elif first in made:
                before.add(first)
            else:
                return None
        kept = [(folders.get(other, run / name.format(other)), job_keys[other]) for other in sorted(before)]
        # A model that converts libraries does that on more cores; the work around it has a process of its own.
        own = {} if converts or len(found) < 4 else {'workers': 1, 'backend': 'serial'}
        return index, {**row, 'policy': own, 'converted_before': [str(folder) for folder, _ in kept], 'kept_before': [pair for pair in kept if pair[1]]}, job, key, weight

    def ended(index, error=None):
        (made if error is None else failed).add(index)
        if index < 0:
            if error is not None:
                rut_job_log.warn(f'{folders[index].name}: the models that share these animations convert them themselves: {error}')
        elif error is not None:
            refuse(index, error)
        elif finished:
            finished(index)

    # The longest way to the end first: a model counts with the longest of those that wait for it.
    weights = {}
    for index, row, _, libraries in reversed(found):
        waiting = [weights[user] for path in libraries if users[path, index][0] == index for user in users[path, index][1:]]
        weights[index] = size(Path(row['path'])) + sum(map(size, libraries)) + max(waiting, default=0)
    tasks = [
        (index, {'path': str(row['path']), 'surfaces': row.get('_surfaces', {}), 'libraries': libraries}, run / name.format(index), key, weights[index])
        for index, row, key, libraries in found
    ]
    for number, libraries, profile, models in shared:
        key = job_keys[number] = keys.library_key({name: Path(path) for name, path in libraries.items()}, profile)
        weight = sum(size(Path(path)) for path in set(libraries.values())) + max(weights[model] for model in models)
        tasks.append((number, {'path': libraries[min(libraries)], 'shared': libraries, 'profile': profile}, folders[number], key, weight))
    policy = dict(_model_options(options), dependencies=options.get('dependencies', {}))
    results = _project_batch(tasks, policy, keys, emit, cancel, _model_worker, 'models', worker_limit=requested, finished=ended, refuse=refuse and ended, ready=ready)
    return {index: result for index, result in results.items() if index >= 0}


def _material_batch(active, run, options, keys, emit, cancel, finished=None, refuse=None):
    from port_jobs import MATERIALS
    tasks = []
    for index, row in enumerate(active):
        if row['action'] not in MATERIALS:
            continue
        check_cancel(cancel)
        try:
            size = Path(row['path']).stat().st_size + sum(t['bytes'] for t in row.get('_preflight_texture_bindings', []))
            tasks.append((index, row, run / f'job_{index:04d}', keys.key(row, index), size))
        except Exception as error:
            if not refuse:
                raise
            refuse(index, error)
    policy = {'material_policy': options.get('material_policy', 'compatible')}
    return _project_batch(tasks, policy, keys, emit, cancel, _material_worker, 'materials', finished=finished, refuse=refuse)


def _source_roots(active):
    return sorted({str(Path(row['_root']).resolve()) for row in active if row.get('_root')})


def _camo_materials(active):
    """Source materials that carry the native camo flag."""
    found = []
    for row in active:
        path = Path(row['path'])
        if row.get('_type') == 'matl' and path.suffix.lower() == '.json':
            flags = json.loads(path.read_text(encoding='utf-8-sig')).get('glueFlags', 0)
            if (flags if isinstance(flags, int) else int(flags, 0)) & 0x40000:
                found.append(str(path))
    return found


def _in_background(scope, cancel, work):
    """Start work(stop) on its own thread and return the call that waits for its result.

    Leaving the scope sets stop and waits, so that nothing writes to a run that has ended.
    """
    ended = threading.Event()

    class Stop:
        def is_set(self):
            return ended.is_set() or (cancel is not None and cancel.is_set())

    pool = scope.enter_context(futures.ThreadPoolExecutor(max_workers=1))
    scope.callback(ended.set)
    return pool.submit(copy_context().run, work, Stop()).result


def _project_batch(tasks, policy, keys, emit, cancel, worker, label, *, worker_limit=None, finished=None, refuse=None, ready=None):
    """refuse(index, error) is told of each task that fails and the others go on; without it the first one ends the batch.

    ready(task) gives the task to run, or None while it waits for another one. The largest that can start is started next."""
    from port_jobs import project, material_groups, project_workers
    results = {}
    for workers, group in material_groups(tasks, worker_limit=worker_limit):
        event(emit, f'Converting {len(group)} {label} with {workers} workers.')
        # Only misses start child interpreters. Cache I/O and publication remain
        # concurrent, and a later failure cannot discard already completed work.
        # Reuse the port's lazy spawn pool across material and model grants.
        # The dispatchers bound submissions even when the shared pool is larger.
        with project_workers(workers) as pool:

            def dispatch(task):
                index, row, job, key, _ = task
                check_cancel(cancel)
                args = (index, row, job, policy, keys.cache)

                def produce():
                    if workers == 1:
                        return worker(*args)
                    return pool.submit(worker, *args).result()
                with rut_job_log.item('asset', row['path'], counted='shared' not in row, text=str(row.get('action', ''))):
                    try:
                        return project(keys.cache, key, job, produce, pool, before=row.get('kept_before', ()))
                    except Exception as error:
                        error.add_note(label + ': ' + str(row['path']))
                        raise
            with futures.ThreadPoolExecutor(max_workers=workers) as io:
                # Start the largest inputs first within their memory grant.
                waiting, pending = sorted(group, key=lambda t: -t[-1]), {}
                try:
                    while waiting or pending:
                        later = []
                        for task in waiting:
                            free = len(pending) < workers
                            known = (ready(task) if ready else task) if free else None
                            if known is not None:
                                pending[io.submit(dispatch, known)] = task[0]
                            else:
                                later.append(task)
                        waiting = later
                        if not pending:
                            raise RuntimeError(f'{len(waiting)} {label} wait for each other')
                        done, _ = futures.wait(pending, return_when=futures.FIRST_COMPLETED)
                        check_cancel(cancel)
                        for future in done:
                            index = pending.pop(future)
                            try:
                                results[index] = future.result()
                            except Exception as error:
                                if not refuse:
                                    raise
                                refuse(index, error)
                                continue
                            if finished:
                                finished(index)
                            if len(results) % 25 == 0 or len(results) == len(tasks):
                                event(emit, f'{label.capitalize()} ready: {len(results)}/{len(tasks)}')
                finally:
                    for future in pending:
                        future.cancel()
    return results


def _relink_bundle(task, links_by_frame, allow_external):
    """Edit a single project's models sequentially under its own receipt."""
    import port_models
    import runtime_skins
    import studio_skins
    from resource_model.receipts import record_native_edits
    source, files, assets, manifest, widened = task
    results = []
    for file, frame in files:
        def made(name, kind, links=links_by_frame[frame]):
            return port_models.linked_material(links, name, kind)
        decals = runtime_skins.decals(source, file, made)
        skins = runtime_skins.add(source, file, made)
        linked = port_models.relink_materials(
            file, links_by_frame[frame], required_rigid_shader='rgdc' if widened else None
        )
        if decals:
            linked['decals'] = decals
        if first := port_models.materials_drawn_first(links_by_frame[frame]):
            before = file.read_bytes()
            if (ordered := studio_skins.draw_first(before, first)) != before:
                staged = file.with_suffix('.ordered')
                staged.write_bytes(ordered)
                rut_scratch.replace(staged, file)
                linked['sha256'] = hashlib.sha256(ordered).hexdigest()
        native_receipt = assets / 'conversion.json'
        if native_receipt.is_file():
            record_native_edits(assets, [file.relative_to(assets).as_posix()], stage='material-relink', details=linked,
                                before=('runtime-skins',) if skins else ())
        conversion_receipt = manifest.parent / 'model-conversion.json'
        if conversion_receipt.is_file():
            receipt = json.loads(conversion_receipt.read_bytes())
            receipt['material_relink'] = linked
            conversion_receipt.write_text(json.dumps(receipt, indent=2), encoding='utf-8')
        if linked.get('unresolved') and not allow_external:
            raise ValueError(
                'Model material references remain unresolved. Supply supported source materials, or explicitly allow '
                'external dependencies:\n'
                + '\n'.join(map(str, linked['unresolved']))
            )
        results.append(linked)
    return results


def _relink_partition(tasks, links_by_frame, allow_external):
    """The result of each model, or the error that it ended with."""
    results = []
    for index, task, _ in tasks:
        try:
            results.append((index, _relink_bundle(task, links_by_frame, allow_external)))
        except Exception as error:
            results.append((index, error))
    return results


def _relink_models(models, material_links, frame_material_links, options, report, emit, cancel, refuse=None):
    """refuse(place, error) is told of each model that cannot be linked; without it the first one ends the port."""
    if not models:
        return
    import port_models
    from port_jobs import material_groups, project_workers
    links_by_frame = {}
    tasks = []
    seen = set()
    limit = options.get('model_workers', 1)
    if options.get('model_backend') not in (None, 'process'):
        limit = 1
    for index, (source, converted) in enumerate(models):
        check_cancel(cancel)
        files = []
        for file in map(Path, converted['files']):
            if file.suffix.lower() != '.rmdl':
                continue
            frame = port_models.output_model_frame_profile(file)
            if frame not in links_by_frame:
                links_by_frame[frame] = port_models.material_links(
                    {**material_links, **frame_material_links.get(frame, {})}
                )
            files.append((file, frame))
        if not files:
            continue
        assets = Path(converted['assets_dir'])
        manifest = Path(converted['manifest'])
        # Only independent bundles can safely update their receipts in parallel.
        roots = {assets.resolve(), manifest.parent.resolve()}
        if seen.intersection(roots):
            limit = 1
        seen.update(roots)
        widened = (converted.get('static_geometry') or {}).get('position_stream') == 'float32'
        task = (source, files, assets, manifest, widened)
        size = sum(Path(file).stat().st_size for file in converted['files'])
        tasks.append((index, task, size))
    allow_external = options.get('allow_external', False)
    results = {}
    for workers, group in material_groups(tasks, worker_limit=limit):
        if workers == 1:
            for item in group:
                check_cancel(cancel)
                results.update(_relink_partition([item], links_by_frame, allow_external))
            continue
        # Balance whole bundles by size. Serialize the validated mapping once
        # per partition rather than hundreds of times for individual props.
        partitions = [[] for _ in range(workers)]
        loads = [0] * workers
        for item in sorted(group, key=lambda t: -t[-1]):
            slot = min(range(workers), key=loads.__getitem__)
            partitions[slot].append(item)
            loads[slot] += item[-1]
        with project_workers(workers) as pool:
            pending = [pool.submit(_relink_partition, part, links_by_frame, allow_external) for part in partitions]
            try:
                for future in futures.as_completed(pending):
                    check_cancel(cancel)
                    results.update(future.result())
            finally:
                for future in pending:
                    future.cancel()
    for index, (source, _) in enumerate(models):
        if isinstance(error := results.get(index), Exception):
            if not refuse:
                raise error
            refuse(index, error)
            continue
        for linked in results.get(index, ()):
            report.setdefault('material_links', []).append(linked)
            if linked.get('unresolved'):
                report['warnings'].append('Unresolved model materials: ' + ', '.join(map(str, linked['unresolved'])))
            event(emit, f'Relinked {linked.get("linked",0)} model material slots from their converted outputs.')
        outputs = [str(file) for file in models[index][1].get('files', []) if str(file).lower().endswith('.rmdl')]
        emit({'kind': 'asset-converted', 'path': source, 'outputs': outputs})


def _port_name(rows, options, *_, **__):
    """Several parts of a package are ported side by side under its name, each into its own folder."""
    name, output = options.get('package_name', 'ported_assets'), str(options.get('output') or '').strip()
    return f'{name} in {Path(output).name}' if output else name


@rut_job_log.tracked('port', name=_port_name)
def run_port(rows, options, emit=None, cancel=None):

    import port_packages
    emit = rut_job_log.follow(emit)
    target = options.get('target', 'apex-s3')
    if target not in TARGETS:
        raise ValueError('Unsupported target.')
    if not rows:
        raise ValueError('Choose assets first.')
    from port_refusals import Refusals
    refusals = Refusals(rows, emit, cancel)
    rows = refusals.ready(rows)
    refusals.none_left(options, emit)
    name = options.get('package_name', 'ported_assets')
    if not re.fullmatch(r'[A-Za-z][A-Za-z0-9_-]{0,63}', name):
        raise ValueError(
            'Use a package name starting with a letter, followed by up to 63 letters, digits, underscores or hyphens.'
        )
    dependencies = options.get('dependencies', {})
    for key in ('source_packages', 'target_packages'):
        if not isinstance(options.get(key, []), list):
            raise ValueError(key + ' must be a list of explicitly selected packages.')
        for package in options.get(key, []):
            allowed = {'.rpak', '.vpk'} if key == 'source_packages' else {'.rpak'}
            if Path(package).suffix.lower() not in allowed or not Path(package).is_file():
                raise ValueError('Missing or unsupported package: ' + str(package))
    if options.get('pack'):
        for dep in ('repak', 'rsx'):
            if not dependencies.get(dep) or not Path(dependencies[dep]).is_file():
                raise ValueError(
                    'Locate ' + dep + ' before packing. ReSource ReSearch is required for package validation.'
                )
    output = Path(options.get('output', '')).expanduser().resolve()
    if not str(options.get('output', '')).strip():
        raise ValueError('Choose an output directory.')
    output.mkdir(parents=True, exist_ok=True)
    run = output / (name + '_' + time.strftime('%Y%m%d-%H%M%S') + '_' + uuid.uuid4().hex[:6])
    run.mkdir()
    log_path = run / 'port.log'
    # Kept open: a virus scanner checks the whole file each time it is opened, and there are thousands of lines.
    log, writing = log_path.open('a', encoding='utf-8', buffering=1), threading.Lock()
    outer_emit = emit

    def emit(item):
        if item.get('kind') == 'log':
            with writing:
                log.write(item['message'] + '\n')
        if outer_emit:
            outer_emit(item)
    report = {
        'schema': 'resource-port-report-v1',
        'target': target,
        'status': 'running',
        'run': str(run),
        'validation': 'pending',
        'assets': [],
        'warnings': ['Offline validation does not establish in-game compatibility.'],
    }
    expanded = []
    reads = read_files(rows)
    for package in dict.fromkeys(package for row in rows for package in row.get('_packages', ())):
        reads[package] = fingerprint(Path(package))
    from batch_work_cache import cache_scope
    work_cache = Path(options.get('work_cache') or output / '.resource-port-work-cache').resolve()
    from contextlib import ExitStack
    from resource_model.concurrency import ProgramPool, model_batch, start_workers
    scope = ExitStack()
    scoped_cache = scope.enter_context(cache_scope(work_cache if options.get('deduplicate', True) else None))
    scope.enter_context(model_batch())
    try:
        event(emit, 'Starting experimental Apex Season 3 port.')
        if options.get('model_backend') != 'serial':
            start_workers(len(rows), WORKER_MODULES)
        emit({'kind': 'stage', 'stage': 'inspect', 'count': len(rows)})
        from port_jobs import JobKeys, project
        keys = _in_background(scope, cancel, lambda stop: JobKeys(scoped_cache, options))
        early = _EarlyModels(scope, cancel, run, options, keys, emit, rows)

        def take_in(row):
            work = 'export and inspect' if '_request' in row else 'check'
            with rut_job_log.item('input', row['path'], counted=True, text=work):
                if '_request' in row:
                    rsx = dependencies.get('rsx') or row['_request'].get('dependencies', {}).get('rsx')
                    if not rsx:
                        raise ValueError('Locate ReSource ReSearch to export this selection.')
                    export = run / ('export_' + row['id'])
                    if row['_asset'].get('container_type') == 'VPK':
                        event(emit, 'Extracting the VPK to resolve the selected asset’s loose dependencies.')
                        port_packages.unpack_vpk(
                            rsx,
                            row['_asset']['container_path'],
                            export,
                            emit=emit,
                            cancel=cancel,
                        )
                        raw = row['_asset']['name'].replace('\\', '/')
                        selected = (export / raw).resolve()
                        if not selected.is_relative_to(export.resolve()) or not selected.is_file():
                            raise ValueError('Selected VPK file was not extracted at its recorded path.')
                        evidence = {}
                        if selected.suffix.lower() == '.mdl':
                            import port_resolution
                            resolved = port_resolution.resolve_vpk_materials(
                                selected, export, row['_packages'], rsx, emit, cancel
                            )
                            evidence = resolved['evidence']
                            if resolved['missing']:
                                event(
                                    emit,
                                    f'{len(resolved["missing"])} model materials were not found in the supplied RPAKs.',
                                )
                        found = scan([selected], target, dependencies, emit, cancel, evidence=evidence, options=options)
                    else:
                        port_packages.extract_selection(
                            rsx, row['_packages'], row['_asset']['guid'], export, emit=emit, cancel=cancel
                        )
                        found = scan(
                            [export],
                            target,
                            dependencies,
                            emit,
                            cancel,
                            evidence=port_packages.load_source_evidence(export),
                            options=options,
                        )
                    bad = [r for r in found if r['status'] != 'Ready']
                    if bad:
                        raise ValueError(
                            'Export contains unsupported conversion inputs:\n'
                            + '\n'.join(r['path'] + ': ' + r['note'] for r in bad)
                        )
                    for made in found:
                        made['_origin_ids'] = [row['id']]
                        if row['_asset'].get('type') == 'matl':
                            made['_asked_by_name'] = True
                    return found
                if fingerprint(Path(row['path'])) != row.get('fingerprint'):
                    raise ValueError('Source changed since inspection; inspect again: ' + row['path'])
                return [row]

        def take_in_all():
            """(row, a function that gives its files or raises) in order. Each export is a program of its own, so they run side by side."""
            exports = [row for row in rows if '_request' in row]
            if len(exports) < 2 or options.get('model_backend') == 'serial':
                yield from ((row, functools.partial(take_in, row)) for row in rows)
                return
            with ProgramPool(name='export') as pool:
                running = {id(row): pool.submit(copy_context().run, take_in, row) for row in exports}
                try:
                    for row in rows:
                        yield row, running[id(row)].result if id(row) in running else functools.partial(take_in, row)
                finally:
                    for future in running.values():
                        future.cancel()

        from contextlib import closing
        with closing(take_in_all()) as taken:
            for row, found in taken:
                check_cancel(cancel)
                try:
                    expanded.extend(found())
                except Exception as error:
                    refusals.refuse(row, error)
        refusals.none_left(options, emit)
        emit({'kind': 'stage', 'stage': 'dependencies', 'count': len(expanded)})
        expanded = prepare_model_dependencies(
            expanded, run, target, dependencies, options, emit, cancel, reads, refusals, early.start
        )
        expanded = refusals.ready(refusals.wanted(expanded))
        refusals.none_left(options, emit)
        for row in expanded:
            for route, family in row.get('_fallback_materials', []) if row['action'] != 'Placeholder material' else ():
                warning = f"{row['path']} missing material {route} in supplied sources. Using Basic {family} defaults."
                report['warnings'].append(warning)
                event(emit, 'Warning: ' + warning)
        # Re-check every source, and retain ReSource ReSearch source-version evidence only when
        # explicitly provided by the selected package, never from the filename.
        from port_preflight import deduplicate_conversion_rows
        active = [r for r in expanded if r['action'] != 'Companion']
        active, preflight = deduplicate_conversion_rows(active, options, cancel=cancel)
        report['preflight_deduplication'] = preflight
        (run / 'preflight-deduplication.json').write_text(json.dumps(preflight, indent=2) + '\n')
        event(emit, 'Pre-conversion deduplication plan is complete; beginning only the retained jobs.')
        if not active:
            raise ValueError('The selection contains companions only; select their owning assets.')
        # 1 job stands for its duplicates, so what stops it stops all of them.
        kept, belongs = {row['id']: row for row in active}, {row['id']: row for row in expanded}
        for alias in preflight.get('duplicate_rows', []):
            keeper, double = kept.get(alias['to_id']), belongs.get(alias['from_id'])
            if keeper and double:
                keeper['_origin_ids'] = sorted({
                    *(keeper.get('_origin_ids') or [keeper['id']]), *(double.get('_origin_ids') or [double['id']])
                })
        # The materials that convert meanwhile plan what they need themselves: 1 content is kept once, whoever comes first.
        textures = _textures_to_plan(active) if scoped_cache else []
        planned_dds = _in_background(scope, cancel, lambda stop: _plan_shared_dds(textures, stop))
        for alias in preflight.get('duplicate_rows', []):
            if alias.get('from_id'):
                emit({'kind': 'asset', 'id': alias['from_id'], 'status': 'Shared'})
        if any(row.get('_source_material') for row in active):
            from weapons.material_twins import convert_source_materials
            convert_source_materials(active, run / 'source_materials', refusals.refuse)
            active = refusals.wanted(active)
            refusals.none_left(options, emit)
        # Resolve required target templates before any model/material converter.
        target_failures = []
        import port_materials
        requests = []
        for row in active:
            try:
                if row.get('_vmt_profile') == 'rgdu-vgui-two-layer':
                    requests.append((row, 'rgdu', row['_vgui_template'], None))
                elif row['action'] == 'Use target equivalent':
                    if row.get('_target_name'):
                        requests.append((row, row['_target_family'], row['_target_name'], None))
                        continue
                    original = json.loads(Path(row['path']).read_text(encoding='utf-8-sig'))
                    family = row.get('_owner_family')
                    if not family:
                        if original.get('shaderType') == 'skn':
                            family = 'sknp'
                        elif original.get('shaderType') == 'fix' and original.get('$textures'):
                            family = 'rgdp'
                    requests.append((row, family, port_materials.logical_material_name(original), original))
            except (OSError, ValueError, RuntimeError, KeyError) as error:
                target_failures.append(
                    dict(
                        row,
                        status='Missing dependencies',
                        missing_dependencies=['Required target material/shader template: ' + str(error)],
                    )
                )
        if requests:
            packages = {*options.get('target_packages', [])}
            if held := {row['_target_guid']: row['_target_package'] for row, *_ in requests if row.get('_target_package')}:
                from weapons.material_twins import installed

                packages.update(installed().with_dependencies(sorted({*held.values()}), held))
            parameters = (
                sorted(packages),
                dependencies.get('rsx'),
                run / 'target_cache',
                emit,
                cancel,
            )
            try:
                report_data = port_materials._report(*parameters)
                index = port_materials.prepare_templates(
                    {(family, material_name) for _, family, material_name, _ in requests},
                    report_data,
                    dependencies.get('rsx'),
                    emit,
                    cancel,
                )
            except (OSError, ValueError, RuntimeError, KeyError) as error:
                for row in [r[0] for r in requests]:
                    target_failures.append(
                        dict(
                            row,
                            status='Missing dependencies',
                            missing_dependencies=['Required target material/shader template: ' + str(error)],
                        )
                    )
                requests.clear()
        for row, family, material_name, original in requests:
            try:
                try:
                    row['_resolved_target'] = port_materials.find_compatible_material(
                        material_name, *parameters, shader_type=family, source=original, report=report_data, index=index
                    )
                except port_materials.NoCompatibleMaterial as error:
                    if not (
                        options.get('map_material_fallback')
                        and row.get('_owner_family')
                        and options.get('material_policy', 'compatible') == 'compatible'
                        and row.get('_material_frame_encoding') in ('packed', 'float32')
                    ):
                        raise
                    row['_map_material_reason'] = str(error)
                    row['action'] = 'Resolve map material'
            except (OSError, ValueError, RuntimeError, KeyError) as error:
                blocked = dict(
                    row,
                    status='Missing dependencies',
                    missing_dependencies=['Required target material/shader template: ' + str(error)],
                )
                target_failures.append(blocked)
        refusals.ready(target_failures)
        active = refusals.wanted(active)
        refusals.none_left(options, emit)
        projects = []
        native = []
        converted_models = []
        material_links = {}
        ambiguous_material_aliases = set()
        frame_material_links = {}
        frame_ambiguous_aliases = {}

        def register_material_links(aliases, link, source_guid=None, frame=None):
            links = material_links if frame is None else frame_material_links.setdefault(frame, {})
            ambiguous = (
                ambiguous_material_aliases if frame is None else frame_ambiguous_aliases.setdefault(frame, set())
            )
            import port_models
            if source_guid:
                key = 'guid:' + hex(int(source_guid, 0) if isinstance(source_guid, str) else source_guid)
                if key in links and links[key] != link:
                    raise ValueError('Conflicting converted source material GUID ' + key)
                links[key] = link
            for alias in aliases:
                key = material_route_key(alias)
                family_key = (
                    'family:'
                    + port_models._material_family(port_models.MATERIAL_TYPES[link['shader_type']])
                    + ':'
                    + key
                )
                if family_key not in ambiguous:
                    if family_key in links and links[family_key] != link:
                        links.pop(family_key)
                        ambiguous.add(family_key)
                    else:
                        links[family_key] = link
                if key in ambiguous:
                    continue
                if key in links and links[key] != link:
                    links.pop(key)
                    ambiguous.add(key)
                else:
                    links[key] = link
        import manifest_core
        for row in active:
            if row['action'] != 'Validate and copy' or row.get('_type') != 'matl':
                continue
            metadata = json.loads(Path(row['path']).read_text(encoding='utf-8-sig'))
            family = metadata['shaderType']
            route = manifest_core.logical(Path(row['path']), row['_root'], 'matl')
            old = Path(row['path']).relative_to(row['_root']).with_suffix('').as_posix()
            aliases = {old, str(metadata.get('name', old))}
            if old.endswith('_' + family):
                aliases.add(old[: -len(family) - 1])
            link = {'path': route, 'shader_type': family}
            if row.get('_source_guid'):
                link['guid'] = row['_source_guid']
            register_material_links(aliases, link, row.get('_source_guid'))
        keys = keys()
        import port_camos

        camos = None
        camo_packages = list(options.get('source_packages', []))
        for source_row in rows:
            camo_packages.extend(source_row.get('_packages', []))
            camo_packages.extend(source_row.get('_request', {}).get('packages', []))
        camo_context = {
            'reader': dependencies.get('rsx'),
            'packages': list(dict.fromkeys(camo_packages)),
            'inputs': [row['path'] for row in rows],
        }
        if any(row['action'] == 'Convert model' for row in active) and _camo_materials(active):
            # Only source packages are needed for these, so they are read while the materials and models convert.
            camos = _in_background(
                scope,
                cancel,
                lambda stop: port_camos.begin_acquire(
                    run,
                    roots=_source_roots(active),
                    camo_list=options.get('camo_list'),
                    cancel=stop,
                    emit=emit,
                    source_context=camo_context,
                ),
            )
        report.update(job_cache_hits=0, job_cache_misses=0)
        completed = set()

        def finished(index):
            # The batches finish work before the ordered pass below reaches it; each job counts once.
            if index in completed:
                return
            completed.add(index)
            row = active[index]
            for original_id in dict.fromkeys([row['id'], *row.get('_selection_ids', [])]):
                emit({'kind': 'asset', 'id': original_id, 'status': 'Converted', 'path': row['path']})
            emit({'kind': 'progress', 'value': 5 + 65 * len(completed) / len(active)})
        emit({'kind': 'stage', 'stage': 'convert', 'count': len(active)})
        late = early.surfaces(active)
        _collision_surfaces(late, options, run / ('surfaces' if len(late) == len(active) else 'surfaces_late'), rows)

        def refuse(index, error):
            refusals.refuse(active[index], error)

        # A model needs no converted material: its material links are written after both batches.
        def convert_models(stop):
            done = early.take(active, finished, refuse)
            return done | _model_batch(active, run, options, keys, emit, stop, finished, refuse, without={*done, *early.failed})

        models = _in_background(scope, cancel, convert_models)
        materials = _material_batch(active, run, options, keys, emit, cancel, finished, refuse)
        model_results = models()
        preflight['planned_dds_assets'] = planned_dds()
        (run / 'preflight-deduplication.json').write_text(json.dumps(preflight, indent=2) + '\n')
        fallbacks, placeholders = {}, []
        # Source hashes are independent streaming reads; hash them concurrently.
        source_digests = list(_ordered_io(lambda row: port_packages._sha256(row['path']), active, cancel=cancel))

        def assemble(index, row):
            source = Path(row['path'])
            job = run / f'job_{index:04d}'
            source_digest = source_digests[index]
            report['assets'].append({'source': str(source), 'sha256': source_digest, 'action': row['action']})
            event(emit, f'[{index+1}/{len(active)}] {source.name}: {row["action"]}')
            if index not in completed:
                emit({'kind': 'asset', 'id': row['id'], 'status': 'Converting', 'path': row['path'], 'action': row['action']})
            hit = None
            if index in materials:
                result, hit = materials.pop(index)
            if row.get('_map_material_reason'):
                family = row['_owner_family']
                original = json.loads(source.read_bytes())
                route, reason = result['fallback']
                report['assets'][-1].update(material_route=route, template_search=row['_map_material_reason'])
                if reason:
                    warning = f"{row['_map_material_reason']}. {reason} Using Basic {family} defaults."
                    report['warnings'].append(warning)
                    report.setdefault('material_fallbacks', []).append(
                        dict(material=str(source), family=family, reason=warning)
                    )
                    event(emit, 'Warning: ' + warning)
                    if family not in fallbacks:
                        from port_vmt_basic_model import missing_model_material
                        manifest, fallbacks[family] = missing_model_material(run, family)
                        placeholders.append(manifest)
                    link = fallbacks[family]
                else:
                    manifest = job / 'build.json'
                    projects.append(manifest)
                    main = json.loads(manifest.read_bytes())['files'][-1]
                    if main['_type'] != 'matl':
                        raise ValueError('Missing converted model material')
                    link = {'path': main['_path'], 'shader_type': family}
                register_material_links(
                    [original['name'], original['name'] + '_' + original['shaderType']],
                    link,
                    row.get('_source_guid'),
                    frame=row['_material_frame_encoding'],
                )
            elif row['action'] == 'Validate and copy':
                native.append(row)
            elif row['action'] in {'Convert material', 'Convert hologram', 'Use target equivalent'}:
                projects.append(job / 'build.json')
                for item in result['events']:
                    emit(item)
                for warning in result['warnings']:
                    if warning not in report['warnings']:
                        report['warnings'].append(warning)
                if 'projection_contracts' in result:
                    report.setdefault('projection_contracts', []).extend(result['projection_contracts'])
                if 'normal_tangent_profile' in result:
                    report['assets'][-1]['normal_tangent_profile'] = result['normal_tangent_profile']
                entry = result['entry']
                material = {'shaderType': result['shader_type']}
                source_relative = result['source_relative']
                aliases = {source_relative}
                if source.suffix.lower() == '.json':
                    original = json.loads(source.read_text(encoding='utf-8-sig'))
                    if original.get('name'):
                        aliases.add(str(original['name']))
                    family = original.get('shaderType', '')
                    if family and source_relative.endswith('_' + family):
                        aliases.add(source_relative[: -len(family) - 1])
                link = {'path': entry['_path'], 'shader_type': material['shaderType']}
                if entry.get('$guid'):
                    link['guid'] = entry['$guid']
                if result.get('draws_first'):
                    link['draws_first'] = True
                register_material_links(
                    aliases, link, row.get('_source_guid'), frame=row.get('_material_frame_encoding', 'packed')
                )
            elif row['action'] == 'Placeholder material':
                pass  # 1 placeholder serves all of a family. It is made after the last conversion.
            elif row['action'] == 'Convert shader':
                from convert_shader import convert_shader

                def produce_shader():
                    converted = convert_shader(source, output=job)
                    (run / f'job_{index:04d}.log').write_text(str(converted) + '\n', encoding='utf-8')
                    produced = json.loads((job / 'conversion.json').read_text(encoding='utf-8-sig'))
                    produced['variants'][0]['repack_manifest']
                _, hit = project(scoped_cache, keys.key(row, index), job, produce_shader)
                receipt = json.loads((job / 'conversion.json').read_text(encoding='utf-8-sig'))
                variants = receipt['variants']
                projects.append(job / variants[0]['repack_manifest'])
                if len(variants) > 1:
                    report['warnings'].append(
                        'Standalone shader variants were generated; the default variant is included in the combined '
                        'package.'
                    )
            elif row['action'] == 'Convert VTF':
                root = job / 'assets'
                dest = root / source.relative_to(row['_root']).with_suffix('.dds')
                from batch_work_cache import cached_bytes
                from rut_scratch import TemporaryDirectory

                info = inspect_vtf(source)
                parts = [vtf_part_path(dest, part) for part in range(len(vtf_parts(info)))]

                def produce_vtf(part):
                    with TemporaryDirectory(prefix='.vtf-work-', dir=run) as temporary:
                        return convert_vtf(source, Path(temporary) / 'converted.dds', part).read_bytes()

                def write_vtf():
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    for part, path in enumerate(parts):
                        path.write_bytes(
                            cached_bytes(
                                'vtf',
                                {
                                    'source_sha256': source_digest,
                                    'target': target,
                                    'transform': 'vtf-to-dds-v2',
                                    'part': part,
                                    'converter': keys.version,
                                },
                                lambda: produce_vtf(part),
                            )
                        )
                _, hit = project(scoped_cache, keys.key(row, index), job, write_vtf)
                native.extend(inspect_one(path, target, dependencies, root) for path in parts)
                if note := vtf_note(info):
                    report['warnings'].append(f'{source.name}: {note}')
            elif row['action'] == 'Convert model':
                import port_models
                if index in model_results:
                    converted, hit = model_results.pop(index)
                else:

                    def convert_model():
                        return port_models.convert_model(
                            source,
                            job,
                            dependencies,
                            emit=emit,
                            cancel=cancel,
                            converted_before=[Path(row['assets_dir']).parent for _, row in converted_models],
                            **{**_model_options(options), **row.get('_surfaces', {})},
                        )
                    converted, hit = project(scoped_cache, keys.key(row, index), job, convert_model)
                if converted.get('manifest'):
                    projects.append(Path(converted['manifest']))
                else:
                    native.extend(scan([converted.get('asset_root', job)], target, dependencies, emit, cancel))
                report['warnings'].extend(converted.get('warnings', []))
                converted_models.append((str(source), converted))
            else:
                raise ValueError('No conversion adapter for ' + row['action'])
            if hit is not None:
                report['assets'][-1]['job_cache_hit'] = hit
                report['job_cache_hits' if hit else 'job_cache_misses'] += 1
            finished(index)

        kept_projects, kept_native, kept_models = [], [], []
        for index, row in enumerate(active):
            check_cancel(cancel)
            if not refusals.wants(row):
                continue
            projects, native, before = [], [], len(converted_models)
            try:
                assemble(index, row)
                if any(made['status'] != 'Ready' for made in native if made['action'] != 'Companion'):
                    raise ValueError('A converted output failed structural inspection.')
            except Exception as error:
                del converted_models[before:]
                refuse(index, error)
                continue
            kept_projects += [(row, made) for made in projects]
            kept_native += [(row, made) for made in native if made['action'] != 'Companion']
            kept_models += [(row, made) for made in converted_models[before:]]

        def still_wanted(made):
            return [(row, value) for row, value in made if refusals.wants(row)]

        active = refusals.wanted(active)
        refusals.none_left(options, emit)
        event(emit, f"job_cache_hits={report['job_cache_hits']} job_cache_misses={report['job_cache_misses']}")
        # A null or external GUID cannot survive private map isolation. Share
        # a real Basic material within each compatible vertex family.
        for row in active:
            for route, family in row.get('_fallback_materials', []):
                from port_vmt_basic_model import missing_model_material
                warning = fallback_warning(row, route, family)
                report['warnings'].append(warning)
                report.setdefault('material_fallbacks', []).append(dict(material=route, family=family, reason=warning))
                event(emit, 'Warning: ' + warning)
                if family not in fallbacks:
                    manifest, link = missing_model_material(run, family)
                    placeholders.append(manifest)
                    fallbacks[family] = link
                register_material_links([route], fallbacks[family])
        kept_models = still_wanted(kept_models)
        _relink_models(
            [made for _, made in kept_models], material_links, frame_material_links, options, report, emit, cancel,
            lambda place, error: refusals.refuse(kept_models[place][0], error),
        )
        kept_native = still_wanted(kept_native)
        belongs = {Path(made['path']): row for row, made in kept_native}
        natives = stage_native(
            [made for _, made in kept_native], run, name, emit, report['warnings'], options.get('allow_external', False),
            lambda path, error: refusals.refuse(belongs[path], error),
        )
        check_cancel(cancel)
        active = refusals.wanted(active)
        refusals.none_left(options, emit)
        projects = [made for _, made in still_wanted(kept_projects)] + natives + placeholders
        # Which of 2 identical textures stays depends on what else is here. A merge of several projects decides that once for
        # all of them: when each decided for itself, 1 material could name another texture in each project.
        manifest, data = merge_projects(
            projects, run, name, deduplicate=options.get('deduplicate', True) and not options.get('merged_later'), link=True, emit=emit)
        import model_states
        import runtime_skins

        decals = [row for linked in report.get('material_links', ()) for row in linked.get('decals', ())]
        if decals and options.get('merged_later'):
            # Another project of the merge can hold the same material with no model that wears it as a decal.
            data['decals'] = decals
            manifest.write_text(json.dumps(data, indent=2), encoding='utf-8')
        else:
            runtime_skins.link_decals(data, decals)
        report['weak_spot_models'] = model_states.add(run, manifest, data)
        report['camos'] = port_camos.convert_graph(
            manifest,
            data,
            roots=_source_roots(active),
            camo_list=options.get('camo_list'),
            cancel=cancel,
            emit=emit,
            source_context=camo_context,
            acquired=camos,
        )
        if report['camos'].get('warning'):
            report['warnings'].append(report['camos']['warning'])
            event(emit, 'Warning: ' + report['camos']['warning'])
        if report['camos']['status'] == 'not-applicable' and any(e['_type'] == 'mdl_' for e in data['files']):
            lost = _camo_materials(active)
            if lost:
                report['warnings'].append('No model shows a camo, though the source has camo materials: ' + lost[0])
        report['deduplication'] = json.loads((run / 'deduplication.json').read_text(encoding='utf-8'))
        event(
            emit,
            'Final asset graph check: '
            + str(report['deduplication'].get('same_path_duplicates_removed', 0))
            + ' shared declarations consolidated after the pre-conversion plan.',
        )
        if not options.get('pack') and (options.get('check_inputs') or not options.get('merged_later')):
            port_packages.prepare_packing_inputs(manifest, data['assetsDir'])
        event(emit, f'Converted {len(data["files"])} output asset declarations and their required companions.')
        emit({'kind': 'progress', 'value': 80})
        if options.get('pack'):
            # The strict native validation immediately below checks the final
            # published package. Do not run the same full payload pass in temp.
            emit({'kind': 'stage', 'stage': 'pack', 'count': len(data['files'])})
            from texture_delivery import compare_delivery

            source_exports = []
            for root in sorted({str(Path(row['_root']).resolve()) for row in active if row.get('_root')}):
                for filename in ('.port-reports/exported-assets.json', 'resource-export.json'):
                    receipt = Path(root) / filename
                    if receipt.is_file():
                        source_exports.append(str(receipt))
            report['source_export_receipts'] = list(dict.fromkeys(source_exports))
            graph, _ = port_packages.expected_asset_graph(data)

            def compare(package):
                return compare_delivery(
                    options.get('texture_comparison'),
                    run / 'texture-comparison',
                    output / '.resource-texture-comparison-cache',
                    source_exports=source_exports,
                    target_package=package,
                    target_guids={guid for guid, kind in graph.items() if kind == 'txtr'},
                    source_packages=options.get('source_packages', []),
                    emit=emit,
                    cancel=cancel,
                )

            try:
                package, (validation, compared) = port_packages.pack_and_check(
                    data,
                    dependencies['repak'],
                    manifest,
                    dependencies['rsx'],
                    run / 'validation',
                    compare,
                    emit=emit,
                    cancel=cancel,
                )
            except (OSError, RuntimeError) as error:
                error.of_assets = True  # the packer stops at an asset it cannot take, and does not always name it
                raise
            report['packing_timings'] = json.loads(
                (manifest.parent / 'packing-timings.json').read_text(encoding='utf-8-sig')
            )
            emit({'kind': 'stage', 'stage': 'check', 'count': len(data['files'])})
            emit({'kind': 'progress', 'value': 90})
            report['package_validation'] = validation.result()
            report['rpak'] = str(package)
            if report['package_validation'].get('external_references'):
                if not options.get('allow_external'):
                    raise ValueError(
                        'The created RPAK has unresolved external dependencies. Supply them or explicitly allow '
                        'external dependencies. See the validation report.'
                    )
                report['warnings'].append(
                    'The RPAK retains external dependencies; matching target packages must be loaded.'
                )
        if options.get('pack'):
            report['texture_comparison'] = compared.result()
            comparison = report['texture_comparison']
            if comparison['status'] == 'complete':
                event(emit, 'Texture comparison: ' + json.dumps(comparison['summary']) + ' (nonblocking).')
            elif comparison['status'] == 'unavailable':
                report['warnings'].append('Automatic texture comparison unavailable: ' + comparison['reason'])
        sequences = [Path(data['assetsDir']) / f['_path'] for f in data['files'] if f['_type'] == 'aseq']
        if sequences and options.get('sounds', True):
            import port_sounds
            check_cancel(cancel)
            origins = [row['path'] for row in active] + list(options.get('source_packages', []))
            for row in rows:
                origins += row.get('_packages', []) + row.get('_request', {}).get('packages', [])
            report['sounds'] = port_sounds.deliver_or_warn(
                name,
                run / 'sounds',
                target=options.get('target_packages', []),
                sources=origins,
                sequences=sequences,
                models=[row['path'] for row in active if row['action'] == 'Convert model'],
                packages=[package] if options.get('pack') else (),
            )
            for warning, text in port_sounds.messages(report['sounds']):
                if warning:
                    report['warnings'].append(text)
                else:
                    event(emit, text)
        report.update(
            status='partial' if refusals.failed else 'complete',
            validation='passed',
            manifest=str(manifest),
            asset_count=len(data['files']),
            failed=list(refusals.failed.values()),
        )
        report['warnings'] = list(dict.fromkeys(report['warnings']))
        for warning in report['warnings']:
            event(emit, 'Warning: ' + warning)
        event(
            emit,
            'Port complete. '
            + ('RPAK validation passed.' if options.get('pack') else 'Loose assets and build manifest validated.'),
        )
        if refusals.failed:
            event(emit, f'{refusals.left()} of {len(refusals.paths)} assets ported. Not ported:')
            for item in refusals.failed.values():
                event(emit, f'{item["path"]}: {item["reason"]}')
        emit({'kind': 'progress', 'value': 100})
        return report
    except Exception as error:
        report.update(
            status=(
                'cancelled'
                if isinstance(error, InterruptedError) or (cancel is not None and cancel.is_set())
                else 'failed'
            ),
            error=str(error),
            validation='failed',
        )
        event(emit, str(error))
        raise
    finally:
        # Files the run made for itself are not sources.
        sources = {path: stamp for path, stamp in reads.items() if not Path(path).is_relative_to(run)}
        searched = [folder for folder in searched_folders([*rows, *expanded]) if not Path(folder).is_relative_to(run)]
        (run / 'source-files.json').write_text(json.dumps({'inputs': sources, 'source_folders': searched}, indent=2) + '\n', encoding='utf-8')
        report['work_cache'] = {'cache': str(work_cache)} if options.get('deduplicate', True) else {'enabled': False}
        scope.close()
        log.close()
        (run / 'report.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
        if options.get('merged_later') and report.get('status') in ('complete', 'partial'):
            try:
                leave_for_merge(run, active)
            except OSError as error:  # another program reads a file: the folder goes with the work folder of the merge
                rut_job_log.warn(f'Working files of {run} could not be deleted yet: {error}')

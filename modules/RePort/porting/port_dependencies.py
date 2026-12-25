"""Block a complete port before conversion when any job lacks dependencies.

This module reports source-resolution results; it does not remove jobs, execute
converters, search arbitrary drives, install tools or weaken the port's closure
requirement. Local/export resolution and selected-package fallback run first;
call ensure_dependencies_ready immediately before starting any conversion job.
"""

from __future__ import annotations

import copy
import hashlib
from pathlib import Path
import re

from porting_core import fits_in_memory

_DEPENDENCY_STATUS = re.compile(
    r'\b(?:needs?|missing|unresolved|blocked)\s+'
    r'(?:(?:source|material|texture|shader|asset|package|tool|external)\s+)?dependenc(?:y|ies)\b',
    re.I,
)
_DEPENDENCY_SUBJECT = r'(?:dependenc(?:y|ies)|material|texture|shader|companion|package|source\s+file)'
_DEPENDENCY_NOTE = re.compile(
    r'(?:\b(?:missing|unresolved|unavailable|not\s+found|cannot\s+(?:find|locate)|could\s+not\s+(?:find|locate))\b'
    r'[^.\n]{0,256}\b' + _DEPENDENCY_SUBJECT + r'\b)'
    r'|(?:\b' + _DEPENDENCY_SUBJECT + r'\b[^.\n]{0,256}\b(?:missing|unresolved|unavailable|not\s+found)\b)'
    r'|(?:\b(?:locate|select|supply)\b[^.\n]{0,256}\b(?:dependenc(?:y|ies)|rpak|vpk|repak|revpk|rsx|rmdlconv|'
    r'animconv|converter|source\s+package|target\s+package)\b)',
    re.I,
)


class MissingDependenciesError(ValueError):
    """Structured dependency stop for CLI logging and original-job GUI mapping."""

    def __init__(self, assets, searched):
        self.assets = copy.deepcopy(assets)
        self.searched = list(searched)
        self.affected_ids = [asset['id'] for asset in self.assets]
        self.details = {'kind': 'dependency-error', 'assets': self.assets, 'searched': self.searched}
        lines = [
            f'Port blocked: dependencies are missing for {len(self.assets)} selected job(s).',
            'No jobs were removed. Supply the matching local exports or selected packages, resolve the dependencies, '
            'or explicitly remove the affected jobs before retrying.',
        ]
        for asset in self.assets[:20]:
            missing = '; '.join(asset['missing_dependencies']) or asset['note'] or 'Required dependency is unavailable.'
            lines.append(asset['path'] + ': ' + missing)
        if len(self.assets) > 20:
            lines.append(f'... and {len(self.assets)-20} more affected jobs.')
        super().__init__('\n'.join(lines))

    def to_event(self):
        return copy.deepcopy(self.details)


def _values(raw, label):
    if raw is None:
        return []
    if isinstance(raw, (str, Path)):
        raw = [raw]
    if not isinstance(raw, (list, tuple)):
        raise ValueError('Invalid ' + label + '.')
    result = []
    for value in raw:
        if not isinstance(value, (str, Path)):
            raise ValueError('Invalid ' + label + ' item.')
        text = str(value).strip()
        if text and text not in result:
            result.append(text)
    return result


def _origin_ids(row):
    if '_origin_ids' in row:
        raw = row['_origin_ids']
        if not isinstance(raw, (list, tuple)):
            raise ValueError('Original job IDs must be a list.')
        origins = _values(raw, 'original job IDs')
        if origins:
            return origins
    if row.get('id') is not None:
        value = str(row['id']).strip()
        if value:
            return [value]
    path = str(row.get('path', ''))
    return [hashlib.sha256(path.casefold().encode('utf-8')).hexdigest()[:20]]


def dependency_search_context(rows, options=None):
    """Describe explicitly selected local roots and configured package scopes."""
    options = options or {}
    values = []
    for row in rows:
        if row.get('_root'):
            values.append(str(row['_root']))
        elif row.get('path'):
            values.append(str(Path(row['path']).parent))
    for key in (
        'local_roots',
        'selected_roots',
        'source_roots',
        'selected_sources',
        'source_packages',
        'target_packages',
    ):
        values.extend(_values(options.get(key), key))
    result = []
    seen = set()
    for value in values:
        key = value.replace('\\', '/').casefold()
        if key not in seen:
            seen.add(key)
            result.append(value)
    return result


def ensure_dependencies_ready(rows, options=None, emit=None):
    """Raise a structured stop before conversion for every unresolved job.

    Known missing_dependencies values always block, independent of the old
    allow_external option. A Ready row's historical note alone is not treated
    as a current failure. Nondependency unsupported-format errors remain the
    ordinary version/profile preflight gate's responsibility.
    """
    if not isinstance(rows, list):
        raise ValueError('Invalid dependency-gate rows.')
    affected = {}
    for row in rows:
        if not isinstance(row, dict):
            raise ValueError('Dependency-gate rows must be objects.')
        missing = _values(row.get('missing_dependencies'), 'missing dependencies')
        status = str(row.get('status', '')).strip()
        note = str(row.get('note', '')).strip()
        dependency_failure = status.casefold() != 'ready' and bool(
            _DEPENDENCY_STATUS.search(status) or _DEPENDENCY_NOTE.search(note)
        )
        if not missing and not dependency_failure:
            continue
        if dependency_failure and not missing:
            missing = [note or status or 'Required dependency is unavailable.']
        for origin in _origin_ids(row):
            asset = affected.setdefault(
                origin, {'id': origin, 'path': str(row.get('path', '')), 'missing_dependencies': [], 'note': note}
            )
            for value in missing:
                if value not in asset['missing_dependencies']:
                    asset['missing_dependencies'].append(value)
            if note and note not in asset['note'].split('\n'):
                asset['note'] = (asset['note'] + '\n' + note).strip()
    if not affected:
        return None
    error = MissingDependenciesError(list(affected.values()), dependency_search_context(rows, options))
    if emit is not None:
        emit(error.to_event())
    raise error


def classify_material_shader_context(rows, evidence=None):
    """Classify exact material-referenced MSWs as conversion input companions.

    A source shaderset is dependency context, not an independent unsupported
    conversion request. Match only explicit material shaderSet references using
    current hash-bound source evidence or full logical asset routes/hashes, then
    follow the selected MSWv3 header's actual PS/VS GUIDs. Unreferenced standalone
    wrappers and every row's source/asset version fields remain unchanged.
    """
    import json
    import struct
    import manifest_core
    from port_packages import _sha256, asset_path_guid

    if not isinstance(rows, list):
        raise ValueError('Invalid shader-context rows.')
    result = copy.deepcopy(rows)
    files = {}
    roots = set()
    records = []

    def guid(value):
        if isinstance(value, bool):
            return None
        if isinstance(value, int):
            return value if 0 <= value <= 0xFFFFFFFFFFFFFFFF else None
        if isinstance(value, str) and re.fullmatch(r'0x[0-9a-fA-F]{1,16}', value):
            return int(value, 16)
        return None

    def safe_route(value):
        if not isinstance(value, str) or not value or '\0' in value:
            return None
        value = value.replace('\\', '/')
        if value.startswith('/') or ':' in value or any(p in {'', '..', '.'} for p in value.split('/')):
            raise ValueError('Unsafe material shader-context reference.')
        return value

    def file_proof(path):
        if path not in files:
            before = path.stat()
            with path.open('rb') as stream:
                header = stream.read(37)
            digest = _sha256(path)
            after = path.stat()
            if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
                raise ValueError('Shader-context source changed while inspecting.')
            files[path] = {'sha256': digest, 'header': header, 'bytes': after.st_size}
        return files[path]

    real_roots = {}
    view = manifest_core.View()  # nothing changes the files during this pass
    for index, row in enumerate(result):
        if not isinstance(row, dict):
            raise ValueError('Shader-context rows must be objects.')
        path = Path(row['path'])
        if not view.is_file(path):
            continue
        if view.is_link(path):
            raise ValueError('Shader-context classification refuses symlinked sources.')
        root = str(row.get('_root', path.parent))
        if root not in real_roots:
            real_roots[root] = Path(root).resolve(strict=True)
        root = real_roots[root]
        path = view.resolve(path)
        if not path.is_relative_to(root):
            raise ValueError('Shader-context source leaves its selected root.')
        roots.add(root)
        records.append((index, path, root))
    sources = {}

    def ingest(document):
        if not isinstance(document, dict):
            raise ValueError('Invalid shader-context source evidence.')
        for raw, metadata in document.items():
            if not isinstance(raw, str) or not isinstance(metadata, dict):
                raise ValueError('Malformed shader-context source evidence.')
            # Never open evidence paths that are not actual selected files.
            key = raw.replace('\\', '/').casefold()
            if key in sources and sources[key] != metadata:
                raise ValueError('Conflicting shader-context source evidence.')
            sources[key] = metadata

    if evidence is not None:
        if isinstance(evidence, dict) and evidence.get('schema') == 'resource-port-source-evidence-v1':
            ingest(evidence.get('files'))
        else:
            ingest(evidence)
    else:
        for root in roots:
            receipt = root / '.port-reports/source-evidence.json'
            if not receipt.is_file():
                continue
            if receipt.is_symlink() or not receipt.resolve().is_relative_to(root):
                raise ValueError('Shader-context source evidence leaves its selected root.')
            if not fits_in_memory(receipt.stat().st_size):
                raise ValueError('Shader-context source evidence does not fit in available memory.')
            document = json.loads(receipt.read_text(encoding='utf-8-sig'))
            if not isinstance(document, dict) or document.get('schema') != 'resource-port-source-evidence-v1':
                raise ValueError('Unsupported shader-context source-evidence schema.')
            ingest(document.get('files'))
    by_guid = {}
    by_path = {}
    shaders = {}
    material_rows = []
    for index, path, root in records:
        extension = path.suffix.casefold()
        metadata = sources.get(str(path).replace('\\', '/').casefold())
        if extension not in {'.msw', '.json'}:
            continue
        proof = file_proof(path)
        if metadata is not None and metadata.get('sha256') != proof['sha256']:
            raise ValueError('Shader-context source evidence does not match current bytes: ' + str(path))
        if extension == '.json':
            if not fits_in_memory(proof['bytes']):
                raise ValueError('Shader-context source evidence does not fit in available memory: ' + str(path))
            try:
                data = json.loads(path.read_text(encoding='utf-8-sig'))
            except (ValueError, UnicodeError):
                continue
            if (
                isinstance(data, dict)
                and isinstance(data.get('shaderType'), str)
                and isinstance(data.get('$textures'), dict)
                and 'shaderSet' in data
            ):
                material_rows.append((index, path, root, data['shaderSet']))
            continue
        header = proof['header']
        if len(header) < 5 or header[:4] != b'MSW\x03' or header[4] not in (0, 1):
            continue
        kind = 'shds' if header[4] == 1 else 'shdr'
        if kind == 'shds':
            if len(header) < 37:
                continue
            offsets = struct.unpack_from('<II', header, 29)
            if any(at and not 37 <= at < proof['bytes'] for at in offsets):
                continue
        logical = path.relative_to(root).with_suffix('.rpak').as_posix()
        ids = {asset_path_guid(logical)}
        if metadata is not None:
            if metadata.get('type') != kind:
                raise ValueError('Shader-context source evidence has a conflicting wrapper type.')
            identity = guid(metadata.get('guid'))
            if identity is None:
                raise ValueError('Invalid shader-context source GUID.')
            ids.add(identity)
        shaders[index] = {'path': path, 'root': root, 'kind': kind, 'proof': proof}
        by_path.setdefault(str(path).casefold(), []).append(index)
        for identity in ids:
            by_guid.setdefault((kind, identity), []).append(index)

    def matching(kind, identity):
        candidates = by_guid.get((kind, identity), [])
        if len({shaders[i]['proof']['sha256'] for i in candidates}) > 1:
            raise ValueError('Ambiguous material shader-context GUID has conflicting source payloads.')
        return candidates

    contexts = {}

    def add_context(index, material_index, material_path):
        record = contexts.setdefault(index, {'materials': set(), 'origins': set()})
        record['materials'].add(str(material_path))
        record['origins'].update(_origin_ids(result[material_index]))

    for material_index, material_path, root, reference in material_rows:
        identity = guid(reference)
        if identity == 0:
            continue
        if identity is not None:
            candidates = matching('shds', identity)
        else:
            route = safe_route(reference)
            if route is None:
                continue
            path = (root / Path(route)).with_suffix('.msw').resolve()
            if not path.is_relative_to(root):
                raise ValueError('Material shader-context path leaves selected root.')
            candidates = [i for i in by_path.get(str(path).casefold(), []) if shaders[i]['kind'] == 'shds']
            # Exact logical route hashes can link separately selected exports.
            hashed = matching('shds', asset_path_guid(route))
            candidates = list(dict.fromkeys([*candidates, *hashed]))
            if len({shaders[i]['proof']['sha256'] for i in candidates}) > 1:
                raise ValueError('Ambiguous material shader-context route has conflicting source payloads.')
        for index in candidates:
            add_context(index, material_index, material_path)
            pixel, vertex = struct.unpack_from('<QQ', shaders[index]['proof']['header'], 5)
            for stage in (pixel, vertex):
                if not stage:
                    continue
                for child in matching('shdr', stage):
                    add_context(child, material_index, material_path)
    for index, context in contexts.items():
        row = result[index]
        row.update(
            action='Companion',
            status='Ready',
            note='Original shader dependency referenced by selected material metadata; consumed by material '
                'conversion, not converted independently.',
        )
        row['_material_shader_context'] = sorted(context['materials'], key=lambda p: (p.casefold(), p))
        row['_origin_ids'] = sorted(set(_origin_ids(row)) | context['origins'])
    return result

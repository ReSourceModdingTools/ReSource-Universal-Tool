"""Original read-only, dependency-first conversion planning and receipts."""

from dataclasses import dataclass, asdict
import hashlib
import json
import re
from pathlib import Path
import struct
from .companions import SOURCE_COMPANIONS
from .input_files import read_input

from .rigs import parse_skeleton, RigError


class ProjectError(ValueError):
    pass


def _identity(value):
    value = value.decode('utf8', 'surrogateescape') if isinstance(value, bytes) else str(value)
    # The engine reads runs of slashes as 1, and old compilers wrote them ("models/\\\\robots").
    parts = value.replace('\\', '/').split('/')
    parts = [part for i, part in enumerate(parts) if part or i in (0, len(parts) - 1)]
    if not value or value.startswith(('/', '\\')) or ':' in value or any(p in ('', '.', '..') for p in parts):
        raise ProjectError(f'Invalid declared model/library identity {value!r}; use a relative full asset path')
    return '/'.join(parts).casefold()


def _canonical(value):
    try:
        return json.dumps(value, sort_keys=True, separators=(',', ':'), ensure_ascii=True, allow_nan=False)
    except (ValueError, TypeError) as exc:
        raise ProjectError('Profile must contain finite JSON values') from exc


def _digest(value):
    return hashlib.sha256(_canonical(value).encode()).hexdigest()


def _include_records(data, version):
    field = {48: 336, 49: 336, 52: 336, 53: 340, 54: 344}[version]
    if field + 8 > len(data):
        raise ProjectError('Truncated include-model header')
    count, at = struct.unpack_from('<ii', data, field)
    if count < 0 or count > 4096 or at < 0 or at + count * 8 > len(data):
        raise ProjectError('Invalid or excessive include-model table')
    result = []
    for i in range(count):
        base = at + i * 8
        relative = struct.unpack_from('<i', data, base + 4)[0]
        start = base + relative
        if not relative or start < 0 or start >= len(data):
            raise ProjectError(f'Include {i}: missing or invalid full library path')
        end = data.find(b'\0', start)
        if end < 0:
            raise ProjectError(f'Include {i}: unterminated full library path')
        label_relative = struct.unpack_from('<i', data, base)[0]
        label = ''
        if label_relative:
            label_start = base + label_relative
            if label_start < 0 or label_start >= len(data):
                raise ProjectError(f'Include {i}: label pointer outside input')
            label_end = data.find(b'\0', label_start)
            if label_end < 0:
                raise ProjectError(f'Include {i}: unterminated label')
            label = data[label_start:label_end].decode('utf8', 'surrogateescape')
        name = data[start:end].decode('utf8', 'surrogateescape')
        result.append({'identity': _identity(name), 'name': name, 'label': label})
    return tuple(result)


def _included(data, version):
    return tuple(dict.fromkeys(row['identity'] for row in _include_records(data, version)))


@dataclass
class ProjectPlan:
    schema: int
    profile: dict
    requested: list
    jobs: list
    contents: list
    inputs: list
    diagnostics: list

    def to_dict(self):
        return asdict(self)

    def require_complete(self):
        if self.diagnostics:
            raise ProjectError('Project planning refused:\n' + '\n'.join('- ' + d for d in self.diagnostics))
        return self


def plan_project(sources, *, library_sources=None, profile=None):
    """Plan only; callers must require_complete and verify_plan before execution.

    library_sources maps full declared include identities to explicit source files.
    Supplied model internal identities also resolve includes. No packages are
    fetched and no implicit filesystem search or conversion is performed.
    """
    profile = json.loads(_canonical(profile or {'target': 'apex-s3', 'writer_schema': 1}))
    from .animations import AnimationError, event_policy_name, validate_codec_controls

    validate_codec_controls(profile.get('datapoint_basis', 'preserve'), profile.get('compression_error'))
    try:
        event_policy_name(profile.get('event_policy', 'preserve'))
    except AnimationError as exc:
        raise ProjectError(str(exc)) from exc
    file_cache = {}
    content_pool = {}
    registry = {}
    diagnostics = []
    requested = []
    input_bytes = 0

    def read(path, role):
        nonlocal input_bytes
        path = Path(path).resolve()
        key = str(path)
        if key not in file_cache:
            if len(file_cache) >= 8192:
                raise ProjectError('Project exceeds the bounded input-file count')
            try:
                raw = read_input(path, maximum=min(512 * 1024**2, 2 * 1024**3 - input_bytes))
            except OSError as exc:
                raise ProjectError(f'Cannot read {role} source {path}: {exc}') from exc
            if len(raw) + input_bytes > 2 * 1024**3:
                raise ProjectError('Project exceeds the 2 GiB source input budget')
            input_bytes += len(raw)
            sha = hashlib.sha256(raw).hexdigest()
            file_cache[key] = (raw, sha)
            entry = content_pool.setdefault(sha, {'sha256': sha, 'size': len(raw), 'paths': set(), 'roles': set()})
            entry['paths'].add(key)
        raw, sha = file_cache[key]
        content_pool[sha]['roles'].add(role)
        return key, raw, sha

    def register(path, alias=None, requested_source=False):
        path, data, sha = read(path, 'model' if requested_source else 'library')
        try:
            skeleton = parse_skeleton(data)
        except RigError as exc:
            raise ProjectError(f'{path}: {exc}') from exc
        internal = _identity(skeleton.name)
        identity = _identity(alias) if alias is not None else internal
        # Explicit aliases may intentionally bind an exported filename to the
        # exact declared include path; retain both identities in the receipt.
        companions = {}
        for role, suffixes in SOURCE_COMPANIONS:
            matches = []
            for suffix in suffixes:
                candidate = Path(path).with_suffix(suffix)
                if candidate.is_file():
                    cp, _, ch = read(candidate, role)
                    matches.append({'path': cp, 'sha256': ch})
            if matches:
                if len({m['sha256'] for m in matches}) > 1:
                    diagnostics.append(
                        f'{identity}: ambiguous {role} companions; provide one authoritative variant before conversion'
                    )
                companions[role] = matches[0]
        includes = _included(data, skeleton.version)
        fingerprint = {'source': sha, 'companions': {k: v['sha256'] for k, v in companions.items()}}
        if identity in registry:
            old = registry[identity]
            if old['fingerprint'] != fingerprint:
                diagnostics.append(
                    f'Identity conflict for {identity}: {old["source"]} and {path} have different source/companion contents'
                )
            old['aliases'].add(path)
            return identity
        if len(registry) >= 4096:
            raise ProjectError('Project exceeds the bounded named-model count')
        registry[identity] = {
            'identity': identity,
            'internal_identity': internal,
            'source': path,
            'sha256': sha,
            'version': skeleton.version,
            'companions': companions,
            'includes': includes,
            'include_records': _include_records(data, skeleton.version),
            'aliases': {path},
            'fingerprint': fingerprint,
        }
        return identity

    # Sort before registration so canonical producer paths are input-order independent.
    for path in sorted({str(Path(p).resolve()) for p in sources}, key=str.casefold):
        identity = register(path, requested_source=True)
        if identity not in requested:
            requested.append(identity)
    for identity, path in sorted((library_sources or {}).items(), key=lambda item: str(item[0]).casefold()):
        register(path, alias=identity)
    # Resolve every declared include before calculating any execution key.
    relevant = set()
    active = []
    ordered = []

    def visit(identity):
        if len(active) >= 64:
            diagnostics.append('Include dependency nesting exceeds the depth limit')
            return
        if identity in active:
            diagnostics.append('Include dependency cycle: ' + ' -> '.join(active + [identity]))
            return
        if identity in relevant:
            return
        relevant.add(identity)
        active.append(identity)
        for dependency in registry[identity]['includes']:
            if dependency not in registry:
                diagnostics.append(
                    f'{identity}: missing included library {dependency}; supply library_sources[{dependency!r}] with the original source model/rig'
                )
            else:
                visit(dependency)
        active.pop()
        ordered.append(identity)

    # A library that the caller knows to be absent gives no animations; it is part of the profile, so of every key.
    for identity in profile.get('absent_libraries', ()):
        for entry in registry.values():
            entry['includes'] = tuple(name for name in entry['includes'] if name != identity)
    for identity in sorted(requested):
        visit(identity)
    keys = {}
    jobs = []
    for identity in ordered:
        entry = registry[identity]
        dependencies = [{'identity': dep, 'key': keys.get(dep)} for dep in entry['includes']]
        key = _digest(
            {'identity': identity, 'input': entry['fingerprint'], 'dependencies': dependencies, 'profile': profile}
        )
        keys[identity] = key
        jobs.append(
            {
                'identity': identity,
                'internal_identity': entry['internal_identity'],
                'key': key,
                'role': 'model' if identity in requested else 'library',
                'source': entry['source'],
                'source_sha256': entry['sha256'],
                'source_aliases': sorted(entry['aliases']),
                'source_version': entry['version'],
                'companions': entry['companions'],
                'dependencies': dependencies,
                'source_include_records': list(entry['include_records']),
            }
        )
    contents = [
        {'sha256': sha, 'size': value['size'], 'paths': sorted(value['paths']), 'roles': sorted(value['roles'])}
        for sha, value in sorted(content_pool.items())
    ]
    inputs = [{'path': path, 'sha256': sha, 'size': len(raw)} for path, (raw, sha) in sorted(file_cache.items())]
    return ProjectPlan(1, profile, sorted(requested), jobs, contents, inputs, sorted(set(diagnostics)))


def verify_plan(plan):
    """Reject stale input receipts before an executor starts expensive work."""
    plan.require_complete()
    if not isinstance(plan.inputs, list) or len(plan.inputs) > 8192:
        raise ProjectError('Planned input count exceeds its bounded profile')
    total = 0
    for receipt in plan.inputs:
        path = Path(receipt['path'])
        size = receipt['size']
        if type(size) is not int or not 0 <= size <= 512 * 1024**2:
            raise ProjectError('Planned input size exceeds its bounded profile')
        total += size
        if total > 2 * 1024**3:
            raise ProjectError('Planned input total exceeds its 2 GiB budget')
        try:
            raw = read_input(path, maximum=size)
        except (OSError, ValueError) as exc:
            raise ProjectError(f'Planned input changed or unavailable: {path}; create a fresh project plan') from exc
        if len(raw) != receipt['size'] or hashlib.sha256(raw).hexdigest() != receipt['sha256']:
            raise ProjectError(f'Planned input changed: {path}; create a fresh project plan')
    return True

"""Original portable parsed-surface caches; game paths are provenance only."""

import hashlib
import json
import os
from pathlib import Path
import re
import uuid
import copy

from .input_files import read_input, decode_control
from .concurrency import memory_byte_budget
from .surface_catalog import load_surface_catalog, _explicit_id, MAX_BYTES, MAX_TOKENS, MAX_DEPTH, MAX_TOKEN_CHARS


class SurfaceCacheError(ValueError):
    pass


ENGINES = ('apex-s3', 'titanfall2')
MAX_CACHE_BYTES = memory_byte_budget()
TF2_REGISTERED_PROFILE = 'titanfall2-native-registration-surface-ids'
TF2_REGISTRATION_PROOF = {
    'binary_sha256': '2452d36b0f4bc1fc091837db5dc6648aec2d785416f832a00c12217c316f25ba',
    'constructor': '0x1800fac80',
    'parser': '0x1800fc2f0',
    'get_surface_index': '0x1800fbdb0',
    'evidence_ids': [
        'ev_4d2b8d69fc2663f0c10c3819747ea08099a24207b6d0add5144129036e20a50e',
        'ev_02f7258736180ac534da17c96be8ba274b72e9bd3d435391fd38c2a3911ac2fe',
        'ev_565e22d96d3611b1b5b4c814ef5d584051ed52fc94505315c444c7b2d244dac8',
        'ev_85cfa87a631e85d9a97ac928339e2f9be94ea675a99a303119672b50a8f5e7de',
    ],
    'native_name_matching': 'ascii-case-insensitive',
    'scope': 'one-file-default-first-ascii-unique-at-most128-authored-records',
}


def _canonical(value):
    return json.dumps(value, sort_keys=True, separators=(',', ':'), ensure_ascii=True, allow_nan=False).encode()


def _sha(value):
    return hashlib.sha256(value).hexdigest()


def _text(value, *, controls=False):
    if (
        not isinstance(value, str)
        or not value
        or len(value) > MAX_TOKEN_CHARS
        or '\0' in value
        or (not controls and any(ord(c) < 32 for c in value))
    ):
        raise SurfaceCacheError('Invalid bounded string in parsed surface cache')


def _tf2_registration(payload):
    order = payload['surface_order']
    history = payload['definition_history']
    provenance = payload['provenance']
    if (
        not isinstance(order, list)
        or not 1 <= len(order) <= 128
        or order[0] != 'default'
        or len(history) != len(order)
        or provenance['overrides']
        or len({row['source_path'] for row in history}) != 1  # Files of the list that define nothing do not count.
    ):
        raise SurfaceCacheError(
            'Verified TF2 registration requires one catalog, default first, no overrides and1..128 definitions'
        )
    seen = set()
    for name in order:
        if not isinstance(name, str) or not name.isascii() or name.startswith('$') or name.lower() in seen:
            raise SurfaceCacheError(
                'Verified TF2 registration requires unique ASCII names without case aliases or reserved names'
            )
        seen.add(name.lower())
    # The native parser consumes flat key/value pairs, not nested objects.
    if any(entry['value']['type'] == 'object' for row in history for entry in row['properties']):
        raise SurfaceCacheError('Verified TF2 registration admits only native flat material definitions')
    return (
        {name: index for index, name in enumerate(order)},
        {
            **TF2_REGISTRATION_PROOF,
            'authored_record_count': len(order),
            'special_materials': {'$MATERIAL_INDEX_SHADOW': {'public_id': 0xF000, 'internal_index': len(order)}},
        },
    )


def _validate_payload(payload):
    expected = {
        'engine_profile',
        'catalog_profile',
        'id_policy',
        'name_matching',
        'surfaces',
        'material_definitions',
        'surface_order',
        'definition_history',
        'provenance',
    }
    registered = isinstance(payload, dict) and payload.get('catalog_profile') == TF2_REGISTERED_PROFILE
    if registered:
        expected.add('registration')
    if not isinstance(payload, dict) or set(payload) != expected or payload['engine_profile'] not in ENGINES:
        raise SurfaceCacheError('Unsupported surface cache payload/engine schema')
    explicit = payload['engine_profile'] == 'apex-s3'
    profile = (
        'apex-s3-explicit-rson-surface-ids' if explicit else 'titanfall2-keyvalues-surface-definitions-unresolved-ids'
    )
    if registered:
        profile = TF2_REGISTERED_PROFILE
    if (
        payload['catalog_profile'] != profile
        or (registered and explicit)
        or payload['id_policy'] != ('native-registration' if registered else 'explicit' if explicit else 'unresolved')
        or payload['name_matching'] != 'exact-case'
    ):
        raise SurfaceCacheError('Surface cache catalog profile/name policy differs from its engine')
    surfaces = payload['surfaces']
    definitions = payload['material_definitions']
    history = payload['definition_history']
    provenance = payload['provenance']
    if definitions == {} or ((explicit or registered) and surfaces == {}):
        raise SurfaceCacheError('Empty surface catalog for ' + payload['engine_profile'])
    if (
        not isinstance(surfaces, dict)
        or not isinstance(definitions, dict)
        or not 1 <= len(definitions) <= 4096
        or ((explicit or registered) and (not 1 <= len(surfaces) <= 256 or set(definitions) != set(surfaces)))
        or (not explicit and not registered and surfaces)
    ):
        raise SurfaceCacheError('Surface cache name/definition counts disagree')
    ids = set()
    for name, identity in surfaces.items():
        _text(name)
        if type(identity) is not int or not 0 <= identity <= 255 or identity in ids:
            raise SurfaceCacheError('Surface cache ids must be unique explicit integers0..255')
        ids.add(identity)
    provenance_keys = {'manifest', 'target_root', 'source_inputs', 'overrides', 'definition_sources'}
    if registered:
        provenance_keys.add('registration_upgrade')
    if not isinstance(provenance, dict) or set(provenance) != provenance_keys:
        raise SurfaceCacheError('Invalid surface cache provenance schema')
    _text(provenance['manifest'])
    _text(provenance['target_root'])
    rows = provenance['source_inputs']
    if not isinstance(rows, list) or not 2 <= len(rows) <= 65:
        raise SurfaceCacheError('Surface cache requires bounded original input provenance')
    paths = set()
    total = 0
    for row in rows:
        if not isinstance(row, dict) or set(row) != {'path', 'sha256', 'size'}:
            raise SurfaceCacheError('Invalid source provenance receipt')
        _text(row['path'])
        if (
            row['path'].casefold() in paths
            or type(row['size']) is not int
            or not 0 <= row['size'] <= MAX_BYTES
            or not isinstance(row['sha256'], str)
            or not re.fullmatch('[0-9a-f]{64}', row['sha256'])
        ):
            raise SurfaceCacheError('Invalid/duplicate original source provenance')
        paths.add(row['path'].casefold())
        total += row['size']
    if total > MAX_BYTES or rows[0]['path'] != provenance['manifest']:
        raise SurfaceCacheError('Original surface input provenance exceeds budget or has no manifest receipt')
    if not isinstance(history, list) or not 1 <= len(history) <= 64 * 256:
        raise SurfaceCacheError('Surface definition history count exceeds its profile')
    budget = [MAX_TOKENS]

    def properties(value, depth=0):
        if depth > MAX_DEPTH or not isinstance(value, list):
            raise SurfaceCacheError('Invalid/deep parsed surface object')
        for pair in value:
            budget[0] -= 1
            if budget[0] < 0:
                raise SurfaceCacheError('Parsed surface cache token budget exceeded')
            if not isinstance(pair, dict) or set(pair) != {'key', 'value'}:
                raise SurfaceCacheError('Invalid parsed surface property')
            _text(pair['key'])
            node = pair['value']
            if not isinstance(node, dict):
                raise SurfaceCacheError('Invalid parsed surface scalar/object')
            if node.get('type') == 'object':
                if set(node) != {'type', 'properties'}:
                    raise SurfaceCacheError('Unknown parsed surface object fields')
                properties(node['properties'], depth + 1)
            elif node.get('type') in ('word', 'string'):
                if (
                    set(node) != {'type', 'text'}
                    or not isinstance(node['text'], str)
                    or len(node['text']) > MAX_TOKEN_CHARS
                    or '\0' in node['text']
                ):
                    raise SurfaceCacheError('Invalid parsed surface scalar')
            else:
                raise SurfaceCacheError('Unknown parsed surface lexical type')

    latest = {}
    sources = {}
    derived_overrides = []
    seen_definitions = set()
    for row in history:
        if not isinstance(row, dict) or set(row) != {'name', 'source_path', 'properties'}:
            raise SurfaceCacheError('Invalid surface definition history record')
        name = row['name']
        _text(name)
        _text(row['source_path'])
        identity = (name, row['source_path'].casefold())
        if (
            name not in definitions
            or row['source_path'] not in [r['path'] for r in rows[1:]]
            or identity in seen_definitions
        ):
            raise SurfaceCacheError('Definition history has no matching unique catalog input/name provenance')
        seen_definitions.add(identity)
        properties(row['properties'])
        values = [entry['value'] for entry in row['properties'] if entry['key'].casefold() == 'id']
        if explicit and (
            len(values) != 1
            or values[0].get('type') not in ('word', 'string')
            or _explicit_id((values[0]['type'], values[0]['text'])) != surfaces[name]
        ):
            raise SurfaceCacheError('Parsed surface definition id disagrees with cached mapping')
        if name in latest:
            derived_overrides.append(
                {'name': name, 'id': surfaces.get(name), 'path': row['source_path'], 'previous_path': sources[name]}
            )
        latest[name] = row['properties']
        sources[name] = row['source_path']
    if (
        latest != definitions
        or provenance['definition_sources'] != sources
        or provenance['overrides'] != derived_overrides
    ):
        raise SurfaceCacheError('Latest surface definitions/overrides disagree with parsed history')
    if payload['surface_order'] != list(latest):
        raise SurfaceCacheError('Surface first-declaration order disagrees with parsed history')
    if registered:
        mapping, proof = _tf2_registration(payload)
        if surfaces != mapping or payload['registration'] != proof:
            raise SurfaceCacheError('TF2 surface mapping/native proof differs from verified registration derivation')
        upgrade = provenance['registration_upgrade']
        if (
            not isinstance(upgrade, dict)
            or set(upgrade) != {'input_cache', 'payload_sha256', 'profile'}
            or upgrade['profile'] != 'titanfall2-keyvalues-surface-definitions-unresolved-ids'
        ):
            raise SurfaceCacheError('Missing TF2 unresolved-cache upgrade provenance')
        receipt = upgrade['input_cache']
        if not isinstance(receipt, dict) or set(receipt) != {'path', 'sha256', 'size'}:
            raise SurfaceCacheError('Invalid TF2 upgrade input-cache receipt')
        _text(receipt['path'])
        if (
            type(receipt['size']) is not int
            or not 1 <= receipt['size'] <= MAX_CACHE_BYTES
            or any(
                not isinstance(value, str) or not re.fullmatch('[0-9a-f]{64}', value)
                for value in (receipt['sha256'], upgrade['payload_sha256'])
            )
        ):
            raise SurfaceCacheError('Invalid TF2 upgrade input-cache hash/size')


def load_surface_cache(path, *, expected_engine=None):
    """Verify only the cache file; never stat/read any original game path."""
    if expected_engine is not None and expected_engine not in ENGINES:
        raise SurfaceCacheError('Select expected surface engine apex-s3 or titanfall2')
    path = Path(path).resolve()
    raw = read_input(path, maximum=MAX_CACHE_BYTES)
    envelope = decode_control(raw)
    if (
        set(envelope) != {'schema', 'kind', 'payload', 'sha256'}
        or type(envelope['schema']) is not int
        or envelope['schema'] != 1
        or envelope['kind'] != 'resource-surface-cache'
    ):
        raise SurfaceCacheError('Unsupported parsed surface cache schema')
    payload = envelope['payload']
    _validate_payload(payload)
    digest = _sha(_canonical(payload))
    if envelope['sha256'] != digest:
        raise SurfaceCacheError('Surface cache canonical payload integrity digest mismatch')
    engine = payload['engine_profile']
    if expected_engine is not None and engine != expected_engine:
        raise SurfaceCacheError('Surface cache engine profile differs from the requested role')
    provenance = payload['provenance']
    receipt = {'path': str(path), 'sha256': _sha(raw), 'size': len(raw)}
    result = {
        'schema': 1,
        'profile': payload['catalog_profile'],
        'engine_profile': engine,
        'id_policy': payload['id_policy'],
        'manifest': provenance['manifest'],
        'target_root': provenance['target_root'],
        'surfaces': payload['surfaces'],
        'material_definitions': payload['material_definitions'],
        'surface_order': payload['surface_order'],
        'definition_history': payload['definition_history'],
        'definition_sources': provenance['definition_sources'],
        'overrides': provenance['overrides'],
        'name_matching': payload['name_matching'],
        'inputs': [receipt],
        'provenance': provenance,
        'cache': {
            'path': str(path),
            'sha256': receipt['sha256'],
            'payload_sha256': digest,
            'engine_profile': engine,
            'original_paths_are_provenance_only': True,
        },
        'runtime_validation': 'not performed',
    }
    if 'registration' in payload:
        result['registration'] = payload['registration']
    return result


def _write_cache(manifest, destination, engine_profile, replace):
    destination = Path(destination).resolve()
    if replace:
        # Refresh replaces only an already verified cache of the requested role.
        # New destinations use create_surface_cache instead.
        load_surface_cache(destination, expected_engine=engine_profile)
    catalog = load_surface_catalog(manifest, engine_profile=engine_profile)
    for row in catalog['inputs']:
        source = Path(row['path'])
        if destination == source or (destination.exists() and os.path.samefile(destination, source)):
            raise SurfaceCacheError('Surface cache destination must not overwrite an original input')
    payload = {
        'engine_profile': engine_profile,
        'catalog_profile': catalog['profile'],
        'id_policy': catalog['id_policy'],
        'name_matching': 'exact-case',
        'surfaces': catalog['surfaces'],
        'material_definitions': catalog['material_definitions'],
        'surface_order': catalog['surface_order'],
        'definition_history': catalog['definition_history'],
        'provenance': {
            'manifest': catalog['manifest'],
            'target_root': catalog['target_root'],
            'source_inputs': catalog['inputs'],
            'overrides': catalog['overrides'],
            'definition_sources': catalog['definition_sources'],
        },
    }
    _validate_payload(payload)
    encoded = (
        json.dumps(
            {'schema': 1, 'kind': 'resource-surface-cache', 'payload': payload, 'sha256': _sha(_canonical(payload))},
            indent=2,
            ensure_ascii=True,
            allow_nan=False,
        )
        + '\n'
    ).encode()
    if len(encoded) > MAX_CACHE_BYTES:
        raise SurfaceCacheError('Parsed surface cache does not fit in available memory')
    destination.parent.mkdir(parents=True, exist_ok=True)
    temporary = destination.with_name(destination.name + '.' + uuid.uuid4().hex + '.tmp')
    try:
        with temporary.open('xb') as stream:
            stream.write(encoded)
            stream.flush()
            os.fsync(stream.fileno())
        if replace:
            os.replace(temporary, destination)
        else:
            os.link(temporary, destination)  # Atomic fresh publication; an existing path always refuses.
    finally:
        if temporary.exists():
            temporary.unlink()
    return load_surface_cache(destination, expected_engine=engine_profile)


def create_surface_cache(manifest, destination, *, engine_profile='apex-s3'):
    """Read original catalogs once and atomically create a fresh portable cache."""
    return _write_cache(manifest, destination, engine_profile, False)


def refresh_surface_cache(manifest, destination, *, engine_profile='apex-s3'):
    """Explicit refresh: reread original catalogs and atomically replace cache."""
    return _write_cache(manifest, destination, engine_profile, True)


def resolve_titanfall2_surface_cache(path, *, destination=None):
    """Upgrade one verified cache using native registration facts; read no game files."""
    source = Path(path).resolve()
    catalog = load_surface_cache(source, expected_engine='titanfall2')
    if catalog['profile'] != 'titanfall2-keyvalues-surface-definitions-unresolved-ids':
        raise SurfaceCacheError('TF2 registration upgrade requires an unresolved source cache')
    raw = read_input(source, maximum=MAX_CACHE_BYTES)
    if _sha(raw) != catalog['cache']['sha256']:
        raise SurfaceCacheError('TF2 source cache changed during registration upgrade')
    payload = copy.deepcopy(decode_control(raw)['payload'])
    surfaces, proof = _tf2_registration(payload)
    payload.update(
        catalog_profile=TF2_REGISTERED_PROFILE, id_policy='native-registration', surfaces=surfaces, registration=proof
    )
    payload['provenance']['registration_upgrade'] = {
        'input_cache': catalog['inputs'][0],
        'payload_sha256': catalog['cache']['payload_sha256'],
        'profile': catalog['profile'],
    }
    _validate_payload(payload)
    target = source if destination is None else Path(destination).resolve()
    # A separate destination is fresh-only; in-place publication replaces the verified cache.
    if target != source and target.exists():
        raise FileExistsError(target)
    encoded = (
        _canonical(
            {'schema': 1, 'kind': 'resource-surface-cache', 'payload': payload, 'sha256': _sha(_canonical(payload))}
        )
        + b'\n'
    )
    if len(encoded) > MAX_CACHE_BYTES:
        raise SurfaceCacheError('Upgraded surface cache exceeds 16MiB')
    target.parent.mkdir(parents=True, exist_ok=True)
    temporary = target.with_name(target.name + '.' + uuid.uuid4().hex + '.tmp')
    try:
        with temporary.open('xb') as stream:
            stream.write(encoded)
            stream.flush()
            os.fsync(stream.fileno())
        if target == source:
            if _sha(read_input(source, maximum=MAX_CACHE_BYTES)) != catalog['cache']['sha256']:
                raise SurfaceCacheError('TF2 source cache changed before registration publication')
            os.replace(temporary, target)
        else:
            os.link(temporary, target)
    finally:
        if temporary.exists():
            temporary.unlink()
    return load_surface_cache(target, expected_engine='titanfall2')

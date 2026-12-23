"""Original receipt-driven native entity candidate planning.

This consumes Universal Tool semantic inventories; it never reparses BSP/project
bytes, guesses missing model replacements, or treats registration as gameplay
proof. Ordered source KVs remain authoritative and are retained independently.
"""

import copy
import hashlib
import json
import re

SHA = re.compile(r"[0-9a-f]{64}\Z")


def _need(value, message):
    if not value:
        raise ValueError(message)


def _text(value, maximum=32768):
    _need(
        isinstance(value, str) and len(value) <= maximum and '\x00' not in value,
        'Invalid bounded entity metadata string',
    )
    return value


def _key(value):
    value = _text(value, 1024).replace('\\', '/')
    _need(value and all(32 < ord(c) < 127 for c in value), 'Model key must be bounded ASCII')
    return ''.join(chr(ord(c) + 32) if 'A' <= c <= 'Z' else c for c in value)


def schema_from_xml(sources):
    """Analyze bounded source editor definitions; never upgrades native proof."""
    import xml.etree.ElementTree as ET

    _need(isinstance(sources, list) and len(sources) <= 128, 'Excessive schema source count')
    classes = {}
    total = 0
    evidence = []
    for row in sources:
        name = _text(row.get('path'), 4096)
        text = _text(row.get('text'), 4 * 1024**2)
        raw = text.encode()
        total += len(raw)
        _need(total <= 4 * 1024**2, 'Entity definition source exceeds 4MiB')
        _need(
            '<!DOCTYPE' not in text.upper() and '<!ENTITY' not in text.upper(),
            'Entity schema cannot define XML entities/DOCTYPE',
        )
        digest = hashlib.sha256(raw).hexdigest()
        proof = {'path': name, 'sha256': digest}
        evidence.append(proof)
        root = ET.fromstring(text)
        for element in root:
            if element.tag not in ('point', 'group') or not element.get('name'):
                continue
            classname = _text(element.get('name'), 256)
            _need(len(classes) < 4096 or classname in classes, 'Excessive declared entity classes')
            spec = classes.setdefault(
                classname, {'keys': [], 'types': {}, 'evidence': [], 'kind': element.tag, 'editor_models': []}
            )
            spec['evidence'].append(proof)
            if element.get('model'):
                spec['editor_models'].append(_text(element.get('model'), 1024))
            for field in element:
                key = field.get('key')
                if key is None:
                    continue
                key = _text(key, 4096)
                _need(len(spec['keys']) < 4096 or key in spec['types'], 'Excessive declared entity keys')
                if key not in spec['keys']:
                    spec['keys'].append(key)
                spec['types'].setdefault(key, [])
                if field.tag not in spec['types'][key]:
                    spec['types'][key].append(field.tag)
    return {
        'schema': 'resource-entity-schema-facts-v1',
        'classes': classes,
        'sources': evidence,
        'scope': 'Editor declaration facts and types only; native consumers and runtime behavior are not inferred',
    }


def build_entity_bindings(inventory, model_bindings, native_class_facts, entity_schema=None):
    """Produce data-preserving candidate rows and explicit remaining contracts.

    entity_schema optionally maps exact classnames to {keys:[...],evidence:...}.
    Schema declarations are evidence labels, never a native consumer guarantee.
    Model providers must already be verified by the shared graph binding stage.
    """
    _need(inventory.get('schema') == 'resource-map-source-entity-inventory-v1', 'Unsupported source entity inventory')
    _need(model_bindings.get('schema') == 'resource-map-model-bindings-v1', 'Unsupported model binding receipt')
    _need(
        native_class_facts.get('schema') == 'resource-native-entity-class-facts-v1',
        'Unsupported native class fact catalog',
    )
    source_sha = _text(model_bindings.get('source_sha256'), 64)
    _need(SHA.fullmatch(source_sha), 'Missing source BSP identity')
    target_sha = _text(native_class_facts.get('binary_sha256'), 64)
    _need(SHA.fullmatch(target_sha), 'Missing target native identity')
    rows = inventory.get('entities')
    _need(isinstance(rows, list), 'Expected a list of entity rows')
    facts = native_class_facts.get('facts')
    _need(isinstance(facts, list), 'Invalid native class facts')
    classes = {}
    for fact in facts:
        name = _text(fact.get('classname'), 256)
        native = _text(fact.get('native_class'), 256)
        _need(name not in classes or classes[name] == native, 'Conflicting native entity class facts')
        classes[name] = native
    models = {}
    requirements = model_bindings.get('required_models')
    _need(isinstance(requirements, list), 'Invalid source model requirements')
    for row in requirements:
        if row.get('status') != 'resolved':
            continue
        binding = row.get('binding')
        _need(isinstance(binding, dict), 'Resolved model has no native binding')
        route = _key(row.get('model'))
        target = _text(binding.get('target_model'), 1024)
        provider = _text(binding.get('target_sha256'), 64)
        _need(
            target.startswith('mdl/')
            and target.endswith('.rmdl')
            and '\\' not in target
            and all(part not in ('', '.', '..') for part in target.split('/'))
            and SHA.fullmatch(provider),
            'Invalid converted model provider identity',
        )
        identity = (target, provider, _text(row.get('source_sha256'), 64))
        _need(SHA.fullmatch(identity[2]), 'Missing exact source model hash')
        _need(route not in models or models[route] == identity, 'Conflicting source model aliases')
        models[route] = identity
    schema = entity_schema or {}
    if isinstance(schema, dict) and schema.get('schema') == 'resource-entity-schema-facts-v1':
        schema = schema.get('classes')
    _need(isinstance(schema, dict), 'Invalid entity schema')
    converted = []
    identities = set()
    source_bytes = 0
    counts = {}
    effects = {}
    scripts = {}
    unresolved_models = {}
    model_rewrites = 0
    for row in rows:
        identity = row.get('entity')
        _need(
            type(identity) is int and 0 < identity < 2**64 - 2 and identity not in identities,
            'Duplicate/invalid entity identity',
        )
        identities.add(identity)
        properties = row.get('properties')
        _need(isinstance(properties, list) and len(properties) <= 4096, 'Excessive entity property count')
        original = []
        by_key = {}
        for pair in properties:
            _need(isinstance(pair, list) and len(pair) == 2, 'Invalid entity KV pair')
            key, value = _text(pair[0], 4096), _text(pair[1])
            source_bytes += len(key.encode()) + len(value.encode())
            _need(source_bytes <= 16 * 1024**2, 'Entity semantic metadata exceeds 16MiB')
            original.append([key, value])
            by_key.setdefault(key, []).append(value)
        for digest in by_key.get('_resource_import_sha256', []):
            _need(digest == source_sha, 'Entity provenance differs from source BSP binding')
        classname = by_key.get('classname', [''])[0]
        _need(len(by_key.get('classname', [])) == 1 and classname, 'Entity requires one exact classname')
        if classname == 'worldspawn':
            _need(by_key.get('_resource_import_sha256') == [source_sha], 'World source provenance is not exact')
        target = copy.deepcopy(original)
        pending = []
        model_proofs = []
        if classname not in classes:
            pending.append({'kind': 'native_factory_unproven', 'value': classname})
        spec = schema.get(classname, {})
        _need(isinstance(spec, dict), 'Entity schema entry must be an object')
        declared_keys = spec.get('keys', [])
        _need(
            isinstance(declared_keys, list) and len(declared_keys) <= 4096,
            'Entity schema keys exceed bounded declaration profile',
        )
        declared = {_text(key, 4096) for key in declared_keys}
        unknown_keys = [
            key for key in by_key if not key.startswith('_resource_') and key not in declared and key != 'classname'
        ]
        if unknown_keys:
            pending.append({'kind': 'kv_consumer_unproven', 'keys': unknown_keys})
        model_values = by_key.get('model', [])
        if len(model_values) > 1:
            pending.append({'kind': 'duplicate_model_semantics_unproven'})
        elif model_values and model_values[0]:
            model = model_values[0]
            if model.startswith('*'):
                pending.append({'kind': 'brush_submodel_compilation', 'value': model})
            else:
                match = models.get(_key(model))
                if match is None:
                    pending.append({'kind': 'unresolved_model_semantics', 'value': model})
                    unresolved_models.setdefault(model, []).append(identity)
                else:
                    for pair in target:
                        if pair[0] == 'model':
                            pair[1] = match[0]
                    model_rewrites += 1
                    model_proofs.append(
                        {'source': model, 'source_sha256': match[2], 'target': match[0], 'target_sha256': match[1]}
                    )
        source_planes = [
            key for key in by_key if key.startswith('*trigger_brush_') or key.startswith('*trigger_bounds_')
        ]
        if source_planes:
            pending.append({'kind': 'source_inline_trigger_geometry', 'keys': source_planes})
        if classname == 'move_rope' and any(key.startswith('Zipline') for key in by_key):
            pending.append({'kind': 'source_rope_zipline_contract', 'value': classname})
        for value in by_key.get('RopeMaterial', []):
            if value:
                pending.append({'kind': 'rope_material_binding', 'value': value})
        for key in ('script_name', 'vscripts', 'thinkfunction'):
            for value in by_key.get(key, []):
                if value:
                    scripts.setdefault((key, value), []).append(identity)
                    pending.append({'kind': 'script_binding', 'key': key, 'value': value})
        for value in by_key.get('effect_name', []):
            if value:
                effects.setdefault(value, []).append(identity)
                pending.append({'kind': 'effect_asset_and_level_precache', 'value': value})
        modes = [
            [key, value]
            for key, values in by_key.items()
            if key.startswith('gamemode_')
            for value in values
            if value not in ('', '0')
        ]
        if modes:
            pending.append({'kind': 'gamemode_behavior', 'values': modes})
        _need(type(row.get('brushes', 0)) is int and 0 <= row.get('brushes', 0) <= 262144, 'Invalid entity brush count')
        for item in pending:
            counts[item['kind']] = counts.get(item['kind'], 0) + 1
        converted.append(
            {
                'entity': identity,
                'classname': classname,
                'native_class': classes.get(classname),
                'source_properties': original,
                'target_properties': target,
                'model_bindings': model_proofs,
                'source_provenance': {
                    key: values for key, values in by_key.items() if key.startswith('_resource_import_')
                },
                'schema_evidence': spec.get('evidence') if isinstance(spec, dict) else None,
                'editor_visualization_model_candidates': spec.get('editor_models', []) if model_values else [],
                'requirements': pending,
                'native_factory_registered': classname in classes,
                'candidate_serializable': classname in classes
                and not any(
                    item['kind']
                    in (
                        'unresolved_model_semantics',
                        'brush_submodel_compilation',
                        'duplicate_model_semantics_unproven',
                        'source_inline_trigger_geometry',
                        'source_rope_zipline_contract',
                    )
                    for item in pending
                ),
                'engine_ready': False,
            }
        )
    result = {
        'schema': 'resource-map-entity-bindings-v1',
        'source_sha256': source_sha,
        'target_binary_sha256': target_sha,
        'source_inventory_sha256': hashlib.sha256(
            json.dumps(inventory, sort_keys=True, separators=(',', ':')).encode()
        ).hexdigest(),
        'engine_ready': False,
        'entity_count': len(converted),
        'model_rewrites': model_rewrites,
        'entities': converted,
        'requirement_counts': counts,
        'unresolved_models': [{'model': k, 'entities': v} for k, v in sorted(unresolved_models.items())],
        'effect_requirements': [{'effect_name': k, 'entities': v} for k, v in sorted(effects.items())],
        'script_requirements': [{'key': k[0], 'value': k[1], 'entities': v} for k, v in sorted(scripts.items())],
        'scope': 'Exact native class identity and bound model candidates; unknown KV/gameplay/asset/script '
        'contracts remain explicit. No model removal, class substitution, or runtime acceptance claim.',
    }
    _need(
        len(json.dumps(result, separators=(',', ':')).encode()) <= 32 * 1024**2,
        'Entity candidate receipt exceeds 32MiB',
    )
    return result


def build_world_bootstrap_entities(bindings, *, include_environment=False):
    """Explicit minimal load-test subset, with every deferred source row retained.

    This is not a gameplay port. It never synthesizes or relocates a spawn and
    does not classify unresolved visualization models as safe to discard.
    """
    import math

    _need(bindings.get('schema') == 'resource-map-entity-bindings-v1', 'Unsupported entity binding receipt')
    source_sha = _text(bindings.get('source_sha256'), 64)
    target_sha = _text(bindings.get('target_binary_sha256'), 64)
    _need(SHA.fullmatch(source_sha) and SHA.fullmatch(target_sha), 'Missing bootstrap identity')
    entities = bindings.get('entities')
    _need(isinstance(entities, list), 'Invalid bootstrap entity rows')
    world = [r for r in entities if r.get('classname') == 'worldspawn']
    spawns = [r for r in entities if r.get('classname') == 'info_player_start']
    _need(len(world) == 1, 'Bootstrap requires exactly one original worldspawn')
    _need(spawns, 'Bootstrap requires an existing info_player_start; no fallback is synthesized')
    _need(type(include_environment) is bool, 'Environment preservation must be an explicit boolean')
    environment_classes = frozenset(
        (
            'sky_camera',
            'light_environment',
            'light',
            'light_spot',
            'light_dynamic',
            'env_sun',
            'env_fog_controller',
            'fog_controller',
        )
    )
    selected = []
    deferred = []
    environment_requirements = []
    for row in entities:
        name = row.get('classname')
        environment = (
            include_environment and name in environment_classes and row.get('native_factory_registered') is True
        )
        if name not in ('worldspawn', 'info_player_start') and not environment:
            deferred.append(copy.deepcopy(row))
            continue
        _need(row.get('native_factory_registered') is True, 'Bootstrap class is not registered in target')
        original = row.get('target_properties') if environment else row.get('source_properties')
        _need(isinstance(original, list) and len(original) <= 4096, 'Invalid bootstrap properties')
        allowed = (
            None
            if environment or (include_environment and name == 'worldspawn')
            else (
                {'classname'}
                if name == 'worldspawn'
                else {'classname', 'origin', 'angles', 'targetname', 'spawnflags', 'scale'}
            )
        )
        kept = []
        omitted = []
        seen = set()
        for pair in original:
            _need(isinstance(pair, list) and len(pair) == 2, 'Invalid bootstrap KV')
            key, value = _text(pair[0], 4096), _text(pair[1])
            if key.startswith('_resource_') or (allowed is not None and key not in allowed):
                omitted.append([key, value])
                continue
            _need(key not in seen, 'Duplicate bootstrap property: ' + key)
            seen.add(key)
            if key in ('origin', 'angles'):
                words = value.split()
                _need(len(words) == 3, 'Bootstrap transform requires three coordinates')
                try:
                    vector = [float(word) for word in words]
                except ValueError as error:
                    raise ValueError('Invalid bootstrap transform') from error
                _need(all(math.isfinite(x) and abs(x) <= 2**24 for x in vector), 'Unbounded bootstrap transform')
            kept.append([key, value])
        if name == 'info_player_start':
            _need('origin' in seen, 'Existing bootstrap spawn has no origin')
        if environment:
            for key, value in kept:
                if key == 'model':
                    proofs = row.get('model_bindings', [])
                    _need(
                        value.startswith('mdl/')
                        and value.endswith('.rmdl')
                        and any(
                            p.get('target') == value and SHA.fullmatch(str(p.get('target_sha256', ''))) for p in proofs
                        ),
                        'Environment model requires an exact existing private target binding',
                    )
            environment_requirements.append(
                {
                    'entity': row['entity'],
                    'classname': name,
                    'requirements': copy.deepcopy(row.get('requirements', [])),
                    'scope': 'Exact source/target KVs retained; native factory registration does not establish '
                    'every KV or compiled environment-index behavior.',
                }
            )
        selected.append(
            {
                'entity': row['entity'],
                'classname': name,
                'properties': kept,
                'deferred_properties': omitted,
                'source_entity': copy.deepcopy(row),
            }
        )

    def quoted(value):
        _need('\n' not in value and '\r' not in value, 'Entity text value contains newline')
        return '"' + value.replace('\\', '\\\\').replace('"', '\\"') + '"'

    text = ''.join(
        '{\n' + ''.join(quoted(key) + ' ' + quoted(value) + '\n' for key, value in row['properties']) + '}\n'
        for row in selected
    )
    return {
        'schema': 'resource-map-world-bootstrap-entities-v1',
        'source_sha256': source_sha,
        'target_binary_sha256': target_sha,
        'entities': selected,
        'deferred_entities': deferred,
        'entity_text': text,
        'entity_text_sha256': hashlib.sha256(text.encode()).hexdigest(),
        'source_entity_count': len(entities),
        'included_entity_count': len(selected),
        'deferred_entity_count': len(deferred),
        'synthesized_entities': 0,
        'environment_preserved': include_environment,
        'environment_requirements': environment_requirements,
        'engine_ready': False,
        'gamemode_parity': False,
        'scope': (
            'Exact registered environment KVs and original starts retained; compiled environment indices and '
            'camera-cell semantics remain unverified.'
            if include_environment
            else 'Explicit minimal world load-test subset with original player starts. Complete source entities and '
                 'omitted KVs remain in this receipt; full entity/gameplay conversion remains pending.'
        ),
    }

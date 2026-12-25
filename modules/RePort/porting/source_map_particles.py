"""Original source-linked, selective particle migration through authored EFCT2.

This module never drops unresolved runtime model references, invents operator
fields, claims provider residency or enables unrelated source entity classes.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import copy
import hashlib
import json
import math
from pathlib import Path
import re
import shutil

from efct_pack import material_types, pack_file
from port_packages import asset_path_guid, _sha256
from porting_core import material_route_key


def read(path):
    path = Path(path).resolve(strict=True)
    if not path.is_file():
        raise ValueError('Particle receipt is not a file')
    raw = path.read_bytes()
    return json.loads(raw), hashlib.sha256(raw).hexdigest()


def material_key(value):
    value = material_route_key(value, ('.vmt', '_ptcu.rpak', '_ptcs.rpak'))
    return value


def add_material(materials, identity):
    """Card and strip form of 1 material are 2 assets: {(name, form): identity}."""
    form = re.search(r'_([a-z]{4})\.rpak$', identity['source_name'].casefold())
    key = material_key(identity['source_name']), form[1] if form else None
    if key in materials:
        raise ValueError('Ambiguous isolated particle material')
    materials[key] = identity


def properties(row):
    pairs = row['source_properties']
    if not isinstance(pairs, list):
        raise ValueError('Particle KV list required')
    result = {}
    for pair in pairs:
        if (
            not isinstance(pair, list)
            or len(pair) != 2
            or not all(isinstance(s, str) and '\0' not in s and '\n' not in s and '\r' not in s for s in pair)
        ):
            raise ValueError('Invalid source particle KV')
        key, value = pair
        if key in result:
            raise ValueError('Duplicate source particle KV: ' + key)
        result[key] = value
    return result


S3_PARTICLE_CLIENT_CONTRACT = {
    'binary_sha256': '40e5bc721cd50341dfce0e7d32419f21d722d56ac2f46f00c83e08f4c1d3955f',
    'scope': 'ClientSide=1 C_ParticleSystem point-entity KV parsing only',
    'factory': '140643A40',
    'initializer': '1407D57A0',
    'keyvalue': '1406439C0',
    'base_keyvalue': '1407D59C0',
    'field_walker': '140884E50',
    'base_datamap_initializer': '1406231B0',
    'particle_datamap_initializer': '140642290',
    'model_field': {'internal_name': 'm_ModelName', 'flags': 2, 'external_name': None},
    'kv_required_flag': 4,
    'ignored_model_reason': 'Target client class has no model KV: inherited m_ModelName is not key-bindable; custom '
        'parser handles parentBrushModel only.',
}


def translate_particle(row, target_effect, model_bindings=None, *, target_binary_sha256=None):
    if row.get('classname') != 'info_particle_system' or row.get('native_factory_registered') is not True:
        raise ValueError('Particle translation requires the registered CParticleSystem source class')
    source = properties(row)
    allowed = {
        'classname',
        'effect_name',
        'origin',
        'angles',
        'scale',
        'ClientSide',
        'start_active',
        'kill_if_over_limit',
        'kill_for_replay',
        'in_skybox',
        'warmup_and_pause',
        'warmup_time',
        'VisibilityFlags',
        'targetname',
        'start_delay',
        'stop_delay',
    }
    kept, omitted, blockers = [], [], []
    for key, value in source.items():
        if key.startswith('_resource_import_') or key == 'editorclass':
            omitted.append([key, value])
            continue
        if key == 'model':
            if source.get('ClientSide') == '1' and target_binary_sha256 == S3_PARTICLE_CLIENT_CONTRACT['binary_sha256']:
                # This is not a filename heuristic. The measured target client
                # KV parser cannot assign this inherited non-key-bindable field.
                # Keep the original in the source row and explicit omission list.
                omitted.append([key, value])
                continue
            binding = (model_bindings or {}).get(value.replace('\\', '/').casefold())
            if value and not binding:
                blockers.append('Runtime model semantics/provider unresolved: ' + value)
                kept.append([key, value])
            elif value:
                kept.append([key, binding])
            continue
        if key not in allowed:
            blockers.append('Unsupported particle entity KV: ' + key)
            omitted.append([key, value])
            continue
        if key in ('origin', 'angles'):
            vector = [float(x) for x in value.split()]
            if len(vector) != 3 or not all(math.isfinite(x) and abs(x) <= 2**24 for x in vector):
                raise ValueError('Unbounded particle transform')
        elif key in (
            'ClientSide',
            'start_active',
            'kill_if_over_limit',
            'kill_for_replay',
            'in_skybox',
            'warmup_and_pause',
        ):
            if value not in ('0', '1'):
                raise ValueError('Particle boolean requires exact0/1')
        elif key in ('scale', 'warmup_time', 'start_delay', 'stop_delay'):
            number = float(value)
            if not math.isfinite(number) or number < 0 or (key == 'scale' and number == 0):
                raise ValueError('Invalid particle scalar')
        elif key == 'VisibilityFlags' and not re.fullmatch(r'[0-9]+', value):
            raise ValueError('Invalid particle visibility mask')
        kept.append([key, target_effect if key == 'effect_name' else value])
    if 'origin' not in source or 'effect_name' not in source:
        raise ValueError('Source particle lacks an effect or origin')
    return dict(
        entity=row['entity'],
        classname='info_particle_system',
        properties=kept,
        deferred_properties=omitted,
        source_entity=copy.deepcopy(row),
        blockers=blockers,
        candidate_serializable=not blockers,
        required_precache=target_effect,
        activation='native start_active KV preserved; no synthetic activation',
        requires_source_sky_camera=source.get('in_skybox') == '1',
        native_client_kv_contract=(
            copy.deepcopy(S3_PARTICLE_CLIENT_CONTRACT)
            if target_binary_sha256 == S3_PARTICLE_CLIENT_CONTRACT['binary_sha256'] and source.get('ClientSide') == '1'
            else None
        ),
    )


def order_map_definitions(effect):
    # S3 B117B0 resolves children during forward registration (5C2EF0).
    # Preserve names, UUIDs, child order and timing, changing only local indices.
    # Iterative post-order DFS: graph depth is bounded only by the data.
    elements = effect['elements']
    order, active, indices = [], set(), {}

    def check(i):
        if type(i) is not int or not 0 <= i < len(elements):
            raise ValueError('Invalid map particle child index')
        if i in active:
            raise ValueError('Cyclic map particle graph')
        return i not in indices

    for root in range(len(elements)):
        if not check(root):
            continue
        active.add(root)
        stack = [(root, iter(elements[root].get('children', [])))]
        while stack:
            i, children = stack[-1]
            link = next(children, None)
            if link is None:
                stack.pop()
                active.remove(i)
                indices[i] = len(order)
                order.append(elements[i])
            elif check(child := link['index']):
                active.add(child)
                stack.append((child, iter(elements[child].get('children', []))))
    for element in order:
        for link in element.get('children', []):
            link['index'] = indices[link['index']]
    effect['elements'] = order


def prepare(
    bootstrap_path,
    compiled_path,
    isolation_path,
    output,
    model_bindings_path=None,
    shared_provider_receipts=(),
    additional_material_isolations=(),
):
    bootstrap, bootstrap_sha = read(bootstrap_path)
    compiled, compiled_sha = read(compiled_path)
    isolation, isolation_sha = read(isolation_path)
    if (
        bootstrap.get('schema') != 'resource-map-world-bootstrap-entities-v1'
        or compiled.get('schema') != 'resource-efct-pack-v1'
        or compiled.get('atomicEffects') is not True
    ):
        raise ValueError('Expected source bootstrap and atomic authored EFCT manifest')
    if isolation.get('schema') != 'resource-map-asset-isolation-v1':
        raise ValueError('Particle material providers require a genuine typed isolation receipt')
    source_sha = bootstrap['source_sha256']
    if not re.fullmatch('[0-9a-f]{64}', source_sha):
        raise ValueError('Missing source BSP identity')
    rows = [r for r in bootstrap['deferred_entities'] if r.get('classname') == 'info_particle_system']
    rows += [
        r['source_entity']
        for r in bootstrap['entities']
        if r.get('classname') == 'info_particle_system' and r.get('source_entity')
    ]
    usage = {}
    for row in rows:
        effect = properties(row)['effect_name']
        usage.setdefault(effect.casefold(), []).append(row)
    materials = {}
    shared = []
    model_identities = {}
    for path in shared_provider_receipts:
        receipt, digest = read(path)
        if receipt.get('schema') != 'resource-map-asset-isolation-v1':
            raise ValueError('Shared particle providers require an actual typed isolation receipt')
        shared.append(dict(path=str(Path(path).resolve()), sha256=digest))
        for identity in receipt['identities']:
            if identity['type'] == 'mdl_':
                model_identities[identity['private_name'].replace('\\', '/').casefold()] = identity
    models = {}
    if model_bindings_path:
        bindings, _ = read(model_bindings_path)
        if bindings.get('source_sha256') != source_sha:
            raise ValueError('Particle model bindings differ from source BSP')
        for row in bindings['required_models']:
            binding = row.get('binding', {})
            target = binding.get('target_model', '').replace('\\', '/')
            identity = model_identities.get(target.casefold())
            if identity and identity['private_guid'] == binding.get('private_guid'):
                key = row['model'].replace('\\', '/').casefold()
                if key.startswith('models/'):
                    key = key[7:]
                models[key.rsplit('.', 1)[0]] = identity
    for identity in isolation['identities']:
        if identity['type'] != 'matl':
            continue
        add_material(materials, identity)
    extras = []
    for path in additional_material_isolations:
        extra, digest = read(path)
        if extra.get('schema') != 'resource-map-asset-isolation-v1':
            raise ValueError('Additional particle materials require typed isolation')
        extras.append(dict(path=str(Path(path).resolve()), sha256=digest))
        for identity in extra['identities']:
            if identity['type'] == 'matl':
                add_material(materials, identity)
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=False)
    effects, aliases, translated, blocked = [], [], [], []
    seen = set()
    for original in compiled['effects']:
        key = original['sourceName'].casefold()
        if key in seen:
            raise ValueError('Ambiguous compiled source effect')
        seen.add(key)
        if key not in usage:
            continue
        effect = copy.deepcopy(original)
        requirements, deps = set(), set()
        for element in effect['elements']:
            for renderer in element.get('renderers', []):
                if renderer.get('name', '').casefold() != 'render models':
                    continue
                payload = bytearray.fromhex(renderer['payloadHex'])
                source_model = bytes(payload[:256]).split(b'\0', 1)[0].decode('utf-8').replace('\\', '/').casefold()
                if source_model.startswith('mdl/'):
                    source_model = source_model[4:]
                identity = models.get(source_model.rsplit('.', 1)[0])
                if identity is None:
                    requirements.add('Missing isolated model: ' + source_model)
                    continue
                target = identity['private_name'].encode('utf-8')
                if len(target) >= 256:
                    raise ValueError('Private particle model path exceeds native 256-byte field')
                payload[:256] = target + bytes(256 - len(target))
                renderer['payloadHex'] = payload.hex()
                deps.add('0x' + identity['private_guid'])
            if element.get('fallback'):
                requirements.add('Fallback effect requires explicit typed relink')
            if element.get('material'):
                source, names = element['material'], set()
                for form in sorted(material_types(element)):
                    material = materials.get((material_key(source), form))
                    if material is None:
                        requirements.add(f'Missing isolated material: {source} ({form})')
                        continue
                    private = material['private_name']
                    if not private.startswith('material/') or not private.endswith(f'_{form}.rpak'):
                        raise ValueError('Malformed private particle material identity')
                    # The game adds the form to the name that the effect gives.
                    names.add(private.removeprefix('material/').removesuffix(f'_{form}.rpak'))
                    deps.add('0x' + material['private_guid'])
                if len(names) > 1:
                    requirements.add(f'Card and strip form of {source} have private names of their own')
                elif names:
                    (element['material'],) = names
        if requirements:
            blocked.append(
                dict(
                    source_effect=original['sourceName'],
                    entities=[r['entity'] for r in usage[key]],
                    blockers=sorted(requirements),
                )
            )
            continue
        prefix = 'mrvn/map_particles/' + source_sha[:16] + '/'
        for index, element in enumerate(effect['elements']):
            # Preserve the source root alias (definition name == effect name).
            # Child-only names stay private and distinct within this root graph.
            element['name'] = (
                prefix
                + original['sourceName']
                + ('' if element['name'] == original['name'] else '/element_' + str(index))
            )
        effect['name'] = prefix + original['sourceName']
        effect['guid'] = hex(asset_path_guid('effect/' + effect['name'] + '.rpak'))
        effect['dependencies'] = sorted(deps)
        order_map_definitions(effect)
        effects.append(effect)
        aliases.append(
            dict(
                source_name=original['sourceName'],
                target_name=effect['name'],
                guid=effect['guid'],
                entities=[r['entity'] for r in usage[key]],
            )
        )
        translated.extend(
            translate_particle(row, effect['name'], target_binary_sha256=bootstrap.get('target_binary_sha256'))
            for row in usage[key]
        )
    for key, instances in usage.items():
        if key not in seen:
            gaps = [b for b in compiled.get('blockedEffects', []) if str(b.get('name', '')).casefold() == key]
            blocked.append(
                dict(
                    source_effect=properties(instances[0])['effect_name'],
                    entities=[r['entity'] for r in instances],
                    blockers=[x for gap in gaps for x in gap['features']] or ['No complete authored EFCT graph'],
                )
            )
    manifest = dict(schema='resource-efct-pack-v1', effects=effects, unsupportedFeatures=[], atomicEffects=True)
    manifest_path = output / 'private-effects.json'
    manifest_path.write_text(json.dumps(manifest, indent=2))
    package = pack_file(manifest_path, output / 'source_map_particles.rpak') if effects else None
    report = dict(
        schema='resource-source-particle-assets-v1',
        source_sha256=source_sha,
        source_bootstrap=dict(path=str(Path(bootstrap_path).resolve()), sha256=bootstrap_sha),
        source_compilation=dict(path=str(Path(compiled_path).resolve()), sha256=compiled_sha),
        material_isolation=dict(path=str(Path(isolation_path).resolve()), sha256=isolation_sha),
        shared_provider_receipts=shared,
        additional_material_isolations=extras,
        private_efct_manifest=str(manifest_path),
        private_efct_package=package,
        source_particle_count=len(rows),
        source_effect_count=len(usage),
        converted_effect_count=len(effects),
        provider_candidate_entities=len(translated),
        serializable_entities=sum(r['candidate_serializable'] for r in translated),
        effects=aliases,
        candidate_entities=translated,
        deferred_effects=blocked,
        deferred_nonparticle_count=sum(
            r.get('classname') != 'info_particle_system' for r in bootstrap['deferred_entities']
        ),
        providers_native_validated=False,
        level_precache_ready=False,
        runtime_residency_verified=False,
        engine_ready=False,
        limitations=[
            'Effect names/GUIDs and material names use authored private identities.',
            'Tool native EFCT/dependency readback and level-init precache are required before publication.',
            'Unresolved source model keys are preserved and block entity emission; editor-looking names are not '
            'silently discarded.',
        ],
    )
    (output / 'source-particle-assets.json').write_text(json.dumps(report, indent=2))
    return report


def verify_providers(bundle_path, map_name, mod_id, output):
    """Use the bundled native planner for actual EFCT and shader dependency IO.

    The .map is only planner input; blocked entity models do not become an
    admitted world bootstrap and no BSP/game action occurs here.
    """
    from universal_maps import _call

    bundle, bundle_sha = read(bundle_path)
    if bundle.get('schema') != 'resource-source-particle-assets-v1':
        raise ValueError('Expected source-linked particle asset bundle')
    if not re.fullmatch(r'[A-Za-z0-9_]+', map_name) or (
        mod_id is not None and not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_.]*', mod_id)
    ):
        raise ValueError('Invalid explicit particle map/mod scope')
    isolation, isolation_sha = read(bundle['material_isolation']['path'])
    if isolation_sha != bundle['material_isolation']['sha256']:
        raise ValueError('Particle material isolation receipt changed')
    providers = [Path(bundle['private_efct_package']['output'])]
    if _sha256(providers[0]) != bundle['private_efct_package']['sha256']:
        raise ValueError('Authored private EFCT package changed')
    for row in isolation['files']:
        if not re.fullmatch(r'[A-Za-z0-9_-]+\.(?:rpak|starpak)', row['path']):
            raise ValueError('Unsafe particle provider basename')
        path = Path(bundle['material_isolation']['path']).parent / row['path']
        if path.stat().st_size != row['bytes'] or _sha256(path) != row['sha256']:
            raise ValueError('Private particle dependency package changed')
        if path.suffix.casefold() == '.rpak':
            providers.append(path)
    for descriptor in bundle.get('shared_provider_receipts', []) + bundle.get('additional_material_isolations', []):
        receipt, digest = read(descriptor['path'])
        if digest != descriptor['sha256']:
            raise ValueError('Shared particle provider isolation changed')
        for row in receipt['files']:
            path = Path(descriptor['path']).parent / row['path']
            if path.stat().st_size != row['bytes'] or _sha256(path) != row['sha256']:
                raise ValueError('Shared particle provider package changed')
            if path.suffix.casefold() == '.rpak' and path not in providers:
                providers.append(path)
    from porting_core import host_executable

    native = host_executable()
    if not native.is_file() or native.is_symlink():
        raise ValueError('Bundled native map module unavailable')
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=False)

    def quoted(value):
        return '"' + value.replace('\\', '\\\\').replace('"', '\\"') + '"'

    rows = bundle['candidate_entities']
    if not rows:
        raise ValueError('Particle bundle has no candidate entities')
    text = '{\n"classname" "worldspawn"\n}\n' + ''.join(
        '{\n' + ''.join(quoted(key) + ' ' + quoted(value) + '\n' for key, value in row['properties']) + '}\n'
        for row in rows
    )
    candidate = output / 'particle-planner-input.map'
    candidate.write_text(text, encoding='utf-8')
    # The native publisher owns SDK mod naming (including its long-name hash
    # rule). Let the same native function select the callback identity.
    args = ['map-particle-precache', candidate, '--map-name', map_name, '--out', output / 'precache']
    if mod_id is not None:
        args += ['--mod-id', mod_id]
    for provider in providers:
        args += ['--provider', provider]
    plan = _call(native, args, output / 'native-provider-plan.log')
    report = dict(
        schema='resource-source-particle-provider-readiness-v1',
        bundle=str(Path(bundle_path).resolve()),
        bundle_sha256=bundle_sha,
        map=map_name,
        mod_id=plan['mod_id'],
        native=plan,
        entity_emission_ready=all(row['candidate_serializable'] for row in rows),
        runtime_residency_verified=False,
        engine_ready=False,
    )
    (output / 'provider-readiness.json').write_text(json.dumps(report, indent=2))
    return report


def emit_bootstrap(bootstrap_path, bundle_path, readiness_path, output):
    """Compose explicitly admitted particle rows into an existing bootstrap.

    Does not alter environment rows, source activation, transforms or deferred
    effects. Native package residency remains a separate packaging contract.
    """
    bootstrap, bootstrap_sha = read(bootstrap_path)
    bundle, bundle_sha = read(bundle_path)
    readiness, readiness_sha = read(readiness_path)
    if (
        bootstrap.get('schema') != 'resource-map-world-bootstrap-entities-v1'
        or bundle.get('schema') != 'resource-source-particle-assets-v1'
        or readiness.get('schema') != 'resource-source-particle-provider-readiness-v1'
        or readiness.get('bundle_sha256') != bundle_sha
        or readiness.get('entity_emission_ready') is not True
        or readiness.get('native', {}).get('providers_ready') is not True
        or readiness.get('native', {}).get('precache_scripts_ready') is not True
        or bootstrap.get('source_sha256') != bundle.get('source_sha256')
    ):
        raise ValueError('Particle bootstrap requires exact source and native provider/precache receipts')
    target_sha = bootstrap.get('target_binary_sha256')
    if target_sha != S3_PARTICLE_CLIENT_CONTRACT['binary_sha256']:
        raise ValueError('Particle bootstrap target native KV contract differs')
    result = copy.deepcopy(bootstrap)
    replacing = {row['entity'] for row in bundle['candidate_entities']}
    previous = {
        row['entity']: row['source_entity']
        for row in result['entities']
        if row.get('classname') == 'info_particle_system' and row.get('source_entity') and row['entity'] in replacing
    }
    result['entities'] = [row for row in result['entities'] if row['entity'] not in previous]
    result['deferred_entities'].extend(previous.values())
    selected = {row['entity'] for row in result['entities']}
    deferred = {row['entity']: row for row in result['deferred_entities']}
    if len(deferred) != len(result['deferred_entities']):
        raise ValueError('Duplicate deferred source entity identity')
    emitted = []
    effect_realms = {row['name']: row for row in readiness['native']['effects']}
    for candidate in bundle['candidate_entities']:
        identity = candidate['entity']
        original = deferred.get(identity)
        if (
            identity in selected
            or original is None
            or original.get('classname') != 'info_particle_system'
            or original.get('source_properties') != candidate['source_entity'].get('source_properties')
        ):
            raise ValueError('Particle source row differs from exact deferred bootstrap row')
        # Recompute the narrow policy rather than trusting a mutable ready bit.
        rebuilt = translate_particle(original, candidate['required_precache'], target_binary_sha256=target_sha)
        if rebuilt != candidate or not rebuilt['candidate_serializable']:
            raise ValueError('Particle translation differs from native admitted policy')
        realm = effect_realms.get(candidate['required_precache'])
        if realm is None or (
            properties(original).get('ClientSide') == '1' and realm.get('client_precache') is not True
        ):
            raise ValueError('Native client particle requires actual client precache callback')
        result['entities'].append(copy.deepcopy(candidate))
        selected.add(identity)
        emitted.append(identity)
    result['deferred_entities'] = [row for row in result['deferred_entities'] if row['entity'] not in selected]

    def quoted(value):
        if not isinstance(value, str) or any(c in value for c in ('\0', '\n', '\r')):
            raise ValueError('Invalid particle bootstrap text')
        return '"' + value.replace('\\', '\\\\').replace('"', '\\"') + '"'

    text = ''.join(
        '{\n' + ''.join(quoted(key) + ' ' + quoted(value) + '\n' for key, value in row['properties']) + '}\n'
        for row in result['entities']
    )
    result.update(
        entity_text=text,
        entity_text_sha256=hashlib.sha256(text.encode()).hexdigest(),
        included_entity_count=len(result['entities']),
        deferred_entity_count=len(result['deferred_entities']),
        particle_preserved=True,
        particle_entity_count=len(emitted),
        engine_ready=False,
        particle_provider_readiness=dict(path=str(Path(readiness_path).resolve()), sha256=readiness_sha),
        particle_source_bundle=dict(path=str(Path(bundle_path).resolve()), sha256=bundle_sha),
        particle_base_bootstrap=dict(path=str(Path(bootstrap_path).resolve()), sha256=bootstrap_sha),
        particle_native_contract_sha256=hashlib.sha256(
            json.dumps(S3_PARTICLE_CLIENT_CONTRACT, sort_keys=True, separators=(',', ':')).encode()
        ).hexdigest(),
    )
    isolation_path = Path(bundle['material_isolation']['path']).resolve(strict=True)
    isolation, isolation_sha = read(isolation_path)
    if isolation_sha != bundle['material_isolation']['sha256']:
        raise ValueError('Particle material isolation changed before bootstrap composition')
    files = []

    def package_file(path, size, digest):
        path = Path(path).resolve(strict=True)
        if path.stat().st_size != size or not 0 < size <= (1 << 64) - 1 or _sha256(path) != digest:
            raise ValueError('Particle package changed or exceeds bounded bootstrap package profile')
        files.append(dict(path=str(path), bytes=size, sha256=digest))

    authored = bundle['private_efct_package']
    package_file(authored['output'], authored['bytes'], authored['sha256'])
    for row in isolation['files']:
        if not re.fullmatch(r'[A-Za-z0-9_-]+\.(?:rpak|starpak)', row['path']):
            raise ValueError('Unsafe isolated particle package basename')
        package_file(isolation_path.parent / row['path'], row['bytes'], row['sha256'])
    for descriptor in bundle.get('additional_material_isolations', []):
        extra, digest = read(descriptor['path'])
        if digest != descriptor['sha256']:
            raise ValueError('Additional particle material isolation changed')
        for row in extra['files']:
            package_file(Path(descriptor['path']).parent / row['path'], row['bytes'], row['sha256'])
    providers = readiness['native']['providers']
    contract = dict(
        schema='resource-map-particle-residency-v1',
        mode='authored-private-packages',
        map=readiness['map'],
        mod_id=readiness['mod_id'],
        source_particle_bundle=result['particle_source_bundle'],
        provider_readiness=result['particle_provider_readiness'],
        material_isolation_receipt=dict(path=str(isolation_path), sha256=isolation_sha),
        files=files,
        provider_guids=sorted(row['guid'] for row in providers),
        shared_provider_receipts=bundle.get('shared_provider_receipts', []),
        additional_material_isolation_receipts=bundle.get('additional_material_isolations', []),
        runtime_residency_verified=False,
        scope='Actual authored private EFCT providers and typed-isolated material closure; native package planner '
            'must independently admit all curated bytes before publication.',
    )
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=False)
    (output / 'entities.ent').write_text(text, encoding='utf-8', newline='\n')
    (output / 'bootstrap.json').write_text(json.dumps(result, indent=2))
    (output / 'particle-residency-contract.json').write_text(json.dumps(contract, indent=2))
    return result


def assemble_sidecar(input_bsp, bootstrap_path, contract_path, output):
    """Refresh particle entities without regenerating the native map or audio."""
    bootstrap, bootstrap_sha = read(bootstrap_path)
    contract, contract_sha = read(contract_path)
    if (
        bootstrap.get('schema') != 'resource-map-world-bootstrap-entities-v1'
        or bootstrap.get('particle_source_bundle') != contract.get('source_particle_bundle')
        or bootstrap.get('particle_provider_readiness') != contract.get('provider_readiness')
    ):
        raise ValueError('Particle sidecar requires the composed bootstrap and its provider contract')
    bundle, bundle_sha = read(contract['source_particle_bundle']['path'])
    if (
        bundle_sha != contract['source_particle_bundle']['sha256']
        or bundle['source_sha256'] != bootstrap['source_sha256']
    ):
        raise ValueError('Particle sidecar source bundle changed')
    candidates = bundle['candidate_entities']
    actual = [r for r in bootstrap['entities'] if r.get('classname') == 'info_particle_system']
    if actual != candidates:
        # Bootstrap preserves its nonparticle order; particle source order is
        # immaterial, but every emitted entity must be exactly the bound row.
        if {r['entity']: r for r in actual} != {r['entity']: r for r in candidates}:
            raise ValueError('Particle bootstrap differs from its source-linked candidates')
    source = Path(input_bsp).resolve(strict=True)
    if source.is_symlink() or source.stat().st_size > 0x7FFFFFFF:
        raise ValueError('Particle stage BSP exceeds source-analysis budget')
    destination = Path(output).resolve()
    if destination.exists():
        raise ValueError('Particle output must be a fresh directory')
    fx = source.with_name(source.stem + '_fx.ent')
    data = fx.read_bytes()
    if b'\n' not in data:
        raise ValueError('Existing FX sidecar lacks its native header line')
    header, body = data.split(b'\n', 1)
    if not re.fullmatch(rb'ENTITIES02 num_models=[0-9]+', header):
        raise ValueError('Existing FX sidecar has an unsupported native header')
    if body.endswith(b'\0'):
        body = body[:-1]
    text = body.decode('utf-8')
    # Preserve all unrelated FX blocks byte-for-byte. The existing native
    # entity sidecar grammar is flat quoted key/value pairs inside braces.
    tokens = list(re.finditer(r'"(?:\\.|[^"\\])*"|[{}]|\S+', text))
    retained, cursor = [], 0
    while cursor < len(tokens):
        opening = tokens[cursor]
        if opening.group() != '{':
            raise ValueError('Unsupported token in existing FX sidecar')
        cursor += 1
        pairs = []
        while cursor < len(tokens) and tokens[cursor].group() != '}':
            if cursor + 1 >= len(tokens):
                raise ValueError('Truncated existing FX entity')
            key, value = tokens[cursor].group(), tokens[cursor + 1].group()
            if not key.startswith('"') or not value.startswith('"'):
                raise ValueError('Existing FX entity requires flat quoted properties')
            pairs.append((json.loads(key), json.loads(value)))
            cursor += 2
        if cursor == len(tokens):
            raise ValueError('Unterminated existing FX entity')
        closing = tokens[cursor]
        cursor += 1
        if dict(pairs).get('classname') not in ('info_particle_system', 'info_particle_system_clientside'):
            retained.append(text[opening.start() : closing.end()] + '\n')

    def quoted(value):
        return '"' + value.replace('\\', '\\\\').replace('"', '\\"') + '"'

    particle_text = ''.join(
        '{\n' + ''.join(quoted(k) + ' ' + quoted(v) + '\n' for k, v in row['properties']) + '}\n' for row in actual
    )
    new_fx = header + b'\n' + (''.join(retained) + particle_text).encode('utf-8') + b'\0'
    sidecar_paths = sorted(source.parent.glob(source.stem + '_*.ent'))
    if not sidecar_paths:
        raise ValueError('Particle stage has no entity sidecars')
    destination.mkdir(parents=True, exist_ok=False)
    # This stage owns only entity sidecars. Keep the existing immutable BSP
    # provider instead of retaining another complete native-world copy.
    output_bsp = source
    digest = _sha256(source)
    sidecars = []
    for path in sidecar_paths:
        suffix = path.name[len(source.stem) :]
        if path.is_symlink() or not re.fullmatch(r'_[A-Za-z0-9_]+\.ent', suffix):
            raise ValueError('Unsafe existing particle-stage sidecar')
        target = destination / ('particles' + suffix)
        if path == fx:
            target.write_bytes(new_fx)
        else:
            shutil.copyfile(path, target)
        sidecars.append(dict(suffix=suffix, path=str(target), sha256=_sha256(target)))
    native = dict(
        schema='resource-source-particle-assembly-v1',
        input=str(source),
        input_sha256=digest,
        output=str(output_bsp),
        sha256=digest,
        source_sha256=bootstrap['source_sha256'],
        bootstrap=str(Path(bootstrap_path).resolve()),
        bootstrap_sha256=bootstrap_sha,
        particle_contract=str(Path(contract_path).resolve()),
        particle_contract_sha256=contract_sha,
        particle_entities=len(actual),
        preserved_other_fx_entities=len(retained),
        sidecars=sidecars,
        geometry_collision_lighting_audio_preserved=True,
        runtime_verified=False,
    )
    stage = dict(
        schema='resource-map-workflow-stage-v1',
        stage='assemble-particles',
        source_sha256=bootstrap['source_sha256'],
        input=str(source),
        input_sha256=digest,
        native=native,
        engine_ready=False,
    )
    (destination / 'stage.json').write_text(json.dumps(stage, indent=2))
    return stage

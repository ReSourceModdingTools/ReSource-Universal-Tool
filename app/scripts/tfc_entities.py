"""Append remaining recovered entities after specialized scene extensions."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from base64 import b64encode
from hashlib import sha256
import math
from pathlib import Path
import re
import tfc_inline_brushes
import struct
from types import SimpleNamespace

from tfc_container import HEADER, ENTRY, MAX, SOURCE_FORMAT, START, TARGET_FORMAT
from universal_map_audio import AUDIO_CLASSES, trigger_collision
from entity_class_profile import CLASSES, SPAWN, is_npc
from universal_map_delivery import EXTENSIONS, STAGE
from universal_map_tf2_s3_delivery import digest
from universal_map_tf2_s3_entities import (
    CAMPAIGN_EDITORS,
    external_partition,
    text_budget,
    NPC_SPAWNS,
    _ai_point,
    _candidate,
    _partition,
)
from universal_maps import _save
from universal_pipeline import read


def volume(pairs, name, model, *, pool=None):
    groups = {}
    kept = []
    for key, value in pairs:
        match = re.fullmatch(r'\*trigger_brush_(\d+)_plane_(\d+)', key)
        if match:
            brush, index = map(int, match.groups())
            numbers = tuple(map(float, value.split()))
            group = groups.setdefault(brush, {})
            if index in group or len(numbers) != 4 or not all(map(math.isfinite, numbers)):
                raise ValueError('Malformed or duplicate recovered trigger plane')
            group[index] = SimpleNamespace(normal=numbers[:3], distance=numbers[3])
        elif key.startswith('*trigger_brush_') or key.startswith('*coll') or key == 'model':
            raise ValueError('Conflicting recovered trigger geometry')
        elif key not in ('*trigger_bounds_mins', '*trigger_bounds_maxs'):
            kept.append((key, value))
    surface = b'TOOLS\\TOOLSOUT_OF_BOUNDS' if name == 'trigger_out_of_bounds' else b'TOOLS\\TOOLSTRIGGER'
    blob, info = trigger_collision(groups, surface=surface, pool=pool)
    encoded = b64encode(blob).decode('ascii')
    if len(encoded) > text_budget():
        raise ValueError('Trigger collision exceeds the available memory')
    kept.append(('model', '*' + str(model)))
    kept.extend(('*coll' + str(i // 160), encoded[i : i + 160]) for i in range(0, len(encoded), 160))
    return kept, struct.pack('<6f40x', *info['minimum'], *info['maximum'])


def partition_header(raw):
    """Split an .ent file into its header line and body by the engine's own rule.

    The engine finds a newline in the first 255 bytes, then scans
    'ENTITIES%d num_models=%d\\n': version 1 has no model count, version 2 and
    above need a count of 0 or more. scanf's %d skips whitespace and takes a sign.
    """
    line, sep, rest = raw[:255].partition(b'\n')
    match = re.match(rb'ENTITIES\s*([+-]?\d+)(?:\s*num_models=\s*([+-]?\d+))?', line) if sep else None
    if match:
        version, count = int(match[1]), match[2]
        if version == 1 if count is None else version >= 2 and int(count) >= 0:
            return line, raw[len(line) + 1 :]
    raise ValueError('Invalid entity partition header')


def body(pairs):
    for k, v in pairs:
        if not k or any(len(s.encode()) > 2047 or re.search(r'[\0"\r\n]', s) for s in (k, v)):
            raise ValueError('Unrepresentable S3 entity token')
    return ('{\n' + ''.join(f'"{k}" "{v}"\n' for k, v in pairs) + '}\n').encode()


def cable_bindings(rows, materials):
    """Bind straight rope pairs with explicit TF|2 zipline gameplay fields.

    Use the endpoint/link and rest point layout of modules/ReBuild/map_zipline.cpp.
    Never turn a decorative rope, shared endpoint or chain into a zipline.
    """
    from collections import defaultdict, Counter

    targets = defaultdict(list)
    links = Counter()
    fields = {}
    mapped = {}
    for row in rows:
        values = dict(row['target_properties'])
        fields[row['entity']] = values
        if values.get('targetname'):
            targets[values['targetname']].append(row)
        if values.get('NextKey'):
            links[values['NextKey']] += 1
    for start in rows:
        if start['classname'] != 'move_rope':
            continue
        a = fields[start['entity']]
        target = a.get('NextKey')
        if (
            not target
            or links[target] != 1
            or len(targets[target]) != 1
            or 'ZiplineSpeedScale' not in a
            or a.get('RopeMaterial') not in materials
        ):
            continue
        end = targets[target][0]
        b = fields[end['entity']]
        if end['classname'] != 'keyframe_rope' or b.get('NextKey'):
            continue
        if any(k.startswith(CLASSES['zipline_rest_point_key_prefix']) for k in a):
            continue
        if any(
            {req['kind'] for req in row['requirements']}
            - {
                'kv_consumer_unproven',
                'native_factory_unproven',
                'source_rope_zipline_contract',
                'rope_material_binding',
                'gamemode_behavior',
            }
            for row in (start, end)
        ):
            continue
        if not a.get('origin') or not b.get('origin'):
            continue
        if any(
            len(v.split()) != 3 or not all(math.isfinite(float(x)) and abs(float(x)) <= 1e6 for x in v.split())
            for v in (a['origin'], b['origin'])
        ):
            raise ValueError('Invalid zipline origin')

        def guid(row):
            return (
                fields[row['entity']].get('link_guid')
                or sha256(f"resource-zipline-v1:{row['entity']}".encode()).hexdigest()[:16]
            )

        if a.get('link_to_guid_0', guid(end)) != guid(end):
            continue
        # Defaults match ZiplineDraft for absent fields. Existing authored
        # endpoint metadata, outputs and gameplay overrides stay intact.
        first = dict(
            classname='zipline',
            link_guid=guid(start),
            link_to_guid_0=guid(end),
            Material=materials[a['RopeMaterial']],
            Width=a.get('Width', '2'),
            ZiplineLengthScale=a.get('ZiplineLengthScale', '1'),
            ZiplineAutoDetachDistance=a.get('ZiplineAutoDetachDistance', '75'),
            ZiplineVertical=a.get('ZiplineVertical', '0'),
            ZiplinePreserveVelocity=a.get('ZiplinePreserveVelocity', '0'),
            ZiplineDropToBottom=a.get('ZiplineDropToBottom', '1'),
            ZiplinePushOffInDirectionX=a.get('ZiplinePushOffInDirectionX', '0'),
            _zipline_rest_point_0=a['origin'],
            _zipline_rest_point_1=b['origin'],
        )
        second = dict(
            classname='zipline_end',
            link_guid=guid(end),
            ZiplineAutoDetachDistance=b.get('ZiplineAutoDetachDistance', first['ZiplineAutoDetachDistance']),
        )
        mapped[start['entity']] = first
        mapped[end['entity']] = second
    return mapped


def _spawn_exposure(rows, spec):
    """Values the source map gives its exposure controller when it spawns, and the inputs left to runtime.

    An output value is 'target,input,parameter,delay,times', or the same fields split by ESC.
    """
    inputs = {name.lower(): key for key, name in spec['inputs'].items()}
    others = {name.lower() for name in spec['runtime_inputs']}
    controller = spec['controller'].lower()
    names = {controller}
    for row in rows:
        if row['classname'].lower() == controller:
            names.update(v.lower() for k, v in row.get('source_properties', ()) if k.lower() == 'targetname')
    found, runtime = [], []
    for row in rows:
        for event, text in row.get('source_properties', ()):
            fields = [f.strip() for f in text.split('\x1b' if '\x1b' in text else ',')]
            if len(fields) < 2 or fields[0].lower() not in names:
                continue
            action = fields[1].lower()
            if action not in inputs and action not in others:
                continue
            try:
                value = float(fields[2])
                delay = float(fields[3] or 0) if len(fields) > 3 else 0.0
            except (IndexError, ValueError):
                value = delay = math.nan
            if (
                action in inputs
                and event.lower() == spec['spawn_event'].lower()
                and math.isfinite(value)
                and math.isfinite(delay)
            ):
                found.append((delay, inputs[action], fields[2]))
            else:
                runtime.append(dict(entity=row.get('entity'), event=event, output=text))
    # The last input to arrive is the one that stays.
    return {key: value for _, key, value in sorted(found, key=lambda item: item[0])}, runtime


def source_exposure(rows, partitions):
    """Return the env_exposure entity that gives S3 the source map's exposure, and a report.

    Per key: a converted env_exposure wins, then the value the source map sets on spawn, then the
    source engine default. A key is written only where S3 would otherwise use another value. The
    defaults of both engines and the source inputs are in formats/profiles/formats (map_exposure).
    """
    source, target = SOURCE_FORMAT['map_exposure'], TARGET_FORMAT['map_exposure']
    name = target['classname']
    stated = set()
    for payload in partitions.values():
        if name.encode() in bytes(payload).lower():
            from tfc_environment_entities import parse_entities

            for pairs in parse_entities(bytes(payload)):
                if dict(pairs)['classname'].lower() == name:
                    stated.update(k.lower() for k, _ in pairs)
    authored, runtime = _spawn_exposure(rows, source)
    values = {}
    for key, default in target['defaults'].items():
        value = authored.get(key, source['defaults'].get(key))
        if key not in stated and value is not None and float(value) != default:
            values[key] = value if isinstance(value, str) else f'{value:g}'
    report = dict(written=values, authored=authored, runtime_inputs=runtime)
    return body([('classname', name), *values.items()]) if values else b'', report


def assemble(root, profile):
    from concurrent.futures import ProcessPoolExecutor
    from contextlib import nullcontext
    import os
    from universal_resources import pool_workers, cpu_budget

    # Workers start lazily only when an oversized trigger needs subdivision.
    workers = pool_workers(cpu_budget(), 4096, worker_mib=128)
    if os.name == 'nt':
        workers = min(workers, 61)  # Windows ProcessPoolExecutor wait limit
    with ProcessPoolExecutor(workers) if workers > 1 else nullcontext() as pool:
        return _assemble(root, profile, pool)


def _assemble(root, profile, pool):
    from tfc_gameplay import _encounter_keys

    folder = root / 'assemble-entities'
    folder.mkdir()
    bootstrap = read(profile['bootstrap_receipt'])
    env = read(root / 'convert-environment/conversion.json')
    native = read(profile['collision_stage'])['native']
    for action, key in EXTENSIONS.items():
        if profile.get(key):
            stage = read(profile[key])
            if (
                stage['source_sha256'] != profile['source_sha256']
                or stage['stage'] != action
                or stage['input_sha256'] != native['sha256']
            ):
                raise ValueError('Broken scene chain before entity assembly at ' + key)
            native = stage['native']
    source = Path(native['output'])
    if source.stat().st_size > MAX or digest(source) != native['sha256']:
        raise ValueError('Scene BSP changed before entity assembly')
    scene = tfc_inline_brushes.source_scene(root, profile['source_sha256'], bootstrap['deferred_entities'])
    with source.open('rb') as stream:
        header = stream.read(START)
        # The loader checks the magic and the version range only; it never reads the map revision, and the 4th
        # header field is the highest lump id in use (a lump above it is empty).
        magic, version, _, last_lump = HEADER.unpack_from(header) if len(header) == START else (b'', 0, 0, 0)
        accepted = TARGET_FORMAT['header']['accepted_versions']
        if magic != TARGET_FORMAT['magic'].encode() or version not in accepted:
            raise ValueError('Expected an S3 rBSP scene, version %d to %d' % (min(accepted), max(accepted)))

        def lump(slot):
            if slot > last_lump:
                return bytearray()
            off, size, _, four = ENTRY.unpack_from(header, 16 + slot * 16)
            if four or off < START or off + size > source.stat().st_size or size > text_budget():
                raise ValueError('Invalid scene entity or model descriptor')
            stream.seek(off)
            return bytearray(stream.read(size))

        main, models, descriptor = map(lump, (0, 14, 24))
        masks = lump(16) if scene else None
    if not models or len(models) % 64 or not main.endswith(b'\0') or not descriptor.endswith(b'\0'):
        raise ValueError('Malformed scene model table or entity terminator')
    brushes, nodes = (
        tfc_inline_brushes.bind(scene, bootstrap['deferred_entities'], models, header, masks) if scene else ({}, b'')
    )
    del scene
    parts = descriptor[:-1].decode('ascii').split()
    if parts[:1] != ['01*'] or not all(map(external_partition, parts[1:])):
        raise ValueError('Invalid scene partitions')
    data = {'main': main[:-1]}
    headers = {}
    for row in native['sidecars']:
        key = row['suffix'][1:-4]
        if key not in parts[1:] or key in data or row['suffix'] != '_' + key + '.ent':
            raise ValueError('Duplicate or unexpected scene sidecar')
        path = Path(row['path'])
        if path.stat().st_size > text_budget() or digest(path) != row['sha256']:
            raise ValueError('Changed entity partition')
        raw = path.read_bytes()
        line, rest = partition_header(raw)
        if not rest.endswith(b'\0'):
            raise ValueError('Entity partition has no terminator')
        headers[key] = line
        data[key] = bytearray(rest[:-1])
    if len(parts) != len(data) or not headers:
        raise ValueError('Missing scene sidecar')
    prefix = next(iter(headers.values()))  # Used by partitions added below.
    pending = list(env['deferred_entities'])
    emitted = []
    runtime_models = set()
    owned = set(AUDIO_CLASSES) | set(CLASSES['stage_owned_classes'])
    cables = profile.get('cable_materials', {})
    links = cable_bindings(bootstrap['deferred_entities'], cables)
    for row in bootstrap['deferred_entities']:
        name = row['classname']
        identity = dict(entity=row['entity'], classname=name)
        if name in owned:
            continue
        if name == CLASSES['particle_system_class'] and profile.get('particles_stage'):
            continue
        pairs = [(k, v) for k, v in row['target_properties'] if not k.startswith('_resource_')]
        reasons = {r['kind'] for r in row['requirements']} - {'kv_consumer_unproven'}
        trigger = name.startswith(CLASSES['trigger_prefix']) and any(k.startswith('*trigger_brush_') for k, v in pairs)
        if trigger:
            reasons.discard('source_inline_trigger_geometry')
        if row['entity'] in links:
            mapped = links[row['entity']]
            name = mapped['classname']
            pairs = list(mapped.items()) + [
                (k, v) for k, v in pairs if k not in mapped and k not in ('NextKey', 'RopeMaterial')
            ]
            reasons.difference_update(
                {'source_rope_zipline_contract', 'rope_material_binding', 'native_factory_unproven'}
            )
            identity['target_classname'] = name
        elif not row['native_factory_registered']:
            reasons.add('native_factory_unproven')
        if name in ('keyframe_rope', 'move_rope') and dict(pairs).get('RopeMaterial') in cables:
            pairs = [(k, cables[v] if k == 'RopeMaterial' else v) for k, v in pairs]
            reasons.discard('rope_material_binding')
        # Reuse the direct converter's ordered pairs and marker model policy.
        # The bootstrap deliberately contains even the rows rejected there.
        editor = dict(pairs).get('editorclass')
        ai_entity = _ai_point(name) or name in NPC_SPAWNS or CAMPAIGN_EDITORS.get(editor) == name
        if ai_entity and not trigger:
            kept, omitted, problems = _candidate(row, 0)
            if any(k == 'model' for k, v in omitted):
                reasons.discard('unresolved_model_semantics')
            # Script consumers are still pending, as for other scene entities.
            # Do not silently drop repeated outputs, spawn filters or link IDs.
            blocking = set(problems) - {'script_binding'}
            if blocking:
                pending.append(dict(**identity, reasons=sorted(reasons | blocking)))
                continue
            pairs = kept
        if name.startswith(tuple(CLASSES['runtime_path_prefixes'])) or name in CLASSES['runtime_path_classes']:
            reasons.add('runtime_path_unverified')
        if is_npc(name):
            reasons.add('npc_behavior_unverified')
        if name.startswith(SPAWN['native_spawn_prefix']):
            reasons.add('spawn_behavior_unverified')
        if name == 'func_brush' and row['entity'] in brushes:
            identity.update(brushes[row['entity']])
            if 'target_model' in identity:
                pairs = [(k, identity['target_model'] if k.lower() == 'model' else v) for k, v in pairs]
                reasons.discard('brush_submodel_compilation')
                reasons.add('runtime_path_unverified')
        if reasons:
            pending.append(dict(**identity, reasons=sorted(reasons)))
        if reasons & {
            'brush_submodel_compilation',
            'duplicate_model_semantics_unproven',
            'unresolved_model_semantics',
            'source_inline_trigger_geometry',
            'effect_asset_and_level_precache',
            'native_factory_unproven',
        }:
            continue
        if ai_entity:
            # Use identical sibling unlink, squad and repeating-wave defaults
            # for recipe assembly and the direct gameplay conversion.
            pairs = [[key, value] for key, value in pairs]
            _encounter_keys(pairs, dict(pairs))
        if trigger:
            pairs, record = volume(pairs, name, len(models) // 64, pool=pool)
            models.extend(record)
        part = _partition(name)
        if ai_entity or name == 'func_brush':
            source_part = dict(row['source_properties']).get('_resource_import_partition')
            if external_partition(source_part):
                part = source_part
        if part == 'main' and (trigger or name in ('keyframe_rope', 'move_rope') or 'door' in name):
            part = 'script'
        for key, value in pairs:
            if key == 'model' and value and not value.startswith('*'):
                runtime_models.add(value)
                if part == 'main':
                    part = 'script'
        if part not in data:
            parts.append(part)
            data[part] = bytearray()
        data[part].extend(body(pairs))
        if len(data[part]) > text_budget():
            raise ValueError('Entity partition exceeds the available memory')
        emitted.append(dict(**identity, partition=part))
    exposure, exposure_report = source_exposure(bootstrap['deferred_entities'], data)
    if exposure:
        data['main'].extend(exposure)
        if len(data['main']) > text_budget():
            raise ValueError('Entity partition exceeds the available memory')
    _save(folder / 'coverage.json', dict(emitted=emitted, pending=pending, exposure=exposure_report))
    # Inline BVH nodes are inserted in the copy, with absolute sprp relocation.
    output = folder / 'entities.bsp'
    with source.open('rb') as src, output.open('xb') as dst:
        tfc_inline_brushes.copy_scene(src, dst, header, nodes)
        replacements = [(0, data.pop('main') + b'\0'), (14, models), (24, ' '.join(parts).encode() + b'\0')]
        if nodes:
            replacements.append((16, masks))
        for slot, payload in replacements:
            _, size, version, four = ENTRY.unpack_from(header, 16 + slot * 16)
            if len(payload) == size:
                continue
            dst.seek(0, 2)
            dst.write(bytes(-dst.tell() % 4))
            off = dst.tell()
            if off + len(payload) > MAX:
                raise ValueError('Entity assembly exceeds BSP size budget')
            dst.write(payload)
            dst.write(bytes(-dst.tell() % 4))
            dst.seek(16 + slot * 16)
            dst.write(ENTRY.pack(off, len(payload), version, four))
    sidecars = []
    for part, content in data.items():
        suffix = '_' + part + '.ent'
        file = folder / ('entities' + suffix)
        raw = headers.get(part, prefix) + b'\n' + content + b'\0'
        file.write_bytes(raw)
        sidecars.append(dict(suffix=suffix, path=str(file), sha256=sha256(raw).hexdigest()))
    report = dict(
        schema='resource-source-entity-assembly-v1',
        output=str(output),
        sha256=digest(output),
        sidecars=sidecars,
        runtime_models=sorted(runtime_models),
    )
    _save(
        folder / 'stage.json',
        dict(
            schema=STAGE,
            stage='assemble-entities',
            native=report,
            source_sha256=profile['source_sha256'],
            input=str(source),
            input_sha256=native['sha256'],
            engine_ready=False,
        ),
    )
    profile['entity_stage'] = str(folder / 'stage.json')

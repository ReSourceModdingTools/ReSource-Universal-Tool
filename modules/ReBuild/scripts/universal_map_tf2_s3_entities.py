"""Convert inspect-entities inventories into S3 entity lump payloads and companions.

Optional rules JSON has "evidence" (source reference), "classes" (source to
native classname), "keys" (source classname to old/new key dictionary), and
"gamemodes" (full gamemode_* keys to target gamemode_* keys), and "aisettings"
(source settings names to installed target settings names). Renamed keys
must occur in the supplied target entity schema. Rules express port policy,
never proof of playlist equivalence. No automatic Titan to human substitution.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from map_naming import is_map_name
import copy
import hashlib
import json
import math
import re
from collections import Counter

from tfc_container import TARGET_MODELS
from entity_class_profile import CLASSES, SPAWN, NPC_PREFIX, SPAWNER, npc_profiles, partition_of
from universal_map_entities import build_entity_bindings


def external_partition(part):
    """The BSP descriptor names the files. Main is the internal lump."""
    return isinstance(part, str) and part != 'main' and bool(re.fullmatch('[a-z0-9_]+', part))


HUMANS = frozenset(SPAWN['human'])
START = SPAWN['start']
# modules/ReBuild/map_source_scene_assembly.cpp admits only this subset without particle proof.
SCENE = frozenset(CLASSES['scene_bootstrap'])
MODE = re.compile(r'gamemode_[a-z0-9_]+')


def text_budget():
    # Entity text is held whole in memory: the real bound is available RAM.
    from universal_project import _ram_bytes

    return _ram_bytes()


def register(sub):
    p = sub.add_parser(
        'convert-tf2-s3-entities', help='Convert recovered TF|2 entities to S3 partitions', description=__doc__
    )
    for key in ('entity-inventory', 'model-bindings', 'native-class-facts', 'map', 'out'):
        p.add_argument('--' + key, required=True)
    p.add_argument(
        '--minimal-bootstrap', action='store_true', help='Defer environment and team spawns to their receipt stages'
    )
    p.add_argument('--entity-schema', help='Target entity declarations for KV evidence')
    p.add_argument('--audio-bank', help='S3 Miles v40 bank for event matching')
    p.add_argument('--particle-bundle', help='Converted source particle asset receipt')
    p.add_argument('--effect-package', help='Decoded S3 effects RPAK for exact EFCT v2 lookup')
    p.add_argument('--gameplay-assets', help='Source to resident effects, sounds and materials by name')
    p.add_argument('--campaign-script', help='Local TF|2 campaign VScript for named encounter sequences')
    p.add_argument('--base-models', help='S3 model lump before inline trigger allocation')
    p.add_argument('--rules', help='Explicit class, key and gamemode mappings')


# Server registrations are checked separately against the selected binary.
# A class being serializable does not imply the map supplies its graph or scripts.
AI_POINTS = frozenset(CLASSES['ai_points'])
NPC_SPAWNS = frozenset(SPAWN['npc'])
OUTPUT_KEY = re.compile(r'On[A-Za-z0-9_]{1,126}')

# TF|2 ai/_ai_spawn, sp/_combat_path, _trigger_functions_sp, _friendly_follower,
# _sp_dropship and _ai_marvin_jobs use editorclass to select callbacks. Already
# compiled sidecars normally contain the native class and must stay unchanged.
CAMPAIGN_EDITORS = dict(CLASSES['campaign_editors'])

# Explicit TF|2 scripts/aisettings BaseClass and #base chains, plus the
# CreateNPC + SetSpawnOption_AISettings pairs from ai/_ai_spawn. Never infer a
# base class by trimming a suffix. npc_drone_worker is already an S3 factory.
NPC_PROFILES = npc_profiles()


def _campaign_pairs(pairs, registered=None, class_rules=None, settings_rules=None):
    """Keep ordered I/O and link KVs while resolving an editor or child factory."""
    out = [[k, v] for k, v in pairs]
    fields = dict(out)
    cls = fields['classname']
    child = cls == SPAWNER
    key = 'spawnclass' if child else 'classname'
    source = fields.get(key, '')
    native = CAMPAIGN_EDITORS.get(source) or NPC_PROFILES.get(source)
    if child and not source.startswith(NPC_PREFIX):
        return out
    settings_rules = settings_rules or {}

    def assign(field, value):
        for pair in out:
            if pair[0] == field:
                pair[1] = value
                return
        out.append([field, value])

    if (
        native
        and source not in (class_rules or {})
        and (registered is None or (native in registered and source not in registered))
    ):
        if fields.get('editorclass') not in (None, '', source) and source in CAMPAIGN_EDITORS:
            # Conflicting callback identities must not overwrite each other.
            return out
        assign(key, native)
        if not fields.get('editorclass'):
            assign('editorclass', source)
        if source in NPC_PROFILES and not fields.get('leveled_aisettings'):
            assign('leveled_aisettings', settings_rules.get(source, source))
    if source.startswith(NPC_PREFIX):
        for field in ('leveled_aisettings', 'aisettings'):
            value = fields.get(field)
            if value in settings_rules:
                assign(field, settings_rules[value])
    return out


def _ai_point(name):
    return name in AI_POINTS or name.startswith(tuple(CLASSES['ai_point_prefixes']))


def _entity_text_ok(key, value, limit):
    # Source uses ESC instead of comma when an input parameter contains commas.
    # Preserve the original delimiter and every ordered occurrence (map_entity_io.hpp).
    if not key or (limit is not None and (len(key.encode()) > limit or len(value.encode()) > limit)):
        return False
    if re.search(r'[\x00-\x1f"]', key):
        return False
    if not OUTPUT_KEY.fullmatch(key):
        return not re.search(r'[\x00-\x1f"]', value)
    fields = value.split('\x1b' if '\x1b' in value else ',')
    return not any(len(field.encode()) > 255 or re.search(r'[\x00-\x1f"\\]', field) for field in fields) and (
        len(fields) < 2 or fields[1].lower() != 'callscriptfunction'
    )


def _partition(name):
    # Match partition() and emit_entities() in modules/ReBuild/map_bsp_container.cpp (profile partitions).
    return partition_of(name.lower(), _ai_point)


def _rules(rules, facts, schema):
    if not isinstance(rules, dict) or rules.keys() - {'classes', 'keys', 'gamemodes', 'aisettings', 'evidence'}:
        raise ValueError('Invalid TF|2 entity rule sections')
    if rules and (not isinstance(rules.get('evidence'), str) or not rules['evidence'].strip()):
        raise ValueError('Entity mappings need an evidence reference')
    classes, keys, modes = (rules.get(k, {}) for k in ('classes', 'keys', 'gamemodes'))
    settings = rules.get('aisettings', {})
    if not all(isinstance(d, dict) for d in (classes, keys, modes, settings)):
        raise ValueError('Expected dictionaries for entity rules')
    for pair in settings.items():
        if not all(isinstance(v, str) and re.fullmatch(r'[A-Za-z0-9_]{1,255}', v) for v in pair):
            raise ValueError('Expected AI settings names without paths or extensions')
    native = {f['classname'] for f in facts['facts'] if f['native_class']}
    for old, new in classes.items():
        if not old or not isinstance(new, str) or new not in native or 'worldspawn' in (old, new):
            raise ValueError('Invalid or unregistered target class for ' + old)
    for old, new in modes.items():
        if not isinstance(new, str) or not MODE.fullmatch(old) or not MODE.fullmatch(new):
            raise ValueError('Use full gamemode_* names for selection rules')
    for name, mapping in keys.items():
        if not isinstance(mapping, dict):
            raise ValueError('Expected class-specific key dictionary')
        for old, new in mapping.items():
            for key in (old, new):
                if (
                    not isinstance(key, str)
                    or not key
                    or key.startswith(('_resource_', '*', 'gamemode_'))
                    or key.lower()
                    in (
                        'classname',
                        'model',
                        'origin',
                        'angles',
                        'vscripts',
                        'thinkfunction',
                        'script_name',
                        'effect_name',
                    )
                ):
                    raise ValueError('Invalid or reserved entity key mapping')
    declarations = schema.get('classes', {}) if schema.get('schema') == 'resource-entity-schema-facts-v1' else schema
    return classes, keys, modes, declarations


def _remap(row, policy):
    classes, keys, modes, declarations = policy
    source = row['classname']
    target = classes.get(source, source)
    declared = declarations.get(target, {}).get('keys', [])
    pairs, indexes, changed_modes = [], {}, set()
    counts = Counter(k for k, _ in row['source_properties'] if MODE.fullmatch(k))
    ambiguous = {modes.get(k, k) for k, count in counts.items() if count > 1}
    for key, value in row['source_properties']:
        new = key
        if key == 'classname':
            value = target
        elif MODE.fullmatch(key):
            new = modes.get(key, key)
        elif source == 'ambient_generic' and target == source and key in ('sound', 'ssoundName'):
            # modules/ReAudition/map_audio_entities.cpp accepts these aliases; universal_map_audio.prepare reads soundName.
            new = 'soundName'
        else:
            new = keys.get(source, {}).get(key, key)
        # Apply the same explicit class rules to the child of a spawner.
        # spawnclass has other meanings on non-spawner entities.
        if target == SPAWNER and new == 'spawnclass':
            value = classes.get(value, value)
        audio_alias = source == target == 'ambient_generic' and key in ('sound', 'ssoundName')
        if new != key and not audio_alias and new not in declared:
            raise ValueError(f'Undeclared target key {target}.{new}')
        if MODE.fullmatch(key):
            if new not in ambiguous and new in indexes and (key != new or new in changed_modes):
                # Explicit many-to-one policy selects the union of binary source flags.
                previous = pairs[indexes[new]]
                if value in ('0', '1') and previous[1] in ('0', '1'):
                    previous[1] = max(previous[1], value)
                    continue
                ambiguous.add(new)
            if key != new:
                changed_modes.add(new)
        indexes[new] = len(pairs)
        pairs.append([new, value])
    return pairs


def _candidate(row, brushes, base_count=1):
    name = row['classname']
    human = name in HUMANS
    native_spawn = (
        name.startswith(SPAWN['native_spawn_prefix']) and row['native_class'] in SPAWN['native_spawn_classes']
    )
    native_spawn = native_spawn or (name in NPC_SPAWNS and row['native_class'] in SPAWN['npc_spawn_native_classes'])
    spawn = human or name == START or native_spawn
    marker = (
        spawn
        or name == CLASSES['particle_system_class']
        or (not row['model_bindings'] and name in CLASSES['marker_classes'])
    )
    inline = any(k.startswith('*trigger_brush_') for k, v in row['target_properties'])
    problems, kept, omitted, seen = [], [], [], set()
    # A server factory inventory does not enumerate client-only sidecar consumers.
    client = [name, dict(row['source_properties']).get('_resource_import_partition')] in CLASSES['client_only']
    if not client and (not row['native_factory_registered'] or not row['native_class']):
        problems.append('native_factory_unproven')
    if human and row['native_class'] != SPAWN['human_native_class']:
        problems.append('human_spawn_factory_mismatch')
    if name.startswith(tuple(SPAWN['spawn_prefixes'])) and not spawn:
        problems.append('unsupported_spawn_type')
    if (
        name in CLASSES['specialized_compilation']
        or (name.startswith(CLASSES['trigger_prefix']) and not inline)
        or (brushes and name != 'worldspawn' and not inline)
    ):
        problems.append('requires_specialized_compilation')
    for req in row['requirements']:
        kind = req['kind']
        if client and kind == 'native_factory_unproven':
            continue
        if kind in ('kv_consumer_unproven', 'gamemode_behavior'):
            continue
        if kind in ('source_rope_zipline_contract', 'rope_material_binding', 'effect_asset_and_level_precache'):
            continue
        if kind == 'script_binding' and req.get('key') == 'script_name':
            continue
        if kind == 'source_inline_trigger_geometry' and inline:
            continue
        if (
            kind == 'brush_submodel_compilation'
            and re.fullmatch(r'\*[1-9]\d{0,3}', req['value'])
            and int(req['value'][1:]) < base_count
        ):
            continue
        if marker and kind == 'unresolved_model_semantics' and not req['value'].startswith('*'):
            continue
        problems.append(kind)
    for key, value in row['target_properties']:
        # Point definitions follow universal_map_spawns.restore and build_world_bootstrap_entities.
        if (
            key.startswith('_resource_')
            or (marker and key == 'model')
            or (spawn and not native_spawn and key == 'editorclass')
        ):
            omitted.append([key, value])
            continue
        if (
            spawn
            and not native_spawn
            and key
            not in {
                'classname',
                'origin',
                'angles',
                'targetname',
                'spawnflags',
                'teamnumber',
                'TeamNum',
                'teamnum',
                'scale',
            }
            and not (MODE.fullmatch(key) or re.fullmatch(r'phase_[1-9]', key))
        ):
            omitted.append([key, value])
            continue
        if key in seen and not OUTPUT_KEY.fullmatch(key):
            problems.append('duplicate_key')
        seen.add(key)
        if not _entity_text_ok(key, value, 2047):
            problems.append('unsupported_entity_text')
        if key in ('origin', 'angles'):
            try:
                vector = [float(x) for x in value.split()]
                if len(vector) != 3 or not all(math.isfinite(x) and abs(x) <= 2**24 for x in vector):
                    raise ValueError
            except ValueError:
                problems.append('invalid_transform')
        if spawn and key in ('teamnumber', 'TeamNum', 'teamnum') and not re.fullmatch('[0-9]{1,2}', value):
            problems.append('invalid_team')
        if spawn and key.startswith('gamemode_') and (not MODE.fullmatch(key) or value not in ('0', '1')):
            problems.append('invalid_gamemode_flag')
        kept.append([key, value])
    if spawn and 'origin' not in seen:
        problems.append('missing_spawn_origin')
    return kept, omitted, sorted(set(problems))


def convert(
    inventory,
    models,
    facts,
    map_name,
    schema=None,
    rules=None,
    *,
    base_models=None,
    assets=None,
    particle_bundle=None,
    effect_package=None,
    audio_bank=None,
    minimal=False,
    campaign_script=None,
):
    """Return filename -> bytes and a JSON-compatible conversion report without writing."""
    if not is_map_name(map_name):
        raise ValueError('Invalid mp_ map stem')
    schema = {} if schema is None else schema
    rules = {} if rules is None else rules
    # Validate original identities/provenance before applying any caller policy.
    original = build_entity_bindings(inventory, models, facts)
    policy = _rules(rules, facts, schema)
    registered = {fact['classname'] for fact in facts['facts'] if fact['native_class']}
    mapped = copy.deepcopy(inventory)
    mapped_bytes = 0
    for item, source in zip(mapped['entities'], original['entities']):
        item['properties'] = _campaign_pairs(_remap(source, policy), registered, policy[0], rules.get('aisettings'))
        if source['classname'] in ('prop_door_rotating', 'prop_dynamic_door') and source['classname'] not in policy[0]:
            for pair in item['properties']:
                if pair[0] == 'classname':
                    pair[1] = 'prop_door'
        mapped_bytes += sum(len(k) + len(v) for k, v in item['properties'])
        if mapped_bytes > text_budget():
            raise ValueError('Mapped entity metadata exceeds available RAM')
    bound = build_entity_bindings(mapped, models, facts, schema)
    rows = bound['entities']
    if not rows or rows[0]['classname'] != 'worldspawn' or sum(r['classname'] == 'worldspawn' for r in rows) != 1:
        raise ValueError('Expected exactly 1 leading worldspawn')
    from tfc_gameplay import compile_rows, particle_names

    table = bytearray(bytes(TARGET_MODELS['stride']) if base_models is None else base_models)
    if not table or len(table) % TARGET_MODELS['stride']:
        raise ValueError('Invalid S3 base model context')
    base_count = len(table) // TARGET_MODELS['stride']
    assets = assets or {}
    effects = dict(assets.get('effects', {}))
    if particle_bundle is not None:
        effects.update(particle_names(particle_bundle, original['source_sha256']))
    gameplay = []
    selected, deferred, unsupported, emitted = [], [], [], []
    scene = bytearray()
    teams = Counter()
    total = 0
    for item, source, row in zip(inventory['entities'], original['entities'], rows):
        name = row['classname']
        if name == SPAWNER:
            for key, child in row['target_properties']:
                if key == 'spawnclass' and child.startswith(NPC_PREFIX) and child not in registered:
                    row['requirements'].append(dict(kind='spawnclass_factory_unproven', value=child))
        kept, omitted, reasons = _candidate(row, item.get('brushes', 0), base_count)
        identity = dict(entity=row['entity'], source_classname=source['classname'], classname=name)
        if row['source_properties'] != source['source_properties']:
            row['original_tf2_properties'] = source['source_properties']
        if reasons:
            unsupported.append(dict(**identity, reasons=reasons, source_properties=source['source_properties']))
            deferred.append(row)
            continue
        if 'original_tf2_properties' in row:
            identity['original_tf2_properties'] = row['original_tf2_properties']
        part = dict(row['source_properties']).get('_resource_import_partition')
        if not external_partition(part):
            part = _partition(name)
        if name in HUMANS and not rules.get('gamemodes') and SPAWN['default_gamemode_key'] not in dict(kept):
            kept.append([SPAWN['default_gamemode_key'], '1'])
        body = ('{\n' + ''.join(f'"{k}" "{v}"\n' for k, v in kept) + '}\n').encode()
        total += len(body)
        if total > text_budget():
            raise ValueError('Converted entity text exceeds available RAM')
        gameplay.append((part, copy.deepcopy(kept)))
        emitted.append(
            dict(
                **identity,
                partition=part,
                requirements=row['requirements'],
                omitted_properties=omitted,
                model_bindings=row['model_bindings'],
            )
        )
        if name in HUMANS:
            values = dict(kept)
            teams[values.get('TeamNum', values.get('teamnum', values.get('teamnumber', '0')))] += 1
        if name in SCENE and row['native_factory_registered'] and (not minimal or name in CLASSES['minimal_bootstrap']):
            scene.extend(body)
            selected.append(
                dict(
                    entity=row['entity'],
                    classname=name,
                    properties=kept,
                    deferred_properties=omitted,
                    source_entity=row,
                )
            )
        else:
            deferred.append(row)
    files = {}
    gameplay_report = None
    has_world = any(r['classname'] == 'worldspawn' for r in selected)
    has_start = any(r['classname'] == START for r in selected)
    if has_world:
        result = compile_rows(
            map_name,
            gameplay,
            table,
            {},
            original['source_sha256'],
            effects=effects,
            sounds=assets.get('sounds'),
            materials=assets.get('materials'),
            add_survival=not bool(rules.get('gamemodes')),
            effect_package=effect_package,
            audio_bank=audio_bank,
            campaign_script=campaign_script,
        )
        gameplay_report = result.report
        files['entities.lump'] = result.writes[0].data
        files['entity_partitions.lump'] = result.writes[24].data
        files.update({k.removeprefix('maps/'): v for k, v in result.files.items()})
        if base_models is not None:
            files['models.lump'] = result.writes[14].data
        elif len(table) > 64:
            files['models.append'] = bytes(table[64:])
    if has_world and (has_start or teams):
        files['entities.ent'] = bytes(scene)
        bootstrap = dict(
            schema='resource-map-world-bootstrap-entities-v1',
            source_sha256=bound['source_sha256'],
            target_binary_sha256=bound['target_binary_sha256'],
            entities=selected,
            deferred_entities=deferred,
            entity_text=scene.decode(),
            entity_text_sha256=hashlib.sha256(scene).hexdigest(),
            source_entity_count=len(rows),
            included_entity_count=len(selected),
            deferred_entity_count=len(deferred),
            synthesized_entities=0,
            engine_ready=False,
            gamemode_parity=False,
        )
        files['bootstrap.json'] = json.dumps(bootstrap, separators=(',', ':')).encode()
    report = dict(
        schema='resource-map-tf2-s3-entities-v1',
        map=map_name,
        rules=rules,
        source_sha256=original['source_sha256'],
        target_binary_sha256=original['target_binary_sha256'],
        source_inventory_sha256=original['source_inventory_sha256'],
        source_count=len(rows),
        has_world=has_world,
        has_player_start=has_start,
        human_spawn_team_counts=dict(teams),
        candidates=emitted,
        unsupported=unsupported,
        gameplay=gameplay_report,
        unsupported_class_counts=dict(Counter(r['source_classname'] for r in unsupported)),
        files={k: hashlib.sha256(v).hexdigest() for k, v in files.items()},
        engine_ready=False,
        gamemode_parity=False,
        scope='Use models.lump or append models.append after the world model for volume references. '
        'entities.ent and bootstrap.json contain the separate scene assembly subset. '
        'Unknown KV consumers, external assets and playlist behavior remain unverified.',
    )
    return files, report


def run(args, workflow):
    destination = workflow.path(args.out)
    if destination.exists() or not destination.parent.is_dir():
        raise ValueError('Conversion needs a fresh output directory')
    base = workflow.path(args.base_models) if getattr(args, 'base_models', None) else None
    files, report = convert(
        workflow.read(args.entity_inventory),
        workflow.read(args.model_bindings),
        workflow.read(args.native_class_facts),
        args.map,
        workflow.read(args.entity_schema) if args.entity_schema else None,
        workflow.read(args.rules) if args.rules else None,
        base_models=base.read_bytes() if base else None,
        campaign_script=workflow.path(args.campaign_script) if getattr(args, 'campaign_script', None) else None,
        audio_bank=workflow.path(args.audio_bank) if getattr(args, 'audio_bank', None) else None,
        effect_package=workflow.path(args.effect_package) if getattr(args, 'effect_package', None) else None,
        assets=workflow.read(args.gameplay_assets) if getattr(args, 'gameplay_assets', None) else None,
        particle_bundle=workflow.read(args.particle_bundle) if getattr(args, 'particle_bundle', None) else None,
        minimal=getattr(args, "minimal_bootstrap", False),
    )
    stage = dict(
        schema='resource-map-workflow-stage-v1',
        stage=args.action,
        engine_ready=False,
        report='entity-report.json',
        unsupported_count=len(report['unsupported']),
        partitions_written=report['has_world'],
        scene_subset='bootstrap.json' in files,
    )
    files['entity-report.json'] = json.dumps(report, separators=(',', ':')).encode()
    files['stage.json'] = json.dumps(stage).encode()
    destination.mkdir()
    for name, data in files.items():
        (destination / name).parent.mkdir(parents=True, exist_ok=True)
        with (destination / name).open('xb') as stream:
            stream.write(data)
    return stage

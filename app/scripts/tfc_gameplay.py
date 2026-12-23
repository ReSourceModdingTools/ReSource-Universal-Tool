"""Direct TF|2 gameplay receipt. Use with_gameplay(model_stage) to share slot 14.

convert_gameplay returns a Stage with .files (mod-relative bytes) and .report.
The packaging caller owns publishing these beside the candidate BSP. Supply
source->resident asset names from the model/particle/audio provider receipts.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from map_naming import is_map_name
from collections import Counter, defaultdict
from dataclasses import dataclass
from hashlib import sha256
import json
import math
from pathlib import Path
import re
import struct

from tfc_container import Lump, SOURCE_MODELS, TARGET_MODELS
from tfc_pipeline import Stage
from tfc_gameplay_scripts import map_mod_id, scripts, campaign_sequences
from tfc_volumes import attach_volume
from universal_map_audio import event_bindings
from universal_map_audio_point import FIELD_ROLES

EVENT_KEYS = tuple(sorted(k for (c, k), r in FIELD_ROLES.items() if c is None and r == 'event'))
from universal_map_tf2_s3_entities import external_partition, START, HUMANS, text_budget, _partition, _entity_text_ok
from entity_class_profile import CLASSES, SPAWN, is_npc

TOKEN = re.compile(r'\s*(?:([{}])|"([^"\x00-\x1a\x1c-\x1f]*)")')
ROPES = {'move_rope', 'keyframe_rope'}
ZIP = {'zipline', 'zipline_end'}
DOORS = {'prop_door_rotating': 'prop_door', 'prop_dynamic_door': 'prop_door'}


@dataclass(frozen=True)
class GameplayStage(Stage):
    files: dict
    report: dict

    def write_receipt(self, destination):
        """Publish a fresh tfc_job --stage directory and its mod companions."""
        root = Path(destination)
        root.mkdir()
        outputs = []
        for slot, lump in sorted(self.writes.items()):
            path = root / f'{slot:04x}.lump'
            path.write_bytes(lump.data)
            outputs.append(dict(slot=slot, file=path.name, version=lump.version))
        for relative, payload in self.files.items():
            path = root / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(payload)
        manifest = dict(
            name=self.name, source_digest=self.report['source_digest'], consumes=self.consumes, writes=outputs
        )
        (root / 'gameplay.json').write_text(json.dumps(self.report, indent=2), encoding='utf8')
        (root / 'stage.json').write_text(json.dumps(manifest), encoding='utf8')
        return root / 'stage.json'


def _parse(raw):
    text = raw.removesuffix(b'\0').decode('utf-8').strip()
    pairs = key = None
    pos = 0
    while pos < len(text):
        token = TOKEN.match(text, pos)
        if not token:
            raise ValueError(f'Invalid entity text at {pos}')
        pos = token.end()
        brace, value = token.groups()
        if brace == '{' and pairs is None:
            pairs = []
        elif brace == '}' and pairs is not None and key is None:
            if sum(k == 'classname' for k, v in pairs) != 1 or not dict(pairs)['classname']:
                raise ValueError('Expected 1 entity class')
            yield pairs
            pairs = None
        elif brace or pairs is None:
            raise ValueError('Invalid entity')
        elif key is None:
            if not value or "\x1b" in value:
                raise ValueError('Empty entity key')
            key = value
        else:
            if "\x1b" in value and not re.fullmatch(r'On[A-Za-z0-9_]{1,126}', key):
                raise ValueError('Unexpected escape in entity value')
            pairs.append([key, value])
            key = None
    if pairs is not None:
        raise ValueError('Unterminated entity')


def sidecar_paths(source, folder=None):
    raw = source.lumps[24].data.removesuffix(b'\0')
    if not raw:
        return {}
    if not re.fullmatch(rb'01\*(?: [a-z0-9_]+)*', raw):
        raise ValueError('Invalid TF|2 partition list')
    parts = raw.decode().split()[1:]
    if len(set(parts)) != len(parts) or not all(map(external_partition, parts)):
        raise ValueError('Invalid or repeated entity partition')
    root = Path(folder) if folder else source.path.parent
    return {p: root / f'{source.path.stem}_{p}.ent' for p in parts}


def _read(source, folder):
    main = source.lumps[0].data
    budget = text_budget() - len(main)
    if budget < 0:
        raise ValueError('Oversized main entities')
    rows = [('main', row) for row in _parse(main)]
    hashes = {}
    for part, path in sidecar_paths(source, folder).items():
        if path.is_symlink() or not path.is_file() or path.stat().st_size > budget:
            raise ValueError(f'Missing or oversized entity sidecar {path}')
        with path.open('rb') as stream:
            raw = stream.read()  # size already checked against the RAM budget
        budget -= len(raw)
        header, _, body = raw.partition(b'\n')
        if budget < 0 or header.rstrip(b'\r') != b'ENTITIES01':
            raise ValueError('Invalid TF|2 entity sidecar ' + path.name)
        hashes[path.name] = sha256(raw).hexdigest()
        rows.extend((part, row) for row in _parse(body))
    return rows, hashes


def _set(pairs, key, value):
    for pair in pairs:
        if pair[0] == key:
            pair[1] = value
            return
    pairs.append([key, value])


def _vector(text):
    xyz = tuple(map(float, text.split()))
    if len(xyz) != 3 or not all(math.isfinite(x) and abs(x) <= 3.4028234663852886e38 for x in xyz):
        raise ValueError('Invalid entity transform')
    return xyz


def link_lines(rows):
    """Resolve endpoints across partitions before changing either class."""
    targets, guids, used = defaultdict(list), {}, set()
    values = [dict(pairs) for pairs in rows]
    for i, kv in enumerate(values):
        if kv.get('targetname'):
            targets[kv['targetname'].lower()].append(i)
        for key, v in kv.items():
            if key == 'link_guid' or key.startswith('link_to_guid_'):
                if not re.fullmatch(r'(?:0x)?[0-9a-fA-F]{1,16}', v):
                    raise ValueError('Invalid link GUID')
                n = int(v, 16)
                used.add(n)
                if key == 'link_guid' and n:
                    if n in guids:
                        raise ValueError('Duplicate link GUID')
                    guids[n] = i

    def guid(i):
        if int(values[i].get('link_guid', '0'), 16):
            return values[i]['link_guid']
        n = (1 << 63) + i
        while n in used:
            n += 1
        used.add(n)
        values[i]['link_guid'] = f'{n:016x}'
        return values[i]['link_guid']

    # A linked cable chain must remain connected as authored, including its last segment.
    incoming = Counter(kv['NextKey'].lower() for kv in values if kv.get('NextKey'))
    paired = set()
    for i, kv in enumerate(values):
        name = kv['classname']
        if name != 'zipline' and not (name in ROPES and kv.get('Zipline') == '1'):
            continue
        dest = guids.get(int(kv.get('link_to_guid_0', '0'), 16))
        if dest is None:
            choices = targets.get(kv.get('NextKey', '').lower(), [])
            if len(choices) == 1:
                dest = choices[0]
        if dest is None or values[dest]['classname'] not in ROPES | {'zipline_end'}:
            if name == 'zipline':
                raise ValueError('Missing or ambiguous zipline end')
            continue
        end = values[dest]
        if name in ROPES and (
            end.get('NextKey')
            or incoming[kv.get('targetname', '').lower()]
            or incoming[end.get('targetname', '').lower()] > 1
        ):
            continue  # Retain chained cables, including their intermediate anchors.
        if i == dest or i in paired or dest in paired:
            raise ValueError('Shared zipline endpoints')
        paired.update((i, dest))
        a, b = (_vector(ep.get('origin', '')) for ep in (kv, end))
        if a == b:
            raise ValueError('Zero length zipline')
        for idx, cls in ((i, 'zipline'), (dest, 'zipline_end')):
            fields = values[idx]
            keep = {'origin', 'angles', 'targetname', 'script_name', 'parentname', 'spawnflags'}
            if fields['classname'] in ROPES:
                rows[idx][:] = [
                    [k, v]
                    for k, v in rows[idx]
                    if k in keep or k.startswith(('On', 'gamemode_', CLASSES['zipline_rest_point_key_prefix']))
                ]
            for k, v in [
                ('classname', cls),
                ('link_guid', guid(idx)),
                ('ZiplineAutoDetachDistance', fields.get('ZiplineAutoDetachDistance', '100')),
            ]:
                _set(rows[idx], k, v)
        _set(rows[i], 'link_to_guid_0', guid(dest))
        defaults = dict(
            Material=kv.get('RopeMaterial') or 'cable/zipline.vmt',
            Width='2',
            ZiplineVersion='2',
            ZiplineSpeedScale='1',
            ZiplineLengthScale='1',
            ZiplineVertical=str(int(a[:2] == b[:2])),
            ZiplinePreserveVelocity='1',
            ZiplineDropToBottom='0',
            ZiplinePushOffInDirectionX='0',
            DetachEndOnUse='0',
            DetachEndOnSpawn='0',
        )
        for key, default in defaults.items():
            _set(rows[i], key, kv.get(key, default))
        rest = [k for k in kv if k.startswith(CLASSES['zipline_rest_point_key_prefix'])]
        if rest:
            if not 2 <= len(rest) <= 16 or any(f'_zipline_rest_point_{j}' not in kv for j in range(len(rest))):
                raise ValueError('Sparse zipline path')
            for k in rest:
                _vector(kv[k])
        elif kv.get('ZiplineSagEnable') == '1' and kv.get('ZiplineSagHeight'):
            sag = float(kv['ZiplineSagHeight'])
            mid = [(x + y) / 2 for x, y in zip(a, b)]
            mid[2] -= sag
            if not math.isfinite(mid[2]) or abs(mid[2]) > 1e6:
                raise ValueError('Invalid zipline sag height')
            _set(rows[i], '_zipline_rest_point_1', ' '.join(map(str, mid)))
            rest = [0, 1, 2]
        for j, ep in [(0, kv), (max(1, len(rest) - 1), end)]:
            _set(rows[i], f'_zipline_rest_point_{j}', ep['origin'])
    if any(v['classname'] == 'zipline_end' and j not in paired for j, v in enumerate(values)):
        raise ValueError('Unpaired zipline endpoint')
    return len(paired) // 2


def model_table(source, base):
    """Geometry stage retains mesh order. Preserve existing converted S3 records."""
    raw = source.lumps[SOURCE_MODELS['id']].data
    stride, wide = SOURCE_MODELS['stride'], TARGET_MODELS['stride']
    if not base or len(base) % wide or len(raw) % stride:
        raise ValueError('Invalid gameplay model context')
    models = bytearray(base)
    for offset in range(len(base) // wide * stride, len(raw), stride):
        *bounds, first, count = struct.unpack_from(SOURCE_MODELS['format'], raw, offset)
        if (
            not all(math.isfinite(x) for x in bounds)
            or any(x > y for x, y in zip(bounds, bounds[3:]))
            or first + count > len(source.lumps[80].data) // 28
        ):
            raise ValueError('Invalid TF|2 inline model')
        models.extend(raw[offset : offset + stride] + bytes(wide - stride))
    return models


def convert_gameplay(
    source,
    target,
    *,
    folder=None,
    map_name=None,
    models=None,
    effects=None,
    sounds=None,
    materials=None,
    tolerance=0.025,
    effect_package=None,
    audio_bank=None,
    campaign_script=None,
):
    name = map_name or source.path.stem
    if not is_map_name(name):
        raise ValueError('Invalid gameplay map stem')
    rows, hashes = _read(source, folder)
    from universal_map_tf2_s3_entities import _campaign_pairs

    rows = [(partition, _campaign_pairs(pairs)) for partition, pairs in rows]
    if not rows or dict(rows[0][1])['classname'] != 'worldspawn' or rows[0][0] != 'main':
        raise ValueError('Missing leading BSP worldspawn')
    if 14 not in target:
        raise ValueError('Run gameplay with the S3 model producer using with_gameplay')
    # Accept extracted script companions without requiring the source game
    # install at conversion time. Never evaluate or ship the source script.
    if campaign_script is None and source.path.stem.startswith(CLASSES['campaign_map_prefix']):
        sibling = source.path.with_suffix('.nut')
        if sibling.is_file():
            campaign_script = sibling
    return compile_rows(
        name,
        rows,
        model_table(source, target[14].data),
        hashes,
        source.digest,
        models,
        effects,
        sounds,
        materials,
        tolerance,
        effect_package=effect_package,
        audio_bank=audio_bank,
        campaign_script=campaign_script,
    )


def stock_effects(path, names):
    """Look up requested names only, using the existing S3 metadata reader."""
    from modules.RePort.porting.shader_tool.rpak_view import RpakView
    from modules.RePort.porting.resource_model.identity import asset_guid

    try:
        view = RpakView(path)
        try:
            if view.version != 8:
                raise ValueError('Expected an S3 RPAK8')
            matched = {}
            for name in sorted(names):
                entry = view.assets.get(asset_guid('effect/' + name + '.rpak'))
                if entry and entry['type'] == 'efct' and entry['version'] == 2:
                    matched[name] = entry['guid']
            return matched
        finally:
            view.close()
    except (AssertionError, struct.error) as error:
        raise ValueError('Expected a decoded unpatched S3 effects package') from error


def particle_names(bundle, source_sha256):
    if bundle.get('schema') != 'resource-source-particle-assets-v1' or bundle.get('source_sha256') != source_sha256:
        raise ValueError('Particle receipt does not match source BSP')
    names = {}
    for row in bundle['effects']:
        old, new = row['source_name'], row['target_name']
        if not old or not new or names.setdefault(old, new) != new:
            raise ValueError('Invalid or conflicting particle provider')
    return names


def _encounter_keys(pairs, kv):
    # _trigger_functions.gnut registers TriggerSpawnThink by editorclass on
    # trigger_multiple. Its repeat parser requires all 4 keys for a wave.
    cls = kv['classname']
    editor = kv.get('editorclass') or cls
    if cls == editor == 'trigger_spawn':
        # CTriggerMultiple has a trigger_spawn alias, but the SDK registers
        # TriggerInit against the canonical classname, even for this alias.
        cls = 'trigger_multiple'
        _set(pairs, 'classname', cls)
        _set(pairs, 'editorclass', editor)
    if editor == 'trigger_spawn' and 'breakLinksToAttachedSpawner' not in kv:
        # TF|2 _trigger_functions_sp removes links from all sibling triggers.
        _set(pairs, 'breakLinksToAttachedSpawner', '1')
    if is_npc(cls):
        if not kv.get('squadname') and kv.get('squad_name'):
            _set(pairs, 'squadname', kv['squad_name'])
        if 'script_delay' in kv and not math.isfinite(float(kv['script_delay'])):
            raise ValueError('Invalid NPC spawner delay')
    if is_npc(cls) and 'repeat_count' in kv:
        if int(kv['repeat_count']) > 1:
            low = kv.get('repeat_delay_min', '0')
            high = kv.get('repeat_delay_max', low)
            mult = kv.get('repeat_delay_mult', '1')
            death = kv.get('repeat_death_wait', '1')
            if (
                not all(math.isfinite(float(x)) and float(x) >= 0 for x in (low, high, mult))
                or float(high) < float(low)
                or not -(2**31) <= int(death) < 2**31
            ):
                raise ValueError('Invalid NPC spawner repeat parameters')
            for key, value in [
                ('repeat_delay_min', low),
                ('repeat_delay_max', high),
                ('repeat_delay_mult', mult),
                ('repeat_death_wait', death),
            ]:
                if key not in kv:
                    _set(pairs, key, value)
    return cls


def compile_rows(
    name,
    rows,
    table,
    hashes,
    digest,
    models=None,
    effects=None,
    sounds=None,
    materials=None,
    tolerance=0.025,
    add_survival=True,
    effect_package=None,
    audio_bank=None,
    campaign_script=None,
):
    base = len(table) // 64
    parts = {'main': bytearray()}
    classes, teams, starts = Counter(), Counter(), Counter()
    encounters = Counter()
    routes = Counter()
    volumes, references, missing = [], defaultdict(set), defaultdict(set)
    events = {}
    if audio_bank:
        wanted = {v for _, pairs in rows for k, v in pairs if k in EVENT_KEYS and v}
        events = event_bindings(audio_bank, wanted)
    events.update(sounds or {})
    mappings = {
        'effect_name': effects or {},
        'model': models or {},
        **{key: events for key in EVENT_KEYS},
        'environment': sounds or {},
        'Material': materials or {},
        'RopeMaterial': materials or {},
    }
    lines = (
        link_lines([pairs for _, pairs in rows])
        if any(dict(pairs)['classname'] in ROPES | ZIP for _, pairs in rows)
        else 0
    )
    total = 0
    for i, (part, pairs) in enumerate(rows):
        kv = dict(pairs)
        cls = _encounter_keys(pairs, kv)
        editor = kv.get('editorclass') or kv['classname']
        if editor in ('info_move_target', 'info_move_animation', 'assault_assaultpoint'):
            routes[editor] += 1
        if is_npc(cls) and kv.get('script_name'):
            encounters[kv['script_name']] += 1
        if cls == 'worldspawn' and i:
            raise ValueError('Multiple worldspawns')
        if cls in DOORS:
            cls = DOORS[cls]
            _set(pairs, 'classname', cls)
        if cls == 'prop_door':
            for key, default in [('disableshadows', '0'), ('only_spawn_in_freelance', '0'), ('scale', '1')]:
                if key not in kv:
                    _set(pairs, key, default)
        if cls == 'prop_door' and not kv.get('model'):
            _set(pairs, 'model', 'mdl/door/canyonlands_door_single_02.rmdl')
        if any(k.startswith('*coll') for k in kv):
            raise ValueError('Unexpected precompiled collision in TF|2 input')
        classes[cls] += 1
        if cls in HUMANS or cls == START:
            _vector(kv.get('origin', ''))
            team = kv.get('TeamNum', kv.get('teamnum', kv.get('teamnumber', '0')))
            if not re.fullmatch(r'[+-]?\d+', team) or not -(2**31) <= int(team) < 2**31:
                raise ValueError('Invalid spawn team')
            if any(
                k.startswith('gamemode_') and (not re.fullmatch(r'[+-]?\d+', v) or not -(2**31) <= int(v) < 2**31)
                for k, v in pairs
            ):
                raise ValueError('Invalid spawn selection flag')
            if cls in HUMANS:
                teams[team] += 1
                if cls.endswith('_start'):
                    starts[team] += 1
                if add_survival and 'gamemode_sur' not in kv:
                    _set(pairs, 'gamemode_sur', '1')
        if any(k.startswith('*trigger_') for k in kv):
            pairs, record, stats = attach_volume(pairs, len(table) // 64, tolerance)
            table.extend(record)
            volumes.append(dict(entity=i, classname=cls, **stats))
        elif kv.get('model', '').startswith('*'):
            if not re.fullmatch(r'\*[1-9]\d*', kv['model']) or int(kv['model'][1:]) >= base:
                raise ValueError('Dangling inline model reference')
        kept = []
        for k, v in pairs:
            if k.startswith('_resource_'):
                continue
            if k in ('origin', 'angles'):
                _vector(v)
            if (
                k == 'model'
                and not v.startswith('*')
                and (
                    cls.startswith(SPAWN['native_spawn_prefix'])
                    or cls in {START, CLASSES['particle_system_class']}
                    or (
                        cls in CLASSES['marker_classes']
                        and v.startswith('models/')
                        and v not in mappings['model']
                        and v.lower() not in mappings['model']
                    )
                )
            ):
                continue
            if cls == 'ambient_generic' and k in ('sound', 'ssoundName'):
                if 'soundName' in kv and kv['soundName'] != v:
                    raise ValueError('Conflicting point sound aliases')
                if 'soundName' in kv:
                    continue
                k = 'soundName'
            if k in mappings and v and not v.startswith('*'):
                v = v.replace('\\', '/')
                binding = mappings[k].get(v, mappings[k].get(v.lower()))
                if binding:
                    v = binding
                elif k == 'model' and v.lower().startswith('models/') and v.lower().endswith('.mdl'):
                    missing[k].add(v)
                    v = 'mdl/' + v[7:-4].lower() + '.rmdl'
                elif k not in ('model', 'Material', 'RopeMaterial'):
                    missing[k].add(v)
                references[k].add(v)
            if ('\x1b' in v and not _entity_text_ok(k, v, None)) or (
                '\x1b' not in v and any(re.search(r'[\x00-\x1f"]', x) for x in (k, v))
            ):
                raise ValueError('Unsupported entity text')
            kept.append([k, v])
        if not external_partition(part) or cls in ZIP | ROPES | {'prop_door'}:
            part = _partition(cls)
        body = ('{\n' + ''.join(f'"{k}" "{v}"\n' for k, v in kept) + '}\n').encode()
        total += len(body)
        if total > text_budget():
            raise ValueError('Gameplay text exceeds the available memory')
        parts.setdefault(part, bytearray()).extend(body)
    verified = {}
    if effect_package and missing.get('effect_name'):
        verified = stock_effects(effect_package, missing['effect_name'])
        missing['effect_name'].difference_update(verified)
    active = sorted(p for p in parts if external_partition(p) and parts[p])
    files = {f'maps/{name}_{p}.ent': f'ENTITIES02 num_models={base}\n'.encode() + parts[p] + b'\0' for p in active}
    sequences, script_hash = {}, None
    if campaign_script is not None:
        path = Path(campaign_script)
        if path.stat().st_size > 8 * 1024 * 1024:
            raise ValueError('Campaign script exceeds 8 MiB')
        raw = path.read_bytes()
        script_hash = sha256(raw).hexdigest()
        sequences = campaign_sequences(raw.decode('utf-8-sig', errors='replace'), encounters)
    files.update(
        scripts(
            name,
            references['model'],
            references['effect_name'],
            bool(teams or classes[START]),
            has_encounters=bool(encounters or routes),
            sequences=sequences,
        )
    )
    report = dict(
        schema='rut-tfc-gameplay-v1',
        map=name,
        source_digest=digest,
        mod_id=map_mod_id(name),
        sidecar_entities=sum(1 for part, _ in rows if external_partition(part)),
        source_sidecars=hashes,
        entities=len(rows),
        classes=dict(classes),
        npc_script_names=dict(encounters),
        encounter_playlist_var='rut_encounter',
        npc_route_nodes=dict(routes),
        campaign_script_sha256=script_hash,
        campaign_sequences=sequences,
        campaign_playlist_var='rut_campaign_sequence',
        human_teams=dict(teams),
        human_starts=dict(starts),
        ziplines=lines,
        volumes=volumes,
        base_models=base,
        model_count=len(table) // 64,
        resources={k: sorted(v) for k, v in references.items()},
        sound_events=events,
        stock_effect_guids=verified,
        unverified_assets={k: sorted(v) for k, v in missing.items() if v},
        files={k: sha256(v).hexdigest() for k, v in files.items()},
        engine_ready=False,
        gamemode_parity=False,
    )
    return GameplayStage(
        'gameplay',
        (0, 24),
        {
            0: Lump(bytes(parts['main']) + b'\0'),
            24: Lump(' '.join(['01*', *active]).encode() + b'\0'),
            14: Lump(bytes(table)),
        },
        files,
        report,
    )


def with_gameplay(model_stage, **options):
    """Compose before plan checks exclusive slot ownership. No writes in inspect mode."""

    def run(source, target):
        world = model_stage(source, target)
        if 14 not in world.writes or {0, 24}.intersection(world.writes):
            raise ValueError('Gameplay needs the stage producing the S3 model table')
        result = convert_gameplay(source, world.writes, **options)
        return GameplayStage(
            world.name + '+gameplay',
            world.consumes + result.consumes,
            {**world.writes, **result.writes},
            result.files,
            result.report,
        )

    return run

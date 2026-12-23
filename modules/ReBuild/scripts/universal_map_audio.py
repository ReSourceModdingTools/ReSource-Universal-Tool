"""Original source audio-entity restoration; sound assets stay external inputs."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import copy
import hashlib
import json
import math
import mmap
import struct
from pathlib import Path
import re
from tfc_volumes import compile_volume, trigger_collision  # noqa: F401 (trigger_collision re-exported for tfc_entities)
from universal_map_audio_point import collect_point_audio
from universal_map_tf2_s3_entities import text_budget


from entity_class_profile import CLASSES as _CLASSES

AUDIO_CLASSES = tuple(_CLASSES['audio_classes'])


def prepare(bootstrap_path, output, *, position_tolerance=0.01):
    source = Path(bootstrap_path).resolve(strict=True)
    if source.stat().st_size > text_budget():
        raise ValueError('Audio bootstrap exceeds the available memory')
    raw = source.read_bytes()
    bootstrap = json.loads(raw)
    if bootstrap.get('schema') != 'resource-map-world-bootstrap-entities-v1':
        raise ValueError('Audio restoration needs a source entity bootstrap')
    if not math.isfinite(position_tolerance) or not 0 <= position_tolerance <= 1:
        raise ValueError('Audio convex position tolerance must be within 0..1 source units')
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=False)
    # Reuse the production halfspace reconstruction and native type8 writer
    # already used for source world collision. No AABB replacement is made.
    restored, pending, events, environments = [], [], set(), set()
    for row in bootstrap['deferred_entities']:
        classname = row.get('classname')
        if classname not in AUDIO_CLASSES:
            continue
        if not row.get('native_factory_registered') and classname != 'soundscape_floor':
            pending.append(dict(entity=row['entity'], classname=classname, reason='Native factory is unresolved'))
            continue
        properties, keys = [], set()
        for key, value in row['source_properties']:
            if (
                not isinstance(key, str)
                or not isinstance(value, str)
                or len(key) > 4096
                or len(value) > 4096
                or any(c in key + value for c in '\0\n\r"\\')
                or (key in keys and not re.fullmatch(r'On[A-Za-z0-9_]+', key))
            ):
                raise ValueError('Invalid/duplicate source audio key/value')
            keys.add(key)
            if not key.startswith('_resource_') and not key.startswith('*trigger_'):
                if key.startswith('*coll') or key == 'model':
                    raise ValueError('Source audio already has unsupported compiled model/collision ownership')
                properties.append([key, value])
        values = dict(properties)
        if values.get('classname') != classname or 'origin' not in values:
            raise ValueError('Audio source class/origin differs from entity provenance')
        origin = tuple(map(float, values['origin'].split()))
        if len(origin) != 3 or not all(math.isfinite(v) and abs(v) <= 2**24 for v in origin):
            raise ValueError('Source audio origin is invalid')
        item = dict(
            source_entity=row['entity'],
            classname=classname,
            properties=properties,
            source_properties=copy.deepcopy(row['source_properties']),
        )
        if classname == 'ambient_generic':
            if not collect_point_audio(item, events, environments):
                pending.append(dict(entity=row['entity'], classname=classname, reason='No authored sound reference'))
                continue
        elif classname == 'trigger_soundscape':
            collision, stats = compile_volume(row['source_properties'], position_tolerance)
            filename = 'trigger_' + str(row['entity']) + '.coll'
            (output / filename).write_bytes(collision)
            # compile_volume's stats may already carry sha256/bytes; the written file's values win.
            item['collision'] = {
                **stats,
                'path': filename,
                'sha256': hashlib.sha256(collision).hexdigest(),
                'bytes': len(collision),
            }
            if values.get('environment'):
                environments.add(values['environment'])
            if values.get('play_event'):
                events.add(values['play_event'])
        restored.append(item)
    report = dict(
        schema='resource-map-source-audio-v1',
        source_sha256=bootstrap['source_sha256'],
        target_binary_sha256=bootstrap['target_binary_sha256'],
        bootstrap=str(source),
        bootstrap_sha256=hashlib.sha256(raw).hexdigest(),
        entities=restored,
        deferred_audio=pending,
        event_names=sorted(events),
        environment_names=sorted(environments),
        restored_counts={name: sum(row['classname'] == name for row in restored) for name in AUDIO_CLASSES},
        sound_assets_converted=False,
        runtime_verified=False,
        scope='Original sound names and native client sound entities; convex trigger shape retained with explicit '
              'source-unit error budget',
    )
    (output / 'audio.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    return report


def event_bindings(bank, requested):
    """Match v40 event names (modules/ReAudition/audio.cpp open_audio_package), without decoding audio.

    For missing emitter hum loops allow a unique hum loop in the same emitter
    family. Never change a zone, a one-shot or an ambiguous loop automatically.
    """
    exact, families = {}, {}
    requested = set(requested)
    if not requested:
        return {}
    wanted = {name.casefold() for name in requested}

    def family(name):
        prefix, sep, suffix = name.casefold().partition('_emit_')
        return prefix if sep and suffix.endswith('_hum_loop') else None

    prefixes = {family(name) for name in requested} - {None}
    path = Path(bank)
    if not 200 <= path.stat().st_size <= (1 << 64) - 1:
        raise ValueError('Invalid Miles event bank size')
    with path.open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
        if struct.unpack_from('<II', data) != (0x43424E4B, 40):
            raise ValueError('Expected Miles v40 bank')
        names, events, strings = struct.unpack_from('<QQ8xQ', data, 0x68)
        (count,) = struct.unpack_from('<I', data, 0xB0)
        if count > 10_000_000 or names + count * 8 > len(data) or strings >= len(data):
            raise ValueError('Invalid Miles event directory')
        for i in range(count):
            offset, event = struct.unpack_from('<II', data, names + 8 * i)
            start = strings + offset
            stop = data.find(b'\0', start)
            if stop < start or events + event + 4 > len(data):
                raise ValueError('Invalid Miles event reference')
            name = data[start:stop].decode('utf8', errors='replace')
            prefix = family(name)
            if prefix not in prefixes and name.casefold() not in wanted:
                continue
            raw, stored = struct.unpack_from('<HH', data, events + event)
            if not 0 < stored <= raw or events + event + 4 + stored > len(data):
                raise ValueError('Invalid Miles event size')
            if prefix in prefixes:
                families.setdefault(prefix, set()).add(name)
            exact[name.casefold()] = name
    result = {}
    for name in sorted(requested):
        choices = families.get(family(name), set())
        if name.casefold() in exact:
            result[name] = exact[name.casefold()]
        elif len(choices) == 1:
            result[name] = next(iter(choices))
    return result

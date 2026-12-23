"""Preserve original entity spellings while indexing point sound references."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


# RUT map_audio_entities.cpp aliases. S3 only confirms soundName.
from entity_class_profile import CLASSES as _CLASSES

POINT_NAMES = tuple(_CLASSES['audio_point_keys'])

# Roles of audio keyvalues: modules/ReAudition/map_audio_entities.cpp field kinds (K::Event,
# soundscape/environment text, K::Target) and r5apex trigger_soundscape
# keyvalues. (None, key) applies to every class.
FIELD_ROLES = {
    **{(None, key): 'event' for key in POINT_NAMES},
    (None, 'play_event'): 'event',
    (None, 'listener_play_event'): 'event',
    (None, 'environment'): 'environment',
    ('env_soundscape', 'soundscape'): 'soundscape',
    ('env_soundscape_triggerable', 'soundscape'): 'soundscape',
    ('env_soundscape_proxy', 'MainSoundscapeName'): 'entity',
    (None, 'soundscape_name'): 'entity',
    ('trigger_soundscape', 'soundscape'): 'entity',
    (None, 'targetname'): 'entity',
    (None, 'link_guid'): 'entity',
    (None, 'link_to_guid_0'): 'entity',
    **{(None, 'position%d' % i): 'entity' for i in range(8)},
}


def collect_point_audio(item, events, environments):
    values = dict(item['properties'])
    references = []
    for key in POINT_NAMES:
        name = values.get(key)
        if not name:
            continue
        # S3 copies soundName into a 64-byte buffer. Keep
        # the authored name in the dependency list even when it is longer.
        ref = dict(key=key, name=name)
        if key == 'soundName':
            client = name.encode('utf-8')[:63].decode('utf-8', errors='ignore')
            ref['client_name'] = client
            ref['client_sound_id'] = sound_id(client)
        references.append(ref)
        events.add(name)
    if not references:
        return False
    item['sound_references'] = references
    if values.get('environment'):
        environments.add(values['environment'])
    return True


def sound_id(name):
    # S3 point reader and script setters.
    result = 0xCBF29CE484222325
    for byte in name.encode('utf-8').lower().replace(b'.', b'_'):
        result = ((result * 0x100000001B3) ^ byte) & 0xFFFFFFFFFFFFFFFF
    return f'{result:016x}'

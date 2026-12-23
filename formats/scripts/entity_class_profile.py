"""Entity classname roles from formats/profiles/entity-classes/<source>-to-<target>.json.

RUT_ENTITY_CLASS_PROFILE selects another profile file; the default is the
TF|2 -> S3 conversion profile.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
import json, os
from pathlib import Path

PROFILE_PATH = Path(
    os.environ.get('RUT_ENTITY_CLASS_PROFILE')
    or (Path(__file__).resolve().parents[2] / 'formats/profiles/entity-classes/tf2-to-s3.json')
)
CLASSES = json.loads(Path(PROFILE_PATH).read_text(encoding='utf-8-sig'))
SPAWN = CLASSES['spawn']
NPC_PREFIX = CLASSES['npc_prefix']
SPAWNER = CLASSES['spawner_class']


def npc_profiles():
    """Variant aisettings name -> base NPC class (explicit BaseClass chains)."""
    return {
        base + '_' + variant: base for base, variants in CLASSES['npc_profiles'].items() for variant in variants.split()
    }


def is_npc(name):
    return name == SPAWNER or name.startswith(NPC_PREFIX)


def partition_of(name, ai_point):
    """Partition for a classname by the ordered profile rules (first match wins)."""
    for rule in CLASSES['partitions']:
        if (
            (rule.get('audio_classes') and name in CLASSES['audio_classes'])
            or (rule.get('ai_points') and ai_point(name))
            or name in rule.get('classes', ())
            or name.startswith(tuple(rule.get('prefixes', ())))
        ):
            return rule['partition']
    return CLASSES['default_partition']

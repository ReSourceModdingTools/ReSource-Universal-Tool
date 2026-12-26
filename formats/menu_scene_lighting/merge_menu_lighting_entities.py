"""Append original TF2 menu spotlights to an S3 env sidecar without rewriting gameplay entities.

This produces staged map assets. Native tweak-index registration must be verified
before installation; it intentionally does not copy files into the game.
"""

import argparse
import hashlib
import json
import math
import re
from pathlib import Path

try:
    from .bsp_profile import MENU
except ImportError:  # Run directly as a script, outside the package.
    from bsp_profile import MENU


def entities(blob):
    return [
        dict((k.decode(), v.decode()) for k, v in re.findall(rb'"([^"\n]+)"\s*"([^"\n]*)"', m.group(1)))
        for m in re.finditer(rb'\{([^{}]*)\}', blob)
    ]


def spot_lights(rows):
    # Cone emitters by their own keys (menu_scene_profile.json spot_light_keys).
    return [row for row in rows if all(key in row for key in MENU.spot_light_keys)]


def spot_entity(light, number, first):
    """The entity of a source spotlight: dormant, and reachable by scripts as light `number`."""
    item = dict(light)
    item.update(script_tweakable='1', script_name=MENU.light_alias_prefix + str(number), tweak_light_index=str(first + number))
    # Source _light is passed to the native map parser unchanged: its own
    # brightness/color decoding is authoritative, not guessed script math.
    try:
        fifty = float(light['_fifty_percent_distance'])
        zero = float(light['_zero_percent_distance'])
    except (KeyError, ValueError) as error:
        raise ValueError(f'Source spotlight {number} lacks numeric _fifty/_zero_percent_distance keys') from error
    if not (math.isfinite(fifty) and math.isfinite(zero)) or zero <= 0:
        raise ValueError(f'Source spotlight {number} has an invalid _zero_percent_distance')
    item['_half_bright_fraction'] = str(fifty / zero)
    item['_distance'] = '2'
    item['_zero_percent_distance'] = '2'
    item['_fifty_percent_distance'] = str(2 * float(item['_half_bright_fraction']))
    item['realtime_shadows'] = '0'
    return item


def build(source_env, target_env, out, slots=0):
    source = Path(source_env).read_bytes()
    target = Path(target_env).read_bytes()
    header = target.partition(b'\n')[0]
    if not re.fullmatch(rb'ENTITIES02 num_models=[0-9]+', header):
        raise ValueError('Target must be a native S3 env sidecar')
    if not target.endswith(b'\0'):
        raise ValueError('Target sidecar lacks native trailing NUL')
    source_lights = spot_lights(entities(source))
    if not source_lights:
        raise ValueError('Source contains no spotlights')
    existing = entities(target)
    used = {int(x['tweak_light_index']) for x in existing if 'tweak_light_index' in x}
    names = {x.get('script_name', '') for x in existing}
    prefix = MENU.light_alias_prefix
    if any(n.startswith(prefix) for n in names):
        raise ValueError('Target already contains menu-light aliases; use original extracted target env')
    first = max(slots, max(used, default=-1) + 1)
    emitted = []
    for i, light in enumerate(source_lights):
        emitted.append(spot_entity(light, i, first))

    def block(row):
        return '{\n' + ''.join(json.dumps(k) + ' ' + json.dumps(v) + '\n' for k, v in row.items()) + '}\n'

    # Appending after the original bytes preserves the target prefix by construction.
    merged = target[:-1] + ''.join(block(row) for row in emitted).encode() + b'\0'
    path = Path(out)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(merged)
    report = {
        'source': str(Path(source_env).resolve()),
        'target': str(Path(target_env).resolve()),
        'output': str(path.resolve()),
        'target_sha256': hashlib.sha256(target).hexdigest(),
        'preserved_prefix_bytes': len(target) - 1,
        'original_entities': len(existing),
        'added_entities': len(emitted),
        'new_tweak_indices': [first + i for i in range(len(emitted))],
        'requires_native_tweak_index_registration_verification': True,
        'installed': False,
    }
    path.with_suffix(path.suffix + '.merge.json').write_text(json.dumps(report, indent=2) + '\n')
    return report


if __name__ == '__main__':
    p = argparse.ArgumentParser()
    p.add_argument('--source-env', required=True)
    p.add_argument('--target-env', required=True)
    p.add_argument('--out', required=True)
    a = p.parse_args()
    print(json.dumps(build(a.source_env, a.target_env, a.out), indent=2))

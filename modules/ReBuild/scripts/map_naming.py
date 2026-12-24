"""Map-name rules from foundation/profiles/map-naming.json (prefix, charset, maxBytes) shared by every map tool."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
import json
from functools import lru_cache
from pathlib import Path

PROFILE_PATH = (Path(__file__).resolve().parents[3] / 'foundation/profiles/map-naming.json')


@lru_cache(maxsize=None)
def naming_profile(path=PROFILE_PATH):
    profiles = json.loads(Path(path).read_text(encoding='utf-8-sig'))['profiles']
    return next((p for p in profiles if p.get('default')), profiles[0])


def reserved_problem(name, profile=None):
    """Why the game would misread name, or None."""
    p = profile or naming_profile()
    for r in p.get('reservedText', []):
        if r['text'].lower() in name.lower():
            return 'Map name cannot contain %s: %s' % (r['text'], r['reason'])
    return None


def is_map_name(name, profile=None):
    """True when name has the profile prefix, a non-empty body in the charset and fits maxBytes."""
    p = profile or naming_profile()
    if not isinstance(name, str) or not name.startswith(p['prefix']) or len(name) == len(p['prefix']):
        return False
    if reserved_problem(name, p):
        return False
    return all(c in p['charset'] for c in name) and len(name.encode('utf-8')) <= p['maxBytes']


def require_map_name(name, message=None, profile=None):
    p = profile or naming_profile()
    if not is_map_name(name, p):
        raise ValueError(
            reserved_problem(str(name), p)
            or message
            or 'Map name must start with %s, use only %s and fit %d bytes' % (p['prefix'], p['charset'], p['maxBytes'])
        )
    return name

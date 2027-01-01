"""What the running level is in: map, game state, players, and entities with their key values, over script code."""

from __future__ import annotations

import json
from pathlib import Path

from . import live_fields

KEY_USE = Path(__file__).resolve().parents[1] / 'profiles/rebuild/entity-key-use.json'

# The key values an entity has of the asked ones.
KEYS = '''(var function() {
    var values = {}
    foreach ( key in [ %s ] )
        if ( ent.HasKey( key ) )
            values[ key ] <- key == "model" ? string( ent.GetValueForModelKey() ) : ent.GetValueForKey( key )
    return values
})()'''


def quoted(text):
    return json.dumps(text, ensure_ascii=False)


def key_names():
    """Every key the maps of the game set on an entity."""
    classes = json.loads(KEY_USE.read_text(encoding='utf-8'))['classes']
    return sorted({key[0] for one in classes.values() for key in one['keys']})


def value_of(result):
    if result['status'] != 'ok':
        raise RuntimeError(result['why'])
    return result['value']


def level(console):
    return value_of(console.script('GetMapName()', 'server', True))


def state(console):
    """Every registered group except the entities, and what could not be read with the reason."""
    known = live_fields.load(console.game)
    out, bad = {}, [dict(why=text) for text in known['problems']]
    for name, group in known['state'].items():
        if name != 'entities':
            out[name], failed = live_fields.read(console, group)
            bad += [dict(group=name) | one for one in failed]
    return dict(groups=out, notRead=bad), {name: group.get('text') for name, group in known['state'].items()}


def entities(console, class_name=None, name=None, script_name=None, index=None, near=None, radius=None, keys=()):
    """near: a position or the index of an entity. keys: key names, or None for every key the maps use."""
    if index is not None:
        source = f'[ GetEntByIndex( {index} ) ]'
    elif script_name:
        source = f'GetEntArrayByScriptName( {quoted(script_name)} )'
    elif name:
        source = f'GetEntArrayByNameWildCard_Expensive( {quoted(name)} )'
    else:
        source = f"GetEntArrayByClassWildCard_Expensive( {quoted(class_name or '*')} )"
    names = key_names() if keys is None else keys
    group = live_fields.load(console.game)['state']['entities']
    more = {'keys': KEYS % ', '.join(map(quoted, names))} if names else None
    found, bad = live_fields.read(console, group, source, more)
    if found is None:
        raise RuntimeError('The entities cannot be read: ' + bad[0]['why'])
    if class_name and (name or script_name):
        found = [e for e in found if e['className'] == class_name]
    if near is not None:
        center = value_of(console.script(f'GetEntByIndex( {near} ).GetOrigin()', 'server', True)) if isinstance(near, int) else near
        for one in found:
            one['distance'] = round(sum((a - b) ** 2 for a, b in zip(one['origin'], center)) ** 0.5, 1)
        found = [e for e in found if radius is None or e['distance'] <= radius]
        found.sort(key=lambda e: e['distance'])
    return found, bad

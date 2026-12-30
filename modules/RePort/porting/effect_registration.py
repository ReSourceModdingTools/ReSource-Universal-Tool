"""Which effects a mod must register itself, and how many names the game has room for.

The game registers the effects that it starts on its own: those of some weapon settings, of the sequences of models and of impact
tables. An effect that a script starts by name, or that another weapon setting names, needs PrecacheParticleSystem. Children and
replacement effects are found by name and need nothing.
"""

import functools
import json
import re

import rut_paths
import sound_names

COMMENT = re.compile(r'("(?:\\.|[^"\\\n])*")|//[^\n]*|/\*.*?\*/', re.S)
QUOTED = re.compile(r'"([^"\n]+)"')


@functools.cache
def profile():
    return json.loads((rut_paths.ROOT / 'foundation/profiles/particle-names.json').read_text(encoding='utf-8'))


def _settings(text):
    return ((key.casefold(), value) for _, _, (_, key), value in sound_names.setting_slots(text) if key)


def script_names(text):
    """Every text that a script has, outside its comments."""
    return set(QUOTED.findall(COMMENT.sub(lambda m: m[1] or '', text)))


def by_game(route, text):
    """{effect} of the weapon settings that the server registers itself when a weapon is loaded."""
    if 'scripts/weapons/' not in route or not route.endswith('.txt'):
        return set()
    return {value for key, value in _settings(text) if key in profile()['weapon_settings'] and value}


def by_mod(contents, effects):
    """The effects that the scripts of a mod have to register. contents: {route: text} of the mod, effects: names it brings."""
    known, found = {name.casefold(): name for name in effects}, set()
    for route, text in contents.items():
        if route.endswith('nut'):
            named = script_names(text)
        elif 'scripts/weapons/' in route:
            named = {value for key, value in _settings(text) if key not in profile()['weapon_settings']}
        else:
            continue
        found |= {known[name.casefold()] for name in named if name.casefold() in known}
    return sorted(found)


def asset_list(function, names, kind='asset'):
    """The lines of a script function that gives these names."""
    rows = ',\n'.join(f'\t\t{"$" * (kind == "asset")}"{name}"' for name in names)
    return [f'array<{kind}> function {function}()', '{', '\treturn [' + (f'\n{rows}\n\t]' if rows else ']'), '}']

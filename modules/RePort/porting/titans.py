"""The Titans of the source game, listed from its own data.

A Titan is a player class (.set) whose class is "titan", or an NPC type (aisettings) whose AIClass is a Titan class. Both can
be based on other files. Everything they name counts, also what only the campaign or only multiplayer uses ([$sp], [$mp]).
"""

from pathlib import PurePosixPath
import re

import weapon_config

PLAYERS = re.compile(r'scripts/players/mp/[^/]+\.set')
NPCS = re.compile(r'scripts/aisettings/[^/]+\.txt')
BASE = re.compile(r'^\s*#base\s+"([^"\r\n]+)"[^\r\n]*', re.M)
CHARACTER = {'bodymodel', 'armsmodel', 'cockpitmodel', 'defaultmodelname'}
MODEL = re.compile(r'models/.+\.mdl', re.I)


def _pairs(nodes):
    """(key, value) of every line at any depth, in order. A key can be there more than 1 time."""
    for node in nodes:
        if node.value is None:
            yield from _pairs(node.children)
        else:
            yield node.key.value.casefold(), node.value.value


def lines(route, read):
    """All (key, value) lines of a settings file, those of its oldest base first. A circle of bases ends at its first repeat."""
    out, seen = [], set()
    while route and route not in seen:
        seen.add(route)
        text = read(route)
        base = BASE.search(text)
        out[:0] = _pairs(weapon_config.parse_keyvalues(BASE.sub('', text)).nodes)
        route = base and str(PurePosixPath(route).with_name(base[1].casefold()))
    return out


def roster(names, read):
    """[{'id', 'kind': 'player' or 'npc', 'lines'}] of every Titan among these files. read(route) returns the text."""
    out = []
    for route in sorted(names):
        kind = 'player' if PLAYERS.fullmatch(route) else 'npc' if NPCS.fullmatch(route) else None
        if not kind:
            continue
        found = lines(route, read)
        key = 'class' if kind == 'player' else 'aiclass'
        if dict(found).get(key, '').casefold().startswith('titan'):
            out.append({'id': PurePosixPath(route).stem, 'kind': kind, 'lines': found})
    return out


def models(titans):
    """{model: names of the settings that use it}: bodies, arms, cockpits, gibs and hatches."""
    out = {}
    for titan in titans:
        for key, value in titan['lines']:
            if MODEL.fullmatch(value := re.sub(r'[\\/]+', '/', value).casefold()):
                out.setdefault(value, set()).add(key)
    return dict(sorted(out.items()))


def is_character(uses):
    """Whether the engine draws the model as a Titan or its first person parts. The others are objects, as gibs are."""
    return not CHARACTER.isdisjoint(uses)

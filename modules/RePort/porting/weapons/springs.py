"""The view kick springs of the source game in the list of the target game.

A weapon names its spring, and scripts/weapons/springs.txt says how stiff it is. The games use the same names for other springs:
a weapon that keeps its kick and gets the spring of the target game shakes the view. So a spring that is another one there comes
along under a name of its own, and the weapons of the target game keep theirs. The name tells only the spring and its values, so
mods that bring the same spring bring the same row, also from different games: the engine has few rows.
"""

import hashlib

import rut_paths  # noqa: F401  (finds the scripts of every module)
from pilots import config_edits
from weapon_config import parse_keyvalues

FILE = 'scripts/weapons/springs.txt'
SETTINGS = ('viewkick_spring', 'viewkick_spring_hot')
LIMIT = 128  # rows in the table of the engine
NAME_SIZE = 32  # bytes of a name in a row, with the 0 that ends it


def table(text):
    """{name in lower case: [name, {setting: [setting, value]}]}. Of 2 rows with 1 name the engine finds the first."""
    out = {}
    for root in parse_keyvalues(text).nodes:
        for node in root.children:
            if node.close is not None:
                out.setdefault(node.key.value.casefold(), [node.key.value, config_edits.block(node.children)])
    return out


def same(one, other):
    values = [{name: float(value) for name, (_, value) in row.items()} for row in (one, other)]
    return values[0] == values[1]


def own_name(key, row):
    """The name of a spring that the target game has as another one."""
    values = sorted((name, float(value)) for name, (_, value) in row.items())
    return f'{key}_{hashlib.sha256(repr(values).encode()).hexdigest()[:8]}'


def renamed(source, target):
    """{spring of the source game: its name in the target game} of those that the target game lacks or has as another spring."""
    out = {}
    for name, (key, row) in source.items():
        if name not in target or not same(row, target[name][1]):
            out[name] = own_name(key, row)
    return out


def brought(config, source_text, target_text):
    """(the settings of 1 weapon, the list of the target game) with the springs the weapon names, in its mods too, or None for a list
    that stays as it is."""
    source, target = table(source_text), table(target_text)
    wanted, places, waiting = {}, [], list(parse_keyvalues(config).nodes)
    while waiting:
        node = waiting.pop()
        waiting += node.children
        if node.value and node.key.value.casefold() in SETTINGS and (low := node.value.value.casefold()) in source:
            key, row = source[low]
            if low not in target or not same(row, target[low][1]):
                wanted[low] = own_name(key, row)
                places.append((node.value, wanted[low]))
    for token, name in sorted(places, key=lambda row: -row[0].start):
        config = f'{config[:token.start]}"{name}"{config[token.end:]}'
    return config, with_rows(target_text, source, wanted) if wanted else None


def with_rows(text, source, wanted):
    """The list of the target game with the springs in wanted {spring of the source game: new name} added."""
    have = table(text)
    if long := [name for name in wanted.values() if len(name.encode()) >= NAME_SIZE]:
        raise ValueError(f'The name of a spring has room for {NAME_SIZE - 1} characters: {", ".join(long)}')
    rows = {new: [new, source[name][1]] for name, new in sorted(wanted.items()) if new.casefold() not in have}
    if len(have) + len(rows) > LIMIT:
        raise ValueError(f'The game has room for {LIMIT} view kick springs, and this makes {len(have) + len(rows)}')
    (root,) = [node for node in parse_keyvalues(text).nodes if node.close is not None]
    newline = '\r\n' if '\r\n' in text else '\n'
    start = text.rfind('\n', 0, root.close) + 1
    added = newline.join('\n'.join(config_edits.lines(rows, 1)).split('\n')) + newline
    return text[:start] + added + text[start:]

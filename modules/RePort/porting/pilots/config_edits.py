"""Weapon settings of Titanfall 2 as 1 plain block, and our own edits on them, kept without any text of the source."""

import re

from weapon_config import parse_keyvalues, parse_weapon_config

ROOT = 'weapondata'
SUPPRESSED = '_resource_suppressed'


def block(nodes):
    """{key in lower case: [key, value or block]}. Like the engine, the first of a repeated key counts; blocks join."""
    out = {}
    for node in nodes:
        name = node.key.value.casefold()
        if node.close is None:
            out.setdefault(name, [node.key.value, node.value.value])
        elif name not in out:
            out[name] = [node.key.value, block(node.children)]
        elif isinstance(out[name][1], dict):
            join(out[name][1], block(node.children))
    return out


def join(own, below):
    """Add what own does not have."""
    for name, (key, value) in below.items():
        if name not in own:
            own[name] = [key, value]
        elif isinstance(value, dict) and isinstance(own[name][1], dict):
            join(own[name][1], value)
    return own


def flat(route, read):
    """The settings of a weapon file for multiplayer, with every #base file joined. read(route) gives a text."""
    seen = set()

    def one(name):
        if name.casefold() in seen:
            return {}
        seen.add(name.casefold())
        nodes = parse_keyvalues(read(name)).nodes
        own = block([n for n in nodes if n.key.value.casefold() == ROOT])
        own = own[ROOT][1] if own else {}
        for node in nodes:
            if node.key.value.casefold() == '#base':
                join(own, one(name.rpartition('/')[0] + '/' + node.value.value))
        return own

    own = one(route)
    own.pop('sp_base', None)
    for name, (key, value) in own.pop('mp_base', ['', {}])[1].items():
        if value != '<KEEP_DEFAULT>':
            own[name] = [key, value]
    return own


def values(tree):
    """Every value of the settings."""
    for _, value in tree.values():
        if isinstance(value, dict):
            yield from values(value)
        else:
            yield value


def edited(tree, words, change):
    """words {value: value} everywhere, then change {key: value, a block of changes, or None to remove}."""
    def swap(tree):
        return {name: [key, swap(value) if isinstance(value, dict) else words.get(value, value)] for name, (key, value) in tree.items()}

    def put(tree, change):
        for key, value in change.items():
            name = key.casefold()
            if value is None:
                tree.pop(name, None)
            elif isinstance(value, dict):
                if not isinstance(tree.get(name, ['', None])[1], dict):
                    tree[name] = [key, {}]
                put(tree[name][1], value)
            else:
                tree[name] = [tree.get(name, [key])[0], value]
        return tree

    return put(swap(tree), change)


def difference(old, new):
    """The change that makes new from old, both as trees."""
    out = {old[name][0]: None for name in old.keys() - new.keys()}
    for name, (key, value) in new.items():
        before = old.get(name, [key, None])[1]
        if isinstance(value, dict):
            part = difference(before if isinstance(before, dict) else {}, value)
            if part or not isinstance(before, dict):
                out[key] = part
        elif before != value:
            out[key] = value
    return dict(sorted(out.items()))


def draws(key):
    """Whether a setting is only seen, not part of how the weapon works."""
    key = key.casefold()
    return 'effect' in key or key.startswith('fx_')


def amped(name):
    return name.casefold().startswith('burn_mod') and not name.casefold().endswith(SUPPRESSED)


def with_suppressed(tree):
    """A copy of every amped mod without its effects, for a weapon with a silencer."""
    out = {name: [key, value] for name, (key, value) in tree.items()}
    if 'mods' in out:
        key, mods = out['mods']
        new = {name + SUPPRESSED: [mod + SUPPRESSED, {n: v for n, v in values.items() if not draws(n)}]
               for name, (mod, values) in mods.items() if amped(name)}
        out['mods'] = [key, {**mods, **new}]
    return out


def amped_config(own, words, source):
    """The user's weapon config with words {value: value}, the amped mods of the source game's config and their suppressed copies.

    Everything else of the file stays as it is, so the edits of other mods join these."""
    edits = []

    def swap(nodes):
        for node in nodes:
            if node.value is None:
                swap(node.children)
            elif node.value.value in words:
                edits.append((node.value.start, node.value.end, quote(words[node.value.value])))

    root = parse_weapon_config(own).weapon
    swap(root.children)
    theirs = source.get('mods', ['', {}])[1]
    for mod in (m for block in root.children if block.key.value.casefold() == 'mods' for m in block.children if amped(m.key.value)):
        values = theirs.get(mod.key.value.casefold(), ['', {}])[1]
        copy = []
        for node in mod.children:
            if node.value is None or draws(node.key.value):
                continue
            value = values.get(node.key.value.casefold(), ['', node.value.value])[1]
            if value != node.value.value:
                edits.append((node.value.start, node.value.end, quote(value)))
            copy.append(f'\t\t\t{quote(node.key.value)}\t{quote(value)}\n')
        edits.append((mod.close + 1, mod.close + 1, f'\n\t\t{quote(mod.key.value + SUPPRESSED)}\n\t\t{{\n{"".join(copy)}\t\t}}'))
    for start, end, new in sorted(edits, reverse=True):
        own = own[:start] + new + own[end:]
    return own


def labelled(value, known, words):
    """A '#KEY' as text when the user's game does not know the key: known {key}, words {key: text}, both in lower case."""
    key = value[1:].casefold()
    return words[key] if value.startswith('#') and key not in known and key in words else value


def translations(data):
    """{key in lower case: text} of a localization file."""
    text = data.decode('utf-16' if data[:2] in (b'\xff\xfe', b'\xfe\xff') else 'utf-8-sig', 'replace')
    return {k.casefold(): v.replace('\\"', '"') for k, v in re.findall(r'(?m)^[ \t]*"([^"\n]+)"[ \t]+"((?:\\.|[^"\\])*)"', text)}


def lines(tree, depth):
    pad = '\t' * depth
    for key, value in tree.values():
        if isinstance(value, dict):
            yield f'{pad}{quote(key)}\n{pad}{{'
            yield from lines(value, depth + 1)
            yield pad + '}'
        else:
            yield f'{pad}{quote(key)}\t{quote(value)}'


def text(tree, name='WeaponData'):
    return '\n'.join([name, '{', *lines(tree, 1), '}', ''])


def quote(value):
    return '"' + value.replace('\\', '\\\\').replace('"', '\\"') + '"'

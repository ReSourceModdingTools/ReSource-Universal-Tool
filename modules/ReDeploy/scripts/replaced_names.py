"""Which installed mods name something that a newer version of another mod has under a new name, or no longer has.

RUT names what it converts by its content, so a new version of a set can bring the same effect, widget or model under another name.
What the installed version holds and the new one does not is lost, unless another pak that the game loads has it too. The new name is
the one that is the same without its digest (effect_identity.undigested). How a text names an asset is in the profile (asset_texts).
"""

from pathlib import Path
import re

import rut_paths
import effect_names  # puts the folder with the next 2 on the path
import effect_identity
import sound_names
import universal_redeploy as redeploy

BETWEEN_QUOTES = re.compile(r'(?="([^"\n]+)")')


class Question(ValueError):
    """An install that waits for the user's word about other mods. value is what the answer of the worker says about it."""

    def __init__(self, rows, certain=True):
        rows = [row for row in rows if not row['made_by_rut']]
        self.value = {
            'option': '--other-mods', 'yes': 'update', 'no': 'keep', 'references': rows, 'lines': lines(rows, certain),
            'head': ('These mods use names that this install takes away:' if certain else
                     'These mods use names of what is installed now, and the new version can have other names for them:'),
            'ask': 'Change the names in these mods too? The old files are kept, and the history can put them back.\n\n'
                   'Yes: install and change them. No: install and leave these mods as they are. Cancel: install nothing.'}
        super().__init__(f'{self.value["head"]} ' + '; '.join(self.value['lines']) + '. Nothing was installed. Add --other-mods update to change '
                         'the names in these mods too (the old files are kept), or --other-mods keep to leave these mods as they are.')


def lines(rows, certain=True):
    """1 line for each name in a file."""
    places = {}
    for row in rows:
        places.setdefault((row['mod'], row['file'], row['old'], row['new'], row['line'] is None), []).append(row['line'])
    out = []
    for (mod, file, old, new, packed), at in places.items():
        where = '' if packed else f' line {", ".join(map(str, at))}'
        then = f'becomes {new}' if new else 'has no new name' if certain else 'can change'
        out.append(f'{mod}, {file}{where}: {old} {then}' + (', in a package: make this mod again' if packed else ''))
    return out


def written(kind, name):
    """The texts that can name an asset, in the order of the profile."""
    found = []
    for form in redeploy.PROFILE['asset_texts']['forms'].get(kind, ()):
        match = re.fullmatch(form['name'], name, re.I)
        found.append(form['text'].format(match[1]) if match else None)
    return found


def _source(name):
    """What the name of a converted asset says about the game it is from: the first 2 folders."""
    return name.casefold().split('/')[:2]


def successor(old, offered):
    """The name among offered that is old with another digest or in another folder. '' when none is, or when it could be several."""
    def ends(name):
        return effect_identity.undigested(name).casefold().split('/')[::-1]

    def alike(name):
        same = 0
        for a, b in zip(ends(old), ends(name)):
            if a != b:
                break
            same += 1
        return same

    scores = {name: alike(name) for name in offered}
    best = max(scores.values(), default=0)
    found = [name for name, score in scores.items() if best and score == best]
    if len(found) > 1:
        found = [name for name in found if _source(name) == _source(old)]
    return found[0] if len(found) == 1 else ''


def _named(rows):
    return {(row['type'], row['name'].casefold()) for row in rows}


def _decoded(path):
    raw = path.read_bytes()
    encoding = 'utf-16' if raw[:2] in (b'\xff\xfe', b'\xfe\xff') else 'latin-1'  # latin-1 keeps every byte that is not in a name
    return raw.decode(encoding), encoding


def _texts(folder):
    suffixes = redeploy.PROFILE['asset_texts']['files']
    return [path for path in redeploy._tree(folder) if path.suffix.casefold() in suffixes]


def _in_texts(folder, wanted, unread=None):
    """(file, line, text as written) of every whole name among wanted, outside comments. wanted: names in lower case."""
    for path in _texts(folder):
        try:
            text, _ = _decoded(path)
        except (OSError, UnicodeError) as error:
            if unread is None:
                raise
            unread[path] = str(error)
            continue
        if wanted.isdisjoint(BETWEEN_QUOTES.findall(text.casefold())):
            continue
        for start, _, _, name in sound_names.slots(path, text):
            if start is not None and name.casefold() in wanted:
                yield path.relative_to(folder).as_posix(), text.count('\n', 0, start) + 1, name


def _made_by_rut(mod, ids):
    return bool(mod['producers']) or mod['id'].casefold() in ids


def find(game, added, without=(), assets_only=False, unread=None, later=None):
    """Every place in another installed mod that names what this install takes away. Reads only.

    added: {folder below mods: path of the new version, or None when it is not made yet}. without: folders of mods that are made again
    next; their places go into the list later, when there is one. assets_only: the paks the new version does not have stay installed. unread: a dict that gets {file: cause} of the installed
    files that cannot be read, and the others are searched; a pak of the new version has to be readable. A row has mod, id, enabled, made_by_rut, file, line (None in a package), kind, old, new.
    """
    import package_listings
    import universal_bundled_mods as bundled
    import universal_tf2port as tf2port

    tools = tf2port.Tools()

    def listed(paks, failed=None):
        return package_listings.listed(rut_paths.HOST, paks, tools.list, tools.cache, failed) if paks else []

    added = {folder.casefold(): path for folder, path in dict(added).items()}
    generated = {redeploy.OVERRIDES['merge']['folder'].casefold(), redeploy.SHARED_AUDIO['folder'].casefold()}
    home = game / redeploy.MODS_DIR
    mods = [mod for mod in redeploy.scan(game)['mods'] if mod['valid'] and mod['folder'].casefold() not in generated]
    old = [mod for mod in mods if mod['folder'].casefold() in added]
    others = [mod for mod in mods if mod['folder'].casefold() not in added]
    if not old or not others:
        return []

    def loaded(mod):
        return redeploy._loaded_paks(home / mod['folder'], mod['paks'])

    def held(mod):
        return listed(loaded(mod), unread)

    def stays(mod):
        root = added[mod['folder'].casefold()]
        return [pak for pak in loaded(mod) if root and not (Path(root) / pak.relative_to(home / mod['folder'])).is_file()] if assets_only else []

    new = {folder: listed(redeploy._loaded_paks(Path(root), redeploy._paks(game, Path(root), ())[0])) for folder, root in added.items() if root}
    there = _named(row for rows in new.values() for row in rows) | _named(row for mod in old for row in listed(stays(mod), unread))
    gone, holders = {}, {}
    for mod in old:
        for row in held(mod):
            if (key := (row['type'], row['name'].casefold())) not in there:
                gone[key] = row
                holders.setdefault(key, set()).add(mod['folder'].casefold())
    if not gone:
        return []

    def renamed(key):
        """2 mods of a set can have the same old name with other content: the new version of the mod that held it goes first."""
        def among(folders):
            return successor(gone[key]['name'], {row['name'] for folder in folders for row in new.get(folder, ()) if row['type'] == key[0]})

        first = {among([folder]) for folder in holders[key]}
        return first.pop() if len(first) == 1 and '' not in first else among(new)
    own = {mod['folder']: held(mod) for mod in others}
    for mod in others:
        if mod['load_state'] == 'enabled':
            for key in _named(own[mod['folder']]):
                gone.pop(key, None)
    texts = {}
    for key, row in gone.items():
        for form, text in enumerate(written(key[0], row['name'])):
            if text:
                texts.setdefault(text.casefold(), (key, form))
    ids = {ident.casefold() for mod in bundled.catalog()[0].values() for ident in mod['mods']}
    leaves = {folder.casefold() for folder in without}
    guids = {row['guid']: key for key, row in gone.items()}
    effects = {row['name'] for key, row in gone.items() if key[0] == 'efct'}
    found = []
    for mod in (mod for mod in others if later is not None or mod['folder'].casefold() not in leaves):
        rows, root = own[mod['folder']], home / mod['folder']
        has = _named(rows)
        about = {'mod': mod['folder'], 'id': mod['id'], 'enabled': mod['load_state'] == 'enabled', 'made_by_rut': _made_by_rut(mod, ids)}
        for file, line, text in _in_texts(root, texts.keys(), unread):
            key, form = texts[text.casefold()]
            if key not in has:
                name = renamed(key)
                found.append((key, {**about, 'file': file, 'line': line, 'kind': key[0], 'old': text,
                                    'new': (written(key[0], name)[form] or '') if name else ''}))
        packed = {(row['package'], guids[guid]) for row in rows for guid in row.get('dependencies') or () if guid in guids}
        if effects:
            events = {row['package'] for row in rows if row['type'] in effect_names.MODELS}
            packed |= {(pak, ('efct', name.casefold())) for pak in events for name in effect_names.of_sequences(pak, effects)}
        for pak, key in sorted(packed):
            if key not in has:
                found.append((key, {**about, 'file': redeploy._short(pak, root), 'line': None, 'kind': key[0], 'old': gone[key]['name'],
                                    'new': renamed(key)}))
    if found:  # the game's own paks are many: only now it matters what they have
        stock = _named(listed(redeploy.game_paks(game), unread))
        found = [(key, row) for key, row in found if key not in stock]
    if later is not None:
        later += [row for _, row in found if row['mod'].casefold() in leaves]
    return [row for _, row in found if row['mod'].casefold() not in leaves]


def updated(path, names):
    """The bytes of a text with new names. names: {name in lower case: new name}. Only whole names outside comments change."""
    text, encoding = _decoded(path)
    out, last = [], 0
    for start, end, _, name in sound_names.slots(path, text):
        if start is not None and (new := names.get(name.casefold())):
            token = text[start:end]
            out += [text[last:start], token.replace(name, new)]
            last = end
    return ''.join([*out, text[last:]]).encode(encoding)


def update(game, txn, rows):
    """Give the mods of others the new names, inside the open transaction of the install. Returns the rows that were changed."""
    files, changed = {}, [row for row in rows if row['new'] and row['line'] is not None and not row['made_by_rut']]
    for row in changed:
        files.setdefault(f'{redeploy.MODS_DIR}/{row["mod"]}/{row["file"]}', {})[row['old'].casefold()] = row['new']
    for route, names in files.items():
        txn.change(route, updated(game / route, names), kept=True)
    return changed

"""Whether the particle effects of all enabled mods still have room in the game's table of effect names.

The game stops a map load with "String table ParticleEffectNames is full" when they have not. A mod needs a name for each effect that
its weapon settings, its scripts or the sequences of its models start. The same name in 2 mods counts once.
"""

import re
import sys
from pathlib import Path

import rut_paths

if str(rut_paths.ROOT / 'modules/RePort/porting') not in sys.path:
    sys.path.append(str(rut_paths.ROOT / 'modules/RePort/porting'))
import effect_registration  # noqa: E402

MODELS = {'mdl_', 'mseq'}
BLOCK = 1 << 24  # bytes read at once


def limit(game):
    """(names the table holds, label of a plugin that would raise it). A plugin counts when the game loads it and its file has the text."""
    import universal_replug as replug

    profile, layout = effect_registration.profile(), replug.Layout(game)
    rows = [row['names'] for row in profile['raised'] if layout.loads(row['plugin']) and (file := layout.target(row['plugin'])).is_file()
            and row['text'].encode() in file.read_bytes()]
    room = max([profile['names'], *rows])
    labels = {file.casefold(): info['label'] for info in replug.bundled_plugins()[0] for file in info['files']}
    more = max((row for row in profile['raised'] if row['names'] > room), key=lambda row: row['names'], default=None)
    return room, labels.get(more['plugin'].casefold(), more['plugin']) if more else ''


def of_sequences(pak, names):
    """The effects that sequences in this pak start. The options of such an event are '<effect> <how it is attached> ...'."""
    known, found = {name.casefold().encode(): name for name in names}, set()
    starts = {name[:name.find(b'/') + 1] or name[:4] for name in known}
    options = [re.compile(re.escape(start) + rb'[^\0 ]*(?= )') for start in starts]
    overlap, rest = max(map(len, known), default=0) + 1, b''
    with open(pak, 'rb') as file:
        while known and (block := file.read(BLOCK)):
            data = rest + block.lower()
            found |= {known[match[0]] for option in options for match in option.finditer(data) if match[0] in known}
            rest = data[-overlap:]
    return found


def of_mod(folder, paks, names):
    """The effects among names that the server registers for the mod in folder, with what the loaded paks of the mod hold."""
    known, found = {name.casefold(): name for name in names}, set()
    contents = {path.relative_to(folder).as_posix(): path.read_text(encoding='utf-8', errors='replace')
                for path in Path(folder).rglob('*') if path.suffix.casefold() in ('.txt', '.nut', '.gnut') and path.is_file()}
    for route, text in contents.items():
        found |= {known[name.casefold()] for name in effect_registration.by_game(route, text) if name.casefold() in known}
    found |= set(effect_registration.by_mod(contents, names))
    for pak in paks:
        found |= of_sequences(pak, names)
    return found


def needed(mods, rows):
    """{mod: effects it needs a name for}. mods: {name: (folder, paks it loads)}, rows: what is in those paks."""
    names = {row['name'] for row in rows if row['type'] == 'efct'}
    models = {Path(row['package']).resolve() for row in rows if row['type'] in MODELS}
    return {mod: of_mod(folder, [pak for pak in paks if Path(pak).resolve() in models], names) if names else set()
            for mod, (folder, paks) in mods.items()}


def message(used, room, plugin):
    """What to tell when used, {mod: its effects}, does not fit in a table with room names. Empty when it fits.

    plugin: one that would make room for more.
    """
    own = effect_registration.profile()['own_names']
    total = own + len({name.casefold() for names in used.values() for name in names})
    if total <= room:
        return ''
    largest = sorted(((len(names), mod) for mod, names in used.items() if names), key=lambda row: (-row[0], row[1]))
    return (f'The game would stop while it loads a map: it has room for {room} particle effect names and needs about {total} with these mods '
            f'({own} are its own). Most come from ' + ', '.join(f'{mod} ({count})' for count, mod in largest[:5]) + '. Turn off a mod '
            'you do not need' + (f', or install the newest {plugin} plugin, which makes room for more.' if plugin else '.'))


def check(game, mods, listed=None, unread=None):
    """Refuse a set of enabled mods with more effects than this game can name. mods: {name: (folder, paks it loads)}.

    unread: a dict that gets {pak: cause} of those that cannot be read, and the others are counted."""
    import package_listings
    import universal_tf2port as tf2port

    paks = list(dict.fromkeys(pak for _, own in mods.values() for pak in own))
    if listed is None:
        tools = tf2port.Tools()
        listed = lambda paks: package_listings.listed(rut_paths.HOST, paks, tools.list, tools.cache, unread)  # noqa: E731
    rows = listed(paks) if paks else []
    every = {'': {row['name'] for row in rows if row['type'] == 'efct'}}
    # What needs a name is a part of what the paks hold: it is looked up only when all of it would not fit.
    if not message(every, effect_registration.profile()['names'], ''):
        return
    room = limit(game)
    if message(every, *room) and (text := message(needed(mods, rows), *room)):
        raise ValueError(text)

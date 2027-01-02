"""Packs: 1 installed mod made of several parts (mods/packs.json).

Every part stays a mod of its own, in its own folder. A pack only shows them to the game as 1 mod:

    <packs dir>/parts/<pack>/<part>/...   the mod folder of each part as it was installed
    mods/<pack>/...                       the same files again as hard links, and the files all parts need 1 of together, combined
    mods/<pack>/pack.json                 what came from where

<packs dir> is packs.dir in the ReDeploy profile. It is beside mods and not in it: the game and every plugin that reads mods find
1 complete mod there and nothing else, so none of them has to know about packs.

flat() is the door for every change: inside it each part is at mods/<part> again with its own line in mods.vdf, so installing,
switching, combining and undoing work on parts exactly as they do on separate mods. When it ends the packs are made again.
A part is off: its files are not in the pack. A part that cannot be in a pack stays a mod of its own, with the cause.

    <packs dir>/packs.json    which packs are wanted. The only file a transaction holds: undoing it takes the packs apart
    <packs dir>/flat.vdf      mods.vdf with the parts, and packed.vdf: the one with the packs, as written
    <packs dir>/asleep.json   the parts that are off because their pack was switched off, and below WAITING the mods that are off
                              only because a mod they need is off
    <packs dir>/kept          files that somebody changed or added in a pack and that belong to no part
"""

import contextlib
import fnmatch
import functools
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path[:0] = [p for p in (str(ROOT / 'foundation/scripts'), str(Path(__file__).resolve().parent)) if p not in sys.path]
import rut_paths  # noqa: E402
import rut_scratch  # noqa: E402
import universal_mod_files as modfiles  # noqa: E402
from script_text import active_text  # noqa: E402
from universal_transactions import same_content, sha256, write_atomic  # noqa: E402

CATALOG = rut_paths.MODS / 'packs.json'
FORMAT = 'resource-mod-packs-v1'
RECEIPT, RECEIPT_FORMAT = 'pack.json', 'resource-mod-pack-v1'
WANTED, FLAT, PACKED, ASLEEP = 'packs.json', 'flat.vdf', 'packed.vdf', 'asleep.json'
PARTS, BUILDING, KEPT = 'parts', 'building', 'kept'
STREAMS = ('.starpak',)
WAITING = '*'  # no mod id, so no pack has it


def _redeploy():
    import universal_redeploy  # it uses this module too
    return universal_redeploy


class Apart(ValueError):
    """A part that cannot be in a pack."""

    def __init__(self, part, why):
        super().__init__(why)
        self.part = part


# ---------------------------------------------------------------- the data


@functools.lru_cache(maxsize=8)
def _catalog(file, stamp, _bundled):
    value = json.loads(Path(file).read_text(encoding='utf-8'))
    if value.get('format') != FORMAT:
        raise ValueError(f'{file} is not in the format {FORMAT}')
    taken, names, entries = {}, set(), rut_paths.mod_entries(Path(file).parent)
    for pack in value['packs']:
        for key in ('id', 'folder', 'label', 'about'):
            if not isinstance(pack.get(key), str) or not pack[key].strip():
                raise ValueError(f'{file}: a pack has no {key}')
        if error := modfiles.mod_id_error(pack['id']):
            raise ValueError(f"{file}: {pack['id']}: {error}")
        for name in (pack['id'].casefold(), pack['folder'].casefold()):
            if name in names:
                raise ValueError(f'{file}: {name} is used by 2 packs')
        names |= {pack['id'].casefold(), pack['folder'].casefold()}
        members, pack['absent'] = {}, []
        for part in pack['parts']:
            if 'bundled' in part:
                manifest = entries.get(part['bundled'])
                if not manifest:  # a part that this RUT does not have yet: its entry is all it needs here
                    pack['absent'].append(part['bundled'])
                    continue
                mod = json.loads(manifest.read_text(encoding='utf-8-sig'))
                rows = {ident: {'label': mod['label'], 'bundled': part['bundled']} for ident in mod['mods']}
            else:
                rows = {part['mod']: {'label': part.get('label', part['mod']), 'bundled': None}}
            for ident, row in rows.items():
                if taken.setdefault(ident.casefold(), pack['id']) != pack['id']:
                    raise ValueError(f"{file}: {ident} is in 2 packs, {taken[ident.casefold()]} and {pack['id']}")
                members.setdefault(ident.casefold(), {'id': ident, **row})
        pack['members'] = members
    value['needs'] = _needs(entries)
    return value


def _needs(entries):
    """{mod id, case folded: {id, label, needs: {label: [mod ids, case folded]}}} by the needs that the bundled mods declare."""
    mods = {name: json.loads(path.read_text(encoding='utf-8-sig')) for name, path in entries.items()}
    held = {name: [i.casefold() for i in mod.get('mods') or ()] for name, mod in mods.items()}
    return {ident.casefold(): {'id': ident, 'label': mod['label'], 'needs': {mods[n]['label']: held[n] for n in mod.get('needs') or () if held.get(n)}}
            for mod in mods.values() for ident in mod.get('mods') or ()}


def catalog(file=None):
    """packs.json, each pack with members: {casefold mod id: {id, label, bundled}} and absent: [bundled parts this RUT does not have].
    The game of a pack says whose content it is. One without works for the packs of every game, which may need nothing else."""
    file = Path(file or CATALOG)
    stamp = tuple((str(p), p.stat().st_mtime_ns) for p in [file, *rut_paths.mod_entries(file.parent).values()])
    return _catalog(str(file), stamp, file.parent)


# ---------------------------------------------------------------- where everything is


def _mods(game):
    return Path(game) / _redeploy().MODS_DIR


def mods_folder(game):
    return _mods(game)


def _home(game):
    return Path(game) / _redeploy().PACKS_DIR


def home_route(name):
    """The path of a file of the packs below the game folder, for a transaction."""
    return f'{_redeploy().PACKS_DIR}/{name}'


def _parts(mods):
    """The folder with the parts of every pack, for a mods folder. It is not below mods, so nothing that reads mods sees them."""
    return _home(Path(mods).parents[len(PurePosixPath(_redeploy().MODS_DIR).parts) - 1]) / PARTS


def _below(folder):
    return sorted(folder.iterdir()) if folder.is_dir() else []


def parts_folder(mods, pack):
    """The folder with the parts of the pack in mods/<pack>."""
    return _parts(mods) / pack


def _json(path, default):
    try:
        return json.loads(path.read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return default


def wanted(game):
    """The ids of the packs this game has."""
    return list(_json(_home(game) / WANTED, {}).get('packs', []))


def _receipt(folder):
    value = _json(folder / RECEIPT, {})
    return value if isinstance(value, dict) and value.get('format') == RECEIPT_FORMAT and (_parts(folder.parent) / folder.name).is_dir() else None


def composed(mods):
    """{folder: receipt} of the packs below a mods folder."""
    mods = Path(mods)
    found = {p.parent.name: _receipt(p.parent) for p in sorted(mods.glob('*/' + RECEIPT))} if mods.is_dir() else {}
    return {name: row for name, row in found.items() if row}


def inside(mods):
    """{part folder, case folded: pack folder} of the packs that stand in a mods folder without their parts, as when only mods was copied
    from another game. Such a pack is 1 mod that holds what its parts hold, so none of them may stand beside it."""
    found = {}
    for path in sorted(Path(mods).glob('*/' + RECEIPT)):
        row = _json(path, {})
        if isinstance(row, dict) and row.get('format') == RECEIPT_FORMAT and not _receipt(path.parent):
            found.update({part['folder'].casefold(): path.parent.name for part in row.get('parts', []) if part.get('on')})
    return found


def entries(mods):
    """What a mods folder holds with every pack taken apart: {name: path}, in the order the game would load them."""
    mods = Path(mods)
    if not mods.is_dir():
        return {}
    packs = composed(mods)
    out = {p.name: p for p in mods.iterdir() if p.name not in packs}
    for name in packs:
        for part in _below(parts_folder(mods, name)):
            out.setdefault(part.name, part)  # a folder of that name beside the pack was written later
    return dict(sorted(out.items(), key=lambda row: row[0].upper()))


def with_parts(game, names):
    """These mods by id, with a pack (by its id or its folder name) as the parts it holds."""
    held = {name.casefold(): [p['id'] for p in row['parts']] for folder, row in composed(_mods(game)).items() for name in (row['id'], folder)}
    return [ident for name in names for ident in held.get(name.casefold(), [name])]


def folder(game, name):
    """Where the mod that was installed as mods/<name> is now."""
    mods, name = _mods(game), str(name)
    if not (mods / name).is_dir():
        for pack in composed(mods):
            if (place := _parts(mods) / pack / name).is_dir():
                return place
    return mods / name


def real(game, route):
    """Where the file or folder that was installed as route (below the game folder) is now."""
    parts = PurePosixPath(str(route).replace('\\', '/')).parts
    if len(parts) < 2 or parts[0].casefold() != _redeploy().MODS_DIR.casefold():
        return Path(game, *parts)
    return folder(game, parts[1]).joinpath(*parts[2:])


def route(mods, path):
    """The path of a file below mods as it is with every pack taken apart. It may be the file of a part."""
    path, parts = Path(path), _parts(mods)
    inside = path.relative_to(parts).parts[1:] if path.is_relative_to(parts) else path.relative_to(mods).parts
    return PurePosixPath(*inside).as_posix()


# ---------------------------------------------------------------- mods.vdf


def _read(path):
    return path.read_bytes() if path.is_file() else None


def _said(raw):
    redeploy = _redeploy()
    return redeploy._status_values(redeploy.decoded(raw)) if raw else {}


def _flat_status(game):
    """(mods.vdf with the parts, parts asleep by pack): as it was before the packs, with every switch since."""
    redeploy, home = _redeploy(), _home(game)
    asleep = _json(home / ASLEEP, {})
    now, flat, packed = _read(_mods(game) / redeploy.STATUS_LIST), _read(home / FLAT), _read(home / PACKED)
    if flat is None:
        return now, asleep
    flat = flat or None  # an empty file: there was no list
    text, values, before = redeploy.decoded(flat) if flat else None, _said(now), _said(packed)
    for ident in _unlisted(game, text) if text is not None else ():
        text = redeploy.status_text(text, ident, True)
    if now == packed:
        return redeploy._encode_like(flat, text) if text is not None else None, asleep
    packs = {p['id'].casefold(): p for p in catalog()['packs']}
    on = lambda value: value in ('', None) or redeploy.switched_on(value)  # noqa: E731
    for ident, value in values.items():
        if value == before.get(ident):
            continue
        if ident not in packs:
            text, asleep = _switch_mod(text, asleep, ident, on(value))
        elif ident in before and on(value) != on(before[ident]):
            text, asleep = _switch(text, asleep, packs[ident], on(value))
    return redeploy._encode_like(flat or b'', text) if text is not None else None, asleep


def _unlisted(game, text):
    """The ids of parts that mods.vdf with the parts does not name, as of a part that was copied in by hand. The game switches a mod on that
    its list does not name, and lists it; it never lists a part, so that is done here: pack, merge and install then see the same mods."""
    redeploy, mods = _redeploy(), _mods(game)
    values, out = redeploy._status_values(text), []
    for pack in composed(mods):
        for part in _below(parts_folder(mods, pack)):
            try:
                ident = redeploy._settings(part)[0].get(redeploy.ID_KEY.casefold()) or ''
            except (OSError, ValueError, IndexError):
                continue  # the list of mods reports it
            if ident and ident.casefold() not in values:
                out.append(ident)
    return out


def _switch(text, asleep, pack, enabled):
    """Switch every part of a pack. On: those that were on when the pack went off, or all when none is known."""
    redeploy = _redeploy()
    values, asleep = redeploy._status_values(text), dict(asleep)
    listed = [m for key, m in pack['members'].items() if key in values]
    waiting = {i.casefold() for i in asleep.get(WAITING, ())}
    on = [m['id'] for m in listed if redeploy.switched_on(values[m['id'].casefold()]) or m['id'].casefold() in waiting]
    if enabled:
        change = [] if on else asleep.get(pack['id']) or [m['id'] for m in listed]
        asleep.pop(pack['id'], None)
    else:
        change = on
        if on:
            asleep[pack['id']] = on
    return _with_needs(text, asleep, change, enabled)


def _switch_mod(text, asleep, ident, enabled):
    return _with_needs(text, asleep, [ident], enabled)


def _with_needs(text, asleep, change, enabled):
    """Switch these mods, and with them what needs them: a mod with a need that is installed and off cannot work, its scripts name
    what is not there. So it is off as long as that need is, and on again with it."""
    redeploy, asleep = _redeploy(), dict(asleep)
    for ident in change:
        text = redeploy.status_text(text, ident, enabled)
    values, needs = redeploy._status_values(text), catalog()['needs']
    state = {ident: redeploy.switched_on(value) for ident, value in values.items()}
    changed = {i.casefold() for i in change}
    waiting = {i.casefold() for i in asleep.pop(WAITING, ())} & state.keys() - changed
    state.update(dict.fromkeys(waiting, True))
    wait = set()
    while lost := [i for i, on in state.items() if on and i in needs and _off(needs[i], state)]:
        wait.update(lost)
        state.update(dict.fromkeys(lost, False))
    for ident in sorted(wait | waiting):
        text = redeploy.status_text(text, needs[ident]['id'] if ident in needs else ident, state[ident])
    if wait:
        asleep[WAITING] = sorted(needs[i]['id'] for i in wait)
    return text, asleep


def _off(row, state):
    """The labels of the needs that are installed and off."""
    return [label for label, mods in row['needs'].items() if any(state.get(m) is False for m in mods)]


def waits(text, asleep):
    """{mod id: text} of the mods that are off because of a need, after switch()."""
    redeploy, needs = _redeploy(), catalog()['needs']
    state = {ident: redeploy.switched_on(value) for ident, value in redeploy._status_values(text).items()}
    return {i: f"{needs[i.casefold()]['label']} is off as long as {' and '.join(_off(needs[i.casefold()], state))} is off, which it needs"
            for i in asleep.get(WAITING, ()) if i.casefold() in needs}


def status(game):
    """The bytes of mods.vdf as it is with every pack taken apart."""
    return _flat_status(game)[0]


def switch(game, text, ident, pack, enabled):
    """(status list text, asleep.json as it was, as it will be) with a mod, or a pack, switched, and what needs it. Inside flat()."""
    before = _json(_home(game) / ASLEEP, {})
    text, asleep = _switch(text, before, pack, enabled) if pack else _switch_mod(text, before, ident, enabled)
    return text, before, asleep


def holds(game, ident):
    """Whether a mod is, or will be when flat() ends, a part of a pack."""
    have = set(wanted(game))
    return any(p['id'] in have and str(ident).casefold() in p['members'] for p in catalog()['packs'])


def named(ident):
    """The pack with this id or folder name, or None."""
    key = str(ident).casefold()
    return next((p for p in catalog()['packs'] if key in (p['id'].casefold(), p['folder'].casefold())), None)


# ---------------------------------------------------------------- what a pack holds


def _files(root, leave_out):
    out = {}
    for base, folders, names in os.walk(root):
        folders[:] = sorted(f for f in folders if not f.startswith('.'))
        for name in sorted(names):
            if not any(fnmatch.fnmatch(name.casefold(), shape) for shape in leave_out):
                path = Path(base, name)
                out[path.relative_to(root).as_posix()] = path
    return out


def _rows(game, leave_out):
    """The installed mods with every pack taken apart, in load order."""
    redeploy = _redeploy()
    values, rows, used = _said(status(game)), [], {}
    for name, root in entries(_mods(game)).items():
        if name.startswith('.') or not (root / redeploy.SETTINGS_FILE).is_file():
            continue
        row = {'folder': name, 'root': root, 'problem': None, 'id': '', 'priority': 0, 'files': _files(root, leave_out)}
        try:
            fields, problems, _, playlists, _ = redeploy._settings(root)
            row['id'] = fields.get(redeploy.ID_KEY.casefold(), '')
            text = (fields.get(redeploy.OVERRIDES['priority_key'].casefold()) or str(redeploy.OVERRIDES['default_priority'])).strip()
            row['priority'] = int(text)
            if playlists:
                row['problem'] = 'Its paks are only for some playlists, and the game reads that once per mod'
            if problems:
                row['problem'] = '; '.join(problems)
        except (OSError, ValueError, IndexError) as error:
            row['problem'] = f'{redeploy.SETTINGS_FILE} cannot be read: {error}'
        key = redeploy.normalized_id(row['id'])
        if key and key in used:
            row['problem'] = f'{used[key]} has the same id'
        used.setdefault(key, name)
        if any(PurePosixPath(rel).name.casefold() == redeploy.SETTINGS_FILE.casefold() and '/' in rel for rel in row['files']):
            row['problem'] = 'It has another mod in its folder'
        value = values.get(row['id'].casefold())
        row['on'] = value is None or redeploy.switched_on(value)
        rows.append(row)
    return rows


def _same(a, b):
    return a.samefile(b) or (a.stat().st_size == b.stat().st_size and sha256(a) == sha256(b))


def _listed(game, rows):
    """(GUIDs the paks of each mod have, GUIDs they need) by folder, and a text when the program that reads paks is not there."""
    import universal_tf2port as tf2port
    redeploy, paks = _redeploy(), {}
    for row in rows:
        if row['on'] and not row['problem']:
            paks[row['folder']] = redeploy._loaded_paks(row['root'], redeploy._paks(Path(game), row['root'], ())[0])
    paks = {name: found for name, found in paks.items() if found}
    if not paks:
        return {}, None
    try:
        lists, failed = tf2port.readable_lists(tf2port.Tools(), [p for found in paks.values() for p in found])
        unread = 'The load order was checked without these packages, which cannot be read: ' + ', '.join(p.name for p in failed) if failed else None
        return {name: tf2port._pak_assets([lists[p] for p in found if p in lists]) for name, found in paks.items()}, unread
    except (OSError, ValueError, RuntimeError, KeyError) as error:
        return {}, f'The load order of the assets could not be checked: {error}'


def _late(rows, assets, left):
    """{folder: cause} of parts that a pack would load before the mod whose assets they need, or after one that needs theirs.
    The game never waits for a later pak. What already came too late before is not changed by a pack."""
    place = {r['folder']: ((r['pack']['folder'] if r['pack'] else r['folder']).upper(), r['folder'].upper()) for r in rows}
    in_pack = {r['folder'] for r in rows if r['pack']}
    owners = {}
    for name, (own, _) in assets.items():
        for guid in own:
            owners.setdefault(guid, []).append(name)
    for name, (_, needed) in assets.items():
        for guid in needed:
            before = [o for o in owners.get(guid, ()) if o.upper() < name.upper()]
            if before and not any(place[o] < place[name] for o in owners[guid]):
                for one in (name, before[0]):
                    if one in in_pack and one not in left:
                        other = before[0] if one == name else name
                        return {one: f'The game would load it {"before" if one == name else "after"} {other}, ' + ('whose assets it needs' if one == name else 'which needs its assets')}
    return {}


def plan(game, ids=None):
    """What each wanted pack would hold. Changes nothing, and works with the packs made or taken apart.

    Returns [{pack, parts, left_out: {folder: cause}, links: {route in the pack: path}, texts: {route: text}, notes}]."""
    data = catalog()
    ids = {i.casefold() for i in (wanted(game) if ids is None else ids)}
    packs = [p for p in data['packs'] if p['id'].casefold() in ids]
    rows = _rows(game, [shape.casefold() for shape in data['leave_out']])
    pack_of = {key: p for p in packs for key in p['members']}
    left = {r['folder']: r['problem'] for r in rows if r['problem'] and r['id'].casefold() in pack_of}
    taken = {name.casefold(): name for name in entries(_mods(game))}
    for row in rows:
        mine = pack_of.get(row['id'].casefold())
        if mine and mine['folder'].casefold() in taken:
            left.setdefault(row['folder'], f'The pack needs the folder mods/{mine["folder"]}, and mods/{taken[mine["folder"].casefold()]} is there already')
    assets, unchecked = _listed(game, rows) if packs else ({}, None)
    while True:
        for row in rows:
            row['pack'] = pack_of.get(row['id'].casefold()) if row['folder'] not in left else None
        try:
            out = [_plan(data, pack, rows) for pack in packs]
        except Apart as error:
            left[error.part['folder']] = str(error)
            continue
        for value in out:
            value['left_out'] = {r['folder']: left[r['folder']] for r in rows
                                 if r['folder'] in left and pack_of.get(r['id'].casefold()) is value['pack']}
        if late := _late(rows, assets, left):
            left.update(late)
            continue
        if unchecked and out:
            out[0]['notes'].append(unchecked)
        return [value for value in out if value['parts'] or value['left_out']]


def _plan(data, pack, rows):
    redeploy = _redeploy()
    parts = [r for r in rows if r['pack'] is pack]
    on = [r for r in parts if r['on']]
    links, texts, notes, groups, owners = {}, {}, [], {}, {}
    priority = max((r['priority'] for r in on), default=redeploy.OVERRIDES['default_priority'])
    over = redeploy.OVERRIDES_DIR.casefold() + '/'
    paks = redeploy.PAKS_DIR.casefold() + '/'
    claims = {}
    for row in rows:
        for rel, path in row['files'].items():
            if row['on'] or not (row['pack'] or rel.casefold().startswith(over)):  # the game also reads loose files of a mod that is off
                claims.setdefault(rel.casefold(), []).append((row, path))

    def link(row, rel, path):
        key = rel.casefold()
        if key in owners and not _same(links[owners[key][1]], path):
            raise Apart(row, f'{rel} is another file in {owners[key][0]["folder"]}, and a mod can only have 1')
        if key not in owners:
            owners[key] = (row, rel)
            links[rel] = path

    for row in on:
        for rel, path in row['files'].items():
            key = rel.casefold()
            if key in (redeploy.SETTINGS_FILE.casefold(), RECEIPT):
                continue
            if key == redeploy.SCRIPT_LIST.casefold():
                groups.setdefault((rel, 'scripts'), []).append((row, path))
                continue
            how = next((rule['how'] for rule in data['combine'] if fnmatch.fnmatch(key, rule['files'].casefold())), None)
            if how:
                groups.setdefault((next((g for g, _ in groups if g.casefold() == key), rel), how), []).append((row, path))
                continue
            if any(fnmatch.fnmatch(key, shape.casefold()) for shape in data['one_per_mod']):
                link(row, redeploy._renamed(rel, row['folder'], pack['folder']), path)
                continue
            if key.startswith(paks):
                link(row, rel, path)
                if path.suffix.casefold() in STREAMS:  # a pak names its stream file with the mod folder it was made for
                    link(row, f'{redeploy.MODS_DIR}/{row["folder"]}/{rel}', path)
                continue
            changed = key.startswith(over)
            group = claims[key]
            best = max(group, key=lambda c: (c[0]['priority'], c[0]['id'].casefold())) if changed else group[0]
            if best[0] is row:
                links[rel], owners[key] = path, (row, rel)
                for other, place in group:
                    if other['pack'] is None and other is not row and not _same(path, place):
                        first = (priority, pack['id'].casefold()) > (other['priority'], other['id'].casefold()) if changed else (
                            pack['folder'].upper() < other['folder'].upper())
                        if not first:
                            notes.append(f'{rel}: the game now takes the file of {other["folder"]} instead of the one of {row["folder"]}')
                continue
            other, place = best
            if other['pack'] is not None:
                if other['pack'] is pack and not changed and not _same(path, place):
                    notes.append(f'{rel}: {other["folder"]} and {row["folder"]} have a different one; the game takes the one of {other["folder"]}, as before')
                continue
            ahead = (priority, pack['id'].casefold()) > (other['priority'], other['id'].casefold()) if changed else (
                pack['folder'].upper() < other['folder'].upper())
            if not ahead:
                link(row, rel, path)
    for (rel, how), sources in groups.items():
        text = COMBINE[how](pack, sources)
        texts[rel] = text
    if any(how == 'scripts' for _, how in groups):
        name, text = _start_script(pack, on)
        texts[f'{redeploy.SCRIPT_ROOT}/{name}'] = text
        rel = next(r for r, how in groups if how == 'scripts')
        texts[rel] += '\n' + modfiles.scripts_rson([(' || '.join(modfiles.CALLBACK_PREFIX), [name])])
    texts[redeploy.SETTINGS_FILE] = _settings_text(data, pack, on, priority)
    return {'pack': pack, 'parts': parts, 'on': on, 'links': links, 'texts': texts, 'notes': notes}


# ---------------------------------------------------------------- combining


def _blocks(text):
    return [(when, names.split()) for when, names in
            re.findall(r'When\s*:\s*"([^"]*)"\s*Scripts\s*:\s*\[([^\]]*)\]', modfiles.strip_comments(text), re.I)]


def _scripts(pack, sources):
    redeploy, seen, out = _redeploy(), set(), []
    for _, path in sources:
        for when, names in _blocks(redeploy._text(path)):
            sides = frozenset(s for s in modfiles.CALLBACK_PREFIX if modfiles.condition(when, {s: True}))
            fresh = [n for n in names if (sides, n.casefold()) not in seen]
            seen |= {(sides, n.casefold()) for n in names}
            out.append((when, fresh))
    return modfiles.scripts_rson(out, separator='\n')


def _start_script(pack, parts):
    """The start functions the game looks for in the pack: each calls the ones its parts have."""
    redeploy = _redeploy()
    name = f'resource_start_{modfiles.normalized_mod_id(pack["id"]).casefold()}.gnut'
    lines = [f'// {pack["label"]}: the game calls 1 start function per mod and side. These call the one of each part.']
    for side in modfiles.CALLBACK_PREFIX:
        calls = []
        for part in parts:
            listing = next((p for rel, p in part['files'].items() if rel.casefold() == redeploy.SCRIPT_LIST.casefold()), None)
            if not listing:
                continue
            ident = part['id']
            call = modfiles.mod_init_callback(ident, side)
            defined = re.compile(r'\bfunction\s+' + re.escape(call) + r'\s*\(')
            sources = [redeploy._text(part['root'] / redeploy.SCRIPT_ROOT / s) for s in modfiles.listed_scripts(redeploy._text(listing), side)
                       if (part['root'] / redeploy.SCRIPT_ROOT / s).is_file()]
            found = [dev for dev in (False, True) if any(defined.search(active_text(s, {side: True, 'DEV': dev})) for s in sources)]
            if not found:
                continue
            row = [f'\tprint( "[{pack["label"]}] {ident} starts\\n" )', f'\t{call}()']
            calls += row if len(found) == 2 else [f'#if {"DEV" if found[0] else "!DEV"}', *row, '#endif']
        own = modfiles.mod_init_callback(pack['id'], side)
        lines += [f'#if {side}', f'global function {own}', f'void function {own}()', '{', *calls, '}', '#endif']
    return name, '\n'.join(lines) + '\n'


def _arrays(pack, sources):
    out = {}
    for _, path in sources:
        for key, items in _redeploy()._rson_arrays(path).items():
            rows = out.setdefault(key, [])
            rows += [i for i in items if i.casefold() not in {r.casefold() for r in rows}]
    return ''.join(f'{key}:\n[\n' + ''.join(f'    {i}\n' for i in items) + ']\n' for key, items in out.items())


def _lines(pack, sources):
    rows = [line for _, path in sources for line in _redeploy()._text(path).splitlines() if line.strip()]
    return ''.join(line + '\n' for line in dict.fromkeys(rows))


def _json_text(pack, sources):
    out = {}
    for row, path in sources:
        try:
            value = json.loads(_redeploy()._text(path))
        except ValueError as error:
            raise Apart(row, f'{path.name} is not valid JSON: {error}') from error
        for key, item in value.items():
            if isinstance(item, list) and isinstance(out.get(key, []), list):
                out[key] = [*out.get(key, []), *(i for i in item if i not in out.get(key, []))]
            elif out.setdefault(key, item) != item:
                raise Apart(row, f'{path.name} says something else about "{key}" than the other parts')
    return json.dumps(out, indent=2, ensure_ascii=False) + '\n'


COMBINE = {'scripts': _scripts, 'arrays': _arrays, 'lines': _lines, 'json': _json_text}


def _settings_text(data, pack, parts, priority):
    """mod.vdf of a pack: its own name, and every list of its parts."""
    redeploy, lists = _redeploy(), {}
    for part in parts:
        for entry in redeploy._kv(part['root'] / redeploy.SETTINGS_FILE)[0].children:
            if entry.value is None:
                name, rows = lists.setdefault(entry.key.casefold(), (entry.key, {}))
                for child in entry.children:
                    rows.setdefault((child.key.casefold(), child.condition), child)
    fields = {'id': pack['id'], 'name': pack['label'], 'author': data['author'], 'version': data['version'], 'description': pack['about']}
    if priority != redeploy.OVERRIDES['default_priority']:
        fields[redeploy.OVERRIDES['priority_key']] = priority
    text = modfiles.mod_vdf(fields)

    def write(entry, depth):
        pad, after = '    ' * depth, f' {entry.condition}' if entry.condition else ''
        if entry.value is not None:
            return f'{pad}{modfiles.kv_quote(entry.key)} {modfiles.kv_quote(entry.value)}{after}\n'
        return f'{pad}{modfiles.kv_quote(entry.key)}{after}\n{pad}{{\n' + ''.join(write(c, depth + 1) for c in entry.children) + pad + '}\n'

    body = ''.join(f'\n    {modfiles.kv_quote(name)}\n    {{\n' + ''.join(write(c, 2) for c in rows.values()) + '    }\n'
                   for name, rows in lists.values() if rows)
    return text[:text.rindex('}')] + body + '}\n'


# ---------------------------------------------------------------- making and taking apart


def as_json(value):
    return (json.dumps(value, indent=2, ensure_ascii=False) + '\n').encode()


def _put(path, data):
    if data is None:
        path.unlink(missing_ok=True)
    elif _read(path) != data:
        path.parent.mkdir(parents=True, exist_ok=True)
        write_atomic(path, data)


def _check(stage, value):
    """Refuse a pack that lacks something its own lists name."""
    redeploy = _redeploy()
    if problems := redeploy._settings(stage)[1]:
        raise ValueError('; '.join(problems))
    lost = [rel for rel, path in value['links'].items() if not (stage / rel).is_file() or (stage / rel).stat().st_size != path.stat().st_size]
    for part in value['on']:
        for listing in part['root'].glob(f'{redeploy.PAKS_DIR}/*/{redeploy.PAKS["preload_list"]}'):
            names = redeploy._rson_arrays(stage / listing.relative_to(part['root'])).get(redeploy.PAKS['preload_key'], [])
            lost += [n for n in redeploy._rson_arrays(listing).get(redeploy.PAKS['preload_key'], []) if n not in names]
    if lost:
        raise ValueError('The pack would lack ' + ', '.join(lost[:5]) + (f' and {len(lost) - 5} more' if len(lost) > 5 else ''))


def _make(game, value):
    """Put 1 pack in place of its parts. What fails leaves the parts as they were."""
    mods, pack = _mods(game), value['pack']
    target, stage, parts = mods / pack['folder'], _home(game) / BUILDING / pack['folder'], _parts(mods) / pack['folder']
    if target.exists():
        raise ValueError(f'mods/{pack["folder"]} is there already and is not this pack')
    moved = []
    try:
        if stage.exists():  # what an ended run left
            rut_scratch.remove(stage)
        rut_scratch.link_files([(path, stage / rel) for rel, path in value['links'].items()], f'pack {pack["label"]}')
        for rel, text in value['texts'].items():
            (stage / rel).parent.mkdir(parents=True, exist_ok=True)
            (stage / rel).write_bytes(modfiles.file_bytes(rel, text))
        _check(stage, value)
        source = {path: f'{row["folder"]}/{rel}' for row in value['on'] for rel, path in row['files'].items()}
        receipt = {
            'format': RECEIPT_FORMAT, 'id': pack['id'], 'label': pack['label'],
            'parts': [{'folder': r['folder'], 'id': r['id'], 'label': pack['members'][r['id'].casefold()]['label'],
                       'bundled': pack['members'][r['id'].casefold()]['bundled'], 'on': r['on']} for r in value['parts']],
            'left_out': value['left_out'], 'notes': value['notes'],
            'links': {rel: source[path] for rel, path in value['links'].items()},
            'stamps': {rel: _stamp(stage / rel) for rel in value['links']},  # tells later which side of a link was changed
            'made': {rel: sha256(stage / rel) for rel in value['texts']},
        }
        (stage / RECEIPT).write_bytes(as_json(receipt))
        parts.mkdir(parents=True)
        for row in value['parts']:
            rut_scratch.publish(row['root'], parts / row['folder'])
            moved.append(row)
        rut_scratch.publish(stage, target)
    except BaseException:
        for row in moved:
            rut_scratch.publish(parts / row['folder'], row['root'])
        _drop_empty(parts, parts.parent)
        shutil.rmtree(stage, ignore_errors=True)
        raise


def compose(game):
    """Make the wanted packs. Returns {packs: [...], warnings: [...]}. A pack that fails stays as separate mods."""
    redeploy, mods, home = _redeploy(), _mods(game), _home(game)
    out = {'packs': [], 'warnings': []}
    if not wanted(game):
        for name in (FLAT, PACKED, ASLEEP):
            _put(home / name, None)
        _drop_empty(home / BUILDING, home / PARTS, home)
        return out
    values = plan(game)
    raw = _read(mods / redeploy.STATUS_LIST)
    _put(home / FLAT, raw or b'')
    _put(home / PACKED, raw)  # until the packs are there
    text = redeploy.decoded(raw) if raw else None
    for value in values:
        pack = value['pack']
        out['warnings'] += [f'{pack["label"]}: {name} stays a mod of its own. {why}' for name, why in value['left_out'].items()]
        if not value['parts']:
            continue
        try:
            _make(game, value)
        except (OSError, ValueError) as error:
            out['warnings'].append(f'{pack["label"]} stays as separate mods. {error}')
            continue
        out['warnings'] += [f'{pack["label"]}: {note}' for note in value['notes']]
        for part in value['parts'] if text else ():
            text = re.sub(r'^[ \t]*"' + re.escape(part['id']) + r'"[ \t]+"[^"\r\n]*"[ \t]*(?:\r?\n|$)', '', text, flags=re.M | re.I)
        text = redeploy.status_text(text, pack['id'], bool(value['on']))
        out['packs'].append(_shown(value))
    data = redeploy._encode_like(raw or b'', text) if text is not None else None
    _put(mods / redeploy.STATUS_LIST, data)
    _put(home / PACKED, data)
    _drop_empty(home / BUILDING)
    return out


def _shown(value):
    members = value['pack']['members']
    return {'id': value['pack']['id'], 'folder': value['pack']['folder'], 'label': value['pack']['label'],
            'parts': [{'folder': r['folder'], 'id': r['id'], 'label': members[r['id'].casefold()]['label'], 'on': r['on']} for r in value['parts']],
            'left_out': value['left_out'], 'notes': value['notes'], 'files': len(value['links']), 'combined': sorted(value['texts'])}


def _drop_empty(*folders):
    for path in folders:
        with contextlib.suppress(OSError):
            path.rmdir()


def _keep(game, pack, rel, path, warnings, why):
    place = _home(game) / KEPT / pack / rel
    number = 1
    while place.exists():
        number += 1
        place = _home(game) / KEPT / f'{pack} {number}' / rel
    place.parent.mkdir(parents=True, exist_ok=True)
    rut_scratch.publish(path, place)
    warnings.append(f'{pack}: {why}. It is kept as {place.relative_to(Path(game)).as_posix()}')


def _stamp(path):
    found = path.stat()
    return [found.st_size, found.st_mtime_ns]


def _settle(game, name, rel, path, source, made, warnings):
    """A file of a pack and the file of its part are 1 file until somebody changes either. The changed one counts. made: the
    size and time of the file when the pack was made, None in a pack made before they were noted."""
    part, there = f'{source.relative_to(_parts(_mods(game)) / name).as_posix()}', source.is_file()
    if there and same_content(path, source):
        return
    if made and _stamp(path) == made:  # only the part was changed
        warnings.append(f'{name}: {part} was {"changed" if there else "taken out"} in the part, so the older {rel} of the pack goes')
        return
    if there and not (made and _stamp(source) == made):  # both were changed, or nothing tells which one: the newer counts
        newer = path.stat().st_mtime_ns > source.stat().st_mtime_ns
        why = (f'{rel} of the pack and {part} of the part are different' + (' and both were changed' if made else '')
               + f'. The newer one, of the {"pack" if newer else "part"}, is used')
        _keep(game, name, rel, source if newer else path, warnings, why)
        if not newer:
            return
    source.parent.mkdir(parents=True, exist_ok=True)
    rut_scratch.replace(path, source)


def _edits(game, name, root, receipt, warnings):
    """Files that somebody changed or added in a pack: a change of a part's file goes into the part, the rest is kept aside."""
    for path in sorted(p for p in root.rglob('*') if p.is_file()):
        rel = path.relative_to(root).as_posix()
        if rel == RECEIPT:
            continue
        if rel in receipt['links']:
            source = _parts(_mods(game)) / name / receipt['links'][rel]
            _settle(game, name, rel, path, source, receipt.get('stamps', {}).get(rel), warnings)
        elif rel not in receipt['made'] and rel in catalog().get('while_playing', ()):
            path.unlink()  # a plugin writes it for 1 run of the game, and it stays after a crash
        elif rel not in receipt['made']:
            _keep(game, name, rel, path, warnings, f'{rel} was added to the pack, which is made from its parts')
        elif sha256(path) != receipt['made'][rel]:
            _keep(game, name, rel, path, warnings, f'{rel} was changed in the pack, which is made from its parts')


def unpack(game):
    """Put every part back at mods/<part>, also after a run that was stopped halfway. Returns warnings."""
    redeploy, mods, home = _redeploy(), _mods(game), _home(game)
    warnings = []
    packs = composed(mods)
    if not packs and not (home / FLAT).is_file() and not any((home / n).is_dir() for n in (BUILDING, PARTS)):
        return warnings
    raw, asleep = _flat_status(game)
    for name, receipt in packs.items():
        stage = home / BUILDING / name
        shutil.rmtree(stage, ignore_errors=True)  # of a run that was stopped: only links and combined files
        stage.parent.mkdir(parents=True, exist_ok=True)
        rut_scratch.publish(mods / name, stage)  # the game sees it no more, all at once; a file in use stops it before anything changed
        _edits(game, name, stage, receipt, warnings)
    for place in _below(home / PARTS):
        _apart(game, place, warnings)
    shutil.rmtree(home / BUILDING, ignore_errors=True)
    if raw is not None:
        _put(mods / redeploy.STATUS_LIST, raw)
    _put(home / ASLEEP, as_json(asleep) if asleep else None)
    _put(home / FLAT, None)
    _put(home / PACKED, None)
    return warnings


def _apart(game, parts, warnings):
    for part in _below(parts):
        place = _mods(game) / part.name
        if place.exists() and not (place / _redeploy().SETTINGS_FILE).is_file():  # files that something left there are no mod
            _keep(game, f'{parts.name} loose', part.name, place, warnings, f'mods/{part.name} holds files and no {_redeploy().SETTINGS_FILE}, so it is no mod and the part of the pack is used')
        if place.exists():
            _keep(game, parts.name, part.name, part, warnings, f'{part.name} was installed again beside the pack, so that newer one is used')
        else:
            rut_scratch.publish(part, place)
    _drop_empty(parts, parts.parent)


_open = {}  # {mods folder: depth}


@contextlib.contextmanager
def flat(game):
    """Take the packs apart for the block, then make them again. Gives a dict that has packs and warnings afterwards."""
    key, report = os.path.normcase(os.path.abspath(_mods(game))), {'packs': [], 'warnings': []}
    if key in _open:
        yield report
        return
    if composed(_mods(game)) or _home(game).is_dir():
        _redeploy()._game_closed(Path(game))
        report['warnings'] += unpack(game)
    _open[key] = True
    try:
        yield report
    finally:
        del _open[key]
        if _home(game).is_dir():
            try:
                made = compose(game)
            except (OSError, ValueError) as error:
                made = {'packs': [], 'warnings': [f'The packs could not be made, so their parts stay separate mods: {error}']}
            report['packs'] = made['packs']
            report['warnings'] += made['warnings']
            for text in report['warnings']:
                print('Warning: ' + text, file=sys.stderr, flush=True)


def on_parts(change):
    """For a function (game, ...) that changes mods: it works on the parts, and its answer says what became of the packs."""
    @functools.wraps(change)
    def run(game, *args, **options):
        if options.get('dry_run'):
            return change(game, *args, **options)
        with flat(game) as report:
            value = change(game, *args, **options)
        if report['packs'] or report['warnings']:
            value = {**value, 'packs': report['packs'], 'warnings': [*(value.get('warnings') or []), *report['warnings']]}
        return value
    return run


# ---------------------------------------------------------------- commands


def _ids(names):
    out = []
    for name in names:
        pack = named(name)
        if not pack:
            raise ValueError(f'No pack named {name}. There are ' + ', '.join(p['id'] for p in catalog()['packs']))
        out.append(pack['id'])
    return out


def pack(game, names=(), dry_run=False):
    """Make packs of the installed mods: all packs, or the named ones beside those the game has. 1 transaction, which a rollback undoes."""
    before = wanted(game)
    ids = [p['id'] for p in catalog()['packs'] if p['id'] in {*before, *(_ids(names) if names else [p['id'] for p in catalog()['packs']])}]
    values = plan(game, ids)
    count = len(_rows(game, []))
    gone = sum(len(v['parts']) - 1 for v in values if v['parts'])
    out = {'ok': True, 'dry_run': dry_run, 'changed': ids != before, 'transaction': None, 'mods_before': count, 'mods_after': count - gone,
           'packs': [_shown(v) for v in values], 'warnings': [f'{v["pack"]["label"]}: {n} stays a mod of its own. {w}' for v in values for n, w in v['left_out'].items()]
           + [f'{v["pack"]["label"]}: {n}' for v in values for n in v['notes']]}
    if ids == before:
        return out
    return out if dry_run else _want(game, ids, 'pack', out)


def unpack_packs(game, names=(), dry_run=False):
    """Make separate mods of all packs or the named ones."""
    before, gone = wanted(game), _ids(names)
    ids = [i for i in before if gone and i not in gone]
    out = {'ok': True, 'dry_run': dry_run, 'changed': ids != before, 'transaction': None, 'packs': [], 'warnings': []}
    return out if dry_run or ids == before else _want(game, ids, 'unpack', out)


def _want(game, ids, action, out):
    redeploy = _redeploy()
    redeploy._game_closed(Path(game))
    _home(game).mkdir(parents=True, exist_ok=True)
    inside = os.path.normcase(os.path.abspath(_mods(game))) in _open
    with flat(game) as report:
        with redeploy._begin(Path(game), action, ', '.join(ids) or 'packs') as txn:
            txn.change(home_route(WANTED), as_json({'packs': ids}) if ids else None)
    if inside:  # the packs are made where the block around this one ends, once for all its changes
        return {**out, 'transaction': txn.id, 'backup': str(txn.folder)}
    made = {row['id'] for row in report['packs']}
    missing = [v['label'] for v in out['packs'] if v['id'] in ids and v['parts'] and v['id'] not in made]
    return {**out, 'packs': report['packs'], 'warnings': report['warnings'], 'transaction': txn.id, 'backup': str(txn.folder),
            **({'not_made': missing} if missing else {})}


def adopt(game, bundled):
    """Packs the game does not have yet and whose installed parts all came with this install. Separate mods from before stay separate
    until `pack` is used, also after somebody took the packs apart."""
    have, bundled = set(wanted(game)), set(bundled)
    there = {row['id'].casefold() for row in _rows(game, [])} if bundled else set()
    ids = []
    for value in catalog()['packs']:
        parts = [m for key, m in value['members'].items() if key in there]
        if value['id'] not in have and any(m['bundled'] in bundled for m in parts) and all(m['bundled'] in (*bundled, None) for m in parts):
            ids.append(value['id'])
    return pack(game, ids) if ids else None


def listing(game):
    """Each pack of the game with its parts, for lists."""
    packs, values, out = composed(_mods(game)), _said(_read(_mods(game) / _redeploy().STATUS_LIST)), []
    parts = _said(status(game))
    on = lambda ident, said: said.get(ident.casefold()) is None or _redeploy().switched_on(said[ident.casefold()])  # noqa: E731
    about = {p['id']: p['about'] for p in catalog()['packs']}
    for name, row in packs.items():
        out.append({'id': row['id'], 'folder': name, 'label': row['label'], 'about': about.get(row['id'], ''), 'enabled': on(row['id'], values),
                    'parts': [{**p, 'on': on(p['id'], parts)} for p in row['parts']], 'left_out': row['left_out'], 'notes': row['notes']})
    return out

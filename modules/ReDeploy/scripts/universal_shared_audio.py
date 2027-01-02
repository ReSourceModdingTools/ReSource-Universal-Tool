"""One sound bank for the mods that share theirs (shared_bank.py writes it).

A mod shares its bank when it holds the marker, a 2nd copy of its bank list (mod_banks.write_lists). The bank files of the
mods stay in audio/ship, because the shared bank is made from them; the game opens only banks that a list names. So the
members of the shared bank lose their list, and every other mod with a marker gets its list back.

The bank of a mod that is off is a member too when an enabled mod asks for an event that only this bank has: the mod that
plays the sounds and the mod that holds them are 2 switches, and with only the first one on the game plays nothing.
"""

from pathlib import Path, PurePosixPath
import functools
import hashlib
import json
import os
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_job_log  # noqa: E402
import rut_paths  # noqa: E402
import rut_scratch  # noqa: E402
import universal_mod_packs as packs  # noqa: E402
import universal_transactions  # noqa: E402
from universal_transactions import sha256, write_atomic  # noqa: E402

for _folder in ('modules/RePort/porting', 'modules/ReAudition/audio_authoring'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.append(str(rut_paths.ROOT / _folder))


def _banks(path):
    import port_sounds

    return port_sounds.BANK_NAME.findall(port_sounds._uncommented(path))


def _hashes(ship, name):
    return {p.name: sha256(p) for p in sorted(ship.glob(name + '*')) if p.stem == name or p.stem.startswith(name + '_')}


def banks_of(root):
    """The sound banks that a mod folder names, also while the shared bank stands in for them."""
    import mod_banks

    lists = [path for name in (mod_banks.SHARED_LIST, mod_banks.LIST) if (path := Path(root) / name).is_file()]
    return _banks(lists[0]) if lists else []


@functools.lru_cache(None)
def _events(path, size, stamp):
    from bank_states import event_names

    return frozenset(name.casefold() for name in event_names(path))


def events(path):
    """The events of a sound bank in lower case. Only its directory is read, once until the file changes; no file has none."""
    try:
        return _events(*_stamp(path))
    except FileNotFoundError:
        return frozenset()


def lost(old, new, name):
    """A line about the events of a bank that the one taking its place does not have, or None."""
    gone = sorted(events(old) - events(new))
    return f'The sound bank {name} loses {len(gone)} sounds that the game has now: {", ".join(gone)}' if gone else None


def _replaced(route, old, new):
    import mod_banks

    if PurePosixPath(route).parent.as_posix().casefold() == mod_banks.SHIP:
        return lost(old, new, PurePosixPath(route).stem)


universal_transactions.REPLACING['.mbnk'] = _replaced  # whoever replaces a sound bank of a game


def absent(game, roots):
    """{mod folder: [the banks it names that the game does not have]}."""
    import mod_banks

    found = {root: [n for n in banks_of(packs.real(game, root)) if not (Path(game) / mod_banks.SHIP / (n + '.mbnk')).is_file()] for root in roots}
    return {root: names for root, names in found.items() if names}


def brought(game, source, roots, folder):
    """({route: file}, [lines]) of the sound banks that come with a source and would be left behind or take sounds away: those beside a mod
    folder that is installed alone, and those whose bank in the game has events that the new one lacks. Made in folder to fit the game."""
    import mod_banks
    import shared_bank

    game, source, folder = Path(game), Path(source), Path(folder)
    alone = source in map(Path, roots)
    top = source.parent.parent if alone else source
    ship, there, project = top / mod_banks.SHIP, game / mod_banks.SHIP, game / mod_banks.PROJECT
    if not ship.is_dir() or not project.is_file():
        return {}, []
    names = dict.fromkeys(n for root in roots for n in banks_of(root)) if alone else [p.stem for p in sorted(ship.glob('*.mbnk'))]
    wanted = [n for n in names if (new := ship / (n + '.mbnk')).is_file() and shared_bank.is_authored(new)
              and (not events(new) <= events(there / new.name) or not (there / new.name).is_file() if alone else events(there / new.name) - events(new))]
    if not wanted:
        return {}, []
    made = folder / mod_banks.SHIP
    made.mkdir(parents=True)
    for name in wanted:
        for file in _hashes(ship, name):
            shutil.copyfile(ship / file, made / file)
    own, mine = top / mod_banks.PROJECT, folder / mod_banks.PROJECT
    if own.is_file():
        shutil.copyfile(own, mine)
    mod_banks.fit(game, folder, folder / 'work')
    at = mine if mine.is_file() else project
    if at == mine and not mod_banks.grows(project, mine) or not all(shared_bank.is_authored(made / (n + '.mbnk'), at) for n in wanted):
        return {}, [f'The sounds of {", ".join(wanted)} were made for another sound project and cannot be put into this game']
    return {p.relative_to(folder).as_posix(): p for p in sorted((folder / 'audio').rglob('*')) if p.is_file()}, []


def _stamp(path):
    found = os.stat(path)
    return str(path), found.st_size, found.st_mtime_ns


def _said(root, wanted):
    """The wanted event keys that a mod says. Kept between runs, 1 file for each mod, until the mod, wanted or the reader changes."""
    import port_sounds
    import sound_names

    texts, packages = sorted(sound_names.text_files([root])), sorted(root.rglob('*.rpak'))
    state = lambda: [_stamp(p) for p in (port_sounds.__file__, sound_names.__file__, *texts, *packages)]  # noqa: E731
    before = state()
    identity = hashlib.sha256(json.dumps([before, sorted(wanted)]).encode()).hexdigest()
    kept = rut_paths.WORKSPACE / 'cache/asked-sounds' / (hashlib.sha256(os.path.normcase(root).encode()).hexdigest()[:32] + '.json')
    try:
        found = json.loads(kept.read_bytes())
        if found['identity'] == identity:
            return set(found['events'])
    except (OSError, ValueError, KeyError, TypeError):
        pass  # not read yet
    unread = {}
    said = port_sounds.names_said(texts, packages, set(wanted), unread)
    port_sounds.tell_unread(unread, 'the search for the sounds of this mod')
    if not unread and state() == before:
        try:
            kept.parent.mkdir(parents=True, exist_ok=True)
            write_atomic(kept, json.dumps({'identity': identity, 'events': sorted(said)}).encode())
        except OSError:
            pass  # only saves time: a full or read-only drive must not stop the merge
    return said


def asked(game, askers, sleeping, awake):
    """{bank: {root of a mod: the events it asks for}} for the sleeping banks, without the events that awake banks have."""
    import port_sounds
    from bank_states import event_names

    keys = lambda name: {port_sounds.event_key(e) for e in event_names(name)}  # noqa: E731
    only = {path.stem: keys(path) for path in sleeping}
    if only:
        known = set().union(*map(keys, awake))
        only = {name: rest for name, events in only.items() if (rest := events - known)}
    wanted, found = frozenset().union(*only.values()), {}
    for root in askers if wanted else ():
        said = _said(packs.real(game, root), wanted)
        for name, events in only.items():
            if events & said:
                found.setdefault(name, {})[root] = sorted(events & said)
    return found


def plan(game, mods, rules, askers=()):
    """What has to change for these mods.

    mods: [{root, enabled}] in load order, each with a marker. rules: profile "shared_audio". askers: the roots of all enabled mods.
    Returns {banks: the names in the shared bank, needed: what asked() found in the banks of mods that are off, build: whether it has to be made, writes: {route: bytes | None}, receipt, rules}.
    """
    import bank_states
    import mod_banks
    import shared_bank

    game = Path(game)
    ship, project, name = game / mod_banks.SHIP, game / mod_banks.PROJECT, rules['bank']
    root = f"{rules['mods_dir']}/{rules['folder']}"
    members, banks, off = [], [], []
    for mod in mods if project.is_file() else ():
        names = _banks(packs.real(game, mod['root']) / rules['marker'])
        files = [ship / (n + '.mbnk') for n in names]
        if not names or not all(p.is_file() and shared_bank.is_authored(p, project) for p in files):
            continue
        if mod['enabled']:
            members.append(mod['root'])
            banks += [n for n in names if n not in banks]
        else:
            off.append((mod['root'], names))
    lists = [packs.real(game, root) / rules['list'] for root in ('platform', *askers)] if off else []
    loaded = {*banks, *(n for path in lists if path.is_file() for n in _banks(path))} - {name}
    awake = {p for n in loaded if (p := ship / (n + '.mbnk')).is_file()}
    needed = asked(game, askers, {ship / (n + '.mbnk') for _, names in off for n in names} - awake, awake)
    for owner, names in off:
        if needed.keys() & set(names):
            members.append(owner)
            banks += [n for n in names if n not in banks]
    numbers = bank_states.ranges(ship) if banks else {}
    meet = {name for pair in bank_states.shared(numbers) for name in pair}
    own = bank_states.game_layout(ship) if banks else None  # a bank made for another build of the game is written again for this one
    foreign = {n for n in banks if bank_states.misfit(ship / (n + '.mbnk'), own)}
    if len(banks) < 2 and not needed and not meet.intersection(banks) and not foreign:
        members, banks = [], []
    wanted = {f"{mod['root']}/{rules['list']}": None if mod['root'] in members else (packs.real(game, mod['root']) / rules['marker']).read_bytes()
              for mod in mods}
    receipt, build = packs.real(game, root) / rules['receipt'], False
    row = {'banks': banks, 'made_from': {n: _hashes(ship, n) for n in banks}}
    if banks:  # the bank is written for the sound project of this game, with the names known for the projects of other builds
        import project_rows
        row['written_for'] = {'project': project_rows.identity(project.read_bytes()), 'names': sha256(project_rows.TABLES)}
    if banks:
        try:
            old = json.loads(receipt.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            old = {}
        build = ({k: old.get(k) for k in row} != row or not old.get('files') or old['files'] != _hashes(ship, name) or name in meet
                 or bank_states.misfit(ship / (name + '.mbnk'), own)
                 or bank_states.crowded((ship / (name + '.mbnk')).read_bytes()))
        body = ''.join(f'\t"{key}"\t\t"{value}"\n' for key, value in rules['mod'].items())
        wanted[f"{root}/{rules['settings_file']}"] = f'"Mod"\n{{\n{body}}}\n'.encode()
        wanted[f"{root}/{rules['list']}"] = f'{{\n    name: "{name}"\n}}\n'.encode()
    else:
        wanted.update({f'{root}/{p.relative_to(packs.real(game, root)).as_posix()}': None for p in packs.real(game, root).rglob('*') if p.is_file()})
        wanted.update({f'{mod_banks.SHIP}/{n}': None for n in _hashes(ship, name)} if receipt.is_file() else {})
    writes = {r: d for r, d in wanted.items() if (d is None) == packs.real(game, r).is_file() or d is not None and packs.real(game, r).read_bytes() != d}
    return {'banks': banks, 'needed': needed, 'absent': absent(game, askers), 'build': build, 'writes': writes, 'row': row, 'receipt': f"{root}/{rules['receipt']}", 'name': name}


def make(game, value, folder):
    """The files of the shared bank of a plan in an empty folder: {ship: the folder with the bank, project: the sound project with its row, report}."""
    import mod_banks
    import shared_bank
    from reaudition_stock_catalog import read_project

    ship, project = game / mod_banks.SHIP, game / mod_banks.PROJECT
    data, slot, bank_hash = shared_bank.with_row(project, value['name'])
    grown, made = Path(folder) / 'audio.mprj', Path(folder) / 'ship'
    grown.parent.mkdir(parents=True, exist_ok=True)
    grown.write_bytes(data)
    if not mod_banks.grows(project, grown):
        raise ValueError('The sound project of the game cannot take one more bank')
    report = shared_bank.merge([ship / (n + '.mbnk') for n in value['banks']], value['name'], slot, bank_hash, read_project(project)[1], made)
    return {'ship': str(made), 'project': str(grown), 'report': {name: report[name] for name in ('fitted', 'rows', 'kept_under_new_name')}}


def write(game, txn, value, ahead=None):
    """Make the shared bank if it has to be made, and write the changes of a plan in an open transaction. ahead: merge_ahead.Ahead
    that may have it already."""
    import mod_banks

    for route, data in value['writes'].items():
        txn.change(route, data, made=route.startswith(mod_banks.SHIP + '/'))
    if not value['build']:
        return
    ship, project = game / mod_banks.SHIP, game / mod_banks.PROJECT
    with rut_scratch.TemporaryDirectory(prefix='shared-audio-', dir=rut_paths.WORKSPACE) as folder:
        files = ahead and ahead.bank(value) or make(game, value, folder)
        grown, made, report = Path(files['project']), Path(files['ship']), files['report']
        if report['fitted']:
            rut_job_log.info(f"{value['name']}: {report['fitted']} bus routes written for the sound project of this game")
        for line in report['rows']:
            rut_job_log.warn(f"{value['name']}: {line}")
        old = packs.real(game, value['receipt'])
        before = json.loads(old.read_text(encoding='utf-8')).get('banks', []) if old.is_file() else []
        # The sounds of a mod that is off or gone leave the shared bank with it; nothing else may.
        if set(before) <= set(value['banks']) and (line := lost(ship / (value['name'] + '.mbnk'), made / (value['name'] + '.mbnk'), value['name'])):
            rut_job_log.warn(line)
            txn.said.append(line)
        for path in sorted(made.iterdir()):
            txn.change(f'{mod_banks.SHIP}/{path.name}', source=path, made=True)
        if grown.read_bytes() != project.read_bytes():
            txn.change(mod_banks.PROJECT, source=grown)
        row = {**value['row'], 'files': _hashes(made, value['name']), 'renamed': report['kept_under_new_name']}
        txn.change(value['receipt'], (json.dumps(row, indent=2) + '\n').encode(), edited=True)

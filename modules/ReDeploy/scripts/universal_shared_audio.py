"""One sound bank for the mods that share theirs (shared_bank.py writes it).

A mod shares its bank when it holds the marker, a 2nd copy of its bank list (mod_banks.write_lists). The bank files of the
mods stay in audio/ship, because the shared bank is made from them; the game opens only banks that a list names. So the
members of the shared bank lose their list, and every other mod with a marker gets its list back.

The bank of a mod that is off is a member too when an enabled mod asks for an event that only this bank has: the mod that
plays the sounds and the mod that holds them are 2 switches, and with only the first one on the game plays nothing.
"""

from pathlib import Path
import hashlib
import json
import os
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402
import rut_scratch  # noqa: E402
import universal_mod_packs as packs  # noqa: E402
from universal_transactions import sha256, write_atomic  # noqa: E402

for _folder in ('modules/RePort/porting', 'modules/ReAudition/audio_authoring'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.append(str(rut_paths.ROOT / _folder))


def _banks(path):
    import port_sounds

    return port_sounds.BANK_NAME.findall(port_sounds._uncommented(path))


def _hashes(ship, name):
    return {p.name: sha256(p) for p in sorted(ship.glob(name + '*')) if p.stem == name or p.stem.startswith(name + '_')}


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
    if len(banks) < 2 and not needed and not meet.intersection(banks):
        members, banks = [], []
    wanted = {f"{mod['root']}/{rules['list']}": None if mod['root'] in members else (packs.real(game, mod['root']) / rules['marker']).read_bytes()
              for mod in mods}
    receipt, build = packs.real(game, root) / rules['receipt'], False
    row = {'banks': banks, 'made_from': {n: _hashes(ship, n) for n in banks}}
    if banks:
        try:
            old = json.loads(receipt.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            old = {}
        build = ({k: old.get(k) for k in row} != row or not old.get('files') or old['files'] != _hashes(ship, name) or name in meet
                 or bank_states.crowded((ship / (name + '.mbnk')).read_bytes()))
        body = ''.join(f'\t"{key}"\t\t"{value}"\n' for key, value in rules['mod'].items())
        wanted[f"{root}/{rules['settings_file']}"] = f'"Mod"\n{{\n{body}}}\n'.encode()
        wanted[f"{root}/{rules['list']}"] = f'{{\n    name: "{name}"\n}}\n'.encode()
    else:
        wanted.update({f'{root}/{p.relative_to(packs.real(game, root)).as_posix()}': None for p in packs.real(game, root).rglob('*') if p.is_file()})
        wanted.update({f'{mod_banks.SHIP}/{n}': None for n in _hashes(ship, name)} if receipt.is_file() else {})
    writes = {r: d for r, d in wanted.items() if (d is None) == packs.real(game, r).is_file() or d is not None and packs.real(game, r).read_bytes() != d}
    return {'banks': banks, 'needed': needed, 'build': build, 'writes': writes, 'row': row, 'receipt': f"{root}/{rules['receipt']}", 'name': name}


def write(game, txn, value):
    """Make the shared bank if it has to be made, and write the changes of a plan in an open transaction."""
    import mod_banks
    import shared_bank
    from reaudition_stock_catalog import read_project

    for route, data in value['writes'].items():
        txn.change(route, data, made=route.startswith(mod_banks.SHIP + '/'))
    if not value['build']:
        return
    ship, project = game / mod_banks.SHIP, game / mod_banks.PROJECT
    with rut_scratch.TemporaryDirectory(prefix='shared-audio-', dir=rut_paths.WORKSPACE) as folder:
        data, slot, bank_hash = shared_bank.with_row(project, value['name'])
        grown, made = Path(folder) / 'audio.mprj', Path(folder) / 'ship'
        grown.write_bytes(data)
        if not mod_banks.grows(project, grown):
            raise ValueError('The sound project of the game cannot take one more bank')
        report = shared_bank.merge([ship / (n + '.mbnk') for n in value['banks']], value['name'], slot, bank_hash,
                                   read_project(project)[1], made)
        for path in sorted(made.iterdir()):
            txn.change(f'{mod_banks.SHIP}/{path.name}', source=path, made=True)
        if data != project.read_bytes():
            txn.change(mod_banks.PROJECT, source=grown)
        row = {**value['row'], 'files': _hashes(made, value['name']), 'renamed': report['kept_under_new_name']}
        txn.change(value['receipt'], (json.dumps(row, indent=2) + '\n').encode(), edited=True)

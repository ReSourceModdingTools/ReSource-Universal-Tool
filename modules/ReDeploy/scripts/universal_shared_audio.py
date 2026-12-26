"""One sound bank for the mods that share theirs (shared_bank.py writes it).

A mod shares its bank when it holds the marker, a 2nd copy of its bank list (mod_banks.write_lists). The bank files of the
mods stay in audio/ship, because the shared bank is made from them; the game opens only banks that a list names. So the
members of the shared bank lose their list, and every other mod with a marker gets its list back.
"""

from pathlib import Path
import json
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402
from universal_transactions import sha256  # noqa: E402

for _folder in ('modules/RePort/porting', 'modules/ReAudition/audio_authoring'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.append(str(rut_paths.ROOT / _folder))


def _banks(path):
    import port_sounds

    return port_sounds.BANK_NAME.findall(port_sounds._uncommented(path))


def _hashes(ship, name):
    return {p.name: sha256(p) for p in sorted(ship.glob(name + '*')) if p.stem == name or p.stem.startswith(name + '_')}


def plan(game, mods, rules):
    """What has to change for these mods.

    mods: [{root, enabled}] in load order, each with a marker. rules: profile "shared_audio".
    Returns {banks: the names in the shared bank, build: whether it has to be made, writes: {route: bytes | None}, receipt, rules}.
    """
    import bank_states
    import mod_banks
    import shared_bank

    game = Path(game)
    ship, project, name = game / mod_banks.SHIP, game / mod_banks.PROJECT, rules['bank']
    root = f"{rules['mods_dir']}/{rules['folder']}"
    members, banks = [], []
    for mod in mods if project.is_file() else ():
        names = _banks(game / mod['root'] / rules['marker'])
        files = [ship / (n + '.mbnk') for n in names]
        if mod['enabled'] and names and all(p.is_file() and shared_bank.is_authored(p, project) for p in files):
            members.append(mod['root'])
            banks += [n for n in names if n not in banks]
    numbers = bank_states.ranges(ship) if banks else {}
    meet = {name for pair in bank_states.shared(numbers) for name in pair}
    if len(banks) < 2 and not meet.intersection(banks):
        members, banks = [], []
    wanted = {f"{mod['root']}/{rules['list']}": None if mod['root'] in members else (game / mod['root'] / rules['marker']).read_bytes()
              for mod in mods}
    receipt, build = game / root / rules['receipt'], False
    row = {'banks': banks, 'made_from': {n: _hashes(ship, n) for n in banks}}
    if banks:
        try:
            old = json.loads(receipt.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            old = {}
        build = {k: old.get(k) for k in row} != row or not old.get('files') or old['files'] != _hashes(ship, name) or name in meet
        body = ''.join(f'\t"{key}"\t\t"{value}"\n' for key, value in rules['mod'].items())
        wanted[f"{root}/{rules['settings_file']}"] = f'"Mod"\n{{\n{body}}}\n'.encode()
        wanted[f"{root}/{rules['list']}"] = f'{{\n    name: "{name}"\n}}\n'.encode()
    else:
        wanted.update({p.relative_to(game).as_posix(): None for p in (game / root).rglob('*') if p.is_file()})
        wanted.update({f'{mod_banks.SHIP}/{n}': None for n in _hashes(ship, name)} if receipt.is_file() else {})
    writes = {r: d for r, d in wanted.items() if (d is None) == (game / r).is_file() or d is not None and (game / r).read_bytes() != d}
    return {'banks': banks, 'build': build, 'writes': writes, 'row': row, 'receipt': f"{root}/{rules['receipt']}", 'name': name}


def write(game, txn, value):
    """Make the shared bank if it has to be made, and write the changes of a plan in an open transaction."""
    import mod_banks
    import shared_bank
    from reaudition_stock_catalog import read_project

    for route, data in value['writes'].items():
        txn.change(route, data)
    if not value['build']:
        return
    ship, project = game / mod_banks.SHIP, game / mod_banks.PROJECT
    with tempfile.TemporaryDirectory(prefix='shared-audio-', dir=rut_paths.WORKSPACE) as folder:
        data, slot, bank_hash = shared_bank.with_row(project, value['name'])
        grown, made = Path(folder) / 'audio.mprj', Path(folder) / 'ship'
        grown.write_bytes(data)
        if not mod_banks.grows(project, grown):
            raise ValueError('The sound project of the game cannot take one more bank')
        report = shared_bank.merge([ship / (n + '.mbnk') for n in value['banks']], value['name'], slot, bank_hash,
                                   read_project(project)[1], made)
        for path in sorted(made.iterdir()):
            txn.change(f'{mod_banks.SHIP}/{path.name}', source=path)
        if data != project.read_bytes():
            txn.change(mod_banks.PROJECT, source=grown)
        row = {**value['row'], 'files': _hashes(made, value['name']), 'renamed': report['kept_under_new_name']}
        txn.change(value['receipt'], (json.dumps(row, indent=2) + '\n').encode())

"""Assets that the packages of mods need and that this game and the mods do not have.

The engine ends the game on such a package. Builds of Season 3 differ in what they bring, so RUT can ship packages with the assets
that its mods use (packs.json, game_assets). What is in them goes, with all that it needs, into the package that asks for it.
No other game is read: the user may have only this one. What needs an asset that is nowhere is left out, with all that needs that
in turn: the rest of the mod works, and the user is told what is missing.
"""

from collections import Counter, defaultdict
from pathlib import Path
import re
import subprocess
import json
import sys

import package_listings
import rut_paths
import universal_mod_packs as packs


def _say(line):
    print(line, file=sys.stderr, flush=True)


def _run(arguments, folder):
    done = subprocess.run([str(rut_paths.HOST), *map(str, arguments)], capture_output=True, text=True, encoding='utf-8', cwd=folder)
    try:
        value = json.loads(done.stdout)
    except ValueError:
        value = {}
    if 'assets' not in value and (done.returncode or not value.get('passed')):
        raise ValueError(value.get('error') or (done.stderr or done.stdout).strip()[-400:] or f'RUT ended with {done.returncode}')
    return value


def _rows(files, failed):
    """The assets in these packages. A command line holds only so many names, so they are listed in parts."""
    def listing(paths):
        rows, unread = [], {}
        for at in range(0, len(paths), 100):
            try:
                rows += package_listings.assets(_run(['list', *paths[at:at + 100], '--format', 'json'], None))
            except package_listings.Unread as error:
                rows += error.rows
                unread |= error.failed
        if unread:
            raise package_listings.Unread(rows, unread)
        return rows
    return package_listings.listed(rut_paths.HOST, files, listing, failed=failed) if files else []


def game_packages(game, rules):
    """The client packages of a game that it can open."""
    lists = {}
    found = [p for base in rules['game_roots'] for p in sorted((Path(game) / base / rules['dir'] / rules['platform']).glob('*' + rules['suffix']))]
    return [p for p in found if p.name.casefold() != package_listings.PATCH_LIST and not package_listings.never_opened(p, lists)]


def mod_packages(roots, rules):
    return [p for root in roots for p in sorted((root / rules['dir'] / rules['platform']).glob('*' + rules['suffix']))]


def shipped(folder=None):
    """(packages with assets that RUT ships for its mods, {guid: name} of assets that builds of Season 3 can lack)"""
    folder = Path(folder or packs.CATALOG.parent)
    place = json.loads((folder / packs.CATALOG.name).read_text(encoding='utf-8')).get('game_assets')
    if not place:
        return [], {}
    names = folder / place / 'names.json'
    return sorted((folder / place).glob('*.rpak')), json.loads(names.read_text(encoding='utf-8')) if names.is_file() else {}


def lacking(ours, have):
    """{package: {guid: [row of what needs it]}}"""
    there, out = {row['guid'] for row in ours} | have, defaultdict(lambda: defaultdict(list))
    for row in ours:
        for guid in row.get('dependencies') or ():
            if guid not in there:
                out[row['package']][guid].append(row)
    return out


def _fallen(ours, lost):
    """{package: {guid: row}} of all that cannot be there without these assets."""
    users, out, todo = defaultdict(list), defaultdict(dict), list(lost)
    for row in ours:
        for guid in row.get('dependencies') or ():
            users[guid].append(row)
    while todo:
        for row in users.pop(todo.pop(), ()):
            out[row['package']][row['guid']] = row
            todo.append(row['guid'])
    return out


def _with_needs(guids, known, there):
    """These assets and all they need that is not there. known: {guid: row} of a game."""
    out, todo = {}, list(guids)
    while todo:
        guid = todo.pop()
        if guid in out or guid in there:
            continue
        if guid not in known:
            raise KeyError(guid)
        out[guid] = known[guid]
        todo += known[guid].get('dependencies') or ()
    return out


def needs(game, rules):
    """(what its packages lack, assets of the mods, GUIDs of the game)"""
    game = Path(game)
    if not (packages := mod_packages(packs.entries(game / rules['mods_dir']).values(), rules)):
        return {}, [], set()
    ours = _rows(packages, {})
    have = {row['guid'] for row in _rows(game_packages(game, rules), {})}
    return lacking(ours, have), ours, have


def chosen(game, rules, assets=None):
    """([(package, {guid: row} to add, {guid: row} to leave out)], warnings) for the packages of the mods that do not fit this game.
    assets: as shipped() gives."""
    missing, ours, have = needs(game, rules)
    if not missing:
        return [], []
    there, (files, names), unread = {row['guid'] for row in ours} | have, assets or shipped(), {}
    known = {row['guid']: row for row in _rows(files, unread)}
    warnings = [f'{Path(path).name}, which RUT brings, cannot be read: {cause}' for path, cause in unread.items()]
    gives, lost = {}, defaultdict(list)  # {guid: it and all it needs}, {guid: what needs it}
    for wanted in missing.values():
        for guid, users in wanted.items():
            if guid not in gives and any(row['type'] not in rules['settings_types'] for row in users):
                try:
                    gives[guid] = _with_needs([guid], known, there)
                except KeyError:
                    pass
            if guid not in gives:
                lost[guid] += users
    fallen, sizes, lacks, out = _fallen(ours, lost), Counter(row['package'] for row in ours), defaultdict(list), []
    for guid, users in lost.items():
        for key in sorted({(row['package'], row['name']) for row in users}):
            lacks[key].append(names.get(guid, guid))
    warnings += [f'{Path(package).parents[2].name}: {name} was left out, with what uses it. It needs {", ".join(lacking)}, which neither this game nor your mods have'
                 for (package, name), lacking in lacks.items()]
    for package in dict.fromkeys([*missing, *fallen]):
        add, take = {}, fallen.get(package, {})
        for guid in missing.get(package, ()):
            add |= gives.get(guid, {})
        if len(take) == sizes[package] and not add:
            warnings.append(f'{Path(package).parents[2].name}: nothing in {Path(package).name} works in this game')
        out.append((Path(package), add, take))
    return out, warnings


def plan(game, rules, folder, emit=_say, assets=None):
    """{'writes': {route: file}, 'files': [what was changed], 'warnings': [...], 'chosen': how many packages do not fit}. folder: for the new
    packages, None to make none. assets: as shipped() gives."""
    game, writes, report = Path(game), {}, []
    choices, warnings = chosen(game, rules, assets)
    for at, (package, add, take) in enumerate(choices if folder is not None else ()):
        by_package = defaultdict(list)
        for guid, row in add.items():
            by_package[row['package']].append(guid)
        emit(f'{package.name}: {len(add)} assets that this game lacks are added, {len(take)} that need what it lacks are left out')
        puts = [word for path, guids in by_package.items() for word in ('--put', path + '|' + ','.join(guids))] + [word for guid in take for word in ('--take', guid)]
        try:
            out = Path(_run(['patch', package, *puts, '--out', Path(folder) / str(at)], None)['output'])
        except ValueError as error:
            warnings.append(f'{package.name}: the assets that this game lacks could not be added: {error}')
            continue
        place = package.parent.relative_to(game).as_posix()
        for file in sorted((out if out.is_dir() else out.parent).iterdir()):
            writes[f'{place}/{file.name}'] = file
        report.append({'package': package.name, 'added': sorted(row['name'] for row in add.values()), 'taken': sorted(row['name'] for row in take.values())})
    return {'writes': writes, 'files': report, 'warnings': warnings, 'chosen': len(choices)}

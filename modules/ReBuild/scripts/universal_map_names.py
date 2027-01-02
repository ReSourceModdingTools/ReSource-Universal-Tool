"""The maps of installed mods in the game's own lists of map names.

Some games hold the names of all their maps in a script and stop the scripts of a level that is not listed. The generated
mod overrides that script with the game's own file plus the maps of the enabled mods. It is made from the files of the game
it is in, so a map mod fits every game, several maps share 1 list and an update of the game is taken over. Lists and names:
profiles/rebuild/map-names.json.
"""

from pathlib import Path
import json
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402,F401  (finds every scripts folder)
import universal_mod_merge as modmerge  # noqa: E402
import universal_mod_packs as packs  # noqa: E402

PROFILE = Path(__file__).resolve().parents[3] / 'foundation/profiles/rebuild/map-names.json'
NAME = re.compile(r'[A-Za-z_]\w*')


def profile():
    return json.loads(PROFILE.read_text(encoding='utf-8'))


def levels(root, rules):
    """The names of the levels a mod folder holds, in name order."""
    root = Path(root)
    routes = [f'{folder}/{p.name}' for folder in ('maps', 'vpk') if (root / folder).is_dir() for p in (root / folder).iterdir() if p.is_file()]
    told = rules['named_in']
    if (root / told['file']).is_file():  # the files a mod carries in packages
        for row in json.loads((root / told['file']).read_text(encoding='utf-8-sig')).get(told['list']) or ():
            routes += row.get(told['paths']) or ()
    found = {}
    for route in routes:
        for form in rules['levels']:
            if match := re.match(form, route.replace('\\', '/'), re.I):
                found.setdefault(match[1].casefold(), match[1].lower())
    return sorted(found.values())


def _plain(text):
    """The text with its comments blanked, every character at its place."""
    return re.sub(r'//[^\n]*|/\*.*?\*/', lambda m: re.sub(r'[^\n]', ' ', m[0]), text, flags=re.S)


def listed(text, row, names):
    """(text with the names in the list, the names that were new); (None, []) when the text has no such list."""
    plain = _plain(text)
    block = re.search(r'\benum\s+' + re.escape(row['enum']) + r'\s*\{([^}]*)\}', plain)
    last = block and re.search(r'\b' + re.escape(row['last']) + r'\b', block[1])
    if not last:
        return None, []
    have = {name.casefold() for name in NAME.findall(block[1])}
    new = [name for name in names if name.casefold() not in have]
    at = block.start(1) + last.start()
    line = text.rfind('\n', 0, at) + 1
    if text[line:at].strip():  # shares its line with other members
        return text[:at] + ''.join(f'{name}, ' for name in new) + text[at:], new
    newline = '\r\n' if '\r\n' in text else '\n'
    return text[:line] + ''.join(f'{text[line:at]}{name},{newline}' for name in new) + text[line:], new


def plan(game, folders, rules):
    """What has to change so that the game knows the maps of these mod folders (the enabled ones, without the generated mod).

    rules: profile "overrides" of mod-system.json with mods_dir and settings_file.
    Returns {maps: [names put in a list], writes: {route: bytes | None}, warnings: [...]}.
    """
    game, own = Path(game), profile()
    root = f"{rules['mods_dir']}/{own['folder']}"
    names, warnings, wanted, added = set(), [], {}, set()
    for folder in folders:
        try:
            names.update(levels(packs.folder(game, folder), own))
        except (OSError, ValueError, AttributeError) as error:
            warnings.append(f'{folder}: its maps could not be read: {error}')
    for row in own['lists']:
        source = next((p for base in rules['merge']['base_roots'] if (p := game / base / row['file']).is_file()), None)
        if source is None:
            continue
        text, encoding = modmerge.decode(source.read_bytes())
        fits = sorted(name for name in names if NAME.fullmatch(name))
        text, new = listed(text, row, fits)
        if text is None:
            continue
        warnings += [f'The map {name} cannot start in this game: its scripts list all maps, and a name there has only letters, digits and _'
                     for name in sorted(names - set(fits))]
        if new:
            wanted[f"{root}/{rules['dir']}/{row['file']}"] = modmerge.encode(text, encoding)
            added.update(new)
    if wanted:
        body = ''.join(f'\t"{key}"\t\t"{value}"\n' for key, value in own['mod'].items())
        wanted[f"{root}/{rules['settings_file']}"] = f'"Mod"\n{{\n{body}}}\n'.encode()
    place = packs.real(game, root)
    present = {f'{root}/{p.relative_to(place).as_posix()}' for p in place.rglob('*') if p.is_file()} if place.is_dir() else set()
    writes = {route: None for route in present if route not in wanted}
    writes.update({r: d for r, d in wanted.items() if not packs.real(game, r).is_file() or packs.real(game, r).read_bytes() != d})
    return {'maps': sorted(added), 'writes': writes, 'warnings': warnings}

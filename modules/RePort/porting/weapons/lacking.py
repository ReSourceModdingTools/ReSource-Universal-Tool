"""What a finished weapon mod names and neither its packages nor the game have.

The engine draws an error model, plays nothing or ends the match on such a name, and says so only in its log. A name that the
source game says and does not have either is a mistake of that game: it does nothing there, so it is only reported.
"""

import re
from pathlib import Path

import port_sounds
import universal_mod_merge as texts
import universal_redeploy as redeploy
import universal_tf2port as tf2port
from rui_retail_converter import atlas_catalog, sprite_source

from . import material_twins

CLIENT = 'Win64'
ALWAYS = ('common*.rpak', 'effects*.rpak', 'ui*.rpak')  # what the game loads for every map
MODEL = re.compile(r'(?:mdl|models)/.+\.r?mdl', re.I)
COMMENT = re.compile(r'("(?:\\.|[^"\\\n])*")|//[^\n]*|/\*.*?\*/', re.S)
ASSET = re.compile(r'\$"([^"\n]+)"')


def named(route, text):
    """{(kind, name)} that a weapon file, an impact table or a script asks for."""
    if route.endswith('nut'):
        return {('asset', name) for name in ASSET.findall(COMMENT.sub(lambda m: m[1] or '', text))}
    found = set()
    for _, _, (block, key), value in port_sounds.sound_names.setting_slots(text):
        low, block = value.casefold(), block.casefold()
        if not key or low == 'none':
            continue
        if MODEL.fullmatch(value):
            found.add(('model', value))
        elif low.startswith('ui/'):
            found.add(('widget', value))
        elif re.search(r'(?:^|/)(?:r2_ui|rui)/', low):
            found.add(('icon', value))
        elif 'impacts/' in route:
            if block.startswith('fx') or key.startswith('fx'):
                found.add(('effect', value))
        elif re.fullmatch('on[a-z]+', key) and re.fullmatch(r'[A-Za-z_]\w*', value):
            found.add(('script function', value))
        elif 'impact' in key and 'table' in key or key.endswith('effect_table'):
            found.add(('impact table', value))
        elif 'sound' not in key and 'attach' not in key and ('effect' in key or key.startswith('fx')) and not value.isdigit():
            found.add(('effect', value))
    return found


class Have:
    """What is there to find: assets by GUID, icons, impact tables and functions that a weapon can call."""

    def __init__(self, guids, images=(), tables=(), functions=(), materials=()):
        self.guids, self.images = set(guids), dict.fromkeys(images, True) if not isinstance(images, dict) else images
        self.tables, self.functions = {t.casefold() for t in tables}, set(functions)
        self.materials = {name for route in materials if (name := material_twins.base(route))}  # a script names one without its family

    def __call__(self, kind, name):
        if kind == 'script function':
            return name in self.functions
        if kind == 'impact table':
            return name.casefold() in self.tables
        if kind == 'asset' and material_twins.plain(name) in self.materials:
            return True
        forms = {'effect': [f'effect/{name}.rpak'], 'model': [name], 'widget': [name, name + '.rpak'], 'icon': []}.get(
            kind, [name, name + '.rpak', f'effect/{name}.rpak', f'material/{name}.rpak'])
        return any(tf2port.name_guid(form) in self.guids for form in forms) or kind in ('icon', 'asset') and bool(sprite_source(self.images, name))


def loaded(folder, platform=CLIENT):
    """The packages of a mod folder that its list loads. One that is only on the disk is no help."""
    place = Path(folder) / redeploy.PAKS_DIR / platform
    listing = place / redeploy.PAKS['preload_list']
    names = redeploy._rson_arrays(listing).get(redeploy.PAKS['preload_key'], []) if listing.is_file() else []
    return [place / n for n in names if (place / n).is_file()]


def files(folder):
    """{path below the mod folder: text} of the files that name assets."""
    folder = Path(folder)
    places = [p for p in folder.rglob('*') if p.suffix in ('.txt', '.nut', '.gnut')]
    rows = {p.relative_to(folder).as_posix(): p for p in places}
    return {route: texts.decode(p.read_bytes())[0] for route, p in rows.items() if re.search(r'scripts/(?:weapons|impacts|vscripts)/', route)}


def find(contents, have, source_has):
    """([what is missing], [what the source game lacks too]). contents: {file: text}. source_has(kind, name): whether that game has it."""
    where = {}
    for route, text in contents.items():
        for row in named(route, text):
            where.setdefault(row, []).append(route)
    errors, notes = [], []
    for (kind, name), routes in sorted(where.items()):
        if not have(kind, name):
            (errors if source_has(kind, name) else notes).append(f'{kind} {name} ({", ".join(sorted(routes))})')
    return errors, notes


def sound_faults(report):
    """What a finished sound report leaves unplayable. 'unresolved' are names of the source game that it cannot play itself."""
    if report['status'] == 'unavailable':
        return ['sounds: ' + report['reason']]
    return [f'sound {name} ({why})' for key in ('blocked', 'unknown') for name, why in sorted(report.get(key, {}).items())] + [
        f'sound {name} (not exported)' for name in report.get('available', ())]


class Source:
    """Whether the source game has what a finished text names. If it does, or if the name was made for the target, the port lost it."""

    def __init__(self, routes, effects, namespaces):
        self.routes, self.effects = {r.casefold() for r in routes}, {e.casefold() for e in effects}
        self.namespaces = {n.casefold() for n in namespaces}
        self.tables = {Path(r).stem for r in self.routes if r.startswith('scripts/impacts/')}

    def __call__(self, kind, name):
        low = name.casefold()
        if kind == 'effect':  # one that the source game has is named with the name of the mod
            return low.partition('/')[0] in self.namespaces or low in self.effects
        if kind == 'model':  # the source game writes .mdl
            return low.endswith('.rmdl') or low in self.routes
        if kind == 'impact table':
            return low in self.tables or any(low.startswith(n + '_') for n in self.namespaces)
        return True


def check(games, mods, scripts, sounds):
    """Stop a job whose mods name something that is not there."""
    own = {pak for mod in mods for pak in (*loaded(mod.folder), *map(Path, mod.packages.values()))}
    stock = {p for kind in ALWAYS for p in (games.game / 'paks' / CLIENT).glob(kind)}
    rows = games.tools.listed(sorted(own | stock))
    icons = sorted({Path(row['package']) for row in rows if row['type'] == 'uimg'} - stock)
    contents = {f'{mod.folder.name}/{route}': text for mod in mods for route, text in files(mod.folder).items()}
    tables = [*(p.stem for p in (games.game / 'platform/scripts/impacts').glob('*.txt')),
              *(Path(route).stem for route in contents if 'scripts/impacts/' in route)]
    have = Have((tf2port.guid_key(row['guid']) for row in rows if row.get('guid')),
                {**games.stock_images, **(atlas_catalog(icons, games.work / 'images/made') if icons else {})}, tables, scripts.public,
                (row['name'] for row in rows if row['type'] == 'matl'))
    source_has = Source(games.files.names, games.effects, {mod.names.namespace for mod in mods})
    errors, notes = find(contents, have, source_has)
    for note in notes:
        games.report(f'{games.source.data["label"]} names it and does not have it: {note}')
    if errors := errors + sound_faults(sounds):
        raise ValueError('The mod names what neither its packages nor the game have:\n' + '\n'.join(errors))

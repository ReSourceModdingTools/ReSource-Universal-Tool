"""What a finished weapon mod names and neither its packages nor the game have.

The engine draws an error model, plays nothing or ends the match on such a name, and says so only in its log. A name that the
source game says and does not have either is a mistake of that game: it does nothing there, so it is only reported.
"""

import json
import re
from pathlib import Path

import material_identity
import package_listings
import port_sounds
import rui_hud
import universal_mod_fit
import universal_mod_merge as texts
import universal_redeploy as redeploy
import universal_tf2port as tf2port
from rui_retail_converter import atlas_catalog, sprite_source

from . import material_models, material_twins
from .assets import is_widget

CLIENT = 'Win64'
ALWAYS = tuple(redeploy.PAKS['always_loaded'])  # what the game loads for every map
MODEL = re.compile(r'(?:mdl|models)/.+\.r?mdl', re.I)
COMMENT = re.compile(r'("(?:\\.|[^"\\\n])*")|//[^\n]*|/\*.*?\*/', re.S)
ASSET = re.compile(r'\$"([^"\n]+)"')


def named(route, text):
    """{(kind, name)} that a weapon file, an impact table or a script asks for."""
    if route.endswith('nut'):
        text = COMMENT.sub(lambda m: m[1] or '', text)
        return {('asset', name) for name in ASSET.findall(text)} | {('material', name) for name in material_identity.NAMED.findall(text)}
    if route.endswith(material_models.CONTRACTS):
        return {('material', row['route']) for row in json.loads(text or '{}').get('contracts', ())}
    found = set()
    for _, _, (block, key), value in port_sounds.sound_names.setting_slots(text):
        low, block = value.casefold(), block.casefold()
        if not key or low == 'none':
            continue
        if MODEL.fullmatch(value):
            found.add(('model', value))
        elif low.startswith('ui/'):
            found.add(('widget' if is_widget(low, key) else 'asset', value))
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

    def __init__(self, guids, images=(), tables=(), functions=(), materials=(), effects=()):
        self.guids, self.images = set(guids), dict.fromkeys(images, True) if not isinstance(images, dict) else images
        self.tables, self.functions = {t.casefold() for t in tables}, set(functions)
        self.effects = {re.sub(r'^effect/|\.rpak$', '', e.casefold()) for e in effects}  # a game can keep one under another GUID than that of its name
        self.materials = {name for route in materials if (name := material_twins.base(route))}  # a script names one without its family

    def __call__(self, kind, name):
        if kind == 'script function':
            return name in self.functions
        if kind == 'impact table':
            return name.casefold() in self.tables
        if kind == 'material':
            return tf2port.name_guid(name) in self.guids
        if kind == 'asset' and material_twins.plain(name) in self.materials or kind in ('asset', 'effect') and name.casefold() in self.effects:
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


def files(folder, below='(?:weapons|impacts|vscripts)/'):
    """{path below the mod folder: text} of the files that name assets. below: the folders of scripts to read."""
    folder = Path(folder)
    places = [p for p in folder.rglob('*') if p.suffix in ('.txt', '.nut', '.gnut')]
    rows = {p.relative_to(folder).as_posix(): p for p in places}
    return {route: texts.decode(p.read_bytes())[0] for route, p in rows.items() if re.search('scripts/' + below, route)} | {
        p.name: p.read_text(encoding='utf-8') for p in (folder / material_models.CONTRACTS,) if p.is_file()}


def find(contents, have, source_has, stock=lambda route: ''):
    """([what is missing], [what the source game lacks too]). contents: {file: text}. source_has(kind, name): whether that game has it.
    stock(route): the text of the game that this file replaces. What that one names already is not ours."""
    where = {}
    for route, text in contents.items():
        for row in named(route, text) - named(route, stock(route)):
            where.setdefault(row, []).append(route)
    errors, notes = [], []
    for (kind, name), routes in sorted(where.items()):
        if not have(kind, name):
            (errors if source_has(kind, name) else notes).append(f'{kind} {name} ({", ".join(sorted(routes))})')
    return errors, notes


def other_widgets(contents, brought, stock=lambda route: ''):
    """The widgets that weapons with an interface of their own name and only the target game has. Season 3 still lists widgets of
    the source game, but without their images they draw a placeholder. brought(kind, name): whether a package of a mod has it."""
    rows = {row: route for route, text in contents.items() if not route.endswith('nut') for row in named(route, text) - named(route, stock(route))}
    return [f'widget {name} ({route}) is the one of the target game' for (kind, name), route in sorted(rows.items())
            if kind == 'widget' and not brought(kind, name)]


def sound_faults(report):
    """What a finished sound report leaves unplayable. 'unresolved' are names of the source game that it cannot play itself."""
    if report['status'] == 'unavailable':
        return ['sounds: ' + report['reason']]
    return [f'sound {name} ({why})' for key in ('blocked', 'unknown') for name, why in sorted(report.get(key, {}).items())] + [
        f'sound {name} (not exported)' for name in report.get('available', ())]


class Source:
    """Whether the source game has what a finished text names. If it does, or if the name was made for the target, the port lost it."""

    def __init__(self, routes, effects, namespaces, functions=None):
        """functions: those of its scripts, or None if they are not known."""
        self.routes, self.effects = {r.casefold() for r in routes}, {e.casefold() for e in effects}
        self.namespaces = {n.casefold() for n in namespaces}
        self.tables = {table_name(r) for r in self.routes if r.startswith('scripts/impacts/')}
        self.functions = functions

    def __call__(self, kind, name):
        low = name.casefold()
        if kind == 'effect':  # one that the source game has is named with the name of the mod
            return self.ours(low) or low in self.effects
        if kind == 'widget':  # a weapon file is made from one of the source game, so the name was lost on the way
            return True
        if kind == 'model':  # the source game writes .mdl
            return low.endswith('.rmdl') or low in self.routes
        if kind == 'impact table':
            return low in self.tables or any(low.startswith(n + '_') for n in self.namespaces)
        if kind == 'script function':
            return self.functions is None or name in self.functions
        if low.startswith(('vgui/', 'ui/')) and not low.endswith('.rpak'):  # a material of the old interface
            return self.ours(low) or f'materials/{material_twins.plain(name)}.vmt' in self.routes
        return True

    def ours(self, name):
        """Whether a name was made for a mod of this job."""
        return any(name.startswith(n + '/') for n in self.namespaces)


def table_name(route):
    """The name that a setting has for an impact table: its path below the folder of the tables, without the ending."""
    return route.casefold().partition('scripts/impacts/')[2].rpartition('.')[0]


def installed(game):
    """The packages that the enabled mods of a game load."""
    mods = redeploy.scan(game, files=True)['mods']
    return {pak for mod in mods if mod['load_state'] == 'enabled' for pak in loaded(mod['path'])}


def unmet(ours, stock):
    """What the packages ask for that neither they nor the chosen game have. The game ends when it loads such a package.
    ours, stock: rows of listings."""
    have = {row['guid'] for row in stock if row.get('guid')}
    return [f'{row["type"]} {row["name"] or row["guid"]} ({Path(package).name}) needs {guid}'
            for package, lost in universal_mod_fit.lacking([row for row in ours if row.get('guid')], have).items()
            for guid, users in sorted(lost.items()) for row in users]


def check(games, mods, scripts, sounds):
    """Stop a job whose mods name something that is not there."""
    own = {pak for mod in mods for pak in (*loaded(mod.folder), *map(Path, mod.packages.values()))}
    if any(mod.shared_widgets for mod in mods):
        own |= set(loaded(rui_hud.packs.real(games.game, rui_hud.FOLDER)))
    stock = set(package_listings.opened(games.game / 'paks' / CLIENT, *ALWAYS))
    rows = games.tools.listed(sorted(own | stock))
    icons = sorted({Path(row['package']) for row in rows if row['type'] == 'uimg'} - stock)
    contents = {f'{mod.folder.name}/{route}': text for mod in mods for route, text in files(mod.folder).items()}
    tables = {table_name(p.as_posix()) for p in (games.game / 'platform/scripts/impacts').rglob('*.txt')}
    tables |= {table_name(route) for route in contents if 'scripts/impacts/' in route}
    have = Have((tf2port.guid_key(row['guid']) for row in rows if row.get('guid')),
                {**games.stock_images, **(atlas_catalog(icons, games.work / 'images/made') if icons else {})}, tables, scripts.public,
                (row['name'] for row in rows if row['type'] == 'matl'))
    source_has = Source(games.files.names, games.effects, {name for mod in mods for name in (mod.names.namespace, mod.names.begin)}, games.source_functions)
    lost = unmet([row for row in rows if Path(row['package']) not in stock], [row for row in rows if Path(row['package']) in stock])
    if lost and (others := installed(games.game) - own):  # a mod can build on another one
        lost = unmet([row for row in rows if Path(row['package']) not in stock],
                     [row for row in rows if Path(row['package']) in stock] + games.tools.listed(sorted(others)))
    errors, notes = find(contents, have, source_has, games.replaced_text)
    brought = Have(tf2port.guid_key(row['guid']) for row in rows if row.get('guid') and Path(row['package']) not in stock)
    errors += other_widgets({r: t for mod in mods if mod.spec.get('images') == 'own' for r, t in contents.items()
                             if r.startswith(mod.folder.name + '/')}, brought, games.replaced_text)
    for note in notes:
        games.report(f'{games.source.data["label"]} names it and does not have it: {note}')
    if errors := errors + lost + sound_faults(sounds):
        raise ValueError('The mod names what neither its packages nor the game have:\n' + '\n'.join(errors))

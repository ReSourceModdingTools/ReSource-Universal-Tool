"""What the settings, scripts and impact tables of a weapon mod name in the source game, and its form in the target game."""

from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import re

import rut_paths  # noqa: F401
import effect_identity
import material_identity
from pilots import config_edits, effects
import pcf_io
import package_listings
import particle_render_routes
import rui_universal_port as rui
from rui_atlas_port import build_atlas_recipe
from rui_retail_converter import sprite_hash, sprite_source
import universal_tf2port as tf2port
from universal_transactions import sha256
from weapons import springs

CLIENT = 'Win64'
PROJECTED = 'rgdu-projected-impact-v1'
ASSET = re.compile(r'\$"([^"\\\n]+)"')
EMPTY_MODEL = 'mdl/dev/empty_model.rmdl'  # the model of the target game that draws nothing
PAIR = re.compile(r'("[^"\n]*"\s+")([^"\n]*)(")')


def is_widget(name, key=''):
    """Whether a name in lower case is that of a widget: it has the ending of a package, or the setting takes a widget only, as the
    crosshairs and screens of a weapon do. Any other one is a material of the old interface."""
    return name.startswith('ui/') and (name.endswith('.rpak') or key == 'ui')


def shared_tables(tables, begin):
    """{impact table: its name in every mod of this source game}. tables: {name: text}.
    A level has room for 256 tables, so the mods share them, and those that say the same are 1 table."""
    first, out = {}, {}
    for name in sorted(tables, key=lambda name: (len(name), name)):
        says = ' '.join(re.sub(r'//[^\n]*', '', tables[name]).split()).casefold()
        out[name] = f'{begin}/{first.setdefault(says, name)}'
    return out


class Names:
    """Turns source names into names of the target game. What it met is kept, so a first pass tells what must be converted."""

    def __init__(self, spec, *, effects=(), images=(), widgets=None, stock_widgets=(), label=lambda text: text, begin=''):
        """begin: what the names of all converted effects of this source game begin with."""
        self.spec, self.label, self.begin = spec, label, begin or spec['namespace']
        self.namespace = spec['namespace']
        self.known_effects = {n.casefold(): n for n in effects}
        self.stock_images, self.stock_widgets = images, stock_widgets
        self.made_widgets, self.made_models = widgets or {}, {}
        self.models, self.effects, self.images, self.widgets = {}, {}, set(), set()
        self.impacts = dict(spec.get('impacts', {}))
        self.own_impacts = {}  # the impact tables of the source game that come along as soon as a setting names them, see shared_tables
        self.own_springs, self.springs = {}, {}  # {view kick spring that is another one in the target game: its name there}, and those a setting names

    def model(self, name):
        name = re.sub(r'[\\/]+', '/', name)
        self.models.setdefault(name.casefold(), name)
        return self.made_models.get(name.casefold(), name)

    def effect(self, name):
        found = self.known_effects.get(name.casefold())
        if not found:
            return name
        self.effects.setdefault(name.casefold(), found)
        return f'{self.namespace}/{found}'

    def widget(self, name):
        """The packages list a widget without the ending that a script writes."""
        name, ending = name.removesuffix('.rpak'), '.rpak' if name.endswith('.rpak') else ''
        self.widgets.add(name)
        return self.made_widgets.get(name, name) + ending

    def image(self, name):
        # The games can draw different pictures under 1 name, and a weapon of its own must show its own.
        if self.spec.get('images') != 'own' and sprite_source(self.stock_images, name):
            return name
        self.images.add(name)
        return f'{self.spec["name"]}/{name}'

    def value(self, key, value):
        """A setting. Its key tells what kind of name an effect or an impact table is. Sounds keep their name: the bank of
        the mod is made last and renames those that are another sound in the target game."""
        key, low = key.casefold(), value.casefold()
        if low.startswith('models/') and low.endswith('.mdl'):
            return self.model(value)
        if is_widget(low, key):
            # As with the images: a weapon of its own shows its own widget, and one of the target game keeps what that game has.
            if not low.endswith('.rpak') and self.spec.get('images') != 'own' and low in self.stock_widgets:
                return value
            return 'ui/' + self.widget(value[3:])
        if low.startswith(('rui/', 'r2_ui/')):
            return value if key in self.spec.get('keep', ()) else self.image(value)
        if 'table' in key and low in self.own_impacts:
            self.impacts.setdefault(low, self.own_impacts[low])
        if 'table' in key and low in self.impacts:
            return self.impacts[low]
        if key in springs.SETTINGS and low in self.own_springs:
            return self.springs.setdefault(low, self.own_springs[low])
        if 'sound' not in key and ('effect' in key or 'fx' in key):
            return self.effect(value)
        return self.label(value) if value.startswith('#') else value

    def impact_table(self, text):
        """An impact table with our effects. Everything else in it, comments too, stays."""
        return PAIR.sub(lambda match: match[1] + self.effect(match[2]) + match[3], text)

    def script(self, text):
        """A script of the source game with our names for the assets it names. A model it names has the name of the source game."""
        def ours(match):
            low = match[1].casefold()
            if low.startswith('models/') and low.endswith('.mdl'):
                return f'$"{self.model(match[1])}"'
            if is_widget(low):
                return f'$"ui/{self.widget(match[1][3:])}"'
            if low.startswith(('rui/', 'r2_ui/')):
                return f'$"{self.image(match[1])}"'
            return f'$"{self.effect(match[1])}"'

        return ASSET.sub(ours, text)

    def harvest(self, text):
        """The effects a finished text names by their new name."""
        for name in sorted(effect_identity.harvested(text, self.namespace, self.begin)):
            if name.casefold() in self.known_effects:
                self.effect(name)


def effect_names(files):
    """Every particle effect of the source game."""
    paths = files.unpack([r for r in files.names if r.startswith('particles/') and r.endswith('.pcf')])
    return sorted(set().union(*(pcf_io.system_names(path.read_bytes()) for path in paths.values())))


def compiled(files, names, namespace, known):
    """The effects, with those the engine draws in their place when there are too many of them. known: every effect of the source game."""
    names = {n.casefold(): n for n in names}
    while True:
        document = effects.compiled(files, names.values(), namespace)
        for element in (e for effect in document['effects'] for e in effect['elements']):
            # Some effects of the source name a replacement that it does not have either, so it never draws one.
            if element.get('fallback') and element['fallback'].rpartition('/')[2].casefold() not in known:
                element['fallback'] = ''
        others = {e['fallback'].rpartition('/')[2] for effect in document['effects'] for e in effect['elements'] if e.get('fallback')}
        if not (new := {n.casefold(): n for n in others} | names).keys() - names.keys():
            return document
        names = new


def stock_effects(tools, game):
    folder = Path(game) / 'paks' / CLIENT
    rows = tools.listed(package_listings.opened(folder, 'effects*.rpak', 'common*.rpak'))
    return {(row['name'] or '').replace('\\', '/').casefold().removeprefix('effect/').removesuffix('.rpak') for row in rows if row['type'] == 'efct'}


def native_materials(names, work, name, *, tools, source, profile, game):
    """A pak with these materials of the source game's own packages, converted for the target game."""
    units = []
    for asset in sorted(set(names)):
        packages = next(iter(source.holders({tf2port.name_guid(asset)}).values()), [])
        if not packages:
            raise ValueError(f'{asset} is not in the {source.data["label"]} files that RUT was given')
        units.append({'type': 'matl', 'name': asset, 'source': asset, 'archive': source.rel(packages[0]), 'sha256': None, 'materials': [asset]})
    Path(work).mkdir(parents=True, exist_ok=True)
    port = tf2port.Port(tools, source, profile, tf2port.templates(profile, game, ()), work)
    pak, _, blocked = port.port(units, name)
    if blocked or not pak:
        raise ValueError('; '.join(f'{u["name"]}: {u["reason"]}' for u in blocked) or 'No material could be converted')
    return pak


def effect_materials(routes, files, work, *, name, tools, source, profile, game):
    """({source route: (name, [asset route])}, paks). routes: {source route: the forms (ptcu, ptcs) in which effects draw it}.

    A Subrect only cuts a part out of a native material, which is converted.
    """
    placed, native, wanted = [], {}, {}
    # An element whose material the source game lacks keeps the name: it draws as little as it does there.
    routes = {route: forms for route, forms in routes.items() if route.casefold() in files.names}
    files.unpack(routes)
    for route in routes:
        text = files.text(route)
        cut = re.search(r'(?i)"?\$material"?\s+"([^"]+)"', text)
        if cut and re.match(r'(?i)\s*"?subrect\b', text) and f'materials/{cut[1]}.vmt'.casefold() not in files.names:
            native[route] = 'material/' + cut[1].replace('/', '\\') + '_wld.rpak'
        else:
            placed.append(route)
    def convert_placed():
        found = files.materials(placed, work / 'source')
        wanted.update({route: path.relative_to(work / 'source/materials').with_suffix('').as_posix() for route, path in found.items()})
        forms = work / 'particle_types.json'
        write_json(forms, {path.relative_to(work / 'source').as_posix(): routes[route] for route, path in found.items() if routes[route]})

        def convert():
            result = tools.porter(['port', *found.values(), '--runtime-proxy-contract', PROJECTED, '--particle-types', forms, '--pack', '--keep-material-names',
                                   '--name', name + '_materials', '--output', work / 'converted'])
            if result.get('status') != 'complete':
                raise ValueError('Effect materials: ' + tf2port.porter_reason(result))
            return Path(result['rpak']), None

        # The files are out of the game already. Season 3 has the materials that they are made from, and its paks what a pak can stream.
        read = {p.relative_to(work).as_posix(): sha256(p) for p in sorted((work / 'source').rglob('*')) if p.is_file()}
        game_files = [p for p in (Path(game) / 'paks/Win64').iterdir() if p.is_file()] if game else []
        order = [str(p.relative_to(work)) for p in found.values()]
        return tf2port.made_once(tools, work / 'finished', [name, order, PROJECTED, json.loads(forms.read_text(encoding='utf-8')), read],
                                 [*source.packed_files(), *game_files], convert,
                                 place=(Path(game), name + '_materials') if game else ())[0]

    def convert_native():
        return native_materials(native.values(), work / 'native', name + '_decals', tools=tools, source=source, profile=profile, game=game)

    with ThreadPoolExecutor() as pool:  # each starts its programs through a pool of its own
        paks = list(pool.map(lambda job: job(), [job for job, rows in ((convert_placed, placed), (convert_native, native)) if rows]))
    wanted.update({r: n.removeprefix('material/').removesuffix('.rpak').replace('\\', '/') for r, n in native.items()})
    made = {}
    for rows in tf2port.listings(tools, paks, kept=False).values():
        for asset in tf2port.by_guid(rows).values():
            # A particle names a material without the shader family at the end of its asset name.
            if asset['type'] == 'matl' and (match := re.fullmatch(r'material/(.+)_[a-z]{4}\.rpak', asset['name'])):
                made.setdefault(match[1].casefold(), (match[1], []))[1].append(asset['name'])
    # A native material was asked for by its route in the source game, and its final name also says what it is made from.
    final = {material_identity.source_name(name): match for match, (_, names) in made.items() for name in names}
    asked = {r: n.replace('\\', '/').casefold().removesuffix('.rpak') for r, n in native.items()}
    wanted.update({r: final[n] for r, n in asked.items() if n in final})
    if missing := [route for route, asset in wanted.items() if asset.casefold() not in made]:
        raise ValueError('No converted material for ' + ', '.join(missing))
    for route, asset in wanted.items():
        held = {found.casefold()[-9:-5] for found in made[asset.casefold()][1]}
        if absent := set(routes[route]) - held:
            raise ValueError(f'{route} was not converted as {", ".join(sorted(absent))}, which the effects draw')
    return {route: made[asset.casefold()] for route, asset in wanted.items()}, paks


def with_world_effects(document, rules, files):
    """The document with world copies of view model effects that refract."""
    if not rules:
        return document
    names = {e['material'] for effect in document['effects'] for e in effect['elements'] if e.get('material')}
    profiles, routes = {}, {name: 'materials/' + effects.reference_name(name, 'material') + '.vmt' for name in names}
    routes = {name: route for name, route in routes.items() if route.casefold() in files.names}
    files.unpack(routes.values())
    for name, route in routes.items():
        if (shader := re.match(r'\s*"?(\w+)', files.text(route))):
            profiles[name] = {'shader': shader[1]}
    return particle_render_routes.prepare_world_refraction(document, rules, profiles)


def image_paks(images, catalog, output, name):
    """Paks with these images under <name>/<image>. Their files have names of their own: widgets bring image paks too."""
    if missing := sorted(i for i in images if not sprite_source(catalog, i)):
        raise ValueError('No image ' + ', '.join(missing))
    pak_name = name + '_icons'
    aliases, grouped = {image: f'{name}/{image}' for image in sorted(images)}, {}
    for image in aliases:
        grouped.setdefault(sprite_source(catalog, image), []).append(image)
    recipes = [build_atlas_recipe(sheet, output / 'atlas' / str(i), f'{pak_name}_source_{i}', {sprite_hash(m): m for m in found}, image_aliases=aliases)
               for i, (sheet, found) in enumerate(grouped.items())]
    (output / 'paks' / CLIENT).mkdir(parents=True, exist_ok=True)
    return [output / 'paks' / CLIENT / pak for pak in rui.pack_atlases(recipes, output, pak_name)]


def labels(files, game, route='resource/r1_english.txt'):
    """'#KEY' -> the source game's text, always: a new weapon must not show the text of another one.

    A weapon that the source game left unfinished can have a key without a text. It shows the words of its key."""
    words = config_edits.translations(files.unpack([route])[route].read_bytes())
    return lambda value: words.get(value[1:].casefold()) or key_words(value)


def key_words(value):
    """'#WPN_TITAN_SHOTGUN' -> 'Titan Shotgun'. A word without a vowel is an abbreviation. A description has nothing to say."""
    if not re.fullmatch(r'#[A-Za-z]+(_[A-Za-z0-9]+)+', value):
        return value
    parts = value.split('_')[1:]
    if parts[-1].upper().endswith('DESC'):
        return ''
    return ' '.join(part.capitalize() if re.search('[AEIOU]', part, re.I) else part.upper() for part in parts)


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=1, default=str), encoding='utf-8', newline='\n')

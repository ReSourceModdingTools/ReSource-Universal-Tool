"""The widgets and images of the Titanfall 2 HUD, converted for Season 3. 1 package for every mod that draws with them."""

import json
import re
import shutil
import sys
from pathlib import Path, PurePosixPath

import rut_paths
import rut_job_log

if (folder := str(rut_paths.ROOT / 'modules/ReDeploy/scripts')) not in sys.path:
    sys.path.append(folder)

import atlas_names  # noqa: E402
import package_listings  # noqa: E402
import rui_text_images  # noqa: E402
import rui_universal_port as rui  # noqa: E402
import universal_mod_files  # noqa: E402
import universal_mod_merge as texts  # noqa: E402
import universal_mod_packs as packs  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from pilots import config_edits  # noqa: E402
from rui_atlas_port import _slice_prefix, build_atlas_recipe  # noqa: E402
from rui_fonts import face_slots  # noqa: E402
from rui_native_layout import ARGUMENT_TYPES  # noqa: E402
from rui_pack import encode_default, recompile_project  # noqa: E402
from rui_retail_bridge import adapter_widget, install_program, mesh_widgets  # noqa: E402
from rui_retail_converter import atlas_catalog, sprite_hash, sprite_source  # noqa: E402

# What is converted from Titanfall 2 is a list of the bundled mod. A new widget, group or key cap is a new row there.
LIST = json.loads((rut_paths.MODS / 'tf2-hud-parts/parts.json').read_text(encoding='utf-8'))
FOLDER, NAME = LIST['mod'], LIST['name']
PARTS = 'hud-parts.json'  # what the scripts of the HUD need to know about the packages beside it
PAKS = 'paks/Win64'
WIDGETS = set(LIST['widgets'])
WIDGET_GROUPS, IMAGE_GROUPS = tuple(LIST['widget_groups']), tuple(LIST['image_groups'])
OWN_IMAGE_GROUPS = tuple(LIST['own_image_groups'])  # widgets of Season 3 that ask for images it no longer has


def layout_options(rows):
    """{widget: options of the converter} for arguments that scripts get on top of those of the source: {widget: {argument: its type,
    its value and {style: what it sets there, 1 field or a list}}}. An ability icon of Season 3 is a mask, one of Titanfall 2 has its own colors."""
    options = {}
    for widget, arguments in rows.items():
        styles = {}
        for name, row in arguments.items():
            for style, fields in row['styles'].items():
                styles.setdefault(int(style), {}).update(dict.fromkeys([fields] if isinstance(fields, str) else fields, name))
        options[widget] = dict(
            target_arguments={
                name: (kind := ARGUMENT_TYPES.index(row['type']), encode_default(kind, row['value'])) for name, row in arguments.items()
            },
            target_style_arguments=styles,
        )
    return options


# Key caps keep the geometry of Season 3 and get the border of Titanfall 2: {widget: (border image, new image, width)}.
KEY_BORDER = LIST['key_caps']['border']
KEYCAPS = {widget: (row['border'], row['image'], row['width']) for widget, row in LIST['key_caps']['widgets'].items()}
KEY_HEIGHT, KEY_SLICE = LIST['key_caps']['height'], LIST['key_caps']['slice'][0] / LIST['key_caps']['slice'][1]
KEY_SCALES = dict.fromkeys(range(64, 88, 4), 1.0)  # the animated scales and opacities of a key cap, at rest
TEXT_FILES = {'.gnut', '.nut', '.txt', '.res', '.menu', '.rson', '.json', '.set'}
HUD_ICON = r'"hud_icon"\s*"([^"\n]+)"'


def decode(raw):
    return texts.decode(raw)[0].replace('\r\n', '\n')


def source_folder(tools, source, name, work):
    """{route in lower case: path} of every file below a folder of the source game, each from what counts first in Source.archives()."""
    archives = source.archives()
    order = {str(archive).casefold(): archive for archive in archives}
    rows = {}
    for row in tools.list(archives, '--match', name):
        rows.setdefault(str(Path(row['package'])).casefold(), set()).add(re.sub(r'[\\/]+', '/', row['name']).casefold())
    chosen, known = [], set()
    for key in order:
        if new := rows.get(key, set()) - known:
            known |= new
            chosen.append((order[key], order[key] if order[key].is_dir() else work / str(len(chosen))))

    def export(job):
        tools._json(['export', job[0], '--match', name, '--no-auto-dependencies', '--out', job[1]])

    list(tf2port.side_by_side(export, [job for job in chosen if job[0] != job[1]], 'export'))
    found = {}
    for archive, folder in chosen:
        # Unpacked files are read where they are.
        paths = map(folder.joinpath, (row['name'] for row in tools.list([archive], '--match', name))) if archive == folder else folder.rglob('*')
        for path in paths:
            route = path.relative_to(folder).as_posix().casefold()
            if route.startswith(name) and path.is_file():
                found.setdefault(route, path)
    if not found:
        raise ValueError(f'{source.data["label"]} has no files in {name}')
    return found


def hud_icons(folder):
    """{weapon class: its hud_icon}."""
    icons = {}
    for route, path in folder.items():
        icon = re.search(HUD_ICON, decode(path.read_bytes()))
        if icon:
            icons[PurePosixPath(route).stem] = icon[1]
    return icons


def key_caps(game, images, work):
    """(more_widgets, more_atlases, {key cap widget: route}) for convert_universal."""
    pak = game / PAKS / 'ui.rpak'
    program = install_program(pak.with_suffix('.dll'), work / PAKS)
    rows = []
    for widget, project in rui.retail_projects(pak, list(KEYCAPS), work / 'projects', rut_paths.HOST):
        control = Path(project['project'])
        name = f'{NAME}_{widget}'
        recompile_project(control, work / (name + '.rpak'), private_name=name, with_module=True)
        layout = json.loads(control.read_text(encoding='utf-8'))
        jobs = layout['render_jobs']
        offsets = [job['offset'] for job in jobs['jobs']] + [jobs['bytes_consumed']]
        layout.update(name=name, retail_conversion={'source_name': widget, 'job_offsets': [(at, at) for at in offsets]})
        old, new, _ = KEYCAPS[widget]
        rows.append((work / (name + '.rpak'), adapter_widget(
            layout, program, image_aliases={old: f'{NAME}/{new}'}, source_profile='classic-s3-v39', scalar_overrides=KEY_SCALES
        )))
    manifest = build_atlas_recipe(sprite_source(images, KEY_BORDER), work / 'border', NAME + '_keys', {sprite_hash(KEY_BORDER): KEY_BORDER, KEY_BORDER: KEY_BORDER})
    recipe = json.loads(manifest.read_text())
    atlas = recipe['files'][0]
    border, = atlas['images']
    atlas['images'], atlas['sliceDescriptors'] = _slice_prefix([
        ({**border, 'path': f'{NAME}/{new}'}, [KEY_SLICE] * 4 + [1 / width, 1 / KEY_HEIGHT, 2, 2]) for _, new, width in KEYCAPS.values()
    ])
    atlas['unkCount'] = len(atlas['sliceDescriptors'])
    manifest.write_text(json.dumps(recipe))
    return rows, [manifest], {widget: f'ui/{NAME}_{widget}.rpak' for widget in KEYCAPS}


def own_images(game, images, text_names, work):
    """[UIMG recipe] of the images that widgets of Season 3 still ask for and Season 3 no longer has, under their own names."""
    host = rut_paths.HOST
    paks = package_listings.opened(game / PAKS, 'ui*.rpak', 'common*.rpak', 'startup*.rpak')
    there = atlas_names.target_images(paks, host)
    sheets = {}
    pak = game / PAKS / 'ui.rpak'
    names = [row['name'] for row in rui.list_native_widgets(pak, host) if row['name'].startswith(OWN_IMAGE_GROUPS)]
    asked = set()
    for _, project in rui.retail_projects(pak, names, work / 'projects', host):
        bindings = project.get('preview_bindings', {})
        asked.update(bindings.get('images', {}).values(), bindings.get('image_dependencies', []))
    for image in sorted(asked - set(text_names)):
        if int(sprite_hash(image), 16) not in there and (sheet := sprite_source(images, image)):
            sheets.setdefault(sheet, []).append(image)
    return [
        build_atlas_recipe(sheet, work / 'sheets' / str(at), f'{NAME}_own_{at}', {sprite_hash(i): i for i in found}, image_aliases={i: i for i in found})
        for at, (sheet, found) in enumerate(sheets.items())
    ]


# A text key in a script. One that ends in _ and a joined value stands for every key that starts so.
TEXT_KEY = re.compile(r'"#([A-Za-z0-9_]+)"(\s*\+)?')


def used_texts(scripts, known, words):
    """{key: text} the scripts name, the source game has and this Season 3 has not. known: keys, words: {key: text}, all in lower case."""
    found = {}
    for script in scripts:
        for key, joined in TEXT_KEY.findall(script):
            key = key.casefold()
            for name in ([k for k in words if k.startswith(key)] if joined else [key]):
                if name in words and name not in known:
                    found[name] = words[name]
    return found


def add_texts(tools, source, game, folder, aliases, work, name):
    """Gives a mod the texts that its scripts name and this Season 3 does not have, in every language of the source game.
    name: how the files begin. aliases: {picture in a text: converted picture}."""
    known = set()
    for path in sorted((game / 'platform/resource/localization').rglob('*english*.txt')):
        known |= config_edits.translations(path.read_bytes()).keys()
    scripts = [decode(p.read_bytes()) for p in sorted(folder.rglob('*')) if p.suffix in ('.gnut', '.nut')]
    route_of = f'resource/localization/{name}_{{}}.txt'.format
    written = False
    for route, path in sorted(source_folder(tools, source, 'resource/r1_', work).items()):
        language = PurePosixPath(route).stem.removeprefix('r1_')
        found = used_texts(scripts, known, config_edits.translations(path.read_bytes()))
        if not found:
            continue
        tokens = {key: re.sub(r'%\$([^%]+)%', lambda m: f'%${aliases.get(m[1], m[1])}%', text) for key, text in sorted(found.items())}
        target = folder / route_of(language)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(universal_mod_files.localization_bytes(universal_mod_files.localization_text(tokens, language)))
        written = True
    if written:
        # The game replaces %language% itself. With a line for each file it loads them all, and the last language wins.
        manifest = folder / 'mod.vdf'
        text = manifest.read_text(encoding='utf-8').rstrip()
        manifest.write_text(f'{text[:-1]}    "LocalizationFiles"\n    {{\n        "{route_of("%language%")}" "1"\n    }}\n}}\n', encoding='utf-8', newline='\n')


@rut_job_log.tracked('interface')
def convert(job):
    """Write the packages, and beside them the names and sizes of what is inside."""
    (source_id, root), = job.sources.items()
    profile, tools = tf2port.load_profile(), tf2port.Tools()
    source = tf2port.Source(tools, profile, source_id, root)
    out = job.output / FOLDER

    job.report('Reading the HUD of Titanfall 2')
    ui, *resources = map(source.package, LIST['packages'])
    names = [row['name'] for row in rui.list_native_widgets(ui, rut_paths.HOST)]
    selected = sorted(name for name in names if name in WIDGETS or name.startswith(WIDGET_GROUPS))
    images = atlas_catalog([ui, *resources], job.work / 'images')
    weapons = source_folder(tools, source, 'scripts/weapons/', job.work / 'weapons')
    wanted = {name for name in images if name.startswith(IMAGE_GROUPS)}
    on_mesh = set()
    for path in weapons.values():  # the mods of a weapon have icons too
        text = decode(path.read_bytes())
        wanted.update(re.findall(HUD_ICON, text))
        on_mesh |= mesh_widgets(text)
    for route, path in source_folder(tools, source, 'scripts/vscripts/', job.work / 'scripts').items():
        if route.endswith(('.gnut', '.nut')):
            wanted.update(re.findall(r'\$"((?:' + '|'.join(IMAGE_GROUPS) + r')[^"\n]+)"', decode(path.read_bytes())))
    wanted = sorted(name for name in wanted if sprite_source(images, name))

    job.report(f'Converting {len(selected)} widgets and {len(wanted)} images')
    keys, key_atlases, key_routes = key_caps(job.game, images, job.work / 'keys')
    text_names = rui_text_images.installed(job.game)
    own_atlases = own_images(job.game, images, text_names, job.work / 'own')
    report = rui.convert_universal(
        ui, job.work / 'converted', assets=selected, name=NAME, additional_images=wanted, source_images=images,
        layout_options=layout_options(LIST['script_arguments']), more_widgets=keys, more_atlases=[*key_atlases, *own_atlases],
        faces=face_slots(ui, package_listings.opened(job.game / PAKS, 'ui*.rpak')), text_names=text_names, on_mesh=on_mesh,
    )
    # An image only a map package has is drawn by that map alone; every other one must be there.
    for image in report['missing_images']:
        job.report(f'Titanfall 2 has no image {image} outside its maps')
    for image, places in report.get('blank_defaults', {}).items():
        job.report(f'No image {image} for {", ".join(places)}: it draws nothing until a script sets one')
    shutil.copytree(job.work / 'converted' / PAKS, out / PAKS)
    for program in (job.work / 'keys' / PAKS).iterdir():
        shutil.copyfile(program, out / PAKS / program.name)
    widgets = {row['source_name']: [row['name']] for row in report['widgets']}
    arguments, sizes = {}, {}
    for name in widgets:
        projects = job.work / 'converted/projects'
        own = json.loads((projects / 's3' / name / '0/control.json').read_text(encoding='utf-8'))
        arguments[name] = {a['name']: a['type'] for a in own.get('argument_descriptors', []) if a.get('type') not in ('None', None)}
        layout = json.loads((projects / 'retail' / name / 'control.json').read_text(encoding='utf-8'))['layout']
        sizes[name] = layout['width'], layout['height']
    value = dict(widgets=widgets, arguments=arguments, sizes=sizes, image_aliases=report['image_aliases'], key_routes=key_routes)
    (out / PARTS).write_text(json.dumps(value, indent=1) + '\n', encoding='utf-8', newline='\n')


def installed(game):
    """What convert() wrote, from the installed mod."""
    path = packs.real(game, FOLDER) / PARTS
    if not path.is_file():
        raise ValueError(f'{path} is missing; install the TF|2 HUD parts first')
    return json.loads(path.read_text(encoding='utf-8'))


def settings_names(game):
    """{widget as a settings file names it: its converted one}, empty without the installed parts."""
    if not (packs.real(game, FOLDER) / PARTS).is_file():
        return {}
    return {f'ui/{widget}': f'ui/{made[0]}' for widget, made in installed(game)['widgets'].items()}


def widget_names(game, widgets):
    """{widget: converted name} of the installed parts. A widget they do not have stops the caller."""
    made = installed(game)['widgets']
    if missing := sorted(set(widgets) - made.keys()):
        raise ValueError('The TF|2 HUD parts do not have ' + ', '.join(missing))
    return {widget: made[widget][0] for widget in widgets}

"""The widgets and images of the Titanfall 2 HUD, converted for Season 3. 1 package for every mod that draws with them."""

import json
import re
import shutil
import struct
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path, PurePosixPath

import rut_paths
import rut_job_log

if (folder := str(rut_paths.ROOT / 'modules/ReDeploy/scripts')) not in sys.path:
    sys.path.append(folder)

import atlas_names  # noqa: E402
import rui_text_images  # noqa: E402
import rui_universal_port as rui  # noqa: E402
import universal_mod_merge as texts  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from rui_atlas_port import _slice_prefix, build_atlas_recipe  # noqa: E402
from rui_fonts import face_slots  # noqa: E402
from rui_pack import recompile_project  # noqa: E402
from rui_retail_bridge import adapter_widget, install_program, mesh_widgets  # noqa: E402
from rui_retail_converter import atlas_catalog, sprite_hash, sprite_source  # noqa: E402

FOLDER = 'mods/ResourceTitanfallHudParts'
PARTS = 'hud-parts.json'  # what the scripts of the HUD need to know about the packages beside it
NAME = 'resource_titanfall_hud'
PAKS = 'paks/Win64'
SOURCE_PAKS = 'r2/' + PAKS

WIDGETS = {
    'ability_hud', 'ability_hud_ammo', 'inventory_hud', 'ready_info', 'ammo_counter', 'ammo_status_hint', 'earn_meter', 'meter_hint',
    'score_header', 'killdeath_info', 'damage_indicator', 'damage_flyout', 'hit_indicator', 'spectator_hud',
    'titanfall_timer', 'notification_box', 'battery_hud', 'boost_timed_effect_hud', 'spitfire_crosshair', 'sa3_crosshair',
    'variable_zoom_crosshair',
    # in a Titan and for the Titan of the player
    'core_hint', 'ion_energy_bar', 'ion_energy_bar_fd', 'scorch_hotstreak_bar', 'smart_core', 'tone_tracker_hud', 'lockon_hud',
    'rodeo_alert', 'rodeo_display', 'super_rodeo_hud', 'battery_flyout', 'battery_overhead_indicator_hud', 'overhead_icon_pet_titan',
    'titanfall_timer_world', 'disembarking_progress', 'titan_level_up', 'titan_xp_added', 'grenade_threat_indicator', 'death_icons',
    'new_bt_loadout_flyout', 'dropped_weapon_bt_loadout_flyout', 'buddy_titan_low_power', 'sp_boss_intro', 'wilds_battery_tracker',
    'fra_battery_icon', 'skyway_cockpit_temperature', 'skyway_injector_screen',
    # drawn on the weapons themselves
    'diamond_reticle_rear', 'mk6_ammo_counter', 'pro_screen_panel',
}
WIDGET_GROUPS = ('minimap_', 'gamestate_', 'scoreboard_', 'obituary_', 'crosshair_', 'targetinfo_',
                 'ajax_cockpit_', 'cockpit_', 'helmet_', 'titan_protocol_')
IMAGE_GROUPS = ('rui/hud/', 'rui/titan_loadout/', 'rui/menu/boosts/', 'rui/pilot_loadout/', 'r2_ui/menus/loadout_icons/')
# An ability icon of Season 3 is a mask, one of Titanfall 2 has its own colors: the script picks the blend.
LAYOUT_OPTIONS = {
    'ability_hud': dict(
        target_arguments={'hudIconBlend': (5, struct.pack('<f', 1.0))}, target_style_arguments={6: {'blend': 'hudIconBlend'}}
    )
}
# Key caps keep the geometry of Season 3 and get the border of Titanfall 2: {widget: (border image, new image, width)}.
KEY_BORDER = 'rui/borders/key_border'
KEYCAPS = {
    'key_square_pc': (KEY_BORDER + '_light', KEY_BORDER + '_square', 96),
    'key_rect_pc': (KEY_BORDER + '_rect_light', KEY_BORDER + '_rect', 144),
    'key_wide_pc': (KEY_BORDER + '_wide_light', KEY_BORDER + '_wide', 192),
}
KEY_HEIGHT, KEY_SLICE = 96, 5 / 14
KEY_SCALES = dict.fromkeys(range(64, 88, 4), 1.0)  # the animated scales and opacities of a key cap, at rest
TEXT_FILES = {'.gnut', '.nut', '.txt', '.res', '.menu', '.rson', '.json', '.set'}
HUD_ICON = r'"hud_icon"\s*"([^"\n]+)"'


def newest(folder, stem, suffix):
    """The latest revision of a package: name(11).rpak beside name.rpak."""
    found = {}
    for path in folder.glob(stem + '*.rpak'):
        revision = re.search(suffix, path.stem)
        if (path.stem[: revision.start()] if revision else path.stem) == stem:
            found[int(revision[1]) if revision else 0] = path
    if not found:
        raise ValueError(f'{stem}.rpak is not in {folder}')
    return found[max(found)]


def installed_names(game, widgets):
    """{widget: more names} other mods of this game already use. Older versions made a name from the Titanfall 2 path.

    widgets: {widget: its name now}. Long names are cut, so 2 widgets can differ in the last 8 digits only.
    """
    pattern = re.compile(rf'{NAME}_\w+?_[0-9a-f]{{8}}(?![0-9A-Za-z_])'.encode())
    stems = {name[:-9]: widget for widget, name in widgets.items()}
    current, own, found = set(widgets.values()), game / FOLDER, {}
    for folder, below, files in (game / 'mods').walk(on_error=lambda error: None):
        below[:] = [name for name in below if folder / name != own]
        for file in files:
            if Path(file).suffix.casefold() not in TEXT_FILES:
                continue
            try:
                names = {name.decode() for name in pattern.findall((folder / file).read_bytes())}
            except OSError:
                continue
            for name in names:
                if name not in current and name[:-9] in stems:
                    found.setdefault(stems[name[:-9]], set()).add(name)
    return {widget: sorted(names) for widget, names in found.items()}


def decode(raw):
    return texts.decode(raw)[0].replace('\r\n', '\n')


def source_folder(tools, source, name, work):
    """{route in lower case: path} of every file below a folder of the source game. Archives of 1 map come last."""
    shared = source.data.get('shared_archives', ())
    archives = sorted(source.root.glob(source.data['model_archives']), key=lambda a: (not any(re.search(p, a.name) for p in shared), a.name))
    order = {archive.name.casefold(): archive for archive in archives}
    rows = {}
    for row in tools.list(archives, '--match', name):
        rows.setdefault(Path(row['package']).name.casefold(), set()).add(re.sub(r'[\\/]+', '/', row['name']).casefold())
    chosen, known = [], set()
    for key in order:
        if new := rows.get(key, set()) - known:
            known |= new
            chosen.append((order[key], work / str(len(chosen))))

    def export(job):
        tools._json(['export', job[0], '--match', name, '--no-auto-dependencies', '--out', job[1]])

    with ThreadPoolExecutor() as pool:
        list(pool.map(export, chosen))
    found = {}
    for _, folder in chosen:
        for path in folder.rglob('*'):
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
    for widget, project in rui.retail_projects(pak, list(KEYCAPS), work / 'projects', rui.HOME / 'build/resource_universal.exe'):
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
    """[UIMG recipe] of the images that the minimap widgets of Season 3 still ask for and Season 3 no longer has, under their own names."""
    host = rui.HOME / 'build/resource_universal.exe'
    paks = [pak for stem in ('ui', 'common', 'startup') for pak in sorted((game / PAKS).glob(stem + '*.rpak'))]
    there = {name for pak in paks for atlas in atlas_names.atlases(pak, host) for name in atlas['names']}
    sheets = {}
    pak = game / PAKS / 'ui.rpak'
    names = [row['name'] for row in rui.list_native_widgets(pak, host) if row['name'].startswith('minimap_')]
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


@rut_job_log.tracked('interface')
def convert(job):
    """Write the packages, and beside them the names and sizes of what is inside."""
    (source_id, root), = job.sources.items()
    profile, tools = tf2port.load_profile(), tf2port.Tools()
    source = tf2port.Source(tools, profile, source_id, root)
    out = job.output / FOLDER

    job.report('Reading the HUD of Titanfall 2')
    paks = Path(root) / SOURCE_PAKS
    ui, *resources = (newest(paks, stem, source.data['patch_suffix']) for stem in ('ui', 'common', 'common_mp', 'ui_mp'))
    names = [row['name'] for row in rui.list_native_widgets(ui, rui.HOME / 'build/resource_universal.exe')]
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
    more_names = installed_names(job.game, rui.widget_names(ui, selected, NAME))
    report = rui.convert_universal(
        ui, job.work / 'converted', assets=selected, name=NAME, additional_images=wanted, source_images=images,
        layout_options=LAYOUT_OPTIONS, also_named=more_names, more_widgets=keys, more_atlases=[*key_atlases, *own_atlases],
        faces=face_slots(ui, sorted((job.game / PAKS).glob('ui*.rpak'))), text_names=text_names, on_mesh=on_mesh,
    )
    # An image only a map package has is drawn by that map alone; every other one must be there.
    for image in report['missing_images']:
        job.report(f'Titanfall 2 has no image {image} outside its maps')
    for image, places in report.get('blank_defaults', {}).items():
        job.report(f'No image {image} for {", ".join(places)}: it draws nothing until a script sets one')
    shutil.copytree(job.work / 'converted' / PAKS, out / PAKS)
    for program in (job.work / 'keys' / PAKS).iterdir():
        shutil.copyfile(program, out / PAKS / program.name)
    widgets = {row['source_name']: [row['name'], *row['other_names']] for row in report['widgets']}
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
    path = Path(game) / FOLDER / PARTS
    if not path.is_file():
        raise ValueError(f'{path} is missing; install the TF|2 HUD parts first')
    return json.loads(path.read_text(encoding='utf-8'))


def widget_names(game, widgets):
    """{widget: converted name} of the installed parts. A widget they do not have stops the caller."""
    made = installed(game)['widgets']
    if missing := sorted(set(widgets) - made.keys()):
        raise ValueError('The TF|2 HUD parts do not have ' + ', '.join(missing))
    return {widget: made[widget][0] for widget in widgets}

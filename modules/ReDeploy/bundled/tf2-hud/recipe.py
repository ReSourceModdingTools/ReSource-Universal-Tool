"""The scripts and changed Season 3 files of the Titanfall 2 HUD. Its widgets and images are the HUD parts (tf2-hud-parts)."""

import csv
import json
import re
import shutil
import sys
from pathlib import Path, PurePosixPath

import rut_paths

HERE = Path(__file__).resolve().parent
for folder in (HERE, *(rut_paths.ROOT / f for f in ('modules/RePort/porting', 'modules/ReInterface/rui', 'modules/ReDeploy/scripts'))):
    if str(folder) not in sys.path:
        sys.path.insert(0, str(folder))

import ai_settings  # noqa: E402
import hud_overrides  # noqa: E402
import hud_scripts  # noqa: E402
import rui_crosshair  # noqa: E402
import rui_hud  # noqa: E402
import rui_lifetime  # noqa: E402
import universal_mod_merge as texts  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from pilots import config_edits  # noqa: E402
from rui_hud import PAKS, decode, hud_icons  # noqa: E402
from rui_retail_converter import atlas_catalog, sprite_hash, sprite_source  # noqa: E402
from weapon_config import parse_keyvalues  # noqa: E402

FOLDER = 'mods/ResourceTitanfallHUD'
CLASS = re.compile(r'"([ms]p_\w+)"')


def shared_icons(own, source, aliases):
    """{Season 3 icon: converted icon} of the weapons both games have, where the answer is the same for every such weapon."""
    found = {}
    for weapon in own.keys() & source.keys():
        found.setdefault(own[weapon], set()).add(aliases.get(source[weapon]))
    return {icon: next(iter(new)) for icon, new in found.items() if len(new) == 1 and None not in new and icon not in aliases}


def used_classes(tools, game, work):
    """The weapon classes Season 3 gives to players: its weapon and ability items and its loot table."""
    pak = game / PAKS / 'common.rpak'
    found = set()
    for index, args in enumerate((
        ('--type', 'stgs', '--match', 'settings/itemflav/loot/*'),
        ('--type', 'stgs', '--match', 'settings/itemflav/ability/*'),
        ('--type', 'dtbl', '--guid', tf2port.name_guid('datatable/survival_loot.rpak')),
    )):
        folder = work / str(index)
        tools._json(['export', pak, *args, '--no-auto-dependencies', '--out', folder])
        names = {
            name for path in folder.rglob('*') if path.suffix in ('.json', '.csv') and path.name != 'resource-export.json'
            for name in CLASS.findall(path.read_text(encoding='utf-8'))
        }
        if not names:
            raise ValueError(f'{pak} names no weapon in {args[-1]}')
        found |= names
    return found


def overviews(tools, game, work):
    """{overview image: width of its texture} of the maps of this game."""
    archives = sorted((game / 'vpk').glob('*client*_dir.vpk'))
    tools._json(['export', *archives, '--match', 'resource/overviews/*', '--no-auto-dependencies', '--out', work / 'texts'])
    widths = {}
    for path in sorted((work / 'texts').rglob('*.txt')):
        images = {
            node.value.value.replace('\\', '/')
            for level in parse_keyvalues(decode(path.read_bytes())).nodes for group in level.children
            for node in group.children if node.value and node.value.value.replace('\\', '/').startswith('overviews/')
        }
        pak = game / PAKS / (path.stem + '.rpak')
        if not images - widths.keys() or not pak.is_file():
            continue
        atlases = work / 'atlases'
        catalog = atlas_catalog([pak], atlases)
        for image in images:
            if metadata := sprite_source(catalog, image):
                document = json.loads(Path(metadata).read_text(encoding='utf-8'))
                rows = [dict(zip(document['columns'], row)) for row in document['rows']]
                key = sprite_hash(image)
                widths[image] = next(int(r['width']) for r in rows if r['name'] == image or r['hash'].lower().removeprefix('0x') == key)
        if atlases.is_dir():  # a map package without images makes no folder
            shutil.rmtree(atlases)
    return widths


def table(tools, pak, name, work):
    """The rows of a data table of the source game."""
    tools._json(['export', pak, '--type', 'dtbl', '--guid', tf2port.name_guid(f'datatable/{name}.rpak'), '--no-auto-dependencies', '--out', work])
    path = next(work.rglob('*.csv'), None)
    if path is None:
        raise ValueError(f'{pak} has no table {name}')
    with path.open(encoding='utf-8', newline='') as stream:
        return list(csv.DictReader(stream))[:-1]  # the last row has the types of the columns


# The popup beside the meter: {name in the script: key in the texts of Titanfall 2}.
EARN_TEXTS = {'titanReady': '#TITAN_READY', 'titanEarned': '#TITAN_EARNED_DELTA_COMPACT', 'boostEarned': '#BOOST_EARNED_DELTA_COMPACT'}
# The announcement of a boost: its weapon has the keys of the texts.
READY_TEXT = re.compile(r'"(?:readymessage|readyhint)"\s*"(#[^"\n]+)"', re.I)


def earn_data(tools, source, game, parts, work):
    common = rui_hud.newest(Path(source.root) / rui_hud.SOURCE_PAKS, 'common', source.data['patch_suffix'])
    objects, rewards = (table(tools, common, name, work / name) for name in ('earn_meter_mp', 'burn_meter_rewards'))
    words = {}
    for path in rui_hud.source_folder(tools, source, 'resource/r1_english.txt', work / 'texts').values():
        words.update(config_edits.translations(path.read_bytes()))
    known = set()
    for path in sorted((game / 'platform/resource/localization').rglob('*english*.txt')):
        known |= config_edits.translations(path.read_bytes()).keys()
    for row in (*objects, *rewards):
        for key in ('nameText', 'name'):
            if key in row:
                row[key] = config_edits.labelled(row[key], known, words)
    shown = {name: config_edits.labelled(key, known, words) for name, key in EARN_TEXTS.items()}
    for path in rui_hud.source_folder(tools, source, 'scripts/weapons/', work / 'weapons').values():
        for key in READY_TEXT.findall(decode(path.read_bytes())):
            if (text := config_edits.labelled(key, known, words)) != key:
                shown[key] = text
    popup = parts['widgets'].get('ready_info')
    return hud_scripts.earn_data(
        objects, rewards, shown, parts['image_aliases'], popup and f'ui/{popup[0]}.rpak', parts['sizes'].get('ready_info', (1920, 1080)),
    )


def write_overrides(job, routes, config_routes, weapons, widths, used):
    platform, target = job.game / 'platform', job.output / FOLDER / 'overrides'

    def change(path, edit_text):
        text, encoding = texts.decode(path.read_bytes())
        newline = '\r\n' if '\r\n' in text else '\n'
        old = text.replace('\r\n', '\n')
        new = edit_text(old)
        if new is None or new == old:
            return
        out = target / path.relative_to(platform)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(texts.encode(new.replace('\n', newline), encoding))

    def edited(route, operation):
        def run(text):
            edit = hud_overrides.Edit(route, text)
            operation(edit)
            return edit.text

        path = platform / route
        if not path.is_file():
            raise ValueError(f'{path} is missing')
        change(path, run)

    for route, operation in hud_overrides.scripts(widths).items():
        edited(route, operation)
    boards = {old: new for old, new in routes.items() if old.startswith(('ui/scoreboard_', 'ui/score_header.'))}
    for route in hud_overrides.LAYOUTS:
        edited(route, lambda edit: hud_overrides.named_widgets(edit, boards))
    marks = {old.removesuffix('.rpak'): new.removesuffix('.rpak') for old, new in routes.items() if old.startswith('ui/targetinfo_')}
    for path in sorted((platform / 'scripts/aisettings').glob('*.txt')):
        def marked(text):
            new = re.sub(r'"([^"\n]+)"', lambda m: f'"{marks.get(m[1], m[1])}"', text)
            return text if new == text else ai_settings.engine_names(new)

        change(path, marked)
    # Season 3 still has the configs of Titanfall 2 weapons it does not use. Those get their own crosshair back.
    for path in sorted((platform / 'scripts/weapons').glob('*.txt')):
        source = weapons.get(f'scripts/weapons/{path.name}'.casefold())
        if source is None or path.stem in used:
            continue
        text = decode(source.read_bytes())
        if any(node.key.value.casefold() == 'weapondata' for node in parse_keyvalues(text).nodes):
            change(path, lambda own: rui_crosshair.port_crosshair(own, text, config_routes, lambda name: decode(weapons[f'scripts/weapons/{name}'.casefold()].read_bytes())))


def build(job):
    (source_id, root), = job.sources.items()
    profile, tools = tf2port.load_profile(), tf2port.Tools()
    source = tf2port.Source(tools, profile, source_id, root)
    scripts = job.output / FOLDER / 'scripts/vscripts'
    parts = rui_hud.installed(job.game)
    widgets, arguments, sizes, aliases, key_routes = (parts[k] for k in ('widgets', 'arguments', 'sizes', 'image_aliases', 'key_routes'))

    job.report('Writing the scripts of the HUD')
    ui = rui_hud.newest(Path(root) / rui_hud.SOURCE_PAKS, 'ui', source.data['patch_suffix'])
    weapons = rui_hud.source_folder(tools, source, 'scripts/weapons/', job.work / 'weapons')
    icons = hud_icons(weapons)
    restarted = rui_lifetime.restarted_sources(
        hud_scripts.replacements(widgets), ui.with_suffix('.dll'), sorted((job.game / PAKS).glob('ui*.dll'))
    )
    own_paks = [str(p) for p in sorted((job.game / PAKS).glob('ui*.rpak'))]
    own = {hud_scripts.pak(row['name'].casefold()) for row in tools.listed(own_paks) if row['type'] == 'ui'}
    own_icons = hud_icons({p.name: p for p in (job.game / 'platform/scripts/weapons').glob('*.txt')})
    script_aliases = {**aliases, **shared_icons(own_icons, icons, aliases)}
    vscripts = job.game / 'platform/scripts/vscripts'
    ui_keys, client_keys = hud_scripts.keycaps(decode((vscripts / 'ui/_embedded_text.nut').read_bytes()), key_routes)
    for name, text in {
        'cl_resource_titanfall_hud_contracts': hud_scripts.contracts(widgets, arguments, sizes, restarted, own),
        'cl_resource_titanfall_hud_assets': hud_scripts.images(script_aliases, icons),
        'cl_resource_titanfall_keycaps': client_keys,
        'ui_resource_titanfall_keycaps': ui_keys,
        'sh_resource_tf2_earn_data': earn_data(tools, source, job.game, parts, job.work / 'earn'),
    }.items():
        (scripts / (name + '.gnut')).write_text(text, encoding='utf-8', newline='\n')

    job.report('Preparing your Season 3 files for the HUD')
    routes = {f'ui/{name}.rpak': f'ui/{new[0]}.rpak' for name, new in widgets.items()}
    write_overrides(
        job, routes, rui_crosshair.config_routes(routes, aliases), weapons,
        overviews(tools, job.game, job.work / 'overviews'), used_classes(tools, job.game, job.work / 'classes'),
    )

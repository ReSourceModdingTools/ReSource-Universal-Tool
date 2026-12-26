"""Titans that work: their classes, NPC types, behaviors and loadouts from Titanfall 2, and the game's own Titan scripts brought back."""

import csv
from pathlib import Path
import sys

import rut_paths

HERE = Path(__file__).resolve().parent
for _folder in ('modules/RePort/porting', 'modules/ReBuild/ai_authoring', 'modules/ReInterface/rui'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.insert(0, str(rut_paths.ROOT / _folder))

import ai_data  # noqa: E402
import npc_mods  # noqa: E402
import rui_hud  # noqa: E402
import titan_classes  # noqa: E402
import titan_damage  # noqa: E402
import titan_npcs  # noqa: E402
import titans  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from pilots import config_edits, effects  # noqa: E402
from weapons import assets, lacking  # noqa: E402
from weapons.source_files import SourceFiles  # noqa: E402

FOLDER = 'mods/ResourceTitansGameplay'  # the game loads paks in the order of the folder names and never waits for a later one: this name comes after ResourceTitans
BODIES = 'ResourceTitans'  # made by tf2-titans
WEAPONS = 'ResourceTitanWeapons'  # made by tf2-titan-weapons
TEXTS = ('#NPC_AUTO_TITAN', '#NPC_AUTO_TITAN_ENHANCED', '#HOLD_TO_EMBARK', '#PRESS_TO_EMBARK',
         '#RODEO_BATTERY_REMOVAL_ANNOUNCEMENT', '#RODEO_BATTERY_REMOVAL_ANNOUNCEMENT_SUBTEXT',
         '#RODEO_STOLE_BATTERY_ANNOUNCEMENT', '#RODEO_STOLE_BATTERY_ANNOUNCEMENT_SUBTEXT')  # shown by the scripts
DOME = 'models/fx/xo_shield.mdl'  # the shield over a Titan that landed
DOME_EFFECT = 'P_shield_hld_01_CP'  # what is seen of it. Season 3 has the effect, but not the models that draw it
NAMESPACE = 'resource/tf2/titan_gameplay'
DATA = 'scripts/vscripts/sh_resource_tf2_titan_data.gnut'
DAMAGE = 'scripts/vscripts/cl_resource_tf2_titan_damage.gnut'
ENGLISH = 'resource/r1_english.txt'


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8', newline='\n')


def converted_models(job, tools, profile, source, names, mod):
    """{source model: its place in Season 3} from the paks of a mod that is installed before."""
    paks = sorted((job.game / 'mods' / mod / 'paks/Win64').glob('*.rpak'))
    if not paks:
        raise ValueError(f'{mod} is not in {job.game}. Install it first.')
    content = sorted({a['name'] for pak in paks for a in tf2port.made(tools, pak).values() if a['type'] == 'mdl_'})
    routes = {}
    for name, found in zip(names, source.named_models(names)):
        if not found:
            continue
        places = tf2port.ported_routes(profile, content, found[1], found[2])
        if len(places) != 1:
            raise ValueError(f'{mod} has {len(places)} models for {name}. Install it again.')
        routes[name] = places[0]
    return routes


def converted_effects(job, tools, profile, source, files, names):
    """The paks with these effects of the source game under names of this mod, and with what draws them, in load order."""
    name, work = 'resource_titan_gameplay', job.work / 'effects'
    document = effects.compiled(files, names, NAMESPACE)
    materials, models = effects.needs(document)
    bound, paks = assets.effect_materials(materials, files, work / 'materials', namespace=NAMESPACE, name=name, tools=tools, source=source,
                                          profile=profile, game=job.game)
    routes = tf2port.port_models(sorted(models), work / 'models', name + '_models', game=job.game, source_root=source.root,
                                 work=work / 'model-work', tools=tools, source=source, report=job.report) if models else {}
    if models:
        paks.append(work / 'models/paks' / lacking.CLIENT / (name + '_models.rpak'))
    return [*paks, effects.write(effects.bind(document, bound, routes), work / (name + '_effects.rpak'))]


def table(tools, pak, name, work):
    tools._json(['export', pak, '--type', 'dtbl', '--guid', tf2port.name_guid(f'datatable/{name}.rpak'), '--no-auto-dependencies', '--out', work])
    path = next(work.rglob('*.csv'), None)
    if path is None:
        raise ValueError(f'{pak} has no table {name}')
    with path.open(encoding='utf-8', newline='') as stream:
        return list(csv.DictReader(stream))[:-1]  # the last row has the types of the columns


def labels(job, files):
    """'#KEY' -> the text of the source game when this Season 3 does not know the key."""
    known = set()
    for path in (job.game / 'platform/resource/localization').rglob('*english*.txt'):
        known |= config_edits.translations(path.read_bytes()).keys()
    words = config_edits.translations(files.unpack([ENGLISH])[ENGLISH].read_bytes())
    return lambda key: config_edits.labelled(key, known, words).replace('"', "'")


def npc_types(job, folder, files, classes, routes, label):
    """Write the types with their behaviors. Season 3 has 2 of the types itself; those get the class and body of the source game."""
    texts, missing = titan_npcs.types(files.names, files.text, classes)
    if missing:
        job.report(f'{len(missing)} NPC types name a class that Titanfall 2 itself does not have: ' + ', '.join(sorted(missing)))
    out = folder / 'overrides'
    index = {name.casefold() for name in ai_data.index_names([job.game])}
    for name, text in texts.items():
        if f'{name}.txt' in index:
            own = titan_npcs.flat(text)
            rows = [(key, pattern.search(own)) for key, pattern in (('DefaultModelName', titan_npcs.MODEL), ('npc_titan_player_settings', titan_npcs.CLASS))]
            values = {key: titan_npcs.convert(found[0], routes, classes).split('"')[1] for key, found in rows if found}
            npc_mods.set_values(job.game, folder, f'{name}.txt', [{'key': k, 'value': v} for k, v in values.items()])
        else:
            write(out / titan_npcs.SETTINGS / f'{name}.txt', titan_npcs.convert(text, routes, classes, label))
    npc_mods.add_types(job.game, folder)

    have = {name.casefold() for name in ai_data.behavior_names([job.game])}
    wanted = [name for name in titan_npcs.behaviors(texts) if name not in have]
    for name in wanted:
        write(out / titan_npcs.BEHAVIORS / f'{name}.txt', files.text(f'{titan_npcs.BEHAVIORS}{name}.txt').replace('\r\n', '\n'))
    listed = ai_data.required([job.game], *(ai_data.BEHAVIOR[k] for k in ('folder', 'index')))
    write(out / titan_npcs.BEHAVIORS / listed.name, '\n'.join([listed.read_text(encoding='utf-8-sig').rstrip(), *wanted, '']))
    return sorted(texts)


def build(job):
    ((source_id, root),) = job.sources.items()
    folder = job.output / FOLDER
    # A changed Season 3 script stops the job before the long part.
    for edits in sorted((HERE / 'edits').glob('*.json')):
        npc_mods.edit_scripts(job.game, folder, edits)
    profile, tools = tf2port.load_profile(), tf2port.Tools()
    source = tf2port.Source(tools, profile, source_id, root)
    files = SourceFiles(tools, source, job.work / 'files')
    rows = titan_classes.roster(files.names, files.text)
    if not rows:
        raise ValueError(f'{source.data["label"]} has no Titan classes')
    everything = titans.roster(files.names, files.text)
    routes = converted_models(job, tools, profile, source, sorted({m for r in rows for m in r['models']} | set(titans.models(everything))), BODIES)
    damage = titan_damage.families(files.names, files.text)
    broken = {**routes, **converted_models(job, tools, profile, source, titan_damage.gibs(damage), BODIES)}
    write(folder / DAMAGE, titan_damage.script(damage, titan_damage.bodies(rows, damage), broken))
    dome = converted_models(job, tools, profile, source, [DOME], WEAPONS)[DOME]
    common = rui_hud.newest(Path(root) / rui_hud.SOURCE_PAKS, 'common', source.data['patch_suffix'])
    properties = table(tools, common, 'titan_properties', job.work / 'table')
    label = labels(job, files)
    kinds = npc_types(job, folder, files, {row['id']: row['settings']['global']['bodymodel'] for row in rows}, routes, label)
    for row in rows:
        for values in (row['settings']['global'], *row['settings']['mods'].values()):
            values.update({key: label(value) for key, value in values.items() if key.casefold() == 'printname'})
    write(folder / DATA, titan_npcs.script(rows, properties, kinds, sorted(set(routes.values())), dome,
                                          f'{NAMESPACE}/{DOME_EFFECT}', {key: label(key) for key in TEXTS}, source.camos()))
    job.report(f'Making {len(rows)} Titan classes and {len(kinds)} NPC types')
    drawn = converted_effects(job, tools, profile, source, files, [DOME_EFFECT])
    # The 2 mods this one is made for count even while the user has them switched off.
    installed = tf2port.installed_guids(tools, job.game)[0].union(
        *(tf2port.made(tools, pak) for mod in (BODIES, WEAPONS) for pak in (job.game / 'mods' / mod / 'paks/Win64').glob('*.rpak')))
    for platform in profile['port']['platforms']:
        stock = job.game / 'paks' / platform / 'common.rpak'
        if stock.is_file():
            work = job.work / 'classes' / platform
            work.mkdir(parents=True, exist_ok=True)
            always = sorted({pak for kind in lacking.ALWAYS for pak in stock.parent.glob(kind)})
            loaded = installed | {tf2port.guid_key(a['guid']) for a in tools.listed(always) if a.get('guid')}
            pak = titan_classes.build(rows, routes, tools=tools, stock=stock, server=Path(root) / 'server.dll', work=work,
                                      held=lambda name: tf2port.name_guid(name) in loaded, report=job.report)
            if late := tf2port.loaded_too_late(tools, job.game, folder, pak):
                raise ValueError(f'{folder.name} needs assets of mods that the game loads after it: ' + ', '.join(sorted(late)))
            # A dedicated server draws nothing.
            tf2port.stage_paks([*drawn, pak] if platform == lacking.CLIENT else [pak], folder, platform, game=job.game, report=job.report)

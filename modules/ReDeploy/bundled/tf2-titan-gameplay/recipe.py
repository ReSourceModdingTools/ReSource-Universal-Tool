"""Titans that work: their classes, NPC types, behaviors and loadouts from Titanfall 2, and the game's own Titan scripts brought back."""

import csv
import json
from pathlib import Path, PurePosixPath
import re
import sys

import rut_paths

HERE = Path(__file__).resolve().parent
for _folder in ('modules/RePort/porting', 'modules/ReBuild/ai_authoring', 'modules/ReInterface/rui'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.insert(0, str(rut_paths.ROOT / _folder))

import ai_data  # noqa: E402
import npc_mods  # noqa: E402
import port_camos  # noqa: E402
import rui_hud  # noqa: E402
import runtime_skins  # noqa: E402
import titan_classes  # noqa: E402
import titan_damage  # noqa: E402
import titan_impacts  # noqa: E402
import titan_mods  # noqa: E402
import port_sounds  # noqa: E402
import titan_npcs  # noqa: E402
import titan_voices  # noqa: E402
import titans  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
import effect_identity  # noqa: E402
from pilots import effects  # noqa: E402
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
KIT = 'TITAN_TITANFALL_PASSIVE'  # the passives that say how a Titan arrives
NAMESPACE = 'resource/tf2/titan_gameplay'  # of the converted effects in the texts, until they get their final names
TABLES = 'resource/tf2/landing'  # the engine compares only the first 31 letters of 2 table names, so this is short
STAGGER = 'scripts/vscripts/titan/sh_titan.gnut'
LANDING = 'scripts/vscripts/titan/_titan_hotdrop.gnut'
DATA = 'scripts/vscripts/sh_resource_tf2_titan_data.gnut'
VOICE = 'scripts/vscripts/sh_resource_tf2_titan_voice_data.gnut'
DAMAGE = 'scripts/vscripts/cl_resource_tf2_titan_damage.gnut'


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8', newline='\n')


def script_effects(folder):
    """The converted effects that the scripts of the mod start."""
    texts = (path.read_text(encoding='utf-8') for path in sorted((folder / 'scripts').rglob('*.gnut')))
    return sorted({name for text in texts for name in re.findall(rf'\$"{NAMESPACE}/([^"/]+)"', text)} - {DOME_EFFECT})


def converted_effects(job, tools, profile, source, files, names):
    """The paks with these effects of the source game and with what draws them, in load order. The texts of the mod get their final names."""
    name, work = 'resource_titan_gameplay', job.work / 'effects'
    document = assets.compiled(files, names, NAMESPACE, {n.casefold() for n in assets.effect_names(files)})
    materials, models = effects.needs(document)
    document, final = effect_identity.of_mod(document, files, materials, models)
    effect_identity.rename_folder(job.output / FOLDER, final)
    bound, paks = assets.effect_materials(materials, files, work / 'materials', name=name, tools=tools, source=source, profile=profile, game=job.game)
    routes = tf2port.port_models(sorted(models), work / 'models', name + '_models', game=job.game, source_root=source.paths,
                                 work=work / 'model-work', tools=tools, source=source, report=job.report) if models else {}
    if models:
        paks.append(work / 'models/paks' / lacking.CLIENT / (name + '_models.rpak'))
    return [*paks, effects.write(effects.bind(document, bound, routes), work / (name + '_effects.rpak'))]


def table_file(tools, pak, name, work):
    tf2port.export_data(tools, pak, ['--type', 'dtbl', '--guid', tf2port.name_guid(f'datatable/{name}.rpak')], work)
    path = next(work.rglob('*.csv'), None)
    if path is None:
        raise ValueError(f'{pak} has no table {name}')
    return path


def table(tools, pak, name, work):
    with table_file(tools, pak, name, work).open(encoding='utf-8', newline='') as stream:
        return list(csv.DictReader(stream))[:-1]  # the last row has the types of the columns


def voice_lines(job, tools, root, common, rows):
    """The script with what the Titans say to their Pilot; without the sound bank of the source game the Titans stay silent."""
    from miles_v13_import import LegacyBank

    conversations = table(tools, common, 'titan_os_conversations', job.work / 'conversations')
    bank = port_sounds.source_install([root])[1]
    if bank is None:
        job.report('The source game has no sound bank, so the Titans do not speak')
    names = titan_voices.voices(rows)
    spoken = titan_voices.lines(names, [row['conversationname'] for row in conversations], LegacyBank(bank).events if bank else ())
    if bank and (silent := [name for name in names if name not in spoken]):
        job.report('These Titan voices have no sounds in the source game: ' + ', '.join(silent))
    return titan_voices.script(conversations, spoken)


def nose_arts(entries, routes):
    """[(converted model, the skin mods of its nose arts)] from the list of the source game with the skins of its models."""
    mods = {route: runtime_skins.decal_mods(entries.get(PurePosixPath(model.replace('\\', '/')).name.casefold(), {})) for model, route in routes.items()}
    return sorted((route, names) for route, names in mods.items() if names)


def npc_types(job, folder, files, classes, routes, label, landing):
    """Write the types with their behaviors. Season 3 has 2 of the types itself; those get the class and body of the source game."""
    texts, missing = titan_npcs.types(files.names, files.text, classes)
    if missing:
        job.report(f'{len(missing)} NPC types name a class that Titanfall 2 itself does not have: ' + ', '.join(sorted(missing)))
    out = folder / 'overrides'
    index = {name.casefold() for name in ai_data.index_names([job.game])}
    for name, text in texts.items():
        text = landing.setting(text)
        if f'{name}.txt' in index:
            own = titan_npcs.flat(text)
            rows = [(key, pattern.search(own)) for key, pattern in (('DefaultModelName', titan_npcs.MODEL), ('npc_titan_player_settings', titan_npcs.CLASS))]
            values = {key: titan_npcs.convert(found[0], routes, classes).split('"')[1] for key, found in rows if found}
            if found := titan_impacts.SETTING.search(own):
                values[found['key']] = found['value']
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
    routes = titan_mods.converted_models(job, tools, profile, source, sorted({m for r in rows for m in r['models']} | set(titans.models(everything))), BODIES)
    damage = titan_damage.families(files.names, files.text)
    broken = {**routes, **titan_mods.converted_models(job, tools, profile, source, titan_damage.gibs(damage), BODIES)}
    write(folder / DAMAGE, titan_damage.script(damage, titan_damage.bodies(rows, damage), broken))
    dome = titan_mods.converted_models(job, tools, profile, source, [DOME], WEAPONS)[DOME]
    common = source.package('common')
    properties = titan_npcs.with_passives(table(tools, common, 'titan_properties', job.work / 'table'),
                                          table(tools, common, 'default_titan_loadouts', job.work / 'defaults'))
    kits = [row['passive'] for row in table(tools, common, 'titan_passives', job.work / 'passives') if row['type'] == KIT]
    camos = port_camos.menu_patterns(table_file(tools, common, 'camo_skins', job.work / 'camos'))
    label = titan_mods.labels(job, files)
    landing = titan_impacts.LandingTables(files, job.game, (job.game / 'platform' / LANDING).read_text(encoding='utf-8', errors='replace'), rows, TABLES)
    definitions = ai_data.required([job.game], *titan_impacts.DEFINITIONS.rsplit('/', 1))
    landings = landing.write(folder, definitions.read_text(encoding='utf-8-sig'), NAMESPACE)
    kinds = npc_types(job, folder, files, {row['id']: row['settings']['global']['bodymodel'] for row in rows}, routes, label, landing)
    for row in rows:
        for values in (row['settings']['global'], *row['settings']['mods'].values()):
            values.update({key: label(value) for key, value in values.items() if key.casefold() == 'printname'})
    write(folder / DATA, titan_npcs.script(rows, properties, kinds, sorted(set(routes.values())), dome,
                                          f'{NAMESPACE}/{DOME_EFFECT}', {key: label(key) for key in TEXTS}, camos, kits, nose_arts(source.runtime_skins(), routes), sorted(landing.names.values()),
                                          json.loads((HERE / 'passives.json').read_text(encoding='utf-8')), titan_npcs.stagger(files.text(STAGGER))))
    write(folder / VOICE, voice_lines(job, tools, root, common, rows))
    job.report(f'Making {len(rows)} Titan classes and {len(kinds)} NPC types')
    drawn = converted_effects(job, tools, profile, source, files, sorted({DOME_EFFECT, *script_effects(folder), *landings}))
    # The 2 mods this one is made for count even while the user has them switched off.
    titan_mods.add_classes(job, folder, rows, routes, source=source, tools=tools, profile=profile, mods=(BODIES, WEAPONS), drawn=drawn)

"""What Titans of any game need to work: the game's own Titan scripts brought back, and the behaviors, effects and rules of Titanfall 2."""

import json
from pathlib import Path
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
import titan_classes  # noqa: E402
import titan_impacts  # noqa: E402
import titan_mods  # noqa: E402
import titan_npcs  # noqa: E402
import titan_voices  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
import effect_identity  # noqa: E402
from pilots import character_models, effects, first_person_moves, movement_profile, pilot_classes  # noqa: E402
from weapons import assets, lacking, status_effects  # noqa: E402
from weapons.sequence_effects import SequenceEffects  # noqa: E402
from weapons.source_files import SourceFiles  # noqa: E402

FOLDER = 'mods/ResourceTitansCore'  # its scripts come before those of the mods with Titans, whose folder names come later
BASICS = 'ResourceTitanBasics'  # made by titan-basics
TEXTS = ('#NPC_AUTO_TITAN', '#NPC_AUTO_TITAN_ENHANCED', '#HOLD_TO_EMBARK', '#PRESS_TO_EMBARK',
         '#RODEO_BATTERY_REMOVAL_ANNOUNCEMENT', '#RODEO_BATTERY_REMOVAL_ANNOUNCEMENT_SUBTEXT',
         '#RODEO_STOLE_BATTERY_ANNOUNCEMENT', '#RODEO_STOLE_BATTERY_ANNOUNCEMENT_SUBTEXT')  # shown by the scripts
DOME = 'models/fx/xo_shield.mdl'  # the shield over a Titan that landed
DOME_EFFECT = 'P_shield_hld_01_CP'  # what is seen of it. Season 3 has the effect, but not the models that draw it
KIT = 'TITAN_TITANFALL_PASSIVE'  # the passives that say how a Titan arrives
NAMESPACE = 'resource/tf2/titan_gameplay'  # of the converted effects in the texts, until they get their final names
EMBARKS = 'scripts/vscripts/titan/sh_titan_embark.gnut'  # the moves into a Titan, in first person too
STAGGER = 'scripts/vscripts/titan/sh_titan.gnut'
LANDING = 'scripts/vscripts/titan/_titan_hotdrop.gnut'
DATA = 'scripts/vscripts/sh_resource_tf2_titan_data.gnut'
PILOT = 'scripts/vscripts/sh_resource_tf2_titan_pilot_data.gnut'
VOICE = 'scripts/vscripts/sh_resource_tf2_titan_voice_data.gnut'


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8', newline='\n')


def script_effects(folder):
    """The converted effects that the scripts of the mod start."""
    texts = (path.read_text(encoding='utf-8') for path in sorted((folder / 'scripts').rglob('*.gnut')))
    return sorted({name for text in texts for name in re.findall(rf'\$"{NAMESPACE}/([^"/]+)"', text)} - {DOME_EFFECT})


def converted_effects(job, tools, profile, source, files, names):
    """The paks with these effects of the source game and with what draws them, in load order. The texts of the mod get their final names."""
    name, work = 'resource_titan_systems', job.work / 'effects'
    document = assets.compiled(files, names, NAMESPACE, {n.casefold() for n in assets.effect_names(files)})
    materials, models = effects.needs(document)
    document, final = effect_identity.of_mod(document, files)
    effect_identity.rename_folder(job.output / FOLDER, final)
    bound, paks = assets.effect_materials(materials, files, work / 'materials', name=name, tools=tools, source=source, profile=profile, game=job.game)
    routes = tf2port.port_models(sorted(models), work / 'models', name + '_models', game=job.game, source_root=source.paths,
                                 work=work / 'model-work', tools=tools, source=source, report=job.report) if models else {}
    if models:
        paks.append(work / 'models/paks' / lacking.CLIENT / (name + '_models.rpak'))
    return [*paks, effects.write(effects.bind(document, bound, routes), work / (name + '_effects.rpak'))]


def pilot_body(job, source, files, port):
    """(paks, [body, arms] in the game) of a Pilot with his moves into, on and out of a Titan.

    A character of Season 3 has next to none of these moves, and a move only plays on the rig that it was made for. So the scripts
    let this body play them, unseen, and the player's own body and arms follow its bones. All Pilots of a source game have the
    same moves, so 1 is enough."""
    read = movement_profile.extract_sets(port['tools'], source)
    rows = pilot_classes.roster(read.names, lambda name: read(name, job.work / 'sets'))
    if not rows:
        raise ValueError(f'{source.data["label"]} has no Pilot classes')
    models = [rows[0][kind] for kind in ('body', 'arms')]
    started = SequenceEffects(models, files, name='resource_titan_pilot', work=job.work / 'pilot-effects', report=job.report, **port)
    cameras = first_person_moves.Cameras(first_person_moves.unshown(files.text(EMBARKS)))
    pak, routes = character_models.port(models, 'resource_titan_pilot', work=job.work / 'pilot', report=job.report,
                                        change=tf2port.in_turn(started.link, cameras.link), **port)
    if not cameras.seen:
        raise ValueError(f'The Pilots of {source.data["label"]} have none of the first person moves that {EMBARKS} names')
    return [pak, *started.paks(routes)], [routes[name] for name in models]


def pilot_script(models):
    """The function that gives the scripts the models of pilot_body()."""
    name = 'ResourceTF2TitanData_PilotBodies'
    listed = ', '.join(f'$"{model}"' for model in models)
    return f'global function {name}\n\narray<asset> function {name}()\n{{\n\treturn [ {listed} ]\n}}\n'


def behaviors(job, folder, files, classes):
    """The behaviors that the Titans of the source game and the scripts of this mod ask for and this game lacks, with the list of all behaviors."""
    texts, _ = titan_npcs.types(files.names, files.text, classes)
    out = folder / 'overrides' / titan_npcs.BEHAVIORS
    have = {name.casefold() for name in ai_data.behavior_names([job.game])}
    there = {name.removeprefix(titan_npcs.BEHAVIORS).removesuffix('.txt') for name in files.names if name.startswith(titan_npcs.BEHAVIORS)}
    asked = {name.casefold() for path in folder.rglob('*.*nut') for name in re.findall(r'"(\w+)"', path.read_text(encoding='utf-8', errors='replace'))} & there
    wanted = sorted((asked | set(titan_npcs.behaviors(texts))) - have)
    for name in wanted:
        write(out / f'{name}.txt', files.text(f'{titan_npcs.BEHAVIORS}{name}.txt').replace('\r\n', '\n'))
    listed = ai_data.required([job.game], *(ai_data.BEHAVIOR[k] for k in ('folder', 'index')))
    write(out / listed.name, '\n'.join([listed.read_text(encoding='utf-8-sig').rstrip(), *wanted, '']))
    return wanted


def scripts(job):
    """Changes the scripts of the game. RUT also runs it by itself before an install, to find what does not fit."""
    folder = job.output / FOLDER
    for edits in sorted((HERE / 'edits').glob('*.json')):
        npc_mods.edit_scripts(job.game, folder, edits, npc_mods.source_texts(job))
    status_effects.add(job.game, folder)


def build(job):
    ((source_id, root),) = job.sources.items()
    folder = job.output / FOLDER
    scripts(job)
    profile, tools = tf2port.load_profile(), tf2port.Tools()
    source = tf2port.Source(tools, profile, source_id, root)
    files = SourceFiles(tools, source, job.work / 'files')
    rows = titan_classes.roster(files.names, files.text)
    if not rows:
        raise ValueError(f'{source.data["label"]} has no Titan classes')
    dome = titan_mods.converted_models(job, tools, profile, source, [DOME], BASICS)[DOME]
    common = source.package('common')
    kits = [row['passive'] for row in titan_mods.table(tools, common, 'titan_passives', job.work / 'passives') if row['type'] == KIT]
    camos = port_camos.menu_patterns(titan_mods.table_file(tools, common, 'camo_skins', job.work / 'camos'))
    label = titan_mods.labels(job, files)
    landing = titan_impacts.LandingTables(files, job.game, (job.game / 'platform' / LANDING).read_text(encoding='utf-8', errors='replace'), rows, titan_impacts.NAMESPACE)
    definitions = ai_data.required([job.game], *titan_impacts.DEFINITIONS.rsplit('/', 1))
    landings = landing.write(folder, definitions.read_text(encoding='utf-8-sig'), NAMESPACE)
    behaviors(job, folder, files, {row['id']: row['settings']['global']['bodymodel'] for row in rows})
    bodies, pilot = pilot_body(job, source, files, dict(tools=tools, source=source, profile=profile, game=job.game))
    write(folder / PILOT, pilot_script(pilot))
    write(folder / DATA, titan_npcs.script(dome, f'{NAMESPACE}/{DOME_EFFECT}', {key: label(key) for key in TEXTS}, camos, kits, sorted(landing.names.values()),
                                          json.loads((HERE / 'passives.json').read_text(encoding='utf-8')), titan_npcs.stagger(files.text(STAGGER))))
    write(folder / VOICE, titan_voices.conversations_script(titan_mods.table(tools, common, 'titan_os_conversations', job.work / 'conversations')))
    drawn = converted_effects(job, tools, profile, source, files, sorted({DOME_EFFECT, *script_effects(folder), *landings}))
    tf2port.stage_paks([*bodies, *drawn], folder, lacking.CLIENT, game=job.game, report=job.report)

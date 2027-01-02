"""The Pilots of Titanfall 2, their abilities and their boosts, converted from the user's Titanfall 2 for the user's Season 3.

2 mod folders: the shared set of bodies, arms and classes, which other mods can need alone, and the abilities."""

import json
from pathlib import Path
import re
import shutil
import sys
import types

import rut_paths

HERE = Path(__file__).resolve().parent
for folder in ('modules/RePort/porting', 'modules/ReInterface', 'modules/ReInterface/rui', 'modules/ReDeploy/scripts',
               'modules/ReAudition/audio_authoring', 'modules/ReBuild/ai_authoring', 'formats/scripts'):
    if str(rut_paths.ROOT / folder) not in sys.path:
        sys.path.insert(0, str(rut_paths.ROOT / folder))

import ai_settings  # noqa: E402
import effect_identity  # noqa: E402
import effect_registration  # noqa: E402
import mod_banks  # noqa: E402
import npc_mods  # noqa: E402
import port_sounds  # noqa: E402
import rui_hud  # noqa: E402
import universal_map_color_correction_conversion as colors  # noqa: E402
import source_bloom  # noqa: E402
import source_cloak  # noqa: E402
import source_entity_colors  # noqa: E402
import universal_mod_files as mod_files  # noqa: E402
import universal_mod_merge as texts  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from pilot_menu import execution_events, scene, stock  # noqa: E402
from pilot_menu.game import Game  # noqa: E402
from pilots import boosts, character_models, config_edits, first_person_moves, movement_profile, pilot_classes, script_edits  # noqa: E402
from weapon_config import adapt_s3_trail_mod_settings  # noqa: E402
from weapons import damage_numbers  # noqa: E402
from weapons.assets import effect_names  # noqa: E402
from weapons.sequence_effects import SequenceEffects  # noqa: E402
from weapons.source_files import SourceFiles  # noqa: E402

ROSTER, ABILITIES = 'mods/ReSourcePilotRoster', 'mods/ResourcePilotAbilities'
ROSTER_ID = 'ReSource.TitanfallPilotRoster'
NAMESPACE = 'resource/tf2/abilities'  # of the converted effects in the texts, until they get their final names
EFFECT_LIST = 'scripts/vscripts/sh_resource_pilot_ability_effects.gnut'
BOOSTS = 'scripts/vscripts/sh_resource_tf2_boost_data.gnut'
CLIENT = 'Win64'
ENGLISH = 'resource/r1_english.txt'
EXECUTIONS = 'scripts/vscripts/melee/sh_melee_synced_human.gnut'  # names the props and sounds of the pilots' executions
EMBARKS = 'scripts/vscripts/titan/sh_titan_embark.gnut'  # Titanfall 2 shows these moves in third person only, our Titans in both
# The look of Phase Shift: the colours of Titanfall 2 -> the file the scripts of the mod name.
COLORS = {'materials/correction/mp_ability_shifter.raw': 'materials/correction/resource_tf2_phase_shift.raw_hdr'}
COLOR_PROFILES = rut_paths.ROOT / 'app/profiles/color-correction'
MODEL = re.compile(r'(?<=")models/[^"\n]+\.mdl(?=")')
WIDGET = re.compile(r'(?<=")ui/(\w+)(?=")')
EFFECT = re.compile(rf'(?<=")(?:{NAMESPACE})/(\w+)(?=")')
ASSET = re.compile(r'\$"(\w+)"')
LABEL = re.compile(r'"(#\w+)"')


def edits(name):
    return json.loads((HERE / 'edits' / name).read_text(encoding='utf-8'))


def own_text(game, route):
    path = game / 'platform' / route
    if not path.is_file():
        raise ValueError(f'This Season 3 has no {route}')
    return texts.decode(path.read_bytes())


def season3_script(text, change):
    newline = '\r\n' if '\r\n' in text else '\n'
    text = script_edits.replaced(text.replace('\r\n', '\n'), change.get('words', {}))
    for name, lines in change['guards'].items():
        text = script_edits.guarded(text, name, lines)
    return text.replace('\n', newline)


def ability_texts(job, files, effects=()):
    """{path below the mod folder: (text, encoding)} of the files the abilities bring, still with source routes.

    effects: every effect of the source game. Weapons and scripts start the converted ones, not what Season 3 has under the same name."""
    plain, out = (b'', 'utf-8', 'surrogateescape'), {}
    folder = job.output / ABILITIES
    for path in folder.rglob('*nut'):
        out[path.relative_to(folder).as_posix()] = texts.decode(path.read_bytes())
    # a weapon calls our copy of a script by the name it has there, also when the callback comes from a #base file
    names = {old: new for change in edits('scripts.json').values() for old, new in change.get('words', {}).items()}
    converted = {name.casefold(): f'{NAMESPACE}/{name}' for name in effects}
    for route, row in edits('weapons.json').items():
        settings = config_edits.flat(row['source'], files.text)
        words = names | {value: converted[value.casefold()] for value in config_edits.values(settings) if value.casefold() in converted}
        tree = config_edits.edited(settings, words, row['change'])
        out[route] = config_edits.text(config_edits.with_suppressed(tree)), plain
    for route, change in edits('scripts.json').items():
        place = route if route.startswith('scripts/vscripts/') else 'overrides/' + route
        text = script_edits.highlightable_props(script_edits.apply(files.text(change['source']), change, change['source']))
        text = ASSET.sub(lambda m: f'$"{converted.get(m[1].casefold(), m[1])}"', text)
        out[place] = ai_settings.engine_names(text) if route.startswith('scripts/aisettings/') else text, plain
    return out


def season3_texts(job, files, asset=lambda value: value):
    """The same for the user's own files that the abilities change. asset(value) gives the converted asset of a value of ours."""
    out = {}
    for route, words in edits('season3-weapons.json').items():
        text, encoding = own_text(job.game, route)
        source = config_edits.flat(route, files.text) if route in files.names else {}
        out['overrides/' + route] = config_edits.amped_config(
            adapt_s3_trail_mod_settings(text), {old: asset(new) for old, new in words.items()}, source), encoding
    for route, change in edits('season3-scripts.json').items():
        text, encoding = own_text(job.game, route)
        try:
            out['overrides/' + route] = season3_script(text, change), encoding
        except ValueError as error:
            raise ValueError(f'{route} of this Season 3 {error}. The script was changed; the mod cannot be made from it.') from None
    return out


def write_effect_list(folder, effects):
    """The script with the effects that the scripts of the finished mod folder start by name."""
    contents = {p.relative_to(folder).as_posix(): texts.decode(p.read_bytes())[0] for p in folder.rglob('*') if p.suffix in effect_identity.TEXTS}
    function = 'ResourcePilotAbilities_GetEffects'
    lines = ['// Made by ReSource Universal Tool from what the scripts of this mod start.', f'global function {function}', '',
             *effect_registration.asset_list(function, effect_registration.by_mod(contents, effects))]
    (folder / EFFECT_LIST).write_text('\n'.join(lines) + '\n', encoding='utf-8', newline='\n')


def color_files(files, folder, work):
    """Write the colour tables of Titanfall 2, which work after its tone curve, as tables that work before the one of Season 3."""
    for at, (route, name) in enumerate(COLORS.items()):
        work.mkdir(parents=True, exist_ok=True)
        made = colors.convert(files.unpack([route])[route], COLOR_PROFILES / 'titanfall2-legacy32-default.json',
                              COLOR_PROFILES / 'apex-s3-hdr33-default-mode4.json', work / f'{at}')
        path = folder / name
        path.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(made['output']['path'], path)


def translated(job, files):
    """A function that gives the text of Titanfall 2 for a '#KEY' that this Season 3 does not know."""
    known = set()
    for path in (job.game / 'platform/resource/localization').rglob('*english*.txt'):
        known |= config_edits.translations(path.read_bytes()).keys()
    words = config_edits.translations(files.unpack([ENGLISH])[ENGLISH].read_bytes())
    return lambda value: config_edits.labelled(value, known, words)


def boost_script(rows, text):
    weapons = boosts.copies(edits('weapons.json'))
    return boosts.script(boosts.rewards(rows, edits('boosts.json'), weapons), weapons, text)


def cloak_look(job, tools, source, folder):
    """The look of Titanfall 2's cloak in the shaders of the user's Season 3, for the players that wear this cloak."""
    work, post = job.work / 'cloak', source_cloak.POST
    ours = scene.shader(tools, source.archives(), work / 'source', post)
    stock_post = scene.shader(tools, sorted((job.game / 'vpk').glob('*client_*_dir.vpk')), work / 'target', post)
    made = folder / 'overrides' / post
    made.parent.mkdir(parents=True, exist_ok=True)
    source_cloak.build_post(ours, stock_post, made, edits('cloak.json'))
    tools._json(['export', job.game / 'paks' / CLIENT / 'startup.rpak', '--match', source_cloak.MATERIAL,
                 '--with-dependencies', '--no-auto-dependencies', '--out', work / 'mask'])
    source_cloak.build_mask(work / 'mask/shader', folder / source_cloak.MASK)


def roster_scripts(folder, mod_id, routes, settings):
    """The script that registers the models of a mod with the game and gives their glow the settings {name: value}.

    A model that is only in a pak is unknown to other mods.
    """
    models = [f'PrecacheModel( $"{route}" )' for route in sorted(set(routes))]
    calls = {'SERVER': models, 'CLIENT': [*models, *(f'SetConVarString( "{name}", "{value}" )' for name, value in settings.items())]}
    sides = {side: mod_files.mod_init_callback(mod_id, side) for side in calls}
    text = ''.join(f'#if {side}\nglobal function {name}\n#endif\n' for side, name in sides.items())
    for side, name in sides.items():
        body = ''.join(f'\t{call}\n' for call in calls[side])
        text += f'\n#if {side}\nvoid function {name}()\n{{\n{body}}}\n#endif\n'
    scripts = Path(folder) / 'scripts/vscripts'
    scripts.mkdir(parents=True, exist_ok=True)
    name = 'sh_' + mod_id.replace('.', '_').lower() + '_models.gnut'
    (scripts / name).write_text(text, encoding='utf-8', newline='\n')
    (scripts / 'scripts.rson').write_text(mod_files.scripts_rson([('SERVER || CLIENT', [name])]), encoding='utf-8', newline='\n')


def build_roster(job, shared, platforms, port):
    """The bodies, arms and classes of the Pilots, with the light of their visors."""
    tools, source = port['tools'], port['source']
    read = movement_profile.extract_sets(tools, source)
    rows = pilot_classes.roster(read.names, lambda name: read(name, job.work / 'sets'))
    if not rows:
        raise ValueError(f'{source.data["label"]} has no pilot classes')
    pilot_models, pilot_paks = {}, []
    kinds = {pack: sorted({r[kind] for r in rows}) for kind, pack in (('arms', 'tf2_pilot_hands'), ('body', 'tf2_pilot_world_models'))}
    files = SourceFiles(tools, source, job.work / 'files')
    started = SequenceEffects([m for models in kinds.values() for m in models], files,
                              name='tf2_pilots', work=job.work / 'pilot_effects', report=job.report, **port)
    cameras = first_person_moves.Cameras(first_person_moves.unshown(files.text(EMBARKS)))
    for pack, models in kinds.items():
        pak, found = character_models.port(models, pack, work=job.work / pack, change=tf2port.in_turn(started.link, cameras.link),
                                           report=job.report, **port)
        pilot_paks.append(pak)
        pilot_models.update(found)
    if not cameras.seen:
        raise ValueError(f'The pilots of {source.data["label"]} have none of the first person moves that {EMBARKS} names')
    job.report(f'{len(cameras.changed)} of {len(cameras.seen)} first person moves into a Titan got the camera that they lack')
    effect_paks = started.paks(pilot_models)
    job.report(f'Making {len(rows)} pilot classes')
    for platform in platforms:
        work = job.work / 'classes' / platform
        work.mkdir(parents=True, exist_ok=True)
        classes = pilot_classes.build(rows, pilot_models, tools=tools, stock=job.game / 'paks' / platform / 'common.rpak',
                                      server=source.file('server.dll'), work=work)
        tf2port.stage_paks([*pilot_paks, *(effect_paks if platform == CLIENT else ()), classes], shared, platform)
    # The visor glows by the colour of the player and gets its glare from the bloom, which keeps a saturated colour in Titanfall 2.
    scene.bloom(types.SimpleNamespace(tools=tools, source=source), job.game, job.work / 'bloom', shared)
    colors = source_entity_colors.entity_colors(source.file('bin/x64_retail/client.dll'), job.game / 'r5apex.exe')
    roster_scripts(shared, ROSTER_ID, pilot_models.values(), {**colors, **source_bloom.SETTINGS})


def build(job):
    profile, tools = tf2port.load_profile(), tf2port.Tools()
    (source_id, root), = job.sources.items()
    source = tf2port.Source(tools, profile, source_id, root)
    files = SourceFiles(tools, source, job.work / 'files')
    port = dict(tools=tools, source=source, profile=profile, game=job.game)
    platforms = [p for p in profile['port']['platforms'] if (job.game / 'paks' / p / 'common.rpak').is_file()]
    if CLIENT not in platforms:
        raise ValueError(f'{job.game} has no common.rpak')

    # The abilities come first: a changed Season 3 file stops the job before the long part.
    job.report('Reading the abilities of Titanfall 2')
    made = ability_texts(job, files, effect_names(files))
    season3_texts(job, files)
    boost_rows = Game(tools, source, job.work / 'tables').table(boosts.TABLE)
    ours = [value for words in edits('season3-weapons.json').values() for value in words.values()]
    ours += [value for row in edits('season3-scripts.json').values() for value in row.get('words', {}).values()]
    everything = '\n'.join([*(text for text, _ in made.values()), *(f'"{value}"' for value in ours)])
    widgets = rui_hud.widget_names(job.game, sorted(set(WIDGET.findall(everything))))

    names = sorted(set(EFFECT.findall(everything)))
    models = {}
    executions = files.unpack([EXECUTIONS])[EXECUTIONS]
    execution_text = '\n'.join(files.text(EXECUTIONS).splitlines())
    props = sorted({*MODEL.findall(execution_text), *execution_events.shared_models(execution_text, files.text(execution_events.MODELS), job.game)})
    # Titanfall 2's own script also names a prop that no install has.
    absent = [name for name in props if not source.named_model(name)]
    for name in absent:
        job.report(f'{source.data["label"]} names {name} but does not have it')
    for name in [*MODEL.findall(everything), *(name for name in props if name not in absent)]:
        models.setdefault(name.casefold(), name)
    started = SequenceEffects(models.values(), files, names=names, namespace=NAMESPACE, name='resource_pilot_ability', work=job.work / 'effects',
                              report=job.report, **port)
    routes = tf2port.port_models(sorted(models.values()), job.work / 'models', 'resource_pilot_ability_models', game=job.game,
                                 source_root=root, source_id=source_id, work=job.work / 'model-work', change=started.link, tools=tools, report=job.report)
    routes = {name.casefold(): route for name, route in routes.items()}
    folder = job.output / ABILITIES
    model_pak = job.work / 'models/paks' / CLIENT / 'resource_pilot_ability_models.rpak'
    effect_paks = started.paks(routes)
    for platform in platforms:
        # A dedicated server draws nothing, but it places the models and tests against them.
        tf2port.stage_paks([model_pak, *effect_paks] if platform == CLIENT else [model_pak], folder, platform,
                           game=job.game, report=job.report)

    color_files(files, folder, job.work / 'colors')
    job.report('Bringing the look of the cloak')
    cloak_look(job, tools, source, folder)

    text_of = translated(job, files)
    (folder / BOOSTS).write_text(boost_script(boost_rows, text_of), encoding='utf-8', newline='\n')

    def label(match):
        return config_edits.quote(text_of(match[1]))

    for path in folder.rglob('*.*nut'):  # our own scripts name texts of Titanfall 2 too
        path.write_bytes(LABEL.sub(label, path.read_bytes().decode('utf-8')).encode('utf-8'))
    for place, (text, encoding) in made.items():
        text = MODEL.sub(lambda m: routes[m[0].casefold()], text)
        made[place] = LABEL.sub(label, WIDGET.sub(lambda m: 'ui/' + widgets[m[1]], text)), encoding
    made.update(season3_texts(job, files, lambda value: routes.get(value.casefold(), value)))
    for place, (text, encoding) in made.items():
        path = folder / place
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(texts.encode(text, encoding))
    effect_identity.rename_folder(folder, started.final)
    write_effect_list(folder, started.final.values())
    npc_mods.add_types(job.game, folder)
    damage_numbers.add(job.game, folder)
    tf2port.name_weapons(folder, 'ordnanceWeapons')

    shared = job.output / ROSTER
    build_roster(job, shared, platforms, port)

    job.report('Bringing the sounds')
    # 1 bank for both folders: the sound project of the game takes 1 new bank from a job.
    report = mod_banks.add_bank(
        job.game, shared, job.output, job.work / 'sounds', 'resource_tf2_pilots', sources=[root],
        packages=sorted(p for f in (shared, folder) for p in (f / 'paks' / CLIENT).glob('*.rpak')),
        scripts=[folder, executions])
    stock.write_execution_assets(job.game, execution_text, routes, report['renamed'], folder)
    execution_events.write(job.game, files.text, routes, report['renamed'], folder, 'weapons/resource_tf2_execution_events.gnut')
    for _, text in port_sounds.messages(report):
        job.report(text)
    (job.work / 'sounds.json').write_text(json.dumps(report, indent=1, default=str), encoding='utf-8', newline='\n')

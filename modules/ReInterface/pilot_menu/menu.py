"""Build the two mods of the pilot loadout menu from the user's own games."""

from pathlib import Path
import shutil

import mod_banks
import port_sounds
import universal_tf2port as tf2port

from . import catalog, layouts, lighting, models, scene, scripts, stock, widgets
from .game import Game

MENU = dict(
    id='ResourceTitanfallPilotLoadouts', name='Titanfall 2 Pilot Loadouts', author='ReSource',
    description='The pilot loadout menu of Titanfall 2 in the lobby.', version='1.0.0',
)
LIGHT = dict(
    id='ReSource.AuthoredMenuLighting', name='ReSource Authored Menu Lighting', author='ReSource',
    description='The light of the Titanfall 2 menu scene for every map.', version='1.0.0',
)
NAME = 'resource_tf2_loadout'
SOUNDS = 'tf2_lobby_loadouts'
# The lobby of Titanfall 2 plays the first two. Season 3 uses the name of the main menu music for its own.
# The menu script names all three.
MUSIC = ('music_lobby_ambient', 'music_lobby_ambient_classic')
MAIN_MENU = {'mainmenu_music': 'tf2_mainmenu_music'}
GROUPS = (
    ('SERVER || CLIENT || UI', ('sh_tf2_pilot_loadouts_catalog.gnut', 'sh_tf2_loadout_available.gnut')),
    ('SERVER || CLIENT', ('sh_tf2_pilot_loadouts_precache.gnut',)),
    ('SERVER', ('sh_tf2_pilot_loadouts_apply.gnut',)),
    ('CLIENT', (
        'cl_tf2_menu_lights.gnut', 'cl_tf2_pilot_preview_lighting.gnut', 'cl_tf2_preview_bodygroups.gnut', 'cl_tf2_pilot_preview.gnut',
        'cl_tf2_pilot_loadouts_applied.gnut', 'cl_tf2_pilot_arms_camo.gnut', 'cl_tf2_pilot_loadouts_init.gnut',
    )),
    ('UI', (
        'ui/ui_tf2_weapon_stats.gnut', 'ui/ui_tf2_menu_music.gnut', 'ui/ui_tf2_pilot_loadouts.gnut', 'ui/ui_tf2_pilot_loadouts_integration.nut',
    )),
)


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8', newline='\n')


def build_menu(game, source_id, target, folder, light, work, report):
    report('Reading the loadouts of Titanfall 2')
    data = catalog.build_catalog(game, target)
    menus = layouts.build_layouts(game, len(data['boost']))
    report('Converting the widgets and pictures of the menu')
    paks, programs, routes, aliases, missing = widgets.convert(game, data, menus, target, work / 'ui')
    for name in missing:
        report(f'Titanfall 2 has no picture {name}')
    layouts.write_layouts(menus, folder, routes)

    cards = {r['model']: data['boost'][r['itemRef']]['boostModel'] for r in catalog.boosts(game) if r['itemRef'] in data['boost']}
    room, made = scene.room(game, target, source_id, work / 'room', f'{NAME}_environment', report, sorted(cards))
    for model, route in {catalog.ENVIRONMENT: data['_preview'].get('environmentModel'), **cards}.items():
        if made.get(model) != route:
            raise ValueError(f'{model} was made as {made.get(model)}, but the menu asks for {route}')
    report('Converting the motes of the menu')
    paks += [room.pop('Win64'), *scene.motes(game, work / 'motes', f'{NAME}_motes')]
    tf2port.stage_paks(paks, folder, 'Win64')
    for platform, pak in room.items():
        tf2port.stage_paks([pak], folder, platform)
    for program in programs:
        shutil.copyfile(program, folder / 'paks/Win64' / program.name)

    vscripts = folder / 'scripts/vscripts'
    for name, text in {
        'sh_tf2_pilot_loadouts_catalog.gnut': catalog.catalog_script(data, aliases),
        'cl_tf2_menu_lights.gnut': lighting.light_script(light),
        'cl_tf2_preview_bodygroups.gnut': models.bodygroup_script(models.profiles(game, data)),
        'ui/ui_tf2_weapon_stats.gnut': scripts.stats_script(game, data),
        'scripts.rson': scripts.script_list(GROUPS),
    }.items():
        write(vscripts / name, text)
    if missing := [n for _, names in GROUPS for n in names if not (vscripts / n).is_file()]:
        raise ValueError('The mod lacks its scripts ' + ', '.join(missing))
    write(folder / 'mod.vdf', scripts.mod_vdf(MENU, scripts.saved_choices(data)))
    stock.write_overrides(target, game.text, folder)


def build_sounds(root, target, folder, output, work, report):
    """The music, and every sound the scripts and the animations of the mod name and Season 3 does not have."""
    made = mod_banks.add_bank(
        target, folder, output, work, SOUNDS, sources=[root], events=MUSIC, renames=MAIN_MENU, scripts=[folder],
        packages=sorted((folder / 'paks/Win64').glob('*.rpak')),
    )
    for _, text in port_sounds.messages(made):
        report(text)
    return made


def build(job, menu_folder, light_folder):
    (source_id, root), = job.sources.items()
    profile, tools = tf2port.load_profile(), tf2port.Tools()
    target, work = Path(job.game), Path(job.work)
    game = Game(tools, tf2port.Source(tools, profile, source_id, root), work / 'game')
    light = lighting.source_scene(game)

    build_menu(game, source_id, target, menu_folder, light, work, job.report)
    build_sounds(root, target, menu_folder, job.output, work / 'sounds', job.report)

    job.report('Lighting your maps like the menu of Titanfall 2')
    rows, failed = lighting.build_lighting(game, target, light, work / 'light', NAME.replace('loadout', 'menu_light'), job.report)
    for name, reason in sorted(failed.items()):
        job.report(f'No menu light for {name}: {reason}')
    if not rows:
        raise ValueError('No map could get the menu light')
    lighting.write_lighting(rows, work / 'light/maps/paks', light_folder)
    scene.bloom(game, target, work / 'bloom', light_folder)
    write(light_folder / 'mod.vdf', scripts.mod_vdf(LIGHT))

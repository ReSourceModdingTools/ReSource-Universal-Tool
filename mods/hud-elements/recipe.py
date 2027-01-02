"""What the HUD parts change in the user's own Season 3 files: a set can take the place of each part of the HUD of the game
(game-parts.json), a cockpit has the screens that its model has a place for (edits/scripts.json), and the map can be in any place
(edits/minimap.gnut, with copies of the widgets that the game draws it with)."""

import json
from pathlib import Path, PurePosixPath
import shutil
import sys

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring'))

sys.path.insert(1, str(rut_paths.ROOT / 'modules/ReInterface/rui'))
sys.path.insert(2, str(rut_paths.ROOT / 'app/scripts'))

import npc_mods  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/ResourceHudElements'
PREFIX = 'ResourceGameHud_'
PAKS = 'paks/Win64'
MAP_WIDGETS = 'minimap_'  # how the names of the game's widgets for its map begin
STRIP = 'resource_hud_strip'  # the widget for a picture that moves through its place


def by_script(parts):
    """{script: {part: row}}"""
    found = {}
    for name, row in parts.items():
        found.setdefault(row['script'], {})[name] = row
    return found


def function_of(script):
    return PREFIX + PurePosixPath(script).stem


def switch(script, rows):
    """The function that shows and hides these parts. It is in the script that has them, as no other one can reach them."""
    name = function_of(script)
    lines = ['', f'global function {name}', '', f'void function {name}( string part, bool seen )', '{', '\tarray<var> ruis', '\tswitch ( part )', '\t{']
    for part, row in rows.items():
        lines += [f'\t\tcase {json.dumps(part)}:', *(f'\t\t\truis.append( {rui} )' for rui in row.get('ruis', ()))]
        lines += [f'\t\t\truis.extend( {more} )' for more in row.get('lists', ())]
        if 'seen' in row:
            lines.append(f'\t\t\tseen = seen && {row["seen"]}')
        lines.append('\t\t\tbreak')
    return [*lines, '\t}', '\tResourceHud_ShowGameRuis( ruis, seen )', '}']


def edits(parts, more):
    """All changes as npc_mods.edit_scripts reads them: the functions of the parts behind the variables of each script, and more."""
    found = {script: [{'at': r'^\}\s*file$', 'do': 'after', 'text': switch(script, rows)}]
             for script, rows in by_script(parts).items()}
    for script, rows in more.items():
        found.setdefault(script, []).extend(rows)
    return found


def part_list(parts):
    """The script that tells the sets which parts there are."""
    calls = [f'\tResourceHud_AddGamePart( {json.dumps(name)}, {function_of(row["script"])} )' for name, row in parts.items()]
    return '\n'.join(['// Made by RUT from game-parts.json.', 'global function ResourceHudGameParts_Init', '', 'void function ResourceHudGameParts_Init()', '{', *calls, '}', ''])


def own_edits():
    """edits/scripts.json with the lines of the files that it names."""
    rows = json.loads((HERE / 'edits/scripts.json').read_text(encoding='utf-8'))
    for edit in (edit for more in rows.values() for edit in more if isinstance(edit.get('text'), str)):
        edit['text'] = (HERE / 'edits' / edit['text']).read_text(encoding='utf-8').removesuffix('\n').split('\n')
    return rows


def map_list(widgets):
    """The script that tells the map which widget of the game has which copy."""
    calls = [f'\tResourceHudMinimap_AddWidget( $"ui/{name}.rpak", $"{route}" )' for name, route in widgets.items()]
    return '\n'.join(['// Made by RUT from the widgets of the game.', 'global function ResourceHudMinimapWidgets_Init', '', 'void function ResourceHudMinimapWidgets_Init()', '{', *calls, '}', ''])


def map_widgets(job, folder):
    """Copies of the widgets of the game's map that fill their surface. The game's own ones are in the corner of the screen."""
    import rui_copies
    import universal_tf2port as tf2port

    drawn = job.work / 'map'
    drawn.mkdir(parents=True, exist_ok=True)
    made, left = rui_copies.filled_copies(lambda name: name.startswith(MAP_WIDGETS), job.game / PAKS / 'ui.rpak', job.work / 'map-work', drawn, 'resource_hud_map')
    rui_copies.strip_widget(STRIP, job.game / PAKS / 'ui.rpak', job.work / 'strip-work', drawn, STRIP)
    tf2port.stage_paks(sorted(drawn.glob('*.rpak')), folder, 'Win64')
    for program in drawn.glob('*.dll'):
        shutil.copyfile(program, folder / PAKS / program.name)
    job.report(f'{len(made)} widgets of the map can be in any place' + (f'. Not made for that: {", ".join(left)}' if left else ''))
    return made


def parts_of_the_game():
    return json.loads((HERE / 'game-parts.json').read_text(encoding='utf-8'))['parts']


def season_scripts(job):
    """read(route) of Titanfall 2 on this PC, None without it. Some builds of Season 3 lack a script of a part, such as the Titan cockpit.
    It is made from Titanfall 2 there, as in the mod that has the Titans, which needs Titanfall 2 too."""
    import types

    import universal_tf2port as tf2port

    root = tf2port.find_source(tf2port.load_profile(), 'tf2')
    return npc_mods.source_texts(types.SimpleNamespace(sources={'tf2': root}, work=job.work)) if root else None


def written(parts, folder):
    """The parts whose script the mod changes. One that neither the game nor Titanfall 2 has draws nothing that could be hidden."""
    return {name: row for name, row in parts.items() if (folder / 'overrides/scripts/vscripts' / row['script']).is_file()}


def scripts(job):
    """Changes the scripts of the game. RUT also runs it by itself before an install, to find what does not fit."""
    parts = parts_of_the_game()
    changes = edits(parts, own_edits())
    job.work.mkdir(parents=True, exist_ok=True)
    path = job.work / 'scripts.json'
    path.write_text(json.dumps(changes), encoding='utf-8', newline='\n')
    job.report(f'Preparing {len(changes)} of your Season 3 files, so that {len(parts)} parts of the HUD can be replaced')
    npc_mods.edit_scripts(job.game, job.output / FOLDER, path, season_scripts(job))
    return written(parts, job.output / FOLDER)


def build(job):
    folder = job.output / FOLDER
    parts = scripts(job)
    for name in parts_of_the_game().keys() - parts.keys():
        job.report(f'This game has no script for the part {name}, so there is nothing of it to replace')
    (folder / 'scripts/vscripts/cl_resource_hud_game_parts.gnut').write_text(part_list(parts), encoding='utf-8', newline='\n')
    try:
        widgets = map_widgets(job, folder)
    except (ValueError, OSError, KeyError) as error:
        job.report(f'The map can not be put in other places: {error}')
        widgets = {}
    (folder / 'scripts/vscripts/cl_resource_hud_minimap_widgets.gnut').write_text(map_list(widgets), encoding='utf-8', newline='\n')

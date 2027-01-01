"""What the HUD parts change in the user's own Season 3 files: a set can take the place of each part of the HUD of the game
(game-parts.json), and a cockpit has the screens that its model has a place for (edits/scripts.json)."""

import json
from pathlib import Path, PurePosixPath
import sys

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring'))

import npc_mods  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/ResourceHudElements'
PREFIX = 'ResourceGameHud_'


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
    """All changes as npc_mods.edit_scripts reads them: the functions of the parts behind the variables of each script, then more."""
    found = {script: [{'at': r'^\}\s*file$', 'do': 'after', 'text': switch(script, rows), 'done': f'^global function {function_of(script)}$'}]
             for script, rows in by_script(parts).items()}
    for script, rows in more.items():
        found.setdefault(script, []).extend(rows)
    return found


def part_list(parts):
    """The script that tells the sets which parts there are."""
    calls = [f'\tResourceHud_AddGamePart( {json.dumps(name)}, {function_of(row["script"])} )' for name, row in parts.items()]
    return '\n'.join(['// Made by RUT from game-parts.json.', 'global function ResourceHudGameParts_Init', '', 'void function ResourceHudGameParts_Init()', '{', *calls, '}', ''])


def build(job):
    folder = job.output / FOLDER
    parts = json.loads((HERE / 'game-parts.json').read_text(encoding='utf-8'))['parts']
    changes = edits(parts, json.loads((HERE / 'edits/scripts.json').read_text(encoding='utf-8')))
    job.work.mkdir(parents=True, exist_ok=True)
    path = job.work / 'scripts.json'
    path.write_text(json.dumps(changes), encoding='utf-8', newline='\n')
    job.report(f'Preparing {len(changes)} of your Season 3 files, so that {len(parts)} parts of the HUD can be replaced')
    npc_mods.edit_scripts(job.game, folder, path)
    (folder / 'scripts/vscripts/cl_resource_hud_game_parts.gnut').write_text(part_list(parts), encoding='utf-8', newline='\n')

"""The utility wheel: our changes to the heal wheel of the user's game, and the converted Titanfall 2 pictures it can show."""

from pathlib import Path
import sys

import rut_paths

for part in ('modules/ReBuild/ai_authoring', 'modules/ReInterface/rui', 'modules/RePort/porting', 'app/scripts'):
    if str(rut_paths.ROOT / part) not in sys.path:
        sys.path.insert(0, str(rut_paths.ROOT / part))

import npc_mods  # noqa: E402
import rui_hud  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/ReSourceUtilityWheel'
ICONS = 'cl_resource_utility_wheel_icons.gnut'


def icons(aliases):
    """The script that gives each Titanfall 2 picture its converted copy. aliases {picture: converted picture}

    All of them: an item can show the picture of any weapon, and a picture is in aliases only when Season 3 does not have it.
    """
    rows = [f'\timages[ $"{old}" ] <- $"{new}"' for old, new in sorted(aliases.items())]
    if not rows:
        raise ValueError('The TF|2 HUD parts have no converted pictures')
    return '\n'.join((
        '// Written by the recipe of the utility wheel from the installed TF|2 HUD parts.', '',
        'global function UtilityWheel_AddConvertedIcons', '',
        'void function UtilityWheel_AddConvertedIcons( table<asset, asset> images )', '{', *rows, '}', '',
    ))


def scripts(job):
    """Changes the scripts of the game. RUT also runs it by itself before an install, to find what does not fit."""
    npc_mods.edit_scripts(job.game, job.output / FOLDER, HERE / 'edits/scripts.json')


def build(job):
    folder = job.output / FOLDER
    scripts(job)
    aliases = rui_hud.installed(job.game)['image_aliases']
    (folder / 'scripts/vscripts' / ICONS).write_text(icons(aliases), encoding='utf-8', newline='\n')

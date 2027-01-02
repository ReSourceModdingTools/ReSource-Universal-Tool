"""The health of Titanfall 2 pilots: our changes to the regeneration, shield and loot scripts of the user's game."""

from pathlib import Path
import sys

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring'))

import npc_mods  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/ReSourcePilotHealth'


def scripts(job):
    """Changes the scripts of the game. RUT also runs it by itself before an install, to find what does not fit."""
    npc_mods.edit_scripts(job.game, job.output / FOLDER, HERE / 'edits/scripts.json')


def build(job):
    scripts(job)

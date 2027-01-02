"""Titanfall 2 Grunts as Season 3 soldiers: models, NPC types, the drop pod and our changes to the soldier scripts."""

from pathlib import Path
import sys

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring'))

import npc_mods  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/TFIMCRifleGrunt'
PACK = 'tf2_human_npcs'
LOOKS = ('imc_grunt_tf2', 'militia_grunt_tf2', 'grunt_specialist_tf2')


def scripts(job):
    """Changes the scripts of the game. RUT also runs it by itself before an install, to find what does not fit."""
    npc_mods.edit_scripts(job.game, job.output / FOLDER, HERE / 'edits/scripts.json')


def build(job):
    folder = job.output / FOLDER
    scripts(job)
    npc_mods.add_types(job.game, folder)
    npc_mods.edit_types(job.game, folder, HERE / 'edits/settings.json')
    routes = npc_mods.port(job, folder, PACK, looks=LOOKS)
    npc_mods.route_settings(job.game, folder, routes)
    npc_mods.sounds(job, folder, PACK, stock=['ai/_ai_soldiers.gnut'])
    npc_mods.impact_sounds(job, folder)

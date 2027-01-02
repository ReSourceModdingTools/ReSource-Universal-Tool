"""Titanfall 2 Spectre, Stalker, Reaper and Tick: models, NPC types and our changes to the robot scripts."""

from pathlib import Path
import sys

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring'))

import npc_mods  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/TFNPCBehavior'
PACK = 'tf2_robot_npcs'
LOOKS = ('spectre_tf2', 'stalker_tf2', 'reaper_tf2', 'tick_tf2', 'marvin_tf2', 'attack_drone_tf2', 'worker_drone_tf2')
# The model of this Marvin is only in the packages of Olympus. class/CAI_BaseNPC.nut takes the copy on a map without it (edits/scripts.json).
VARIANTS = {'npc_marvin_olympus': {'name': 'npc_marvin_olympus_tf2_port', 'model': 'models/robots/marvin/marvin.mdl'}}


def scripts(job):
    """Changes the scripts of the game. RUT also runs it by itself before an install, to find what does not fit."""
    npc_mods.edit_scripts(job.game, job.output / FOLDER, HERE / 'edits/scripts.json')


def build(job):
    folder = job.output / FOLDER
    scripts(job)
    npc_mods.base_types(job.game, folder, npc_mods.source_texts(job), report=job.report)
    npc_mods.variants(job.game, folder, VARIANTS)
    npc_mods.add_types(job.game, folder)
    routes = npc_mods.port(job, folder, PACK, looks=LOOKS)
    # The types of the game, which route_settings adds, get their behavior from tf2-robot-behavior, those that only this mod brings get it here.
    types = npc_mods.types_with_behavior(folder)
    npc_mods.route_settings(job.game, folder, routes)
    npc_mods.source_behaviors(job.game, folder, types, npc_mods.source_texts(job), job.report)
    npc_mods.sounds(job, folder, PACK, stock=['ai/_ai_stalker.gnut', 'ai/_ai_suicide_spectres.gnut'])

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


def build(job):
    folder = job.output / FOLDER
    npc_mods.edit_scripts(job.game, folder, HERE / 'edits/scripts.json')
    npc_mods.add_types(job.game, folder)
    routes = npc_mods.port(job, folder, PACK, looks=LOOKS)
    npc_mods.route_settings(job.game, folder, routes)
    # The types of the game get their behavior from tf2-robot-behavior, those that only this mod brings get it here.
    npc_mods.source_behaviors(job.game, folder, npc_mods.types_with_behavior(folder), npc_mods.source_texts(job), job.report)
    npc_mods.sounds(job, folder, PACK, stock=['ai/_ai_stalker.gnut', 'ai/_ai_suicide_spectres.gnut'])

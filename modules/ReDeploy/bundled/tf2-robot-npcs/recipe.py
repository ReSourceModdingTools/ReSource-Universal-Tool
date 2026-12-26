"""Titanfall 2 Spectre, Stalker, Reaper and Tick: models, NPC types, weak spots and our changes to the robot scripts."""

from pathlib import Path
import sys

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring'))

import model_skins  # noqa: E402
import npc_mods  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/TFNPCBehavior'
PACK = 'tf2_robot_npcs'
LOOKS = ('spectre_tf2', 'stalker_tf2', 'reaper_tf2', 'tick_tf2', 'marvin_tf2', 'attack_drone_tf2', 'worker_drone_tf2')


def build(job):
    folder = job.output / FOLDER
    npc_mods.edit_scripts(job.game, folder, HERE / 'edits/scripts.json')
    npc_mods.add_types(job.game, folder)
    routes = npc_mods.port(job, folder, PACK, change=lambda manifests: model_skins.add_skins(manifests, HERE / 'edits/skins.json'), looks=LOOKS)
    npc_mods.route_settings(job.game, folder, routes)
    npc_mods.sounds(job, folder, PACK, stock=['ai/_ai_stalker.gnut', 'ai/_ai_suicide_spectres.gnut'])

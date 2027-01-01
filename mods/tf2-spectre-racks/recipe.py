"""Titanfall 2 Spectre rack: model, sounds and the script that wakes the Spectres. They come from tf2-robot-npcs."""

import sys

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring'))

import npc_mods  # noqa: E402

FOLDER = 'mods/ReSourceSpectreRacks'
PACK = 'tf2_spectre_racks'


def build(job):
    folder = job.output / FOLDER
    npc_mods.port(job, folder, PACK)
    npc_mods.sounds(job, folder, PACK, needs=['tf2_robot_npcs_audio'])

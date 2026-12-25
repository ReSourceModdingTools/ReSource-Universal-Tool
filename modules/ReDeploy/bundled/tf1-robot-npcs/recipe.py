"""Titanfall 1 robots as Season 3 NPCs: their own bodies and clips with the animation sets of their Titanfall 2 counterparts."""

from pathlib import Path
import sys

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring'))

import npc_mods  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/TitanfallOneRobots'
PACK = 'tf1_robot_npcs'


def build(job):
    folder = job.output / FOLDER
    npc_mods.add_types(job.game, folder)
    npc_mods.port_with_counterparts(job, folder, PACK, HERE / 'edits/models.json', 'tf1', 'tf2')
    npc_mods.sounds(job, folder, PACK, needs=['tf2_robot_npcs_audio'], root=job.sources['tf2'])

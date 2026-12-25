"""Titanfall 1 people as Season 3 soldiers: their own bodies and clips with the animation set of the Titanfall 2 Grunts."""

from pathlib import Path
import sys

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring'))

import npc_mods  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/TitanfallOneCharacters'
PACK = 'tf1_human_npcs'


def build(job):
    folder = job.output / FOLDER
    npc_mods.add_types(job.game, folder)
    npc_mods.port_with_counterparts(job, folder, PACK, HERE / 'edits/models.json', 'tf1', 'tf2')
    npc_mods.sounds(job, folder, PACK, needs=['tf2_human_npcs_audio'], root=job.sources['tf2'])

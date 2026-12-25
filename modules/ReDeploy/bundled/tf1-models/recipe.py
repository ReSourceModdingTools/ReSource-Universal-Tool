"""The models of Titanfall 1 that no other mod brings."""

from pathlib import Path
import sys

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring'))

import npc_mods  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/TitanfallOneModels'
PACK = 'tf1_models'


def build(job):
    folder = job.output / FOLDER
    npc_mods.write_routes(folder, npc_mods.port_with_counterparts(job, folder, PACK, HERE / 'edits/models.json', 'tf1', 'tf2'))

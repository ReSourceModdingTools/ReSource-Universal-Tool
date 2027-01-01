"""The behavior Titanfall 2 made its robots for. A mod of its own: every type of a robot shares 1 behavior file, whoever brings its model."""

import json
from pathlib import Path
import sys

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring'))

import npc_mods  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/ResourceRobotBehavior'


def build(job):
    types = json.loads((HERE / 'edits/types.json').read_text(encoding='utf-8'))
    npc_mods.source_behaviors(job.game, job.output / FOLDER, types, npc_mods.source_texts(job), job.report)

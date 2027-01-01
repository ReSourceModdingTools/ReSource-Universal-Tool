"""The weapons of Titanfall 1, converted from the user's files. Sounds and effects come from Titanfall 2: edits/stand_ins.json says which."""

import json
from pathlib import Path
import sys

import rut_paths

HERE = Path(__file__).resolve().parent
if str(rut_paths.ROOT / 'modules/RePort/porting') not in sys.path:
    sys.path.insert(0, str(rut_paths.ROOT / 'modules/RePort/porting'))

from weapons import build as weapons  # noqa: E402
from weapons import stand_ins  # noqa: E402

MOD = 'TitanfallOneWeapons'


def build(job):
    plan = json.loads((HERE / 'edits/stand_ins.json').read_text(encoding='utf-8'))
    folder, classes, _ = stand_ins.prepare(
        plan, job.sources, job.work / 'stand_ins', [job.game / 'platform/scripts/vscripts', HERE / 'payload'], job.report)
    weapons.build(job, HERE, [MOD], plan['owner'], weapons.Added(plan['source'], folder, classes))

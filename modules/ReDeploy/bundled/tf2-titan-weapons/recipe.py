"""The weapons, ordnance, abilities, cores and melee of the Titans, converted from the user's Titanfall 2 for the user's Season 3."""

from pathlib import Path
import sys

import rut_paths

HERE = Path(__file__).resolve().parent
for _folder in ('modules/RePort/porting', 'modules/ReBuild/ai_authoring'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.insert(0, str(rut_paths.ROOT / _folder))

import npc_mods  # noqa: E402
from weapons import build as weapons  # noqa: E402

FOLDER = 'ResourceTitanWeapons'


def build(job):
    npc_mods.edit_scripts(job.game, job.output / 'mods' / FOLDER, HERE / 'edits/scripts.json')
    weapons.build(job, HERE, [FOLDER], 'resource_tf2_titan_weapons')

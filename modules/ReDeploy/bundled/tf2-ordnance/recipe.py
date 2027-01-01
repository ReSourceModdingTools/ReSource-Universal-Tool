"""The ordnance of Titanfall 2, converted from the user's Titanfall 2 for the user's Season 3."""

from pathlib import Path
import sys

import rut_paths

HERE = Path(__file__).resolve().parent
if str(rut_paths.ROOT / 'modules/RePort/porting') not in sys.path:
    sys.path.insert(0, str(rut_paths.ROOT / 'modules/RePort/porting'))

import universal_tf2port as tf2port  # noqa: E402
from weapons import build as weapons  # noqa: E402


def build(job):
    weapons.build(job, HERE, ['ResourceTF2Ordnance'], 'resource_tf2_ordnance')
    tf2port.name_weapons(job.output / 'mods/ResourceTF2Ordnance', 'ordnanceWeapons')

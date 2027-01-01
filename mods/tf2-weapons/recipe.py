"""The weapons of Titanfall 2, converted from the user's Titanfall 2 for the user's Season 3.

3 mod folders: the models and settings of the weapons, the sights that other mods use alone, and the complete L-STAR.
"""

from pathlib import Path
import sys

import rut_paths

HERE = Path(__file__).resolve().parent
if str(rut_paths.ROOT / 'modules/RePort/porting') not in sys.path:
    sys.path.insert(0, str(rut_paths.ROOT / 'modules/RePort/porting'))

from weapons import build as weapons  # noqa: E402
from weapons import material_models  # noqa: E402

LSTAR = 'ResourceRetailLstar'
# The materials that a script drives, and the models that draw them.
DRIVEN = {
    LSTAR: ('material/models/weapons/lstar/lstar_heat_charge_sknp.rpak', ['models/weapons/lstar/ptpov_lstar.mdl']),
    'TFWeapons': ('material/models/weapons/defender/defender_charge_sknp.rpak',
                  ['models/weapons/defender/ptpov_defender.mdl', 'models/weapons/defender/w_defender.mdl']),
}


def write_driven(mods):
    """The list of the material plugin, also for the models that stay in a package in use."""
    for mod in mods:
        material, models = DRIVEN.get(mod.folder.name, (None, ()))
        for model in models:
            loaded = [Path(mod.packages[model])] if model in mod.packages else ()
            material_models.write(mod.folder, mod.routes[model], material, loaded)


def build(job):
    mods = weapons.build(job, HERE, ['TFWeapons', 'resource_tf2_optics', LSTAR], 'resource_tf2_weapons')
    write_driven(mods)

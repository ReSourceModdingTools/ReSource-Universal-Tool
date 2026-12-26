"""Damage numbers of weapons that mods add.

Season 3 sends the number of a damage source to the clients within the range of its own list, but a weapon that a mod
registers gets a number after that list. A mod that registers weapons brings the change to the user's own scripts.
"""

from pathlib import Path
import sys

import rut_paths

if str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring') not in sys.path:
    sys.path.append(str(rut_paths.ROOT / 'modules/ReBuild/ai_authoring'))

import npc_mods  # noqa: E402

EDITS = Path(__file__).with_suffix('.json')
REGISTRAR = b'RegisterCustomWeaponDamageDef('


def registers(folder):
    """True when a script of the mod gives a weapon its own damage number."""
    return any(REGISTRAR in path.read_bytes() for path in (Path(folder) / 'scripts').rglob('*nut'))


def add(game, folder):
    if registers(folder):
        npc_mods.edit_scripts(game, folder, EDITS)

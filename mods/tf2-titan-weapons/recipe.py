"""The weapons, ordnance, abilities, cores and melee of the Titans, converted from the user's Titanfall 2 for the user's Season 3."""

from pathlib import Path
import sys

import rut_paths

HERE = Path(__file__).resolve().parent
for _folder in ('modules/RePort/porting', 'modules/ReBuild/ai_authoring', 'modules/ReInterface/rui'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.insert(0, str(rut_paths.ROOT / _folder))

import npc_mods  # noqa: E402
import rui_hud  # noqa: E402
from weapons import build as weapons  # noqa: E402
from weapons.source_files import SourceFiles  # noqa: E402

FOLDER = 'ResourceTitanWeapons'


def scripts(job):
    """Changes the scripts of the game. RUT also runs it by itself before an install, to find what does not fit."""
    tools = weapons.tf2port.Tools()
    files = SourceFiles(tools, weapons.tf2port.Source(tools, weapons.tf2port.load_profile(), 'tf2', job.sources['tf2']), job.work / 'scripts')

    def source(path):
        return files.unpack([path])[path].read_bytes().decode('utf-8', 'surrogateescape')

    npc_mods.edit_scripts(job.game, job.output / 'mods' / FOLDER, HERE / 'edits/scripts.json', source)


def build(job):
    scripts(job)
    weapons.build(job, HERE, [FOLDER], 'resource_tf2_titan_weapons')
    npc_mods.start_scripts(job.game, job.output / 'mods' / FOLDER, HERE / 'edits/starts.json')
    tools = weapons.tf2port.Tools()
    source = weapons.tf2port.Source(tools, weapons.tf2port.load_profile(), 'tf2', job.sources['tf2'])
    aliases = rui_hud.installed(job.game)['image_aliases']
    rui_hud.add_texts(tools, source, job.game, job.output / 'mods' / FOLDER, aliases, job.work / 'texts', 'resource_titan_weapons')

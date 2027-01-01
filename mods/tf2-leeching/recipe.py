"""Hacking Titanfall 2 Spectres: our changes to the leeching scripts. The prompt is the game's own."""

from pathlib import Path
import sys

import rut_paths

for part in ('modules/ReBuild/ai_authoring', 'modules/RePort/porting', 'app/scripts', 'foundation/scripts'):
    sys.path.insert(0, str(rut_paths.ROOT / part))

import npc_mods  # noqa: E402
import universal_mod_files as mod_files  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/ReSourceSpectreLeeching'


def build(job):
    folder = job.output / FOLDER
    npc_mods.edit_scripts(job.game, folder, HERE / 'edits/scripts.json')
    (folder / 'mod.vdf').write_text(mod_files.mod_vdf({
        'author': 'ReSource',
        'name': 'Titanfall 2 Spectre Leeching',
        'id': 'ReSourceSpectreLeeching',
        'description': 'Hack enemy Spectres from behind with a Data Knife.',
        'version': '2.0.0',
    }), encoding='utf-8', newline='\n')

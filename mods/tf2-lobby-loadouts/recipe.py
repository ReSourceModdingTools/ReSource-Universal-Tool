"""The pilot loadout menu of Titanfall 2 and its light, made from the user's own games."""

import sys

import rut_paths

for folder in (
    '', 'app/scripts', 'modules/RePort/porting', 'modules/RePort/porting/shader_tool/converter-prototype', 'modules/ReInterface/rui', 'modules/ReInterface',
    'modules/ReDeploy/scripts', 'modules/ReAudition/audio_authoring',
):
    path = str(rut_paths.ROOT / folder)
    if path not in sys.path:
        sys.path.append(path)

from pilot_menu import menu  # noqa: E402


def build(job):
    menu.build(job, job.output / 'mods/ResourceTF2PilotLoadouts', job.output / 'mods/ResourceTF2MenuLighting')

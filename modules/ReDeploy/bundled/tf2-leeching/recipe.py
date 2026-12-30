"""Hacking Titanfall 2 Spectres: our changes to the leeching scripts, the prompt in every language and its picture."""

import json
from pathlib import Path
import re
import sys

import rut_paths

for part in ('modules/ReBuild/ai_authoring', 'modules/ReInterface/rui', 'modules/RePort/porting', 'app/scripts', 'foundation/scripts'):
    sys.path.insert(0, str(rut_paths.ROOT / part))

import npc_mods  # noqa: E402
import rui_universal_port  # noqa: E402
import texture_comparison  # noqa: E402
import universal_mod_files as mod_files  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402

HERE = Path(__file__).resolve().parent
FOLDER = 'mods/ReSourceSpectreLeeching'
PACK = 'resource_spectre_leeching'
STOCK_TOKEN = 'DEFAULT_HACK_HOLD_PROMPT'
TOKEN = 'RESOURCE_SPECTRE_HACK_PROMPT'
ICON = 'rui/hud/resource_dataknife_interact'
TEXTS = 'resource/localization'


def prompts(game, folder):
    """The hack prompt of the game in each language, with the Data Knife picture after the key."""
    for source in sorted((Path(game) / 'platform' / TEXTS).glob('base_*.txt')):
        found = re.search(rf'^\s*"{STOCK_TOKEN}"\s+"((?:[^"\\]|\\.)*)"', source.read_bytes().decode('utf-16'), re.MULTILINE)
        if not found:
            continue
        language = source.stem.removeprefix('base_')
        text, picture = found[1], f'%${ICON}%'
        if picture not in text:
            text = text.replace('%use%', f'%use% {picture}', 1) if '%use%' in text else f'{picture} {text}'
        target = Path(folder) / TEXTS / f'{PACK}_{language}.txt'
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(mod_files.localization_bytes(mod_files.localization_text({TOKEN: text}, language)))
    if not (Path(folder) / TEXTS / f'{PACK}_english.txt').is_file():
        raise ValueError(f'The English texts of this Season 3 have no {STOCK_TOKEN}.')


def icon(work, folder):
    pictures = {ICON: texture_comparison._rgba(HERE / 'icon.png')}
    tf2port.stage_paks(rui_universal_port.pack_pictures(pictures, work, PACK), folder, 'Win64')


def build(job):
    folder = job.output / FOLDER
    npc_mods.edit_scripts(job.game, folder, HERE / 'edits/scripts.json')
    prompts(job.game, folder)
    icon(job.work, folder)
    (folder / 'mod.vdf').write_text(mod_files.mod_vdf({
        'author': 'ReSource',
        'name': 'Titanfall 2 Spectre Leeching',
        'id': 'ReSourceSpectreLeeching',
        'description': 'Hack enemy Spectres from behind with a Data Knife.',
        'version': '2.0.0',
    }, localization_files=[f'{TEXTS}/{PACK}_%language%.txt']), encoding='utf-8', newline='\n')

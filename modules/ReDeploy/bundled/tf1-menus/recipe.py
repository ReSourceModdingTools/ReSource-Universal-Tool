"""The menus of Titanfall 1: every layout with its panels, pictures, fonts and texts, and what each button does."""

import json
import sys
from pathlib import Path

import rut_paths

HERE = Path(__file__).resolve().parent
for _folder in ('modules/ReInterface/vgui', 'modules/ReInterface/rui', 'modules/RePort/porting'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.insert(0, str(rut_paths.ROOT / _folder))

import universal_tf2port as tf2port  # noqa: E402
import vgui_menus  # noqa: E402
from weapons.source_files import SourceFiles  # noqa: E402

FOLDER = 'mods/ResourceTitanfallOneMenus'
CALLS = 'TF1Menus_Data'
DATA = json.loads((HERE / 'menus.json').read_text(encoding='utf-8'))


def build(job):
    folder = job.output / FOLDER
    tools = tf2port.Tools()
    files = SourceFiles(tools, tf2port.Source(tools, tf2port.load_profile(), 'tf1', job.sources['tf1']), job.work / 'files')
    _, listed, texts = vgui_menus.port_menus(tools, files, DATA, job.game, job.work / 'menus', folder, CALLS, report=job.report)
    (job.work / 'inventory.json').write_text(json.dumps(listed, indent=1), encoding='utf-8', newline='\n')
    settings = folder / 'mod.vdf'
    text = settings.read_text(encoding='utf-8').rstrip()
    rows = ''.join(f'\t\t"{name}"\t"1"\n' for name in texts)
    settings.write_text(text[:-1] + '\t"LocalizationFiles"\n\t{\n' + rows + '\t}\n}\n', encoding='utf-8', newline='\n')

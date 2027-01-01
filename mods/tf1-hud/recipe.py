"""The HUD of Titanfall 1: every layout of it as parts for scripts, and its Titan HUD as a set of these parts (hud.json)."""

import json
import re
import sys
from pathlib import Path

import rut_paths

HERE = Path(__file__).resolve().parent
for _folder in ('modules/ReInterface/vgui', 'modules/ReInterface/rui', 'modules/RePort/porting'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.insert(0, str(rut_paths.ROOT / _folder))

import titan_classes  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
import vgui_port  # noqa: E402
import weapon_config  # noqa: E402
from weapons.source_files import SourceFiles  # noqa: E402

FOLDER = 'mods/ResourceTitanfallOneHUD'
PARTS = 'ResourceTitanfallOneHUD_Parts'
DATA = json.loads((HERE / 'hud.json').read_text(encoding='utf-8'))
TITANS = HERE.parent / 'tf1-titan-gameplay/titans.json'  # says which weapon of Titanfall 2 came from which one of Titanfall 1
WEAPONS = 'scripts/weapons/'


def weapon_icons(names, text, became, report):
    """{weapon of this game: picture that the HUD of Titanfall 1 has for it}"""
    icons = {}
    for route in sorted(n for n in names if n.startswith(WEAPONS) and n.endswith('.txt')):
        name = route[len(WEAPONS) : -len('.txt')]
        try:
            nodes = weapon_config.parse_weapon_config(titan_classes.multiplayer(text(route))).nodes
            values = {n.key.value.casefold(): n.value.value for n in nodes[0].children if n.value is not None}
        except (ValueError, IndexError) as error:
            report(f'{route} has no icon for the HUD: {error}')
            continue
        if icon := values.get('hud_icon'):
            icons[became.get(name, name)] = icon.replace('\\', '/')
    return icons


def constants(text, wanted):
    """Lines for the script with the numbers and the lists of names that the scripts of Titanfall 1 use. wanted: {name: file}"""
    for name, route in wanted.items():
        found = re.search(rf'(?m)^\s*const\s+{name}\s*=\s*([\d.]+)', text(route))
        if not found and (listed := re.findall(rf'(?m)^\s*{name}\["(\w+)"\]\s*<-\s*true', text(route))):
            yield f'global const array<string> TF1_{name} = [ {", ".join(map(json.dumps, listed))} ]'
            continue
        if not found:
            raise ValueError(f'{route} has no {name}')
        yield f'global const float TF1_{name} = {float(found[1])}'


def build(job):
    folder = job.output / FOLDER
    tools = tf2port.Tools()
    files = SourceFiles(tools, tf2port.Source(tools, tf2port.load_profile(), 'tf1', job.sources['tf1']), job.work / 'files')
    became = json.loads(TITANS.read_text(encoding='utf-8'))['became']
    data = {**DATA, 'tables': {**DATA.get('tables', {}), 'weapons': weapon_icons(files.names, files.text, became, job.report)}}
    lines = list(constants(files.text, DATA['constants']))
    _, made = vgui_port.port_hud(tools, files, data, job.game, job.work / 'hud', folder, PARTS, used=DATA['script_texts'], report=job.report)
    (folder / 'scripts/vscripts/cl_resource_tf1_hud_data.gnut').write_text(
        '\n'.join(['// Numbers from the scripts of Titanfall 1.', *lines, '']), encoding='utf-8', newline='\n')
    settings = folder / 'mod.vdf'
    text = settings.read_text(encoding='utf-8').rstrip()
    rows = ''.join(f'\t\t"{name}"\t"1"\n' for name in made['texts'])
    settings.write_text(text[:-1] + '\t"LocalizationFiles"\n\t{\n' + rows + '\t}\n}\n', encoding='utf-8', newline='\n')

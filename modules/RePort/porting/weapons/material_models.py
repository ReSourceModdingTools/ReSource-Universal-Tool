"""resource_material_models.txt of a mod: the converted models whose materials a script drives, for the material plugin.

A line is: model, material, model, shader set, pixel shader, model checksum, model name; the numbers are hexadecimal.
"""

import json
import sys
from pathlib import Path

import material_identity
import rut_paths

if str(rut_paths.ROOT / 'modules/RePort/porting/shader_tool') not in sys.path:
    sys.path.append(str(rut_paths.ROOT / 'modules/RePort/porting/shader_tool'))

from rpak_view import RpakView  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402

NAME = 'resource_material_models.txt'
CONTRACTS = 'resource_material_contracts.json'


def _row(pak, model, material, name):
    view = RpakView(pak)
    try:
        shaders = view.read('Q', view.asset_header(view.assets[material]) + 88)[0]
        if shaders not in view.assets:
            raise ValueError(f'The material of {name} has a shader set outside {pak.name}')
        pixel = view.read('12Q', view.asset_header(view.assets[shaders]))[7]
        studio, _ = view.resolve(view.asset_header(view.assets[model]))
        return model, material, model, shaders, pixel, view.read('I', studio + 8)[0]
    finally:
        view.close()


def _add(folder, pak, model, source, material):
    """The line of 1 model. model, material: package rows. source: the route of the material in the contracts of the plugin."""
    values = _row(pak, *(int(tf2port.guid_key(row['guid']), 16) for row in (model, material)), model['name'])
    path, line = Path(folder) / NAME, ' '.join(f'{v:X}' for v in values) + f' {model["name"]}'
    lines = [old for old in (path.read_text(encoding='ascii').splitlines() if path.is_file() else ()) if old.split()[0] != f'{values[0]:X}']
    path.write_text('\n'.join([*lines, line]) + '\n', encoding='ascii', newline='\n')
    route, base = material['name'].replace('\\', '/'), material_identity.driven().get(source.casefold())
    if not base or route.casefold() == source.casefold():
        return
    # The plugin knows the material by its route in the source game. The mod brings the same row for the name it has here.
    path = Path(folder) / CONTRACTS
    rows = json.loads(path.read_text(encoding='utf-8'))['contracts'] if path.is_file() else []
    if route in {row['route'] for row in rows}:
        return  # 1 row for each material, the other models have their line
    own = {'route': route, 'material': f'{values[1]:016x}', 'model': f'{values[0]:016x}', 'name': model['name'],
           'checksum': f'{values[5]:08x}', 'shaderSet': f'{values[3]:016x}', 'pixel': f'{values[4]:016x}'}
    if 'colorPass' in base:
        own['colorPass'] = f'{_color_pass(pak, values[1]):016x}'
    rows.append({**base, **own})
    path.write_text(json.dumps({'contracts': rows}, indent=2) + '\n', encoding='utf-8', newline='\n')


def _color_pass(pak, material):
    view = RpakView(pak)
    try:
        return view.read('Q', view.asset_header(view.assets[material]) + 80)[0]
    finally:
        view.close()


def write(folder, model, material, loaded=()):
    """Adds the line for a model of a finished mod folder. material: its route in the source game.
    loaded: the packages in use that hold models the job did not make again."""
    wanted = tf2port.name_guid(model)
    for pak, rows in tf2port.listings(tf2port.Tools(), [*sorted((folder / 'paks/Win64').glob('*.rpak')), *loaded], kept=False).items():
        drawn = next((row for row in rows if tf2port.guid_key(row['guid']) == wanted), None)
        found = [row for row in rows if row['type'] == 'matl' and material_identity.source_route(row['name']) == material.casefold()]
        if drawn and len(found) > 1:  # other looks of the same route: the one that this model draws
            found = [row for row in found if tf2port.guid_key(row['guid']) in map(tf2port.guid_key, drawn['dependencies'])]
        if drawn and found:
            _add(folder, pak, drawn, material, found[0])
            return
    raise ValueError(f'No package of {folder.name} has {model} with {material}')


def write_all(folder, place, paks, content, report=lambda text: None):
    """The lines and contracts for every material that the plugin drives and these packages hold under a name of their own.

    place: the folder with the finished packages. content: {package: its rows}."""
    for pak in paks:
        rows = content[pak]
        for material in rows:
            name = (material.get('name') or '') if material['type'] == 'matl' else ''
            source = material_identity.source_route(name)
            if source not in material_identity.driven() or source == name.replace('\\', '/').casefold():
                continue
            guid = tf2port.guid_key(material['guid'])
            models = [row for row in rows if row['type'] == 'mdl_' and guid in map(tf2port.guid_key, row['dependencies'])]
            for model in models:
                _add(folder, Path(place) / Path(pak).name, model, source, material)
            if not models:
                report(f'{material["name"]} takes no script values: no model in {Path(pak).name} draws it')

"""resource_material_models.txt of a mod: the converted models whose materials a script drives, for the material plugin.

A line is: model, material, model, shader set, pixel shader, model checksum, model name; the numbers are hexadecimal.
"""

import sys

import rut_paths

if str(rut_paths.ROOT / 'modules/RePort/porting/shader_tool') not in sys.path:
    sys.path.append(str(rut_paths.ROOT / 'modules/RePort/porting/shader_tool'))

from rpak_view import RpakView  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402

NAME = 'resource_material_models.txt'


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


def write(folder, model, material, loaded=()):
    """Adds the line for a model of a finished mod folder. loaded: the packages in use that hold models the job did not make again."""
    tools, wanted = tf2port.Tools(), (tf2port.name_guid(model), tf2port.name_guid(material))
    for pak, rows in tf2port.listings(tools, [*sorted((folder / 'paks/Win64').glob('*.rpak')), *loaded], kept=False).items():
        if {*wanted} <= tf2port.by_guid(rows).keys():
            with open(folder / NAME, 'a', encoding='ascii', newline='\n') as out:
                out.write(' '.join(f'{v:X}' for v in _row(pak, *(int(g, 16) for g in wanted), model)) + f' {model}\n')
            return
    raise ValueError(f'No package of {folder.name} has {model} with {material}')

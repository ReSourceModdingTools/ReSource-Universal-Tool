"""Prepare the light of the Titanfall 2 lobby menu scene for the maps of Season 3.

It is 1 small package. ResourceMenuLight.dll adds its content to a map while the game opens it, so the menu has the
same light on every map, also on maps that are made later (formats/scene_light_merge.cpp).
"""

import json
from pathlib import Path
import subprocess

from formats.menu_scene_lighting.merge_menu_lighting_entities import entities, spot_lights
from formats.menu_scene_lighting.scene_pack import build_pack
import rut_paths

PACKER = rut_paths.ROOT / 'modules/RePackage/repackage/bin/RePackage.exe'
SCENE = 'mp_lobby'
LIGHT = 'resource_tf2_menu_light_'
PAK = 'resource_tf2_menu_light'
FOLDER = 'scene_light/tf2_menu'


def export(tools, package, name, folder):
    if not (folder / 'maps' / f'{name}.bsp').is_file():
        names = [f'maps/{name}.*', f'maps/{name}_*.ent']
        tools._json(['export', package, *(part for n in names for part in ('--match', n)), '--no-auto-dependencies', '--out', folder])
    return folder / 'maps'


def map_packages(tools, archives):
    """{map name: the archive that holds its BSP}."""
    rows = tools.list(sorted(archives), '--match', 'maps/*.bsp')
    return {Path(row['name']).stem.casefold(): row['package'] for row in rows}


def source_scene(game):
    maps = map_packages(game.tools, game.source.archives())
    if SCENE not in maps:
        raise ValueError(f'The menu scene {SCENE} is not in this {game.source.data["label"]} install')
    return export(game.tools, maps[SCENE], SCENE, game.work / 'scene')


def light_script(scene):
    """The script function that lists the lights of the source scene in the order the map builder names them."""

    def vector(row, key):
        return '<' + ', '.join(str(float(v)) for v in row[key].split()) + '>'

    rows = [
        f'        {{ name = "{LIGHT}{index}", origin = {vector(row, "origin")}, angles = {vector(row, "angles")}, '
        f'distance = {float(row["_distance"])}, shadows = {int(row.get("realtime_shadows", 0))} }}'
        for index, row in enumerate(spot_lights(entities((scene / f'{SCENE}_env.ent').read_bytes())))
    ]
    return (
        'untyped\n\nglobal function TF2PilotPreview_SourceLights\n\n'
        'array function TF2PilotPreview_SourceLights()\n{\n    return [\n' + ',\n'.join(rows) + '\n    ]\n}\n'
    )


def write_requirements(folder):
    """Name the plugin that adds the light, and the package with it, in the mod `folder`."""
    data = {
        'format': 'resource-mod-requirements-v1',
        'plugins': [{'file': 'ResourceMenuLight.dll', 'contract': 1}],
        'sceneLights': [{'pak': f'{PAK}.rpak', 'folder': FOLDER}],
    }
    (folder / 'resource_requirements.json').write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8', newline='\n')


def write_lighting(scene, work, folder):
    """Pack the light of the source scene in the folder `scene` and name it in the mod `folder`."""
    files = build_pack(scene, rut_paths.ROOT)
    assets, paks = work / 'assets', folder / 'paks/Win64'
    (assets / FOLDER).mkdir(parents=True, exist_ok=True)
    paks.mkdir(parents=True, exist_ok=True)
    for name, data in files.items():
        (assets / FOLDER / name).write_bytes(data)
    plan = dict(name=PAK, version=8, keepDevOnly=True, assetsDir=str(assets), outputDir=str(paks))
    plan['files'] = [{'_type': 'wrap', '_path': f'{FOLDER}/{name}'} for name in sorted(files)]
    (work / 'build.json').write_text(json.dumps(plan), encoding='utf-8')
    done = subprocess.run([PACKER, work / 'build.json'], capture_output=True, text=True, errors='replace')
    if done.returncode or not (paks / f'{PAK}.rpak').is_file():
        raise ValueError('Could not pack the menu light: ' + (done.stdout + done.stderr)[-2000:])
    write_requirements(folder)

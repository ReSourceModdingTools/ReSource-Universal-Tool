"""Add the light of the Titanfall 2 lobby menu scene to every map of the user's game.

Each map gets one uncompressed RPAK with its changed map files. The game reads them from the disk while that map is
loaded, so maps that are not played cost no memory.
"""

from concurrent.futures import ProcessPoolExecutor, ThreadPoolExecutor, as_completed
import filecmp
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess

from formats.menu_scene_lighting.bsp_profile import BSP, check_header, entry_offset, lump_name, read_entry
from formats.menu_scene_lighting.main import build_scene
from formats.menu_scene_lighting.merge_menu_lighting_entities import entities, spot_lights
import rut_paths

PACKER = rut_paths.ROOT / 'modules/RePackage/repackage/bin/RePackage.exe'
SCENE = 'mp_lobby'
CUBEMAP = 'materials/maps/{}/cubemaps.hdr.vtf'
LIGHT = 'resource_tf2_menu_light_'


def export(tools, package, name, folder):
    if not (folder / 'maps' / f'{name}.bsp').is_file():
        names = [f'maps/{name}.*', f'maps/{name}_*.ent', CUBEMAP.format(name)]
        tools._json(['export', package, *(part for n in names for part in ('--match', n)), '--no-auto-dependencies', '--out', folder])
    return folder / 'maps'


def map_packages(tools, archives):
    """{map name: the archive that holds its BSP}."""
    rows = tools.list(sorted(archives), '--match', 'maps/*.bsp')
    return {Path(row['name']).stem.casefold(): row['package'] for row in rows}


def source_scene(game):
    maps = map_packages(game.tools, game.source.root.glob(game.source.data['model_archives']))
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


def separate_lumps(bsp):
    """Give a map that keeps its lumps inside the BSP the form of the others: a header, and 1 file for each lump.

    Returns the files made. The header is replaced by the lit one, so all of them have to go with it.
    """
    end, made = entry_offset(BSP.header.lump_count), []
    if bsp.stat().st_size <= end:
        return made
    with bsp.open('rb') as stream:
        header = bytearray(stream.read(end))
        check_header(header)
        for index in range(BSP.header.lump_count):
            offset, size, *rest = read_entry(header, index)
            path = Path(lump_name(index, bsp))
            if not size or path.exists():
                continue
            stream.seek(offset)
            data = stream.read(size)
            if offset < end or len(data) != size:
                raise ValueError(f'Lump {index:04x} is neither a file nor inside {bsp.name}')
            path.write_bytes(data)
            made.append(path)
            struct.pack_into(BSP.header.lump_entry_format, header, entry_offset(index), 0, size, *rest)
    bsp.write_bytes(header)
    return made


def build_map(scene, target, name, work, pak):
    out = work / name
    shutil.rmtree(out, ignore_errors=True)
    separated = separate_lumps(target / f'{name}.bsp')
    # A map keeps its cubemap in its archive or inside its BSP.
    cubemap = target.parent / CUBEMAP.format(name)
    request = {'source_map': scene, 'target_map': target, 'out': out, 'target_cubemap': cubemap if cubemap.is_file() else None}
    build_scene(request, rut_paths.ROOT)
    for path in separated:
        if not (out / 'maps' / path.name).exists():
            shutil.move(path, out / 'maps' / path.name)
    paths = sorted(p.relative_to(out).as_posix() for top in ('maps', 'materials') for p in (out / top).rglob('*') if p.is_file())
    # An empty file cannot be packed. Only lumps that are empty or absent in the user's map too are left out here.
    paths = [p for p in paths if (out / p).stat().st_size]
    # The game opens each file by its name, so a file that is the same as the map's own is read from there.
    own = {p.relative_to(target.parent).as_posix() for p in target.parent.rglob('*') if p.is_file()}
    own -= {p.relative_to(target.parent).as_posix() for p in separated}
    paths = [p for p in paths if p not in own or not filecmp.cmp(out / p, target.parent / p, shallow=False)]
    plan = dict(name=pak, version=8, keepDevOnly=True, assetsDir=str(out), outputDir=str(work / 'paks'))
    plan['files'] = [{'_type': 'wrap', '_path': p} for p in paths]
    (out / 'build.json').write_text(json.dumps(plan), encoding='utf-8')
    done = subprocess.run([PACKER, out / 'build.json'], capture_output=True, text=True, errors='replace')
    if done.returncode or not (work / 'paks' / f'{pak}.rpak').is_file():
        raise ValueError(f'Could not pack the lighting of {name}: ' + (done.stdout + done.stderr)[-2000:])
    # All maps together are many gigabytes, so each one goes when it is packed.
    shutil.rmtree(out)
    shutil.rmtree(target.parent)
    return paths


def build_lighting(game, target, scene, work, name, report=print, maps=None, workers=None):
    """Build the maps with all cores. Returns ({map: its RPAK row for resource_requirements.json}, {map: why not})."""
    packages = map_packages(game.tools, (target / 'vpk').glob('*client_*_dir.vpk'))
    if maps:
        packages = {key: packages[key] for key in maps}
    rows, failed, folders = {}, {}, {}
    for key, package in packages.items():
        # The files are served while the level's own package is loaded, so a map without one cannot use them.
        if not (target / 'paks/Win64' / f'{key}.rpak').is_file():
            failed[key] = 'the map has no level package'
            continue
        folders[key] = package
    # An export mostly waits for its own process, so threads are enough.
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        done = pool.map(lambda row: export(game.tools, row[1], row[0], work / 'targets' / row[0]), folders.items())
        folders = dict(zip(folders, done))
    order = sorted(folders, key=lambda key: -sum(p.stat().st_size for p in folders[key].iterdir()))
    with ProcessPoolExecutor(workers or min(len(order), os.cpu_count(), 61) or 1) as pool:
        jobs = {}
        for key in order:
            pak = f'{name}_{key}'
            jobs[pool.submit(build_map, scene, folders[key], key, work / 'maps', pak)] = key, pak
        for done in as_completed(jobs):
            key, pak = jobs[done]
            try:
                rows[key] = {'pak': f'{pak}.rpak', 'with': f'{key}.rpak', 'paths': done.result()}
                report(f'Menu light: {key}')
            except (ValueError, OSError) as error:
                failed[key] = str(error)
    return dict(sorted(rows.items())), failed


def write_lighting(rows, paks, folder):
    (folder / 'paks/Win64').mkdir(parents=True)
    for row in rows.values():
        shutil.move(paks / row['pak'], folder / 'paks/Win64' / row['pak'])
    data = {
        'format': 'resource-mod-requirements-v1',
        'plugins': [{'file': 'ResourceRpakOnlyMaps.dll', 'contract': 1}],
        'files': list(rows.values()),
    }
    (folder / 'resource_requirements.json').write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8', newline='\n')

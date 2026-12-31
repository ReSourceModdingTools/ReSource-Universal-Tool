"""The room behind the menu: its model, its floating motes and its bloom."""

import json
import shutil
import subprocess
from pathlib import Path

import effect_identity
import source_bloom
import universal_tf2port as tf2port
from import_tf2_material import import_material
from pilots import effects

from .catalog import ENVIRONMENT
from .lighting import PACKER

MOTES = 'P_menu_motes'
NAMESPACE = 'resource_tf2_loadout_menu'  # of the effect in the scripts, until it gets its final name
BLOOM = 'shaders/fxc/downsample_bloom_ps50.vcs'


def pack(plan, folder, what):
    folder.mkdir(parents=True, exist_ok=True)
    (folder / 'build.json').write_text(json.dumps(plan, indent=1), encoding='utf-8')
    done = subprocess.run([PACKER, folder / 'build.json'], capture_output=True, text=True, errors='replace')
    path = Path(plan['outputDir']) / f'{plan["name"]}.rpak'
    if done.returncode or not path.is_file():
        raise ValueError(f'Could not pack {what}: ' + (done.stdout + done.stderr)[-2000:])
    return path


def room(game, target, source_id, work, name, report, others=()):
    """Port the room and the other models of the menu. Returns ({platform: pak}, {model: its route in the game})."""
    shutil.rmtree(work, ignore_errors=True)
    routes = tf2port.port_models(
        [ENVIRONMENT, *others], work / 'mod', name, game=target, source_root=game.source.root, source_id=source_id, work=work / 'port', tools=game.tools, report=report,
    )
    return {p.parent.name: p for p in (work / 'mod/paks').rglob('*.rpak')}, routes


def motes(game, work, name):
    """([the pak with the material and textures of the motes, the pak with the effect], the names of effect_identity)"""
    shutil.rmtree(work, ignore_errors=True)
    document = effects.compiled(game.files, [MOTES], NAMESPACE)
    materials, models = effects.needs(document)
    if models:
        raise ValueError(f'{MOTES} draws models: ' + ', '.join(models))
    document, final = effect_identity.of_mod(document, game.files, materials, models)
    files, bound, assets = work / 'files', {}, {}
    for route, path in game.files.materials(materials, work / 'source').items():
        place = path.relative_to(work / 'source/materials').with_suffix('')
        stem = place.as_posix()
        made = []
        for form in materials[route] or (None,):
            out = work / 'materials' / f'{place.name}_{form}'
            import_material(path, out, 'motes', stem, target=form)
            plan = json.loads((out / 'build.json').read_text(encoding='utf-8'))
            shutil.copytree(plan['assetsDir'], files, dirs_exist_ok=True)
            assets.update({row['_path']: row for row in plan['files']})
            made += [row['_path'] for row in plan['files'] if row['_type'] == 'matl']
        bound[route] = f'{stem}.vmt', made
    if missing := set(materials) - set(bound):
        raise ValueError('Particle materials are not in this install: ' + ', '.join(sorted(missing)))
    document = effects.bind(document, bound, {})
    plan = dict(name=name, version=8, keepDevOnly=True, assetsDir=str(files), outputDir=str(work / 'paks'), files=list(assets.values()))
    plan.update(streamFileMandatory=f'paks/Win64/{name}.starpak', streamFileOptional=f'paks/Win64/{name}.opt.starpak')
    return [pack(plan, work, 'the motes'), effects.write(document, work / 'paks' / f'{name}_effects.rpak')], final


def shader(tools, archives, folder, name=BLOOM):
    """A shader file of one game."""
    if not (folder / name).is_file():
        # The front end archive is loaded for every level.
        found = [r['package'] for r in tools.list(sorted(archives), '--match', name) if r['name'] == name]
        if not found:
            raise ValueError(f'{name} is in none of the archives')
        tools._json(['export', found[0], '--match', name, '--no-auto-dependencies', '--out', folder])
    return folder / name


def bloom(game, target, work, folder):
    """Season 3's bloom with the Titanfall 2 bloom beside it, which only the light of the menu scene asks for."""
    ours = shader(game.tools, game.source.archives(), work / 'source')
    stock = shader(game.tools, (Path(target) / 'vpk').glob('*client_*_dir.vpk'), work / 'target')
    source_bloom.build(ours, stock, work / 'made')
    # The game opens legacy shaders on PLATFORM only, and of a mod only the overrides folder is mounted there.
    shutil.copytree(work / 'made/shaders', folder / 'overrides/shaders', dirs_exist_ok=True)

"""More looks for converted models: each look of a recolor rules file becomes extra skins, before the paks are packed.

Every skin the model has stays where it is. Behind them comes 1 block per look, in the order of the rules file, with
all skins of the model again in that look: skin = look number * skins of the model + skin, where look 0 is the
original. A skin has the name of its look, and the name of the model's own skin behind it if that is not the first.
The skins of model_states (weak spots in a color) stay behind all of these: each color has every look again, because
the script that shows a color adds it to the skin the model wears.

A look has its own textures only where the recolor changes them. Everything else (normals, gloss, light maps, depth
materials, shaders) is shared with the original.

A model the rules do not name gets the looks too when it wears a material they change, like the limbs of a robot.
"""

from __future__ import annotations

from concurrent.futures import ProcessPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import shutil

import model_states
import texture_recolor
from resource_model.identity import asset_guid
from studio_skins import set_skins, skin_names, skins, textures

TEXTURES = 'texture/resource_shared'
LINKS = ('$colpassMaterial',)  # materials of a material that draw its color too


def _read(path):
    return json.loads(Path(path).read_text(encoding='utf-8'))


def _write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2) + '\n', encoding='utf-8', newline='\n')


def link(source, target):
    """The same file in a second place. Replace it, never write into it."""
    Path(target).parent.mkdir(parents=True, exist_ok=True)
    try:
        os.link(source, target)
    except OSError:  # a drive without hard links
        shutil.copyfile(source, target)


class _Port:
    """One converted build file with what it holds."""

    def __init__(self, manifest):
        self.manifest = Path(manifest)
        self.build = _read(manifest)
        self.assets = Path(self.build['assetsDir'])
        self.materials = {asset_guid(e['_path']): e['_path'] for e in self.build['files'] if e['_type'] == 'matl'}
        self.models = [e['_path'] for e in self.build['files'] if e['_type'] == 'mdl_']
        self.sources = Path(self.build['outputDir']).parent / 'source_inputs' / 'batch'  # an earlier change step moved the manifest


def _source(ports, folder):
    """1 folder with the source models, materials and textures of all ports."""
    for port in ports:
        for path in port.sources.rglob('*'):
            if path.is_file() and path.suffix in ('.mdl', '.vvd', '.vtx') and not (folder / path.relative_to(port.sources)).exists():
                link(path, folder / path.relative_to(port.sources))
        for kind in ('material', 'texture'):
            for path in (port.assets / kind).rglob('*'):
                target = folder / path.relative_to(port.assets)
                if path.is_file() and not target.exists():
                    link(path, target)


def _recolored(ports, rules_files, folder, workers, report):
    """{material name in the rules: [(look, suffix, {texture slot: file})]} and {the same name: looks of its rules file}"""
    source = folder / 'source'
    _source(ports, source)
    looks, done, jobs, seen = {}, {}, {}, set()
    with ProcessPoolExecutor(workers) as pool:
        for file in rules_files:
            rules = file if isinstance(file, dict) else _read(file)
            present = [m for m in rules['models'] if (source / m).is_file()]
            if not present:
                raise ValueError(f'No model of {rules["models"]} is in this port')
            triangles = texture_recolor.uv_triangles(source, present)
            names = [n for n in rules['materials'] if n in triangles]
            for model in present:
                stem = Path(model).stem.casefold()
                if stem in seen:
                    raise ValueError(f'2 rules files have looks for {model}')
                seen.add(stem)
            looks.update(dict.fromkeys(names, [v.get('skin', key) for key, v in rules['variants'].items()]))
            for variant, options in rules['variants'].items():
                suffix = options.get('suffix', '_' + variant)
                for name in names:
                    if (name, suffix) in jobs:
                        raise ValueError(f'2 rules files change {name}')
                    out = folder / 'out' / f'{len(jobs):04}'
                    job = pool.submit(texture_recolor.recolor_material, source, rules, variant, name, triangles[name], out, suffix)
                    jobs[name, suffix] = options.get('skin', variant), out, job
        report(f'Recoloring {len(jobs)} materials')
        for (name, suffix), (look, out, job) in jobs.items():
            row = job.result()
            if row['result'] != name + suffix:
                raise ValueError(f'{name}: a look of a port cannot use another material')
            files = {}
            for made in row['files']:
                files[made['slot']] = (out / 'texture' / (made['texture'] + '.dds')), made['from']
            if files:
                done.setdefault(name, []).append((look, suffix, files))
    return done, looks


def _material(name, port):
    """{GUID: route} of the material with this name in the rules, as its own model row or without the vertex type."""
    found = texture_recolor.exported_material(port.assets, name)
    if not found:
        return None
    return found.relative_to(port.assets).with_suffix('.rpak').as_posix()


def _copy(port, assets, route, suffix, changed, entries):
    """The copy of a material, and of the materials it links to, with other textures. Returns (name, route)."""
    material = _read((port.assets / route).with_suffix('.json'))
    name = material['name'] + suffix
    end = Path(route).stem.removeprefix(Path(material['name']).name)
    target = Path(route).with_name(Path(name).name + end + '.rpak').as_posix()
    if any(e['_path'] == target for e in entries):
        return name, target
    material['name'] = name
    material['$textures'] = {slot: changed.get(slot, ref) for slot, ref in material['$textures'].items()}
    for key in LINKS:
        if material.get(key, '').endswith('.rpak'):
            material[key] = _copy(port, assets, material[key], suffix, changed, entries)[1]
    out = (assets / target).with_suffix('.json')
    if out.exists():
        raise ValueError(f'{target} is in the port already')
    _write(out, material)
    link((port.assets / route).with_suffix('.uber'), out.with_suffix('.uber'))
    entries.append({'_type': 'matl', '_path': target})
    return name, target


def _with_looks(studio, looks, rows):
    """The model with 1 more block of its skins per look. rows: {GUID: {look: (name, GUID)}}"""
    have, own, names = textures(studio), skins(studio), skin_names(studio)
    count = model_states.stateless(names)
    added, new_rows, new_names = [], [], []
    place = {}
    for start in range(0, len(own), count):
        state = names[start] if start else ''
        for look in [None, *looks]:
            for skin, name in zip(own[start : start + count], names):
                row = []
                for number in skin:
                    other = rows.get(have[number][1], {}).get(look)
                    if other and other not in place:
                        place[other] = len(have) + len(added)
                        added.append((*other, number))
                    row.append(place[other] if other else number)
                new_rows.append(tuple(row))
                new_names.append(model_states.state_name(state, ', '.join(filter(None, (look, name)))))
    return set_skins(studio, added, new_rows, new_names[1:])


def add_looks(manifests, rules_files, workers=None, report=lambda text: None):
    """The manifests with a changed copy of each that has a model of the rules: a change step of tf2port.port_models."""
    ports = [_Port(m) for m in manifests]
    folder = ports[0].manifest.parent.with_name(ports[0].manifest.parent.name + '_recolor')
    done, looks = _recolored(ports, rules_files, folder, workers, report)
    result = []
    for port in ports:
        routes = {name: route for name in done if (route := _material(name, port))}
        if not routes:
            result.append(port.manifest)
            continue
        changed = port.manifest.parent.with_name(port.manifest.parent.name + '_looks')
        assets = Path(shutil.copytree(port.assets, changed / 'assets', copy_function=link))
        entries, images, rows = [], [], {}
        for name, route in routes.items():
            for look, suffix, files in done[name]:
                refs = {}
                for slot, (file, _) in files.items():
                    digest = hashlib.sha256(file.read_bytes()).hexdigest()
                    refs[slot] = f'{TEXTURES}/{digest}.rpak'
                    if not (assets / refs[slot]).with_suffix('.dds').exists():
                        link(file, (assets / refs[slot]).with_suffix('.dds'))
                        images.append({'_type': 'txtr', '_path': refs[slot]})
                row, target = _copy(port, assets, route, suffix, refs, entries)
                rows.setdefault(asset_guid(route), {})[look] = row, asset_guid(target)
        order = {asset_guid(route): looks[name] for name, route in routes.items()}
        for model in port.models:
            path = assets / model
            studio = path.read_bytes()
            worn = {tuple(order[guid]) for _, guid in textures(studio) if guid in order}
            if len(worn) > 1:
                raise ValueError(f'{model} wears materials of 2 rules files with other looks')
            if worn:
                path.unlink()  # a link to the converted model
                path.write_bytes(_with_looks(studio, *worn, rows))
        files = port.build['files']
        first = next(i for i, e in enumerate(files) if e['_type'] == 'matl')
        last = max(i for i, e in enumerate(files) if e['_type'] == 'matl') + 1
        port.build['files'] = files[:first] + images + files[first:last] + entries[:] + files[last:]
        port.build['assetsDir'] = str(assets)
        _write(changed / port.manifest.name, port.build)
        result.append(changed / port.manifest.name)
    return result  # folder holds links, some of them to read-only files of the port cache: it goes with the work folder

"""More looks for converted models: each look of a recolor rules file becomes extra skins, before the paks are packed.

Every skin the model has stays where it is. Behind them comes 1 block per look, in the order of the rules file, with
all skins of the model again in that look: skin = look number * skins of the model + skin, where look 0 is the
original. A skin has the name of its look, and the name of the model's own skin behind it if that is not the first.
The skins of model_states (weak spots in a color) stay behind all of these: each color has every look again, because
the script that shows a color adds it to the skin the model wears.

A look has its own textures only where the recolor changes them. Everything else (normals, gloss, light maps, depth
materials, shaders) is shared with the original.

A model the rules do not name gets the looks too when it wears a material they change, like the limbs of a robot or the
first person parts of a Titan.
"""

from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import shutil

import material_identity
import model_states
import rut_paths
import rut_scratch
import texture_recolor
from private_names import digest
from resource_model.concurrency import worker_pool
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
    pairs = []
    for port in ports:
        pairs += [
            (path, os.path.join(folder, os.path.relpath(path, port.sources)))
            for path in rut_scratch.files_in(port.sources)
            if path.endswith(('.mdl', '.vvd', '.vtx'))
        ]
        for kind in ('material', 'texture'):
            pairs += [(path, os.path.join(folder, os.path.relpath(path, port.assets))) for path in rut_scratch.files_in(port.assets / kind)]
    rut_scratch.link_files(pairs, f'what the looks are made from, {len(ports)} ports')


def _recolored(ports, rules_files, folder, workers, report):
    """Per rules file: {'models': stems, 'looks': names, 'materials': {name in the rules: {look: (suffix, {texture slot: route}, files)}}}.

    2 rules files can change the same material. Where they make other textures of it, the later one gets a number.
    """
    source = folder / 'source'
    _source(ports, source)
    result, jobs, seen = [], [], set()
    version, cache = texture_recolor.recolor_version(), rut_paths.WORKSPACE / 'cache/source-content'  # that of tf2port
    with worker_pool(workers) as pool:
        used = []
        for file in rules_files:
            rules = file if isinstance(file, dict) else _read(file)
            present = [m for m in rules['models'] if (source / m).is_file()]
            if not present:
                raise ValueError(f'No model of {rules["models"]} is in this port')
            used.append((rules, present, pool.submit(texture_recolor.uv_triangles, source, present)))
        for rules, present, reading in used:
            triangles = reading.result()
            stems = {Path(m).stem.casefold() for m in present}
            if twice := stems & seen:
                raise ValueError(f'2 rules files have looks for {", ".join(sorted(twice))}')
            seen |= stems
            row = {'models': stems, 'looks': [v.get('skin', key) for key, v in rules['variants'].items()], 'materials': {}}
            result.append(row)
            for variant, options in rules['variants'].items():
                suffix = options.get('suffix', '_' + variant)
                for name in (n for n in rules['materials'] if n in triangles):
                    out = folder / 'out' / f'{len(jobs):04}'
                    job = pool.submit(texture_recolor.recolor_kept, version, cache, source, rules, variant, name, triangles[name], out, suffix)
                    jobs.append((row['materials'].setdefault(name, {}), name, suffix, options.get('skin', variant), out, job))
        report(f'Recoloring {len(jobs)} materials')
        made = {}
        for looks, name, suffix, look, out, job in jobs:
            done = job.result()
            if done['result'] != name + suffix:
                raise ValueError(f'{name}: a look of a port cannot use another material')
            files = {f['slot']: out / 'texture' / (f['texture'] + '.dds') for f in done['files']}
            if files:
                # Looks with the same pictures share 1 material, whatever rules made them.
                content = {slot: hashlib.sha256(path.read_bytes()).hexdigest() for slot, path in files.items()}
                refs = {slot: f'{TEXTURES}/{digest("texture", "recolor", done["made_from"], slot)}.rpak' for slot in files}
                same = made.setdefault((name, suffix), [])
                at = next((i for i, (known, _) in enumerate(same) if known == content), len(same))
                if at == len(same):
                    same.append((content, refs))
                refs = same[at][1]
                looks[look] = suffix + (f'_{at + 1}' if at else ''), refs, files
    return result


def _routes(name, port):
    """The routes of a material of the rules in a port, 1 for each vertex type its meshes have."""
    return [p.relative_to(port.assets).with_suffix('.rpak').as_posix() for p in texture_recolor.exported_materials(port.assets, name)]


def _rules_of(model, worn, recolors, together=()):
    """The rules files whose looks a model gets. worn: per rules file, how many of its materials the model wears.

    A model that a rules file names gets that one. Another gets the one that changes the most of what it wears: the first
    person parts and gibs of a body wear the materials of that body. Bodies can share a material: then it gets the one
    whose models are most often used together with it. together: sets of models that the source game uses together.
    """
    stem = Path(model).stem.casefold()
    if named := [r for r in recolors if stem in r['models']]:
        return named
    most = max(worn, default=0)
    best = [r for r, count in zip(recolors, worn) if count and count == most]
    if any(r['looks'] != best[0]['looks'] for r in best):
        used = [{Path(m).stem.casefold() for m in models} for models in together]
        shared = [sum(stem in models and not models.isdisjoint(r['models']) for models in used) for r in best]
        best = [r for r, count in zip(best, shared) if count == max(shared)]
    if any(r['looks'] != best[0]['looks'] for r in best):
        raise ValueError(f'{model} wears materials of {len(best)} rules files with other looks. Name it in one of them.')
    return [r for r, count in zip(recolors, worn) if count and r['looks'] == best[0]['looks']] if best else []


def _copy(port, assets, route, suffix, changed, entries):
    """The copy of a material, and of the materials it links to, with other textures. Returns (name, route)."""
    material = _read((port.assets / route).with_suffix('.json'))
    name = material_identity.look_name(material['name'], suffix, changed)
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


def looks_step(rules, report=lambda text: None, together=()):
    """add_looks as a change step of a port that can be kept. rules: what the rules files say, not their paths."""
    from universal_tf2port import Change

    return Change(lambda manifests: (add_looks(manifests, rules, report=report, together=together), None),
                  lambda: [rules, [sorted(models) for models in together]])


def add_looks(manifests, rules_files, workers=None, report=lambda text: None, together=()):
    """The manifests with a changed copy of each that has a model of the rules: a change step of tf2port.port_models.
    together: sets of models that the source game uses together, for models of no rules file (_rules_of)."""
    ports = [_Port(m) for m in manifests]
    folder = ports[0].manifest.parent.with_name(ports[0].manifest.parent.name + '_recolor')
    recolors = _recolored(ports, rules_files, folder, workers, report)
    found_in, pairs = [], []
    for port in ports:
        routes = {name: found for r in recolors for name in r['materials'] if (found := _routes(name, port))}
        guids = {asset_guid(route): name for name, found in routes.items() for route in found}
        chosen = {}
        for model in port.models:
            names = {guids[guid] for _, guid in textures((port.assets / model).read_bytes()) if guid in guids}
            if rules := _rules_of(model, [len(names & r['materials'].keys()) for r in recolors], recolors, together) if names else []:
                chosen[model] = rules, names
        changed = port.manifest.parent.with_name(port.manifest.parent.name + '_looks') if chosen else None
        found_in.append((port, routes, chosen, changed))
        if chosen:
            pairs += [(path, os.path.join(changed, 'assets', os.path.relpath(path, port.assets))) for path in rut_scratch.files_in(port.assets)]
    rut_scratch.link_files(pairs, f'the ports that get looks, {sum(bool(row[2]) for row in found_in)} of {len(ports)}')
    result = []
    for port, routes, chosen, changed in found_in:
        if not chosen:
            result.append(port.manifest)
            continue
        assets = changed / 'assets'
        entries, images = [], []
        for model, (rules, names) in chosen.items():
            rows = {}
            for name in names:
                for look, (suffix, refs, files) in next((r['materials'][name] for r in rules if name in r['materials']), {}).items():
                    for slot, file in files.items():
                        image = (assets / refs[slot]).with_suffix('.dds')
                        if not image.exists():
                            link(file, image)
                            images.append({'_type': 'txtr', '_path': refs[slot]})
                        elif not os.path.samefile(image, file) and image.read_bytes() != file.read_bytes():
                            raise ValueError(f'2 different textures have the name {image.stem}.')
                    for route in routes[name]:
                        row, target = _copy(port, assets, route, suffix, refs, entries)
                        rows.setdefault(asset_guid(route), {})[look] = row, asset_guid(target)
            path = assets / model
            studio = path.read_bytes()
            path.unlink()  # a link to the converted model
            path.write_bytes(_with_looks(studio, rules[0]['looks'], rows))
        files = port.build['files']
        first = next(i for i, e in enumerate(files) if e['_type'] == 'matl')
        last = max(i for i, e in enumerate(files) if e['_type'] == 'matl') + 1
        port.build['files'] = files[:first] + images + files[first:last] + entries + files[last:]
        port.build['assetsDir'] = str(assets)
        _write(changed / port.manifest.name, port.build)
        result.append(changed / port.manifest.name)
    return result  # folder holds links, some of them to read-only files of the port cache: it goes with the work folder

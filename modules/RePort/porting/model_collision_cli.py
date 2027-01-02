"""Checks the collision of the models in finished packages, and gives a model the collision it lacks (--repair)."""

import argparse
from concurrent.futures import as_completed
import contextlib
import functools
import json
import os
from pathlib import Path
import struct
import sys
import tempfile

import rut_job_log
import rut_scratch
from resource_model import package_collision as packed

SOURCE_VERSIONS = (48, 49, 52, 53)


def parser():
    out = argparse.ArgumentParser(
        prog='model-collision',
        description='Check the collision of the models in packages (RPAK). --repair adds the one a model lacks.',
    )
    out.add_argument('--package', action='append', default=[], metavar='FILE.rpak')
    out.add_argument('--folder', action='append', default=[], metavar='DIR', help='Every package below it')
    out.add_argument('--source', action='append', default=[], metavar='DIR', help='Folder with the models they were ported from. Shots then use the exact faces of the source')
    out.add_argument('--source-surfaces', metavar='FILE', help='surfaceproperties_manifest.txt of the source game, when its models do not lie in its folder')
    out.add_argument('--repair', action='store_true', help='Add the missing collision to the packages')
    out.add_argument('--game-root', metavar='DIR', help='The game of the packages, for its list of surfaces')
    out.add_argument('--all', action='store_true', help='List the models that are in order too')
    return out


@functools.lru_cache(maxsize=None)
def _surfaces(target, source):
    from resource_model.project_surfaces import _load_catalogs
    from resource_model.surface_cache import create_surface_cache, resolve_titanfall2_surface_cache

    if not source:
        return _load_catalogs(surface_manifest=target)
    with tempfile.TemporaryDirectory(prefix='rut-surfaces-') as folder:
        cache = Path(folder) / 'surfaces.json'
        create_surface_cache(source, cache, engine_profile='titanfall2')
        resolve_titanfall2_surface_cache(cache)
        return _load_catalogs(surface_manifest=target, source_surface_cache=cache)


def _source_models(folders):
    """{checksum: [files]} of the Source and Titanfall models below the folders. A port keeps the checksum."""
    out = {}
    for folder in folders:
        for file in sorted(Path(folder).rglob('*.mdl')):
            with file.open('rb') as stream:
                head = stream.read(12)
            if len(head) == 12 and head[:4] == b'IDST' and struct.unpack_from('<I', head, 4)[0] in SOURCE_VERSIONS:
                out.setdefault(struct.unpack_from('<I', head, 8)[0], []).append(str(file))
    return out


def _origin(model, sources):
    """The source model of a ported one: the same checksum, and the same name when more than 1 has it."""
    files = sources.get(model.checksum, ())
    named = [f for f in files if Path(f).stem.casefold() == Path(model.name).stem.casefold()]
    return Path((named or files)[0]) if named or len(files) == 1 else None


@functools.lru_cache(maxsize=None)
def _surfaces_above(folder):
    """The surface list of the game whose files these are: that of the nearest folder above that has one."""
    from app.scripts.tfc_route import surface_manifest

    return next((str(found) for above in (folder, *folder.parents) if (found := surface_manifest(above, 'source'))), None)


def mend(data, model, sources, target, source_surfaces):
    """(the package with the collision of this model, what was done), or (None, why not)."""
    from resource_model.collision import physics_file

    content = bytes(data[model.at : model.at + model.size])
    if model.state == 'no shot tree':
        return packed.replace_model(data, model, packed.name_shot_tree(content)), 'the shot tree is named'
    if model.state == 'no bone follower':
        return packed.replace_model(data, model, packed.with_bone_follower(content)), 'a bone follower carries its collision'
    if model.state == 'whole':
        content = packed.without_shot_tree(content)
    file = _origin(model, sources)
    catalog = _surfaces(target, file and (_surfaces_above(file.parent) or source_surfaces))
    options = {'physics': model.physics}
    if file:
        raw = file.read_bytes()
        options |= {
            'source': raw,
            'source_physics': physics_file(file, raw),
            'source_surfaces': catalog.get('source_catalog'),
        }
    made, note = packed.add_collision(content, catalog, **options)
    if made is None:
        return None, note
    kinds = [row['kind'] for row in note['groups']]
    text = f"hulls: {kinds.count('convex-volume')}, face trees: {kinds.count('per-triangle-surface')}"
    if not file:
        text += ' (from the PHY in the package: its source model is not at hand)'
    return packed.replace_model(data, model, made), text


def check(path, repair=False, sources=None, target=None, source_surfaces=None):
    """One package: {'package', 'models': [...], 'written', 'error'}."""
    path = Path(path)
    row = {'package': str(path), 'models': [], 'written': False, 'error': ''}
    try:
        data = path.read_bytes()
        models = list(packed.Package(data).models())
    except packed.ERRORS as problem:
        return row | {'error': str(problem)}
    for model in models:
        found = {'name': model.name, 'state': model.state, 'hulls_in_package': bool(model.physics)}
        row['models'].append(found)
        if model.state == 'whole' and (file := _origin(model, sources or {})):
            try:
                # A repair above moves the models behind it.
                now = next(m for m in packed.Package(data).models() if m.guid == model.guid)
                if packed.unturned_shot_tree(bytes(data[now.at : now.at + now.size]), file.read_bytes()):
                    found['state'] = 'shot tree not turned'
            except packed.ERRORS as problem:
                found['error'] = str(problem)
        if found['state'] == 'whole':
            continue
        if repair:
            try:
                now = next(m for m in packed.Package(data).models() if m.guid == model.guid)
                done, found['note'] = mend(data, now, sources or {}, target, source_surfaces)
            except packed.ERRORS as problem:
                found['error'] = str(problem)
                continue
            if done is not None:
                data, found['repaired'] = done, True
    if any(found.get('repaired') for found in row['models']):
        after = {m.guid: m for m in packed.Package(data).models()}
        broken = [m.name for m in models if after[m.guid].name != m.name or after[m.guid].physics != m.physics]
        if broken:
            return row | {'error': 'The repaired package could not be read again: ' + ', '.join(broken)}
        # A new file takes the place of the old one, so another hard link to the old file keeps its content.
        fresh = path.with_name(f'{path.name}.repair-{os.getpid()}')
        try:
            fresh.write_bytes(data)
            rut_scratch.replace(fresh, path)
        finally:
            with contextlib.suppress(FileNotFoundError):
                fresh.unlink()
        row['written'] = True
    return row


def main(argv=None):
    from universal_resources import WorkerPool, pool_workers

    options = parser().parse_args(argv)
    files = [Path(p) for p in options.package]
    for folder in options.folder:
        files += sorted(Path(folder).rglob('*.rpak'))
    if not files:
        parser().error('Give a package, or a folder that has packages')
    target = None
    if options.repair:
        from app.scripts.tfc_route import surface_manifest

        target = options.game_root and surface_manifest(Path(options.game_root), 'target')
        if not target:
            parser().error('--repair needs --game-root: the folder of the game with its list of surfaces')
        target = str(target)
    sources = _source_models(options.source)
    rows = []
    rut_job_log.step('Model collision', len(files))
    largest = max(file.stat().st_size for file in files) >> 20
    workers = pool_workers(None, len(files), worker_mib=256 + 3 * largest)
    with WorkerPool(workers) as pool:
        jobs = {
            pool.submit(check, str(f), options.repair, sources, target, options.source_surfaces): f for f in files
        }
        for job in as_completed(jobs):
            rows.append(job.result())
            row = rows[-1]
            if row['error']:
                print(f"{row['package']}: {row['error']}", file=sys.stderr)
            for model in row['models']:
                if model.get('error'):
                    print(f"{model['name']} has no collision: {model['error']}", file=sys.stderr)
    rows.sort(key=lambda row: row['package'])
    found = [model for row in rows for model in row['models']]
    left = [m for m in found if m['state'] != 'whole' and not m.get('repaired')]
    if not options.all:
        for row in rows:
            row['models'] = [m for m in row['models'] if m['state'] != 'whole']
    # Without hulls in the package, and where its source has none, a model is as its makers left it.
    lacking = [m for m in left if m.get('error') or (not m.get('note') and (m['hulls_in_package'] or m['state'] in ('no shot tree', 'no bone follower')))]
    print(
        json.dumps(
            {
                'packages': len(rows),
                'not_read': sum(bool(row['error']) for row in rows),
                'models': len(found),
                'whole': sum(m['state'] == 'whole' for m in found),
                'repaired': sum(bool(m.get('repaired')) for m in found),
                'to_repair': len(lacking),
                'without_as_made': len(left) - len(lacking),
                'details': [row for row in rows if row['models'] or row['error']],
            },
            indent=1,
        )
    )
    return 2 if lacking or any(row['error'] and row['error'] != 'The package is compressed' for row in rows) else 0

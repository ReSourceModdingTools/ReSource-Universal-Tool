"""model_physics_census.py GAMES.json OUT.json: reads every model with physics in the packages of games and mods and in
source game folders, and lists each one with data the engine cannot use, with the cause.

GAMES.json: {"host": program, "sets": {name: {"paks": [folder...], "surfaces": manifest, "stock": name of the set that
holds the game's own packages}}, "sources": [folder with models/...]}. Packages are read only; what is read out of them goes to a
scratch folder and is deleted package by package.
"""

import collections
import hashlib
import json
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(ROOT / 'modules/RePort/porting')]
import rut_paths  # noqa: E402,F401
import rut_scratch  # noqa: E402
import model_physics_check as check  # noqa: E402
from model_break_pieces import piece_models  # noqa: E402

DEATH = b'ACT_DIERAGDOLL\0'


def rson_names(text, key):
    found = re.search(key + r':\s*\[(.*?)\]', text, re.S)
    return [line.strip().strip('",').replace('\\', '/') for line in found[1].splitlines() if line.strip()] if found else []


def package(host, path):
    """(models, rigs, names of sequences with the ragdoll activity, problem) of 1 package."""
    models, rigs, deaths = [], {}, []
    with rut_scratch.TemporaryDirectory('physics-census-') as scratch:
        for kind in ('mdl_', 'arig', 'aseq'):
            out = Path(scratch) / kind
            run = subprocess.run(
                [host, 'export', str(path), '--type', kind, '--all', '--no-auto-dependencies', '--threads', '2', '--out', str(out)],
                capture_output=True,
            )
            if not out.is_dir():
                text = (run.stdout + run.stderr).decode('utf-8', 'replace')
                if 'No matching' not in text and 'no assets' not in text.casefold() and 'nothing' not in text.casefold():
                    return models, rigs, deaths, f'{kind}: {text[-300:]}'
                continue
            for file in out.rglob('*'):
                name = file.relative_to(out).as_posix()
                if file.suffix == '.rseq':
                    if DEATH in file.read_bytes():
                        deaths.append(name.casefold())
                elif file.suffix == '.rson' and kind == 'arig':
                    rigs[name[:-5].casefold() + '.rrig'] = rson_names(file.read_text('utf-8', 'replace'), 'seqs')
                elif file.suffix == '.rmdl':
                    data = file.read_bytes()
                    phy, links = file.with_suffix('.phy'), file.with_suffix('.rson')
                    text = links.read_text('utf-8', 'replace') if links.is_file() else ''
                    row = {'name': name, 'rigs': rson_names(text, 'rigs'), 'seqs': rson_names(text, 'seqs')}
                    models.append(row | model(data, phy.read_bytes() if phy.is_file() else b''))
    return models, rigs, deaths, None


def model(data, phy):
    row = {'model': hashlib.sha256(data).hexdigest()[:16]}
    try:
        header = check.model_facts(data)
        row['checksum'] = header and header['checksum']
    except ValueError as error:
        row['checksum'] = None
    if phy:
        facts, found = check.problems(phy, data)
        row.update(physics=hashlib.sha256(phy).hexdigest()[:16], facts=facts, problems=found)
    return row


def source(folder, path):
    from resource_model.model import embedded_companions

    path = Path(path)
    data = path.read_bytes()
    try:
        phy = embedded_companions(data).get('physics', b'')
    except ValueError as error:
        phy = b''
    loose = path.with_suffix('.phy')
    if not phy and loose.is_file():
        phy = loose.read_bytes()
    return {'name': path.relative_to(folder).as_posix(), 'death': DEATH in data} | model(data, phy)


def sources(folder, paths):
    return [source(folder, path) for path in paths]


def main():
    from resource_model.concurrency import worker_pool
    from resource_model.surface_catalog import load_surface_catalog

    plan, started = json.loads(Path(sys.argv[1]).read_text('utf-8')), time.time()
    result = {'sets': {}, 'sources': {}}
    with worker_pool() as pool:
        jobs = {}
        for name, item in plan['sets'].items():
            paks = sorted(p for folder in item['paks'] for p in Path(folder).rglob('*.rpak'))
            jobs[name] = [(p, pool.submit(package, plan['host'], str(p))) for p in paks]
        roots = {}
        for folder in plan.get('sources', ()):
            files = sorted(str(p) for p in Path(folder).rglob('*.mdl'))
            roots[folder] = [pool.submit(sources, folder, files[i : i + 64]) for i in range(0, len(files), 64)]
        for name, rows in jobs.items():
            loaded = result['sets'][name] = {'packages': {}, 'failed': {}, 'rigs': {}, 'deaths': [], 'models': []}
            for path, job in rows:
                try:
                    models, rigs, deaths, problem = job.result()
                except Exception as error:  # 1 package that cannot be read does not end the census
                    models, rigs, deaths, problem = [], {}, [], repr(error)
                if problem:
                    loaded['failed'][str(path)] = problem
                for row in models:
                    row['package'] = str(path)
                loaded['models'] += models
                loaded['rigs'].update(rigs)
                loaded['deaths'] += deaths
                counts = collections.Counter(code for row in models for code, _ in row.get('problems', ()))
                loaded['packages'][str(path)] = {
                    'models': len(models), 'physics': sum('physics' in row for row in models), 'problems': counts}
            print(f"{name}: {len(rows)} packages, {len(loaded['models'])} models, {len(loaded['failed'])} not read, "
                  f'{time.time() - started:.0f} s', flush=True)
        for folder, parts in roots.items():
            result['sources'][folder] = rows = [row for part in parts for row in part.result()]
            print(f"{folder}: {len(rows)} models, {sum('physics' in r for r in rows)} with physics", flush=True)
    # What needs the whole set: surfaces of the game, sequences and break pieces that other packages hold, the source's physics.
    origins = {row['checksum']: row['name'] for rows in result['sources'].values() for row in rows if 'physics' in row}
    for name, item in plan['sets'].items():
        loaded = result['sets'][name]
        stock = result['sets'].get(item.get('stock') or name)
        surfaces = {key.casefold() for key in load_surface_catalog(item['surfaces'])['surfaces']}
        known = {row['name'].casefold() for part in (loaded, stock) for row in part['models']}
        deaths = set(loaded['deaths']) | set(stock['deaths'])
        rigs = stock['rigs'] | loaded['rigs']
        for row in loaded['models']:
            facts = row.get('facts')
            if not facts:
                if row.get('checksum') in origins and 'physics' not in row:
                    row['problems'] = [('lost', f"The source model {origins[row['checksum']]} has physics")]
                continue
            used = [s for s in row['seqs']] + [s for rig in row['rigs'] for s in rigs.get(rig.casefold(), ())]
            if facts['joints'] and not any(s.casefold() in deaths for s in used):
                row['problems'].append(('death', 'No sequence with the activity ACT_DIERAGDOLL'))
            for solid in facts['solids']:
                if solid['surface'] and solid['surface'].casefold() not in surfaces:
                    row['problems'].append(('surface', f"{solid['name']}: no surface {solid['surface']}"))
            for piece in dict.fromkeys(facts['pieces']):
                route = piece.casefold()
                route = route[7:] if route.startswith('models/') else route
                if not {route, 'mdl/' + route, piece.casefold(), re.sub(r'\.mdl$', '.rmdl', 'mdl/' + route)} & known:
                    row['problems'].append(('piece', f'The break piece {piece} is in no package'))
    Path(sys.argv[2]).write_text(json.dumps(result), 'utf-8')
    for name, loaded in result['sets'].items():
        with_physics = [r for r in loaded['models'] if 'physics' in r]
        print(f'\n{name}: {len(with_physics)} of {len(loaded["models"])} models have physics,',
              f"{sum(bool(r['facts'] and r['facts']['joints']) for r in with_physics)} with joints, forms",
              dict(collections.Counter(r['facts']['form'] if r['facts'] else 'unreadable' for r in with_physics)))
        for code, count in collections.Counter(c for r in loaded['models'] for c in {c for c, _ in r.get('problems', ())}).most_common():
            print(f'  {count:6} {check.CODES[code]}')
    for folder, rows in result['sources'].items():
        print(f'\n{folder}', dict(collections.Counter(c for r in rows for c in {c for c, _ in r.get('problems', ())})))
    print(f'{time.time() - started:.0f} s')


if __name__ == '__main__':
    main()

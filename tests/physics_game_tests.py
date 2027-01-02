"""Physics of every loose thing in a running game.

physics_game_tests.py build GAME MODS_FOLDER [--set NAME=FILTER]   writes the test mod for that game into MODS_FOLDER
physics_game_tests.py watch PID OUT.jsonl [--rate 20]              reads the rigid body worlds of a running game until it ends
physics_game_tests.py judge LOG OUT.jsonl ROWS.json RESULT.jsonl   verdict per row

The rows are data: loot, models, weapons with a projectile and NPC settings come from the files of the chosen game and its
mods; physics_game/rows.json only holds the surfaces, the actions and how far something may go.
"""

import argparse
import ctypes as C
import json
import math
import re
import statistics
import struct
import sys
import time
from ctypes import wintypes as W
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'foundation/scripts'))
import rut_paths  # noqa: E402,F401
from universal_mod_files import add_start_functions, mod_vdf, scripts_rson  # noqa: E402

HERE = Path(__file__).with_name('physics_game')
MOD_ID = 'rut.physics.range'
SETTING = re.compile(r'^\s*"?([A-Za-z_0-9.]+)"?\s+"([^"\n]*)"', re.M)
MODEL = re.compile(r'\$?"(?:models/|mdl/)[^"\n]+?\.r?mdl"', re.I)


def texts(folders, pattern):
    """(file, text) of every matching file; a later folder wins over an earlier one, as in the game."""
    found = {}
    for folder in folders:
        for path in sorted(folder.rglob(pattern)):
            found[path.name.casefold()] = path
    return [(path, path.read_text(encoding='utf-8', errors='replace')) for _, path in sorted(found.items())]


def sources(game, part):
    """The folders with this part of the scripts: the game's own first, then those of every mod that is there."""
    own = [game / 'platform/scripts' / part]
    mods = [p for mod in sorted((game / 'mods').iterdir()) if mod.is_dir()
            for p in (mod / 'scripts' / part, mod / 'overrides/scripts' / part)] if (game / 'mods').is_dir() else []
    return [p for p in own if p.is_dir()], [p for p in mods if p.is_dir()]


def things(game):
    """{kind: [(name, model, 'stock' or 'mod')]} from the files of the game and its mods."""
    out = {'prop': {}, 'projectile': {}, 'npc': {}}
    for origin, which in zip(('stock', 'mod'), range(2)):
        for path, text in texts(sources(game, 'weapons')[which], '*.txt'):
            keys = {}
            for key, value in SETTING.findall(text):
                keys.setdefault(key.casefold(), value)
            projectile = keys.get('projectilemodel')
            if projectile and ('grenade_fuse_time' in keys or any(k.startswith('grenade_bounce') for k in keys)):
                out['projectile'][path.stem] = (path.stem, '', origin)
            for key in ('projectilemodel', 'playermodel', 'worldmodel'):
                model = keys.get(key, '')
                if model.casefold().startswith('mdl/') and model.casefold().endswith('.rmdl'):
                    out['prop'].setdefault(model.casefold(), (model, model, origin))
        for path, _ in texts(sources(game, 'aisettings')[which], 'npc_*.*'):
            out['npc'][path.stem] = (path.stem, '', origin)
    for listing in sorted((game / 'mods').glob('*/models.json')):
        for name, model in json.loads(listing.read_text(encoding='utf-8')).items():
            out['prop'].setdefault(model.casefold(), (name, model, 'mod'))
    return {kind: sorted(rows.values(), key=lambda row: row[2] != 'stock') for kind, rows in out.items()}


def vector(value):
    return '< ' + ', '.join(str(float(v)) for v in value) + ' >'


def build(game, target, only):
    plan = json.loads((HERE / 'rows.json').read_text(encoding='utf-8'))
    found, rows = things(game), []
    for test in plan['tests']:
        surface = plan['surfaces'][test['surface']]
        listed = test.get('things') and [(t, t if test['kind'] == 'prop' else '', 'control') for t in test['things']]
        for name, model, origin in listed or found.get(test['kind'], []):
            if test.get('origin') and origin != test['origin']:
                continue
            if only and not re.search(only, name, re.I):
                continue
            rows.append({'kind': test['kind'], 'thing': name, 'model': model, 'origin': origin, 'act': test['act'],
                         'surface': test['surface'], **surface, 'throw': test.get('throw', [0, 0, 0]), 'height': test.get('height', 150)})
    mod = target / 'RutPhysicsRange'
    scripts = mod / 'scripts/vscripts'
    scripts.mkdir(parents=True)
    for source in HERE.glob('*.gnut'):
        (scripts / source.name).write_text(source.read_text(encoding='utf-8'), encoding='utf-8', newline='\n')
    lines = ['global function PhysRows_Get', 'struct { array<PhysRow> rows } file', '',
             'void function PhysRows_Add( string kind, string thing, asset model, string act, asset pad, vector padAngles, vector padMove, vector throwBy, float height )',
             '{', '\tPhysRow row', '\trow.kind = kind', '\trow.thing = thing', '\trow.model = model', '\trow.act = act', '\trow.pad = pad',
             '\trow.padAngles = padAngles', '\trow.padMove = padMove', '\trow.throwBy = throwBy', '\trow.height = height', '\tfile.rows.append( row )', '}', '']
    size = 100
    parts = [rows[i:i + size] for i in range(0, len(rows), size)]
    for number, part in enumerate(parts):
        lines += [f'void function PhysRows_Part{number}()', '{']
        lines += [f'\tPhysRows_Add( "{r["kind"]}", "{r["thing"]}", $"{r["model"]}", "{r["act"]}", $"{r.get("pad", "")}", {vector(r.get("angles", [0, 0, 0]))}, '
                  f'{vector(r.get("move", [0, 0, 0]))}, {vector(r["throw"])}, {float(r["height"])} )' for r in part]
        lines += ['}', '']
    lines += ['array<PhysRow> function PhysRows_Get()', '{', '\tif ( file.rows.len() == 0 )', '\t{']
    lines += [f'\t\tPhysRows_Part{number}()' for number in range(len(parts))] + ['\t}', '\treturn file.rows', '}']
    (scripts / 'sh_physics_rows.gnut').write_text('\n'.join(lines) + '\n', encoding='utf-8', newline='\n')
    (scripts / 'scripts.rson').write_text(scripts_rson([('SERVER || CLIENT', ['sh_physics_range.gnut', 'sh_physics_rows.gnut']),
                                                        ('SERVER', ['sv_physics_range.gnut']),
                                                        ('SERVER || CLIENT', ['sh_physics_start.gnut'])]), encoding='utf-8', newline='\n')
    (mod / 'mod.vdf').write_text(mod_vdf({'name': 'RUT physics range', 'id': MOD_ID, 'description': 'Test of everything physical',
                                          'version': '1.0', 'author': 'RUT'}), encoding='utf-8', newline='\n')
    add_start_functions(mod)
    (mod / 'rows.json').write_text(json.dumps(rows, indent=0), encoding='utf-8', newline='\n')
    counts = {}
    for index, row in enumerate(rows):
        key = f'{row["kind"]} {row["origin"]} {row["act"]} {row["surface"]}'
        counts.setdefault(key, [index, index])[1] = index
    for key, (first, last) in counts.items():
        print(f'{key}: rows {first}-{last}')
    return mod


class Game:
    """Reads the 2 rigid body worlds of a running game (The Book, O05 rigid body simulation; O20 entity list)."""

    def __init__(self, pid):
        layout = json.loads((HERE / 'layout.json').read_text(encoding='utf-8'))
        self.at = {k: int(v, 16) if isinstance(v, str) else v for k, v in layout.items()}
        self.k, self.nt = C.WinDLL('kernel32', use_last_error=True), C.WinDLL('ntdll')
        self.k.OpenProcess.restype = W.HANDLE
        self.k.ReadProcessMemory.argtypes = [W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.c_void_p]
        self.k.WaitForSingleObject.argtypes = [W.HANDLE, W.DWORD]
        self.nt.NtQueryInformationProcess.argtypes = [W.HANDLE, C.c_int, C.c_void_p, W.ULONG, C.c_void_p]
        self.handle = self.k.OpenProcess(0x0410 | 0x100000, False, pid)
        if not self.handle:
            raise OSError(C.get_last_error(), 'the game cannot be read')
        info, base = (C.c_uint64 * 6)(), C.c_uint64()
        self.nt.NtQueryInformationProcess(self.handle, 0, info, 48, None)
        self.k.ReadProcessMemory(self.handle, info[1] + 16, C.byref(base), 8, None)
        self.move = base.value - self.at['base']

    def alive(self):
        return self.k.WaitForSingleObject(self.handle, 0) != 0

    def read(self, at, size):
        data = C.create_string_buffer(size)
        return data.raw if at and self.k.ReadProcessMemory(self.handle, at, data, size, None) else None

    def value(self, at, form='<Q'):
        data = self.read(at, struct.calcsize(form))
        found = struct.unpack(form, data) if data else None
        return found[0] if found and len(found) == 1 else found

    def bodies(self, side):
        a = self.at
        world = self.value(self.value(a[side + 'Environment'] + self.move) or 0)
        if not world:
            return None
        body, limit, out = self.value(world + a['worldBodies']), self.value(world + a['worldCount'], '<i') or 0, []
        for _ in range(limit):
            raw = self.read(body, 0x370)
            if not raw:
                break
            f = lambda offset, form: struct.unpack_from(form, raw, a[offset])
            shape = f('bodyObject', '<Q')[0]
            thing = self.read(shape, 0xa0)
            owner = struct.unpack_from('<Q', thing, a['objectOwner'])[0] if thing else 0
            index = self.value(owner + a[side + 'EntityIndex'], '<h' if side == 'client' else '<h') if owner else None
            geoms, count = f('bodyGeoms', '<Q')[0], f('bodyGeomCount', '<i')[0]
            boxes = []
            for g in range(max(0, min(count, 256))):
                geom = self.value(geoms + 8 * g)
                box = self.value(geom + a['geomBox'], '<6f') if geom else None
                if box:
                    boxes.append(box)
            out.append({'b': hex(body), 'i': index, 'f': f('bodyFlags', '<I')[0], 'c': [round(v, 2) for v in f('bodyCentre', '<3f')],
                        'v': round(math.hypot(*f('bodyVelocity', '<3f')), 2), 'w': round(math.degrees(math.hypot(*f('bodySpin', '<3f'))), 1),
                        'm': round(f('bodyMass', '<f')[0], 3), 'sp': struct.unpack_from('<i', thing, a['objectSurface'])[0] if thing else None,
                        'n': thing[0x30:0x70].split(b'\0')[0].decode('latin1') if thing else '',
                        'box': [round(v, 2) for v in boxes[0]] if len(boxes) == 1 else
                        [round(fn(b[i] for b in boxes), 2) for i, fn in enumerate((min, max) * 3)] if boxes else None, 'g': count})
            body = struct.unpack_from('<Q', raw, a['bodyNext'])[0]
            if not body:
                break
        return out


def watch(pid, out, rate):
    game = Game(pid)
    with open(out, 'w', encoding='utf-8', newline='\n') as stream:
        while game.alive():
            began = time.time()
            for side in ('server', 'client'):
                bodies = game.bodies(side)
                if bodies:
                    stream.write(json.dumps({'t': round(began, 3), 's': side, 'bodies': bodies}) + '\n')
            stream.flush()
            time.sleep(max(0, 1 / rate - (time.time() - began)))


LINE = re.compile(r'^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+)\].*?\[phys\] (\w+);(.*)$')


def judge(log, samples, rows, out):
    """1 line per row: what the body did against what it should do. Returns the rows with their measured values."""
    rules, rows = json.loads((HERE / 'rows.json').read_text(encoding='utf-8'))['rules'], json.loads(Path(rows).read_text(encoding='utf-8'))
    runs = {}
    for line in Path(log).read_text(encoding='utf-8', errors='replace').splitlines():
        found = LINE.match(line)
        if not found:
            continue
        when = time.mktime(time.strptime(found[1][:19], '%Y-%m-%d %H:%M:%S')) + float('0.' + found[1][20:])
        what, values = found[2], found[3].strip().split(';')
        if what in ('born', 'none'):
            runs[int(values[0])] = {'what': what, 'at': when, 'born': values, 's': [], 'end': when + 60}
        elif what in ('s', 'hit', 'end') and int(values[0]) in runs:
            run = runs[int(values[0])]
            if what == 's':
                run['s'].append([when, *map(float, values[1:])])
            else:
                run[what] = when
                run['left'] = values[1]
    frames = []
    with open(samples, encoding='utf-8') as stream:
        for line in stream:
            try:
                frames.append(json.loads(line))
            except ValueError:
                pass
    results = []
    for number, run in sorted(runs.items()):
        row = {'row': number, **{k: rows[number][k] for k in ('kind', 'thing', 'origin', 'act', 'surface')}}
        results.append(row)
        if run['what'] == 'none':
            row['bad'] = [run['born'][1]]
            continue
        _, index, _, x, y, z, floor, kind, model = run['born'][:9]
        index, start, floor = int(index), (float(x), float(y), float(z)), float(floor)
        row['class'], row['gameModel'] = kind, model
        last = run['s'][-1] if run['s'] else None
        for side in ('server', 'client'):
            track, known, before = [], None, set()
            for frame in frames:
                if frame['s'] != side:
                    continue
                if frame['t'] < run['at'] - 0.05:
                    before = {b['b'] for b in frame['bodies']}
                    continue
                if frame['t'] > run['end']:
                    break
                near = [b for b in frame['bodies'] if (b['b'] == known if known else b['b'] not in before and math.dist(b['c'][:2], start[:2]) < rules['match'])]
                if near:
                    body = min(near, key=lambda b: (side != 'server' or b['i'] != index, math.dist(b['c'], start)))
                    known = body['b']
                    track.append((frame['t'], body))
            if not track:
                continue
            end = track[-1][1]
            low = end['box'][4] if end['box'] else None
            under = last[9] if last else floor
            row[side] = {'mass': end['m'], 'surface': end['sp'], 'asleep': bool(end['f'] & 4), 'speed': end['v'], 'spin': end['w'],
                         'gap': None if low is None else round(low - under, 2), 'moved': round(math.dist(end['c'][:2], start[:2]), 1),
                         'lowest': round(min(b['box'][4] if b['box'] else b['c'][2] for _, b in track) - floor, 2), 'solids': end['g'],
                         'top': round(max(b['v'] for _, b in track)), 'seconds': round(track[-1][0] - track[0][0], 2)}
        row['left'] = run.get('left')
        row['end'] = [round(v - w, 1) for v, w in zip(last[2:5], (*start[:2], floor))] if last else None
        body, bad = row.get('server') or row.get('client'), []
        if not body:
            bad.append('no body')
        else:
            if not body['asleep'] and (body['speed'] > rules['speed'] or body['spin'] > rules['spin']):
                bad.append(f"still moves {body['speed']} and turns {body['spin']}")
            if body['gap'] is not None and abs(body['gap']) > rules['gap']:
                bad.append(f"{body['gap']} from the surface")
            if body['surface'] is not None and body['surface'] <= 0:
                bad.append('no surface property')
        row['bad'] = bad
    groups = {}
    for row in results:
        if row.get('server') and row['origin'] != 'mod':
            groups.setdefault((row['kind'], row['act'], row['surface']), []).append(row['server']['moved'])
    for row in results:
        stock = groups.get((row['kind'], row['act'], row['surface']))
        if stock and row.get('server') and row['server']['moved'] > max(stock) + rules['gap']:
            row['bad'].append(f"{row['server']['moved']} far, stock at most {max(stock)}")
    Path(out).write_text('\n'.join(json.dumps(r) for r in results) + '\n', encoding='utf-8', newline='\n')
    counts = {}
    for row in results:
        key = (row['kind'], row['origin'], row['act'], row['surface'])
        counts.setdefault(key, [0, 0])[bool(row['bad'])] += 1
    for key, (good, bad) in counts.items():
        print(' '.join(key), 'good', good, 'bad', bad)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest='do', required=True)
    p = sub.add_parser('build'); p.add_argument('game', type=Path); p.add_argument('target', type=Path); p.add_argument('--only')
    p = sub.add_parser('watch'); p.add_argument('pid', type=int); p.add_argument('out'); p.add_argument('--rate', type=float, default=10)
    p = sub.add_parser('judge')
    for name in ('log', 'samples', 'rows', 'out'):
        p.add_argument(name)
    a = parser.parse_args()
    if a.do == 'build':
        print(build(a.game, a.target, a.only))
    elif a.do == 'judge':
        judge(a.log, a.samples, a.rows, a.out)
    else:
        watch(a.pid, a.out, a.rate)


if __name__ == '__main__':
    main()

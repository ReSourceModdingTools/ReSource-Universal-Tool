"""What a map holds and references, and the camera route over it. Reads files only."""

import json
import math
import re
import struct
from collections import defaultdict
from pathlib import Path

import rut_paths

FORMAT = json.loads(
    (rut_paths.ROOT / 'formats' / 'profiles' / 'formats' / 'rbsp47.json').read_text(encoding='utf-8-sig')
)


def _vec(text):
    parts = str(text).split()
    try:
        return tuple(float(p) for p in parts) if len(parts) == 3 else None
    except ValueError:
        return None


class Bsp:
    """Lumps of an rBSP, internal or in sidecar files."""

    def __init__(self, path):
        from tfc_container import ENTRY, HEADER, START, siblings

        self.path = Path(path).resolve(strict=True)
        with self.path.open('rb') as stream:
            header = stream.read(START)
        if len(header) < START or header[:4] != FORMAT['magic'].encode():
            raise ValueError('Not an rBSP map: ' + str(self.path))
        self._row = lambda index: ENTRY.unpack_from(header, HEADER.size + index * ENTRY.size)
        self._external = siblings(self.path)

    def lump(self, name):
        """(bytes, file offset of the data, external)."""
        index = FORMAT['lumps'][name]['id']
        if index in self._external:
            return self._external[index].read_bytes(), 0, True
        offset, length, _, fourcc = self._row(index)
        if fourcc:
            raise ValueError(f'Compressed {name} lump')
        with self.path.open('rb') as stream:
            stream.seek(offset)
            data = stream.read(length)
        if len(data) != length:
            raise ValueError(f'Truncated {name} lump')
        return data, offset, False

    def bounds(self):
        data, _, _ = self.lump('models')
        if len(data) < 24:
            raise ValueError('The map has no world model')
        row = struct.unpack_from('<6f', data)
        return row[:3], row[3:]

    def mesh_centers(self):
        data, _, _ = self.lump('mesh_bounds')
        stride = FORMAT['lumps']['mesh_bounds']['stride']
        return [struct.unpack_from('<3f', data, at) for at in range(0, len(data) - stride + 1, stride)]

    def static_props(self):
        """[(model, origin, authored fade distance)]"""
        data, base, external = self.lump('game_lump')
        spec = FORMAT['static_props']
        if len(data) < 4:
            return []
        wanted = int.from_bytes(spec['id'].encode(), 'big')
        for i in range(struct.unpack_from('<I', data)[0]):
            ident, _, version, offset, length = struct.unpack_from('<I2H2I', data, 4 + i * 16)
            if ident != wanted:
                continue
            if version not in spec['versions']:
                raise ValueError(f'Static prop version {version} is not supported')
            at = offset if external else offset - base
            blob = data[at : at + length]
            if at < 0 or len(blob) != length:
                raise ValueError('Static prop data lies outside its lump')
            return self._props(blob, spec)
        return []

    @staticmethod
    def _props(blob, spec):
        size, fields = spec['model_name_size'], spec['fields']
        count = struct.unpack_from('<I', blob)[0]
        names = [blob[4 + i * size : 4 + (i + 1) * size].split(b'\0')[0].decode('utf-8', 'replace') for i in range(count)]
        at = 4 + count * size
        rows = struct.unpack_from('<I', blob, at)[0]
        at += 12
        if at + rows * spec['stride'] > len(blob):
            raise ValueError('Truncated static prop rows')

        def get(row, name):
            return struct.unpack_from(fields[name]['format'], blob, row + fields[name]['offset'])

        out = []
        for row in range(at, at + rows * spec['stride'], spec['stride']):
            index = get(row, 'model_index')[0]
            if index >= count:
                raise ValueError(f'Static prop uses model {index} of {count}')
            out.append((names[index], get(row, 'origin'), get(row, 'fade_distance')[0]))
        return out


def _normal(name):
    return name.strip().replace('\\', '/').lower()


def _call_arguments(text, start):
    """Top-level arguments of a call whose '(' is just before start."""
    pairs, open_, argument, out, at = {')': '(', ']': '[', '}': '{', '>': '<'}, [], '', [], start
    while at < len(text):
        ch = text[at]
        if ch == '"':
            end = re.compile(r'"(?:\\.|[^"\\])*"').match(text, at)
            if not end:
                return []
            argument += end.group()
            at = end.end()
            continue
        if not open_ and ch in '),':
            out.append(argument.strip())
            argument = ''
            if ch == ')':
                return out
            at += 1
            continue
        # A "<" that follows a value compares; anywhere else it opens a vector.
        if ch in '([{' or ch == '<' and not re.search(r'[\w)\]"]\s*$', argument):
            open_.append(ch)
        elif ch in pairs and open_ and open_[-1] == pairs[ch]:
            open_.pop()
        argument += ch
        at += 1
    return []


def script_references(texts, rules):
    """Models, effects and sounds named by scripts: literals, and constants holding them.

    A model is an asset literal with a model file extension. Effects and sounds have no telling form, so they are taken
    from the arguments of the calls listed in the profile; arguments computed at run time are counted, not guessed.
    """
    clean = {
        name: re.sub(r'//[^\n]*|/\*.*?\*/|("(?:\\.|[^"\\\n])*")', lambda m: m.group(1) or ' ', text, flags=re.S)
        for name, text in texts.items()
    }
    constants = {}
    for text in clean.values():
        for name, value in re.findall(r'\bconst\b[^\n=;]*?\b(\w+)\s*=\s*(\$?"(?:\\.|[^"\\\n])*")', text):
            constants[name] = value
    out = {'model': defaultdict(set), 'effect': defaultdict(set), 'sound': defaultdict(set)}
    computed = []
    extensions = tuple(rules['model_extensions'])
    for source, text in clean.items():
        for value in re.findall(r'\$"([^"\n]+)"', text):
            if _normal(value).endswith(extensions):
                out['model'][_normal(value)].add(source)
        for kind in ('effect', 'sound'):
            calls = rules[kind + '_calls']
            if not calls:
                continue
            for match in re.finditer(r'(?<!function )\b(' + '|'.join(map(re.escape, calls)) + r')\s*\(', text):
                arguments = _call_arguments(text, match.end())
                index = calls[match.group(1)]
                if index >= len(arguments):
                    continue
                value = constants.get(arguments[index], arguments[index])
                literal = re.fullmatch(r'\$?"((?:\\.|[^"\\])*)"', value)
                if literal and literal.group(1):
                    out[kind][literal.group(1)].add(source)
                elif not literal:
                    computed.append({'source': source, 'call': match.group(1), 'argument': arguments[index]})
    return out, computed


def read_map(bsp_path, scripts, rules):
    """Everything the soak test needs to know about a map. scripts: {name: text} of the map's own mod."""
    from universal_map_audio_point import FIELD_ROLES
    from universal_reconnect import read_map_entities

    bsp = Bsp(bsp_path)
    fade_rule = FORMAT['static_prop_fade']
    models, effects, sounds, soundscapes = (defaultdict(list), *(defaultdict(set) for _ in range(3)))
    points = list(bsp.mesh_centers())
    fades = []

    def distance(authored):
        # Without an authored fade the model file decides; its smallest default keeps the visit close enough either way.
        value = authored if authored > 0 else fade_rule['defaultMin']
        # Props that never fade may store infinity.
        return min(max(value, fade_rule['floor']), fade_rule['noFadeDistance'])

    for model, origin, fade in bsp.static_props():
        models[_normal(model)].append((origin, distance(fade)))
        points.append(origin)
        fades.append(distance(fade))
    entities, _ = read_map_entities(bsp_path)
    for source, row in entities:
        origin = _vec(row.get('origin', ''))
        classname = row.get('classname')
        if origin:
            points.append(origin)
        for key, value in row.items():
            if key in rules['model_keys'] and _normal(value).endswith(tuple(rules['model_extensions'])):
                authored = next((float(row[k]) for k in rules['fade_keys'] if _number(row.get(k))), 0)
                if origin:
                    models[_normal(value)].append((origin, distance(authored)))
                    fades.append(distance(authored))
            elif key in rules['effect_keys'] and value:
                effects[value.strip('$"')].add(classname or source)
            else:
                role = FIELD_ROLES.get((classname, key)) or FIELD_ROLES.get((None, key))
                if role in ('event', 'soundscape') and value:
                    (sounds if role == 'event' else soundscapes)[value].add(classname or source)
    found, computed = script_references(scripts, rules)
    for name, sources in found['effect'].items():
        effects[name] |= sources
    for name, sources in found['sound'].items():
        sounds[name] |= sources
    return {
        'bounds': bsp.bounds(),
        'points': points,
        'fades': fades,
        'models': dict(models),
        'script_models': {k: v for k, v in found['model'].items() if k not in models},
        'effects': dict(effects),
        'sounds': dict(sounds),
        'soundscapes': dict(soundscapes),
        'computed': computed,
    }


def _number(text):
    try:
        return math.isfinite(float(text))
    except (TypeError, ValueError):
        return False


def cell_size(data, asked=0):
    """Route spacing: the median distance at which the map's own props vanish, never wider than the map."""
    low, high = data['bounds']
    widest = max(max(b - a for a, b in zip(low, high)), 1.0)
    if asked:
        return float(asked)
    ordered = sorted(data['fades'])
    return min(ordered[len(ordered) // 2], widest) if ordered else widest


def plan_route(data, asked_cell=0):
    """Stops through every occupied cell, then extra stops until every placed model comes within its fade distance."""
    size = cell_size(data, asked_cell)
    low, high = data['bounds']
    cells = defaultdict(list)
    for point in data['points']:
        # Content outside the world model (far sky pieces, helper entities) has no place to fly to.
        if all(a <= v <= b for a, v, b in zip(low, point, high)):
            cells[tuple(int((v - a) // size) for v, a in zip(point, low))].append(point)
    if not cells:
        cells[(0, 0, 0)] = [tuple((a + b) / 2 for a, b in zip(low, high))]

    def order(cell):
        x, y, z = cell
        y_key = y if x % 2 == 0 else -y
        return x, y_key, z if (x + y) % 2 == 0 else -z

    stops = []
    for cell in sorted(cells, key=order):
        points = cells[cell]
        mean = tuple(sum(axis) / len(points) for axis in zip(*points))
        stops.append(min(points, key=lambda p: math.dist(p, mean)))
    grid = defaultdict(list)
    for stop in stops:
        grid[tuple(int(v // size) for v in stop)].append(stop)
    extra = 0
    for instances in data['models'].values():
        if any(_near(grid, size, origin, fade) for origin, fade in instances):
            continue
        origin = instances[0][0]
        at = min(range(len(stops)), key=lambda i: math.dist(stops[i], origin))
        stops.insert(at + 1, origin)
        grid[tuple(int(v // size) for v in origin)].append(origin)
        extra += 1
    return {'cell_size': size, 'stops': stops, 'added_for_models': extra}


def _near(grid, size, origin, fade):
    reach = math.ceil(fade / size)
    if (2 * reach + 1) ** 3 >= len(grid):
        return any(math.dist(origin, s) <= fade for stops in grid.values() for s in stops)
    base = [int(v // size) for v in origin]
    span = range(-reach, reach + 1)
    return any(
        math.dist(origin, stop) <= fade
        for x in span
        for y in span
        for z in span
        for stop in grid.get((base[0] + x, base[1] + y, base[2] + z), ())
    )


def flight_seconds(stops, route, probe):
    travel = sum(math.dist(a, b) for a, b in zip(stops, stops[1:])) / route['fly_speed']
    return travel + len(stops) * max(route['turn_seconds'], probe['hold_seconds']) + probe['settle_seconds']

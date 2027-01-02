"""Real traces against every model of the given packages in a test game, compared with the collision the packages hold.

make PACKAGE... --mod FOLDER   writes the script of a test mod that precaches the models and has the function CollisionTrace(from, to)
read PACKAGE... --log FILE     compares what the game printed with what the collision of each model must answer

Each model is traced from 6 sides on a grid, once as a player would touch it (PLAYERSOLID) and once as a bullet (SHOT with
high detail: only such a trace uses the shot tree, and the solid one where a model has none).
"""

import argparse
import collections
import itertools
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'foundation/scripts')]
from resource_model.package_collision import Package  # noqa: E402

GRID = 5
BEYOND = 16.0
MASKS = {'player': 0x0201400B, 'shot': 0x46404033}
GAP = 1 / 32  # between the end of a trace and the surface, along its normal
TOLERANCE = 0.05  # the 2 digits of the printed lines and the floats far from the middle of the map
REST = 32  # of a bone: place, then turn as a quaternion, from its parent. A prop without an animation stands so
HITBOXES = 176  # of a model: count and place of its sets; bullets use the first
CONTENTS = 168  # of a bone
HULL = 108  # of a model: the 2 corners of its box


def trees(block):
    """The triangles of each tree with the contents of the node that holds them."""

    def get(layout, at):
        return struct.unpack_from('<' + layout, block, at)

    masks, _, _, count = get('4i', 0)
    for h in range(16, 16 + 32 * count, 32):
        (_, nodes, points, leaves), (*origin, scale) = get('4i', h), get('4f', h + 16)
        found = []

        def point(base, index, packed, origin, scale):
            if not packed:
                return get('3f', base + 12 * index)
            return tuple(o + q * 65536.0 * scale for o, q in zip(origin, get('3h', base + 6 * index)))

        def polygons(at, quad, packed, base, origin, scale, contents):
            word = get('I', at)[0]
            first, bits = (word >> 16) << 10, 10 if quad else 11
            for i in range(((word >> 12) & 15) + 1):
                shape = get('I', at + 4 + 4 * i)[0]
                first += shape & ((1 << bits) - 1)
                ids = first, first + 1 + (shape >> bits & 511), first + 1 + (shape >> (bits + 9) & 511)
                a, b, c = (point(base, n, packed, origin, scale) for n in ids)
                found.append((a, b, c, contents))
                if quad:
                    found.append((b, tuple(y + z - x for x, y, z in zip(a, b, c)), c, contents))
            return at + 4 * (((word >> 12) & 15) + 2)

        def walk(kind, index, contents):
            if kind == 0:
                words = get('4I', nodes + 64 * index + 48)
                contents = get('I', masks + 4 * (words[0] & 255))[0]
                for n, word in enumerate(words):
                    walk(words[2 + n // 2] >> 4 * (n % 2) & 15, word >> 8, contents)
                return
            at = leaves + 4 * index
            if kind == 3:
                data = at + 4 + 4 * get('I', at)[0]
                for i in range(get('I', at)[0]):
                    which, child, length = get('BBH', at + 4 + 4 * i)
                    walk(child, (data - leaves) // 4, get('I', masks + 4 * which)[0])
                    data += 4 * length
            elif 4 <= kind <= 7:
                polygons(at, kind >= 6, kind & 1, points, origin, scale, contents)
            elif kind == 8:
                corners, faces, batches, quads, *place, size = get('4B4f', at)
                data = at + 20 + ((6 * corners + 3 * faces + 3) & ~3)
                for i in range(batches + quads):
                    data = polygons(data, i >= batches, True, at + 20, place, size, contents)
            elif kind != 1:
                raise ValueError(f'Leaf kind {kind} is not known')

        walk(0, 0, 0)
        yield found


def rest(content):
    """For each bone what takes a point of it to the model, in the pose of a prop without an animation."""
    count, first = struct.unpack_from('<2i', content, 160)
    found = []
    for bone in range(first, first + 184 * count, 184):
        parent = struct.unpack_from('<i', content, bone + 4)[0]
        *place, x, y, z, w = struct.unpack_from('<7f', content, bone + REST)
        rows = (
            (1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)),
            (2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)),
            (2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)),
        )

        def turn(point, rows=rows, place=place, above=found[parent] if parent >= 0 else None):
            at = tuple(sum(a * b for a, b in zip(row, point)) + move for row, move in zip(rows, place))
            return above(at) if above else at

        found.append(turn)
    return found


def hitboxes(content):
    """The triangles of the hitboxes that a bullet tests, or None for a model without hitboxes."""

    def get(layout, at):
        return struct.unpack_from('<' + layout, content, at)

    sets, first = get('2i', HITBOXES)
    count, index = get('2i', first + 4) if sets else (0, 0)
    if not count:
        return None
    found, poses = [], rest(content)
    for at in range(first + index, first + index + 44 * count, 44):
        bone = get('i', 164)[0] + 184 * get('i', at)[0]
        if not get('I', bone + CONTENTS)[0] & MASKS['shot']:
            continue
        turn = poses[get('i', at)[0]]
        corners = [turn(p) for p in itertools.product(*zip(get('3f', at + 8), get('3f', at + 20)))]
        for a, b, c, d in ((0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)):
            found += [(corners[a], corners[b], corners[c]), (corners[a], corners[c], corners[d])]
    return found


def shapes(content, model):
    """{query: triangles that stop it} of the model in its rest pose. Bullets meet the hitboxes of a model that has them."""
    boxes = hitboxes(content)
    found = tree_shapes(content, model)
    return found if boxes is None else found | {'shot': boxes}


def tree_shapes(content, model):
    at = struct.unpack_from('<i', content, 532)[0]
    if not at:
        return {query: [] for query in MASKS}
    every = list(trees(content[at:]))
    count, first = struct.unpack_from('<2i', content, 160)
    joints = []
    for bone, turn in zip(range(first, first + 184 * count, 184), rest(content)):
        group = struct.unpack_from('<i', content, bone + 180)[0]
        if group >= 0:
            joints += [(*map(turn, t[:3]), t[3]) for t in every[group]]
    return {
        query: [t[:3] for t in (every[selected] if selected >= 0 else []) + joints if t[3] & MASKS[query]]
        for query, selected in (('player', model.solid), ('shot', model.shot if model.shot >= 0 else model.solid))
    }


def box(content, found):
    """What the rays must cover: the box of the model and of its collision."""
    hull = struct.unpack_from('<6f', content, HULL)
    points = [hull[:3], hull[3:], *(p for shape in found.values() for t in shape for p in t)]
    return tuple(tuple(round(f(p[axis] for p in points), 2) for axis in range(3)) for f in (min, max))


def expected(triangles, low, high):
    """{(axis, side, cell): [(distance, whether the ray meets the front of the triangle, gap before it)]}, the nearest first."""
    hits = collections.defaultdict(list)
    for axis in range(3):
        b, c = (axis + 1) % 3, (axis + 2) % 3
        us = [low[b] + (high[b] - low[b]) * (i + 0.37) / GRID for i in range(GRID)]
        vs = [low[c] + (high[c] - low[c]) * (j + 0.61) / GRID for j in range(GRID)]
        for p, q, r in triangles:
            side = (q[b] - p[b]) * (r[c] - p[c]) - (q[c] - p[c]) * (r[b] - p[b])
            if not side:
                continue
            bs, cs = (p[b], q[b], r[b]), (p[c], q[c], r[c])
            u1, u2 = [y - x for x, y in zip(p, q)], [y - x for x, y in zip(p, r)]
            normal = [u1[n - 2] * u2[n - 1] - u1[n - 1] * u2[n - 2] for n in range(3)]
            gap = GAP / max(abs(side) / sum(n * n for n in normal) ** 0.5, GAP)
            for i, u in enumerate(us):
                if not min(bs) <= u <= max(bs):
                    continue
                for j, v in enumerate(vs):
                    if not min(cs) <= v <= max(cs):
                        continue
                    s = ((u - p[b]) * (r[c] - p[c]) - (v - p[c]) * (r[b] - p[b])) / side
                    t = ((q[b] - p[b]) * (v - p[c]) - (q[c] - p[c]) * (u - p[b])) / side
                    if s < 0 or t < 0 or s + t > 1:
                        continue
                    at = p[axis] + s * (q[axis] - p[axis]) + t * (r[axis] - p[axis])
                    cell = i * GRID + j
                    hits[axis, 0, cell].append((at - low[axis] + BEYOND, side < 0, gap))
                    hits[axis, 1, cell].append((high[axis] + BEYOND - at, side > 0, gap))
    for row in hits.values():
        row.sort()
    return hits


def models(packages):
    seen = {}
    for path in packages:
        data = Path(path).read_bytes()
        for model in Package(data).models():
            if model.name not in seen:
                content = data[model.at : model.at + model.size]
                found = shapes(content, model)
                seen[model.name] = Path(path).stem, model, found, box(content, found)
    return seen


SCRIPT = """#if SERVER
global function CodeCallback_CollisionTest_ModInit
global function CollisionTrace

void function CodeCallback_CollisionTest_ModInit()
{
	foreach ( asset a in Models() )
		PrecacheModel( a )
	printt( "[collision] precached", Models().len() )
}

array<asset> function Models()
{
	array<asset> m
%s	return m
}

array<vector> function Boxes()
{
	array<vector> m
%s	return m
}

vector function At( int axis, float along, float b, float c )
{
	if ( axis == 0 )
		return < along, b, c >
	if ( axis == 1 )
		return < c, along, b >
	return < b, c, along >
}

float function Of( vector v, int axis )
{
	return axis == 0 ? v.x : axis == 1 ? v.y : v.z
}

void function CollisionTrace( int first, int last, vector place )
{
	thread CollisionTrace_Thread( first, last, place )
}

void function CollisionTrace_Thread( int first, int last, vector place )
{
	array<asset> all = Models()
	array<vector> boxes = Boxes()
	for ( int n = first; n < last && n < all.len(); n++ )
	{
		entity e = CreatePropDynamic( all[n], place, < 0, 0, 0 >, SOLID_VPHYSICS )
		WaitFrame()
		vector low = boxes[n * 2]
		vector high = boxes[n * 2 + 1]
		for ( int axis = 0; axis < 3; axis++ )
		{
			int b = ( axis + 1 ) %% 3
			int c = ( axis + 2 ) %% 3
			for ( int side = 0; side < 2; side++ )
			{
				float from = side == 0 ? Of( low, axis ) - %s : Of( high, axis ) + %s
				float to = side == 0 ? Of( high, axis ) + %s : Of( low, axis ) - %s
				for ( int k = 0; k < 2; k++ )
				{
					string r = ""
					for ( int i = 0; i < %d; i++ )
					{
						for ( int j = 0; j < %d; j++ )
						{
							float u = Of( low, b ) + ( Of( high, b ) - Of( low, b ) ) * ( i + 0.37 ) / %d
							float v = Of( low, c ) + ( Of( high, c ) - Of( low, c ) ) * ( j + 0.61 ) / %d
							vector start = place + At( axis, from, u, v )
							vector end = place + At( axis, to, u, v )
							TraceResults t = k == 0 ? TraceLine( start, end, [], TRACE_MASK_PLAYERSOLID, TRACE_COLLISION_GROUP_NONE ) : TraceLineHighDetail( start, end, [], TRACE_MASK_SHOT, TRACE_COLLISION_GROUP_NONE )
							r += ( t.hitEnt == e || e.GetBoneFollowers().contains( t.hitEnt ) ) ? format( " %%.2f", Distance( start, t.endPos ) ) : " -"
						}
					}
					printt( "[collision] ray", n, axis, side, k, r )
				}
			}
		}
		e.Destroy()
		WaitFrame()
	}
	printt( "[collision] done", first, last )
}
#endif
"""


def make(seen, mod):
    def vector(v):
        return '< ' + ', '.join(f'{x:.2f}' for x in v) + ' >'

    names = ''.join(f'\tm.append( $"{name}" )\n' for name in seen)
    boxes = ''.join(f'\tm.append( {vector(low)} )\n\tm.append( {vector(high)} )\n' for *_, (low, high) in seen.values())
    at = Path(mod) / 'scripts/vscripts/sv_collision_trace.gnut'
    at.parent.mkdir(parents=True, exist_ok=True)
    at.write_text(SCRIPT % (names, boxes, *[BEYOND] * 4, *[GRID] * 4), encoding='utf-8', newline='\n')
    print(len(seen), 'models')


def read(seen, log, show):
    lines = {}
    for line in Path(log).read_text(encoding='utf-8', errors='replace').splitlines():
        m = re.search(r'\[collision\] ray (\d+) (\d) (\d) (\d)\s+(.*?)\s*$', line)
        if m:
            lines[tuple(map(int, m.groups()[:4]))] = [None if x == '-' else float(x) for x in m[5].split()]
    total = {q: collections.Counter() for q in MASKS}
    for n, (name, (package, model, found, (low, high))) in enumerate(seen.items()):
        if (n, 2, 1, 1) not in lines:
            total['player']['model not measured'] += 1
            continue
        row = []
        for k, query in enumerate(MASKS):
            c, worst = collections.Counter(), 0.0
            answers = expected(found[query], low, high)
            for axis, side, cell in itertools.product(range(3), range(2), range(GRID**2)):
                at, hits = lines[n, axis, side, k][cell], answers.get((axis, side, cell), ())
                if at is None:
                    c['hole' if any(front for _, front, _ in hits) else 'through, back only' if hits else 'free'] += 1
                elif not hits:
                    c['invisible wall'] += 1
                else:
                    distance, _, gap = hits[0]
                    off = max(distance - gap - at, at - distance, 0)
                    worst = max(worst, off)
                    c['right' if off <= TOLERANCE else 'other place'] += 1
            total[query].update(c)
            row.append(f'{query}: {dict(c)} off {worst:.2f}')
        bad = any(x in ' '.join(row) for x in ('hole', 'invisible', 'other place'))
        if bad or show:
            print('BAD ' if bad else 'ok  ', package, name, f'joints {model.jointed}', *row, sep=' | ')
    for query, c in total.items():
        print(query, dict(c))


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('do', choices=('make', 'read'))
    p.add_argument('packages', nargs='+')
    p.add_argument('--mod')
    p.add_argument('--log')
    p.add_argument('--all', action='store_true')
    a = p.parse_args()
    found = models(a.packages)
    make(found, a.mod) if a.do == 'make' else read(found, a.log, a.all)

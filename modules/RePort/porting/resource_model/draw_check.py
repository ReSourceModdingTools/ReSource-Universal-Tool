"""Does a converted model draw? Read its vertices the way its materials' shaders do and pose them in its own clips.

A draw takes the vertex layout from the vertex shader, not from the model. When the model stores a field another way,
the shader reads other bytes and the model bursts into shards, with a correct skeleton and correct files.
"""

from functools import lru_cache
from pathlib import Path
import math
import struct

from .animations import _quaternion_from_euler, decode_rle_section, parse_rseq
from .binary import FormatError
from .rest_pose import read_rest_pose

UINT, FLOAT = 1, 3  # component types of a DXBC input signature
STUDIO_DELTA = 4


def shader_reads(report):
    """{semantic: component types} that the vertex programs of a shader set take from the first vertex stream."""
    reads = {}
    for stage in report['stages']:
        for row in stage['variants'] if stage['stage'] == 'vertex' else ():
            for field in (row.get('abi') or {'inputs': ()})['inputs']:
                name = field['semantic'].upper()
                if field['index'] == 0 and field['used_mask'] and name in ('POSITION', 'NORMAL'):
                    reads.setdefault(name, set()).add(field['component_type'])
    return reads


class Model:
    """The parts of a Season 3 .rmdl and its .vg that a draw uses."""

    def __init__(self, rmdl, vg):
        self.rmdl, self.vg = rmdl, vg
        get = struct.unpack_from
        bones, at = get('<2i', rmdl, 0xA0)
        self.names, self.parents, self.inverse = [], [], []
        for bone in range(at, at + bones * 0xB8, 0xB8):
            name = bone + get('<i', rmdl, bone)[0]
            self.names.append(bytes(rmdl[name : rmdl.index(b'\0', name)]).lower())
            self.parents.append(get('<i', rmdl, bone + 4)[0])
            self.inverse.append(get('<12f', rmdl, bone + 84))
        count, at = get('<2i', rmdl, 0xD0)
        textures = [get('<Q', rmdl, at + 12 * i + 4)[0] for i in range(count)]
        width, families, at = get('<3i', rmdl, 0xE0)
        slots = [{textures[get('<h', rmdl, at + 2 * (f * width + m))[0]] for f in range(families)} for m in range(width)]
        self.materials = []
        count, parts = get('<2i', rmdl, 0xEC)
        for part in range(parts, parts + 16 * count, 16):
            _, models, _, first = get('<4i', rmdl, part)
            for model in range(part + first, part + first + 0x88 * models, 0x88):
                meshes, at = get('<2i', rmdl, model + 76)
                self.materials += [slots[get('<i', rmdl, model + at + 92 * i)[0]] for i in range(meshes)]
        self.tables = get('<18Q', vg, 16)

    def meshes(self):
        """(number, fields, material GUIDs) of each mesh with vertices, in all detail levels."""
        at, count = self.tables[2:4]
        for i in range(count):
            fields = struct.unpack_from('<Q16i', self.vg, at + 72 * i)
            if fields[3]:
                yield i, fields, self.materials[i % len(self.materials)]

    def positions(self, fields, kind):
        at, stride, count = self.tables[6] + fields[1], fields[2], fields[3]
        if kind == FLOAT:
            return [struct.unpack_from('<3f', self.vg, at + stride * i) for i in range(count)]
        packed = (struct.unpack_from('<Q', self.vg, at + stride * i)[0] for i in range(count))
        return [((q & 0x1FFFFF) / 1024 - 1024, (q >> 21 & 0x1FFFFF) / 1024 - 1024, (q >> 42) / 1024 - 2048) for q in packed]

    def weights(self, fields):
        """[(bone, weight), ...] of each vertex, as the skinning of the engine reads them."""
        flags, offset, stride, count, _, extra = fields[:6]
        if not flags & 0x5000:
            return [((0, 1.0),)] * count
        at, extra = self.tables[6] + offset + (8 if flags & 3 == 2 else 12), self.tables[8] + extra
        palette = self.vg[self.tables[0] : self.tables[0] + self.tables[1]] or range(len(self.names))
        rows = []
        for i in range(count):
            first, entry, b0, b1, b2, last = struct.unpack_from('<2H4B', self.vg, at + stride * i)
            row = [(palette[b0], first / 32767)]
            if last > 1 and not self.tables[9]:
                # An older port: its shaders read a second weight in place of the entry, and 3 bones.
                row += [(palette[b1], entry / 32767), (palette[b2], 1 - (first + entry) / 32767)]
                rows.append(tuple(row))
                continue
            for k in range(last - 1):
                weight, bone = struct.unpack_from('<hH', self.vg, extra + 4 * (entry + k))
                row.append((palette[bone], weight / 32767))
            if last:
                row.append((palette[b1], 1 - sum(w for _, w in row)))
            rows.append(tuple(row))
        return rows


def stored(fields):
    """How a mesh stores what shader_reads() names."""
    return {'POSITION': UINT if fields[0] & 3 == 2 else FLOAT, 'NORMAL': FLOAT if fields[0] & 0xF00 == 0x900 else UINT}


def _matrix(quaternion, position, scale):
    x, y, z, w = quaternion
    a, b, c = scale
    return (
        (1 - 2 * (y * y + z * z)) * a, 2 * (x * y - z * w) * b, 2 * (x * z + y * w) * c, position[0],
        2 * (x * y + z * w) * a, (1 - 2 * (x * x + z * z)) * b, 2 * (y * z - x * w) * c, position[1],
        2 * (x * z - y * w) * a, 2 * (y * z + x * w) * b, (1 - 2 * (x * x + y * y)) * c, position[2],
    )  # fmt: skip


def _multiply(a, b):
    return tuple(
        sum(a[4 * r + k] * b[4 * k + c] for k in range(3)) + (a[4 * r + 3] if c == 3 else 0) for r in range(3) for c in range(4)
    )


def _apply(m, p):
    return tuple(m[4 * r] * p[0] + m[4 * r + 1] * p[1] + m[4 * r + 2] * p[2] + m[4 * r + 3] for r in range(3))


def _distance(a, b):
    return math.sqrt((a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2 + (a[2] - b[2]) ** 2)


def _file(path):
    return Path(path).read_bytes()


@lru_cache(maxsize=None)
def rig_pose(rig, sequences):
    """{bone name: (position, quaternion, scale)} late in the first moving clip of a rig that is a whole pose, or None."""
    data = _file(rig)
    count, at = struct.unpack_from('<2i', data, 0xA0)
    names = []
    for bone in range(at, at + count * 0xB8, 0xB8):
        name = bone + struct.unpack_from('<i', data, bone)[0]
        names.append(bytes(data[name : data.index(b'\0', name)]).lower())
    rest = read_rest_pose(data, count)
    for path in sequences:
        if not Path(path).is_file():
            continue  # a clip that another package brings
        for clip in parse_rseq(_file(path), count).animations:
            if clip.flags & STUDIO_DELTA or clip.frames < 2 or not clip.sections:
                continue
            frames = min(clip.frames, clip.section_frames + 1) if clip.section_frames else clip.frames
            moved = decode_rle_section(clip.sections[0], 0, count, frames, rest_pose=rest)
            pose = {}
            for i, (name, bone) in enumerate(zip(names, rest)):
                part = moved.get(i, {})
                offset = part.get('position', [(0.0, 0.0, 0.0)])[-1]
                scale = part.get('scale', [(0.0, 0.0, 0.0)])[-1]
                turned = _quaternion_from_euler(part['rotation'][-1]) if 'rotation' in part else bone['quaternion']
                pose[name] = (
                    tuple(a + b for a, b in zip(bone['position'], offset)), turned,
                    tuple(a + b for a, b in zip(bone['scale'], scale)),
                )  # fmt: skip
            return str(path), pose
    return None


def skinning(model, pose):
    """The matrix that takes each bone's vertices from the bind pose into a pose. A bone the clip lacks rests."""
    rest = read_rest_pose(model.rmdl, len(model.names))
    world, result = [], []
    for name, parent, bone, inverse in zip(model.names, model.parents, rest, model.inverse):
        position, quaternion, scale = pose.get(name) or (bone['position'], bone['quaternion'], bone['scale'])
        matrix = _matrix(quaternion, position, scale)
        world.append(_multiply(world[parent], matrix) if parent >= 0 else matrix)
        result.append(_multiply(world[-1], inverse))
    return result


def torn_edges(model, matrices, reads):
    """(torn edges, edges, longest torn edge) of the posed triangles as the shaders read them.

    Skinning blends whole-body moves of the bones. So an edge can grow by no more than the difference in weights between
    its 2 ends times how far the bones that hold them moved apart. A longer one was read or weighted wrong.
    """
    torn = total = 0
    worst = 0.0
    indices = model.tables[4]
    growth = [max(math.sqrt(sum(m[4 * r + c] ** 2 for r in range(3))) for c in range(3)) for m in matrices]
    for _, fields, guids in model.meshes():
        true = model.positions(fields, stored(fields)['POSITION'])
        weights = model.weights(fields)
        shapes = [model.positions(fields, kind) for kind in {k for g in guids for k in reads.get(g, {}).get('POSITION', ())}]
        first, count = fields[7], fields[8]
        index = struct.unpack_from('<%dH' % count, model.vg, indices + 2 * first)
        edges = {(min(a, b), max(a, b)) for i in range(0, count, 3) for a, b in
                 ((index[i], index[i + 1]), (index[i + 1], index[i + 2]), (index[i + 2], index[i]))}  # fmt: skip
        for shape in shapes:
            posed = []
            for point, row in zip(shape, weights):
                parts = [(_apply(matrices[b], point), w) for b, w in row]
                posed.append(tuple(sum(p[k] * w for p, w in parts) for k in range(3)))
            for a, b in edges:
                own, other = dict(weights[a]), dict(weights[b])
                bones = own.keys() | other.keys()
                bound = max(growth[i] for i in bones) * _distance(true[a], true[b])
                if len(bones) > 1:
                    places = [_apply(matrices[i], true[b]) for i in bones]
                    apart = max(_distance(p, q) for p in places for q in places)
                    bound += apart * sum(abs(own.get(i, 0) - other.get(i, 0)) for i in bones) / 2
                length = _distance(posed[a], posed[b])
                total += 1
                # A packed position is a 1024th of a unit exact, a weight a 32767th.
                if not length <= bound * 1.001 + 0.01:
                    torn += 1
                    worst = max(worst, length if math.isfinite(length) else math.inf)
    return torn, total, worst


def check_model(rmdl, vg, reads, rigs=()):
    """Raise FormatError when a converted model cannot draw as it is, else return what was checked.

    reads: {material GUID: shader_reads() of its shader sets}. rigs: [(rig file, its sequence files)].
    """
    model = Model(_file(rmdl), _file(vg))
    kinds = {UINT: 'packed', FLOAT: 'float'}
    problems, wrong = [], {}
    for _, fields, guids in model.meshes():
        has = stored(fields)
        for guid in guids:
            for name, wanted in reads.get(guid, {}).items():
                for kind in wanted - {has[name]}:
                    wrong.setdefault((name, has[name], kind), set()).add(guid)
    for (name, has, kind), guids in wrong.items():
        problems.append(
            f'{name} is stored as {kinds[has]} and read as {kinds.get(kind, kind)} by the shaders of {len(guids)} materials '
            f'(0x{min(guids):016x}, ...)'
        )
    result = dict(meshes=sum(1 for _ in model.meshes()), clip=None, edges=0)
    poses = [found for found in (rig_pose(rig, tuple(sequences)) for rig, sequences in rigs) if found]
    if poses and any('POSITION' in fields for fields in reads.values()):
        rest = skinning(model, {})

        def travel(found):
            return sum(_distance(a[3::4], b[3::4]) for a, b in zip(skinning(model, found[1]), rest))

        clip, pose = max(poses, key=travel)
        torn, edges, worst = torn_edges(model, skinning(model, pose), reads)
        result.update(clip=clip, edges=edges)
        if torn:
            problems.append(f'{torn} of {edges} edges are torn in {Path(clip).stem}, the longest is {worst:.0f} units')
    if problems:
        raise FormatError(f'{Path(rmdl).name} would not draw as it is: {"; ".join(problems)}')
    return result


def material_guids(rmdl):
    data = _file(rmdl)
    count, at = struct.unpack_from('<2i', data, 0xD0)
    return {struct.unpack_from('<Q', data, at + 12 * i + 4)[0] for i in range(count)}


def problem(job):
    """What is wrong with a model, or None. job: the arguments of check_model."""
    try:
        check_model(*job)
    except FormatError as error:
        return str(error)

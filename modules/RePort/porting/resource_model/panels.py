"""Source53 panel surfaces to S3 panels, with geometric UV coverage masks."""

from dataclasses import dataclass
import math
import struct
from .geometry import GeometryError, unpack, span


@dataclass
class Panel:
    name_hash: int
    name: str
    parents: tuple
    vertices: tuple
    faces: tuple
    bounds: tuple
    counterclockwise: tuple


def coverage_mask(bounds):
    """Compute which cells of the native 4x4 UV grid overlap the face polygon."""
    if len(bounds) != 8 or not all(math.isfinite(x) for x in bounds):
        raise GeometryError('Panel UV bounds are not eight finite floats')
    polygon = list(zip(bounds[:4], bounds[4:]))
    mask = 0
    # Clip independently against each cell. Area removes boundary-only contacts
    # while preserving faces on either side of an exact quarter-grid boundary.
    for row in range(4):
        for column in range(4):
            clipped = polygon[:]
            for axis, bound, lower in (
                (0, column / 4, True),
                (0, (column + 1) / 4, False),
                (1, row / 4, True),
                (1, (row + 1) / 4, False),
            ):
                if not clipped:
                    break
                result = []
                previous = clipped[-1]
                previous_inside = previous[axis] >= bound if lower else previous[axis] <= bound
                for current in clipped:
                    inside = current[axis] >= bound if lower else current[axis] <= bound
                    if inside != previous_inside:
                        denominator = current[axis] - previous[axis]
                        t = (bound - previous[axis]) / denominator
                        result.append(tuple(previous[i] + t * (current[i] - previous[i]) for i in range(2)))
                    if inside:
                        result.append(current)
                    previous, previous_inside = current, inside
                clipped = result
            area = (
                abs(sum(a[0] * b[1] - a[1] * b[0] for a, b in zip(clipped, clipped[1:] + clipped[:1])))
                if clipped
                else 0
            )
            if area > 0:
                mask |= 1 << (row * 4 + column)
    return mask


# {version of a model file: (where its header has the count and the place of the panels, where a panel has its name)}
TABLE = {53: (296, 32), 54: (300, 28)}


def panel_names(data):
    """The panels of a model file of either game. A panel is a surface that shows a RUI, and the engine finds it by its name."""
    if (version := unpack(data, 'i', 4)[0]) < min(TABLE):  # older than RUI
        return set()
    header, text = TABLE[version]
    count, offset = unpack(data, '2i', header)
    starts = [at + unpack(data, 'i', at + 4)[0] + text for at in span(data, offset, count, 8)]
    return {data[at : data.index(b'\0', at)].decode('utf-8', 'surrogateescape') for at in starts}


def parse_panels53(data, bone_count):
    count, offset = unpack(data, '2i', TABLE[53][0])
    panels = []
    for hp in span(data, offset, count, 8):
        hashed, relative = unpack(data, 'Ii', hp)
        mp = hp + relative
        np, nv, nf, po, vo, io, bo, wind = unpack(data, '7iI', mp)
        if not 1 <= np <= 2 or not 1 <= nv <= 256 or not 1 <= nf <= 64:
            raise GeometryError('Panel parent/vertex/face counts exceed admitted source53 profile')
        if nf < 32 and wind >> nf:
            raise GeometryError('Panel winding mask references absent faces')
        end = data.find(b'\0', mp + 32)
        if end < 0:
            raise GeometryError('Panel name is unterminated')
        name = data[mp + 32 : end].decode('utf-8', 'surrogateescape')
        parents = tuple(unpack(data, 'h', p)[0] for p in span(data, mp + po, np, 2))
        if any(not 0 <= b < bone_count for b in parents):
            raise GeometryError('Panel parent bone outside model skeleton')
        vertices = tuple(unpack(data, 'i3f', p) for p in span(data, mp + vo, nv, 16))
        if any(not 0 <= v[0] < np or not all(math.isfinite(x) for x in v[1:]) for v in vertices):
            raise GeometryError('Panel vertex has invalid local parent or position')
        faces = tuple(unpack(data, '3h', p) for p in span(data, mp + io, nf, 6))
        if any(not 0 <= v < nv for face in faces for v in face):
            raise GeometryError('Panel face references absent vertex')
        bounds = tuple(unpack(data, '8f', p) for p in span(data, mp + bo, nf, 32))
        if any(not math.isfinite(x) for face in bounds for x in face):
            raise GeometryError('Panel contains nonfinite UV bounds')
        panels.append(
            Panel(
                hashed,
                name,
                parents,
                vertices,
                faces,
                bounds,
                tuple(bool(wind & (1 << i)) if i < 32 else False for i in range(nf)),
            )
        )
    return panels


def append_panels54(out, panels):
    if not panels:
        return
    out.extend(bytes(-len(out) % 4))
    headers = len(out)
    out.extend(bytes(8 * len(panels)))
    struct.pack_into('<2i', out, TABLE[54][0], len(panels), headers)
    for index, panel in enumerate(panels):
        out.extend(bytes(-len(out) % 16))
        start = len(out)
        out.extend(bytes(28))
        out.extend(panel.name.encode('utf-8', 'surrogateescape') + b'\0')
        out.extend(bytes(-len(out) % 2))
        po = len(out) - start
        out.extend(struct.pack('<' + 'h' * len(panel.parents), *panel.parents))
        # S3 partitions clockwise faces before counterclockwise faces.
        order = sorted(range(len(panel.faces)), key=lambda i: panel.counterclockwise[i])
        clockwise = sum(not ccw for ccw in panel.counterclockwise)
        io = len(out) - start
        for i in order:
            out.extend(struct.pack('<3h', *panel.faces[i]))
        bf = len(out) - start
        for i in order:
            out.extend(struct.pack('<H', coverage_mask(panel.bounds[i])))
        out.extend(bytes(-len(out) % 16))
        vo = len(out) - start
        for vertex in panel.vertices:
            out.extend(struct.pack('<i3f', *vertex))
        bo = len(out) - start
        for i in order:
            out.extend(struct.pack('<8f', *panel.bounds[i]))
        struct.pack_into(
            '<4H5i',
            out,
            start,
            len(panel.parents),
            len(panel.vertices),
            len(panel.faces),
            clockwise,
            po,
            vo,
            bf,
            io,
            bo,
        )
        struct.pack_into('<Ii', out, headers + index * 8, panel.name_hash, start - (headers + index * 8))
    out.extend(bytes(-len(out) % 4))
    struct.pack_into('<i', out, 80, len(out))

"""Original typed, lazy physical world scene recovered from neutral source IR.

This module intentionally does not generate a collider from visual triangles.
It supplies exact source geometry/categories to a separately verified target
contact policy and the existing original native encoders.
"""

from dataclasses import dataclass
import hashlib
import math
from pathlib import Path
import struct
from types import MappingProxyType

from map_collision_contents_policy import translate_tf2_contents_to_s3


@dataclass(frozen=True)
class SourceSurface:
    index: int
    material_name: str
    raw_texture_flags: int


@dataclass(frozen=True)
class ShapeBinding:
    kind: int
    source_index: int
    contents_index: int
    source_contents: int
    mapped_contents: int | None
    source_geosets: tuple


@dataclass(frozen=True)
class BrushPlane:
    normal: tuple
    distance: float
    source_material: int
    raw_side_property: int
    source_plane: int | None


@dataclass(frozen=True)
class PhysicalTriangle:
    source_header: int
    source_triangle: int
    indices: tuple
    positions: tuple
    source_material: int
    raw_contact_flags: int
    raw_bevel_start: int


@dataclass(frozen=True)
class SourceCollisionScene:
    source_sha256: str
    surfaces: tuple
    bindings: tuple
    tables: object
    unresolved: tuple
    inline_bindings: tuple = ()

    def brush_planes(self, index):
        data = self.tables
        if type(index) is not int or not 0 <= index < len(data[0x5C]) // 32:
            raise ValueError('Source brush identity is outside physical table')
        row = struct.unpack_from('<3fBBH3fI', data[0x5C], index * 32)
        origin, extent = row[:3], row[6:9]
        count, source_index, offset = row[4], row[5], row[9]
        grid_base = struct.unpack_from('<i', data[0x55], 24)[0]
        first_property = source_index * 6 + offset
        result = []
        for side in range(count + 6):
            plane = None
            if side < 6:
                axis, sign = side // 2, (-1 if side % 2 == 0 else 1)
                normal = [0.0, 0.0, 0.0]
                normal[axis] = float(sign)
                distance = extent[axis] + sign * origin[axis]
            else:
                local = offset + side - 6
                plane = grid_base + local - struct.unpack_from('<H', data[0x5D], local * 2)[0]
                values = struct.unpack_from('<4f', data[1], plane * 16)
                normal, distance = values[:3], values[3]
            word = struct.unpack_from('<H', data[0x5E], (first_property + side) * 2)[0]
            result.append(BrushPlane(tuple(normal), distance, word & 0x3FFF, word, plane))
        return tuple(result)

    def tricoll_triangles(self, index):
        data = self.tables
        if type(index) is not int or not 0 <= index < len(data[0x45]) // 44:
            raise ValueError('Source tricoll identity is outside physical table')
        row = struct.unpack_from('<6H4I4f', data[0x45], index * 44)
        material, count, first_vertex, first_triangle = row[2], row[4], row[6], row[7]
        for local in range(count):
            source = first_triangle + local
            word = struct.unpack_from('<I', data[0x42], source * 4)[0]
            a = word & 1023
            indices = (
                first_vertex + a,
                first_vertex + a + ((word >> 10) & 127),
                first_vertex + a + ((word >> 17) & 127),
            )
            positions = tuple(struct.unpack_from('<3f', data[3], vertex * 12) for vertex in indices)
            yield PhysicalTriangle(
                index,
                source,
                indices,
                positions,
                material,
                word >> 24,
                struct.unpack_from('<H', data[0x60], source * 2)[0],
            )

    def summary(self):
        counts = {kind: sum(binding.kind == kind for binding in self.bindings) for kind in (0, 2, 3)}
        triangles = sum(
            struct.unpack_from('<H', self.tables[0x45], b.source_index * 44 + 8)[0]
            for b in self.bindings
            if b.kind == 2
        )
        return dict(
            schema='resource-physical-world-scene-v1',
            source_sha256=self.source_sha256,
            source_profile='tf2-bsp37-native-cm',
            source_shape_bindings=len(self.bindings),
            convex_brush_bindings=counts[0],
            tricoll_bindings=counts[2],
            colliding_prop_bindings=counts[3],
            physical_triangles=triangles,
            source_materials=len(self.surfaces),
            engine_ready=False,
            target_contact_policy=None,
            unresolved=list(self.unresolved),
        )


def build_source_scene(source_sha256, tables):
    from map_native_bsp_collision import STRIDES, recover_brush_planes, recover_tricoll_triangles

    if (
        not isinstance(source_sha256, str)
        or len(source_sha256) != 64
        or any(c not in '0123456789abcdef' for c in source_sha256)
    ):
        raise ValueError('Physical scene requires a pinned source SHA-256 identity')
    if set(tables) != set(STRIDES) or any(type(value) is not bytes for value in tables.values()):
        raise ValueError('Physical scene requires the exact immutable neutral collision tables')
    if sum(len(value) for value in tables.values()) > 0x7FFFFFFF or any(
        len(value) % STRIDES[i] for i, value in tables.items()
    ):
        raise ValueError('Physical scene table stride/aggregate budget exceeded')
    if len(tables[0x55]) != 28:
        raise ValueError('Physical scene requires one exact source grid record')
    for number, stride in ((1, 16), (3, 12)):
        for row in struct.iter_unpack('<' + 'f' * (stride // 4), tables[number]):
            if not all(math.isfinite(value) for value in row):
                raise ValueError('Physical scene has nonfinite source geometry')
    # Native geometry readers validate all extents once; public access then
    # decodes one shape lazily rather than expanding every triangle into tuples.
    brushes = recover_brush_planes(tables, 1)
    if brushes['source_material_out_of_table']:
        raise ValueError('Physical brush references an absent source surface')
    recover_tricoll_triangles(tables, 1)
    surfaces = []
    strings = tables[43]
    for index in range(len(tables[2]) // 36):
        string_index = struct.unpack_from('<I', tables[2], index * 36 + 12)[0]
        if string_index >= len(tables[44]) // 4:
            raise ValueError('Physical surface material string identity exceeds table')
        at = struct.unpack_from('<I', tables[44], string_index * 4)[0]
        if at >= len(strings):
            raise ValueError('Physical surface material offset exceeds source strings')
        end = strings.find(b'\0', at, min(len(strings), at + 4097))
        if end < 0:
            raise ValueError('Physical surface material name is unterminated or excessive')
        name = strings[at:end].decode('utf8')
        if not name or any(ord(c) < 32 for c in name):
            raise ValueError('Invalid physical surface material identity')
        surfaces.append(SourceSurface(index, name, struct.unpack_from('<I', tables[2], index * 36 + 32)[0]))
    models = len(tables[14]) // 32
    if not models:
        raise ValueError('Physical scene requires a source world model')
    grid = struct.unpack('<f6i', tables[0x55])
    cells = list(struct.iter_unpack('<2H', tables[0x56]))
    world_cells = grid[3] * grid[4]
    geos = list(struct.iter_unpack('<2HI', tables[0x57]))
    if min(grid[3:5]) < 0 or world_cells > len(cells):
        raise ValueError('Invalid collision grid dimensions')
    # The grid is followed by one cell per model, including model zero.
    # World geosets include its overflow cell. Empty inline cells can share
    # an offset. Never attach unreferenced trigger brush records to the world.
    if models > 1 and world_cells + models > len(cells):
        raise ValueError('Missing inline model collision cells')
    inline = cells[world_cells + 1 : world_cells + models]
    limit = inline[0][0] if inline else len(geos)
    if limit > len(geos) or any(first + count > len(geos) or (count and first < limit) for first, count in inline):
        raise ValueError('Invalid inline model geoset range')
    contents = tuple(v[0] for v in struct.iter_unpack('<I', tables[0x5B]))
    unmapped = set()

    def model_bindings(start, end):
        owners = {}
        for geo, (_, count, raw) in enumerate(geos[start:end], start):
            first = (raw >> 8) & 0x1FFFFF
            if count != 1 and (first > len(tables[0x59]) // 4 or count > len(tables[0x59]) // 4 - first):
                raise ValueError('Physical scene primitive interval exceeds table')
            words = (
                (raw,)
                if count == 1
                else (struct.unpack_from('<I', tables[0x59], (first + i) * 4)[0] for i in range(count))
            )
            for word in words:
                kind, index, content = word >> 29, (word >> 8) & 0x1FFFFF, word & 255
                if kind not in (0, 2, 3) or content >= len(contents):
                    raise ValueError('Unsupported native physical shape or contents identity')
                if kind == 0 and index >= len(tables[0x5C]) // 32:
                    raise ValueError('Source brush binding exceeds table')
                if kind == 2 and index >= len(tables[0x45]) // 44:
                    raise ValueError('Source tricoll binding exceeds table')
                if kind == 2 and struct.unpack_from('<H', tables[0x45], index * 44 + 4)[0] >= len(surfaces):
                    raise ValueError('Source tricoll material binding exceeds surface table')
                owners.setdefault((kind, index, content), []).append(geo)
        bindings = []
        for (kind, index, content), geosets in sorted(owners.items()):
            mask = contents[content]
            try:
                mapped = translate_tf2_contents_to_s3(mask)['target_mask']
            except ValueError:
                mapped = None
                unmapped.add(mask)
            bindings.append(ShapeBinding(kind, index, content, mask, mapped, tuple(geosets)))
        return tuple(bindings)

    bindings = model_bindings(0, limit)
    submodels = tuple(model_bindings(first, first + count) for first, count in inline)
    unresolved = [
        'Target world contact/bevel policy must be explicit; raw source flags are retained.',
        'Per-side physical material/catalog providers must resolve every source surface.',
        'Colliding prop hull providers/transforms remain required; source source solidity is preserved.',
    ]
    if unmapped:
        unresolved.append('Unmapped source contents masks: ' + ','.join(hex(v) for v in sorted(unmapped)))
    return SourceCollisionScene(
        source_sha256, tuple(surfaces), tuple(bindings), MappingProxyType(dict(tables)), tuple(unresolved), submodels
    )


def load_source_scene_ir(path, expected_source_sha256, expected_ir_sha256):
    from map_native_bsp_collision import mapped_input, decode_ir, MAX_SELECTED, MAX_METADATA

    path = Path(path)
    if path.stat().st_size > MAX_SELECTED + MAX_METADATA + 12:
        raise ValueError('Physical scene bundle exceeds admitted byte budget')
    data = mapped_input(path)
    if not isinstance(expected_ir_sha256, str) or hashlib.sha256(data).hexdigest() != expected_ir_sha256:
        raise ValueError('Physical scene bundle differs from independently pinned IR artifact hash')
    metadata, tables = decode_ir(data)
    if metadata.get('source_sha256') != expected_source_sha256:
        raise ValueError('Physical scene bundle differs from independently pinned source identity')
    return build_source_scene(expected_source_sha256, tables)

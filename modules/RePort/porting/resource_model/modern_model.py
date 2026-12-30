"""Original, explicit RMDL12.1 model metadata and shared-VG bridge.

Only independently described layouts are admitted. Model-owned fields are
validated before constructing a temporary view for our original rig reader.
"""

from dataclasses import dataclass
import hashlib
import math
import struct

from .binary import Reader, Builder, FormatError
from .concurrency import memory_byte_budget, INT32_FORMAT_MAX
from .model import Model, BodyPart, SubModel, ModelMesh, append_model_sections, append_reference_sequence
from .modern_rigs import parse_modern_rig
from .modern_geometry import convert_vg12_1, validate_shared_vg1
from .modern_geometry_metadata import extract_vg12_1_metadata
from .animations import blend_grid_size, parse_rseq, write_rseq, apply_event_policy, event_policy_name
from .bundle import resolve_material_map
from .model_contracts import verify_external_model_contract
from .identity import asset_guid
from .physics import parse_s3_physics, bind_s3_physics
from .bvh4_relocation import relocate_bvh4_121

PROFILE = 'apex-v12.1-rmdl'
MAX_BYTES = memory_byte_budget(INT32_FORMAT_MAX)


# The source file name directly follows the header, so the field that points to it tells the header's size.
_SOURCE_NAME_FIELD, _HEADER_BYTES = 404, 520
_LATER_NAME_FIELD, _LATER_HEADER_BYTES = 408, 524
# Offset and size of each geometry file the compiler packed into the .vg, in the 12.1 header, with its signature.
_PACKED_GEOMETRY = ((440, 456, None), (444, 460, b'IDSV'), (448, 464, b'IDCV'), (512, 516, None))


def studio_layout(data):
    """'12.1', '12.2 or 12.3' or None. Layouts 12.2 and 12.3 have the same header and differ in their event records."""
    if len(data) < _LATER_HEADER_BYTES or bytes(data[:8]) != b'IDST\x36\0\0\0':
        return None
    if struct.unpack_from('<i', data, _SOURCE_NAME_FIELD)[0] == _HEADER_BYTES:
        return '12.1'
    if struct.unpack_from('<i', data, _LATER_NAME_FIELD)[0] == _LATER_HEADER_BYTES:
        return '12.2 or 12.3'
    return None


def as_layout12_1(data):
    """(the same model with the header of layout 12.1, what that leaves out).

    12.2 puts 1 number of unknown use before the source file name; every offset counts from the start of the file or
    from its own record, so the data stays where it is. Offsets into the geometry files the compiler made on the way
    are cleared when those files are not in the model."""
    layout = studio_layout(data)
    view = bytearray(data)
    left_out = {}
    if layout == '12.2 or 12.3':
        unknown = struct.unpack_from('<i', view, _SOURCE_NAME_FIELD)[0]
        if unknown:
            left_out['unknown_header_number'] = unknown
        view[_SOURCE_NAME_FIELD:_LATER_HEADER_BYTES] = view[_LATER_NAME_FIELD:_LATER_HEADER_BYTES] + bytes(4)
        # An event is 272 bytes in 12.2 and 276 in 12.3, and nothing in the file tells which of the 2 it is.
        count, table = _pair(Reader(bytes(view)), 192, 208, 65536)
        events = 0
        for at in range(table, table + count * 208, 208):
            events += struct.unpack_from('<i', view, at + 24)[0]
            struct.pack_into('<2i', view, at + 24, 0, 0)
        if events:
            left_out['events'] = events
    if layout is None:
        return bytes(view), left_out
    spans = [(*struct.unpack_from('<i', view, at), *struct.unpack_from('<i', view, size), at, signature)
             for at, size, signature in _PACKED_GEOMETRY]
    inside = any(
        offset > 0 and size > 0 and signature and view[offset : offset + 4] == signature
        for offset, size, _, signature in spans
    )
    # The first of them starts inside the header when they count from the start of a file of their own.
    first = min((offset for offset, size, _, _ in spans if offset > 0 and size > 0), default=_HEADER_BYTES)
    if not inside and first < _HEADER_BYTES:
        for _, _, at, _ in spans:
            struct.pack_into('<i', view, at, 0)
    return bytes(view), left_out


class _ModelReader(Reader):
    def __init__(self, data):
        super().__init__(data)
        self.string_bytes = 0

    def cstring(self, *args, **kwargs):
        value = super().cstring(*args, **kwargs)
        self.string_bytes += len(value.encode('utf8')) + 1
        if self.string_bytes > 64 * 1024**2:
            raise FormatError('Modern model string expansion exceeds resource budget')
        return value


def _count(value, maximum=65536):
    if type(value) is not int or not 0 <= value <= maximum:
        raise FormatError('Modern model count exceeds bounded profile')
    return value


def preflight_model12_1_resources(data, *, vg_bytes=0):
    """Conservative expansion forecast before constructing decoded arrays."""
    reader = Reader(as_layout12_1(data)[0])
    reader.range(0, 520)
    if reader.slice(0, 8) != b'IDST\x36\0\0\0':
        raise FormatError('Expected explicit RMDL12.1 header')
    refs, families = reader.unpack('2i', 224)
    _count(refs, 65535)
    _count(families, 65535)
    cells = refs * families
    skin_bytes = cells * 40 + families * 64
    if cells > 8 * 1024**2 or skin_bytes > MAX_BYTES:
        raise FormatError('Modern skin expansion exceeds resource budget before array decoding')
    bodies, table = _pair(reader, 236, 16, 4096)
    models = 0
    for index in range(bodies):
        at = table + 16 * index
        count = _count(reader.i32(at + 4), 4096)
        models += count
        if models > 65536:
            raise FormatError('Modern submodel expansion exceeds resource budget')
        reader.range(at + reader.i32(at + 12), count * 112)
    bones = _count(reader.i32(160), 256)
    sequences = _count(reader.i32(192))
    physics_size = _count(reader.i32(468), MAX_BYTES)
    if physics_size * 40 > MAX_BYTES:
        raise FormatError('Native physics decode expansion exceeds resource budget')
    if type(vg_bytes) is not int or not 0 <= vg_bytes <= MAX_BYTES:
        raise FormatError('Invalid VG resource extent')
    expanded = skin_bytes + models * 512 + bodies * 128 + bones * 512 + sequences * 4096 + physics_size * 40
    return {
        'skin_cells': cells,
        'estimated_skin_decode_bytes': skin_bytes,
        'submodels': models,
        'estimated_metadata_expansion_bytes': expanded,
        'estimated_sequence_alias_bytes': min(MAX_BYTES, sequences * len(data)),
        'estimated_peak_decode_bytes': 8 * (len(data) + vg_bytes)
        + expanded
        + 3 * min(MAX_BYTES, sequences * len(data)),
        'scope': 'Conservative alias/constant-track overestimate, not measured usage',
    }


def _relative_text(reader, base, field):
    delta = reader.i32(base + field)
    return reader.cstring(base + delta) if delta else ''


def _pair(reader, field, width, maximum=65536):
    count, offset = reader.unpack('2i', field)
    _count(count, maximum)
    if count and (offset < 520 or not offset):
        raise FormatError('Modern model table is missing/outside header', offset=field)
    reader.range(offset, count * width)
    return count, offset


def _read_native_panels(reader, bones):
    count, table = _pair(reader, 280, 8, 4096)
    panels = []
    for index in range(count):
        head = table + 8 * index
        hashed, delta = reader.unpack('Ii', head)
        base = head + delta
        parents, vertices, faces, clockwise = reader.unpack('4H', base)
        if not 1 <= parents <= 2 or not 1 <= vertices <= 256 or not 1 <= faces <= 64 or clockwise > faces:
            raise FormatError('Native UI panel counts exceed admitted bounds', offset=base)
        blocks = []
        for field, size in ((8, parents * 2), (12, vertices * 16), (16, faces * 2), (20, faces * 6), (24, faces * 32)):
            offset = reader.i32(base + field)
            if offset < 28:
                raise FormatError('Native UI panel payload overlaps header', offset=base + field)
            blocks.append(reader.slice(base + offset, size))
        if any(not 0 <= value < bones for value in struct.unpack('<' + 'h' * parents, blocks[0])):
            raise FormatError('UI panel parent references absent model bone')
        for vertex in range(vertices):
            parent, *position = struct.unpack_from('<i3f', blocks[1], vertex * 16)
            if not 0 <= parent < parents or not all(math.isfinite(value) for value in position):
                raise FormatError('Invalid native UI panel vertex')
        if any(not 0 <= value < vertices for value in struct.unpack('<' + 'h' * (faces * 3), blocks[3])):
            raise FormatError('UI panel face references absent vertex')
        if not all(math.isfinite(value) for value in struct.unpack('<' + 'f' * (faces * 8), blocks[4])):
            raise FormatError('Nonfinite native UI panel bounds')
        panels.append((hashed, reader.cstring(base + 28), (parents, vertices, faces, clockwise), blocks))
    return panels


def _read_hardware_tables(reader):
    ng = _count(reader.i32(376), 8)
    nl = _count(reader.i32(384), 8)
    if nl and not ng:
        raise FormatError('Hardware LOD rows have no VG group')
    groups = []
    lods = []
    if ng:
        relative = reader.i32(372)
        if not relative or 372 + relative < 520:
            raise FormatError('Missing field-relative hardware group table')
        for at in reader.array(372 + relative, ng, 16, maximum=8):
            offset, size, first, count, mapping, pad = reader.unpack('ii4h', at)
            expected = sum(row['lod_count'] for row in groups)
            if min(offset, size) < 0 or first != expected or not 1 <= count <= 8 - first or pad:
                raise FormatError('Hardware VG group is out of order or outside the LOD range', offset=at)
            if mapping != ((1 << count) - 1) << first:
                raise FormatError('Hardware VG group LOD map differs from its LODs', offset=at)
            groups.append(
                {'data_offset': offset, 'data_size': size, 'first_lod': first, 'lod_count': count, 'lod_map': mapping}
            )
    if nl:
        relative = reader.i32(380)
        if not relative or 380 + relative < 520:
            raise FormatError('Missing field-relative hardware LOD table')
        for index, at in enumerate(reader.array(380 + relative, nl, 16, maximum=8)):
            level, group, first, count, switch, pad = reader.unpack('4hfI', at)
            owner = next((i for i, row in enumerate(groups)
                          if row['first_lod'] <= index < row['first_lod'] + row['lod_count']), None)
            if level != index or group != owner or first not in (0, sum(row['mesh_count'] for row in lods)) or count < 0 or not math.isfinite(switch) or pad:
                raise FormatError('Hardware LOD row differs from its VG group or the LODs before it', offset=at)
            lods.append(
                {
                    'level': level,
                    'group': group,
                    'first_mesh': first,
                    'mesh_count': count,
                    'switch_point': switch,
                    'switch_bits': reader.slice(at + 8, 4).hex(),
                }
            )
    return {'groups': groups, 'lods': lods}


def _append_native_panels(output, panels):
    if not panels:
        return
    output.extend(bytes(-len(output) % 4))
    table = len(output)
    output.extend(bytes(len(panels) * 8))
    struct.pack_into('<2i', output, 300, len(panels), table)
    for index, (hashed, name, counts, blocks) in enumerate(panels):
        output.extend(bytes(-len(output) % 16))
        base = len(output)
        output.extend(bytes(28))
        output.extend(name.encode('utf8') + b'\0')
        struct.pack_into('<4H', output, base, *counts)
        for field, payload in zip((8, 12, 16, 20, 24), blocks):
            output.extend(bytes(-len(output) % (16 if field in (12, 24) else 2)))
            at = len(output)
            output.extend(payload)
            struct.pack_into('<i', output, base + field, at - base)
        struct.pack_into('<Ii', output, table + index * 8, hashed, base - (table + index * 8))


@dataclass
class Model12:
    model: Model
    material_guids: list
    material_types: list | None
    skin_names: list
    source_view: bytes
    sequences: list
    source_filename: bytes
    extra_string: str | None
    followers: bytes
    linear: list | None
    procedures: list
    procedure_tables: tuple
    source_sha256: str
    external_contract: dict | None
    panels: list
    physics: bytes | None
    physics_offset: int | None
    hardware: dict
    collision: tuple | None


def read_model12_1(
    data, *, source_profile, external=None, external_model_contract=None, native_physics=None, surface_mapping=None
):
    if source_profile != PROFILE:
        raise FormatError('Select explicit apex-v12.1-rmdl; IDST54 alone is ambiguous')
    preflight_model12_1_resources(data)
    r = _ModelReader(data)
    r.range(0, 520)
    if r.slice(0, 8) != b'IDST\x36\0\0\0' or r.i32(80) != r.size:
        raise FormatError('Explicit RMDL12.1 requires IDST54 and exact declared extent')
    # Refuse each nonempty unsupported owner before clearing any temporary
    # header fields. The rig reader will additionally reject unknown fields.
    for at, label in (
        (168, 'bone controllers'),
        (184, 'global animation descriptors'),
        (356, 'unknown hardware metadata'),
        (440, 'embedded VTX'),
        (444, 'embedded VVD'),
        (448, 'embedded VVC'),
        (512, 'embedded VVW'),
    ):
        if r.i32(at):
            raise FormatError('Unsupported nonempty modern model ' + label, offset=at)
    for at in (456, 460, 464, 516):
        if r.i32(at) < 0:
            raise FormatError('Negative modern geometry declaration', offset=at)
    collision = None
    if r.i32(504):
        collision = relocate_bvh4_121(data, surface_mapping=surface_mapping)
    elif r.i32(508) or surface_mapping is not None:
        raise FormatError('BVH selectors or surface mapping supplied without collision data')
    r.finite(396, 1)
    phy_offset, phy_size = r.i32(452), r.i32(468)
    _count(phy_size, MAX_BYTES)
    physical = None
    physical_source_offset = None
    if phy_offset > 0:
        if phy_offset < 520 or not phy_size:
            raise FormatError('Invalid source PHY range', offset=452)
        physical = r.slice(phy_offset, phy_size)
        physical_source_offset = phy_offset
    elif phy_offset not in (0, -123456):
        raise FormatError('Unverified source external PHY marker', offset=452)
    if native_physics is not None:
        if len(native_physics) * 40 > MAX_BYTES:
            raise FormatError('Native physics decode expansion exceeds resource budget')
        provided = bytes(native_physics)
        if physical is not None and provided != physical:
            raise FormatError('Explicit PHY differs from the declared embedded source payload')
        if phy_size and phy_size != len(provided):
            raise FormatError('Explicit PHY size differs from source declaration')
        physical = provided
    if (phy_size or phy_offset) and physical is None:
        raise FormatError('Source PHY declaration requires its exact native physics payload', offset=452)
    if physical is not None:
        # Only the already-verified exact native profile is admitted here.
        parse_s3_physics(physical, expected_checksum=r.u32(8))
    if not 0 <= r.i32(360) <= MAX_BYTES or r.u16(364) or r.u16(366) > 8 or not 0 <= r.i32(368) <= 255:
        raise FormatError('Unverified hardware size/LOD metadata', offset=360)
    marker = r.i32(324)
    if marker < -1:
        raise FormatError('Unknown negative modern include marker', offset=324)
    packed = marker == -1
    if packed:
        if external_model_contract is None:
            raise FormatError(
                'Packed model include marker requires its authoritative MODEL-owned external contract', offset=324
            )
        verify_external_model_contract(external_model_contract)
        owner = external_model_contract['owner']
        if owner['asset_version'] != 12 or asset_guid(r.cstring(r.i32(12) or 16)) != int(owner['guid'], 16):
            raise FormatError('External MODEL contract does not match source identity/major12')
    elif external_model_contract is not None:
        raise FormatError('External packed MODEL contract supplied to an inline model')
    textures, texture_at = _pair(r, 208, 12, 65535)
    materials = []
    guids = []
    for i in range(textures):
        q = texture_at + 12 * i
        materials.append(_relative_text(r, q, 0))
        guids.append(r.u64(q + 4))
        if not materials[-1]:
            raise FormatError('Empty modern material identity', offset=q)
    types_at = r.i32(204)
    types = list(r.slice(types_at, textures)) if types_at else None
    if types is not None and any(value > 15 for value in types):
        raise FormatError('Unknown modern material type', offset=204)
    ndirs, dirs_at = _pair(r, 216, 4)
    directories = [r.cstring(r.i32(dirs_at + 4 * i)) for i in range(ndirs)]
    refs, families, skin_at = r.unpack('3i', 224)
    _count(refs, 65535)
    _count(families, 65535)
    if refs * families > 8 * 1024**2:
        raise FormatError('Modern skin matrix exceeds resource budget')
    values = r.unpack(str(refs * families) + 'H', skin_at)
    if any(value >= textures for value in values):
        raise FormatError('Modern skin references absent material')
    skins = [list(values[i * refs : (i + 1) * refs]) for i in range(families)]
    skin_names = [
        r.cstring(r.i32(skin_at + ((refs * families * 2 + 3) & ~3) + 4 * i)) for i in range(max(0, families - 1))
    ]
    nbody, body_at = _pair(r, 236, 16, 4096)
    bodies = []
    total_meshes = 0
    total_models = 0
    for bi in range(nbody):
        b = body_at + 16 * bi
        nmodels, base, delta = r.unpack('3i', b + 4)
        _count(nmodels, 4096)
        total_models += nmodels
        if total_models > 65536:
            raise FormatError('Modern submodel expansion exceeds resource budget')
        if base < 0:
            raise FormatError('Negative bodygroup base', offset=b + 8)
        models = []
        for mi in r.array(b + delta, nmodels, 112, maximum=4096):
            if r.i32(mi + 64):
                _relative_text(r, mi, 64)  # the place of a string the game has no use for
            # Fields the compiler has no value for keep the bytes of the file name it wrote over: the attachments, and
            # the vertex offsets of a submodel without meshes.
            typ, radius, nmesh, mesh_delta, nverts, vertex, tangent, _, _, color, uv = r.unpack(
                'if9i', mi + 68
            )
            if not math.isfinite(radius) or radius < 0 or min(nverts, vertex, tangent, color, uv) < 0:
                raise FormatError('Invalid modern submodel bounds/vertex declarations', offset=mi)
            name = r.slice(mi, 64).split(b'\0', 1)[0].decode('utf8')
            meshes = []
            for me in r.array(mi + mesh_delta, _count(nmesh, 65535), 76, maximum=65535):
                material, owner, count, offset, identifier = r.unpack('5i', me)
                if owner != mi - me:
                    raise FormatError('Modern mesh owner reference disagrees', offset=me + 4)
                if r.i32(me + 32) or any(r.slice(me + 68, 8)):
                    raise FormatError('Unverified modern mesh cache/reserved data', offset=me + 32)
                center = r.finite(me + 20, 3)
                lods = r.unpack('8i', me + 36)
                if (
                    not 0 <= material < (refs or textures)
                    or min(count, offset, *lods) < 0
                    or count != lods[0]
                    or offset + count > nverts
                ):
                    raise FormatError('Modern mesh material/vertex/LOD bounds disagree', offset=me)
                meshes.append(ModelMesh(material, count, offset, identifier, center, lods))
            total_meshes += len(meshes)
            if total_meshes > 255:
                raise FormatError('Modern VG mesh count exceeds byte-sized LOD profile')
            models.append(SubModel(name, typ, radius, nverts, vertex, tangent, color, uv, meshes))
        bodies.append(BodyPart(_relative_text(r, b, 0), base, models))
    if total_meshes != r.i32(340):
        raise FormatError('Model body meshes disagree with hardware mesh metadata count')
    bones, bone_at = r.unpack('2i', 160)
    _count(bones, 256)
    r.range(bone_at, bones * 180)
    panels = _read_native_panels(r, bones)
    hardware = _read_hardware_tables(r)
    source_at = r.i32(404)
    source_filename = b''
    if source_at:
        if not 520 <= source_at < bone_at:
            raise FormatError('Source filename extent is not bounded before bones', offset=404)
        source_filename = r.slice(source_at, bone_at - source_at)
        if b'\0' not in source_filename:
            raise FormatError('Unterminated source filename data', offset=source_at)
    extra = r.cstring(r.i32(436)) if r.i32(436) else None
    nf, fa = _pair(r, 472, 4)
    followers = r.slice(fa, nf * 4)
    if any(value < 0 or value >= bones for value in r.unpack(str(nf) + 'i', fa)):
        raise FormatError('Bone follower references absent skeleton bone')
    linear = None
    if r.i32(420):
        at = r.i32(420)
        if r.i32(at) != bones:
            raise FormatError('Linear rest stream bone count differs')
        linear = []
        for field, width in zip(range(4, 28, 4), (4, 4, 12, 16, 12, 48)):
            delta = r.i32(at + field)
            if delta < 28:
                raise FormatError('Linear bone stream overlaps its header', offset=at + field)
            linear.append(r.slice(at + delta, bones * width))
    extract_vg12_1_metadata(data, source_profile=PROFILE)
    view = bytearray(data)
    if packed:
        struct.pack_into('<2i', view, 324, 0, 0)
    view[172:176] = bytes(4)  # the place of the bone controllers, of which there are none
    procedures = []
    for i in range(bones):
        q = bone_at + i * 180
        if collision is None and r.i32(q + 176) not in (-1, 0, 255):
            raise FormatError('Modern bone collision index requires BVH binding', offset=q + 176)
        view[q + 176 : q + 180] = bytes(4)
        flags, kind, delta = r.unpack('3i', q + 148)
        if kind or delta:
            if kind != 5 or not delta:
                raise FormatError('Unverified modern procedural bone kind', offset=q + 152)
            payload = r.slice(q + delta, 124)
            pf, goal = r.unpack('2B', q + delta)
            if pf & ~127 or goal >= bones or any(r.slice(q + delta + 2, 2)):
                raise FormatError('Invalid modern jiggle flags/goal/padding', offset=q + delta)
            r.finite(q + delta + 4, 30)
            procedures.append((i, flags, payload))
            struct.pack_into('<3i', view, q + 148, flags & ~4, 0, 0)
    proc_count, proc_at, inverse_at = r.unpack('3i', 424)
    _count(proc_count, 128)
    proc_tables = (b'', b'')
    if proc_count:
        table = r.slice(proc_at, proc_count)
        inverse = r.slice(inverse_at, bones)
        if len(set(table)) != proc_count or any(i >= bones for i in table):
            raise FormatError('Invalid jiggle lookup bones')
        expected = bytes(table.index(i) if i in table else 255 for i in range(bones))
        if inverse != expected:
            raise FormatError('Jiggle lookup/inverse mismatch')
        goals = {payload[1] for _, flags, payload in procedures if flags & 4}
        if set(table) != goals:
            raise FormatError('Jiggle lookup does not match enabled procedural goals')
        proc_tables = table, inverse
    elif any(flags & 4 for _, flags, _ in procedures):
        raise FormatError('Enabled jiggle bones have no lookup table')
    seq_count, seq_at = _pair(r, 192, 208, 65536)
    sequences = []
    sequence_bytes = 0
    for index in range(seq_count):
        parsed = parse_rseq(data, bones, input_season=7, base=seq_at + index * 208, external=external)
        encoded = write_rseq(parsed, maximum_bytes=MAX_BYTES - sequence_bytes)
        sequence_bytes += len(encoded)
        sequences.append(encoded)
    kv_at, kv_size = r.unpack('2i', 300)
    _count(kv_size, 16 * 1024**2)
    keyvalues = r.slice(kv_at, kv_size) if kv_size else b''
    model = Model(
        54,
        r.u32(8),
        r.cstring(r.i32(12) or 16),
        r.i32(156),
        bones,
        bodies,
        materials,
        directories,
        skins,
        keyvalues,
        0,
        seq_count,
    )
    # Every cleared owner was parsed/validated above; zeroing is confined to
    # this ephemeral rig-only view. Unknown rig/header fields remain guarded.
    for at, size in (
        (184, 16),
        (204, 40),
        (280, 8),
        (340, 48),
        (396, 4),
        (404, 4),
        (420, 20),
        (440, 40),
        (504, 8),
        (512, 8),
    ):
        view[at : at + size] = bytes(size)
    return Model12(
        model,
        guids,
        types,
        skin_names,
        bytes(view),
        sequences,
        source_filename,
        extra,
        followers,
        linear,
        procedures,
        proc_tables,
        hashlib.sha256(data).hexdigest(),
        external_model_contract,
        panels,
        physical,
        physical_source_offset,
        hardware,
        collision,
    )


def embed_sequences(output, sequences, bones):
    if not sequences:
        append_reference_sequence(output, bones)
        return
    while len(output) % 4:
        output.append(0)
    table = len(output)
    output.extend(bytes(208 * len(sequences)))
    struct.pack_into('<2i', output, 192, len(sequences), table)
    for i, seq in enumerate(sequences):
        if len(seq) - 208 > MAX_BYTES - len(output):
            raise FormatError('Embedded modern sequence output exceeds resource budget')
        blob = seq
        base = table + 208 * i
        payload = len(output)
        output[base : base + 208] = blob[:208]
        output.extend(blob[208:])
        shift = payload - base - 208
        for field in (4, 8, 28, 60, 152, 156, 160, 172, 184, 200):
            value = struct.unpack_from('<i', blob, field)[0]
            if value:
                struct.pack_into('<i', output, base + field, value + shift)
        blend = struct.unpack_from('<i', blob, 60)[0]
        for index in range(blend_grid_size(blob)):
            value = struct.unpack_from('<i', blob, blend + 4 * index)[0]
            struct.pack_into('<i', output, base + blend + shift + 4 * index, value + shift)
    struct.pack_into('<i', output, 80, len(output))


def convert_model12_1(
    data,
    vg,
    *,
    source_profile,
    weight_profile,
    metadata_profile,
    external=None,
    name=None,
    material_map=None,
    external_model_contract=None,
    native_physics=None,
    event_policy='preserve',
    datapoint_basis='preserve',
    compression_error=None,
    surface_mapping=None,
):
    from .animations import validate_codec_controls

    validate_codec_controls(datapoint_basis, compression_error)
    event_policy_name(event_policy)
    event_report = {
        'datapoint_basis': datapoint_basis,
        'compression_error': compression_error,
        'event_policy': event_policy,
    }
    source = read_model12_1(
        data,
        source_profile=source_profile,
        external=external,
        external_model_contract=external_model_contract,
        native_physics=native_physics,
        surface_mapping=surface_mapping,
    )
    if event_policy != 'preserve':
        for index, blob in enumerate(source.sequences):
            sequence = parse_rseq(blob, source.model.bone_count)
            apply_event_policy(sequence, event_policy=event_policy, conversion_report=event_report)
            source.sequences[index] = write_rseq(sequence)
    if weight_profile not in ('packed-three', 'packed-extended') or bool(source.model.flags & 0x4000) != (
        weight_profile == 'packed-extended'
    ):
        raise FormatError('Native model extra-weight flag and explicit VG weight profile disagree')
    parsed = parse_modern_rig(source.source_view, input_season=7, sequence_order=list(range(len(source.sequences))))
    record_bytes = sum(
        16 + sum(136 + 92 * len(model.meshes) + 64 for model in body.models) + len(body.name.encode()) + 4
        for body in source.model.bodyparts
    )
    strings = sum(
        len(value.encode()) + 1 for value in (*source.model.materials, *source.model.material_dirs, *source.skin_names)
    )
    estimate = (
        len(parsed.normalized_s3)
        + record_bytes
        + strings
        + len(source.source_filename)
        + len(source.followers)
        + sum(len(value) for value in (source.linear or []))
        + len(source.procedures) * 128
        + len(source.model.materials) * 16
        + sum(len(row) * 2 for row in source.model.skins)
        + len(source.skin_names) * 4
        + len(source.model.keyvalues)
        + sum(map(len, source.sequences))
        + sum(64 + len(name.encode()) + sum(map(len, blocks)) for _, name, _, blocks in source.panels)
        + 65536
    )
    if estimate > MAX_BYTES:
        raise FormatError('Modern model metadata expansion exceeds output budget')
    out = bytearray(parsed.normalized_s3)
    struct.pack_into('<I', out, 8, source.model.checksum)
    for bone, flags, payload in source.procedures:
        at = struct.unpack_from('<i', out, 164)[0] + bone * 184
        target = len(out)
        out.extend(payload)
        struct.pack_into('<3i', out, at + 148, flags, 5, target - at)
    if source.procedure_tables[0]:
        at = len(out)
        out.extend(source.procedure_tables[0])
        inverse = len(out)
        out.extend(source.procedure_tables[1])
        struct.pack_into('<3i', out, 408, len(source.procedure_tables[0]), at, inverse)
    if source.linear is not None:
        bone_at = struct.unpack_from('<i', out, 164)[0]
        for payload, field, width in zip(source.linear, (148, 4, 32, 44, 60, 84), (4, 4, 12, 16, 12, 48)):
            expected = b''.join(
                out[bone_at + i * 184 + field : bone_at + i * 184 + field + width]
                for i in range(source.model.bone_count)
            )
            if payload != expected:
                raise FormatError('Linear/interleaved rest streams disagree')
        while len(out) % 4:
            out.append(0)
        at = len(out)
        out.extend(bytes(28))
        struct.pack_into('<i', out, 404, at)
        struct.pack_into('<i', out, at, source.model.bone_count)
        for field, payload in zip(range(4, 28, 4), source.linear):
            offset = len(out)
            out.extend(payload)
            struct.pack_into('<i', out, at + field, offset - at)
    if source.source_filename:
        struct.pack_into('<i', out, 388, len(out))
        out.extend(source.source_filename)
    if source.extra_string is not None:
        struct.pack_into('<i', out, 444, len(out))
        out.extend(source.extra_string.encode() + b'\0')
    if source.followers:
        struct.pack_into('<2i', out, 488, len(source.followers) // 4, len(out))
        out.extend(source.followers)
    struct.pack_into('<f', out, 380, Reader(data).f32(396))
    for src, dst in ((456, 464), (460, 468), (464, 472), (516, 544)):
        struct.pack_into('<i', out, dst, Reader(data).i32(src))
    if name is not None:
        if not isinstance(name, str) or not name or '\0' in name:
            raise FormatError('Invalid modern model name')
        struct.pack_into('<i', out, 12, len(out))
        out.extend(name.encode() + b'\0')
        out[16:80] = name.encode()[-63:].ljust(64, b'\0')
    names, guids = (
        (source.model.materials, source.material_guids)
        if material_map is None
        else resolve_material_map(source.model.materials, material_map)
    )
    append_model_sections(out, source.model, guids, source.material_types, names, skin_names=source.skin_names)
    if source.material_types is None:
        # The source's absent table selects the native implicit fallback.
        # Do not substitute the legacy Source writer's explicit defaults.
        struct.pack_into('<i', out, 204, 0)
    _append_native_panels(out, source.panels)
    embed_sequences(out, source.sequences, source.model.bone_count)
    if source.external_contract is not None:
        struct.pack_into('<3i', out, 344, -1, 0, 0)
    metadata = extract_vg12_1_metadata(data, source_profile=PROFILE)
    converted, geometry = convert_vg12_1(
        vg,
        source_profile='apex-v12.1-vg2',
        bone_remap=metadata['bone_remap'],
        mesh_metadata=metadata['mesh_metadata'],
        bone_count=source.model.bone_count,
        metadata_profile=metadata_profile,
        metadata_source_sha256=source.source_sha256,
        weight_profile=weight_profile,
        groups=source.hardware['groups'],
    )
    lod_count = Reader(vg).i32(12)
    if Reader(data).u16(364) or Reader(data).u16(366) not in (0, lod_count):
        raise FormatError('RMDL/VG LOD declaration mismatch', offset=364)
    if Reader(data).i32(368) not in (0, (1 << lod_count) - 1):
        raise FormatError('Noncanonical RMDL LOD map requires verified grouping', offset=368)
    if Reader(data).i32(360) not in (0, len(vg)):
        raise FormatError('RMDL hardware byte size differs from selected VG', offset=360)
    target = Reader(converted)
    mesh_table, mesh_count = target.unpack('2Q', 32)
    lod_table, lods = target.unpack('2Q', 112)
    meshes = [mesh for body in source.model.bodyparts for model in body.models for mesh in model.meshes]
    for group in source.hardware['groups']:
        if group['data_offset'] + group['data_size'] > len(vg):
            raise FormatError('Hardware VG group lies outside the selected geometry')
    if source.hardware['groups'] and sum(group['lod_count'] for group in source.hardware['groups']) != lods:
        raise FormatError('Hardware VG groups and the selected geometry have different LOD counts')
    if source.hardware['lods'] and len(source.hardware['lods']) != lods:
        raise FormatError('Hardware LOD count differs from selected VG')
    for level in range(lods):
        first, count = target.unpack('2H', lod_table + level * 8)
        if count != len(meshes):
            raise FormatError('VG LOD mesh ownership count differs from model')
        if source.hardware['lods']:
            cached = source.hardware['lods'][level]
            if (
                cached['mesh_count'] != count
                or cached['switch_bits'] != target.slice(lod_table + level * 8 + 4, 4).hex()
            ):
                raise FormatError('Hardware LOD cache differs from actual VG records')
        for index, mesh in enumerate(meshes):
            # The model counts the vertices a LOD may use, the VG has the ones it does use.
            if target.i32(mesh_table + (first + index) * 72 + 16) > mesh.lod_counts[level]:
                raise FormatError('VG/model mesh LOD vertex count differs')
    collision_report = None
    if source.collision is not None:
        block, selectors, bone_groups, collision_report = source.collision
        while len(out) % 64:
            out.append(0)
        offset = len(out)
        out.extend(block)
        struct.pack_into('<i2h', out, 532, offset, *selectors)
        bone_at = Reader(out).i32(164)
        for index, group in enumerate(bone_groups):
            struct.pack_into('<i', out, bone_at + index * 184 + 180, group)
    if len(out) > MAX_BYTES or len(out) + len(converted) + len(source.physics or b'') > MAX_BYTES:
        raise FormatError('Modern model aggregate output budget exceeded')
    struct.pack_into('<i', out, 80, len(out))
    # Parse independently allocated native descriptors against the whole output.
    for index in range(struct.unpack_from('<i', out, 192)[0]):
        parse_rseq(out, source.model.bone_count, base=struct.unpack_from('<i', out, 196)[0] + index * 208)
    physics_report = None
    if source.physics is not None:
        bound, payload, _ = bind_s3_physics(out, source.physics, source_profile='apex-s3-phy20-id1')
        out = bytearray(bound)
        if payload != source.physics:
            raise FormatError('Native PHY preservation unexpectedly changed bytes')
        physics_report = {
            'source_offset': source.physics_offset,
            'size': len(payload),
            'sha256': hashlib.sha256(payload).hexdigest(),
            'profile': 'apex-s3-phy20-id1',
            'preserved_bytes': True,
            'required_companion': True,
            'target_gate': {'offset': 460, 'value': -123456, 'size_offset': 476},
        }
    report = {
        'role': 'modern-model',
        'source_profile': PROFILE,
        'target_profile': 'S3 RMDL10 / shared VG1',
        'source_sha256': source.source_sha256,
        'source_vg_sha256': hashlib.sha256(vg).hexdigest(),
        'bones': source.model.bone_count,
        'bodyparts': len(source.model.bodyparts),
        'meshes': len(meshes),
        'material_type_table_present': source.material_types is not None,
        'materials': names,
        'material_guids': [f'{guid:016X}' for guid in guids],
        'skin_names': source.skin_names,
        'embedded_sequences_preserved': len(source.sequences),
        'synthetic_reference_added': not source.sequences,
        'ui_panels': len(source.panels),
        'ui_panel_masks_and_face_order_preserved': True,
        'jiggle_payloads': len(source.procedures),
        'linear_rest_streams_preserved': source.linear is not None,
        'rig_metadata': parsed.report,
        'geometry': geometry,
        'metadata_extraction': metadata['provenance'],
        'datapoint_basis': datapoint_basis,
        'compression_error': compression_error,
        'event_policy': event_policy,
        'event_filter': event_report,
        'external_animation_event_policy_pending': event_policy != 'preserve' and source.external_contract is not None,
        'physics': physics_report,
        'collision': collision_report,
        'hardware_metadata': {
            **source.hardware,
            'target': 'Verified redundant whole-group/LOD metadata normalized into native VG LOD records',
        },
        'packaging_ready': False,
        'runtime_validation': 'not performed',
        'external_model_contract_resolved': source.external_contract is not None,
        'packed_include_policy': (
            'MODEL contract; target sentinel -1, unused inline index0, derived cache0'
            if source.external_contract
            else None
        ),
        'external_dependency_payload_closure_verified': False,
        'source_packed_inline_index': Reader(data).i32(328) if source.external_contract else None,
        'pairing': 'Caller-selected RMDL/VG pair; no shared checksum proves pairing',
    }
    return bytes(out), converted, report

"""Original bounded physics readers, native compatibility and rigid hull writer.

Selected native/legacy payloads preserve bytes; explicit rigid rewriting uses
original geometry integrals. General constraints and runtime parity are unclaimed.
"""

import hashlib
import math
import struct


class PhysicsError(ValueError):
    pass


def _read(data, fmt, offset):
    size = struct.calcsize('<' + fmt)
    if offset < 0 or offset + size > len(data):
        raise PhysicsError(f'Physics range outside input: 0x{offset:x}+{size}')
    return struct.unpack_from('<' + fmt, data, offset)


def _span(data, offset, count, stride):
    if count < 0 or count > 1000000 or offset < 0 or offset + count * stride > len(data):
        raise PhysicsError(f'Invalid physics array: 0x{offset:x}, count {count}, stride {stride}')
    return range(offset, offset + count * stride, stride)


def _finite(values, context):
    if not all(math.isfinite(x) for x in values):
        raise PhysicsError(f'Nonfinite {context}')


def _properties(data, offset):
    if offset < 0 or offset >= len(data):
        raise PhysicsError('Physics properties offset outside input')
    end = data.find(b'\0', offset)
    if end < 0:
        raise PhysicsError('Unterminated physics properties')
    return data[offset:end].decode('utf8', 'surrogateescape')


def parse_s3_physics(data, *, expected_checksum=None):
    """Read the early Apex exported PHY20/ID1 profile with4-byte edges."""
    data = bytes(data)
    size, kind, groups, checksum, properties = _read(data, 'iiiIi', 0)
    if size != 20 or kind != 1:
        raise PhysicsError('Expected explicitly selected Apex Season 3 PHY20/ID1 profile')
    if expected_checksum is not None and checksum != (expected_checksum & 0xFFFFFFFF):
        raise PhysicsError('Physics/model checksum mismatch')
    group_offset, group_count, unknown, solid_size = _read(data, '4q', 20)
    if groups != group_count or groups < 0 or groups > 65536:
        raise PhysicsError('Physics group counts disagree or exceed profile')
    if solid_size < 32 or 20 + solid_size > len(data):
        raise PhysicsError('Invalid native physics solid buffer length')
    shape_data = data[: 20 + solid_size]
    if properties < 20 + solid_size:
        raise PhysicsError('Physics properties overlap the native solid buffer')
    result = []
    for group in _span(shape_data, 20 + group_offset, groups, 144):
        solids_offset, solid_count = _read(data, '2q', group)
        bounds = _read(data, '6f', group + 112)
        _finite(bounds, 'group bounds')
        if any(bounds[i] > bounds[i + 3] for i in range(3)):
            raise PhysicsError('Inverted physics group bounds')
        solids = []
        for solid in _span(shape_data, 20 + solids_offset, solid_count, 64):
            header = _read(data, '4f6q', solid)
            _finite(header[:4], 'solid header')
            vo, nv, so, ns, eo, ne = header[4:]
            if not 0 <= nv <= 255 or not 0 <= ns <= 255:
                raise PhysicsError('Native physics vertex/side count exceeds byte-index profile')
            vertices = [_read(data, '3f', p) for p in _span(shape_data, 20 + vo, nv, 12)]
            for v in vertices:
                _finite(v, 'physics vertex')
            sides = []
            for p in _span(shape_data, 20 + so, ns, 32):
                raw = data[p : p + 32]
                stop = raw.find(b'\xff')
                stop = 32 if stop < 0 else stop
                side = tuple(raw[:stop])
                if len(side) < 3 or len(set(side)) != len(side) or any(v >= nv for v in side):
                    raise PhysicsError('Invalid convex physics side vertex list')
                if any(x != 255 for x in raw[stop:]):
                    raise PhysicsError('Nonpadding bytes follow native side terminator')
                sides.append(side)
            edges = [_read(data, '4B', p) for p in _span(shape_data, 20 + eo, ne, 4)]
            for a, b, left, right in edges:
                if a >= nv or b >= nv or left >= ns or right >= ns:
                    raise PhysicsError('Native edge references nonexistent vertex or side')
                if a not in sides[left] or b not in sides[left] or a not in sides[right] or b not in sides[right]:
                    raise PhysicsError('Native edge vertex/side incidence mismatch')
            solids.append({'header': header[:4], 'vertices': vertices, 'sides': sides, 'edges': edges})
        result.append(
            {
                'bounds': bounds,
                'solids': solids,
                'unit_mass': _read(data, 'f', group + 16)[0],
                'mass_center': _read(data, '3f', group + 32),
                'origin_inertia_rows': tuple(_read(data, '3f', group + offset) for offset in (48, 64, 80)),
                'model_space_center': _read(data, '3f', group + 96),
                'integer_radius_metadata': _read(data, 'i', group + 108)[0],
            }
        )
    return {
        'profile': 'apex-s3-phy20-id1',
        'checksum': checksum,
        'groups': result,
        'properties': _properties(data, properties),
        'sha256': hashlib.sha256(data).hexdigest(),
        'size': len(data),
        'coverage': 'bounded shape topology; opaque header bytes preserved by native copy',
        'runtime_validation': 'not performed',
    }


def parse_valve_physics(data, *, expected_checksum=None):
    """Read bounded compact VPHY surfaces and their stored ledge triangle data."""
    data = bytes(data)
    size, kind, count, checksum = _read(data, 'iiiI', 0)
    if size != 16 or kind != 0:
        raise PhysicsError('Expected Valve PHY16/ID0 compact surface profile')
    # No known loader compares the checksum of a legacy PHY. A model that was compiled
    # again after its PHY still works there, so the difference is reported and not refused.
    if count < 0 or count > 65536:
        raise PhysicsError('Invalid compact surface count')
    at = 16
    surfaces = []
    for i in range(count):
        surface_size, magic, version, model_type, payload_size, *drag = _read(data, 'i4sHHifffi', at)
        if magic != b'VPHY' or version != 256 or model_type != 0:
            raise PhysicsError(f'Surface {i}: unverified VPHY version/model type {version}/{model_type}')
        end = at + surface_size + 4
        if end > len(data) or surface_size < 76:
            raise PhysicsError('Truncated compact physics surface')
        base = at + 32
        legacy = _read(data, '7fIi3i', base)
        _finite(legacy[:7], 'legacy mass/inertia header')
        byte_size = legacy[7] >> 8
        if byte_size != payload_size or base + byte_size != end:
            raise PhysicsError('Compact surface payload sizes disagree')
        root = base + legacy[8]
        pending = [root]
        seen = set()
        ledges = {}
        while pending:
            node = pending.pop()
            if node in seen:
                raise PhysicsError('Cycle/duplicate reference in compact ledge tree')
            if node < base or node + 28 > end:
                raise PhysicsError('Compact tree node outside its surface')
            seen.add(node)
            right, ledge_offset, *rest = _read(data, 'ii4f4B', node)
            _finite(rest[:4], 'compact node bound')
            children = False
            if ledge_offset:
                p = node + ledge_offset
                if p < base or p + 16 > end:
                    raise PhysicsError('Compact ledge outside surface')
                points, client, flags, triangles, future = _read(data, 'iiIHH', p)
                children = bool(flags & 3)
                if triangles > 65535 or p + 16 + triangles * 16 > end:
                    raise PhysicsError('Compact triangle list outside surface')
                faces = []
                materials = []
                metadata = []
                for tri in _span(data, p + 16, triangles, 16):
                    packed, *edges = _read(data, '4I', tri)
                    faces.append(tuple(edge & 65535 for edge in edges))
                    materials.append((packed >> 24) & 127)
                    metadata.append(packed)
                nv = 1 + max((v for face in faces for v in face), default=-1)
                vertex_at = p + points
                if vertex_at < base or vertex_at + nv * 16 > end:
                    raise PhysicsError('Compact vertices outside surface')
                vertices = [_read(data, '3f', v) for v in _span(data, vertex_at, nv, 16)]
                for vertex in vertices:
                    _finite(vertex, 'compact vertex')
                ledges[p] = {
                    'vertices': vertices,
                    'triangles': faces,
                    'materials': materials,
                    'triangle_metadata': metadata,
                    'flags': flags,
                    'client_data': client,
                    'future': future,
                }
            elif right:
                children = True
            if children:
                if not right:
                    raise PhysicsError('Compact internal node lacks right child')
                pending.extend((node + right, node + 28))
        surfaces.append(
            {
                'mass_center': legacy[:3],
                'rotation_inertia': legacy[3:6],
                'radius': legacy[6],
                'ledges': list(ledges.values()),
                'tree_nodes': len(seen),
                'drag_axis_areas': drag[:3],
                'axis_map_size': drag[3],
            }
        )
        at = end
    return {
        'profile': 'valve-phy16-id0-vphy256',
        'checksum': checksum,
        'checksum_matches_model': expected_checksum is None or checksum == (expected_checksum & 0xFFFFFFFF),
        'surfaces': surfaces,
        'properties_offset': at,
        'properties': _properties(data, at),
        'size': len(data),
        'sha256': hashlib.sha256(data).hexdigest(),
        'coverage': 'stored compact vertices/triangles and mass headers; runtime semantics unverified',
        'runtime_validation': 'not performed',
    }


def ragdoll_physics(embedded, external, *, expected_checksum):
    """(the PHY of a jointed model, or None, and why a jointed one cannot be kept, or None).

    A ragdoll is how the engine moves a dead character. It is not the collision a visual-only port leaves out.
    """
    from . import shared_scripts  # noqa: F401
    from model_break_pieces import ragdoll_joints

    payloads = list(dict.fromkeys(bytes(raw) for raw in (embedded, external) if raw))
    jointed = 0
    try:
        for raw in payloads:
            jointed += bool(ragdoll_joints(raw))
        if not jointed:
            return None, None
        if len(payloads) > 1:
            raise PhysicsError('the physics in the model and the PHY file beside it disagree')
        inspect_physics(payloads[0], expected_checksum=expected_checksum)
    except (ValueError, struct.error) as exc:
        return None, f'The ragdoll could not be kept: {exc}'
    return payloads[0], None


def convert_physics(data, *, source_profile, expected_checksum=None):
    """Preserve admitted native S3 bytes; refuse unsupported cross-engine writes."""
    if source_profile == 'apex-s3-phy20-id1':
        report = parse_s3_physics(data, expected_checksum=expected_checksum)
        return bytes(data), report
    if source_profile == 'apex-s3-compatible-valve-vphy256':
        report = parse_valve_physics(data, expected_checksum=expected_checksum)
        report['native_compatibility'] = {
            'target_sha256': '40e5bc721cd50341dfce0e7d32419f21d722d56ac2f46f00c83e08f4c1d3955f',
            'model_loader': '0x1401e3cf0',
            'compact_loader': '0x14058ce80',
            'native_geometry_bridge': '0x140a8c8b0',
            'evidence_level': 'Ghidra static model-path dispatch; no game/runtime validation',
        }
        return bytes(data), report
    if source_profile == 'valve-phy16-id0-vphy256':
        parse_valve_physics(data, expected_checksum=expected_checksum)
        raise PhysicsError(
            'Valve compact physics was decoded; select explicit apex-s3-compatible-valve-vphy256 native compatibility or convert_valve_rigid_physics with explicit units/basis for the bounded rigid writer; no implicit mass/inertia or constraint rewrite was selected'
        )
    raise PhysicsError(f'Unverified physics profile: {source_profile}')


def inspect_physics(data, *, expected_checksum=None):
    """Identify only the two explicitly implemented structural header profiles."""
    header = _read(data, 'ii', 0)
    if header == (20, 1):
        return parse_s3_physics(data, expected_checksum=expected_checksum)
    if header == (16, 0):
        return parse_valve_physics(data, expected_checksum=expected_checksum)
    raise PhysicsError(f'Unverified physics header profile {header}')


def bind_s3_physics(model, data, *, source_profile='apex-s3-phy20-id1'):
    """Return new model,external PHY,report for verified native RePak linkage."""
    model = bytes(model)
    if model[:8] != b'IDST\x36\0\0\0' or len(model) < 548:
        raise PhysicsError('Expected complete S3 model header')
    declared = _read(model, 'i', 80)[0]
    if declared != len(model):
        raise PhysicsError('Model length does not match its bytes')
    if source_profile not in ('apex-s3-phy20-id1', 'apex-s3-compatible-valve-vphy256'):
        raise PhysicsError('Physics binding requires explicit native S3 or verified S3 legacy-compatibility profile')
    payload, report = convert_physics(data, source_profile=source_profile, expected_checksum=_read(model, 'I', 8)[0])
    result = bytearray(model)
    # The native model loader tests this field as an enable gate, while the
    # outer asset supplies the actual external PHY pointer. Preserve the stock
    # export's nonzero external marker rather than disabling that gate.
    struct.pack_into('<i', result, 460, -123456)
    struct.pack_into('<i', result, 476, len(payload))
    report['native_model_gate'] = {
        'offset': 460,
        'value': -123456,
        'evidence': 'S3 model loader0x1401e3cf0 requires nonzero field before processing outer PHY data',
    }
    return bytes(result), payload, report


# The following writer uses original polyhedron integration and topology code.
# Independent cooking implementation.
def _polyhedron_mass(solids):
    volume = 0.0
    first = [0.0] * 3
    second = [[0.0] * 3 for _ in range(3)]
    for solid in solids:
        for face in solid['sides']:
            for k in range(1, len(face) - 1):
                a, b, c = (solid['vertices'][i] for i in (face[0], face[k], face[k + 1]))
                cross = (b[1] * c[2] - b[2] * c[1], b[2] * c[0] - b[0] * c[2], b[0] * c[1] - b[1] * c[0])
                tetra = sum(a[i] * cross[i] for i in range(3)) / 6.0
                volume += tetra
                sums = [a[i] + b[i] + c[i] for i in range(3)]
                for i in range(3):
                    first[i] += tetra * sums[i] / 4.0
                    for j in range(3):
                        second[i][j] += tetra * (sums[i] * sums[j] + a[i] * a[j] + b[i] * b[j] + c[i] * c[j]) / 20.0
    if abs(volume) < 1e-12:
        raise PhysicsError('Convex physics volume is zero or numerically unresolved')
    center = tuple(x / volume for x in first)
    moments = [[x / volume for x in row] for row in second]
    trace = sum(moments[i][i] for i in range(3))
    inertia = tuple(tuple((trace if i == j else 0.0) - moments[i][j] for j in range(3)) for i in range(3))
    return volume, center, inertia


def _prepared_convex(vertices, faces):
    vertices = [tuple(struct.unpack('<3f', struct.pack('<3f', *v))) for v in vertices]
    for vertex in vertices:
        _finite(vertex, 'writer convex vertex')
    if not 4 <= len(vertices) <= 255:
        raise PhysicsError('Rigid convex profile requires4..255 vertices per hull')
    faces = [tuple(face) for face in faces]
    if not 4 <= len(faces) <= 255:
        raise PhysicsError('Rigid convex profile requires4..255 sides per hull')
    for face in faces:
        if (
            not 3 <= len(face) <= 32
            or len(set(face)) != len(face)
            or any(not isinstance(i, int) or i < 0 or i >= len(vertices) for i in face)
        ):
            raise PhysicsError('Invalid writer convex side indices')
    solid = {'vertices': vertices, 'sides': faces}
    volume, center, _ = _polyhedron_mass([solid])
    if volume < 0:
        faces = [tuple(reversed(f)) for f in faces]
        solid['sides'] = faces
        volume, center, _ = _polyhedron_mass([solid])
    edges = {}
    for face_index, face in enumerate(faces):
        for i, a in enumerate(face):
            b = face[(i + 1) % len(face)]
            key = tuple(sorted((a, b)))
            edges.setdefault(key, []).append((a, b, face_index))
    output_edges = []
    for key, incidence in edges.items():
        if len(incidence) != 2 or incidence[0][:2] != tuple(reversed(incidence[1][:2])):
            raise PhysicsError(f'Convex edge {key} is open, nonmanifold or inconsistently wound')
        a, b, left = incidence[0]
        right = incidence[1][2]
        output_edges.append((a, b, left, right))
    # Two stock S3 fixtures contain face nonplanarity up to2.05e-6 of hull
    # extent after stored float32 quantization. Admit that measured scale.
    extent = max(max(v[i] for v in vertices) - min(v[i] for v in vertices) for i in range(3))
    tolerance = max(1e-6, extent * 4e-6)
    distances = []
    for face in faces:
        a = vertices[face[0]]
        normal = None
        for k in range(1, len(face) - 1):
            b = vertices[face[k]]
            c = vertices[face[k + 1]]
            u = [b[i] - a[i] for i in range(3)]
            v = [c[i] - a[i] for i in range(3)]
            cross = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
            magnitude = math.sqrt(sum(x * x for x in cross))
            if magnitude > 1e-12:
                normal = tuple(x / magnitude for x in cross)
                break
        if normal is None:
            raise PhysicsError('Degenerate convex side')
        signed = lambda point: sum(normal[i] * (point[i] - a[i]) for i in range(3))
        if any(abs(signed(vertices[i])) > tolerance for i in face):
            raise PhysicsError('Nonplanar convex side')
        if any(signed(vertex) > tolerance for vertex in vertices):
            raise PhysicsError('Hull is not convex or its faces are inconsistently wound')
        distance = -signed(center)
        if distance <= 0:
            raise PhysicsError('Convex center is outside a side plane')
        distances.append(distance)
    solid['edges'] = output_edges
    solid['header'] = (*center, min(distances))
    return solid


def _rigid_properties(raw):
    import re

    if isinstance(raw, str):
        raw = raw.encode('utf8') + b'\0'
    raw = bytes(raw)
    end = raw.find(b'\0')
    if end < 0 or any(raw[end + 1 :]):
        raise PhysicsError('Rigid properties require one terminated text block and optional zero padding')
    text = raw[:end].decode('utf8', 'surrogateescape')
    tokens = []
    position = 0
    token = re.compile(r'\s*(?://[^\r\n]*|"((?:\\.|[^"\\])*)"|([{}])|([^\s{}"]+))')
    while position < len(text):
        match = token.match(text, position)
        if not match:
            if text[position:].strip():
                raise PhysicsError('Malformed rigid physics properties')
            break
        position = match.end()
        if match[1] is not None:
            tokens.append(match[1])
        elif match[2] is not None:
            tokens.append(match[2])
        elif match[3] is not None:
            tokens.append(match[3])
    blocks = []
    i = 0
    while i < len(tokens):
        name = tokens[i].casefold()
        i += 1
        if i >= len(tokens) or tokens[i] != '{':
            raise PhysicsError('Rigid properties require named top-level blocks')
        i += 1
        fields = {}
        while i < len(tokens) and tokens[i] != '}':
            key = tokens[i].casefold()
            i += 1
            if i >= len(tokens) or tokens[i] in ('{', '}'):
                raise PhysicsError('Nested/constraint physics properties are outside the rigid profile')
            value = tokens[i]
            i += 1
            if key in fields and fields[key] != value:
                raise PhysicsError('Conflicting repeated rigid property: ' + key)
            fields[key] = value
        if i >= len(tokens):
            raise PhysicsError('Unterminated physics properties block')
        i += 1
        blocks.append((name, fields))
    solids = [fields for name, fields in blocks if name == 'solid']
    if len(solids) != 1 or solids[0].get('index') != '0':
        raise PhysicsError('Rigid profile requires exactly one solid property block with index0')
    allowed = {'index', 'name', 'mass', 'surfaceprop', 'damping', 'rotdamping', 'inertia', 'volume'}
    for name, fields in blocks:
        # Break pieces are plain data for the breakable code and do not change the solid.
        if name == 'break':
            continue
        supported = (
            allowed if name == 'solid' else {'rootname', 'totalmass', 'concave'} if name == 'editparams' else None
        )
        if supported is None or not set(fields) <= supported:
            raise PhysicsError(f'Unverified rigid/constraint property block or fields: {name}')
    for key in ('mass', 'damping', 'rotdamping', 'inertia', 'volume'):
        if key in solids[0]:
            try:
                value = float(solids[0][key])
            except ValueError as exc:
                raise PhysicsError('Invalid numeric rigid property: ' + key) from exc
            if not math.isfinite(value) or value < 0:
                raise PhysicsError('Invalid numeric rigid property: ' + key)
    return raw


def write_s3_rigid_physics(solids, *, checksum, properties, upper_limit_radius=None):
    """Write one rigid compound group from explicit convex polyhedra.

    Unit-mass origin inertia, centers and minimum face-plane distances are
    derived from geometry and independently compared against46 stock hulls.
    This is the bounded rigid/no-constraint profile, not general physics parity.
    """
    if not 1 <= len(solids) <= 65536:
        raise PhysicsError('Rigid physics requires at least one convex hull')
    prepared = [_prepared_convex(s['vertices'], s['sides']) for s in solids]
    properties = _rigid_properties(properties)
    volume, center, inertia = _polyhedron_mass(prepared)
    data = bytearray(196 + 64 * len(prepared))
    group = 52
    records = 196
    struct.pack_into('<2q', data, group, records - 20, len(prepared))
    struct.pack_into('<f', data, group + 16, 1.0)
    struct.pack_into('<3f', data, group + 32, *center)
    struct.pack_into('<3f', data, group + 96, *center)
    for i, row in enumerate(inertia):
        struct.pack_into('<3f', data, group + 48 + 16 * i, *row)
    vertices = [v for solid in prepared for v in solid['vertices']]
    if upper_limit_radius is None:
        upper_limit_radius = max(math.dist(v, center) for v in vertices)
    if not math.isfinite(upper_limit_radius) or upper_limit_radius < 0 or upper_limit_radius >= 2147483648:
        raise PhysicsError('Rigid upper-limit radius does not fit native integer field')
    struct.pack_into('<i', data, group + 108, int(upper_limit_radius))
    bounds = [min(v[i] for v in vertices) for i in range(3)] + [max(v[i] for v in vertices) for i in range(3)]
    struct.pack_into('<6f', data, group + 112, *bounds)

    def append(raw):
        data.extend(b'\0' * (-len(data) % 4))
        at = len(data)
        data.extend(raw)
        return at - 20

    for i, solid in enumerate(prepared):
        vo = append(b''.join(struct.pack('<3f', *v) for v in solid['vertices']))
        so = append(b''.join(bytes(face) + b'\xff' * (32 - len(face)) for face in solid['sides']))
        eo = append(b''.join(struct.pack('<4B', *edge) for edge in solid['edges']))
        struct.pack_into(
            '<4f6q',
            data,
            records + i * 64,
            *solid['header'],
            vo,
            len(solid['vertices']),
            so,
            len(solid['sides']),
            eo,
            len(solid['edges']),
        )
    data.extend(b'\0' * (-len(data) % 4))
    properties_at = len(data)
    struct.pack_into('<iiiIi', data, 0, 20, 1, 1, checksum & 0xFFFFFFFF, properties_at)
    struct.pack_into('<4q', data, 20, 32, 1, 0, properties_at - 20)
    data.extend(properties)
    parse_s3_physics(data, expected_checksum=checksum)
    return bytes(data)


def convert_valve_rigid_physics(data, *, source_units, basis='native-ivp-to-source', expected_checksum=None):
    """Convert explicit-unit/basis VPHY256 single-group rigid/no-constraint data.

    The named basis is independently observed in the target's legacy polyhedron
    query. Callers may instead select an explicit3x3 orthonormal mapping.
    """
    if source_units not in ('metres', 'inches'):
        raise PhysicsError('Select explicit source_units metres or inches; target units are inches')
    basis_profile = 'explicit-matrix'
    if isinstance(basis, str):
        if basis != 'native-ivp-to-source':
            raise PhysicsError('Unverified named physics coordinate basis')
        basis_profile = basis
        basis = ((1.0, 0.0, 0.0), (0.0, 0.0, 1.0), (0.0, -1.0, 0.0))
    if len(basis) != 3 or any(len(row) != 3 for row in basis):
        raise PhysicsError('Select an explicit3x3 orthonormal basis')
    basis = tuple(tuple(float(v) for v in row) for row in basis)
    for row in basis:
        _finite(row, 'rigid basis')
    if any(
        abs(sum(basis[i][k] * basis[j][k] for k in range(3)) - (1.0 if i == j else 0.0)) > 1e-6
        for i in range(3)
        for j in range(3)
    ):
        raise PhysicsError('Rigid basis must be orthonormal; scale is selected through source_units')
    report = parse_valve_physics(data, expected_checksum=expected_checksum)
    if len(report['surfaces']) != 1:
        raise PhysicsError(
            'Rigid conversion currently requires one outer compact surface; joints/multiple groups need verified mapping'
        )
    surface = report['surfaces'][0]
    if surface['axis_map_size']:
        raise PhysicsError('Nonzero compact axis maps require verified target semantics')
    solids = []
    scale = 1 / 0.0254 if source_units == 'metres' else 1.0
    for ledge in surface['ledges']:
        if ledge['flags'] & 3:
            continue
        if any(ledge['materials']):
            raise PhysicsError('Nonzero per-triangle physics materials require a verified target surface mapping')
        if any(v >> 31 for v in ledge.get('triangle_metadata', [])):
            raise PhysicsError('Virtual compact triangles require verified target semantics')
        vertices = [
            tuple(scale * sum(basis[i][j] * v[j] for j in range(3)) for i in range(3)) for v in ledge['vertices']
        ]
        solids.append({'vertices': vertices, 'sides': ledge['triangles']})
    # Preserve the exact source property text bytes and trailing zero padding.
    raw = bytes(data)
    properties = raw[report['properties_offset'] :]
    output = write_s3_rigid_physics(
        solids, checksum=report['checksum'], properties=properties, upper_limit_radius=surface['radius'] * scale
    )
    result = parse_s3_physics(output, expected_checksum=report['checksum'])
    result['conversion'] = {
        'profile': 'valve-vphy256-single-group-rigid-no-constraints',
        'source_sha256': report['sha256'],
        'source_units': source_units,
        'target_units': 'inches',
        'basis_profile': basis_profile,
        'explicit_basis': basis,
        'hulls': len(solids),
        'properties_preserved': True,
        'mass_policy': 'geometry-derived unit-mass inertia about origin; original mass/inertia property text retained',
        'native_basis_evidence': '0x14058b870, ev_dce2bd461a1b6315efc6cf8d980e5fb12127f32d7a5e246d1ea34be7708ad406',
        'runtime_validation': 'not performed',
    }
    return output, result

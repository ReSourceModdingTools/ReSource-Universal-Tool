"""Read-only original source-model inspection for native-converter preflight."""

from pathlib import Path
import hashlib
import struct

from .companions import SOURCE_COMPANIONS
from .model import parse_model, embedded_companions
from .rigs import parse_skeleton, reshaped_hitboxes
from .animations import model_sequence_names, source_features_left_out
from .source_project import resolve_libraries
from .physics import inspect_physics
from .concurrency import memory_byte_budget, INT32_FORMAT_MAX
from .format_profiles import studio, studio_shift_from

MAX_FILE_BYTES = memory_byte_budget(INT32_FORMAT_MAX)
MAX_INPUT_BYTES = memory_byte_budget()
_PROFILES = {48: 'source48', 49: 'source49', 52: 'source52', 53: 'source53'}


def inspect_source_model(path, *, root=None, physics_mode=None, collision_tolerance=0.0):
    """Return JSON-ready metadata and diagnostics, without converting assets.

    ``supported`` admits the known source profile, metadata and dependency set.
    It is not an animation-channel decode, a native conversion, or a runtime
    validation claim. Explicit diagnostics retain incomplete/unsupported cases.
    """
    result = {
        'supported': False,
        'profile': None,
        'version': None,
        'role': None,
        'note': '',
        'diagnostics': [],
        'companions': [],
        'companion_details': {},
        'included_models': [],
        'embedded_geometry': {},
        'required_dependencies': [],
        'materials': [],
        'source_materials': [],
        'material_directories': [],
        'bones': 0,
        'sequences': 0,
        'animations': 0,
        'bodyparts': 0,
        'models': 0,
        'meshes': 0,
        'physics_bytes': 0,
        'physics_default': 'omit',
        'physics_preservable': False,
        'target_version': 'RMDL v54 / S3 subversion 10',
        'validation_scope': 'source metadata and dependency inspection only; no conversion or runtime validation',
    }
    total = 0
    cache = {}

    def diagnostic(code, message, severity='error'):
        result['diagnostics'].append({'code': code, 'severity': severity, 'message': str(message)})

    def read(file, *, keep_raw=False):
        nonlocal total
        file = Path(file).resolve(strict=True)
        key = str(file)
        if key not in cache:
            if not file.is_file():
                raise ValueError(f'Expected regular source file: {file}')
            size = file.stat().st_size
            if size > MAX_FILE_BYTES or total + size > MAX_INPUT_BYTES:
                raise ValueError('Source inspection exceeds the 512 MiB/file or 1 GiB aggregate input budget')
            digest = hashlib.sha256()
            seen = 0
            chunks = []
            header = b''
            with file.open('rb') as stream:
                while chunk := stream.read(1024**2):
                    if not seen:
                        header = chunk[:64]
                    seen += len(chunk)
                    if seen > size:
                        raise ValueError(f'Source changed while being inspected: {file}')
                    digest.update(chunk)
                    if keep_raw:
                        chunks.append(chunk)
            if seen != size:
                raise ValueError(f'Source changed while being inspected: {file}')
            total += size
            cache[key] = {'path': key, 'bytes': size, 'sha256': digest.hexdigest(), 'header': header}
            if keep_raw:
                cache[key]['raw'] = b''.join(chunks)
        if keep_raw and 'raw' not in cache[key]:
            # A streamed companion may now need its complete bounded structure.
            # Recheck the captured size and digest rather than trusting a later read.
            old = cache[key]
            with file.open('rb') as stream:
                raw = stream.read(old['bytes'] + 1)
            if len(raw) != old['bytes'] or hashlib.sha256(raw).hexdigest() != old['sha256']:
                raise ValueError(f'Source changed while being inspected: {file}')
            old['raw'] = raw
        return cache[key]

    def summary(record):
        return {key: record[key] for key in ('path', 'bytes', 'sha256')}

    try:
        source = Path(path).resolve(strict=True)
        record = read(source, keep_raw=True)
        data = record['raw']
        result.update(source=str(source), source_sha256=record['sha256'], source_bytes=record['bytes'])
        if len(data) < 8 or data[:4] != b'IDST':
            raise ValueError('Expected a complete IDST source-model header')
        version = struct.unpack_from('<i', data, 4)[0]
        result['version'] = version
        result['profile'] = _PROFILES.get(version)
        if version not in _PROFILES:
            raise ValueError(
                f'Source version {version} is not admitted; supported source profiles are 48, 49, 52 and 53. Version54 needs a separate explicit subversion profile'
            )
        model = parse_model(data)
        skeleton = parse_skeleton(data, version)
        labels = model_sequence_names(data)
        if len(labels) != len(set(labels)):
            raise ValueError('Duplicate source sequence labels prevent identity-preserving conversion')
        submodels = [sub for body in model.bodyparts for sub in body.models]
        meshes = [mesh for sub in submodels for mesh in sub.meshes]
        vertices = sum(mesh.vertex_count for mesh in meshes)
        result.update(
            name=model.name,
            flags=model.flags,
            bones=len(skeleton.bones),
            sequences=len(labels),
            sequence_names=labels,
            animations=model.local_animations,
            bodyparts=len(model.bodyparts),
            models=len(submodels),
            meshes=len(meshes),
            source_vertices=vertices,
            skin_families=len(model.skins),
            skin_slots=len(model.skins[0]) if model.skins else 0,
            source_materials=list(model.materials),
            material_directories=list(model.material_dirs),
            has_vertex_color=bool(model.flags & 0x1000000),
            has_uv2=bool(model.flags & 0x2000000),
            draw_family='rgdc' if model.flags & 0x10 else 'sknp',
            role='model' if vertices else 'animation-library',
        )
        if result['role'] == 'model' and version in (52, 53) and physics_mode != 'omit':
            from .collision import source_tree_fields

            fields = source_tree_fields(data)
            counts = struct.unpack_from('<3i', data, fields + 4) if fields is not None else (0, 0, 0)
            result['per_triangle_collision_counts'] = dict(zip(('nodes', 'leaves', 'vertices'), counts))
            if any(counts):
                from .collision_bvh2 import parse_source_bvh2, decode_source_bvh2

                decoded = decode_source_bvh2(parse_source_bvh2(data))
                result['per_triangle_collision_requires_mapping'] = True
                result['per_triangle_collision_triangles'] = len(decoded.triangles)
                diagnostic(
                    'explicit_bvh2_target_query_mapping',
                    'Verified Source per-triangle geometry requires target surface mapping; Apex native query tolerances and hit ordering apply',
                    'warning',
                )
            if version == 53:
                from .collision import parse_source53_collision

                convex = parse_source53_collision(data, position_tolerance=collision_tolerance)
                result['convex_collision_sections'] = len(convex.sections)
                result['convex_collision_requires_mapping'] = bool(convex.sections)
                if convex.sections:
                    diagnostic(
                        'explicit_convex_collision_mapping',
                        'Model conversion requires an explicit target surface-ID/query mapping and convex position tolerance; source collision is never silently omitted',
                        'warning',
                    )
        controllers = struct.unpack_from('<i', data, studio('bonecontroller_count', version))[0]
        result['bone_controllers'] = controllers
        if controllers:
            diagnostic(
                'left_out',
                f'Left out {controllers} bone controllers: game code turns these bones in Source games. They keep their rest pose.',
                'warning',
            )
        from .material_search import model_material_names

        absent = []
        result['materials'] = model_material_names(model, source, root=root, absent=absent)
        if absent:
            diagnostic(
                'left_out',
                f"No material file was found for {', '.join(dict.fromkeys(absent))}. Add the materials folder of the model, or port the materials separately.",
                'warning',
            )
        for note in (*model.left_out, *skeleton.left_out, *source_features_left_out(data)):
            diagnostic('left_out', note, 'warning')
        if turned := reshaped_hitboxes(data):
            diagnostic(
                'left_out',
                f'{turned} hitboxes are turned boxes or capsules. Apex Season 3 has only straight boxes, so each became the box around it.',
                'warning',
            )
        embedded = embedded_companions(data)
        offsets = struct.unpack_from('<4i', data, 0x1AC) if version == 53 else (0, 0, 0, 0)
        physics = []
        for kind, offset in zip(('vtx', 'vvd', 'vvc', 'physics'), offsets):
            raw = embedded.get(kind)
            if raw:
                info = {
                    'storage': 'embedded',
                    'offset': offset,
                    'bytes': len(raw),
                    'sha256': hashlib.sha256(raw).hexdigest(),
                }
                if kind == 'physics':
                    physics.append(info)
                else:
                    result['embedded_geometry'][kind] = info
        physical = []
        for kind, suffixes in SOURCE_COMPANIONS:
            candidates = []
            for suffix in suffixes:
                file = source.with_suffix(suffix)
                if file.is_file():
                    item = summary(read(file))
                    candidates.append(item)
                    physical.append(item['path'])
            if not candidates:
                continue
            result['companion_details'][kind] = candidates
            if len({item['sha256'] for item in candidates}) > 1:
                diagnostic(
                    'ambiguous_companion',
                    f'Ambiguous {kind} companions have different bytes; select one authoritative source',
                )
            if kind == 'physics':
                physics.extend({'storage': 'external', **item} for item in candidates if item['bytes'])
        if result['role'] == 'model':
            required = ['vtx', 'vvd'] + (['vvc'] if model.flags & 0x3000000 else [])
            for kind in required:
                if kind not in result['companion_details'] and kind not in result['embedded_geometry']:
                    diagnostic(
                        'missing_geometry_companion',
                        f'The .{kind} file of the model is missing. Put it in the same folder as the .mdl file.',
                    )
        selected = {}
        for kind in ('vtx', 'vvd', 'vvc'):
            external = result['companion_details'].get(kind, [])
            if kind == 'vvc' and not model.flags & 0x3000000:
                # The model declares no colors and no second UV set, so nothing reads this file. It can be of another compile.
                if external:
                    diagnostic('unused_geometry_companion', 'The model does not declare the VVC beside it', 'info')
                continue
            if external:
                selected[kind] = {'storage': 'external', **external[0]}
                stored = result['embedded_geometry'].get(kind)
                if stored and external[0]['sha256'] != stored['sha256']:
                    diagnostic(
                        'external_geometry_override',
                        f'External {kind.upper()} differs from embedded data and is selected by the native adapter companion policy',
                        'info',
                    )
            elif kind in result['embedded_geometry']:
                selected[kind] = result['embedded_geometry'][kind]
        result['selected_geometry'] = selected
        geometry_lods = {}
        for kind, item in selected.items():
            if item['storage'] == 'external':
                header = cache[item['path']]['header']
            else:
                header = embedded[kind][:64]
            size = item['bytes']
            try:
                if kind == 'vtx':
                    if len(header) < 36 or struct.unpack_from('<i', header, 0)[0] != 7:
                        raise ValueError('Expected a complete version7 VTX header')
                    checksum, lods = struct.unpack_from('<Ii', header, 16)
                    count, at = struct.unpack_from('<2i', header, 28)
                    if count < 0 or at < 0 or at + count * 8 > size:
                        raise ValueError('VTX bodypart table exceeds its input extent')
                else:
                    minimum = 64 if kind == 'vvd' else 56
                    magic = b'IDSV' if kind == 'vvd' else b'IDCV'
                    version_expected = 4 if kind == 'vvd' else 1
                    if (
                        len(header) < minimum
                        or header[:4] != magic
                        or struct.unpack_from('<i', header, 4)[0] != version_expected
                    ):
                        raise ValueError(f'Expected a complete {magic.decode()} version{version_expected} header')
                    checksum, lods = struct.unpack_from('<Ii', header, 8)
                    count = struct.unpack_from('<i', header, 16)[0]
                    if count < 0 or count != vertices:
                        raise ValueError(
                            f'{kind.upper()} root vertex count {count} differs from model mesh total {vertices}'
                        )
                    if kind == 'vvd':
                        fixes, fix_at, vert_at, tan_at = struct.unpack_from('<4i', header, 48)
                        if (
                            min(fixes, fix_at, vert_at, tan_at) < 0
                            or fix_at + fixes * 12 > size
                            or vert_at + count * 48 > size
                            or tan_at + count * 16 > size
                        ):
                            raise ValueError('VVD vertex/tangent/fixup tables exceed the input extent')
                    else:
                        colors, uv2 = struct.unpack_from('<2i', header, 48)
                        if (model.flags & 0x1000000 and (colors < 0 or colors + count * 4 > size)) or (
                            model.flags & 0x2000000 and (uv2 < 0 or uv2 + count * 8 > size)
                        ):
                            raise ValueError('VVC color/UV2 arrays exceed the input extent')
                if checksum != model.checksum:
                    raise ValueError(f'{kind.upper()} checksum differs from source model')
                if not 1 <= lods <= 8:
                    raise ValueError(f'{kind.upper()} LOD count is outside 1..8')
                geometry_lods[kind] = lods
            except (ValueError, struct.error) as error:
                diagnostic('invalid_geometry_header', f'{kind}: {error}')
        if len(set(geometry_lods.values())) > 1:
            diagnostic('geometry_lod_mismatch', 'Geometry companion LOD counts disagree')
        result['lods'] = geometry_lods.get('vtx', geometry_lods.get('vvd', 0))
        result['physics_sections'] = physics
        result['physics_bytes'] = sum(item['bytes'] for item in physics)
        result['physics_requires_explicit_policy'] = bool(result['physics_bytes'])
        if physics:
            compatible = True
            for item in physics:
                try:
                    raw = (
                        read(item['path'], keep_raw=True)['raw']
                        if item['storage'] == 'external'
                        else embedded['physics']
                    )
                    report = inspect_physics(raw, expected_checksum=model.checksum)
                    item['profile'] = report['profile']
                    item['preservation_profile'] = (
                        'apex-s3-compatible-valve-vphy256'
                        if report['profile'] == 'valve-phy16-id0-vphy256'
                        else report['profile']
                    )
                    item['preservable'] = True
                    item['compatibility_evidence'] = {
                        'target_sha256': '40e5bc721cd50341dfce0e7d32419f21d722d56ac2f46f00c83e08f4c1d3955f',
                        'model_loader': '0x1401e3cf0',
                        'scope': 'static native loader dispatch and bounded structure/checksum validation; no gameplay validation',
                    }
                except (ValueError, struct.error) as error:
                    compatible = False
                    item['preservable'] = False
                    item['diagnostic'] = str(error)
                    diagnostic('unverified_physics_payload', error, 'warning')
            if len({item['sha256'] for item in physics}) > 1:
                compatible = False
                diagnostic(
                    'conflicting_physics_payloads',
                    'Embedded and external physics disagree; explicit preservation requires one authoritative payload',
                    'warning',
                )
            result['physics_preservable'] = compatible
            diagnostic(
                'physics_requires_policy',
                f"Contains {result['physics_bytes']} source physics bytes. Select explicit byte-preserving native compatibility or visual-only omission; compatibility admission is {compatible}",
                'warning',
            )
        try:
            absent_libraries = []
            libraries = resolve_libraries(source, root=root, absent=absent_libraries)
            for name in absent_libraries:
                diagnostic(
                    'left_out',
                    f'The animations of {name} are left out: the file is not in the folder of the model. Add it and port again to have them.',
                    'warning',
                )
            for identity, file in libraries.items():
                item = summary(read(file))
                result['included_models'].append({'identity': identity, **item})
                physical.append(item['path'])
                ani = Path(file).with_suffix('.ani')
                if ani.is_file():
                    ani_record = summary(read(ani))
                    physical.append(ani_record['path'])
                    result.setdefault('included_animation_companions', []).append({'identity': identity, **ani_record})
        except (OSError, ValueError) as error:
            diagnostic('library_resolution_failed', error)
        result['companions'] = list(dict.fromkeys(physical))
        diagnostic('conversion_not_executed', result['validation_scope'], 'info')
        result['supported'] = not any(row['severity'] == 'error' for row in result['diagnostics'])
        kind = 'Animation file' if result['role'] == 'animation-library' else 'Model'
        result['note'] = f"{kind} with {result['bones']} bones and {result['sequences']} animations."
    except (OSError, ValueError, UnicodeError, struct.error) as error:
        diagnostic('invalid_or_unsupported_source', error)
    if not result['supported']:
        result['note'] = '; '.join(row['message'] for row in result['diagnostics'] if row['severity'] == 'error')
    return result


def inspect_native_s3_geometry(filename, *, vg_path=None, compare_source=None):
    """Inspect the existing original VG1 codec and optionally compare source53 LODs.

    This never converts or modifies an asset. Native loader/input-layout evidence
    describes the serialized contract, not the actual bound GPU draw state.
    """
    from .input_files import read_input
    from .binary import Reader, FormatError
    from .geometry_validation import validate_vg
    from .geometry import parse_vvd, parse_vtx, build_geometry
    import math

    model_path = Path(filename).resolve(strict=True)
    model_bytes = read_input(model_path)
    if len(model_bytes) < 256 or model_bytes[:4] != b'IDST' or struct.unpack_from('<I', model_bytes, 4)[0] != 54:
        raise FormatError('Native geometry inspection requires an explicit S3 IDST54 RMDL')
    skeleton = parse_skeleton(model_bytes, 54)
    bones = len(skeleton.bones)
    vg_path = Path(vg_path).resolve(strict=True) if vg_path else model_path.with_suffix('.vg')
    data = read_input(vg_path)
    r = Reader(data)
    _, _, _, length, *pairs = r.unpack('4s3I18Q', 0)
    mesh_at, mesh_count = pairs[2:4]
    if not mesh_count or mesh_count > 65535:
        raise FormatError('Native VG has no bounded mesh table')
    flags = r.unpack('Q', mesh_at)[0]
    packed_positions = (flags & 3) == 2
    frame = 'float32' if flags & 0xF00 == 0x900 else 'packed'
    validation = validate_vg(
        data,
        bones,
        resident_padding=len(data) > length,
        native_skin=True,
        packed_positions=packed_positions,
        normal_tangent_profile=frame,
    )
    index_at, index_count = pairs[4:6]
    vertex_at, vertex_bytes = pairs[6:8]
    lod_at, lod_count = pairs[12:14]
    source_lods = None
    source_sha = None
    if compare_source:
        source_bytes = read_input(compare_source)
        source = parse_model(source_bytes)
        if source.version != 53:
            raise FormatError('Comparison requires a source53 model')
        embedded = embedded_companions(source_bytes)
        if not {'vvd', 'vtx'} <= set(embedded):
            raise FormatError('Source53 embedded geometry is absent')
        vertices = parse_vvd(
            embedded['vvd'],
            source.checksum,
            embedded.get('vvc'),
            colors=bool(source.flags & 0x1000000),
            uv2=bool(source.flags & 0x2000000),
        )
        source_lods = build_geometry(source, vertices, parse_vtx(embedded['vtx'], source.checksum, source_version=53))
        source_sha = hashlib.sha256(source_bytes).hexdigest()
        if len(source_lods) != lod_count:
            raise FormatError('Source and target LOD counts differ')
    rows = []
    total_vertices = 0
    all_exact = True
    for level in range(lod_count):
        first, count, switch = r.unpack('HHf', lod_at + level * 8)
        if source_lods is not None and count != len(source_lods[level].meshes):
            raise FormatError('Source and target LOD mesh counts differ')
        for local in range(count):
            flags, *fields = r.unpack('Q16i', mesh_at + (first + local) * 72)
            vo, stride, n, _, _, _, io, indices, *_ = fields
            total_vertices += n
            if total_vertices > 2000000:
                raise FormatError('Geometry inspection exceeds two million vertices')
            positions = []
            uvs = []
            colors = []
            position_bytes = 8 if packed_positions else 12
            normal_offset = position_bytes + (8 if bones > 1 else 0)
            uv_offset = normal_offset + (12 if frame == 'float32' else 4) + (4 if flags & 0x10 else 0)
            for index in range(n):
                at = vertex_at + vo + index * stride
                if packed_positions:
                    q = r.unpack('Q', at)[0]
                    position = (
                        (q & 0x1FFFFF) / 1024 - 1024,
                        ((q >> 21) & 0x1FFFFF) / 1024 - 1024,
                        (q >> 42) / 1024 - 2048,
                    )
                else:
                    position = r.unpack('3f', at)
                if not all(math.isfinite(x) for x in position):
                    raise FormatError('Nonfinite target position')
                positions.append(position)
                uvs.append(r.unpack('2f', at + uv_offset))
                if flags & 0x10:
                    colors.append(bytes(r.unpack('4B', at + normal_offset + (12 if frame == 'float32' else 4))))
            row = dict(
                lod=level,
                mesh=first + local,
                vertex_flags=hex(flags),
                stride=stride,
                vertices=n,
                indices=indices,
                vertex_byte_offset=vo,
                normal_byte_offset=normal_offset,
                uv0_byte_offset=uv_offset,
                position_format='packed21-21-22' if packed_positions else 'float3',
                normal_tangent_profile=frame,
                has_color=bool(flags & 0x10),
                has_uv2=bool(flags & 0x200000000),
                skin_stream=bones > 1,
                positions_sha256=hashlib.sha256(b''.join(struct.pack('<3f', *p) for p in positions)).hexdigest(),
                bounds=(
                    ([min(p[k] for p in positions) for k in range(3)], [max(p[k] for p in positions) for k in range(3)])
                    if n
                    else None
                ),
                uv0_bounds=(
                    ([min(p[k] for p in uvs) for k in range(2)], [max(p[k] for p in uvs) for k in range(2)])
                    if n
                    else None
                ),
            )
            row['lod_switch_point'] = switch
            if colors:
                row['vertex_rgba_sha256'] = hashlib.sha256(b''.join(colors)).hexdigest()
                row['vertex_alpha_range'] = [min(c[3] for c in colors), max(c[3] for c in colors)]
            if source_lods is not None:
                source_mesh = source_lods[level].meshes[local]
                if n != len(source_mesh.vertices) or indices != len(source_mesh.indices):
                    raise FormatError('Source and target vertex/index counts differ')
                target_indices = [r.u16(index_at + (io + i) * 2) for i in range(indices)]
                if target_indices != source_mesh.indices:
                    raise FormatError('Source and target indices differ')
                error = max(
                    (abs(a - b) for p, v in zip(positions, source_mesh.vertices) for a, b in zip(p, v.position)),
                    default=0,
                )
                uv_error = max(
                    (abs(a - b) for p, v in zip(uvs, source_mesh.vertices) for a, b in zip(p, v.uv)), default=0
                )
                source_colors = [v.color for v in source_mesh.vertices]
                has_source_color = any(c is not None for c in source_colors)
                color_exact = colors == source_colors if has_source_color else not colors
                switch_exact = switch == source_lods[level].switch_point
                row.update(
                    source_positions_exact=error == 0,
                    source_uv0_exact=uv_error == 0,
                    source_indices_exact=True,
                    source_vertex_rgba_exact=color_exact,
                    source_lod_switch_exact=switch_exact,
                    source_lod_switch_point=source_lods[level].switch_point,
                    maximum_position_error=error,
                    maximum_uv0_error=uv_error,
                )
                all_exact = all_exact and error == 0 and uv_error == 0 and color_exact and switch_exact
            rows.append(row)
    return dict(
        schema='resource-native-s3-geometry-inspection-v1',
        model=str(model_path),
        model_sha256=hashlib.sha256(model_bytes).hexdigest(),
        vg=str(vg_path),
        vg_sha256=hashlib.sha256(data).hexdigest(),
        bones=bones,
        validation=validation,
        meshes=rows,
        source_sha256=source_sha,
        source_geometry_exact=all_exact if source_lods is not None else None,
        files_modified=False,
        target_emitted=False,
        runtime_verified=False,
        native_input_layout_evidence='S3 1404184D0; VG forwarding140455050; actual GPU bindings require a draw capture',
    )


def inspect_source_geometry(filename):
    """Original source codecs, bounded bad-normal/index usage diagnostics only."""
    import hashlib, math, struct
    from pathlib import Path
    from .input_files import read_input
    from .model import parse_model, embedded_companions
    from .geometry import parse_vvd, parse_vtx, build_geometry, GeometryError

    data = read_input(filename)
    model = parse_model(data)
    if model.version != 53:
        raise GeometryError('Embedded geometry diagnostics require Source53')
    embedded = embedded_companions(data)
    if not {'vvd', 'vtx'} <= set(embedded):
        raise GeometryError('Source53 embedded VTX/VVD spans are required')
    vertices = parse_vvd(
        embedded['vvd'],
        model.checksum,
        embedded.get('vvc'),
        colors=bool(model.flags & 0x1000000),
        uv2=bool(model.flags & 0x2000000),
    )
    topology = parse_vtx(embedded['vtx'], model.checksum, source_version=53)
    lods = build_geometry(model, vertices, topology)
    vvd_base = struct.unpack_from('<i', data, 0x1B0)[0]
    # A separate logical-index walk makes the source fixup/VTX provenance
    # reviewable without assuming that emitted vertex order is physical order.
    from bisect import bisect_right

    if len(vertices.fixups) > 1000000:
        raise GeometryError('Fixup audit exceeds one million source ranges')
    vert_at = struct.unpack_from('<i', embedded['vvd'], 56)[0]
    lod_mesh_bases = {}
    for level in range(topology.lod_count):
        base = 0
        entries = {}
        for b, body in enumerate(model.bodyparts):
            for m, submodel in enumerate(body.models):
                for k, mesh in enumerate(submodel.meshes):
                    entries[(b, m, k)] = base
                    base += mesh.lod_counts[level]
        lod_mesh_bases[level] = entries
    lod_intervals = {}
    for level in range(topology.lod_count):
        ends = []
        ranges = []
        total = 0
        for index, (minimum_lod, first, count) in enumerate(vertices.fixups):
            if minimum_lod >= level and count:
                ranges.append((total, first, index))
                total += count
                ends.append(total)
        lod_intervals[level] = (ends, ranges)

    def audit_vertex(level, path, output_index, vertex):
        b, m, k = path
        groups = topology.bodyparts[b][m][level].meshes[k]
        first = 0
        for group_index, group in enumerate(groups):
            if output_index < first + len(group.vertex_ids):
                local = output_index - first
                original = group.vertex_ids[local]
                logical = lod_mesh_bases[level][path] + original
                if vertices.fixups:
                    ends, ranges = lod_intervals[level]
                    at = bisect_right(ends, logical)
                    if at >= len(ranges):
                        raise GeometryError('Independent source fixup audit escapes LOD ranges')
                    logical_first, physical_first, fixup = ranges[at]
                    physical = physical_first + logical - logical_first
                else:
                    physical = logical
                    fixup = None
                offset = vert_at + physical * 48 + 28
                raw = embedded['vvd'][offset : offset + 12]
                if len(raw) != 12:
                    raise GeometryError('Source normal audit escapes VVD array')
                matches = (
                    physical == vertex.source_vertex_index
                    and offset == vertex.source_normal_offset
                    and struct.unpack('<3f', raw) == vertex.normal
                )
                if not matches:
                    raise GeometryError('Independent VTX/fixup/raw-normal audit disagrees with decoder')
                return dict(
                    strip_group=group_index,
                    strip_group_vertex=local,
                    original_mesh_vertex_id=original,
                    mesh_lod_base=lod_mesh_bases[level][path],
                    logical_lod_vertex=logical,
                    fixup_row=fixup,
                    physical_vvd_vertex=physical,
                    raw_normal_hex=raw.hex(),
                    raw_vertex_hex=embedded['vvd'][offset - 28 : offset + 20].hex(),
                    chain_matches_parser=True,
                )
            first += len(group.vertex_ids)
        raise GeometryError('Diagnostic output vertex escapes source VTX strip groups')

    raw_zero = [i for i, v in enumerate(vertices.vertices) if all(x == 0 for x in v.normal)]
    rows = []
    total_vertices = total_triangles = bad_count = 0
    retained = 0
    for level, lod in enumerate(lods):
        for mesh_index, mesh in enumerate(lod.meshes):
            total_vertices += len(mesh.vertices)
            total_triangles += len(mesh.indices) // 3
            if total_vertices > 2000000 or total_triangles > 4000000:
                raise GeometryError('Geometry diagnostics exceed bounded vertex/triangle work')
            bad = {}
            for i, vertex in enumerate(mesh.vertices):
                magnitude = math.hypot(*vertex.normal)
                if magnitude < 1e-12 or abs(magnitude - 1) > 0.01:
                    bad_count += 1
                    if retained < 64:
                        bad[i] = {
                            'output_vertex': i,
                            'source_vvd_vertex': vertex.source_vertex_index,
                            'source_normal_vvd_offset': vertex.source_normal_offset,
                            'source_normal_file_offset': (
                                None if vertex.source_normal_offset is None else vvd_base + vertex.source_normal_offset
                            ),
                            'normal': list(vertex.normal),
                            'length': magnitude,
                            'position': list(vertex.position),
                            'tangent': list(vertex.tangent),
                            'uv': list(vertex.uv),
                            'index_references': 0,
                            'nondegenerate_triangles': 0,
                            'degenerate_triangles': 0,
                            'triangle_samples': [],
                            'source_index_audit': audit_vertex(level, mesh.source_path, i, vertex),
                        }
                        retained += 1
            bad_indices = set(bad)
            for at in range(0, len(mesh.indices), 3):
                tri = mesh.indices[at : at + 3]
                involved = set(tri) & bad_indices
                if not involved:
                    continue
                if len(tri) != 3 or any(not 0 <= i < len(mesh.vertices) for i in tri):
                    raise GeometryError('Diagnostic mesh triangle index is invalid')
                positions = [mesh.vertices[i].position for i in tri]
                u = [positions[1][k] - positions[0][k] for k in range(3)]
                v = [positions[2][k] - positions[0][k] for k in range(3)]
                cross = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
                area = math.hypot(*cross)
                for i in involved:
                    row = bad[i]
                    row['index_references'] += tri.count(i)
                    row['nondegenerate_triangles' if area > 0 else 'degenerate_triangles'] += 1
                    if len(row['triangle_samples']) < 8:
                        row['triangle_samples'].append(
                            {
                                'triangle': at // 3,
                                'indices': list(tri),
                                'positions': [list(p) for p in positions],
                                'twice_area': area,
                            }
                        )
            if bad:
                rows.append(
                    {
                        'lod': level,
                        'mesh': mesh_index,
                        'source_mesh': list(mesh.source_path),
                        'bad_normal_vertices': list(bad.values()),
                    }
                )
    return {
        'schema': 'resource-source-geometry-inspection-v1',
        'source': str(Path(filename).resolve()),
        'source_sha256': hashlib.sha256(data).hexdigest(),
        'source_version': 53,
        'vvd_lod_counts': list(vertices.lod_counts),
        'vvd_fixup_count': len(vertices.fixups),
        'vvd_fixup_rows': [[*x] for x in vertices.fixups[:4096]],
        'vvd_fixup_rows_truncated': len(vertices.fixups) > 4096,
        'vvd_vertex_data_offset': vert_at,
        'raw_zero_normal_physical_count': len(raw_zero),
        'raw_zero_normal_physical_indices': raw_zero[:64],
        'vertices': total_vertices,
        'triangles': total_triangles,
        'bad_normal_vertices': bad_count,
        'retained_bad_normal_vertices': retained,
        'rows': rows,
        'source_modified': False,
        'target_emitted': False,
        'semantics': 'Direct original VTX/VVD decode and exact indexed-triangle area only; no normal fallback, triangle removal or engine parity inferred.',
    }

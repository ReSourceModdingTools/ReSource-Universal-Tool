"""Original experimental physical-world native component adapter.

This is a transport for verified native tree components, NOT a BSP collider.
Source contact/bevel behavior is retained in the pinned source IR, not claimed
equivalent to target-native-query. Unresolved brushes and props block assembly.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import hashlib
import json
import math
from pathlib import Path
import struct
import sys
from collections import Counter

from map_rebuild_collision_provider import (
    SurfaceProperty,
    encode_bvh_table,
    encode_triangle_tree,
    encode_convex_tree,
    decode_convex_leaf,
)

PROFILE = 's3-world-tricoll-target-native-query-experimental-v1'
# Native BVH node: 3 axes x (4 lane minima, 4 lane maxima) int16, then 4 u32 lane words.
_NODE = struct.Struct('<24h4I')
# Per-process shared inputs, installed by _init_collision_batch in pool workers.
_worker_inputs = None
MAX_BYTES = (1 << 64) - 1
# The transport header stores the metadata length as a u32 ('<I'): that field
# width is the real format maximum.
MAX_METADATA = 0xFFFFFFFF


def derive_surface_mapping(
    scene, export_manifest, catalog_path, target_flags, *, material_root=None, engine_profile='apex-s3'
):
    """Resolve native-export physical names against a portable target catalog.

    The manifest locates actual JSON artifacts; its copied field values are not
    trusted. Unknown providers and distinct secondary surfaces stay blocked.
    """
    _integer(target_flags, -32768, 32767, 'experimental target surface flags')

    def read(path):
        path = Path(path)
        data = path.read_bytes()
        return json.loads(data), hashlib.sha256(data).hexdigest(), len(data)

    rows, manifest_sha, _ = read(export_manifest)
    catalog, catalog_sha, _ = read(catalog_path)
    if not isinstance(rows, list):
        raise ValueError('Native material export manifest must be a row list')
    payload = catalog.get('payload', {})
    if (
        catalog.get('kind') != 'resource-surface-cache'
        or engine_profile not in ('apex-s3', 'titanfall2')
        or payload.get('engine_profile') != engine_profile
        or (engine_profile == 'titanfall2' and payload.get('id_policy') != 'native-registration')
    ):
        raise ValueError('Expected resolved portable surface catalog for ' + engine_profile)

    def ascii_name(name):
        if not isinstance(name, str) or not name or len(name) > 4096:
            raise ValueError('Invalid native surface/material name')
        return ''.join(chr(ord(c) + 32) if 'A' <= c <= 'Z' else c for c in name).replace('\\', '/')

    names = {}
    for name, value in catalog.get('payload', {}).get('surfaces', {}).items():
        key = ascii_name(name)
        if key in names:
            raise ValueError('Ambiguous native surface catalog alias')
        names[key] = (_integer(value, 0, 255, 'cached native surface ID'), name)
    if not names:
        raise ValueError('Empty target surface catalog')
    material_key = ascii_name
    if material_root is not None:
        from universal_map_tf2_materials import surface, read_vmt

        material_key = surface
    providers = {}
    total = 0
    for row in rows:
        if not isinstance(row, dict) or not isinstance(row.get('source'), str):
            raise ValueError('Native material provider path required')
        path = Path(row['source']).resolve()
        if material_root is not None and path.suffix.lower() == '.vmt':
            key = material_key(path.relative_to(material_root / 'materials').as_posix())
            _, fields = read_vmt(material_root, path)
            size = path.stat().st_size
            sha = hashlib.sha256(path.read_bytes()).hexdigest()
            primary, secondary = fields.get('$surfaceprop'), fields.get('$surfaceprop2')
        else:
            material, sha, size = read(path)
            if (material.get('version'), material.get('headerBytes')) not in ((12, 208), (15, 256)) or not isinstance(
                material.get('nativeHeaderHex'), str
            ):
                raise ValueError('Native MATL export identity/header required')
            key = material_key(material.get('name'))
            primary, secondary = material.get('surfaceProp'), material.get('surfaceProp2')
        total += size
        if total > (1 << 64) - 1:
            raise ValueError('Material provider aggregate budget exceeded')
        record = dict(path=str(path), sha256=sha, primary=primary, secondary=secondary)
        if key in providers and providers[key]['sha256'] != sha:
            raise ValueError('Ambiguous duplicate physical material providers')
        providers.setdefault(key, record)
    mapped = []
    unresolved = []
    for surface in scene.surfaces:
        provider = providers.get(material_key(surface.material_name))
        reason = None
        native = None
        if provider is None:
            reason = 'No native material export provider'
        elif not provider['primary']:
            reason = 'Native physical surface name is empty'
        elif provider['secondary'] and ascii_name(provider['secondary']) != ascii_name(provider['primary']):
            reason = 'Distinct secondary physical surface needs contact-dependent mapping'
        else:
            native = names.get(ascii_name(provider['primary']))
            if native is None:
                reason = 'Native physical surface name absent from target catalog'
        if reason:
            unresolved.append(
                dict(
                    source_index=surface.index, source_material=surface.material_name, reason=reason, provider=provider
                )
            )
        else:
            mapped.append(
                dict(
                    source_index=surface.index,
                    source_material=surface.material_name,
                    target_flags=target_flags,
                    source=provider['primary'],
                    target=native[1],
                    method='exact',
                    distance=0.0,
                    target_surface_id=native[0],
                    target_surface_name=native[1],
                    provider=provider,
                )
            )
    return dict(
        profile=PROFILE,
        target_catalog_sha256=catalog_sha,
        surfaces=mapped,
        unresolved_surfaces=unresolved,
        export_manifest_sha256=manifest_sha,
        flags_policy='explicit caller-selected target-native-query flags; '
        'source side/contact flags retained separately',
    )


def _physical_catalog(catalog, role):
    ids = catalog['surfaces']
    if not ids:
        raise ValueError(f'Empty {role} surface catalog')
    names = {name.casefold(): name for name in ids}
    default = min(ids, key=ids.get)
    definitions = {
        name.casefold(): {p['key'].casefold(): p['value']['text'].casefold() for p in props if 'text' in p['value']}
        for name, props in catalog['material_definitions'].items()
    }
    profiles = {}
    for key in names:
        # A derived material overrides its base, then the engine defaults.
        values = {}
        seen = set()
        parent = key
        while parent in definitions and parent not in seen:
            seen.add(parent)
            fields = definitions[parent]
            values = fields | values
            parent = fields.get('base', default.casefold())
        profiles[key] = values
    return names, profiles, default.casefold()


def _physical_distance(left, right):
    # Relative differences keep density from overwhelming unitless coefficients.
    terms = []
    for key in ('density', 'friction', 'elasticity'):
        if key in left and key in right:
            try:
                a, b = float(left[key]), float(right[key])
            except ValueError:
                continue
            if math.isfinite(a) and math.isfinite(b):
                terms.append((a - b) / (max(abs(a), abs(b)) or 1))
    for key in ('gamematerial', 'impacthard', 'impactsoft'):
        if key in left and key in right:
            terms.append(int(left[key] != right[key]))
    return math.hypot(*terms)


def resolve_surface_mapping(scene, mapping, source, target, flags):
    """Complete an export mapping using verified portable catalogs and source contacts."""
    names, profiles, default = _physical_catalog(source, 'source')
    targets, physical, _ = _physical_catalog(target, 'target')
    ids = target['surfaces']
    contacts = Counter()
    for group in (getattr(scene, 'bindings', ()), *getattr(scene, 'inline_bindings', ())):
        for binding in group:
            if binding.kind == 0:
                contacts.update(p.source_material for p in scene.brush_planes(binding.source_index))
            elif binding.kind == 2:
                material, count = struct.unpack_from('<H2xH', scene.tables[0x45], binding.source_index * 44 + 4)
                contacts[material] += count

    def material_class(key):
        props = profiles.get(key, physical.get(key, {}))
        return props.get('gamematerial') or props.get('impacthard') or key

    # Only unambiguous contacts vote. Blend weights are absent from the source IR.
    votes = Counter()
    classes = Counter()
    rows = mapping['surfaces']
    for row in rows + mapping['unresolved_surfaces']:
        provider = row['provider'] or {}
        key = (provider.get('primary') or '').casefold()
        if not key or (provider.get('secondary') or key).casefold() != key:
            continue
        count = contacts[row['source_index']]
        votes[key] += count
        classes[material_class(key)] += count
    for row in mapping['unresolved_surfaces']:
        provider = row['provider'] or {}
        candidates = list(
            dict.fromkeys(value.casefold() for value in (provider.get('primary'), provider.get('secondary')) if value)
        )
        known = [k for k in candidates if k in profiles or k in targets]
        contact = len(candidates) > 1
        if known:
            key = max(known, key=lambda k: (classes[material_class(k)], votes[k]))
        else:
            key = default
            row['baseline_source_id'] = source['surfaces'][names[key]]
        if contact:
            row['class_contacts'] = {k: classes[material_class(k)] for k in known}
        props = profiles.get(key, physical.get(key))
        dest = (
            key
            if known and key in targets
            else min(targets, key=lambda k: (_physical_distance(props, physical[k]), ids[targets[k]]))
        )
        name = targets[dest]
        row.update(
            source=names.get(key, targets.get(key)),
            target=name,
            method='contact-dominant' if contact else 'nearest-physical',
            distance=_physical_distance(props, physical[dest]),
            target_flags=flags,
            target_surface_id=ids[name],
            target_surface_name=name,
            contacts=contacts[row['source_index']],
        )
        rows.append(row)
    rows.sort(key=lambda row: row['source_index'])
    mapping['unresolved_surfaces'] = []
    mapping['source_catalog_sha256'] = source['cache']['sha256']


def _integer(value, low, high, label):
    if type(value) is not int or not low <= value <= high:
        raise ValueError('Invalid explicit ' + label)
    return value


def analyze_brush_components(scene, mapping, source_indices=None):
    """Bounded physical-brush capability analysis without rebuilding tricolls."""
    surfaces = surface_mapping(scene, mapping)
    rows = []
    if source_indices is not None:
        available = {b.source_index for b in scene.bindings if b.kind == 0}
        if (
            not isinstance(source_indices, (list, tuple))
            or not source_indices
            or any(type(i) is not int or i not in available for i in source_indices)
            or len(set(source_indices)) != len(source_indices)
        ):
            raise ValueError('Select distinct existing source brush indices')
        source_indices = set(source_indices)
    for binding in scene.bindings:
        if binding.kind != 0:
            continue
        if source_indices is not None and binding.source_index not in source_indices:
            continue
        row = dict(source_index=binding.source_index, contents_index=binding.contents_index)
        header = scene.tables.get(0x5C, b'')
        if binding.source_index * 32 + 14 <= len(header):
            row['native_query_plane_counts'] = list(
                header[binding.source_index * 32 + 12 : binding.source_index * 32 + 14]
            )
        try:
            native, shape, planes, surface, tolerance = _brush_component(scene, binding, surfaces, mapping)
            _validate_brush(native, shape, planes, surface, binding.mapped_contents, tolerance)
            row.update(
                passed=True,
                bytes=len(native),
                vertices=len(shape.vertices),
                faces=len(shape.faces),
                triangles=len(shape.triangles),
                max_plane_error=shape.max_plane_error,
                collapsed_source_sides=list(shape.collapsed_source_sides),
            )
        except ValueError as refused:
            row.update(passed=False, reason=str(refused))
        if not row['passed'] and mapping.get('convex_partition_internal_source_surface') is not None:
            from map_world_collision_partition import partition_brush, validate_brush_partition

            original_planes = source_brush_planes(scene, binding.source_index, mapping)

            class PieceScene:
                def __init__(self, planes):
                    self.planes = planes

                def brush_planes(self, index):
                    return self.planes

            def compile_piece(planes):
                result = _brush_component(scene, binding, surfaces, mapping, planes_override=planes)
                native, shape, actual_planes, surface, tolerance = result
                _validate_brush(native, shape, actual_planes, surface, binding.mapped_contents, tolerance)
                return result

            try:
                failures = []
                partition = None
                for split_policy in ('native-lookahead', 'longest-axis'):
                    try:
                        partition = partition_brush(
                            original_planes,
                            position_tolerance=mapping['convex_position_tolerance'],
                            internal_source_material=mapping['convex_partition_internal_source_surface'],
                            compile_piece=compile_piece,
                            split_policy=split_policy,
                            edge_cleanup=mapping.get('convex_edge_cleanup', False),
                        )
                        break
                    except ValueError as refused:
                        failures.append(split_policy + ': ' + str(refused))
                if partition is None:
                    raise ValueError('; '.join(failures))

                def validate_piece(planes, result):
                    native, shape, actual_planes, surface, tolerance = result
                    if tuple(actual_planes) != tuple(planes):
                        raise ValueError('Partition callback source plane identity mismatch')
                    _validate_brush(native, shape, actual_planes, surface, binding.mapped_contents, tolerance)

                validate_brush_partition(partition, original_planes, validate_piece)
                row['partition'] = dict(
                    passed=True,
                    pieces=len(partition.pieces),
                    bytes=sum(len(result[0]) for _, result in partition.pieces),
                    split_tree=partition.split_tree,
                    max_depth=partition.max_depth,
                    overlap=partition.internal_overlap,
                    split_policy=partition.split_policy,
                    internal_source_material=partition.internal_source_material,
                    contact_verified=False,
                )
            except ValueError as refused:
                row['partition'] = dict(passed=False, reason=str(refused))
        rows.append(row)
    reasons = {
        reason: sum(row.get('reason') == reason for row in rows)
        for reason in sorted({r['reason'] for r in rows if not r['passed']})
    }
    return dict(
        schema='resource-native-world-brush-analysis-v1',
        source_sha256=scene.source_sha256,
        position_tolerance=mapping.get('convex_position_tolerance'),
        rows=rows,
        supported=sum(row['passed'] for row in rows),
        partition_supported=sum(row.get('partition', {}).get('passed', False) for row in rows),
        blocked_reasons=reasons,
        engine_ready=False,
    )


def source_brush_planes(scene, index, mapping):
    planes = scene.brush_planes(index)
    policy = mapping.get('source_brush_plane_policy', 'all-query-planes')
    if policy == 'all-query-planes':
        return planes
    if policy != 'native-ray-volume':
        raise ValueError('Unknown explicit source brush plane policy')
    header = scene.tables[0x5C]
    ray, hull = struct.unpack_from('<2B', header, index * 32 + 12)
    if ray > hull or len(planes) != 6 + hull:
        raise ValueError('Native source brush query counts are inconsistent')
    return planes[: 6 + ray]


def _brush_component(scene, binding, surfaces, mapping, *, planes_override=None):
    from map_world_collision_convex import weld_budgets, _recover_convex

    tolerance = mapping.get('convex_position_tolerance')
    if type(tolerance) not in (int, float) or not math.isfinite(tolerance) or not 0 <= tolerance <= 1:
        raise ValueError('Explicit convex position tolerance within 0..1 required')
    planes = (
        source_brush_planes(scene, binding.source_index, mapping) if planes_override is None else tuple(planes_override)
    )
    # Halfspace clipping is weld independent; reuse it across weld retries.
    cache = {}
    for weld in weld_budgets(tolerance):
        try:
            shape = _recover_convex(
                planes,
                position_tolerance=tolerance,
                weld=weld,
                remove_collinear_edges=mapping.get('convex_edge_cleanup', False),
                cache=cache,
            )
            result = _encode_brush_shape(binding, surfaces, planes, shape, tolerance)
            native, _, _, surface, _ = result
            _validate_brush(native, shape, planes, surface, binding.mapped_contents, tolerance)
            return result
        except ValueError as exc:
            if not weld:
                original = exc
    raise original


def _encode_brush_shape(binding, surfaces, planes, shape, tolerance):
    materials = {planes[side].source_material for side in shape.source_sides}
    if any(material not in surfaces for material in materials):
        raise ValueError('Brush physical surface has no target catalog mapping')
    native_materials = tuple(sorted(materials, key=lambda material: (surfaces[material], material)))
    native_surfaces = tuple(surfaces[material] for material in native_materials)
    slot = {material: i for i, material in enumerate(native_materials)}
    face_surfaces = tuple(slot[planes[side].source_material] for side in shape.source_sides)
    surface = (native_surfaces, face_surfaces, native_materials)
    tree = encode_convex_tree(
        [shape], surface_indices=[0], position_tolerance=max(0.0, tolerance - shape.max_plane_error), group_flags=0
    )
    if len(native_surfaces) > 1:
        from dataclasses import replace

        decoded = decode_convex_leaf(tree.leaves)
        ordered = []
        for triangle, mask in zip(decoded['triangles'], decoded['edge_masks']):
            owners = [i for i, face in enumerate(shape.faces) if set(triangle).issubset(face)]
            if len(owners) != 1:
                raise ValueError('Convex surface triangle has ambiguous source face')
            ordered.append((face_surfaces[owners[0]], triangle, mask))
        # Native batch header low 12 bits select the physical property; each
        # batch has at most 16 triangles and resets its running vertex index.
        ordered.sort()
        batches = []
        for material in range(len(native_surfaces)):
            subset = [row for row in ordered if row[0] == material]
            batches.extend(subset[i : i + 16] for i in range(0, len(subset), 16))
        if len(batches) > 255:
            raise ValueError('Multisurface native convex exceeds uint8 batch limit')
        prefix = (20 + len(shape.vertices) * 6 + len(shape.faces) * 3 + 3) // 4 * 4
        leaf = bytearray(tree.leaves[:prefix])
        leaf[2] = len(batches)
        for batch in batches:
            leaf.extend(struct.pack('<I', batch[0][0] | (len(batch) - 1) << 12))
            previous = 0
            for _, (a, b, c), mask in batch:
                leaf.extend(struct.pack('<I', (a - previous) | (b - a - 1) << 11 | (c - a - 1) << 20 | mask << 29))
                previous = a
        tree = replace(tree, leaves=bytes(leaf))
    native = encode_bvh_table(
        [tree], contents=[binding.mapped_contents], surfaces=[SurfaceProperty(*s, 0, b'') for s in native_surfaces]
    )
    return native, shape, planes, surface, tolerance


def _validate_brush(data, shape, planes, surface, contents, tolerance):
    native_surfaces, face_surfaces, native_materials = surface
    if len(data) < 112:
        raise ValueError('Native convex component too short')
    ca, sa, na, groups = struct.unpack_from('<4i', data)
    flags, node, vertex, leaf, x, y, z, scale = struct.unpack_from('<4i4f', data, 16)
    if (
        groups != 1
        or flags
        or (x, y, z) != (0.0, 0.0, 0.0)
        or not math.isfinite(scale)
        or scale <= 0
        or math.frexp(scale)[0] != 0.5
        or not 48 <= ca < sa < na <= vertex == leaf < node
        or node % 64
        or vertex % 16
        or len(data) != node + 64
        or ca + 4 != sa
        or sa + 8 * len(native_surfaces) != na
    ):
        raise ValueError('Native convex stream layout invalid')
    if (
        struct.unpack_from('<I', data, ca)[0] != contents
        or any(struct.unpack_from('<hBBi', data, sa + i * 8) != (*s, 0, i) for i, s in enumerate(native_surfaces))
        or any(data[na:vertex])
    ):
        raise ValueError('Native convex contents/surface metadata mismatch')
    decoded = decode_convex_leaf(data, leaf)
    if (
        any(data[leaf + decoded['bytes'] : node])
        or len(decoded['vertices']) != len(shape.vertices)
        or len(decoded['representative_faces']) != len(shape.faces)
    ):
        raise ValueError('Native convex polygon/vertex extent changed')
    actual = decoded['vertices']
    if max(math.dist(a, b) for a, b in zip(actual, shape.vertices)) + shape.max_plane_error > tolerance + 1e-12:
        raise ValueError('Native convex exceeds total source reconstruction/quantization tolerance')
    for plane in planes:
        if (
            max(sum(a * b for a, b in zip(plane.normal, v)) - plane.distance for v in actual)
            > tolerance * math.hypot(*plane.normal) + 1e-10
        ):
            raise ValueError('Native convex escapes source halfspaces')
    for representative, face in zip(decoded['representative_faces'], shape.faces):
        if not set(representative).issubset(face):
            raise ValueError('Native convex changed representative source side')
    ownership = [[] for _ in shape.faces]
    for triangle, material in zip(decoded['triangles'], decoded['surface_indices']):
        candidates = [i for i, face in enumerate(shape.faces) if set(triangle).issubset(face)]
        if len(candidates) != 1 or material != face_surfaces[candidates[0]]:
            raise ValueError('Native convex triangle side/surface mismatch')
        ownership[candidates[0]].append(triangle)
    for face, triangles in zip(shape.faces, ownership):
        if len(triangles) != len(face) - 2:
            raise ValueError('Native convex source polygon triangle coverage changed')
        edges = {}
        for triangle in triangles:
            for a, b in zip(triangle, triangle[1:] + triangle[:1]):
                edges.setdefault(frozenset((a, b)), []).append((a, b))
        boundary = {frozenset((a, b)): (a, b) for a, b in zip(face, face[1:] + face[:1])}
        if any((edges.get(edge) != [direction]) for edge, direction in boundary.items()):
            raise ValueError('Native convex source polygon boundary changed')
        if any(edge not in boundary and (len(rows) != 2 or rows[0] != rows[1][::-1]) for edge, rows in edges.items()):
            raise ValueError('Native convex source polygon internal edge coverage invalid')
    if struct.unpack_from('<4I', data, node + 48) != (0, 0, 0x18, 0x11):
        raise ValueError('Native convex root topology invalid')
    for axis in range(3):
        lo = struct.unpack_from('<h', data, node + axis * 16)[0] * 65536 * scale
        hi = struct.unpack_from('<h', data, node + axis * 16 + 8)[0] * 65536 * scale
        if min(v[axis] for v in actual) < lo or max(v[axis] for v in actual) > hi:
            raise ValueError('Native convex root does not cover quantized vertices')


def surface_mapping(scene, mapping):
    """Require exact source identities and caller-resolved native catalog IDs."""
    if not isinstance(mapping, dict) or mapping.get('profile') != PROFILE:
        raise ValueError('Explicit experimental contact policy required')
    pin = mapping.get('target_catalog_sha256')
    if not isinstance(pin, str) or len(pin) != 64 or any(c not in '0123456789abcdef' for c in pin):
        raise ValueError('Explicit target surface catalog SHA-256 required')
    rows = mapping.get('surfaces')
    if not isinstance(rows, list):
        raise ValueError('Explicit source-to-target surfaces required')
    output = {}
    for row in rows:
        if not isinstance(row, dict):
            raise ValueError('Invalid surface row')
        source = _integer(row.get('source_index'), 0, len(scene.surfaces) - 1, 'source surface index')
        if source in output or row.get('source_material') != scene.surfaces[source].material_name:
            raise ValueError('Duplicate or mismatched source material identity')
        flags = _integer(row.get('target_flags'), -32768, 32767, 'target surface flags')
        native_id = _integer(row.get('target_surface_id'), 0, 255, 'target surface ID')
        output[source] = (flags, native_id)
    return output


def _validate_tree(data, triangles, surface, contents):
    """Decode emitted bytes independently; compare actual leaves and bounds."""
    if len(data) < 48:
        raise ValueError('Native component header missing')
    contents_at, surface_at, names_at, groups = struct.unpack_from('<4i', data)
    flags, nodes_at, vertices_at, leaves_at, x, y, z, scale = struct.unpack_from('<4i4f', data, 16)
    if (
        groups != 1
        or flags != 0
        or (x, y, z) != (0.0, 0.0, 0.0)
        or not math.isfinite(scale)
        or scale <= 0
        or math.frexp(scale)[0] != 0.5
        or not 48 <= contents_at < surface_at < names_at <= vertices_at < leaves_at < nodes_at < len(data)
        or contents_at + 4 != surface_at
        or surface_at + 8 != names_at
        or nodes_at % 64
        or vertices_at % 16
    ):
        raise ValueError('Native component stream layout invalid')
    if struct.unpack_from('<I', data, contents_at)[0] != contents:
        raise ValueError('Native component contents differs from source policy')
    if struct.unpack_from('<hBBi', data, surface_at) != (*surface, 0, 0):
        raise ValueError('Native component physical surface differs from explicit mapping')
    if data[names_at:vertices_at] != bytes(vertices_at - names_at):
        raise ValueError('Native component unexpected surface name or padding')
    count = len(triangles)
    vertex_end = vertices_at + 36 * count
    leaf_end = leaves_at + 8 * count
    if (
        vertex_end > leaves_at
        or leaf_end > nodes_at
        or any(data[vertex_end:leaves_at])
        or any(data[leaf_end:nodes_at])
        or (len(data) - nodes_at) % 64
    ):
        raise ValueError('Native component stream extents invalid')
    node_count = (len(data) - nodes_at) // 64
    seen_nodes = set()
    seen_leaves = set()

    def visit(index, depth=0):
        # seen_nodes refuses cycles/shared nodes, so depth is bounded by node_count (data).
        if index >= node_count or index in seen_nodes:
            raise ValueError('Native tree cycle/shared/outside node')
        seen_nodes.add(index)
        at = nodes_at + index * 64
        node = _NODE.unpack_from(data, at)
        a, b, c, d = node[24:]
        if a & 255 or b & 255:
            raise ValueError('Native node contents or reserved lane invalid')
        addresses = (a >> 8, b >> 8, c >> 8, d >> 8)
        kinds = (c & 15, (c >> 4) & 15, d & 15, (d >> 4) & 15)
        aggregate = []
        for lane, (kind, address) in enumerate(zip(kinds, addresses)):
            # Per axis: 4 int16 lane minima, then 4 int16 lane maxima.
            box = tuple(
                (node[axis * 8 + lane] * 65536 * scale, node[axis * 8 + 4 + lane] * 65536 * scale) for axis in range(3)
            )
            if any(lo > hi for lo, hi in box):
                raise ValueError('Inverted native child bounds')
            if kind == 1:
                if address:
                    raise ValueError('Noncanonical absent native child')
                continue
            if kind == 0:
                child = visit(address, depth + 1)
            elif kind == 4:
                if address % 2 or address // 2 >= count or address in seen_leaves:
                    raise ValueError('Invalid/repeated native leaf address')
                seen_leaves.add(address)
                i = address // 2
                header, word = struct.unpack_from('<2I', data, leaves_at + address * 4)
                if header & 65535 or word >> 29 != 7:
                    raise ValueError('Native leaf surface/edge policy mismatch')
                base = (header >> 16) * 1024
                ia = base + (word & 2047)
                ib = ia + 1 + ((word >> 11) & 511)
                ic = ia + 1 + ((word >> 20) & 511)
                if (ia, ib, ic) != (i * 3, i * 3 + 1, i * 3 + 2):
                    raise ValueError('Native leaf vertex addressing mismatch')
                actual = tuple(struct.unpack_from('<3f', data, vertices_at + j * 12) for j in (ia, ib, ic))
                if actual != triangles[i]:
                    raise ValueError('Native leaf changed source physical triangle')
                child = tuple((min(p[axis] for p in actual), max(p[axis] for p in actual)) for axis in range(3))
            else:
                raise ValueError('Unsupported native component child kind')
            if any(child[axis][0] < box[axis][0] or child[axis][1] > box[axis][1] for axis in range(3)):
                raise ValueError('Native child bounds fail physical geometry coverage')
            aggregate.append(box)
        if not aggregate:
            raise ValueError('Empty native tree node')
        combined = tuple((min(v[axis][0] for v in aggregate), max(v[axis][1] for v in aggregate)) for axis in range(3))
        return combined

    limit = sys.getrecursionlimit()
    sys.setrecursionlimit(max(limit, limit + node_count))
    try:
        visit(0)
    finally:
        sys.setrecursionlimit(limit)
    if len(seen_nodes) != node_count or len(seen_leaves) != count:
        raise ValueError('Unreachable native geometry or nodes')


def _init_collision_batch(name, offsets, surfaces, mapping):
    from multiprocessing.shared_memory import SharedMemory
    from multiprocessing.util import Finalize
    from map_world_collision_scene import SourceCollisionScene

    global _worker_inputs
    memory = SharedMemory(name=name)
    tables = {k: memory.buf[start:end].toreadonly() for k, start, end in offsets}
    # These methods read only physical tables. Jobs carry individual bindings.
    scene = SourceCollisionScene('', (), (), tables, ())
    _worker_inputs = scene, surfaces, mapping

    def close():
        tables.clear()
        memory.close()

    Finalize(None, close, exitpriority=10)


def _component_batch(task):
    function, jobs = task
    return [function(*_worker_inputs, job) for job in jobs]


def _components(scene, surfaces, mapping, function, jobs):
    """Keep immutable source tables shared, write results in input order."""
    from map_world_collision_scene import SourceCollisionScene
    from universal_resources import pool_workers
    import os

    count = len(scene.bindings)
    workers = 1
    if type(scene) is SourceCollisionScene and count >= 128 and os.getenv('RESOURCE_UNIVERSAL_CPU_LIMIT'):
        workers = pool_workers(None, count, worker_mib=192)
        if os.name == 'nt':
            workers = min(workers, 61)  # Windows ProcessPoolExecutor limit.
    if workers == 1:
        for job in jobs:
            yield function(scene, surfaces, mapping, job)
        return

    from concurrent.futures import ProcessPoolExecutor
    from collections import deque
    from itertools import islice
    from multiprocessing.shared_memory import SharedMemory

    offsets = []
    size = 0
    for key, data in scene.tables.items():
        offsets.append((key, size, size + len(data)))
        size += len(data)
    memory = SharedMemory(create=True, size=max(1, size))
    try:
        for key, start, end in offsets:
            memory.buf[start:end] = scene.tables[key]
        batch = max(1, min(32, count // (workers * 8)))
        print(f'[RUT] BSP collision {function.__name__}: {workers} workers, batch {batch}', file=sys.stderr, flush=True)
        with ProcessPoolExecutor(
            workers, initializer=_init_collision_batch, initargs=(memory.name, offsets, surfaces, mapping)
        ) as pool:
            pending = deque()
            iterator = iter(jobs)
            while chunk := tuple(islice(iterator, batch)):
                pending.append(pool.submit(_component_batch, (function, chunk)))
                if len(pending) >= 2 * workers:
                    yield from pending.popleft().result()
            while pending:
                yield from pending.popleft().result()
    finally:
        memory.close()
        memory.unlink()


def _encode_binding(scene, surfaces, mapping, binding):
    identity = dict(kind=binding.kind, source_index=binding.source_index, contents_index=binding.contents_index)
    if binding.kind == 0:
        try:
            native, shape, planes, surface, tolerance = _brush_component(scene, binding, surfaces, mapping)
        except ValueError as refused:
            return dict(**identity, reason=str(refused)), None
        _validate_brush(native, shape, planes, surface, binding.mapped_contents, tolerance)
        return (
            dict(
                **identity,
                bytes=len(native),
                sha256=hashlib.sha256(native).hexdigest(),
                triangles=len(shape.triangles),
                native_kind=8,
                source_sides=list(shape.source_sides),
                float32_collapsed_source_sides=list(shape.collapsed_source_sides),
            ),
            native,
        )
    if binding.kind != 2:
        return dict(**identity, reason='Resolved prop hull provider and transform required'), None
    if binding.mapped_contents is None:
        raise ValueError('Source contents policy is unresolved')
    physical = tuple(scene.tricoll_triangles(binding.source_index))
    if not physical:
        raise ValueError('Empty referenced physical triangle shape')
    material = physical[0].source_material
    if material not in surfaces:
        return (
            dict(
                **identity,
                source_material=material,
                reason='Physical triangle surface has no explicit target catalog mapping',
            ),
            None,
        )
    triangles = tuple(t.positions for t in physical)
    tree = encode_triangle_tree(triangles, edge_masks=[7] * len(triangles))
    flags, native_id = surfaces[material]
    native = encode_bvh_table(
        [tree], contents=[binding.mapped_contents], surfaces=[SurfaceProperty(flags, native_id, 0, b'')]
    )
    _validate_tree(native, triangles, (flags, native_id), binding.mapped_contents)
    return (
        dict(
            **identity,
            source_material=material,
            bytes=len(native),
            sha256=hashlib.sha256(native).hexdigest(),
            triangles=len(triangles),
        ),
        native,
    )


def _validate_binding(scene, surfaces, mapping, job):
    binding, row, native = job
    if binding.kind == 0:
        _, shape, planes, surface, tolerance = _brush_component(scene, binding, surfaces, mapping)
        if (
            row.get('native_kind') != 8
            or row.get('triangles') != len(shape.triangles)
            or row.get('source_sides') != list(shape.source_sides)
            or row.get('float32_collapsed_source_sides') != list(shape.collapsed_source_sides)
        ):
            raise ValueError('Physical brush source count/kind/side provenance mismatch')
        _validate_brush(native, shape, planes, surface, binding.mapped_contents, tolerance)
        return
    physical = tuple(scene.tricoll_triangles(binding.source_index))
    if not physical:
        raise ValueError('Empty referenced physical triangle shape')
    material = physical[0].source_material
    if row.get('source_material') != material or row.get('triangles') != len(physical):
        raise ValueError('Component source material/count mismatch')
    _validate_tree(native, tuple(t.positions for t in physical), surfaces[material], binding.mapped_contents)


def encode_components(scene, mapping):
    """Encode supported components; enumerate every unresolved binding explicitly."""
    surfaces = surface_mapping(scene, mapping)
    payload = bytearray()
    rows = []
    blocked = []
    for row, native in _components(scene, surfaces, mapping, _encode_binding, scene.bindings):
        if native is None:
            blocked.append(row)
            continue
        if len(payload) + len(native) > MAX_BYTES:
            raise ValueError('Experimental native component aggregate byte budget exceeded')
        row['offset'] = len(payload)
        rows.append(row)
        payload.extend(native)
    manifest = dict(
        schema='resource-world-collision-components-v1',
        profile=PROFILE,
        source_sha256=scene.source_sha256,
        source_table_sha256={str(i): hashlib.sha256(v).hexdigest() for i, v in scene.tables.items()},
        mapping=mapping,
        components=rows,
        blocked_bindings=blocked,
        complete=False,
        engine_ready=False,
        contact_policy=dict(
            winding='source-physical-ABC',
            edge_mask=7,
            behavior='target-native-query',
            source_contact_and_bevel_metadata='retained in independently pinned source IR; not emulated',
        ),
        unresolved=[
            'BSP world binding and independent collision-profile admission required.',
            'Source contact/bevel equivalence is not established; strict preservation remains blocked.',
        ],
    )
    metadata = json.dumps(manifest, separators=(',', ':'), sort_keys=True).encode()
    if len(metadata) > MAX_METADATA:
        raise ValueError('Experimental native metadata budget exceeded')
    return b'RSWCT01\0' + struct.pack('<I', len(metadata)) + metadata + payload


def validate_components(data, scene, mapping):
    """Validate byte transport and native output against trusted source, not witness text."""
    if len(data) < 12 or len(data) > MAX_BYTES + MAX_METADATA + 12 or data[:8] != b'RSWCT01\0':
        raise ValueError('Invalid world component transport')
    size = struct.unpack_from('<I', data, 8)[0]
    if not 1 <= size <= MAX_METADATA or size > len(data) - 12:
        raise ValueError('Invalid component metadata extent')
    manifest = json.loads(data[12 : 12 + size])
    payload = memoryview(data)[12 + size :]
    surfaces = surface_mapping(scene, mapping)
    if (
        manifest.get('schema') != 'resource-world-collision-components-v1'
        or manifest.get('profile') != PROFILE
        or manifest.get('source_sha256') != scene.source_sha256
        or manifest.get('mapping') != mapping
        or manifest.get('source_table_sha256')
        != {str(i): hashlib.sha256(v).hexdigest() for i, v in scene.tables.items()}
        or manifest.get('complete') is not False
        or manifest.get('engine_ready') is not False
    ):
        raise ValueError('Component source/policy/readiness mismatch')
    rows = manifest.get('components')
    blocked = manifest.get('blocked_bindings')
    if not isinstance(rows, list) or not isinstance(blocked, list) or len(rows) + len(blocked) != len(scene.bindings):
        raise ValueError('Source binding coverage mismatch')
    actual = {(b.kind, b.source_index, b.contents_index): b for b in scene.bindings}
    seen = set()
    cursor = 0

    def checks():
        nonlocal cursor
        for row, is_blocked in [(r, False) for r in rows] + [(r, True) for r in blocked]:
            if not isinstance(row, dict):
                raise ValueError('Invalid component binding row')
            key = tuple(row.get(k) for k in ('kind', 'source_index', 'contents_index'))
            if key not in actual or key in seen:
                raise ValueError('Duplicate/unrecognized source binding')
            seen.add(key)
            binding = actual[key]
            if is_blocked:
                if binding.kind == 2:
                    material = next(scene.tricoll_triangles(binding.source_index)).source_material
                    if (
                        material in surfaces
                        or row.get('source_material') != material
                        or row.get('reason') != 'Physical triangle surface has no explicit target catalog mapping'
                    ):
                        raise ValueError('Supported geometry silently blocked')
                elif binding.kind == 0:
                    try:
                        _brush_component(scene, binding, surfaces, mapping)
                    except ValueError as refused:
                        if row.get('reason') != str(refused):
                            raise ValueError('Physical brush blocker changed')
                    else:
                        raise ValueError('Supported convex geometry silently blocked')
                elif not row.get('reason'):
                    raise ValueError('Missing source category blocker')
                continue
            if binding.kind not in (0, 2):
                raise ValueError('Unsupported physical category emitted')
            n = row.get('bytes')
            if type(n) is not int or n <= 0 or row.get('offset') != cursor or n > len(payload) - cursor:
                raise ValueError('Component payload extent mismatch')
            native = payload[cursor : cursor + n]
            cursor += n
            if hashlib.sha256(native).hexdigest() != row.get('sha256'):
                raise ValueError('Native component hash mismatch')
            yield binding, row, bytes(native)

    for _ in _components(scene, surfaces, mapping, _validate_binding, checks()):
        pass
    if cursor != len(payload):
        raise ValueError('Component trailing or omitted native bytes')
    return manifest


def require_complete(manifest):
    raise ValueError(
        'Experimental native components are not a complete BSP world collider; unresolved brush/prop/contact and '
        'world-binding paths block strict assembly'
    )

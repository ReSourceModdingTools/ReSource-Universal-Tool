"""Original bounded reader for legacy Source52/53 per-triangle BVH2 records.

Native StudioRender consumer facts establish vertex bases, material-result
words and the coordinate codec. Target query-policy conversion remains separate.
"""

from dataclasses import dataclass, replace
import math
import struct
from .format_profiles import studio, studio_shift_from
from .model import SOURCE_VERSIONS

MODEL_BOX = 104  # in the header: the 2 corners


class BVH2Error(ValueError):
    pass


@dataclass(frozen=True)
class BVH2Node:
    quantized_bounds: tuple
    children: tuple
    raw: bytes


@dataclass(frozen=True)
class BVH2Triangle:
    indices: tuple
    unknown_word: int
    raw: bytes

    @property
    def surface_result(self):
        """Source trace result: zero requests the model's default surface."""
        return self.unknown_word


@dataclass(frozen=True)
class BVH2Leaf:
    quantized_bounds: tuple
    reference_base_word: int
    triangles: tuple
    raw: bytes

    @property
    def vertex_base(self):
        value = self.reference_base_word
        return value if value < 0x80000000 else value - 0x100000000


@dataclass(frozen=True)
class SourceBVH2:
    source_version: int
    pointer_value: int
    source_offset: int | None
    pointer_base: str
    bounds: tuple
    header_words: tuple
    nodes: tuple
    leaves: tuple
    quantized_vertices: tuple
    raw: bytes
    contents: int
    surface: bytes
    diagnostics: tuple
    version_auxiliary_word: int = 0


@dataclass(frozen=True)
class DecodedBVH2Triangle:
    indices: tuple
    surface_result: int
    source_leaf: int
    source_slot: int


@dataclass(frozen=True)
class DecodedSourceBVH2:
    vertices: tuple
    triangles: tuple
    ignored_slots: tuple
    contents: int
    default_surface: bytes
    codec_evidence: str
    source_version: int = 0
    present: bool = False
    source_header_words: tuple = ()
    version_auxiliary_word: int = 0


def _f32(value):
    try:
        result = struct.unpack('<f', struct.pack('<f', value))[0]
    except (OverflowError, struct.error) as error:
        raise BVH2Error('BVH2 float32 value is not representable') from error
    if not math.isfinite(result):
        raise BVH2Error('BVH2 native float32 operation is nonfinite')
    return result


def decode_source_bvh2(tree):
    """Decode source geometry using observed native unsigned/f32 operations.

    This is an original decoder, not a source trace implementation. It retains
    material-result IDs and query provenance without inventing sweep edge flags.
    """
    if not isinstance(tree, SourceBVH2):
        raise BVH2Error('Expected a parsed Source52/53 BVH2 record')
    if not tree.raw:
        return DecodedSourceBVH2((), (), (), tree.contents, tree.surface, 'empty', tree.source_version, False)
    reciprocal = struct.unpack('<f', bytes.fromhex('80008037'))[0]
    scales = tuple(_f32(_f32(tree.bounds[a + 3] - tree.bounds[a]) * reciprocal) for a in range(3))
    vertices = tuple(
        tuple(_f32(tree.bounds[a] + _f32(float(point[a]) * scales[a])) for a in range(3))
        for point in tree.quantized_vertices
    )
    triangles = []
    ignored = []
    for leaf_index, leaf in enumerate(tree.leaves):
        terminated = False
        for slot, triangle in enumerate(leaf.triangles):
            a, b, c = triangle.indices
            if terminated or a == b:
                terminated = True
                ignored.append((leaf_index, slot, 'native A==B terminator or following slot'))
                continue
            # The consumer adds in32-bit registers before widening the index.
            indices = tuple((index + leaf.vertex_base) & 0xFFFFFFFF for index in (a, b, c))
            if any(index >= len(vertices) for index in indices):
                raise BVH2Error('BVH2 active triangle exceeds leaf-base vertex table')
            if a == c or b == c:
                ignored.append((leaf_index, slot, 'native degenerate repeated vertex'))
                continue
            triangles.append(DecodedBVH2Triangle(indices, triangle.surface_result, leaf_index, slot))
    return DecodedSourceBVH2(
        vertices,
        tuple(triangles),
        tuple(ignored),
        tree.contents,
        tree.surface,
        'TF2 StudioRender0x18000e570 ev_e3368a9b19bb6da317b1b51ff670fcd9616e445d407e8318d7403f6c9e4d0bd1',
        tree.source_version,
        # A tree whose leaves all start with the terminator can never be hit.
        bool(triangles),
        tree.header_words,
        tree.version_auxiliary_word,
    )


def source_faces(data):
    """The faces that shots use in a Source model, as the model stands in the game.

    The file keeps them like the mesh, before any animation. A prop plays the first sequence, and its root turns the
    whole model there (from Y up to Z up, for one). The hulls have that turn already, and so has the box of the model,
    which tells a model whose parts hang on other roots: its faces fit as they are.
    """
    faces = decode_source_bvh2(parse_source_bvh2(data))
    if not faces.present:
        return faces
    from .driven_bones import Library, _turn

    library = Library(data)
    clip = next(iter(library.clips.values()), ())
    root = library.names[0]
    frames = library.rotations(clip[0], [root]).get(root) if clip else None
    if not frames:
        return faces
    at = struct.unpack_from('<3f', data, library.bone(root) + 32)
    x, y, z, w = _turn(frames[0], library.rest(root))
    if math.hypot(x, y, z) < 1e-4:
        return faces

    def turned(vertex):
        a, b, c = (v - o for v, o in zip(vertex, at))
        i, j, k = y * c - z * b + w * a, z * a - x * c + w * b, x * b - y * a + w * c
        moved = a + 2 * (y * k - z * j), b + 2 * (z * i - x * k), c + 2 * (x * j - y * i)
        return tuple(_f32(v + o) for v, o in zip(moved, at))

    hull = struct.unpack_from('<6f', data, MODEL_BOX + studio('header_shift', library.version))

    def distance(vertices):
        points = [vertices[i] for triangle in faces.triangles for i in triangle.indices]
        box = [pick(p[axis] for p in points) for pick in (min, max) for axis in range(3)]
        return max(abs(a - b) for a, b in zip(box, hull))

    vertices = tuple(map(turned, faces.vertices))
    return replace(faces, vertices=vertices) if distance(vertices) < distance(faces.vertices) else faces


def without_unreachable_tree(data):
    """The model without its per-triangle tree when no trace of the source game can hit that tree."""
    from .collision import source_tree_fields

    fields = source_tree_fields(data)
    if fields is None or not any(data[fields + 4 : fields + 16]) or decode_source_bvh2(parse_source_bvh2(data)).present:
        return data
    return bytes(data[:fields]) + bytes(16) + bytes(data[fields + 16 :])


def collision_mapping_for_target_query(convex, pertri, target_catalog, *, position_tolerance, source_catalog=None):
    """Resolve original surface names for an explicit target-native query port.

    Catalog input verification belongs to the owning project/bundle. Nonzero
    source surface results must resolve through an explicitly provided source
    catalog; they are never assumed to equal target IDs.
    """
    from .collision import CollisionModel

    if not isinstance(convex, CollisionModel) or not isinstance(pertri, DecodedSourceBVH2):
        raise BVH2Error('Expected fully parsed convex and decoded per-triangle collision records')
    if pertri.present and (pertri.source_version not in (52, 53) or not pertri.triangles):
        raise BVH2Error('Target query mapping requires nonempty decoded Source52 or Source53 per-triangle geometry')
    if not convex.sections and not pertri.present:
        raise BVH2Error('No referenced collision geometry requires mapping')
    if type(position_tolerance) not in (int, float) or not math.isfinite(position_tolerance) or position_tolerance < 0:
        raise BVH2Error('Target query mapping requires a finite nonnegative convex vertex tolerance')

    def ascii_name(value):
        # The TF2 surface names are
        # ASCII A-Z insensitive
        # only. Do not Unicode-casefold names.
        return ''.join(chr(ord(c) + 32) if 'A' <= c <= 'Z' else c for c in value)

    def catalog(value, label):
        engine = 'apex-s3' if label == 'target' else 'titanfall2'
        if label == 'source' and isinstance(value, dict) and value.get('id_policy') == 'unresolved':
            raise BVH2Error(
                'Source catalog preserves surface definitions but numeric IDs are unresolved; nonzero per-triangle results require explicit ID-to-name proof'
            )
        profiles = {engine + '-explicit-rson-surface-ids'}
        if engine == 'titanfall2':
            profiles.add('titanfall2-native-registration-surface-ids')
        if (
            not isinstance(value, dict)
            or value.get('profile') not in profiles
            or not isinstance(value.get('surfaces'), dict)
        ):
            raise BVH2Error(f'An explicit parsed {label} surface catalog is required')
        seen = set()
        seen_names = set()
        for name, identity in value['surfaces'].items():
            if (
                not isinstance(name, str)
                or not name
                or type(identity) is not int
                or not 0 <= identity <= 65535
                or identity in seen
            ):
                raise BVH2Error(f'Invalid or ambiguous {label} surface catalog identities')
            canonical = ascii_name(name)
            if canonical in seen_names:
                raise BVH2Error(f'ASCII-case ambiguous {label} surface catalog names')
            seen_names.add(canonical)
            seen.add(identity)
        return value['surfaces']

    target = {ascii_name(name): identity for name, identity in catalog(target_catalog, 'target').items()}

    def name(raw):
        try:
            result = raw.decode('utf8')
        except (UnicodeError, AttributeError) as error:
            raise BVH2Error('Collision surface identity must be exact UTF-8 text') from error
        if not result:
            raise BVH2Error('Collision surface identity is empty; no default name is invented')
        return result

    names = {name(binding.surface) for binding in convex.bindings}
    words = sorted({triangle.surface_result for triangle in pertri.triangles})
    lookup = {}
    if any(words):
        source = catalog(source_catalog, 'source')
        lookup = {identity: label for label, identity in source.items()}
    pertri_names = {}
    for word in words:
        if word == 0:
            resolved = name(pertri.default_surface)
        elif word in lookup:
            resolved = lookup[word]
        else:
            raise BVH2Error(f'Source surface result{word} has no exact source catalog identity')
        pertri_names[str(word)] = resolved
        names.add(resolved)
    definitions = source_catalog.get('material_definitions') if isinstance(source_catalog, dict) else None
    bases = {
        ascii_name(key): ascii_name(row['value']['text'])
        for key, rows in (definitions or {}).items()
        for row in rows
        if row['key'].lower() == 'base' and 'text' in row['value']
    }
    surfaces = {}
    replaced = []
    for resolved in sorted(names):
        # A surface the target does not have becomes the nearest one it is based on, in the end the default one. That
        # is what the engine does with a name it does not know, and the model keeps its collision.
        nearest, seen = ascii_name(resolved), set()
        while nearest not in target and nearest in bases and nearest not in seen:
            seen.add(nearest)
            nearest = bases[nearest]
        if nearest not in target:
            nearest = 'default'
        identity = target.get(nearest)
        if type(identity) is not int or not 0 <= identity < 128:
            raise BVH2Error(f'Collision surface {resolved!r} is missing or outside verified target id0..127')
        if nearest != ascii_name(resolved):
            replaced.append({'source_name': resolved, 'target_name': nearest})
        surfaces[resolved] = {'flags': 0, 'surface_id': identity}
    mapping = {
        'profile': 'source53-collision-to-s3',
        'semantics': 'target-native-query',
        'group_flags': 0,
        'position_tolerance': position_tolerance,
        'surfaces': surfaces,
        'pertri_surface_names': pertri_names,
    }
    if replaced:
        mapping['replaced_surfaces'] = replaced
    return mapping


def parse_source_bvh2(data, *, source52_pointer_base='secondary-relative'):
    """Retain bounded raw fields and check the source hierarchy's references.

    The Source52 pointer counts from the second header: all 134 trees of the
    Titanfall 1 content parse that way (version, ordered bounds, every record
    reachable, extents equal to the model hull) and none parse from the file
    start. Pass None to refuse instead of using that profile.
    Empty placeholder pointers are recorded without dereferencing them.
    """
    data = bytes(data)

    def raw(at, size):
        if at < 0 or size < 0 or at + size > len(data):
            raise BVH2Error(f'BVH2 input span exceeds source: {at}+{size}')
        return data[at : at + size]

    def get(fmt, at):
        return struct.unpack('<' + fmt, raw(at, struct.calcsize('<' + fmt)))

    if raw(0, 4) != b'IDST':
        raise BVH2Error('Expected source IDST model')
    version = get('i', 4)[0]
    if version not in SOURCE_VERSIONS:
        raise BVH2Error('Legacy BVH2 reader requires explicit Source48, 49, 52 or53 input')
    surface_offset = studio('surfaceprop_index', version)
    surface_at = get('i', surface_offset)[0]
    if surface_at:
        if not 0 < surface_at < len(data):
            raise BVH2Error('Source surface-name pointer exceeds model')
        end = data.find(b'\0', surface_at, min(len(data), surface_at + 4097))
        if end < 0:
            raise BVH2Error('Source surface name is not bounded and terminated')
        surface = data[surface_at:end]
    else:
        surface = b''
    contents = get('I', studio('contents', version))[0]
    if version == 53:
        pointer, nodes, leaves, vertices = get('4i', 408)
        base = 0
        profile = 'file-relative'
    else:
        secondary = get('i', 400)[0] if version == 52 else 0  # Titanfall 1 is the first with a tree
        if not secondary:
            return SourceBVH2(version, 0, None, 'empty', (), (), (), (), (), b'', contents, surface, ())
        pointer, nodes, leaves, vertices = get('4i', secondary + 32)
        profile = source52_pointer_base or 'unresolved'
        if profile not in ('unresolved', 'file-relative', 'secondary-relative'):
            raise BVH2Error('Unrecognized explicit Source52 BVH2 pointer profile')
        base = secondary if profile == 'secondary-relative' else 0
    if min(nodes, leaves, vertices) < 0:
        raise BVH2Error('BVH2 counts are negative')
    if not any((nodes, leaves, vertices)):
        return SourceBVH2(
            version,
            pointer,
            None,
            profile,
            (),
            (),
            (),
            (),
            (),
            b'',
            contents,
            surface,
            ('Unreferenced placeholder pointer retained without dereference',) if pointer else (),
        )
    if version == 52 and source52_pointer_base is None:
        raise BVH2Error(
            'Nonempty Source52 BVH2 requires an explicit verified file-relative or secondary-relative pointer profile'
        )
    if pointer <= 0 or leaves < 1 or vertices < 3:
        raise BVH2Error('Nonempty BVH2 requires pointer, leaves and vertices')
    offset = base + pointer
    length = 60 + nodes * 20 + leaves * 112 + vertices * 6
    payload = raw(offset, length)
    header = get('I6f8I', offset)
    if header[0] & 65535 != 2:
        raise BVH2Error('Legacy per-triangle tree requires version2')
    bounds = tuple(header[1:7])
    if not all(math.isfinite(x) for x in bounds) or any(bounds[a] > bounds[a + 3] for a in range(3)):
        raise BVH2Error('BVH2 quantization bounds are invalid')
    node_rows = []
    leaf_rows = []
    at = offset + 60
    for i in range(nodes):
        values = get('6H2i', at)
        children = values[6:]
        for child in children:
            if (child >= 0 and child >= nodes) or (child < 0 and ~child >= leaves):
                raise BVH2Error('BVH2 child references absent node/leaf')
        node_rows.append(BVH2Node(values[:6], children, raw(at, 20)))
        at += 20
    for i in range(leaves):
        values = get('6HI', at)
        triangles = []
        for j in range(12):
            tri_at = at + 16 + j * 8
            tri = get('4H', tri_at)
            triangles.append(BVH2Triangle(tri[:3], tri[3], raw(tri_at, 8)))
        leaf_rows.append(BVH2Leaf(values[:6], values[6], tuple(triangles), raw(at, 112)))
        at += 112
    vertex_rows = tuple(get('3H', at + i * 6) for i in range(vertices))
    # Validate reachability without recursion or treating shared DAG nodes as
    # cycles. Every admitted record must remain accounted for.
    visited_nodes = set()
    visited_leaves = set()
    active = set()
    stack = [(0, False)] if nodes else [(-1, False)]
    while stack:
        index, done = stack.pop()
        if index < 0:
            visited_leaves.add(~index)
            continue
        if done:
            active.remove(index)
            visited_nodes.add(index)
            continue
        if index in active:
            raise BVH2Error('BVH2 hierarchy contains a cycle')
        if index in visited_nodes:
            continue
        active.add(index)
        stack.append((index, True))
        stack.extend((child, False) for child in reversed(node_rows[index].children))
    if len(visited_nodes) != nodes or len(visited_leaves) != leaves:
        raise BVH2Error('BVH2 contains unreachable node/leaf records')
    diagnostics = (
        'Native Source53 point-ray consumer establishes leaf vertex base, per-triangle surface result and unsigned coordinate decoding',
        'Target BVH4 conversion still requires explicit query-category and material mapping; no sweep-edge flags exist in this source triangle word',
    )
    return SourceBVH2(
        version,
        pointer,
        offset,
        profile,
        bounds,
        tuple(header[7:]),
        tuple(node_rows),
        tuple(leaf_rows),
        vertex_rows,
        payload,
        contents,
        surface,
        diagnostics,
        header[0] >> 16,
    )

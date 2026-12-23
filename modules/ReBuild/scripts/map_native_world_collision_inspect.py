"""Original static S3 collision split-lump fact inspection, all leaf kinds."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from collections import Counter
import hashlib
from pathlib import Path
import struct

from map_native_bsp_water import (
    FORMAT,
    HEADER,
    LUMP_COUNT,
    engine_header,
    engine_header_text,
    external_lump_path,
    read_external_lump,
)
from map_rebuild_collision_provider import decode_convex_leaf
from tfc_container import TARGET_FORMAT

# Lump: (record stride, needed for the walk). The others only add reference checks.
LUMPS = {
    0xE: (64, True),
    0x12: (64, True),
    0x13: (4, True),
    3: (12, False),
    0x10: (4, False),
    0x11: (8, False),
    0x14: (6, False),
}
# Batch kind: (vertex lump, base delta bits); two 9-bit corner deltas follow. 4 and 5 are triangles, 6 and 7
# parallelograms whose 4th corner is the position B + C - A.
BATCHES = {4: (3, 11), 5: (0x14, 11), 6: (3, 10), 7: (0x14, 10)}
STATIC_PROP_LIMIT = TARGET_FORMAT['limits']['static_props']['max']  # The engine aborts above this count.


def _load(folder, bsp_name):
    """Read the lumps with the engine's size rule: header filelen when the .bsp is there."""
    header = None
    last = LUMP_COUNT - 1
    bsp = folder / bsp_name
    if bsp.is_file():
        with bsp.open('rb') as stream:
            header = stream.read(HEADER)
        accepted = engine_header(header)
        if len(header) != HEADER or accepted is None:
            raise ValueError(f'World collision reads {engine_header_text()} only')
        last = accepted[2]
    evidence = []

    def read(number, stride, required):
        path = external_lump_path(folder, bsp_name, number)
        if header:
            layout = FORMAT['header']
            at = layout['lump_table_offset'] + number * layout['lump_entry_size']
            # A lump above the header's last id is empty for the loader, whatever its row holds.
            size = struct.unpack_from(layout['lump_entry_format'], header, at)[1] if number <= last else 0
            if not size:
                return b''
        elif not path.is_file():
            if required:
                raise ValueError(f'Native collision lump {number:04x} is missing')
            return None
        else:
            size = path.stat().st_size
        if not required and not path.is_file():
            return None
        data, file_bytes = read_external_lump(path, size)
        evidence.append(
            dict(
                lump=number,
                path=str(path.resolve()),
                bytes=len(data),
                header_bytes=size if header else None,
                truncated=len(data) < size,
                file_bytes=file_bytes,
                sha256=hashlib.sha256(data).hexdigest(),
            )
        )
        if len(data) % stride:
            raise ValueError(f'Native collision lump {number:04x} has a partial record')
        return data

    return read, evidence


class _Walk:
    """Decode one model's BVH4 DAG and every leaf kind the engine handles (0 to 9)."""

    def __init__(self, tables, model_index, max_rows):
        self.tables = tables
        self.leaves = memoryview(tables[0x13]).cast('I')
        self.root, self.leaf_base, self.vertex_base, self.flags = struct.unpack_from(
            '<4I', tables[0xE], model_index * 64 + 32
        )
        self.model_index, self.max_rows = model_index, max_rows
        self.kinds, self.group_kinds, self.group_sizes = Counter(), Counter(), Counter()
        self.batches, self.primitives, self.hulls = Counter(), Counter(), Counter()
        self.selectors, self.ordinals = Counter(), Counter()
        self.selectors_by_ordinal = {}
        self.samples = []
        self.surfaces = set()
        self.vertex_reach = {}
        self.revisited = self.inactive = self.group_size_mismatches = self.vertex_flag_mismatches = 0
        self.nodes_seen = set()
        self._nodes()
        self._references()

    def _words(self, at, count):
        if at + count > len(self.leaves):
            raise ValueError(f'Native leaf address exceeds stream: model={self.model_index},dword={at}+{count}')
        return self.leaves[at : at + count]

    def _nodes(self):
        nodes = self.tables[0x12]
        node_count = len(nodes) // 64
        # Iterative walk. The tree is a DAG: a packed node can have 2 parents and is visited once.
        stack = [0]
        while stack:
            index = self.root + stack.pop()
            if index >= node_count:
                raise ValueError(
                    f'Native world node address invalid: model={self.model_index},root={self.root},node={index},'
                    f'count={node_count}'
                )
            if index in self.nodes_seen:
                self.revisited += 1
                continue
            self.nodes_seen.add(index)
            *bounds, a, b, c, d = struct.unpack_from('<24h4I', nodes, index * 64)
            mask = a & 255
            self._mask(mask)
            types = (c & 15, (c >> 4) & 15, d & 15, (d >> 4) & 15)
            for lane, (kind, word) in enumerate(zip(types, (a, b, c, d))):
                self.kinds[kind] += 1
                if any(bounds[axis + lane] > bounds[axis + 4 + lane] for axis in (0, 8, 16)):
                    self.inactive += 1
                    continue
                address = word >> 8  # Unsigned 24 bits.
                if kind == 0:
                    stack.append(address)
                else:
                    self._leaf(kind, self.leaf_base + address, dict(node=index, lane=lane, contents_mask_index=mask))

    def _mask(self, index):
        masks = self.tables[0x10]
        if masks is not None and index >= len(masks) // 4:
            raise ValueError('Native contents mask index exceeds table')

    def _leaf(self, kind, at, owner):
        """Decode the payload at a leaf dword and return its size in dwords."""
        if kind in (1, 2):
            return 0  # Empty slot, and the engine's no-op handler.
        if kind == 3:
            return self._group(at, owner)
        if kind in BATCHES:
            return self._batch(kind, at)
        if kind == 8:
            return self._hull(at)
        if kind == 9:
            return self._prop(at, owner)
        raise ValueError(f'Native leaf kind {kind} has no engine handler')

    def _group(self, at, owner):
        count = self._words(at, 1)[0]
        entries = self._words(at + 1, count)
        self.group_sizes[count] += 1
        cursor = at + 1 + count
        for word in entries:
            mask, kind, dwords = word & 255, (word >> 8) & 255, word >> 16
            self._mask(mask)
            self._words(cursor, dwords)
            self.group_kinds[kind] += 1
            if self._leaf(kind, cursor, dict(owner, contents_mask_index=mask, leaf_group_dword=at)) != dwords:
                self.group_size_mismatches += 1
            cursor += dwords
        return cursor - at

    def _batch(self, kind, at):
        lump, delta_bits = BATCHES[kind]
        header = self._words(at, 1)[0]
        count = ((header >> 12) & 15) + 1
        self.surfaces.add(header & 4095)
        base = (header >> 16) << 10
        reach = 0
        delta_mask = (1 << delta_bits) - 1
        for word in self._words(at + 1, count):
            base += word & delta_mask
            corner = max((word >> delta_bits) & 511, (word >> (delta_bits + 9)) & 511)
            reach = max(reach, base + 1 + corner)
        self.vertex_reach[lump] = max(self.vertex_reach.get(lump, 0), reach)
        self.batches[kind] += 1
        self.primitives[kind] += count
        # Model flag bit 0 says that the vertices are packed.
        self.vertex_flag_mismatches += (lump == 0x14) != bool(self.flags & 1)
        return 1 + count

    def _hull(self, at):
        hull = decode_convex_leaf(self.tables[0x13], at * 4)
        self.surfaces.update(hull['surface_indices'] + hull['parallelogram_surface_indices'])
        self.hulls['hulls'] += 1
        self.hulls['vertices'] += len(hull['vertices'])
        self.hulls['planes'] += len(hull['representative_faces'])
        self.hulls['triangles'] += len(hull['triangles'])
        self.hulls['parallelograms'] += len(hull['parallelograms'])
        self.hulls['hulls_with_parallelograms'] += bool(hull['parallelograms'])
        return hull['bytes'] // 4

    def _prop(self, at, owner):
        raw = self._words(at, 1)[0]
        ordinal, selector = raw & 0xFFFFFF, raw >> 24
        self.selectors[selector] += 1
        self.ordinals[ordinal] += 1
        self.selectors_by_ordinal[ordinal] = selector
        if len(self.samples) < self.max_rows:
            self.samples.append(
                dict(
                    owner,
                    leaf_dword=at,
                    raw=raw,
                    static_prop_ordinal=ordinal,
                    raw_selector_byte=selector,
                    always_high_detail=bool(raw >> 31),
                )
            )
        return 1

    def _references(self):
        surfaces = self.tables[0x11]
        if surfaces is not None and self.surfaces and max(self.surfaces) >= len(surfaces) // 8:
            raise ValueError('Native surface property index exceeds table')
        for lump, reach in self.vertex_reach.items():
            table = self.tables[lump]
            if table is not None and self.vertex_base + reach >= len(table) // LUMPS[lump][0]:
                raise ValueError(f'Native collision vertex index exceeds lump {lump:04x}')


def _leaf_facts(walks):
    def total(name):
        return dict(sorted(sum((getattr(walk, name) for walk in walks), Counter()).items()))

    return dict(
        child_kind_histogram=total('kinds'),
        leaf_group_child_kind_histogram=total('group_kinds'),
        leaf_group_size_histogram=total('group_sizes'),
        leaf_group_size_mismatches=sum(walk.group_size_mismatches for walk in walks),
        batches_by_kind=total('batches'),
        primitives_by_kind=total('primitives'),
        vertex_flag_mismatches=sum(walk.vertex_flag_mismatches for walk in walks),
        convex_hulls=total('hulls'),
    )


def inspect_world_folder(folder, max_rows=32):
    if type(max_rows) is not int or max_rows < 1:
        raise ValueError('World collision sample count must be positive')
    folder = Path(folder)
    nodes_paths = list(folder.glob('*.bsp.0012.bsp_lump'))
    if len(nodes_paths) != 1:
        raise ValueError('Choose exactly one native S3 split-lump family')
    read, evidence = _load(folder, nodes_paths[0].name[: -len('.0012.bsp_lump')])
    tables = {number: read(number, stride, required) for number, (stride, required) in LUMPS.items()}
    model_count = len(tables[0xE]) // 64
    if not model_count:
        raise ValueError('Native world model table invalid')
    world = _Walk(tables, 0, max_rows)
    # Models without collision (trigger volumes) are zeroed and have scale 0.
    brushes = [
        _Walk(tables, index, max_rows)
        for index in range(1, model_count)
        if struct.unpack_from('<f', tables[0xE], index * 64 + 60)[0]
    ]
    ordinals = world.ordinals
    selectors_by_ordinal = {}
    for walk in (*brushes, world):
        selectors_by_ordinal.update(walk.selectors_by_ordinal)
    prop_facts = None
    game = read(0x23, 1, False)
    if game:
        entries = struct.unpack_from('<I', game)[0] if len(game) >= 4 else 0
        if not entries or len(game) < 4 + entries * 16:
            raise ValueError('Native game-lump directory invalid')
        for i in range(entries):
            kind, compressed, version, offset, length = struct.unpack_from('<IHHII', game, 4 + i * 16)
            if kind != 0x73707270:
                continue
            if compressed or offset > len(game) or length > len(game) - offset:
                raise ValueError(
                    f'Native static-prop payload not internally addressed: '
                    f'offset={offset},length={length},gamebytes={len(game)}'
                )
            payload = game[offset : offset + length]
            dictionary_count = struct.unpack_from('<I', payload)[0] if len(payload) >= 4 else 0
            at = 4 + 128 * dictionary_count
            if at + 12 > len(payload):
                raise ValueError('Native static-prop dictionary/counters invalid')
            count, transparent, alpha = struct.unpack_from('<3I', payload, at)
            at += 12
            if (
                count > STATIC_PROP_LIMIT
                or count * 64 > len(payload) - at
                or any(ordinal >= count for ordinal in selectors_by_ordinal)
            ):
                raise ValueError('Native instance leaf ordinal exceeds static-prop payload')
            joint = Counter()
            solid_mismatches = 0
            model_samples = []
            per_selector_models = {}
            for ordinal, selector in selectors_by_ordinal.items():
                row = at + ordinal * 64
                model = struct.unpack_from('<H', payload, row + 28)[0]
                solid, flags = struct.unpack_from('<2B', payload, row + 30)
                if model >= dictionary_count:
                    raise ValueError('Native static-prop model index exceeds dictionary')
                joint[(selector, solid, flags)] += 1
                solid_mismatches += (selector >> 7) != (solid == 7)
                if len(per_selector_models.setdefault(selector, set())) < max_rows:
                    path = payload[4 + model * 128 : 4 + (model + 1) * 128].split(b'\0', 1)[0].decode('utf8')
                    if path not in per_selector_models[selector]:
                        model_samples.append(
                            dict(selector=selector, solid=solid, flags=flags, model=path, ordinal=ordinal)
                        )
                        per_selector_models[selector].add(path)
            prop_facts = dict(
                version=version,
                bytes=len(game),
                sha256=hashlib.sha256(game).hexdigest(),
                dictionary_models=dictionary_count,
                instances=count,
                first_transparent=transparent,
                first_alpha_sorted=alpha,
                selector_solid_flags_histogram=[
                    dict(selector=k[0], solid=k[1], flags=k[2], count=v) for k, v in sorted(joint.items())
                ],
                always_high_solid7_mismatches=solid_mismatches,
                model_samples=model_samples,
            )
    return dict(
        schema='resource-native-s3-world-collision-facts-v1',
        engine_ready=False,
        evidence=evidence,
        model_count=model_count,
        world_model=dict(
            bvh_root=world.root,
            leaf_dword_base=world.leaf_base,
            vertex_base=world.vertex_base,
            vertex_flags=world.flags,
            packed_vertices=bool(world.flags & 1),
        ),
        node_count=len(tables[0x12]) // 64,
        reachable_world_nodes=len(world.nodes_seen),
        revisited_node_references=world.revisited,
        inverted_bound_slots=world.inactive,
        world_child_kind_histogram=dict(sorted(world.kinds.items())),
        world_leaves=_leaf_facts([world]),
        brush_models=dict(
            _leaf_facts(brushes),
            with_collision=len(brushes),
            packed_vertices=sum(walk.flags & 1 for walk in brushes),
            reachable_nodes=sum(len(walk.nodes_seen) for walk in brushes),
            instance_leaf_count=sum(sum(walk.selectors.values()) for walk in brushes),
        ),
        instance_leaf_count=sum(world.selectors.values()),
        unique_instance_ordinals=len(ordinals),
        instance_selector_byte_histogram=dict(sorted(world.selectors.items())),
        instance_ordinal_min=min(ordinals, default=None),
        instance_ordinal_max=max(ordinals, default=None),
        instance_leaf_samples=world.samples,
        static_prop_correlations=prop_facts,
        unchecked_lumps=[number for number, data in tables.items() if data is None],
        notes=[
            'Instance leaf bits 0-23 are the static prop index; bit 31 is set exactly when the prop has solid 7.',
            'static_prop_correlations covers the world and brush models; the other instance fields the world only.',
        ],
        unresolved=[
            'Prop dictionary/model-provider/transform correspondence is a separate verified binding.',
        ],
    )

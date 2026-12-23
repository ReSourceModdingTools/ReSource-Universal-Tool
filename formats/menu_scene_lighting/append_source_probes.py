"""Merge translated authored probes into the world model's existing lookup tree.

Native S3 loader evidence: 0x24df00 (probes), 0x24d970 (parent records, tree
nodes, references); strides and offsets come from formats/profiles/formats/rbsp47.json.
Original packed SH/direction bytes remain unchanged; translation needs no SH
rotation. The root branch confines new probes to the isolated frontend region.
"""

import struct
from .bsp_profile import L, HANDLE, check_stride

PARENT, PROBE, TREE, REF = L.light_probe_parent_infos, L.light_probes, L.light_probe_tree, L.light_probe_refs
KEYS = (PARENT.id, PROBE.id, TREE.id, REF.id)


def append(target, source, offset, encoded_light_map, cubemap_index, split_z=None):
    t = {k: bytearray(target[k]) for k in KEYS}
    s = {k: source[k] for k in KEYS}
    for lump in (PARENT, PROBE, TREE, REF):
        check_stride(lump, t[lump.id], s[lump.id])
    names = PARENT.fields
    parent = dict(zip(names, struct.unpack_from(PARENT.format, t[PARENT.id])))
    sp = dict(zip(names, struct.unpack_from(PARENT.format, s[PARENT.id])))
    roots = ('brush_index', 'first_light_probe_ref', 'light_probe_tree_head')
    if any(parent[k] or sp[k] for k in roots):
        raise ValueError('Expected world model reference/tree roots at zero')
    if len(s[PARENT.id]) != PARENT.stride:
        raise ValueError('Source frontend must contain only world parent')
    probe_base = len(t[PROBE.id]) // PROBE.stride
    ref_base = len(t[REF.id]) // REF.stride
    tree_base = len(t[TREE.id]) // TREE.stride
    weights, handles = PROBE.fields.weights.offset, PROBE.fields.handles.offset
    hsize = struct.calcsize(HANDLE.format)
    probes = bytearray(s[PROBE.id])
    for at in range(0, len(probes), PROBE.stride):
        for i in range(PROBE.slots):
            old = struct.unpack_from(HANDLE.format, probes, at + handles + hsize * i)[0]
            if probes[at + weights + i]:
                # Serialized IDs exclude the type5 ambient prefix. Caller maps
                # sourceRaw-sourceAmbient to targetRaw-targetAmbient. Loader
                # then adds its 32 reserved global-light slots.
                if old not in encoded_light_map:
                    raise ValueError('Missing source encoded light ' + str(old))
                new = encoded_light_map[old]
                if not 0 <= new < HANDLE.limit:
                    raise ValueError('Native worldlight handle overflow')
                struct.pack_into(HANDLE.format, probes, at + handles + hsize * i, new)
    refs = bytearray(s[REF.id])
    for at in range(0, len(refs), REF.stride):
        p = struct.unpack_from(REF.format, refs, at)
        if p[3] >= len(probes) // PROBE.stride:
            raise ValueError('Source probe reference out of bounds')
        struct.pack_into(
            REF.format,
            refs,
            at,
            *(p[i] + offset[i] for i in range(3)),
            p[3] + probe_base,
            cubemap_index if p[4] >= 0 else -1,
            p[5]
        )
    # Source tree is appended verbatim in shape. Every encoded node/ref index
    # is rebased; split planes translate along their authored coordinate axis.
    source_tree_base = tree_base + 2
    tag_fmt, payload = TREE.format, TREE.payload_offset
    mask, shift, leaf = TREE.tag.axis_mask, TREE.tag.index_shift, TREE.tag.leaf_axis
    tree = bytearray(s[TREE.id])
    for at in range(0, len(tree), TREE.stride):
        tag = struct.unpack_from(tag_fmt, tree, at)[0]
        axis = tag & mask
        index = tag >> shift
        if axis == leaf:
            count = struct.unpack_from(TREE.leaf_count_format, tree, at + payload)[0]
            if index + count > len(refs) // REF.stride:
                raise ValueError('Source leaf range out of bounds')
            struct.pack_into(tag_fmt, tree, at, ((index + ref_base) << shift) | leaf)
        else:
            if index + 1 >= len(tree) // TREE.stride:
                raise ValueError('Source node range out of bounds')
            plane = struct.unpack_from(TREE.plane_format, tree, at + payload)[0]
            struct.pack_into(tag_fmt, tree, at, ((index + source_tree_base) << shift) | axis)
            struct.pack_into(TREE.plane_format, tree, at + payload, plane + offset[axis])
    z = REF.fields.index('z')

    def heights(blob):
        return [struct.unpack_from(REF.format, blob, at)[z] for at in range(0, len(blob), REF.stride)]

    if split_z is None:
        # Isolation plane: midway between the highest existing probe and the lowest translated source probe.
        split_z = (max(heights(t[REF.id]), default=0.0) + min(heights(refs), default=0.0)) / 2
    if any(h >= split_z for h in heights(t[REF.id])):
        raise ValueError('Isolation plane intersects existing probe region')
    if any(h <= split_z for h in heights(refs)):
        raise ValueError('Isolation plane intersects source probe region')
    root = TREE.stride
    old_root = bytes(t[TREE.id][:root])
    new_source_root = bytes(tree[:root])
    t[TREE.id] += old_root + new_source_root + tree
    struct.pack_into(tag_fmt, t[TREE.id], 0, (tree_base << shift) | z)
    struct.pack_into(TREE.plane_format, t[TREE.id], payload, split_z)
    t[PROBE.id] += probes
    t[REF.id] += refs
    # The world lookup now spans the appended arrays. Other model parent rows
    # and their original tree/reference offsets remain unchanged.
    # Preserve parent[2]. Both stock S3 inputs store zero here despite tens or
    # hundreds of thousands of accessible global SH probes. Loader 24d970 copies
    # that value unchanged; replacing this stock zero with a guessed global
    # count would alter an unproven field contract. New refs use global indices
    # into the expanded probe array loaded/count-sized separately by 24df00.
    parent['light_probe_ref_count'] = len(t[REF.id]) // REF.stride
    parent['light_probe_tree_node_count'] = len(t[TREE.id]) // TREE.stride
    struct.pack_into(PARENT.format, t[PARENT.id], 0, *(parent[k] for k in names))
    return {k: bytes(v) for k, v in t.items()}

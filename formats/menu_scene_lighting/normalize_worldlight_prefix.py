"""Preserve native parallel ambient/sun prefixes when merging environments.

S3 22a770 selects ambient[environmentIndex] and
worldlights[ambientCount + environmentIndex]. Local lights cannot intervene.
Probe handles exclude ambient records; tweak handles are raw record indices.
"""

import struct
from .bsp_profile import L, HANDLE, get, put, check_stride

WL = L.world_lights
PROBE = L.light_probes


def remap_parent_handles(data, mapping):
    """Parent records end in a u16 raw worldlight index (profile world_light_parent_infos)."""
    parents = L.world_light_parent_infos
    check_stride(parents, data)
    result = bytearray(data)
    for at in range(0, len(data), parents.stride):
        old = get(parents, 'world_light_index', data, at)
        if old not in mapping:
            raise ValueError('Parent reference outside worldlight array')
        put(parents, 'world_light_index', result, at, mapping[old])
    return bytes(result)


def remap_encoded_handles(data, mapping, ambient_count):
    """RTL pages hold encoded worldlight handles; the profile unused value marks empty slots."""
    check_stride(L.real_time_light_pages, data)
    result = bytearray(data)
    size = struct.calcsize(HANDLE.format)
    for at in range(0, len(data), size):
        old = struct.unpack_from(HANDLE.format, data, at)[0]
        if old == HANDLE.unused:
            continue
        raw = old + ambient_count
        if raw not in mapping:
            raise ValueError('RTL page handle outside worldlight array')
        new = mapping[raw] - ambient_count
        if not 0 <= new < HANDLE.limit:
            raise ValueError('Native worldlight handle overflow')
        struct.pack_into(HANDLE.format, result, at, new)
    return bytes(result)


def normalize(world, tweak, probes):
    check_stride(WL, world)
    check_stride(L.tweak_lights, tweak)
    check_stride(PROBE, probes)
    records = [world[i : i + WL.stride] for i in range(0, len(world), WL.stride)]
    types = [get(WL, 'type', r) for r in records]
    ambient = [i for i, t in enumerate(types) if t == WL.types.ambient]
    suns = [i for i, t in enumerate(types) if t == WL.types.sun]
    if ambient != list(range(len(ambient))) or len(suns) != len(ambient):
        raise ValueError('Expected paired ambient/sun environments and ambient prefix')
    order = ambient + suns + [i for i, t in enumerate(types) if t not in (WL.types.sun, WL.types.ambient)]
    mapping = {old: new for new, old in enumerate(order)}
    mapped_tweak = []
    for (old,) in struct.iter_unpack(L.tweak_lights.format, tweak):
        if old == L.tweak_lights.unused:
            mapped_tweak.append(old)
        elif old in mapping:
            mapped_tweak.append(mapping[old])
        else:
            raise ValueError('Tweak reference outside worldlight array')
    mapped_probes = bytearray(probes)
    changed = 0
    count = len(ambient)
    weights, handles = PROBE.fields.weights.offset, PROBE.fields.handles.offset
    hsize = struct.calcsize(HANDLE.format)
    for at in range(0, len(probes), PROBE.stride):
        for slot in range(PROBE.slots):
            if not probes[at + weights + slot]:
                continue
            old = struct.unpack_from(HANDLE.format, probes, at + handles + hsize * slot)[0]
            raw = old + count
            if raw not in mapping:
                raise ValueError('Weighted probe handle outside worldlight array')
            new = mapping[raw] - count
            if not 0 <= new < HANDLE.limit:
                raise ValueError('Native worldlight handle overflow')
            struct.pack_into(HANDLE.format, mapped_probes, at + handles + hsize * slot, new)
            changed += old != new
    return (
        b''.join(records[i] for i in order),
        b''.join(struct.pack(L.tweak_lights.format, v) for v in mapped_tweak),
        bytes(mapped_probes),
        {
            'ambientCount': count,
            'sunCount': len(suns),
            'sunOldIndices': suns,
            'sunNewIndices': list(range(count, 2 * count)),
            'changedWeightedProbeHandles': changed,
            'rawIndexMap': mapping,
        },
    )

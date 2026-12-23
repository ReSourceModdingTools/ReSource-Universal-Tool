"""BSP37 environment lighting for the receipt pipeline, in disk ordinal space.

See map_tf2_s3_lighting.cpp, map_source_prop_lighting.cpp and the parallel
ambient/sun prefix and encoded handle contracts in MENU-SCENE-LIGHTING.md.
"""

from functools import lru_cache
import math
from struct import iter_unpack, pack, pack_into, unpack_from

from formats.menu_scene_lighting.normalize_worldlight_prefix import (
    normalize,
    remap_encoded_handles,
    remap_parent_handles,
)
from tfc_container import Lump

STRIDES = {
    4: 28,
    5: 36,
    42: 16,
    54: 112,
    55: 76,
    83: 8,
    98: 1,
    99: 32,
    100: 2,
    101: 48,
    102: 4,
    103: 8,
    104: 20,
    105: 1,
    122: 126,
    124: 12,
    125: 20,
    126: 2,
    127: 12,
}
_NO_LIGHT = b'\xff\xff\xff\0'  # 4 empty 6-bit slots of light page 0
_CUBEMAPS = 1 << 15  # signed 16-bit sample index of static props and probes
_TWEAKABLE = 0x80  # light flag: scripts can change it
_LINEAR = bytes(
    round(255 * (x / 12.92 if x <= 0.04045 else ((x + 0.055) / 1.055) ** 2.4)) for x in (i / 255 for i in range(256))
)


@lru_cache(8192)
def _bc4(values):
    high, low = max(values), min(values)
    if high == low:
        return bytes((high, low)) + bytes(6)
    # Closest of 8 equally spaced values. BC4 stores the endpoints first.
    span = high - low
    bits = 0
    # Resolve exact halfway samples in native palette order, including its
    # floating-point comparison at the interior entries.
    for v in reversed(values):
        step, rem = divmod((high - v) * 7, span)
        if rem * 2 > span:
            step += 1
        elif rem * 2 == span:
            left = ((7 - step) * high + step * low) / 7
            right = ((6 - step) * high + (step + 1) * low) / 7
            if abs(right - v) < abs(left - v) or (step == 6 and abs(right - v) == abs(left - v)):
                step += 1
        bits = bits << 3 | (0, 2, 3, 4, 5, 6, 7, 1)[step]
    return bytes((high, low)) + bits.to_bytes(6, 'little')


def _aligned(plane, width, height, texel=4):
    """Repeat the last column and row up to whole 4x4 blocks."""
    across, down = -width % 4, -height % 4
    if not across and not down:
        return plane, width
    stride = width * texel
    rows = [
        plane[at : at + stride] + plane[at + stride - texel : at + stride] * across
        for at in range(0, len(plane), stride)
    ]
    return b''.join(rows + rows[-1:] * down), width + across


def _visibility(rgba, width):
    channels = [rgba[i::4].translate(_LINEAR) for i in range(3)] + [rgba[3::4]]
    result = bytearray()
    for a, b in ((channels[0], channels[1]), (channels[2], channels[3])):
        for y in range(0, len(a), 4 * width):
            for p in range(y, y + width, 4):
                q, r, s = p + width, p + 2 * width, p + 3 * width
                for c in (a, b):
                    result.extend(_bc4(c[p : p + 4] + c[q : q + 4] + c[r : r + 4] + c[s : s + 4]))
    return result


def unlit_page(width, height):
    """Lump 105 page without local lights: light selectors, BC5 visibility and a BC4 plane."""
    blocks = (width + 3 & ~3) * (height + 3 & ~3)
    return _NO_LIGHT * (width * height) + bytes(2 * blocks + blocks // 2)


def _pages(data, ambient_count):
    if len(data[83]) % 8 or len(data[122]) % 126:
        raise ValueError('Incomplete lightmap header or local light table')
    if len(data[122]) > (1 << 8) * 126:
        raise ValueError('Local light table count exceeds the encoded 8-bit index')
    pages = list(iter_unpack('<IHH', data[83]))
    if any(kind & 255 != 1 or not w or not h for kind, w, h in pages):
        raise ValueError('Unsupported TF|2 lightmap header')
    texels = sum(w * h for _, w, h in pages)
    rt = data[105]
    if len(data[98]) != texels * 8 or bool(rt) != bool(data[122]) or rt and len(rt) not in (texels * 8, texels * 9):
        raise ValueError('TF|2 lightmap plane or table extent mismatch')
    if not pages:
        return b''
    stride = len(rt) // texels if texels else 0
    tables = list(iter_unpack('<63H', data[122]))
    types = [kind for kind, in iter_unpack('<52xI56x', data[54])][ambient_count:]
    sky = bytearray(data[98])
    sky_at = 0
    result = bytearray()
    start = 0
    for _, width, height in pages:
        if not rt:
            result.extend(unlit_page(width, height))
            continue
        n = width * height
        blocks = (width + 3 & ~3) * (height + 3 & ~3)
        ids = bytearray(rt[start : start + 4 * n])
        # TF|2 selects the first isSun channel in t36. S3 instead samples
        # t42.a, including its positive-value gate for dynamic shadows.
        sun = bytearray(n)
        visibility = start + 4 * n
        # Repeated ID words are common, even in busy visibility blocks.
        seen = {}
        for index, (word,) in enumerate(iter_unpack('<I', ids)):
            if word & 0xFFFFFF == 0xFFFFFF:
                continue
            if word in seen:
                encoded, channel = seen[word]
                if channel is not None:
                    pack_into('<I', ids, index * 4, encoded)
                    value = rt[visibility + index * 4 + channel]
                    sun[index] = max(1, _LINEAR[value] if channel < 3 else value)
                continue
            table = word >> 24
            if table >= len(tables):
                raise ValueError('Absent realtime light table')
            encoded = word
            channel = None
            for shift in (0, 6, 12, 18):
                local = word >> shift & 63
                if local == 63:
                    continue
                handle = tables[table][local]
                if handle == 65535:
                    raise ValueError('Unused realtime light selected')
                if handle >= len(types):
                    raise ValueError('Absent realtime worldlight')
                # S3 applies directional lights separately from local point/spot lights.
                if types[handle] == 3:
                    if channel is None:
                        channel = shift // 6
                    encoded |= 63 << shift
            if encoded != word:
                pack_into('<I', ids, index * 4, encoded)
                value = rt[visibility + index * 4 + channel]
                sun[index] = max(1, _LINEAR[value] if channel < 3 else value)
            if len(seen) < 65536:
                seen[word] = encoded, channel
        sky[sky_at + 4 * n + 3 : sky_at + 8 * n : 4] = sun
        sky_at += 8 * n
        result.extend(ids)
        result.extend(_visibility(*_aligned(rt[start + 4 * n : start + 8 * n], width, height)))
        # S3 skips this BC4 plane at load, but it must be present while lump 98
        # is stored in the BSP. TF|2 may have an additional byte/texel after
        # the 2 full RGBA planes.
        result.extend(bytes(blocks // 2))
        start += stride * n
    if rt:
        data[98] = bytes(sky)
    return bytes(result)


def _probes(data, prop_ordinals):
    probes = bytearray(data[101])
    count, cubes = len(probes) // 48, len(data[42]) // 16
    if cubes > _CUBEMAPS:
        raise ValueError('Cubemap sample count exceeds its signed 16-bit index')
    for p in range(0, len(probes), 48):
        for at in (p, p + 8, p + 16):
            x, y, z, bias = unpack_from('<4h', probes, at)
            length = math.sqrt(x * x + y * y + z * z)
            if length <= abs(bias):
                continue
            if bias < 0:
                raise ValueError('Unrepresentable negative directional probe bias')
            # Invert the extra directional normalization of S3 lightmap data.
            pre = (length + bias) / 2
            ratio = pre / length
            pack_into(
                '<4h', probes, at, round(x * ratio), round(y * ratio), round(z * ratio), min(32767, round(pre * ratio))
            )
    data[101] = bytes(probes)
    mapping = data[102]
    if any(i != 0xFFFFFFFF and i >= count for i, in iter_unpack('<I', mapping)):
        raise ValueError('Static prop references missing probe')
    if prop_ordinals is not None and mapping:
        out = bytearray()
        for i in prop_ordinals:
            if not 0 <= i < len(mapping) // 4:
                raise ValueError('Missing source prop ordinal')
            out.extend(mapping[4 * i : 4 * i + 4])
        data[102] = bytes(out)
    refs, nodes = data[104], data[103]
    if bool(refs) != bool(nodes):
        raise ValueError('Incomplete probe tree')
    for x, y, z, probe, cube in iter_unpack('<3fIH2x', refs):
        if not all(map(math.isfinite, (x, y, z))) or probe >= count or cube != 65535 and cube >= cubes:
            raise ValueError('Invalid probe tree reference')
    state = bytearray(len(nodes) // 8)
    for root in range(len(state)):
        if state[root]:
            continue
        todo = [root]
        while todo:
            i = todo.pop()
            if i < 0:
                state[~i] = 2
                continue
            if state[i] == 2:
                continue
            if state[i]:
                raise ValueError('Cyclic probe tree')
            tag, value = unpack_from('<II', nodes, i * 8)
            base = tag >> 2
            if tag & 3 == 3:
                if base + value > len(refs) // 20:
                    raise ValueError('Invalid probe leaf')
                state[i] = 2
            else:
                if base + 1 >= len(state) or not math.isfinite(unpack_from('<f', nodes, i * 8 + 4)[0]):
                    raise ValueError('Invalid probe split')
                state[i] = 1
                todo.extend((~i, base + 1, base))


def _shadows(data, prop_ordinals):
    # CSM uses the same BSP37 count/start layout as the cell AABB stream.
    # Keep order so environment first/end offsets stay in record units.
    nodes, refs = bytearray(data[99]), data[100]
    for p in range(0, len(nodes), 32):
        children, own, child, first = unpack_from('<BB14xHH', nodes, p + 12)
        if (
            children
            and (child <= p // 32 or child + children > len(nodes) // 32)
            or own
            and first + own > len(refs) // 2
        ):
            raise ValueError('Invalid shadow AABB interval')
        pack_into('<I', nodes, p + 12, (child << 8 | children) if children else 0)
        pack_into('<I', nodes, p + 28, (first << 8 | own) if own else 0)
    data[99] = bytes(nodes)
    remap = None if prop_ordinals is None else {old: i for i, old in enumerate(prop_ordinals)}
    widened = bytearray()
    for (obj,) in iter_unpack('<H', refs):
        if remap is not None:
            if obj not in remap:
                raise ValueError('Unmapped shadow prop')
            obj = remap[obj]
        widened.extend(pack('<I', obj))
    data[100] = bytes(widened)


def _parents(rows, world, models):
    """Check the 76-byte light rows and return the lights they attach to brush models."""
    owned = set()
    for row in iter_unpack('<18f2H', rows):
        if not all(map(math.isfinite, row[:18])):
            raise ValueError('Nonfinite parented light transform')
        light = 112 * row[19]
        if light >= len(world) or unpack_from('<I', world, light + 52)[0] not in (1, 2):
            raise ValueError('Parented light is not an existing point or spot light')
        if models and row[18] >= models:
            raise ValueError('Parented light references a missing brush model')
        owned.add(row[19])
    return owned


def _tweaks(world, parented):
    """Absolute rows of the lights scripts can change, in light order. Parented lights are never listed."""
    flags = enumerate(iter_unpack('<88xI20x', world))
    return b''.join(pack('<i', i) for i, (flag,) in flags if flag & _TWEAKABLE and i not in parented)


def lighting(source, prop_ordinals=None):
    data = {}
    for i, stride in STRIDES.items():
        lump = source.lumps[i]
        if lump.data and (lump.version != {54: 3, 55: 3, 83: 1}.get(i, 0) or len(lump.data) % stride):
            raise ValueError(f'Unsupported TF|2 lighting descriptor {i}')
        data[i] = lump.data
    if len(data[54]) > 0x3FE0 * 112:
        raise ValueError('Too many worldlights')
    data[54], _, data[101], info = normalize(data[54], b'', data[101])
    mapping = info['rawIndexMap']
    data[55] = remap_parent_handles(data[55], mapping)
    data[122] = remap_encoded_handles(data[122], mapping, info['ambientCount'])
    data[85] = _tweaks(data[54], _parents(data[55], data[54], len(source.lumps[14].data) // 32))
    _probes(data, prop_ordinals)
    _shadows(data, prop_ordinals)
    data[105] = _pages(data, info['ambientCount'])
    return {i: Lump(payload) for i, payload in data.items() if payload}

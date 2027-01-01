"""Move the textures of a converted shader to other slots: the code, the reflection and the set around them."""

import hashlib
from pathlib import Path
import struct

from dxbc_container import chunks, instructions, operand_end, retail_checksum

_RESOURCE = 7  # operand type t#
_DECLARES_RESOURCE = (88, 161, 162)  # typed, raw, structured
_DECLARATIONS = {53, *range(88, 107), *range(113, 117), *range(143, 163), 206}  # not made of operands only
_TEXTURE2D = 4
_READ_ONLY = (1, 2, 5, 7)  # reflected kinds with a t# slot: tbuffer, texture, structured and byte address buffers
_TEXTURE = 2


def _swap_operand(words, at, swap):
    token = words[at]
    index = at + 1
    while words[index - 1] & 0x80000000:
        index += 1
    if (token >> 12) & 255 != _RESOURCE or (token >> 20) & 3 == 0:
        return
    if (token >> 22) & 7:
        if words[index] in swap or (token >> 22) & 7 != 0:
            raise ValueError('The shader picks its textures by a computed slot')
    words[index] = swap.get(words[index], words[index])


def swap_code(payload, swap):
    """The program with every use of a texture slot renamed by `swap`."""
    header, rows = instructions(payload)
    for words in rows:
        code = words[0] & 2047
        if code in _DECLARES_RESOURCE:
            _swap_operand(words, 1, swap)
        elif code not in _DECLARATIONS:
            at = 1
            while words[at - 1] & 0x80000000:
                at += 1
            while at < len(words):
                _swap_operand(words, at, swap)
                at = operand_end(words, at)
    return struct.pack(f'<{len(payload) // 4}I', *header, *(word for words in rows for word in words))


def _reflected(payload):
    count, start = struct.unpack_from('<2I', payload, 8)
    for at in range(start, start + 32 * count, 32):
        name, kind, _, dimension, _, slot = struct.unpack_from('<6I', payload, at)
        if kind in _READ_ONLY:
            yield at, bytes(payload[name : payload.index(b'\0', name)]).decode(), kind, dimension, slot


def swap_reflection(payload, swap):
    out = bytearray(payload)
    for at, *_, slot in _reflected(payload):
        struct.pack_into('<I', out, at + 20, swap.get(slot, slot))
    return bytes(out)


def swap_program(data, swap):
    if retail_checksum(data) != data[4:20]:
        raise ValueError('Source retail checksum mismatch')
    change = {b'SHDR': swap_code, b'SHEX': swap_code, b'RDEF': swap_reflection}
    parts = [(tag, change[tag](payload, swap) if tag in change else payload) for tag, payload in chunks(data)]
    out = bytearray(data[: 32 + 4 * len(parts)])
    for i, (tag, payload) in enumerate(parts):
        struct.pack_into('<I', out, 32 + 4 * i, len(out))
        out += tag + struct.pack('<I', len(payload)) + payload
    struct.pack_into('<I', out, 24, len(out))
    out[4:20] = retail_checksum(out)
    return bytes(out)


def _pixel(path):
    from inspect_msw import inspect

    raw = Path(path).read_bytes()
    info = inspect(path)
    stage = next(stage for stage in info['stages'] if stage['stage'] == 'pixel')
    return raw, info, stage


def _programs(raw, stage):
    """The different programs of a stage."""
    return {raw[e['file_offset'] : e['file_offset'] + e['bytes']] for e in stage['entries'] if e['kind'] == 'standard'}


def pixel_textures(path):
    """{slot: (name, whether it is a plain 2D texture)} over all pixel programs of a shader set."""
    raw, _, stage = _pixel(path)
    found = {}
    for program in _programs(raw, stage):
        for tag, payload in chunks(program):
            if tag == b'RDEF':
                for _, name, kind, dimension, slot in _reflected(payload):
                    flat = kind == _TEXTURE and dimension == _TEXTURE2D
                    found[slot] = name, flat and found.get(slot, (name, True))[1]
    return found


def swap_pixel_slots(source, folder, a, b):
    """Write the shader set with the textures of 2 pixel slots swapped to `folder`, and return its GUID and route.
    The vertex programs and everything else stay as they are."""
    from sknp_instancing import build_stage

    raw, info, stage = _pixel(source)
    swap = {a: b, b: a}
    made = {program: swap_program(program, swap) for program in _programs(raw, stage)}
    if all(old == new for old, new in made.items()):
        raise ValueError(f'The shader uses neither slot {a} nor slot {b}')
    slots = []
    for entry in stage['entries']:
        code = entry.get('reference_index')
        if entry['kind'] == 'standard':
            code = made[raw[entry['file_offset'] : entry['file_offset'] + entry['bytes']]]
        slots.append((code, *(int(value, 16) for value in entry['input_flags'])))
    pixel = build_stage(int(stage['features_hex'], 16), slots)
    pixel_at = stage['header_offset']
    vertex_at = next(s['header_offset'] for s in info['stages'] if s['stage'] == 'vertex')
    out = bytearray(raw[:pixel_at] + pixel + raw[vertex_at:])
    struct.pack_into('<I', out, 33, pixel_at + len(pixel))
    count = info['pixel_textures']
    if count <= max(a, b):
        if max(a, b) in pixel_textures(source):
            raise ValueError(f'Slot {max(a, b)} of the shader belongs to the game')
        struct.pack_into('<H', out, 21, max(a, b) + 1)
    # The names come from those of the source and the slots: the programs of a converted shader are not the same bytes on every PC.
    slots_named = struct.pack('<II', *sorted(swap))
    out[5:13] = hashlib.sha256(b'resource-slot-swap-ps:' + raw[5:13] + slots_named).digest()[:8]
    guid = int.from_bytes(hashlib.sha256(b'resource-slot-swap-set:' + raw[5:29] + slots_named).digest()[:8], 'little')
    route = f'shaderset/0x{guid:016X}.rpak'
    target = Path(folder) / Path(route).with_suffix('.msw')
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(out)
    return f'0x{guid:016X}', route

"""Bounded SM5 DXBC source-palette sampling adaptation.

Container checksum uses the retail MD5 padding described by Microsoft's
DirectXShaderCompiler lib/DxilHash/DxilHash.cpp (Microsoft, UIUC license),
https://github.com/microsoft/DirectXShaderCompiler/blob/main/lib/DxilHash/DxilHash.cpp.
MD5 compression below is an independent implementation of the standard rounds.
Only source-scoped material palettes use this adapter; global camo is untouched.
"""

import hashlib
import math
from pathlib import Path
import struct

_MD5_SHIFT = [7, 12, 17, 22] * 4 + [5, 9, 14, 20] * 4 + [4, 11, 16, 23] * 4 + [6, 10, 15, 21] * 4
_MD5_CONSTANTS = [int(abs(math.sin(i + 1)) * 2**32) & 0xFFFFFFFF for i in range(64)]
_MD5_INDEX = [
    i if i < 16 else (5 * i + 1) % 16 if i < 32 else (3 * i + 5) % 16 if i < 48 else 7 * i % 16 for i in range(64)
]
# D3D10_SB_OPCODE_CUSTOMDATA stores its DWORD length in the following token.
_CUSTOMDATA = 53


def retail_checksum(data):
    data = data[20:]
    n = len(data)
    full = n // 64 * 64
    tail = data[full:] + b'\x80'
    bits = n * 8
    if len(tail) > 56:
        final = tail.ljust(64, b'\0') + struct.pack('<I', bits) + bytes(56) + struct.pack('<I', (bits >> 2) | 1)
    else:
        final = struct.pack('<I', bits) + tail.ljust(56, b'\0') + struct.pack('<I', (bits >> 2) | 1)
    stream = data[:full] + final
    state = [0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476]
    for at in range(0, len(stream), 64):
        x = struct.unpack_from('<16I', stream, at)
        a, b, c, d = state
        for i in range(64):
            if i < 16:
                f = (b & c) | (~b & d)
            elif i < 32:
                f = (d & b) | (~d & c)
            elif i < 48:
                f = b ^ c ^ d
            else:
                f = c ^ (b | ~d)
            v = (a + f + _MD5_CONSTANTS[i] + x[_MD5_INDEX[i]]) & 0xFFFFFFFF
            s = _MD5_SHIFT[i]
            v = ((v << s) | (v >> (32 - s))) & 0xFFFFFFFF
            a, d, c, b = d, c, b, (b + v) & 0xFFFFFFFF
        state = [(v + w) & 0xFFFFFFFF for v, w in zip(state, [a, b, c, d])]
    return struct.pack('<4I', *state)


def chunks(data):
    if len(data) < 32 or data[:4] != b'DXBC' or len(data) != struct.unpack_from('<I', data, 24)[0]:
        raise ValueError('Invalid DXBC container')
    n = struct.unpack_from('<I', data, 28)[0]
    if 32 + 4 * n > len(data):
        raise ValueError('DXBC chunk table exceeds the container')
    out = []
    for off in struct.unpack_from('<' + str(n) + 'I', data, 32):
        if off + 8 > len(data):
            raise ValueError('DXBC chunk header exceeds the container')
        size = struct.unpack_from('<I', data, off + 4)[0]
        if off + 8 + size > len(data):
            raise ValueError('DXBC chunk payload exceeds the container')
        out.append((data[off : off + 4], data[off + 8 : off + 8 + size]))
    return out


def operand_end(w, i):
    token = w[i]
    i += 1
    t = token
    while t & 0x80000000:
        t = w[i]
        i += 1
    count = token & 3
    kind = (token >> 12) & 255
    dims = (token >> 20) & 3
    if kind in (4, 5):
        return i + (1 if count == 1 else 4) * (2 if kind == 5 else 1)
    for dim in range(dims):
        rep = (token >> (22 + 3 * dim)) & 7
        if rep in (0, 1):
            i += 1 if rep == 0 else 2
        elif rep == 2:
            i = operand_end(w, i)
        elif rep in (3, 4):
            i += 1 if rep == 3 else 2
            i = operand_end(w, i)
        else:
            raise ValueError('Unsupported operand index form')
    return i


def instructions(payload):
    w = list(struct.unpack('<' + str(len(payload) // 4) + 'I', payload))
    i = 2
    out = []
    while i < len(w):
        n = (w[i] >> 24) & 127
        if w[i] & 2047 == _CUSTOMDATA and i + 1 < len(w):
            n = w[i + 1]  # e.g. dcl_immediateConstantBuffer
        if not n or i + n > len(w):
            raise ValueError('Unsupported instruction length')
        out.append(w[i : i + n])
        i += n
    return w[:2], out


def patch_code(payload, texture_slot, layer_offset):
    if layer_offset % 16:
        raise ValueError('Layer register must start on float4 boundary')
    header, ins = instructions(payload)
    temps = [x for x in ins if x[0] & 2047 == 104]
    if len(temps) != 1:
        raise ValueError('Expected native temp declaration')
    temporary = temps[0][1]
    temps[0][1] += 1
    patched = []
    samples = 0
    declarations = 0
    for x in ins:
        op = x[0] & 2047
        if op == 88 and len(x) == 4 and x[2] == texture_slot:
            if (x[0] >> 11) & 31 != 3:
                raise ValueError('Camo source is not Texture2D')
            x[0] = (x[0] & ~(31 << 11)) | (8 << 11)
            declarations += 1
        if op == 89 and x[2] == 0:
            x[3] = max(x[3], layer_offset // 16 + 1)
        if op in (69, 72, 73, 74):
            start = 1
            while x[start - 1] & 0x80000000:
                start += 1
            dest_end = operand_end(x, start)
            coord_end = operand_end(x, dest_end)
            res_end = operand_end(x, coord_end)
            if ((x[coord_end] >> 12) & 255) == 7 and res_end == coord_end + 2 and x[coord_end + 1] == texture_slot:
                coordinate = x[dest_end:coord_end]
                patched.append([(3 + len(coordinate)) << 24 | 54, 0x100032, temporary, *coordinate])
                patched.append([0x06000036, 0x100042, temporary, 0x20800A, 0, layer_offset // 16])
                x = x[:dest_end] + [0x100246, temporary] + x[coord_end:]
                x[0] = (x[0] & ~(127 << 24)) | (len(x) << 24)
                j = 1
                while x[j - 1] & 0x80000000:
                    if x[j] & 63 == 2:
                        if (x[j] >> 6) & 31 != 3:
                            raise ValueError('Unexpected sample dimension')
                        x[j] = (x[j] & ~(31 << 6)) | (8 << 6)
                    j += 1
                samples += 1
        patched.append(x)
    if declarations != 1 or not samples:
        raise ValueError('No unambiguous source camo sample')
    words = header + [v for x in patched for v in x]
    words[1] = len(words)
    return struct.pack('<' + str(len(words)) + 'I', *words), {
        'samples': samples,
        'new_temp': temporary,
        'source_instructions': len(ins),
        'unchanged_instructions': len(ins) - samples - 3,
    }


def patch_reflection(payload, texture_slot, layer_offset):
    data = bytearray(payload)
    cbs, cbo, resources, ro = struct.unpack_from('<4I', data, 0)

    def name(at):
        return bytes(data[at : data.index(0, at)]).decode()

    material = None
    changed = 0
    for i in range(resources):
        at = ro + i * 32
        n, kind, ret, dim, samples, bind, count, flags = struct.unpack_from('<8I', data, at)
        if kind == 2 and bind == texture_slot:
            if dim != 4:
                raise ValueError('Reflection camo is not Texture2D')
            struct.pack_into('<I', data, at + 12, 5)
            changed += 1
        if kind == 0 and bind == 0:
            material = name(n)
    if changed != 1 or material is None:
        raise ValueError('Missing source resource/material reflection')
    for i in range(cbs):
        at = cbo + i * 24
        n, count, vo, size, flags, kind = struct.unpack_from('<6I', data, at)
        if name(n) != material:
            continue
        if layer_offset < size:
            raise ValueError('New layer overlaps reflected material constants')
        old = bytes(data[vo : vo + count * 40])
        record = None
        for v in range(count):
            row = bytes(data[vo + v * 40 : vo + (v + 1) * 40])
            start, vs = struct.unpack_from('<2I', row, 4)
            if vs == 4:
                record = bytearray(row)
                break
        if record is None:
            raise ValueError('No scalar float reflection template')
        type_at = struct.unpack_from('<I', record, 16)[0]
        if struct.unpack_from('<2H', data, type_at) != (0, 3):
            raise ValueError('Scalar reflection template not float')
        string_at = len(data)
        data += b'sourceCamoLayer\0'
        data += bytes(-len(data) % 4)
        newvo = len(data)
        struct.pack_into('<4I', record, 0, string_at, layer_offset, 4, 2)
        struct.pack_into('<I', record, 20, 0)
        data += old + record
        struct.pack_into('<4I', data, at, n, count + 1, newvo, layer_offset + 16)
        return bytes(data)
    raise ValueError('Material cbuffer not found')


def patch_pixel(data, *, texture_slot=8, layer_offset=512):
    if retail_checksum(data) != data[4:20]:
        raise ValueError('Source retail checksum mismatch')
    old = chunks(data)
    new = []
    report = None
    for tag, payload in old:
        if tag in (b'SHDR', b'SHEX'):
            payload, report = patch_code(payload, texture_slot, layer_offset)
        elif tag == b'RDEF':
            payload = patch_reflection(payload, texture_slot, layer_offset)
        new.append((tag, payload))
    if report is None:
        raise ValueError('No shader program')
    header = bytearray(data[: 32 + 4 * len(new)])
    out = header
    for i, (tag, payload) in enumerate(new):
        struct.pack_into('<I', out, 32 + i * 4, len(out))
        out += tag + struct.pack('<I', len(payload)) + payload
    struct.pack_into('<I', out, 24, len(out))
    out[4:20] = retail_checksum(out)
    report.update(
        texture_slot=texture_slot,
        layer_offset=layer_offset,
        material_bytes=layer_offset + 16,
        source_sha256=hashlib.sha256(data).hexdigest(),
        target_sha256=hashlib.sha256(out).hexdigest(),
        unchanged_chunks=[tag.decode() for (tag, a), (_, b) in zip(old, new) if a == b],
    )
    return bytes(out), report


def patch_wrapper(source, destination, *, texture_slot=8, layer_offset=544):
    """Preserve every VS and selector slot; replace all physical PS programs."""
    from inspect_msw import inspect
    from sknp_instancing import build_stage

    source = Path(source)
    destination = Path(destination)
    raw = source.read_bytes()
    info = inspect(source)
    ps = next(stage for stage in info['stages'] if stage['stage'] == 'pixel')
    vs = next(stage for stage in info['stages'] if stage['stage'] == 'vertex')
    slots = []
    reports = []
    cache = {}
    for entry in ps['entries']:
        flags = tuple(int(value, 16) for value in entry['input_flags'])
        if entry['kind'] == 'null':
            code = None
        elif entry['kind'] == 'reference':
            code = entry['reference_index']
        else:
            old = raw[entry['file_offset'] : entry['file_offset'] + entry['bytes']]
            key = hashlib.sha256(old).digest()
            if key not in cache:
                cache[key] = patch_pixel(old, texture_slot=texture_slot, layer_offset=layer_offset)
            code, report = cache[key]
            reports.append(report)
        slots.append((code, *flags))
    stage = build_stage(int(ps['features_hex'], 16), slots)
    pixel_at = ps['header_offset']
    vertex_at = vs['header_offset']
    result = bytearray(raw[:pixel_at] + stage + raw[vertex_at:])
    struct.pack_into('<I', result, 33, pixel_at + len(stage))
    pixel_guid = int.from_bytes(hashlib.sha256(b'resource-source-camo-array-ps:' + stage).digest()[:8], 'little')
    struct.pack_into('<Q', result, 5, pixel_guid)
    guid = int.from_bytes(hashlib.sha256(b'resource-source-camo-array-set:' + result).digest()[:8], 'little')
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(result)
    return {
        'shaderSet': f'0x{guid:016X}',
        'route': f'shaderset/0x{guid:016X}.rpak',
        'pixelGUID': f'0x{pixel_guid:016X}',
        'layerOffset': layer_offset,
        'uberBytes': layer_offset + 16,
        'textureSlot': texture_slot,
        'variants': reports,
        'vertex_stage_unchanged': result[pixel_at + len(stage) :] == raw[vertex_at:],
    }

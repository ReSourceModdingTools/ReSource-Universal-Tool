"""Compiled SM5 programs (DXBC): the parts of the container, the instructions, and the checksum.

Container checksum uses the retail MD5 padding described by Microsoft's
DirectXShaderCompiler lib/DxilHash/DxilHash.cpp (Microsoft, UIUC license),
https://github.com/microsoft/DirectXShaderCompiler/blob/main/lib/DxilHash/DxilHash.cpp.
MD5 compression below is an independent implementation of the standard rounds.
"""

import hashlib
import math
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

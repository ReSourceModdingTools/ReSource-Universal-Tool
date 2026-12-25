"""Readers of the plain records in Miles files. Imports no other audio module, so every one can use it."""

import struct


def u16(data, offset):
    return struct.unpack_from("<H", data, offset)[0]


def u32(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def f32(data, offset):
    return struct.unpack_from("<f", data, offset)[0]


def extent(data, offset, length):
    if offset < 0 or length < 0 or offset + length > len(data):
        raise ValueError("A Miles record extends outside its containing section.")


def expand_event(data, size):
    """Unpack the event token stream of a stock event."""
    cursor = 0
    decoded = bytearray()

    def take_byte():
        nonlocal cursor
        if cursor >= len(data):
            raise ValueError("The compressed event token is truncated.")
        byte = data[cursor]
        cursor += 1
        return byte

    def distance():
        return take_byte() | (take_byte() << 8)

    def extension():
        value = take_byte()
        if value >= 0xC0:
            for shift in (6, 13, 20, 27):
                continuation = take_byte()
                value += continuation << shift
                if continuation < 0x80:
                    break
        return value

    while len(decoded) < size:
        token = take_byte()
        literals = token & 15
        if literals == 15:
            literals += extension()
        if literals == 9:
            literals = min(literals, size - len(decoded))
        if literals > min(size - len(decoded), len(data) - cursor):
            raise ValueError("A literal run exceeds the compressed event bounds.")
        decoded.extend(data[cursor : cursor + literals])
        cursor += literals
        if len(decoded) == size:
            break
        match = token >> 4
        if match < 15:
            offset, length = distance(), match + 4
        else:
            control = take_byte()
            if control & 0x80:
                offset, length = control & 7, (control & 127) // 8 + 4
                if length == 19:
                    length += extension()
            else:
                offset, length = distance(), control + 19
                if control == 127:
                    length += extension()
        if not 0 < offset <= len(decoded) or length > size - len(decoded):
            raise ValueError("A match exceeds the compressed event bounds.")
        for _ in range(length):
            decoded.append(decoded[-offset])
    if cursor != len(data):
        raise ValueError("The compressed event has trailing bytes.")
    return bytes(decoded)

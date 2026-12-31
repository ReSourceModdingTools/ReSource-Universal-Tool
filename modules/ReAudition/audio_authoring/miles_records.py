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


def _extension(data, cursor):
    """(value, next cursor) of the bytes that continue a length."""
    value = data[cursor]
    cursor += 1
    if value >= 0xC0:
        for shift in (6, 13, 20, 27):
            continuation = data[cursor]
            cursor += 1
            value += continuation << shift
            if continuation < 0x80:
                break
    return value, cursor


def expand_event(data, size):
    """Unpack the event token stream of a stock event."""
    try:
        return _expanded(data, size)
    except IndexError:
        raise ValueError("The compressed event token is truncated.") from None


def _expanded(data, size):
    # The banks of a game hold tens of millions of these tokens: whole runs are copied, and nothing is called per byte.
    cursor, end, done = 0, len(data), 0
    decoded = bytearray()
    while done < size:
        token = data[cursor]
        cursor += 1
        if literals := token & 15:
            if literals == 15:
                more, cursor = _extension(data, cursor)
                literals += more
            elif literals == 9 and size - done < 9:
                literals = size - done
            if literals > size - done or literals > end - cursor:
                raise ValueError("A literal run exceeds the compressed event bounds.")
            decoded += data[cursor : cursor + literals]
            cursor += literals
            done += literals
            if done == size:
                break
        match = token >> 4
        if match < 15:
            offset, length = data[cursor] | data[cursor + 1] << 8, match + 4
            cursor += 2
        else:
            control = data[cursor]
            cursor += 1
            if control & 0x80:
                offset, length = control & 7, (control & 127) // 8 + 4
                extended = length == 19
            else:
                offset, length = data[cursor] | data[cursor + 1] << 8, control + 19
                cursor += 2
                extended = control == 127
            if extended:
                more, cursor = _extension(data, cursor)
                length += more
        if not 0 < offset <= done or length > size - done:
            raise ValueError("A match exceeds the compressed event bounds.")
        start = done - offset
        if length <= offset:
            decoded += decoded[start : start + length]
        else:  # the match runs into its own output: its bytes repeat
            decoded += (decoded[start:] * (length // offset + 1))[:length]
        done += length
    if cursor != end:
        raise ValueError("The compressed event has trailing bytes.")
    return bytes(decoded)

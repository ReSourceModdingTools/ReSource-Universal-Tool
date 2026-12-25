"""Skin names of a Season 3 studio model (version 54)."""

import struct

SKINS = 0xE0


def skin_names(studio):
    """The name of each skin. The table after the skins has the offset of every name but the first, which is empty."""
    width, count, table = struct.unpack_from('<III', studio, SKINS)
    at = (table + 2 * width * count + 3) & ~3
    offsets = struct.unpack_from(f'<{count - 1}i', studio, at) if count > 1 else ()
    return [''] + [bytes(studio[offset : studio.index(0, offset)]).decode('utf-8') for offset in offsets]

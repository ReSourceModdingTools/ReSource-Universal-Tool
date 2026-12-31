"""Skins of a Season 3 studio model (version 54): read them, or give a finished model more of them."""

import struct

LENGTH, TYPES, TEXTURES, SKINS, PARTS = 0x50, 0xCC, 0xD0, 0xE0, 0xEC
PART, MODEL, MESH = 16, 136, 92  # record sizes: body part, model of a body part, mesh of a model
TEXTURE = '<iQ'  # name offset from this row, GUID


def _text(studio, at):
    return bytes(studio[at : studio.index(0, at)]).decode('utf-8')


def skin_names(studio):
    """The name of each skin. The table after the skins has the offset of every name but the first, which is empty."""
    width, count, table = struct.unpack_from('<III', studio, SKINS)
    at = (table + 2 * width * count + 3) & ~3
    offsets = struct.unpack_from(f'<{count - 1}i', studio, at) if count > 1 else ()
    return [''] + [_text(studio, offset) for offset in offsets]


def skins(studio):
    """The material of every slot, as a number in the material list, for each skin."""
    width, count, table = struct.unpack_from('<III', studio, SKINS)
    return [struct.unpack_from(f'<{width}H', studio, table + 2 * width * skin) for skin in range(count)]


def textures(studio):
    """The materials of the model as (name, GUID)."""
    count, table = struct.unpack_from('<II', studio, TEXTURES)
    rows = ((at, *struct.unpack_from(TEXTURE, studio, at)) for at in range(table, table + 12 * count, 12))
    return [(_text(studio, at + name), guid) for at, name, guid in rows]


def mesh_slots(studio):
    """The skin slots that a mesh of the model draws with. A skin can hold more slots than that."""
    def rows(at, count, offset, size):
        number, start = (struct.unpack_from('<i', studio, at + field)[0] for field in (count, offset))
        return range(at + start, at + start + size * number, size)

    number, start = struct.unpack_from('<2i', studio, PARTS)
    return {
        struct.unpack_from('<i', studio, mesh)[0]
        for part in range(start, start + PART * number, PART)
        for model in rows(part, 4, 12, MODEL)
        for mesh in rows(model, 76, 80, MESH)
    }


def draw_first(studio, guids):
    """The model with the meshes of these materials before the others of their body part.

    The game draws the meshes of a pass in the order of this list. A mesh keeps its number, which is its place in the
    vertex file, so only the list changes.
    """
    materials = textures(studio)
    slots = {slot for row in skins(studio) for slot, number in enumerate(row) if materials[number][1] in guids}
    if not slots:
        return bytes(studio)
    studio = bytearray(studio)
    number, start = struct.unpack_from('<2i', studio, PARTS)
    for part in range(start, start + PART * number, PART):
        models, offset = (struct.unpack_from('<i', studio, part + field)[0] for field in (4, 12))
        for model in range(part + offset, part + offset + MODEL * models, MODEL):
            count, meshes = struct.unpack_from('<2i', studio, model + 76)
            at = range(model + meshes, model + meshes + MESH * count, MESH)
            rows = [bytearray(studio[mesh : mesh + MESH]) for mesh in at]
            rows.sort(key=lambda row: struct.unpack_from('<i', row)[0] not in slots)
            for mesh, row in zip(at, rows):
                struct.pack_into('<i', row, 4, model - mesh)
                studio[mesh : mesh + MESH] = row
    return bytes(studio)


def set_skins(studio, added, rows, names):
    """The model with this list of skins.

    added: materials for the end of the material list, as (name, GUID, number of the material whose type they share).
    rows: per skin the material number of every slot. names: a name for every skin but the first, which has none in
    this format. The game looks skins up by name without checking for a missing table, so every skin needs one.
    """
    studio = bytearray(studio)
    if studio[:8] != b'IDST\x36\0\0\0' or struct.unpack_from('<I', studio, LENGTH)[0] != len(studio):
        raise ValueError('Not a finished Season 3 model')
    have = textures(studio)
    types_at, = struct.unpack_from('<I', studio, TYPES)
    types = bytes(studio[types_at : types_at + len(have)]) + bytes(studio[types_at + like] for _, _, like in added)
    have += [(name, guid) for name, guid, _ in added]
    width, = struct.unpack_from('<I', studio, SKINS)
    if any(len(row) != width or max(row, default=0) >= len(have) for row in rows):
        raise ValueError('A skin does not fit the materials of the model')
    if len(names) != len(rows) - 1 or not all(names) or len(set(names)) != len(names):
        raise ValueError('Every skin but the first needs its own name')

    def append(data):
        studio.extend(b'\0' * (-len(studio) % 4))
        studio.extend(data)
        return len(studio) - len(data)

    types_at, table = append(types), append(bytes(12 * len(have)))
    for i, (name, guid) in enumerate(have):
        at = table + 12 * i
        struct.pack_into(TEXTURE, studio, at, append(name.encode() + b'\0') - at, guid)
    labels = [append(name.encode() + b'\0') for name in names]
    skins_at = append(b''.join(struct.pack(f'<{width}H', *row) for row in rows))
    append(struct.pack(f'<{len(labels)}i', *labels))  # read right behind the skins
    append(b'')
    struct.pack_into('<III', studio, TYPES, types_at, len(have), table)
    struct.pack_into('<III', studio, SKINS, width, len(rows), skins_at)
    struct.pack_into('<I', studio, LENGTH, len(studio))
    return bytes(studio)

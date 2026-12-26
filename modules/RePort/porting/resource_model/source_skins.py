"""More skins for a Source model, each with a name.

The skin table of a Source model has no names, while that of Season 3 has 1 for every skin but the first. The names travel in the
key values of the model, the place Source keeps text for a game, as a block an author can also write in a QC $keyvalues:

  skin_names { "1" "imc_field" "2" "imc_urban" }

The converter puts them in the skin table of the Season 3 model and takes the block out.
"""

import re
import struct

from .binary import FormatError
from .format_profiles import studio
from .geometry import unpack

BLOCK = re.compile(rb'"?skin_names"?\s*\{([^{}]*)\}\s*', re.I)
PAIR = re.compile(rb'"?(\d+)"?\s+"([^"]*)"')


def split_names(keyvalues):
    """({skin number: name}, the key values without them)."""
    names = {int(n): name.decode('ascii') for block in BLOCK.findall(keyvalues) for n, name in PAIR.findall(block)}
    rest = BLOCK.sub(b'', keyvalues)
    return names, rest if rest.strip(b'\0 \r\n\t') else b''


def add_skins(data, skins):
    """The model with 1 more skin for each of skins, (name, {material: replacement}), after those it has.

    A material that a skin does not name stays as it is in skin 0. Returns (model, [skin number]).
    """
    from .model import parse_model

    model = parse_model(data)
    shift = 4 if model.version == 53 else 0
    if not model.skins or not model.skins[0]:
        raise FormatError('The model has no skin table')
    names, keyvalues = split_names(model.keyvalues)
    plain = lambda name: name.replace('\\', '/').casefold()
    materials, rows, numbers = list(model.materials), list(model.skins), []
    slots = {plain(m): i for i, m in reversed(list(enumerate(materials)))}
    for name, moved in skins:
        if not re.fullmatch(r'[A-Za-z0-9_]+', name) or name in names.values():
            raise FormatError(f'The skin name {name!r} is taken or not letters, numbers and _')
        moved = {plain(k): v for k, v in moved.items()}
        row = []
        for slot in rows[0]:
            new = moved.get(plain(materials[slot]))
            if new is not None and plain(new) not in slots:
                slots[plain(new)] = len(materials)
                materials.append(new)
            row.append(slot if new is None else slots[plain(new)])
        numbers.append(len(rows))
        names[len(rows)] = name
        rows.append(tuple(row))
    out = bytearray(data)

    def append(raw):
        out.extend(bytes(-len(out) % 4))
        out.extend(raw)
        return len(out) - len(raw)

    stride = studio('texture_stride', model.version)
    old = unpack(data, 'i', 208 + shift)[0]
    records = bytearray(data[old : old + stride * len(model.materials)]) + bytes(stride * (len(materials) - len(model.materials)))
    table = append(records)
    for i, name in enumerate(materials):
        struct.pack_into('<i', out, table + stride * i, append(name.encode('utf-8', 'surrogateescape') + b'\0') - table - stride * i)
    skin_at = append(b''.join(struct.pack(f'<{len(row)}H', *row) for row in rows))
    listed = ' '.join(f'"{n}" "{name}"' for n, name in sorted(names.items()))
    text = keyvalues.rstrip(b'\0') + f'skin_names {{ {listed} }}\n'.encode() + b'\0'
    struct.pack_into('<2i', out, 204 + shift, len(materials), table)
    struct.pack_into('<2i', out, 224 + shift, len(rows), skin_at)
    struct.pack_into('<2i', out, 312 + shift, append(text), len(text))
    struct.pack_into('<i', out, 76 + shift, len(out))
    return bytes(out), numbers

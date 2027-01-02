"""Changes values of the physics data (PHY) of a model in place: its shapes and every value not named stay as they are."""

import math
import struct

from model_break_pieces import _blocks, property_offset, property_text
from model_physics_check import model_facts

PART_VALUES = ('mass', 'damping', 'rotdamping', 'inertia', 'surfaceprop')
JOINT_VALUES = ('min', 'max', 'friction')


def _text(key, value):
    if key == 'surfaceprop':
        value = str(value)
        if not value or any(c in value for c in '"{}\r\n\0'):
            raise ValueError(f'Not a surface name: {value!r}')
        return value
    value = float(value)
    if not math.isfinite(value):
        raise ValueError(f'{key} is not a number')
    if key == 'mass' and value <= 0:
        raise ValueError('A mass must be above 0')
    return f'{value:.6f}'


def edit(data, *, part=None, values=None, joint=None, axis=None, limits=None):
    """(new PHY, total mass). part: name of 1 part, None for all. joint: the part that hangs on it, None for all.

    values holds PART_VALUES; limits holds JOINT_VALUES for `axis` (x, y or z; None for all 3).
    """
    at, text = property_offset(data), property_text(data)
    blocks = list(_blocks(text))
    names = {dict((k, v) for k, v, _, _ in rows).get('index'): dict((k, v) for k, v, _, _ in rows).get('name', '')
             for name, rows in blocks if name == 'solid'}
    changes, hits = [], {'part': 0, 'joint': 0}

    def put(rows, key, value):
        row = next((row for row in rows if row[0] == key), None)
        if row:
            changes.append((row[2], row[3], f'"{value}"'))
        else:
            changes.append((rows[-1][3], rows[-1][3], f'\n"{key}" "{value}"'))

    masses, edited = [], dict(values or {})
    for name, rows in blocks:
        fields = {key: value for key, value, _, _ in rows}
        if name == 'solid':
            mine = part is None or fields.get('name', '').casefold() == part.casefold()
            if mine and edited:
                hits['part'] += 1
                for key, value in edited.items():
                    if key not in PART_VALUES:
                        raise ValueError(f'Physics has no value {key}')
                    put(rows, key, _text(key, value))
            masses.append(float(edited['mass'] if mine and 'mass' in edited else fields.get('mass', 1)))
        elif name == 'ragdollconstraint' and limits:
            if joint is not None and names.get(fields.get('child'), '').casefold() != joint.casefold():
                continue
            hits['joint'] += 1
            for letter in axis or 'xyz':
                new = {key: float(limits.get(key, fields.get(letter + key, 0))) for key in JOINT_VALUES}
                if new['min'] > new['max']:
                    raise ValueError(f"The {letter} limits of {names.get(fields.get('child'))} would go from "
                                     f"{new['min']:g} to {new['max']:g}; the lower one must come first")
                for key in limits:
                    put(rows, letter + key, _text(key, limits[key]))
    if edited and not hits['part']:
        raise ValueError(f"The physics has no part {part}. It has: {', '.join(names.values())}")
    if limits and not hits['joint']:
        raise ValueError('The physics has no joint' + (f' for {joint}' if joint else ''))
    total = sum(masses)
    if 'mass' in edited:
        for name, rows in blocks:
            if name == 'editparams' and rows:
                put(rows, 'totalmass', _text('mass', total))
    out, done = [], 0
    for start, end, new in sorted(changes, key=lambda change: change[:2]):
        out += text[done:start], new
        done = end
    new = ''.join((*out, text[done:])).encode('latin-1')
    return data[:at] + new + data[at + len(text):], total


def bind(model, data, total=None):
    """The Season 3 model that states this physics; any other model keeps its bytes, its PHY stands beside it."""
    if model_facts(model) is None or struct.unpack_from('<i', model, 4)[0] != 54:
        raise ValueError('Only a Season 3 model (RMDL) states the size of its physics')
    new = bytearray(model)
    if not struct.unpack_from('<i', new, 460)[0]:
        struct.pack_into('<i', new, 460, -123456)
    struct.pack_into('<i', new, 476, len(data))
    if total is not None:
        struct.pack_into('<f', new, 336, total)
    return bytes(new)

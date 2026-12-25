"""Titanfall 2's cloak look for the draws that ask for it, inside the shaders of the target game.

Both games draw a cloaked model in 2 steps: a mask program writes its strength into the alpha of the scene, then the final post
program blends a brighter, greyer copy of the scene in where alpha is below 1. A draw asks for the look of Titanfall 2 by adding
MARK to its cloak factor. The mask then writes its strength above 1 instead of below it, and the post program treats that
side with the arithmetic and the values of Titanfall 2. Every other draw takes the stock path, instruction for instruction."""

import struct

from source_bloom import read_vcs, repacked, write_vcs
from source_palette_dxbc import chunks, instructions

POST = 'shaders/fxc/engine_post_ps50.vcs'
MATERIAL = 'material/engine/cloak_sknp'  # 1 of the engine's cloak materials, they all share the mask program
MASK = 'resource_cloak_mask.dxbc'  # the material plugin reads it from the folder of a mod
MARK = 2.0  # the material plugin adds the same
ADD, DP3, ENDIF, IF, LT, MAD, MOV, MUL, RET, TEMPS = 0, 16, 21, 31, 49, 50, 54, 56, 62, 104
SETTINGS = ('brighten', 'brighten_add', 'desaturate')
# The rows of the post program's constants that hold them.
FIELDS = {(4, 0xAA): 'brighten', (4, 0xFF): 'brighten_add', (5, 0xFF): 'desaturate'}


def bits(value):
    return struct.unpack('<I', struct.pack('<f', value))[0]


def number(value):
    return struct.unpack('<f', struct.pack('<I', value))[0]


def op(row):
    return row[0] & 2047


def code(program):
    """(chunk tag, header words, instructions) of a compiled program."""
    held = dict(chunks(program))
    tag = next(t for t in (b'SHEX', b'SHDR') if t in held)
    return tag, *instructions(held[tag])


def rebuilt(program, tag, head, rows):
    words = [*head, *(word for row in rows for word in row)]
    words[1] = len(words)
    return repacked(program, tag, struct.pack('<%dI' % len(words), *words))


def setting_at(row, at):
    """The cloak setting that the 4 component constant operand at a place of an instruction reads whole, or None."""
    if at + 2 >= len(row) or row[at] & ~0xFF0 != 0x208006 or row[at + 1] != 1:
        return None
    return FIELDS.get((row[at + 2], row[at] >> 4 & 0xFF))


def setting_reads(rows):
    return [(i, at, name) for i, row in enumerate(rows) for at in range(1, len(row)) if (name := setting_at(row, at))]


def cloak_block(rows):
    """(place of the strength, place of the if, place of the endif) of the cloak step, or None in a program without one."""
    reads = setting_reads(rows)
    if not reads:
        return None
    if sorted(name for _, _, name in reads) != sorted(SETTINGS):
        raise ValueError('Unsupported cloak constants in a post program')
    start = next((i for i in range(reads[0][0], -1, -1) if op(rows[i]) == IF), 0)
    end = next((i for i in range(start, len(rows)) if op(rows[i]) == ENDIF), 0)
    if start < 2 or end < reads[-1][0] or op(rows[start - 1]) != LT or op(rows[start - 2]) != ADD:
        raise ValueError('Unsupported cloak step in a post program')
    test, strength = rows[start - 1], rows[start - 2]
    # strength = 1 - alpha; if (0 < strength)
    if len(test) != 7 or test[3:5] != [0x4001, 0] or test[6] != strength[2] or strength[-2:] != [0x4001, bits(1)]:
        raise ValueError('Unsupported cloak strength in a post program')
    return start - 2, start, end


def luma_row(rows, block):
    found = [i for i in range(block[1], block[2]) if op(rows[i]) == DP3 and rows[i][-5] == 0x4002]
    if len(found) != 1:
        raise ValueError('Unsupported cloak brightness in a post program')
    return found[0]


def luma(program):
    """The brightness weights of the cloak step as raw words, or None in a program without one."""
    _, _, rows = code(program)
    block = cloak_block(rows)
    return block and tuple(rows[luma_row(rows, block)][-4:])


def patched_post(program, settings, weights):
    """The post program that also knows marked pixels, or the same bytes when it has no cloak step."""
    tag, head, rows = code(program)
    block = cloak_block(rows)
    if block is None:
        return program
    strength, start, end = block
    declared = next(i for i, row in enumerate(rows) if op(row) == TEMPS)
    flag = rows[declared][1]
    rows[declared] = [rows[declared][0], flag + 1]
    source, target = rows[start - 1][5:7], rows[strength][1:3]
    body = [list(row) for row in rows[start + 1:end]]
    body[luma_row(rows, block) - start - 1][-4:] = weights
    # From the back, a longer operand moves no place that is still to be replaced.
    for i, at, name in reversed(setting_reads(body)):
        row = body[i]
        row[at:at + 3] = [0x4002, *[bits(settings[name])] * 4]
        row[0] = row[0] & ~(127 << 24) | len(row) << 24
    marked = [
        [0x07000031, 0x100012, flag, *source, 0x4001, 0],  # flag = strength < 0
        [0x0304001F, 0x10000A, flag],
        [0x06000036, *target, source[0] | 0x80000000, 0x41, source[1]],  # strength = -strength
        *body,
        [0x05000036, *target, 0x4001, 0],  # the stock step below does nothing
        [0x01000015],
    ]
    return rebuilt(program, tag, head, rows[:strength + 1] + marked + rows[strength + 1:])


def patched_mask(program):
    """The mask program that mirrors its alpha above 1 for a marked draw. Both games mask with the same strength, 1 - alpha:
    what Titanfall 2 leaves to the blend state of its material, this program already subtracts itself."""
    tag, head, rows = code(program)
    tail = rows[-5:]
    if [op(row) for row in tail] != [MUL, MAD, MUL, MOV, RET]:
        raise ValueError('Unsupported cloak mask program')
    fog, factor, output = tail[:3]
    if factor[3:6] != [0x20800A, 1, 0] or factor[6] != 0x4001 or factor[8] != 0x4001 or fog[1:3] != [0x100012, 0] or \
            output[1:] != [0x102082, 0, 0x10001A, 0, 0x10000A, 0]:
        raise ValueError('Unsupported registers in the mask program')
    declared = next(i for i, row in enumerate(rows) if op(row) == TEMPS)
    own = rows[declared][1]
    rows[declared] = [rows[declared][0], own + 1]
    constant, scale, low = factor[3:6], number(factor[7]), number(factor[9])
    marked = [
        [0x08000031, 0x100012, own, 0x4001, bits(MARK / 2), *constant],  # own = MARK / 2 < factor
        [0x0304001F, 0x10000A, own],
        # the stock scale, without MARK
        [0x0A000032, 0x100012, own, *constant, 0x4001, factor[7], 0x4001, bits(low - MARK * scale)],
        [0x0A000032, 0x102082, 0, 0x8010000A, 0x41, own, 0x10000A, 0, 0x4001, bits(2)],  # alpha = 2 - the stock alpha
        [0x01000015],
    ]
    return rebuilt(program, tag, head, [*rows[:-1], *marked, rows[-1]])


def programs(data):
    """Every (index, compiled program) of a legacy shader file whose blocks are unpacked."""
    if len(data) < 28 or struct.unpack_from('<I', data)[0] != 6:
        raise ValueError('Expected legacy VCS format 6')
    for n in range(struct.unpack_from('<I', data, 20)[0]):
        combo, at = struct.unpack_from('<II', data, 28 + 8 * n)
        while combo != 0xFFFFFFFF and (word := struct.unpack_from('<I', data, at)[0]) != 0xFFFFFFFF:
            if word >> 30 != 2:
                raise ValueError('Supply a shader file with unpacked blocks')
            at, end = at + 4, at + 4 + (word & 0x3FFFFFFF)
            while at < end:
                index, size = struct.unpack_from('<II', data, at)
                yield index, data[at + 8:at + 8 + size]
                at += 8 + size


def build_post(source, target, dest, settings):
    """Write the target's post shader with the cloak step of the source beside its own. Returns how many programs changed."""
    if set(settings) != set(SETTINGS):
        raise ValueError('The cloak needs the values ' + ', '.join(SETTINGS))
    weights = next((found for _, program in programs(source.read_bytes()) if (found := luma(program))), None)
    if weights is None:
        raise ValueError(f'{source.name} of the source game has no cloak step')
    header, records = read_vcs(target)
    made = [(index, patched_post(program, settings, weights)) for index, program in records]
    changed = sum(new is not old for (_, new), (_, old) in zip(made, records))
    if not changed:
        raise ValueError(f'{target.name} of this Season 3 has no cloak step')
    write_vcs(dest, header, made)
    return changed


def build_mask(folder, dest):
    """Write the marked version of the 1 mask program among the exported shaders of a cloak material."""
    made = []
    for path in sorted(folder.glob('*.msw')):
        data = path.read_bytes()
        at = data.find(b'DXBC')
        while at >= 0:
            size = struct.unpack_from('<I', data, at + 24)[0]
            program = data[at:at + size]
            if code(program)[1][0] >> 16 == 0:  # a pixel program
                made.append(patched_mask(program))
            at = data.find(b'DXBC', at + size)
    if len(set(made)) != 1:
        raise ValueError(f'This Season 3 has {len(set(made))} cloak mask programs, expected 1')
    dest.write_bytes(made[0])

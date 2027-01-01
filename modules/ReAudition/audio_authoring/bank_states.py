"""The state numbers of the plays of a sound bank, and the walk through its events that finds them.

Each play has a state number, and a bank has a table with 1 word for each number below the count in its header (0xC4).
The mixer counts the voices of a number in 1 bank, but then lists the voices of every bank that have the same number
(mileswin64 0x1800427C1, 0x18004285C) in room for the voices it counted. So 2 loaded banks may never share a number: the
list grows over the stack. Season 3 has 1 bank, so its own numbers never meet. A bank RUT writes takes numbers that no
other bank in the game has.

A number stands for more than 1 word: what follows it belongs to the same play or selector (state_size()).
"""

from pathlib import Path
import mmap
import struct
import zlib

from miles_records import expand_event, extent, u16, u32

NONE = 0xFFFFFFFF
EXTERNAL = 0x80000000  # a number of the project, not of the bank
PROJECT_TAG = 0xFC
# The parameter of a play that is an expression when its flag at 0x7C is set.
PLAY_FLAGS = ((1, 0x3C), (4, 0x38), (32, 0x50), (64, 0x40), (128, 0x44), (512, 0x48),
              (0x400, 0x4C))
PLAY_EXPRESSIONS = (0x1C, 0x20, 0x24, 0x28)
PLAY_STATE = 0x64
SHUFFLE = 4  # the mode of a selector


def state_size(mode=None, count=0):
    """The words of the state table that 1 play takes (no mode), or a selector of this mode with count sources.
    A shuffle remembers its position and 1 bit per source."""
    return 1 + max(1, (count + 31) // 32) if mode == SHUFFLE else 2


def is_authored(path, project=None):
    """Whether RUT made this bank (its id comes from its name), for this sound project if one is given."""
    with Path(path).open('rb') as stream:
        head = stream.read(0x14)
    if head[:8] != b'KNBC\x28\0\0\0' or u32(head, 0x0C) != zlib.crc32(('ReVerberate/' + Path(path).stem).encode()):
        return False
    return project is None or u32(head, 0x10) == u32(Path(project).read_bytes(), PROJECT_TAG)


def records(raw):
    """(offset, opcode, size) of every action of an event."""
    at = 0
    while at < len(raw):
        extent(raw, at, 4)
        opcode = raw[at] & 15
        size = 4 if opcode == 10 else 4 * u16(raw, at + 2)
        if size < 4:
            raise ValueError('An event action has no length')
        extent(raw, at, size)
        yield at, opcode, size
        at += size


def references(raw):
    """(offset, kind) of every word of an event that means something only inside its bank."""
    for at, opcode, size in records(raw):
        record = raw[at : at + size]
        if opcode == 0:
            yield from ((at + offset, kind) for offset, kind in _play_references(record))
        elif opcode == 1:
            yield from ((at + 4, 'name'), (at + 8, 'name'))
        elif opcode == 2 and record[8] & 0x40:
            yield at + 4, 'target'
        elif opcode == 8:
            yield from ((at + 12 + 4 * i, 'event') for i in range(record[4]))
            if record[5]:
                yield at + 8, 'expression'
        elif opcode == 9:
            yield at + 16, 'name'
        elif opcode == 11:
            yield from ((at + 4 + 4 * i, 'name') for i in range(record[1]))
        elif opcode == 12:
            yield from ((at + offset, 'expression') for flag, offset in ((1, 8), (2, 12)) if record[1] & flag)


def _play_references(record):
    extent(record, 0, 0x80)
    yield from ((offset, 'expression') for offset in PLAY_EXPRESSIONS)
    yield from ((offset, 'expression') for flag, offset in PLAY_FLAGS if u32(record, 0x7C) & flag)
    yield from ((0x30, 'chain'), (0x54, 'name'), (PLAY_STATE, 'state'))
    route = 4 * u16(record, 0x6E)
    for _ in range((record[6] & 15) + 1):
        flags = u16(record, route + 2)
        if flags & 0x8000:
            yield route + 8, 'expression'
        if flags & 0x1000:
            yield route + 12, 'expression'
        route += 16 + 8 * (flags & 0xFFF)
    groups, layers, tree, table = (4 * u16(record, offset) for offset in (0x72, 0x74, 0x76, 0x7A))
    seen = set()
    for index in range(record[0x61]):
        group = groups + 4 * u16(record, table + 2 * index)
        flags = u16(record, group + 0x12)
        yield from ((group + offset, 'expression') for flag, offset in ((2, 0x34), (4, 0x3C), (0x200, 0x54)) if flags & flag)
        if record[group + 0x70] & 0x20:
            yield group + 0x78, 'expression'
        for i in range(record[group + 4]):
            layer = layers + 4 * record[group + 6] + 0x20 * i
            if layer in seen:
                continue
            seen.add(layer)
            flags = u16(record, layer + 4)
            yield from ((layer + offset, 'expression') for flag, offset in ((1, 8), (2, 0x10)) if flags & flag)
            if u32(record, layer) != NONE:
                root = tree + 4 * u32(record, layer)
                yield from _selector_references(record, root, root, seen)


def _selector_references(record, node, root, seen):
    if ('node', node) in seen:
        return
    seen.add(('node', node))
    extent(record, node, 8)
    tag, _, count = struct.unpack_from('<BBH', record, node)
    if tag & 7 == 0:
        yield node + 4, 'source'
        return
    yield node + (4 if tag & 7 == 5 else 8), 'expression' if tag & 7 == 5 else 'state'
    table = node + (16 if tag & 0x80 else 12)
    for i in range(count):
        yield from _selector_references(record, root + 4 * u16(record, table + 2 * i), root, seen)


def states(raw):
    """(offset, number, words) of every state of an event that is the bank's own."""
    plays = {at + PLAY_STATE for at, opcode, _ in records(raw) if opcode == 0}
    for at, kind in references(raw):
        if kind == 'state' and not u32(raw, at) & EXTERNAL:
            yield at, u32(raw, at), state_size() if at in plays else state_size(raw[at - 8] & 7, u16(raw, at - 6))


def crowded(data):
    """Whether a play or selector of a bank that RUT made reaches into the words of the next one."""
    words = {}
    for _, raw in event_records(data):
        for _, number, count in states(raw):
            words[number] = max(count, words.get(number, 0))
    numbers = sorted(words)
    return any(n + words[n] > following for n, following in zip(numbers, [*numbers[1:], u32(data, 0xC4) // 4]))


def event_records(data):
    """(name reference, actions) of every event of a bank."""
    for i in range(u32(data, 0xB0)):
        ref, at = struct.unpack_from('<II', data, u32(data, 0x68) + 8 * i)
        at += u32(data, 0x70)
        size, packed = struct.unpack_from('<HH', data, at)
        raw = data[at + 4 : at + 4 + packed]
        yield ref, raw if size == packed else expand_event(raw, size)


def event_names(path):
    """The names of the events of a Season 3 bank, from its directory alone."""
    with Path(path).open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
        strings, rows = u32(data, 0x80), u32(data, 0x68)
        starts = (strings + u32(data, rows + 8 * i) for i in range(u32(data, 0xB0)))
        return {data[at : data.find(b'\0', at)].decode('latin-1') for at in starts}


def used(data):
    """(first, end) of the state numbers of a bank that RUT made: from its lowest number to the end of its table."""
    end = u32(data, 0xC4) // 4
    return min((number for _, raw in event_records(data) for _, number, _ in states(raw)), default=end), end


def ranges(ship):
    """{bank: (first, end)} of the state numbers of every bank in a folder. A bank of the game itself starts at 0."""
    found = {}
    for path in sorted(Path(ship).glob('*.mbnk')):
        with path.open('rb') as stream:
            head = stream.read(0xC8)
        if head[:8] == b'KNBC\x28\0\0\0':
            found[path.stem] = used(path.read_bytes()) if is_authored(path) else (0, u32(head, 0xC4) // 4)
    return found


def shared(found):
    """The pairs of banks that have a state number in common."""
    rows = sorted((first, end, name) for name, (first, end) in found.items())
    return [(a[2], b[2]) for i, a in enumerate(rows) for b in rows[i + 1 :] if max(a[0], b[0]) < min(a[1], b[1])]


def free_start(ship, name, count, found=None):
    """The lowest state number from which count numbers are free next to the other banks of the game.
    found: what ranges() gave for the banks to stay clear of, when they are not all in the folder ship."""
    at = 0
    for first, end in sorted(r for bank, r in (ranges(ship) if found is None else found).items() if bank.casefold() != name.casefold()):
        if first - at >= count:
            break
        at = max(at, end)
    if at + count > EXTERNAL:
        raise ValueError('The banks of the game leave no room for the state numbers of one more')
    return at


def moved(directory, data, start):
    """The events of a new bank (its directory and data) whose state numbers begin at start in place of 0."""
    data = bytearray(data)
    for _, at in struct.iter_unpack('<II', directory):
        size, packed = struct.unpack_from('<HH', data, at)
        if size != packed:
            raise ValueError('The events of a new bank have to be plain')
        for place, number, _ in states(bytes(data[at + 4 : at + 4 + size])):
            struct.pack_into('<I', data, at + 4 + place, start + number)
    return bytes(data)

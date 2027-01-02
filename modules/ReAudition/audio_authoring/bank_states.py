"""The state numbers of the plays of a sound bank, and the walk through its events that finds them.

Each play has a state number, and a bank has a table with 1 word for each number below the count in its header (0xC4).
The mixer counts the voices of a number in 1 bank, but then lists the voices of every bank that have the same number
(mileswin64 0x1800427C1, 0x18004285C) in room for the voices it counted. So 2 loaded banks may never share a number: the
list grows over the stack. Season 3 has 1 bank, so its own numbers never meet. A bank RUT writes takes numbers that no
other bank in the game has.

A number stands for more than 1 word: what follows it belongs to the same play or selector (state_size()).
"""

from collections import Counter
from pathlib import Path
import json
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
# The group of a play as RUT writes and walks it: (the bytes of its head). Builds of Miles differ in the head (its size and
# where 4 of its fields are); foundation/profiles/reaudition/group-layouts.json has one entry per head, and the head of a game
# is measured in its own bank (layout()). A bank is read and written in the layout of its game.
GROUP = (0x58,)
GROUPS = Path(__file__).resolve().parents[3] / 'foundation/profiles/reaudition/group-layouts.json'
# Which values of a group and of a layer are expressions, by the bit that says so; the types of a fade whose value is a name.
GROUP_CURVES = {2: 0x34, 4: 0x3C, 8: 0x38, 0x10: 0x40, 0x20: 0x44, 0x40: 0x48, 0x80: 0x4C, 0x100: 0x50, 0x200: 0x54}
LAYER_CURVES = {1: 0x08, 2: 0x10, 4: 0x14, 8: 0x0C}
NAMED_FADES = (1, 3)
SWITCH_ROW = 0x2C  # a row of the switch table of a play, then 1 word per group it can choose
PLAY_PARTS = (0x6E, 0x70, 0x72, 0x74, 0x76, 0x78, 0x7A)  # the words of a play that say where a part of it starts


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


def references(raw, group=None):
    """(offset, kind) of every word of an event that means something only inside its bank. group: the layout (see layout())
    of its plays, GROUP when not given."""
    for at, opcode, size in records(raw):
        record = raw[at : at + size]
        if opcode == 0:
            yield from ((at + offset, kind) for offset, kind in _play_references(record, (group or GROUP)[0]))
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


def _play_references(record, head):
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
    table = heads()
    curves, size = table[head]['fields'][table['curves']]
    layers, tree, seen = 4 * u16(record, 0x74), 4 * u16(record, 0x76), set()

    def roots(at):  # a word that starts a tree of selectors, in words from the start of the trees
        if u32(record, at) != NONE:
            root = tree + 4 * u32(record, at)
            yield from _selector_references(record, root, root, seen)

    yield 0x68, 'expression'
    for group in _walk(record, head):
        yield from ((group, 'name'), (group + 0x2C, 'name'))
        yield from ((group + 0x14 + 8 * i, 'name') for i in range(3) if record[group + 0x0A + i] in NAMED_FADES)
        flags = int.from_bytes(record[group + curves : group + curves + size], 'little')
        yield from ((group + offset, 'expression') for flag, offset in GROUP_CURVES.items() if flags & flag)
        for i in range(record[group + table['regions']]):
            region = group + head + table['region'] * i
            yield from roots(region)
            yield from roots(region + 4)
            yield from ((region + 8, 'expression'), (region + 0x0C, 'name'), (region + 0x10, 'name'))
            if record[region + 0x18] & 0x20:
                yield region + 0x20, 'expression'
        for i in range(record[group + table['stops']]):
            stop = group + head + table['region'] * record[group + table['regions']] + table['stop'] * i
            yield from roots(stop)
            yield stop + 4, 'expression'
        for i in range(record[group + 4]):
            layer = layers + 4 * record[group + 6] + 0x20 * i
            if layer in seen:
                continue
            seen.add(layer)
            flags = u16(record, layer + 4)
            yield from ((layer + offset, 'expression') for flag, offset in LAYER_CURVES.items() if flags & flag)
            yield layer + 0x18, 'expression'
            yield from roots(layer)
    yield from ((row, 'expression') for row in _switch_rows(record))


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


def states(raw, group=None):
    """(offset, number, words) of every state of an event that is the bank's own. group: see references()."""
    plays = {at + PLAY_STATE for at, opcode, _ in records(raw) if opcode == 0}
    for at, kind in references(raw, group):
        if kind == 'state' and not u32(raw, at) & EXTERNAL:
            yield at, u32(raw, at), state_size() if at in plays else state_size(raw[at - 8] & 7, u16(raw, at - 6))


def crowded(data):
    """Whether a play or selector of a bank that RUT made reaches into the words of the next one."""
    words, group = {}, layout(data)
    for _, raw in event_records(data):
        for _, number, count in states(raw, group):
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
    end, group = u32(data, 0xC4) // 4, layout(data)
    return min((number for _, raw in event_records(data) for _, number, _ in states(raw, group)), default=end), end


def ranges(ship):
    """{bank: (first, end)} of the state numbers of every bank in a folder. A bank of the game itself starts at 0."""
    found = {}
    for path in sorted(Path(ship).glob('*.mbnk')):
        with path.open('rb') as stream:
            head = stream.read(0xC8)
        if head[:8] == b'KNBC\x28\0\0\0':
            found[path.stem] = _once(used, path) if is_authored(path) else (0, u32(head, 0xC4) // 4)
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


_HEADS = {}


def heads():
    """group-layouts.json: {bytes of a head: its entry, with numbers}, and the sizes under 'regions', 'stops', 'region', 'stop', 'common',
    'curves'."""
    if not _HEADS:
        data = json.loads(GROUPS.read_text(encoding='utf-8'))
        _HEADS.update({key: int(data[key], 16) for key in ('regions', 'stops', 'region', 'stop', 'common')}, curves=data['curves'])
        for row in data['layouts']:
            _HEADS[int(row['head'], 16)] = {'fields': {name: (int(at, 16), size) for name, (at, size) in row['fields'].items()},
                                            'fill': row.get('fill', {})}
    return _HEADS


def _walk(play, head):
    """The starts of all groups of a play whose groups have a head of `head` bytes, also of those only its switch table names:
    they lie one after the other up to the table of groups."""
    sizes = heads()
    at, end, starts = 4 * u16(play, 0x72), 4 * u16(play, 0x7A), []
    while at + head <= end:
        starts.append(at)
        at += head + sizes['region'] * play[at + sizes['regions']] + sizes['stop'] * play[at + sizes['stops']]
    if at != end:
        raise ValueError('The groups of a sound do not have the layout of their bank')
    return starts


def _switch_rows(play):
    """The starts of the rows of the switch table of a play."""
    at = 4 * u16(play, 0x62)
    while at < len(play):
        yield at
        at += (SWITCH_ROW + 2 * play[at + 4] + 3) & ~3


def layout(data):
    """(bytes of the head of a group) of the plays of a bank: builds of Miles differ in it and no field states it, so the bank
    does. What is left of the first group of a play without its regions and stop entries, as most plays have it. GROUP
    without plays."""
    sizes, found = heads(), Counter()
    for _, raw in event_records(data):
        for at, opcode, size in records(raw):
            if opcode:
                continue
            play = raw[at : at + size]
            first, table = 4 * u16(play, 0x72), 4 * u16(play, 0x7A)
            rows = sorted({first + 4 * u16(play, table + 2 * i) for i in range(play[0x61])} | {table})
            if len(rows) > 1:
                found[rows[1] - first - sizes['region'] * play[first + sizes['regions']] - sizes['stop'] * play[first + sizes['stops']]] += 1
    known = [head for head, _ in found.most_common() if head in sizes]
    return (known[0],) if known else (found.most_common(1)[0][0],) if found else GROUP


_READ = {}


def _once(read, path):
    """read(content) of a bank file, done once as long as the file stays the same: a merge asks for the same banks each time."""
    path = Path(path)
    state = path.stat()
    key = read, str(path.resolve()).casefold()
    now = state.st_size, state.st_mtime_ns
    if _READ.get(key, (None,))[0] != now:
        with path.open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
            _READ[key] = now, read(data)
    return _READ[key][1]


def layout_of(path):
    """layout() of a bank file."""
    return _once(layout, path)


def game_layout(ship):
    """layout() the game of this folder reads: that of its own banks (the ones RUT did not make). GROUP when it has none."""
    own = []
    for path in Path(ship).glob('*.mbnk'):
        with path.open('rb') as stream:
            head = stream.read(8)
        if head == b'KNBC\x28\0\0\0' and not is_authored(path):
            own.append((path.stat().st_size, path.name.casefold(), path))
    return layout_of(max(own)[2]) if own else GROUP  # the biggest one: it has the most plays to read the layout from


def misfit(path, group):
    """Whether the bank file at path, made by RUT, has its plays in another layout than `group`, that of its game. A bank is
    written as GROUP or as its game has it, so it is asked only where those 2 differ."""
    return group[0] != GROUP[0] and layout_of(path)[0] != group[0]


def fitted_play(play, have, want, lost=None):
    """A play whose groups have the layout `have`, written with the layout `want` (see layout()). What `want` cannot hold is
    counted by the name of its field in `lost` and left out; without `lost` it is an error."""
    if have[:1] == want[:1]:
        return bytes(play)
    table = heads()
    for head in (have[0], want[0]):
        if head not in table:
            raise ValueError(f'No layout is known for sounds whose groups have a head of {head:#x} bytes: add it to {GROUPS.name}')
    old, new, step = table[have[0]], table[want[0]], want[0] - have[0]

    def give_up(name):
        if lost is None:
            raise ValueError(f'A group of sounds sets {name}, which the sound library of the game to write for does not have')
        lost[name] += 1

    def head(group):
        values = {name: int.from_bytes(group[at : at + size], 'little') for name, (at, size) in old['fields'].items()}
        out = bytearray(group[: table['common']]).ljust(want[0], b'\0')
        for at, size in old['fields'].values():
            out[at : at + size] = bytes(size) if at + size <= table['common'] else out[at : at + size]
        for name, value in values.items():
            if name not in new['fields'] and value not in (0, old['fill'].get(name, 0)):
                give_up(name)
        for name, (at, size) in new['fields'].items():
            value = values.get(name, new['fill'].get(name, 0))
            if value >> 8 * size:
                give_up(name)
                value &= (1 << 8 * size) - 1
            out[at : at + size] = value.to_bytes(size, 'little')
        return out

    first, end = 4 * u16(play, 0x72), 4 * u16(play, 0x7A)
    starts = _walk(play, have[0])

    def moved(at):
        return at + step * sum(start < at for start in starts)

    out = bytearray(play[:first])
    for start, stop in zip(starts, [*starts[1:], end]):
        out += head(play[start : start + have[0]]) + play[start + have[0] : stop]
    out += play[end:]
    rows = [end + 2 * i for i in range(play[0x61])]
    rows += [row + SWITCH_ROW + 2 * i for row in _switch_rows(play) for i in range(play[row + 4])]
    for at in rows:  # what names a group: the table of groups and the rows of the switch table
        struct.pack_into('<H', out, moved(at), (moved(first + 4 * u16(play, at)) - first) // 4)
    for at in (*PLAY_PARTS, 0x62):
        struct.pack_into('<H', out, at, moved(4 * u16(play, at)) // 4)
    struct.pack_into('<H', out, 2, len(out) // 4)
    return bytes(out)


def fitted(raw, have, want, lost=None):
    """The actions of an event with the groups of its plays written in the layout `want` in place of `have`."""
    if have[:1] == want[:1]:
        return bytes(raw)
    return b''.join(fitted_play(raw[at : at + size], have, want, lost) if opcode == 0 else bytes(raw[at : at + size])
                    for at, opcode, size in records(raw))


def refit(directory, data, have, want):
    """(directory, data) of the events of a new bank with their plays in the layout `want` in place of `have`."""
    if have[:1] == want[:1]:
        return bytes(directory), bytes(data)
    new_directory, new_data = bytearray(), bytearray()
    for name, at in struct.iter_unpack('<II', directory):
        size, packed = struct.unpack_from('<HH', data, at)
        if size != packed:
            raise ValueError('The events of a new bank have to be plain')
        raw = fitted(bytes(data[at + 4 : at + 4 + size]), have, want)
        new_directory += struct.pack('<II', name, len(new_data))
        new_data += struct.pack('<HH', len(raw), len(raw)) + raw
    return bytes(new_directory), bytes(new_data)


def moved(directory, data, start, group=None):
    """The events of a new bank (its directory and data) whose state numbers begin at start in place of 0."""
    data = bytearray(data)
    for _, at in struct.iter_unpack('<II', directory):
        size, packed = struct.unpack_from('<HH', data, at)
        if size != packed:
            raise ValueError('The events of a new bank have to be plain')
        for place, number, _ in states(bytes(data[at + 4 : at + 4 + size]), group):
            struct.pack_into('<I', data, at + 4 + place, start + number)
    return bytes(data)

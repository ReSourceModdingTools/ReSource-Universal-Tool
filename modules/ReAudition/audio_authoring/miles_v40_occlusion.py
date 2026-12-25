"""What a sound needs to be damped behind a wall: the inputs an event declares, and the filter that reads them.

The game gives an event only the values the event's controller list (op 11) names: r5apex 0x1409AF97E asks
MilesEventReferencesController once per event and name and sets a bit, and the dispatcher at 0x140954C60 sends
Occlusion only for a set bit. The list holds what the game sets. A value the project computes, such as
Dia_OcclusionFreq, stands there as the inputs of its formula, as in the stock bank.

Titanfall 2 sends 0 or 100 (client.dll 0x18057F075: 1 bit). Season 3 sends the thickness of the wall, 1 to 100
(r5apex 0x140952780), and 1 is a wall of 20 units. A Titanfall 2 curve therefore has to reach its end at 1.
"""

from collections import Counter
from functools import lru_cache
import math
from pathlib import Path
import struct

from miles_records import expand_event, f32, u16, u32

NONE = 0xFFFFFFFF
ROW = 0x2C
SAMPLED, TIME, COMPUTED, RANDOM = 2, 5, 7, 9
CONSTANT, INPUT = 0, 1  # tokens of a formula, anything else is an operator
# Operator -> (values it takes, what it gives): mileswin64 0x50540 and its table of functions at 0xF7B20.
OPERATORS = {
    0: (1, lambda a: -a),
    1: (2, lambda a, b: a / b if b else math.copysign(math.inf, a) if a else 0.0),
    2: (2, lambda a, b: a * b),
    3: (2, lambda a, b: a - b),
    4: (2, lambda a, b: a + b),
    6: (1, abs),
    7: (3, lambda a, low, high: min(max(a, low), high)),
    8: (1, math.exp),
    9: (3, lambda a, yes, no: yes if a >= 0 else no),
    10: (1, lambda a: math.log(a) if a > 0 else 0.0),
    11: (2, max),
    12: (2, min),
    13: (2, lambda a, b: a**b),
    14: (1, lambda a: (a > 0) - (a < 0)),
    15: (1, lambda a: math.sqrt(a) if a > 0 else 0.0),
}
OCCLUSION = {'occlusion', 'slowocclusion'}  # what the game writes the thickness to
THINNEST, FULL = 1.0, 100.0
FARTHEST = 1e30  # a distance declares no limit (the largest float)


def controller_inputs(project):
    """Controller name in lower case -> the names an event that uses it has to declare."""
    table, strings, expressions, formulas, count = (u32(project, at) for at in (0x10, 0x18, 0x20, 0x90, 0xE4))

    def name(ref):
        return bytes(project[strings + ref : project.index(0, strings + ref)]).decode('ascii')

    names, needs = [], {}
    for i in range(count):
        names.append(name(u32(project, table + ROW * i)))
    for i, own in enumerate(names):
        row = table + ROW * i
        ref, kind = u32(project, row + 0x20), project[row + 0x27]
        if kind == COMPUTED:
            at = formulas + 4 * ref
            tokens = project[at]
            values = at + 4 + (tokens + 3 & ~3)
            needs[own] = [names[u32(project, values + 4 * j)] for j in range(tokens) if project[at + 4 + j] == INPUT]
        elif kind == SAMPLED:
            source = u32(project, expressions + ref + 4)
            needs[own] = [own if source == NONE else name(source)]
        else:
            # Miles makes time and random values itself.
            needs[own] = [] if kind in (TIME, RANDOM) else [own]

    def roots(own, seen=()):
        if needs[own] == [own]:
            return {own}
        if own in seen:
            raise ValueError(f'Controller {own} reads itself')
        return set().union(*(roots(n, (*seen, own)) for n in needs[own]))

    return {own.casefold(): roots(own) for own in names}


def occlusion_axes(project):
    """Controller name in lower case -> how a curve for 0 or 100 has to change to work with 1 to 100.

    ('scale', n): the end moves n times closer. ('step', at, end): what is behind end moves to at. A controller that
    keeps no difference between a thin and a thick wall, or has none, is not listed.
    """
    table, strings, expressions, formulas, count = (u32(project, at) for at in (0x10, 0x18, 0x20, 0x90, 0xE4))
    rows = [table + ROW * i for i in range(count)]
    names = [
        bytes(project[strings + u32(project, row) : project.index(0, strings + u32(project, row))]).decode().casefold()
        for row in rows
    ]

    def value(i, wall, other):
        """The controller with this much wall in the way. other(row) gives every other input."""
        row = rows[i]
        ref, kind = u32(project, row + 0x20), project[row + 0x27]
        if kind == SAMPLED:
            at = expressions + ref
            source, knots = u32(project, at + 4), project[at]
            if source == NONE:
                return other(row)
            source = bytes(project[strings + source : project.index(0, strings + source)]).decode().casefold()
            x = value(names.index(source), wall, other)
            if not knots:
                return x
            starts = struct.unpack_from(f'<{knots}f', project, at + 8)
            j = max((j for j in range(knots) if starts[j] <= x), default=0)
            low, high = struct.unpack_from('<2f', project, at + 8 + 4 * knots + 20 * j)
            end = starts[j + 1] if j + 1 < knots else starts[j]
            return low + (high - low) * min(1.0, max(0.0, x - starts[j]) / (end - starts[j])) if end > starts[j] else low
        if kind != COMPUTED:
            return wall if names[i] in OCCLUSION else other(row)
        at, stack = formulas + 4 * ref, []
        tokens = project[at]
        words = at + 4 + (tokens + 3 & ~3)
        for j in range(tokens):
            token, word = project[at + 4 + j], words + 4 * j
            if token == CONSTANT:
                stack.append(f32(project, word))
            elif token == INPUT:
                stack.append(value(u32(project, word), wall, other))
            else:
                takes, give = OPERATORS[u32(project, word)]
                stack[-takes:] = [give(*stack[-takes:])]
        return stack.pop()

    def lowest(row):
        return 0.0

    def one(row):
        return 1.0

    def largest(row):
        return f32(project, row + 8)

    axes, needs = {}, controller_inputs(project)
    for i, name in enumerate(names):
        if not {n.casefold() for n in needs[name]} & OCCLUSION:
            continue
        none, thin, thick = (value(i, wall, lowest) for wall in (0.0, THINNEST, FULL))
        if none == thin == thick:
            # The wall is a factor of another input, such as the distance.
            none, thin, thick = (value(i, wall, one) for wall in (0.0, THINNEST, FULL))
            if none == 0 < thin < thick:
                axes[name] = ('scale', thick / thin)
        elif none < thin < thick:
            others = value(i, 0.0, largest) - none
            if not others:
                axes[name] = ('scale', (thick - none) / (thin - none))
            elif others < thin - none or others > FARTHEST:
                axes[name] = ('step', thin, thick)
            # Else, such as an angle of up to 180 on the same axis, the value does not tell a thin wall from an angle.
    return axes


def partial_occlusion(raw, axis):
    """The curve of a sound that was made for 0 or 100, for a game that sends 1 to 100."""
    knots = raw[0]
    if not knots or axis is None:
        return bytes(raw)
    starts = list(struct.unpack_from(f'<{knots}f', raw, 8))
    rows = [bytes(raw[8 + 4 * knots + 20 * i :][:20]) for i in range(knots)]
    if axis[0] == 'scale':
        starts = [x / axis[1] for x in starts]
    else:
        _, at, end = axis

        def cut(x):
            """(the curve before x, the curve from x on), with the piece at x in both."""
            i = max((j for j in range(knots) if starts[j] <= x), default=0)
            low, high = struct.unpack_from('<2f', rows[i])
            stop = starts[i + 1] if i + 1 < knots else starts[i]
            middle = low + (high - low) * min(1.0, (x - starts[i]) / (stop - starts[i])) if stop > starts[i] else high
            left = [*zip(starts[:i], rows[:i]), (starts[i], struct.pack('<2f', low, middle) + rows[i][8:])]
            right = [(x, struct.pack('<2f', middle, high) + rows[i][8:]), *zip(starts[i + 1 :], rows[i + 1 :])]
            return left, right

        before, behind = cut(at)[0], cut(end)[1]
        pieces = [p for p in before if p[0] < at] + [(x - end + at, row) for x, row in behind]
        starts, rows = [p[0] for p in pieces], [p[1] for p in pieces]
        knots = len(rows)
    return bytes([knots]) + bytes(raw[1:8]) + struct.pack(f'<{knots}f', *starts) + b''.join(rows)


def stock_plays(bank):
    """(event name, Play record) of every Play in a v40 bank."""
    strings = u32(bank, 0x80)
    for i in range(u32(bank, 0xB0)):
        row = u32(bank, 0x68) + 8 * i
        at = strings + u32(bank, row)
        label = bank[at : bank.index(b'\0', at)].decode()
        at = u32(bank, 0x70) + u32(bank, row + 4)
        size, packed = struct.unpack_from('<HH', bank, at)
        raw = bank[at + 4 : at + 4 + packed]
        if packed != size:
            raw = expand_event(raw, size)
        at = 0
        while at + 4 <= len(raw):
            length = 4 * u16(raw, at + 2)
            if length < 4 or at + length > len(raw):
                break
            if not raw[at] & 15 and length >= 128:
                yield label, raw[at : at + length]
            at += length


def text(bank, at):
    # A mapped file has find() but no index().
    end = bank.find(b'\0', at)
    if end < 0:
        raise ValueError('A name in the bank has no end')
    return bank[at:end].decode()


def expression(bank, ref):
    """(controller name or None, the bytes of the expression)."""
    start = u32(bank, 0x88) + ref
    raw = bank[start : start + 8 + (24 * bank[start] or 8)]
    name = u32(raw, 4)
    if name == NONE:
        return None, raw
    return text(bank, u32(bank, 0x80) + name), raw


def pack_expression(value, intern, expressions, append):
    raw = bytearray(value[1])
    struct.pack_into('<I', raw, 4, NONE if value[0] is None else intern(value[0]))
    return append(expressions, raw, 4)


def filter_chain(bank, ref):
    """[(filter name, flags, ((property, expression, literal), ...))]; expression: None or (controller, its bytes)."""
    strings, at = u32(bank, 0x80), u32(bank, 0x90) + ref
    chain = []

    while ref != NONE:
        label, count, last, flags = struct.unpack_from('<IHBB', bank, at)
        properties = tuple(
            (index, None if value == NONE else expression(bank, value), literal if value == NONE else 0)
            for index, value, literal in struct.iter_unpack('<3I', bank[at + 8 : at + 8 + 12 * count])
        )
        label = text(bank, strings + label)
        chain.append((label, flags, properties))
        at += 8 + 12 * count
        if last:
            break
    return chain


def pack_filter_chain(chain, intern, expressions, chains, append):
    """Write a chain of filter_chain(); returns its reference for a Play's +0x30."""
    data = bytearray()
    for i, (label, flags, properties) in enumerate(chain):
        data += struct.pack('<IHBB', intern(label), len(properties), i == len(chain) - 1, flags)
        for index, value, literal in properties:
            ref = pack_expression(value, intern, expressions, append) if value else NONE
            data += struct.pack('<3I', index, ref, literal)
    return append(chains, data, 4) if data else NONE


def filters_to_json(chain):
    """The `filters` list of a project's Play."""
    return [
        dict(
            name=label,
            flags=flags,
            properties=[
                dict(index=index, controller=value[0], curve=value[1].hex()) if value else dict(index=index, value=word)
                for index, value, word in properties
            ],
        )
        for label, flags, properties in chain
    ]


def curve_from_json(item, label):
    raw = bytes.fromhex(item['curve'])
    if len(raw) < 16 or len(raw) != 8 + (24 * raw[0] or 8):
        raise ValueError(f'The curve of {label} is damaged')
    return item['controller'], raw


def filters_from_json(rows):
    chain = []
    for row in rows:
        properties = []
        for item in row['properties']:
            value = None
            if 'curve' in item:
                value = curve_from_json(item, f"filter {row['name']}")
            properties.append((item['index'], value, item.get('value', 0)))
        chain.append((row['name'], row['flags'], tuple(properties)))
    return tuple(chain)


def chain_controllers(chain):
    return {value[0] for _, _, properties in chain for _, value, _ in properties if value and value[0]}


def shifted_gain(value, base):
    """A gain curve, or a range, moved by base dB. base None: moved so that its highest point is 0 dB."""
    name, raw = value[0], bytearray(value[1])
    knots = raw[0]
    places = [8 + 4 * knots + 20 * k + 4 * end for k in range(knots) for end in (0, 1)] or [8, 12]
    levels = [struct.unpack_from('<f', raw, at)[0] for at in places]
    move = -max(levels) if base is None else base
    for at, level in zip(places, levels):
        struct.pack_into('<f', raw, at, level + move)
    return name, bytes(raw)


@lru_cache(maxsize=4)
def _stock_occlusion(files):
    bank, project = (Path(path).read_bytes() for path, *_ in files)
    inputs = controller_inputs(project)
    votes, gains, known = {None: Counter()}, {}, {}

    def reads(names):
        return set().union(*(inputs.get(name.casefold(), ()) for name in names))

    for _, play in stock_plays(bank):
        at, ref = 4 * u16(play, 0x6E), u32(play, 0x30)
        if at + 16 > len(play) or u16(play, at + 2) & 0x4000:
            continue
        bus, gain = u32(play, at + 4), None
        if u16(play, at + 2) & 0x8000:
            gain = expression(bank, u32(play, at + 8))
            gain = shifted_gain(gain, None) if gain[0] and 'Occlusion' in reads([gain[0]]) else None
        gains.setdefault(bus, Counter())[gain] += 1
        if ref == NONE:
            continue
        if ref not in known:
            chain = tuple(row for row in filter_chain(bank, ref) if 'Occlusion' in reads(chain_controllers([row])))
            known[ref] = chain, reads(chain_controllers(chain))
        chain, needs = known[ref]
        if chain:
            votes.setdefault(bus, Counter())[chain] += 1
            votes[None][chain] += needs == {'Occlusion'}
    filters = {bus: count.most_common(1)[0][0] for bus, count in votes.items() if +count}
    volume = {}
    for bus, count in gains.items():
        total, plain = sum(count.values()), count.pop(None, 0)
        if 2 * plain < total:
            volume[bus] = count.most_common(1)[0][0]
    return filters, volume


def stock_occlusion(ship, project_path, bus):
    """(filters, gain curve or None) that make a positional sound on this bus act like the game's own behind a wall.

    Filters: the most common occlusion filters of the stock bank on the bus. A bus without any takes the most common
    ones that read nothing but Occlusion. Gain: only where most stock sounds of the bus lose volume.
    """
    stats = [(path, path.stat()) for path in (Path(ship) / 'general.mbnk', Path(project_path))]
    filters, volume = _stock_occlusion(tuple((path, info.st_mtime_ns, info.st_size) for path, info in stats))
    return filters.get(bus) or filters.get(None, ()), volume.get(bus)

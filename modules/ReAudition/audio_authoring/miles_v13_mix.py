"""The place of a Titanfall 2 bus in the mix of Season 3, measured from the events both games have.

Season 3 kept thousands of Titanfall 2 events under the same name. Their Plays show which bus of Season 3 took over a bus
of Titanfall 2 and which voice class its sounds got. A bus without such an event goes where the buses around it went.
The class also decides which voice ends when a class is full: most rank by age, so a loop in the class of the shots ends
after a second (mileswin64 0x266b0, 0x27880). So a sound has the class of its own event in Season 3. One that only
Titanfall 2 has gets the class of the sounds of its bus that fade out when they are stopped, or of those that do not.
What the volumes along the way to the output differ by is given back to the route, so a sound keeps the volume it has
next to the other sounds of its game.
"""

from collections import Counter, defaultdict
from functools import lru_cache
from pathlib import Path
import struct

from miles_records import f32, u16, u32

NONE = 0xFFFFFFFF
REVERBS = {'Reverb', 'Convolution'}  # the processors of Miles that put out another sound than they take in
SILENCE = -96.0  # dB, the lowest gain of Miles
VOICE_SWITCH = 0x400  # bit of a Play's 0x7C: 0x4C is an expression that picks a voice class from a table (0x42262)


def voice_class(play, bank):
    """What a v40 Play has as its voice class: a number, or (choices, (controller, expression bytes))."""
    from miles_v40_occlusion import expression

    word = u32(play, 0x4C)
    if not u32(play, 0x7C) & VOICE_SWITCH:
        return word
    table = 4 * u16(play, 0x78)
    return bytes(play[table : table + play[0x35]]), expression(bank, word)


def write_voice_class(play, value, expr):
    """Give a Play a voice_class() of another bank. expr((controller, expression bytes)) -> its reference."""
    flags = u32(play, 0x7C) & ~VOICE_SWITCH
    play[0x35] = 0
    if isinstance(value, tuple):
        choices, curve = value
        flags |= VOICE_SWITCH
        play[0x35] = len(choices)
        struct.pack_into('<H', play, 0x78, len(play) // 4)
        play += choices + bytes(-len(choices) % 4)
        struct.pack_into('<H', play, 2, len(play) // 4)
        struct.pack_into('<H', play, 0x62, len(play) // 4)
        value = expr(curve)
    struct.pack_into('<I', play, 0x4C, value)
    struct.pack_into('<I', play, 0x7C, flags)


def route_layout(kind, flags, pairs):
    """(kind, flags) of a v13 route in v40. Its kind 0 became kind 2, and that without a channel table has bit 0x2000."""
    kind = kind or 2
    return kind, flags | (0x2000 if kind == 2 and not pairs else 0)


def routes_of(play):
    """(kind, flags, bus) of every route of a v40 Play."""
    at = 4 * u16(play, 0x6E)
    for _ in range((play[6] & 15) + 1):
        kind, _, flags, bus = struct.unpack_from('<BBHI', play, at)
        yield kind, flags, bus
        at += 16 + 8 * (flags & 0xFFF)


def _processors(project, chain):
    """The names of the effects of a v40 bus. chain: its +0x30."""
    if chain == NONE:
        return
    at, last = u32(project, 0x48) + chain, False
    while not last:
        ref, count, last, _ = struct.unpack_from('<IHBB', project, at)
        if ref != NONE:
            text = u32(project, 0x18) + ref
            yield project[text : project.index(b'\0', text)].decode()
        at += 8 + 12 * count


def _target_buses(project):
    base, count = u32(project, 0x28), u32(project, 0xE8)
    for i in range(count):
        at = base + 0x80 * i
        yield dict(index=i, parent=u16(project, at + 0x38), route_gain_db=f32(project, at + 0x48),
                   submix_gain_db=f32(project, at + 0x68), effects=[dict(processor=name) for name in _processors(project, u32(project, at + 0x30))],
                   additional_outputs=[dict(bus=u16(project, at + 0x3A + 2 * j), gain_db=f32(project, at + 0x4C + 4 * j))
                                       for j in range(7) if u16(project, at + 0x3A + 2 * j) != 0xFFFF])


class _Levels:
    """What a project does to the volume from a bus to the output."""

    def __init__(self, buses):
        self.rows = {b['index']: b for b in buses}
        self.up = {b['index']: b['parent'] for b in buses if b['parent'] != b['index'] and b['parent'] in self.rows}

    def level(self, bus, seen=()):
        if bus is None or bus in seen:
            return 0.0
        row, seen = self.rows[bus], (*seen, bus)
        gain = row['route_gain_db'] + row['submix_gain_db']
        if gain > SILENCE:
            return gain + self.level(self.up.get(bus), seen)
        # A bus that is shut on its way up is heard through its other outputs. Without one the game opens it.
        others = [out['gain_db'] + self.level(out['bus'], seen) for out in row['additional_outputs'] if out['bus'] in self.rows]
        return max(others) if others else self.level(self.up.get(bus), seen)

    def reverb(self, bus):
        """Is a reverb on the way from this bus to the output?"""
        seen = set()
        while bus is not None and bus not in seen:
            if any(effect['processor'] in REVERBS for effect in self.rows[bus]['effects']):
                return True
            seen.add(bus)
            bus = self.up.get(bus)
        return False


def fades_out(play):
    """Does a v13 Play (a row of LegacyBank) fade out when it is stopped?"""
    return '0x70' in play['expressions'] or f32(bytes.fromhex(play['prefix']), 0x70) > 0


class BusMap:
    """The buses of a v13 project in the project of the target."""

    def __init__(self, legacy, target, pairs, events=None):
        """legacy, target: the buses of both projects.

        pairs: (v13 bus names, v40 buses or none, voice class, does the v13 Play fade out) of the same sound.
        events: event of both games -> the voice classes of its Plays in the target.
        """
        self.events = events or {}
        self.names = {b['name']: b['index'] for b in legacy if b['name'] is not None}
        self.source, self.target = _Levels(legacy), _Levels(target)
        self.up, self.up_target = self.source.up, self.target.up
        self.down = defaultdict(list)
        for child, parent in self.up.items():
            self.down[parent].append(child)
        self.votes, self.voices = defaultdict(Counter), defaultdict(Counter)
        for names, buses, voice, fades in pairs:
            for name, bus in zip(names, buses):
                if name in self.names and bus in self.target.rows:
                    self.votes[self.names[name]][bus] += 1
            if names[0] in self.names:
                self.voices[self.names[names[0]], fades][voice] += 1
        self.places = {}

    def _below(self, bus):
        """The target of a bus by its own events, or else the bus that most of the buses below it lead to."""
        if bus not in self.places:
            self.places[bus] = None
            votes = self.votes.get(bus)
            if not votes:
                votes = Counter()
                for child in self.down[bus]:
                    found = self._below(child)
                    if found in self.up_target:
                        votes[self.up_target[found]] += 1
            self.places[bus] = votes.most_common(1)[0][0] if votes else None
        return self.places[bus]

    def _voices_below(self, bus, fades):
        votes = Counter(self.voices.get((bus, fades)) or self.voices.get((bus, not fades)))
        if not votes:
            for child in self.down[bus]:
                votes.update(self._voices_below(child, fades))
        return votes

    def _climb(self, name, ask):
        bus, seen = self.names.get(name), set()
        while bus is not None and bus not in seen:
            seen.add(bus)
            if (found := ask(bus)) not in (None, Counter()):
                return found
            bus = self.up.get(bus)
        return None

    def place(self, name):
        """The bus of the target for a v13 bus, or None when nothing shows it."""
        return self._climb(name, self._below)

    def voice(self, name, fades, event=None, play=0, plays=1):
        """The voice class of a sound on a v13 bus, or None when nothing shows it.

        fades: fades_out() of it. event, play, plays: its event, which Play of the event it is, and of how many.
        """
        if own := self.events.get((event or '').casefold()):
            return own[play] if len(own) == plays else Counter(own).most_common(1)[0][0]
        votes = self._climb(name, lambda bus: self._voices_below(bus, fades))
        return votes.most_common(1)[0][0] if votes else None

    def lift(self, name, target):
        """The dB that a sound of a v13 bus misses on a bus of the target.

        0 for the send to a reverb: how loud that comes out is not in the gains of its bus.
        """
        bus = self.names[name]
        if self.source.reverb(bus) or self.target.reverb(target):
            return 0.0
        return self.source.level(bus) - self.target.level(target)


def _same_plays(source, bank):
    """(pairs, events) of a BusMap: what the events of a LegacyBank became in a v40 bank."""
    from bank_states import event_records
    from miles_v40_occlusion import text

    strings = u32(bank, 0x80)
    pairs, events = [], {}
    for ref, raw in event_records(bank):
        name = text(bank, strings + ref)
        if name.casefold() not in source.events:
            continue
        try:
            before = [a for a in source.event(name)['actions'] if 'routes' in a]
        except ValueError:  # an event the reader of v13 does not know shows nothing
            continue
        after, at = [], 0
        while at + 4 <= len(raw):
            size = 4 * u16(raw, at + 2)
            if size < 4:
                break
            if not raw[at] & 15:
                after.append(raw[at : at + size])
            at += size
        if not after:
            continue
        voices = events[name.casefold()] = [voice_class(play, bank) for play in after]
        same = len(before) == len(after)
        # A Play of an event with other layers has no counterpart of its own, but the class that all of them have is its.
        if same or len(set(voices)) == 1:
            for i, old in enumerate(before):
                buses = [bus for _, _, bus in routes_of(after[i])] if same else []
                pairs.append(([r['bus'] for r in old['routes']], buses, voices[i if same else 0], fades_out(old)))
    return pairs, events


@lru_cache(maxsize=2)
def _measured(bank, bank_time, stock, stock_time, legacy_project, project, project_time):
    import miles_v13_import
    from kept_sounds import digest, kept
    from reaudition_tf2 import project_hierarchy

    data = Path(stock).read_bytes()
    roots = (__file__, '_same_plays'), (miles_v13_import.__file__, 'LegacyBank')
    plays = kept('sound-mix', roots, [digest(Path(bank).read_bytes()), digest(data)],
                 lambda: _same_plays(miles_v13_import.LegacyBank(bank), data))
    return BusMap(
        project_hierarchy(legacy_project)['buses'],
        list(_target_buses(Path(project).read_bytes())),
        *plays,
    )


def bus_map(bank, stock, project):
    """The BusMap of a v13 bank for the stock bank and the project of the target, or None without the v13 project."""
    from reaudition_tf2 import version

    bank, stock, project = (Path(p).resolve() for p in (bank, stock, project))
    projects = [p for p in sorted(bank.parent.glob('*.mprj')) if version(p) == 13]
    if not projects:
        return None
    return _measured(bank, bank.stat().st_mtime_ns, stock, stock.stat().st_mtime_ns, projects[0], project,
                     project.stat().st_mtime_ns)

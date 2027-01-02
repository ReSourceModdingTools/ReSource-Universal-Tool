"""Whether an event of Titanfall 2 and an event of Season 3 are the same sound.

Both are read as what a listener gets: every recording that plays, also through other events, with its volume, pitch,
delay, fades, repeats, distance, damping and reverb, and every sound that is stopped. Names prove nothing. A
difference smaller than a listener notices does not count. Anything else does, and so does a value without a known
meaning, because a copy of the original sound is always right.
"""

from array import array
import json
import math
from pathlib import Path
import struct
from rut_scratch import TemporaryDirectory
from threading import Lock
import wave

from miles_records import f32, u16, u32
from miles_v13_import import LegacyBank, LegacyPlay, compile_play
from miles_v40_occlusion import NONE, expression, filter_chain, occlusion_axes

# What a listener does not notice: volume (dB), pitch (semitones), time (ms), and the part of a frequency or distance.
VOLUME, PITCH, TIME, PART = 1.0, 0.1, 10.0, 0.1
LINEAR, STEP = 0, 2
# Values that are off: a filter above the hearing range, a send nobody hears.
HEARING, SILENT = 20000.0, -60.0
# 2 encodings of the same recording correlate above this, 2 recordings far below it.
ALIKE = 0.9


def _range(low, high=None):
    return ('range', None, (low, low if high is None else high))


def _curve(value):
    """('range', None, (low, high)) or ('curve', input, ((start, (from, to, shape words), type), ...))."""
    if value is None:
        return None
    name, raw = value
    knots = raw[0]
    if not knots:
        return ('range', name, struct.unpack_from('<2f', raw, 8))
    starts = struct.unpack_from(f'<{knots}f', raw, 8)
    rows = [struct.unpack_from('<4fBB', raw, 8 + 4 * knots + 20 * i) for i in range(knots)]
    if all(row[0] == rows[0][0] == row[1] for row in rows):
        return _range(rows[0][0])
    return ('curve', name and name.casefold(), tuple((x, row[:4], row[4]) for x, row in zip(starts, rows)))


def _close(a, b, limit):
    return a == b or abs(a - b) <= (limit if limit != PART else PART * max(abs(a), abs(b)))


def _at(curve, x, after):
    """The value just before or just after x of a curve made of straight pieces and steps."""
    rows = curve[2]
    here = 0
    for i, (start, _, _) in enumerate(rows):
        if start < x or (after and start == x):
            here = i
    start, (low, high, _, _), kind = rows[here]
    end = rows[here + 1][0] if here + 1 < len(rows) else start
    if kind == STEP or end <= start or x <= start:
        return low
    return low + (high - low) * min(1.0, (x - start) / (end - start))


def _same_curve(a, b, limit, clamp=lambda v: v):
    a, b = a or _range(0.0), b or _range(0.0)
    if a[1] != b[1] and 'curve' in (a[0], b[0]):
        return False
    if a[0] == b[0] == 'range':
        return all(_close(clamp(x), clamp(y), limit) for x, y in zip(a[2], b[2]))
    if a[0] != b[0]:
        return False
    if len(a[2]) == len(b[2]) and all(
        x[2] == y[2] and _close(x[0], y[0], PART) and all(_close(u, v, 0.01) for u, v in zip(x[1][2:], y[1][2:]))
        and all(_close(clamp(u), clamp(v), limit) for u, v in zip(x[1][:2], y[1][:2]))
        for x, y in zip(a[2], b[2])
    ):
        return True
    if any(row[2] not in (LINEAR, STEP) for curve in (a, b) for row in curve[2]):
        return False
    places = sorted({row[0] for curve in (a, b) for row in curve[2]})
    places += [(x + y) / 2 for x, y in zip(places, places[1:])]
    # Two edges at almost the same place are 1 edge: only compare where neither curve has a knot close by.
    return all(
        _close(clamp(_at(a, x, after)), clamp(_at(b, x, after)), limit)
        for x in places for after in (False, True)
        if not any(x != row[0] and _close(x, row[0], PART / 10) for curve in (a, b) for row in curve[2])
    )


def _wide(value, spread):
    """A base value with an additional random part in both directions."""
    if value[0] == 'range' and spread:
        return _range(value[2][0] - spread, value[2][1] + spread)
    return value


def _sum(a, b):
    if a[0] == b[0] == 'range':
        return _range(a[2][0] + b[2][0], a[2][1] + b[2][1])
    if a == _range(0.0):
        return b
    return a if b == _range(0.0) else ('sum', a, b)


def describe(play, bank, name):
    """What 1 Play record of version 40 does. bank: the data its references point into. name(ref) -> text."""
    flags = u32(play, 0x7C)

    def value(at, bit, record_flags=flags):
        return _curve(expression(bank, u32(play, at))) if record_flags & bit else _range(f32(play, at))

    def optional(at):
        ref = u32(play, at)
        return None if ref == NONE else _curve(expression(bank, ref))

    def tree(at, first):
        mode = play[at]
        if not mode & 7:
            return name(u32(play, at + 4)).casefold()
        # A time in which a source does not repeat moves the child table by 1 word.
        table = at + (16 if mode & 0x80 else 12)
        rows = [first + 4 * u16(play, table + 2 * i) for i in range(u16(play, at + 2))]
        # Bits 3 to 5 only say which pools of an event draw from the same random number.
        return (mode & 0xC7, u32(play, at + 4) if mode & 7 == 5 else 0, tuple((play[row + 1], tree(row, first)) for row in rows))

    group = 4 * u16(play, 0x72) + 4 * u16(play, 4 * u16(play, 0x7A))
    fades = u16(play, group + 0x12)
    gain, pitch, layers = _wide(value(0x3C, 1), f32(play, 8)), _wide(value(0x38, 4), f32(play, 0xC)), []
    for i in range(play[group + 4]):
        at = 4 * u16(play, 0x74) + 4 * play[group + 6] + 0x20 * i
        own = u16(play, at + 4)
        first = 4 * u16(play, 0x76) + 4 * u32(play, at)
        layers.append((
            _sum(gain, value(at + 8, 1, own)),
            _sum(pitch, value(at + 0x10, 2, own) if own & 2 else _range(0.0)),
            tree(first, first) if u32(play, at) != NONE else None,
            # The second gain and the start of a layer, which Titanfall 2 does not have.
            (value(at + 0xC, 8, own), u32(play, at + 0x14)),
        ))
    routes, at = [], 4 * u16(play, 0x6E)
    for _ in range((play[6] & 15) + 1):
        kind, _, bits, _, level, _ = struct.unpack_from('<BBHIII', play, at)
        count = bits & 0xFFF
        routes.append((
            kind, bits & 0x4000,
            _curve(expression(bank, level)) if bits & 0x8000
            else _range(20 * math.log10(max(f32(play, at + 8), 1e-6))),
            tuple((u32(play, at + 16 + 8 * j), f32(play, at + 20 + 8 * j)) for j in range(count)),
        ))
        at += 16 + 8 * count
    return dict(
        groups=play[0x61],
        layers=layers,
        routes=routes,
        repeats=(u32(play, group + 0x40), u32(play, group + 0x44)),
        # The start delay of the action and of its group play one after the other.
        times=[_sum(value(0x50, 32), value(group + 0x3C, 4, fades)), value(group + 0x34, 2, fades), value(group + 0x78, 0x20, play[group + 0x70]), _range(f32(play, group + 0x30)),
               _range(f32(play, 0x2C))],
        parts=[value(0x40, 64), value(0x44, 128), value(0x48, 512), *(_range(f32(play, at)) for at in (0x14, 0x18))],
        priority=_range(20 * math.log10(max(f32(play, 0x10), 1e-6))),
        by_time=optional(0x1C),
        by_distance=[(optional(0x20), VOLUME), (optional(0x24), PART), (optional(0x28), PART)],
        filters=[(label.casefold(), flag, [(i, _curve(v), w) for i, v, w in rows])
                 for label, flag, rows in filter_chain(bank, u32(play, 0x30))],
        signal=name(u32(play, 0x54)).casefold() if u32(play, 0x54) != NONE else None,
    )


def _frequency(value):
    return min(value, HEARING)


def _same_filters(a, b):
    def heard(rows):
        out = []
        for label, flag, properties in rows:
            values = [_curve_or_word(p) for p in properties]
            # A lowpass that never comes below the hearing range changes nothing.
            if label == 'lowpass' and all(v[0] == 'range' and min(v[2]) >= HEARING for v in values[:1]):
                continue
            out.append((label, flag, [p[0] for p in properties], values))
        return out

    a, b = heard(a), heard(b)
    return len(a) == len(b) and all(
        x[:3] == y[:3] and all(_same_curve(u, v, PART, _frequency) for u, v in zip(x[3], y[3])) for x, y in zip(a, b)
    )


def _curve_or_word(row):
    _, value, word = row
    return value or _range(struct.unpack('<f', struct.pack('<I', word))[0])


def differs(a, b, recording):
    """The first thing a listener notices between 2 described Plays, or None. recording(source name, target name)."""
    if a['groups'] != b['groups'] or a['repeats'] != b['repeats']:
        return 'repeats'
    if len(a['layers']) != len(b['layers']):
        return 'recordings'

    def tree(x, y):
        if isinstance(x, tuple) and isinstance(y, tuple):
            left = list(y[2])
            if x[:2] != y[:2] or len(x[2]) != len(left):
                return False
            for weight, node in x[2]:
                for i, (other, target) in enumerate(left):
                    if weight == other and tree(node, target):
                        del left[i]
                        break
                else:
                    return False
            return True
        return isinstance(x, str) and isinstance(y, str) and recording(x, y) or x is y is None

    def same_value(x, y, limit):
        if 'sum' in (x[0], y[0]):
            return x[0] == y[0] and all(same_value(u, v, limit) for u, v in zip(x[1:], y[1:]))
        return _same_curve(x, y, limit)

    for x, y in zip(a['layers'], b['layers']):
        if not _same_curve(x[3][0], y[3][0], VOLUME):
            return 'volume'
        if x[3][1] != y[3][1]:
            return 'start of a layer'
        if not same_value(x[0], y[0], VOLUME):
            return 'volume'
        if not same_value(x[1], y[1], PITCH):
            return 'pitch'
    for key, limit in (('times', TIME), ('parts', PART)):
        for i, (x, y) in enumerate(zip(a[key], b[key])):
            if not same_value(x, y, limit):
                return f'{key} {i}'
    if not _same_curve(a['priority'], b['priority'], VOLUME):
        return 'priority'
    if not _same_curve(a['by_time'], b['by_time'], VOLUME):
        return 'volume over time'
    for i, ((x, limit), (y, _)) in enumerate(zip(a['by_distance'], b['by_distance'])):
        # Without a filter over distance every frequency passes.
        x, y = (v or _range(HEARING) if i == 1 else v for v in (x, y))
        if not _same_curve(x, y, limit, _frequency if i == 1 else lambda v: v):
            return f'distance {i}'
    if not _same_filters(a['filters'], b['filters']):
        return 'filters'
    if a['signal'] != b['signal']:
        return 'ducking'
    if a['routes'][0][1] != b['routes'][0][1] or not _same_curve(a['routes'][0][2], b['routes'][0][2], VOLUME):
        return 'output'
    if a['routes'][0][3] != b['routes'][0][3]:
        return 'channels'

    def sends(rows):
        return sorted((r for r in rows[1:] if r[2][0] == 'curve' or max(r[2][2]) > SILENT), key=repr)

    x, y = sends(a['routes']), sends(b['routes'])
    if len(x) != len(y) or not all(_same_curve(u[2], v[2], VOLUME) for u, v in zip(x, y)):
        return 'reverb'
    for x, y in zip(a['layers'], b['layers']):
        if not tree(x[2], y[2]):
            return 'recordings'
    return None


def event_key(name):
    """The spelling the engine looks an event up by."""
    return name.strip().replace('.', '_').casefold()


def _quiet(samples):
    return not samples or math.sumprod(samples, samples) / len(samples) <= (32768 * 10 ** (SILENT / 20)) ** 2


def same_audio(a, b):
    """Whether 2 decoded recordings, each (channels, rate, 16-bit samples), sound the same."""
    channels, rate, first = a[0], a[1], array('h', a[2])
    other, second = b[1], array('h', b[2])
    if _quiet(first) and _quiet(second):
        return True
    if channels != b[0]:
        return False
    xx = yy = xy = 0
    for channel in range(channels):
        x, y = first[channel::channels], second[channel::channels]
        if rate != other:
            step, last = other / rate, len(y) - 1
            count = min(len(x), math.ceil(last * rate / other))
            while count and int((count - 1) * step) >= last:
                count -= 1
            if abs(len(x) - count) * 1000 > TIME * rate and not _quiet(x[count:]):
                return False
            y = array('d', ((v := y[i := int(p)]) + (y[i + 1] - v) * (p - i) for p in map(step.__mul__, range(count))))
        size = min(len(x), len(y))
        if abs(len(x) - len(y)) * 1000 > TIME * rate and not (_quiet(x[size:]) and _quiet(y[size:])):
            return False
        x, y = x[:size], y[:size]
        xx, yy, xy = xx + math.sumprod(x, x), yy + math.sumprod(y, y), xy + math.sumprod(x, y)
    return bool(xx and yy) and xy >= ALIKE * math.sqrt(xx * yy) and abs(10 * math.log10(yy / xx)) <= VOLUME


def decoded(source, isolated=False):
    """(channels, rate, 16-bit samples) of (encoded bytes, file type, folder of the game's banks)."""
    from reaudition_preview import decode_here, preview_source

    data, suffix, ship = source
    with TemporaryDirectory() as folder:
        path = Path(folder, 'source' + suffix)
        path.write_bytes(data)
        try:
            return (preview_source if isolated else decode_here)(path, Path(ship))[:3]
        except wave.Error as error:
            raise ValueError(str(error)) from error


def alike(a, b, isolated=False):
    """Whether 2 encoded recordings sound the same."""
    return same_audio(decoded(a, isolated), decoded(b, isolated))


class SameSounds:
    """Compares the events of a Titanfall 2 bank with those of the banks a Season 3 install loads.

    banks: in the order they load. The last one that has an event is the one that plays.
    alike: compares 2 encoded recordings; a caller with worker processes gives one that uses them.
    """

    def __init__(self, source, ship, banks, project=None, alike=None):
        from miles_v40_pack import project_buses
        from reaudition_stock_catalog import load_stock_catalog
        from reaudition_stock_import import EventReader

        self.source = source if isinstance(source, LegacyBank) else LegacyBank(source)
        self.ship = Path(ship)
        self.alike = alike or (lambda a, b: globals()['alike'](a, b, isolated=True))
        self.opening = Lock()
        project = Path(project or self.ship / 'audio.mprj')
        self.project = data = project.read_bytes()
        self.axes = occlusion_axes(data)
        self.buses = {index: name for name, rows in project_buses(data)[1].items() for index in rows}
        self.rows, self.unread, self.reasons, self.recordings, self.pairs, self.catalog = {}, {}, {}, {}, {}, None
        self.readers, self.failed = [], False
        for path in banks:
            try:
                catalog = load_stock_catalog(project, path)
                reader = EventReader(catalog, catalog.bank.read_bytes(), catalog.project.read_bytes())
            except (OSError, ValueError) as error:
                self.unread[Path(path).stem] = str(error)
                continue
            self.readers.append(reader)
            self.rows.update((event_key(event), (reader, event)) for event in reader.event_index)

    def basis(self):
        """Everything an answer of why() depends on besides the code, as JSON: the banks, their recordings and the decoders."""
        from kept_sounds import digest, stamp
        from reaudition_legacy_export import open_sources
        from reaudition_preview import bink_codec

        if self.catalog is None:
            self.catalog = open_sources(self.source.path)
        catalogs = [self.catalog[0], *(reader.catalog for reader in self.readers)]
        streams = [path for catalog in catalogs for pair in catalog.patches for path in (pair.base, pair.localized) if path]
        codecs = [bink_codec(Path('source.bcf'), ship) for ship in (self.source.path.parent, self.ship)]
        return [digest(self.source.data), digest(self.project), [[r.catalog.bank.stem, digest(r.data)] for r in self.readers],
                [catalog.language for catalog in catalogs], [stamp(path) for path in (*streams, *codecs)], sorted(self.unread)]

    def owner(self, name):
        """(bank, event) that plays under this name."""
        reader, event = self.rows[event_key(name)]
        return reader.catalog.bank.stem, event

    def _records(self, name):
        reader, event = self.rows[event_key(name)]
        raw, at = reader.raw_event(reader.event_index[event]), 0
        while at < len(raw):
            size = 4 * u16(raw, at + 2)
            yield reader, raw[at] & 15, raw[at : at + size]
            if raw[at] & 16:
                return
            at += size
        raise ValueError('Unterminated Miles event')

    def inputs(self, name):
        """The game values an event asks for."""
        return {
            reader.name(ref)
            for reader, kind, raw in self._records(name)
            if kind == 11
            for ref in struct.unpack_from(f'<{raw[1]}I', raw, 4)
        }

    def _target(self, name, active=()):
        """(plays, controls) of a Season 3 event and all it plays."""
        key, plays, controls = event_key(name), [], []
        if key in active:
            raise ValueError('Nested events contain a cycle')
        for reader, kind, raw in self._records(name):
            if kind == 0:
                plays.append((describe(raw, reader.data, reader.name), reader))
            elif kind == 8:
                child = reader.name(u32(raw, 0xC)).rsplit('/', 1)[-1]
                if event_key(child) in self.rows:
                    more = self._target(child, (*active, key))
                    plays, controls = plays + more[0], controls + more[1]
            elif kind == 2 and not u32(raw, 0xC):
                event = raw[8] & 0x40
                target = reader.name(u32(raw, 4)) if event else self.buses.get(u32(raw, 4), '')
                controls.append((bool(event), event_key(target.rsplit('/', 1)[-1]), max(f32(raw, 0x10), 0.0)))
            elif kind not in (10, 11, 12, 13):
                controls.append((kind, bytes(raw)))
        return plays, controls

    def _source(self, name, active=()):
        key, plays, controls = event_key(name), [], []
        if key in active:
            raise ValueError('Nested events contain a cycle')
        for action in self.source.event(name)['actions']:
            if 'selector' in action:
                plays.append(self._play(action))
            elif 'childEvent' in action:
                more = self._source(action['childEvent'], (*active, key))
                plays, controls = plays + more[0], controls + more[1]
            elif action['action'] in ('stop', 'stop_bus'):
                target = event_key(action['target'].rsplit('/', 1)[-1])
                controls.append((action['action'] == 'stop', target, max(action['fade_ms'], 0.0)))
            elif action['action'] != 'marker' and not self.source.idle(action):
                controls.append((action['action'], action['nativeBytes']))
        return plays, controls

    def _play(self, action):
        """A Titanfall 2 Play as the importer writes it."""
        text, seen, curves, chains = bytearray(), {}, bytearray(), bytearray()

        def intern(name):
            if name not in seen:
                seen[name] = len(text)
                text.extend(name.encode() + b'\0')
            return seen[name]

        for route in action['routes']:
            route['targetBus'] = 0
        action['targetVoiceClass'] = 0
        play, _ = compile_play(LegacyPlay(action), intern, curves, 0, set(), chains, self.axes)
        head = bytearray(0x100)
        strings = len(head) + len(curves) + len(chains)
        struct.pack_into('<3Q', head, 0x80, strings, len(head), len(head) + len(curves))
        return describe(play, bytes(head + curves + chains + text), lambda ref: text[ref : text.index(0, ref)].decode())

    def _encoded(self, name, reader):
        """(encoded bytes, file type, folder of the banks) of a recording."""
        from reaudition_legacy_export import describe_source, open_sources, read_source
        from reaudition_stock_sources import extract_stock_source

        if reader is None:
            with self.opening:
                if self.catalog is None:
                    self.catalog = open_sources(self.source.path)
            catalog, sources = self.catalog
            return read_source(catalog, describe_source(sources, name))[0], '.bcf', self.source.path.parent
        with TemporaryDirectory() as folder:
            path = extract_stock_source(reader.catalog, reader.sources[reader.source(name)], Path(folder) / 'source')
            return path.read_bytes(), path.suffix, self.ship

    def _heard(self, a, b):
        """Whether 2 encoded recordings sound the same. Each pair is decoded once, also over many banks and runs."""
        from kept_sounds import digest, kept, stamp
        from reaudition_preview import bink_codec

        bound = [[digest(data), suffix, (codec := bink_codec(Path('source' + suffix), ship)) and stamp(codec)] for data, suffix, ship in (a, b)]
        with self.opening:
            pair = self.pairs.setdefault(json.dumps(bound), Lock())
        with pair:  # Another event that plays the same pair waits for its answer.
            return kept('same-recording', [(__file__, 'alike')], bound, lambda: bool(self.alike(a, b)))

    def recording(self, name, other, reader):
        key = name, other, reader.catalog.bank
        if key not in self.recordings:
            try:
                a, b = self._encoded(name, None), self._encoded(other, reader)
                self.recordings[key] = a[0] == b[0] or self._heard(a, b)
            except (OSError, ValueError, KeyError, struct.error) as error:
                self.failed |= isinstance(error, OSError)  # A later try can go another way.
                # Not shown to be the same, so the original is brought along.
                self.recordings[key] = False
        return self.recordings[key]

    def why(self, name, active=()):
        """What makes the 2 events of this name different sounds, or None when they are the same."""
        key = event_key(name)
        if key in active:
            return None
        if key not in self.reasons:
            try:
                self.reasons[key] = self._why(name, (*active, key))
            except (ValueError, KeyError, IndexError, struct.error) as error:
                self.reasons[key] = f'not readable: {error}'
        return self.reasons[key]

    def _why(self, name, active):
        plays, controls = self._source(name)
        found, others = self._target(name)
        if len(plays) != len(found):
            return 'number of sounds'
        if len(controls) != len(others):
            return 'stopped sounds'
        for control in controls:
            match = next((
                row for row in others
                if row[:2] == control[:2] and (len(row) == 2 or _close(row[2], control[2], TIME))
            ), None)
            if match is None:
                return 'stopped sounds'
            others.remove(match)
            if control[0] is True and control[1] in self.rows and self.why(control[1], active):
                return 'stopped sounds'
        left = list(found)
        for play in plays:
            reason = None
            for i, (other, reader) in enumerate(left):
                answer = differs(play, other, lambda x, y: self.recording(x, y, reader))
                if answer is None:
                    del left[i]
                    break
                reason = reason or answer
            else:
                return reason
        return None

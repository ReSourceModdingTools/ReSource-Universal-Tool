"""What happened in the running game: the plan of what its recorder writes down, and reading it.

The sources are data: live-events.json beside this file, and the "events" of the live-test.json of every mod that is on.
Each names a function of the game by its first bytes and says where its values are. make_plan looks the functions up in
the program itself, so nothing is kept per build, and a source that does not fit costs only itself. The Live Console
plugin records into a file both programs share, so reading never asks the game: it works after a crash and in a hang.
"""

from __future__ import annotations

from array import array
from collections import Counter
from datetime import datetime
from fnmatch import fnmatchcase
import json
import mmap
from pathlib import Path
import re
import struct
import time

from . import live_fields, live_files
from .live_log import FOLDER, GAMES, SCRIPT_ERROR, Reader

PLAN, RING, REFUSED, MAGIC = 'events-plan.json', 'events.bin', 'events-refused.json', b'RLCEVNT1'
HEAD, COUNT, RECORD = struct.Struct('<8s9Q2d'), struct.Struct('<4QII24x'), struct.Struct('<QIHHddqqII')
CONDITIONS = 'anyBit', 'equal', 'below', 'atLeast'
STEP = re.compile(
    r'\s*(?:(?P<load>\*)|@(?P<table>\w+)|(?P<add>[+-]\s*(?:0x[0-9a-f]+|\d+))'
    r'|\[(?P<index>\w+)(?P<inside>\+(?:0x[0-9a-f]+|\d+))?\s+(?P<more>-?\d+)\]\*(?P<scale>\d+))\s*', re.I)  # fmt: skip
PLUGIN_LINE = re.compile(r'^\[(?P<plugin>[^\]\s]+)\] (?P<event>[a-z]\w*)(?P<values>(?: \w+=(?:"(?:[^"\\]|\\.)*"|\S*))*)\s*$')
PLUGIN_VALUE = re.compile(r'(\w+)=("(?:[^"\\]|\\.)*"|\S*)')


# ---- The plan ----


def whole(value):
    return value if isinstance(value, int) else int(str(value).replace(' ', ''), 0)


class Program:
    """The program file of the game: where the code of a pattern is, as an address in the running game."""

    def __init__(self, path):
        self.data = Path(path).read_bytes()
        header = struct.unpack_from('<I', self.data, 0x3C)[0]
        if self.data[:2] != b'MZ' or self.data[header : header + 4] != b'PE\0\0':
            raise ValueError(f'{path} is no Windows program')
        count, self.time, size = struct.unpack_from('<2xHI8xH', self.data, header + 4)
        self.size = struct.unpack_from('<I', self.data, header + 24 + 56)[0]
        rows = (struct.unpack_from('<8s4I12xI', self.data, header + 24 + size + 40 * i) for i in range(count))
        self.sections = [(raw, raw_size, place, bool(flags & 0x20000000)) for _, _, place, raw_size, raw, flags in rows]

    def find(self, pattern):
        code = b''.join(b'.' if part.startswith('?') else re.escape(bytes([int(part, 16)])) for part in pattern.split())
        found = []
        for raw, size, place, runs in self.sections:
            if runs:
                found += [(hit.start(), hit.start() - raw + place) for hit in re.compile(code, re.S).finditer(self.data, raw, raw + size)]
        return found

    def function(self, pattern):
        found = self.find(pattern)
        if len(found) != 1:
            raise ValueError(f'its pattern is {len(found)} times in the program instead of once')
        return found[0][1]

    def address(self, entry):
        """A place in the data, which an instruction names relative to its own end. Its pattern can be in the program
        several times, as long as all of them name the same place."""
        places = {at + entry['end'] + struct.unpack_from('<i', self.data, raw + entry['offset'])[0] for raw, at in self.find(entry['pattern'])}
        if len(places) != 1:
            raise ValueError(f'the pattern of this place names {len(places)} places in the program instead of 1')
        return places.pop() + whole(entry.get('add', 0))


class Maker:
    """Turns the described values of the sources into plain ones the plugin can read."""

    PLAIN = {'int8', 'uint8', 'int16', 'uint16', 'int32', 'uint32', 'int64', 'uint64', 'float', 'double', 'bool', 'text', 'vector', 'pointer', 'script', 'side'}  # fmt: skip

    def __init__(self, program, known):
        self.program, self.types, self.entries = program, known['types'], known['tables']
        self.tables = {}

    def table(self, name):
        if name not in self.tables:
            if name not in self.entries:
                raise ValueError(f'there is no table {name}')
            entry = self.entries[name]
            try:
                place = self.program.address(entry)
            except ValueError as error:
                raise ValueError(f'the table {name}: {error}') from None
            self.tables[name] = dict(do='table', at=place, apart=entry['apart'], serial=entry['serial'])
        return self.tables[name]

    def steps(self, path):
        out, at = [], 0
        while at < len(path):
            match = STEP.match(path, at)
            if not match:
                raise ValueError(f'this path cannot be read from "{path[at:]}" on')
            at = match.end()
            if match['load']:
                out.append(dict(do='load'))
            elif match['table']:
                out.append(self.table(match['table']))
            elif match['add']:
                out.append(dict(do='add', add=whole(match['add'])))
            else:
                step = {'do': 'index', 'from': match['index'], 'add': int(match['more']), 'scale': int(match['scale'])}
                out.append(step | (dict(inside=whole(match['inside'])) if match['inside'] else {}))
        return out

    def place(self, start, steps, entry):
        """The described place behind a start, which is a register or the place a type is used at."""
        if 'from' in entry:
            start, steps = entry['from'], []
        if not start:
            raise ValueError('it does not say from where')
        return start, [*steps, *self.steps(entry.get('path', ''))]

    def conditions(self, start, steps, entry):
        out = []
        for one in entry.get('when', ()):
            kind = next((name for name in CONDITIONS if name in one), None)
            if not kind:
                raise ValueError('a condition needs one of ' + ', '.join(CONDITIONS))
            begin, way = self.place(start, steps, one)
            out.append({'from': begin, 'steps': way, 'type': one['type'], 'is': kind, 'value': whole(one[kind])})
        return out

    def flat(self, name, entry, start=None, steps=(), when=(), within=()):
        """The plain fields of 1 described value. A type made of several gives name.part for each of them."""
        start, here = self.place(start, list(steps), entry)
        # The conditions of a value are about the place it starts from; those of a type about where it is used.
        when = [*when, *self.conditions(entry.get('from') or start, [] if 'from' in entry else list(steps), entry)]
        kind, names, source = entry['type'], entry.get('names'), entry.get('namesFrom')
        while kind not in self.PLAIN:
            if kind not in self.types or kind in within:
                raise ValueError(f'there is no type {kind}' if kind not in self.types else f'the type {kind} is made of itself')
            about, within = self.types[kind], (*within, kind)
            when = [*when, *self.conditions(start, here, about)]
            here = [*here, *self.steps(about.get('path', ''))]
            names, source = names or about.get('names'), source or about.get('namesFrom')
            if 'fields' in about:
                return [field for part, one in about['fields'].items() for field in self.flat(f'{name}.{part}', one, start, here, when, within)]
            kind = about['as']
        return [{'name': name, 'from': start, 'steps': here, 'type': kind} | (dict(when=when) if when else {}) | (dict(names=names) if names else {}) | (dict(namesFrom=source) if source else {})]

    @staticmethod
    def ways(fields):
        """(name, 1 way to its value). A value can have several ways. One with "repeat": [first, last] stands for a row
        of values: {n} is the number of each, {n+1} the one behind it."""
        for name, ways in fields.items():
            for way in ways if isinstance(ways, list) else [ways]:
                if 'repeat' not in way:
                    yield name, way
                    continue
                first, last = way['repeat']
                text = json.dumps([name, {key: value for key, value in way.items() if key != 'repeat'}])
                for n in range(first, last + 1):
                    yield json.loads(text.replace('{n}', str(n)).replace('{n+1}', str(n + 1)))

    def source(self, name, entry):
        out = dict(name=name, owner=entry['owner'], about=entry.get('about', ''), on=entry.get('on', True))
        out |= {key: entry[key] for key in ('side', 'trace', 'ends') if entry.get(key)}
        try:
            fields = [field for part, way in self.ways(entry.get('fields', {})) for field in self.flat(part, way)]
            when = self.conditions(None, [], entry)
            return out | dict(at=self.program.function(entry['pattern']), fields=fields) | (dict(when=when) if when else {})
        except (LookupError, ValueError, TypeError, AttributeError) as error:
            return out | dict(problem=str(error) if isinstance(error, ValueError) else f'its description is not complete: {error!r}')


def make_plan(game, program, settings):
    """What the recorder of this program is to do. settings: bytes for all events and for 1 text."""
    known = live_fields.load(game)
    program = Program(program)
    maker, problems, places = Maker(program, known['events']), list(known['problems']), {}
    for name, entry in known['events']['globals'].items():
        try:
            places[name] = dict(type=entry['type'], at=program.address(entry))
        except (LookupError, ValueError, TypeError) as error:
            problems.append(f'events: {name} is not known: {error}')
    sources = [maker.source(name, entry) for name, entry in known['events']['sources'].items()]
    return dict(image=dict(time=program.time, size=program.size), globals=places, sources=sources, problems=problems) | settings


def prepare(game, program):
    """Write the plan for a start. Whatever is wrong is told, and the game starts all the same. Gives the problems."""
    import universal_worker

    path = Path(game) / FOLDER / PLAN
    path.unlink(missing_ok=True)  # a plan for another program would be refused anyway
    try:
        values = universal_worker.settings()
        memory = int(float(values['liveEventsMegabytes']) * 1024 * 1024)
        if memory <= 0:
            return []
        plan = make_plan(game, program, dict(ringBytes=memory, textBytes=int(values['liveEventsTextBytes'])))
        path.parent.mkdir(parents=True, exist_ok=True)
        live_files.write(path, json.dumps(plan))
        return plan['problems'] + [f"{one['name']}: {one['problem']}" for one in plan['sources'] if 'problem' in one]
    except (LookupError, TypeError, ValueError, OSError, struct.error) as error:
        return [f'The events of this game are not written down: {error}']


# ---- The ring ----


class Ring:
    """The recorded events of the latest start. Reading it does not touch the game."""

    def __init__(self, game):
        folder = Path(game) / FOLDER
        try:
            self.plan = json.loads((folder / PLAN).read_text(encoding='utf-8'))
            with open(folder / RING, 'rb') as file:
                self.map = mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ)
        except (OSError, ValueError) as error:
            raise ValueError(f'This start of the game has no recorded events: {error}') from None
        head = self._head()
        if head[0] != MAGIC or head[4] != len(self.plan['sources']):
            self.close()
            raise ValueError('This start of the game has no recorded events')
        _, self.pid, self.started, self.capacity, _, self.first_row, self.first, *_ = head
        try:
            refused = json.loads((folder / REFUSED).read_text(encoding='utf-8'))
            self.refused = refused['sources'] if refused['started'] == self.started else {}
        except (OSError, ValueError, KeyError):
            self.refused = {}
        from . import live_facts

        known = live_facts.names(game, self.started)
        for field in (field for one in self.plan['sources'] for field in one.get('fields', ()) if 'namesFrom' in field):
            field['names'] = known.get(field['namesFrom'], {}) | field.get('names', {})

    def close(self):
        self.map.close()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def _head(self):
        return HEAD.unpack_from(self.map, 0)

    @property
    def written(self):
        return self._head()[7]

    def until(self):
        """The time of the last frame, which a game that crashed or hangs has not passed."""
        return self._head()[11]

    def _bytes(self, begin, end):
        """What is at these places of the endless ring."""
        at, size = begin % self.capacity, end - begin
        head = min(size, self.capacity - at)
        data = self.map[self.first + at : self.first + at + head]
        return data + self.map[self.first : self.first + size - head] if size > head else data

    def records(self, begin, end):
        """(place, record, its bytes) from the first whole record at or behind begin."""
        begin = (begin + 7) & ~7
        data = self._bytes(begin, end)
        gone = self.written - self.capacity  # the game went on writing while this was copied
        words, at, last = array('Q', data[: len(data) & ~7]), 0, len(words_of := data) - RECORD.size
        while at <= last:
            place = begin + at
            if words[at >> 3] == place + 1 and place >= gone:
                record = RECORD.unpack_from(words_of, at)
                size = record[1]
                if size >= RECORD.size and not size & 7 and at + size <= len(words_of):
                    yield place, record, words_of[at + RECORD.size : at + size]
                    at += size
                    continue
            at += 8

    def oldest(self):
        return max(0, self.written - self.capacity)

    def place_at(self, moment):
        """A place from which on no event of this time or later is missed."""
        low, high, step = self.oldest(), self.written, 1 << 16
        while high - low > step:
            middle = (low + high) // 2 & ~7
            first = next(self.records(middle, min(middle + step, high)), None)
            if first is None or first[1][4] >= moment:
                high = middle
            else:
                low = middle
        return low

    def events(self, begin=None, end=None, wanted=None):
        """begin, end: times in ms. wanted: numbers of the sources, or None for every one."""
        names = [one['name'] for one in self.plan['sources']]
        place = self.oldest() if begin is None else self.place_at(begin)
        for _, record, data in self.records(place, self.written):
            _, _, row, count, stamp, game_time, tick, frame, thread, _ = record
            if (begin is None or stamp >= begin) and (end is None or stamp <= end) and (wanted is None or row in wanted):
                source = self.plan['sources'][row]
                values = self._values(source['fields'], count, data)
                side = values.pop('side', None) or source.get('side', '')
                yield dict(time=stamp, game=round(game_time, 3), tick=tick, frame=frame, thread=thread, event=names[row], side=side, values=values)

    @staticmethod
    def _values(fields, count, data):
        out, at = {}, 0
        for field in fields[:count]:
            kind, at = data[at], at + 1
            value = None
            if kind == 1:
                value, at = struct.unpack_from('<q', data, at)[0], at + 8
            elif kind == 2:
                value, at = round(struct.unpack_from('<d', data, at)[0], 3), at + 8
            elif kind in (3, 4):
                size = struct.unpack_from('<H', data, at)[0]
                value, at = data[at + 2 : at + 2 + size].decode('utf-8', 'replace') + ('...' if kind == 4 else ''), at + 2 + size
            elif kind == 5:
                value, at = [round(one, 1) for one in struct.unpack_from('<3f', data, at)], at + 12
            elif kind == 6:
                value, at = bool(data[at]), at + 1
            elif kind == 7:
                value, at = hex(struct.unpack_from('<Q', data, at)[0]), at + 8
            elif kind == 8:
                value = 'unreadable'
            if value is not None and value != '':
                out[field['name']] = field.get('names', {}).get(str(value), value)
        return out

    def recorded_since(self):
        """The time of the oldest event that is still there."""
        return next((record[4] for _, record, _ in self.records(self.oldest(), self.written)), None)

    def sources(self):
        """Every source with how often it came and what it costs, in ms per second of the game."""
        head = self._head()
        clocks, seconds = head[9] - head[8], (head[11] - head[10]) / 1000
        out = []
        for i, one in enumerate(self.plan['sources']):
            calls, written, spent, unreadable, on, error = COUNT.unpack_from(self.map, self.first_row + i * COUNT.size)
            about = dict(event=one['name'], about=one['about'], owner=one['owner'], on=bool(on), calls=calls, written=written, unreadable=unreadable,
                         costMsPerSecond=round(spent / clocks * 1000, 3) if clocks > 0 else None)  # fmt: skip
            if 'problem' in one:
                about['problem'] = one['problem']
            elif error:
                about['problem'] = self.refused.get(one['name'], f'the plugin did not take it and left no reason, error {error}')
            else:
                about['fields'] = list(dict.fromkeys(field['name'] for field in one['fields']))
            if seconds > 0:
                about['perSecond'] = round(calls / seconds, 1)
            out.append(about)
        return out


# ---- Events out of the log ----


def unquoted(text):
    if not text.startswith('"'):
        return text
    try:
        return json.loads(text)
    except ValueError:
        return text[1:-1]


def of_line(one):
    """The event a line of the log tells: a script error, or what a plugin reports. None for every other line."""
    head = dict(time=datetime.fromisoformat(one['time']).timestamp() * 1000, side=one['side'])
    if one['kind'] == SCRIPT_ERROR:
        stack = one['stack'][0] if one['stack'] else dict(function='', file='', line=0)
        values = dict(message=one['message'], function=stack['function'], file=stack['file'], line=stack['line'], code=one['code'])
        return head | dict(event='script.error', values={key: value for key, value in values.items() if value})
    if match := PLUGIN_LINE.match(one['text']):
        values = {name: unquoted(value) for name, value in PLUGIN_VALUE.findall(match['values'])}
        return head | dict(event=f"{match['plugin']}.{match['event']}", side='', values=values)
    return None


# ---- Questions ----


class Scripts:
    """Which mod a script file comes from, as the game loads it."""

    def __init__(self, game):
        self.folders, self.known = None, {}
        self.game = Path(game)

    def owner(self, file):
        if file not in self.known:
            if self.folders is None:
                self.folders = [(folder.name, folder / 'scripts/vscripts') for folder in live_fields.mods_on(self.game)]
            path = file.replace('\\', '/').removeprefix('scripts/vscripts/')
            self.known[file] = next((name for name, folder in self.folders if path and (folder / path).is_file()), '')
        return self.known[file]


def file_of(values):
    return next((value for name, value in values.items() if name.rpartition('.')[2] == 'file' and isinstance(value, str)), None)


def fits_entity(values, wanted):
    """wanted: the number of an entity, or its class or name, where * stands for any text."""
    parts = ('index',) if wanted.isdigit() else ('class', 'name', 'weapon')
    return any(name.rpartition('.')[2] in parts and fnmatchcase(str(value).casefold(), wanted.casefold()) for name, value in values.items())


def chosen(names, patterns):
    """A pattern is a name, the first part of it (damage for damage.dealt), or has * in it."""
    low = [pattern.casefold() for pattern in patterns]
    return [name for name in names if not low or any(fnmatchcase(name.casefold(), p) or name.casefold().startswith(p + '.') for p in low)]


def find(game, begin=None, end=None, kinds=(), entity=None, mod=None, texts=(), log=True):
    """(events of this time in their order, what could not be read). begin, end: times in ms."""
    out, bad = [], []
    try:
        with Ring(game) as ring:
            names = [one['name'] for one in ring.plan['sources']]
            wanted = {i for i, name in enumerate(names) if name in chosen(names, kinds)}
            if wanted:
                out += ring.events(begin, end, wanted)
    except ValueError as error:
        bad.append(str(error))
    if log:
        try:
            reader = Reader(game)
            lines = [event for event in map(of_line, reader.new()) if event]
            bad += [problem for problem in reader.problems if problem not in bad]
            out += [one for one in lines if (begin is None or one['time'] >= begin) and (end is None or one['time'] <= end) and chosen([one['event']], kinds)]
        except (ValueError, OSError) as error:
            bad.append(str(error))
    if entity:
        out = [one for one in out if fits_entity(one['values'], str(entity))]
    low = [text.casefold() for text in texts]
    if low:
        out = [one for one in out if all(any(text in str(value).casefold() for value in (one['event'], *one['values'].values())) for text in low)]
    scripts = Scripts(game)
    for one in out if mod else ():
        if file := file_of(one['values']):
            one['mod'] = scripts.owner(file)
    if mod:
        out = [one for one in out if fnmatchcase(one.get('mod', '').casefold(), mod.casefold())]
    out.sort(key=lambda one: one['time'])
    return out, bad


def value_text(value):
    if isinstance(value, list):
        return '(' + ' '.join(f'{one:g}' for one in value) + ')'
    if isinstance(value, float):
        return f'{value:g}'
    text = str(value)
    return json.dumps(text, ensure_ascii=False) if re.search(r'[\s"=]', text) or not text else text


def values_text(values):
    """An entity as class#index(name), a function with its file, and every other value as name=value."""
    groups = {}
    for name, value in values.items():
        head, _, part = name.rpartition('.')
        groups.setdefault(head or name, {})[part if head else ''] = value
    out = []
    for head, parts in groups.items():
        own = parts.pop('', None)
        text = '' if own is None else value_text(own)
        if {'class', 'index'} & parts.keys():
            text += str(parts.pop('class', '')) + (f"#{parts.pop('index')}" if 'index' in parts else '')
            text += f"({parts.pop('name')})" if 'name' in parts else ''
        elif 'function' in parts:
            text += parts.pop('function') + (f" ({parts.pop('file')})" if 'file' in parts else '')
        out += [f'{head}={text}'] if text else []
        out += [f'{head}.{part}={value_text(value)}' for part, value in parts.items()]
    return ' '.join(out)


def event_text(one):
    stamp = time.strftime('%H:%M:%S', time.localtime(one['time'] / 1000)) + f".{int(one['time'] % 1000):03d}"
    side = f" {one['side']}" if one.get('side') else ''
    times = f"  ({one['times']} times)" if one.get('times', 1) > 1 else ''
    mod = f" mod={one['mod']}" if one.get('mod') else ''
    return f"{stamp}{side} {one['event']} {values_text(one['values'])}{mod}{times}"


def together(events):
    """The same event several times in a row, counted in the first of them."""
    out = []
    for one in events:
        if out and all(out[-1].get(key) == one.get(key) for key in ('event', 'side', 'values')):
            out[-1]['times'] += 1
            out[-1]['until'] = one['time']
        else:
            out.append(one | dict(times=1))
    return out


def counted(events):
    return dict(Counter(one['event'] for one in events).most_common())


def sources_text(sources):
    lines = []
    for one in sources:
        state = f"not recorded: {one['problem']}" if 'problem' in one else 'on' if one['on'] else 'off'
        lines.append(f"{one['event']}: {one['about']}. {state}" + ('' if 'problem' in one else
                     f", {one['calls']} times, {one.get('perSecond', 0)} a second, costs {one['costMsPerSecond']} ms of a second"
                     + (f", {one['unreadable']} values unreadable" if one['unreadable'] else '') + f"\n    {', '.join(one['fields'])}"))  # fmt: skip
    return '\n'.join(lines)


def before(game, error=None):
    """What a follower adds to a script error, or to a crash or hang without one: the last events that concern it. For
    an error these are the ones with a function or file of its call stack, or else the last ones of its side."""
    how = GAMES['apex']['liveTest']['eventsBefore']
    try:
        with Ring(game) as ring:
            end = ring.until() + how['seconds'] * 1000 if error is None else datetime.fromisoformat(error['time']).timestamp() * 1000 + 1
            begin = (ring.until() if error is None else end) - how['seconds'] * 1000
            events = list(ring.events(begin, end))
    except (ValueError, OSError):
        return []  # nothing is recorded, which was told at the start
    if error:
        about = {value for one in error['stack'] for value in (one['function'], one['file']) if value}
        same = [one for one in events if about.intersection(map(str, one['values'].values()))]
        events = same or [one for one in events if one['side'] == error['side']]
    return together(events)[-how['events'] :]


def before_text(events):
    return ['    What happened before it:', *(f'      {event_text(one)}' for one in events)] if events else []


# ---- What is going on ----


def busiest(events, top=5):
    """The functions of script the most of these events are about."""
    count = Counter()
    for one in events:
        name = next((value for key, value in one['values'].items() if key.rpartition('.')[2] == 'function'), None)
        if name:
            count[name, one.get('side', '')] += 1
    return [dict(function=name, side=side, events=times) for (name, side), times in count.most_common(top)]


def now(game, seconds=5.0, lines=12):
    """The last seconds of the latest start, from what is recorded, so a game that hangs or has crashed answers too."""
    found = dict(problems=[])
    end = time.time() * 1000
    try:
        with Ring(game) as ring:
            found['lastFrame'] = ring.until()
            end = min(end, ring.until() + seconds * 100)  # a game that stopped: what was before it
            found['costMsPerSecond'] = round(sum(one['costMsPerSecond'] or 0 for one in ring.sources()), 3)
            found['recordedSince'] = ring.recorded_since()
    except ValueError as error:
        found['problems'].append(str(error))
    events, bad = find(game, end - seconds * 1000)
    found['problems'] += [one for one in bad if one not in found['problems']]
    last = next((one for one in reversed(events) if one.get('game')), {})
    found |= {key: last.get(key) for key in ('game', 'tick', 'frame')}
    counts = counted(events)
    # What happens rarely says more than what happens all the time.
    rare = [one for one in together(events) if one['event'] == 'script.error' or counts[one['event']] <= lines]
    return found | dict(seconds=seconds, until=end, counts=counts, busiest=busiest(events), events=rare[-lines:], leftOut=max(0, len(rare) - lines))


def now_text(found):
    lines = []
    if found.get('lastFrame'):
        ago = max(0, time.time() - found['lastFrame'] / 1000)
        at = f", game time {found['game']}, frame {found['frame']}, tick {found['tick']}" if found.get('game') is not None else ''
        lines.append(f"Last frame {ago:.1f} s ago{at}. Recording costs {found['costMsPerSecond']} ms of each second")
    counts = ', '.join(f'{name} {times}' for name, times in found['counts'].items())
    lines.append(f"The last {found['seconds']:g} s: {counts or 'no events'}")
    if found['busiest']:
        lines.append('Script most of them are about: ' + ', '.join(f"{one['function']} {one['events']}" for one in found['busiest']))
    lines += map(event_text, found['events'])
    if found['leftOut']:
        lines.append(f"{found['leftOut']} earlier ones are left out")
    return '\n'.join([*lines, *(f'Not read: {one}' for one in found['problems'])])

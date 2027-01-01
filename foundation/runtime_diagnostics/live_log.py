"""The log of a running Season 3 game as it comes: all sides in time order, from any point, with script errors whole.

With the ResourceLiveConsole plugin in the game every line is readable the moment it is printed. Without it the log
files of the SDK are read, which the SDK writes every few seconds.
"""

from __future__ import annotations

from collections import Counter
from contextlib import contextmanager
from datetime import datetime
import json
import os
from pathlib import Path
import re
import time

from . import live_fields
import rut_job_log

# What the lines of this game look like is data of its profile.
GAMES = json.loads((Path(__file__).resolve().parent / 'game-profiles.json').read_text(encoding='utf-8'))['games']
LOG = GAMES['apex']['liveTest']['log']
FOLDER = 'platform/ReSourceLiveConsole'
LOGS = LOG['folder']
KINDS, FILE_KINDS, SIDES = LOG['kinds'], LOG['fileKinds'], LOG['sides']
SCRIPT_ERROR = 'script error'
ALL_KINDS = (*KINDS, SCRIPT_ERROR)
SIDE_NAMES = (*SIDES.values(), 'engine')
LOG_LINE, SOURCE = re.compile(LOG['line']), re.compile(LOG['source'])
# A script error: its first message, what the script engine prints after it, and the places in both.
ERROR, ERROR_PARTS, COMPILE = (re.compile(LOG['scriptError'][key]) for key in ('first', 'parts', 'compile'))
STACK, COMPILE_PLACE = (re.compile(LOG['scriptError'][key], re.M) for key in ('stack', 'place'))


def side_of(source):
    return next((side for end, side in SIDES.items() if source.endswith(end)), 'engine')


def row(stamp, kind, source, text, log):
    return dict(time=stamp, kind=kind, side=side_of(source), source=source, log=log, text=text.rstrip('\r\n'))


class BadCursor(ValueError):
    pass


class PluginLog:
    """live.jsonl of ResourceLiveConsole."""

    def __init__(self, path):
        self.path = path
        with path.open('rb') as stream:
            self.header = json.loads(stream.readline())
            self.first = stream.tell()
        self.name = str(self.header['started'])
        self.pid = self.header['pid']
        self.immediate = True

    def start(self):
        return self.first

    def end(self):
        return max(self.path.stat().st_size, self.first)

    def pack(self, at):
        return f'{self.name}:{at}'

    def unpack(self, text):
        return int(text)

    def read(self, at):
        with self.path.open('rb') as stream:
            stream.seek(at)
            data = stream.read()
        whole = data.rfind(b'\n') + 1
        rows = []
        for line in data[:whole].splitlines():
            rows.append(self.row(json.loads(line.decode('utf-8', 'replace'), strict=False)))
        return rows, at + whole

    @staticmethod
    def row(value):
        stamp = datetime.fromtimestamp(value['t'] / 1000).isoformat(sep=' ', timespec='milliseconds')
        kind = KINDS[value['k']] if value['k'] < len(KINDS) else 'info'
        return row(stamp, kind, value['s'].rstrip(':'), value['x'], value['g']) | dict(number=value['n'])

    @property
    def loaded(self):
        return datetime.fromtimestamp(self.header['t'] / 1000).isoformat(sep=' ', timespec='milliseconds')


class FileLog:
    """The log files of the newest session folder of the SDK."""

    def __init__(self, folder):
        self.folder = folder
        self.name = folder.name
        self.pid = None
        self.immediate = False
        self.seen = set()

    def files(self):
        return sorted(self.folder.glob('*.log'))

    def start(self):
        return {}

    def end(self):
        return {p.stem: p.stat().st_size for p in self.files()}

    def pack(self, at):
        return f'{self.name}:' + ','.join(f'{name}={offset}' for name, offset in sorted(at.items()))

    def unpack(self, text):
        return {name: int(offset) for name, offset in (part.split('=') for part in text.split(',') if part)}

    def read(self, at):
        rows, at = [], dict(at)
        for path in self.files():
            offset = at.get(path.stem, 0)
            with path.open('rb') as stream:
                stream.seek(offset)
                data = stream.read()
            whole = data.rfind(b'\n') + 1
            at[path.stem] = offset + whole
            current = None
            for line in data[:whole].decode('utf-8', 'replace').splitlines():
                if match := LOG_LINE.match(line):
                    stamp, text = match.groups()
                    source = SOURCE.match(text)
                    text = text[source.end() :] if source else text
                    current = row(stamp, FILE_KINDS.get(path.stem, 'info'), source[1] if source else '', text, path.stem)
                    # The SDK writes some lines to several files.
                    key = (stamp, current['source'], text)
                    if key not in self.seen:
                        self.seen.add(key)
                        rows.append(current)
                elif current:
                    current['text'] += '\n' + line
        rows.sort(key=lambda r: r['time'])
        for one in rows:
            one['text'] = one['text'].rstrip()
        return rows, at


class TextLog:
    """A text file of a mod or plugin that is not part of the log of the game, registered in a live-test.json."""

    def __init__(self, entry, path, since):
        self.entry, self.path, self.since = entry, path, since
        self.time = re.compile(entry['time']) if 'time' in entry else None
        self.key = path.name.replace(';', '_')

    def start(self):
        """0 for a file of this start of the game; an older one that goes on is read from its end."""
        known = self.path.is_file() and (self.time is None and self.path.stat().st_ctime * 1000 < self.since)
        return self.end() if known else 0

    def end(self):
        return self.path.stat().st_size if self.path.is_file() else 0

    def read(self, at):
        try:
            with self.path.open('rb') as stream:
                size = stream.seek(0, os.SEEK_END)
                stream.seek(at if at <= size else 0)  # shorter than before: it was written anew
                at = stream.tell()
                data = stream.read()
        except FileNotFoundError:
            return [], at
        whole = data.rfind(b'\n') + 1
        iso = lambda ms: datetime.fromtimestamp(ms / 1000).isoformat(sep=' ', timespec='milliseconds')
        # A line without a time of its own gets the time it was seen.
        rows, now, since = [], iso(time.time() * 1000), iso(self.since)
        for line in data[:whole].decode('utf-8', 'replace').splitlines():
            stamp = now
            if self.time:
                match = self.time.search(line)
                stamp = match[1] if match else rows[-1]['time'] if rows else now
                if stamp < since:
                    continue
            one = row(stamp, self.entry.get('kind', 'info'), '', line, self.entry['name'])
            rows.append(one | dict(side=self.entry.get('side', 'engine')))
        return rows, at + whole


def _newest_session(game):
    """The log folder of the latest start. Plugins keep folders of their own beside it, so it is known by the files of the game's log."""
    logs = Path(game) / LOGS
    sessions = [p for p in logs.iterdir() if p.is_dir() and (FileLog(p).files() or (p / LOG['crash']['file']).is_file())] if logs.is_dir() else []
    return max(sessions, key=lambda p: p.stat().st_ctime, default=None)


def open_log(game):
    """The log of the latest start of this game, from the plugin when it was loaded in that start."""
    game = Path(game)
    live, newest = game / FOLDER / 'live.jsonl', _newest_session(game)
    if live.is_file():
        try:
            found = PluginLog(live)
            # The session folder is made before the plugins load, so a later one belongs to a start without this plugin.
            if newest is None or newest.stat().st_ctime * 1000 <= found.header['t']:
                return found
        except (ValueError, KeyError, OSError):
            pass  # an empty file: the game is just starting
    if newest is None:
        raise ValueError(f'No log yet in {game / LOGS}. Start the game first')
    return FileLog(newest)


def crash(game):
    """What the SDK wrote about a crash in the latest start of this game, or None."""
    folder = _newest_session(game)
    path = folder and folder / LOG['crash']['file']
    if not path or not path.is_file():
        return None
    parts = dict(re.findall(LOG['crash']['parts'], path.read_text(encoding='utf-8', errors='replace')))
    lines = {key: [' '.join(line.split()) for line in text.splitlines() if line.strip()] for key, text in parts.items()}
    return dict(file=str(path), cause=lines.get('crash', []), callStack=lines.get('callstack', []))


def parse_error(rows):
    """1 script error from the messages the script engine printed for it."""
    text = '\n'.join(r['text'] for r in rows)
    first = rows[0]['text'].strip()
    code = next((r['text'].strip()[2:].strip() for r in rows if r['text'].strip().startswith('->')), None)
    stack = [dict(function=f, file=file, line=int(line)) for f, file, line in STACK.findall(text)]
    # Below this function is only how the code of a script command was started.
    own = next((n for n, s in enumerate(stack) if s['function'] == LOG['scriptError']['runFrom']), len(stack))
    stack = stack[:own] or [dict(function='', file=file, line=int(line)) for file, line in COMPILE_PLACE.findall(text)]
    compiling = bool(COMPILE.search(rows[0]['text']))
    return rows[0] | dict(kind=SCRIPT_ERROR, text=text, message=first, code=code, stack=stack, compile=compiling)


def group_errors(rows):
    """The rows with the messages of each script error put together into 1 row."""
    out, open_errors = [], {}
    for one in rows:
        side = one['source']
        if ERROR.search(one['text']) and one['side'] != 'engine':
            open_errors[side] = [one]
            out.append(open_errors[side])
        elif side in open_errors and (ERROR_PARTS.match(one['text']) or not one['text'].strip()):
            open_errors[side].append(one)
        else:
            open_errors.pop(side, None)
            out.append(one)
    return [parse_error(one) if isinstance(one, list) else one for one in out]


def place_of(error):
    """What makes 2 script errors the same one: the entity numbers in a message differ, the place in the script does not."""
    return error['side'], json.dumps(error['stack']) if error['stack'] else error['message'], error['code']


def count_errors(rows):
    """Every different script error once, with how often it came, side by side."""
    errors = [r for r in rows if r['kind'] == SCRIPT_ERROR]
    counts, sides = Counter(map(place_of, errors)), Counter(r['side'] for r in errors)
    first = {}
    for error in errors:
        first.setdefault(place_of(error), error)
    different = [error | dict(times=counts[key]) for key, error in first.items()]
    different.sort(key=lambda error: SIDE_NAMES.index(error['side']))
    expected = sum('expected' in error for error in errors)
    return dict(count=len(errors), expected=expected, bySide={side: sides[side] for side in SIDE_NAMES if sides[side]}, different=different)


def unexpected(errors):
    """How many of the counted errors nobody has declared."""
    return errors['count'] - errors['expected']


# What the caller wants to be told of this start of the game: own marks, and texts of errors that are caused on purpose.
WANTED = 'wanted.json'


def wanted(game):
    try:
        return dict(tags=[], errors=[]) | json.loads((Path(game) / FOLDER / WANTED).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return dict(tags=[], errors=[])


def want(game, tags=(), errors=(), without=(), anew=False):
    """Add and take away marks and expected errors; a running follower sees it at its next look."""
    now = dict(tags=[], errors=[]) if anew else wanted(game)
    for key, more in (('tags', tags), ('errors', errors)):
        now[key] = [text for text in dict.fromkeys([*now[key], *more]) if text not in without]
    path = Path(game) / FOLDER / WANTED
    path.parent.mkdir(parents=True, exist_ok=True)
    part = path.with_name(f'{WANTED}.{os.getpid()}.part')
    part.write_text(json.dumps(now, ensure_ascii=False, indent=1), encoding='utf-8')
    part.replace(path)
    return now


def expect(game, rows):
    """Mark the script errors that were declared as caused on purpose."""
    errors = [one for one in rows if one['kind'] == SCRIPT_ERROR]
    texts = wanted(game)['errors'] if errors else ()
    for one in errors:
        text = next((text for text in texts if text.casefold() in one['text'].casefold()), None)
        if text is not None:
            one['expected'] = text
    return rows


class Repeats:
    """Says of each script error whether to tell it: the first in full, then its count each time that has doubled."""

    def __init__(self):
        self.errors, self.told = {}, {}

    def add(self, error):
        """How often it came when it is to be told now, otherwise None."""
        key = place_of(error)
        known = self.errors.setdefault(key, dict(error, times=0))
        known['times'] += 1
        if known['times'] < 2 * self.told.get(key, 0):
            return None
        self.told[key] = known['times']
        return known['times']


class Filter:
    def __init__(self, contains=(), pattern=(), without=(), kind=(), side=(), log=()):
        self.contains = [text.casefold() for text in contains or ()]
        self.patterns = [re.compile(p, re.I) for p in pattern or ()]
        self.without = [re.compile(p, re.I) for p in without or ()]
        self.kinds, self.sides, self.logs = set(kind or ()), set(side or ()), set(log or ())

    def __call__(self, one):
        text = one['text']
        if self.kinds and one['kind'] not in self.kinds or self.sides and one['side'] not in self.sides:
            return False
        if self.logs and one['log'] not in self.logs or any(p.search(text) for p in self.without):
            return False
        if not self.contains and not self.patterns:
            return True
        return any(t in text.casefold() for t in self.contains) or any(p.search(text) for p in self.patterns)


# The place up to which answers of commands have told the script errors of a game.
ANSWERED = 'RUT: last answer'


class Reader:
    """Reads the log of a game from a cursor on. A cursor is text a caller keeps; a name makes RUT keep it."""

    over = 'The game is not running any more'

    def __init__(self, game, since='start', name=None):
        self.game, self.name = Path(game), name
        self.log = open_log(game)
        added = live_fields.load(self.game)
        began = self.log.header['t'] if self.log.immediate else self.log.folder.stat().st_ctime * 1000
        self.problems = list(added['problems'])  # what cannot be read; everything else still comes
        self.more, self.kinds, self.notices = [], [], []
        for one in added['logs']:
            with self._part('log', one):
                self.more += [TextLog(one, path, began) for path in sorted(self.game.glob(one['path']))]
        for one in added['kinds']:
            with self._part('kind of line', one):
                self.kinds.append((one['kind'], re.compile(one['pattern'])))
        for one in added.get('notices', ()):
            with self._part('notice', one):
                pattern, say = re.compile(one.get('pattern', '')), one.get('say')
                if say:
                    say.format('', *[''] * pattern.groups)  # a text with a group that the pattern has not is told now
                self.notices.append((pattern, one.get('kind'), one.get('side'), say, one.get('once', False)))
        self.restarted = False
        # What the game printed before its plugins were loaded is only in the files, which the SDK writes later.
        self.before, self.before_at, self.given, self.twice = None, {}, [], Counter()
        kept = self._kept().get(name) if name else None
        since = kept or since
        place = 'end' if since == 'now' else 'start'
        self.more_at = {log.key: getattr(log, place)() for log in self.more}
        if since == 'start':
            self._from_start()
        elif since == 'now':
            self.at = self.log.end()
        else:
            since, *others = since.split(';')
            start, colon, at = since.partition(':')
            if colon and start != self.log.name:
                self.restarted = True
                self._from_start()
            else:
                try:
                    self.at = self.log.unpack(at)
                except ValueError:
                    raise BadCursor(f'This is not a place in the log: {since}. Use start, now or a cursor RUT gave') from None
                self.more_at |= {name: int(offset) for name, _, offset in (one.rpartition('=') for one in others)}

    @contextmanager
    def _part(self, what, entry):
        """A registered part that fails costs only itself."""
        try:
            yield
        except (LookupError, TypeError, ValueError, OSError, re.error) as error:
            name = entry.get('name') or entry.get('kind') or entry.get('pattern') if isinstance(entry, dict) else entry
            problem = f'The {what} {name} cannot be read: {error!r}'
            if problem not in self.problems:
                self.problems.append(problem)

    @property
    def _file(self):
        return self.game / FOLDER / 'readers.json'

    def _kept(self):
        try:
            return json.loads(self._file.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            return {}

    @property
    def cursor(self):
        return ';'.join([self.log.pack(self.at), *(f'{log.key}={self.more_at[log.key]}' for log in self.more)])

    def _from_start(self):
        self.at = self.log.start()
        if self.log.immediate and (folder := _newest_session(self.game)):
            self.before = FileLog(folder)

    def _to_plugin(self):
        """Go over to the live log of the same start when the plugin is loaded while the files are read."""
        newer = open_log(self.game)
        if newer.immediate and _newest_session(self.game) == self.log.folder:
            self.twice.update((one['source'], one['text']) for one in self.given if one['time'] >= newer.loaded)
            self.given = []
            self.before, self.before_at = self.log, self.at
            self.log, self.at = newer, newer.start()

    def _early(self):
        rows, self.before_at = self.before.read(self.before_at)
        early = [one for one in rows if one['time'] < self.log.loaded]
        if len(early) < len(rows):
            self.before = None  # from here on the live log has everything
        return early

    def raw(self):
        if not self.log.immediate:
            self._to_plugin()
        rows = self._early() if self.before else []
        new, self.at = self.log.read(self.at)
        if not self.log.immediate:
            self.given += new
        elif self.twice:
            fresh = []
            for one in new:  # the files can have given some of the first lines of the live log already
                key = one['source'], one['text']
                if self.twice[key] > 0:
                    self.twice[key] -= 1
                else:
                    fresh.append(one)
            new = fresh
            if fresh:
                self.twice.clear()
        return rows + new

    def new(self, known=()):
        """The lines since the last call, without the ones whose numbers are known already."""
        rows = self.raw()
        # A script error comes as several messages; the last of them can still be on the way.
        while rows and self.log.immediate and (ERROR.search(rows[-1]['text']) or ERROR_PARTS.match(rows[-1]['text'])):
            time.sleep(0.02)
            more = self.raw()
            if not more:
                break
            rows += more
        rows = group_errors([one for one in rows if one.get('number') not in known])
        others = []
        for log in self.more:
            with self._part('log', log.entry):
                new, self.more_at[log.key] = log.read(self.more_at[log.key])
                others += new
        if others:
            rows = sorted(rows + others, key=lambda one: one['time'])
        for one in rows:
            if one['kind'] != SCRIPT_ERROR:  # no name a mod gives to lines hides one
                one['kind'] = next((kind for kind, pattern in self.kinds if pattern.search(one['text'])), one['kind'])
        return expect(self.game, rows)

    def keep(self):
        if not self.name:
            return
        self._file.parent.mkdir(parents=True, exist_ok=True)
        part = self._file.with_name(f'{self._file.name}.{os.getpid()}.part')
        part.write_text(json.dumps(self._kept() | {self.name: self.cursor}, indent=1), encoding='utf-8')
        part.replace(self._file)


def missed(game, given):
    """The script errors since the last answer of any command, without the lines of these numbers."""
    reader = Reader(game, 'start', ANSWERED)
    rows = [one for one in reader.new() if one.get('number') not in given]
    reader.keep()
    return count_errors(rows)


# The marks of rut_job_log for what went wrong or may have.
JOB_PROBLEMS = ('warn', 'error', 'fail', 'lost', 'failed', 'crashed', 'cancelled')


class JobReader(Reader):
    """The live log of a job of RUT (rut_job_log), read with cursors, filters and waiting like the log of a game."""

    over = 'The job has ended'

    def __init__(self, job, since='start', name=None):
        own = f'-{os.getpid()}'
        folders = [p for p in rut_job_log._folders() if job in p.name and not p.name.endswith(own)]
        if not folders:
            raise ValueError(f'There is no job with {job} in its name. The command jobs lists them')
        self.folder, self.name, self.problems, self.restarted = folders[0], name, [], False
        self.log, self.more, self.notices = self, [], []
        self.path, self.immediate = self.folder / rut_job_log.LOG, True
        since = (self._kept().get(name) if name else None) or since
        if since in ('start', 'now'):
            self.at = self.path.stat().st_size if since == 'now' else 0
            return
        start, _, at = since.rpartition(':')
        if start != self.folder.name or not at.isdigit():
            raise BadCursor(f'This is not a place in the log of {self.folder.name}: {since}')
        self.at = int(at)

    @property
    def _file(self):
        return self.folder / 'readers.json'

    @property
    def cursor(self):
        return f'{self.folder.name}:{self.at}'

    def status(self):
        return rut_job_log.read(self.folder)

    def running(self):
        return self.status()['state'] in ('running', 'still')

    @staticmethod
    def problem(one):
        return one['kind'] in JOB_PROBLEMS

    def new(self, known=()):
        with self.path.open('rb') as stream:
            stream.seek(self.at)
            data = stream.read()
        whole = data.rfind(b'\n') + 1
        self.at += whole
        rows = []
        for line in data[:whole].decode('utf-8', 'replace').splitlines():
            stamp, kind, pid, text = (line.split('\t', 3) + [''] * 3)[:4]
            rows.append(dict(time=stamp, kind=kind, side='job', source=pid, log=self.folder.name, text=text))
        return rows


def wait(reader, match, seconds, alive, poll=0.02, known=()):
    """Read until a line matches. Returns (rows read, the line or None, why it stopped)."""
    rows, limit = [], time.monotonic() + seconds
    while True:
        running = alive()  # before reading, so the last lines of a game that ended are still looked at
        rows += (new := reader.new(known))
        # The lines read together with it are given too, since the cursor is past them.
        if found := next(filter(match, new), None):
            return rows, found, 'found'
        if not running:
            return rows, None, reader.over
        if time.monotonic() >= limit:
            return rows, None, f'No such line came in {seconds:g} s'
        time.sleep(poll if reader.log.immediate else 0.25)

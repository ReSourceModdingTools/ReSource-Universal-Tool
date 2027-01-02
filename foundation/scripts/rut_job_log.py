"""1 live log for each job of RUT, shared by every process that works on it.

The first worker process of a job owns it: <workspace>/logs/<job>/job.log and status.json. Its folder is in the
environment, so worker processes and nested workers write to the same log. A line is time, mark, process id and text,
with a tab between them, and is written in 1 call, so it is on disk when the next thing starts.

Code that works on something only says so: step() for a part of the job, item() or tracked() for 1 asset. Programs
started with subprocess and text for stdout and stderr come by themselves. Outside a job all of this does nothing.

The owner looks at the job every second. What moves is measured (lines in the log, bytes read and written, CPU time of
each process), so a slow item and a stuck one are told apart. It only reports and never stops anything.

No work is silent: jobs given to any pool of threads or processes are counted by themselves (see _hook_pools), and while
nothing else writes a line, the owner says what is at work.

Waste is noticed in every job by itself and written as 'waste' (see _Waste and Waiting): few cores busy for long, the same
work done again, and waits. Its limits are settings.

Everything is measured: steps, items, jobs of pools and programs. A job ends with a table per type (see Times), also as
times.json: how many, average, standard deviation, and how far each of the slowest is above the average of its type.
"""

import atexit
import collections
import concurrent.futures.process
import concurrent.futures.thread
import contextlib
import functools
import itertools
import json
import math
import os
import pathlib
import re
import shutil
import subprocess
import sys
import threading
import time
import traceback
import types
import weakref
from pathlib import Path

import rut_paths
import rut_scratch
import rut_trace

VARIABLE = 'RUT_JOB_LOG'
LOG, STATUS = 'job.log', 'status.json'
TIMES, TIMES_PARTS = 'times.json', 'times.part'
CANCELLED = 'cancelled'  # an empty file the window leaves when the user stops the job
KEEP = 'jobLogKeepDays', 'jobLogKeepMegabytes'
WASTE = 'jobLogFewCores', 'jobLogFewCoresSeconds', 'jobLogWaitSeconds', 'jobLogRepeatSeconds', 'jobLogFollows'
SCHEMA = 'resource-job-status-v1'
LOOK = 1.0  # seconds between 2 looks
QUIET_LOOKS = 5  # looks without any movement before it is written down; the next lines come at double the time
BUSY = 0.01  # part of 1 core below which a process only idles
BEAT = 5.0  # seconds without a word about running work
WORKING = 'Working: '  # how such a line begins for whoever reads the output
TICK = 1 / 64  # Windows counts CPU time in steps of this many seconds

_write_lock = threading.RLock()
_handle = _folder = _owner = None
_local = threading.local()
_step = {'name': '', 'total': None, 'at': 0}

_ITEM = re.compile(r'(?P<kind>[^"]*?)(?: (?P<n>\d+)/(?P<total>\d+))? "(?P<name>[^"]*)"(?: (?P<rest>.*))?$', re.S)
_SECRETS = '(?:password|passwd|secret|token|api[-_]?key|authorization|credential)'
_SECRET = re.compile('(?i)' + _SECRETS)
_NAMED = re.compile(
    r'(?i)((?:--?[\w-]*{0}[\w-]*\s+|[\w-]*{0}[\w-]*["\']?\s*[=:]\s*)["\']?)((?:bearer |basic )?[^\s"\',;]+)'.format(_SECRETS)
)
_LOGIN = re.compile(r'(\w+://[^/\s:@]+:)[^/\s@]+(@)')


def _clean(text):
    """No secrets: values that a name calls one, and logins in addresses."""
    text = str(text)
    if '://' in text:
        text = _LOGIN.sub(r'\1***\2', text)
    # The full pattern is slow on long lines, and almost none names a secret.
    return _NAMED.sub(r'\1***', text) if _SECRET.search(text) else text


def folder():
    return rut_paths.WORKSPACE / 'logs'


def active():
    return bool(_owner or os.environ.get(VARIABLE))


def _open(path):
    """A handle that can only append: Windows then puts each write at the end, whichever process it comes from."""
    if os.name != 'nt':
        return os.open(path, os.O_WRONLY | os.O_CREAT | os.O_APPEND)
    import ctypes
    import msvcrt

    create = ctypes.WinDLL('kernel32', use_last_error=True).CreateFileW
    create.restype = ctypes.c_void_p
    create.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p] + [ctypes.c_uint32] * 2 + [ctypes.c_void_p]
    handle = create(str(path), 0x4 | 0x100000, 0x7, None, 4, 0x80, None)
    if handle in (None, ctypes.c_void_p(-1).value):
        raise ctypes.WinError(ctypes.get_last_error())
    return msvcrt.open_osfhandle(handle, os.O_WRONLY | getattr(os, 'O_BINARY', 0))


def _stamp(at=None):
    at = time.time() if at is None else at
    return time.strftime('%Y-%m-%d %H:%M:%S', time.localtime(at)) + f'.{int(at % 1 * 1000):03d}'


def write(mark, text, pid=None, visible=True):
    """Lines of the log. visible: worth a log of its own; without it the lines wait until the job turns out to be one."""
    global _handle, _folder
    if not active():
        return
    head = f'{_stamp()}\t{mark}\t{pid or os.getpid()}\t'
    data = ''.join(head + line + '\n' for line in (_clean(text).splitlines() or [''])).encode('utf-8', 'replace')
    with _write_lock:
        if _owner and not _owner.shown:
            _owner.waiting.append(data)
            if visible:
                _owner.show()
            return
        place = os.environ.get(VARIABLE) if not _owner else str(_owner.folder)
        try:
            if _handle is None or _folder != place:
                Path(place).mkdir(parents=True, exist_ok=True)
                _handle, _folder = _open(Path(place) / LOG), place
                if not _owner:
                    os.write(_handle, f'{_stamp()}\tworker\t{os.getpid()}\tstarted by process {os.getppid()}\n'.encode())
            os.write(_handle, data)
        except OSError:
            pass  # A log that cannot be written never stops the job.


def info(text):
    write('info', text)


def warn(text):
    write('warn', text)


def error(text):
    write('error', text)


_answers = set()


def answers(*codes):
    """Exit codes by which this command gives its answer. They end the job as done; every other code but 0 is a failure."""
    _answers.update(codes)


@contextlib.contextmanager
def another_way():
    """For a program that is started in another way when it cannot be started like this: no error of the job, only a line that says so."""
    before, _local.another_way = getattr(_local, 'another_way', False), True
    try:
        yield
    finally:
        _local.another_way = before


def step(name, total=None, done=0):
    """The job begins this part, or is this far in it. total: how many counted items it has."""
    _step.update(name=str(name), total=total, at=done)
    rut_trace.step(_quoted(name))
    if _owner is not None:
        _owner.glance()
    write('step', f'"{_quoted(name)}"' + (f' {total}' if total is not None else '') + (f' ready {done}' if done else ''))


def _quoted(name):
    return re.sub(r'\s*[\r\n]+\s*', ' ', str(name)).replace('"', "'")


def seconds(value):
    if value < 60:
        return f'{value:.2f} s' if value < 10 else f'{value:.0f} s'
    minutes, rest = divmod(int(value), 60)
    hours, minutes = divmod(minutes, 60)
    return f'{hours} h {minutes} min' if hours else f'{minutes} min {rest} s'


class Item:
    def __init__(self, kind, name, counted=False, source=None, text=''):
        self.kind, self.name, self.source, self.notes = _quoted(kind), _quoted(name), source, []
        self.number = ''
        if counted:
            with _write_lock:
                _step['at'] += 1
                self.number = f" {_step['at']}/{max(_step['total'] or 0, _step['at'])}"
        self.start, self.ended = time.perf_counter(), False
        # The same work begun again inside itself, as when a function hands on to itself, is 1 piece of work and not a repeat.
        self.inner = not counted and any((row.kind, row.name) == (self.kind, self.name) for row in _stack())
        if not self.inner:
            write('start', self._head() + (f' {text}' if text else ''))
        _stack().append(self)
        self.span = rut_trace.begin('item', self.kind, self.name)

    def _head(self):
        return f'{self.kind}{self.number} "{self.name}"'

    def note(self, text):
        """What is known about the item when it is ready, such as its format and size."""
        self.notes.append(str(text))

    def end(self, problem=None):
        if self.ended:
            return
        self.ended = True
        stack = _stack()
        if self in stack:
            stack.remove(self)
        rut_trace.end(self.span, problem is not None)
        if self.inner:
            if problem is not None:  # The work around it tells of the failure in full, unless it goes on another way.
                write('warn', f'{self._head()} failed on this way: ' + (str(problem).strip().splitlines() or [type(problem).__name__])[0])
            return
        took = f' ({seconds(time.perf_counter() - self.start)})'
        if problem is None:
            write('done', self._head() + took + ''.join(' ' + note for note in self.notes))
            return
        first = (str(problem).strip().splitlines() or [type(problem).__name__])[0]
        write('fail', self._head() + took + ' ' + first)
        if self.source and str(self.source) != self.name:
            error(f'source file: {self.source}')
        if not getattr(problem, '_in_job_log', False):
            error(_whole(problem))
            with contextlib.suppress(AttributeError):
                problem._in_job_log = True


def _whole(problem):
    if isinstance(problem, BaseException):
        return ''.join(traceback.format_exception(problem)).rstrip()
    return str(problem)


def _stack():
    if not hasattr(_local, 'items'):
        _local.items = []
    return _local.items


class _Nothing:
    name = ''

    def note(self, text):
        pass

    def end(self, problem=None):
        pass


def begin(kind, name, **more):
    return Item(kind, name, **more) if active() else _Nothing()


@contextlib.contextmanager
def item(kind, name, **more):
    """1 asset or other piece of work: its start, end, time and failure. counted: it is 1 of the step's total."""
    if not active():
        yield _Nothing()
        return
    before = len(_stack())
    made = Item(kind, name, **more)
    try:
        yield made
    except BaseException as problem:
        # What was begun inside and not ended failed with it, the innermost first.
        for inner in reversed(_stack()[before:]):
            inner.end(problem)
        raise
    made.end()


def tracked(kind, name=0, note=None):
    """A function that makes 1 asset. name: the place or name of the argument that says which. note(result, *args) describes it."""

    def wrap(function):
        signature = None

        @functools.wraps(function)
        def run(*args, **kwargs):
            nonlocal signature
            if not active():
                return function(*args, **kwargs)
            if callable(name):
                try:
                    value = name(*args, **kwargs)
                except Exception:  # A name never fails the work.
                    value = function.__name__
            elif isinstance(name, int):
                if len(args) > name:
                    value = args[name]
                else:
                    if signature is None:
                        import inspect

                        signature = list(inspect.signature(function).parameters)
                    value = kwargs.get(signature[name], function.__name__)
            else:
                value = kwargs.get(name, function.__name__)
            if isinstance(value, (bytes, bytearray)):
                value = f'{len(value)} bytes'
            with item(kind, value, source=value if isinstance(value, Path) else None) as made:
                result = function(*args, **kwargs)
                if note:
                    try:
                        made.note(note(result, *args, **kwargs))
                    except Exception as problem:  # A description never fails the work.
                        made.note(f'no details: {problem}')
                return result

        return run

    return wrap


def dds(path):
    """Format, size and mips of a DDS file or its bytes, from its header."""
    if isinstance(path, (bytes, bytearray, memoryview)):
        head, size = bytes(path[:148]), len(path)
    else:
        with open(path, 'rb') as source:
            head = source.read(148)
        size = os.path.getsize(path)
    if head[:4] != b'DDS ':
        return f'{size} bytes'
    word = lambda at: int.from_bytes(head[at : at + 4], 'little')
    code = head[84:88]
    kind = f'DXGI format {word(128)}' if code == b'DX10' else code.decode('latin-1').strip('\0') or f'{word(88)} bit'
    return f'{kind}, {word(16)}x{word(12)}, {max(word(28), 1)} mips, {size} bytes'


# ---------------------------------------------------------------- what comes by itself


@contextlib.contextmanager
def quiet():
    """Text written in here is in the log already."""
    before = getattr(_local, 'quiet', False)
    _local.quiet = True
    try:
        yield
    finally:
        _local.quiet = before


def follow(emit):
    """An event function (stage, asset, log) that also writes the log."""
    if not active():
        return emit
    rows = {}

    def told(event):
        kind = event.get('kind')
        if getattr(_local, 'quiet', False):
            pass
        elif kind == 'log':
            text = str(event.get('message', ''))
            write('warn' if text.lower().startswith('warning') else 'info', text)
        elif kind == 'stage':
            step(event.get('stage', ''), event.get('count'))
        elif kind == 'asset':
            key, status = event.get('id'), event.get('status')
            if status == 'Converting':
                rows[key] = Item('asset', event.get('path', key), counted=True, source=event.get('path'), text=event.get('action', ''))
            elif row := rows.pop(key, None):
                row.end()
            elif status == 'Shared':
                write('info', f'asset {key} is the same as another one and is made once')
        elif kind not in ('progress', 'asset-converted'):
            write('info', json.dumps(event, default=str))
        if emit:
            with quiet():
                emit(event)

    return told


class _Tee:
    """stdout or stderr that also writes its lines to the log. JSON is an answer for a program and stays out."""

    def __init__(self, out, mark):
        self._out, self._mark, self._rest, self._data = out, mark, {}, {}
        self.said = ''  # the last message, whole

    def __getattr__(self, name):
        return getattr(self._out, name)

    def write(self, text):
        result = self._out.write(text)
        if text and not getattr(_local, 'quiet', False):
            me = threading.get_ident()
            rest = self._rest.get(me, '')
            if not rest and not self._data.get(me) and is_data(text):
                self._data[me] = not text.endswith('\n')
            elif self._data.get(me):
                self._data[me] = text != '\n'
            else:
                if text.strip():
                    self.said = text
                *lines, self._rest[me] = (rest + text).split('\n')
                for line in lines:
                    if line.strip():
                        write(self._mark, line.rstrip(), visible=False)
        return result

    def writelines(self, lines):
        for line in lines:
            self.write(line)

    def flush(self):
        self._out.flush()


def is_data(text):
    text = text.lstrip()
    return text.startswith('{') or text == '[' or text[:1] == '[' and text[1:].lstrip()[:1] in ('{', '"', '[', ']')


_popen = {name: getattr(subprocess.Popen, name) for name in ('__init__', 'wait', 'poll', 'communicate')}


def _hook_programs():
    """Every program started with subprocess: its start, end, exit code and captured text."""

    def start(self, args, *more, **options):
        self._job_log = None
        if not active():
            return _popen['__init__'](self, args, *more, **options)
        command = args if isinstance(args, (str, bytes)) else subprocess.list2cmdline(list(map(os.fspath, args)))
        command = command.decode(errors='replace') if isinstance(command, bytes) else command
        try:
            _popen['__init__'](self, args, *more, **options)
        except OSError as problem:
            if getattr(_local, 'another_way', False):
                write('info', f'{problem}: not started like this, the next way is tried: {command}', visible=False)
            else:
                write('error', f'{problem}: could not start {command}')
            raise
        program = args if isinstance(args, (str, bytes)) else os.fspath(args[0])
        self._job_log = [time.perf_counter(), Path(os.fsdecode(program)).name, 'universal_worker.py' in command,
                         next(filter(None, map(_named, [a for a in args[1:] if not os.fspath(a).startswith('-')])), '') if not isinstance(args, (str, bytes)) else '']
        self._trace = rut_trace.Program(self, self._job_log[1], command, self._job_log[3])
        write('run', f'process {self.pid} {command}', visible=False)

    def ended(self):
        if self.returncode is not None and self._job_log and self._job_log[0] is not None:
            began, self._job_log[0] = self._job_log[0], None
            took = time.perf_counter() - began
            self._trace.ended(self.returncode)
            _measure('program ' + self._job_log[1], took, self._job_log[3])
            took = seconds(took)
            write('exit', f'process {self.pid} {self._job_log[1]} exit code {self.returncode} ({took})', visible=False)

    def wait(self, *args, **options):
        try:
            with self._trace.wait() if self._job_log else contextlib.nullcontext():
                return _popen['wait'](self, *args, **options)
        finally:
            ended(self)

    def poll(self):
        result = _popen['poll'](self)
        ended(self)
        return result

    def communicate(self, *args, **options):
        with self._trace.wait() if self._job_log else contextlib.nullcontext():
            result = _popen['communicate'](self, *args, **options)
        if self._job_log and not self._job_log[2]:  # A nested worker writes its own lines.
            for text in result:
                if not text:
                    continue
                if isinstance(text, bytes):
                    text = text.decode('utf-8', 'replace') if b'\0' not in text[:4096] else '{'
                if is_data(text):
                    text = f'{len(text)} characters of data' if text != '{' else 'binary data'
                write('out', '\n'.join(line.rstrip() for line in text.splitlines() if line.strip()), self.pid, visible=False)
        return result

    subprocess.Popen.__init__ = start
    subprocess.Popen.wait = wait
    subprocess.Popen.poll = poll
    subprocess.Popen.communicate = communicate


class Times:
    """The durations of 1 type of work: count, average, standard deviation and the slowest ones."""

    SLOWEST = 5  # how many are named; the numbers are of all

    def __init__(self):
        self.count, self.sum, self.squares, self.slowest = 0, 0.0, 0.0, []

    def add(self, took, name):
        self.merge({'count': 1, 'sum': took, 'squares': took * took, 'slowest': [[took, name]]})

    def merge(self, other):
        self.count += other['count']
        self.sum += other['sum']
        self.squares += other['squares']
        self.slowest = sorted([*self.slowest, *map(tuple, other['slowest'])], key=lambda row: -row[0])[: self.SLOWEST]

    def raw(self):
        return {'count': self.count, 'sum': self.sum, 'squares': self.squares, 'slowest': self.slowest}

    def summary(self):
        mean = self.sum / self.count
        deviation = math.sqrt(max(0.0, self.squares / self.count - mean * mean))
        rows = [
            {
                'name': name,
                'seconds': round(took, 4),
                'percent_from_average': round(100 * (took / mean - 1), 1) if mean else 0.0,
                'deviations_from_average': round((took - mean) / deviation, 2) if deviation else 0.0,
            }
            for took, name in self.slowest
        ]
        return {'count': self.count, 'total_seconds': round(self.sum, 3), 'average_seconds': round(mean, 4), 'standard_deviation_seconds': round(deviation, 4),
                'standard_deviation_percent': round(100 * deviation / mean, 1) if mean else 0.0, 'slowest': rows}


def _short(value):
    return f'{value * 1000:.3g} ms' if value < 0.1 else seconds(value)


def time_lines(times):
    """The table of a job as text, the type that took the most time first."""
    for kind, all_of in sorted(times.items(), key=lambda row: -row[1].sum):
        s = all_of.summary()
        line = f'{kind}: {s["count"]} in {_short(s["total_seconds"])}'
        if s['count'] == 1:
            yield f'{line}, "{s["slowest"][0]["name"]}"'
            continue
        yield f'{line}, average {_short(s["average_seconds"])}, standard deviation {_short(s["standard_deviation_seconds"])} ({s["standard_deviation_percent"]:.0f}%)'
        for row in s['slowest']:
            if row['percent_from_average'] > 0:
                yield (f'    {_short(row["seconds"])} "{row["name"]}": {row["percent_from_average"]:+.0f}% from the average, '
                       f'{row["deviations_from_average"]:+.1f} standard deviations')


_times = {}


def measured(kind, took, name=''):
    """A duration for the table of this job, from any thread or worker of it."""
    rut_trace.past('part', kind, took, str(name))
    _measure(kind, took, name)


def _measure(kind, took, name=''):
    if active():
        with _work_lock:
            _times.setdefault(kind, Times()).add(took, _clean(name)[:200])


def _flush():
    """The durations of this process go to the log, where the owner of the job adds them up."""
    with _work_lock:
        rows = {kind: times.raw() for kind, times in _times.items()}
        _times.clear()
    if not rows or not active():
        return
    if _owner is not None:
        _owner.state.add_times(rows)
        return
    # Beside the log, not in it: whoever reads the log wants the table, not its parts.
    with contextlib.suppress(OSError):
        handle = _open(Path(os.environ[VARIABLE]) / TIMES_PARTS)
        try:
            os.write(handle, (json.dumps(rows) + '\n').encode())
        finally:
            os.close(handle)


atexit.register(_flush)


@contextlib.contextmanager
def timed(kind, name=''):
    """Measure a part of a step: `with timed('sound bank', path.name):`."""
    began = time.perf_counter()
    span = rut_trace.begin('part', kind, str(name))
    try:
        yield
    finally:
        rut_trace.end(span)
        _measure(kind, time.perf_counter() - began, name)


class Amount:
    """How many files and bytes a part went through. Threads can add to it."""

    def __init__(self):
        self.count, self.bytes = 0, 0

    def add(self, size=0, count=1):
        with _work_lock:
            self.count += count
            self.bytes += size

    def __str__(self):
        return f'{self.count} files, {self.bytes / 1e6:.1f} MB' if self.count else ''


@contextlib.contextmanager
def part(kind, name):
    """A step of a longer change, such as the backup of an install: `with part('back up', mod) as amount: amount.add(size)`.
    It has its own entry with its seconds, files and MB, and as an item a row in the table of the job."""
    amount = Amount()
    with item(kind, name) as made:
        yield amount
        if text := str(amount):
            made.note(text)


def pool_use(row):
    """How well a pool used the machine, when it has ended."""
    text = (f'{row["name"]}: {row["jobs"]} jobs in {seconds(row["seconds"])} ({seconds(row["total"])} in all), {row["side_by_side"]:.1f} side by side (most {row["most"]} of {row["workers"]}), '
            f'{row["cores"]:.1f} cores used, {seconds(row["mean"])} each, standard deviation {seconds(row["deviation"])}')
    if row['refusals']:
        text += f', {seconds(row["held"])} waited for memory ({row["refusals"]} looks)'
    if row['core_wait'] >= 1:
        text += f', {seconds(row["core_wait"])} waited for a core'
    write('use', text)


def pool_total(kinds, jobs, workers, worked, idle, cpu):
    """All kinds of jobs of a pool together, and the time in which it had none."""
    write('use', f'pool of {workers} workers: {jobs} jobs of {kinds} kind{"s" * (kinds > 1)}, {seconds(worked)} at work and {seconds(idle)} without a job in between, '
                 f'{cpu / max(worked, 1e-9):.1f} cores used')


class _Work:
    """The jobs of 1 function in 1 pool: how many are ready."""

    def __init__(self, pool, name):
        self.pool, self.name, self.total, self.done, self.failed, self.told = pool, name, 0, 0, 0, -1
        self.began = self.moved = self.said = time.monotonic()

    def line(self, now):
        left = self.total - self.done
        text = f'{self.name}: {self.done} of {self.total} ready, {min(left, self.pool)} at work, {seconds(now - self.began)} so far'
        if self.failed:
            text += f', {self.failed} failed'
        return text + (f', none ready for {seconds(now - self.moved)}' if now - self.moved >= 2 * BEAT else '')


_work, _work_lock, _beating = {}, threading.Lock(), False
_beats = 0  # lines about running pools so far


def _called(function, args):
    """What a job is: the name of the function that does it. A pool may wrap that one in a method of its own."""
    if isinstance(function, types.FunctionType) and 'passes_on' in vars(function):
        function, args = rut_trace.unwrapped(function, args)
    while args and callable(args[0]) and (isinstance(function, types.MethodType) or isinstance(function, rut_trace.NAMED) and function.__name__.startswith('_')):
        function, args = args[0], args[1:]
    while isinstance(function, functools.partial):
        # map() of a pool of processes gives its jobs in groups.
        function = function.args[0] if function.func is concurrent.futures.process._process_chunk else function.func
    parts = rut_trace.name_of(function).split('.')
    name = next((part for part in reversed(parts) if not part.startswith('<')), parts[-1])
    return name.strip('_').replace('_', ' ')


def _about(function, args, options):
    """The name of a job and what it works on. Whatever object the job is or gets, asking never stops it."""
    try:
        name = _called(function, args)
    except Exception:
        name = type(function).__name__
    for value in (*args, *options.values()):
        try:
            if works := _named(value):
                return name, works
        except Exception:  # this one has no name to tell
            continue
    return name, ''


def _beat():
    """Every few seconds a line for each pool that still has jobs, until none has."""
    global _beating, _beats
    while True:
        time.sleep(BEAT)
        now, lines = time.monotonic(), []
        with _work_lock:
            if not _work:
                _beating = False
                break
            for work in _work.values():
                # A single job is told by the owner. Without news the lines get rarer.
                if work.total > 1 and now - work.said >= (BEAT if work.done != work.told else min(6 * BEAT, now - work.moved)) * 0.9:
                    work.told, work.said = work.done, now
                    lines.append(work.line(now))
        for line in lines:
            _beats += 1
            write('beat', line)
            with quiet(), contextlib.suppress(OSError, ValueError, AttributeError):
                print(WORKING + line, file=sys.stderr, flush=True)
            _beats += 1  # before and after: a look may fall in between
    _flush()


def _hook_pools():
    """Every job given to a pool of threads or processes, of RUT or of Python, counts in the progress that _beat tells."""
    for kind in (concurrent.futures.thread.ThreadPoolExecutor, concurrent.futures.process.ProcessPoolExecutor):
        if not getattr(kind.submit, '_in_job_log', False):
            kind.submit = _counted(kind.submit)


def _counted(submit):
    @functools.wraps(submit)
    def counted(self, function, /, *args, **kwargs):
        global _beating
        name, works = _about(function, args, kwargs)
        key = id(self), name
        if rut_trace.on:
            told = rut_trace.given(function, key[1], works, args, kwargs)
            future = submit(self, rut_trace.run_job, told, function, *args, **kwargs)
            future._trace = told and told[0]
        else:
            future = submit(self, function, *args, **kwargs)
        with _work_lock:
            work = _work.get(key) or _work.setdefault(key, _Work(self._max_workers, key[1]))
            work.total += 1
            line = _lines.setdefault(self, _Line())
            line.given += 1
            row = [line.given, time.perf_counter(), works or f'number {work.total}']
        run = future.set_running_or_notify_cancel

        def running():
            row[1] = time.perf_counter()
            return run()

        future.set_running_or_notify_cancel = running
        with _work_lock:
            if start := not _beating:
                _beating = True
        future.add_done_callback(functools.partial(_ready, key, work, line, row, isinstance(self, concurrent.futures.process.ProcessPoolExecutor)))
        if start:
            threading.Thread(target=_beat, name='progress', daemon=True).start()
        return future

    counted._in_job_log = True
    return counted


def kept(cache, name, inputs, hit, took=None):
    """A cache was asked for name. inputs: {what: value or digest} that decide; after a miss the report names the one that changed."""
    rut_trace.kept(cache, name, inputs, hit, took)


class Waiting:
    """A loop that waits says with this how long and for what, once that is longer than the setting jobLogWaitSeconds.

    what: 'a lock', 'memory', 'a core', ... why: text, or a function that finds it out only when it is said."""

    def __init__(self, what, counted=True):
        """counted: this thread does nothing else until end()."""
        self.what, self.began, self.told = what, time.monotonic(), 0.0
        cause = {'memory': 'memory', 'a core': 'core'}.get(what, 'lock')
        self.wait = rut_trace.Wait(cause, what) if counted else None

    def look(self, why='', **facts):
        """facts: numbers of what holds it back, for the report: need, promised and used (bytes), jobs (that run now).
        Of several looks the one counts at which most was promised and not used."""
        if facts and self.wait and (not self.wait.facts or facts.get('promised', 0) - facts.get('used', 0) > self.wait.facts.get('promised', 0) - self.wait.facts.get('used', 0)):
            self.wait.facts = facts
        if self.wait and not self.wait.holder and time.monotonic() - self.began >= 0.5:
            self.wait.holder = _because(why)[2:500] or 'not known'
        took, limit = time.monotonic() - self.began, waste_limits()['jobLogWaitSeconds']
        if active() and limit is not None and took >= max(limit, 2 * self.told):
            self.told = took
            write('waste', f'{self._who()}waits for {self.what} for {seconds(took)}' + _because(why))

    def end(self, why=''):
        if self.wait:
            self.wait.end()
        took = time.monotonic() - self.began
        if took >= 1:
            _measure('wait', took, self.what)
        if self.told:
            self.told = 0.0
            write('waste', f'{self._who()}waited for {self.what} for {seconds(took)}' + _because(why))
        return took

    @staticmethod
    def _who():
        items = _stack()
        return f'{items[-1].kind} "{items[-1].name}" ' if items else ''


def _because(why):
    try:
        why = why() if callable(why) else why
    except Exception as problem:  # a reason never fails the work
        why = f'the reason is not known: {problem}'
    return f': {why}' if why else ''


def holders(path):
    """The programs that have a file open, as text. Windows tells it through its restart manager."""
    if os.name != 'nt':
        return ''
    import ctypes
    from ctypes import wintypes

    class Row(ctypes.Structure):
        _fields_ = [('pid', wintypes.DWORD), ('began', wintypes.FILETIME), ('name', ctypes.c_wchar * 256), ('service', ctypes.c_wchar * 64),
                    ('kind', ctypes.c_int), ('status', wintypes.DWORD), ('session', wintypes.DWORD), ('restarts', wintypes.BOOL)]

    manager, session = ctypes.WinDLL('rstrtmgr'), wintypes.DWORD()
    if code := manager.RmStartSession(ctypes.byref(session), 0, ctypes.create_unicode_buffer(33)):
        return f'Windows does not tell who holds it (error {code})'
    try:
        files = (wintypes.LPCWSTR * 1)(os.path.abspath(path))
        needed, room, reason = wintypes.UINT(), wintypes.UINT(16), wintypes.DWORD()
        rows = (Row * room.value)()
        if code := manager.RmRegisterResources(session, 1, files, 0, None, 0, None) or manager.RmGetList(
                session, ctypes.byref(needed), ctypes.byref(room), rows, ctypes.byref(reason)):
            return f'Windows does not tell who holds it (error {code})'
        others = [f'process {row.pid}' + (f' ({row.name})' if row.name else '') for row in rows[: room.value] if row.pid != os.getpid()]
        return 'held by ' + ', '.join(others) if others else ''
    finally:
        manager.RmEndSession(session)


class _Line:
    """The jobs of a pool in their order, to know when a free worker took one."""

    def __init__(self):
        self.given, self.ended = 0, []


_lines = weakref.WeakKeyDictionary()


def _named(value):
    """What a job works on, from what it was given."""
    if isinstance(value, (pathlib.PurePath, os.DirEntry)):
        return value.name
    if isinstance(value, str) and value:
        return Path(value).name[:120] if len(value) < 1000 else None
    if isinstance(value, (tuple, list)) and value:
        return next(filter(None, map(_named, value[:4])), None)
    if isinstance(value, dict):
        return next((_named(value[key]) for key in ('name', 'path', 'source', 'id') if isinstance(value.get(key), (str, pathlib.PurePath, os.DirEntry))), None)
    return None


def _ready(key, work, line, row, waits, future):
    now = time.perf_counter()
    with _work_lock:
        if waits:
            # A pool of processes calls a job running while it still waits for a worker: that one came free later.
            at = row[0] - work.pool - 1
            if 0 <= at < len(line.ended):
                row[1] = max(row[1], line.ended[at])
            line.ended.append(now)
        if not future.cancelled() and active():
            _times.setdefault(key[1], Times()).add(now - row[1], _clean(row[2]))
        work.done, work.moved = work.done + 1, time.monotonic()
        work.failed += not future.cancelled() and future.exception() is not None
        if work.done == work.total:
            _work.pop(key, None)


_hook_pools()


def call(command, **options):
    """subprocess.call for a program that writes to our stdout and stderr: its text is passed on and is in the log too."""
    if not active():
        return subprocess.call(command, **options)
    options.update(stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    def relay(source, target):
        out = getattr(target, 'buffer', None)
        for line in source:
            text = line.decode('utf-8', 'replace').rstrip()
            if text and not is_data(text):
                write('out', text, process.pid, visible=False)
            if out:
                out.write(line)
                out.flush()
            else:
                with quiet():
                    target.write(text + '\n')

    with subprocess.Popen(command, **options) as process:
        errors = threading.Thread(target=relay, args=(process.stderr, sys.stderr))
        errors.start()
        relay(process.stdout, sys.stdout)
        errors.join()
    return process.returncode


# ---------------------------------------------------------------- processes


class _Processes:
    """The processes of this job: this one and all it starts, also those a program starts itself."""

    def __init__(self):
        import ctypes
        from ctypes import wintypes

        self.ct, self.wt = ctypes, wintypes
        self.k = k = ctypes.WinDLL('kernel32', use_last_error=True)
        for name, result, arguments in (
            ('CreateJobObjectW', wintypes.HANDLE, [ctypes.c_void_p, wintypes.LPCWSTR]),
            ('AssignProcessToJobObject', wintypes.BOOL, [wintypes.HANDLE, wintypes.HANDLE]),
            ('GetCurrentProcess', wintypes.HANDLE, []),
            ('QueryInformationJobObject', wintypes.BOOL, [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD, ctypes.c_void_p]),
            ('OpenProcess', wintypes.HANDLE, [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]),
            ('CloseHandle', wintypes.BOOL, [wintypes.HANDLE]),
            ('GetExitCodeProcess', wintypes.BOOL, [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]),
            ('GetProcessTimes', wintypes.BOOL, [wintypes.HANDLE] + [ctypes.POINTER(ctypes.c_uint64)] * 4),
            ('GetProcessIoCounters', wintypes.BOOL, [wintypes.HANDLE, ctypes.c_void_p]),
            ('K32GetProcessMemoryInfo', wintypes.BOOL, [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD]),
            ('QueryFullProcessImageNameW', wintypes.BOOL, [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)]),
        ):
            function = getattr(k, name)
            function.restype, function.argtypes = result, arguments
        self.open = {}  # pid: handle, kept so that a number that is used again is not mixed up, and for the exit code
        self.names, self.memory, self.io = {}, {}, {}
        self.job = None

    def begin(self):
        job = self.k.CreateJobObjectW(None, None)
        if job and self.k.AssignProcessToJobObject(job, self.k.GetCurrentProcess()):
            self.job = job

    def cpu(self):
        """CPU seconds of all processes of this job, also of those that came and went between 2 looks. None without a job object."""
        row = (self.ct.c_uint64 * 6)()
        if self.job and self.k.QueryInformationJobObject(self.job, 1, row, self.ct.sizeof(row), None):
            return (row[0] + row[1]) / 1e7
        return None

    def bytes(self):
        """Bytes read and written by all processes of this job so far, also by those that are gone."""
        row = (self.ct.c_uint64 * 12)()
        if self.job and self.k.QueryInformationJobObject(self.job, 8, row, self.ct.sizeof(row), None):
            return row[9], row[10]
        return None, None

    def handle(self, pid):
        if pid not in self.open and (handle := self.k.OpenProcess(0x1000, False, pid)):
            self.open[pid] = handle
            size = self.wt.DWORD(32768)
            text = self.ct.create_unicode_buffer(size.value)
            self.k.QueryFullProcessImageNameW(handle, 0, text, self.ct.byref(size))
            self.names[pid] = Path(text.value).name or 'program'
        return self.open.get(pid)

    def pids(self):
        if not self.job:
            return [os.getpid()]
        room = 256
        while True:
            data = (self.ct.c_uint64 * (room + 1))()
            fine = self.k.QueryInformationJobObject(self.job, 3, data, self.ct.sizeof(data), None)
            listed, given = data[0] & 0xFFFFFFFF, data[0] >> 32
            if fine and given >= listed:
                return list(data[1 : given + 1])
            if not fine and self.ct.get_last_error() != 234:
                return [os.getpid()]
            room = max(listed, room) * 2

    def used(self, pid):
        """(CPU seconds, bytes read and written) of a process, or None when it is gone."""
        if not (handle := self.handle(pid)):
            return None
        made, ended, kernel, user = (self.ct.c_uint64() for _ in range(4))
        counters = (self.ct.c_uint64 * 6)()
        if not self.k.GetProcessTimes(handle, *map(self.ct.byref, (made, ended, kernel, user))):
            return None
        self.k.GetProcessIoCounters(handle, counters)
        memory = (self.ct.c_uint64 * 10)(72)
        self.k.K32GetProcessMemoryInfo(handle, memory, 72)
        self.memory[pid], self.io[pid] = memory[7], (counters[3], counters[4])  # committed now; read and written
        return (kernel.value + user.value) / 1e7, counters[3] + counters[4]

    def gone(self, pid):
        """The exit code of a process that ended; its handle is closed."""
        handle = self.open.pop(pid, None)
        if not handle:
            return None
        code = self.wt.DWORD()
        self.k.GetExitCodeProcess(handle, self.ct.byref(code))
        self.k.CloseHandle(handle)
        return code.value

    def birth(self, pid):
        """When the process began, or None when there is no such process now."""
        handle = self.k.OpenProcess(0x1000, False, pid)
        if not handle:
            return None
        try:
            made, ended, kernel, user = (self.ct.c_uint64() for _ in range(4))
            code = self.wt.DWORD()
            if not self.k.GetProcessTimes(handle, *map(self.ct.byref, (made, ended, kernel, user))):
                return None
            self.k.GetExitCodeProcess(handle, self.ct.byref(code))
            return made.value if code.value == 259 else None
        finally:
            self.k.CloseHandle(handle)


# ---------------------------------------------------------------- the state of a job, read from its log


class State:
    """What the lines of a log say: the step, running items, failures and measured times."""

    def __init__(self):
        self.steps = {}  # process: name, total, done and start of its step, the newest last
        self.items, self.failed, self.kinds, self.parents, self.programs = {}, [], {}, {}, {}
        self.begun = {}  # pid: when that program was started
        self.finished = self.lines = 0
        self.times = {}
        self.again = {}  # (type, name) of each step, item and program: how often it ran, seconds, the longest of them
        self.last = {}  # pid: when it last wrote something
        self.text = self.error = ''
        self._rest = b''

    def feed(self, data, now=None):
        *lines, self._rest = (self._rest + data).split(b'\n')
        for line in lines:
            self.line(line.decode('utf-8', 'replace'), now)

    def line(self, line, now=None):
        parts = line.rstrip('\r').split('\t', 3)
        if len(parts) != 4 or not parts[2].isdigit():
            return
        stamp, mark, pid, text = parts
        pid = int(pid)
        try:
            at = time.mktime(time.strptime(stamp[:19], '%Y-%m-%d %H:%M:%S')) + int(stamp[20:23] or 0) / 1000
        except ValueError:
            at = now or time.time()
        self.lines += 1
        if mark in ('still', 'slow', 'moves', 'beat', 'time', 'use', 'waste'):
            return
        self.last[pid], self.text = at, text
        if mark == 'error' and text[:1].strip():
            self.error = text  # The last line of a trace that is not indented says what went wrong.
        if mark == 'step':
            found = re.match(r'"([^"]*)"(?: (\d+))?(?: ready (\d+))?', text)
            if found and found[3] and self.steps.get(pid, {}).get('name') == found[1]:
                self.steps[pid]['done'] = max(self.steps[pid]['done'], int(found[3]))
            elif found:
                self.end_step(pid, at)
                self.steps[pid] = {'name': found[1], 'total': int(found[2]) if found[2] else None, 'done': 0, 'at': at}
        elif mark in ('start', 'done', 'fail', 'lost'):
            self._item(mark, pid, text, at)
        elif mark == 'worker':
            self.parents[pid] = int(text.rsplit(' ', 1)[1]) if text.rsplit(' ', 1)[-1].isdigit() else None
        elif mark == 'run':
            words = text.split(' ', 2)
            if len(words) > 2 and words[1].isdigit():
                self.parents[int(words[1])] = pid
                self.programs[int(words[1])] = words[2]
                self.begun[int(words[1])] = at
        elif mark == 'exit':
            words = text.split(' ', 2)
            if len(words) > 1 and words[1].isdigit():
                if command := self.programs.pop(int(words[1]), None):
                    self.ran('program', command, at - self.begun.pop(int(words[1]), at))
                if len(self.steps) > 1:
                    self.steps.pop(int(words[1]), None)  # The step of the process that waited for it goes on.

    def add_times(self, rows):
        for kind, row in rows.items():
            self.times.setdefault(kind, Times()).merge(row)

    def end_step(self, pid, at):
        if step := self.steps.pop(pid, None):
            self.times.setdefault('step', Times()).add(max(0.0, at - step['at']), step['name'])
            self.ran('step', step['name'], at - step['at'])

    def ran(self, kind, name, took):
        row = self.again.setdefault((kind, name), [0, 0.0, 0.0])
        row[0] += 1
        row[1] += max(0.0, took)
        row[2] = max(row[2], took)

    def _item(self, mark, pid, text, at):
        found = _ITEM.match(text)
        if not found:
            return
        kind, name = found['kind'], found['name']
        key = pid, kind, name
        row = self.kinds.setdefault(kind, {'running': 0, 'done': 0, 'failed': 0, 'seconds': 0.0, 'slowest': 0.0})
        if mark == 'start':
            self.items.setdefault(key, []).append({'kind': kind, 'name': name, 'pid': pid, 'at': at, 'counted': bool(found['n'])})
            row['running'] += 1
            return
        begun = self.items.get(key)
        took = 0.0
        if begun:
            took = max(0.0, at - begun.pop()['at'])
            row['running'] -= 1
            if not begun:
                del self.items[key]
        if mark == 'done':
            self.finished += 1
            row['done'] += 1
            row['seconds'] += took
            row['slowest'] = max(row['slowest'], took)
            self.times.setdefault(kind, Times()).add(took, name)
            self.ran(kind, name, took)
        else:
            row['failed'] += 1
            self.failed.append({'kind': kind, 'name': name, 'pid': pid, 'error': re.sub(r'^\([^)]*\) ?', '', found['rest'] or '')})
        if found['n'] and pid in self.steps:
            self.steps[pid]['done'] += 1

    def _now(self, what):
        return next(reversed(self.steps.values()))[what] if self.steps else None

    step = property(lambda self: self._now('name') or '')
    total = property(lambda self: self._now('total'))
    done = property(lambda self: self._now('done') or 0)
    step_at = property(lambda self: self._now('at'))

    def running(self):
        """The items at work, the longest first."""
        return sorted((row for rows in self.items.values() for row in rows), key=lambda row: row['at'])

    def remaining(self, now):
        """Seconds for the rest of this step at the measured pace, or None when nothing is measured yet."""
        if not self.total or not self.done or self.step_at is None:
            return None
        return max(0, self.total - self.done) * (now - self.step_at) / self.done

    def above(self, pid):
        seen = []
        while pid and pid not in seen:
            seen.append(pid)
            pid = self.parents.get(pid)
        return seen


def _title(tool, args):
    """What the job is called in lists: its words, with files by their name. The first line of the log has the whole command."""
    words = list(itertools.takewhile(lambda arg: not arg.startswith('-'), args))
    if '--name' in args[:-1]:
        words.append(args[args.index('--name') + 1])
    return ' '.join([tool, *(re.split(r'[\\/]', word.rstrip('\\/'))[-1] for word in words)])


class _Cores:
    """How many cores each step kept busy: 1 number per look, so that a step on 1 core shows by itself."""

    def __init__(self):
        self.step, self.rows, self.before = None, [], None  # rows: seconds and cores of each look of this step
        self.steps = {}  # step: its rows of all times it ran

    def look(self, step, now, cpu):
        """The line about the step that ended, if one did."""
        line = None
        if step != self.step:
            line = self.end()
            self.step = step
        if cpu is not None:
            if self.before and now > self.before[0]:
                took = now - self.before[0]
                self.rows.append((took, max(0.0, cpu - self.before[1]) / took))
            self.before = now, cpu
        return line

    def end(self):
        rows, self.rows = self.rows, []
        if not rows:
            return None
        self.steps.setdefault(self.step or 'start', []).extend(rows)
        row = self.summary(rows)
        return (f'step "{self.step or "start"}": {seconds(row["seconds"])}, {row["cores"]:.1f} of {os.cpu_count()} cores used, '
                f'standard deviation {row["deviation"]:.1f}, {seconds(row["one_core_seconds"])} of it on 1 core')

    @staticmethod
    def summary(rows):
        total = sum(took for took, _ in rows)
        mean = sum(took * cores for took, cores in rows) / total
        return {
            'seconds': round(total, 1),
            'cores': round(mean, 2),
            'deviation': round((sum(took * (cores - mean) ** 2 for took, cores in rows) / total) ** 0.5, 2),
            # Busy, but with no more than 1 thread and the helpers beside it.
            'one_core_seconds': round(sum(took for took, cores in rows if 0.5 <= cores < 1.5), 1),
        }

    def all(self):
        return {step: self.summary(rows) for step, rows in self.steps.items()}


def by_time(cores):
    """All steps, the longest first, with the cores they used: text for the end of the log."""
    rows = sorted(cores.items(), key=lambda row: -row[1]['seconds'])
    total = sum(row['seconds'] for _, row in rows) or 1
    for name, row in rows:
        yield f'by time: {seconds(row["seconds"])} ({100 * row["seconds"] / total:.0f}%), {row["cores"]:.1f} cores on average, step "{name}"'


class _Waste:
    """What a look at the job finds: few cores busy for long, the same work again, and a program that is waited for and does nothing.

    Each is said once and then at double the time. Nothing is judged while a program of the setting jobLogFollows is part
    of the job, or the job itself is one: such a job follows what somebody else does."""

    def __init__(self, tool):
        self.limits, self.tool, self.found = waste_limits(), tool, []
        self.leaders, self.following = {str(name).casefold() for name in self.limits['jobLogFollows'] or ()}, False
        self.window, self.took, self.busy = collections.deque(), 0.0, 0.0  # the latest looks: seconds, cores, step
        self.low, self.told = 0.0, {}  # seconds since few cores are busy; what was said at how many seconds

    def say(self, key, value, line, last=False):
        """line: a function, so that the text costs something only when it is written. last: the final number is said too."""
        told = self.told.get(key, 0.0)
        if value < 2 * told and not (last and value > 1.01 * told):
            return
        self.told[key] = value
        text = line()
        self.found = [row for row in self.found if row['key'] != key] + [{'key': key, 'seconds': round(value, 1), 'text': text}]
        write('waste', text)

    def follows(self, names):
        rows = self.leaders
        self.following = self.following or self.tool.casefold() in rows or any(name.casefold() in rows for name in names)
        return self.following

    def cores(self, row, step, doing):
        few, span = self.limits['jobLogFewCores'], self.limits['jobLogFewCoresSeconds']
        if few is None or span is None or not row:
            return
        took, cores = row
        self.window.append((took, cores, step or 'start'))
        self.took, self.busy = self.took + took, self.busy + took * cores
        while self.window and self.took - self.window[0][0] >= span:
            old = self.window.popleft()
            self.took, self.busy = self.took - old[0], self.busy - old[0] * old[1]
        if self.took < span or self.busy / self.took >= few:
            if self.low:
                self.low = 0.0
                self.told.pop('cores', None)
            return
        self.low = self.low + took if self.low else self.took

        def line():
            spent = collections.Counter()
            for one, _, name in self.window:
                spent[name] += one
            where = ', '.join(f'step "{name}"' + (f' ({seconds(one)})' if len(spent) > 1 else '') for name, one in spent.most_common(3))
            return (f'fewer than {few:g} cores busy for {seconds(self.low)}, {self.busy / self.took:.1f} of {os.cpu_count()} on average '
                    f'in the last {seconds(self.took)}: {where}{doing()}')

        self.say('cores', self.low, line)

    def repeats(self, again, last=False):
        if (limit := self.limits['jobLogRepeatSeconds']) is None:
            return
        for (kind, name), (count, total, longest) in again.items():
            if count > 1 and total - longest >= limit:
                self.say(f'{kind} {name}', total - longest, lambda: (
                    f'{kind} "{name}" ran {count} times, {seconds(total)} together, {seconds(total - longest)} more than the longest of them'), last)

    def idle(self, programs, calm):
        if (limit := self.limits['jobLogWaitSeconds']) is None:
            return
        for pid, command in programs.items():
            if (still := calm(pid)) >= limit:
                self.say(f'process {pid}', still, lambda: f'waits for process {pid}, which has done nothing for {seconds(still)}: {command}')


class _Owner:
    def __init__(self, tool, args):
        self.began, self.clock = time.time(), time.monotonic()
        self.id = time.strftime('%Y%m%d-%H%M%S', time.localtime(self.began)) + f'-{re.sub(r"[^A-Za-z0-9_-]", "_", tool)}-{os.getpid()}'
        self.folder, self.tool = folder() / self.id, tool
        self.title = _clean(_title(tool, args))
        self.waiting, self.shown, self.finished = [], False, None
        self.state, self.at, self.message = State(), 0, None
        self.processes, self.cores, self.waste = _Processes(), _Cores(), _Waste(tool)
        self.birth = self.processes.birth(os.getpid())
        self.marks, self.moved, self.dead, self.looked, self.beats = {}, {}, {}, {}, 0
        self.move, self.reported, self.slow, self.quiet = time.time(), 0.0, {}, {}
        self.stop = threading.Event()
        self.thread = threading.Thread(target=self.run, name='job-log', daemon=True)

    def show(self):
        """This is a job worth a log: write what has waited."""
        self.shown = True
        waiting, self.waiting = b''.join(self.waiting), []
        global _handle, _folder
        try:
            self.folder.mkdir(parents=True, exist_ok=True)
            _handle, _folder = _open(self.folder / LOG), str(self.folder)
            os.write(_handle, waiting)
        except OSError:
            pass

    # The owner's looks

    def run(self):
        with contextlib.suppress(OSError):
            self.processes.begin()
        looks = 0
        while not self.stop.wait(LOOK):
            looks += 1
            if looks == 1:  # a command that is shorter does not wait for the logs of all earlier jobs to be looked at
                with contextlib.suppress(Exception):
                    clear(self.stop.is_set)
            if not self.shown and (looks >= 2 or (self.folder / LOG).exists()):
                with _write_lock:
                    if not self.shown:
                        self.show()
            try:
                self.look()
            except Exception as problem:  # The look at a job never stops the job.
                if self.message != (text := f'the look at the job failed: {problem!r}'):
                    self.message = text
                    write('warn', text)

    def glance(self):
        """The counters of the whole job at this moment, so that a step that is shorter than a look has its own numbers."""
        with contextlib.suppress(OSError, AttributeError):
            read, wrote = self.processes.bytes()
            rut_trace.look(c=self.processes.cpu(), r=read, z=wrote)

    def look(self):
        now = time.time()
        pids, me = self.processes.pids(), os.getpid()
        beats, traced = _beats, self.traced(pids)
        entered = self.processes.used(me)
        self.read(now)
        if line := self.cores.look(self.state.step, now, self.processes.cpu()):
            write('use', line)
        found = {pid: entered if pid == me else self.processes.used(pid) for pid in pids}
        after, said = self.traced(pids), _beats
        for pid, used in found.items():
            if used is None:
                continue
            before, own = self.marks.get(pid), traced.get(pid, 0)
            if before and (own != after.get(pid, 0) or pid == me and said != beats):
                continue  # Its trace or a line about its pools was written during this look: the next look counts both together.
            used = used[0], used[1] - own  # What a process writes about itself is no work: a stuck one does that too.
            if pid == me and beats != self.beats:
                self.beats = beats
                if before:
                    self.marks[pid] = before = before[0], used[1], before[2]
            if before is None:
                self.marks[pid], self.moved[pid] = (*used, now), now
                continue
            cpu, transferred = used[0] - before[0], used[1] - before[1]
            if transferred > 0 or cpu >= max(TICK, BUSY * (now - before[2])):
                self.marks[pid], self.moved[pid] = (*used, now), now
        for pid, at in self.state.last.items():
            self.moved[pid] = max(self.moved.get(pid, 0), at)
        self.ended(set(pids), now)
        self.judge(pids, now)
        self.lost_time(now)
        self.beat(now)
        if self.shown:
            self.status(now)
        total, seen = self.processes.cpu(), {}
        for pid in pids:
            before, io = self.looked.get(pid, (0.0, 0, 0)), self.processes.io.get(pid, (0, 0))
            if (mark := self.marks.get(pid)) and mark[0] - before[0] >= TICK:
                seen[pid] = [round(mark[0] - before[0], 2), self.processes.memory.get(pid, 0) >> 20, io[0] - before[1], io[1] - before[2]]
                self.looked[pid] = (mark[0], *io)
        read, wrote = self.processes.bytes()
        rut_trace.look(c=total, m=sum(self.processes.memory.get(pid, 0) for pid in pids) >> 20, r=read, z=wrote, p=seen)
        # What this look itself used is not work of the job.
        left, mark = self.processes.used(me), self.marks[me]
        self.marks[me] = (mark[0] + left[0] - entered[0], mark[1] + left[1] - entered[1], mark[2])

    def traced(self, pids):
        """{process: bytes of its trace}. Asked of the files themselves: a folder's list learns a new size only when the file is closed."""
        sizes = {}
        with contextlib.suppress(OSError), os.scandir(self.folder / rut_trace.FOLDER) as files:
            for file in files:
                pid = file.name.split('-')[0]
                if pid.isdigit() and int(pid) in pids:
                    sizes[int(pid)] = sizes.get(int(pid), 0) + os.stat(file.path).st_size
        return sizes

    def read(self, now):
        if not self.shown:
            return
        with contextlib.suppress(OSError), (self.folder / LOG).open('rb') as log:
            log.seek(self.at)
            data = log.read()
            self.at += len(data)
            self.state.feed(data, now)

    def ended(self, pids, now):
        """Processes that are gone. 1 that had an item at work died: say so, and who still waits for it."""
        for pid in [p for p in self.processes.open if p not in pids]:
            self.dead[pid] = [self.processes.gone(pid), now, 0]
            self.marks.pop(pid, None)
        for pid in {row['pid'] for row in self.state.running()} - pids - self.dead.keys():
            if self.processes.birth(pid) is None:  # Came and went between 2 looks.
                self.dead[pid] = [None, now, 0]
        for pid, row in list(self.dead.items()):
            row[2] += 1
            if row[2] < 2:
                continue  # Its last lines may still be on their way.
            code, at, _ = self.dead.pop(pid)
            for lost in [r for rows in self.state.items.values() for r in rows if r['pid'] == pid]:
                above = [p for p in self.state.above(pid)[1:] if p in pids]
                waits = f'; process {above[0]} started it and still runs' if above else ''
                write(
                    'lost',
                    f'{lost["kind"]} "{lost["name"]}" process {pid} ({self.processes.names.get(pid, "program")}) died '
                    + ('' if code is None else f'with exit code {code} (0x{code:08X}) ')
                    + f'while it worked on this{waits}',
                    pid,
                )
            self.moved.pop(pid, None)

    def judge(self, pids, now):
        """Moves, is slow or is still? Measured on the processes, and told when it changes."""
        alive = [pid for pid in pids if pid in self.moved]
        last = self.latest = max([self.latest, *self.moved.values()])  # A process that is gone moved the job too.
        quiet = now - last
        if last > self.move:
            gap = last - self.move
            if self.reported:
                write('moves', f'the job moves again after {seconds(gap)}')
                self.reported = 0.0
            self.move = last
        limit = max(QUIET_LOOKS * LOOK, 2 * self.reported)
        self.still = quiet if quiet >= QUIET_LOOKS * LOOK else 0.0
        items = self.state.running()
        if quiet >= limit:
            self.reported = quiet
            inner = [f'{r["kind"]} "{r["name"]}" in process {r["pid"]}, begun {seconds(now - r["at"])} ago' for r in items]
            where = '; '.join(reversed(inner)) or f'step "{self.state.step or "start"}"'
            others = ', '.join(f'{pid} {self.processes.names.get(pid, "")}' for pid in alive)
            write('still', f'nothing has moved for {seconds(quiet)} (no lines, no bytes, no CPU time): {where}. Open processes: {others}')
        below = {}
        for pid in alive:
            for above in self.state.above(pid):
                below[above] = max(below.get(above, 0), self.moved[pid])
        for row in items:
            key = row['pid'], row['kind'], row['name'], row['at']
            age, row['still'] = now - row['at'], 0.0
            calm = now - max(below.get(row['pid'], now), row['at'])
            if calm >= QUIET_LOOKS * LOOK:
                row['still'] = calm
            measured = self.state.kinds[row['kind']]
            if row['still'] and not self.still:
                if calm >= max(QUIET_LOOKS * LOOK, 2 * self.quiet.get(key, 0)):
                    self.quiet[key] = calm
                    write('still', f'{row["kind"]} "{row["name"]}" has not moved for {seconds(calm)} in process {row["pid"]}, other work goes on')
            elif not row['still'] and measured['done'] and age > QUIET_LOOKS * LOOK:
                row['slow'] = age > 2 * measured['slowest']
                if row['slow'] and age >= 2 * self.slow.get(key, 0):
                    self.slow[key] = age
                    used = self.processes.used(row['pid'])
                    write(
                        'slow',
                        f'{row["kind"]} "{row["name"]}" works for {seconds(age)}, the slowest of {measured["done"]} finished took '
                        f'{seconds(measured["slowest"])}; process {row["pid"]} still works'
                        + (f', {seconds(used[0])} of CPU time so far' if used else ''),
                    )
        self.items, self.alive = items, alive

    def lost_time(self, now):
        state, waste = self.state, self.waste
        if not self.shown or waste.follows([self.processes.names.get(pid, '') for pid in self.alive]):
            return

        def doing():
            rows = [f'{r["kind"]} "{r["name"]}" for {seconds(now - r["at"])}' for r in self.items[:3]]
            rows += [f'process {pid} {command}' for pid, command in list(state.programs.items())[:3]]
            return '. At work: ' + '; '.join(rows) if rows else ''

        def calm(pid):
            """Seconds without a movement of a program, all that it started, and all whose origin is not known."""
            return now - max(below[pid], unknown) if pid in below else 0.0

        below, unknown = {}, 0.0
        for one in self.alive:
            for above in state.above(one):
                below[above] = max(below.get(above, 0.0), self.moved[one])
            if one != os.getpid() and one not in state.parents:
                unknown = max(unknown, self.moved[one])
        rows = self.cores.rows
        waste.cores(rows[-1] if rows else None, state.step, doing)
        waste.repeats(state.again)
        waste.idle(state.programs, calm)

    latest, still, items, alive = 0.0, 0.0, (), ()
    beaten = 0.0

    def beat(self, now):
        """Work that writes nothing itself: say what is at work and how busy the processes are."""
        used = {pid: self.marks[pid][0] for pid in self.alive if pid in self.marks}
        if not self.shown or self.still or now - max([self.beaten, self.began, *self.state.last.values()]) < 2 * BEAT:
            return
        before, self.beaten = self.beat_marks, now
        self.beat_marks = now, used
        state = self.state
        step = f'step "{state.step or "start"}"' + (f' {state.done}/{state.total}' if state.total else '')
        rows = [f'{r["kind"]} "{r["name"]}" for {seconds(now - r["at"])}' for r in self.items]
        more = f' and {len(rows) - 3} more' if len(rows) > 3 else ''
        spent = sum(max(0, value - before[1].get(pid, value)) for pid, value in used.items()) / (now - before[0]) if before[0] else None
        busy = '' if spent is None else f', {spent:.1f} cores busy'
        write('beat', f'{step} works' + (': ' + '; '.join(rows[:3]) + more if rows else '') + f'. {len(self.alive)} processes{busy}')

    beat_marks = 0.0, {}

    def status(self, now, last=False):
        state = self.state
        running = [
            {
                'kind': r['kind'],
                'name': r['name'],
                'pid': r['pid'],
                'seconds': round(now - r['at'], 1),
                'state': 'still' if r.get('still') or self.still else 'slow' if r.get('slow') else 'working',
            }
            for r in self.items
        ]
        left = state.remaining(now)
        value = {
            'schema': SCHEMA,
            'id': self.id,
            'tool': self.tool,
            'title': self.title,
            'pid': os.getpid(),
            'birth': self.birth,
            'state': self.finished or ('still' if self.still else 'running'),
            'started': _stamp(self.began),
            'updated': _stamp(now),
            'updated_unix': round(now, 1),
            'seconds': round(time.monotonic() - self.clock, 1),
            'step': state.step,
            'done': state.done,
            'total': state.total,
            'remaining_seconds': None if left is None else round(left),
            'still_seconds': round(self.still, 1),
            'items': running,
            'cores': self.cores.all(),
            'waste': [{'seconds': row['seconds'], 'text': row['text']} for row in self.waste.found],
            'finished': state.finished,
            'failed': len(state.failed),
            'failures': state.failed,
            'kinds': {k: {**v, 'seconds': round(v['seconds'], 2), 'slowest': round(v['slowest'], 2)} for k, v in state.kinds.items()},
            'processes': [
                {
                    'pid': pid,
                    'name': self.processes.names.get(pid, ''),
                    'cpu_seconds': round(self.marks[pid][0], 1) if pid in self.marks else None,
                    'still_seconds': round(max(0, now - self.moved.get(pid, now)), 1),
                }
                for pid in self.alive
            ],
            'last': state.text,
            'error': self.error,
            'log': str(self.folder / LOG),
        }
        _atomic(self.folder / STATUS, value, last)

    error, said = None, ''

    def finish(self, result, problem=None):
        self.stop.set()
        if self.thread.is_alive():
            self.thread.join(timeout=10)
        failed = problem is not None or result not in (None, 0) and result not in _answers
        _answers.clear()
        if problem is not None and not getattr(problem, '_in_job_log', False):
            write('error', _whole(problem), visible=self.shown)
        now = time.time()
        if not self.shown:
            rut_trace.stop()
            return False
        with contextlib.suppress(OSError):
            for _ in range(2):  # A worker that died or moved again since the last look is in the log too.
                self.look()
        _flush()
        rut_trace.stop()
        self.read(now)
        if line := self.cores.end():
            write('use', line)
        for pid in list(self.state.steps)[:-1]:  # the last one of each process
            self.state.end_step(pid, now)
        for step in self.state.steps.values():  # the last of all stays the step of the job
            self.state.times.setdefault('step', Times()).add(max(0.0, now - step['at']), step['name'])
            self.state.ran('step', step['name'], now - step['at'])
        if not self.waste.follows(()):
            self.waste.repeats(self.state.again, last=True)
        for line in by_time(self.cores.all()):
            write('use', line)
        parts = self.folder / TIMES_PARTS
        with contextlib.suppress(OSError, ValueError, KeyError, TypeError):
            for line in parts.read_text(encoding='utf-8').splitlines():
                self.state.add_times(json.loads(line))
            parts.unlink()
        if times := self.state.times:
            for line in time_lines(times):
                write('time', line)
            _atomic(self.folder / TIMES, {kind: t.summary() for kind, t in times.items()}, last=True)
        try:
            import rut_trace_report

            if text := rut_trace_report.finish(self.folder):
                write('info', text)
        except Exception as problem:  # A report never fails a job.
            write('warn', f'there is no report of this job: {problem!r}')
        took = seconds(time.monotonic() - self.clock)
        self.finished = 'failed' if failed else 'done'
        if failed:
            # The item that failed for this reason. Others may only have been stopped because of it.
            said = _clean(str(problem)) if problem is not None else None
            where = next((x for x in self.state.failed if said is None or x.get('error') and x['error'] in said), None)
            # An exit code alone says nothing: the reason is the error of the item that failed first.
            self.error = _clean(str(problem) if problem is not None else (where or {}).get('error') or self.state.error or self.said or f'exit code {result}')
            at = f'{where["kind"]} "{where["name"]}": ' if where else f'step "{self.state.step}": ' if self.state.step else ''
            write('failed', f'the job failed after {took}. {at}{self.error} Log: {self.folder / LOG}')
        else:
            write('ended', f'the job is done after {took}, {self.state.finished} items, {len(self.state.failed)} failed')
        self.read(now)
        self.still, self.items, self.alive = 0.0, [], []
        self.status(now, last=True)
        return failed


def _atomic(path, value, last=False):
    """Readers see the old or the new file. Windows refuses for a moment while somebody reads: the next look writes it.
    last: nothing is written after this one, so it waits for the reader."""
    staged = path.with_name(f'{path.name}.{os.getpid()}')
    try:
        staged.write_text(json.dumps(value, indent=1), encoding='utf-8')
        rut_scratch.replace(staged, path, **({} if last else {'patience': 0.2}))
        return True
    except OSError:
        with contextlib.suppress(OSError):
            staged.unlink(missing_ok=True)
    return False


@contextlib.contextmanager
def job(tool, args=(), listed=False):
    """This process works on a job. The first one owns the log; a nested one writes to the log it was given.
    listed: in the list from its start; else only when it takes a while or reports items."""
    global _owner, _handle, _folder
    if _owner is not None:  # a worker's main() called inside the same process
        yield
        return
    nested = bool(os.environ.get(VARIABLE))
    streams = sys.stdout, sys.stderr
    owner = None
    try:
        if not nested:
            owner = _owner = _Owner(tool, [str(a) for a in args])
            os.environ[VARIABLE] = str(owner.folder)
            rut_trace.start(owner.folder, tool, lambda: owner.shown)
        _hook_programs()
        write('job', _clean(' '.join([tool, *map(str, args)])), visible=listed)
        sys.stdout, sys.stderr = _Tee(sys.stdout, 'out'), _Tee(sys.stderr, 'out')
        if owner:
            owner.thread.start()
    except OSError:
        pass
    result = {'code': None}
    problem = None
    try:
        yield result
    except SystemExit as leaving:
        result['code'] = leaving.code
        raise
    except BaseException as caught:
        problem = caught
        if nested and not getattr(caught, '_in_job_log', False):
            write('error', _whole(caught), visible=False)
        raise
    finally:
        out, err = sys.stdout, sys.stderr
        if isinstance(out, _Tee):
            sys.stdout = streams[0]
        if isinstance(err, _Tee):
            sys.stderr = streams[1]
        if owner:
            # A command that catches its own error prints it and leaves with a code.
            owner.said = ' '.join(getattr(err, 'said', '').split())
            try:
                if owner.finish(result['code'], problem):
                    print(f'Log: {owner.folder / LOG}', file=sys.stderr)
            finally:
                os.environ.pop(VARIABLE, None)
                with _write_lock:
                    if _handle is not None:
                        os.close(_handle)
                    _owner = _handle = _folder = None


# ---------------------------------------------------------------- earlier jobs


def read(path, gone=False):
    """The status of a job as it is now. A job whose process is gone without an end has crashed, unless the user stopped it.
    gone: its process was seen to be gone before this look."""
    path = Path(path)
    try:
        value = json.loads((path / STATUS).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        if not (path / LOG).is_file():
            return None
        # It ended before the first status: everything is in the log.
        found = re.fullmatch(r'(\d{8}-\d{6})-(.+)-(\d+)', path.name)
        if not found:
            return None
        began = time.mktime(time.strptime(found[1], '%Y%m%d-%H%M%S'))
        value = {'schema': SCHEMA, 'id': path.name, 'tool': found[2], 'title': found[2], 'pid': int(found[3]), 'birth': None,
                 'state': 'running', 'started': _stamp(began), 'updated_unix': began, 'seconds': 0, 'log': str(path / LOG),
                 'failures': [], 'failed': 0, 'items': [], 'step': '', 'done': 0, 'total': None, 'remaining_seconds': None,
                 'still_seconds': 0, 'error': None}
    if value['state'] in ('running', 'still'):
        birth = _Processes().birth(value['pid'])
        if birth is None or value.get('birth') not in (None, birth):
            if not gone:  # it wrote its end before it left: what was read while it still ran says nothing about that
                return read(path, gone=True)
            state = State()
            with contextlib.suppress(OSError):
                state.feed((path / LOG).read_bytes())
            running = state.running()
            where = '; '.join(f'{r["kind"]} "{r["name"]}" in process {r["pid"]}' for r in reversed(running)) or f'step "{state.step}"'
            stopped = (path / CANCELLED).is_file()
            value.update(state='cancelled' if stopped else 'crashed',
                         error=None if stopped else f'The program closed before the job was finished. It was working on {where}',
                         failures=state.failed, failed=len(state.failed), step=state.step, done=state.done, total=state.total)
        else:
            value['silent_seconds'] = round(max(0.0, time.time() - value['updated_unix']), 1)
    return value


def settle(path):
    """Write the end of a job that could not do it itself into its log and status."""
    value = read(path)
    if value and value['state'] in ('crashed', 'cancelled') and json.loads(_text(path / STATUS) or '{}').get('state') != value['state']:
        with contextlib.suppress(OSError):
            handle = _open(path / LOG)
            try:
                os.write(handle, f'{_stamp()}\t{value["state"]}\t{value["pid"]}\t{value["error"] or "the user stopped the job"}\n'.encode('utf-8', 'replace'))
            finally:
                os.close(handle)
        _atomic(path / STATUS, value, last=True)
    return value


def _text(path):
    try:
        return path.read_text(encoding='utf-8')
    except OSError:
        return ''


def _folders():
    try:
        return sorted((p for p in folder().iterdir() if p.is_dir() and re.fullmatch(r'\d{8}-\d{6}-.+-\d+', p.name)), reverse=True)
    except OSError:
        return []


@functools.lru_cache(maxsize=1)
def waste_limits():
    """From when on something is waste, from the settings, read once by each process; null switches that look off."""
    found = rule(WASTE)
    return {key: found.get(key) for key in WASTE}


def rule(keys=KEEP):
    """How long logs stay, from the settings; null keeps everything. keys: other settings of this log."""
    value = {}
    try:
        defaults = json.loads((rut_paths.ROOT / 'foundation/profiles/universal-settings-defaults.json').read_text(encoding='utf-8-sig'))
        value = {key: defaults['settings'][key]['default'] for key in keys}
        user = json.loads(_text(Path(os.environ.get('RUT_SETTINGS', rut_paths.WORKSPACE / 'universal-settings.json'))).lstrip('\ufeff') or '{}')
        value.update({key: user[key] for key in keys if key in user})
    except (OSError, ValueError, KeyError):
        pass
    return value


def clear(stopped=lambda: False):
    """Remove logs the rule no longer keeps, the oldest first. A log of a job that still runs always stays."""
    keep, total, removed = rule(), 0, 0
    days, megabytes = map(keep.get, KEEP)
    for path in _folders():
        if stopped():
            break
        value = settle(path)
        if value and value['state'] in ('running', 'still') or os.environ.get(VARIABLE) == str(path):
            continue
        size = sum(f.stat().st_size for f in path.rglob('*') if f.is_file())
        total += size
        old = days is not None and time.time() - path.stat().st_mtime > days * 86400
        if old or megabytes is not None and total > megabytes * 1024 * 1024:
            total -= size
            shutil.rmtree(path, ignore_errors=True)
            removed += 1
    return removed


def describe(value):
    """A job in a few lines."""
    took = seconds(value.get('seconds') or 0)
    count = f' {value["done"]} of {value["total"]}' if value.get('total') else ''
    left = value.get('remaining_seconds')
    state = {'still': 'stuck'}.get(value['state'], value['state'])
    head = f'{state:8} {value["id"]}  {took}'
    if value['state'] in ('running', 'still'):
        head += f'  step {value["step"] or "start"}{count}, {value["failed"]} failed, remaining {"unknown" if left is None else seconds(left)}'
        if value.get('silent_seconds', 0) > QUIET_LOOKS * LOOK:
            head += f', no report for {seconds(value["silent_seconds"])}'
    elif value.get('failed'):
        head += f'  {value["failed"]} failed'
    lines = [head]
    if value['state'] == 'still':
        lines.append(f'  nothing has moved for {seconds(value["still_seconds"])}')
    for row in value['items'] if value['state'] in ('running', 'still') else ():
        lines.append(f'  {row["state"]:7} {row["kind"]} "{row["name"]}" {seconds(row["seconds"])}, process {row["pid"]}')
    if value.get('error'):
        lines.append('  ' + str(value['error']).splitlines()[0])
    if value['state'] in ('failed', 'crashed', 'still'):
        lines.append(f'  log {value["log"]}')
    return '\n'.join(lines)


def build_job(state, request):
    """The job of a manifest editor's worker: a build is one, an edit of the list is not."""
    if request.get('action') not in ('build', 'change'):
        return contextlib.nullcontext()
    return _build(state)


@contextlib.contextmanager
def _build(state):
    with job('packing', ['build', str(state.get('name') or '')]):
        step('Pack')
        yield


def main(args):
    """jobs [ID] [--json] [--log] [--report] [--last N]: the running and the most recent jobs."""
    import argparse

    parser = argparse.ArgumentParser(prog='jobs', description='Status of running and recent jobs')
    parser.add_argument('id', nargs='?', help='only jobs whose name contains this, such as porting or a process id')
    parser.add_argument('--last', type=int, default=10, help='how many jobs that ended are listed')
    parser.add_argument('--log', action='store_true', help='print the log of the newest listed job')
    parser.add_argument('--json', action='store_true')
    parser.add_argument('--report', action='store_true', help='where the time of these jobs went and what to repair first, over all of them at once')
    parser.add_argument('--top', type=int, default=30, help='how many entries of each list of the report are shown; --json has all')
    wanted = parser.parse_args(args)
    if wanted.report:
        import rut_trace_report

        folders = [path for path in _folders() if not wanted.id or wanted.id in path.name][: wanted.last]
        value = rut_trace_report.together(folders)
        print(json.dumps(value, indent=1) if wanted.json else rut_trace_report.text_of_all(value, wanted.top))
        return 0
    rows, ended = [], 0
    for path in _folders():
        if wanted.id and wanted.id not in path.name:
            continue
        if ended >= wanted.last and time.time() - path.stat().st_mtime > 86400 * 7:
            break
        value = settle(path)
        if not value:
            continue
        if value['state'] not in ('running', 'still'):
            ended += 1
            if ended > wanted.last:
                continue
        rows.append(value)
    if wanted.log:
        if not rows:
            raise ValueError('There is no such job')
        sys.stdout.write(Path(rows[0]['log']).read_text(encoding='utf-8', errors='replace'))
    elif wanted.json:
        print(json.dumps(rows, indent=1))
    else:
        rows.sort(key=lambda row: row['state'] not in ('running', 'still'))
        print('\n'.join(map(describe, rows)) or 'No jobs yet')
    return 0


if active():  # a worker process of a job
    _hook_programs()
    rut_trace.start(os.environ[VARIABLE], Path(sys.argv[0] or 'python').name if sys.argv else 'python')

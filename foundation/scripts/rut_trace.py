"""The detail of the job log: where every second of a job went, kept as files in the folder of its log.

Every process of a job writes trace/<process>-<start>.jsonl: 1 JSON object per line, "k" says what it is. The report
(rut_trace_report.py) joins them. Nobody has to call anything here: steps, items, parts, pool jobs, threads, programs, waits,
files and hashes come from the hooks of rut_job_log and from install(). What a cache found is told with rut_job_log.kept().
C++ writes the same lines (foundation/job_log_trace.cpp).

Times are time.perf_counter(): on Windows 1 clock for all processes, also for std::chrono::steady_clock.
    head     process: pid, parent, command, and the time of day that belongs to a clock value
    s        a span, something with a start and an end: i its number, u what it is part of (for a job: who gave it), ty type,
             n name, w what it works on, a place in the code, t thread, b and e start and end, q when a job was given,
             c CPU seconds of its thread (of a program: of the whole program), x measured waits {cause: seconds}, g sampled
             ones, key its arguments, and for processes m most memory, r and z bytes read and written
    z        spans that are too short for a line each, added up: nothing is left out
    w        a wait of a thread: c cause, o what for, h who held it, d the span or program it waited for, a place
    f        what was done to a file: o read, write, append, copy or hash, n times, z bytes, s seconds, a {place: times}
    st, p    a stack by its number, and when a thread was seen in it
    look     once per second by the owner of the job: cores, memory and bytes of all processes
    kept     a question to a cache: hit or not, and its inputs
    own      what this recording itself cost, in seconds

Each thread collects for itself and no worker ever waits for another one here; 1 thread per process writes every FLUSH seconds."""

import _thread
import ast
import atexit
import builtins
import collections
import contextlib
import functools
import hashlib
import io
import json
import linecache
import os
import pathlib
import shutil
import sys
import threading
import time
import types
import zlib

FOLDER = 'trace'
FLUSH = 2.0  # seconds between 2 writes
SAMPLE = 0.05  # seconds between 2 looks at the stacks
GRACE = 0.1  # CPU seconds for the first looks, which learn the sources
SHARE = 1 / 300  # of the time that the looks may take; a slower look comes more rarely
SHORT = 0.005  # seconds: a shorter span is added up with its like
MANY = 2000  # after this many lines for spans, SHORT doubles for this process, and so on
MOMENT = 0.001  # seconds: a shorter wait is only added up
SMALL = 4096  # bytes: smaller hashes are only added up
LEAVES = 64  # values that are looked at to compare the arguments of 2 jobs

clock, thread_time = time.perf_counter, time.thread_time
on = False
_real_open, _real_sleep = io.open, time.sleep
_threads, _path, _tag = {}, None, ''
_out = collections.deque()  # finished lines; append and popleft need no lock
_step = None
_numbers = iter(range(1, 1 << 62)).__next__
_cost = [0.0, 0]  # seconds of this recording's own thread, lines written for spans
_stop = None  # held as long as the looks go on
_root = None
_ROOT = os.path.normcase(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))) + os.sep
_LIBRARY = os.path.normcase(os.path.dirname(os.__file__)) + os.sep
_OWN = {'rut_trace.py', 'rut_job_log.py', 'concurrency.py', 'core_account.py', 'job_memory.py', 'rut_file_lock.py'}


class _Thread:
    """What 1 thread collected."""

    __slots__ = ('id', 'name', 'stack', 'x', 'g', 'busy', 'files', 'sums', 'last', 'lock', 'seen', 'quiet', 'io', 'wait', 'spot')

    def __init__(self):
        self.id = threading.get_ident()
        self.name = next((t.name for t in threading.enumerate() if t.ident == self.id), '')
        self.stack, self.x, self.g = [], {}, {}
        self.busy = None  # the wait that is measured now
        self.files, self.sums, self.last = {}, {}, None
        self.lock, self.seen, self.quiet = None, {}, False
        self.spot = (None, 0, 0.0)  # where the looks saw it last, and since when
        self.wait = None  # the row of its last wait
        self.io = {}  # bytes read (r) and written (z)


class _Local(threading.local):
    def __init__(self):
        self.me = _Thread()
        _threads[self.me.id] = self.me


_local = _Local()


# ---------------------------------------------------------------- places in the code


@functools.lru_cache(None)
def _ours(name):
    """Whether a file is code whose place helps: not Python's own library and not the log itself."""
    full = os.path.normcase(os.path.abspath(name))
    return not (name.startswith('<') or full.startswith(_LIBRARY) or os.path.basename(full) in _OWN)


@functools.lru_cache(None)
def _shared(name):
    return os.path.normcase(os.path.abspath(name)).startswith(_ROOT) and os.path.basename(name) not in ('rut_trace.py', 'rut_job_log.py')


@functools.lru_cache(None)
def _short(name):
    full = os.path.abspath(name)
    return full[len(_ROOT):].replace('\\', '/') if os.path.normcase(full).startswith(_ROOT) else full.replace('\\', '/')


def place(frame=None):
    """file:line (function) of the code that called."""
    frame = frame or sys._getframe(1)
    shared = ''  # the code all jobs share, when nothing else called: a helper that waits for a core
    while frame:
        code = frame.f_code
        if _ours(code.co_filename):
            return _text_of(code, frame.f_lineno)
        if not shared and _shared(code.co_filename):
            shared = _text_of(code, frame.f_lineno)
        frame = frame.f_back
    return shared


@functools.lru_cache(65536)
def _text_of(code, line):
    return f'{_short(code.co_filename)}:{line} {code.co_qualname}'


# ---------------------------------------------------------------- spans


def _safe(function):
    """A failure in here is written down and never reaches the work."""

    @functools.wraps(function)
    def run(*args, **options):
        try:
            return function(*args, **options)
        except Exception as problem:
            _trouble(problem)
            return None

    return run


class Span:
    __slots__ = ('id', 'up', 'type', 'name', 'works', 'place', 'began', 'cpu', 'x', 'g', 'io', 'given', 'key', 'me', 'more')

    def __init__(self, type, name, works='', place='', up=None, given=None, key=None, me=None, id=None):
        self.id = id or f'{_tag}.{_numbers()}'
        self.type, self.name, self.works, self.place, self.given, self.key = type, name, works, place, given, key
        self.me = me = me or _local.me
        self.up = up or (me.stack[-1].id if me.stack else _step.id if _step else _root.id if _root else None)
        self.x, self.g, self.io, self.more = dict(me.x), dict(me.g), dict(me.io), None
        self.cpu, self.began = thread_time(), clock()

    def row(self, now):
        me = self.me
        row = {'k': 's', 'i': self.id, 'u': self.up, 'ty': self.type, 'n': self.name, 't': me.id, 'b': round(self.began, 4), 'e': round(now, 4),
               'c': round(thread_time() - self.cpu, 4) if me.id == threading.get_ident() else None}
        for key, now_at, before in (('x', me.x, self.x), ('g', me.g, self.g)):
            if now_at and (more := {cause: round(value - before.get(cause, 0.0), 4) for cause, value in list(now_at.items()) if value - before.get(cause, 0.0) > 0.0005}):
                row[key] = more
        for key, value in list(me.io.items()):
            if value > (before := self.io.get(key, 0)):
                row[key] = value - before
        for key, value in (('w', self.works), ('a', self.place), ('key', self.key), ('q', self.given and round(self.given, 4))):
            if value:
                row[key] = value
        if self.more:
            row.update(self.more)
        return row


@_safe
def begin(type, name, works='', **more):
    """A span of this thread: everything until end() is part of it."""
    if not on:
        return None
    if 'place' not in more:
        more['place'] = place()
    span = Span(type, name, works, **more)
    span.me.stack.append(span)
    return span


@_safe
def end(span, failed=False):
    if span is None or not on:
        return
    me, now = span.me, clock()
    if span in me.stack:
        del me.stack[me.stack.index(span):]
        if me.busy and me.busy.depth > len(me.stack) and me.id == threading.get_ident():
            me.busy.end()  # a wait that an error left open
    row = span.row(now)
    if failed:
        row['fail'] = 1
    _tell(row, now - span.began, me)


def _tell(row, took, me):
    if took >= SHORT * (1 << (_cost[1] // MANY)) or row.get('fail') or row['ty'] in ('job', 'process', 'step', 'program'):
        _cost[1] += 1
        _out.append(row)
        return
    sums, key = me.sums, (row['ty'], row['n'], row.get('a', ''), row['u'], row.get('key') or row.get('w', ''))
    found = sums.get(key)
    if found is None:
        found = sums[key] = [0, 0.0, 0.0, {}, row['b'], 0.0, {}]
    found[0] += 1
    found[1] += took
    found[2] += row['c'] or 0.0
    found[5] = row['e']
    for at, name in ((3, 'x'), (6, 'g')):
        for cause, value in row.get(name, {}).items():
            found[at][cause] = found[at].get(cause, 0.0) + value


@_safe
def past(type, name, took, works=''):
    """Something that is over and was measured by its caller."""
    if on:
        span = Span(type, name, works, place())
        span.began -= took
        row = span.row(clock())
        row['c'] = None
        _tell(row, took, span.me)


def _begun(span, **more):
    """A step or program that a killed job never ends is known by this."""
    _out.append({'k': 'b', 'i': span.id, 'u': span.up, 'ty': span.type, 'n': span.name, 't': span.me.id, 'b': round(span.began, 4), 'a': span.place, **({'w': span.works} if span.works else {}), **more})


@_safe
def step(name):
    """The job begins its next step."""
    global _step
    if on:
        last, _step = _step, None
        if last:
            _out.append(last.row(clock()))
        _step = Span('step', name, place=place(), up=_root.id if _root else None, me=_root.me if _root else None)
        _begun(_step)


@_safe
def note(**values):
    """More about the innermost span of this thread."""
    if on and _local.me.stack:
        span = _local.me.stack[-1]
        span.more = {**(span.more or {}), **values}


# ---------------------------------------------------------------- waits


class Wait:
    """The time in which this thread waits. Only the outermost counts: what it does to wait is part of the wait."""

    __slots__ = ('me', 'cause', 'what', 'target', 'holder', 'facts', 'began', 'depth')

    def __init__(self, cause, what='', target=None):
        self.me, self.holder, self.facts = None, '', None
        if on and (me := _local.me).busy is None:
            self.me, self.cause, self.what, self.target = me, cause, what, target
            self.depth, me.busy, self.began = len(me.stack), self, clock()

    @_safe
    def end(self, frame=None):
        me, now = self.me, clock()
        if me is None or me.busy is not self:
            return
        me.busy, self.me = None, None
        took = now - self.began
        if took >= MOMENT:
            if self.cause is None:
                self.cause, self.what, self.target = _why(frame or sys._getframe(1))
            at, old = place(frame or sys._getframe(1)), me.wait
            if old and me.stack and '_' not in old and self.began - old['e'] < 10 * MOMENT and (old['u'], old['c'], old['a'], old.get('o', ''), old.get('d')) == (me.stack[-1].id, self.cause, at, self.what, self.target):
                # A loop that waits, or lines of a program one after the other: 1 wait, s is what of it was waited.
                old['s'], old['n'] = round(old.get('s', old['e'] - old['b']) + took, 4), old.get('n', 1) + 1
                old['e'] = round(now, 4)
            elif took >= 10 * MOMENT and me.stack:
                row = me.wait = {'k': 'w', 't': me.id, 'u': me.stack[-1].id, 'b': round(self.began, 4), 'e': round(now, 4), 'c': self.cause, 'a': at}
                for key, value in (('o', self.what), ('h', self.holder), ('d', self.target), ('f', self.facts)):
                    if value:
                        row[key] = value
                _out.append(row)
        me.x[self.cause or 'lock'] = me.x.get(self.cause or 'lock', 0.0) + took


@contextlib.contextmanager
def waits(cause, what='', target=None):
    wait = Wait(cause, what, target)
    try:
        yield wait
    finally:
        wait.end()


def _why(frame):
    """What a wait inside Python's own library is for, from who called it."""
    while frame and not _ours(frame.f_code.co_filename):
        file, values = os.path.basename(frame.f_code.co_filename), frame.f_locals
        if file == '_base.py':
            future = values.get('self')
            return 'result', 'the result of a job', getattr(future, '_trace', None)
        if file == 'queue.py':
            return 'result', f'a {"place" if frame.f_code.co_name == "put" else "value"} in a queue', None
        frame = frame.f_back
    return 'signal', 'another thread to say so', None


def _patch(owner, name, make):
    real = getattr(owner, name)
    if not getattr(real, '_traced', False):
        made = functools.wraps(real)(make(real))
        made._traced = True
        setattr(owner, name, made)


def _waiting(real, cause=None, what=''):
    def run(*args, **options):
        if not on or _local.me.busy is not None:
            return real(*args, **options)
        wait = Wait(cause, what)
        try:
            return real(*args, **options)
        finally:
            wait.end(sys._getframe())

    return run


def _joined(real):
    def join(self, *args, **options):
        with waits('result', f'the thread {self.name}', getattr(self, '_trace', None)):
            return real(self, *args, **options)

    return join


def _started(real):
    """A thread of the job's own: a span whose giver is known. The threads of pools have their jobs."""

    def start(self):
        target = getattr(self, '_target', None)
        if on and not (target.__module__ if isinstance(target, NAMED) and isinstance(target.__module__, str) else type(self).__module__).startswith(('concurrent.', 'rut_trace', 'rut_job_log', 'multiprocessing.', 'subprocess')):
            me, run, given, at = _local.me, self.run, clock(), place()
            up = me.stack[-1].id if me.stack else None
            name = name_of(self if target is None else target)

            def counted():
                del self.run
                span = begin('thread', name, self.name, place=at, up=up, given=given)
                if span:
                    self._trace = span.id
                try:
                    run()
                finally:
                    end(span)

            self.run = counted
        return real(self)

    return start


# ---------------------------------------------------------------- files


class _Raw(io.FileIO):
    """A file whose reads and writes are timed. Python's buffers on top of it are the usual ones."""

    _size = _seconds = _version = _at = None

    def _done(self, began, size, way='r'):
        took = clock() - began
        self._seconds += took
        self._size += size or 0
        me = _local.me
        if size:
            me.io[way] = me.io.get(way, 0) + size
        if me.busy is None:
            me.x['disk'] = me.x.get('disk', 0.0) + took

    def readinto(self, buffer):
        began = clock()
        size = super().readinto(buffer)
        self._done(began, size)
        return size

    def readall(self):
        began = clock()
        data = super().readall()
        self._done(began, len(data or b''))
        return data

    def read(self, size=-1):
        if size is None or size < 0:
            return self.readall()
        began = clock()
        data = super().read(size)
        self._done(began, len(data or b''))
        return data

    def write(self, data):
        began = clock()
        size = super().write(data)
        self._done(began, size, 'z')
        return size

    def close(self):
        if self.closed or self._at is None:
            return super().close()
        began = clock()
        try:
            return super().close()
        finally:
            try:
                self._done(began, 0)
                mode = self.mode
                _file('append' if 'a' in mode else 'write' if self._version is None else 'read', self.name, self._size, self._seconds, self._version, self._at)
                self._at = None
            except Exception as problem:
                _trouble(problem)


class _Pipe(io.FileIO):
    """What a started program writes. Reading it is waiting for the program."""

    program = None

    def _wait(self, read, *args):
        if self.program is None or not on:
            return read(*args)
        with self.program.wait():
            return read(*args)

    def readinto(self, buffer):
        return self._wait(super().readinto, buffer)

    def readall(self):
        return self._wait(super().readall)

    def read(self, size=-1):
        return self._wait(super().read, size)


@_safe
def _file(what, path, size, took, version, at):
    path = os.fsdecode(path)
    if path.startswith(_folder):
        return  # the log's own files are not the work of the job
    me = _local.me
    if what in ('read', 'copy'):
        me.last = path, version
    key = what, path, version
    row = me.files.get(key)
    if row is None:
        row = me.files[key] = [0, 0, 0.0, {}]
    row[0] += 1
    row[1] += size
    row[2] += took
    row[3][at] = row[3].get(at, 0) + 1


def _version(state):
    return state.st_size, state.st_mtime_ns


def _opened(real):
    def open(file, mode='r', buffering=-1, encoding=None, errors=None, newline=None, closefd=True, opener=None):
        if on and type(file) is int and mode == 'rb' and buffering != 1 and sys._getframe(1).f_globals.get('__name__') == 'subprocess':
            raw = _Pipe(file, mode, closefd)
            return raw if buffering == 0 else io.BufferedReader(raw, buffering if buffering > 1 else io.DEFAULT_BUFFER_SIZE)
        if not on or _local.me.quiet or opener is not None or not isinstance(file, (str, bytes, os.PathLike)) or type(mode) is not str or type(buffering) is not int or buffering == 1:
            return real(file, mode, buffering, encoding, errors, newline, closefd, opener)
        kind = mode.replace('b', '').replace('t', '')
        text = 'b' not in mode
        if kind not in ('r', 'w', 'a', 'x', 'r+', 'w+', 'a+', 'x+') or not text and (encoding, errors, newline) != (None, None, None) or text and (buffering == 0 or 'b' in mode):
            return real(file, mode, buffering, encoding, errors, newline, closefd, opener)  # also says what is wrong
        began = clock()
        raw = result = _Raw(file, kind)
        try:
            raw._seconds, raw._size = 0.0, 0
            try:
                raw._version = _version(os.fstat(raw.fileno())) if kind == 'r' else None
                raw._at = place(sys._getframe(1))
                raw._done(began, 0)
            except Exception as problem:
                _trouble(problem)
            if buffering == 0:
                return raw
            if buffering < 0:
                buffering = max(min(raw._blksize, 8192 * 1024), io.DEFAULT_BUFFER_SIZE)
            line = raw._isatty_open_only()
            result = (io.BufferedRandom if '+' in kind else io.BufferedReader if kind == 'r' else io.BufferedWriter)(raw, buffering)
            if text:
                result = io.TextIOWrapper(result, io.text_encoding(encoding), errors, newline, line)
                result.mode = mode
            return result
        except BaseException:
            result.close()
            raise

    return open


def _copied(real):
    def copy(src, dst, *args, **options):
        if not on or _local.me.quiet:
            return real(src, dst, *args, **options)
        me, began = _local.me, clock()
        me.quiet = True  # a copy inside this one is the same copy
        try:
            return real(src, dst, *args, **options)
        finally:
            me.quiet = False
            took = clock() - began
            try:
                version = _version(os.stat(src))
                _file('copy', src, version[0], took, version, place(sys._getframe(1)))
                if me.busy is None:
                    me.x['disk'] = me.x.get('disk', 0.0) + took
            except OSError:
                pass
            except Exception as problem:
                _trouble(problem)

    return copy


def _hashed(real):
    """hashlib.sha256(data) and its like: the same data hashed again shows by its own digest."""

    def hashed(*args, **options):
        if not on or not args:
            return real(*args, **options)
        began = clock()
        result = real(*args, **options)
        took = clock() - began
        try:
            size, me = memoryview(args[0]).nbytes, _local.me
            if size < SMALL:
                _small(me, size, took)
            else:
                name = me.last[0] if me.last and me.last[1] and me.last[1][0] == size else f'{size} bytes of data'
                last = me.last
                _file('hash', name, size, took, result.hexdigest()[:24], place(sys._getframe(1)))
                me.last = last
        except Exception as problem:
            _trouble(problem)
        return result

    return hashed


def _small(me, size, took):
    row = me.files.get(('hash', 'small data', None))
    if row is None:
        row = me.files['hash', 'small data', None] = [0, 0, 0.0, {}]
    row[0], row[1], row[2] = row[0] + 1, row[1] + size, row[2] + took


def _digested(real):
    def file_digest(source, *args, **options):
        if not on:
            return real(source, *args, **options)
        began = clock()
        result = real(source, *args, **options)
        try:
            if isinstance(name := getattr(source, 'name', None), (str, bytes)):
                version = _version(os.fstat(source.fileno()))
                _file('hash', name, version[0], clock() - began, version, place(sys._getframe(1)))
        except Exception as problem:
            _trouble(problem)
        return result

    return file_digest


# ---------------------------------------------------------------- the same work again


# What can be asked for its name and marks. Any other object may answer to every name, note each question (a Mock) or do
# work of its own for it (a proxy), so nothing is asked of it: looking must not change the work.
NAMED = types.FunctionType, types.BuiltinFunctionType, types.MethodType, type


def name_of(function):
    return function.__qualname__ if isinstance(function, NAMED) and isinstance(function.__qualname__, str) else type(function).__name__


def key_of(*values):
    """A short name for the arguments of a job, or None when they hold something that cannot be compared."""
    left = LEAVES

    def look(value):
        nonlocal left
        left -= 1
        if left < 0:
            raise ValueError
        if value is None or isinstance(value, (bool, int, float)):
            return repr(value)
        if isinstance(value, str):
            return repr(value)
        if isinstance(value, (pathlib.PurePath, os.DirEntry)):
            return repr(os.fspath(value))
        if isinstance(value, (tuple, list)):
            return f'[{",".join(map(look, value))}]'
        if isinstance(value, dict):
            return '{' + ','.join(f'{look(a)}:{look(b)}' for a, b in value.items()) + '}'
        if isinstance(value, (bytes, bytearray)) and len(value) <= 65536:
            return f'{len(value)}:{zlib.crc32(value)}'
        if isinstance(value, NAMED) and not isinstance(value, types.MethodType) and '<locals>' not in value.__qualname__:
            return f'{value.__module__}.{value.__qualname__}'
        raise ValueError

    try:
        return hashlib.blake2b(look(values).encode('utf-8', 'replace'), digest_size=9).hexdigest()
    except Exception:  # also what an object of the work raises when it is looked at
        return None


def unwrapped(function, args):
    """The function that does a job, and its arguments. What only passes a job on says where the job is: passes_on = 2."""
    while isinstance(function, types.FunctionType) and (at := vars(function).get('passes_on')) is not None and len(args) > at:
        function, args = args[at], args[at + 1 :]
    while isinstance(function, functools.partial):
        function, args = function.func, (*function.args, *args)
    return function, args


@_safe
def given(function, name, works, args, options):
    """What a pool job takes along to its worker: who gave it, when, and its arguments."""
    me = _local.me
    up = me.stack[-1].id if me.stack else _step.id if _step else _root.id if _root else None
    called, args = unwrapped(function, args)
    function = called.__func__ if isinstance(called, types.MethodType) else called
    code = function.__code__ if isinstance(function, types.FunctionType) else None
    return f'{_tag}.{_numbers()}', up, clock(), name, works, _text_of(code, code.co_firstlineno) if code and _ours(code.co_filename) else '', place(), key_of(called, args, options)


def run_job(row, function, /, *args, **options):
    """A pool job in its worker."""
    span = None
    if on and row:
        number, up, at, name, works, where, by, key = row
        span = begin('pool job', name, works, place=where or by, up=up, given=at, key=key, id=number)
        if span:
            span.more = {'by': by}
    failed = True
    try:
        result = function(*args, **options)
        failed = False
        return result
    finally:
        end(span, failed)


@_safe
def kept(cache, name, inputs, hit, took=None):
    """A question to a cache. inputs: {what: value or digest}; the report names the one that differs when it missed."""
    if on:
        _out.append({'k': 'kept', 'c': cache, 'n': str(name), 'h': int(bool(hit)), 'in': {str(k): v if isinstance(v, (str, int, float)) and len(str(v)) <= 80 else
                     hashlib.blake2b(repr(v).encode('utf-8', 'replace'), digest_size=9).hexdigest() for k, v in inputs.items()},
                     's': None if took is None else round(took, 4), 'a': place(), 'b': round(clock(), 4)})


# ---------------------------------------------------------------- programs


class Program:
    """A program from its start to its end."""

    def __init__(self, process, name, command, works):
        self.span, self.process = None, process
        self._start(process, name, command, works)

    @_safe
    def _start(self, process, name, command, works):
        if on:
            self.span = Span('program', name, works, place(), key=key_of(command))
            for stream in (process.stdout, process.stderr):
                raw = getattr(getattr(stream, 'buffer', stream), 'raw', stream)
                if isinstance(raw, _Pipe):
                    raw.program = self
            self.span.more = {'pid': process.pid, 'cmd': command if len(command) <= 2000 else command[:2000] + f' (and {len(command) - 2000} characters more)'}

            _begun(self.span, pid=process.pid)

    @_safe
    def ended(self, code):
        if self.span and on:
            row = self.span.row(clock())
            row.pop('x', None), row.pop('g', None)
            row.update(**{'c': None, **used(getattr(self.process, '_handle', None)), 'code': code})
            _tell(row, 0, self.span.me)
        self.span = None

    def wait(self):
        return waits('program', self.span.name if self.span else '', self.span.id if self.span else None)


_windows = None


def _kernel():
    global _windows
    if _windows is None:
        import ctypes
        from ctypes import wintypes

        k = ctypes.WinDLL('kernel32')
        k.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(ctypes.c_uint64)] * 4
        k.GetProcessIoCounters.argtypes = [wintypes.HANDLE, ctypes.c_void_p]
        k.K32GetProcessMemoryInfo.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD]
        k.GetCurrentProcess.restype = wintypes.HANDLE
        k.GetSystemTimes.argtypes = [ctypes.POINTER(ctypes.c_uint64)] * 3
        _windows = ctypes, k
    return _windows


def used(handle):
    """CPU seconds, most memory and bytes of a process, also of one that has ended."""
    if os.name != 'nt' or not handle:
        return {}
    ct, k = _kernel()
    times, counters, memory = (ct.c_uint64 * 4)(), (ct.c_uint64 * 6)(), (ct.c_uint64 * 10)()
    pointers = [ct.cast(ct.byref(times, 8 * n), ct.POINTER(ct.c_uint64)) for n in range(4)]
    if not k.GetProcessTimes(int(handle), *pointers):
        return {}
    row = {'c': round((times[2] + times[3]) / 1e7, 4)}
    if k.GetProcessIoCounters(int(handle), counters):
        row.update(r=counters[3], z=counters[4])
    memory[0] = 72
    if k.K32GetProcessMemoryInfo(int(handle), memory, 72):
        row['m'] = memory[8]  # the most it had committed
    return row


_load = [0, 0]


def _full():
    """Whether all cores of the PC were busy since the last question."""
    if os.name != 'nt':
        return False
    ct, k = _kernel()
    idle, kernel, user = (ct.c_uint64() for _ in range(3))
    k.GetSystemTimes(ct.byref(idle), ct.byref(kernel), ct.byref(user))
    whole = kernel.value + user.value
    free, took = idle.value - _load[0], whole - _load[1]
    _load[:] = idle.value, whole
    return took > 0 and free < 0.03 * took


# ---------------------------------------------------------------- looks at the stacks


_LOCKS = type(_thread.allocate_lock()), type(threading.RLock())


_unread = set()


class _Unread(Exception):
    """The source is not read yet."""


def _source(name):
    """The lines of a source that was read before. A look reads none: as long as it holds the stacks of others, what ended there stays alive."""
    if name not in linecache.cache and not name.startswith('<') and name not in _nowhere:
        _unread.add(name)
        raise _Unread
    return linecache.cache[name][2] if name in linecache.cache and len(linecache.cache[name]) > 2 else []


_nowhere = set()


def _read_sources():
    with getattr(sys.modules.get('rut_reads'), 'quiet', contextlib.nullcontext)():  # to show a line is no use of the file
        while _unread:
            if not linecache.getlines(name := _unread.pop()):
                _nowhere.add(name)


def _done_by(code, at):
    try:
        return _doing(code, at)
    except _Unread:
        return '', None


@functools.lru_cache(65536)
def _doing(code, at):
    """(text of the call that runs, parsed name of a lock it may wait for)."""
    try:
        line, last, column, until = next(row for n, row in enumerate(code.co_positions()) if n == at // 2)
        rows = [row.encode() for row in _source(code.co_filename)[line - 1 : last]]
        rows[-1] = rows[-1][:until]
        rows[0] = rows[0][column:]
        text = b''.join(rows).decode('utf-8', 'replace')
        tree = ast.parse('(' + text + ')', mode='eval').body
    except (StopIteration, TypeError, IndexError, SyntaxError, ValueError):
        return '', None
    lock = None
    if isinstance(tree, ast.Call):
        text = ast.unparse(tree.func)
        if isinstance(tree.func, ast.Attribute) and tree.func.attr == 'acquire':
            lock = tree.func.value
    elif isinstance(tree, (ast.Name, ast.Attribute)):
        lock, text = tree, ''
    return ' '.join(text.split())[:80], lock


def _value(tree, frame):
    """The object of a plain name such as self._lock, without running any code of it."""
    if isinstance(tree, ast.Name):
        return frame.f_locals.get(tree.id, frame.f_globals.get(tree.id))
    if isinstance(tree, ast.Attribute) and (owner := _value(tree.value, frame)) is not None:
        found = getattr(owner, '__dict__', {}).get(tree.attr)
        return found if found is not None else getattr(type(owner), '__dict__', {}).get(tree.attr)
    return None


def _lock_of(tree, frame):
    found = _value(tree, frame) if tree is not None else None
    if isinstance(found, threading.Condition):
        found = found._lock
    return found if isinstance(found, _LOCKS) else None


def _blocks(name):
    try:
        return _with_statements(name)
    except _Unread:
        return ()


@functools.lru_cache(256)
def _with_statements(name):
    """Every with statement of a file: first and last line, what it holds."""
    try:
        tree = ast.parse(''.join(_source(name)))
    except (SyntaxError, ValueError):
        return ()
    return [(node.body[0].lineno, node.end_lineno, one.context_expr) for node in ast.walk(tree) if isinstance(node, ast.With) for one in node.items
            if isinstance(one.context_expr, (ast.Name, ast.Attribute))]


def _holder(lock, frames, waiting):
    """Which thread is inside a with statement of this lock, and where it is now."""
    for thread, frame in frames.items():
        if thread in waiting:
            continue
        top = frame
        while frame:
            for first, last, tree in _blocks(frame.f_code.co_filename) if _ours(frame.f_code.co_filename) else ():
                if first <= frame.f_lineno <= last and _lock_of(tree, frame) is lock:
                    name = next((t.name for t in threading.enumerate() if t.ident == thread), str(thread))
                    return f'thread {name}, {place(top)}'
            frame = frame.f_back
    return ''


_stacks, _lines, _known = {}, {}, {}


def _stack(frame):
    """(number of the stack, line of its innermost function). Its lines count beside it, so 1 loop is 1 stack."""
    leaf, key, inner = _done_by(frame.f_code, frame.f_lasti)[0], [], None
    while frame:
        code = frame.f_code
        if _ours(code.co_filename):
            if inner is None:
                inner = code, frame.f_lineno
                key.append(code)
            else:
                key.append((code, frame.f_lineno))
        frame = frame.f_back
    key = (leaf, *key)
    number = _stacks.get(key)
    if number is None:
        number = _stacks[key] = len(_stacks) + 1
        names = [f'{_short(c.co_filename)} {c.co_qualname}' if not isinstance(c, tuple) else _text_of(*c) for c in key[1:]]
        _out.append({'k': 'st', 'i': number, 'f': names, 'do': leaf})
    return number, inner[1] if inner else 0


def _look(now, took):
    full, frames, running, waiting = _full(), sys._current_frames(), [], {}
    frames.pop(threading.get_ident(), None)  # else the stacks hold each other, and all that is in them
    try:
        _judge(now, took, full, frames, running, waiting)
    finally:
        for held in (frames, running, waiting):
            held.clear()


def _judge(now, took, full, frames, running, waiting):
    for thread, me in list(_threads.items()):
        frame = frames.get(thread)
        if frame is None:
            continue
        if not me.stack or me.busy is not None:
            _free(me, now)
            continue
        if len(me.stack) == 1 and _LIBRARY + 'multiprocessing' in os.path.normcase(frame.f_code.co_filename):
            continue  # a worker without a job
        if me.spot[0] is not frame.f_code or me.spot[1] != frame.f_lasti:
            me.spot = frame.f_code, frame.f_lasti, now - took / 2
        lock = _lock_of(_done_by(frame.f_code, frame.f_lasti)[1], frame)
        if lock is not None and lock.locked():
            waiting[thread] = me, lock, frame
        else:
            _free(me, now)
            running.append((me, frame))
    for thread, (me, lock, frame) in waiting.items():
        if me.lock is None or me.lock[0] is not lock:
            _free(me, now)
            tree = _done_by(frame.f_code, frame.f_lasti)[1]
            me.lock = [lock, me.spot[2], now, {'k': 'w', 't': me.id, 'u': me.stack[-1].id, 'c': 'lock', 'o': ast.unparse(tree), 'h': _holder(lock, frames, waiting), 'a': place(frame)}]
        me.lock[2] = now
    for me, frame in running:
        cause = 'python' if len(running) > 1 else 'core' if full else 'unknown'
        me.g[cause] = me.g.get(cause, 0.0) + took
        number, line = _stack(frame)
        row = me.seen.get(number)
        if row is None:
            row = me.seen[number] = [now - took, now, 0.0, {}]
        row[1], row[2] = now, row[2] + took
        row[3][line] = row[3].get(line, 0) + 1


def _free(me, now):
    """The wait for a lock that the looks saw is over."""
    if me.lock:
        _, began, last, row = me.lock
        me.lock = None
        end = (last + now) / 2
        me.g['lock'] = me.g.get('lock', 0.0) + end - began
        _out.append({**row, 'b': round(began, 4), 'e': round(end, 4)})


def _watch(stop):
    _local.me.quiet = True  # the sources it reads are not the job's
    last = wrote = born = clock()
    delay = SAMPLE
    while not stop.acquire(timeout=delay):
        began, used_before = clock(), thread_time()
        try:
            _look(began, began - last)
            _read_sources()  # once per file
            if began - wrote >= FLUSH:
                wrote = began
                _write()
        except Exception as problem:  # The log never stops the work.
            _trouble(problem)
        last = began
        _cost[0] += max(thread_time() - used_before, 0.0)
        # What the looks used so far, against what they may: over it they come more rarely.
        over = _cost[0] - GRACE - SHARE * (clock() - born)
        delay = SAMPLE if over <= 0 else min(SAMPLE + over / SHARE / 4, 1.0)


# ---------------------------------------------------------------- the file


_held, _aging, _troubles = [], [], set()
_folder = ''
ready = None  # whether the log is kept: a short command leaves none, and then its detail is not written either
_writing = _thread.allocate_lock()


def _trouble(problem):
    text = f'{type(problem).__name__}: {problem}'
    if text not in _troubles and len(_troubles) < 100:
        _troubles.add(text)
        _out.append({'k': 'trouble', 'text': text, 'a': place()})


def _swap():
    """What the threads added up, taken away. A thread may still add to what it has in hand, so it is written at the next time."""
    for me in list(_threads.values()):
        if me.files or me.sums or me.seen:
            files, sums, seen = me.files, me.sums, me.seen
            me.files, me.sums, me.seen = {}, {}, {}
            _held.append((me.id, files, sums, seen))


def _write(last=False):
    if not (ready() if ready else os.path.isdir(os.path.dirname(os.path.dirname(_path)))):
        return
    if not _writing.acquire(blocking=last):
        return
    try:
        given_back, _held[:] = _held[:], []
        _swap()
        if last:
            given_back, _held[:] = given_back + _held, []
        rows, _aging[:] = _aging[:], []
        while _out:
            row = _out.popleft()
            if row['k'] == 'w' and not last:  # may still become longer: marked now, written the next time
                row['_'] = 1
                _aging.append(row)
            else:
                rows.append(row)
        # The mark stays on the thread's own row: what comes after it must not be added to a row that is already written.
        rows = [{key: value for key, value in row.items() if key != '_'} if '_' in row else row for row in rows]
        for thread, files, sums, seen in given_back:
            for (what, path, version), (count, size, took, places) in files.items():
                rows.append({'k': 'f', 'o': what, 'p': path, 'v': version, 'n': count, 'z': size, 's': round(took, 5), 'a': places})
            for (kind, name, at, up, key), (count, took, cpu, x, first, until, g) in sums.items():
                rows.append({'k': 'z', 'ty': kind, 'n': name, 'a': at, 'u': up, 'key': key, 't': thread, 'c': round(cpu, 4), 's': round(took, 5), 'm': count, 'x': x, 'g': g, 'b': first, 'e': until})
            for number, (first, until, took, lines) in seen.items():
                rows.append({'k': 'p', 't': thread, 'i': number, 'b': round(first, 3), 'e': round(until, 3), 's': round(took, 3), 'l': lines})
        alive = {t.ident for t in threading.enumerate()}
        for thread in [t for t in _threads if t not in alive]:
            if not (_threads[thread].files or _threads[thread].sums or _threads[thread].seen):
                del _threads[thread]
        rows.append({'k': 'own', 's': round(_cost[0], 4), 'b': round(clock(), 3)})
        if len(rows) > 1 or last:
            data = '\n'.join(json.dumps(row, separators=(',', ':'), default=str) for row in rows) + '\n'
            os.makedirs(os.path.dirname(_path), exist_ok=True)
            with _real_open(_path, 'a', encoding='utf-8', errors='replace', newline='\n') as out:
                out.write(data)
    finally:
        _writing.release()


@_safe
def look(**row):
    """The owner's look at all processes."""
    if on:
        _out.append({'k': 'look', 'b': round(clock(), 3), **row})


@_safe
def jobs_ready(n, c, h, f):
    """How many jobs of this program are ready and have no core yet (n), and what the first of them lacks: c the cause, h in words, f numbers."""
    _out.append({'k': 'ready', 'b': round(clock(), 3), 'n': n, 'c': c, **({'h': h} if h else {}), **({'f': f} if f else {})})


def install():
    """Time files, hashes and waits of Python itself from now on. Without a job it costs 1 question per call."""
    _patch(threading.Condition, 'wait', _waiting)
    _patch(threading.Thread, 'join', _joined)
    _patch(threading.Thread, 'start', _started)
    _patch(time, 'sleep', lambda real: _waiting(real, 'sleep', 'a fixed time'))
    if hasattr(io.FileIO, '_blksize') and hasattr(io.FileIO, '_isatty_open_only'):
        _patch(io, 'open', _opened)
        builtins.open = io.open
    for name in ('copyfile', 'copy2', 'copy'):
        before = getattr(shutil, name)
        _patch(shutil, name, _copied)
        shutil.copytree.__defaults__ = tuple(getattr(shutil, name) if value is before else value for value in shutil.copytree.__defaults__ or ())
        for key, value in (shutil.copytree.__kwdefaults__ or {}).items():
            if value is before:
                shutil.copytree.__kwdefaults__[key] = getattr(shutil, name)
    for name in ('sha256', 'sha1', 'md5'):
        _patch(hashlib, name, _hashed)
    _patch(hashlib, 'file_digest', _digested)


def start(folder, name, owner=None):
    """This process records for the job whose log is in folder. owner: of the log, a function that says whether it is kept."""
    global ready, on, _path, _folder, _tag, _root, _step, _stop
    if on or os.environ.get('RUT_JOB_TRACE') == '0':
        return
    try:
        ready, began = owner, clock()
        _tag = f'{os.getpid():x}-{int(began * 100) & 0xFFFFFF:x}'
        _folder = str(folder)
        _path = os.path.join(str(folder), FOLDER, f'{os.getpid()}-{_tag.split("-")[1]}.jsonl')
        _out.clear(), _held.clear(), _aging.clear(), _stacks.clear(), _troubles.clear()
        _cost[:], _step = [0.0, 0], None
        for me in list(_threads.values()):
            me.stack, me.x, me.g, me.files, me.sums, me.seen, me.busy, me.lock, me.wait = [], {}, {}, {}, {}, {}, None, None, None
        _out.append({'k': 'head', 't': threading.get_ident(), 'pid': os.getpid(), 'parent': os.getppid(), 'owner': int(owner is not None), 'name': name, 'cmd': sys.orig_argv[1:], 'clock': round(began, 4),
                     'unix': round(time.time(), 4), 'cores': os.cpu_count(), 'lang': 'python', 'i': _tag})
        install()
        _full()
        on, _root = True, None
        _root = begin('job' if owner else 'process', name, place='')
        _stop = _thread.allocate_lock()
        _stop.acquire()
        _thread.start_new_thread(_watch, (_stop,))
    except Exception as problem:
        on = False
        _out.append({'k': 'trouble', 'text': f'not recorded: {problem!r}'})


def stop():
    """Write the rest. Spans that are still open are written as open."""
    global on, _root, _step
    if not on:
        return
    try:
        _stop.release()
        _real_sleep(0)
        now = clock()
        if _step:
            _out.append(_step.row(now))
        for me in list(_threads.values()):
            _free(me, now)
            for span in me.stack[1:] if _root and me is _root.me else me.stack:
                _out.append({**span.row(now), 'open': 1})
        if _root:
            row = _root.row(now)
            if os.name == 'nt':
                row.update({key: value for key, value in used(_kernel()[1].GetCurrentProcess()).items() if key != 'c'}, pc=round(time.process_time(), 4))
            _out.append(row)
        on, _root, _step = False, None, None
        _write(last=True)
    except Exception:
        on = False  # A log that cannot be written never stops the job.


atexit.register(stop)

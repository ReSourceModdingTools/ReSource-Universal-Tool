"""Explicit execution settings, independent of native asset identities."""

import functools
import importlib
import math
import os
import threading
import time
import weakref
from concurrent.futures import Executor, ProcessPoolExecutor
from concurrent.futures import process as _process
from contextlib import contextmanager
from contextvars import ContextVar
from multiprocessing import get_context

from universal_resources import WorkerPool, pool_share

from .core_account import account  # noqa: F401  (for tests)
from .job_memory import Claims, Reports, Usage, history
from .ready_jobs import Pool, ready, threads  # noqa: F401  (threads: for callers)

_BATCH = ContextVar('model_conversion_batch', default=None)


@contextmanager
def model_batch():
    """Share lazy spawn workers across sequential projects in a port run. Inside another one it is part of that."""
    if _BATCH.get() is not None:
        yield
        return
    batch = {}
    token = _BATCH.set(batch)
    try:
        yield
    finally:
        _BATCH.reset(token)
        if 'pool' in batch:
            batch['pool'].shutdown(wait=True, cancel_futures=True)


def process_memory(pid):
    """(bytes in use now, most bytes ever in use) of a process, or None when it cannot be read."""
    if os.name != 'nt':
        try:
            with open(f'/proc/{pid}/status', encoding='ascii') as stream:
                rows = dict(line.split(':', 1) for line in stream)
            return tuple(int(rows[key].split()[0]) * 1024 for key in ('VmRSS', 'VmHWM'))
        except (OSError, KeyError, ValueError):
            return None
    import ctypes
    from ctypes import wintypes

    class Counters(ctypes.Structure):
        _fields_ = [
            ('size', wintypes.DWORD),
            ('faults', wintypes.DWORD),
            *[
                (name, ctypes.c_size_t)
                for name in (
                    'peak_working_set',
                    'working_set',
                    'peak_paged_pool',
                    'paged_pool',
                    'peak_nonpaged_pool',
                    'nonpaged_pool',
                    'pagefile',
                    'peak_pagefile',
                )
            ],
        ]

    kernel = ctypes.WinDLL('kernel32')
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel.K32GetProcessMemoryInfo.argtypes = [wintypes.HANDLE, ctypes.POINTER(Counters), wintypes.DWORD]
    handle = kernel.OpenProcess(0x1000, False, pid)
    if not handle:
        return None
    try:
        value = Counters(size=ctypes.sizeof(Counters))
        if not kernel.K32GetProcessMemoryInfo(handle, ctypes.byref(value), value.size):
            return None
        return value.pagefile, value.peak_pagefile
    finally:
        kernel.CloseHandle(handle)


def child_processes():
    """{process: the processes it started} of every running process, or {} when the system does not tell."""
    parents = {}
    if os.name != 'nt':
        for folder in filter(str.isdecimal, os.listdir('/proc') if os.path.isdir('/proc') else ()):
            try:
                with open(f'/proc/{folder}/stat', encoding='utf-8', errors='replace') as stream:
                    parents[int(folder)] = int(stream.read().rpartition(')')[2].split()[1])
            except (OSError, ValueError, IndexError):
                pass
    else:
        import ctypes
        from ctypes import wintypes

        class Entry(ctypes.Structure):
            _fields_ = [
                ('size', wintypes.DWORD),
                ('usage', wintypes.DWORD),
                ('pid', wintypes.DWORD),
                ('heap', ctypes.c_size_t),
                ('module', wintypes.DWORD),
                ('threads', wintypes.DWORD),
                ('parent', wintypes.DWORD),
                ('priority', wintypes.LONG),
                ('flags', wintypes.DWORD),
                ('name', wintypes.WCHAR * 260),
            ]

        kernel = ctypes.WinDLL('kernel32')
        kernel.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
        kernel.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
        kernel.Process32FirstW.argtypes = kernel.Process32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(Entry)]
        kernel.CloseHandle.argtypes = [wintypes.HANDLE]
        snapshot = kernel.CreateToolhelp32Snapshot(2, 0)
        if snapshot in (None, wintypes.HANDLE(-1).value):
            return {}
        try:
            entry = Entry(size=ctypes.sizeof(Entry))
            more = kernel.Process32FirstW(snapshot, ctypes.byref(entry))
            while more:
                parents[entry.pid] = entry.parent
                more = kernel.Process32NextW(snapshot, ctypes.byref(entry))
        finally:
            kernel.CloseHandle(snapshot)
    out = {}
    for pid, parent in parents.items():
        out.setdefault(parent, []).append(pid)
    return out


def tree_memory(pid, children=None, value=0):
    """Bytes in use by a process and everything that it started, now (value 0) or each at its largest (value 1)."""
    children = child_processes() if children is None else children
    total, seen, waiting = 0, set(), [pid]
    while waiting:
        if (one := waiting.pop()) in seen:
            continue
        seen.add(one)
        total += (process_memory(one) or (0, 0))[value]
        waiting += children.get(one, ())
    return total


def program_memory(pid):
    """[bytes in use now] of each program that a process has started, with everything that program started itself."""
    children = child_processes()
    return [tree_memory(program, children) for program in children.get(pid, ()) if program != pid]


def limit_root():
    """The process whose whole tree has to stay below the memory limit. Without a named one it is this process: the pools of
    the programs it starts see the same tree, not 1 limit each."""
    root = int(os.environ.setdefault('RESOURCE_UNIVERSAL_RAM_ROOT', str(os.getpid())))
    if not process_memory(root):  # it has ended, and this program goes on without it
        os.environ['RESOURCE_UNIVERSAL_RAM_ROOT'] = str(root := os.getpid())
    return root


def free_memory(children=None):
    """Bytes that new work can take: what the system has without the reserve, or what a named limit leaves to the tree of
    limit_root.

    RESOURCE_UNIVERSAL_RAM_LIMIT_MIB sets the limit of a tree. Without it the work may use all that is free but the reserve,
    which stays for everything else on the machine. The reading follows when other programs take memory or give it back.
    """
    free, limit = _available_memory(), os.environ.get('RESOURCE_UNIVERSAL_RAM_LIMIT_MIB')
    if limit is None:
        return None if free is None else free - memory_reserve()
    left = int(limit) * MIB - tree_memory(limit_root(), children)
    return left if free is None else min(free, left)


_last_free = (0.0, None)


def free_now():
    """free_memory(), at most a pause of the meter old."""
    global _last_free
    if time.monotonic() - _last_free[0] >= Meter.PAUSE:
        _last_free = time.monotonic(), free_memory()
    return _last_free[1]


def memory_reserve():
    """Bytes that no job takes: RESOURCE_UNIVERSAL_RAM_RESERVE_MIB, else the share of the installed memory from the settings."""
    if (own := os.environ.get('RESOURCE_UNIVERSAL_RAM_RESERVE_MIB')) is not None:
        return int(own) * MIB
    return int((_installed_memory() or 0) * _share('resourcePoolRamReserveShare'))


def memory_reading(look, children=None):
    """(what look() returns: bytes used by each running job, free bytes). A job that ends or grows during the look must not
    count twice, as its own use and as free memory, so free is the less of before and after."""
    read = free_memory if children is None else functools.partial(free_memory, children)
    before, used, after = read(), look(), read()
    return used, None if before is None or after is None else min(before, after)


def still_to_come(needs, used):
    """Bytes that each running job may still take, with room for 1 of them to become as large as the largest ever seen: jobs
    of 1 kind differ much, and all of them at their largest at the same time does not happen. What is not foreseen is what
    the reserve is for.

    needs: (usual bytes, most bytes) of each job, used: bytes it has now."""
    rows = [max(0, usual - now) for (usual, _), now in zip(needs, used)]
    if needs:
        extra = [max(0, most - now) - row for (_, most), now, row in zip(needs, used, rows)]
        at = max(range(len(extra)), key=extra.__getitem__)
        rows[at] += extra[at]
    return rows


@functools.cache
def _share(key):
    return pool_share(key)


def unknown_need(free):
    """What a job is taken to need when none of its kind was ever measured: a share of what is free, so that a few start
    side by side and show it."""
    return 0 if free is None else max(0, int(free * _share('resourcePoolUnknownJobShare')))


def has_room(free, others, needed):
    """Whether the running jobs of a pool and 1 more fit: into what is free and not promised to the jobs of others, or else
    into a small share of what is free. Promises are the most that jobs may take, and rarely come true together, so they
    hold large work back but never small work. Every pool takes its share of what is then left, so free memory never ends."""
    return needed <= max(free - others, free * _share('resourcePoolSmallWorkShare'))


def room_beside(free, others, needed, guessed, small):
    """has_room(), with the guesses for jobs that run and were not measured yet. They hold large work back like the promises to
    others, never small work. small: only whether it is small work."""
    return has_room(free, math.inf if small else others + guessed, needed)


def need_while_running(most, before=0):
    """What a job of an unknown kind is taken to need once it was measured: it may grow again by what it has grown so far.
    So a job that really grows holds others back more with each look."""
    return max(most, 2 * most - before)


class Growth:
    """Whether a job has stopped growing. 1 look says nothing: a program that only begins has little. So the guess for an
    unknown kind ends when 2 looks a pause apart show the same. cpu: its CPU seconds where they are known, because a program
    that got no core meanwhile shows nothing either."""

    def __init__(self):
        self.at, self.most, self.cpu = None, 0, 0.0

    def steady(self, now, most, cpu=None):
        before = self.at
        if before is not None and (now - before < Meter.PAUSE or cpu is not None and cpu - self.cpu < Meter.PAUSE):
            return False
        same = before is not None and 0 < most <= self.most * 1.1
        self.at, self.most, self.cpu = now, most, cpu
        return same


class Meter:
    """Reads the memory of this program and of everything it started, for all its pools: 1 thread, a few times a second, and
    only while a pool has jobs. Giving a job to a pool reads nothing, it uses the last reading."""

    PAUSE = 0.2

    def __init__(self):
        self._pools, self._change, self._thread, self.looks = weakref.WeakSet(), threading.Condition(), None, 0

    def follow(self, pool):
        with self._change:
            self._pools.add(pool)
            if not self._thread:
                self._thread = threading.Thread(target=self._run, name='memory-meter', daemon=True)
                self._thread.start()
            self._change.notify()

    def _run(self):
        while True:
            with self._change:
                while not (pools := [pool for pool in self._pools if pool._running]):
                    self._change.wait()
            began, self.looks = time.monotonic(), self.looks + 1
            children = child_processes()
            for pool in pools:
                try:
                    pool._read(children)
                except Exception as error:  # the other pools are still measured, and this one goes on with what is known
                    pool._no_reading(error)
            del pools, pool
            with self._change:  # measuring gets at most a tenth of the time
                self._change.wait(max(self.PAUSE, 9 * (time.monotonic() - began)))


meter = Meter()


def in_gigabytes(size):
    return f'{size / 1024**3:.1f} GB'


class _Job:
    """1 job of a ProgramPool and its programs. steady: whether they were seen to grow no more."""

    def __init__(self, kind, size):
        self.kind, self.size, self.usage, self.growth, self.steady = kind, size, Usage(), Growth(), False


class ProgramPool(Pool):
    """Jobs that each wait for a program they start. The rule of MeasuredPool, for programs instead of workers.

    Give it every job at once: a job starts only when there is a core and memory for its program, and until then it holds nothing. What a job needs
    is what jobs of its kind and size were measured to need, in this run and in earlier ones. Helpers of a program count as
    part of it. name: the kind of the jobs, without it the function that does them. size: a function of the arguments of a job
    that says how large its input is, in any unit that fits the need.
    """

    def __init__(self, workers=None, name=None, size=None):
        super().__init__(workers or available_workers())
        self._name, self._size = name, size
        self._jobs, self._change = [], threading.Condition()  # jobs whose program may run
        self._claims, self._reports, self._seen, self._asked = Claims(), Reports(self._max_workers), {}, None  # _asked: a wait that fits() told of
        self._held = {}  # {line: its wait for memory}
        limit_root()

    def fits(self, size=0, kind=None):
        """Whether 1 more job would start at once. For callers that choose the next job only when it can start."""
        with self._ends:
            if not self._open:
                return True
            if self._open >= self._max_workers:
                return False
        if ready.waits(self):
            return False
        fits, text, facts = self._look(_Job(kind or self._name, size))
        self._asked = None if fits else self._report_of(kind).refuse(text, self._asked, counted=False, **facts)  # the caller does other work meanwhile
        return fits

    def _report_of(self, kind):
        return self._reports.of(self._name or kind or 'programs')

    def submit(self, function, /, *args, **kwargs):
        job = _Job(self._name or getattr(function, '__qualname__', type(function).__name__), self._size(*args, **kwargs) if self._size else 0)
        report = self._report_of(job.kind)
        if last := self._asked:
            report.waited(last)
            self._asked = None
        return self._give(job.kind, job, function, args, kwargs)

    def line(self, kind, job):
        return kind, history.size_class(job.size)

    def need(self, entry):
        return (history.need(entry.data.kind, entry.data.size) or (self._seen.get(entry.data.kind, 0),))[0]

    def _need(self, job, free):
        """(what it needs, whether that was measured): by earlier jobs of the kind, or by this one or others while they run."""
        if known := history.need(job.kind, job.size):
            return known, True
        if any(one.steady for one in list(self._jobs) if one.kind == job.kind):
            return (need_while_running(self._seen.get(job.kind, 0)),) * 2, True
        return (max(unknown_need(free), self._seen.get(job.kind, 0)),) * 2, False

    def _look(self, job, take=False):
        """(whether the job fits, the numbers as text, the numbers). The running jobs may still grow to what they need.
        take: the job starts when it fits, so other processes are told at once."""
        with self._change:
            running = list(self._jobs)
        before, now = free_memory(), time.monotonic()
        rows = [(one, one.usage.read()) for one in running]
        for one, (_, most, cpu) in rows:
            self._seen[one.kind] = max(self._seen.get(one.kind, 0), most)
            if one.growth.steady(now, most, cpu):
                one.steady = True
        used = [now for _, (now, _, _) in rows]
        free = None if before is None else min(before, free_memory())
        need, known = self._need(job, free)
        needs, guessed = [], 0
        for one, (now, _, _) in rows:
            row, measured = self._need(one, free)
            needs.append(row if measured else (now, now))
            guessed += 0 if measured else max(0, row[1] - now)
        pids = [one.usage.pid or os.getpid() for one in running]
        before_it = still_to_come(needs, used)
        held, with_it = sum(before_it), still_to_come([*needs, need], [*used, 0])
        with self._claims.alone():  # everything above is read before, so other programs wait some milliseconds at most
            others = self._claims.others()
            fits = free is None or not running or room_beside(free, others, sum(with_it), guessed, False)
            if not known and running:
                fits = free is None or fits and has_room(free, others, sum(with_it) + guessed)
            self._claims.tell(zip([*pids, os.getpid()], with_it) if fits and take else zip(pids, before_it))
        if fits:
            return True, '', {}
        text = (f'needs {in_gigabytes(sum(with_it) - held)}: free {in_gigabytes(free)} beside the reserve, of it {in_gigabytes(held + guessed)} for its {len(running)} '
                f'running jobs and {in_gigabytes(others)} for other work. They use {in_gigabytes(sum(used))}, the largest {in_gigabytes(max(used))}')
        self._total = free + sum(used)
        return False, text, {'need': sum(with_it) - held, 'promised': sum(used) + held + guessed, 'used': sum(used), 'jobs': len(running)}

    _total = 0

    def at_work(self):
        return len(self._jobs)

    def has_place(self):
        return len(self._jobs) < self._max_workers

    def take(self, entry):
        job, report = entry.data, self._report_of(entry.data.kind)
        fits, text, facts = self._look(job, take=True)
        if fits:
            with self._change:
                self._jobs.append(job)
        if not fits:
            entry.need, entry.total = facts['need'], self._total
            self._held[entry.line] = report.refuse(text, self._held.get(entry.line), counted=False, **facts)
            return text, facts
        report.waited(self._held.pop(entry.line, None))
        return None

    def run(self, entry):
        job, (function, args, kwargs) = entry.data, entry.call
        began = time.monotonic()
        try:
            with job.usage.count():
                return function(*args, **kwargs)
        finally:
            ended = time.monotonic()
            _, most, cpu = job.usage.close()
            self._report_of(job.kind).add(began, ended, cpu, entry.core_at)
            # A job that started no program tells nothing about the next one.
            history.add(job.kind, job.size, most)

    def ended(self, entry):
        with self._change:
            self._jobs.remove(entry.data)

    def shutdown(self, wait=True, *, cancel_futures=False):
        super().shutdown(wait, cancel_futures=cancel_futures)
        if wait:
            self._claims.tell(())
            history.save()
            self._reports.tell()


class MeasuredPool(Pool, WorkerPool):
    """Every core works; only memory that is really short holds a job back.

    The measured use of the workers, now and in earlier runs, says what 1 more job can take. While that is not free, the next
    job waits for a running one to end. 1 job always runs.
    """

    on_threads = False

    def __init__(self, workers, modules=()):
        WorkerPool.__init__(
            self, max_workers=workers, mp_context=(context := get_context('spawn')), initializer=_load, initargs=(tuple(modules), times := context.SimpleQueue())
        )
        Pool.__init__(self, self._max_workers)
        self._held = {}  # {kind: its wait for memory}
        self._times = times  # the workers tell here what each job took
        self._room, self._reading_times = threading.Condition(), threading.Lock()
        self._running = 0
        self._read_at = None  # when the last reading began, None: there is none since the pool had nothing to do
        self._seen, self._free, self._others = {}, None, 0  # that reading: {worker: bytes now}, free bytes, promised to jobs of others
        self._begun, self._told = {}, threading.Lock()  # {worker: (kind, when)} of each job that has a core and runs
        self._growth, self._steady = {}, set()  # {worker: Growth of its job}, kinds of which 1 job was seen to grow no more
        self._kinds, self._usage, self._claims, self._reports = {}, Usage(), Claims(), Reports(self._max_workers)  # _kinds: jobs at work of each function
        limit_root()

    def _spawn_process(self):
        super()._spawn_process()
        process = next(reversed(self._processes.values()))
        if os.name == 'nt':
            self._usage.add(process.sentinel)  # the handle of the worker

    def _read(self, children):
        """Take a new reading. Only the meter does, never a caller that gives a job."""
        began, pids = time.monotonic(), list(self._processes or ())
        seen, free = memory_reading(lambda: {pid: now for pid in pids if (now := tree_memory(pid, children))}, children)
        others = self._claims.others()
        self._read_times()
        with self._room:
            self._read_at, self._seen, self._free, self._others = began, seen, free, others
            for pid, (kind, since) in self._begun.items():
                if since <= began and pid in seen and kind in self._kinds:
                    workers = self._kinds[kind][1]
                    workers[pid] = max(workers.get(pid, 0), seen[pid])
                    if self._growth.setdefault(pid, Growth()).steady(began, seen[pid]):
                        self._steady.add(kind)
            promised = self._promised()
            self._room.notify_all()
        self._tell(promised)
        ready.memory_changed()

    def _no_reading(self, error):
        import rut_job_log

        rut_job_log.warn(f'The memory of the running jobs could not be read: {error}. Jobs start by the last reading.')
        with self._room:
            self._read_at = self._read_at or time.monotonic()
            self._room.notify_all()
        ready.memory_changed()

    def _tell(self, rows):
        with self._told:  # a pool that has ended its jobs meanwhile promises nothing
            self._claims.tell(rows if self._running else ())

    def load(self, modules):
        """The workers that start from now on load these modules."""
        self._initargs = _load, (modules, self._times)  # as WorkerPool gives them

    def start(self, workers):
        """Have this many workers ready, started in the background."""

        def run():
            try:
                ready._raw(self, _nothing, pool=ProcessPoolExecutor)
                while True:
                    # 1 at a time, so that a job submitted meanwhile does not wait for all of them.
                    with self._shutdown_lock:
                        if self._shutdown_thread or self._broken or len(self._processes) >= workers:
                            return
                        self._spawn_process()
            except RuntimeError:
                pass  # The run ended first, or the pool broke: the next real job reports that.

        threading.Thread(target=run, name='start-workers', daemon=True).start()

    def _need(self, kind, free):
        """((usual, most) bytes that a job of this kind needs, whether that was measured)."""
        jobs, workers, at_work = self._kinds.get(kind, (0, {}, 0))
        seen = list(workers.values())
        if kind and (known := history.need(kind)):
            return (known[0], max(known[1], *seen)) if seen else known, True
        if seen and jobs > at_work:
            return (sum(seen) // len(seen), max(seen)), True
        if kind in self._steady:
            return (need_while_running(max(seen), self._idle()),) * 2, True
        # Only to start a worker, which then has no job.
        return ((unknown_need(free),) * 2, False) if kind else ((self._idle(),) * 2, True)

    def _idle(self):
        """Bytes of a worker that has no job."""
        rows = [now for pid, now in self._seen.items() if pid not in self._begun]
        return sum(rows) // len(rows) if rows else 0

    def _rows(self, free):
        """(needs, bytes now, processes) of the jobs given and not ended, and the guesses for those of kinds that were never
        measured: [(kind, whether it runs, bytes it may still take)]."""
        needs, used, pids, guesses, idle = [], [], [], [], self._idle()
        runs = {}
        for pid, (kind, _) in self._begun.items():
            runs.setdefault(kind, []).append(pid)
        for kind, (_, _, at_work) in self._kinds.items():
            own, (need, measured) = runs.get(kind, []), self._need(kind, free)
            for pid in [*own, *[None] * (at_work - len(own))]:
                now = self._seen.get(pid, idle)
                if not measured:
                    guesses.append((kind, pid is not None, max(0, need[1] - now)))
                    continue
                needs.append(need)
                used.append(now)
                pids.append(pid or os.getpid())
        return needs, used, pids, guesses

    def _promised(self):
        needs, used, pids, guesses = self._rows(self._free)
        return [*zip(pids, still_to_come(needs, used)), *((os.getpid(), size) for _, runs, size in guesses if runs)]

    def _fits(self, kind=None):
        """Whether 1 more job may start, by the last reading and all that was given since. Reads no process.

        A job whose kind was measured counts with what it may still take from the moment it is given. A guess counts for others
        only while its job runs and still grows: a job that still waits for a core takes nothing. Before it starts it only
        holds back more of its own unknown kind, so that a few of them start and show what they need."""
        if not self._running:
            return True
        if self._read_at is None:
            self._text = ''
            return False  # the meter is at it
        if (free := self._free) is None:
            return True
        needs, used, pids, guesses = self._rows(free)
        need, measured = self._need(kind, free)
        held, with_it = sum(still_to_come(needs, used)), sum(still_to_come([*needs, need], [*used, 0]))
        guessed = sum(size for its, runs, size in guesses if runs or (its == kind and not measured))
        if measured and room_beside(free, self._others, with_it, guessed, True):
            return True
        fits = room_beside(free, self._others, with_it, guessed, False) if measured else has_room(free, self._others, with_it + guessed)
        if fits:
            # Large work: what other programs promised since the reading counts, and they hear of this at once.
            promised = self._promised()
            with self._told, self._claims.alone():
                self._others = self._claims.others()
                if fits := has_room(free, self._others, with_it + guessed):
                    self._claims.tell([*promised, (os.getpid(), with_it - held)])
        self._text = (f'needs {in_gigabytes(with_it - held)}: free {in_gigabytes(free)} beside the reserve, of it {in_gigabytes(held + guessed)} for its '
                      f'{self._running} jobs, {len(self._begun)} of them at work, and {in_gigabytes(self._others)} for other work. '
                      f'They use {in_gigabytes(sum(self._seen.values()))}')
        in_use = sum(self._seen.values())
        self._total = free + in_use
        self._facts = {'need': with_it - held, 'promised': in_use + held + guessed, 'used': in_use, 'jobs': self._running}
        return fits

    _text, _facts, _total = '', {}, 0

    def submit(self, function, /, *args, **kwargs):
        kind = _kind(function, args)
        return self._give(kind, None, _job, (kind, function, *args), kwargs)

    def at_work(self):
        return self._running

    def has_place(self):
        return self._running < self._max_workers

    def need(self, entry):
        with self._room:
            return self._need(entry.kind, self._free or 0)[0][0]

    def take(self, entry):
        kind = entry.kind
        with self._room:
            if not self._fits(kind):
                if not self._text:
                    return '', None  # the first reading is not there yet
                entry.need, entry.total = self._facts['need'], self._total
                self._held[kind] = self._reports.of(kind).refuse(self._text, self._held.get(kind), counted=False, **self._facts)
                return self._text, self._facts
            self._reports.of(kind).waited(self._held.pop(kind, None))
            row = self._kinds.setdefault(kind, [0, {}, 0])  # jobs, {worker: the most it had with such a job}, jobs not ended
            row[0] += 1
            row[2] += 1
            self._running += 1
            if self._running == 1:
                meter.follow(self)
        return None

    def run(self, entry):
        function, args, kwargs = entry.call
        entry.call = None
        self._reports.of(entry.kind).waited_for_core(entry.core_at)
        try:
            work = ready._raw(self, function, *args, pool=ProcessPoolExecutor, **kwargs)
        except BaseException as error:  # the workers are gone: the job says so, whoever gave it
            self._over(entry, None, error)
            return
        work.add_done_callback(functools.partial(self._over, entry))

    def _over(self, entry, work, error=None):
        try:
            self._read_times()
        finally:
            self._ended(entry.kind)
            ready.leave_core(entry)
            if error := error or work.exception():
                entry.future.set_exception(error)
            else:
                entry.future.set_result(work.result())
            self.gone()

    def ended(self, entry):
        self._ended(entry.kind)

    def _read_times(self, _=None):
        """A worker tells what a job took before it gives its result, so nothing is missing when the last job has ended."""
        with self._reading_times:
            while not self._times.empty():
                pid, kind, began, *row = self._times.get()
                with self._room:
                    if not row:  # it has a core and starts now
                        self._begun[pid] = kind, began
                        self._growth.pop(pid, None)
                        continue
                    if self._begun.get(pid) == (kind, began):
                        del self._begun[pid]
                    ended, cpu, waited, most = row
                    if kind in self._kinds and most:
                        workers = self._kinds[kind][1]
                        workers[pid] = max(workers.get(pid, 0), most)
                self._reports.of(kind).add(began, ended, cpu, waited)

    def _ended(self, kind=None):
        with self._room:
            if kind in self._kinds:
                self._kinds[kind][2] -= 1
            self._running -= 1
            if not self._running:
                self._read_at = None
                self._tell(())
            self._room.notify_all()

    def shutdown(self, wait=True, *, cancel_futures=False):
        Pool.shutdown(self, wait, cancel_futures=cancel_futures)
        WorkerPool.shutdown(self, wait, cancel_futures=cancel_futures)
        if not wait:
            return
        self._read_times()
        kinds, self._kinds = self._kinds, {}
        if kinds:
            for kind, (_, workers, _) in kinds.items():
                for most in sorted(workers.values()):
                    history.add(kind, 0, most)
            history.save()
            self._tell(())
            self._reports.tell(self._usage.close()[2])


class LastingPool(Executor):
    """A MeasuredPool that stays for later jobs, but not its workers: each keeps hundreds of megabytes that other work waits
    for. When nothing was asked of them for a while they end, and the next job starts new ones."""

    def __init__(self, workers):
        self._max_workers, self._modules = workers, ()
        self._lock, self._pool, self._users, self._closed = threading.Lock(), None, 0, False

    @contextmanager
    def _use(self):
        with self._lock:
            if self._closed:
                raise RuntimeError('cannot schedule new futures after shutdown')
            self._users += 1
            if self._pool is None:
                self._pool = MeasuredPool(self._max_workers, self._modules)
                threading.Thread(target=self._rest, args=(self._pool,), name='rest-workers', daemon=True).start()
            pool = self._pool
        try:
            yield pool
        finally:
            with self._lock:
                self._users -= 1

    def submit(self, function, /, *args, **kwargs):
        with self._use() as pool:
            return pool.submit(function, *args, **kwargs)

    def map(self, function, *iterables, timeout=None, chunksize=1, **options):
        with self._use() as pool:
            return pool.map(function, *iterables, timeout=timeout, chunksize=chunksize, **options)

    def start(self, workers, modules=()):
        """Start workers. Those that start from now on, here and later, also load these modules."""
        with self._use() as pool:
            with self._lock:
                self._modules = tuple(dict.fromkeys((*self._modules, *modules)))
                pool.load(self._modules)
            pool.start(workers)

    def _rest(self, pool):
        """End the workers after this many seconds without a job."""
        idle, patience = 0, pool_idle_seconds()
        while self._pool is pool:
            time.sleep(1)
            with self._lock:
                idle = 0 if self._users or pool._open else idle + 1
                if idle < patience or self._pool is not pool:
                    continue
                self._pool = None
            pool.shutdown(wait=True)

    def shutdown(self, wait=True, *, cancel_futures=False):
        with self._lock:
            pool, self._pool, self._closed = self._pool, None, True
        if pool:
            pool.shutdown(wait, cancel_futures=cancel_futures)


@functools.cache
def pool_idle_seconds():
    from universal_worker import settings

    return settings()['resourcePoolIdleWorkerSeconds']


def _kind(function, args):
    """The function that does a job, also when map() or spread() gives its jobs in groups."""
    while True:
        if isinstance(function, functools.partial):
            function, args = function.args[0] if function.args and callable(function.args[0]) else function.func, ()
        elif function is _each:
            function, args = args[0], ()
        else:
            return f'{getattr(function, "__module__", "")}.{getattr(function, "__qualname__", type(function).__name__)}'


def _job(kind, function, /, *args, **kwargs):
    """Do a job in a worker process, and tell the pool what it took. The pool has taken its core and its memory."""
    with _at_work:
        return _do(kind, function, args, kwargs)


def _do(kind, function, args, kwargs):
    usage, began, cpu, pid = Usage(), time.monotonic(), time.process_time(), os.getpid()
    _, before = process_memory(pid) or (0, 0)
    _times.put((pid, kind, began))
    try:
        with usage.count():
            return function(*args, **kwargs)
    finally:
        now, peak = process_memory(pid) or (0, 0)
        _, programs, used = usage.close()
        # The record of the system is of the whole life of the worker: it is from this job when it grew meanwhile.
        most = (peak if peak > before else now) + programs
        _times.put((pid, kind, began, time.monotonic(), time.process_time() - cpu + used, 0.0, most))


_job.passes_on = 1
_at_work = threading.Lock()  # in a worker: held by its job, or by the loading of 1 module while it has none
_times = None  # in a worker: where it tells the pool what each job took


def _nothing():
    pass


def _load(modules, times):
    """The first thing a worker does. It loads the modules while it has no job, so that no job waits for more than 1 of them."""
    global _times
    _times = times

    def load():
        for name in modules:
            with _at_work:
                try:
                    importlib.import_module(name)
                except Exception:  # the job that needs it reports it
                    pass

    if modules:
        threading.Thread(target=load, name='load-modules', daemon=True).start()


def process_pool(workers):
    batch = _BATCH.get()
    if batch is None and workers is not None:
        return MeasuredPool(workers), False
    if batch is None or 'pool' not in batch:
        # Spawn grows on demand.
        limit = available_workers()
        if PROCESS_LIMIT is not None:
            limit = min(limit, PROCESS_LIMIT)
        if batch is None:
            return MeasuredPool(limit), False
        batch['pool'] = LastingPool(limit)
    return batch['pool'], True


@contextmanager
def worker_pool(workers=None):
    """The port run's worker processes, or measured ones of its own outside a run."""
    pool, shared = process_pool(workers)
    try:
        yield pool
    finally:
        if not shared:
            pool.shutdown(wait=True, cancel_futures=True)


def start_workers(jobs, modules=()):
    """Start the port run's workers beside the first steps: Windows needs a moment for each program, and Python for the
    modules of its first job."""
    if _BATCH.get() is None:
        return
    pool, _ = process_pool(None)
    pool.start(min(jobs, pool._max_workers), modules)


def spread(function, items):
    """An iterator of function(item) in order from the port run's worker processes, or None outside a run.

    For work that is mostly Python: threads take turns on 1 core. function and the items are pickled.
    """
    if _BATCH.get() is None:
        return None
    pool, _ = process_pool(None)
    # Several parts per worker, so that 1 slow part does not leave the other cores waiting.
    size = max(1, len(items) // (4 * pool._max_workers))
    parts = [pool.submit(_each, function, items[at : at + size]) for at in range(0, len(items), size)]

    def results():
        try:
            for part in parts:
                yield from part.result()
        finally:
            for part in parts:
                part.cancel()

    return results()


def _each(function, items):
    return [function(item) for item in items]


def discard_pool(pool):
    """Stop a pool after a failed run; a shared batch pool is replaced lazily.

    A failed or broken pool must not stay registered, or every later project
    in the same port batch would submit into a shut-down executor.
    """
    batch = _BATCH.get()
    if batch is not None and batch.get('pool') is pool:
        del batch['pool']
    pool.shutdown(wait=True, cancel_futures=True)


def batch_writer_fingerprint(compute):
    batch = _BATCH.get()
    if batch is None:
        return compute()
    if 'writer' not in batch:
        batch['writer'] = compute()
    return batch['writer'].copy()


PROCESS_LIMIT = getattr(_process, '_MAX_WINDOWS_WORKERS', None) if os.name == 'nt' else None
MIB = 1024 * 1024


def _available_workers():
    process_count = getattr(os, 'process_cpu_count', None)
    if process_count is not None:
        return max(1, process_count() or 1)
    affinity = getattr(os, 'sched_getaffinity', None)
    if affinity is not None:
        try:
            return max(1, len(affinity(0)))
        except OSError:
            return 1
    count = max(1, os.cpu_count() or 1)
    if os.name == 'nt':
        import ctypes

        process_mask = ctypes.c_size_t()
        system_mask = ctypes.c_size_t()
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.GetCurrentProcess.restype = ctypes.c_void_p
        kernel.GetProcessAffinityMask.argtypes = [
            ctypes.c_void_p,
            ctypes.POINTER(ctypes.c_size_t),
            ctypes.POINTER(ctypes.c_size_t),
        ]
        if kernel.GetProcessAffinityMask(
            kernel.GetCurrentProcess(), ctypes.byref(process_mask), ctypes.byref(system_mask)
        ):
            count = min(count, process_mask.value.bit_count() or 1)
    return count


def available_workers():
    count = _available_workers()
    limit = os.environ.get('RESOURCE_UNIVERSAL_CPU_LIMIT')
    if limit is not None:
        if not limit.isascii() or not limit.isdecimal() or int(limit) < 1:
            raise ValueError('Invalid inherited Universal CPU budget')
        count = min(count, int(limit))
    return count


def _memory_status():
    """(installed bytes, free bytes), or None when the system does not tell."""
    try:
        if os.name == 'nt':
            import ctypes

            class MemoryStatus(ctypes.Structure):
                _fields_ = [
                    ('length', ctypes.c_ulong),
                    ('load', ctypes.c_ulong),
                    *[
                        (name, ctypes.c_ulonglong)
                        for name in (
                            'total_phys',
                            'avail_phys',
                            'total_page',
                            'avail_page',
                            'total_virtual',
                            'avail_virtual',
                            'extended',
                        )
                    ],
                ]

            status = MemoryStatus()
            status.length = ctypes.sizeof(status)
            if ctypes.WinDLL('kernel32').GlobalMemoryStatusEx(ctypes.byref(status)):
                # Windows refuses an allocation when either runs out, and memory a process has
                # reserved but not touched yet counts only against the second.
                return status.total_phys, min(status.avail_phys, status.avail_page)
        return tuple(os.sysconf(name) * os.sysconf('SC_PAGE_SIZE') for name in ('SC_PHYS_PAGES', 'SC_AVPHYS_PAGES'))
    except (ValueError, OSError, AttributeError):
        return None


def _available_memory():
    status = _memory_status()
    return status and status[1]


def _installed_memory():
    status = _memory_status()
    return status and status[0]


def available_memory():
    value = _available_memory()
    limit = os.environ.get('RESOURCE_UNIVERSAL_RAM_LIMIT_MIB')
    if limit is not None:
        if not limit.isascii() or not limit.isdecimal() or int(limit) < 1:
            raise ValueError('Invalid inherited Universal RAM budget')
        # resolve_execution already applies its conservative half-memory policy.
        # The cooperative grant is that resulting allowance, not a second half.
        allowance = int(limit) * MIB * 2
        return min(value, allowance) if value is not None else allowance
    return value


def resolve_execution(workers, backend, job_count, largest_job_input_bytes=0, *, expanded_work_bytes=0):
    if workers is not None and (type(workers) is not int or workers < 1):
        raise ValueError('Worker count must be a positive integer or auto')
    if type(job_count) is not int or job_count < 1:
        raise ValueError('Execution requires a positive number of jobs')
    if type(largest_job_input_bytes) is not int or largest_job_input_bytes < 0:
        raise ValueError('Invalid job memory estimate')
    if type(expanded_work_bytes) is not int or expanded_work_bytes < 0:
        raise ValueError('Invalid expanded work memory estimate')
    if backend not in (None, 'serial', 'thread', 'process'):
        raise ValueError('Unknown execution backend')
    cpu = available_workers()
    capacity = min(cpu, PROCESS_LIMIT) if backend in (None, "process") and PROCESS_LIMIT else cpu
    memory = available_memory()
    # Only a report: memory is measured while the jobs run (MeasuredPool), never guessed here.
    estimate = 256 * MIB + max(64 * largest_job_input_bytes, expanded_work_bytes)
    if workers is not None and workers > capacity:
        raise ValueError(
            f'Requested {workers} workers exceeds safe capacity {capacity} '
            f'(CPU {cpu}, executor allowance {capacity})'
        )
    chosen = min(capacity if workers is None else workers, job_count)
    if backend == 'serial':
        if workers is not None and workers != 1:
            raise ValueError('Serial execution permits one worker only')
        chosen = 1
    backend = 'serial' if chosen == 1 else (backend or 'process')
    return {
        'workers': chosen,
        'backend': backend,
        'capacity': capacity,
        'available_cpus': cpu,
        'estimated_worker_bytes': estimate,
        'available_memory_bytes': memory,
        'hard_worker_limit': capacity,
    }


def parse_workers(value):
    if value == 'auto':
        return None
    if not isinstance(value, str) or not value.isascii() or not value.isdecimal():
        raise ValueError('Worker count must be auto or a bounded positive integer')
    try:
        result = int(value)
    except (ValueError, TypeError) as error:
        raise ValueError('Worker count must be auto or a positive integer') from error
    if result < 1:
        raise ValueError('Worker count must be positive')
    return result

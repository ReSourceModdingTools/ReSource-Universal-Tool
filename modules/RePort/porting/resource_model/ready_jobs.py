"""1 list of ready jobs for all pools of a program, whatever they do.

A job starts when it gets a core and its memory in the same step, or it gets neither. So a job that waits holds nothing back:
where one kind does not fit, the next kind takes the core. A thread or worker whose job has ended takes the next ready job of
any pool and keeps its core for it. No pool has threads of its own, and none waits at its end for cores that others could use.

A pool says what its jobs may take: has_place(), at_work(), take(entry), run(entry) and ended(entry). See Pool."""

import collections
import itertools
import os
import threading
import time
import traceback
from concurrent.futures import Executor, Future, ThreadPoolExecutor

from .core_account import FRESH, account

LOOK = 0.05  # seconds between looks for a core that other programs may have given back
AGAIN = 0.5  # seconds between looks for memory when no job of this program ended meanwhile


class Entry:
    """1 job that was given and has not ended."""

    __slots__ = ('pool', 'kind', 'line', 'call', 'future', 'number', 'data', 'need', 'total', 'began', 'core_at', 'held', 'span')

    def __init__(self, pool, kind, call, data=None):
        self.pool, self.kind, self.call, self.data = pool, kind, call, data
        self.line = pool.line(kind, data)
        self.future, self.number, self.need, self.total = Future(), 0, 0, 0  # need, total: see Ready._passes()
        self.began = self.core_at = 0.0  # core_at: seconds without a free core in this program until it was given, then those it waited itself
        self.held = None  # the refusals of its kind for memory


def pass_share():
    from .concurrency import _share

    return _share('resourcePoolPassShare')


class Ready:
    def __init__(self):
        self._lock = threading.Lock()
        self._change = threading.Condition(self._lock)
        self._lines, self._numbers = {}, itertools.count()  # {(pool, its line): jobs in the order given}
        self._no_core, self._closed = 0.0, None  # seconds without a free core so far; since when there is none now
        self._cores, self._news = [], False  # cores that ended jobs leave to the next one; whether something changed for jobs that wait
        self._refused = {}  # {(pool, its line): (when, text, facts)}: no memory
        self._began = time.monotonic()
        self._first, self._since, self._passed = None, 0.0, {}  # the oldest job without memory, since when, and the needs of those that passed it and still run
        self._threads = self._looker = None
        self._asleep = False  # whether the looker sleeps until it is called
        self._said = 0.0, '', 0

    # ------------------------------------------------ for pools

    def add(self, entry):
        with self._lock:
            if self._looker is None:
                # As many as there are jobs at work, each waiting for the next job: what may run is decided here.
                self._threads = ThreadPoolExecutor(1 << 30, 'job')
                self._looker = threading.Thread(target=self._look_on, name='ready-jobs', daemon=True)
                self._looker.start()
                _before_exit(self.drain)
            entry.number, entry.core_at = next(self._numbers), self._without_core()
            self._lines.setdefault((entry.pool, entry.line), collections.deque()).append(entry)
            busy = self._closed is not None and entry.pool.at_work()
            if busy and self._asleep:
                self._change.notify_all()
        if not busy:
            self._start_all()

    def waits(self, pool):
        """How many jobs of a pool wait to begin."""
        with self._lock:
            return sum(len(line) for (its, _), line in self._lines.items() if its is pool)

    def cancel(self, pool):
        with self._lock:
            gone = [entry for key in [key for key in self._lines if key[0] is pool] for entry in self._lines.pop(key)]
        for entry in gone:
            entry.future.cancel()
            entry.future.set_running_or_notify_cancel()
            pool.gone()

    def memory_changed(self):
        with self._lock:
            if self._lines:
                self._news = True
                self._change.notify_all()

    def leave_core(self, entry):
        """A job that did not run on a thread of this program has ended."""
        with self._lock:
            self._passed.pop(entry, None)
            self._cores.append(entry.began)
            self._news = True
            self._change.notify_all()

    def drain(self):
        """What was given is done before the program ends."""
        with self._lock:
            while self._lines:
                self._change.wait(LOOK)

    # ------------------------------------------------ the next job

    def _without_core(self):
        return self._no_core + (time.monotonic() - self._closed if self._closed is not None else 0.0)

    def _core(self, free):
        if free and self._closed is not None:
            self._no_core, self._closed = self._without_core(), None
        elif not free and self._closed is None:
            self._closed = time.monotonic()

    def _passes(self, entry):
        """Whether a job may begin before the oldest one that waits for memory. At first every job that fits may. When that one has
        waited for a share of the time that the program runs, only those beside which it still fits as soon as the jobs that were
        at work before it have ended. Otherwise small work could hold large work back for ever."""
        first = self._first
        if first is None or first is entry or first.need > first.total:  # the last: others hold the memory, not this program
            return True
        now = time.monotonic()
        if now - self._since < pass_share() * (now - self._began):
            return True
        return first.need + sum(self._passed.values()) + entry.pool.need(entry) <= first.total

    def _next(self, core):
        """The next job that may begin, with its core and its memory taken. core: whether there is one already; it is given back
        when no job can use it."""
        for key in [key for key, line in self._lines.items() if self._drop_cancelled(line)]:
            del self._lines[key]
        if self._first and (self._first.pool, self._first.line) not in self._lines:
            self._first = None
        heads = sorted((line[0] for line in self._lines.values()), key=lambda entry: entry.number)
        heads = [entry for entry in heads if entry.pool.has_place()]
        why = None
        if heads and not core:
            if why := account.start():
                # Each pool always has 1 job at work, so that a job that waits for jobs it gave never waits for ever.
                heads = [entry for entry in heads if not entry.pool.at_work()][:1]
                why = why if not heads else account.start(always=True)
            self._core(not why)
            core = not why
        if why or not heads:
            if core:
                account.end()
            self._tell('core' if why else 'limit', why or 'their pools have as many jobs at work as they may', {'jobs': account._jobs} if why else None)
            return None
        now, text, facts = time.monotonic(), '', None
        for entry in heads:
            key = entry.pool, entry.line
            if (known := self._refused.get(key)) and now - known[0] < AGAIN:
                text, facts = known[1:]
                continue
            if not self._passes(entry):
                text = text or f'{entry.kind} would hold back {self._first.kind}, which waits for memory'
                continue
            try:
                refused = entry.pool.take(entry)
            except Exception as error:  # the job ends with it, and the list goes on
                self._remove(key)
                self._raw(self._threads, self._fail, entry, error)
                self._news = True  # the one behind it has not been looked at
                self._change.notify_all()
                continue
            if refused is None:
                self._refused.pop(key, None)
                self._remove(key)
                if self._first is entry:
                    self._first, self._passed = None, {}
                elif self._first:
                    self._passed[entry] = entry.pool.need(entry)
                entry.began, entry.core_at = now, max(0.0, self._without_core() - entry.core_at)
                self._tell('', '', None)
                return entry
            text, facts = refused
            self._refused[key] = now, text, facts
            if text and (self._first is None or entry.number < self._first.number):
                self._first, self._since, self._passed = entry, now, {}
        account.end()
        self._tell('memory', text, facts)
        return None

    def _remove(self, key):
        self._lines[key].popleft()
        if not self._lines[key]:
            del self._lines[key]

    @staticmethod
    def _fail(entry, error):
        if entry.future.set_running_or_notify_cancel():
            entry.future.set_exception(error)
        entry.pool.gone()

    @staticmethod
    def _drop_cancelled(line):
        """Whether nothing is left of a line of jobs."""
        while line and line[0].future.cancelled():
            entry = line.popleft()
            entry.future.set_running_or_notify_cancel()
            entry.pool.gone()
        return not line

    def _tell(self, cause, why, facts):
        """For the report: how many jobs are ready, and why none of them has the next core."""
        import rut_trace

        if not rut_trace.on:
            return
        now, (said, before, had), count = time.monotonic(), self._said, sum(map(len, self._lines.values()))
        # Each start and end of a wait, and in between what has changed, but never a row per job.
        if (not count) != (not had) or count and now - said >= (LOOK if cause != before else AGAIN):
            self._said = now, cause, count
            rut_trace.jobs_ready(n=count, c=cause, h=why, f=facts)

    def _start_all(self, core=None):
        """Begin every job that may. core: since when this thread has one for the next of them."""
        while True:
            with self._lock:
                entry = self._next(core is not None)
                if entry is None and self._lines and self._asleep:
                    self._change.notify_all()
            if entry is None:
                return
            if core is not None:
                entry.began, core = core, None
            self._begin(entry)

    def _begin(self, entry):
        if not entry.future.set_running_or_notify_cancel():
            entry.pool.ended(entry)
            self.leave_core(entry)
        elif entry.pool.on_threads:
            self._raw(self._threads, self._work, entry).add_done_callback(self._tell_error)
        else:
            entry.pool.run(entry)  # it says itself when it has ended

    @staticmethod
    def _tell_error(work):
        if error := work.exception():
            import rut_job_log

            rut_job_log.warn(f'The list of ready jobs failed: {"".join(traceback.format_exception(error))}')

    @staticmethod
    def _raw(executor, function, *args, pool=ThreadPoolExecutor, **kwargs):
        """submit() of Python's own pool without the count of the job log: what passes a job on is no job."""
        submit = pool.submit
        return getattr(submit, '__wrapped__', submit)(executor, function, *args, **kwargs)

    def _work(self, entry):
        """Do a job on this thread, and then those that may begin now."""
        while entry:
            began, future, pool = entry.began, entry.future, entry.pool
            try:
                result, error = pool.run(entry), None
            except BaseException as problem:
                result, error = None, problem
            with self._lock:
                self._passed.pop(entry, None)
                pool.ended(entry)
                self._refused.clear()
                # The core is kept for the next job as long as the count of all programs is fresh. After that they are asked again.
                if fresh := (time.monotonic() - began) * 1000 < FRESH:
                    after = self._next(True)
                else:
                    account.end()
                    after = self._next(False)
                if after and fresh:
                    after.began = began
                if self._lines:
                    self._change.notify_all()
            if after and after.pool.on_threads and after.future.set_running_or_notify_cancel():
                entry = after
            else:
                entry = None
                if after and after.pool.on_threads:
                    after.pool.ended(after)
                    self.leave_core(after)
                elif after:
                    self._begin(after)
            if error is None:
                future.set_result(result)
            else:
                future.set_exception(error)
                error = None
            pool.gone()
            del future, result, pool

    def _look_on(self):
        """Begin jobs for which a core or memory became free without a job of a thread here ending."""
        while True:
            with self._lock:
                if not self._cores and not self._news:
                    self._asleep = not self._lines
                    self._change.wait(None if self._asleep else LOOK)
                    self._asleep = False
                cores, self._cores = self._cores, []
                if self._news:
                    self._news = False
                    self._refused.clear()
            try:
                for core in cores:
                    if (time.monotonic() - core) * 1000 >= FRESH:
                        account.end()
                        core = None
                    self._start_all(core)
                self._start_all()
            except Exception as error:  # the next look goes on
                import rut_job_log

                rut_job_log.warn(f'A look for the next job failed: {type(error).__name__}: {error}')
                time.sleep(LOOK)


def _before_exit(function):
    # The same place where Python waits for the jobs of its own pools, and before it does.
    threading._register_atexit(function)


ready = Ready()


class Pool(Executor):
    """A kind of work on the shared list. It has no threads of its own. workers: the most of its jobs at once, if its caller needs a limit."""

    on_threads = True

    def __init__(self, workers=None):
        self._max_workers, self._limit = workers or os.cpu_count(), workers
        self._open, self._at_work, self._ends, self._shut = 0, 0, threading.Condition(), False

    def submit(self, function, /, *args, **kwargs):
        return self._give(None, None, function, args, kwargs)

    def _give(self, kind, data, function, args, kwargs):
        """The Future of a job. The job log counts it, and its span begins where it was given."""
        def give(self, function, /, *args, **kwargs):
            entry = Entry(self, kind, (function, args, kwargs), data)
            with self._ends:
                if self._shut:
                    raise RuntimeError('cannot schedule new futures after shutdown')
                self._open += 1
            ready.add(entry)
            return entry.future

        if getattr(ThreadPoolExecutor.submit, '_in_job_log', False):
            import rut_job_log

            give = rut_job_log._counted(give)
        return give(self, function, *args, **kwargs)

    def has_place(self):
        return self._limit is None or self._at_work < self._limit

    def at_work(self):
        return self._at_work

    def line(self, kind, data):
        """Jobs of the same line take the same memory: when the first does not fit, the others are not asked."""
        return kind

    def need(self, entry):
        """Bytes that a job usually takes."""
        return 0

    def take(self, entry):
        """Give a job its memory and return None, or return (why it does not fit, the numbers)."""
        from . import concurrency

        if self._at_work and (free := concurrency.free_now()) is not None and free <= 0:
            return 'no memory is free beside the reserve', None
        self._at_work += 1
        return None

    def run(self, entry):
        function, args, kwargs = entry.call
        return function(*args, **kwargs)

    def ended(self, entry):
        """Give back what take() took. The list is locked."""
        self._at_work -= 1

    def gone(self):
        """1 job less: it has ended and its result is there, or it was cancelled."""
        with self._ends:
            self._open -= 1
            self._ends.notify_all()

    def shutdown(self, wait=True, *, cancel_futures=False):
        with self._ends:
            self._shut = True
        if cancel_futures:
            ready.cancel(self)
        if wait:
            with self._ends:
                self._ends.wait_for(lambda: not self._open)


def threads(workers=None):
    """In place of a ThreadPoolExecutor, for work that reads, writes, links or hashes files. Work that starts programs belongs in a
    ProgramPool, which measures their memory, and work that is mostly Python in spread() or a worker_pool(): threads give it 1 core."""
    return Pool(workers)

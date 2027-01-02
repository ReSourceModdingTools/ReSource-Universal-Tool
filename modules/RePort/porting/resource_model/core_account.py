"""The cores of this PC, shared by the jobs of all RUT programs.

RUT uses all cores. Every group of programs may have as many jobs at work as there are cores, whatever else runs: Windows shares
the cores between them. When cores are measured to be idle all the same, because jobs wait for a disk or another program, more
start. A limit that the user sets (--resource-cpu, RESOURCE_UNIVERSAL_CPU_LIMIT) is a ceiling for the jobs of the group.
Each program that runs jobs has a row in a piece of shared memory. One that ends in any way is out of it at the next measurement.

Programs written in C++ take part with the same memory. All values are unsigned 64 bit numbers:
    0        version of this layout, 1
    1 2 3    older measurement: time (GetTickCount64), idle time, whole time (GetSystemTimes, kernel + user) of all cores
    4 5 6    newer measurement, the same
    7 8 9    latest measurement, the same
    10       how many jobs have started beyond the number of cores so far
    11       times of the last RING of those starts, number n at n % RING; 0 when that job has ended
    11+RING  rows of ROW numbers: process (0: free), its creation time, its group (the process that owns the pool),
             the nearest program above it that is at work, also as its process, jobs at work
Read and change it only while holding the mutex. Measuring takes some milliseconds, so it is done only for a job beyond the number
of cores, and only when the latest measurement is older than FRESH."""

import collections
import ctypes
import os
import threading
import time
from contextlib import contextmanager

VERSION, WORDS, RING, ROW = 1, 8192, 1024, 5
STARTS = 11
FIRST = STARTS + RING
ROWS = (WORDS - FIRST) // ROW
NAME = 'Local\\rut-cores-1' + os.environ.get('RUT_ACCOUNT', '')  # RUT_ACCOUNT: another account, for tests
HOLD = 10_000  # milliseconds; a holder needs far less than 1, so after this it is stopped or hangs
WINDOW = 500  # milliseconds that a measurement covers at least
FRESH = 100  # milliseconds that the latest measurement is used for


def ceiling():
    """The most cores that the user lets RUT use, or None without such a limit."""
    own = os.environ.get('RESOURCE_UNIVERSAL_CPU_LIMIT', '')
    return int(own) if own.isascii() and own.isdecimal() and 0 < int(own) < (os.cpu_count() or 1) else None


def allowed(running, cores, busy, most=None):
    """Whether a group with this many jobs at work may start 1 more. busy: cores in use, None while not measured. most: the
    ceiling of the user, which also holds while cores are idle."""
    return running < (most or cores) or (not most and busy is not None and busy + 1 <= cores)


def busy_cores(words, cores):
    """Cores in use between the older and the latest measurement, with the part of the newest starts it could not see yet."""
    began = words[1]
    passed, spent = words[7] - began, words[9] - words[3]
    if not began or passed < WINDOW or spent <= 0:
        return None
    used = cores * (1 - (words[8] - words[2]) / spent)
    return used + sum(min(1, (at - began) / passed) for at in words[STARTS:FIRST] if at > began)


class Account:
    """name: another piece of shared memory, for tests."""

    def __init__(self, name=NAME):
        self._name, self._words, self._mutex, self._lock = name, None, None, threading.Lock()
        self._above, self._told, self._owed, self._jobs = {}, False, 0, 0
        self._beyond = collections.deque()  # the numbers of this program's starts beyond the cores, whose jobs are at work

    def _open(self):
        kernel = self._kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        handle = ctypes.c_void_p
        for function, result, arguments in (
            ('CreateFileMappingW', handle, (handle, handle, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_wchar_p)),
            ('MapViewOfFile', handle, (handle, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_size_t)),
            ('CreateMutexW', handle, (handle, ctypes.c_int, ctypes.c_wchar_p)),
            ('WaitForSingleObject', ctypes.c_uint32, (handle, ctypes.c_uint32)),
            ('ReleaseMutex', ctypes.c_int, (handle,)),
            ('OpenProcess', handle, (ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32)),
            ('CloseHandle', ctypes.c_int, (handle,)),
            ('GetProcessTimes', ctypes.c_int, (handle, *[ctypes.POINTER(ctypes.c_uint64)] * 4)),
            ('GetSystemTimes', ctypes.c_int, (ctypes.POINTER(ctypes.c_uint64),) * 3),
            ('GetTickCount64', ctypes.c_uint64, ()),
        ):
            one = getattr(kernel, function)
            one.restype, one.argtypes = result, arguments
        memory = kernel.CreateFileMappingW(ctypes.c_void_p(-1), None, 4, 0, WORDS * 8, self._name)
        view = memory and kernel.MapViewOfFile(memory, 0xF001F, 0, 0, 0)
        mutex = kernel.CreateMutexW(None, False, self._name + '-lock')
        if not view or not mutex:
            raise ctypes.WinError(ctypes.get_last_error())
        self._mutex, self._words = mutex, (ctypes.c_uint64 * WORDS).from_address(view)

    @contextmanager
    def _hold(self):
        with self._lock:
            if self._words is None:
                self._open()
            # A holder that died gives the mutex over as well (WAIT_ABANDONED); each change is complete in 1 number.
            import rut_trace

            with rut_trace.waits('lock', 'the shared account of cores'):
                taken = self._kernel.WaitForSingleObject(self._mutex, HOLD)
            if taken not in (0, 0x80):
                raise TimeoutError(f'another program held it for {HOLD / 1000:.0f} s')
            try:
                if self._words[0] == 0:
                    self._words[0] = VERSION
                yield self._words
            finally:
                self._kernel.ReleaseMutex(self._mutex)

    def _born(self, pid):
        """Creation time of a running process, 0 when it is gone, None when the system does not tell."""
        handle = self._kernel.OpenProcess(0x101000, False, pid)  # limited query and wait
        if not handle:
            return 0 if ctypes.get_last_error() == 87 else None
        try:
            if self._kernel.WaitForSingleObject(handle, 0) == 0:
                return 0
            times = [ctypes.c_uint64() for _ in range(4)]
            return times[0].value if self._kernel.GetProcessTimes(handle, *map(ctypes.byref, times)) else None
        finally:
            self._kernel.CloseHandle(handle)

    def _measure(self, words):
        now = self._kernel.GetTickCount64()
        if now - words[7] >= FRESH:
            idle, kernel, user = (ctypes.c_uint64() for _ in range(3))
            if not self._kernel.GetSystemTimes(ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user)):
                return None
            words[7:10] = seen = now, idle.value, kernel.value + user.value
            if now - words[4] > 4 * WINDOW:  # nobody looked for a while: what was then says nothing about now
                words[1:4] = words[4:7] = seen
            elif now - words[4] >= WINDOW:
                words[1:4], words[4:7] = words[4:7], seen
        return busy_cores(words, os.cpu_count())

    def _remove_ended(self, words):
        """Take the processes out that are gone. Returns whether there were any."""
        gone = [at for at in self._rows(words) if (born := self._born(words[at])) is not None and born != words[at + 1]]
        for at in gone:
            words[at] = 0
        return bool(gone)

    @staticmethod
    def _rows(words):
        return [FIRST + n * ROW for n, pid in enumerate(words[FIRST : FIRST + ROWS * ROW : ROW]) if pid]

    def _own(self, words, pid, group):
        """The row of a process, made when it has none."""
        rows = self._rows(words)
        if (at := next((at for at in rows if words[at] == pid), None)) is not None:
            if pid in self._above:
                return at
            words[at] = 0  # of an ended process that had the same number
            rows.remove(at)
        if len(rows) == ROWS and self._remove_ended(words):
            rows = self._rows(words)
        taken = set(rows)
        free = next((at for at in range(FIRST, FIRST + ROWS * ROW, ROW) if at not in taken), None)
        if free is None:
            return None
        if pid not in self._above:
            from .job_memory import _above

            self._above[pid] = _above()
        groups = {words[at]: words[at + 2] for at in rows if words[at + 4]}
        above = next((one for one in self._above[pid] if groups.get(one, group) != group), 0)
        words[free + 1 : free + ROW] = self._born(pid) or 0, group, above, 0
        words[free] = pid
        return free

    def _without(self, why):
        if not self._told:
            self._told = True
            import rut_job_log

            rut_job_log.warn(f'The account of cores cannot be used: {why}. Jobs of this program start without it.')

    def start(self, group=None, always=False):
        """Count 1 more job of this process when it may start. Returns '' when it may, else why not.

        group: the process that owns the pool, when this one is its worker. always: start whatever the cores do."""
        if os.name != 'nt':
            return ''
        try:
            return self._start(group or os.getpid(), always)
        except OSError as error:  # the jobs matter more than their count
            self._without(error)
            return ''

    def _start(self, group, always):
        pid = os.getpid()
        with self._hold() as words:
            if words[0] != VERSION:
                return ''
            own = self._own(words, pid, group)
            if own is None:
                self._without(f'no place left for process {pid}')
                return ''
            words[own + 4] -= min(self._owed, words[own + 4])
            self._owed = 0
            cores, most, before = os.cpu_count(), ceiling(), words[4]
            running = self._at_work(words, group)
            if beyond := not allowed(running, cores, None, most):
                busy = self._measure(words)
                if words[4] != before and self._remove_ended(words):
                    running = self._at_work(words, group)
                if not always and not allowed(running, cores, busy, most):
                    self._jobs = running
                    use = 'the use is not measured yet' if busy is None else f'{min(busy, cores):.1f} are in use'
                    limit = f'the limit that was set is {most}' if most else f'{cores} cores'
                    return f'{running} jobs of this group at work, {limit}, {use}'
            if beyond:
                words[STARTS + words[10] % RING] = self._kernel.GetTickCount64()
                self._beyond.append(words[10])
                words[10] += 1
            words[own + 4] += 1
            return ''

    def _at_work(self, words, group):
        """Jobs of the group at work."""
        return sum(words[at + 4] for at in self._rows(words) if words[at + 2] == group)

    def end(self):
        """1 job of this process has ended."""
        if os.name != 'nt':
            return
        try:
            self._end()
        except OSError as error:
            self._owed += 1
            self._without(error)

    def _end(self):
        pid = os.getpid()
        with self._hold() as words:
            # A job that has ended uses no core any more. Left in, short jobs made a PC with free cores look full.
            if self._beyond and (number := self._beyond.popleft()) + RING > words[10]:
                words[STARTS + number % RING] = 0
            for at in self._rows(words) if words[0] == VERSION else ():
                if words[at] == pid and words[at + 4]:
                    words[at + 4] -= 1  # an unused row stays until the process ends: it takes no part

    def wait(self, group=None, always=False):
        """Start 1 more job as soon as it may."""
        began = said = time.monotonic()
        waits = None
        while why := self.start(group, always):
            now = time.monotonic()
            if waits is None:
                import rut_job_log

                waits = rut_job_log.Waiting('a core')
            waits.look(why, jobs=self._jobs)
            if now - said >= max(5.0, said - began):
                rut_job_log.info(f'waits for a core for {rut_job_log.seconds(now - began)}: {why}')
                said = now
            time.sleep(0.05)
        if waits:
            waits.end()
        return time.monotonic() - began


account = Account()

"""Explicit execution settings, independent of native asset identities."""

import importlib
import os
import threading
import time
from concurrent.futures import ProcessPoolExecutor
from concurrent.futures import process as _process
from contextlib import contextmanager
from contextvars import ContextVar
from multiprocessing import get_context

_BATCH = ContextVar('model_conversion_batch', default=None)


@contextmanager
def model_batch():
    """Share lazy spawn workers across sequential projects in a port run."""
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


class MeasuredPool(ProcessPoolExecutor):
    """Every core works; only memory that is really short holds a job back.

    Nothing is guessed from input sizes. The workers' own measured use says what 1 more job can
    take. While that is not free, the next job waits for a running one to end. 1 job always runs.
    """

    def __init__(self, workers, modules=()):
        super().__init__(
            max_workers=workers, mp_context=get_context('spawn'), initializer=_load, initargs=(tuple(modules),)
        )
        self._room = threading.Condition()
        self._running = 0
        self._reading = None, 0.0

    def start(self, workers):
        """Have this many workers ready, started in the background."""

        def run():
            try:
                self.submit(_nothing)
                while True:
                    # 1 at a time, so that a job submitted meanwhile does not wait for all of them.
                    with self._shutdown_lock:
                        if self._shutdown_thread or self._broken or len(self._processes) >= workers:
                            return
                        self._spawn_process()
            except RuntimeError:
                pass  # The run ended first, or the pool broke: the next real job reports that.

        threading.Thread(target=run, name='start-workers', daemon=True).start()

    def _fits(self):
        if not self._running:
            return True
        reading, until = self._reading
        start = time.monotonic()
        # Only a yes may come from the last reading: a no would keep a job waiting for memory that is free again.
        if reading is not None and start < until and self._enough(*reading):
            return True
        used = [value for value in map(process_memory, list(self._processes or ())) if value]
        reading = used, _available_memory()
        # Reading every worker takes time. Measuring gets at most a tenth of it.
        done = time.monotonic()
        self._reading = reading, done + 9 * (done - start)
        return self._enough(*reading)

    def _enough(self, used, free):
        if not used or free is None:
            return True
        now = sorted((value[0] for value in used), reverse=True)
        limit = os.environ.get('RESOURCE_UNIVERSAL_RAM_LIMIT_MIB')
        if limit is not None:
            free = min(free, int(limit) * MIB - sum(now))
        # Running jobs may still grow to the largest use seen; the new one may need as much.
        most = max(value[1] for value in used)
        running = min(self._running, self._max_workers)
        return free >= most * (running + 1) - sum(now[:running])

    def submit(self, function, /, *args, **kwargs):
        with self._room:
            self._room.wait_for(self._fits)
            self._running += 1
        try:
            future = super().submit(function, *args, **kwargs)
        except BaseException:
            self._ended()
            raise
        future.add_done_callback(self._ended)
        return future

    def _ended(self, _=None):
        with self._room:
            self._running -= 1
            self._room.notify_all()


def _nothing():
    pass


def _load(modules):
    """The first thing a worker does. A module that cannot load is reported by the job that needs it."""
    for name in modules:
        try:
            importlib.import_module(name)
        except Exception:
            pass


def process_pool(workers, modules=()):
    batch = _BATCH.get()
    if batch is None:
        return MeasuredPool(workers), False
    if 'pool' not in batch:
        # Spawn grows on demand.
        limit = available_workers()
        if PROCESS_LIMIT is not None:
            limit = min(limit, PROCESS_LIMIT)
        batch['pool'] = MeasuredPool(limit, modules)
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
    pool, _ = process_pool(None, modules)
    pool.start(min(jobs, pool._max_workers))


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


def _available_memory():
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
                return status.avail_phys
        return os.sysconf('SC_AVPHYS_PAGES') * os.sysconf('SC_PAGE_SIZE')
    except (ValueError, OSError, AttributeError):
        return None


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


# Studio MDL/RMDL/VG/RRIG/RSEQ lengths and offsets are signed int32 fields.
INT32_FORMAT_MAX = 2**31 - 1


def memory_byte_budget(format_max=None):
    """Byte bound for in-memory data: the measured RAM allowance (Universal lease
    aware), further bounded by the format's own maximum when it has one."""
    value = available_memory()
    if value is None:
        raise ValueError('Cannot measure available memory for the input budget')
    return value if format_max is None else min(value, format_max)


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

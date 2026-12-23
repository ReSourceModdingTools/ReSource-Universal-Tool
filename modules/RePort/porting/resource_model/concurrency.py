"""Explicit execution settings, independent of native asset identities."""

import os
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


def process_pool(workers):
    batch = _BATCH.get()
    if batch is None:
        return ProcessPoolExecutor(max_workers=workers, mp_context=get_context('spawn')), False
    if 'pool' not in batch:
        # Spawn grows on demand. Both schedulers bound outstanding submissions
        # by each individual project's CPU and memory grant.
        limit = available_workers()
        if PROCESS_LIMIT is not None:
            limit = min(limit, PROCESS_LIMIT)
        batch['pool'] = ProcessPoolExecutor(max_workers=limit, mp_context=get_context('spawn'))
    return batch['pool'], True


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
    # Python vertex objects can expand considerably beyond packed input bytes.
    # This is conservative admission, not an OS memory reservation/guarantee.
    estimate = 256 * MIB + max(64 * largest_job_input_bytes, expanded_work_bytes)
    memory_capacity = int(memory * 0.5) // estimate if memory is not None else 1
    if memory_capacity < 1:
        # The estimate is a heuristic (64x packed input), not a measurement: a large job runs alone
        # instead of being refused.
        memory_capacity = 1
    capacity = max(1, min(capacity, memory_capacity))
    if workers is not None and workers > capacity:
        raise ValueError(
            f'Requested {workers} workers exceeds safe capacity {capacity} '
            f'(CPU {cpu}, executor allowance {capacity}, memory allowance {memory_capacity})'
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
        'memory_capacity': memory_capacity,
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

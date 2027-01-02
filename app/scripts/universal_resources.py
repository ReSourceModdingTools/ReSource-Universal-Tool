"""Cooperative cross-process CPU, RAM and DXGI GPU admission.

Estimates are soft budgets, not OS quotas or reservations. Only actual GPU
backends request GPU leases; compiling HLSL and packing archives remain CPU work.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_job_log
import rut_paths
import rut_scratch
from pathlib import Path
from concurrent.futures import ProcessPoolExecutor
from contextlib import contextmanager
from types import SimpleNamespace
import ctypes, json, os, time, uuid

MIB = 1024**2
ROOT = (rut_paths.WORKSPACE / '.resource-cache/resource-pool')


def integer(value, maximum, name, default):
    if value in (None, 'auto'):
        return default
    text = str(value)
    if not text.isascii() or not text.isdecimal() or len(text) > 20:
        raise ValueError(name + ' must be auto or a bounded positive integer')
    number = int(text)
    if not 1 <= number <= maximum:
        raise ValueError(f'{name} must be 1..{maximum}')
    return number


def handed_down(value, available, name, default):
    """A count that a parent process handed down: an upper bound. What is available can have become less since then,
    for example when the processors of a running job are changed. Only a value that is no count is an error."""
    return min(available, integer(value, (1 << 64) - 1, name, default))


def cpu_count():
    count = max(1, (getattr(os, 'process_cpu_count', os.cpu_count)() or 1))
    if hasattr(os, 'sched_getaffinity'):
        count = min(count, len(os.sched_getaffinity(0)))
    elif os.name == 'nt':
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.GetCurrentProcess.restype = ctypes.c_void_p
        kernel.GetProcessAffinityMask.argtypes = [
            ctypes.c_void_p,
            ctypes.POINTER(ctypes.c_size_t),
            ctypes.POINTER(ctypes.c_size_t),
        ]
        mask = ctypes.c_size_t()
        system = ctypes.c_size_t()
        if kernel.GetProcessAffinityMask(kernel.GetCurrentProcess(), ctypes.byref(mask), ctypes.byref(system)):
            count = min(count, mask.value.bit_count() or 1)
    return max(1, count)


def memory():
    if os.name == 'nt':

        class Status(ctypes.Structure):
            _fields_ = [('length', ctypes.c_ulong), ('load', ctypes.c_ulong)] + [
                (n, ctypes.c_uint64)
                for n in (
                    'total',
                    'available',
                    'page_total',
                    'page_available',
                    'virtual_total',
                    'virtual_available',
                    'extended',
                )
            ]

        value = Status()
        value.length = ctypes.sizeof(value)
        if not ctypes.WinDLL('kernel32').GlobalMemoryStatusEx(ctypes.byref(value)):
            raise OSError('Cannot query available RAM')
        return value.total, min(value.available, value.page_available)  # an allocation fails at whichever ends first
    return os.sysconf('SC_PHYS_PAGES') * os.sysconf('SC_PAGE_SIZE'), os.sysconf('SC_AVPHYS_PAGES') * os.sysconf(
        'SC_PAGE_SIZE'
    )


def cpu_budget():
    capacity = cpu_count()
    return handed_down(os.environ.get('RESOURCE_UNIVERSAL_CPU_HINT', 'auto'), capacity, 'CPU budget', capacity)


def staging_workers(jobs):
    # File staging uses logical CPU slots, independent of model-converter RAM estimates.
    capacity = cpu_count()
    granted = handed_down(os.environ.get('RESOURCE_UNIVERSAL_CPU_LIMIT'), capacity, 'Inherited CPU limit', cpu_budget())
    return min(jobs, granted)


def pool_workers(requested, jobs, *, worker_mib=256):
    """Existing inner pools share their owning job's CPU/RAM allowance."""
    if type(jobs) is not int or jobs < 0 or type(worker_mib) is not int or worker_mib < 1:
        raise ValueError('Invalid inner pool work or memory estimate')
    if not jobs:
        return 0
    capacity = cpu_count()
    limit = os.environ.get('RESOURCE_UNIVERSAL_CPU_LIMIT', 'auto')
    admitted = handed_down(limit, capacity, 'Inherited CPU limit', capacity)
    desired = integer('auto' if requested in (None, 0) else requested, capacity, 'Workers', admitted)
    _, available = memory()
    inherited_ram = os.environ.get('RESOURCE_UNIVERSAL_RAM_LIMIT_MIB')
    if inherited_ram:
        available = min(available, integer(inherited_ram, ((1 << 64) - 1) // MIB, 'Inherited RAM limit', 1) * MIB)
    return max(1, min(desired, admitted, jobs, max(1, available // (worker_mib * MIB))))


def file_threads(workers=None):
    """In place of a ThreadPoolExecutor, for work that reads, writes, links or hashes files: its jobs take their cores from the
    1 list of ready jobs of the program. workers: the most at once, if the caller needs a limit."""
    find_runner()
    from resource_model.ready_jobs import threads

    return threads(workers)


def python_jobs(function, items):
    """[function(item)] in order, for work that is mostly Python: in worker processes, because threads take turns on 1 core.
    function, the items and the results are pickled, so it is a function of a module."""
    items = list(items)
    if len(items) < 2:
        return [function(item) for item in items]
    find_runner()
    from resource_model.concurrency import spread, worker_pool

    if (rows := spread(function, items)) is not None:
        return list(rows)
    with worker_pool() as pool:
        return list(pool.map(function, items))


def program_jobs(name, workers=None, size=None):
    """A pool for jobs that each wait for a program they start: each waits for a core and for the memory that its program was measured
    to need. name: the kind of the jobs. size: see ProgramPool. workers: only where the jobs themselves set a limit."""
    find_runner()
    from resource_model.concurrency import ProgramPool

    return ProgramPool(workers, name=name, size=size)


def find_runner():
    """Make the folder of the shared runner known to Python, under the 1 name that every part of a program uses for it."""
    porting = str(Path(__file__).resolve().parents[2] / 'modules/RePort/porting')
    if porting not in sys.path:
        sys.path.append(porting)


class WorkerLifetime:
    """Closing a timed-out/cancelled worker also terminates its descendants."""

    def __init__(self, child, memory_mib=0):
        self.child = child
        self.handle = None
        if os.name != 'nt':
            return
        import ctypes
        from ctypes import wintypes as w

        class Basic(ctypes.Structure):
            _fields_ = [
                ('processTime', ctypes.c_longlong),
                ('jobTime', ctypes.c_longlong),
                ('flags', w.DWORD),
                ('minimum', ctypes.c_size_t),
                ('maximum', ctypes.c_size_t),
                ('active', w.DWORD),
                ('affinity', ctypes.c_size_t),
                ('priority', w.DWORD),
                ('scheduling', w.DWORD),
            ]

        class IO(ctypes.Structure):
            _fields_ = [('counter' + str(i), ctypes.c_ulonglong) for i in range(6)]

        class Limits(ctypes.Structure):
            _fields_ = [
                ('basic', Basic),
                ('io', IO),
                ('processMemory', ctypes.c_size_t),
                ('jobMemory', ctypes.c_size_t),
                ('peakProcess', ctypes.c_size_t),
                ('peakJob', ctypes.c_size_t),
            ]

        k = ctypes.WinDLL('kernel32', use_last_error=True)
        self.kernel = k
        k.CreateJobObjectW.argtypes = [ctypes.c_void_p, w.LPCWSTR]
        k.CreateJobObjectW.restype = w.HANDLE
        k.SetInformationJobObject.argtypes = [w.HANDLE, ctypes.c_int, ctypes.c_void_p, w.DWORD]
        k.AssignProcessToJobObject.argtypes = [w.HANDLE, w.HANDLE]
        k.CloseHandle.argtypes = [w.HANDLE]
        handle = k.CreateJobObjectW(None, None)
        limits = Limits()
        limits.basic.flags = 0x2000
        if memory_mib:
            limits.basic.flags |= 0x200
            limits.jobMemory = memory_mib * 1024 * 1024
        if (
            not handle
            or not k.SetInformationJobObject(handle, 9, ctypes.byref(limits), ctypes.sizeof(limits))
            or not k.AssignProcessToJobObject(handle, int(child._handle))
        ):
            if handle:
                k.CloseHandle(handle)
            child.kill()
            child.wait()
            raise OSError('Cannot establish workflow worker lifetime boundary')
        self.handle = handle

    def close(self):
        if self.handle:
            self.kernel.CloseHandle(self.handle)
            self.handle = None
        elif os.name != 'nt':
            import signal

            try:
                os.killpg(self.child.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass


class WorkerPool(ProcessPoolExecutor):
    """The process pool of every RUT script: no worker outlives the program that made the pool.

    Windows leaves the children of a stopped program running, and a waiting worker holds its own queue open, so it never
    learns that nobody is left. Each worker therefore watches its parent, and takes all it started along when it ends.
    """

    def __init__(self, max_workers, *, initializer=None, initargs=(), **options):
        if os.name == 'nt':
            max_workers = min(max_workers, 61)  # the most processes that a pool can wait for on Windows
        super().__init__(max_workers, initializer=_begin_worker, initargs=(initializer, initargs), **options)


def _begin_worker(initializer, initargs):
    from multiprocessing import connection, parent_process
    import threading

    global _own_lifetime
    if os.name == 'nt':
        nothing = lambda: None
        # -1 is this process itself. The handle closes with it, and Windows then ends what it started.
        _own_lifetime = WorkerLifetime(SimpleNamespace(_handle=-1, kill=nothing, wait=nothing))
    parent = parent_process()

    def watch():
        connection.wait([parent.sentinel])
        os._exit(1)

    threading.Thread(target=watch, daemon=True, name='parent').start()
    if initializer:
        initializer(*initargs)


def _process(pid):
    """Creation identity, None only when definitely gone; unknown stays live."""
    if os.name != 'nt':
        try:
            return Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()[19]
        except FileNotFoundError:
            return None
        except OSError:
            return 'unknown'
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.OpenProcess.argtypes = [ctypes.c_ulong, ctypes.c_int, ctypes.c_ulong]
    kernel.OpenProcess.restype = ctypes.c_void_p
    kernel.CloseHandle.argtypes = [ctypes.c_void_p]
    kernel.GetProcessTimes.argtypes = [ctypes.c_void_p, *([ctypes.POINTER(ctypes.c_uint64)] * 4)]
    handle = kernel.OpenProcess(0x1000, False, pid)
    if not handle:
        return None if ctypes.get_last_error() == 87 else 'unknown'
    try:
        values = [ctypes.c_uint64() for _ in range(4)]
        if not kernel.GetProcessTimes(handle, *(ctypes.byref(v) for v in values)):
            return 'unknown'
        return None if values[1].value else str(values[0].value)
    finally:
        kernel.CloseHandle(handle)


def gpu_info():
    """Read DXGI local budget and D3D feature level, independent of GPU vendor.

    DXGI Budget/CurrentUsage are per-process OS estimates, not global free VRAM.
    Shared Tool claims are separately subtracted during admission.
    """
    if os.name != 'nt':
        return []
    import uuid as uu

    class Guid(ctypes.Structure):
        _fields_ = [('bytes', ctypes.c_ubyte * 16)]

    def guid(text):
        return Guid((ctypes.c_ubyte * 16).from_buffer_copy(uu.UUID(text).bytes_le))

    def call(ptr, slot, restype, *types):
        table = ctypes.cast(ptr, ctypes.POINTER(ctypes.POINTER(ctypes.c_void_p))).contents
        return ctypes.WINFUNCTYPE(restype, ctypes.c_void_p, *types)(table[slot])

    def release(ptr):
        if ptr:
            call(ptr, 2, ctypes.c_ulong)(ptr)

    class Desc(ctypes.Structure):
        _fields_ = [
            ('description', ctypes.c_wchar * 128),
            ('vendor', ctypes.c_uint),
            ('device', ctypes.c_uint),
            ('subsystem', ctypes.c_uint),
            ('revision', ctypes.c_uint),
            ('dedicated', ctypes.c_size_t),
            ('system', ctypes.c_size_t),
            ('shared', ctypes.c_size_t),
            ('luid_low', ctypes.c_ulong),
            ('luid_high', ctypes.c_long),
            ('flags', ctypes.c_uint),
        ]

    class Budget(ctypes.Structure):
        _fields_ = [(n, ctypes.c_uint64) for n in ('budget', 'usage', 'available_reservation', 'reservation')]

    factory = ctypes.c_void_p()
    result = []
    dxgi = ctypes.WinDLL('dxgi')
    create = dxgi.CreateDXGIFactory1
    create.argtypes = [ctypes.POINTER(Guid), ctypes.POINTER(ctypes.c_void_p)]
    create.restype = ctypes.c_long
    if create(ctypes.byref(guid('770aae78-f26f-4dba-a829-253c83d1b387')), ctypes.byref(factory)) < 0:
        return []
    try:
        for index in range(16):
            adapter = ctypes.c_void_p()
            advanced = ctypes.c_void_p()
            if (
                call(factory, 12, ctypes.c_long, ctypes.c_uint, ctypes.POINTER(ctypes.c_void_p))(
                    factory, index, ctypes.byref(adapter)
                )
                < 0
            ):
                break
            try:
                desc = Desc()
                if (
                    call(adapter, 10, ctypes.c_long, ctypes.POINTER(Desc))(adapter, ctypes.byref(desc)) < 0
                    or desc.flags & 2
                ):
                    continue
                if (
                    call(adapter, 0, ctypes.c_long, ctypes.POINTER(Guid), ctypes.POINTER(ctypes.c_void_p))(
                        adapter, ctypes.byref(guid('645967a4-1392-4310-a798-8053ce3e93fd')), ctypes.byref(advanced)
                    )
                    < 0
                ):
                    continue
                budget = Budget()
                if (
                    call(advanced, 14, ctypes.c_long, ctypes.c_uint, ctypes.c_uint, ctypes.POINTER(Budget))(
                        advanced, 0, 0, ctypes.byref(budget)
                    )
                    < 0
                ):
                    continue
                feature = ctypes.c_uint()
                levels = (ctypes.c_uint * 4)(0xB100, 0xB000, 0xA100, 0xA000)
                probe = ctypes.WinDLL('d3d11').D3D11CreateDevice
                probe.argtypes = [
                    ctypes.c_void_p,
                    ctypes.c_uint,
                    ctypes.c_void_p,
                    ctypes.c_uint,
                    ctypes.POINTER(ctypes.c_uint),
                    ctypes.c_uint,
                    ctypes.c_uint,
                    ctypes.c_void_p,
                    ctypes.POINTER(ctypes.c_uint),
                    ctypes.c_void_p,
                ]
                probe.restype = ctypes.c_long
                if probe(adapter, 0, None, 0, levels, 4, 7, None, ctypes.byref(feature), None) < 0:
                    continue
                result.append(
                    dict(
                        id=f'{desc.luid_high&0xffffffff:08x}{desc.luid_low:08x}',
                        name=desc.description,
                        feature_level=feature.value,
                        budget_bytes=budget.budget,
                        process_usage_bytes=budget.usage,
                        dedicated_bytes=desc.dedicated,
                    )
                )
            finally:
                release(advanced)
                release(adapter)
    finally:
        release(factory)
    return result


@contextmanager
def _locked():
    ROOT.mkdir(parents=True, exist_ok=True)
    if ROOT.is_symlink() or (getattr(ROOT, 'is_junction', lambda: False)()):
        raise ValueError('Resource pool must not be a reparse point')
    with (ROOT / 'pool.lock').open('a+b') as handle:
        deadline = time.monotonic() + 86400
        waits = rut_job_log.Waiting(f'the lock {ROOT / "pool.lock"}')
        while True:
            try:
                handle.seek(0)
                if os.name == 'nt':
                    import msvcrt

                    msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
                else:
                    import fcntl

                    fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except OSError:
                if time.monotonic() > deadline:
                    raise TimeoutError('Resource pool lock is busy')
                waits.look(lambda: rut_job_log.holders(ROOT / 'pool.lock'))
                time.sleep(0.05)
        waits.end()
        try:
            yield
        finally:
            handle.seek(0)
            if os.name == 'nt':
                msvcrt.locking(handle.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                fcntl.flock(handle, fcntl.LOCK_UN)


def _read():
    path = ROOT / 'leases.json'
    if not path.exists():
        return []
    if path.stat().st_size > 512 * 1024 * 1024:
        raise ValueError('Resource lease state exceeds limit')
    rows = json.loads(path.read_text(encoding='utf-8'))
    if not isinstance(rows, list) or len(rows) > 10_000_000:
        raise ValueError('Invalid resource lease state')
    cpu_limit = max(64, cpu_count() * 2)
    live = []
    for row in rows:
        if (
            not isinstance(row, dict)
            or not all(type(row.get(k)) is int and row[k] >= 0 for k in ('pid', 'cpu', 'ram', 'vram'))
            or not 1 <= row['pid'] <= 0xFFFFFFFF
            or row['cpu'] > cpu_limit
            or row['ram'] > (1 << 64) - 1
            or row['vram'] > (1 << 64) - 1
            or not isinstance(row.get('token'), str)
            or not isinstance(row.get('process'), str)
        ):
            raise ValueError('Invalid resource lease row')
        owner = _process(row['pid'])
        if owner is not None and (owner == 'unknown' or row['process'] == 'unknown' or owner == row['process']):
            live.append(row)
    return live


def _write(rows):
    path = ROOT / ('leases-' + uuid.uuid4().hex + '.tmp')
    try:
        with path.open('w', encoding='utf-8') as stream:
            json.dump(rows, stream)
            stream.flush()
            os.fsync(stream.fileno())  # a power loss after the rename would leave a list of zero bytes
        if path.stat().st_size > 512 * 1024 * 1024:
            raise ValueError('Resource lease state exceeds limit')
        # A virus scanner or indexer opens the file without the pool lock.
        rut_scratch.replace(path, ROOT / 'leases.json')
    finally:
        path.unlink(missing_ok=True)


def snapshot(gpu=False):
    total, available = memory()
    with _locked():
        rows = _read()
        _write(rows)
    return dict(
        schema='resource-hardware-pool-v1',
        cpus=cpu_count(),
        available_ram_bytes=available,
        total_ram_bytes=total,
        gpus=gpu_info() if gpu else [],
        leases=rows,
        policy='cooperative estimated budgets; not hard quotas',
    )


def pool_share(key):
    """Cooperative pool share from the settings store (same keys as C++ resource_pool.cpp)."""
    from universal_worker import settings

    value = settings().get(key)
    if type(value) not in (int, float) or not 0 < value <= 1:
        raise ValueError(f'{key} must be a share in (0,1] (foundation/profiles/universal-settings-defaults.json)')
    return value


@contextmanager
def lease(
    *,
    cpu='auto',
    memory_mib='auto',
    gpu=False,
    gpu_workers='auto',
    vram_mib='auto',
    timeout=86400,
    cancel=None,
    _backend_only=False,
    memory_base_mib=None,
    memory_per_cpu_mib=1,
):
    """Record a running job. No job takes cores away from another: each may use every core it is allowed, and
    the system shares them. RAM is claimed only when the caller knows the amount; otherwise the pools
    measure what is free while they run (resource_model.concurrency.MeasuredPool)."""
    if not 1 <= timeout <= 86400:
        raise ValueError('Resource wait timeout must be 1..86400 seconds')
    capacity = cpu_count()
    adaptive = cpu in (None, 'auto') and not _backend_only
    want = 0 if _backend_only else integer(cpu, capacity, 'Resource CPU threads', capacity)
    if adaptive:
        want = min(want, cpu_budget())
    if memory_base_mib is not None and not 0 <= memory_base_mib <= 1048576 or not 1 <= memory_per_cpu_mib <= 1048576:
        raise ValueError('Invalid backend memory model')
    total, available = memory()
    known = 0 if memory_base_mib is None else memory_base_mib + memory_per_cpu_mib * want
    ram = integer(memory_mib, ((1 << 64) - 1) // MIB, 'Resource RAM MiB', known) * MIB
    if _backend_only:
        # A GPU phase inside an admitted job is already covered by its RAM
        # estimate. Double charging can deadlock a fully occupied CPU pool.
        inherited = os.environ.get('RESOURCE_UNIVERSAL_LEASE')
        with _locked():
            parents = _read()
        if any(r['token'] == inherited and (not r['ram'] or r['ram'] >= ram) for r in parents):
            ram = 0
    adapters = gpu_info() if gpu else []
    if gpu and not adapters:
        raise ValueError('GPU backend requested but no DXGI budget/D3D adapter is available')
    # Native default-adapter D3D11 backends use enumeration adapter zero, not
    # whichever integrated/shared-memory adapter reports the largest budget.
    adapter = adapters[0] if adapters else None
    vram = integer(vram_mib, ((1 << 64) - 1) // MIB, 'Resource VRAM MiB', 256) * MIB if gpu else 0
    gpu_limit = integer(gpu_workers, 64, 'GPU workers', 64)

    token = uuid.uuid4().hex
    pid = os.getpid()
    identity = _process(pid)
    start = time.monotonic()
    waits = rut_job_log.Waiting('a place in the resource pool')
    granted = None
    while granted is None:
        if cancel is not None and cancel.is_set():
            raise RuntimeError('Resource wait cancelled')
        _, available = memory()
        if gpu:
            current = next((x for x in gpu_info() if x['id'] == adapter['id']), None)
            if current:
                adapter = current
        # Settings files are read before taking the cross-process lock, never while holding it.
        ram_total_share = pool_share('resourcePoolRamTotalShare')
        ram_available_share = pool_share('resourcePoolRamAvailableShare')
        vram_share = pool_share('resourcePoolVramBudgetShare') if gpu else 0
        with _locked():
            rows = _read()
            gpu_rows = [r for r in rows if r.get('gpu') == (adapter['id'] if adapter else None) and r.get('vram', 0)]
            ram_room = min(
                int(total * ram_total_share) - sum(r['ram'] for r in rows),
                int(available * ram_available_share),
            )
            effective_limit = min([gpu_limit, *[r.get('gpu_limit', 64) for r in gpu_rows]])
            gpu_room = not gpu or (
                len(gpu_rows) < effective_limit
                and sum(r['vram'] for r in gpu_rows) + vram
                <= max(
                    0,
                    int(adapter['budget_bytes'] * vram_share)
                    - adapter['process_usage_bytes'],
                )
            )
            # An oversized estimate can take the pool exclusively. A nested
            # backend may share its own parent reservation.
            alone = not rows or (_backend_only and all(r['token'] == inherited for r in rows))
            fits = not ram or ram_room >= ram
            exclusive = alone and not (fits and gpu_room)
            blocked = any(r.get('exclusive') and not (_backend_only and r['token'] == inherited) for r in rows)
            if (
                len(rows) < 10_000_000
                and not blocked
                and (exclusive or (fits and gpu_room))
            ):
                granted = dict(
                    exclusive=exclusive,
                    token=token,
                    pid=pid,
                    process=identity,
                    cpu=want,
                    ram=ram,
                    gpu=adapter['id'] if adapter else None,
                    vram=vram,
                    gpu_limit=gpu_limit,
                    started=time.time(),
                )
                rows.append(granted)
            _write(rows)
        if granted is None:
            if time.monotonic() - start >= timeout:
                raise TimeoutError('Waiting for available CPU/RAM/GPU resource budget timed out')
            waits.look(f'{len(rows)} others have one')
            time.sleep(0.2)
    waits.end()
    try:
        yield granted
    finally:
        with _locked():
            _write([r for r in _read() if r['token'] != token])


@contextmanager
def gpu_phase(*, memory_mib=64, cancel=None):
    """Share one actual D3D phase with native children, avoiding double claims."""
    with lease(
        gpu=True,
        _backend_only=True,
        memory_mib=memory_mib,
        gpu_workers=os.environ.get('RESOURCE_UNIVERSAL_GPU_WORKERS', 'auto'),
        vram_mib=os.environ.get('RESOURCE_UNIVERSAL_VRAM_MIB', 'auto'),
        cancel=cancel,
    ) as granted:
        previous = os.environ.get('RESOURCE_UNIVERSAL_GPU_LEASE')
        os.environ['RESOURCE_UNIVERSAL_GPU_LEASE'] = granted['token']
        try:
            yield granted
        finally:
            if previous is None:
                os.environ.pop('RESOURCE_UNIVERSAL_GPU_LEASE', None)
            else:
                os.environ['RESOURCE_UNIVERSAL_GPU_LEASE'] = previous


@contextmanager
def dispatch(tool, args):
    """Normal workers own leases; orchestration/control actions do not."""
    names = {
        '--resource-cpu': 'cpu',
        '--resource-memory-mib': 'memory_mib',
        '--resource-gpu-workers': 'gpu_workers',
        '--resource-vram-mib': 'vram_mib',
    }
    options = {}
    index = 0
    while index < len(args):
        key, sep, value = args[index].partition('=')
        if sep and key in names:
            options[names[key]] = value
            del args[index]
        elif args[index] in names:
            if index + 1 >= len(args):
                raise ValueError('Missing resource option value')
            options[names[args[index]]] = args[index + 1]
            del args[index : index + 2]
        else:
            index += 1
    envnames = {
        'cpu': 'RESOURCE_UNIVERSAL_CPU_HINT',
        'memory_mib': 'RESOURCE_UNIVERSAL_RAM_MIB',
        'gpu_workers': 'RESOURCE_UNIVERSAL_GPU_WORKERS',
        'vram_mib': 'RESOURCE_UNIVERSAL_VRAM_MIB',
    }
    maxima = {
        'cpu': cpu_count(),
        'memory_mib': ((1 << 64) - 1) // MIB,
        'gpu_workers': 64,
        'vram_mib': ((1 << 64) - 1) // MIB,
    }
    for key, value in options.items():
        integer(value, maxima[key], key, 1)
    previous = {envnames[k]: os.environ.get(envnames[k]) for k in options}
    # The memory limit counts everything that the first command starts, also what it starts without a pool.
    previous['RESOURCE_UNIVERSAL_RAM_ROOT'] = os.environ.get('RESOURCE_UNIVERSAL_RAM_ROOT')
    os.environ.setdefault('RESOURCE_UNIVERSAL_RAM_ROOT', str(os.getpid()))
    for key, value in options.items():
        os.environ[envnames[key]] = str(value)
    try:
        with _dispatch_lease(tool, args, options):
            yield
    finally:
        for key, value in previous.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value


@contextmanager
def _dispatch_lease(tool, args, options):
    options = dict(options)
    if options.get('cpu') == 'auto':
        options.pop('cpu')
    native_parallel = tool == 'native-analysis' and args[:1] in (['analyze'], ['ghidra'])
    native_control = tool == 'native-analysis' and args[:1] in (
        [name]
        for name in (
            'perf-capture',
            'perf-gpu-capture',
            'dxcap-capture',
            'renderdoc-capture',
            'runtime-trace',
            'debug-control',
            'live-snapshot',
            'catalog',
            'workbench',
            'investigate',
            'progress',
            'packet',
            'finding',
            'import-findings',
            'search',
            'xref',
        )
    )
    if (
        tool in ('pipeline', 'conversion-batch', 'project', 'catalog')
        or native_control
        or (tool == 'maps' and args[:1] == ['deliver'])
        or any(a in ('--help', 'help') for a in args)
    ):
        yield
        return
    # Nested modules reuse the parent's CPU claim; GPU backend leases remain explicit.
    inherited = os.environ.get('RESOURCE_UNIVERSAL_LEASE')
    with _locked():
        rows = _read()
    parent = next((r for r in rows if r['token'] == inherited), None)
    if parent:
        # A nested stage may narrow the parent grant, never expand it.
        old = os.environ.get('RESOURCE_UNIVERSAL_CPU_LIMIT')
        cap = cpu_count()
        granted = min(
            parent['cpu'],
            handed_down(old, cap, 'Inherited CPU limit', cap),
            integer(options.get('cpu'), cap, 'CPU threads', cap),
        )
        os.environ['RESOURCE_UNIVERSAL_CPU_LIMIT'] = str(max(1, granted))
        try:
            yield
        finally:
            if old is None:
                os.environ.pop('RESOURCE_UNIVERSAL_CPU_LIMIT', None)
            else:
                os.environ['RESOURCE_UNIVERSAL_CPU_LIMIT'] = old
        return
    hint = str(cpu_budget())
    flag = {'models': '--workers', 'porting': '--model-workers'}.get(tool)
    explicit = args[args.index(flag) + 1] if flag and flag in args and args.index(flag) + 1 < len(args) else 'auto'
    if native_parallel:

        def number(flag, default):
            if flag not in args or args.index(flag) + 1 >= len(args):
                return default
            value = args[args.index(flag) + 1]
            return default if value == '0' else integer(value, cpu_count(), flag, default)

        threads = number('--threads', cpu_count()) if args[0] == 'ghidra' else number('--threads-per-worker', 1)
        workers = 1 if args[0] == 'ghidra' else number('--workers', 0) or max(1, cpu_count() // threads)
        options.setdefault('cpu', str(threads * workers))
        if '--memory-budget-mib' in args and (budget := args[args.index('--memory-budget-mib') + 1]) != '0':
            options.setdefault('memory_mib', budget)
    # Every command may use every core. What it runs side by side is up to its own pools.
    options.setdefault('cpu', explicit if explicit != 'auto' else hint)
    options.setdefault('memory_mib', os.environ.get('RESOURCE_UNIVERSAL_RAM_MIB', 'auto'))
    options.setdefault('gpu_workers', os.environ.get('RESOURCE_UNIVERSAL_GPU_WORKERS', 'auto'))
    options.setdefault('vram_mib', os.environ.get('RESOURCE_UNIVERSAL_VRAM_MIB', 'auto'))
    with lease(**options) as granted:
        keys = (
            'RESOURCE_UNIVERSAL_CPU_LIMIT',
            'RESOURCE_UNIVERSAL_RAM_LIMIT_MIB',
            'RESOURCE_UNIVERSAL_RAM_ROOT',
            'RESOURCE_UNIVERSAL_LEASE',
            'RESOURCE_UNIVERSAL_GPU_WORKERS',
            'RESOURCE_UNIVERSAL_VRAM_MIB',
        )
        old = {key: os.environ.get(key) for key in keys}
        os.environ['RESOURCE_UNIVERSAL_CPU_LIMIT'] = str(granted['cpu'])
        os.environ['RESOURCE_UNIVERSAL_LEASE'] = granted['token']
        if granted['ram']:
            os.environ['RESOURCE_UNIVERSAL_RAM_LIMIT_MIB'] = str(max(1, granted['ram'] // MIB))
            # The limit is for everything this command starts, together. Inside a smaller limit that one stays.
            if not (outer := old['RESOURCE_UNIVERSAL_RAM_LIMIT_MIB']) or granted['ram'] // MIB < int(outer):
                os.environ['RESOURCE_UNIVERSAL_RAM_ROOT'] = str(os.getpid())
            else:
                os.environ['RESOURCE_UNIVERSAL_RAM_LIMIT_MIB'] = outer
        os.environ['RESOURCE_UNIVERSAL_GPU_WORKERS'] = str(options.get('gpu_workers', 'auto'))
        os.environ['RESOURCE_UNIVERSAL_VRAM_MIB'] = str(options.get('vram_mib', 'auto'))
        try:
            yield
        finally:
            for key, value in old.items():
                if value is None:
                    os.environ.pop(key, None)
                else:
                    os.environ[key] = value

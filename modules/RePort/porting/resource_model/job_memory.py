"""What jobs need, as it was measured: the memory and cores of a job's programs, the needs of earlier jobs of its kind, and
the memory that the running jobs of all RUT processes have not taken yet."""

import atexit
import contextlib
import json
import math
import os
import subprocess
import tempfile
import threading
import time
from contextlib import contextmanager
from pathlib import Path

import rut_paths
import rut_scratch
from universal_resources import _process

_current = threading.local()  # .usage: the Usage of the job that this thread works on


class Usage:
    """The programs of 1 job with everything they start: memory in use together now and at the most, and CPU time.

    Windows counts this itself, so a short peak is not missed and a program that has ended still counts."""

    def __init__(self):
        self.started, self.pid, self._job, self._ended = False, None, None, None
        if os.name != 'nt':
            return
        import ctypes
        from ctypes import wintypes

        self._ct = ctypes
        kernel = self._kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.CreateJobObjectW.restype = wintypes.HANDLE
        kernel.CreateJobObjectW.argtypes = [ctypes.c_void_p, wintypes.LPCWSTR]
        kernel.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
        kernel.QueryInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD, ctypes.c_void_p]
        kernel.CloseHandle.argtypes = [wintypes.HANDLE]
        self._job = kernel.CreateJobObjectW(None, None)

    def add(self, handle, pid=None):
        """Count a program from now on."""
        self.pid = self.pid or pid
        if self._job and self._kernel.AssignProcessToJobObject(self._job, int(handle)):
            self.started = True

    def _ask(self, kind, values):
        data = (self._ct.c_uint64 * values)()
        fine = self._job and self._kernel.QueryInformationJobObject(self._job, kind, data, self._ct.sizeof(data), None)
        return data if fine else [0] * values

    def read(self):
        """(bytes in use now, most bytes in use at the same time, CPU seconds)."""
        if self._ended:
            return self._ended
        if not self.started:
            return 0, 0, 0.0
        now, most = self._ask(28, 2)  # JobObjectMemoryUsageInformation
        time_user, time_kernel = self._ask(1, 6)[:2]  # JobObjectBasicAccountingInformation
        return now, most, (time_user + time_kernel) / 1e7

    def close(self):
        """Keep the last reading and give the handle back. The programs go on."""
        if self._ended is None:
            _, most, cpu = self.read()
            self._ended = 0, most, cpu
            if self._job:
                self._kernel.CloseHandle(self._job)
                self._job = None
        return self._ended

    @contextmanager
    def count(self):
        """Every program that this thread starts meanwhile belongs to the job."""
        before, _current.usage = getattr(_current, 'usage', None), self
        try:
            yield self
        finally:
            _current.usage = before


def _count_programs():
    begin = subprocess.Popen.__init__
    if getattr(begin, '_counted_for_jobs', False):
        return

    def start(self, *args, **options):
        begin(self, *args, **options)
        if (usage := getattr(_current, 'usage', None)) and getattr(self, '_handle', None):
            usage.add(self._handle, self.pid)

    start._counted_for_jobs = True
    subprocess.Popen.__init__ = start


_count_programs()


# ---------------------------------------------------------------- what earlier jobs of a kind needed


class History:
    """{kind: {size: [usual bytes, most bytes]}}. Sizes are kept by their power of 2. The usual value follows each measurement.
    The most counts at once when it is higher and else follows slowly, so 1 light job does not hide what the heaviest needs."""

    def __init__(self, path=None):
        self.path, self._lock, self._kinds, self._new = path, threading.Lock(), None, {}

    def _file(self):
        return self.path or rut_paths.WORKSPACE / '.resource-cache/job-memory.json'

    def _read(self):
        try:
            value = json.loads(self._file().read_text(encoding='utf-8'))
            return {kind: {int(size): (int(usual), int(most)) for size, (usual, most) in rows.items()} for kind, rows in value.items()}
        except (OSError, ValueError, AttributeError, TypeError):
            return {}  # Nothing is lost but the experience: the jobs are measured again.

    @staticmethod
    def size_class(size):
        return 1 << max(0, int(size) - 1).bit_length() if size else 0

    @staticmethod
    def _after(before, most):
        if before is None:
            return most, most
        return tuple(int(old * 0.8 + most * 0.2) for old in before[:1]) + (most if most >= before[1] else int(before[1] * 0.8 + most * 0.2),)

    def need(self, kind, size=0):
        """(the bytes that such a job usually needs, the most that 1 needs), or None when none was ever measured."""
        with self._lock:
            if self._kinds is None:
                self._kinds = self._read()
            rows = self._kinds.get(kind)
            if not rows:
                return None
            if not size or not (sized := sorted(key for key in rows if key)):
                return max(rows.values(), key=lambda row: row[1])
            size = self.size_class(size)
            larger = [key for key in sized if key >= size]
            # What is larger than all that was seen needs more in proportion.
            return rows[larger[0]] if larger else tuple(value * size // sized[-1] for value in rows[sized[-1]])

    def add(self, kind, size, most):
        if not most:
            return
        size = self.size_class(size)
        with self._lock:
            if self._kinds is None:
                self._kinds = self._read()
            rows = self._kinds.setdefault(kind, {})
            rows[size] = self._after(rows.get(size), most)
            self._new.setdefault(kind, {}).setdefault(size, []).append(most)

    def save(self):
        """Put what is new into the file that all processes share."""
        with self._lock:
            new, self._new = self._new, {}
            if not new:
                return
            try:
                with _alone(self._file().with_suffix('.lock')):
                    kinds = self._read()
                    for kind, sizes in new.items():
                        for size, values in sizes.items():
                            rows = kinds.setdefault(kind, {})
                            for most in values:
                                rows[size] = self._after(rows.get(size), most)
                    _write(self._file(), kinds)
                    self._kinds = kinds
            except OSError:
                pass  # The next run measures again.


def _write(path, value):
    staged = path.with_name(f'{path.name}.{os.getpid()}-{threading.get_ident()}')
    staged.write_text(json.dumps(value), encoding='utf-8')
    rut_scratch.replace(staged, path)


def _in_folder(path, work):
    """work() in the folder of path, which is made. Another process can remove an empty one just before, then it is made again."""
    for again in range(200, -1, -1):
        try:
            path.parent.mkdir(parents=True, exist_ok=True)
            return work()
        except (FileNotFoundError, FileExistsError, PermissionError):  # the last 2 while the system still removes it, also from mkdir
            if not again:
                raise
            time.sleep(0.005)


TELL, HOLD = 2, 10  # seconds that 1 program has a lock before the waiting one says so, and before it is taken to hang: a hold takes milliseconds
_hang = {}  # {lock: the hold that did not end}


@contextmanager
def _alone(path):
    """1 process at a time. The system gives the lock back when its holder ends in any way, and the lock names its holder.
    Hold it only to read and change the file it is for, never while waiting for anything else. TimeoutError when its holder
    hangs, and then at once for everyone who asks while the same hold goes on."""
    handle = _in_folder(path, lambda: os.open(path, os.O_RDWR | os.O_CREAT | getattr(os, 'O_BINARY', 0)))
    try:
        _take(handle, path)
        try:
            _put(handle, f'{os.getpid()} {time.time():.3f}')
            yield
        finally:
            _put(handle, '')
            _lock(handle, False)
    finally:
        os.close(handle)


def _lock(handle, take):
    """Take or give back the first byte of the file. Returns whether that went."""
    try:
        if os.name == 'nt':
            import msvcrt

            os.lseek(handle, 0, os.SEEK_SET)
            msvcrt.locking(handle, msvcrt.LK_NBLCK if take else msvcrt.LK_UNLCK, 1)
        else:
            import fcntl

            fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB if take else fcntl.LOCK_UN)
        return True
    except OSError:
        return False


def _put(handle, holder):
    """Who has the lock, behind the locked byte, where the waiting ones can read it."""
    os.lseek(handle, 1, os.SEEK_SET)
    os.write(handle, holder.ljust(40).encode())


def _take(handle, path):
    import rut_trace

    with rut_trace.waits('lock', f'the lock {path}'):
        seen, since, told = None, 0.0, False
        while not _lock(handle, True):
            os.lseek(handle, 1, os.SEEK_SET)
            holder, now = os.read(handle, 40).decode('ascii', 'replace').strip(), time.monotonic()
            if holder and _hang.get(path) == holder:
                raise TimeoutError(f'{path} is held by program {holder.split()[0]}, which hangs')
            if holder != seen:
                seen, since, told = holder, now, False
            elif now - since >= TELL and holder:
                if not told:
                    told = True
                    _warn(f'Program {holder.split()[0]} holds the lock {path} for {now - since:.0f} s. This program waits for it.')
                if now - since >= HOLD:
                    _hang[path] = holder
                    raise TimeoutError(f'{path} is held by program {holder.split()[0]}, which hangs')
            time.sleep(0.005)
    _hang.pop(path, None)


def _warn(text):
    import rut_job_log

    rut_job_log.warn(text)


history = History()
atexit.register(history.save)


# ---------------------------------------------------------------- memory that running jobs will still take


class Claims:
    """The bytes that the running jobs of a pool may still take. Every RUT process sees those of all others, so 2 of them
    never count on the same free memory.

    A program that is a job itself can have pools of its own. What its jobs take is part of what it may take, so a claim
    below another claim does not count, and a pool does not wait for the claim that it is part of."""

    folder = Path(tempfile.gettempdir()) / f'rut-memory-claims{os.environ.get("RUT_ACCOUNT", "")}'  # RUT_ACCOUNT: another account, for tests
    _hang = ''
    _numbers = iter(range(1, 1 << 62))

    def __init__(self):
        self.path = self.folder / f'{os.getpid()}-{next(self._numbers)}.json'
        self._told = None

    @contextmanager
    def alone(self):
        """While the claims are read and changed. A holder that hangs does not stop this program: it goes on without the lock,
        and at worst 2 programs count on the same memory once."""
        with contextlib.ExitStack() as held:
            try:
                held.enter_context(_alone(self.folder / 'lock'))
            except TimeoutError as error:
                if str(error) != self._hang:
                    self._hang = str(error)
                    _warn(f'{error}. The memory of the jobs is shared out without it.')
            yield
        if not self._told:
            self._tidy()

    def _tidy(self):
        """The last one without a claim takes the folder away. Windows keeps a lock that any process has open, and so the folder;
        elsewhere an open lock could be removed and 2 processes be alone at the same time, so there it stays."""
        if os.name != 'nt':
            return
        try:
            if all(path.name == 'lock' for path in self.folder.iterdir()):
                (self.folder / 'lock').unlink(missing_ok=True)
                self.folder.rmdir()
        except OSError:
            pass  # in use, or gone already

    def tell(self, rows):
        """rows: (process of the job or this one, bytes that it may still take)."""
        rows = [[int(pid), int(size)] for pid, size in rows if size > 0]
        if rows == self._told:
            return
        self._told = rows
        try:
            if rows:
                value = {'pid': os.getpid(), 'birth': _birth(), 'above': _above(), 'rows': rows}
                _in_folder(self.path, lambda: _write(self.path, value))
            else:
                self.path.unlink(missing_ok=True)
                self._tidy()
        except OSError:
            self._told = None

    def others(self):
        """Bytes that jobs outside this pool may still take."""
        found = []
        for path in self.folder.glob('*.json'):
            if path == self.path:
                continue
            try:
                value = json.loads(path.read_text(encoding='utf-8'))
                if _process(value['pid']) not in (value['birth'], 'unknown'):
                    path.unlink(missing_ok=True)  # its process ended without a word
                    continue
                found.append((value['pid'], value['above'], value['rows']))
            except (OSError, ValueError, KeyError, TypeError):
                continue
        mine = {os.getpid(), *_above()}
        jobs = {pid for owner, _, rows in found for pid, _ in rows if pid != owner} - mine
        total = 0
        for owner, above, rows in found:
            if jobs.isdisjoint((owner, *above)):
                total += sum(size for pid, size in rows if pid == owner or pid not in mine)
        return total


_known = {}


def _birth():
    if 'birth' not in _known:
        _known['birth'] = _process(os.getpid())
    return _known['birth']


def _above():
    """The processes that this one was started by, directly or through others."""
    if 'above' not in _known:
        from .concurrency import child_processes

        parents = {child: parent for parent, children in child_processes().items() for child in children}
        above, pid = [], os.getpid()
        while (pid := parents.get(pid)) and pid not in above:
            above.append(pid)
        _known['above'] = above
    return _known['above']


# ---------------------------------------------------------------- what a pool did


def together(spans):
    """(time in which at least 1 of these (began, ended) ran, the sum of them, the most at the same time)."""
    moments = sorted([(began, 1) for began, _ in spans] + [(ended, -1) for _, ended in spans])
    worked, total, now, most, before = 0.0, 0.0, 0, 0, 0.0
    for moment, step in moments:
        worked += (moment - before) if now else 0.0
        total += now * (moment - before)
        before, now = moment, now + step
        most = max(most, now)
    return worked, total, most


class Report:
    """How well the jobs of 1 kind in a pool used the machine, for the job log. Only the time in which they ran counts."""

    def __init__(self, name, workers):
        self.name, self.workers, self.lock = name, workers, threading.Lock()
        self.spans = []  # (began, ended) of each job
        self.held = self.cpu = self.core = 0.0
        self.refusals = 0

    def add(self, began, ended, cpu=0.0, core=0.0):
        """1 job that has ended. core: how long it waited for a core before it began."""
        with self.lock:
            self.spans.append((began, ended))
            self.cpu, self.core = self.cpu + cpu, self.core + core

    def waited_for_core(self, seconds):
        with self.lock:
            self.core += seconds

    def refuse(self, text, last, counted=True, **facts):
        """1 more look at which a job did not fit. Said at the first and then ever more rarely, never silent.

        last: (when it was said, when the wait began, the wait as the job's log sees it); returns the new value.
        facts: the numbers of text for the job's report: need, promised and used (bytes), jobs (that run now)."""
        import rut_job_log

        now = time.monotonic()
        said, began, waits = last or (None, now, rut_job_log.Waiting('memory', counted))
        waits.look(f'{self.name}, {text}', **facts)
        with self.lock:
            self.refusals += 1
        if said is None or now - said >= max(5.0, said - began):
            rut_job_log.info(f'{self.name}: waits for memory' + (f' for {rut_job_log.seconds(now - began)}' if now - began >= 1 else '') + f', {text}')
            said = now
        return said, began, waits

    def waited(self, last):
        if last:
            last[2].end(self.name)
            with self.lock:
                self.held += time.monotonic() - last[1]

    def line(self):
        """None when there is nothing to tell."""
        with self.lock:
            if not self.spans:
                return None
            worked, total, most = together(self.spans)
            took, count = max(worked, 1e-9), len(self.spans)
            mean = total / count
            deviation = math.sqrt(sum((ended - began - mean) ** 2 for began, ended in self.spans) / count)
            return {
                'name': self.name, 'jobs': count, 'workers': self.workers, 'most': most, 'side_by_side': total / took, 'total': total,
                'cores': self.cpu / took, 'seconds': took, 'mean': mean, 'deviation': deviation, 'held': self.held, 'refusals': self.refusals,
                'core_wait': self.core,
            }

    def tell(self):
        import rut_job_log

        if (row := self.line()) and (row['jobs'] > 1 or row['seconds'] >= 1):
            rut_job_log.pool_use(row)


class Reports:
    """The reports of a pool, 1 for each kind of job, and how long the pool had none to do."""

    def __init__(self, workers):
        self.workers, self.rows, self.lock = workers, {}, threading.Lock()

    def of(self, kind):
        with self.lock:
            if kind not in self.rows:
                self.rows[kind] = Report(kind, self.workers)
            return self.rows[kind]

    def tell(self, cpu=None):
        """cpu: CPU seconds of all workers with their start and end, when they were measured."""
        import rut_job_log

        with self.lock:
            rows, self.rows = list(self.rows.values()), {}
        for row in rows:
            row.tell()
        if not (spans := [span for row in rows for span in row.spans]):
            return
        worked = together(spans)[0]
        idle = max(end for _, end in spans) - min(began for began, _ in spans) - worked
        if len(rows) > 1 or idle >= 1:
            rut_job_log.pool_total(len(rows), len(spans), self.workers, worked, idle, sum(row.cpu for row in rows) if cpu is None else cpu)

"""Original Windows x64 debugger and hardware-probe capture. No REA wrapper."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from collections import Counter
import ctypes as C
from ctypes import wintypes as W
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import shutil
import time
import uuid


class ThreadProbes:
    """Lease only unused AMD64 debug slots in one thread's context."""

    def __init__(self):
        self.slots = {}
        self.fired = set()

    @staticmethod
    def mask(slot):
        return (3 << (2 * slot)) | (15 << (16 + 4 * slot))

    def release(self, words, index):
        slot, original, old_control, old_hit, address, control = self.slots.pop(index)
        mask = self.mask(slot)
        if words[slot] == address and words[5] & mask == control:
            words[slot] = original
            words[5] = (words[5] & ~mask) | old_control
            words[4] = (words[4] & ~(1 << slot)) | old_hit

    def arm(self, words, addresses, plan):
        for index, record in list(self.slots.items()):
            if addresses.get(index) != record[4]:
                self.release(words, index)
                self.fired.discard(index)
        for index, address in addresses.items():
            if index in self.slots or index in self.fired:
                continue
            slot = next((i for i in range(4) if not words[5] & (3 << (2 * i))), None)
            if slot is None:
                continue
            mask = self.mask(slot)
            kind = {'execute': 0, 'write': 1, 'readwrite': 3}[plan[index].get('kind', 'execute')]
            length = {1: 0, 2: 1, 4: 3, 8: 2}[plan[index].get('size', 1)]
            control = (1 << (2 * slot)) | ((kind | length << 2) << (16 + 4 * slot))
            self.slots[index] = (slot, words[slot], words[5] & mask, words[4] & (1 << slot), address, control)
            words[slot] = address
            words[4] &= ~(1 << slot)
            words[5] = (words[5] & ~mask) | control

    def hits(self, words):
        return [
            (index, slot)
            for index, (slot, _, _, _, address, control) in self.slots.items()
            if words[4] & (1 << slot) and words[slot] == address and words[5] & self.mask(slot) == control
        ]


def sha(path):
    with Path(path).open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def probes(path):
    if path is None:
        return []
    path = Path(path)
    if path.stat().st_size > 65536:
        raise ValueError('The probe file is larger than 64 KiB')
    rows = json.loads(path.read_text(encoding='utf-8-sig'))
    if not isinstance(rows, list) or not 1 <= len(rows) <= 4:
        raise ValueError('The probe file must be a list of 1 to 4 probes')
    for row in rows:
        if not isinstance(row, dict) or set(row) - {'module', 'sha256', 'rva', 'label', 'kind', 'size'}:
            raise ValueError('A probe can only have module, sha256, rva, label, kind and size')
        if not re.fullmatch(r'[A-Za-z0-9_.() -]{1,128}', row.get('module', '')):
            raise ValueError('The module of a probe must be a file name without a folder')
        if not re.fullmatch('[a-fA-F0-9]{64}', row.get('sha256', '')):
            raise ValueError('A probe needs the SHA-256 of its module (64 hex digits)')
        if not isinstance(row.get('rva'), str) or not re.fullmatch('0x[0-9a-fA-F]{1,8}', row['rva']):
            raise ValueError('The RVA of a probe must be a hex number such as 0x1234, up to 8 digits')
        if not isinstance(row.get('label', ''), str) or len(row.get('label', '')) > 128:
            raise ValueError('The label of a probe must be text of at most 128 characters')
        if (
            row.get('kind', 'execute') not in ('execute', 'write', 'readwrite')
            or type(row.get('size', 1)) is not int
            or row.get('size', 1) not in (1, 2, 4, 8)
        ):
            raise ValueError('The kind of a probe must be execute, write or readwrite, and its size 1, 2, 4 or 8')
        if row.get('kind', 'execute') == 'execute' and row.get('size', 1) != 1:
            raise ValueError('A probe of the kind execute must have size 1')
    if len({(r['module'].casefold(), r['rva']) for r in rows}) != len(rows):
        raise ValueError('2 probes are at the same address')
    return rows


class API:
    def __init__(self):
        if os.name != 'nt' or C.sizeof(C.c_void_p) != 8:
            raise ValueError('The debugger needs 64-bit Windows and 64-bit Python')
        self.k = C.WinDLL('kernel32', use_last_error=True)
        declarations = {
            'OpenProcess': ([W.DWORD, W.BOOL, W.DWORD], W.HANDLE),
            'OpenThread': ([W.DWORD, W.BOOL, W.DWORD], W.HANDLE),
            'CloseHandle': ([W.HANDLE], W.BOOL),
            'DebugActiveProcess': ([W.DWORD], W.BOOL),
            'DebugActiveProcessStop': ([W.DWORD], W.BOOL),
            'DebugSetProcessKillOnExit': ([W.BOOL], W.BOOL),
            'DebugBreakProcess': ([W.HANDLE], W.BOOL),
            'WaitForDebugEventEx': ([C.c_void_p, W.DWORD], W.BOOL),
            'ContinueDebugEvent': ([W.DWORD, W.DWORD, W.DWORD], W.BOOL),
            'GetFinalPathNameByHandleW': ([W.HANDLE, W.LPWSTR, W.DWORD, W.DWORD], W.DWORD),
            'QueryFullProcessImageNameW': ([W.HANDLE, W.DWORD, W.LPWSTR, C.POINTER(W.DWORD)], W.BOOL),
            'ReadProcessMemory': ([W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)], W.BOOL),
            'GetThreadContext': ([W.HANDLE, C.c_void_p], W.BOOL),
            'SetThreadContext': ([W.HANDLE, C.c_void_p], W.BOOL),
            'SuspendThread': ([W.HANDLE], W.DWORD),
            'ResumeThread': ([W.HANDLE], W.DWORD),
            'IsWow64Process2': ([W.HANDLE, C.POINTER(W.WORD), C.POINTER(W.WORD)], W.BOOL),
            'WaitForSingleObject': ([W.HANDLE, W.DWORD], W.DWORD),
        }
        for name, (args, result) in declarations.items():
            f = getattr(self.k, name)
            f.argtypes = args
            f.restype = result

    def require(self, result):
        if not result:
            raise C.WinError(C.get_last_error())
        return result

    def image(self, handle):
        n = W.DWORD(32768)
        text = C.create_unicode_buffer(n.value)
        self.require(self.k.QueryFullProcessImageNameW(handle, 0, text, C.byref(n)))
        return Path(text.value).resolve()

    def amd64(self, handle):
        process, native = W.WORD(), W.WORD()
        self.require(self.k.IsWow64Process2(handle, C.byref(process), C.byref(native)))
        if process.value or native.value != 0x8664:
            raise ValueError('The debugger works with 64-bit x64 programs only')

    def file(self, handle):
        text = C.create_unicode_buffer(32768)
        n = self.k.GetFinalPathNameByHandleW(handle, text, len(text), 0)
        return Path(text.value.removeprefix('\\\\?\\')).resolve() if 0 < n < len(text) else None

    def read(self, handle, address, size):
        if not 0 < address < 2**64 or not 1 <= size <= 65536:
            raise ValueError('Give an address and a size from 1 to 65536 bytes')
        b = C.create_string_buffer(size)
        got = C.c_size_t()
        ok = self.k.ReadProcessMemory(handle, C.c_void_p(address), b, size, C.byref(got))
        return dict(
            address=hex(address),
            requested=size,
            bytes=b.raw[: got.value].hex(),
            complete=bool(ok and got.value == size),
            error=None if ok else C.get_last_error(),
        )

    def context(self, tid):
        h = self.require(self.k.OpenThread(0x0018 | 0x0040, False, tid))
        # Windows SDK AMD64 CONTEXT: 1232 bytes, 16-byte aligned.
        storage = C.create_string_buffer(1248)
        at = (C.addressof(storage) + 15) & ~15
        struct.pack_into('<I', storage, at - C.addressof(storage) + 48, 0x100013)
        try:
            self.require(self.k.GetThreadContext(h, C.c_void_p(at)))
            return h, storage, at
        except BaseException:
            self.k.CloseHandle(h)
            raise


def correlate(address, modules):
    matches = [m for m in modules.values() if m.get('active') and m['base'] <= address < m['base'] + m['size']]
    return (
        dict(module=matches[0]['path'], sha256=matches[0]['sha256'], rva=hex(address - matches[0]['base']))
        if len(matches) == 1
        else None
    )


def thread_tls(api, process, pid, slot=0, offset=0):
    """Bounded read-only AMD64 TEB/static-TLS pointers, without thread control."""
    if type(slot) is not int or not 0 <= slot < 64 or type(offset) is not int or not 0 <= offset <= 65528 or offset % 8:
        raise ValueError('The TLS slot must be from 0 to 63, and the offset a multiple of 8 from 0 to 65528')

    class ThreadEntry(C.Structure):
        _fields_ = [
            ('size', W.DWORD),
            ('usage', W.DWORD),
            ('tid', W.DWORD),
            ('pid', W.DWORD),
            ('priority', W.LONG),
            ('delta', W.LONG),
            ('flags', W.DWORD),
        ]

    class ThreadBasic(C.Structure):
        _fields_ = [
            ('exit_status', W.LONG),
            ('teb', C.c_void_p),
            ('owner_pid', C.c_void_p),
            ('owner_tid', C.c_void_p),
            ('affinity', C.c_size_t),
            ('priority', W.LONG),
            ('base_priority', W.LONG),
        ]

    create = api.k.CreateToolhelp32Snapshot
    create.argtypes = [W.DWORD, W.DWORD]
    create.restype = W.HANDLE
    first = api.k.Thread32First
    next_thread = api.k.Thread32Next
    for fn in (first, next_thread):
        fn.argtypes = [W.HANDLE, C.POINTER(ThreadEntry)]
        fn.restype = W.BOOL
    query = C.WinDLL('ntdll').NtQueryInformationThread
    query.argtypes = [W.HANDLE, W.DWORD, C.c_void_p, W.ULONG, C.POINTER(W.ULONG)]
    query.restype = W.LONG
    handle = create(4, 0)
    if handle in (None, C.c_void_p(-1).value):
        raise C.WinError(C.get_last_error())
    rows = []
    scanned = 0
    capped = False
    deadline = time.monotonic() + 5

    def pointer(address):
        read = api.read(process, address, 8)
        return (int.from_bytes(bytes.fromhex(read['bytes']), 'little') if read['complete'] else None), read

    try:
        entry = ThreadEntry()
        entry.size = C.sizeof(entry)
        okay = first(handle, C.byref(entry))
        while okay:
            scanned += 1
            if scanned > 32768 or len(rows) >= 256 or time.monotonic() > deadline:
                capped = True
                break
            if entry.pid == pid:
                row = dict(tid=entry.tid)
                thread = api.k.OpenThread(0x0040, False, entry.tid)
                if not thread:
                    row['error'] = C.get_last_error()
                else:
                    try:
                        basic = ThreadBasic()
                        got = W.ULONG()
                        status = query(thread, 0, C.byref(basic), C.sizeof(basic), C.byref(got))
                        if status < 0:
                            row['query_status'] = hex(status & 0xFFFFFFFF)
                        elif basic.owner_pid != pid or basic.owner_tid != entry.tid:
                            row['error'] = 'Thread identity changed'
                        elif basic.teb:
                            row['teb'] = hex(basic.teb)
                            array, read = pointer(basic.teb + 0x58)
                            row['tls_array_read'] = read
                            if array:
                                block, read = pointer(array + slot * 8)
                                row['tls_block_read'] = read
                                if block:
                                    value, read = pointer(block + offset)
                                    row['value_read'] = read
                                    row['value'] = hex(value) if value is not None else None
                    finally:
                        api.k.CloseHandle(thread)
                rows.append(row)
            entry.size = C.sizeof(entry)
            okay = next_thread(handle, C.byref(entry))
    finally:
        api.k.CloseHandle(handle)
    return dict(
        threads=rows,
        slot=slot,
        offset=offset,
        capped=capped,
        maximum_threads=256,
        maximum_memory_bytes=6144,
        policy='Same-PID AMD64 static TLS via queried TEB; no target calls, suspension, debug registers or memory writes',
    )


def snapshot(pid, out, expected, reads=(), *, tls=False, tls_slot=0, tls_offset=0):
    api = API()
    h = api.require(api.k.OpenProcess(0x1000 | 0x10 | 0x00100000, False, pid))
    try:
        api.amd64(h)
        path = api.image(h)
        if sha(path) != expected.lower():
            raise ValueError('The running program is not the expected one: its SHA-256 differs')
        if len(reads) > 16:
            raise ValueError('At most 16 places in memory can be read at once')
        result = dict(
            schema='resource-native-live-snapshot-v1',
            pid=pid,
            image=str(path),
            sha256=expected.lower(),
            reads=[api.read(h, a, n) for a, n in reads],
            limitations=[
                'Live reads are not atomic snapshots and can race target changes. No memory writes were requested.'
            ],
        )
        if tls:
            result['thread_tls'] = thread_tls(api, h, pid, tls_slot, tls_offset)
        from native_analysis import write

        write(out, result)
        return result
    finally:
        api.k.CloseHandle(h)


def trace(
    *,
    out,
    expected,
    input=None,
    pid=None,
    argv=(),
    seconds=10,
    max_events=10000,
    allow_execution=False,
    probe_plan=None,
    allow_probes=False,
    memory_mib=1024,
    interactive=False
):
    if not allow_execution:
        raise ValueError('Starting or attaching to a program needs --allow-execution')
    if (input is None) == (pid is None):
        raise ValueError('Choose either a program file or a running program (PID)')
    if not re.fullmatch('[a-fA-F0-9]{64}', expected or ''):
        raise ValueError('Recording needs the SHA-256 of the program (--expected-sha256, 64 hex digits)')
    if not 1 <= seconds <= 600 or not 1 <= max_events <= 100000 or not 128 <= memory_mib <= 32768:
        raise ValueError('The duration must be from 1 to 600 seconds, the events from 1 to 100000 and the memory from 128 to 32768 MiB')
    plan = probes(probe_plan)
    if plan and not allow_probes:
        raise ValueError('Probes change the debug registers of the program, so they need --allow-probes')
    if len(argv) > 64 or any(not isinstance(x, str) or '\0' in x for x in argv) or sum(map(len, argv)) > 30000:
        raise ValueError('The arguments must be a list of at most 64 texts with 30000 characters in all')
    if input is not None:
        path = Path(input).resolve(strict=True)
        if sha(path) != expected.lower():
            raise ValueError('The program file is not the expected one: its SHA-256 differs')
        from native_catalog import inspect

        meta = inspect(path)
        if not meta['deepAnalysisSupported']:
            raise ValueError('The program must be a 64-bit x64 .exe')
    api = API()
    out = Path(out).resolve()
    out.mkdir(parents=True, exist_ok=False)
    from native_analysis import write

    token = uuid.uuid4().hex
    write(
        out / 'session.json',
        dict(schema='resource-native-debug-session-v1', token=token, ownerPid=os.getpid(), interactive=interactive),
    )
    child = None
    boundary = None
    process = None
    attached = False
    exited = False
    events = []
    modules = {}
    threads = set()
    saved = {}
    addresses = {}
    covered = set()
    unavailable = set()
    probe_errors = []
    initial_break = True
    event_bytes = 0
    state = 'running'
    pause_requested = False
    stepping = set()
    response_index = 0
    began = time.monotonic()
    reason = 'deadline'
    fatal = None
    cleanup_errors = []

    class Event(C.Structure):
        _fields_ = [
            ('code', W.DWORD),
            ('pid', W.DWORD),
            ('tid', W.DWORD),
            ('alignment', W.DWORD),
            ('data', C.c_ubyte * 160),
        ]

    def thread_edit(tid, callback, suspended=False):
        h = api.require(api.k.OpenThread(0x0018 | 0x0002 | 0x0040, False, tid))
        did_suspend = False
        try:
            if suspended:
                if api.k.SuspendThread(h) == 0xFFFFFFFF:
                    raise C.WinError(C.get_last_error())
                did_suspend = True
            ctxh, storage, at = api.context(tid)
            try:
                callback(at)
                api.require(api.k.SetThreadContext(ctxh, C.c_void_p(at)))
            finally:
                api.k.CloseHandle(ctxh)
        finally:
            if did_suspend:
                api.k.ResumeThread(h)
            api.k.CloseHandle(h)

    def arm(tid):
        if not addresses and tid not in saved:
            return

        def edit(at):
            words = (C.c_ulonglong * 6).from_address(at + 72)
            probes_for_thread = saved.setdefault(tid, ThreadProbes())
            probes_for_thread.arm(words, addresses, plan)
            for index in addresses:
                if index in probes_for_thread.slots:
                    covered.add((tid, index))
                elif index not in probes_for_thread.fired:
                    unavailable.add((tid, index))

        thread_edit(tid, edit)

    def module(base, path):
        if path is None:
            return
        try:
            from native_catalog import inspect

            meta = inspect(path)
            size = max([s['rva'] + s['virtualBytes'] for s in meta['sections']] + [1])
            row = dict(path=str(path), sha256=meta['sha256'], base=base, size=size, active=True)
            modules[base] = row
            for slot, p in enumerate(plan):
                if path.name.casefold() != p['module'].casefold():
                    continue
                if meta['sha256'] != p['sha256'].lower():
                    raise ValueError('The loaded module is not the one the probe was made for: ' + path.name)
                rva = int(p['rva'], 16)
                size = p.get('size', 1)
                kind = p.get('kind', 'execute')
                if not any(
                    (kind != 'execute' or s['flags'] & 0x20000000)
                    and s['rva'] <= rva
                    and rva + size
                    <= s['rva'] + (s['bytes'] if kind == 'execute' else max(s['bytes'], s['virtualBytes']))
                    for s in meta['sections']
                ):
                    raise ValueError('A probe is outside the code or data of its module')
                if (base + rva) % size:
                    raise ValueError('The address of a probe must be a multiple of its size')
                addresses[slot] = base + rva
            for tid in threads:
                arm(tid)
        except (OSError, ValueError) as error:
            probe_errors.append(str(error))
            if plan:
                raise

    def publish(state, tid=None):
        write(
            out / 'state.json',
            dict(state=state, pid=pid, tid=tid, events=len(events), seconds=time.monotonic() - began),
        )

    def command(paused, tid=None):
        nonlocal pause_requested, reason, response_index
        file = out / 'control-request.json'
        if not interactive or not file.exists():
            return None
        response_index += 1
        request = {}
        try:
            if file.stat().st_size > 8192:
                raise ValueError('The debugger command is larger than 8 KiB')
            request = json.loads(file.read_text())
            file.unlink()
            if request.get('token') != token:
                raise ValueError('The command is for another debugger session')
            action = request.get('action')
            response = dict(index=response_index, id=request.get('id'), passed=True, action=action)
            if action == 'pause':
                if not paused:
                    api.require(api.k.DebugBreakProcess(process))
                    pause_requested = True
            elif action in ('continue', 'step'):
                if not paused:
                    raise ValueError('The program is not paused')
                if action == 'step':

                    def set_step(at):
                        flags = C.c_uint32.from_address(at + 68)
                        flags.value |= 0x100

                    thread_edit(tid, set_step)
                    stepping.add(tid)
            elif action == 'registers':
                if not paused:
                    raise ValueError('Pause the program before reading registers')
                h, storage, at = api.context(tid)
                try:
                    response['registers'] = {
                        name: hex(C.c_ulonglong.from_address(at + offset).value)
                        for name, offset in (
                            ('rax', 120),
                            ('rcx', 128),
                            ('rdx', 136),
                            ('r8', 184),
                            ('r9', 192),
                            ('rsp', 152),
                            ('rip', 248),
                        )
                    }
                finally:
                    api.k.CloseHandle(h)
            elif action == 'read-memory':
                if not paused:
                    raise ValueError('Pause the program before reading memory')
                response['memory'] = api.read(process, int(request.get('address', '0'), 0), request.get('size', 0))
            elif action == 'stop':
                reason = 'control-stop'
            else:
                raise ValueError('Unknown debugger command')
            if paused and action in ('continue', 'step'):
                # Publish the resume before acknowledging it, so a client that sees the
                # response never reads the pre-command 'paused' state as the post-step pause.
                publish('running', tid)
            write(out / 'control-response.json', response)
            return action
        except (ValueError, TypeError, OSError) as error:
            write(
                out / 'control-response.json',
                dict(index=response_index, id=request.get('id'), passed=False, error=str(error)),
            )
            return None

    try:
        if input is not None:
            with (out / 'stdout.log').open('wb') as stdout, (out / 'stderr.log').open('wb') as stderr:
                child = subprocess.Popen(
                    [str(path), *argv],
                    stdin=subprocess.DEVNULL,
                    stdout=stdout,
                    stderr=stderr,
                    creationflags=0x2 | 0x08000000,
                )
            pid = child.pid
            attached = True
            from universal_pipeline import WorkerLifetime

            boundary = WorkerLifetime(child, memory_mib=memory_mib)
        else:
            process = api.require(
                api.k.OpenProcess(
                    (0x1000 | 0x10 | 0x00100000) | (0x0002 | 0x0008 | 0x0020 | 0x0400 if interactive else 0), False, pid
                )
            )
            api.amd64(process)
            path = api.image(process)
            if sha(path) != expected.lower():
                raise ValueError('The running program is not the expected one: its SHA-256 differs')
            api.require(api.k.DebugActiveProcess(pid))
            attached = True
        api.require(api.k.DebugSetProcessKillOnExit(False))
        if process is None:
            process = api.require(
                api.k.OpenProcess(
                    (0x1000 | 0x10 | 0x00100000) | (0x0002 | 0x0008 | 0x0020 | 0x0400 if interactive else 0), False, pid
                )
            )
        api.amd64(process)
        publish('running')
        while time.monotonic() - began < seconds and len(events) < max_events:
            if command(False) == 'stop':
                break
            if (out / 'CANCEL').exists():
                reason = 'cancelled'
                break
            if event_bytes > 64 * 1024**2 or any(p.stat().st_size > 64 * 1024**2 for p in out.glob('*.log')):
                reason = 'output-limit'
                break
            if shutil.disk_usage(out).free < 1024**3:
                reason = 'disk-headroom'
                break
            event = Event()
            if not api.k.WaitForDebugEventEx(C.byref(event), 100):
                error = C.get_last_error()
                if error in (121, 258):
                    continue
                raise C.WinError(error)
            data = bytes(event.data)
            status = 0x10002
            row = dict(
                index=len(events),
                seconds=time.monotonic() - began,
                pid=event.pid,
                tid=event.tid,
                event={
                    1: 'exception',
                    2: 'thread-start',
                    3: 'process-start',
                    4: 'thread-exit',
                    5: 'process-exit',
                    6: 'module-load',
                    7: 'module-unload',
                    8: 'debug-string',
                    9: 'rip-event',
                }.get(event.code, 'unknown'),
            )
            try:
                should_pause = False
                if event.code == 3:
                    threads.add(event.tid)
                    file = struct.unpack_from('<Q', data, 0)[0]
                    base = struct.unpack_from('<Q', data, 24)[0]
                    try:
                        module(base, path)
                    finally:
                        if file:
                            api.k.CloseHandle(file)
                    row.update(module=modules.get(base), startAddress=hex(struct.unpack_from('<Q', data, 48)[0]))
                elif event.code == 2:
                    threads.add(event.tid)
                    arm(event.tid)
                    if len(threads) > 4096:
                        raise ValueError('The program has more than 4096 threads')
                    row['startAddress'] = hex(struct.unpack_from('<Q', data, 16)[0])
                elif event.code == 4:
                    threads.discard(event.tid)
                    saved.pop(event.tid, None)
                    stepping.discard(event.tid)
                elif event.code == 6:
                    file, base = struct.unpack_from('<QQ', data, 0)
                    try:
                        module(base, api.file(file) if file else None)
                    finally:
                        if file:
                            api.k.CloseHandle(file)
                    row['module'] = modules.get(base)
                elif event.code == 7:
                    base = struct.unpack_from('<Q', data, 0)[0]
                    row['base'] = hex(base)
                    if base in modules:
                        modules[base]['active'] = False
                    for slot, address in list(addresses.items()):
                        if base in modules and base <= address < base + modules[base]['size']:
                            del addresses[slot]
                            for lease in saved.values():
                                lease.fired.discard(slot)
                    for tid in threads:
                        arm(tid)
                elif event.code == 8:
                    address = struct.unpack_from('<Q', data, 0)[0]
                    unicode, length = struct.unpack_from('<HH', data, 8)
                    if length:
                        read = api.read(process, address, min(length * (2 if unicode else 1), 8192))
                        row['text'] = (
                            bytes.fromhex(read['bytes'])
                            .decode('utf-16le' if unicode else 'utf-8', 'replace')
                            .rstrip('\0')
                        )
                        row['truncated'] = length * (2 if unicode else 1) > 8192 or not read['complete']
                elif event.code == 1:
                    code = struct.unpack_from('<I', data, 0)[0]
                    address = struct.unpack_from('<Q', data, 16)[0]
                    row.update(
                        code=hex(code),
                        address=hex(address),
                        location=correlate(address, modules),
                        firstChance=bool(struct.unpack_from('<I', data, 152)[0]),
                    )
                    if code == 0x80000003 and (initial_break or pause_requested):
                        initial_break = False
                        row['initialDebuggerBreakpoint'] = True
                        should_pause = pause_requested
                        pause_requested = False
                    elif code == 0x80000004 and event.tid in stepping:
                        stepping.discard(event.tid)
                        row['singleStep'] = True
                        should_pause = True

                        def clear_step(at):
                            flags = C.c_uint32.from_address(at + 68)
                            flags.value &= ~0x100

                        thread_edit(event.tid, clear_step)
                    elif code == 0x80000004 and plan:
                        h, storage, at = api.context(event.tid)
                        try:
                            words = (C.c_ulonglong * 6).from_address(at + 72)
                            lease = saved.get(event.tid)
                            hits = lease.hits(words) if lease else []
                            own_bits = sum(1 << slot for _, slot in hits)
                            # Forward simultaneous foreign breakpoints and single-step causes.
                            if not hits or words[4] & (0xE00F & ~own_bits):
                                status = 0x80010001
                            for index, slot in hits:
                                row.setdefault('probeHits', []).append(
                                    dict(
                                        slot=slot,
                                        probeIndex=index,
                                        label=plan[index].get('label', ''),
                                        location=correlate(addresses[index], modules),
                                    )
                                )
                                lease.release(words, index)
                                lease.fired.add(index)
                            if hits:
                                should_pause = interactive
                                row['registers'] = {
                                    name: hex(C.c_ulonglong.from_address(at + offset).value)
                                    for name, offset in (
                                        ('rax', 120),
                                        ('rcx', 128),
                                        ('rdx', 136),
                                        ('r8', 184),
                                        ('r9', 192),
                                        ('rsp', 152),
                                        ('rip', 248),
                                    )
                                }
                                api.require(api.k.SetThreadContext(h, C.c_void_p(at)))
                        finally:
                            api.k.CloseHandle(h)
                    else:
                        status = 0x80010001
                elif event.code == 5:
                    row['exitCode'] = struct.unpack_from('<I', data, 0)[0]
                    exited = True
                    reason = 'process-exited'
                events.append(row)
                event_bytes += len(json.dumps(row))
                if should_pause and interactive:
                    publish('paused', event.tid)
                    while time.monotonic() - began < seconds and not (out / 'CANCEL').exists():
                        action = command(True, event.tid)
                        if action in ('continue', 'step', 'stop'):
                            break
                        time.sleep(0.025)
                    publish('running')
            finally:
                api.require(api.k.ContinueDebugEvent(event.pid, event.tid, status))
            if exited:
                break
            if reason == 'control-stop':
                break
        if len(events) >= max_events:
            reason = 'event-limit'
    except BaseException as error:
        fatal = str(error)
    finally:
        if attached and not exited:
            for tid in stepping:
                try:

                    def clear_step(at):
                        flags = C.c_uint32.from_address(at + 68)
                        flags.value &= ~0x100

                    thread_edit(tid, clear_step, suspended=True)
                except OSError as error:
                    cleanup_errors.append(str(error))
            for tid, original in saved.items():
                try:

                    def restore(at, original=original):
                        words = (C.c_ulonglong * 6).from_address(at + 72)
                        for index in list(original.slots):
                            original.release(words, index)

                    thread_edit(tid, restore, suspended=True)
                except OSError as error:
                    cleanup_errors.append(str(error))
            if not api.k.DebugActiveProcessStop(pid):
                cleanup_errors.append('Detach failed: ' + str(C.get_last_error()))
        if child is not None and child.poll() is None:
            child.terminate()
            try:
                child.wait(timeout=5)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()
        if boundary:
            boundary.close()
        if process:
            api.k.CloseHandle(process)
        publish('closed')
    from native_analysis import write

    result = dict(
        schema='resource-native-runtime-trace-v1',
        pid=pid,
        image=str(path),
        sha256=expected.lower(),
        passed=fatal is None and not cleanup_errors,
        reason=reason,
        error=fatal,
        cleanupErrors=cleanup_errors,
        seconds=time.monotonic() - began,
        eventCounts=dict(Counter(r['event'] for r in events)),
        events=events,
        modules=list(modules.values()),
        probeErrors=probe_errors,
        probeCoverage=[
            dict(
                armedThreads=sum(i == index for _, i in covered),
                skippedThreads=sum(i == index for _, i in unavailable - covered),
            )
            for index in range(len(plan))
        ],
        scope='Native Windows debugger; hardware execution/write/readwrite probes fire once per thread. No code bytes patched.',
        limitations=[
            'Runtime debugging changes scheduling and may affect timing-sensitive behavior.',
            'Attached processes are detached, not terminated. Launched test processes are terminated on capture end.',
            'Only the selected process is debugged; child processes are not automatically attached.',
            'No arbitrary debugger commands, scripts, return-value replacement or target memory writes are accepted.',
        ],
    )
    write(out / 'report.json', result)
    return {k: v for k, v in result.items() if k not in ('events', 'modules')}


def control(session, action, address=None, size=0):
    from native_analysis import write

    root = Path(session).resolve(strict=True)
    meta = json.loads((root / 'session.json').read_text())
    if not meta.get('interactive'):
        raise ValueError('This session takes no commands: it was not started with --interactive')
    if action not in ('pause', 'continue', 'step', 'registers', 'read-memory', 'stop'):
        raise ValueError('Unknown debugger command')
    state = json.loads((root / 'state.json').read_text())
    if state['state'] == 'closed':
        raise ValueError('The debugger session has ended')
    if (root / 'control-request.json').exists():
        raise ValueError('The last debugger command is not finished yet')
    request = dict(token=meta['token'], id=uuid.uuid4().hex, action=action)
    if action == 'read-memory':
        if not isinstance(address, str) or not re.fullmatch('0x[0-9a-fA-F]{1,16}', address) or not 1 <= size <= 65536:
            raise ValueError('Give a hex address such as 0x1234 and a size from 1 to 65536 bytes')
        request.update(address=address, size=size)
    write(root / 'control-request.json', request)
    return dict(passed=True, queued=True, id=request['id'], response=str(root / 'control-response.json'))


def correlate_trace(trace, database, out):
    from native_analysis import write
    from native_evidence import consistent

    path = Path(trace)
    if path.stat().st_size > 128 * 1024**2:
        raise ValueError('The trace is larger than 128 MiB')
    data = json.loads(path.read_text())
    located = [
        (event, location)
        for event in data.get('events', [])
        for location in [event.get('location')] + [p.get('location') for p in event.get('probeHits', [])]
        if location
    ]
    wanted = {}
    for _, location in located:
        wanted.setdefault(location['sha256'], set()).add(int(location['rva'], 0))

    def correlate(view):
        # The view reads every evidence layout and opens the database read-only: no file appears next to it.
        found, skipped = {}, {}
        indexed = view.binaries()
        for binary, addresses in wanted.items():
            if binary not in indexed:
                continue
            try:
                view.select(binary)
            except ValueError as error:
                skipped[binary] = str(error)
                continue
            for rva in addresses:
                found[binary, rva] = view.entry(rva)
        return found, skipped

    (found, skipped), _ = consistent(database, correlate)
    rows = []
    for event, location in located:
        match = found.get((location['sha256'], int(location['rva'], 0)))
        rows.append(
            dict(
                event=event['index'],
                location=location,
                matches=[match] if match else [],
                status='matched' if match else 'unresolved',
            )
        )
    result = dict(
        schema='resource-native-runtime-correlation-v1',
        passed=True,
        observations=rows,
        matched=sum(r['status'] == 'matched' for r in rows),
        limitations=[
            'Matching requires exact module SHA-256. An address matches a function entry, or a function whose body size the database indexes; no nearest-function guessing.',
            'Address matches do not establish semantic equivalence or complete execution coverage.',
        ],
    )
    if skipped:
        result['uncorrelatedBinaries'] = skipped
    write(out, result)
    return dict(passed=True, matched=result['matched'], observations=len(rows), report=str(out))

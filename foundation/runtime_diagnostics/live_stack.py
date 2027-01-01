"""Where every thread of a running or hung game is: its call stack as module and offset, with the names of functions.

A thread stands still only while its own stack is read. Nothing in the game is changed.
"""

from __future__ import annotations

from bisect import bisect_right
import csv
import ctypes as C
from ctypes import wintypes as W
from functools import lru_cache
import os
from pathlib import Path
import struct

from .live_log import GAMES

TABLES = GAMES['apex']['liveTest']['functionTables']
U64, HANDLE = C.c_uint64, C.c_void_p
AMD64, CONTEXT_SIZE = 0x8664, 1232
CONTEXT_FULL, FLAGS_AT, RSP_AT, RBP_AT, RIP_AT = 0x10000B, 0x30, 0x98, 0xA0, 0xF8


class _Thread(C.Structure):
    _fields_ = [(n, W.DWORD) for n in ('size', 'usage', 'tid', 'pid')] + [('base', W.LONG), ('delta', W.LONG), ('flags', W.DWORD)]


class _Module(C.Structure):
    _fields_ = [('size', W.DWORD), ('id', W.DWORD), ('pid', W.DWORD), ('global_', W.DWORD), ('usage', W.DWORD), ('base', HANDLE),
                ('length', W.DWORD), ('handle', HANDLE), ('name', C.c_wchar * 256), ('path', C.c_wchar * 260)]  # fmt: skip


class _Address(C.Structure):
    _fields_ = [('offset', U64), ('segment', W.WORD), ('mode', C.c_int)]


class _Frame(C.Structure):
    _fields_ = [(n, _Address) for n in ('pc', 'back', 'frame', 'stack', 'store')] + [
        ('table', HANDLE), ('params', U64 * 4), ('far', W.BOOL), ('virtual', W.BOOL), ('reserved', U64 * 3), ('help', C.c_byte * 256)]  # fmt: skip


class _Symbol(C.Structure):
    _fields_ = [('size', W.DWORD), ('type', W.DWORD), ('reserved', U64 * 2), ('index', W.DWORD), ('length', W.DWORD), ('base', U64),
                ('flags', W.DWORD), ('value', U64), ('address', U64), ('register', W.DWORD), ('scope', W.DWORD), ('tag', W.DWORD),
                ('name_length', W.DWORD), ('room', W.DWORD), ('name', C.c_char * 1024)]  # fmt: skip


@lru_cache
def _kernel():
    k = C.WinDLL('kernel32', use_last_error=True)
    times = [C.POINTER(U64)] * 4
    for name, result, arguments in (
        ('OpenProcess', HANDLE, [W.DWORD, W.BOOL, W.DWORD]), ('OpenThread', HANDLE, [W.DWORD, W.BOOL, W.DWORD]),
        ('CloseHandle', W.BOOL, [HANDLE]), ('CreateToolhelp32Snapshot', HANDLE, [W.DWORD, W.DWORD]),
        ('Thread32First', W.BOOL, [HANDLE, HANDLE]), ('Thread32Next', W.BOOL, [HANDLE, HANDLE]),
        ('Module32FirstW', W.BOOL, [HANDLE, HANDLE]), ('Module32NextW', W.BOOL, [HANDLE, HANDLE]),
        ('SuspendThread', W.DWORD, [HANDLE]), ('ResumeThread', W.DWORD, [HANDLE]), ('GetThreadContext', W.BOOL, [HANDLE, HANDLE]),
        ('GetThreadTimes', W.BOOL, [HANDLE, *times]), ('GetProcessIoCounters', W.BOOL, [HANDLE, HANDLE]),
        ('GetThreadDescription', C.c_long, [HANDLE, C.POINTER(C.c_void_p)]), ('LocalFree', HANDLE, [HANDLE]),
    ):  # fmt: skip
        function = getattr(k, name)
        function.restype, function.argtypes = result, arguments
    return k


def _entries(flags, pid, kind, first, following):
    k = _kernel()
    shot = k.CreateToolhelp32Snapshot(flags, pid)
    if shot in (None, HANDLE(-1).value):
        raise C.WinError(C.get_last_error())
    try:
        entry = kind(size=C.sizeof(kind))
        more = getattr(k, first)(shot, C.byref(entry))
        while more:
            yield entry
            more = getattr(k, following)(shot, C.byref(entry))
    finally:
        k.CloseHandle(shot)


def threads(pid):
    return [one.tid for one in _entries(4, 0, _Thread, 'Thread32First', 'Thread32Next') if one.pid == pid]


def modules(pid):
    """[(where it is loaded, size, name, file)]"""
    found = _entries(0x18, pid, _Module, 'Module32FirstW', 'Module32NextW')
    return sorted((one.base or 0, one.length, one.name, one.path) for one in found)


def effort(pid):
    """({thread: seconds of processor time so far}, bytes read so far): what shows whether anything in a process works."""
    k, spent = _kernel(), {}
    for tid in threads(pid):
        if handle := k.OpenThread(0x800, False, tid):  # THREAD_QUERY_LIMITED_INFORMATION
            t = [U64() for _ in range(4)]
            if k.GetThreadTimes(handle, *map(C.byref, t)):
                spent[tid] = (t[2].value + t[3].value) / 1e7
            k.CloseHandle(handle)
    counts = (U64 * 6)()
    if handle := k.OpenProcess(0x1000, False, pid):  # PROCESS_QUERY_LIMITED_INFORMATION
        k.GetProcessIoCounters(handle, counts)
        k.CloseHandle(handle)
    return spent, counts[3]


# ---- Names ----


@lru_cache(4)
def _image(path):
    """(preferred base, starts of the functions) of a program file."""
    with open(path, 'rb') as file:
        head = file.read(0x1000)
        at = struct.unpack_from('<I', head, 0x3C)[0]
        count, optional = struct.unpack_from('<H', head, at + 6)[0], struct.unpack_from('<H', head, at + 20)[0]
        base = struct.unpack_from('<Q', head, at + 24 + 24)[0]
        where, size = struct.unpack_from('<II', head, at + 24 + 112 + 3 * 8)  # the exception directory
        for i in range(count):
            _, start, length, raw = struct.unpack_from('<4I', head, at + 24 + optional + 40 * i + 8)
            if start <= where < start + length:
                file.seek(raw + where - start)
                table = file.read(size)
                return base, {base + row[0] for row in struct.iter_unpack('<3I', table[: len(table) // 12 * 12])}
    return base, set()


class Names:
    """The functions of the game by address, from a table with the columns va and name when this computer has one.
    An entry counts only where this very program has a function, so a table for another build gives no wrong names."""

    def __init__(self, program):
        self.base, starts = _image(program)
        self.at, self.names, self.source = [], [], None
        for pattern in TABLES:
            place = Path(pattern).expanduser()
            root = Path(place.anchor)
            for path in sorted(root.glob(str(place.relative_to(root)))):
                with open(path, encoding='utf-8', newline='') as file:
                    rows = sorted((int(row['va'], 16), row['name']) for row in csv.DictReader(file) if row.get('va'))
                rows = [row for row in rows if row[0] in starts]
                if rows:
                    self.at, self.names, self.source = [r[0] for r in rows], [r[1] for r in rows], str(path)
                    return

    def name(self, address):
        i = bisect_right(self.at, address) - 1
        return f'{self.names[i]}+{address - self.at[i]:#x}' if i >= 0 else None


@lru_cache(2)
def names_of(program):
    return Names(program)


# ---- Stacks ----


def _helper():
    d = C.WinDLL(str(Path(os.environ['SystemRoot']) / 'System32' / 'dbghelp.dll'), use_last_error=True)
    d.SymInitializeW.argtypes, d.SymSetOptions.argtypes, d.SymCleanup.argtypes = [HANDLE, W.LPCWSTR, W.BOOL], [W.DWORD], [HANDLE]
    d.StackWalk64.argtypes, d.StackWalk64.restype = [W.DWORD] + [HANDLE] * 8, W.BOOL
    d.SymFromAddr.argtypes, d.SymFromAddr.restype = [HANDLE, U64, HANDLE, HANDLE], W.BOOL
    return d


def _walk(k, d, process, thread):
    """Return addresses of 1 thread, innermost first. It stands still meanwhile."""
    room = C.create_string_buffer(CONTEXT_SIZE + 16)
    context = (C.addressof(room) + 15) & ~15
    C.c_uint32.from_address(context + FLAGS_AT).value = CONTEXT_FULL
    found, seen = [], set()
    if k.SuspendThread(thread) == 0xFFFFFFFF:
        return found
    try:
        if not k.GetThreadContext(thread, context):
            return found
        frame, value = _Frame(), lambda at: U64.from_address(context + at).value
        frame.pc.offset, frame.stack.offset, frame.frame.offset = value(RIP_AT), value(RSP_AT), value(RBP_AT)
        frame.pc.mode = frame.stack.mode = frame.frame.mode = 3  # flat addresses
        table, base = C.cast(d.SymFunctionTableAccess64, HANDLE), C.cast(d.SymGetModuleBase64, HANDLE)
        while d.StackWalk64(AMD64, process, thread, C.byref(frame), context, None, table, base, None) and frame.pc.offset:
            here = frame.pc.offset, frame.stack.offset
            if here in seen:  # a damaged stack can lead back to itself
                break
            seen.add(here)
            found.append(frame.pc.offset)
    finally:
        k.ResumeThread(thread)
    return found


def read(pid, only=None):
    """[{thread, name, seconds, frames: [{module, offset, address, function}]}]. address: as in the program file, which
    is how the tables and a disassembler count. only: these threads."""
    k, d = _kernel(), _helper()
    process = k.OpenProcess(0x410, False, pid)  # PROCESS_QUERY_INFORMATION and PROCESS_VM_READ
    if not process:
        raise C.WinError(C.get_last_error())
    out = []
    try:
        loaded = modules(pid)
        starts, program = [one[0] for one in loaded], None
        d.SymSetOptions(0x206)  # undecorated names, loaded when needed, no message boxes
        # Only next to the files themselves: without a path Windows could ask a symbol server on the internet.
        folders = ';'.join(dict.fromkeys(str(Path(one[3]).parent) for one in loaded))
        if not d.SymInitializeW(process, folders, True):
            raise C.WinError(C.get_last_error())
        try:
            walked, spent = [], effort(pid)[0]
            for tid in only or threads(pid):
                if thread := k.OpenThread(0x84A, False, tid):  # suspend, context, query
                    title, said = '', C.c_void_p()
                    if k.GetThreadDescription(thread, C.byref(said)) >= 0 and said.value:
                        title = C.wstring_at(said.value)
                        k.LocalFree(said)
                    walked.append((tid, title, _walk(k, d, process, thread)))
                    k.CloseHandle(thread)
            for tid, title, addresses in walked:
                frames = []
                for number, address in enumerate(addresses):
                    i = bisect_right(starts, address) - 1
                    if i < 0 or address >= loaded[i][0] + loaded[i][1]:
                        frames.append(dict(module=None, offset=hex(address), address=None, function=None))
                        continue
                    base, _, name, path = loaded[i]
                    one = dict(module=name, offset=hex(address - base), address=None, function=None)
                    # A return address can be the first byte after its function, so the call before it is looked up.
                    asked = address - bool(number)
                    if name.casefold() == GAMES['apex']['executable'].casefold():
                        program = program or names_of(path)
                        one |= dict(address=hex(address - base + program.base), function=program.name(asked - base + program.base))
                    else:
                        symbol, away = _Symbol(size=88, room=1023), U64()
                        if d.SymFromAddr(process, asked, C.byref(away), C.byref(symbol)):
                            one['function'] = f"{symbol.name.decode('utf-8', 'replace')}+{away.value + bool(number):#x}"
                    frames.append(one)
                out.append(dict(thread=tid, name=title, seconds=round(spent.get(tid, 0), 2), frames=frames))
        finally:
            d.SymCleanup(process)
    finally:
        k.CloseHandle(process)
    return out


def frame_text(one):
    place = one['address'] or (f"{one['module']}+{one['offset']}" if one['module'] else one['offset'])
    return f"{place} {one['function'] or ''}".rstrip()


def text(stacks, roles=None, frames=None):
    """Threads at the same place are told once. roles: {thread: what it is}. frames: only this many of each."""
    groups = {}
    for one in stacks:
        groups.setdefault(((roles or {}).get(one['thread']), *map(frame_text, one['frames'])), []).append(one)
    out = []
    for (role, *places), same in groups.items():
        names = ', '.join(dict.fromkeys(one['name'] for one in same if one['name']))
        numbers = ' '.join(str(one['thread']) for one in same)
        worked = sum(one['seconds'] for one in same)
        out.append(f"{role or 'Thread' + 's' * (len(same) > 1)} {numbers}{f' ({names})' if names else ''}, {worked:g} s of work so far")
        out += [f'    {place}' for place in places[:frames]] or ['    no stack could be read']
        if frames and len(places) > frames:
            out.append(f'    {len(places) - frames} more')
    return '\n'.join(out)

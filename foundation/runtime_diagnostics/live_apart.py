"""A game beside the user's own one: on a desktop of its own, where nobody sees it, with settings folders of its own.

The game has the names of its settings folders in its program. The started process waits before its first instruction
until they are replaced in its memory by names of the same length. The file of the program is only read.
"""

from __future__ import annotations

import ctypes as C
from ctypes import wintypes as W
from pathlib import Path
import shutil
import socket
import struct
import subprocess

V = C.c_void_p


class _Startup(C.Structure):
    _fields_ = [('cb', W.DWORD), ('r', W.LPWSTR), ('desk', W.LPWSTR), ('title', W.LPWSTR)]
    _fields_ += [(name, W.DWORD) for name in 'x y w h cx cy fill flags'.split()]
    _fields_ += [('show', W.WORD), ('n2', W.WORD), ('p2', V), ('i', V), ('o', V), ('e', V)]


class _Made(C.Structure):
    _fields_ = [('process', W.HANDLE), ('thread', W.HANDLE), ('pid', W.DWORD), ('tid', W.DWORD)]


def _windows():
    k, nt, u = C.WinDLL('kernel32', use_last_error=True), C.WinDLL('ntdll'), C.WinDLL('user32', use_last_error=True)
    k.ReadProcessMemory.argtypes = k.WriteProcessMemory.argtypes = [W.HANDLE, V, V, C.c_size_t, V]
    k.VirtualProtectEx.argtypes = [W.HANDLE, V, C.c_size_t, W.DWORD, V]
    k.WaitForSingleObject.argtypes = k.TerminateProcess.argtypes = [W.HANDLE, W.DWORD]
    k.GetExitCodeProcess.argtypes = [W.HANDLE, V]
    k.CloseHandle.argtypes = [W.HANDLE]
    nt.NtQueryInformationProcess.argtypes = [W.HANDLE, C.c_int, V, W.ULONG, V]
    nt.NtResumeProcess.argtypes = [W.HANDLE]
    u.CreateDesktopW.restype = W.HANDLE
    u.CreateDesktopW.argtypes = [W.LPCWSTR, V, V, W.DWORD, W.DWORD, V]
    return k, nt, u


def address_of(data, at):
    """Where a byte of the program file is in memory, from the start of the program."""
    (pe,) = struct.unpack_from('<I', data, 60)
    (count,), (optional,) = struct.unpack_from('<H', data, pe + 6), struct.unpack_from('<H', data, pe + 20)
    for i in range(count):
        va, size, raw = struct.unpack_from('<III', data, pe + 24 + optional + 40 * i + 12)
        if raw <= at < raw + size:
            return at - raw + va
    raise ValueError('The name is in no section of the program')


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as one:
        one.bind(('', 0))
        return one.getsockname()[1]


class Apart:
    """What makes 1 start separate. rule: the entry "apart" of the game's profile."""

    def __init__(self, rule, saved_games):
        self.rule = rule
        self.saved = Path(saved_games) / rule['settingsParent']
        while True:  # Windows can give a port again whose earlier start is still being put away
            ports = {name: free_port() for name in rule['ports']}
            self.tag = f'{next(iter(ports.values())):04x}'
            self.names = {name: (name[: len(name) - 4] + self.tag) for name in rule['settingsFolders']}
            if not any((self.saved / name).exists() for name in self.names.values()):
                break
        self.arguments, self.desktop = rule['arguments'].format(**ports), 'rut' + self.tag

    def folders(self):
        """The settings folders of this start, deleted after it."""
        return [str(self.saved / name) for name in self.names.values()]

    def make(self, files):
        """Its settings folders, with a copy of the user's settings files."""
        for old, new in self.names.items():
            if (self.saved / new).exists():
                raise ValueError(f'There is a settings folder of an earlier start already: {self.saved / new}')
            (self.saved / new / 'local').mkdir(parents=True)
            for path in files:
                if path.is_relative_to(self.saved / old):
                    copy = self.saved / new / path.relative_to(self.saved / old)
                    copy.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(path, copy)

    def start(self, command, folder):
        return Process(self, command, folder)


class Process:
    """A started game, with what subprocess.Popen offers of it."""

    def __init__(self, apart, command, folder):
        self.k, nt, user = _windows()
        data = Path(command[0]).read_bytes()
        self.desk = user.CreateDesktopW(apart.desktop, None, None, 0, 0x10000000, None)
        startup, made = _Startup(), _Made()
        startup.cb, startup.desk = C.sizeof(startup), apart.desktop
        line = C.create_unicode_buffer(subprocess.list2cmdline(command))
        # BELOW_NORMAL_PRIORITY_CLASS, so the user's own work goes first, and CREATE_SUSPENDED
        if not self.desk or not self.k.CreateProcessW(None, line, None, None, False, 0x4000 | 4, None, str(folder), C.byref(startup), C.byref(made)):
            raise C.WinError(C.get_last_error())
        self.handle, self.pid, self.returncode = made.process, made.pid, None
        self.k.CloseHandle(made.thread)
        try:
            info, base = (C.c_uint64 * 6)(), C.c_uint64()
            nt.NtQueryInformationProcess(self.handle, 0, info, 48, None)
            self.k.ReadProcessMemory(self.handle, info[1] + 16, C.byref(base), 8, None)
            self.base = base.value
            for old, new in apart.names.items():
                self._rename(data, *(apart.rule['settingsName'].format(name=name).encode() + b'\0' for name in (old, new)))
        except BaseException:
            self.terminate()
            raise
        nt.NtResumeProcess(self.handle)

    def _rename(self, data, old, new):
        if data.count(old) != 1 or len(old) != len(new):
            raise ValueError(f'The program does not have the name of its settings folder exactly once: {old[:-1].decode()}')
        at, before = self.base + address_of(data, data.index(old)), W.DWORD()
        self.k.VirtualProtectEx(self.handle, at, len(old), 4, C.byref(before))
        self.k.WriteProcessMemory(self.handle, at, new, len(new), None)
        self.k.VirtualProtectEx(self.handle, at, len(old), before.value, C.byref(before))
        if self.read(at, len(new)) != new:
            raise OSError('The game did not take a settings folder of its own')

    def read(self, at, size):
        """Memory of this game, which is our own process."""
        data, got = C.create_string_buffer(size), C.c_size_t()
        return data.raw if self.k.ReadProcessMemory(self.handle, at, data, size, C.byref(got)) else None

    def poll(self):
        if self.returncode is None and self.k.WaitForSingleObject(self.handle, 0) == 0:
            code = W.DWORD()
            self.k.GetExitCodeProcess(self.handle, C.byref(code))
            self.returncode = code.value
        return self.returncode

    def wait(self, timeout):
        self.k.WaitForSingleObject(self.handle, int(timeout * 1000))
        if self.poll() is None:
            raise subprocess.TimeoutExpired(str(self.pid), timeout)
        return self.returncode

    def terminate(self):
        self.k.TerminateProcess(self.handle, 77)

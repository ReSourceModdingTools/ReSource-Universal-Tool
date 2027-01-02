"""The command line of a game, its windows and its end. live_game starts every game with this."""

from __future__ import annotations

import ctypes as C
from ctypes import wintypes as W
import os
import shlex
import subprocess
import threading

WM_SYSCOMMAND, SC_CLOSE = 0x0112, 0xF060


def words(configured, level, extra):
    """The start options: the configured ones, and of the extra ones each that the configured ones do not set. {map} is
    the level, which also takes the place of another +map."""
    arguments = shlex.split(configured.replace('{map}', level), posix=False)
    at = next((i for i, a in enumerate(arguments) if a.lower() == '+map'), len(arguments))
    own = at + 1 < len(arguments) and arguments[at + 1][:1] not in '+-'
    arguments[at : at + 1 + own] = ['+map', level]
    return [*missing(arguments, extra), *arguments]


def missing(arguments, extra):
    """The words of each extra option, with its values, that is not among these arguments yet."""
    out = []
    present = {a.lower() for a in arguments}
    for options in extra:
        group = []
        for word in shlex.split(options, posix=False) + ['+']:
            if word[:1] in '+-' and group:
                if group[0].lower() not in present:
                    out += group
                    present.add(group[0].lower())
                group = []
            group.append(word)
    return out


def _user32():
    user = C.WinDLL('user32', use_last_error=True)
    user.OpenDesktopW.restype = W.HANDLE
    user.OpenDesktopW.argtypes = [W.LPCWSTR, W.DWORD, W.BOOL, W.DWORD]
    user.SetThreadDesktop.argtypes = user.CloseDesktop.argtypes = [W.HANDLE]
    return user


def on_desktop(name, work):
    """Do something with the windows of another desktop: Windows only lets a thread of that desktop."""
    if not name:
        return work()
    out = []

    def run():
        user = _user32()
        desk = user.OpenDesktopW(name, 0, False, 0x01FF)  # DESKTOP_ALL_ACCESS without the standard rights
        if not desk:  # it ends with its last program
            return
        try:
            if user.SetThreadDesktop(desk):
                out.append(work())
        finally:
            user.CloseDesktop(desk)

    thread = threading.Thread(target=run)
    thread.start()
    thread.join()
    return out[0] if out else None


def windows(pid):
    if os.name != 'nt':
        return []
    user, found = C.windll.user32, []
    kind = C.WINFUNCTYPE(C.c_bool, C.c_void_p, C.c_void_p)

    def visit(window, _):
        owner = W.DWORD()
        user.GetWindowThreadProcessId(C.c_void_p(window), C.byref(owner))
        if owner.value == pid and user.IsWindowVisible(C.c_void_p(window)):
            found.append(window)
        return True

    user.EnumWindows(kind(visit), None)
    return found


def hung(pid, desktop=None):
    return bool(on_desktop(desktop, lambda: any(C.windll.user32.IsHungAppWindow(C.c_void_p(w)) for w in windows(pid))))


def boxes(pid, desktop=None):
    """The texts of the message boxes a game shows, such as its own error box."""

    def read():
        user, out = C.windll.user32, []
        kind = C.WINFUNCTYPE(C.c_bool, C.c_void_p, C.c_void_p)

        def text(window, _):
            room, done = C.create_unicode_buffer(4096), C.c_size_t()
            # WM_GETTEXT with a limit, because the window of a stuck game does not answer.
            user.SendMessageTimeoutW(C.c_void_p(window), 13, C.c_size_t(4096), room, 2, 300, C.byref(done))
            if room.value and room.value not in out:
                out.append(room.value)
            return True

        child = kind(text)
        for window in windows(pid):
            name = C.create_unicode_buffer(64)
            user.GetClassNameW(C.c_void_p(window), name, 64)
            if name.value == '#32770':
                text(window, 0)
                user.EnumChildWindows(C.c_void_p(window), child, 0)
        return out

    return on_desktop(desktop, read) or []


def close(process, timeout, desktop=None):
    """Ask our own game to quit as Alt+F4 does; end that process only if it does not. Returns how it ended."""
    if process.poll() is not None:
        return 'exited'

    def ask():
        open_ones = windows(process.pid)
        for window in open_ones:
            C.windll.user32.PostMessageW(C.c_void_p(window), WM_SYSCOMMAND, SC_CLOSE, 0)
        return open_ones

    try:
        # Without a window nothing can answer, so there is nothing to wait for.
        process.wait(timeout if on_desktop(desktop, ask) else 0.5)
        return 'closed'
    except subprocess.TimeoutExpired:
        process.terminate()
        try:
            process.wait(timeout)
        except subprocess.TimeoutExpired:
            raise RuntimeError(f'Process {process.pid} has ended, but Windows still holds its memory and files after {2 * timeout:g} s. Its folder is free once it is gone') from None
        return 'ended'

"""Runs the game for the soak test: launch as Live test does, follow the session logs, notice crashes and hangs."""

import ctypes
import os
import re
import shlex
import subprocess
import time
from pathlib import Path

LOG_LINE = re.compile(r'^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+)\] ?(?:\[[\d.]+\] ?)?(.*)$')
WM_SYSCOMMAND, SC_CLOSE = 0x0112, 0xF060


def command_line(executable, map_name, settings, extra):
    """The Live test command (formats/game_session.cpp) plus the soak options, each option once."""
    configured = str(settings.get('liveGameArguments') or '+map {map}')
    arguments = shlex.split(configured.replace('{map}', map_name), posix=False)
    if '+map' not in [a.lower() for a in arguments]:
        arguments += ['+map', map_name]
    out = []
    present = {a.lower() for a in arguments}
    for options in (*extra, str(settings.get('gameLaunchOptions') or '')):
        group = []
        for word in shlex.split(options, posix=False) + ['+']:
            if word[:1] in '+-' and group:
                if group[0].lower() not in present:
                    out += group
                    present.add(group[0].lower())
                group = []
            group.append(word)
    return [str(executable), *out, *arguments]


class SessionLogs:
    """New lines of every log in the session folders created after this object."""

    def __init__(self, root):
        self.root = Path(root)
        self.before = self._folders()
        self.files = {}
        self.seen = set()

    def _folders(self):
        return {p.name for p in self.root.iterdir() if p.is_dir()} if self.root.is_dir() else set()

    def sessions(self):
        return [self.root / name for name in sorted(self._folders() - self.before)]

    def poll(self):
        """[(timestamp, text)] in time order. Lines the engine writes to several logs are returned once."""
        rows = []
        for folder in self.sessions():
            for path in sorted(folder.glob('*.log')):
                rows += self._read(path)
        rows.sort(key=lambda row: row[0])
        return rows

    def _read(self, path):
        offset, rest, stamp = self.files.get(path, (0, b'', ''))
        try:
            with path.open('rb') as stream:
                stream.seek(offset)
                data = stream.read()
        except OSError:
            return []
        offset += len(data)
        *lines, rest = (rest + data).split(b'\n')
        rows = []
        for line in lines:
            text = line.decode('utf-8', 'replace').rstrip('\r')
            match = LOG_LINE.match(text)
            if match:
                stamp, text = match.groups()
            if not text.strip() or (stamp, text) in self.seen:
                continue
            self.seen.add((stamp, text))
            rows.append((stamp, text))
        self.files[path] = (offset, rest, stamp)
        return rows


def _windows(pid):
    if os.name != 'nt':
        return []
    user32, found = ctypes.windll.user32, []
    kind = ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)

    def visit(window, _):
        owner = ctypes.c_ulong()
        user32.GetWindowThreadProcessId(ctypes.c_void_p(window), ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(ctypes.c_void_p(window)):
            found.append(window)
        return True

    user32.EnumWindows(kind(visit), None)
    return found


def hung(pid):
    return any(ctypes.windll.user32.IsHungAppWindow(ctypes.c_void_p(w)) for w in _windows(pid))


def close(process, timeout):
    """Ask our own game to quit as Alt+F4 does; end that process only if it does not. Returns how it ended."""
    if process.poll() is not None:
        return 'exited'
    for window in _windows(process.pid):
        ctypes.windll.user32.PostMessageW(ctypes.c_void_p(window), WM_SYSCOMMAND, SC_CLOSE, 0)
    try:
        process.wait(timeout)
        return 'closed'
    except subprocess.TimeoutExpired:
        process.terminate()
        process.wait(timeout)
        return 'ended'


def run(command, game, map_name, token, monitor, *, narrate=lambda text: None, is_hung=hung, clock=time.monotonic):
    """Launch, wait for the level, follow the test to its end. Returns the lines and how the run ended."""
    logs = SessionLogs(Path(game) / 'platform' / 'logs')
    process = subprocess.Popen(command, cwd=str(game), stdin=subprocess.DEVNULL)
    lines, ended, reason = [], None, None
    began = quiet = clock()
    loading = mounted = False
    name = map_name.lower()
    ready = (f'client_{name}.bsp', f'scripts/levels/{name}.rson')
    level_line = None
    try:
        while ended is None:
            exit_code = process.poll()
            rows = logs.poll()
            first = len(lines)
            lines += rows
            if rows:
                quiet = clock()
            for number, (_, text) in enumerate(rows, first):
                low = text.lower()
                if f"loading level: '{name}'" in low:
                    loading, level_line = True, number
                if loading and not mounted and any(r in low for r in ready) and 'unmount' not in low:
                    mounted = True
                    narrate(f'{map_name} mounted after {clock() - began:.0f} s')
                if f'{token}|BEGIN|' in text:
                    # The script runs, so the level is up even if its mount line has another form.
                    mounted = True
                    level_line = number if level_line is None else level_line
                if f'{token}|STOP|' in text:
                    narrate('Stop ' + text.split('|')[2])
                if f'{token}|DONE' in text:
                    ended = 'complete'
                if f'{token}|FAIL|' in text:
                    ended, reason = 'failed', text.split('|', 2)[2]
            if ended:
                break
            if exit_code is not None:
                ended = 'crash' if exit_code else 'exited'
                reason = f'The game ended before the test did, exit code {exit_code & 0xFFFFFFFF:#x}'
            elif not mounted and clock() - began > monitor['load_timeout']:
                ended, reason = 'load_timeout', f'{map_name} did not mount in {monitor["load_timeout"]} s'
            elif clock() - quiet > monitor['stall_timeout'] and mounted:
                ended = 'hang'
                reason = f'No log output for {monitor["stall_timeout"]} s' + (
                    ' and the window does not respond' if is_hung(process.pid) else ''
                )
            else:
                time.sleep(monitor['poll_seconds'])
        closed = close(process, monitor['close_timeout'])
    finally:
        # Never leave the game we started running behind an error or Ctrl+C.
        if process.poll() is None:
            process.terminate()
            process.wait()
    lines += logs.poll()
    return {
        'ended': ended,
        'reason': reason,
        'closed': closed,
        'exit_code': process.returncode,
        'mounted': mounted,
        'level_line': level_line,
        'seconds': round(clock() - began, 1),
        'lines': lines,
        'sessions': [str(p) for p in logs.sessions()],
    }

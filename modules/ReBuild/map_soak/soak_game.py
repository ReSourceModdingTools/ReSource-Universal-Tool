"""Follows the game of a soak test to the end of the route and notices crashes and hangs. live_game starts and closes it."""

import re
import time
from pathlib import Path

from foundation.runtime_diagnostics import live_notice, live_process

LOG_LINE = re.compile(r'^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+)\] ?(?:\[[\d.]+\] ?)?(.*)$')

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


def run(begin, game, map_name, token, monitor, *, narrate=lambda text: None, is_hung=live_process.hung, clock=time.monotonic):
    """Start the game with begin, wait for the level, follow the test to its end. Returns the lines and how the run ended.
    What live_game's follower tells, such as script errors, comes through narrate at once."""
    logs = SessionLogs(Path(game) / 'platform' / 'logs')
    begun = begin()
    process, watch = begun.process, live_notice.Watch(begun, narrate, monitor['load_timeout'])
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
            elif watch.without:
                ended, reason = 'failed', f'Scripts do not compile: {", ".join(watch.without)}'
            elif watch.hung:
                ended, reason = 'hang', watch.hung
            elif not mounted and clock() - began > monitor['load_timeout']:
                ended, reason = 'load_timeout', f'{map_name} did not mount in {monitor["load_timeout"]} s'
            elif clock() - quiet > monitor['stall_timeout'] and mounted:
                ended = 'hang'
                reason = f'No log output for {monitor["stall_timeout"]} s' + (
                    ' and the window does not respond' if is_hung(process.pid) else ''
                )
            else:
                time.sleep(monitor['poll_seconds'])
    finally:
        # Never leave the game we started running behind an error or Ctrl+C.
        end = watch.finish(monitor['close_timeout'])
    lines += logs.poll()
    return {
        'ended': ended,
        'reason': reason,
        'closed': end['closed'],
        'command': begun.result['command'],
        'script_errors': end.get('scriptErrors'),
        'exit_code': process.poll(),
        'mounted': mounted,
        'level_line': level_line,
        'seconds': round(clock() - began, 1),
        'lines': lines,
        'sessions': [str(p) for p in logs.sessions()],
    }

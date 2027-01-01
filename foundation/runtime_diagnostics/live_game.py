"""Start a Season 3 game for a test, see when it can be played, list the running ones and stop only our own."""

from __future__ import annotations

import ctypes as C
from ctypes import wintypes as W
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import time

from modules.ReBuild.map_soak import soak_game

from .live_log import FOLDER, GAMES, SCRIPT_ERROR, PluginLog, Reader, count_errors, crash, open_log, wait

PROFILE = GAMES['apex']
TEST = PROFILE['liveTest']
LOADING, PLAYABLE, LEFT = (re.compile(TEST[key], re.I) for key in ('loading', 'playable', 'left'))
KEPT = 'started.json'
BEFORE = 'files-before'


def _api():
    from native_runtime import API

    api = API()
    api.k.GetProcessTimes.argtypes = [W.HANDLE] + [C.POINTER(C.c_uint64)] * 4
    return api


def _process(api, pid):
    """(executable, start time) of a running process, or None."""
    handle = api.k.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION: its name and times, nothing in it
    if not handle:
        return None
    try:
        times = [C.c_uint64() for _ in range(4)]
        api.require(api.k.GetProcessTimes(handle, *map(C.byref, times)))
        # A process somebody still holds a handle to keeps its entry after it ended.
        return None if times[1].value else (api.image(handle), times[0].value)
    except OSError:
        return None
    finally:
        api.k.CloseHandle(handle)


def started_at(pid):
    found = _process(_api(), pid)
    return found[1] if found else None


def processes():
    api, room = _api(), 1024
    while True:
        pids, got = (W.DWORD * room)(), W.DWORD()
        api.require(api.k.K32EnumProcesses(pids, C.sizeof(pids), C.byref(got)))
        if got.value < C.sizeof(pids):
            break
        room *= 2
    name = PROFILE['executable'].casefold()
    for pid in pids[: got.value // C.sizeof(W.DWORD)]:
        found = _process(api, pid) if pid else None
        if found and found[0].name.casefold() == name:
            yield dict(pid=pid, folder=str(found[0].parent), started=found[1])


def running_in(game):
    game = os.path.normcase(Path(game).resolve())
    return next((p for p in processes() if os.path.normcase(p['folder']) == game), None)


class Ended(RuntimeError):
    """The game ended by itself. about: its last lines and, after a crash, the cause."""

    def __init__(self, text, about):
        super().__init__(text)
        self.about = about


def ending(game, rows=None, lines=10):
    """How the latest start of a game ended: the crash the SDK noted, its last errors and last lines."""
    rows = Reader(game).new() if rows is None else rows
    errors = [r for r in rows if r['kind'] in ('error', SCRIPT_ERROR)]
    return dict(crash=crash(game), lastErrors=errors[-lines:], lastLines=[f"{r['time'][11:]} {r['text']}" for r in rows[-lines:]])


def state_of(rows):
    """(map, state) as the log tells it: starting, loading, playable or menu."""
    level, state = None, 'starting'
    for one in rows:
        if match := LOADING.search(one['text']):
            level, state = match[1], 'loading'
        elif level and PLAYABLE.search(one['text']):
            state = 'playable'
        elif LEFT.search(one['text']):
            level, state = None, 'menu'
    return level, state


def record(game):
    try:
        return json.loads((Path(game) / FOLDER / KEPT).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return None


def games():
    out = []
    for process in processes():
        ours = record(process['folder'])
        entry = dict(pid=process['pid'], folder=process['folder'], map=None, state='starting')
        entry['startedByRut'] = bool(ours and ours.get('pid') == process['pid'] and ours['started'] == process['started'])
        try:
            log = open_log(process['folder'])
            plugin = isinstance(log, PluginLog) and log.header['started'] == process['started']
            entry['map'], entry['state'] = state_of(log.read(log.start())[0])
        except (ValueError, OSError):
            plugin = False
        entry['liveConsole'] = plugin
        out.append(entry)
    return out


def find(folder=None):
    """The game folder to work with: the given one, or the only game that runs."""
    if folder:
        game = Path(folder).expanduser().resolve()
        if not (game / PROFILE['executable']).is_file():
            raise ValueError(f'There is no {PROFILE["executable"]} in {game}')
        return game
    running = list(processes())
    if len(running) == 1:
        return Path(running[0]['folder'])
    if not running:
        raise ValueError('No game is running. Name its folder with --game-root to read the log of its last start')
    raise ValueError('Several games are running. Choose one with --game-root: ' + ', '.join(p['folder'] for p in running))


# ---- Files the game changes ----


def _saved_games():
    folder = C.c_wchar_p()
    guid = (C.c_byte * 16).from_buffer_copy(bytes.fromhex('ff325c4c9dbbb043b5b42d72e54eaaa4'))  # FOLDERID_SavedGames
    if C.windll.shell32.SHGetKnownFolderPath(C.byref(guid), 0, None, C.byref(folder)):
        return None
    try:
        return Path(folder.value)
    finally:
        C.windll.ole32.CoTaskMemFree(folder)


def _settings_files():
    saved = _saved_games()
    return [p for pattern in TEST['settingsFiles'] for p in sorted(saved.glob(pattern))] if saved else []


def _replace(path, data):
    """A new file in place of the old one, so another name of the same file (a hard link) keeps its content."""
    part = path.with_name(path.name + '.rut-part')
    part.write_bytes(data)
    part.replace(path)


def _keep_files(game, files):
    folder = game / FOLDER / BEFORE
    folder.mkdir(parents=True, exist_ok=True)
    kept = []
    for number, path in enumerate(files):
        shutil.copyfile(path, folder / str(number))
        kept.append(str(path))
    return kept


def _put_back(game, ours):
    folder, restored = game / FOLDER / BEFORE, []
    for number, name in enumerate(ours.get('files', ())):
        path, copy = Path(name), folder / str(number)
        if copy.is_file() and (not path.is_file() or path.read_bytes() != copy.read_bytes()):
            _replace(path, copy.read_bytes())
            restored.append(name)
    shutil.rmtree(folder, ignore_errors=True)
    (game / FOLDER / KEPT).unlink(missing_ok=True)
    return restored


# ---- Start and stop ----


def _set_mods(game, on, off):
    """Switch mods for this start in the mod list of the game. The old list comes back when the game stops."""
    import universal_redeploy as redeploy

    redeploy.configure(None, use_settings=True)
    path = game / redeploy.MODS_DIR / redeploy.STATUS_LIST
    known = {m['id'].casefold(): m['id'] for m in redeploy.scan(game)['mods'] if m['valid']}
    missing = [m for m in (*on, *off) if m.casefold() not in known]
    if missing:
        raise ValueError('These mods are not in the game: ' + ', '.join(missing))
    raw = path.read_bytes() if path.is_file() else b''
    text = redeploy._text(path) if raw else None
    for names, enabled in ((on, True), (off, False)):
        for name in names:
            text = redeploy.status_text(text, known[name.casefold()], enabled)
    return path, redeploy._encode_like(raw, text)


def command_line(game, level, arguments):
    import universal_worker

    settings = dict(universal_worker.settings())
    level = level or settings.get('liveGameMap')
    if not level:
        raise ValueError('Name a map with --map')
    return level, soak_game.command_line(game / PROFILE['executable'], level, settings, [arguments or '', TEST['arguments']])


def start(game, level=None, arguments='', mods=(), without_mods=(), timeout=180.0, narrate=lambda text: None):
    """Start the game and wait until its level can be played. The game keeps running after this returns."""
    game = find(game)
    if other := next(processes(), None):
        raise ValueError(f"A game already runs from {other['folder']} (process {other['pid']}). Close it first")
    if stale := record(game):
        _put_back(game, stale)  # its game ended without the stop command
    level, command = command_line(game, level, arguments)
    folder = game / FOLDER
    folder.mkdir(parents=True, exist_ok=True)
    files, change = _settings_files(), None
    if mods or without_mods:
        change = _set_mods(game, mods, without_mods)
        if change[0].is_file():
            files.append(change[0])
    ours = dict(files=_keep_files(game, files), map=level, command=shlex.join(command))
    note = folder / KEPT
    note.write_text(json.dumps(ours, indent=1), encoding='utf-8')
    if change:
        _replace(*change)
    before = _log_name(game)
    began = time.monotonic()
    flags = subprocess.CREATE_NEW_PROCESS_GROUP | subprocess.DETACHED_PROCESS
    options = dict(cwd=str(game), stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        try:
            # Out of the job of the caller, which would end the game together with the terminal.
            process = subprocess.Popen(command, creationflags=flags | subprocess.CREATE_BREAKAWAY_FROM_JOB, **options)
        except PermissionError:
            process = subprocess.Popen(command, creationflags=flags, **options)
    except OSError:
        _put_back(game, ours)
        raise
    ours |= dict(pid=process.pid, started=started_at(process.pid))
    note.write_text(json.dumps(ours, indent=1), encoding='utf-8')
    result = dict(folder=str(game), pid=process.pid, map=level, command=ours['command'])
    alive = lambda: process.poll() is None
    while alive() and _log_name(game) in (before, None) and time.monotonic() - began < timeout:
        time.sleep(0.05)
    rows, reason, reader = [], None, None
    if _log_name(game) in (before, None):
        reason = 'The game wrote no log'
    else:
        reader = Reader(game)
        loading = lambda one: (m := LOADING.search(one['text'])) and m[1].casefold() == level.casefold()
        rows, found, reason = wait(reader, loading, timeout - (time.monotonic() - began), alive)
        if found:
            narrate(f'{level} is loading after {time.monotonic() - began:.0f} s')
            ready = lambda one: PLAYABLE.search(one['text'])
            # Both lines can come in 1 read.
            if not any(map(ready, rows[rows.index(found) :])):
                more, found, reason = wait(reader, ready, timeout - (time.monotonic() - began), alive)
                rows += more
        if found:
            reason = None
        # Cursors of the live log and of the log files differ, so the plugin has to be there from the first line.
        result |= dict(cursor=reader.cursor, liveConsole=isinstance(open_log(game), PluginLog))
    result |= dict(playable=reason is None, seconds=round(time.monotonic() - began, 1))
    errors = count_errors(rows)
    result['scriptErrors'] = errors['count']
    if reason:
        code = process.poll()
        if code is not None:
            reason = f'The game ended while it was starting, exit code {code & 0xFFFFFFFF:#x}'
        result |= dict(why=reason, state=state_of(rows)[1])
        result |= ending(game, rows) | ({} if code is not None else dict(crash=None))
        if code is not None:
            result['restoredFiles'] = _put_back(game, ours)
    return result


def _log_name(game):
    try:
        return open_log(game).name
    except (ValueError, OSError):
        return None


class _Process:
    """A process of an earlier call, with what soak_game.close needs of it."""

    def __init__(self, pid, started):
        self.pid, self.started = pid, started

    def poll(self):
        return None if started_at(self.pid) == self.started else 0

    def wait(self, timeout):
        limit = time.monotonic() + timeout
        while self.poll() is None:
            if time.monotonic() > limit:
                raise subprocess.TimeoutExpired(str(self.pid), timeout)
            time.sleep(0.05)

    def terminate(self):
        if self.poll() is None:
            os.kill(self.pid, 9)


# What a running game can read from its files again: the console command and the line that tells it is done.
RELOAD = TEST['reload']


def reload(console, what, timeout):
    """Read script or weapon files again in the same game. Lines and script errors of it are counted."""
    level = state_of(Reader(console.game).new())[0]
    if '{map}' in RELOAD[what]['command'] and not level:
        raise ValueError('No map is loaded')
    began = time.monotonic()
    done, known = console.run([RELOAD[what]['command'].format(map=level)])
    ready = re.compile(RELOAD[what]['done']) if 'done' in RELOAD[what] else None
    console.followed(done, known, timeout if ready else 1.0, ready and (lambda one: ready.search(one['text'])))
    command = done['commands'][0]
    worked = done.get('found', command['status'] in ('ok', 'no output'))
    result = dict(done=worked, reloaded=RELOAD[what]['about'], seconds=round(time.monotonic() - began, 1))
    if not worked:
        result['why'] = command.get('why') or done['why']
    return result | {key: done[key] for key in ('cursor', 'scriptErrors', 'warnings')} | dict(output=command.get('output', []))


def stop(game=None, timeout=20.0):
    """Close a game that start() started, and put back the settings it changed."""
    if game is None:
        own = [g for g in games() if g['startedByRut']]
        if len(own) != 1:
            raise ValueError('Name the game with --game-root' if own else 'No game that RUT started is running')
        game = own[0]['folder']
    game = find(game)
    ours, now = record(game), running_in(game)
    if not ours:
        raise ValueError(f'RUT did not start the game in {game}, so it does not stop it')
    if now and (now['pid'] != ours.get('pid') or now['started'] != ours['started']):
        raise ValueError(f"The game in {game} (process {now['pid']}) was not started by RUT, so it is not stopped")
    ended = soak_game.close(_Process(ours['pid'], ours['started']), timeout) if now else 'was not running any more'
    return dict(folder=str(game), pid=ours.get('pid'), ended=ended, restoredFiles=_put_back(game, ours))

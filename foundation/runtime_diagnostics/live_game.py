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

from . import live_events, live_files, live_process
from .live_log import ANSWERED, FOLDER, GAMES, SCRIPT_ERROR, PluginLog, Reader, count_errors, crash, open_log, wait, want
import rut_job_log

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
    """Start time of a process, None once it is gone. Its end time and name change before it lets go of its files."""
    api = _api()
    handle = api.k.OpenProcess(0x101000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE
    if not handle:
        return None
    try:
        api.k.WaitForSingleObject.argtypes = [W.HANDLE, W.DWORD]
        times = [C.c_uint64() for _ in range(4)]
        api.require(api.k.GetProcessTimes(handle, *map(C.byref, times)))
        return times[0].value if api.k.WaitForSingleObject(handle, 0) else None
    finally:
        api.k.CloseHandle(handle)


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
    path = os.path.normcase(Path(game).resolve())
    found = next((p for p in processes() if os.path.normcase(p['folder']) == path), None)
    if not found and (ours := record(game)) and ours.get('pid') and started_at(ours['pid']) == ours['started']:
        return dict(pid=ours['pid'], folder=str(game), started=ours['started'])  # a program with another name
    return found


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


def state_of(rows, state='starting'):
    """(map, state) as the log tells it: starting, loading, playable or menu. state: the one before these rows."""
    level = None
    for one in rows:
        if match := LOADING.search(one['text']):
            level, state = match[1], 'loading'
        elif (level or state == 'loading') and PLAYABLE.search(one['text']):
            state = 'playable'
        elif LEFT.search(one['text']):
            level, state = None, 'menu'
    return level, state


def record(game):
    try:
        return json.loads((Path(game) / FOLDER / KEPT).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return None


def started_by_rut(game, running):
    ours = record(game)
    return bool(ours and ours.get('pid') == running['pid'] and ours['started'] == running['started'])


def games():
    from . import live_hold

    out = []
    for process in processes():
        entry = dict(pid=process['pid'], folder=process['folder'], map=None, state='starting')
        entry['startedByRut'] = started_by_rut(process['folder'], process)
        try:
            log = open_log(process['folder'])
            plugin = isinstance(log, PluginLog) and log.header['started'] == process['started']
            entry['map'], entry['state'] = state_of(log.read(log.start())[0])
        except (ValueError, OSError):
            plugin = False
        entry['liveConsole'] = plugin
        entry['heldBy'] = [one['name'] for one in live_hold.holders(process['folder'])]
        out.append(entry)
    return out


def find(folder=None, holder=None, executable=None):
    """The game folder to work with: the given one, or the only game that runs, of several the only one of this holder."""
    if folder:
        game, name = Path(folder).expanduser().resolve(), executable or PROFILE['executable']
        if not (game / name).is_file() and not running_in(game):
            raise ValueError(f'There is no {name} in {game}')
        return game
    running = list(processes())
    if holder and len(running) > 1:
        from . import live_hold

        own = [p for p in running if any(live_hold.same(one, holder) for one in live_hold.holders(p['folder']))]
        running = own or running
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


def _keep_files(game, files):
    folder = game / FOLDER / BEFORE
    folder.mkdir(parents=True, exist_ok=True)
    kept = []
    for number, path in enumerate(files):
        shutil.copyfile(path, folder / str(number))
        kept.append(str(path))
    return kept


def _switch_parts(game, values):
    """Write these values ({mod id: value}) in the mod list as it is without packs, and make the packs of the game, if it has any, from it."""
    import universal_redeploy as redeploy

    redeploy.configure(None, use_settings=True)
    with redeploy.packs.flat(game):
        path = game / redeploy.MODS_DIR / redeploy.STATUS_LIST
        raw = path.read_bytes() if path.is_file() else b''
        text = redeploy._text(path) if raw else None
        for name, value in values.items():
            text = redeploy.status_text(text, name, value is None or redeploy.switched_on(value))
        live_files.write(path, redeploy._encode_like(raw, text))


def _renew_mods(game):
    """Put the mods onto the scripts the game has now, when an update changed them or other mods are switched on. What was done, or why not; it never holds up a start."""
    import universal_redeploy as redeploy

    redeploy.configure(None, use_settings=True)
    try:
        done = redeploy.renew(game)
    except (OSError, ValueError, RuntimeError) as error:
        return [f'The mods could not be put onto the scripts this game has now: {error}']
    told = []
    if done['older']:
        told.append(f"The game has other scripts than its mods were made from ({len(done['older'])} files): the mods were put onto them")
    if done['other_mods']:
        told.append(f"Other mods are switched on than before ({len(done['other_mods'])} shared files): they were merged again")
    return [*told, *done['warnings']] if told else []


def _put_back(game, ours):
    folder, restored = game / FOLDER / BEFORE, []
    if switched := ours.get('switched'):
        _switch_parts(game, switched)
        restored.append('mods.vdf')
    for number, name in enumerate(ours.get('files', ())):
        path, copy = Path(name), folder / str(number)
        if copy.is_file() and (not path.is_file() or path.read_bytes() != copy.read_bytes()):
            live_files.write(path, copy.read_bytes())
            restored.append(name)
    shutil.rmtree(folder, ignore_errors=True)
    for made in ours.get('made', ()):
        for _ in range(20):  # Windows frees the files of an ended process late
            shutil.rmtree(made, ignore_errors=True)
            if not Path(made).exists():
                break
            time.sleep(0.25)
    (game / FOLDER / KEPT).unlink(missing_ok=True)
    return restored


# ---- Start and stop ----


def _set_mods(game, on, off):
    """({mod id: its value now}, {mod id: its value for this start}). Only these are switched back after the game: a test that
    ended without its stop is put back at the next start, and mods can have been installed since."""
    import universal_redeploy as redeploy

    redeploy.configure(None, use_settings=True)
    known = {m['id'].casefold(): m['id'] for m in redeploy.scan(game)['mods'] if m['valid']}
    on, off = (redeploy.packs.with_parts(game, names) for names in (on, off))
    missing = [m for m in (*on, *off) if m.casefold() not in known]
    if missing:
        raise ValueError('These mods are not in the game: ' + ', '.join(missing))
    status, _ = redeploy._status_list(game)
    return ({known[m.casefold()]: status.get(m.casefold(), (None, None))[1] for m in (*on, *off)},
            {known[m.casefold()]: '1' if m in on else '0' for m in (*on, *off)})


def command_line(game, level, arguments, configured=None, executable=None, extra=''):
    """(level, command). configured: take these start options instead of the ones in the settings of RUT."""
    import universal_worker

    settings = dict(universal_worker.settings())
    level = level or settings.get('liveGameMap')
    if not level:
        raise ValueError('Name a map with --map')
    configured = str(settings.get('liveGameArguments') or '+map {map}') if configured is None else configured
    more = [arguments or '', extra, TEST['arguments'], TEST['noErrorBox'], str(settings.get('gameLaunchOptions') or '')]
    return level, [str(game / (executable or PROFILE['executable'])), *live_process.words(configured, level, more)]


def script_errors_go_on(game, timeout=5.0):
    """Whether the running game goes on after a script error, read from its console variable."""
    from .live_console import Console

    wanted = TEST['goesOnAfterScriptErrors']
    try:
        value = Console(game, timeout).convars([wanted['convar']])['convars'][0].get('value')
    except (RuntimeError, ValueError, OSError) as error:
        return dict(convar=wanted['convar'], goesOn=None, why=str(error))
    return dict(convar=wanted['convar'], value=value, wantedValue=wanted['value'], goesOn=value == wanted['value'])


def _create(game, command, background):
    flags = subprocess.CREATE_NEW_PROCESS_GROUP | subprocess.DETACHED_PROCESS
    options = dict(cwd=str(game), stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if background:
        options['startupinfo'] = subprocess.STARTUPINFO(dwFlags=subprocess.STARTF_USESHOWWINDOW, wShowWindow=4)  # SW_SHOWNOACTIVATE
    try:
        # Out of the job of the caller, which would end the game together with the terminal.
        with rut_job_log.another_way():
            return subprocess.Popen(command, creationflags=flags | subprocess.CREATE_BREAKAWAY_FROM_JOB, **options)
    except PermissionError:
        return subprocess.Popen(command, creationflags=flags, **options)


def _launch(game, level, command, mods, without_mods, note_more, apart=None, background=False):
    """Keep the files the game changes, switch mods and start it."""
    folder = game / FOLDER
    folder.mkdir(parents=True, exist_ok=True)
    settings, change = _settings_files(), None
    files = [] if apart else list(settings)
    if mods or without_mods:
        before, change = _set_mods(game, mods, without_mods)
        note_more = {**note_more, 'switched': before}
    ours = dict(files=_keep_files(game, files), map=level, command=shlex.join(command), **note_more)
    if apart:
        ours |= dict(made=apart.folders(), desktop=apart.desktop)
    note = folder / KEPT
    live_files.write(note, json.dumps(ours, indent=1))
    try:
        if change:
            _switch_parts(game, change)
        if apart:
            apart.make(settings)
        ours['notRecorded'] = live_events.prepare(game, command[0])
        before = _log_name(game)
        began = time.monotonic()
        process = apart.start(command, game) if apart else _create(game, command, background)
    except BaseException:
        _put_back(game, ours)
        raise
    ours |= dict(pid=process.pid, started=started_at(process.pid))
    live_files.write(note, json.dumps(ours, indent=1))
    return ours, process, began, before


class Begun:
    """A game that start has just begun: its process, the hold of its folder and what has to be put back after it."""

    def __init__(self, game, level, arguments, mods, without_mods, holder, wait_free, tags, expected, configured, executable, apart, background):
        from . import live_apart, live_hold
        from .live_console import announcement

        self.game, self.holder = game, holder or f'start-{os.getpid()}'
        limit = time.monotonic() + wait_free
        said = ' '.join(f'+{command} "{text}"' for command, _, text in (announcement(one).partition(' ') for one in expected))
        apart = live_apart.Apart(TEST['apart'], _saved_games()) if apart else None
        self.level, command = command_line(game, level, f'{arguments or ""} {said}', configured, executable, apart.arguments if apart else '')
        self.held = live_hold.take(game, self.holder, os.getpid(), wait_free, named=bool(holder))
        try:
            # A game with a desktop and settings of its own runs beside the others, but 1 in a folder.
            while (other := running_in(game) if apart else next(processes(), None) or running_in(game)) and time.monotonic() < limit:
                time.sleep(0.25)
            if other:
                raise ValueError(f"A game already runs from {other['folder']} (process {other['pid']}). Close it first")
            if stale := record(game):
                _put_back(game, stale)  # its game ended without the stop command
            renewed = _renew_mods(game)
            want(game, tags, expected, anew=True)
            note_more = dict(holder=self.holder, held=self.held)
            self.ours, self.process, self.began, self.before = _launch(game, self.level, command, mods, without_mods, note_more, apart, background)
            if started_at(self.process.pid):  # otherwise it ended at once, which is told later
                live_hold.give_to(game, self.holder, self.process.pid)
        except BaseException:
            live_hold.release(game, self.holder, self.held)
            raise
        self.result = dict(folder=str(game), pid=self.process.pid, map=self.level, command=self.ours['command'], notRecorded=self.ours['notRecorded'], modsRenewed=renewed)

    def alive(self):
        return self.process.poll() is None

    def seconds(self):
        return time.monotonic() - self.began

    def reader(self, timeout):
        """The log of this start from its first line, or None when the game wrote none."""
        while _log_name(self.game) in (self.before, None):
            if not self.alive() or self.seconds() > timeout:
                return None
            time.sleep(0.05)
        return Reader(self.game)

    def over(self):
        """Put the files back after the game has ended by itself. The stop command does it for a game it closes."""
        from . import live_hold

        now = record(self.game)
        if not now or now.get('pid') != self.process.pid or now.get('stopping'):
            return []
        restored = _put_back(self.game, now)
        live_hold.release(self.game, self.holder, self.held)
        return restored


def begin(game, level=None, arguments='', mods=(), without_mods=(), holder=None, wait_free=0.0, tags=(), expected=(),
          configured=None, executable=None, apart=False, background=False):  # fmt: skip
    """Start a game: every game RUT starts is started here. configured: start options instead of those of the settings.
    executable: another program in the folder. apart: unseen beside the user's game, with settings folders of its own.
    background: its window does not come to the front."""
    return Begun(find(game, executable=executable), level, arguments, mods, without_mods, holder, wait_free, tags, expected,
                 configured, executable, apart, background)  # fmt: skip


def start(begun, timeout=180.0, narrate=lambda text: None, go_on=False, tell=lambda error: None):
    """Wait until the level of a game that has begun can be played. The game keeps running after this returns, except
    when a script does not compile: then that side has none and the game is closed, unless go_on. tell gets each script
    error at once."""
    game, level = begun.game, begun.level
    result, rows, reason, reader = begun.result, [], None, begun.reader(timeout)
    if not reader:
        reason = 'The game wrote no log'
    else:
        seen = dict(loading=False, broken=None)

        def over(one):
            """The level can be played, or a script does not compile."""
            if one['kind'] == SCRIPT_ERROR:
                tell(one)
                if one['compile'] and not go_on:
                    seen['broken'] = seen['broken'] or one
                return bool(seen['broken'])
            if (m := LOADING.search(one['text'])) and m[1].casefold() == level.casefold():
                seen['loading'] = True
                narrate(f'{level} is loading after {begun.seconds():.0f} s')
            return seen['loading'] and PLAYABLE.search(one['text'])

        rows, found, reason = wait(reader, over, timeout - begun.seconds(), begun.alive)
        if found:
            broken = seen['broken']
            reason = f"The {broken['side']} side has no scripts, because they do not compile: {broken['message']}" if broken else None
        # Cursors of the live log and of the log files differ, so the plugin has to be there from the first line.
        result |= dict(cursor=reader.cursor, liveConsole=isinstance(open_log(game), PluginLog))
    result |= dict(playable=reason is None, seconds=round(begun.seconds(), 1))
    result['scriptErrors'] = count_errors(rows)
    if reader:
        reader.name = ANSWERED
        reader.keep()
    if begun.alive() and not reason:
        result['scriptErrorsGoOn'] = script_errors_go_on(game)
        result['withoutScripts'] = without_scripts(game)
    if reason:
        code = begun.process.poll()
        if code is not None:
            reason = f'The game ended while it was starting, exit code {code & 0xFFFFFFFF:#x}'
        result |= dict(why=reason, state=state_of(rows)[1], running=code is None)
        result |= ending(game, rows) | ({} if code is not None else dict(crash=None))
        if code is not None:
            result['restoredFiles'] = begun.over()
        elif reader and seen['broken']:
            closed = stop(game)
            result |= dict(running=False, closed=closed['ended'], restoredFiles=closed['restoredFiles'])
    return result


def without_scripts(game, timeout=5.0):
    """The sides of the running game that have no scripts now, or None when the game cannot say it. Between 2 tries to
    compile a side it has an empty one, which only the log tells from a working one."""
    from .live_console import Console
    from .live_notice import Sides

    try:
        there, log = Console(game, timeout).sides(), Sides()
        for one in Reader(game).new():
            log.see(one)
        return [side for side, has in there.items() if not has or side in log.broken]
    except (RuntimeError, ValueError, OSError, KeyError):
        return None


def _log_name(game):
    try:
        return open_log(game).name
    except (ValueError, OSError):
        return None


class _Process:
    """A process of an earlier call, with what live_process.close needs of it."""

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
            try:
                os.kill(self.pid, 9)
            except PermissionError:  # Windows refuses it for a process that has ended and is still letting go of its memory and files
                if _process(_api(), self.pid):
                    raise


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
    over = lambda one: one.get('compile') or ready.search(one['text'])
    console.followed(done, known, timeout if ready else 1.0, ready and over)
    command = done['commands'][0]
    broken = next((one for one in done['scriptErrors']['different'] if one['compile']), None)
    worked = not broken and done.get('found', command['status'] in ('ok', 'no output'))
    result = dict(done=worked, reloaded=RELOAD[what]['about'], seconds=round(time.monotonic() - began, 1))
    if not worked:
        result['why'] = f"A script does not compile: {broken['message']}" if broken else command.get('why') or done['why']
    return result | {key: done[key] for key in ('cursor', 'scriptErrors', 'warnings')} | dict(output=command.get('output', []))


def stop(game, timeout=20.0):
    """Close a game that start() started, and put back the settings it changed."""
    game = Path(game).resolve()
    ours, now = record(game), running_in(game)
    if not ours:
        raise ValueError(f'RUT did not start the game in {game}, so it does not stop it')
    if now and (now['pid'] != ours.get('pid') or now['started'] != ours['started']):
        raise ValueError(f"The game in {game} (process {now['pid']}) was not started by RUT, so it is not stopped")
    live_files.write(game / FOLDER / KEPT, json.dumps(ours | dict(stopping=True), indent=1))
    ended = live_process.close(_Process(ours['pid'], ours['started']), timeout, ours.get('desktop')) if now else 'was not running any more'
    result = dict(folder=str(game), pid=ours.get('pid'), ended=ended, restoredFiles=_put_back(game, ours))
    from . import live_hold

    if 'holder' in ours:
        live_hold.release(game, ours['holder'], ours['held'])
    try:
        errors = dict(scriptErrors=count_errors(Reader(game).new()))  # of the whole run
    except (ValueError, OSError) as error:
        errors = dict(notRead=str(error))
    return result | errors

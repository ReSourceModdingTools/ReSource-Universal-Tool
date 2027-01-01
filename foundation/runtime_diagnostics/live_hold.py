"""Who works with a game folder now: a folder mods-held-by-NAME in it that everybody who changes or starts the game respects.

holder.json in it has the process the hold belongs to. When that process is gone the hold is over. A hold without that
file was made by hand and lasts until its folder is deleted.
"""

from __future__ import annotations

from datetime import datetime
import json
from pathlib import Path
import re
import shutil
import time

from rut_file_lock import file_lock

from . import live_game
from .live_log import FOLDER

PREFIX, NOTE = 'mods-held-by-', 'holder.json'


class Held(ValueError):
    pass


def _read(folder):
    try:
        return json.loads((folder / NOTE).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return {}


def holders(game):
    """The holds that count now."""
    out = []
    for folder in sorted(Path(game).glob(PREFIX + '*')):
        note = _read(folder)
        if note.get('pid') is None or live_game.started_at(note['pid']) == note['started']:
            out.append(dict(name=folder.name[len(PREFIX) :], folder=str(folder), pid=note.get('pid'), since=note.get('since'),
                            named=note.get('named', True)))  # fmt: skip
    return out


def same(one, holder):
    """Whether a hold is of this name. The hold of a start without a name is of every caller without one."""
    return one['name'].casefold() == holder.casefold() if holder else not one['named']


def check(game, holder, anyway=False):
    """Refuse to change or close a game that somebody else holds."""
    others = [] if anyway else [one for one in holders(game) if not same(one, holder)]
    if others:
        raise Held(f"This game is not yours: {', '.join(map(told, others))} holds it. Nothing was done. Your own game needs "
                   'the name given at its start with --holder NAME; --anyway uses the game of somebody else')  # fmt: skip


def told(one):
    process = f"process {one['pid']}" if one['pid'] else 'without a process'
    return f"{one['name']} ({process}, since {one['since'] or 'unknown'}, {one['folder']})"


def _write(folder, pid, named=True):
    folder.mkdir(exist_ok=True)
    note = dict(since=datetime.now().isoformat(sep=' ', timespec='seconds'), named=named)
    if pid is not None:
        started = live_game.started_at(pid)
        if started is None:
            raise ValueError(f'There is no process {pid}')
        note |= dict(pid=pid, started=started)
    (folder / NOTE).write_text(json.dumps(note, indent=1), encoding='utf-8')


def take(game, name, pid=None, seconds=0.0, named=True):
    """Hold the game folder for a process, or without one until release. Waits this long while somebody else holds it.
    Returns the note of a hold this name had already, otherwise None."""
    if not re.fullmatch(r'[\w.-]+', name):
        raise ValueError('The name of a holder has letters, digits, dots, - and _')
    game, limit = Path(game), time.monotonic() + seconds
    (game / FOLDER).mkdir(parents=True, exist_ok=True)
    while True:
        with file_lock(game / FOLDER / 'hold.lock'):
            now = holders(game)
            others = [one for one in now if one['name'].casefold() != name.casefold()]
            if not others:
                own = game / (PREFIX + name)
                before = _read(own) if now else None
                for folder in game.glob(PREFIX + '*'):  # what is left of processes that are gone
                    if folder != own:
                        shutil.rmtree(folder)
                _write(own, pid, named)
                return before
        if time.monotonic() >= limit:
            raise Held('The game folder is held by ' + ', '.join(map(told, others)) + '. Wait for it with --wait-free SECONDS')
        time.sleep(0.25)


def give_to(game, name, pid):
    """The hold goes over to another process, such as the game that was just started."""
    folder = Path(game) / (PREFIX + name)
    _write(folder, pid, _read(folder).get('named', True))


def release(game, name, before=None):
    """End the hold of this name, or put back the one it had before."""
    folder = Path(game) / (PREFIX + name)
    if not folder.is_dir():
        return False
    if before is not None:
        (folder / NOTE).write_text(json.dumps(before, indent=1), encoding='utf-8')
    else:
        shutil.rmtree(folder)
    return True

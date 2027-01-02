"""The game that is built for, for the scripts. Same data (foundation/profiles/target-games.json), same settings and same
order as foundation/target_game.cpp: RUT_BUILD_GAME (a folder or a name; every job gets it from the window or the command
that started it), then the settings. A chosen game that is not installed is never replaced by another one.
"""
import functools
import json
import os
import sys
from pathlib import Path
from typing import NamedTuple

import game_libraries
import rut_job_log
import rut_paths

ROOT = Path(__file__).resolve().parents[2]
VARIABLE = 'RUT_BUILD_GAME'
SAY = 'RUT_SAY_GAME'  # a command line that shows the user which game a command works for
OPTIONS = ('--game', '--game-root')


class Choice(NamedTuple):
    game: dict | None  # None: nothing chosen, or a folder that is none of the games
    folder: Path | None  # None: not found on this PC


@functools.cache
def targets():
    return json.loads((ROOT / 'foundation/profiles/target-games.json').read_text(encoding='utf-8'))['games']


@functools.cache
def _profiles():
    return json.loads((ROOT / 'foundation/runtime_diagnostics/game-profiles.json').read_text(encoding='utf-8-sig'))


def find(name):
    """The game with this id, label or alias."""
    name = str(name or '').casefold()
    return next((g for g in targets() if name in (n.casefold() for n in (g['id'], g['label'], *g.get('aliases', ())))), None) if name else None


def install_root(folder):
    """The folder with the game's program: the folder itself or one above it (its paks folder can be named too)."""
    folder = Path(folder)
    programs = [g['executable'] for g in _profiles()['games'].values() if g.get('executable')]
    return next((p for p in (folder, *folder.parents) if any((p / e).is_file() for e in programs)), folder)


_read = {}  # {file: (its state, the game)}


def recognise(folder):
    """The game a folder holds, from its own files."""
    for file in dict.fromkeys(f for g in targets() for f in g['files']):
        path = Path(folder) / file
        try:
            facts = path.stat()
            state = facts.st_size, facts.st_mtime_ns
            if (kept := _read.get(str(path))) is None or kept[0] != state:
                data = path.read_bytes()
                found = [g for g in targets() if file in g['files'] and any(t.encode() in data for t in g['text'])]
                kept = _read[str(path)] = state, found[0] if len(found) == 1 else None
        except OSError:
            continue
        if kept[1]:
            return kept[1]
    return None


def installed(game):
    """The folder of a game: the one in the settings, else found in its places on this PC; None when there is none."""
    saved = (rut_paths.user_settings().get('games') or {}).get(game['id'])
    if saved and recognise(root := install_root(saved)) is game:
        return root
    hives = (_profiles().get('discovery') or {}).get('registryHives', ())
    profile = _profiles()['games'].get(game.get('profile'), {})
    for discovery in (game.get('discovery') or {}, profile.get('discovery') or {}):
        for library in game_libraries.roots(discovery.get('libraryRoots', ()), hives):
            for folder in sorted(library.iterdir()) if library.is_dir() else ():
                if folder.is_dir() and recognise(folder) is game:
                    return folder
    return None


def choose(name, folder):
    """A folder that holds another of the games than `name` counts as that game."""
    wanted = find(name)
    if not folder:
        return Choice(wanted, installed(wanted) if wanted else None)
    root = install_root(folder)
    if found := recognise(root):
        return Choice(found, root)
    return Choice(None, root) if root.is_dir() else Choice(wanted, None)


def current():
    if given := os.environ.get(VARIABLE):
        return choose(given, None) if find(given) else choose(None, given)
    saved = rut_paths.user_settings()
    return choose(saved.get('game'), (saved.get('dependencies') or {}).get('gamePaks'))


def missing(game):
    return (f'{game["label"]} was not found on this PC. Choose its folder in Settings, or name it with --game. '
            'RUT does not use another game in its place.')


def folder_of(value):
    """The folder that the value of a --game option means: a folder, or the name of a game. None when there is none."""
    game = None if Path(value).exists() else find(value)
    if not game:
        return Path(value)
    if (folder := installed(game)) is None:
        raise ValueError(missing(game))
    return folder


def expand(args):
    """Command arguments with names of games after --game and --game-root turned into their folders."""
    out = []
    for at, arg in enumerate(args):
        option, equals, value = arg.partition('=')
        if equals and option in OPTIONS and find(value):
            arg = f'{option}={folder_of(value)}'
        elif at and args[at - 1] in OPTIONS and find(arg):
            arg = str(folder_of(arg))
        out.append(arg)
    return out


def use(value):
    """--game before a command: this run and the programs it starts work for that game."""
    game = find(value)
    if not game and not Path(value).is_dir():
        raise ValueError(f'No game is named {value}, and there is no such folder. Names: ' + ', '.join(g['id'] for g in targets()))
    folder = folder_of(value) if not game else installed(game)
    os.environ[VARIABLE] = str(folder) if folder else game['id']


_told = set()


def tell(folder):
    """Writes down, once, which game a command works with: in the log of the job, and on a command line also there."""
    folder = Path(folder)
    if folder in _told:
        return
    _told.add(folder)
    game = recognise(folder)
    text = f'Game: {game["label"]}, {folder}' if game else f'Game: {folder}'
    rut_job_log.info(text)
    if os.environ.get(SAY):
        print(text, file=sys.stderr, flush=True)


def required(value=None):
    """The folder for a command that cannot do without one: the given folder or name, else the chosen game."""
    if value:
        folder = folder_of(value)
    else:
        choice = current()
        if not (folder := choice.folder):
            raise ValueError(missing(choice.game) if choice.game else 'RUT did not find the game. Name it with --game.')
    tell(folder)
    return folder

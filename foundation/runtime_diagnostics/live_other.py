"""For a debugger or capture tool that has to create the game itself: live_game cannot start it then, but it is held, started
with the same test options and followed like every other test game."""

import shlex
import subprocess
import sys
from pathlib import Path

import rut_paths

from . import live_game, live_hold, live_process


def is_game(executable):
    return Path(executable).name.casefold() == live_game.PROFILE['executable'].casefold()


def options(executable, arguments, holder):
    """The start options, a list: for the game with those of a test game. Refuses a game folder that somebody else holds."""
    if not is_game(executable):
        return list(arguments)
    live_hold.check(Path(executable).parent, holder)
    return [*live_process.missing(arguments, [live_game.TEST['arguments'], live_game.TEST['noErrorBox']]), *arguments]


def follow(executable, holder, process, log):
    """Call it right before the program with this process id creates the game. What the game says goes to the file log until it
    has ended or that program is gone. Returns why nobody follows, or None."""
    if not is_game(executable):
        return 'It is not the game'
    try:
        with Path(log).open('wb') as out:
            subprocess.Popen(
                [sys.executable, '-B', '-u', str(rut_paths.script('universal_worker.py')), 'runtime-diagnostics', 'read', '--follow',
                 '--next-start', '--holder', holder, '--process', str(process), '--game-root', str(Path(executable).parent)],
                stdin=subprocess.DEVNULL, stdout=out, stderr=subprocess.STDOUT, creationflags=subprocess.CREATE_NO_WINDOW,
            )  # fmt: skip
    except OSError as error:
        return f'The game is not followed: {error}'

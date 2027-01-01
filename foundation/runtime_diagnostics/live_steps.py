"""Steps in a running game: commands, script code, console variables, waiting for a line and pictures, 1 after another.

Every step is noted with what came back, so a session can be saved and played again as a test.
"""

from __future__ import annotations

import json
from pathlib import Path
import time

from . import live_game
from .live_log import FOLDER, SCRIPT_ERROR, Filter, Reader, count_errors, unexpected, wait

FORMAT = 'resource-live-test-v1'
NOTES = 'steps.jsonl'
# What a step gave that has to be the same when it is played again: always, and with exact.
SAME = ('status',)
EXACT = ('status', 'value', 'output')


def _notes(game):
    return Path(game) / FOLDER / NOTES


def note(console, step, result):
    """Remember 1 step of this start of the game."""
    line = json.dumps(dict(started=console.log.header['started'], step=step, result=result), ensure_ascii=False)
    with _notes(console.game).open('a', encoding='utf-8', newline='\n') as stream:
        stream.write(line + '\n')


def noted(game, started):
    try:
        lines = _notes(game).read_text(encoding='utf-8').splitlines()
    except FileNotFoundError:
        return []
    return [one for one in map(json.loads, lines) if one['started'] == started]


def save(path, level, steps):
    """Write a test: the steps with what each of them gave."""
    kept = [one['step'] | dict(gave={k: one['result'][k] for k in EXACT if k in one['result']}) for one in steps]
    text = json.dumps(dict(format=FORMAT, map=level, steps=kept), indent=1, ensure_ascii=False)
    Path(path).write_text(text + '\n', encoding='utf-8', newline='\n')
    return len(kept)


def load(path):
    test = json.loads(Path(path).read_text(encoding='utf-8-sig'))
    if test.get('format') != FORMAT:
        raise ValueError(f'This is not a saved test of a running game: {path}')
    return test


class Runner:
    def __init__(self, console, take_pictures, pictures=None, go_on=False):
        self.go_on = go_on
        self.console, self.take_pictures, self.pictures = console, take_pictures, pictures or {}
        self.reader = Reader(console.game, 'now')
        self.cursor = self.reader.cursor
        self.rows, self.looked = [], 0  # every line since the start, and how many of them a wait has passed

    def step(self, step):
        began = time.perf_counter()
        try:
            result = getattr(self, '_' + step['do'])(step)
        except (RuntimeError, ValueError, OSError) as error:
            result = dict(status='failed', why=str(error))
        result.setdefault('milliseconds', round((time.perf_counter() - began) * 1000, 1))
        note(self.console, step, result)
        return result

    def _command(self, step):
        return self.console.run([step['text']])[0]['commands'][0]

    def _script(self, step):
        return self.console.script(step['code'], step.get('side', 'server'), step.get('value'))

    def _set(self, step):
        return self.console.convars([step['name']], [step['value']])['convars'][0]

    def _restore(self, step):
        self.console.restore(step.get('names', ()))
        return dict(status='ok')

    def _alive(self):
        return live_game.running_in(self.console.game) is not None

    def _stops(self, one):
        """A script error nobody expected ends the run, so waiting goes no further."""
        return not self.go_on and one['kind'] == SCRIPT_ERROR and 'expected' not in one

    def _pause(self, step):
        self.rows += wait(self.reader, self._stops, step['seconds'], self._alive)[0]
        return dict(status='ok')

    def _wait(self, step):
        match = Filter([step['text']] if 'text' in step else (), [step['pattern']] if 'pattern' in step else ())
        for number in range(self.looked, len(self.rows)):
            if match(self.rows[number]):
                self.looked = number + 1
                return dict(status='ok', line=self.rows[number])
        rows, found, why = wait(self.reader, lambda one: match(one) or self._stops(one), step.get('seconds', 60), self._alive)
        before = len(self.rows)
        self.rows += rows
        if not found or not match(found):
            self.looked = len(self.rows)
            return dict(status='not found', why='A script error came instead of such a line' if found else why)
        self.looked = before + next(i for i, one in enumerate(rows) if one is found) + 1
        return dict(status='ok', line=found)

    def _pictures(self, step):
        order = {key: value for key, value in step.items() if key != 'do'} | self.pictures
        return dict(status='ok') | self.take_pictures(self.console.game, order)

    def errors(self):
        self.rows += self.reader.new()
        self.console.given |= {one.get('number') for one in self.rows}
        return count_errors(self.rows)


def run(console, steps, take_pictures, pictures=None, go_on=False):
    """Run steps. Unless go_on it stops at the first one that did not work, and at a script error from anywhere in the
    game that nobody expected."""
    runner, done = Runner(console, take_pictures, pictures, go_on), []
    for step in steps:
        result = runner.step(step)
        done.append(dict(step=step, result=result))
        if not go_on and (bad(result) or unexpected(runner.errors())):
            break
    return dict(cursor=runner.cursor, steps=done, notRun=len(steps) - len(done), scriptErrors=runner.errors())


def bad(result):
    errors = result.get('scriptErrors', ())
    if any('expected' not in one for one in errors):
        return True
    return result['status'] not in ('ok', 'no output', 'set', 'read', *(('error',) if errors else ()))


def replay(console, test, take_pictures, pictures=None, exact=False):
    """Play a saved test again and compare what every step gives."""
    steps = [{key: value for key, value in step.items() if key != 'gave'} for step in test['steps']]
    done = run(console, steps, take_pictures, pictures, go_on=True)
    different = []
    for number, (step, one) in enumerate(zip(test['steps'], done['steps']), 1):
        for key in EXACT if exact else SAME:
            before, now = step['gave'].get(key), one['result'].get(key)
            if before != now:
                different.append(dict(number=number, step=one['step'], what=key, before=before, now=now))
    return done | dict(passed=not different and not done['scriptErrors']['count'], different=different)



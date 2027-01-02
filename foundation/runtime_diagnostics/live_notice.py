"""Follow a running game or job and tell by itself what matters: made for a caller that is woken by every printed line.

Told at once: script errors whole, sides that lose or regain their scripts, the notices of the live-test.json files and
lines with the caller's own marks. Everything else stays in the log behind the cursor. A flood of lines of the same form
becomes fewer and fewer notices that say how many were held back.
"""

from __future__ import annotations

from datetime import datetime
import json
import os
import re
import threading
import time

from . import live_events, live_files, live_game, live_hang, live_stack, live_watch
from .live_log import FOLDER, GAMES, SCRIPT_ERROR, Reader, Repeats, count_errors, unexpected, wanted
import rut_job_log

# Exit codes, so a program that waits for the end knows why it ended.
NEW_ERROR, CLOSED, BROKEN = 3, 4, 5
TEST = GAMES['apex']['liveTest']
SENT_CODE = TEST['scripts']['sentCode']  # the name the game gives to code that a command runs
STARTING, FINISHED = (re.compile(TEST['scripts'][key]) for key in ('starting', 'finished'))
NOTE = 'follower.json'


def line_text(one):
    return f"{one['time'][11:]} {one['side']:<6} {one['kind']:<14} {one['text']}"


def error_lines(one):
    """The code and the call stack of a script error."""
    return [f"    {one['code']}"] * bool(one['code']) + [
        f"    {s['file']} line {s['line']}, {s['function']}".rstrip(', ') for s in one['stack']
    ]


def errors_text(errors):
    out = [f"Script errors: {errors['count']}, different ones: {len(errors['different'])}"]
    if len(errors['bySide']) > 1:
        out[0] += ' (' + ', '.join(f'{side} {count}' for side, count in errors['bySide'].items()) + ')'
    if errors['expected']:
        out[0] += f", expected: {errors['expected']}"
    for one in errors['different']:
        mark = ' (expected)' if one.get('expected') else ''
        out += [f"{one['times']} x {one['side']}{mark}: {one['message']}", *error_lines(one)]
    return '\n'.join(out)


def ending_text(ended):
    """How a game ended by itself."""
    text = []
    if crash := ended['crash']:
        text += ['It crashed:', *(f'    {line}' for line in crash['cause'] + crash['callStack']), f"    {crash['file']}"]
    return [*text, 'The last lines of the game:', *(f'    {line}' for line in ended['lastLines'])]


# ---- Who follows ----


def follow_command(game):
    return f'resource_universal.exe runtime-diagnostics read --follow --game-root "{game}"'


def followed(game):
    """Whether a follower of this game runs."""
    try:
        note = json.loads((game / FOLDER / NOTE).read_text(encoding='utf-8'))
        return live_game.started_at(note['pid']) == note['started']
    except (OSError, ValueError, KeyError):
        return False


def _note_follower(game):
    folder = game / FOLDER
    folder.mkdir(parents=True, exist_ok=True)
    live_files.write(folder / NOTE, json.dumps(dict(pid=os.getpid(), started=live_game.started_at(os.getpid()))))


# ---- Floods ----


class Pace:
    """Lets the first lines of a form through and holds back the rest of a flood. The time between 2 notices of a form
    doubles while it goes on, and is short again after a pause."""

    def __init__(self, gap, together, clock=time.monotonic):
        self.gap, self.together, self.clock, self.forms = gap, together, clock, {}

    def add(self, form, value):
        """Whether to tell it now."""
        now, known = self.clock(), self.forms.get(form)
        if known is None or not known['held'] and now >= known['next'] + known['gap']:
            self.forms[form] = dict(gap=self.gap, next=now + self.gap, left=self.together - 1, held=0, last=None)
            return True
        if known['left'] > 0 and now < known['next']:
            known['left'] -= 1
            return True
        known['left'] = 0
        known |= dict(held=known['held'] + 1, last=value)
        return False

    def due(self, every=False):
        """[(the last one of a form, how many others were held back)] whose time has come."""
        now, out = self.clock(), []
        for known in self.forms.values():
            if known['held'] and (every or now >= known['next']):
                out.append((known['last'], known['held'] - 1))
                gap = 2 * known['gap']
                known |= dict(held=0, last=None, gap=gap, next=now + gap)
        return out


def form_of(one):
    return one['side'], one['kind'], re.sub(r'-?\d+(\.\d+)?', '#', one['text'])


class Sides:
    """Which sides have no scripts because they do not compile, as the log tells it."""

    def __init__(self):
        self.broken, self.failed = {}, set()  # side: since when

    def see(self, one):
        """What changed, in words, or None."""
        side = one['side']
        if one['kind'] == SCRIPT_ERROR:
            # Code that a command ran belongs to no file. Its mistakes leave the scripts of the side as they are.
            if one['compile'] and not (one.get('stack') and all(place['file'] == SENT_CODE for place in one['stack'])):
                self.failed.add(side)
                if side not in self.broken:
                    self.broken[side] = time.monotonic()
                    return f'The {side} side has no scripts now'
        elif STARTING.search(one['text']):
            self.failed.discard(side)
        elif side not in self.failed and FINISHED.search(one['text']):
            # Told for every side, each time: who waits for the client side must see it come, and see when it does not.
            took = re.search(r'\d+(?:\.\d+)?', one['text'])
            took = f' in {float(took[0]):.1f} s' if took else ''
            if self.broken.pop(side, None) is not None:
                return f'The {side} side compiles again and has its scripts{took}'
            return f'The {side} side has compiled its scripts{took}'
        return None


# ---- The follower ----


class Follower:
    """keep: lines that come through besides the notices, or None. gather, together: see Pace. close: what closes the
    game when a side stays without scripts for repair_time seconds. looks: notice what should act and does not, see
    live_watch. learn: the file that gets how long everything lasted, instead of notices about it. say: where the notices go."""

    def __init__(self, reader, alive, keep=None, job=False, errors=False, every=False, as_json=False, until_error=False,
                 timeout=None, tags=(), gather=1.0, together=20, began=None, repair_time=None, close=None, hang_seconds=None,
                 looks=False, learn=None, say=lambda text: print(text, flush=True)):  # fmt: skip
        self.reader, self.alive, self.keep, self.job = reader, alive, keep, job
        self.errors, self.every, self.as_json, self.until_error, self.timeout = errors, every, as_json, until_error, timeout
        self.tags, self.marks, self.began, self.repair_time, self.close = list(tags), [], began, repair_time, close
        self.repeats, self.pace, self.sides, self.out = Repeats(), Pace(gather, together), Sides(), []
        self.step, self.told, self.said, self.say, self.result = None, 0, set(), say, {}
        self.looks, self.learn, self.beside = looks, learn, None
        self.hang_seconds, self.stands, self.hung, self.last = hang_seconds, None, None, []

    # Everything of 1 look goes out together, so it is 1 notice.
    def put(self, value, text):
        self.out.append(json.dumps(value | dict(told=text), ensure_ascii=False) if self.as_json else text)

    def flush(self):
        if self.out:
            self.say('\n'.join(self.out))
            self.out = []

    def notice(self, one):
        """What a notice says about a line, None when none is for it, or '' when it says this once and has."""
        for pattern, kind, side, say, once in self.reader.notices:
            if kind in (None, one['kind']) and side in (None, one['side']) and (match := pattern.search(one['text'])):
                said = say.format(match[0], *match.groups()) if say else one['text']
                if once and said in self.said:
                    return ''
                self.said.add(said)
                return said
        return None

    def error(self, one):
        times = self.repeats.add(one)
        if times is None:
            return
        late = round((time.time() - datetime.fromisoformat(one['time']).timestamp()) * 1000)
        mark = 'EXPECTED ' if 'expected' in one else ''
        text = f"{one['time'][11:]} {mark}{'COMPILE ERROR' if one['compile'] else 'SCRIPT ERROR'} {one['side']}: {one['message']}"
        value = dict(one, times=times, seenAfterMs=late, cursor=self.reader.cursor)
        if times > 1:
            value = {key: value[key] for key in ('time', 'kind', 'side', 'message', 'times', 'seenAfterMs', 'cursor')}
            text += f' ({times} x now)'
        else:
            value['before'] = live_events.before(self.reader.game, one)
            text = '\n'.join([text, *error_lines(one), *live_events.before_text(value['before']), f'    read {late} ms after it came. Cursor: {self.reader.cursor}'])
        self.put(value, text)

    def side_change(self, one):
        if changed := self.sides.see(one):
            if one['kind'] == SCRIPT_ERROR:
                changed += '. Correct the file: a game begun with start compiles it again by itself, another one needs disconnect and then map'
                if self.close:
                    changed += f'. Without a correction it is closed after {self.repair_time:g} s'
            self.put(dict(sides=changed, side=one['side'], without=sorted(self.sides.broken)), changed)

    def line(self, one):
        """A line that is not a script error."""
        problem = self.job and self.reader.problem(one)
        if self.errors and not problem:
            return
        text = one['text']
        said = None if self.job or self.every else self.notice(one)
        if said == '':
            return
        if said is not None:
            playable = live_game.PLAYABLE.search(text)
            if self.began and playable:
                said += f', {time.monotonic() - self.began:.0f} s after the start'
                if not self.reader.log.immediate:
                    said += '. The Live Console plugin is not in this game: lines come seconds late, and commands do not work'
            level = dict(level='playable' if playable else 'loading') if playable or live_game.LOADING.search(text) else {}
            self.put(dict(one, notice=said, **level), f"{one['time'][11:]} {said}")
            return
        tagged = any(tag.casefold() in text.casefold() for tag in self.tags + self.marks)
        if self.every:
            self.put(one, line_text(one))
        elif (problem or tagged or self.keep and self.keep(one)) and self.pace.add(form_of(one), one):
            self.put(one, line_text(one))

    def progress(self):
        now = self.reader.status()
        what = now['step'], now['done'], now['total'], now['failed']
        if what == self.step or not now['step'] or self.errors:
            return
        self.step = what
        share = f" ({100 * now['done'] / now['total']:.0f} %)" if now['total'] else ''
        left = now.get('remaining_seconds')
        text = f"{now['step']}: {now['done']}" + (f" of {now['total']}{share}" if now['total'] else '') + f", {now['failed']} failed"
        value = dict(progress=now['step'], done=now['done'], total=now['total'], failed=now['failed'], remainingSeconds=left)
        value['said'] = text + (f', {left:.0f} s left' if left else '')
        # 1 notice of a step at once, and further ones at growing distances.
        if self.pace.add(('progress', now['step']), value):
            self.pace.forms['progress', now['step']]['left'] = 0
            self.put(value, value['said'])

    def held_back(self, every=False):
        for one, others in self.pace.due(every):
            if 'said' in one:
                self.put(one, one['said'])
                continue
            more = f'\n    {others} more lines like it were held back; they are in the log' if others else ''
            self.put(dict(one, heldBack=others), line_text(one) + more)

    def end(self, code, why, **more):
        if self.beside:
            self.beside.stop()
            for value, text in self.beside.take():
                self.put(value, text)
        rut_job_log.answers(CLOSED)  # a game that was closed is no failed job
        self.held_back(True)
        for one in self.repeats.errors.values():
            if one['times'] > 1:
                self.put(dict(repeated=one['message'], side=one['side'], times=one['times'], stack=one['stack']),
                         f"{one['times']} x in all, {one['side']}: {one['message']}")  # fmt: skip
        cursor, self.result = self.reader.cursor, dict(more, exitCode=code)
        self.put(dict(end=why, exitCode=code, cursor=cursor, **more), f'{why}\nCursor: {cursor}')
        self.flush()
        return code

    def look(self):
        """Read and tell what is new. Returns the first error or problem that nobody expected."""
        self.marks = [] if self.job else wanted(self.reader.game)['tags']
        first, new = None, self.reader.new()
        if new and not self.job:
            self.last = [*self.last, *new][-10:]
            if self.stands:
                self.stands.enter(live_game.state_of(new, self.stands.state)[1])
        for one in new:
            if one['kind'] == SCRIPT_ERROR:
                self.error(one)
                first = first or (None if 'expected' in one else one)
            else:
                self.line(one)
                first = first or (one if self.job and self.reader.problem(one) else None)
            if not self.job:
                self.side_change(one)
        self.reader.keep()
        for problem in self.reader.problems[self.told :]:
            self.put(dict(notRead=problem), f'Not read: {problem}')
        self.told = len(self.reader.problems)
        if self.job:
            self.progress()
        elif self.stands:
            self.still(bool(new))
        if self.beside:
            for value, text in self.beside.take():
                self.put(value, f'{time.strftime("%H:%M:%S")} {text}')
        self.held_back()
        return first

    def watch_frames(self):
        """Begin to notice when the game stands still."""
        game = self.reader.game
        if running := live_game.running_in(game):
            state = 'starting' if self.began else live_game.state_of(Reader(game).new())[1]
            stacks = live_stack.read if live_game.started_by_rut(game, running) else None
            desktop = (live_game.record(game) or {}).get('desktop')
            self.stands = live_hang.Stands(game, running['pid'], state, self.hang_seconds, desktop, stacks=stacks)

    def still(self, lines):
        try:
            found = self.stands.look(lines)
        except OSError as error:  # the process can end at this moment
            self.put(dict(notRead=str(error)), f'Whether the game stands still is not watched any more: {error}')
            self.stands = None
            return
        if not found or (live_game.record(self.reader.game) or {}).get('stopping'):
            return
        text = live_hang.text(found)
        if 'stands' in found:
            self.hung = text.splitlines()[0]
            found['lastLines'] = [f"{one['time'][11:]} {one['text']}" for one in self.last]
            found['before'] = live_events.before(self.reader.game)
            text = '\n'.join([text, 'Its last lines:', *(f'    {line}' for line in found['lastLines']), *live_events.before_text(found['before'])])
        elif 'goesOn' in found:
            self.hung = None
        self.put(found, f'{time.strftime("%H:%M:%S")} {text}')

    def run(self):
        """Until the game or job has ended. Returns the exit code."""
        limit, failed = self.timeout and time.monotonic() + self.timeout, None
        if not self.job:
            _note_follower(self.reader.game)
            self.watch_frames()
            if self.looks:
                self.beside = live_watch.Beside(self.reader.game, self.learn)
        while True:
            running = self.alive()  # before reading, so the last lines are still given
            first = None
            try:
                first = self.look()
            except (OSError, ValueError) as error:  # the next look can work again
                if str(error) != failed:
                    failed = str(error)
                    self.put(dict(notRead=failed), f'Not read: {failed}')
            self.flush()
            if first and self.until_error:
                return self.end(NEW_ERROR, 'Ended at the first new ' + ('problem of the job' if self.job else 'error'))
            if not running:
                return self.over()
            if self.close and self.sides.broken and time.monotonic() - min(self.sides.broken.values()) > self.repair_time:
                sides = ' and '.join(sorted(self.sides.broken))
                self.put(dict(closing=sides), f'The {sides} side had no scripts for {self.repair_time:g} s, so the game is closed')
                self.flush()
                close, self.close = self.close, None
                close()
            if limit and time.monotonic() > limit:
                return self.end(0, f'{self.timeout:g} s are over')
            time.sleep(0.05 if self.reader.log.immediate else 0.25)

    def over(self):
        if self.job:
            status = self.reader.status()
            code = dict(failed=BROKEN, crashed=BROKEN, cancelled=CLOSED).get(status['state'], 0)
            return self.end(code, rut_job_log.describe(status), job=status)
        game = self.reader.game
        ended, errors = live_game.ending(game), count_errors(Reader(game).new())
        ended['before'] = live_events.before(game) if ended['crash'] else []
        text = ['The game has ended', *ending_text(ended), *live_events.before_text(ended['before']), 'The whole run: ' + errors_text(errors)]
        passed = not (ended['crash'] or unexpected(errors))
        return self.end(BROKEN if ended['crash'] else CLOSED, '\n'.join(text), ended=ended, scriptErrors=errors, passed=passed)


class Watch:
    """Follows a game that has just begun, for a program that does something else with it. say gets every notice at once.
    What goes wrong in here is told and never stops that program."""

    def __init__(self, begun, say, timeout):
        self.begun, self.say, self.timeout, self.follower = begun, say, timeout, None
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        try:
            if reader := self.begun.reader(self.timeout):
                self.follower = Follower(reader, self.begun.alive, began=self.begun.began, say=self.say)
                self.follower.run()
            else:
                self.say('The game wrote no log')
        except Exception as error:
            self.say(f'The game is not followed any more: {error!r}')

    @property
    def without(self):
        """The sides that have no scripts now because they do not compile."""
        return sorted(self.follower.sides.broken) if self.follower else []

    @property
    def hung(self):
        """In words, when the game stands still now."""
        return self.follower.hung if self.follower else None

    def finish(self, timeout):
        """Close the game if it still runs, put everything back and give the end result of the run."""
        if self.begun.alive():
            done = live_game.stop(self.begun.game, timeout)
            out = dict(closed=done['ended'], restoredFiles=done['restoredFiles'])
        else:
            out = dict(closed='exited', restoredFiles=self.begun.over())
        self.thread.join(timeout)
        return out | (self.follower.result if self.follower else {})

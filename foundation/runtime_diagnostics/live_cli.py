"""The commands of runtime-diagnostics that work with a running game: from games and start to run and replay."""

from __future__ import annotations

import argparse
from contextlib import nullcontext
from datetime import datetime, timedelta
import json
import os
from pathlib import Path
import re
import sys
import time

from . import live_check, live_console, live_events, live_expect, live_facts, live_fields, live_files, live_game, live_hang, live_hold, live_look, live_notice, live_scenario, live_stack, live_state, live_steps
from .live_log import (
    ALL_KINDS, SCRIPT_ERROR, SIDE_NAMES, Filter, JobReader, Reader, Repeats, count_errors, crash, missed, open_log, unexpected, wait, want,
)  # fmt: skip
from .live_notice import BROKEN, Follower, ending_text, error_lines, errors_text, follow_command, line_text
import rut_job_log


# Seconds send goes on reading when nobody says how long: several server frames, so an error right after it shows.
FOLLOW = 0.1


class NotDone(RuntimeError):
    """The answer is printed; the command still counts as failed."""

    def __init__(self, code=1):
        super().__init__(code)
        self.code = code


def show(args, value, text):
    if answered := getattr(args, 'answered', None):
        try:
            others = missed(*answered)
        except (ValueError, OSError) as error:
            value['notRead'] = [*value.get('notRead', ()), f'Script errors since the last answer: {error}']
        else:
            if others['count']:
                value['errorsSinceLastAnswer'] = others
                text += '\nNot from this command, since the last answer:\n' + errors_text(others)
    print(json.dumps(value, indent=2, ensure_ascii=False) if args.json else text, flush=True)
    return value


def go_on_text(found):
    """Whether the game goes on after a script error, as it says itself."""
    if found['goesOn']:
        return f"The game goes on after script errors: {found['convar']} is {found['value']}"
    if found['goesOn'] is None:
        return f"Not known whether the game goes on after script errors: {found['why']}"
    return (f"The game does NOT go on after a script error: {found['convar']} is {found['value']}, not {found['wantedValue']}. "
            'Start it with the start command')  # fmt: skip


def games(args):
    found = live_game.games()
    line = '{folder}: map {map}, {state}, process {pid}, started by RUT: {ours}, Live Console: {live}, held by: {held}'
    text = '\n'.join(
        line.format(**g, ours='yes' if g['startedByRut'] else 'no', live='yes' if g['liveConsole'] else 'no', held=', '.join(g['heldBy']) or 'nobody')
        for g in found
    )
    return show(args, found, text or 'No game is running')


def nobody_follows(game):
    return 'Nobody follows this game, so its script errors reach you only with your next command. Run this under the Monitor tool: ' + follow_command(game)


def start(args):
    repeats = Repeats()
    say = lambda text: print(text, file=sys.stderr, flush=True)

    def tell(error):
        if repeats.add(error) == 1:
            say('\n'.join([line_text(error | dict(text=error['message'])), *error_lines(error)]))

    game = live_game.find(args.game_root, executable=args.executable)
    checked = None if args.no_check else live_check.before_start(game, args.mod, args.without_mod)
    begun = live_game.begin(
        game, args.map, args.arguments, args.mod, args.without_mod, args.holder, args.wait_free, args.tag or (), args.expect_error or (),
        args.only_arguments, args.executable, args.apart, args.background,
    )  # fmt: skip
    if args.follow:
        raise NotDone(start_and_follow(args, begun, checked))
    if checked:
        say(live_check.text(checked))
    for line in begun.result['modsRenewed']:
        say(line)
    say(nobody_follows(begun.game))
    done = live_game.start(begun, args.timeout, say, args.go_on, tell)
    text = f"{done['map']} can be played after {done['seconds']} s, process {done['pid']}"
    if not done['playable']:
        text = '\n'.join([f"{done['map']} is not ready: {done['why']}", *ending_text(done)])
        text += '\nThe game runs on' if done['running'] else f"\nThe game is closed: {done['closed']}" if 'closed' in done else ''
    if checked:
        done['scriptCheck'] = checked
    if done.get('running', True):
        done['follow'] = None if live_notice.followed(begun.game) else follow_command(begun.game)
        text = (nobody_follows(begun.game) + '\n' if done['follow'] else '') + text
    text += '\n' + errors_text(done['scriptErrors'])
    if 'scriptErrorsGoOn' in done:
        text += '\n' + go_on_text(done['scriptErrorsGoOn'])
    if done.get('withoutScripts'):
        text += '\n' + without_text(done['withoutScripts'])
    show(args, done, text)
    if not done['playable']:
        raise NotDone


def without_text(sides):
    return f"No scripts on this side now: {', '.join(sides)}"


def owned(args):
    """The game to change, which has to be the caller's own."""
    game = live_game.find(args.game_root, args.holder)
    live_hold.check(game, args.holder, args.anyway)
    return game


def notices(args):
    """What a follower of this game tells besides the errors, changed while it runs."""
    changes = args.tag or args.without or args.clear or args.expect_error
    game = owned(args) if changes else live_game.find(args.game_root, args.holder)
    done = want(game, args.tag or (), (), args.without or (), args.clear)
    if args.expect_error:
        console_of(args)  # declares them
        done = want(game)
    done['followed'] = live_notice.followed(game)
    text = [f"Marks: {', '.join(done['tags']) or 'none'}", f"Expected errors: {', '.join(done['errors']) or 'none'}"]
    return show(args, done, '\n'.join(text + ([] if done['followed'] else [nobody_follows(game)])))


def check(args):
    """The scripts of the mods that are on, without a game; or 1 mod with the compiler of the game."""
    game = live_game.find(args.game_root)
    if args.compile:
        if other := next(live_game.processes(), None):
            raise ValueError(f"The compiler of the game needs a start of its own, and a game runs from {other['folder']} (process {other['pid']})")
        holder = args.holder or f'check-{os.getpid()}'
        before = live_hold.take(game, holder, os.getpid())
        try:
            found = live_check.compiled(game, args.compile)
        finally:
            live_hold.release(game, holder, before)
    else:
        found = live_check.check(game, args.mod, args.without_mod)
    show(args, found, live_check.text(found, args.all))
    if any(not one.get('inGame') for one in found['errors']) or not all(one['passed'] for one in found.get('sides', ())):
        raise NotDone


def hold(args):
    game = live_game.find(args.game_root)
    if args.holder:
        live_hold.take(game, args.holder, args.process, args.wait_free)
    now = live_hold.holders(game)
    return show(args, dict(folder=str(game), heldBy=now), '\n'.join(map(live_hold.told, now)) or 'Nobody holds this game folder')


def release(args):
    game = live_game.find(args.game_root)
    done = live_hold.release(game, args.holder)
    return show(args, dict(folder=str(game), released=done), 'Released' if done else f'{args.holder} did not hold this game folder')


def own_start(args):
    """The game to close: the given one, or the only one that start has started for this caller."""
    if not args.game_root:
        own = [g['folder'] for g in live_game.games() if g['startedByRut']]
        if args.holder and len(own) > 1:
            own = [game for game in own if any(live_hold.same(one, args.holder) for one in live_hold.holders(game))]
        if len(own) != 1:
            raise ValueError('Name the game with --game-root' if own else 'No game that RUT started is running')
        args.game_root = own[0]
    return owned(args)


def stop(args):
    done = live_game.stop(own_start(args), args.timeout)
    text = f"{done['folder']}: {done['ended']}, files put back: {len(done['restoredFiles'])}"
    return show(args, done, text + '\n' + (errors_text(done['scriptErrors']) if 'scriptErrors' in done else f"Not read: {done['notRead']}"))


def next_start(game, timeout, process=None):
    """Wait until this game writes a new log, so a watcher can be there before the start."""
    def name():
        try:
            return open_log(game).name
        except (ValueError, OSError):
            return None

    before, limit = name(), timeout and time.monotonic() + timeout
    while name() in (before, None) or not live_game.running_in(game):
        if limit and time.monotonic() > limit:
            raise ValueError(f'The game did not start in {timeout:g} s')
        if process and not live_game.started_at(process):
            raise ValueError(f'Process {process} has ended and has started no game')
        time.sleep(0.05)


def follow(args, reader, keep, alive, **more):
    """Tell what matters the moment it comes, until the game or job ends. Returns the exit code."""
    return Follower(
        reader, alive, keep, bool(args.job), args.errors, args.all, args.json, args.until_error, args.timeout, args.tag or (),
        args.gather, args.together, hang_seconds=args.hang_seconds, looks=bool(args.watch or args.learn), learn=args.learn, **more,
    ).run()  # fmt: skip


def start_and_follow(args, begun, checked=None):
    """Follow a game from its first line to its end. The end result has every script error of the run."""
    args.job, args.errors, args.until_error = None, False, False
    out = lambda value, text: print(json.dumps(value | dict(told=text), ensure_ascii=False) if args.json else text, flush=True)
    about = begun.result
    out(dict(started=about), f"{about['map']}: the game has started, process {about['pid']}. Script errors, levels and your marks are told here as they come. "
        'Use it with separate commands such as send and script, and close it with stop' + (f', each with --holder {args.holder}' if args.holder else ''))  # fmt: skip
    for line in about['modsRenewed']:
        out(dict(modsRenewed=line), line)
    for problem in about['notRecorded']:
        out(dict(notRecorded=problem), f'Not recorded: {problem}')
    if checked:
        out(dict(scriptCheck=checked), live_check.text(checked))
    timeout, args.timeout = args.timeout, None
    reader = begun.reader(timeout)
    if not reader:
        out(dict(end='The game wrote no log'), 'The game wrote no log')
        begun.over()
        return BROKEN

    def close():
        live_game.stop(begun.game)

    code = follow(args, reader, None, begun.alive, began=begun.began, repair_time=args.repair_time, close=None if args.go_on else close)
    if restored := begun.over():
        out(dict(restoredFiles=restored), f'Files put back: {len(restored)}')
    return code


def read(args):
    if args.next_start and (args.job or not args.game_root):
        raise ValueError('--next-start needs the folder of the game with --game-root')
    if (args.holder or args.process) and not args.next_start:
        raise ValueError('--holder and --process belong to --next-start')
    if not args.holder:
        return _read(args)
    game = live_game.find(args.game_root)
    before = live_hold.take(game, args.holder, os.getpid())
    try:
        return _read(args)
    finally:
        live_hold.release(game, args.holder, before)


def _read(args):
    args.follow = args.follow or args.until_error or args.next_start or args.all
    game = None if args.job else live_game.find(args.game_root)
    if args.next_start:
        next_start(game, args.timeout, args.process)
        args.since = 'start'
    since = args.since or ('start' if args.reader or not (args.follow or args.wait or args.wait_pattern) else 'now')
    reader = JobReader(args.job, since, args.reader) if args.job else Reader(game, since, args.reader)
    chosen = args.contains or args.pattern or args.kind or args.side or args.log
    if not args.follow:
        args.contains = [*(args.contains or ()), *(args.tag or ())]
    keep = Filter(args.contains, args.pattern, args.without, args.kind, args.side, args.log)
    alive = reader.running if args.job else lambda: live_game.running_in(game) is not None
    if args.follow:
        if code := follow(args, reader, keep if chosen else None, alive):
            raise NotDone(code)
        return
    found = None
    if args.wait or args.wait_pattern:
        match = Filter(args.wait, args.wait_pattern)
        # Kinds and sides narrow what is waited for as well.
        rows, found, why = wait(reader, lambda one: match(one) and keep(one), args.timeout or 60, alive)
    else:
        rows, why = reader.new(), None
    reader.keep()
    if why and reader.log.immediate and not args.job:
        steps = [dict(do='wait', text=t) for t in args.wait or ()] + [dict(do='wait', pattern=p) for p in args.wait_pattern or ()]
        # Several texts mean any of them, which 1 saved step does not say.
        if len(steps) == 1:
            result = dict(status='ok' if found else 'not found')
            live_steps.note(live_console.Console(game), steps[0] | dict(seconds=args.timeout or 60), result)
    errors, error_numbers = count_errors(rows), [one.get('number') for one in rows]
    rows = [one for one in rows if keep(one) or one is found or args.tag and one['kind'] == SCRIPT_ERROR]
    if args.tag:
        rows = [one | dict(values=live_expect.fields(one['text'])) for one in rows]
    result = dict(cursor=reader.cursor, immediate=reader.log.immediate, running=alive())
    if reader.restarted:
        result['restarted'] = True
    if reader.problems:
        result['notRead'] = reader.problems
    if args.job:
        result['job'] = reader.status()
    elif not result['running'] and (crashed := crash(game)):
        result['crash'] = crashed
    if args.last is not None and len(rows) > args.last:
        result['leftOut'] = len(rows) - args.last
        rows = rows[len(rows) - args.last :]
    text = [line_text(one) for one in rows]
    if why:
        result |= dict(found=found is not None, line=found)
        if not found:
            result['why'] = why
            text.append(why)
    if not args.job:
        args.answered = game, {one.get('number') for one in rows}
    if args.errors:
        if not args.job:
            args.answered[1].update(error_numbers)
        result['scriptErrors'] = errors
        text = [errors_text(errors)]
    else:
        result |= dict(scriptErrors=errors['count'], lines=rows)
    if args.job:
        text.append(rut_job_log.describe(result['job']))
    if crashed := result.get('crash'):
        text += ['The game crashed:', *(f'    {line}' for line in crashed['cause'] + crashed['callStack']), f"    {crashed['file']}"]
    text += [f'Not read: {problem}' for problem in reader.problems]
    if reader.restarted:
        text.insert(0, 'The game was started again since this cursor. These are the lines from its start')
    if result.get('leftOut'):
        text.insert(0, f"{result['leftOut']} earlier lines are left out")
    show(args, result, '\n'.join([*text, f'Cursor: {reader.cursor}']))
    if why and not found:
        raise NotDone


def console_of(args, changes=True):
    game = owned(args) if changes else live_game.find(args.game_root)
    console = live_console.Console(game, args.timeout, getattr(args, 'server_wait', 5))
    args.answered = console.game, console.given
    if getattr(args, 'expect_error', None):
        console.declare(args.expect_error)
    return console


def looking(game, args):
    """The pictures around what is sent, only when they are asked for."""
    if args.pictures is None:
        return nullcontext()
    order = dict(count=args.pictures, before=args.before, delay=args.delay, still=args.still, slow=args.slow, area=args.area,
                 output=args.output, tile_width=args.tile_width)  # fmt: skip
    return live_look.Look(game, order, args.take_pictures, args.compare)


REFUSED = 'blocked', 'not run', 'not sent'  # an unknown command may still be one of the server


def listen(game, args, done, known, look=None):
    """Add to an answer what the game printed after it, the values in it and whether they are as expected."""
    texts, patterns = [*(args.until or ()), *([args.tag] if args.tag else ())], args.until_pattern
    wanted = Filter(texts, patterns) if texts or patterns else None
    # After a script error the line of the same code may never come, so an error ends the waiting too.
    until = wanted and (lambda one: one['kind'] == SCRIPT_ERROR or wanted(one))
    own = done['commands'] if 'commands' in done else [done]
    printed = [dict(text=text) for one in own for text in one.get('output', ())]
    # An answer that holds the line already ends the waiting.
    here = wanted and (any(one.get('scriptErrors') for one in own) or any(until(one | dict(kind='')) for one in printed))
    # What the game did not carry out prints nothing, so its refusal is told at once.
    refused = all(one['status'] in REFUSED for one in own)
    seconds = FOLLOW if refused else args.listen if args.listen is not None else 60 if until and not here else FOLLOW
    if look and not (until or here):
        seconds = max(seconds, args.delay)
    # A mark with a time to listen only chooses the lines: every one of that time is wanted, not the first.
    whole = args.listen is not None and not (args.until or patterns)
    game.followed(done, known, seconds, None if here or whole or refused else until)
    if wanted:
        line = next((one['text'] for one in printed + done['followed'] if wanted(one)), None)
        done |= dict(found=line is not None, line=line)
        if line is None and refused:
            done['missing'] = 'No such line can come: nothing of it was carried out'
        elif line is None:
            error, ended = done['scriptErrors']['count'], 'ended' in done
            done['missing'] = ('The game ended before such a line' if ended else 'A script error came instead of such a line' if error
                               else f'No such line came in {seconds:g} s')  # fmt: skip
    if look:
        look.after(done, own[-1]['at'])
    rows = printed + done['followed']
    if args.tag:
        tagged = lambda text: args.tag.casefold() in text.casefold()
        rows = [one for one in rows if tagged(one['text'])]
        done['followed'] = [one for one in done['followed'] if tagged(one['text']) or one['kind'] == SCRIPT_ERROR]
        done['tagged'] = [dict(text=one['text'], values=live_expect.fields(one['text'])) for one in rows]
        done['warnings'] = [text for text in done['warnings'] if tagged(text)]
    if args.expect:
        values = live_expect.known_values(rows, done.get('value'))

        def convar(name):
            return None if 'ended' in done else game.convars([name])['convars'][0].get('value')

        done['expected'] = live_expect.check(args.expect, rows, values, convar)
    failed = unexpected(done['scriptErrors']) or 'ended' in done or 'missing' in done or 'failed' in done.get('pictures', ())
    return failed or any(not one['met'] for one in done.get('expected', ()))


def told(handler):
    """A game that ends during a command gives a full answer as well."""

    def run(args):
        try:
            return handler(args)
        except live_game.Ended as ended:
            show(args, dict(error=str(ended), ended=ended.about), '\n'.join([str(ended), *ending_text(ended.about)]))
            raise NotDone from None

    return run


def after_text(done):
    text = []
    if done['followed']:
        text += ['Printed after it:', *map(line_text, done['followed'])]
    if 'missing' in done:
        text.append(done['missing'])
    text += [f'Not read: {why}' for why in done.get('notRead', ())]
    if done['scriptErrors']['count']:
        text.append(errors_text(done['scriptErrors']))
    for one in done.get('expected', ()):
        real = json.dumps(one['real'], ensure_ascii=False)
        text.append(f"{'Met' if one['met'] else 'NOT met'}: {one['expect']}, real: {real}" + (f". {one['why']}" if 'why' in one else ''))
    if 'pictures' in done:
        text += live_look.text(done['pictures'])
    if 'ended' in done:
        text += ['The game has ended', *ending_text(done['ended'])]
    return [*text, f"{done['milliseconds']:g} ms. Cursor: {done['cursor']}"]


def answers_text(done):
    """What came back for commands, the way the console shows it."""
    text = []
    for one in done['commands']:
        text.append(f"> {one['command']}")
        text += one.get('output', [])
        if 'value' in one:
            text.append(f"{one['before']} -> {one['value']}" if 'before' in one else one['value'])
        if one['status'] != 'ok':
            text.append(f"[{one['status']}] {one['why']}")
    return [*text, *after_text(done)]


def send(args):
    lines = args.commands
    if lines == ['-']:
        lines = [line.strip() for line in sys.stdin if line.strip()]
    game = console_of(args)
    # Each command of a line with several gets its own answer, and the length the game allows counts for each.
    lines = [part for line in lines for part in live_console.parts_of(line)]
    with looking(game, args) as look:
        done, known = game.run(lines)
        failed = listen(game, args, done, known, look)
    for one in done['commands']:
        live_steps.note(game, dict(do='command', text=one['command']), one)
    show(args, done, '\n'.join(answers_text(done)))
    if failed or any(one['status'] in ('unknown', *REFUSED) for one in done['commands']):
        raise NotDone


def reload(args):
    done = live_game.reload(console_of(args), args.what, args.timeout)
    text = f"{done['reloaded']}: loaded again after {done['seconds']} s" if done['done'] else done['why']
    show(args, done, '\n'.join([text, errors_text(done['scriptErrors']), f"Cursor: {done['cursor']}"]))
    if not done['done'] or unexpected(done['scriptErrors']):
        raise NotDone


def commands(args):
    found = console_of(args, False).list(args.text, args.kind, args.flag or (), args.changed)
    text = []
    for one in found:
        value = f" = {one['value']} (default {one['default']})" if one['kind'] == 'convar' else ''
        text.append(f"{one['name']}{value} [{' '.join(one.get('flags', ()))}] {one.get('help', '')}".rstrip())
    return show(args, dict(count=len(found), commands=found), '\n'.join([*text, f'{len(found)} found']))


def convar(args):
    console = console_of(args, bool(args.set or args.restore))
    if args.restore:
        if args.set:
            raise ValueError('--restore and --set do not go together')
        done = console.restore(args.names)
        live_steps.note(console, dict(do='restore', names=args.names), dict(status='ok'))
    elif args.set:
        pairs = [text.partition('=') for text in args.set]
        if args.names or any(not equals for _, equals, _ in pairs):
            raise ValueError('Set console variables with --set NAME=VALUE')
        done = console.convars([name for name, _, _ in pairs], [value for _, _, value in pairs])
        for (name, _, value), one in zip(pairs, done['convars']):
            live_steps.note(console, dict(do='set', name=name, value=value), one)
    elif args.names:
        done = console.convars(args.names)
    else:
        changed = console.changed()
        done = console.convars(list(changed)) if changed else dict(convars=[])
        for one in done['convars']:
            one['before'] = changed[one['name']]
    text = []
    for one in done['convars']:
        before = f"{one['before']} -> " if 'before' in one else ''
        text.append(f"{one['name']} {before}{one.get('value', '')} {one.get('why', '')}".rstrip())
    show(args, done, '\n'.join(text) or 'No console variable was changed by RUT in this game')
    if any(one['status'] in ('unknown', 'command', 'not set') for one in done['convars']):
        raise NotDone


def script(args):
    if (args.code is None) == (args.file is None):
        raise ValueError('Give the code or a file with --file')
    code = args.code if args.file is None else Path(args.file).read_text(encoding='utf-8-sig')
    code = sys.stdin.read() if code == '-' else code
    game, mode = console_of(args), {'auto': None, 'value': True, 'body': 'body', 'plain': False}[args.mode]
    with looking(game, args) as look:
        done, known = game.script_and_lines(code, args.side, mode)
        failed = listen(game, args, done, known, look)
    live_steps.note(game, dict(do='script', side=args.side, code=code, value=mode), done)
    text = list(done['output'])
    if 'value' in done:
        text.append(json.dumps(done['value'], ensure_ascii=False))
    if done['status'] == 'not run':
        text.append(done['why'])
    show(args, done, '\n'.join([*text, *after_text(done)]))
    if failed or live_steps.bad(done | dict(scriptErrors=done['scriptErrors']['different'])):
        raise NotDone


def numbers(values):
    return ' '.join(f'{round(v, 3) + 0:g}' for v in values)


class Words(dict):
    """Values for a text line: vectors short, unknown names shown as such."""

    def __missing__(self, key):
        return '?'


def group_lines(name, form, values):
    # A group that could not be read has no values. Its reason is among the problems.
    for one in values if isinstance(values, list) else [] if values is None else [values]:
        words = {k: numbers(v) if isinstance(v, list) and all(isinstance(n, (int, float)) for n in v) else v for k, v in one.items()}
        # Fields a mod has added are not in the text of the group.
        rest = [k for k in words if not form or not re.search(r'\{%s\b' % re.escape(k), form)]
        text = [form.format_map(Words(words))] if form else [f'{name}:']
        rest = ', '.join(f'{k} {words[k]}' for k in rest)
        yield f'{text[0]}, {rest}' if form and rest else f'{text[0]} {rest}'.rstrip()


def state(args):
    console = console_of(args, False)
    done, forms = live_state.state(console)
    remember_state(console.game, done['groups'])
    done['scriptErrorsGoOn'] = live_game.script_errors_go_on(console.game)
    text = [line for name, values in done['groups'].items() for line in group_lines(name, forms[name], values)]
    for one in done['notRead']:
        text.append('Not read: ' + (f"{one['group']}.{one['field']} of {one['from']}: " if 'field' in one else '') + one['why'])
    done['withoutScripts'] = live_game.without_scripts(console.game)
    if done['withoutScripts']:
        text.append(without_text(done['withoutScripts']))
    done['followed'] = live_notice.followed(console.game)
    if not done['followed']:
        text.append(nobody_follows(console.game))
    if not done['scriptErrorsGoOn']['goesOn']:
        text.append(go_on_text(done['scriptErrorsGoOn']))
    return show(args, done, '\n'.join(text))


def entities(args):
    near = args.near
    if near is not None:
        if len(near) not in (1, 3):
            raise ValueError('--near takes a position of 3 numbers or the index of 1 entity')
        near = int(near[0]) if len(near) == 1 else near
    elif args.radius is not None:
        raise ValueError('--radius needs --near')
    keys = None if args.keys else args.key or ()
    found, bad = live_state.entities(
        console_of(args, False), args.class_name, args.name, args.script_name, args.index, near, args.radius, keys
    )
    left_out = 0
    if args.first is not None:
        found, left_out = found[: args.first], max(0, len(found) - args.first)
    text = []
    for e in found:
        names = ' '.join(filter(None, [e['name'], e['scriptName'] and f"script_name {e['scriptName']}", e['model']]))
        away = f", {e['distance']:g} away" if 'distance' in e else ''
        text.append(f"{e['index']} {e['className']} {names} at {numbers(e['origin'])}{away}")
        text += [f'    {key} {value}' for key, value in sorted(e.get('keys', {}).items())]
    if left_out:
        text.append(f'{left_out} more are left out')
    return show(args, dict(count=len(found), leftOut=left_out, entities=found, notRead=bad), '\n'.join([*text, f'{len(found)} entities']))


def stacks(args):
    """The call stacks of a game RUT started. Another one is left alone, because each thread stops for a moment."""
    game = owned(args)
    running = live_game.running_in(game)
    if not running:
        raise ValueError(f'No game runs from {game}')
    if not live_game.started_by_rut(game, running):
        raise ValueError(f"The game in {game} (process {running['pid']}) was not started by RUT, so its threads are not read")
    roles = {one['thread']: f'{name.capitalize()} thread' for name, one in (live_hang.beats(game, running['pid']) or {}).items()}
    found = live_stack.read(running['pid'], args.thread)
    found.sort(key=lambda one: (one['thread'] not in roles, -one['seconds']))
    return show(args, dict(pid=running['pid'], roles=roles, threads=found), live_stack.text(found, roles, args.frames))


def hang(args):
    """Let the game hang for a while, to see what the follower tells about it."""
    console = console_of(args)
    item = dict(do='stand', part=args.part, milliseconds=max(1, round(args.seconds * 1000)), works=args.works)
    if not console.ask([item])[0][0].get('known'):
        raise ValueError(f'The {args.part} frames of this game are not watched, so nothing hangs: no level runs, or the log of the plugin says why')
    how = 'works without an end' if args.works else 'waits'
    return show(args, dict(part=args.part, seconds=args.seconds, works=args.works),
                f'The {args.part} thread {how} for {args.seconds:g} s from its next frame on. Whoever follows the game is told once that is longer than the limit')  # fmt: skip


def step_text(step):
    """1 step on 1 line."""
    rest = ' '.join(str(v).strip().splitlines()[0] if str(v).strip() else '' for k, v in step.items() if k != 'do' and v is not None)
    return f"{step['do']} {rest}".strip()


def result_text(result):
    out = [f"    {line}" for line in result.get('output', ())]
    if 'value' in result:
        value = json.dumps(result['value'], ensure_ascii=False)
        out.append(f"    {json.dumps(result['before'])} -> {value}" if 'before' in result else f'    {value}')
    if 'line' in result:
        out.append(f"    {line_text(result['line'])}")
    if 'pictures' in result:
        out.append(f"    {len(result['pictures'])} in {result['folder']}")
        out += [f"    {result['contactSheet']}"] if result['contactSheet'] else []
    if result.get('why'):
        out.append(f"    [{result['status']}] {result['why']}")
    return out


def steps_text(done):
    text = []
    for number, one in enumerate(done['steps'], 1):
        text += [f"{number}. {step_text(one['step'])} ({one['result']['milliseconds']:g} ms)", *result_text(one['result'])]
    if done['notRun']:
        text.append(f"Stopped here; steps not run: {done['notRun']}. --go-on runs them all")
    return [*text, errors_text(done['scriptErrors']), f"Cursor: {done['cursor']}"]


def picture_folder(args):
    return dict(output=args.output) if args.output else {}


def run(args):
    if not args.steps:
        raise ValueError('Give at least 1 step, for example --command status')
    console = console_of(args)
    done = live_steps.run(console, args.steps, args.take_pictures, picture_folder(args), args.go_on)
    if args.save:
        live_steps.save(args.save, live_state.level(console), done['steps'])
    show(args, done, '\n'.join(steps_text(done)))
    if done['notRun'] or unexpected(done['scriptErrors']) or any(live_steps.bad(one['result']) for one in done['steps']):
        raise NotDone


def scenario(args):
    if not args.name:
        data = live_fields.load(live_game.find(args.game_root))['scenarios']
        text = []
        for name, one in sorted(data.items()):
            text += [f"{name} ({one.get('owner')}): {one['about']}", '    ' + ', '.join(step['name'] for step in one['steps'])]
            text += [f"    --with {option}={about['default']}: {about['about']}" for option, about in one.get('options', {}).items()]
        return show(args, dict(scenarios=data), '\n'.join(text) or 'No scenarios')
    given = {}
    for one in args.values or ():
        name, sign, value = one.partition('=')
        if not sign:
            raise ValueError(f'Write --with NAME=VALUE, not {one}')
        given[name] = value
    console, results = console_of(args), []
    say = (lambda text: None) if args.json else lambda text: print(text, flush=True)
    for number in range(args.times):
        if number:
            time.sleep(args.pause)
        done = live_scenario.play(console, args.name, given, args.learn, args.timeout, say)
        results.append(done)
        say(done['text'])
    passed = sum(one['result'] == live_scenario.PASSED for one in results)
    show(args, dict(runs=results, passed=passed), f"{args.name}: {passed} of {len(results)} passed")
    if any(one['result'] == live_scenario.FAILED for one in results):
        raise NotDone


def record(args):
    game = live_game.find(args.game_root)
    console = live_console.Console(game)
    steps = live_steps.noted(game, console.log.header['started'])
    if args.last is not None:
        steps = steps[max(0, len(steps) - args.last) :]
    if args.save:
        live_steps.save(args.save, live_state.level(console), steps)
    text = []
    for one in steps:
        text += [f"> {step_text(one['step'])}", *result_text(one['result'])]
    result = dict(count=len(steps), saved=args.save, steps=[dict(step=s['step'], result=s['result']) for s in steps])
    return show(args, result, '\n'.join([*text, f'{len(steps)} steps' + (f', saved to {args.save}' if args.save else '')]))


def replay(args):
    test = live_steps.load(args.test)
    console = console_of(args)
    done = live_steps.replay(console, test, args.take_pictures, picture_folder(args), args.exact)
    text = steps_text(done)
    for one in done['different']:
        text.append(f"Step {one['number']}, {one['what']}: was {json.dumps(one['before'])}, is {json.dumps(one['now'])}")
    show(args, done, '\n'.join([*text, 'Passed' if done['passed'] else 'Failed']))
    if not done['passed']:
        raise NotDone


class Step(argparse.Action):
    """Options of run in the order they are given."""

    def __call__(self, parser, namespace, value, option_string=None):
        step = dict(self.const)
        if 'name' in step:
            step['name'], equals, step['value'] = value.partition('=')
            if not equals:
                parser.error(f'{option_string} needs NAME=VALUE')
        elif self.metavar:
            step[self.metavar_key(step)] = value
        namespace.steps = [*(namespace.steps or ()), step]

    @staticmethod
    def metavar_key(step):
        return next(key for key, value in step.items() if value is None)


def moment(text):
    """A time of the computer, as the answers show it, in ms; or seconds of today's date in full (2027-01-31T12:00:00)."""
    for form in ('%H:%M:%S.%f', '%H:%M:%S', '%H:%M'):
        try:
            at = datetime.strptime(text, form)
        except ValueError:
            continue
        at = datetime.combine(datetime.now().date(), at.time())
        # A time that is still to come was yesterday.
        return (at - timedelta(days=at > datetime.now() + timedelta(minutes=1))).timestamp() * 1000
    try:
        return datetime.fromisoformat(text).timestamp() * 1000
    except ValueError:
        raise argparse.ArgumentTypeError(f'{text} is no time. Write it like 12:30:05 or 12:30:05.250') from None


def moment_text(stamp):
    return datetime.fromtimestamp(stamp / 1000).strftime('%H:%M:%S.%f')[:-3]


def events(args):
    game = live_game.find(args.game_root)
    if args.record or args.record_not or args.list:
        for names, on in ((args.record_not or (), False), (args.record or (), True)):
            with live_events.Ring(game) as ring:
                known = [one['name'] for one in ring.plan['sources']]
            for pattern in names:
                one = live_events.chosen(known, [pattern])
                if not one:
                    raise ValueError(f'No event is called {pattern}. events --list shows them')
                field, _, value = (args.only or '').partition('=')
                console_of(args).ask([dict(do='events', source=name, on=on, field=field if on else '', wanted=value) for name in one])
        with live_events.Ring(game) as ring:
            time.sleep(0.05 if args.record or args.record_not else 0)
            kinds = args.kind or [*(args.record or ()), *(args.record_not or ())]
            found = [one for one in ring.sources() if live_events.chosen([one['event']], kinds)]
        return show(args, found, live_events.sources_text(found))
    end = args.to
    begin = args.since if args.since is not None else None if args.all else (end or time.time() * 1000) - args.seconds * 1000
    unnamed = learn_names(args, game)
    found, bad = live_events.find(game, begin, end, args.kind or (), args.entity, args.mod, args.text or ())
    bad += unnamed
    counts = live_events.counted(found)
    rows = live_events.together(found)
    left = max(0, len(rows) - args.last) if args.last else 0
    rows = rows[left:]
    text = [f'{left} earlier ones are left out: --last gives more'] if left else []
    text += map(live_events.event_text, rows)
    if counts:
        text.append('Counted: ' + ', '.join(f'{name} {times}' for name, times in counts.items()))
    else:
        text.append('No such event in this time')
    text += [f'Not read: {one}' for one in bad]
    return show(args, dict(counts=counts, leftOut=left, events=rows, notRead=bad), '\n'.join(text))


def now(args):
    """What is going on. The parts do not need each other: a game that hangs still tells its last seconds."""
    game = live_game.find(args.game_root)
    running = live_game.running_in(game)
    unnamed = learn_names(args, game)
    found = live_events.now(game, args.seconds, args.lines)
    text = [next((f"{g['folder']}: map {g['map']}, {g['state']}, process {g['pid']}" for g in live_game.games() if Path(g['folder']) == game), None)
            if running else 'The game is not running any more. This is its last time']  # fmt: skip
    found['running'] = bool(running)
    found['problems'] += unnamed
    if running:
        try:
            values, forms = live_state.state(live_console.Console(game, args.timeout))
            found['state'] = values['groups']
            remember_state(game, values['groups'])
            found['problems'] += [f"{one.get('group', '')} {one['why']}".strip() for one in values['notRead']]
            for name, group in values['groups'].items():
                text += group_lines(name, forms.get(name), group)
        except (RuntimeError, ValueError, OSError) as error:
            found['problems'].append(f'The game does not answer: {error}')
    elif crashed := crash(game):
        found['crash'] = crashed
        text += ['The game crashed:', *(f'    {line}' for line in crashed['cause'])]
    return show(args, found, '\n'.join([*filter(None, text), live_events.now_text(found)]))


def learn_names(args, game):
    """The names script has for recorded numbers, asked once per start and only while the game answers."""
    try:
        with live_events.Ring(game) as ring:
            plan, started = ring.plan, ring.started
    except ValueError:
        return []  # nothing is recorded, which the question itself tells
    try:
        if not live_game.running_in(game):
            return []
        return live_facts.learn_names(live_console.Console(game, min(args.timeout, 5.0)), plan, started)
    except (RuntimeError, ValueError, OSError) as error:
        return [f'The names of recorded numbers: {error}']


def remember_state(game, groups):
    """Keep what state and now have read, for diff."""
    path = Path(game) / live_events.FOLDER / 'states.jsonl'
    live_files.append(path, json.dumps(dict(time=time.time() * 1000, groups=groups), ensure_ascii=False) + '\n')


def remembered_states(game, started):
    try:
        rows = [json.loads(line) for line in (Path(game) / live_events.FOLDER / 'states.jsonl').read_text(encoding='utf-8').splitlines()]
    except OSError:
        return []
    return [one for one in rows if one['time'] >= started]


def diff(args):
    """What is different between 2 moments: the state, and what the recorded events of the time between add up to."""
    game = live_game.find(args.game_root)
    bad = learn_names(args, game)
    with live_events.Ring(game) as ring:
        ends, started = live_facts.pairs(ring.plan), ring.recorded_since()
    begin, end = args.first, args.second or time.time() * 1000
    if begin >= end:
        raise ValueError('The second moment has to be later than the first')
    if started is not None and begin < started:
        bad.append(f'Events before {moment_text(started)} are not there any more')
    events, unread = live_events.find(game, begin, end)
    found = live_facts.difference(events, ends) | dict(begin=begin, end=end, notRead=bad + unread)
    states = remembered_states(game, started or 0)
    if args.second is None and live_game.running_in(game):
        try:
            groups = live_state.state(live_console.Console(game, args.timeout))[0]['groups']
            states.append(dict(time=end, groups=groups))
            remember_state(game, groups)
        except (RuntimeError, ValueError, OSError) as error:
            found['notRead'].append(f'The state now: {error}')
    before, after = (next((one for one in reversed(states) if one['time'] <= at + 1), None) for at in (begin, end))
    text = []
    if before and after and before is not after:
        found |= dict(state=live_facts.state_changes(before['groups'], after['groups']), stateFrom=[before['time'], after['time']])
        text.append(f"State of {moment_text(before['time'])} and {moment_text(after['time'])}:")
    else:
        found['notRead'].append('No state was read up to the first moment, so only events are compared: state or now reads one')
    return show(args, found, '\n'.join([*text, live_facts.difference_text(found, args.last)]))


def explain(args):
    """Everything there is about 1 name or entity: where it comes from, what it is in now and what happened to it."""
    game = live_game.find(args.game_root)
    bad = learn_names(args, game)
    known = live_fields.load(game)
    found = dict(name=args.name, entities=[], places=[], events=[], notRead=[*bad, *known['problems']])
    if live_game.running_in(game):
        try:
            console = live_console.Console(game, args.timeout)
            if args.name.isdigit():
                found['entities'], failed = live_state.entities(console, index=int(args.name))
            else:
                found['entities'], failed = live_state.entities(console, name=args.name)
            found['notRead'] += [f"{one.get('field', '')} {one['why']}".strip() for one in failed]
        except (RuntimeError, ValueError, OSError) as error:
            found['notRead'].append(f'Entities: {error}')
    if not args.name.isdigit():
        found['places'], failed = live_facts.search(game, args.name, known['places'])
        found['notRead'] += failed
    events, failed = live_events.find(game)
    found['events'] = live_events.together(one for one in events if live_facts.concerns(one, args.name))
    found['counts'] = live_events.counted(found['events'])
    found['notRead'] += failed
    return show(args, found, live_facts.explain_text(found, args.last))


def watch(args):
    """Have the script of the game tell when a value changes. Without an expression: what is watched."""
    console = console_of(args, bool(args.expression or args.end))
    code = live_facts.UNWATCH % ', '.join(json.dumps(one, ensure_ascii=False) for one in args.end or ())
    if args.end:
        result = console.script(code, args.side, False)
    elif args.expression:
        name = args.name or args.expression
        result = console.script(live_facts.watch_code(name, args.expression, args.side, args.every, str(time.time_ns())), args.side, False)
    if (args.end or args.expression) and result['status'] != 'ok':
        show(args, result, result['why'])
        raise NotDone
    now = live_state.value_of(console.script(live_facts.WATCHES, args.side, 'body'))
    done = dict(side=args.side, watched=now, followed=live_notice.followed(console.game))
    text = [f"Watched in {args.side} script: {', '.join(now) or 'nothing'}"]
    if now:
        text.append('A change comes to whoever follows the game, and events --kind Watch lists them. A new level ends every watch')
        text += [] if done['followed'] else [nobody_follows(console.game)]
    return show(args, done, '\n'.join(text))


def trace(args):
    """Record the calls of script functions, or end it without a name."""
    game = owned(args)
    with live_events.Ring(game) as ring:
        items, kinds = live_facts.trace_items(ring.plan, args.functions), list(live_facts.traces(ring.plan))
    if not items:
        raise ValueError('This start of the game does not record calls of script: events --list says why')
    console = console_of(args)
    begin = time.time() * 1000
    answers = console.ask(items)[0]
    refused = [item['source'] for item, one in zip(items, answers) if not one.get('known')]
    found, bad = [], [f'{name} cannot be recorded' for name in refused]
    if args.functions and args.listen:
        time.sleep(args.listen)
        found, unread = live_events.find(game, begin, None, kinds, log=False)
        bad += unread
    rows = live_events.together(found)
    left = max(0, len(rows) - args.last) if args.last else 0
    text = [f"Calls of {', '.join(args.functions)} are recorded until trace is given without a name. events --kind call shows them"
            if args.functions else 'Calls are not recorded any more']  # fmt: skip
    text += [f'{left} earlier ones are left out: --last gives more'] if left else []
    text += map(live_events.event_text, rows[left:])
    text += [f'Not read: {one}' for one in bad]
    return show(args, dict(functions=args.functions, events=rows[left:], leftOut=left, notRead=bad), '\n'.join(text))


def add_commands(commands_parser, number, at_least, take_pictures, compare):
    def command(name, handler, about, timeout=None, meaning='Give up after this long'):
        p = commands_parser.add_parser(name, help=about, description=about)
        p.add_argument('--game-root', metavar='FOLDER', help='Game folder; not needed while only 1 game runs')
        p.add_argument('--json', action='store_true', help='Print the full result as JSON')
        if timeout is not None or name == 'read':
            p.add_argument('--timeout', type=number, default=timeout, metavar='SECONDS', help=meaning)
        p.set_defaults(handler=told(handler))
        return p

    def owning(p):
        p.add_argument('--holder', metavar='NAME', help='Your name, as given when the game was started: a game that somebody else holds is refused')
        p.add_argument('--anyway', action='store_true', help='Use the game although somebody else holds it')

    def declaring(p):
        p.add_argument('--expect-error', action='append', metavar='TEXT', help='A script error with this text is caused on purpose: it is marked as expected, and the console of the game says so first')

    def marks(p, about):
        p.add_argument('--tag', action='append', metavar='TEXT', help=about + '; can be given several times')
        p.add_argument('--gather', type=number, default=1.0, metavar='SECONDS', help='With --follow: a flood of lines of the same form is told this far apart at first, then ever less often')
        p.add_argument('--together', type=at_least(1), default=20, metavar='LINES', help='With --follow: this many lines of the same form are told before the rest is held back')

    command('games', games, 'List the running games with folder, map and state')

    p = command('start', start, 'Start a game on a map and wait until it can be played', 180.0)
    p.add_argument('--map', help='Map to load; default is the map of Live test')
    p.add_argument('--arguments', default='', help='More launch arguments, for example --arguments="+mp_gamemode survival"')
    p.add_argument('--only-arguments', metavar='ARGUMENTS', help='Start options to use instead of those of Live test in the settings; {map} stands for the map')
    p.add_argument('--executable', metavar='FILE', help='Another program in the game folder')
    p.add_argument('--apart', action='store_true', help='Run beside the own game of the user: on a desktop nobody sees, with a copy of the settings')
    p.add_argument('--background', action='store_true', help='Do not bring its window to the front')
    p.add_argument('--follow', action='store_true', help='Stay until the game ends and tell script errors, levels, your marks and the end as they come. Run it under the Monitor tool')
    p.add_argument('--go-on', action='store_true', help='Keep the game open when a side has no scripts because they do not compile; the error is still told at once')
    p.add_argument('--no-check', action='store_true', help='Do not check the scripts of the mods before the start')
    p.add_argument('--repair-time', type=number, default=120.0, metavar='SECONDS', help='With --follow: close the game when a side had no scripts for this long')
    p.add_argument('--all', action='store_true', help='With --follow: tell every line')
    declaring(p)
    marks(p, 'Your own mark in debug prints: --follow tells every line with it')
    p.add_argument('--mod', action='append', default=[], metavar='ID', help='Switch this mod on for this start')
    p.add_argument('--without-mod', action='append', default=[], metavar='ID', help='Switch this mod off for this start')

    def standing(p):
        p.add_argument('--hang-seconds', type=number, metavar='SECONDS', help='With --follow: tell that the game stands still after this long without a frame. Without it: what Windows calls not responding, or the longest pause the game had before')

    standing(p)

    def acting(p):
        p.add_argument('--watch', action='store_true', help='With --follow: tell also what should act and does not, such as an NPC that stands still with an enemy, as soon as it lasts longer than in a game where it works')
        p.add_argument('--learn', metavar='FILE.json', help='With --follow: add to this file how long everything lasted that is watched, as the reference from a game where it works, instead of telling what lasts too long')

    acting(p)

    def holding(p, required, default, about):
        p.add_argument('--holder', required=required, default=default, metavar='NAME', help=about)
        p.add_argument('--wait-free', type=number, default=0.0, metavar='SECONDS', help='Wait this long while somebody else holds the game folder')

    holding(p, False, None, 'Your name for the hold of the game folder, which lasts until the game has ended; one of its own if left out')
    p = command('check', check, 'Check the scripts of the mods that are on, without a game')
    p.add_argument('--mod', action='append', default=[], metavar='ID', help='Also this mod, which is off')
    p.add_argument('--without-mod', action='append', default=[], metavar='ID', help='Not this mod')
    p.add_argument('--all', action='store_true', help='Name the errors in the scripts of the game itself too')
    p.add_argument('--compile', metavar='FOLDER', help="Compile this mod or script folder with the game's own compiler instead; starts the game hidden and closes it")
    p.add_argument('--holder', metavar='NAME', help='Your name, when you hold the game folder')
    p = command('hold', hold, 'Hold a game folder while you change files in it, or show who holds it')
    holding(p, False, None, 'Your name; without it the holders are only shown')
    p.add_argument('--process', type=at_least(1), metavar='ID', help='The hold is over when this process is gone; without it, when you release it')
    p = command('release', release, 'End your hold of a game folder')
    p.add_argument('--holder', required=True, metavar='NAME', help='The name given to hold')

    p = command('notices', notices, 'Change what a follower of the running game tells besides the errors, or show it', 30.0)
    p.add_argument('--tag', action='append', metavar='TEXT', help='Also tell every line with this text; can be given several times')
    p.add_argument('--without', action='append', metavar='TEXT', help='Take away this mark or expected error')
    p.add_argument('--clear', action='store_true', help='Take away all of them first')
    declaring(p)
    owning(p)

    owning(command('stop', stop, 'Close a game that start has started and put its settings back', 20.0, 'Time to close by itself'))

    def listening(p):
        declaring(p)
        owning(p)
        p.add_argument('--tag', metavar='TEXT', help='Your own mark in debug prints: wait for a line with it and give only those lines and script errors')
        p.add_argument('--listen', type=number, metavar='SECONDS', help='Go on listening for this long')
        p.add_argument('--until', action='append', metavar='TEXT', help='Listen until a line with this text, 60 s at most without --listen')
        p.add_argument('--until-pattern', action='append', metavar='PATTERN', help='Listen until a line that fits this pattern')
        p.add_argument('--expect', action='append', metavar='WHAT', help='A line, or a printed, returned or console variable value: '
                       'health=100, health=90..100, speed>=250, sv_cheats=1')  # fmt: skip
        p.add_argument('--pictures', type=at_least(1), metavar='COUNT', help='Also compare the picture from before with this many from after; off by default')
        p.add_argument('--before', type=at_least(live_look.LEAST), default=live_look.BEFORE, metavar='COUNT', help='Pictures from before it; more of them know the movement of the game better, fewer are faster')
        p.add_argument('--delay', type=number, default=0.5, metavar='SECONDS', help='Time until the first picture after it and between more of them; --until and --tag wait for a line instead')
        p.add_argument('--still', action='store_true', help='Hold the players while the pictures are taken')
        p.add_argument('--slow', type=number, metavar='FACTOR', help='Run the game this much slower while the pictures are taken, for example 0.1')
        p.add_argument('--area', nargs=4, type=int, metavar=('X', 'Y', 'WIDTH', 'HEIGHT'), help='Compare only this part of the picture, in pixels')
        p.add_argument('--tile-width', type=at_least(64), default=480, metavar='PIXELS', help='Width of 1 picture on the sheets')
        p.add_argument('--output', metavar='FOLDER', help='A new or empty folder for the pictures')
        p.set_defaults(take_pictures=take_pictures, compare=compare)

    p = command('read', read, 'Read, follow or wait for lines of the running game', None,
                'With --follow stop after this long; with --wait give up after this long, 60 by default')  # fmt: skip
    p.add_argument('--job', metavar='ID', help='Read the live log of a job of RUT instead: the newest with this in its name, see the command jobs')
    p.add_argument('--since', metavar='WHERE', help='start, now or a cursor from an earlier answer')
    p.add_argument('--reader', metavar='NAME', help='Go on where the last call with this name stopped')
    p.add_argument('--follow', action='store_true', help='Tell script errors, levels, your marks and the end as they come, or the steps and problems of a job. Run it under the Monitor tool')
    standing(p)
    acting(p)
    p.add_argument('--until-error', action='store_true', help='Follow, and end at the first new error with exit code 3')
    p.add_argument('--next-start', action='store_true', help='Wait for the next start of the game, then follow it from its first line')
    p.add_argument('--holder', metavar='NAME', help='With --next-start: hold the game folder under this name until the game has ended, for a game another program starts')
    p.add_argument('--process', type=at_least(1), metavar='ID', help='With --next-start: give up when this process, which is to start the game, is gone')
    p.add_argument('--wait', action='append', metavar='TEXT', help='Wait for a line with this text')
    p.add_argument('--wait-pattern', action='append', metavar='PATTERN', help='Wait for a line that fits this pattern')
    marks(p, 'Your own mark in debug prints: only lines with it and script errors, with their values')
    p.add_argument('--all', action='store_true', help='Follow, and tell every line')
    p.add_argument('--contains', action='append', metavar='TEXT', help='Only lines with this text')
    p.add_argument('--pattern', action='append', help='Only lines that fit this regular expression')
    p.add_argument('--without', action='append', metavar='PATTERN', help='Leave out lines that fit this pattern')
    p.add_argument('--kind', action='append', metavar='KIND', help='Only lines of this kind, for a job the kinds of its log: ' + ', '.join(ALL_KINDS) + ', or one a mod has added')
    p.add_argument('--side', action='append', choices=SIDE_NAMES, help='Only lines of this side')
    p.add_argument('--log', action='append', metavar='NAME', help='Only lines of this log of the SDK, for example netconsole')
    p.add_argument('--last', type=int, metavar='LINES', help='Only the last lines; the answer says how many are left out')
    p.add_argument('--errors', action='store_true', help='Only the script errors, each different one once with its count and call stack')

    p = command('send', send, 'Send console commands and get at once what the game printed because of them', 30.0)
    p.add_argument('commands', nargs='+', metavar='COMMAND', help='1 command per argument in quotes, or - to read lines')
    listening(p)
    p.add_argument('--server-wait', type=number, default=5.0, metavar='SECONDS', help='How long a server command may wait for the server')

    p = command('reload', reload, 'Load script files or weapon files again without a new start of the game', 180.0)
    declaring(p)
    owning(p)
    p.add_argument('what', choices=list(live_game.RELOAD), help='level: server and client script; ui: UI script; weapons: weapon files')

    p = command('commands', commands, 'Search the console commands and variables of the running game', 30.0)
    p.add_argument('text', nargs='*', help='Words in the name or help text')
    p.add_argument('--kind', choices=['command', 'convar'])
    p.add_argument('--flag', action='append', choices=live_console.FLAGS, metavar='FLAG', help='Only with this flag, for example cheat')
    p.add_argument('--changed', action='store_true', help='Only console variables that differ from their default')

    p = command('convar', convar, 'Read, set and restore console variables', 30.0)
    p.add_argument('names', nargs='*', metavar='NAME', help='Without a name: the ones RUT changed in this game')
    p.add_argument('--set', action='append', metavar='NAME=VALUE')
    p.add_argument('--restore', action='store_true', help='Put back the values from before the first change')
    owning(p)

    p = command('script', script, 'Run script code in the running game and get its value or error', 30.0)
    p.add_argument('code', nargs='?', help='Script code, or - to read it')
    p.add_argument('--file', metavar='FILE.nut')
    p.add_argument('--side', choices=['server', 'client', 'ui'], default='server')
    listening(p)
    p.add_argument('--mode', choices=['auto', 'value', 'body', 'plain'], default='auto',
                   help='value: 1 expression; body: code with return; plain: code without a value')  # fmt: skip

    p = command('stacks', stacks, 'Where every thread of the running game is, with the names of the functions: for a game that hangs')
    owning(p)
    p.add_argument('--thread', action='append', type=at_least(1), metavar='ID', help='Only this thread')
    p.add_argument('--frames', type=at_least(1), metavar='COUNT', help='Only the innermost ones of each thread')

    p = command('hang', hang, 'Let the running game hang for a while, to test the notice of it', 30.0)
    owning(p)
    p.add_argument('seconds', type=number, metavar='SECONDS')
    p.add_argument('--part', choices=['main', 'server'], default='main', help='Which thread')
    p.add_argument('--works', action='store_true', help='It works without an end. Without this it waits')

    p = command('now', now, 'What is going on in the running game: state, the last events, and what it was doing when it hangs or has crashed', 5.0, 'Give up on an answer of the game after this long; the recorded events come all the same')
    p.add_argument('--seconds', type=number, default=5.0, metavar='SECONDS', help='How far back')
    p.add_argument('--lines', type=at_least(1), default=12, metavar='COUNT', help='How many of the last events to show')

    p = command('events', events, 'What happened in the running game or its last start: damage, deaths, entities, weapons, script threads, signals, RPAKs, script errors and what plugins report', 30.0)
    owning(p)
    p.add_argument('--list', action='store_true', help='The kinds of events with what they tell, how often they came and what recording them costs')
    p.add_argument('--kind', action='append', metavar='EVENT', help='Only these: a name like damage.dealt, its first part, or a text with *; can be given several times')
    p.add_argument('--seconds', type=number, default=10.0, metavar='SECONDS', help='How far back')
    p.add_argument('--since', type=moment, metavar='TIME', help='From this time on, as the answers show it: 12:30:05.250')
    p.add_argument('--to', type=moment, metavar='TIME', help='Up to this time')
    p.add_argument('--all', action='store_true', help='Everything that is still there')
    p.add_argument('--entity', metavar='WHO', help='Only events with this entity: its number, or its class or name, where * stands for any text')
    p.add_argument('--mod', metavar='ID', help='Only events of script from this mod')
    p.add_argument('--text', action='append', metavar='TEXT', help='Only events with this text in a value; several have to be there together')
    p.add_argument('--last', type=at_least(0), default=40, metavar='COUNT', help='Only the last ones; 0 gives all')
    p.add_argument('--record', action='append', metavar='EVENT', help='Record this kind again')
    p.add_argument('--record-not', action='append', metavar='EVENT', help='Stop recording this kind')
    p.add_argument('--only', metavar='VALUE=TEXT', help='With --record: only when this value fits the text, for example --only "thread.function=Spawn*"')

    p = command('explain', explain, 'Everything about 1 name or entity: the script, weapon, level and RPAK files of the game and its mods that have it, its state and what happened to it', 10.0)
    p.add_argument('name', metavar='NAME', help='A script function, weapon, sound, asset or entity name, or the number of an entity')
    p.add_argument('--last', type=at_least(1), default=8, metavar='COUNT', help='How many rows of each kind to show; --json has all')

    p = command('diff', diff, 'What changed between 2 moments: state, what came and is still there, what went, and the events counted', 10.0)
    p.add_argument('first', type=moment, metavar='TIME', help='As the answers show it: 12:30:05.250')
    p.add_argument('second', type=moment, nargs='?', metavar='TIME', help='Without it: now')
    p.add_argument('--last', type=at_least(1), default=8, metavar='COUNT', help='How many rows of each kind to show; --json has all')

    p = command('watch', watch, 'Tell whoever follows the game when a value in script changes. Without an expression: what is watched', 30.0)
    owning(p)
    p.add_argument('expression', nargs='?', metavar='EXPRESSION', help='Script code with a value, for example "GetPlayerArray()[0].GetHealth()"; a limit is a comparison: "... < 50"')
    p.add_argument('--name', help='How the notices call it; the expression itself without this')
    p.add_argument('--side', choices=['server', 'client', 'ui'], default='server')
    p.add_argument('--every', type=number, default=0.5, metavar='SECONDS', help='A value that changes all the time is told this far apart, with the number of changes')
    p.add_argument('--end', action='append', metavar='NAME', help='Stop watching this')

    p = command('trace', trace, 'Record the calls of script functions with their arguments. Without a name this ends', 30.0)
    owning(p)
    p.add_argument('functions', nargs='*', metavar='FUNCTION', help='The name; * stands for any text')
    p.add_argument('--listen', type=number, default=0, metavar='SECONDS', help='Wait this long and show the calls of that time')
    p.add_argument('--last', type=at_least(0), default=40, metavar='COUNT', help='Only the last ones; 0 gives all')

    command('state', state, 'Map, mode, game state and every player with position, view, health and weapon', 30.0)

    p = command('entities', entities, 'List entities of the running level by class, name or distance', 30.0)
    p.add_argument('--class', dest='class_name', metavar='CLASS', help='Class name; * stands for any text')
    p.add_argument('--name', help='targetname; * stands for any text')
    p.add_argument('--script-name', metavar='NAME', help='script_name')
    p.add_argument('--index', type=at_least(0), help='1 entity by its index')
    p.add_argument('--near', nargs='+', type=float, metavar='N', help='X Y Z, or the index of an entity such as a player; nearest first')
    p.add_argument('--radius', type=number, metavar='UNITS', help='Only this close to --near')
    p.add_argument('--key', action='append', metavar='KEY', help='Also read this key value')
    p.add_argument('--keys', action='store_true', help='Also read every key value that maps use')
    p.add_argument('--first', type=at_least(1), metavar='COUNT', help='Only the first ones; the answer says how many are left out')

    def pictures(p):
        p.add_argument('--output', metavar='FOLDER', help='A new or empty folder for the pictures')
        p.set_defaults(take_pictures=take_pictures)

    p = command('run', run, 'Run several steps after each other: commands, script, waiting and pictures', 30.0)
    p.set_defaults(steps=None)

    def step(option, metavar, about, kind=str, **const):
        p.add_argument(option, action=Step, const=const, metavar=metavar, type=kind, help=about)

    step('--command', 'COMMAND', 'Send a console command', do='command', text=None)
    step('--script', 'CODE', 'Run server script code', do='script', side='server', code=None)
    step('--script-client', 'CODE', 'Run client script code', do='script', side='client', code=None)
    step('--script-ui', 'CODE', 'Run UI script code', do='script', side='ui', code=None)
    step('--set', 'NAME=VALUE', 'Set a console variable', do='set', name=None, value=None)
    p.add_argument('--restore', action=Step, const=dict(do='restore'), nargs=0, help='Put back the console variables')
    step('--wait', 'TEXT', 'Wait for a line with this text, from the first step on', do='wait', text=None)
    step('--wait-pattern', 'PATTERN', 'Wait for a line that fits this pattern', do='wait', pattern=None)
    step('--pause', 'SECONDS', 'Do nothing for this long', number, do='pause', seconds=None)
    step('--pictures', 'COUNT', 'Take pictures and put them on 1 contact sheet', at_least(1), do='pictures', sheet=True, count=None)
    p.add_argument('--go-on', action='store_true', help='Go on after a step that did not work and after a script error, which otherwise end the run')
    declaring(p)
    owning(p)
    p.add_argument('--save', metavar='FILE.json', help='Save the steps as a test for replay')
    pictures(p)

    p = command('record', record, 'Show or save what was sent to the running game and what came back')
    p.add_argument('--last', type=at_least(1), metavar='STEPS', help='Only the last steps')
    p.add_argument('--save', metavar='FILE.json', help='Save the steps as a test for replay')

    p = command('scenario', scenario, 'Cause something in the game and measure each step it has to do, in its order and time. Without a name: the scenarios there are', 120.0)
    owning(p)
    p.add_argument('name', nargs='?', metavar='NAME')
    p.add_argument('--with', action='append', dest='values', metavar='NAME=VALUE', help='A value of the scenario, for example class=titan_atlas')
    p.add_argument('--times', type=at_least(1), default=1, metavar='COUNT', help='Play it this often')
    p.add_argument('--pause', type=number, default=2.0, metavar='SECONDS', help='Between 2 of them')
    p.add_argument('--learn', metavar='FILE.json', help='Add the times of each run in which every step came to this file: the reference from a game where it works')

    p = command('replay', replay, 'Play a saved test again and compare what every step gives', 30.0)
    p.add_argument('test', metavar='FILE.json')
    owning(p)
    p.add_argument('--exact', action='store_true', help='Values and output have to be the same too, not only the status')
    pictures(p)

"""Plays a scenario of live-watch.json or of a mod: it causes what the scenario is about and measures each step where it happens,
in the game. The first step that does not come in time is told at once with what explains it."""

from __future__ import annotations

import string
import time

from . import live_fields, live_game, live_steps, live_watch

PASSED, FAILED, NOT_MEASURED = 'passed', 'failed', 'not measured'


def chosen(one, given):
    """The values for the $names in the steps of a scenario."""
    options = {name: option['default'] for name, option in one.get('options', {}).items()}
    if unknown := given.keys() - options.keys():
        raise ValueError(f"This scenario has no option {', '.join(sorted(unknown))}. It has: {', '.join(options) or 'none'}")
    return options | given


def act(runner, steps, options):
    """Do steps, which give what a step gave when it did not work, or None."""
    for step in steps:
        step = {key: string.Template(value).safe_substitute(options) if isinstance(value, str) else value for key, value in step.items()}
        result = runner.step(step)
        why = result.get('why') or f"it gave {result.get('value')!r}"
        if live_steps.bad(result) or 'is' in step and str(result.get('value')) != step['is']:
            return dict(step=step, why=why)
    return None


def play(console, name, given=None, learn=None, timeout=120.0, say=print):
    """Play it once. {result, scenario, entity, kind, times, ...} or ValueError when it cannot be played here."""
    data = live_fields.load(console.game)
    one = data['scenarios'].get(name)
    if not one:
        raise ValueError(f"No scenario {name}. There are: {', '.join(sorted(data['scenarios'])) or 'none'}")
    options = chosen(one, given or {})
    if missing := live_watch.missing(console.game, one):
        raise ValueError(f"{name} cannot be played in this game: no mod that is on has {', '.join(missing)}")
    known, problems = live_watch.reference(console.game)
    for problem in problems:
        say(problem)
    looks = live_watch.Looks(console, dict(watch={}, scenarios={name: one}), known)
    for _, text in looks.begin():
        raise ValueError(text)
    try:
        return _played(console, looks, name, one, options, learn, timeout, say, live_steps.Runner(console, None))
    finally:
        try:
            looks.end()
        except (RuntimeError, OSError, live_game.Ended):
            pass  # the looks end by themselves


def _played(console, looks, name, one, options, learn, timeout, say, runner):
    steps, began = one['steps'], console.script('Time()', 'server', True)['value']
    if wrong := act(runner, one.get('begin', ()), options):
        raise ValueError(f"{name} could not begin: {wrong['why']} ({wrong['step']})")
    limit, told, subject, kind, times, there = time.monotonic() + timeout, 0, None, '', [], False
    while True:
        answer = console.script(live_watch.ASK % dict(more=''), 'server', 'body')
        found = (answer.get('value') or {}).get(looks.mark + name)
        if found is None:
            raise ValueError(f"The level has ended, or the looks of it: {answer.get('why', '')}")
        rows = [row for row in found['rows'] if row[5] >= began - one['every'] and subject in (None, row[0])]
        gone = [row for row in found['done'] if row[0] == subject]
        if not rows and gone:
            times = gone[0][3]
            return _end(FAILED, looks, name, one, subject, kind, times, say, why='It is gone')
        if rows:
            subject, kind, step, waits, times, begin = rows[0]
            if not there:
                say(f"{one['who'].format_map(live_watch.Blank({}, index=subject))} is there {begin - began:.1f} s after the call")
                there = True
            while told < len(times):
                known = looks.step_limit(name, told, kind)
                say(f"    {steps[told]['name']}: {times[told]:.1f} s" + (f" (limit {known['limit']:.1f} s)" if known else ' (not measured before)'))
                if wrong := act(runner, steps[told].get('then', ()), options):
                    raise ValueError(f"{name} could not go on after {steps[told]['name']}: {wrong['why']}")
                told += 1
            if step == len(steps):
                known = [looks.step_limit(name, i, kind) for i in range(len(steps))]
                over = [steps[i]['name'] for i, row in enumerate(known) if row and times[i] > row['limit']]
                if learn and not over:
                    learned = live_watch.Reference()
                    for one_step, took in zip(steps, times):
                        learned.add(f"{name}/{one_step['name']}", kind, [1, took, took * took, took])
                    learned.save(learn, dict(game=console.game.name, map=console.script('GetMapName()', 'server', True).get('value'), on=time.strftime('%Y-%m-%d %H:%M'), log=console.log.name))
                result = FAILED if over else PASSED if all(known) or learn else NOT_MEASURED
                return _end(result, looks, name, one, subject, kind, times, say, why=f"Too late: {', '.join(over)}" if over else '')
            known = looks.step_limit(name, step, kind)
            if known and waits > known['limit']:
                return _end(FAILED, looks, name, one, subject, kind, times, say, waits=waits, why=f"\"{steps[step]['name']}\" has not come for {waits:.1f} s")
        if time.monotonic() > limit:
            why = f"After {timeout:g} s it is still before \"{steps[len(times)]['name']}\"" if subject else f'Nothing came in {timeout:g} s'
            return _end(FAILED, looks, name, one, subject, kind, times, say, why=why)
        time.sleep(0.1)


def _end(result, looks, name, one, subject, kind, times, say, waits=0.0, why=''):
    out = dict(scenario=name, result=result, entity=subject and int(subject), kind=kind, why=why, times={step['name']: took for step, took in zip(one['steps'], times)})
    lines = [f"{name}: {result}" + (f'. {why}' if why else ''), *live_watch.steps_text(one['steps'], times, lambda i: looks.step_limit(name, i, kind))]
    if result == FAILED and subject:
        out['facts'] = looks.facts(one, subject)
        out['threads'] = looks.threads(waits + sum(times) + 1) if one.get('threads') else []
        lines += live_watch.facts_text(out['facts'])
        if out['threads']:
            lines.append(f"    script threads begun since then that still wait: {', '.join(out['threads'][-8:])}")
    out['text'] = '\n'.join(lines)
    return out

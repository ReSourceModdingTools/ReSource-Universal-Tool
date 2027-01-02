"""Notices by itself what does not act, although nothing printed an error.

What is looked at is data: the "watch" and "scenarios" of live-watch.json and of the live-test.json of every mod that is on.
A watch says when something should act, what counts as acting and what explains it. A scenario says which steps follow
each other. Small threads of server script look at them, so nothing is asked per entity from outside and a paused game
stands still for them too. How long something may last is not written here: it is learned from games where it works and kept in
live-watch-reference.json, for each kind of thing with how often, the sum, the squares and the longest.
"""

from __future__ import annotations

import json
import math
from pathlib import Path
import queue
import secrets
import threading
import time

from . import live_console, live_events, live_fields, live_files, live_game

NAME, FORMAT = 'live-watch-reference.json', 'resource-live-watch-reference-v1'
OWN = Path(__file__).resolve().with_name(NAME)
LEASE = 30.0  # s without a question after which the threads in the game end by themselves: a tool that was ended cannot stop them


# ---- How long things last where they work ----


class Reference:
    """{what: {kind: [times, sum, squares, longest, endless]}}. A kind is a text of parts with | between them, the widest first: one
    that is not known takes what is known of the next wider one."""

    def __init__(self, data=None):
        self.data, self.wider = {}, {}
        for what, kinds in (data or {}).items():
            for kind, row in kinds.items():
                self.add(what, kind, row)

    @staticmethod
    def _join(into, kind, row):
        known = into.setdefault(kind, [0, 0.0, 0.0, 0.0, 0])
        known[:] = [known[0] + row[0], known[1] + row[1], known[2] + row[2], max(known[3], row[3]), max(known[4], row[4] if len(row) > 4 else 0)]

    def add(self, what, kind, row):
        self._join(self.data.setdefault(what, {}), kind, row)
        parts = kind.split('|')
        for size in range(len(parts)):
            self._join(self.wider.setdefault(what, {}), '|'.join(parts[:size]), row)

    def about(self, what, kind):
        """{limit, times, longest, kind}, or None when it is not known or has no end.

        The longest of n cases is (n + 1) / n times as long as expected for 1 more case, and 3 times the standard deviation is the
        usual bound of what belongs to the same kind."""
        row = self.data.get(what, {}).get(kind)
        while row is None and kind:
            kind = kind.rpartition('|')[0]
            row = self.wider.get(what, {}).get(kind)
        if row is None or row[4] or not row[0]:
            return None
        times, total, squares, longest, _ = row
        spread = math.sqrt(max(0.0, squares / times - (total / times) ** 2))
        return dict(limit=longest * (times + 1) / times + 3 * spread, times=times, longest=longest, kind=kind)

    def save(self, path, source):
        """Join what was learned to a file."""
        path, kept = Path(path), {}
        if path.is_file():
            kept = json.loads(path.read_text(encoding='utf-8'))
        joined = Reference(kept.get('lasts'))
        for what, kinds in self.data.items():
            for kind, row in kinds.items():
                joined.add(what, kind, row)
        rows = {what: {kind: [round(n, 3) for n in row] for kind, row in sorted(kinds.items())} for what, kinds in sorted(joined.data.items())}
        text = json.dumps(dict(format=FORMAT, learnedFrom=[*kept.get('learnedFrom', ()), source], lasts=rows), indent=1, ensure_ascii=False)
        live_files.write(path, text + '\n')


def reference(game):
    """(what RUT and the mods that are on know, problems)"""
    joined, problems = Reference(), []
    for path in [OWN, *(folder / NAME for folder in live_fields.mods_on(Path(game), NAME))]:
        if path.is_file():
            try:
                data = json.loads(path.read_text(encoding='utf-8-sig'))
                if data.get('format') != FORMAT:
                    raise ValueError(f'its format is not {FORMAT}')
                for what, kinds in data['lasts'].items():
                    for kind, row in kinds.items():
                        joined.add(what, kind, row)
            except (OSError, ValueError, KeyError, TypeError, IndexError) as error:
                problems.append(f'{path}: cannot be used: {error!r}')
    return joined, problems


# ---- The part in the game ----

# A look is a thread of its own, so a mistake in 1 of them ends nothing else.
LOOK = '''{
table root = getroottable()
if ( !( "rutLooks" in root ) )
	root.rutLooks <- { asked = Time(), looks = {} }
table all = expect table( root.rutLooks )
all.asked = Time()
table looks = expect table( all.looks )
table look = { rows = [], done = [], lasted = {}, bad = "", at = Time() }
looks[ %(name)s ] <- look
thread void function() : ( all, looks, look )
{
	table before = {}
	while ( %(name)s in looks && Time() - expect float( all.asked ) < %(lease)s )
	{
		table now = {}
		array rows = []
		look.at = Time()
		try
		{
%(body)s
		}
		catch ( problem )
		{
			look.bad = string( problem )
		}
		look.rows = rows
		before = now
		wait %(every)s
	}
}()
}'''
# Something that should act: a spell lasts while nothing of what counts as acting changes.
SPELLS = '''			foreach ( %(type)s %(as)s in %(each)s )
			{
				if ( !IsValid( %(as)s ) || !( %(when)s ) )
					continue
				string id = string( %(as)s.GetEntIndex() )
				string key = %(key)s
				string acts = %(acts)s
				float since = Time()
				if ( id in before )
				{
					table old = expect table( before[ id ] )
					if ( old.key == key && old.acts == acts )
						since = expect float( old.since )
				}
				now[ id ] <- { key = key, acts = acts, since = since }
				if ( Time() - since > 0.0 )
					rows.append( [ id, key, Time() - since, %(lasts)s ] )
			}
			foreach ( id, value in before )
			{
				table old = expect table( value )
				if ( id in now && expect table( now[ id ] ).since == old.since )
					continue
				float length = expect float( look.at ) - expect float( old.since )
				if ( length <= %(every)s * 1.5 )
					continue
				table lasted = expect table( look.lasted )
				if ( !( old.key in lasted ) )
					lasted[ old.key ] <- [ 0, 0.0, 0.0, 0.0 ]
				array sum = expect array( lasted[ old.key ] )
				sum[ 0 ] = expect int( sum[ 0 ] ) + 1
				sum[ 1 ] = expect float( sum[ 1 ] ) + length
				sum[ 2 ] = expect float( sum[ 2 ] ) + length * length
				sum[ 3 ] = max( expect float( sum[ 3 ] ), length )
			}'''
# A scenario: each subject goes through the steps in their order, and the clock of a step runs while its "when" holds.
STEPS = '''			foreach ( %(type)s %(as)s in %(each)s )
			{
				if ( !IsValid( %(as)s ) )
					continue
				string id = string( %(as)s.GetEntIndex() )
				table one
				if ( id in before )
					one = expect table( before[ id ] )
				else if ( %(starts)s )
					one = { key = %(key)s, begin = Time(), step = 0, since = -1.0, times = [] }
				else
					continue
				now[ id ] <- one
				bool goesOn = true
				while ( goesOn && expect int( one.step ) < %(count)d )
				{
					bool ready = false
					bool reached = false
					switch ( expect int( one.step ) )
					{
%(steps)s
					}
					if ( !ready && !reached )
						one.since = -1.0
					else if ( expect float( one.since ) < 0.0 )
						one.since = Time()
					goesOn = reached
					if ( reached )
					{
						array times = expect array( one.times )
						times.append( Time() - expect float( one.since ) )
						one.step = expect int( one.step ) + 1
						one.since = -1.0
					}
				}
				rows.append( [ id, one.key, one.step, expect float( one.since ) < 0.0 ? -1.0 : Time() - expect float( one.since ), one.times, one.begin ] )
			}
			array done = expect array( look.done )
			foreach ( id, value in before )
				if ( !( id in now ) )
					done.append( [ id, expect table( value ).key, expect table( value ).step, expect table( value ).times, expect table( value ).begin ] )'''
ASK = '''if ( !( "rutLooks" in getroottable() ) )
	return null
table all = expect table( getroottable().rutLooks )
all.asked = Time()
var out = {}
foreach ( name, value in expect table( all.looks ) )
{
	table look = expect table( value )
	out[ name ] <- { rows = look.rows, done = look.done, bad = look.bad%(more)s }
	look.done = []
	look.bad = ""
}
return out'''
END = '''if ( "rutLooks" in getroottable() )
	foreach ( name in [ %s ] )
		if ( name in expect table( expect table( getroottable().rutLooks ).looks ) )
			delete expect table( expect table( getroottable().rutLooks ).looks )[ name ]'''


def missing(game, one):
    """The files a watch or scenario needs that neither the game nor a mod that is on has."""
    game = Path(game)
    return [name for name in one.get('needs', ()) if not (game / 'platform' / name).is_file() and not live_fields.mods_on(game, name)]


def texts(codes):
    """Code of 1 text out of several values, with | between them."""
    return ' + "|" + '.join(f'string( {code} )' for code in codes) or '""'


def look_code(name, one):
    """The code that begins a look of the data in the game."""
    parts = {'type': 'entity', 'as': one['as'], 'each': one['each'], 'key': texts(one.get('kind', ()))}
    if 'steps' in one:
        steps = '\n'.join(
            f'\t\t\t\t\t\tcase {i}:\n\t\t\t\t\t\t\tready = ( {step.get("when", "true")} )\n\t\t\t\t\t\t\treached = ready && ( {step["until"]} )\n\t\t\t\t\t\t\tbreak'
            for i, step in enumerate(one['steps']))  # fmt: skip
        body = STEPS % (parts | dict(starts=one['starts'], count=len(one['steps']), steps=steps))
    else:
        body = SPELLS % (parts | dict(when=one['when'], acts=texts(one.get('acts', {}).values()), lasts=one.get('lasts', '0.0'), every=float(one['every'])))
    return LOOK % dict(name=json.dumps(name), lease=LEASE, every=float(one['every']), body=body)


def quoted(names):
    return ', '.join(map(json.dumps, names))


# ---- What is told ----


def value_text(value):
    return f'{value:.1f}' if isinstance(value, float) else str(value)


def facts_text(facts):
    return [f'    {name}: {value_text(value)}' for name, value in facts.items() if value not in ('', None)]


def steps_text(steps, times, reference_of):
    """The table of the steps with what each took and may take."""
    wide, out = max((len(step['name']) for step in steps), default=0), []
    for i, step in enumerate(steps):
        known = reference_of(i)
        normal = f"{known['longest']:.1f} s at most in {known['times']} good runs, limit {known['limit']:.1f} s" if known else 'not measured yet in a game where it works'
        took = f'{times[i]:6.1f} s' if i < len(times) else '       -'
        out.append(f"    {step['name']:<{wide}} {took}   ({normal})")
    return out


class Looks:
    """All looks of 1 game. Call look about once per second: it gives [(value, text)] to tell."""

    def __init__(self, console, data, known, learn=False, clock=time.monotonic):
        self.console, self.known, self.learn, self.clock, self.problems = console, known, learn, clock, []
        self.data = {**data['watch'], **data['scenarios']}
        self.mark, self.running, self.without = secrets.token_hex(4), {}, set()
        self.told, self.longer, self.learned, self.kept, self.open = {}, {}, Reference(), {}, {}
        self.found = {}

    # ---- Beginning ----

    def begin(self):
        """Put the looks into the game. Gives what there is to tell."""
        out, self.running, self.told = [], {}, {}
        self._keep()
        ready = {name: one for name, one in self.data.items() if name not in self.without and not missing(self.console.game, one)}
        codes = [(look_code(self.mark + name, one), 'server', False) for name, one in ready.items()]
        for (name, one), answer in zip(ready.items(), self.console.scripts(codes)[0] if codes else ()):
            if answer['status'] in ('ok', 'no output'):
                self.running[name] = one
            elif answer['status'] == 'error':
                self.without.add(name)
                text = f"Not watched: {name} of {one.get('owner')}: {answer['why']}"
                out.append((dict(notWatched=name, owner=one.get('owner'), why=answer['why']), text))
        return out

    def end(self):
        self._keep()
        if self.running:
            self.console.script(END % quoted(self.mark + name for name in self.running), 'server', False)

    def _keep(self):
        """What lasted in the level that is over. What had not ended yet has no end when it lasted longer than it may."""
        for name, kinds in self.kept.items():
            for kind, row in kinds.items():
                self.learned.add(name, kind, row)
        for (name, _), (kind, seconds) in self.open.items():
            about = self.learned.about(name, kind)
            if not about or about['kind'] != kind or seconds > about['limit']:
                self.learned.add(name, kind, [0, 0.0, 0.0, 0.0, 1])
        self.kept, self.open = {}, {}

    # ---- Looking ----

    def look(self):
        answer = self.console.script(ASK % dict(more=', lasted = look.lasted' if self.learn else ''), 'server', 'body')
        if answer['status'] != 'ok':
            return []
        found = self.found = {name[len(self.mark) :]: one for name, one in (answer['value'] or {}).items() if name.startswith(self.mark)}
        if not self.running or self.running.keys() - found.keys():
            return self.begin()  # another level
        out = []
        self.open = {}
        for name, one in self.running.items():
            now = found[name]
            if now['bad'] and (name, now['bad']) not in self.told:
                self.told[name, now['bad']] = True
                out.append((dict(notWatched=name, why=now['bad']), f"Watch {name} of {one.get('owner')} has a mistake: {now['bad']}"))
            if self.learn and 'steps' not in one:
                self.kept[name] = now['lasted']
            out += self.steps(name, one, now) if 'steps' in one else self.spells(name, one, now['rows'])
        return out

    def limit(self, name, kind, lasts=0.0):
        known = self.known.about(name, kind)
        if not known:
            return None
        every = self.data[name]['every']  # a look sees a change up to 1 look later
        return known | dict(limit=max(known['limit'], lasts, self.longer.get((name, kind), 0.0)) + every)

    def facts(self, one, index, more=()):
        group = {'side': 'server', 'as': one['as'], 'fields': {name: (code, one.get('owner')) for name, code in one.get('facts', {}).items()}}
        values, bad = live_fields.read(self.console, group, f'[ GetEntByIndex( {int(index)} ) ]', dict(more))
        facts = values[0] if values else {}
        return facts | {name: 'cannot be read' for name in (row['field'] for row in bad) if name != '*'}

    def threads(self, seconds):
        """The script threads that began in this time or shortly before and still wait."""
        try:
            with live_events.Ring(self.console.game) as ring:
                names = [source['name'] for source in ring.plan['sources']]
                wanted = {i for i, name in enumerate(names) if name in ('thread.started', 'thread.ended')}
                open_now = {}
                for event in ring.events(time.time() * 1000 - seconds * 1000, None, wanted):
                    if event['side'] == 'server' and isinstance(what := event['values'].get('thread.function') or event['values'].get('thread'), str):
                        open_now[what] = open_now.get(what, 0) + (1 if event['event'] == 'thread.started' else -1)
                return [name if count == 1 else f'{name} ({count})' for name, count in open_now.items() if count > 0]
        except (ValueError, OSError):
            return []

    def spells(self, name, one, rows):
        out, over, here = [], {}, set()
        for id_, kind, seconds, lasts in rows:
            here.add(id_)
            self.open[name, id_] = kind, seconds
            told = self.told.get((name, id_))
            if told and seconds >= told['seconds']:
                told['seconds'] = seconds
                continue
            limit = self.limit(name, kind, lasts)
            if limit and seconds > limit['limit'] and not self.learn:
                over.setdefault(kind, []).append((id_, seconds, limit))
        still = {id_: seconds for id_, _, seconds, _ in rows}
        for key in [key for key in self.told if key[0] == name and isinstance(self.told[key], dict)]:
            told = self.told[key]
            if still.get(key[1], -1) < told['seconds']:
                del self.told[key]
                self.longer[name, told['kind']] = max(self.longer.get((name, told['kind']), 0.0), told['seconds'])
                text = f"GOES ON or is gone: {told['who']}, {one['short']} for {told['seconds']:.0f} s"
                out.append((dict(watch=name, goesOn=key[1], kind=told['kind'], seconds=told['seconds']), text))
        for kind, several in over.items():
            several.sort(key=lambda row: -row[1])
            id_, seconds, limit = several[0]
            facts = self.facts(one, id_)
            if not facts:
                continue  # it is gone by now
            waiting = self.threads(seconds + limit['limit']) if one.get('threads') else []
            who = one['who'].format_map(Blank(facts, index=id_))
            for other, lasted, _ in several:
                self.told[name, other] = dict(kind=kind, seconds=lasted, who=who if other == id_ else f"{one['who'].format_map(Blank({}, index=other))}")
            began = time.strftime('%H:%M:%S', time.localtime(time.time() - seconds))
            lines = [f"DOES NOT ACT: {who}: {one['say']} for {seconds:.0f} s, since {began}. Where it works: {limit['longest']:.1f} s at most in {limit['times']} cases"
                     + (f' of {limit["kind"]}' if limit['kind'] else ''), *facts_text(facts)]  # fmt: skip
            if waiting:
                lines.append(f"    script threads begun since then or shortly before that still wait: {', '.join(waiting[-8:])}")
            if len(several) > 1:
                lines.append(f"    the same for {len(several) - 1} more: " + ', '.join(row[0] for row in several[1:]))
            value = dict(watch=name, kind=kind, entities=[int(row[0]) for row in several], seconds=seconds, limit=limit, facts=facts, threads=waiting)
            out.append((value, '\n'.join(lines)))
        return out

    def steps(self, name, one, now):
        out, steps = [], one['steps']
        for id_, kind, step, waits, times, begin in now['rows']:
            key = name, id_, begin
            state = self.told.setdefault(key, [set(), False])
            if not isinstance(state, list) or state[1]:
                continue
            if step == len(steps):
                state[1] = True
                out.append(self.result(name, one, id_, kind, times, 'late' if state[0] else 'passed'))
                continue
            limit = self.step_limit(name, step, kind)
            if limit and waits > limit['limit'] and step not in state[0] and not self.learn:
                state[0].add(step)
                facts = self.facts(one, id_)
                if facts:
                    waiting = self.threads(waits + sum(times) + limit['limit'])
                    out.append(self.result(name, one, id_, kind, times, 'failed', waits, facts, waiting))
        for id_, kind, step, times, begin in now['done']:
            state = self.told.pop((name, id_, begin), None)
            if self.learn:
                for i, took in enumerate(times):
                    self.learned.add(f'{name}/{steps[i]["name"]}', kind, [1, took, took * took, took])
            elif state and state[0] and not state[1]:
                out.append((dict(scenario=name, entity=int(id_), result='gone', step=step), f"{one['who'].format_map(Blank({}, index=id_))} is gone; {name} did not come further than: {steps[step]['name']}"))
        return out

    def step_limit(self, name, step, kind):
        known = self.known.about(f"{name}/{self.data[name]['steps'][step]['name']}", kind)
        return known and known | dict(limit=known['limit'] + self.data[name]['every'])

    def result(self, name, one, id_, kind, times, result, waits=0.0, facts=None, waiting=()):
        steps, step = one['steps'], len(times)
        who = one['who'].format_map(Blank(facts or {}, index=id_))
        if result == 'failed':
            head = f"STEP FAILED: {name}, {who}: \"{steps[step]['name']}\" has not come for {waits:.1f} s"
            limit = self.step_limit(name, step, kind)
            head += f", where it works it takes {limit['longest']:.1f} s at most" if limit else ''
        else:
            head = f"{name}, {who}: every step came" + (', but too late' if result == 'late' else '')
        lines = [head, *steps_text(steps, times, lambda i: self.step_limit(name, i, kind)), *facts_text(facts or {})]
        if waiting:
            lines.append(f"    script threads begun since then that still wait: {', '.join(list(waiting)[-8:])}")
        value = dict(scenario=name, entity=int(id_), kind=kind, result=result, times={steps[i]['name']: took for i, took in enumerate(times)})
        if result == 'failed':
            value |= dict(step=steps[step]['name'], waits=waits, facts=facts, threads=list(waiting))
        return value, '\n'.join(lines)


class Blank(dict):
    def __missing__(self, key):
        return '' if key != 'index' else '?'


# ---- Beside a follower ----


class Beside:
    """Looks in a thread of its own, so a game that answers late holds up no other notice. take gives what came."""

    def __init__(self, game, learn=None, every=1.0, console=live_console.Console):
        self.game, self.learn, self.every, self.console = game, learn, every, console
        self.found, self.stopping, self.source = queue.Queue(), threading.Event(), {}
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def take(self):
        out = []
        while not self.found.empty():
            out.append(self.found.get())
        return out

    def tell(self, text):
        self.found.put((dict(notWatched=text), text))

    def _run(self):
        try:
            data = live_fields.load(self.game)
            known, problems = reference(self.game)
            for problem in problems:
                self.tell(problem)
            console = self._console()
            looks = console and Looks(console, data, known, bool(self.learn))
            last = None
            while looks and not self.stopping.wait(self.every):
                try:
                    if looks.running or console.sides().get('server'):
                        for one in looks.look():
                            self.found.put(one)
                        if self.learn and looks.running and not self.source:
                            self.source = dict(game=self.game.name, map=console.script('GetMapName()', 'server', True).get('value'), on=time.strftime('%Y-%m-%d %H:%M'), log=console.log.name)
                except live_game.Ended:
                    break
                except (RuntimeError, OSError, ValueError, KeyError, TypeError) as error:  # busy or loading: the next look can work
                    if str(error) != last:
                        last = str(error)
                        if not isinstance(error, (RuntimeError, OSError)):
                            self.tell(f'A look at what acts failed: {error!r}')
            if looks and self.learn:
                looks._keep()
                looks.learned.save(self.learn, self.source)
                self.found.put((dict(learned=str(self.learn)), f'What lasted how long was added to {self.learn}'))
        except Exception as error:  # what goes wrong here is told and ends nothing else
            self.tell(f'What does not act is not noticed any more: {error!r}')

    def _console(self):
        """The plugin is there a moment after the game."""
        while not self.stopping.wait(self.every):
            try:
                return self.console(self.game, timeout=10.0, server_wait=1.0)
            except live_game.Ended:
                return None
            except (ValueError, OSError):
                if not live_game.running_in(self.game):
                    return None

    def stop(self):
        self.stopping.set()
        self.thread.join(15)

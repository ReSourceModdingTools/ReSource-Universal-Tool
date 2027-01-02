"""Questions about a running game that join what is recorded with what is in it: explain, diff, watch, trace, and the
names script has for numbers. What can be explained is data: the "places" of live-test.json, to which a mod adds its own.
"""

from __future__ import annotations

import json
from pathlib import Path
import re

from . import live_events, live_fields, live_files
from .live_log import FOLDER

NAMES = 'names.json'


# ---- Names of numbers ----


def _names_file(game):
    return Path(game) / FOLDER / NAMES


def learn_names(console, plan, started):
    """Ask script once per start for the enums the recorded values are members of. Gives what could not be read."""
    wanted = sorted({field['namesFrom'] for one in plan['sources'] for field in one.get('fields', ()) if 'namesFrom' in field})
    path = _names_file(console.game)
    known = names(console.game, started)
    missing = [one for one in wanted if one not in known]
    if not missing:
        return []
    bad = []
    code = 'table out = {}\nforeach ( key, value in expect table( getconsttable()[ %s ] ) )\nout[ string( value ) ] <- key\nreturn out'
    for enum, one in zip(missing, console.scripts([(code % json.dumps(enum), 'server', 'body') for enum in missing])[0]):
        if one['status'] == 'ok':
            known[enum] = one['value']
        else:
            bad.append(f'The names of {enum}: {one["why"]}')
    live_files.write(path, json.dumps(dict(started=started, names=known)))
    return bad


def names(game, started):
    """{enum: {number: name}} as script of this start gave them."""
    try:
        data = json.loads(_names_file(game).read_text(encoding='utf-8'))
        return data['names'] if data['started'] == started else {}
    except (OSError, ValueError, KeyError, TypeError):
        return {}


# ---- Trace ----


def traces(plan):
    """{event: the value that holds the name of the function} of the sources that record calls of script."""
    return {one['name']: one['trace'] for one in plan['sources'] if 'trace' in one and 'problem' not in one}


def trace_items(plan, patterns):
    """What to ask the plugin. Without a pattern the recording of calls ends."""
    wanted = '|'.join(patterns)
    return [dict(do='events', source=name, on=bool(patterns), field=field if patterns else '', wanted=wanted) for name, field in traces(plan).items()]


# ---- Watch ----

# It runs in the script of the game, so it sees every frame and costs no request. A value that changes all the time is
# told once per `every` seconds with the number of changes. Starting one with the same name ends the one before.
WATCH = '''{
table root = getroottable()
if ( !( "rutWatches" in root ) )
	root.rutWatches <- {}
table watches = expect table( root.rutWatches )
watches[ %(name)s ] <- %(mark)s
thread void function() : ( watches )
{
	var before = null
	int changes = 0
	float told = -1000.0
	while ( %(name)s in watches && watches[ %(name)s ] == %(mark)s )
	{
		string now = string( %(code)s )
		if ( before == null )
		{
			print( "[Watch] begins name=" + %(name_text)s + " side=%(side)s value=\\"" + now + "\\"\\n" )
			before = now
		}
		else if ( before != now )
			changes++
		if ( before != now && Time() - told >= %(every)s )
		{
			print( "[Watch] changed name=" + %(name_text)s + " side=%(side)s before=\\"" + expect string( before ) + "\\" value=\\"" + now + "\\" changes=" + changes + " gameTime=" + Time() + "\\n" )
			before = now
			told = Time()
			changes = 0
		}
		WaitFrame()
	}
}()
}'''
WATCHES = '''var out = []
if ( "rutWatches" in getroottable() )
	foreach ( key, value in expect table( getroottable().rutWatches ) )
		out.append( key )
return out'''
UNWATCH = '''if ( "rutWatches" in getroottable() )
	foreach ( key in [ %s ] )
		if ( key in expect table( getroottable().rutWatches ) )
			delete getroottable().rutWatches[ key ]'''


def watch_code(name, code, side, every, mark):
    text = json.dumps(name, ensure_ascii=False)
    # The name as a value of a plugin line: in quotes, which are a part of the text that script prints.
    return WATCH % dict(name=text, name_text=json.dumps(text, ensure_ascii=False), code=code.strip().rstrip(';'), side=side, every=f'{float(every)}', mark=json.dumps(mark))


# ---- Diff ----


def pairs(plan):
    """{event that ends something: (event that began it, the value both share)}"""
    return {one['name']: (one['ends']['event'], one['ends']['by']) for one in plan['sources'] if 'ends' in one}


def difference(events, ends):
    """What the events of a time changed: what came and is still there, what went, and how often everything happened."""
    came, went = {}, {}
    begins = {begin: by for begin, by in ends.values()}
    for one in events:
        name = one['event']
        if name in begins:
            came.setdefault((name, one.get('side'), str(one['values'].get(begins[name]))), []).append(one)
        elif name in ends:
            begin, by = ends[name]
            key = begin, one.get('side'), str(one['values'].get(by))
            if came.get(key):
                came[key].pop()
            else:
                went.setdefault(name, []).append(one)
    still = {}
    for (name, _, _), rows in came.items():
        still.setdefault(name, []).extend(rows)
    return dict(counts=live_events.counted(events), came={name: rows for name, rows in still.items() if rows}, went=went)


def _flat(value, head=''):
    if isinstance(value, dict):
        return {name: one for key, part in value.items() for name, one in _flat(part, f'{head}.{key}' if head else str(key)).items()}
    if isinstance(value, list) and value and all(isinstance(one, dict) for one in value):
        return {name: one for i, part in enumerate(value) for name, one in _flat(part, f"{head}[{part.get('index', i)}]").items()}
    return {head: value}


def state_changes(before, after):
    before, after = _flat(before), _flat(after)
    return [dict(name=name, before=before.get(name), after=after.get(name)) for name in dict.fromkeys([*before, *after]) if before.get(name) != after.get(name)]


def difference_text(found, last):
    lines = [f"{one['name']}: {one['before']} -> {one['after']}" for one in found.get('state', ())]
    for what, groups in (('and still there at the end', found['came']), ('of something that was there before', found['went'])):
        for name, rows in groups.items():
            lines.append(f'{name}, {what}: {len(rows)}')
            lines += [f'    {live_events.event_text(one)}' for one in rows[-last:]]
            if len(rows) > last:
                lines.append(f'    {len(rows) - last} earlier ones are left out')
    counts = ', '.join(f'{name} {times}' for name, times in found['counts'].items())
    return '\n'.join([*lines, f"Events in this time: {counts or 'none'}", *(f'Not read: {one}' for one in found['notRead'])])


# ---- Explain ----


def roots(game):
    """(whose it is, folder): the mods that are on, then the game itself, which a mod replaces file by file."""
    yield from ((folder.name, folder) for folder in live_fields.mods_on(Path(game), ''))
    yield 'the game', Path(game) / 'platform'


def _files(root, pattern):
    if '*' in pattern:
        return sorted(path for path in root.glob(pattern) if path.is_file())
    path = root / pattern
    return [path] if path.is_file() else []


def search(game, name, places):
    """Where the game and its mods have something of this name: [{what, owner, file, line, text}], and what was not read."""
    found, bad, texts, first = [], [], {}, {}
    folders = list(roots(game))
    for what, place in places.items():
        try:
            line = re.compile(place['line'].replace('{name}', re.escape(name)), re.I) if 'line' in place else None
            wanted = place['files'].replace('{name}', name)
        except (KeyError, re.error, AttributeError) as error:
            bad.append(f'The place {what} of {place.get("owner")} cannot be used: {error!r}')
            continue
        if line is None and not re.fullmatch(r'[\w./\\ -]+', name):
            continue  # no name of a file
        for owner, root in folders:
            for path in _files(root, wanted):
                file = path.relative_to(root).as_posix()
                row = dict(what=what, owner=owner, file=file)
                if line is None:
                    used = first.setdefault(file.casefold(), owner)
                    found.append(row | (dict(replacedBy=used) if used != owner else {}))
                    continue
                if path not in texts:
                    try:
                        texts[path] = path.read_text(encoding='utf-8-sig', errors='replace')
                    except OSError as error:
                        texts[path] = ''
                        bad.append(f'{path}: {error.strerror}')
                text = texts[path]
                for hit in line.finditer(text):
                    begin = text.rfind('\n', 0, hit.end()) + 1
                    end = text.find('\n', hit.end())
                    found.append(row | dict(line=text.count('\n', 0, begin) + 1, text=text[begin : end if end >= 0 else None].strip()))
    return found, bad


def concerns(event, name):
    """Whether a value of this event is the name, or for a number the entity with it."""
    if name.isdigit():
        return live_events.fits_entity(event['values'], name)
    low = name.casefold()
    return any(str(value).casefold() == low or low in Path(str(value)).name.casefold() for value in event['values'].values() if isinstance(value, str))


def explain_text(found, last):
    lines = []
    for one in found['entities']:
        lines.append(f"Entity {one.get('index')}: " + ', '.join(f'{key} {value}' for key, value in one.items() if key != 'index' and value not in ('', None)))
    groups = {}
    for one in found['places']:
        groups.setdefault(one['what'], []).append(one)
    for what, rows in groups.items():
        lines.append(f'{what}: {len(rows)}')
        for one in rows[:last]:
            at = f":{one['line']}" if 'line' in one else ''
            over = f" (not used: {one['replacedBy']} has the same file)" if one.get('replacedBy') else ''
            text = f"  {one['text'][:160]}" if one.get('text') else ''
            lines.append(f"    {one['owner']}: {one['file']}{at}{over}{text}")
        if len(rows) > last:
            lines.append(f'    {len(rows) - last} more')
    lines.append('Recorded: ' + (', '.join(f'{name} {times}' for name, times in found['counts'].items()) or 'nothing with this name'))
    lines += [f'    {live_events.event_text(one)}' for one in found['events'][-last:]]
    return '\n'.join([*lines, *(f'Not read: {one}' for one in found['notRead'])])

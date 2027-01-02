"""Sends traces to a running game and reads back what they hit."""

from __future__ import annotations

from typing import NamedTuple

# 1 trace: start, end, radius, half length of the straight part, mask. World lines go to the client, whose
# TraceLineNoEnts sees only the map; the rest to the server, where entities that the map does not hold are passed over.
WORLD = """
array<string> list = split( "{data}", "," )
string out = ""
for ( int i = 0; i < list.len(); i += 9 )
{{
	vector a = < list[i].tofloat(), list[i + 1].tofloat(), list[i + 2].tofloat() >
	vector b = < list[i + 3].tofloat(), list[i + 4].tofloat(), list[i + 5].tofloat() >
	TraceResults r = TraceLineNoEnts( a, b, list[i + 8].tointeger() )
	out += format( "%.9f %.4f %.4f %.4f %u %d ", r.fraction, r.surfaceNormal.x, r.surfaceNormal.y, r.surfaceNormal.z, r.contents, r.startSolid ? 1 : 0 ) + ( r.surfaceName == "" ? "-" : r.surfaceName ) + " -;"
}}
return out
"""
OTHERS = """
array<string> list = split( "{data}", "," )
string out = ""
array<entity> passed
bool keep = {entities}
for ( int i = 0; i < list.len(); i += 9 )
{{
	vector a = < list[i].tofloat(), list[i + 1].tofloat(), list[i + 2].tofloat() >
	vector b = < list[i + 3].tofloat(), list[i + 4].tofloat(), list[i + 5].tofloat() >
	float radius = list[i + 6].tofloat()
	float tall = radius + list[i + 7].tofloat()
	int mask = list[i + 8].tointeger()
	TraceResults r
	while ( true )
	{{
		if ( radius > 0.0 )
			r = TraceHull( a, b, < -radius, -radius, -tall >, < radius, radius, tall >, passed, mask, TRACE_COLLISION_GROUP_NONE )
		else
			r = {line}( a, b, passed, mask, TRACE_COLLISION_GROUP_NONE )
		if ( !IsValid( r.hitEnt ) || r.hitEnt.IsWorld() || passed.contains( r.hitEnt ) )
			break
		if ( keep && string( r.hitEnt.GetModelName() ).find( "*" ) == 0 )
			break
		passed.append( r.hitEnt )
	}}
	string what = IsValid( r.hitEnt ) && !r.hitEnt.IsWorld() ? string( r.hitEnt.GetModelName() ) : "-"
	out += format( "%.9f %.4f %.4f %.4f %u %d ", r.fraction, r.surfaceNormal.x, r.surfaceNormal.y, r.surfaceNormal.z, r.contents, r.startSolid ? 1 : 0 ) + ( r.surfaceName == "" ? "-" : r.surfaceName ) + " " + ( what == "" ? "-" : what ) + ";"
}}
return out
"""


class Answer(NamedTuple):
    fraction: float
    normal: tuple
    contents: int
    starts_solid: bool
    surface: str
    entity: str


def code(rows):
    """(side, script) for rows of the same way of tracing."""
    first = rows[0]
    data = ','.join(
        ','.join([*(f'{v:.6g}' if abs(v) < 1e5 else f'{v:.1f}' for v in (*r.start, *r.end, r.radius, r.half)), str(signed(r.mask))])
        for r in rows
    )
    if first.way == 'line' and not first.entities:
        return 'client', WORLD.format(data=data)
    line = 'TraceLineHighDetail' if first.way == 'detail' else 'TraceLine'
    return 'server', OTHERS.format(data=data, line=line, entities='true' if first.entities else 'false')


def signed(mask):
    return mask - (1 << 32) if mask >> 31 else mask


def read(text):
    out = []
    for part in text.split(';')[:-1]:
        f, x, y, z, contents, solid, rest = part.split(' ', 6)
        surface, entity = rest.rsplit(' ', 1)
        out.append(Answer(float(f), (float(x), float(y), float(z)), int(contents) & 0xFFFFFFFF, solid == '1', surface, entity))
    return out


def trace_all(console, rows, *, per_request, narrate=lambda text: None):
    """Answers in the order of rows. Rows that are traced in the same way share requests."""
    answers = [None] * len(rows)
    groups = {}
    for i, row in enumerate(rows):
        groups.setdefault((row.way, row.entities), []).append(i)
    done = told = 0
    for group in groups.values():
        at, count = 0, per_request
        while at < len(group):
            part = group[at : at + count]
            side, script = code([rows[i] for i in part])
            result = console.script(script, side, 'body')
            got = read(result.get('value') or '') if result['status'] == 'ok' else []
            if len(got) != len(part):
                # An answer that was cut off: ask for less at once.
                if result['status'] != 'ok' or count == 1:
                    raise RuntimeError(f'The game did not answer the traces: {result.get("why") or result}')
                count = max(1, min(len(got), count // 2))
                narrate(f'Answers are cut off, {count} traces per request from now on')
                continue
            for i, answer in zip(part, got):
                answers[i] = answer
            at += len(part)
            done += len(part)
            if done * 20 // len(rows) != told:
                told = done * 20 // len(rows)
                narrate(f'{done} of {len(rows)} traces, {100 * done // len(rows)} %')
    return answers

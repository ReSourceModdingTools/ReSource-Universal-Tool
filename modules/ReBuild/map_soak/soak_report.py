"""Turns the collected log lines into the soak report."""

import datetime
import math
import re

# Script answers per item, and what each one means for the report.
STATES = {
    'missing': 'missing',
    'not_precached': 'missing',
    'replaced': 'missing',
    'not_started': 'silent',
    'ok': 'ok',
}


def percentile(ordered, share):
    return ordered[max(math.ceil(share * len(ordered)) - 1, 0)]


def frame_stats(frames):
    if not frames:
        return None
    ordered, total = sorted(frames), sum(frames)
    return {
        'frames': len(frames),
        'average_ms': round(total / len(frames), 3),
        'average_fps': round(1000 * len(frames) / total, 1) if total else None,
        **{f'p{int(s * 100)}_ms': round(percentile(ordered, s), 3) for s in (0.5, 0.95, 0.99)},
        'max_ms': round(ordered[-1], 3),
    }


def _time(stamp):
    try:
        return datetime.datetime.fromisoformat(stamp)
    except ValueError:
        return None


def _drift(batches):
    """How far the summed frame times are from the log clock: the engine may clamp long frames."""
    times = [_time(stamp) for stamp, _ in batches]
    if len(batches) < 2 or not times[0] or not times[-1]:
        return None
    wall = (times[-1] - times[0]).total_seconds()
    summed = sum(sum(frames) for _, frames in batches[1:]) / 1000
    return round((wall - summed) / wall, 4) if wall > 0 else None


def analyse(run, items, stops, map_data, profile):
    """The report body. items carry kind, name, stop and the places that reference them."""
    token = profile['mod']['log_token'] + '|'
    rules = [(rule['kind'], re.compile(rule['pattern'])) for rule in profile['log_rules']]
    states, positions, late, batches, frames, issues = {}, {}, [], [], {}, {}
    begun = done = False
    stop = None
    referenced = {k.lower() for group in ('models', 'script_models', 'effects', 'sounds') for k in map_data[group]}
    for number, (stamp, text) in enumerate(run['lines']):
        if token in text:
            verb, *rest = text.split(token, 1)[1].strip().split('|')
            if verb == 'BEGIN':
                begun = True
            elif verb == 'DONE':
                done = True
            elif verb == 'STOP':
                stop = int(rest[0])
                positions[stop] = [float(v) for v in rest[1].split()]
            elif verb == 'LATE':
                late.append(int(rest[0]))
            elif verb == 'ITEM':
                states[int(rest[0])] = rest[1]
            elif verb == 'FRAMES':
                values = [float(v) for v in rest[1].split()]
                # Step -1 is the wait before the flight.
                if int(rest[0]) >= 0:
                    batches.append((stamp, values))
                    frames.setdefault(int(rest[0]), []).extend(values)
            continue
        for kind, pattern in rules:
            match = pattern.search(text)
            if not match:
                continue
            name = match.groupdict().get('name')
            key = (kind, name or text)
            row = issues.setdefault(
                key,
                {
                    'kind': kind,
                    'name': name,
                    'line': text,
                    'count': 0,
                    'first_time': stamp,
                    'stop': stop,
                    'phase': 'flight' if begun else 'load' if _after(run, number) else 'before level',
                    'map_reference': bool(name) and name.replace('\\', '/').lower() in referenced,
                },
            )
            row['count'] += 1
            break
    rows = []
    for number, item in enumerate(items):
        raw = states.get(number)
        rows.append({**item, 'answer': raw, 'state': STATES.get(raw, 'not_tested')})
    missing_models = {i['name'].replace('\\', '/').lower() for i in issues.values() if i['kind'] == 'missing_model'}
    placed = [
        {'name': name, 'instances': len(places), 'state': 'missing' if name in missing_models else 'no error logged'}
        for name, places in sorted(map_data['models'].items())
    ]
    every = [f for values in frames.values() for f in values]
    slow = sorted(
        ({'stop': s, 'position': positions.get(s), **frame_stats(v)} for s, v in frames.items() if v),
        key=lambda row: -row['p99_ms'],
    )
    drift = _drift(batches)
    return {
        'complete': done,
        'stops_planned': len(stops),
        'stops_visited': len(positions),
        'last_stop': max(positions, default=None),
        'last_position': positions.get(max(positions, default=None)),
        'late_stops': late,
        'items': rows,
        'placed_models': placed,
        'issues': sorted(issues.values(), key=lambda i: (not i['map_reference'], i['kind'], str(i['name']))),
        'frames': frame_stats(every),
        'frame_clock_drift': drift,
        'frame_clock_reliable': None if drift is None else abs(drift) <= profile['report']['clock_drift_ratio'],
        'slow_stops': slow[: profile['report']['slow_stops']],
    }


def _after(run, number):
    return run['level_line'] is not None and number >= run['level_line']


def merge_audio(report, probe):
    """Adds what decoding the sound banks says: an event can play and still hold only silence."""
    for row in report['items']:
        if row['kind'] != 'sound':
            continue
        found = probe.get(row['name'])
        row['bank'] = found
        if found == 'missing':
            row['state'] = 'missing'
        elif found == 'silent' and row['state'] in ('ok', 'not_tested'):
            row['state'] = 'silent'


def summary(report):
    counts = {}
    for row in report['items']:
        counts.setdefault(row['kind'], {}).setdefault(row['state'], 0)
        counts[row['kind']][row['state']] += 1
    return {
        'items': counts,
        'placed_models': len(report['placed_models']),
        'placed_models_missing': sum(m['state'] == 'missing' for m in report['placed_models']),
        'errors_from_map': sum(i['map_reference'] for i in report['issues']),
        'errors_other': sum(not i['map_reference'] for i in report['issues']),
    }


def passed(report):
    return (
        report['complete']
        and not report.get('crash')
        and not any(r['state'] in ('missing', 'silent', 'not_tested') for r in report['items'])
        and not any(m['state'] == 'missing' for m in report['placed_models'])
        and not any(i['map_reference'] or i['kind'] == 'script_error' for i in report['issues'])
    )


def text(report):
    """The readable form of the report."""
    out = [f'Map soak test: {report["map"]}', 'Result: ' + ('passed' if report['passed'] else 'problems found')]
    game = report['game_run']
    out.append(f'Run: {game["ended"]}, {game["seconds"]} s' + (f', {game["reason"]}' if game['reason'] else ''))
    out.append(f'Stops: {report["stops_visited"]} of {report["stops_planned"]}')
    crash = report.get('crash')
    if crash:
        out += ['', 'Crash: ' + crash['when']] + ['  ' + p for p in crash['files']]
        if crash.get('explanation'):
            out.append('  Explanation: ' + str(crash['explanation']))
    stats = report['frames']
    if stats:
        out += [
            '',
            'Frame times: average {average_ms} ms, p50 {p50_ms} ms, p95 {p95_ms} ms, p99 {p99_ms} ms, '
            'max {max_ms} ms over {frames} frames'.format(**stats),
        ]
        if report['frame_clock_reliable'] is False:
            out.append('  The summed frame times differ from the log clock, so long frames may be longer than shown.')
        out.append('Slowest stops by p99:')
        for row in report['slow_stops']:
            place = ' '.join(f'{v:.0f}' for v in row['position'] or ())
            out.append(f'  stop {row["stop"]} at {place}: p99 {row["p99_ms"]} ms, max {row["max_ms"]} ms')
    for title, state in (('Missing', 'missing'), ('Silent or not started', 'silent'), ('Not tested', 'not_tested')):
        rows = [r for r in report['items'] if r['state'] == state]
        models = [m for m in report['placed_models'] if state == 'missing' and m['state'] == state]
        if rows or models:
            out += ['', title + ':']
            out += [f'  {r["kind"]} {r["name"]} (from {", ".join(r["sources"])})' for r in rows]
            out += [f'  model {m["name"]} ({m["instances"]} placed)' for m in models]
    for title, wanted in (('Errors naming map content', True), ('Other errors in the log', False)):
        rows = [i for i in report['issues'] if i['map_reference'] == wanted]
        if rows:
            out += ['', title + ':']
            out += [f'  {i["count"]}x {i["kind"]} during {i["phase"]}: {i["name"] or i["line"]}' for i in rows]
    if report['skipped']:
        out += ['', 'Not checked:'] + ['  ' + s for s in report['skipped']]
    return '\n'.join(out) + '\n'

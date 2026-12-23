"""The temporary mod: soak scripts filled in from the templates, the profile and the map's own data."""

import re
from pathlib import Path

import universal_mod_files as modfiles
from universal_reconnect import lint_squirrel, sq_str

TEMPLATES = Path(__file__).resolve().parent / 'templates'
# Which script checks each kind of item, and its literal form.
CHECKS = {
    'model': ('server', 'RUTSoak_Model', lambda name: '$' + sq_str(name)),
    'effect': ('client', 'RUTSoak_Effect', lambda name: '$' + sq_str(name)),
    'sound': ('client', 'RUTSoak_Sound', sq_str),
}


def _float(value):
    text = format(float(value), '.6f').rstrip('0')
    return text + '0' if text.endswith('.') else text


def _vector(values):
    return '<' + ', '.join(_float(v) for v in values) + '>'


def spread(items, stops):
    """Items divided evenly over the stops, in order: {stop: [item number]}."""
    out = {}
    for number in range(len(items)):
        out.setdefault(number * stops // len(items), []).append(number)
    return out


def _fill(name, values):
    text = (TEMPLATES / name).read_text(encoding='utf-8')
    unused = [key for key in values if f'@@{key}@@' not in text]
    for key, value in values.items():
        text = text.replace(f'@@{key}@@', str(value))
    left = re.findall(r'@@\w+@@', text)
    if left:
        raise ValueError(f'{name}: no value for {", ".join(sorted(set(left)))}')
    problems = lint_squirrel(text)
    if problems:
        raise ValueError(f'{name}: ' + '; '.join(problems))
    return text, unused


def _checks(side, items, stops):
    """Per-stop check functions of one side and the lines that register them in stop order."""
    mine = [n for n, item in enumerate(items) if CHECKS[item['kind']][0] == side]
    plan = spread(mine, stops)
    functions, lines = [], []
    for stop in range(stops):
        numbers = [mine[i] for i in plan.get(stop, ())]
        if not numbers:
            lines.append('\tfile.checks.append( RUTSoak_NoChecks )')
            continue
        body = []
        for number in numbers:
            item = items[number]
            item['stop'] = stop
            _, call, literal = CHECKS[item['kind']]
            body.append(f'\t{call}( {number}, {literal(item["name"])}, origin )')
        functions.append(f'void function RUTSoak_Checks{stop}( vector origin )\n{{\n' + '\n'.join(body) + '\n}\n')
        lines.append(f'\tfile.checks.append( RUTSoak_Checks{stop} )')
    return '\n'.join(functions), '\n'.join(lines)


def build_mod(profile, stops, items, respawn):
    """{relative path: text} of the temporary mod. Sets the stop of every item."""
    mod, route, probe = profile['mod'], profile['route'], profile['probe']
    common = {
        'MOD_ID': mod['id'],
        'TOKEN': mod['log_token'],
        'DISTANCE': _float(probe['distance']),
    }
    functions, lines = _checks('server', items, len(stops))
    server, _ = _fill(
        'soak_server.gnut',
        {
            **common,
            'SERVER_INIT': modfiles.mod_init_callback(mod['id'], 'SERVER'),
            'STOPS': '\n'.join(f'\tfile.stops.append( {_vector(s)} )' for s in stops) + '\n' + lines,
            'RESPAWN': respawn,
            'NAV_EXTENTS': _vector(route['navmesh_extents']),
            'EYE_HEIGHT': _float(route['eye_height']),
            'READY_TIMEOUT': _float(probe['ready_timeout']),
            'SETTLE': _float(probe['settle_seconds']),
            'FLY_SPEED': _float(route['fly_speed']),
            'PITCH': _float(route['pitch']),
            'TURN': _float(route['turn_seconds']),
            'STEP_TIMEOUT': _float(probe['step_timeout']),
            'CHECKS': functions,
        },
    )
    functions, lines = _checks('client', items, len(stops))
    client, _ = _fill(
        'soak_client.gnut',
        {
            **common,
            'CLIENT_INIT': modfiles.mod_init_callback(mod['id'], 'CLIENT'),
            'STEPS': lines,
            'FRAME_CHARS': int(profile['monitor']['frame_line_chars']),
            'HOLD': _float(probe['hold_seconds']),
            'CHECKS': functions,
        },
    )
    return {
        'mod.vdf': modfiles.mod_vdf(
            {
                'name': mod['name'],
                'id': mod['id'],
                'description': 'Temporary, removed after the run.',
                'version': '1.0.0',
                'author': 'ReSource Universal Tool',
            }
        ),
        f'{modfiles.SCRIPT_ROOT}/scripts.rson': modfiles.scripts_rson(
            [('SERVER', ['rut/soak_server.gnut']), ('CLIENT', ['rut/soak_client.gnut'])]
        ),
        f'{modfiles.SCRIPT_ROOT}/rut/soak_server.gnut': server,
        f'{modfiles.SCRIPT_ROOT}/rut/soak_client.gnut': client,
    }

"""ReSync: network variables, remote functions and client commands for game scripts.

A definition file lists them once; ReSync checks it against the engine's slots and what the game and its mods already
register, and writes the matching scripts for the server, client and UI. Output goes only to the folder given.
"""

import argparse
import json
from pathlib import Path
import re
import sys

ROOT = next(p for p in Path(__file__).resolve().parents if (p / 'foundation/scripts/rut_paths.py').is_file())
sys.path.insert(0, str(ROOT / 'foundation/scripts'))
import rut_paths  # noqa: E402,F401  (finds every scripts folder)
import net_scripts  # noqa: E402
import universal_mod_files as modfiles  # noqa: E402

PROFILE = net_scripts.PROFILE
FORMAT = 'resource-network-definition-v1'
SCHEMA = 'resync-v1'
NAME = re.compile(r'[A-Za-z_]\w*')
COMMAND_TYPES = ('bool', 'int', 'float')
INDENT = '\t'


# ---------------------------------------------------------------- definition checks


def _number(value, whole=False):
    return isinstance(value, int if whole else (int, float)) and not isinstance(value, bool)


def _range(row, where, errors, whole, limits=None):
    low, high = row.get('min'), row.get('max')
    if not (_number(low, whole) and _number(high, whole)):
        errors.append(f'{where} needs min and max as {"whole numbers" if whole else "numbers"}')
        return False
    if low >= high:
        errors.append(f'{where}: min {low} is not below max {high}')
        return False
    if limits and (low < limits[0] or high > limits[1]):
        errors.append(f'{where}: {low} to {high} leaves {limits[0]} to {limits[1]}')
        return False
    return True


def _arguments(row, where, known, errors):
    seen = set()
    for n, argument in enumerate(row.get('arguments', []), 1):
        name, kind = argument.get('name', ''), argument.get('type')
        at = f'{where} argument {n}'
        if not isinstance(name, str) or not NAME.fullmatch(name):
            errors.append(f'{at}: "{name}" is not a script name')
        elif name in seen:
            errors.append(f'{at}: "{name}" is used twice')
        seen.add(name)
        if kind not in known:
            errors.append(f'{at}: type "{kind}" is not 1 of {", ".join(known)}')
            continue
        rules = PROFILE['functions']['arguments'][kind]
        if 'range' in rules:
            _range(argument, at, errors, rules['range'] == 'int', rules.get('limits'))
        if known is not COMMAND_TYPES and 'bits' in rules:
            low, high = rules['bits']
            if not _number(argument.get('bits'), True) or not low <= argument['bits'] <= high:
                errors.append(f'{at} needs bits from {low} to {high}')


def type_string(function):
    limits = PROFILE['functions']
    parts = ', '.join(str(a.get('type')) for a in function.get('arguments', []))
    return limits['typeStringPrefix'] + parts + limits['typeStringSuffix']


def usage(definition):
    """Slots a definition takes, keyed as in a script scan."""
    used = net_scripts.Counter()
    for row in definition.get('variables', []):
        used['definitions'] += 1
        for pool, slots in PROFILE['types'].get(row.get('type'), {}).get('slots', {}).items():
            used[row.get('scope'), pool] += slots
    for row in definition.get('functions', []):
        used['functions'] += 1
        used['functionBytes'] += _function_bytes(row)
    return used


def _function_bytes(row):
    known = PROFILE['functions']['arguments']
    return sum(known[a['type']]['bytes'] for a in row.get('arguments', []) if a.get('type') in known)


# The text in every plugin that lifts the fixed room of script variables (plugins/network_slots/network_slots.hpp).
ROOM_PLUGIN_MARKER = b'resource-network-slots-unbounded-v1'
ROOM_PLUGIN_TEXT = 'The server and every client need the plugin {plugin}, because this is more than the game holds by itself'


def room_plugin(game):
    """The enabled plugin of this game that lifts the fixed room of script variables, or None."""
    import universal_replug

    found = universal_replug.listing(game)
    for row in found['plugins']:
        file = Path(found['root']) / row['path']
        if file.is_file() and ROOM_PLUGIN_MARKER in file.read_bytes():
            return row['label'] or row['name']
    return None


def capacities():
    """What the engine holds by itself. Use _limit_state to judge a count against it."""
    limits = {(scope, pool): n for scope, data in PROFILE['scopes'].items() for pool, n in data['capacity'].items()}
    return limits | {
        'definitions': PROFILE['maxDefinitions'],
        'functions': PROFILE['functions']['maxCount'],
        'functionBytes': PROFILE['functions']['maxBytesTotal'],
    }


def _lifted(key):
    """Whether the plugin lifts this limit: every slot of a variable and the names, not the remote functions."""
    return isinstance(key, tuple) or key == 'definitions'


def _label(key):
    return ' '.join(key) if isinstance(key, tuple) else {'functionBytes': 'remote function bytes'}.get(key, key)


def check(definition, plugin=None):
    """(errors, warnings) of a definition on its own."""
    errors, warnings = [], []
    if not isinstance(definition, dict) or definition.get('format') != FORMAT:
        return [f'Not a network definition: "format" must be "{FORMAT}"'], []
    for part in ('variables', 'functions', 'commands'):
        rows = definition.get(part, [])
        if not isinstance(rows, list) or not all(isinstance(r, dict) for r in rows):
            return [f'"{part}" must be a list of objects'], []
        for row in rows:
            given = row.get('arguments', [])
            if not isinstance(given, list) or not all(isinstance(a, dict) for a in given):
                return [f'{part} {row.get("name")}: "arguments" must be a list of objects'], []
    if not NAME.fullmatch(str(prefix(definition))):
        errors.append(f'Prefix "{prefix(definition)}" is not a script name')
    if mod := definition.get('mod'):
        if problem := modfiles.mod_id_error(mod.get('id')):
            errors.append(problem)

    seen, callbacks = {}, net_scripts.Counter()
    for part, label in (('variables', 'Variable'), ('functions', 'Function'), ('commands', 'Command')):
        for row in definition.get(part, []):
            name = row.get('name')
            if not isinstance(name, str) or not NAME.fullmatch(name):
                errors.append(f'{label} "{name}" is not a script name')
            elif name in seen:
                errors.append(f'{label} "{name}" repeats the name of a {seen[name].lower()}')
            seen[name] = label

    for row in definition.get('variables', []):
        where = f'Variable {row.get("name")}'
        rules = PROFILE['types'].get(row.get('type'))
        if row.get('scope') not in PROFILE['scopes']:
            errors.append(f'{where}: scope "{row.get("scope")}" is not 1 of {", ".join(PROFILE["scopes"])}')
        if rules is None:
            errors.append(f'{where}: type "{row.get("type")}" is not 1 of {", ".join(PROFILE["types"])}')
            continue
        value = row.get('default')
        ranged = _range(row, where, errors, False) if rules.get('ranged') else False
        if value is not None:
            if rules['script'] == 'entity':
                errors.append(f'{where}: an entity has no default')
            elif rules['script'] == 'bool' and not isinstance(value, bool):
                errors.append(f'{where}: default must be true or false')
            elif rules['script'] in ('int', 'float') and not _number(value, rules['script'] == 'int'):
                errors.append(f'{where}: default must be a {"whole " if rules["script"] == "int" else ""}number')
            else:
                low, high = (row['min'], row['max']) if ranged else rules.get('limits', (None, None))
                if low is not None and not low <= value <= high:
                    errors.append(f'{where}: default {value} leaves {low} to {high}')
        if row.get('onChange'):
            if not rules.get('callback'):
                errors.append(f'{where}: the engine has no change callback for {row["type"]}')
            callbacks[row.get('scope')] += 1
    for scope, count in callbacks.items():
        if count > PROFILE['maxChangeCallbacks']:
            errors.append(f'{scope}: {count} change callbacks, the engine holds {PROFILE["maxChangeCallbacks"]}')

    limits = PROFILE['functions']
    for row in definition.get('functions', []):
        where = f'Function {row.get("name")}'
        if row.get('target') not in limits['call']:
            errors.append(f'{where}: target "{row.get("target")}" is not 1 of {", ".join(limits["call"])}')
        _arguments(row, where, tuple(limits['arguments']), errors)
        if _function_bytes(row) > limits['maxArgumentBytes']:
            errors.append(f'{where}: {_function_bytes(row)} bytes of arguments, the engine takes {limits["maxArgumentBytes"]}')
        if len(type_string(row)) > limits['maxTypeString']:
            errors.append(f'{where}: the argument list is {len(type_string(row))} characters, the engine takes {limits["maxTypeString"]}')
        if row.get('replay') and row.get('target') != 'client':
            errors.append(f'{where}: only client functions can play in replays')
    for row in definition.get('commands', []):
        _arguments(row, f'Command {row.get("name")}', COMMAND_TYPES, errors)

    limits = capacities()
    for key, count in usage(definition).items():
        if key in limits and count > limits[key]:
            text = f'{_label(key)}: this definition takes {count}, the engine holds {limits[key]}'
            if plugin and _lifted(key):
                warnings.append(f'{text}. {ROOM_PLUGIN_TEXT.format(plugin=plugin)}')
            else:
                errors.append(text)
    return errors, warnings


# ---------------------------------------------------------------- game and mods


def scan(game=None, extra=(), known=None):
    """What the game and its enabled mods register, per window and side."""
    import universal_redeploy

    game = universal_redeploy.game_root(game)
    state = universal_redeploy.scan(game)
    mods, overriding = [], []
    for mod in sorted(state['mods'], key=lambda m: m['order']):
        if not mod.get('enabled') or not mod.get('id'):
            continue
        folder = Path(mod['path'])
        names = {side: modfiles.mod_init_callback(mod['id'], side) for side in PROFILE['sides']}
        mods.append((folder, names, bool(mod.get('playlist_filter'))))
        if (folder / 'overrides/scripts/vscripts').is_dir():
            overriding.append(mod['folder'])
    mods += [(Path(folder), {s: modfiles.mod_init_callback(ident, s) for s in PROFILE['sides']}, False) for folder, ident in extra]
    found = net_scripts.scan([game / 'platform'], mods, known)
    warnings = [
        f'{name} replaces game scripts through its overrides folder; the original scripts were counted' for name in overriding
    ]
    if not found:
        warnings.append('No script opens the network registration window, so nothing was counted')
    limits, windows, plugin = capacities(), [], room_plugin(game)
    for row in found:
        pools = []
        for key in limits:
            least, most = row['least'][key], row['most'][key]
            if most:
                state_text = 'fits' if most <= limits[key] else 'needs the plugin' if plugin and _lifted(key) else 'full' if least > limits[key] else 'may not fit'
                pools.append({'pool': _label(key), 'always': least, 'at_most': most, 'capacity': limits[key], 'state': state_text})
        windows.append({k: row[k] for k in ('side', 'window', 'file', 'line', 'rows')} | {'pools': pools})
        for pool in pools:
            if pool['state'] != 'fits':
                warnings.append(
                    f'{row["side"]} {row["window"]}: {pool["pool"]} {pool["always"]} always, {pool["at_most"]} at most, '
                    f'{pool["capacity"]} available'
                    + (f'. {ROOM_PLUGIN_TEXT.format(plugin=plugin)}' if pool['state'] == 'needs the plugin' else '')
                )
    warnings += _differences(found) + _uncounted(found)
    missing = sorted({name for row in found for name in row['missing']})
    if missing:
        warnings.append(f'{len(missing)} listed scripts could not be read: {", ".join(missing)}')
    return {'game': str(game), 'room_plugin': plugin, 'windows': windows, 'warnings': warnings, '_found': found}


def _uncounted(found):
    """Registrations whose number or type the scripts alone do not tell, so the counts can be too low."""
    out = []
    for row in found:
        for what, test in (
            ('run in a loop whose number of rounds only the running game knows and count as 1', lambda r: r['times'] is None),
            ('have a scope or type only the running game knows and count nowhere', lambda r: r.get('unknown')),
        ):
            places = sorted({f'{Path(r["file"]).name} line {r["line"]}' for r in row['rows'] if test(r)})
            if places:
                out.append(f'{row["side"]} {row["window"]}: {len(places)} registrations {what}: {", ".join(places)}')
    return out


def _open_ended(rows, key):
    """Places that may fill this pool with a number of entries the scripts alone do not tell."""
    scope = key[0] if isinstance(key, tuple) else None
    return sorted({
        f'{Path(r["file"]).name} line {r["line"]}'
        for r in rows
        if r['kind'] == 'variable' and scope and r['scope'] in (scope, *(() if r['scope'] in PROFILE['scopes'] else (r['scope'],)))
        and (r.get('unknown') or r['times'] is None and key[1] in PROFILE['types'][r['type']]['slots'])
    })  # fmt: skip


def _differences(found):
    """Server and client must register the same variables in the same order; the engine compares a fingerprint."""
    out, sides = [], {}
    for row in found:
        sides.setdefault((row['window'], row['file']), {})[row['side']] = [
            (r['name'], r['scope'], r['type']) for r in row['rows'] if r['kind'] == 'variable' and r['always'] and not r['dynamic']
        ]
    first, second = PROFILE['sides']
    for (window, _), rows in sides.items():
        if first not in rows or second not in rows:
            continue
        for side, other in ((first, second), (second, first)):
            only = [r[0] for r in rows[side] if r not in rows[other]]
            if only:
                out.append(f'{window}: only {side} always registers {", ".join(only)}')
        if rows[first] != rows[second] and sorted(rows[first]) == sorted(rows[second]):
            out.append(f'{window}: {first} and {second} register the same variables in a different order')
    return out


def fit(definition, scanned):
    """(errors, warnings) of adding a definition to a scanned game. Its own mod, when installed, is not counted twice."""
    errors, warnings, used, limits = [], [], usage(definition), capacities()
    names = {row['name'] for part in ('variables', 'functions') for row in definition.get(part, [])}
    own = f'{prefix(definition)}_network'
    for window in scanned['_found']:
        rows = [r for r in window['rows'] if own not in Path(r['file']).stem]
        installed = len(rows) != len(window['rows'])
        for row in rows:
            if row['name'] in names and not row['dynamic']:
                errors.append(f'{row["name"]} is already registered in {row["file"]} line {row["line"]}')
        for key, count in ({} if installed else used).items():
            least, most = window['least'][key] + count, window['most'][key] + count
            text = f'{window["side"]} {window["window"]}: {_label(key)} would hold {least} always, {most} at most, of {limits[key]}'
            if most > limits[key] and scanned['room_plugin'] and _lifted(key):
                warnings.append(f'{text}. {ROOM_PLUGIN_TEXT.format(plugin=scanned["room_plugin"])}')
                continue
            if least > limits[key]:
                errors.append(text)
            elif most > limits[key]:
                warnings.append(text)
            if least <= limits[key] and (open_ended := _open_ended(rows, key)):
                warnings.append(f'{text}, and more that only the running game counts: {", ".join(open_ended)}. Test it in the game')
    return list(dict.fromkeys(errors)), list(dict.fromkeys(warnings))


# ---------------------------------------------------------------- scripts


def prefix(definition):
    mod = definition.get('mod') or {}
    return definition.get('prefix') or modfiles.normalized_mod_id(str(mod.get('id') or ''))


def _literal(value, kind):
    if kind == 'bool':
        return 'true' if value else 'false'
    if kind == 'int':
        return str(value)
    text = format(float(value), 'f').rstrip('0')
    return text + '0' if text.endswith('.') else text


def _function(result, name, parameters, body):
    given = f'( {", ".join(parameters)} )' if parameters else '()'
    return [f'{result} function {name}{given}', '{', *(INDENT + line for line in body), '}', '']


def _call(name, given):
    return f'{name}( {", ".join(given)} )' if given else f'{name}()'


def _registration(row):
    if 'scope' in row:
        rules = PROFILE['types'][row['type']]
        given = [f'"{row["name"]}"', row['scope'], row['type']]
        value = row.get('default')
        if value is None and rules.get('ranged'):
            value = max(row['min'], min(0, row['max']))
        if value is not None:
            given.append(_literal(value, rules['script']))
        if rules.get('ranged'):
            given += [_literal(row['min'], 'float'), _literal(row['max'], 'float')]
        return _call(PROFILE['natives']['variable'], given)
    native = next(
        name
        for name, data in PROFILE['natives']['functions'].items()
        if data == {'target': row['target'], 'optional': bool(row.get('optional'))}
    )
    given = [f'"{row["name"]}"']
    for argument in row.get('arguments', []):
        rules = PROFILE['functions']['arguments'][argument['type']]
        given.append(f'"{argument["type"]}"')
        if 'range' in rules:
            whole = rules['range'] == 'int'
            # The engine takes the first value past the end of an int range.
            given += [_literal(argument['min'], rules['range']), _literal(argument['max'] + whole, rules['range'])]
        if 'bits' in rules:
            given.append(str(argument['bits']))
    return _call(native, given)


def _parameters(row):
    return [f'{a["type"]} {a["name"]}' for a in row.get('arguments', [])]


def shared_script(definition):
    p, exported, server, client, both = prefix(definition), {'': [], 'SERVER': [], 'CLIENT': []}, [], [], []
    register = f'{p}_RegisterNetworking'
    exported[''].append(register)
    variables, functions = definition.get('variables', []), definition.get('functions', [])
    commands = definition.get('commands', [])
    for row in variables:
        rules, scope = PROFILE['types'][row['type']], PROFILE['scopes'][row['scope']]
        owner, kind, name = scope['owner'], rules['script'], row['name']
        held, on = ([f'entity {owner}'], f'{owner}.') if owner else ([], '')
        both += _function(kind, f'{p}_Get_{name}', held, [f'return {on}{scope["get"].format(kind=rules["kind"])}( "{name}" )'])
        exported[''].append(f'{p}_Get_{name}')
        server += _function(
            'void', f'{p}_Set_{name}', [*held, f'{kind} value'], [f'{on}{scope["set"].format(kind=rules["kind"])}( "{name}", value )']
        )
        exported['SERVER'].append(f'{p}_Set_{name}')
        if rules.get('overTime'):
            setter = scope['set'].format(kind=rules['overTime'])
            server += _function(
                'void', f'{p}_Blend_{name}', [*held, 'float value', 'float seconds'], [f'{on}{setter}( "{name}", value, seconds )']
            )
            exported['SERVER'].append(f'{p}_Blend_{name}')
    for row in functions:
        native = PROFILE['functions']['call'][row['target']][1 if row.get('replay') else 0]
        given = ['player', f'"{row["name"]}"', *(a['name'] for a in row.get('arguments', []))]
        server += _function('void', f'{p}_Send_{row["name"]}', ['entity player', *_parameters(row)], [_call(native, given)])
        exported['SERVER'].append(f'{p}_Send_{row["name"]}')
    for row in commands:
        text = f'"{row["name"]}"'
        for a in row.get('arguments', []):
            text += f' + " " + ( {a["name"]} ? 1 : 0 )' if a['type'] == 'bool' else f' + " " + {a["name"]}'
        client += _function('void', f'{p}_Request_{row["name"]}', _parameters(row), [f'GetLocalClientPlayer().ClientCommand( {text} )'])
        exported['CLIENT'].append(f'{p}_Request_{row["name"]}')
        server += _command_reader(p, row)

    body = [_registration(row) for row in (*variables, *functions)]
    changed = [row for row in variables if row.get('onChange')]
    if changed:
        body += ['#if CLIENT']
        for row in changed:
            callback = PROFILE['natives']['changeCallback'] + PROFILE['types'][row['type']]['callback']
            body.append(f'{callback}( "{row["name"]}", {p}_Changed_{row["name"]} )')
        body += ['#endif']
    if commands:
        body += ['#if SERVER', *(f'AddClientCommandCallback( "{r["name"]}", {p}_Read_{r["name"]} )' for r in commands), '#endif']
    lines = [
        '// Written by ReSync. Change the network definition and generate again; edits here are replaced.',
        '// Server and client must register the same list in the same order.',
        '',
    ]
    for side, names in exported.items():
        if names:
            lines += [f'#if {side}'] * bool(side) + [f'global function {n}' for n in names] + ['#endif'] * bool(side) + ['']
    if definition.get('mod'):
        for side in PROFILE['sides']:
            name = modfiles.mod_init_callback(definition['mod']['id'], side)
            lines += [f'#if {side}', f'global function {name}', '', *_function('void', name, [], [f'{register}()'])[:-1], '#endif', '']
    lines += _function('void', register, [], body)
    lines += both
    for side, part in (('SERVER', server), ('CLIENT', client)):
        if part:
            lines += [f'#if {side}', *part[:-1], '#endif', '']
    return '\n'.join(lines).rstrip('\n') + '\n'


def _command_reader(p, row):
    """A client can send any text, so the count, the numbers and their ranges are checked before the handler runs."""
    given = row.get('arguments', [])
    body = [f'if ( !IsValid( player ) || args.len() != {len(given)} )', INDENT + 'return false', '']
    if given:
        for a in given:
            kind = 'float' if a['type'] == 'float' else 'int'
            body.append(f'{kind} {a["name"]}_read')
        body += ['try', '{']
        for n, a in enumerate(given):
            body.append(f'{INDENT}{a["name"]}_read = args[{n}].{"tofloat" if a["type"] == "float" else "tointeger"}()')
        body += ['}', 'catch ( error )', '{', INDENT + 'return false', '}', '']
        for a in given:
            kind = 'float' if a['type'] == 'float' else 'int'
            low, high = (0, 1) if a['type'] == 'bool' else (a['min'], a['max'])
            name = f'{a["name"]}_read'
            body += [f'if ( !( {name} >= {_literal(low, kind)} && {name} <= {_literal(high, kind)} ) )', INDENT + 'return false']
        body.append('')
    values = [f'{a["name"]}_read' + (' == 1' if a['type'] == 'bool' else '') for a in given]
    body += [_call(f'{p}_On_{row["name"]}', ['player', *values]), 'return true']
    return _function('bool', f'{p}_Read_{row["name"]}', ['entity player', 'array<string> args'], body)


def handler_scripts(definition):
    """{file name: (when, text)} of the functions the author fills in."""
    p, parts = prefix(definition), {'SERVER': [], 'CLIENT': [], 'UI': []}
    for row in definition.get('variables', []):
        if row.get('onChange'):
            kind = PROFILE['types'][row['type']]['script']
            parts['CLIENT'].append(
                (f'{p}_Changed_{row["name"]}', ['entity ent', f'{kind} oldValue', f'{kind} newValue', 'bool actuallyChanged'])
            )
    for row in definition.get('functions', []):
        parts[row['target'].upper()].append((row['name'], _parameters(row)))
    for row in definition.get('commands', []):
        parts['SERVER'].append((f'{p}_On_{row["name"]}', ['entity player', *_parameters(row)]))
    out = {}
    for side, short in (('SERVER', 'sv'), ('CLIENT', 'cl'), ('UI', 'ui')):
        if parts[side]:
            lines = ['// Handlers for the network definition. ReSync writes this file once and never replaces it.', '']
            lines += [f'global function {name}' for name, _ in parts[side]] + ['']
            for name, parameters in parts[side]:
                lines += _function('void', name, parameters, [])
            out[f'{short}_{p}_network.gnut'] = (side, '\n'.join(lines))
    return out


def generate(definition, output, script_only=False):
    """Write the scripts. Handler files that already exist stay, and the handlers they lack are reported."""
    output, p = Path(output), prefix(definition)
    if script_only:
        definition = {k: v for k, v in definition.items() if k != 'mod'} | {'prefix': p}
    elif not definition.get('mod'):
        raise ValueError('The definition has no "mod"; add it, or use --script-only and call the register function yourself')
    base = 'scripts/vscripts/'
    shared, handlers = f'sh_{p}_network.gnut', handler_scripts(definition)
    files, kept, lacking = {base + shared: shared_script(definition)}, [], []
    for name, (_, text) in handlers.items():
        target = output / base / name
        if not target.exists():
            files[base + name] = text
            continue
        kept.append(str(target))
        current = {t.text for t in net_scripts.tokens(target.read_text(encoding='utf-8', errors='replace')) if t.kind == 'name'}
        lacking += [f'{name} has no {f}' for f in re.findall(r'(?m)^global function (\w+)', text) if f not in current]
    listing = [('SERVER || CLIENT', [shared]), *((when, [name]) for name, (when, _) in handlers.items())]
    if not script_only:
        files[base + 'scripts.rson'] = modfiles.scripts_rson(listing, separator='\n')
        files['mod.vdf'] = modfiles.mod_vdf(definition['mod'])
        accepted = {name: {modfiles.file_bytes(name, files[name])} for name in (base + 'scripts.rson', 'mod.vdf')}

        def script_text(name):
            path = output / base / name
            return files[base + name] if base + name in files else path.read_text(encoding='utf-8', errors='replace') if path.is_file() else None

        for name, text in modfiles.start_functions(definition['mod']['id'], script_text('scripts.rson'), script_text)[1].items():
            files[base + name] = text
        accepted[base + 'scripts.rson'].add(modfiles.file_bytes(base + 'scripts.rson', files[base + 'scripts.rson']))
        for name, contents in accepted.items():
            path = output / name
            if path.exists() and path.read_bytes() not in contents:
                raise ValueError(f'{path} exists with other content; generate to a new folder, or use --script-only for an existing mod')
    result = {'written': modfiles.write_tree(output, files), 'kept': kept, 'missing_handlers': lacking}
    if script_only:
        result['add_to_scripts_rson'] = modfiles.scripts_rson(listing)
        result['call_from_mod_init'] = f'{p}_RegisterNetworking()'
        result['note'] = 'Call it from the SERVER and the CLIENT ModInit callback, at the same point in both'
    return result


# ---------------------------------------------------------------- command line


def example(mod_id):
    """A definition with 1 variable of every type and 1 function per target, to edit."""
    variables = []
    for kind, rules in PROFILE['types'].items():
        row = {'name': 'example' + ''.join(w.capitalize() for w in kind.split('_')[1:]), 'scope': next(iter(PROFILE['scopes'])), 'type': kind}
        variables.append(row | ({'default': 0.0, 'min': 0.0, 'max': 1.0} if rules.get('ranged') else {}) | {'onChange': bool(rules.get('callback'))})
    p = modfiles.normalized_mod_id(mod_id)
    amount = {'name': 'amount', 'type': 'int', 'min': 0, 'max': 100}
    return {
        'format': FORMAT,
        'mod': {'name': mod_id, 'id': mod_id, 'description': 'Network definition made with ReSync', 'version': '1.0.0', 'author': 'ReSource'},
        'variables': variables,
        'functions': [{'name': f'{p}_ServerTo{t.upper() if t == "ui" else t.capitalize()}', 'target': t, 'arguments': [amount]} for t in PROFILE['functions']['call']],
        'commands': [{'name': f'{p}_command', 'arguments': [amount]}],
    }


def _load(path):
    try:
        return json.loads(Path(path).read_text(encoding='utf-8'))
    except json.JSONDecodeError as exc:
        raise ValueError(f'{path} is not valid JSON: {exc}') from exc


def run(args):
    if args.command == 'schema':
        return {'definition_format': FORMAT, 'command_argument_types': COMMAND_TYPES, 'profile': PROFILE}
    if args.command == 'new':
        if problem := modfiles.mod_id_error(args.id):
            raise ValueError(problem)
        if Path(args.output).exists():
            raise ValueError(f'{args.output} already exists. Choose another file name or delete it first.')
        Path(args.output).write_bytes((json.dumps(example(args.id), indent=2) + '\n').encode())
        return {'written': [str(Path(args.output).resolve())]}
    if args.command == 'scan':
        known = {name: value == '1' for name, _, value in (item.partition('=') for item in args.define)}
        result = scan(args.game, known=known)
        result.pop('_found')
        if not args.rows:
            for window in result['windows']:
                window['registrations'] = len(window.pop('rows'))
        return result
    definition = _load(args.definition)
    scanned = scan(args.game or None) if args.game is not None else None
    errors, warnings = check(definition, scanned and scanned['room_plugin'])
    if not errors and scanned:
        more = fit(definition, scanned)
        errors, warnings = more[0], warnings + more[1] + scanned['warnings']
    if errors:
        return {'status': 'error', 'errors': errors, 'warnings': warnings}
    if args.command == 'generate':
        return {'warnings': warnings, **generate(definition, args.output, args.script_only)}
    return {'warnings': warnings, 'uses': {_label(k): n for k, n in usage(definition).items()}}


def main(argv=None):
    parser = argparse.ArgumentParser(prog='resync', description=__doc__.split('\n')[0])
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('schema', help='types, scopes, slots and limits')
    new = commands.add_parser('new', help='write an example definition')
    new.add_argument('--id', required=True, help='mod id')
    new.add_argument('--output', required=True)
    look = commands.add_parser('scan', help='count what the game and its enabled mods register')
    look.add_argument('--game', help='game folder; found automatically when left out')
    look.add_argument('--define', action='append', default=[], metavar='NAME=0|1', help='decide a script #if name')
    look.add_argument('--rows', action='store_true', help='list every registration')
    for name, text in (('validate', 'check a definition'), ('generate', 'write the scripts of a definition')):
        part = commands.add_parser(name, help=text)
        part.add_argument('definition')
        part.add_argument('--game', nargs='?', const='', help='also check against this game; without a folder it is found automatically')
        if name == 'generate':
            part.add_argument('--output', required=True, help='mod folder to write')
            part.add_argument('--script-only', action='store_true', help='for an existing mod: no mod.vdf, scripts.rson or ModInit')
    args = parser.parse_args(argv)
    try:
        result = run(args)
    except (OSError, ValueError) as exc:
        result = {'status': 'error', 'errors': [str(exc)]}
    result = {'schema': SCHEMA, 'status': 'ok', **result}
    print(json.dumps(result, indent=2))
    return 0 if result['status'] == 'ok' else 1


if __name__ == '__main__':
    raise SystemExit(main())

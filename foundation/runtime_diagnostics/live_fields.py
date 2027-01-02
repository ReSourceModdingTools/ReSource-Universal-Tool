"""What the live test tools read, as data: state groups and fields, more log files, kinds of lines and
what a follower tells by itself.

RUT's own part is live-test.json, live-events.json and live-watch.json beside this file. Every mod that is on can bring a live-test.json in its folder in the
same format: it adds fields to a group, groups, logs, kinds, notices, events, places, watches and scenarios, without a change in RUT.
"""

from __future__ import annotations

import json
from pathlib import Path

NAME = 'live-test.json'
FORMAT = 'resource-live-test-data-v1'
OWN = [Path(__file__).resolve().with_name(name) for name in (NAME, 'live-events.json', 'live-watch.json')]
EVENTS = 'globals', 'tables', 'types', 'sources'
NAMED = {'places': 'the place', 'watch': 'the watch', 'scenarios': 'the scenario'}  # each entry is taken whole from who gives it first


def mods_on(game, name=NAME):
    """The folders of the mods that are on and have this file, or every one of them with name=''."""
    import universal_redeploy as redeploy

    found = [root for root in redeploy.packs.entries(game / redeploy.MODS_DIR).values() if (root / (name or 'mod.vdf')).is_file()]
    if not found:
        return []
    redeploy.configure(None, use_settings=True)
    status, _ = redeploy._status_list(game)
    # Only these mods are looked at, without their other files, so a game with many mods costs nothing.
    mods = (redeploy._mod(game, root, [], 0, status, (), False) for root in found)
    return [Path(m['path']) for m in mods if m['valid'] and m['enabled']]


def load(game):
    """{state: {group: {..., fields: {name: (code, from)}}}, events: {sources, ...: {name: {..., owner}}}, places: {what: {files, line, owner}},
    watch and scenarios: {name: {..., owner}}, logs, kinds, notices, problems}"""
    done = dict(state={}, events={key: {} for key in EVENTS}, **{key: {} for key in NAMED}, logs=[], kinds=[], notices=[], problems=[])
    files = [*((path, 'RUT') for path in OWN), *((folder / NAME, folder.name) for folder in mods_on(Path(game)))]
    for path, owner in files:
        if not path.is_file():
            continue
        try:
            data = json.loads(path.read_text(encoding='utf-8-sig'))
            if data.get('format') != FORMAT:
                raise ValueError(f'its format is not {FORMAT}')
            groups = {name: (group, dict(group['fields'])) for name, group in data.get('state', {}).items()}
            lists = {key: list(data.get(key, ())) for key in ('logs', 'kinds', 'notices')}
            events = {key: {name: dict(entry, owner=owner) for name, entry in data.get('events', {}).get(key, {}).items()} for key in EVENTS}
            named = {key: {name: dict(entry, owner=owner) for name, entry in data.get(key, {}).items()} for key in NAMED}
        except (ValueError, OSError, KeyError, TypeError, AttributeError) as error:
            done['problems'].append(f'{owner}: {path.name} cannot be used: {error!r}')
            continue
        for name, (group, fields) in groups.items():
            known = done['state'].setdefault(name, dict(side='server') | group | dict(fields={}))
            for field, code in fields.items():
                if field in known['fields']:
                    done['problems'].append(f"{owner}: {name}.{field} is already given by {known['fields'][field][1]}")
                else:
                    known['fields'][field] = (code, owner)
        for key, more in events.items():
            for name, entry in more.items():
                if name in done['events'][key]:
                    done['problems'].append(f"{owner}: events {key} {name} is already given by {done['events'][key][name]['owner']}")
                else:
                    done['events'][key][name] = entry
        for key, more in named.items():
            for name, entry in more.items():
                if name in done[key]:
                    done['problems'].append(f"{owner}: {NAMED[key]} {name} is already given by {done[key][name]['owner']}")
                else:
                    done[key][name] = entry
        for key, more in lists.items():
            done[key] += more
    return done


def script(group, fields, each=None):
    """Script code that gives the fields of 1 group."""
    lines = '\n'.join(f'one[ {json.dumps(name)} ] <- {code}' for name, code in fields.items())
    each = each or group.get('each')
    if not each:
        return f'var one = {{}}\n{lines}\nreturn one'
    name = group['as']
    return (
        f'var out = []\nforeach ( {group.get("type", "entity")} {name} in {each} )\n{{\nif ( {name} == null )\ncontinue\n'
        f'var one = {{}}\n{lines}\nout.append( one )\n}}\nreturn out'
    )


def read(console, group, each=None, more=None):
    """(values, [{field, from, why}] of the ones that cannot be read). A bad field costs only itself."""
    fields = {name: code for name, (code, _) in group['fields'].items()} | (more or {})
    result = console.script(script(group, fields, each), group['side'], 'body')
    if result['status'] == 'ok':
        return result['value'], []
    if result['status'] == 'not run':
        return None, [dict(field='*', why=result['why']) | {'from': 'RUT'}]
    good, bad = {}, []
    parts = [(script(group, {name: code}, each), group['side'], 'body') for name, code in fields.items()]
    for name, one in zip(fields, console.scripts(parts)[0]):
        if one['status'] == 'ok':
            good[name] = fields[name]
        else:
            bad.append({'field': name, 'from': group['fields'].get(name, ('', 'RUT'))[1], 'why': one['why']})
    if not good:
        return None, bad
    if not bad:
        return None, [{'field': '*', 'from': 'RUT', 'why': result['why']}]
    values = console.script(script(group, good, each), group['side'], 'body')
    if values['status'] != 'ok':
        return None, [*bad, {'field': '*', 'from': 'RUT', 'why': values['why']}]
    return values['value'], bad

"""Script animation window settings: types and fields read from installed settings layouts.

Input is the structured JSON that ReSearch exports for stlt and stgs assets. No type or field is listed here.
Packing stays with manifest_core and the existing stgs and stlt writers.
"""

import argparse
import copy
import json
import math
from pathlib import Path
import re
import sys

SCHEMA = 'resource-structured-asset-v1'
LAYOUT = re.compile(r'(?:^|/)settings_scriptAnimWindowArguments_([^/.]+)', re.IGNORECASE)
WINDOW_EVENTS = {0x89: ('client', 'begin'), 0x8A: ('client', 'end'), 0x8B: ('server', 'begin'), 0x8C: ('server', 'end')}
WINDOW_NAME = re.compile(r'(_CL)?_SCRIPT_ANIM_WINDOW_(BEGIN|END)$', re.IGNORECASE)
# sh_anim_windows.gnut: CreateProp start asserts on the server and PlaySound says it is not implemented there.
SERVER_UNSUPPORTED = ('CreateProp', 'PlaySound')
INT32 = (-(2**31), 2**31 - 1)


def read(path):
    document = json.loads(Path(path).read_text(encoding='utf-8-sig'))
    if not isinstance(document, dict) or document.get('schema') != SCHEMA:
        raise ValueError(f'Not a structured settings export: {path}')
    return document


def layout_type(name):
    match = LAYOUT.search((name or '').replace('\\', '/'))
    return match[1] if match else None


def layouts(documents):
    """{type: {name, guid, fields}} for every animation window layout among the documents."""
    found = {}
    for document in documents:
        if document.get('asset_type') != 'stlt':
            continue
        data = document['data']
        kind = layout_type(document.get('name')) or layout_type(data.get('name'))
        if kind:
            found[kind] = {'name': document.get('name'), 'guid': document.get('guid'), 'fields': data['fields']}
    return found


def values(fields):
    """Field list of a structured export as plain nested values."""
    return {
        f['name']: [values(row) for row in f['value']] if f['type'] in ('fixed_array', 'dynamic_array') else f['value']
        for f in fields
    }


def settings(documents):
    """{asset path without extension, lower case: {name, type, values}} for window settings assets."""
    found = {}
    for document in documents:
        if document.get('asset_type') != 'stgs':
            continue
        data = document['data']
        kind = layout_type(data.get('layout', {}).get('name'))
        if not kind:
            continue
        current = values(data['fields'])
        found[asset_key(document['name'])] = {
            'name': document['name'],
            'type': current.get('type') or kind,
            'values': current,
        }
    return found


def asset_key(name):
    name = name.replace('\\', '/').strip('"').removeprefix('$"').casefold()
    return re.sub(r'\.(?:rpak|json|structured\.json)$', '', name)


def _valid(kind, value):
    real = lambda x: isinstance(x, (int, float)) and not isinstance(x, bool) and math.isfinite(x)
    if kind == 'bool':
        return isinstance(value, bool)
    if kind == 'int32':
        return type(value) is int and INT32[0] <= value <= INT32[1]
    if kind == 'float':
        return real(value)
    if kind in ('float2', 'float3'):
        return isinstance(value, list) and len(value) == int(kind[-1]) and all(map(real, value))
    if kind in ('string', 'asset_path', 'string7'):
        return isinstance(value, str) and '\0' not in value
    return False


def edited(document, changes):
    """Copy of a settings document with top-level fields changed; types come from the document's own layout."""
    result = copy.deepcopy(document)
    rows = {f['name']: f for f in result['data']['fields']}
    for name, value in changes.items():
        if name not in rows:
            raise ValueError(f'{document["name"]} has no field {name}. Fields: ' + ', '.join(rows))
        if not _valid(rows[name]['type'], value):
            raise ValueError(f'{name} needs a {rows[name]["type"]} value, found {value!r}')
        rows[name]['value'] = value
    return result


def event_kind(event):
    """(side, begin or end) of a window event, or None. The engine binds a named event by name, else by id."""
    name = event.get('name')
    if name:
        match = WINDOW_NAME.search(name)
        return ('client' if match[1] else 'server', match[2].lower()) if match else None
    return WINDOW_EVENTS.get(event.get('id', event.get('event')))


def begin_settings(options):
    """(window, identifier, settings asset) of a begin event's options, or None."""
    words = options.split(None, 2)
    return (words[0], words[1], words[2].strip()) if len(words) == 3 else None


def check(events, available):
    """Problems of the begin events against the available settings assets."""
    found = []
    for event in events:
        kind = event_kind(event)
        if not kind or kind[1] != 'begin':
            continue
        parts = begin_settings(event.get('options', ''))
        if not parts:
            found.append('Window begin needs a name, an identifier and a settings asset: ' + event.get('options', ''))
            continue
        window, _, asset = parts
        row = available.get(asset_key(asset))
        if row is None:
            found.append(f'{window}: settings asset is not available: {asset}')
        elif kind[0] == 'server' and row['type'] in SERVER_UNSUPPORTED:
            found.append(f'{window}: the shipped script does not run {row["type"]} in a server window')
    return found


def scan(folder):
    documents = []
    for path in sorted(Path(folder).rglob('*.json')):
        try:
            document = read(path)
        except (ValueError, UnicodeDecodeError):
            continue
        if document.get('asset_type') in ('stlt', 'stgs'):
            documents.append((path, document))
    return documents


def catalog(folder):
    documents = scan(folder)
    paths = {asset_key(d['name']): str(p) for p, d in documents if d['asset_type'] == 'stgs'}
    return {
        'schema': 'rut-anim-window-settings-v1',
        'types': layouts(d for _, d in documents),
        'settings': [row | {'file': paths[key]} for key, row in settings(d for _, d in documents).items()],
    }


def main(argv=None):
    parser = argparse.ArgumentParser(prog='anim-window-settings', description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest='command', required=True)
    for name, text in (
        ('list', 'List window types, fields and settings assets'),
        ('check', 'Check window events against exported settings'),
        ('set', 'Write a settings document with changed fields'),
    ):
        one = commands.add_parser(name, help=text)
        if name == 'set':
            one.add_argument('input')
            one.add_argument('--field', action='append', default=[], metavar='NAME=JSON')
        else:
            one.add_argument('folder', help='Folder with structured stlt and stgs exports')
        if name == 'check':
            one.add_argument('--events', required=True)
        else:
            one.add_argument('--out', required=name == 'set')
    args = parser.parse_args(argv)
    if args.command == 'check':
        events = json.loads(Path(args.events).read_text(encoding='utf-8-sig'))
        events = [{key.casefold(): value for key, value in event.items()} for event in events]
        problems = check(events, settings(d for _, d in scan(args.folder)))
        print(json.dumps({'passed': not problems, 'problems': problems}, indent=2))
        return 1 if problems else 0
    if args.command == 'list':
        result = catalog(args.folder)
    else:
        changes = {}
        for item in args.field:
            name, separator, value = item.partition('=')
            if not separator:
                raise ValueError('--field needs NAME=JSON')
            changes[name] = json.loads(value)
        result = edited(read(args.input), changes)
    text = json.dumps(result, indent=2, ensure_ascii=False)
    if args.out:
        Path(args.out).write_text(text + '\n', encoding='utf-8')
    else:
        print(text)
    return 0


if __name__ == '__main__':
    sys.exit(main())

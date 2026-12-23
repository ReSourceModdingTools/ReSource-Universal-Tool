"""Item flavors of any type (skins, charms, badges, legends and others) as a separate mod.

Types, fields, defaults and placement are read from structured stgs and stlt exports of the user's game
(ReSearch: export PACKAGE --match "settings*"), item type and quality names from the installed scripts.
Nothing about a type is listed here. Output is structured JSON for RePackage plus a mod folder with overrides.

Spec: {"mod": {"id", "name", "author", "description", "version"}, "items": [{
  "asset": "settings/itemflav/...", "template": asset or "type": item type, "set": {field: value},
  "text": {token or token suffix: text}, "attach": [{"parent": asset, "field": array}], "root": true}]}
"""

import argparse
from collections import Counter
import copy
import hashlib
import json
from pathlib import Path
import re
import sys

import anim_window_settings as documents

SPEC_SCHEMA = 'rut-item-flavors-spec-v1'
MANIFEST_SCHEMA = 'rut-item-flavors-v1'
MANIFEST = 'item_flavors.json'
# sh_items.gnut itemSettingsPathPattern, and its \W check on the reference.
ITEM_PATH = re.compile(r'settings/itemflav/([a-z0-9_/]+)\.rpak')
ITEM_PREFIX = 'settings/itemflav/'
TYPE_LAYOUT = re.compile(r'(?:^|/)settings_itemtype_(.+)_layout(?:\.rpak)?$')
ARRAYS = ('fixed_array', 'dynamic_array')
REFERENCES = ('asset_path', 'string7')
# Script reads uniqueId as a signed int; 0 is no item.
UNIQUE_ID_LIMIT = 2**31 - 1
# Engine limit of one persistence enum (The Book, persistent data definition).
PDEF_ENUM_ENTRIES = 255
SCRIPTS = 'scripts/vscripts'
STOCK_SCRIPTS = 'platform/' + SCRIPTS
ROOT_FUNCTION = 'RUT_RegisterRootItemFlavors'
REGISTER = 'RegisterItemFlavorFromSettingsAsset'

key_of = documents.asset_key


# ---------------------------------------------------------------- settings documents


def rows_of(document, name):
    return [f for f in document['data']['fields'] if f['name'] == name]


def value_of(document, name, default=None):
    return next((f['value'] for f in rows_of(document, name)), default)


def item_ref(asset):
    match = ITEM_PATH.fullmatch(asset)
    if not match:
        raise ValueError(f'{asset}: needs the form settings/itemflav/name.rpak with a-z, 0-9, _ and / only')
    return match[1].replace('/', '_')


def said(unique_id):
    return f'SAID{unique_id:011d}'


def references(fields):
    """(top level field, value) of every asset reference, nested arrays included."""
    for field in fields:
        if field['type'] in ARRAYS:
            for row in field['value']:
                for _, value in references(row):
                    yield field['name'], value
        elif field['type'] in REFERENCES and field['value']:
            yield field['name'], field['value']


def blank(layout):
    """Zero value of one layout field."""
    kind = layout['type']
    if kind in ARRAYS:
        count = layout['layout']['array_count'] if kind == 'fixed_array' else 0
        return [blank_row(layout['layout']) for _ in range(count)]
    zero = {'bool': False, 'int32': 0, 'float': 0.0, 'float2': [0.0] * 2, 'float3': [0.0] * 3}
    if kind in zero:
        return zero[kind]
    if kind == 'string' or kind in REFERENCES:
        return ''
    raise ValueError(f'{layout["name"]}: unknown layout field type {kind}')


def blank_row(layout):
    return [{'name': f['name'], 'type': f['type'], 'value': blank(f)} for f in layout['fields']]


def typed(layout, value):
    """Plain JSON checked against a layout field, in the form the structured document uses."""
    kind, name = layout['type'], layout['name']
    if kind not in ARRAYS:
        if not documents._valid(kind, value):
            raise ValueError(f'{name} needs a {kind} value, found {value!r}')
        return value
    if not isinstance(value, list):
        raise ValueError(f'{name} needs a list')
    child = layout['layout']
    if kind == 'fixed_array' and len(value) != child['array_count']:
        raise ValueError(f'{name} needs {child["array_count"]} entries, found {len(value)}')
    result = []
    for entry in value:
        if not isinstance(entry, dict):
            if len(child['fields']) != 1:
                raise ValueError(f'{name} entries need named fields: ' + ', '.join(f['name'] for f in child['fields']))
            entry = {child['fields'][0]['name']: entry}
        row = blank_row(child)
        put(row, child, entry, name)
        result.append(row)
    return result


def put(rows, layout, changes, owner):
    """Set fields by name. A layout may list a name twice; every occurrence gets the value."""
    for name, value in changes.items():
        found = [i for i, f in enumerate(layout['fields']) if f['name'] == name]
        if not found:
            raise ValueError(f'{owner} has no field {name}. Fields: ' + ', '.join(f['name'] for f in layout['fields']))
        for index in found:
            rows[index]['value'] = typed(layout['fields'][index], value)


def replaced(value, old, new):
    if isinstance(value, str):
        return re.sub(rf'(?<![A-Za-z0-9_]){re.escape(old)}(?![A-Za-z0-9])', lambda _: new, value)
    return value


def rename(fields, pairs):
    for field in fields:
        if field['type'] in ARRAYS:
            for row in field['value']:
                rename(row, pairs)
        elif field['type'] == 'string':
            for old, new in pairs:
                field['value'] = replaced(field['value'], old, new)


class Catalog:
    """Every settings asset and layout of an export folder."""

    def __init__(self, exported):
        self.assets, self.layouts, self.types = {}, {}, {}
        for document in exported:
            if document['asset_type'] == 'stlt':
                self.layouts[key_of(document['name'])] = document
                continue
            self.assets[key_of(document['name'])] = document
            if kind := self.kind(document):
                self.types.setdefault(kind, []).append(document)

    @classmethod
    def load(cls, folder):
        if not Path(folder).is_dir():
            raise ValueError(f'Export folder not found: {folder}')
        found = cls(d for _, d in documents.scan(folder))
        if not found.assets:
            raise ValueError(f'No structured settings exports in {folder}')
        return found

    @staticmethod
    def kind(document):
        return value_of(document, 'itemType') if document['asset_type'] == 'stgs' else None

    @staticmethod
    def group(document):
        """Documents compared with each other: same item type, else same layout."""
        return Catalog.kind(document) or document['data']['layout']['name']

    def get(self, asset):
        return self.assets.get(key_of(asset))

    def layout_for(self, kind):
        """(guid, layout) of an item type, from an item of that type or from its layout asset."""
        if self.types.get(kind):
            data = self.types[kind][0]['data']
            return data['layout_guid'], data['layout']
        for document in self.layouts.values():
            match = TYPE_LAYOUT.search(document['name'].replace('\\', '/'))
            if match and match[1] == kind:
                return document['guid'], document['data']
        raise ValueError(f'No layout for item type {kind} in the exports. Found: ' + ', '.join(sorted(self.known_types())))

    def known_types(self):
        named = (TYPE_LAYOUT.search(d['name'].replace('\\', '/')) for d in self.layouts.values())
        return set(self.types) | {m[1] for m in named if m}

    def placements(self):
        """{item type: Counter of (parent group, field)} for every item reference held by another settings asset."""
        found = {}
        for document in self.assets.values():
            for field, value in references(document['data']['fields']):
                target = self.get(value)
                if target is not None and (kind := self.kind(target)):
                    found.setdefault(kind, Counter())[self.group(document), field] += 1
        return found


def learned(siblings):
    """Values that every item of a type shares once its own path and reference are taken out."""
    common = None
    for document in siblings:
        name = document['name'].replace('\\', '/').casefold()
        try:
            ref = item_ref(name)
        except ValueError:
            continue
        fields = copy.deepcopy(document['data']['fields'])
        rename(fields, ((document['name'], '{asset}'), (ref, '{ref}')))
        values = {(i, f['name']): f['value'] for i, f in enumerate(fields)}
        common = values if common is None else {k: v for k, v in common.items() if values.get(k) == v}
    return common or {}


def new_item(catalog, item, members):
    """Structured document of one new item, without its uniqueId."""
    asset = item['asset']
    ref = item_ref(asset)
    if item.get('template'):
        source = catalog.get(item['template'])
        if source is None:
            raise ValueError(f'{asset}: template is not in the exports: {item["template"]}')
        kind = catalog.kind(source)
        if not kind:
            raise ValueError(f'{asset}: template is not an item: {item["template"]}')
        if source['data'].get('mod_name_count') or source['data'].get('mod_value_count'):
            raise ValueError(f'{asset}: template has modifier records, which the export does not carry: {item["template"]}')
        document = copy.deepcopy(source)
        rename(document['data']['fields'], ((source['name'], asset), (item_ref(source['name'].casefold()), ref)))
    else:
        kind = item.get('type')
        if not kind:
            raise ValueError(f'{asset}: needs a template or a type')
        guid, layout = catalog.layout_for(kind)
        fields = blank_row(layout)
        for (index, _), value in learned(catalog.types.get(kind, [])).items():
            fields[index]['value'] = value
        rename(fields, (('{asset}', asset), ('{ref}', ref)))
        for field in fields:
            if field['type'] == 'string':
                field['value'] = field['value'].replace('{asset}', asset).replace('{ref}', ref)
        document = {
            'schema': documents.SCHEMA, 'asset_type': 'stgs', 'version': 1, 'guid': '', 'name': asset,
            'data': {
                'layout_guid': guid, 'layout': copy.deepcopy(layout), 'value_bytes': layout['stride'], 'uniqueId': 0,
                '$modFlags': 0, 'mod_name_count': 0, 'mod_value_count': 0, 'fields': fields,
            },
        }
    document['name'] = asset
    document['guid'] = asset_guid(asset)
    layout, changes = document['data']['layout'], dict(item.get('set', {}))
    names = {f['name'] for f in layout['fields']}
    own = {'assetName': asset, 'itemType': kind}
    # Items the store backend does not know must not ask it for ownership.
    if 'NONE' in members.get('grxMode', ()):
        own['grxMode'] = 'NONE'
    put(document['data']['fields'], layout, {k: v for k, v in own.items() if k in names} | changes, asset)
    if value_of(document, 'itemType') != kind:
        raise ValueError(f'{asset}: itemType follows the template or type and cannot be set')
    return document


def asset_guid(name):
    from resource_model.identity import asset_guid as native_guid

    return f'{native_guid(name):016x}'


def unique_id(asset, used):
    """Same path, same id, unless another item has it."""
    value = int.from_bytes(hashlib.sha256(asset.encode()).digest()[:8], 'little') % UNIQUE_ID_LIMIT
    while value + 1 in used:
        value = (value + 1) % UNIQUE_ID_LIMIT
    return value + 1


def held(rows):
    """Comparable form of an array row."""
    return json.dumps(documents.values(rows), sort_keys=True).casefold()


def attach(document, field, asset):
    """Append an item to an array of its parent. The first entry stays: script uses it as the default."""
    layout = next((f for f in document['data']['layout']['fields'] if f['name'] == field), None)
    if layout is None or layout['type'] != 'dynamic_array':
        choices = [f['name'] for f in document['data']['layout']['fields'] if f['type'] == 'dynamic_array']
        raise ValueError(f'{document["name"]} has no list {field}. Lists: ' + ', '.join(choices))
    slots = [f['name'] for f in layout['layout']['fields'] if f['type'] in REFERENCES]
    if len(slots) != 1:
        raise ValueError(f'{document["name"]} {field}: entries have {len(slots)} asset fields, so set the list itself')
    rows = rows_of(document, field)[0]['value']
    if any(key_of(value) == key_of(asset) for row in rows for _, value in references(row)):
        return False
    rows += typed(layout, [{slots[0]: asset}])
    return True


def merge_lists(document, other, label):
    """Add list entries another mod's version of the same asset has. Returns warnings."""
    if other['data']['layout_guid'] != document['data']['layout_guid']:
        raise ValueError(f'{document["name"]}: {label} uses another layout')
    differs = []
    for mine, theirs in zip(document['data']['fields'], other['data']['fields']):
        if mine['type'] == 'dynamic_array':
            present = {held(row) for row in mine['value']}
            mine['value'] += [copy.deepcopy(row) for row in theirs['value'] if held(row) not in present]
        elif mine['value'] != theirs['value']:
            differs.append(mine['name'])
    return [f'{document["name"]}: kept the base value over {label} for ' + ', '.join(differs)] if differs else []


def check_item(document, catalog, created, members, siblings):
    """(problems, warnings) of a new item against the scripts and the shipped items of its type."""
    name, problems, warnings = document['name'], [], []
    fields = document['data']['fields']
    for field in fields:
        allowed = members.get(field['name'])
        if allowed and field['type'] == 'string' and field['value'] not in allowed:
            if not any(value_of(s, field['name']) == field['value'] for s in siblings) or field['name'] == 'itemType':
                problems.append(f'{name}: {field["name"]} {field["value"]!r} is not one of ' + ', '.join(sorted(allowed)))
    seen = {}
    for sibling in siblings:
        for field, value in references(sibling['data']['fields']):
            if (target := catalog.get(value)) is not None:
                seen.setdefault(field, set()).add(catalog.group(target))
    for field, value in references(fields):
        target = created.get(key_of(value)) or catalog.get(value)
        if target is not None:
            if field in seen and catalog.group(target) not in seen[field]:
                problems.append(f'{name}: {field} holds {", ".join(sorted(seen[field]))}, found {catalog.group(target)}')
        elif key_of(value).startswith(ITEM_PREFIX):
            problems.append(f'{name}: {field} needs an item that is not in the exports or the spec: {value}')
        elif key_of(value).startswith('settings/'):
            warnings.append(f'{name}: {field} settings asset is not in the exports: {value}')
    for field in fields:
        if field['type'] != 'dynamic_array' or not siblings or field['name'] not in seen:
            continue
        lists = [value_of(s, field['name'], []) for s in siblings]
        if not all(lists):
            continue
        first = {held(rows[0]) for rows in lists}
        if not field['value']:
            problems.append(f'{name}: {field["name"]} is empty, every shipped {catalog.kind(document)} has entries')
        elif len(lists) > 1 and len(first) == 1 and held(field['value'][0]) not in first:
            problems.append(f'{name}: {field["name"]} must start with the entry every shipped {catalog.kind(document)} starts with')
    return problems, warnings


# ---------------------------------------------------------------- scripts

TOKEN = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|//[^\n]*|/\*.*?\*/', re.DOTALL)
BRACE = re.compile(r'[{}]')


def mask(text, strings=False):
    """Text of the same length with comments blanked, and string contents too when asked."""

    def hide(match):
        token = match[0]
        if token[0] in '"\'' and not strings:
            return token
        return re.sub(r'[^\n]', ' ', token)

    return TOKEN.sub(hide, text)


def functions(text):
    """[(name, body start, closing brace)] of the named functions."""
    code, found = mask(text, True), []
    for match in re.finditer(r'\bfunction\s+(\w+)\s*\([^{}]*?\)\s*\{', code):
        depth = 0
        for brace in BRACE.finditer(code, match.end() - 1):
            depth += 1 if brace[0] == '{' else -1
            if not depth:
                found.append((match[1], match.end(), brace.start()))
                break
    return found


def array_spans(text):
    """{name: (start, end)} of the contents of every array<asset> literal."""
    code, found = mask(text), {}
    for match in re.finditer(r'\barray\s*<\s*asset\s*>\s*(\w+)\s*=\s*\[', code):
        end = code.find(']', match.end())
        if end >= 0:
            found[match[1]] = (match.end(), end)
    return found


def added_in_code(name):
    return re.compile(rf'\b{re.escape(name)}\s*\.\s*append\(\s*\$"([^"]*)"\s*\)')


ROOT_CALL = re.compile(rf'\b{REGISTER}\(\s*\$"([^"]*)"\s*\)')


def list_entries(text):
    """{list name: [assets]}; literals of the generated root function are listed under its name."""
    code, found = mask(text), {}
    for name, (start, end) in array_spans(text).items():
        found[name] = [a for a in re.findall(r'\$"([^"]*)"', code[start:end]) + added_in_code(name).findall(code) if a]
    for name, start, end in functions(text):
        if name == ROOT_FUNCTION:
            found[name] = ROOT_CALL.findall(code[start:end])
    return found


def rebuilder(text, name):
    """The function that clears a list and fills it again, or None."""
    code = mask(text, True)
    for function in functions(text):
        if re.search(rf'\b{re.escape(name)}\s*\.\s*clear\s*\(', code[function[1] : function[2]]):
            return function
    return None


def newline(text):
    return '\r\n' if '\r\n' in text else '\n'


def insert(text, at, lines):
    """Insert whole lines before the line of a closing bracket."""
    eol = newline(text)
    start = text.rfind('\n', 0, at) + 1
    block = ''.join(line + eol for line in lines)
    return text[:start] + block + text[start:] if not text[start:at].strip() else text[:at] + eol + block + text[at:]


def add_to_list(text, name, assets):
    """Text with assets added to a list, in the place that survives the script's own rebuild of it."""
    present = {key_of(a) for a in list_entries(text).get(name, ())}
    assets = [a for a in dict.fromkeys(assets) if key_of(a) not in present]
    if not assets:
        return text
    if name == ROOT_FUNCTION:
        return add_roots(text, assets)
    if function := rebuilder(text, name):
        return insert(text, function[2], [f'\t{name}.append( $"{a}" )' for a in assets])
    return insert(text, array_spans(text)[name][1], [f'\t$"{a}",' for a in assets])


def add_roots(text, assets):
    """Register items that no list or parent holds. Callbacks added by a mod init are lost when sh_items resets its
    state, so the callback is added by the function that rebuilds a root list during registration."""
    calls = [f'\t{REGISTER}( $"{a}" )' for a in assets]
    own = next((f for f in functions(text) if f[0] == ROOT_FUNCTION), None)
    if own:
        return insert(text, own[2], calls)
    host = next((f for f in (rebuilder(text, name) for name in array_spans(text)) if f), None)
    if host is None:
        raise ValueError('No script function rebuilds a root item list, so there is no place to register: ' + ', '.join(assets))
    text = insert(text, host[2], [f'\tAddCallback_RegisterRootItemFlavors( {ROOT_FUNCTION} )'])
    eol = newline(text)
    return text.rstrip() + eol * 2 + eol.join([f'void function {ROOT_FUNCTION}()', '{', *calls, '}']) + eol


def skeleton(text):
    """Script without its list entries, to see whether two versions differ in anything else."""
    spans = sorted(array_spans(text).values(), reverse=True)
    code = mask(text)
    for start, end in spans:
        code = code[:start] + code[end:]
    for name in array_spans(text):
        code = added_in_code(name).sub('', code)
    return ''.join(code.split())


def merge_script(base, stock, others, additions):
    """Base script plus what the other versions add to stock, plus new entries. others: [(label, text)]."""
    text, warnings, before = base, [], {k: set(map(key_of, v)) for k, v in list_entries(stock).items()}
    for label, other in others:
        for name, entries in list_entries(other).items():
            new = [a for a in entries if key_of(a) not in before.get(name, ())]
            if new and name not in list_entries(text) and name != ROOT_FUNCTION:
                warnings.append(f'{label}: list {name} is not in the script that wins, not merged')
            elif new:
                text = add_to_list(text, name, new)
        if skeleton(other) not in (skeleton(stock), skeleton(base)):
            warnings.append(f'{label}: changes outside the item lists were not merged')
    for name, assets in additions.items():
        text = add_to_list(text, name, assets)
    return text, warnings


def enum_members(texts):
    """{enum: members} of every script enum."""
    found = {}
    for text in texts:
        for match in re.finditer(r'\benum\s+(\w+)\s*\{([^}]*)\}', mask(text, True)):
            body = re.sub(r'(?m)^\s*#.*$', '', match[2])
            found.setdefault(match[1], set()).update(re.findall(r'(\w+)\s*(?:=[^,\n]*)?(?:,|\n|$)', body))
    return found


def field_members(texts):
    """{settings field: names the scripts accept}, from the scripts' own lookups of a field value in an enum."""
    texts = list(texts)
    enums, found = enum_members(texts), {}
    read = r'GetGlobalSettingsString\(.*?,\s*"(\w+)"\s*\)'
    for text in texts:
        if 'GetGlobalSettingsString' not in text:
            continue
        code = mask(text)
        pairs = [(m[2], m[1]) for m in re.finditer(rf'\b(e[A-Z]\w*)\[\s*{read}\s*\]', code)]
        for _, start, end in functions(text):
            body = code[start:end]
            for match in re.finditer(rf'\bstring\s+(\w+)\s*=\s*{read}', body):
                rest = body[match.end() :]
                used = re.findall(rf'\b{match[1]}\s+in\s+(e[A-Z]\w*)|\b(e[A-Z]\w*)\[\s*{match[1]}\s*\]', rest)
                pairs += [(match[2], a or b) for a, b in used]
        for field, enum in pairs:
            if enum in enums:
                found.setdefault(field, set()).update(enums[enum])
    return found


def root_lists(texts):
    """{list name: file} of the asset lists whose entries the scripts register as items. texts: {file: text}."""
    registered = set()
    for text in texts.values():
        if REGISTER not in text:
            continue
        code = mask(text, True)
        for _, start, end in functions(text):
            for match in re.finditer(r'\bforeach\s*\(\s*asset\s+(\w+)\s+in\s+(\w+)\s*\)', code[start:end]):
                if re.search(rf'\b{REGISTER}\(\s*{match[1]}\s*\)', code[start + match.end() : end]):
                    registered.add(match[2])
    return {name: file for file, text in texts.items() if 'array' in text for name in array_spans(text) if name in registered}


# ---------------------------------------------------------------- persistence definition

PDEF_BLOCK = re.compile(r'\s*\$(ENUM|STRUCT)_START\s+(\w+)')


def pdef_blocks(lines):
    """[(kind, name, first line, end line)]"""
    found, current = [], None
    for index, line in enumerate(lines):
        if match := PDEF_BLOCK.match(line):
            current = (match[1], match[2], index + 1)
        elif current and re.match(rf'\s*\${current[0]}_END\b', line):
            found.append((*current, index))
            current = None
    return found


def pdef_rows(lines):
    return [row for row in (line.split('//')[0].strip() for line in lines) if row]


def pdef_append(text, additions):
    """Append rows to blocks. additions: {(kind, name): [rows]}. Saved enum values are positions, so nothing moves."""
    lines, eol = text.splitlines(keepends=True), newline(text)
    for kind, name, start, end in reversed(pdef_blocks(lines)):
        present = pdef_rows(lines[start:end])
        rows = [r for r in dict.fromkeys(additions.get((kind, name), ())) if r not in present]
        if kind == 'ENUM' and rows and len(present) + len(rows) > PDEF_ENUM_ENTRIES:
            raise ValueError(f'{name} would have {len(present) + len(rows)} entries, the engine allows {PDEF_ENUM_ENTRIES}')
        lines[end:end] = [f'\t{row}{eol}' for row in rows]
    return ''.join(lines)


def pdef_like(text, like, new):
    """Rows a new item needs: a copy of every row that names a shipped item."""
    lines, found = text.splitlines(), {}
    for kind, name, start, end in pdef_blocks(lines):
        if rows := [row.replace(like, new) for row in pdef_rows(lines[start:end]) if like in row]:
            found[kind, name] = rows
    return found


def merge_pdef(base, stock, others):
    lines, known, warnings = stock.splitlines(), {}, []
    for kind, name, start, end in pdef_blocks(lines):
        known[kind, name] = pdef_rows(lines[start:end])
    for label, other in others:
        rows, additions = other.splitlines(), {}
        for kind, name, start, end in pdef_blocks(rows):
            if (kind, name) not in known:
                warnings.append(f'{label}: persistence block {name} was not merged')
                continue
            additions[kind, name] = [r for r in pdef_rows(rows[start:end]) if r not in known[kind, name]]
        base = pdef_append(base, additions)
    return base, warnings


# ---------------------------------------------------------------- game install


def decode(path):
    # Bytes that are not UTF-8 are carried through unchanged.
    return Path(path).read_bytes().decode('utf-8', 'surrogateescape')


class Game:
    """Scripts and persistence files of an install as the game sees them. Read only."""

    def __init__(self, folder, own_id=None):
        import universal_redeploy as redeploy

        self.root = redeploy.game_root(folder)
        self.default_priority = redeploy.OVERRIDES['default_priority']
        self.priority_key = redeploy.OVERRIDES['priority_key']
        self.directory = redeploy.OVERRIDES['dir']
        values = set(redeploy.OVERRIDES['status_values'])
        self.mods = []
        for mod in redeploy.scan(self.root, files=True)['mods']:
            files = {
                row['path'][len(self.directory) + 1 :].casefold(): Path(mod['path']) / row['path']
                for row in mod['files'] if row['scope'] == 'override'
            }
            active = mod['status_value'] in values and mod['override_priority'] is not None
            if files and active and mod['id'].casefold() != (own_id or '').casefold():
                self.mods.append((mod['override_priority'], mod['id'], files))
        self.mods.sort(key=lambda m: (m[0], m[1].casefold()))

    def versions(self, relative):
        """[(mod id, priority, text)] of the enabled overrides of a file, winner last."""
        return [(i, p, decode(f[relative.casefold()])) for p, i, f in self.mods if relative.casefold() in f]

    def scripts(self):
        """{path below the search root: (stock text or None, text in effect)}"""
        found = {}
        folder = self.root / STOCK_SCRIPTS
        if not folder.is_dir():
            raise ValueError(f'Game scripts not found: {folder}')
        for path in sorted(folder.rglob('*')):
            if path.suffix in ('.nut', '.gnut'):
                text = decode(path)
                found[f'{SCRIPTS}/{path.relative_to(folder).as_posix()}'] = (text, text)
        for _, _, files in self.mods:
            for relative, path in files.items():
                if relative.startswith(SCRIPTS + '/') and path.suffix in ('.nut', '.gnut'):
                    name = next((n for n in found if n.casefold() == relative), relative)
                    found[name] = (found.get(name, (None,))[0], decode(path))
        return found

    def persistence(self):
        """{path below the game root: stock text}"""
        return {p.relative_to(self.root).as_posix(): decode(p) for p in sorted(self.root.glob('cfg/server/*.pdef'))}


def combine(game, relative, stock, merge, extra):
    """(text, warnings, priority needed) of a stock file with every enabled override and new content."""
    versions = game.versions(relative)
    base = versions[-1][2] if versions else stock
    text, warnings = merge(base, stock, [(label, body) for label, _, body in versions[:-1]], extra)
    return text, warnings, versions[-1][1] + 1 if versions else game.default_priority


# ---------------------------------------------------------------- build


def tokens_of(document):
    found = []

    def walk(fields):
        for field in fields:
            if field['type'] in ARRAYS:
                for row in field['value']:
                    walk(row)
            elif field['type'] == 'string' and re.fullmatch(r'#\w+', field['value']):
                found.append(field['value'][1:])

    walk(document['data']['fields'])
    return found


def build(spec, catalog, game, *, others=(), previous=None):
    """Plan of the mod: {assets, files, report}. others: [(label, Catalog)] with other mods' versions of parents."""
    import universal_mod_files as modfiles

    if spec.get('schema') != SPEC_SCHEMA:
        raise ValueError(f'Not an item spec (schema {SPEC_SCHEMA})')
    if not spec.get('items'):
        raise ValueError('The spec has no items')
    scripts = game.scripts()
    current = {name: text for name, (_, text) in scripts.items()}
    members = field_members(current.values())
    problems, warnings, created, ids = [], [], {}, {}
    used, refs = {}, {}
    for source in (catalog, *(c for _, c in others)):
        for document in source.assets.values():
            name = document['name'].replace('\\', '/').casefold()
            if document['data'].get('uniqueId'):
                used[document['data']['uniqueId']] = key_of(name)
            if ITEM_PATH.fullmatch(name):
                refs[item_ref(name)] = key_of(name)
    kept = {key_of(i['asset']): i['uniqueId'] for i in (previous or {}).get('items', ())}
    for item in spec['items']:
        key, ref = key_of(item['asset']), item_ref(item['asset'])
        if key in created or refs.get(ref, key) != key:
            raise ValueError(f'{item["asset"]}: the name {ref} is already used by {refs.get(ref, key)}')
        if catalog.get(key):
            raise ValueError(f'{item["asset"]}: a shipped item has this path')
        refs[ref] = key
        created[key] = new_item(catalog, item, members)
    # Fixed ids first, so a derived id never takes one.
    for item in sorted(spec['items'], key=lambda i: not (i.get('uniqueId') or kept.get(key_of(i['asset'])))):
        key = key_of(item['asset'])
        value = item.get('uniqueId') or kept.get(key) or unique_id(item['asset'], used)
        if type(value) is not int or not 0 < value <= UNIQUE_ID_LIMIT:
            raise ValueError(f'{item["asset"]}: uniqueId must be from 1 to {UNIQUE_ID_LIMIT}')
        if used.get(value, key) != key:
            raise ValueError(f'{item["asset"]}: uniqueId {value} is used by {used[value]}')
        used[value] = key
        ids[key] = created[key]['data']['uniqueId'] = value

    lists = root_lists(current)
    list_types = {}
    for name, file in lists.items():
        for asset in list_entries(current[file]).get(name, ()):
            if (known := catalog.get(asset)) is not None and catalog.kind(known):
                list_types.setdefault(catalog.kind(known), Counter())[name] += 1
    parents, placements, roots, placed = {}, catalog.placements(), {}, {}
    for item in spec['items']:
        for place in item.get('attach', ()):
            parent = key_of(place['parent'])
            document = created.get(parent) or parents.get(parent)
            if document is None:
                if catalog.get(parent) is None:
                    raise ValueError(f'{item["asset"]}: parent is not in the exports or the spec: {place["parent"]}')
                document = parents[parent] = copy.deepcopy(catalog.get(parent))
                if document['data'].get('mod_name_count') or document['data'].get('mod_value_count'):
                    raise ValueError(f'{document["name"]}: has modifier records, which the export does not carry')
                for label, other in others:
                    if other.get(parent):
                        warnings += merge_lists(document, other.get(parent), label)
            attach(document, place['field'], item['asset'])
            placed.setdefault(key_of(item['asset']), []).append(f'{document["name"]} {place["field"]}')
    inside = {key_of(v): d['name'] for d in created.values() for _, v in references(d['data']['fields'])}
    for item in spec['items']:
        key = key_of(item['asset'])
        kind = catalog.kind(created[key])
        if key in inside:
            placed.setdefault(key, [inside[key]])
        if key in placed and not item.get('root'):
            continue
        if kind in list_types:
            name = list_types[kind].most_common(1)[0][0]
        elif item.get('root') or not placements.get(kind):
            name = ROOT_FUNCTION
        else:
            choices = [f'{parent} {field}' for (parent, field), _ in placements[kind].most_common()]
            problems.append(f'{item["asset"]}: needs attach, a {kind} is listed by its parent: ' + ', '.join(choices))
            continue
        roots.setdefault(name, []).append(item['asset'])
        placed.setdefault(key, []).append(name)

    for document in created.values():
        siblings = [d for d in catalog.types.get(catalog.kind(document), []) if d['name'] != document['name']]
        found = check_item(document, catalog, created, members, siblings)
        problems += found[0]
        warnings += found[1]

    files, priority = {}, game.default_priority
    by_file = {}
    for name, assets in roots.items():
        file = lists.get(name)
        if name == ROOT_FUNCTION:
            file = next((f for f in dict.fromkeys(lists.values()) if any(rebuilder(current[f], n) for n in array_spans(current[f]))), None)
            if file is None:
                problems.append('No installed script rebuilds a root item list, so these cannot be registered: ' + ', '.join(assets))
                continue
        by_file.setdefault(file, {})[name] = assets
    for file, additions in by_file.items():
        stock = scripts[file][0] if scripts[file][0] is not None else current[file]
        text, notes, needed = combine(game, file, stock, merge_script, additions)
        files[f'{game.directory}/{file}'] = text
        warnings += notes
        priority = max(priority, needed)

    for path, stock in game.persistence().items():
        additions = {}
        for item in spec['items']:
            document = created[key_of(item['asset'])]
            models = catalog.types.get(catalog.kind(document), [])
            if item.get('template'):
                models = [catalog.get(item['template']), *models]
            like = next((said(m['data']['uniqueId']) for m in models if said(m['data']['uniqueId']) in stock), None)
            if like:
                for block, rows in pdef_like(stock, like, said(document['data']['uniqueId'])).items():
                    additions.setdefault(block, []).extend(rows)
        if additions:

            def merge(base, stock, others, extra):
                text, notes = merge_pdef(base, stock, others)
                return pdef_append(text, extra), notes

            text, notes, needed = combine(game, path, stock, merge, additions)
            files[f'{game.directory}/{path}'] = text
            warnings += notes
            priority = max(priority, needed)

    texts = {}
    for item in spec['items']:
        document, ref = created[key_of(item['asset'])], item_ref(item['asset'])
        own = [t for t in tokens_of(document) if replaced(t, ref, '') != t]
        for name, text in item.get('text', {}).items():
            token, suffixed = name.lstrip('#'), f'{ref}_{name}'
            if not name.startswith('#') and token not in own:
                token = next((t for t in own if t.endswith('_' + name)), suffixed) if suffixed not in own else suffixed
            texts[token] = text
        if missing := [t for t in own if t not in texts]:
            warnings.append(f'{item["asset"]}: no text for ' + ', '.join(missing))
    mod = dict(spec.get('mod', {}))
    localization = f'resource/{modfiles.normalized_mod_id(mod.get("id", "")).lower()}_{spec.get("language", "english")}.txt'
    if texts:
        files[localization] = modfiles.localization_text(texts, spec.get('language', 'english'))
    if any(f.startswith(game.directory + '/') for f in files):
        mod[game.priority_key] = max(priority, int(mod.get(game.priority_key, priority)))
    files['mod.vdf'] = modfiles.mod_vdf(mod, localization_files=[localization] if texts else ())
    report = {
        'schema': MANIFEST_SCHEMA,
        'mod': mod.get('id'),
        'items': [
            {
                'asset': d['name'], 'type': catalog.kind(d), 'ref': item_ref(d['name']), 'guid': d['guid'],
                'uniqueId': ids[k], 'registered_by': placed.get(k, []),
                'uses': sorted({v for _, v in references(d['data']['fields']) if not key_of(v).startswith(ITEM_PREFIX)}),
            }
            for k, d in created.items()
        ],
        'changed_parents': [d['name'] for d in parents.values()],
        'requires_plugins': ['core_script_overrides'] if any(f.startswith(game.directory + '/') for f in files) else [],
        'problems': problems,
        'warnings': list(dict.fromkeys(warnings)),
    }
    return {'assets': [*created.values(), *parents.values()], 'files': files, 'report': report}


def outputs(plan):
    """{path below the output folder: text}. assets/ goes to RePackage, mod/ to the game's mods folder."""
    found = {f'assets/{d["name"]}.structured.json': json.dumps(d, indent=2, ensure_ascii=False) + '\n' for d in plan['assets']}
    return found | {f'mod/{name}': text for name, text in plan['files'].items()}


def write(plan, out):
    """Write a plan. An existing folder must hold an earlier build; only files that build listed are removed."""
    import universal_mod_files as modfiles

    out = Path(out).resolve()
    previous = read_manifest(out)
    if out.exists() and any(out.iterdir()) and previous is None:
        raise ValueError(f'Output folder is not empty and has no {MANIFEST}: {out}')
    files = outputs(plan)
    for name in (previous or {}).get('files', ()):
        target = (out / name).resolve()
        if name not in files and target.is_relative_to(out) and target.is_file():
            target.unlink()
    for name, text in files.items():
        target = (out / name).resolve()
        if not target.is_relative_to(out):
            raise ValueError(f'File leaves the output folder: {name}')
        target.parent.mkdir(parents=True, exist_ok=True)
        inner = name.removeprefix('mod/')
        stock_text = inner == name or not inner.startswith('resource/')
        target.write_bytes(text.encode('utf-8', 'surrogateescape') if stock_text else modfiles.file_bytes(inner, text))
    report = plan['report'] | {'files': sorted(files)}
    (out / MANIFEST).write_bytes((json.dumps(report, indent=2, ensure_ascii=False) + '\n').encode())
    return report


def read_manifest(out):
    path = Path(out) / MANIFEST
    if not path.is_file():
        return None
    data = json.loads(path.read_text(encoding='utf-8'))
    if data.get('schema') != MANIFEST_SCHEMA:
        raise ValueError(f'Not an item manifest: {path}')
    return data


# ---------------------------------------------------------------- starting points


def types(catalog, game=None):
    """Every type in the exports with its fields, item count and the places that list its items."""
    placements = catalog.placements()
    members = field_members(text for _, text in game.scripts().values()) if game else {}
    rows = {}
    for kind in sorted(catalog.known_types()):
        _, layout = catalog.layout_for(kind)
        rows[kind] = {
            'items': len(catalog.types.get(kind, ())),
            'fields': [
                {'name': f['name'], 'type': f['type']} | ({'values': sorted(members[f['name']])} if f['name'] in members else {})
                for f in layout['fields']
            ],
            'parents': [
                {'parent': parent, 'field': field, 'uses': count}
                for (parent, field), count in placements.get(kind, Counter()).most_common()
            ],
        } | ({'accepted_by_scripts': kind in members['itemType']} if 'itemType' in members else {})
    return {'schema': 'rut-item-types-v1', 'types': rows}


def starter(catalog, template, asset):
    """Spec for a new item with new copies of what only its template uses: for a legend its abilities and the first
    owned entry of every cosmetic list. Entries that other items share stay."""
    source = catalog.get(template)
    if source is None or not catalog.kind(source):
        raise ValueError(f'Template item is not in the exports: {template}')
    old, new = item_ref(source['name'].casefold()), item_ref(asset)
    users = Counter()
    for document in catalog.assets.values():
        users.update({key_of(v) for _, v in references(document['data']['fields'])})
    old_leaf, new_leaf = (ITEM_PATH.fullmatch(a.casefold())[1].rsplit('/', 1)[-1] for a in (source['name'], asset))
    items, change, taken = [], {}, {key_of(asset)}

    def clone(value):
        inner = value.replace('\\', '/').casefold().removeprefix(ITEM_PREFIX).removesuffix('.rpak')
        renamed = re.sub(rf'(?<![a-z0-9]){re.escape(old_leaf)}(?![a-z0-9])', new_leaf, inner)
        path = f'{ITEM_PREFIX}{renamed if renamed != inner else inner + "_" + new_leaf}.rpak'
        while key_of(path) in taken or catalog.get(path):
            path = path.removesuffix('.rpak') + '_new.rpak'
        taken.add(key_of(path))
        items.append({'asset': path, 'template': value, 'set': {}, 'text': {}})
        return path

    def owned(value):
        target = catalog.get(value)
        return target is not None and catalog.kind(target) and users[key_of(value)] == 1

    for field in source['data']['fields']:
        if field['type'] in REFERENCES and field['value'] and owned(field['value']):
            change[field['name']] = clone(field['value'])
        elif field['type'] == 'dynamic_array' and any(owned(v) for row in field['value'] for _, v in references(row)):
            rows, done = [], False
            for row in field['value']:
                mine = [v for _, v in references(row) if owned(v)]
                if mine and done:
                    continue
                plain = documents.values(row)
                if mine:
                    done = True
                    plain = {k: clone(v) if v in mine else v for k, v in plain.items()}
                rows.append(plain)
            change[field['name']] = rows
    head = {'asset': asset, 'template': source['name'], 'set': change, 'text': {}}
    return {
        'schema': SPEC_SCHEMA,
        'mod': {'name': new, 'id': '', 'author': '', 'description': f'New {catalog.kind(source)} from {old}', 'version': '1.0.0'},
        'items': [head, *items],
    }


# ---------------------------------------------------------------- command line


def main(argv=None):
    parser = argparse.ArgumentParser(prog='item-flavors', description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest='command', required=True)
    for name, text in (
        ('types', 'List item types, their fields and where their items are listed'),
        ('spec', 'Write a starting spec from a shipped item, with its own abilities and cosmetics'),
        ('check', 'Report what a spec would make and its problems'),
        ('build', 'Write settings documents and the mod folder of a spec'),
    ):
        one = commands.add_parser(name, help=text)
        if name in ('check', 'build'):
            one.add_argument('spec')
        one.add_argument('--exports', required=True, help='Folder with structured stgs and stlt exports of the game')
        if name != 'spec':
            one.add_argument('--game', help='Game folder, found from RUT settings when omitted')
        if name in ('check', 'build'):
            one.add_argument('--other', action='append', default=[], metavar='FOLDER', help="Exports of another mod's settings to keep")
        if name == 'spec':
            one.add_argument('--template', required=True)
            one.add_argument('--asset', required=True)
        one.add_argument('--out', required=name in ('spec', 'build'))
    args = parser.parse_args(argv)
    try:
        catalog = Catalog.load(args.exports)
        if args.command == 'types':
            result = types(catalog, Game(args.game))
        elif args.command == 'spec':
            result = starter(catalog, args.template, args.asset)
        else:
            spec = json.loads(Path(args.spec).read_text(encoding='utf-8-sig'))
            others = [(folder, Catalog.load(folder)) for folder in args.other]
            previous = read_manifest(args.out) if args.out else None
            plan = build(spec, catalog, Game(args.game, spec.get('mod', {}).get('id')), others=others, previous=previous)
            result = plan['report']
            if args.command == 'build' and not result['problems']:
                result = write(plan, args.out)
            print(json.dumps(result, indent=2, ensure_ascii=False))
            return 1 if result['problems'] else 0
    except (OSError, ValueError, KeyError) as error:
        print(json.dumps({'passed': False, 'error': f'{type(error).__name__}: {error}'}, ensure_ascii=False), file=sys.stderr)
        return 2
    text = json.dumps(result, indent=2, ensure_ascii=False) + '\n'
    if args.out:
        Path(args.out).write_bytes(text.encode())
    else:
        print(text, end='')
    return 0


if __name__ == '__main__':
    sys.exit(main())

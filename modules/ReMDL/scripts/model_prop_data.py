"""Health, damage, explosion and break settings of a prop: the prop_data and interaction sections of $keyvalues.

Reads them from a QC or a built model, explains what the engine will do with them, and writes changed settings to a new
QC. Everything else in the QC, comments included, stays as it is.
"""

import argparse
import json
from pathlib import Path
import re
import struct
import sys

ROOT = next(p for p in Path(__file__).resolve().parents if (p / 'foundation/scripts/rut_paths.py').is_file())
sys.path.insert(0, str(ROOT / 'foundation/scripts'))
import rut_paths  # noqa: E402,F401  (finds every scripts folder)

PROFILE = json.loads((ROOT / 'modules/ReMDL/profiles/prop-data.json').read_text(encoding='utf-8'))
SCHEMA = 'model-prop-data-v1'
SECTIONS = (PROFILE['section'], *dict.fromkeys(row['section'] for row in PROFILE['interactions']))
_TOKEN = re.compile(r'(?P<skip>\s+|//[^\r\n]*|/\*.*?\*/)|"(?P<quoted>[^"\r\n]*)"|(?P<brace>[{}])|(?P<bare>(?:(?!//|/\*)[^\s{}"])+)', re.S)


# ---------------------------------------------------------------- text


class Entry:
    """A key with a value or a block; the spans point into the text it was read from."""

    __slots__ = ('key', 'value', 'children', 'start', 'end', 'value_start', 'close')

    def __init__(self, key, start):
        self.key, self.start = key, start
        self.value = self.children = self.value_start = self.close = None
        self.end = start


def _tokens(text, at=0):
    while at < len(text):
        match = _TOKEN.match(text, at)
        if not match:
            raise ValueError(f'Unfinished quote or comment on line {text.count(chr(10), 0, at) + 1}')
        at = match.end()
        if match.lastgroup != 'skip':
            yield match.lastgroup == 'brace', match[match.lastgroup], match.start(), match.end()


def _entries(tokens, text, nested):
    """(entries, start of the closing brace, its end) of a block, or of the whole text when not nested."""
    out = []
    for brace, value, start, end in tokens:
        if brace and value == '}' and nested:
            return out, start, end
        if brace:
            raise ValueError(f'Unexpected {value} on line {text.count(chr(10), 0, start) + 1}')
        entry = Entry(value, start)
        following = next(tokens, None)
        if following is None:
            raise ValueError(f'"{value}" on line {text.count(chr(10), 0, start) + 1} has no value')
        brace, value, start, end = following
        if brace and value == '}':
            raise ValueError(f'"{entry.key}" on line {text.count(chr(10), 0, start) + 1} has no value')
        entry.value_start = start
        if brace:
            entry.children, entry.close, end = _entries(tokens, text, True)
        else:
            entry.value = value
        entry.end = end
        out.append(entry)
    if nested:
        raise ValueError('A block is not closed')
    return out, len(text), len(text)


def parse(text):
    return _entries(_tokens(text), text, False)[0]


def first(entries, key):
    """The engine uses the first entry of a name and ignores case."""
    return next((e for e in entries or () if e.key.casefold() == key.casefold()), None)


def qc_block(text):
    """The $keyvalues entry of a QC, or None."""
    tokens = _tokens(text)
    for brace, value, start, _ in tokens:
        if brace or value.casefold() != '$keyvalues' or text[start] == '"':
            continue
        entry = Entry(value, start)
        following = next(tokens, None)
        if following is None:
            raise ValueError('$keyvalues has no block')
        brace, value, entry.value_start, entry.end = following
        if brace and value == '{':
            entry.children, entry.close, entry.end = _entries(tokens, text, True)
        elif not brace and value == '':
            # $keyvalues "" "" means none.
            second = next(tokens, None)
            entry.end = second[3] if second and second[:2] == (False, '') else entry.end
        else:
            raise ValueError('$keyvalues needs a { block }')
        return entry
    return None


def model_text(data):
    """KeyValues text of a built model."""
    rules = PROFILE['model']
    if data[:4] != b'IDST' or len(data) < rules['textSize'] + 4:
        raise ValueError('Not a studio model')
    version = struct.unpack_from('<i', data, 4)[0]
    if version != rules['version']:
        raise ValueError(f'Model version {version} is not {rules["version"]}; open its QC instead')
    at, size = (struct.unpack_from('<i', data, rules[key])[0] for key in ('textOffset', 'textSize'))
    if size == 0:
        return ''
    if at <= 0 or size < 0 or at + size > len(data):
        raise ValueError('The KeyValues text leaves the model file')
    return data[at : at + size].split(b'\0', 1)[0].decode('utf-8', errors='replace')


def _source(path):
    """(entries of the KeyValues, QC text or None)."""
    path = Path(path)
    data = path.read_bytes()
    if data[:4] == b'IDST':
        roots = parse(model_text(data))
        return (roots[0].children or [] if len(roots) == 1 and roots[0].children is not None else roots), None
    text = data.decode('utf-8-sig')
    block = qc_block(text)
    return (block.children or [] if block else []), text


# ---------------------------------------------------------------- settings


def _plain(entry):
    return entry.value if entry.children is None else {child.key: _plain(child) for child in entry.children}


def settings(entries):
    """{section: {key: value}} of the prop sections, with known keys in their usual spelling."""
    out = {}
    for section in SECTIONS:
        found = first(entries, section)
        if found is None or found.children is None:
            continue
        names = {key.casefold(): key for key in _known(section)}
        rows = out[section] = {}
        for child in found.children:
            rows.setdefault(names.get(child.key.casefold(), child.key), _plain(child))
    return out


def _known(section):
    if section == PROFILE['section']:
        return PROFILE['keys']
    keys = {}
    for row in PROFILE['interactions']:
        if row['section'] == section:
            keys.setdefault(row['key'], []).append(row['value'])
    return keys


def game_classes(path):
    """(classes, chunk groups) of a propdata.txt."""
    roots = parse(Path(path).read_bytes().decode('utf-8-sig', errors='replace'))
    entries = roots[0].children if roots else None
    if entries is None:
        raise ValueError(f'{path} has no classes')
    chunks = first(entries, PROFILE['chunkSection'])
    classes = {e.key: _plain(e) for e in entries if e.children is not None and e is not chunks}
    return classes, {e.key: list(_plain(e)) for e in (chunks.children or [] if chunks else []) if e.children is not None}


def _lookup(table, name):
    return next((key for key in table or () if key.casefold() == str(name).casefold()), None)


def _number(value, whole):
    try:
        return int(value) if whole else float(value)
    except (TypeError, ValueError):
        return None


def value_error(section, key, value, classes=None, chunks=None):
    """Why the engine would not take a value, or None."""
    rules = _known(section)
    name = _lookup(rules, key)
    if name is None:
        return f'{section} has no key "{key}"'
    if not isinstance(value, str):
        return f'{section} {key} must be text or a number'
    if any(c in value for c in '"\r\n\0'):
        return f'{section} {key} cannot hold quotes or line breaks'
    rule = rules[name]
    if isinstance(rule, list):
        return None if value.casefold() in rule else f'{section} {key} "{value}" is not 1 of {", ".join(rule)}'
    kind = rule['type']
    if kind in ('int', 'float') and _number(value, kind == 'int') is None:
        return f'{section} {key} "{value}" is not a {"whole " if kind == "int" else ""}number'
    if kind == 'bool' and value not in ('0', '1'):
        return f'{section} {key} "{value}" is not 0 or 1'
    if kind == 'choice' and value.casefold() not in rule['choices']:
        return f'{section} {key} "{value}" is not 1 of {", ".join(rule["choices"])}'
    if kind in ('base', 'chunks') and not value:
        return None
    if kind == 'base' and classes is not None and _lookup(classes, value) is None:
        return f'propdata.txt has no class "{value}", so the engine ignores every prop_data key of this model'
    if kind == 'chunks' and chunks is not None and _lookup(chunks, value) is None:
        return f'propdata.txt has no piece group "{value}"'
    return None


def effective(rows, classes):
    """prop_data with the values of its base classes filled in."""
    names = {key.casefold(): key for key in PROFILE['keys']}
    merged = dict(rows)
    seen, base = set(), rows.get('base')
    while base and (name := _lookup(classes, base)) and name not in seen:
        seen.add(name)
        values = {names.get(k.casefold(), k): v for k, v in classes[name].items()}
        base = values.pop('base', None)
        merged = values | merged
    return merged


def explain(found, classes=None, chunks=None, pieces=None):
    """(errors, warnings, facts). pieces: break pieces of the model's PHY, None when unknown."""
    errors, warnings = [], []
    for section, rows in found.items():
        for key, value in rows.items():
            problem = value_error(section, key, value, classes, chunks)
            if problem:
                (warnings if _lookup(_known(section), key) is None else errors).append(problem)
    data = found.get(PROFILE['section'])
    if data is None:
        warnings.append('No prop_data: the model is not a breakable prop')
        return errors, warnings, {}
    if data.get('base') and classes is None:
        warnings.append(f'The values of base "{data["base"]}" are unknown without a game folder')
    values = effective(data, classes)

    def number(key):
        return _number(values.get(key), False) or 0

    bits = [
        row
        for row in PROFILE['interactions']
        if str(next((v for k, v in found.get(row['section'], {}).items() if k.casefold() == row['key']), '')).casefold() == row['value']
    ]
    unlocked = [row['key'] for row in bits if row.get('takesDamage')]
    chunk_count = number('breakable_count') if values.get('breakable_model') else 0
    explodes = number('explosive_damage') > 0 or number('explosive_radius') > 0
    known = pieces is not None or chunk_count > 0 or bool(unlocked)
    breaks = number('health') != 0 and (bool(pieces) or chunk_count > 0 or bool(unlocked))
    facts = {
        'values': values,
        'interaction_bits': sum(1 << row['bit'] for row in bits),
        'break_pieces': pieces,
        'takes_damage': breaks if known or number('health') == 0 else None,
        'explodes_when_broken': explodes,
    }
    if number('health') == 0:
        if explodes or chunk_count or pieces:
            warnings.append('Health is 0, so damage never breaks this prop')
    elif facts['takes_damage'] is None:
        warnings.append('Takes damage only when the PHY has break pieces; give the PHY to check')
    elif not breaks:
        warnings.append(
            'Takes no damage: it needs break pieces, a piece group with a count, or 1 of '
            + ', '.join(f'{row["key"]} {row["value"]}' for row in PROFILE['interactions'] if row.get('takesDamage'))
        )
    if values.get('breakable_model') and not chunk_count:
        warnings.append('A piece group is set but breakable_count is 0, so no generic pieces appear')
    if explodes and not (number('explosive_damage') > 0 and number('explosive_radius') > 0):
        warnings.append('Set both explosive_damage and explosive_radius for an explosion that hurts')
    if values.get('physicsmode') == '3':
        warnings.append('Client only: the server removes this prop, so it cannot hurt anyone')
    if number('allowstatic') and data:
        warnings.append('allowstatic is on: the engine stops at it and reports the model as usable for static props')
    return errors, warnings, facts


# ---------------------------------------------------------------- writing


def _quoted(key, value):
    return f'"{key}" "{value}"'


def _indent(text, at):
    line = text.rfind('\n', 0, at) + 1
    return re.match(r'[ \t]*', text[line:])[0]


def with_settings(text, changes):
    """QC text with changed prop settings. A null value removes its key; keys that are not named stay."""
    newline = '\r\n' if '\r\n' in text else '\n'
    block = qc_block(text)
    edits, new_sections = [], []
    for section, rows in changes.items():
        found = first(block.children, section) if block else None
        if found is not None and found.children is None:
            raise ValueError(f'{section} is a value in this QC, not a block')
        added = []
        for key, value in rows.items():
            old = first(found.children, key) if found else None
            if value is None:
                if old:
                    # Take the whole line with it when nothing else is on it.
                    start = text.rfind('\n', 0, old.start) + 1
                    stop = text.find('\n', old.end)
                    stop = len(text) if stop < 0 else stop + 1
                    alone = not (text[start : old.start] + text[old.end : stop]).strip()
                    edits.append((start, stop, '') if alone else (old.start, old.end, ''))
            elif old:
                if old.children is not None:
                    raise ValueError(f'{section} {key} is a block in this QC, not a value')
                edits.append((old.value_start, old.end, f'"{value}"'))
            else:
                added.append((key, value))
        if added and found:
            edits.append(_insertion(text, found, [_quoted(*row) for row in added], newline))
        elif added:
            new_sections.append([f'"{section}"', '{', *('\t' + _quoted(*row) for row in added), '}'])
    lines = [line for section in new_sections for line in section]
    if lines and block and block.children is not None:
        edits.append(_insertion(text, block, lines, newline))
    elif lines:
        body = newline.join(['$keyvalues', '{', *('\t' + line for line in lines), '}'])
        if block:
            edits.append((block.start, block.end, body))
        else:
            edits.append((len(text), len(text), ('' if not text or text.endswith('\n') else newline) + body + newline))
    for start, end, new in sorted(edits, key=lambda e: e[:2], reverse=True):
        text = text[:start] + new + text[end:]
    return text


def _insertion(text, entry, lines, newline):
    """Edit that adds lines before the closing brace of a block, 1 tab deeper than the brace."""
    outer = _indent(text, entry.close)
    start = text.rfind('\n', 0, entry.close) + 1
    body = ''.join(f'{outer}\t{line}{newline}' for line in lines)
    if not text[start : entry.close].strip():
        return start, start, body
    return entry.close, entry.close, newline + body + outer


def checked_changes(changes, classes=None, chunks=None):
    """Changes with numbers and switches as text, after checking every key and value."""
    if not isinstance(changes, dict) or not all(isinstance(rows, dict) for rows in changes.values()):
        raise ValueError('Settings must be {section: {key: value}}')
    out, errors = {}, []
    for section, rows in changes.items():
        name = _lookup(SECTIONS, section)
        if name is None:
            errors.append(f'"{section}" is not 1 of {", ".join(SECTIONS)}')
            continue
        for key, value in rows.items():
            if isinstance(value, bool):
                value = str(int(value))
            elif isinstance(value, (int, float)):
                value = str(value)
            if value is None and _lookup(_known(name), key):
                problem = None
            else:
                problem = value_error(name, key, value, classes, chunks)
            if problem:
                errors.append(problem)
            else:
                out.setdefault(name, {})[_lookup(_known(name), key)] = value
    if errors:
        raise ValueError('. '.join(errors))
    return out


# ---------------------------------------------------------------- command line


def _game_data(game):
    """(classes, chunks, propdata path); all None without a game."""
    if game is None:
        return None, None, None
    import universal_redeploy

    path = universal_redeploy.game_root(game or None) / PROFILE['propDataFile']
    if not path.is_file():
        raise ValueError(f'The game has no {PROFILE["propDataFile"]}')
    return *game_classes(path), str(path)


def _pieces(source, phy):
    path = Path(phy) if phy else Path(source).with_suffix('.phy')
    if not phy and not path.is_file():
        return None
    from model_break_pieces import break_pieces, property_text

    return len(break_pieces(property_text(path.read_bytes())))


def run(args):
    classes, chunks, path = _game_data(args.game)
    if args.command == 'schema':
        return {'profile': PROFILE, 'propdata': path, 'classes': classes, 'piece_groups': chunks}
    if args.command == 'write':
        source, output = Path(args.source), Path(args.output)
        if output.exists() and output.samefile(source):
            raise ValueError('Write to a new file, not over the source')
        _, text = _source(source)
        if text is None:
            raise ValueError('Settings are written to a QC; a built model needs a rebuild from its QC')
        changes = checked_changes(json.loads(Path(args.settings).read_text(encoding='utf-8')), classes, chunks)
        text = with_settings(text, changes)
        block = qc_block(text)
        result = explain(settings(block.children or [] if block else []), classes, chunks, _pieces(source, args.phy))
        if result[0]:
            return {'status': 'error', 'errors': result[0], 'warnings': result[1]}
        output.write_bytes(text.encode('utf-8'))
        return {'written': [str(output.resolve())], 'warnings': result[1], **result[2]}
    entries, text = _source(args.source)
    found = settings(entries)
    errors, warnings, facts = explain(found, classes, chunks, _pieces(args.source, args.phy))
    if text is not None and not entries and (files := re.findall(r'(?im)^\s*\$include\s+"?([^"\r\n]+)', text)):
        warnings.append(f'This QC has no $keyvalues of its own; it includes {", ".join(f.strip() for f in files)}')
    return {'status': 'error' if errors else 'ok', 'errors': errors, 'warnings': warnings, 'settings': found, **facts}


def main(argv=None):
    parser = argparse.ArgumentParser(prog='prop-data', description=__doc__.split('\n')[0])
    commands = parser.add_subparsers(dest='command', required=True)
    for name, text in (
        ('schema', 'keys, choices and interactions, with the classes of a game'),
        ('read', 'read and explain the settings of a QC or model'),
        ('write', 'write changed settings to a new QC'),
    ):
        part = commands.add_parser(name, help=text)
        part.add_argument('--game', nargs='?', const='', help='game folder; without a folder it is found automatically')
        if name != 'schema':
            part.add_argument('source')
            part.add_argument('--phy', help='PHY of the model; the one beside the source is used when left out')
        if name == 'write':
            part.add_argument('--settings', required=True, help='JSON file: {section: {key: value or null}}')
            part.add_argument('--output', required=True)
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

"""Builds the ConVar and command tables ReWire shows, from an engine reference in Markdown.

convar_catalog_build.py REFERENCE.md [--game-out FILE] [--sdk-out FILE] [--compare CONVARS.csv COMMANDS.csv]

The game table holds text taken from the game executable. It is written to the workspace, not to the tool.
"""
from __future__ import annotations

import argparse
import csv
import re
import sys
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402

from reference_tables import Reference, TableError, cell, codes, write_table  # noqa: E402

FORMAT = 'resource-console-table-v1'
READERS = {'E': 'engine', 'C': 'client', 'S': 'server'}
NEVER_AS_STRING = 'numeric'  # the reference's own short word, missing from its legend


class Flags:
    """Flag names by bit and by the short words of the tables, both read from the reference."""

    def __init__(self, ref: Reference):
        at, _ = ref.headings(r'#### Flags$')[0]
        self.bits = {}
        for r in ref.table(at):
            name = re.sub(r'\s*\(h\)$', '', cell(r['Name']))
            self.bits[int(r['Bit'], 16)] = r['Bit'].lower() if name == '(unnamed)' else name
        self.names = {name: bit for bit, name in self.bits.items()}
        self.words = {name.lower(): name for name in self.names}
        self.words[NEVER_AS_STRING] = 'NEVER_AS_STRING'
        for line in ref.lines:
            if line.startswith('Flag short names:'):
                for word, name in re.findall(r'(\w+) (?:([A-Z][A-Z_]+)|"\w+")(?=[,.])', line):
                    self.words[word] = name or next(n for n in self.names if n.startswith(word))
                break
        else:
            raise TableError('the reference has no "Flag short names" line')

    def parse(self, text: str) -> list[str]:
        out = []
        for word in text.split():
            if word.startswith('0x'):
                value = int(word, 16)
                parts = [b for b in self.bits if b & value]
                if sum(parts) != value:
                    raise TableError(f'flag bits {word} are not in the flag table')
                out += [self.bits[b] for b in parts]
            elif word in self.words:
                out.append(self.words[word])
            else:
                raise TableError(f'unknown flag {word}')
        return out

    def value(self, names: list[str]) -> int:
        return sum(self.names[n] for n in names)


def bounds(text: str) -> dict:
    if not text:
        return {}
    low, dots, high = text.partition('..')
    if not dots:
        raise TableError(f'unknown bounds {text}')
    out = {}
    for key, part in (('min', low), ('max', high)):
        if part:
            float(part)
            out[key] = part
    return out


def game_rows(ref: Reference, flags: Flags) -> list[dict]:
    rows = []
    at, m = ref.headings(r'### ConVars .*\((\d+) objects\)')[0]
    for r in ref.table(at, int(m.group(1))):
        raw = r['Default']
        default = cell(raw)
        row = {'name': cell(r['ConVar']), 'kind': 'convar', 'flags': flags.parse(r['Flags']), **bounds(cell(r['Bounds']))}
        if raw == '""':
            row['default'] = ''
        elif raw.startswith('`'):
            row['default'] = default
        else:
            row['default_note'] = default or 'not stated'
        readers = r['Readers']
        if readers == 'name':
            row['by_name_only'] = True
        else:
            row['readers'] = [READERS[c] for c in readers if c != '-']
        if r['Callback']:
            row['has_callback'] = True
        if r['Help']:
            row['help'] = cell(r['Help'])
        if row['name'].startswith('('):
            row['hidden_row'] = True
        rows.append(row)
    at, m = ref.headings(r'### Console commands .*\((\d+)\)')[0]
    for r in ref.table(at, int(m.group(1))):
        row = {'name': cell(r['Command']), 'kind': 'command', 'flags': flags.parse(r['Flags'])}
        code = r['Code']
        if code in READERS.values():
            row['readers'] = [code]
        elif code == 'empty':
            row['empty'] = True
        if r['Help']:
            row['help'] = cell(r['Help'])
        rows.append(row)
    return rows


def sdk_rows(ref: Reference, flags: Flags) -> list[dict]:
    """Objects the public SDK adds, then its changes to objects of the game."""
    rows = []
    at, _ = ref.headings(r'#### SDK console objects')[0]
    for r in ref.table(at):
        row = {'name': cell(r['Name']), 'kind': cell(r['Kind']),
               'flags': [f for f in re.split(r'[ |]+', r['Flags in source']) if f and f != 'NONE']}
        if row['kind'] == 'convar':
            row['default'] = cell(r['Default']).strip('"')
        folder = re.match(r'(?:game/)?(server|client|engine)\b', cell(r['Source file']))
        if folder:
            row['readers'] = [folder.group(1)]
        rows.append(row)

    changes: dict[str, dict] = defaultdict(dict)
    at, _ = ref.headings(r'#### Changes to S3 console objects')[0]
    removed_with_condition = None
    for r in ref.table(at):
        change, objects = r['Change'], r['Objects']
        names = codes(objects)
        condition = '-devsdk' if '-devsdk' in change else removed_with_condition if 'same condition' in change else None
        if m := re.match(r'([A-Z_]+) removed', change):
            removed_with_condition = condition
            for n in names:
                item = {'flag': m.group(1)}
                if condition:
                    item['unless'] = condition
                changes[n].setdefault('flags_removed', []).append(item)
        elif change == 'flags added':
            for n, flag in re.findall(r'`([^`]+)` ([A-Z_]+)', objects):
                changes[n].setdefault('flags_added', []).append(flag)
        elif change == 'value or bounds changed':
            for n, what in re.findall(r'`([^`]+)` ([^,]+)', objects):
                if m := re.fullmatch(r'minimum (\S+)', what):
                    changes[n]['min'] = m.group(1)
                elif re.fullmatch(r'-?[\d.]+', what):
                    changes[n]['default'] = what
                else:
                    changes[n].setdefault('notes', []).append(f'The SDK changes its {what}')
        elif change == 'dedicated server only':
            for n in names:
                changes[n].setdefault('notes', []).append('A dedicated server sets it to 0')
        elif change in (texts := {'callback replaced': 'The SDK replaces its callback',
                                  'completion added': 'The SDK adds completion'}):
            for n in names:
                changes[n].setdefault('notes', []).append(texts[change])
        elif change == 'change callback':
            for n, what in re.findall(r'`([^`]+)` (\w+)', objects):
                changes[n].setdefault('notes', []).append(
                    'The SDK ' + {'replaced': 'replaces its', 'added': 'adds a'}[what] + ' change callback')
        else:
            print(f'not in the table, the reference names no complete list: {change}')
    for n, change in changes.items():
        rows.append({'name': n, 'kind': 'change', **change})
    return rows


def compare(rows: list[dict], flags: Flags, convars: Path, commands: Path) -> int:
    """Prints every difference between the table and the two CSV files."""
    total = 0
    for kind, path in (('convar', convars), ('command', commands)):
        ours, theirs = defaultdict(list), defaultdict(list)
        for r in rows:
            if r['kind'] == kind and 'hidden_row' not in r:
                ours[r['name']].append((flags.value(r['flags']), r.get('default')))
        with path.open(encoding='utf-8-sig', newline='') as f:
            for r in csv.DictReader(f):
                if r['name']:
                    known = kind == 'convar' and r['default_known'] == '1'
                    theirs[r['name']].append((int(r['flags'] or '0', 16), r['default'] if known else None))
        for name in sorted(ours.keys() | theirs.keys()):
            a, b = ours.get(name), theirs.get(name)
            if not a or not b:
                print(f'{kind} {name}: only in the {"reference" if a else "CSV"}')
            elif sorted(x[0] for x in a) != sorted(x[0] for x in b):
                print(f'{kind} {name}: flags {[hex(x[0]) for x in a]} and {[hex(x[0]) for x in b]}')
            elif None not in (da := {x[1] for x in a}) | (db := {x[1] for x in b}) and da != db:
                print(f'{kind} {name}: default {sorted(da)} and {sorted(db)}')
            else:
                continue
            total += 1
    return total


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('reference', type=Path)
    ap.add_argument('--game', default='s3', help='name of the game table')
    ap.add_argument('--game-out', type=Path)
    ap.add_argument('--sdk-out', type=Path, help='also write the table of what the public SDK adds and changes')
    ap.add_argument('--compare', type=Path, nargs=2, metavar=('CONVARS', 'COMMANDS'))
    a = ap.parse_args(argv)
    try:
        ref = Reference(a.reference)
        flags = Flags(ref)
        rows = game_rows(ref, flags)
        sdk = sdk_rows(ref, flags) if a.sdk_out else []
        differences = compare(rows, flags, *a.compare) if a.compare else None
    except (OSError, KeyError, ValueError) as e:
        print(f'error: {e}', file=sys.stderr)
        return 1
    out = a.game_out or Path(rut_paths.WORKSPACE) / 'game-tables/console' / f'{a.game}.json'
    write_table(out, {'format': FORMAT, 'origin': 'game', 'source': a.reference.name}, 'entries', rows)
    if a.sdk_out:
        write_table(a.sdk_out, {'format': FORMAT, 'origin': 'sdk', 'source': 'r5sdk source'}, 'entries', sdk)
    print(f'{sum(r["kind"] == "convar" for r in rows)} convars, {sum(r["kind"] == "command" for r in rows)} commands, '
          f'{len(sdk)} sdk rows' + ('' if differences is None else f', {differences} differences from the CSV files'))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())

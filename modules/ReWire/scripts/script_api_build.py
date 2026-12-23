"""Builds the script API tables ReWire shows, from an engine reference in Markdown.

script_api_build.py REFERENCE.md [--game-out FILE] [--sdk-out FILE]

The game table holds text taken from the game executable. It is written to the workspace, not to the tool.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402

from reference_tables import Reference, TableError, cell, write_table  # noqa: E402

FORMAT = 'resource-script-api-v1'
SIDES = ('server', 'client', 'ui')
MODIFIERS = {'ornull'}


def split_parameters(text: str) -> list[str]:
    out, depth, start = [], 0, 0
    for i, c in enumerate(text):
        if c in '(<[{':
            depth += 1
        elif c in ')>]}':
            depth -= 1
        elif c == ',' and not depth:
            out.append(text[start:i].strip())
            start = i + 1
    tail = text[start:].strip()
    return out + [tail] if tail or out else []


def parse_signature(text: str) -> dict:
    """return(type name, ...) with a trailing * when the executable holds types without names."""
    decoded = text.endswith('*')
    body = text[:-1] if decoded else text
    if not body.endswith(')'):
        raise TableError(f'not a signature: {text}')
    depth, at = 0, len(body)
    while at:
        at -= 1
        depth += (body[at] == ')') - (body[at] == '(')
        if not depth:
            break
    else:
        raise TableError(f'unbalanced signature: {text}')
    params, variadic = [], False
    for item in split_parameters(body[at + 1:-1]):
        if item == '...':
            variadic = True
            continue
        default = None
        if not decoded and (m := re.match(r'(.*?)\s*=\s*(.+)$', item)):
            item, default = m.groups()
        m = None if decoded else re.match(r'(.+?[\s>)])\s*([A-Za-z_]\w*)$', item)
        named = m and m.group(2) not in MODIFIERS
        param = {'type': m.group(1).strip() if named else item}
        if named:
            param['name'] = m.group(2)
        if default is not None:
            param['default'] = default
        params.append(param)
    out = {'returns': body[:at].strip(), 'params': params, 'signature_source': 'types' if decoded else 'text'}
    if variadic:
        out['variadic'] = True
    return out


def stub_callbacks(ref: Reference) -> dict[str, str]:
    """Callback address to what the shared stub does, from the reference's own section on stubs."""
    out = {}
    at, _ = ref.headings(r'#+ (?:\d+\. )?Stubs and dead natives')[0]
    for line in ref.section(at):
        if m := re.match(r'- (\d+) (?:distinct global )?names .*?0x([0-9a-f]+)', line):
            lead = line[:m.end() + 80]
            effect = 'does nothing' if 'no-op' in lead else 'always returns false' if 'pushes `false`' in lead else None
            if not effect:
                raise TableError(f'unknown stub effect: {lead}')
            out[m.group(2)] = effect
    if not out:
        raise TableError('the stub section names no shared callback')
    return out


def game_functions(ref: Reference) -> list[dict]:
    stubs, rows = stub_callbacks(ref), []

    def add(row: dict, callbacks: dict[str, str]) -> None:
        stub = {side: stubs[c] for side, c in callbacks.items() if c in stubs}
        if stub:
            row['stub'] = stub
        rows.append(row)

    single = r'### (SERVER|CLIENT|UI) only global functions .*\((\d+)\)'
    shared = r'### Global functions in ((?:SERVER|CLIENT|UI)(?: and (?:SERVER|CLIENT|UI))+) .*\((\d+)\)'
    for pattern in (single, shared):
        for at, m in ref.headings(pattern):
            sides = [s.lower() for s in m.group(1).split(' and ')]
            for r in ref.table(at, int(m.group(2))):
                row = {'name': cell(r['Name']), 'kind': 'function', 'sides': sides, **parse_signature(cell(r['Signature']))}
                if help_text := cell(r.get('Help text in the executable', '')):
                    row['help'] = help_text
                callbacks, last = {}, ''
                for side in sides:
                    text = cell(r.get(f'{side.upper()} callback', r.get('Callback', '')))
                    last = last if text == 'same' else text
                    callbacks[side] = last
                add(row, callbacks)

    at, m = ref.headings(r'### Script classes .*\((\d+)\)')[0]
    classes: dict[str, dict] = {}
    for r in ref.table(at, int(m.group(1))):
        name = cell(r['Class'])
        row = classes.setdefault(name, {'name': name, 'kind': 'class', 'sides': []})
        row['sides'].append(r['Side'].lower())
        if (parent := cell(r['Parent'])) and parent != 'none':
            row['parent'] = parent
    rows += classes.values()

    methods: dict[tuple, dict] = {}
    for at, m in ref.headings(r'#### (SERVER|CLIENT|UI) `([^`]+)` \((\d+)\)'):
        side, owner = m.group(1).lower(), m.group(2)
        for r in ref.table(at, int(m.group(3))):
            name, signature = cell(r['Method']), cell(r['Signature'])
            row = methods.setdefault((owner, name, signature), {
                'name': name, 'kind': 'method', 'class': owner, 'sides': [], **parse_signature(signature)})
            row['sides'].append(side)
            if (effect := stubs.get(cell(r['Callback']))):
                row.setdefault('stub', {})[side] = effect
    rows += methods.values()

    letters = {'S': 'server', 'C': 'client', 'U': 'ui'}
    at, m = ref.headings(r'### Script constants .*\((\d+) names\)')[0]
    for r in ref.table(at, int(m.group(1))):
        rows.append({'name': cell(r['Name']), 'kind': 'constant',
                     'sides': [letters[c] for c in r['Sides'] if c in letters], 'value': cell(r['Value'])})
    return rows


def sdk_functions(ref: Reference) -> list[dict]:
    rows = []
    at, _ = ref.headings(r'#### SDK script natives')[0]
    for r in ref.table(at):
        side = r['Side'].upper()
        sides = list(SIDES) if side == 'SHARED' else [s for s in SIDES if s.upper() in re.split(r'\W+', side)]
        if not sides:
            raise TableError(f'unknown side {side} of {r["Name"]}')
        rows.append({'name': cell(r['Name']), 'kind': 'function', 'sides': sides, **parse_signature(cell(r['Signature']))})
    return rows


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('reference', type=Path)
    ap.add_argument('--game', default='s3', help='name of the game table')
    ap.add_argument('--game-out', type=Path)
    ap.add_argument('--sdk-out', type=Path, help='also write the table of functions the public SDK adds')
    a = ap.parse_args(argv)
    try:
        ref = Reference(a.reference)
        rows = game_functions(ref)
        sdk = sdk_functions(ref) if a.sdk_out else []
    except (OSError, TableError) as e:
        print(f'error: {e}', file=sys.stderr)
        return 1
    out = a.game_out or Path(rut_paths.WORKSPACE) / 'game-tables/script_api' / f'{a.game}.json'
    write_table(out, {'format': FORMAT, 'origin': 'game', 'source': a.reference.name}, 'entries', rows)
    if a.sdk_out:
        write_table(a.sdk_out, {'format': FORMAT, 'origin': 'sdk', 'source': 'r5sdk source'}, 'entries', sdk)
    count = {k: sum(r['kind'] == k for r in rows) for k in ('function', 'method', 'class', 'constant')}
    print(', '.join(f'{n} {k}' for k, n in count.items()), f'{sum("stub" in r for r in rows)} stubs', f'{len(sdk)} sdk', sep=', ')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())

"""Rebind RUI lifetime-shot tracking in mod scripts to the S3 script contract.

RUI_TRACK_WEAPON_LIFETIME_SHOTS hands the unsigned network value to the RUI, so
an unlimited weapon reads 65535 (0 and counting down when unauthored). TF|2
widgets treat any value >= 0 as a real limit and hide the magazine count.
The tracker cannot be removed once bound, so the value is instead set every
iteration of the loop that bound it: the remaining count for weapons that
author a limit, otherwise -1.  A one-shot binding (made once per weapon, e.g.
S3 InitWeaponRuiTracks) binds the tracker only for weapons that author a limit
and sets -1 for the rest, so unauthored weapons never show the counter.
"""

from __future__ import annotations

import argparse
import re
import shutil
import sys
from pathlib import Path

TRACK = re.compile(
    r'^[ \t]*RuiTrackFloat\(\s*(?P<rui>\w+)\s*,\s*"(?P<arg>\w+)"\s*,\s*(?P<weapon>\w+)\s*,'
    r'\s*RUI_TRACK_WEAPON_LIFETIME_SHOTS\s*\)[ \t]*\r?\n',
    re.M,
)
LOOP = re.compile(r'\b(?:while|for|foreach)\s*\(')
SKIP = re.compile(r'//[^\n]*|/\*.*?\*/|\$?@?"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', re.S)


BRACE = re.compile(r'[{}]')


def _loop_end(code: str, position: int) -> int | None:
    """Closing brace offset of the innermost loop containing position, or None."""
    stack = []
    for brace in BRACE.finditer(code):
        index, char = brace.start(), brace.group()
        if char == '{':
            # a for(;;) header contains semicolons, so look back to the previous brace
            head = code[max(code.rfind(c, 0, index) for c in '{}') + 1 : index]
            last = head.rstrip().rsplit('\n', 2)[-2:]
            stack.append((index, bool(LOOP.search('\n'.join(last))) and head.rstrip().endswith(')')))
        elif stack:
            start, is_loop = stack.pop()
            if is_loop and start < position < index:
                return index
    return None


GUARD = 'GetWeaponSettingInt( eWeaponVar.lifetime_shots_default ) > 0'


def _adapt_one_shot(text: str) -> str:
    """Guard one-shot bindings: track authored limits, set -1 otherwise."""
    newline = '\r\n' if '\r\n' in text else '\n'
    code = SKIP.sub(lambda m: re.sub(r'[^\n]', ' ', m.group()), text)
    for match in reversed(list(TRACK.finditer(text))):
        if not code[match.start() : match.end()].strip():
            continue
        previous = text[: match.start()].rstrip().rsplit('\n', 1)[-1]
        if GUARD in previous:
            continue
        indent = re.match(r'[ \t]*', match.group()).group()
        step = '\t' if indent.startswith('\t') else '    '
        rui, arg, weapon = match['rui'], match['arg'], match['weapon']
        block = newline.join(
            (
                f'{indent}if ( IsValid( {weapon} ) && {weapon}.{GUARD} )',
                f'{step}{match.group().rstrip()}',
                f'{indent}else',
                f'{indent}{step}RuiSetFloat( {rui}, "{arg}", -1.0 )',
                '',
            )
        )
        text = text[: match.start()] + block + text[match.end() :]
    return text


def adapt(text: str) -> str:
    """Rewrite bindings made inside a loop, then guard the remaining one-shot bindings."""
    while True:
        code = SKIP.sub(lambda m: re.sub(r'[^\n]', ' ', m.group()), text)
        found = ((m, _loop_end(code, m.start())) for m in TRACK.finditer(text) if code[m.start() : m.end()].strip())
        match, end = next((pair for pair in found if pair[1] is not None), (None, None))
        if match is None:
            return _adapt_one_shot(text)
        rui, arg, weapon = match['rui'], match['arg'], match['weapon']
        closing = text.rfind('\n', 0, end) + 1
        indent = text[closing:end] + '    '
        newline = '\r\n' if '\r\n' in text else '\n'
        update = newline.join(
            (
                f'{indent}if ( IsValid( {weapon} ) )',
                f'{indent}    RuiSetFloat( {rui}, "{arg}",'
                f' {weapon}.GetWeaponSettingInt( eWeaponVar.lifetime_shots_default ) > 0'
                f' ? float( {weapon}.GetLifetimeShotsRemaining() ) : -1.0 )',
                '',
            )
        )
        # Set before the loop's trailing yield so the first rendered frame is correct.
        tail = re.search(r'(?:^[ \t]*WaitFrame\(\)[^\n]*\n)\Z', text[:closing], re.M)
        insert = tail.start() if tail else closing
        text = text[: match.start()] + text[match.end() : insert] + update + text[insert:]


def patch_mod(mod: Path, backup: Path | None = None) -> list[Path]:
    changed = []
    for path in sorted(p for p in mod.rglob('*') if p.suffix.lower() in ('.nut', '.gnut')):
        data = path.read_bytes()
        text = data.decode('utf-8', 'surrogateescape')
        result = adapt(text)
        if result != text:
            if backup:
                saved = backup / path.relative_to(mod)
                saved.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, saved)
            path.write_bytes(result.encode('utf-8', 'surrogateescape'))
            changed.append(path)
    return changed


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mods', type=Path, nargs='+', required=True)
    parser.add_argument('--backup', type=Path, required=True)
    args = parser.parse_args()
    for mod in args.mods:
        for path in patch_mod(mod, args.backup / mod.name):
            print(path)

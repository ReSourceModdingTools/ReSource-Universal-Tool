"""Checks the scripts of the mods that are on, before a game starts: how they are built, and with the game's own compiler."""

from __future__ import annotations

import json
import os
from pathlib import Path
import subprocess

import rut_paths
from universal_mod_files import CALLBACK_PREFIX, SCRIPT_ROOT, listed_scripts, mod_status, read_mod_id

KINDS = {'.nut', '.gnut'}


class NoCheck(RuntimeError):
    """The check could not run; that says nothing about the scripts."""


def program(arguments, given=''):
    """What the script check of RUT answers."""
    command = [str(rut_paths.HOST), 'script-check', *arguments]
    try:
        ran = subprocess.run(
            command, input=given, capture_output=True, encoding='utf-8', errors='replace', cwd=rut_paths.ROOT,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )  # fmt: skip
    except OSError as error:
        raise NoCheck(f'{rut_paths.HOST}: {error.strerror or error}') from None
    try:
        return json.loads(ran.stdout)
    except ValueError:
        why = (ran.stderr or ran.stdout).strip().splitlines()
        raise NoCheck(f"{rut_paths.HOST.name} gave no answer (exit code {ran.returncode}): {why[-1] if why else 'no text'}") from None


def mods(game, on=(), off=()):
    """(id, folder) of every mod that is on, with the ones switched for this start."""
    on, off = ({one.casefold() for one in names} for names in (on, off))
    for about in sorted((Path(game) / 'mods').glob('*/mod.vdf')):
        name = read_mod_id(about)
        if name and name.casefold() not in off and (name.casefold() in on or mod_status(game, name) is not False):
            yield name, about.parent


def listing(folder):
    """{script: sides} as scripts.rson of the mod lists them; paths as in the file."""
    sides = {}
    rson = folder / SCRIPT_ROOT / 'scripts.rson'
    if rson.is_file():
        text = rson.read_text(encoding='utf-8-sig', errors='replace')
        for side in CALLBACK_PREFIX:
            for name in listed_scripts(text, side):
                sides.setdefault(name.replace('\\', '/'), []).append(side)
    return sides


def check(game, on=(), off=()):
    """{'mods', 'checked', 'errors': [{mod, side, file, line, column, message, code}], 'notRead': [text]}"""
    game, files, errors, unread, count = Path(game), {}, [], [], 0
    for name, folder in mods(game, on, off):
        count += 1
        try:
            listed = listing(folder)
            for script, sides in listed.items():
                places = [root / SCRIPT_ROOT / script for root in (folder, folder / 'overrides', game / 'platform')]
                if not any(place.is_file() for place in places):
                    errors += [
                        dict(mod=name, side=side, file=str(places[0]), line=0, column=0, message='scripts.rson lists a file that is not there', code=script)
                        for side in sides
                    ]  # fmt: skip
            for root in (folder / SCRIPT_ROOT, folder / 'overrides' / SCRIPT_ROOT):
                for path in sorted(root.rglob('*')):
                    if path.suffix.lower() in KINDS:
                        files[os.path.normcase(path)] = name, listed.get(path.relative_to(root).as_posix(), ())
        except OSError as error:  # 1 mod that cannot be read does not end the check of the others
            unread.append(f'{name}: {error}')
    if files:
        found = program([], '\n'.join(files))
        unread += found['notRead']
        for error in found['errors']:
            name, sides = files[os.path.normcase(error['file'])]
            if not error['side'] or not sides or error['side'] in sides:  # a side that never loads the file has no error
                errors.append(dict(mod=name) | error)
    return dict(mods=count, checked=len(files), errors=errors, notRead=unread)


def compiled(game, folder):
    """Compile the scripts of 1 mod or script folder with the compiler of the game. This starts the game hidden."""
    found = program(['--compile', str(Path(folder).resolve()), '--game-root', str(game)])
    if found['failure'] and not found['errors']:
        raise NoCheck(found['failure'])
    return found


def error_text(error):
    where = error['file'] + (f":{error['line']}" if error['line'] else '')
    head = ' '.join(part for part in (error.get('mod', ''), error['side']) if part)
    return f"{head + ': ' if head else ''}{error['message']}\n  {where}" + (f"\n  {error['code'].strip()}" if error['code'].strip() else '')


def text(found):
    if 'notRun' in found:
        return f"The scripts were not checked before the start: {found['notRun']}"
    lines = [error_text(error) for error in found['errors']]
    if 'sides' in found:
        lines += [f"{one['side']}: {'compiles' if one['passed'] else 'does not compile' if one['ran'] else 'not checked, ' + one['why']}" for one in found['sides']]
    else:
        lines.append(f"Script check before the start: {found['checked']} files of {found['mods']} mods, {len(found['errors'])} errors. Only the structure is checked")
    lines += [f'Not read: {one}' for one in found.get('notRead', ())]
    return '\n'.join(lines)


def before_start(game, on=(), off=()):
    """The check for a start, which it never holds up."""
    try:
        return check(game, on, off)
    except (NoCheck, OSError, ValueError) as error:
        return dict(mods=0, checked=0, errors=[], notRead=[], notRun=str(error))

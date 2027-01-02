"""Checks the scripts of the mods that are on, before a game starts: how they are built, whether the enums they read have
what they read, and with the game's own compiler."""

from __future__ import annotations

import json
import os
from pathlib import Path
import re
import subprocess

import rut_paths
import universal_mod_packs as packs
from universal_mod_files import CALLBACK_PREFIX, SCRIPT_ROOT, listed_scripts, mod_status, read_mod_id

KINDS = {'.nut', '.gnut'}
OVERRIDES = 'overrides'
NOT_CODE = re.compile(r'//[^\n]*|/\*.*?\*/|@?"(?:\\.|[^"\\\n])*"', re.DOTALL)
MADE = re.compile(r'^[ \t]*(global[ \t]+)?(?:[^\n=(){};]*[ \t>])?function[ \t]+(\w+)[ \t]*\(', re.MULTILINE)
GIVEN = re.compile(r'\bglobal[ \t]+function[ \t]+(\w+)')
ALL_GIVEN = re.compile(r'^[ \t]*globalize_all_functions\b', re.MULTILINE)
CALLED = re.compile(r'(?<![\w.$])([A-Za-z_]\w*)[ \t]*\(')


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
    on, off = ({one.casefold() for one in packs.with_parts(game, names)} for names in (on, off))
    for root in packs.entries(Path(game) / 'mods').values():
        about = root / 'mod.vdf'
        if not about.is_file():
            continue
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


def game_scripts(root, replaced):
    """Lines for the script check: every script of the game that no mod replaces, looked at for its enums only."""
    sides = {script.casefold(): on for script, on in listing(root).items()}
    for path in sorted((root / SCRIPT_ROOT).rglob('*')):
        script = path.relative_to(root / SCRIPT_ROOT).as_posix().casefold()
        if path.suffix.lower() in KINDS and script not in replaced:
            yield f"{path}\t{','.join(sides.get(script, ()))}\tenums"


def code_of(path):
    """A script without comments and texts, with its lines where they were."""
    return NOT_CODE.sub(lambda found: '""' if found[0][-1] == '"' else '\n' * found[0].count('\n'), path.read_text(encoding='utf-8-sig', errors='replace'))


def functions(code):
    """(every function a script makes, the ones it gives to other scripts)"""
    made = {found[2] for found in MADE.finditer(code)}
    return made, made if ALL_GIVEN.search(code) else {*GIVEN.findall(code)}


def private_calls(root, files, replaced):
    """Calls of a function that only the script it stands in can use in this game. Versions of Season 3 differ in that."""
    ours = {path: code_of(Path(path)) for path in files}
    made, given = {path: functions(code) for path, code in ours.items()}, set()
    private, stock = {}, {}
    for path in (root / SCRIPT_ROOT).rglob('*'):
        script = path.relative_to(root / SCRIPT_ROOT).as_posix().casefold()
        if path.suffix.lower() in KINDS:
            code = code_of(path)
            if script in replaced:  # what the script of the game calls itself is not brought by the mod
                stock[script] = {*CALLED.findall(code)}
                continue
            own, shown = functions(code)
            given |= shown
            private |= dict.fromkeys(own - shown - {'constructor'}, path.name)
    for path, (own, shown) in made.items():
        given |= shown
    for path, code in ours.items():
        before = stock.get(Path(path).as_posix().casefold().rpartition(SCRIPT_ROOT + '/')[2], ())
        for found in CALLED.finditer(code):
            name = found[1]
            if name in private and name not in given and name not in before and name not in made[path][0] and not re.search(rf'\blocal[ \t]+{name}\b|\b{name}[ \t]*=[^=]|[ \t]{name}[ \t]*[,)]', code):
                line = code.count('\n', 0, found.start()) + 1
                yield path, line, f'{name} is a function that only {private[name]} can call in this game, it is not declared global there', found[0] + ' ... )'


def check(game, on=(), off=()):
    """{'mods', 'checked', 'errors': [{mod, side, file, line, column, message, code}], 'notRead': [text]}"""
    game, files, replaced, errors, unread, count = Path(game), {}, set(), [], [], 0
    for name, folder in mods(game, on, off):
        count += 1
        try:
            listed = listing(folder)
            for script, sides in listed.items():
                places = [root / SCRIPT_ROOT / script for root in (folder, folder / OVERRIDES, game / 'platform')]
                if not any(place.is_file() for place in places):
                    errors += [
                        dict(mod=name, side=side, file=str(places[0]), line=0, column=0, message='scripts.rson lists a file that is not there', code=script)
                        for side in sides
                    ]  # fmt: skip
            for root in (folder / SCRIPT_ROOT, folder / OVERRIDES / SCRIPT_ROOT):
                for path in sorted(root.rglob('*')):
                    if path.suffix.lower() in KINDS:
                        script = path.relative_to(root).as_posix()
                        files[os.path.normcase(path)] = name, listed.get(script, ())
                        if root.parent.parent.name == OVERRIDES:
                            replaced.add(script.casefold())
        except OSError as error:  # 1 mod that cannot be read does not end the check of the others
            unread.append(f'{name}: {error}')
    if files:
        try:
            rows = [*game_scripts(game / 'platform', replaced)]
        except OSError as error:
            rows = []
            unread.append(f'The scripts of the game, so enums were only compared within the mods: {error}')
        rows += [f"{path}\t{','.join(sides)}" for path, (_, sides) in files.items()]
        found = program([], '\n'.join(rows))
        # What is wrong in the game without any mod as well is told apart from what the mods bring.
        alone = program([], '\n'.join(game_scripts(game / 'platform', ())))['errors'] if found['errors'] else ()
        known = {of_script(error) for error in alone}
        unread += found['notRead']
        for error in found['errors']:
            name, sides = files.get(os.path.normcase(error['file']), ('', ()))  # a script of the game can read what a mod took out
            if not error['side'] or not sides or {*error['side'].split(', ')} & {*sides}:  # a side that never loads the file has no error
                errors.append(dict(mod=name) | error | dict(inGame=of_script(error) in known))
        try:
            for path, line, message, code in private_calls(game / 'platform', files, replaced):
                name, sides = files[path]
                errors.append(dict(mod=name, side=', '.join(sides), file=path, line=line, column=0, message=message, code=code, inGame=False))
        except OSError as error:
            unread.append(f'The functions of the game: {error}')
    return dict(mods=count, checked=len(files), errors=errors, notRead=unread)


def of_script(error):
    """The script, wherever it stands, and the code of an error."""
    return Path(error['file']).as_posix().casefold().rpartition(SCRIPT_ROOT)[2], error['code'].strip()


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


def text(found, whole=False):
    """whole: also what is wrong in the scripts of the game itself, which is otherwise only counted."""
    if 'notRun' in found:
        return f"The scripts were not checked before the start: {found['notRun']}"
    lines = [error_text(error) for error in found['errors'] if whole or not error.get('inGame')]
    own = len(found['errors']) - len(lines)
    if 'sides' in found:
        lines += [f"{one['side']}: {'compiles' if one['passed'] else 'does not compile' if one['ran'] else 'not checked, ' + one['why']}" for one in found['sides']]
    else:
        lines.append(f"Script check before the start: {found['checked']} files of {found['mods']} mods, {len(lines)} errors. Structure, enum members and functions private to a script of the game are checked")
        if own:
            lines.append(f'The scripts of the game itself read {own} times an enum member that is not there, with or without mods: check --all names them')
    lines += [f'Not read: {one}' for one in found.get('notRead', ())]
    return '\n'.join(lines)


def before_start(game, on=(), off=()):
    """The check for a start, which it never holds up."""
    try:
        return check(game, on, off)
    except (NoCheck, OSError, ValueError) as error:
        return dict(mods=0, checked=0, errors=[], notRead=[], notRun=str(error))

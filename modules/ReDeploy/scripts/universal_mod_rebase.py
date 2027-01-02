"""Keep the overrides of installed mods on the scripts of the game they are in (ReDeploy).

An override is a whole copy of a file of the game with the changes of a mod in it. Made from another game, or from this one
before an update, it takes the older file with it. So every mod folder has a BASES archive with the game files its overrides
were made from. Whenever one of them is not the file the game has now, the changes of the mod are put onto that one and the
archive follows. The archive goes with the mod, also to another game or another user.

The archive is also the mark of a mod that takes part: it can be empty. A mod without one was not made for this step, nobody knows
what its files were made from, so it is left exactly as it is and named.

game-additions.json lists functions that mods call and that some builds of Season 3 lack. A mod that calls one brings it.
"""

import fnmatch
import functools
import io
import json
import re
import sys
import zipfile
from pathlib import Path, PurePosixPath

import universal_mod_merge as modmerge
import universal_script_names as names
import universal_mod_packs as packs
import rut_paths

if str(rut_paths.ROOT / 'modules/ReBuild') not in sys.path:
    sys.path.append(str(rut_paths.ROOT / 'modules/ReBuild'))

BASES = 'game_files.zip'
LISTED = 'script-lists/'  # in BASES: the script lists of the game a mod was made for, which say when its scripts load
ADDITIONS = rut_paths.ROOT / 'foundation/profiles/redeploy/game-additions.json'


def takes_part(folder):
    """Whether a mod folder says what its files were made from. Only then its files are put onto the game's."""
    return (Path(folder) / BASES).is_file()


def read_bases(folder):
    """{route: bytes} of the game files that the overrides of a mod folder were made from."""
    path = Path(folder) / BASES
    if not path.is_file():
        return {}
    with zipfile.ZipFile(path) as held:
        return {name: held.read(name) for name in held.namelist()}


def packed(bases):
    """The archive of bases, the same bytes for the same files."""
    out = io.BytesIO()
    with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as held:
        for name in sorted(bases):
            held.writestr(zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0)), bases[name], zipfile.ZIP_DEFLATED)
    return out.getvalue()


def game_file(game, route, rules):
    return next((p for p in (Path(game) / root / route for root in rules['merge']['base_roots']) if p.is_file()), None)


def _rules():
    return json.loads(ADDITIONS.read_text(encoding='utf-8'))['script_lists']


def script_lists(game, rules):
    """{route: path} of the script lists of a game."""
    out = {}
    for root in reversed(rules['merge']['base_roots']):
        for pattern in _rules()['files']:
            out.update({path.relative_to(Path(game) / root).as_posix(): path for path in (Path(game) / root).glob(pattern)})
    return out


def _listed_names(routes, rules):
    """The overrides of a mod that are scripts, as a script list names them, in lower case."""
    root = _rules()['scripts'] + '/'
    return {route[len(root):].casefold() for route in routes if route.casefold().startswith(root) and PurePosixPath(route).suffix.casefold() in rules['merge']['scripts']}


def name_lists():
    return json.loads(ADDITIONS.read_text(encoding='utf-8'))['name_lists']['lists']


def engine_lists(game, carried, rules):
    """The files of names that the engine makes constants of: of this game and of the mods. carried: {route in lower case: [path]}."""
    files = json.loads(ADDITIONS.read_text(encoding='utf-8'))['engine_constants']['files']
    return [path for route in files for path in (game_file(game, route, rules), *carried.get(route.casefold(), ())) if path]


def list_rule(route):
    """The rule of game-additions.json for a file that is a list of names, else None."""
    return next((rule for rule in name_lists() if route.casefold() == rule['file'].casefold()), None)


def _names(text, rule):
    return [name for _, name in names.list_names(text, rule.get('line', '{name}'))]


def _list_names(raw, rule):
    return _names(modmerge.decode(raw)[0], rule)


def joined_lists(base, copies, rule):
    """The copies [(mod, bytes)] that several mods have of a list of names, as 1 list: each name once. A name of the game goes when a
    mod took it out, but never one that has a file of its own."""
    text, encoding = modmerge.decode(base)
    for _, raw in copies:
        text = names.list_merged(modmerge.decode(base)[0], text, modmerge.decode(raw)[0], lambda name: bool(rule.get('each')), lambda name: False, rule.get('line', '{name}'))
    return modmerge.encode(text, encoding)


def _reads(files, rule, skip=()):
    """The names that these files {route: path or bytes} of a mod read of a list, by its rule: every name that could be one."""
    out = set()
    for route, path in files.items():
        if route in skip:
            continue
        raw = path if isinstance(path, bytes) else path.read_bytes()
        if b'\0' in raw:
            continue
        text = modmerge.decode(raw)[0]
        out.update(member for enum, member in names.MEMBER.findall(text) if enum == rule['enum']) if rule.get('enum') else out.update(names.WORD.findall(text))
    return out


def _file_of(game, route, carried, rules):
    """The file the game would read for a route: of a mod, else its own. carried: {route in lower case: [path]} of the mods."""
    return next(iter(carried.get(route.casefold(), ())), None) or game_file(game, route, rules)


def _listed(game, rule, carried, rules):
    """The names a list can have in this game: its own, and those of the mods' copies whose file is there."""
    own = game_file(game, rule['file'], rules)
    out = set(_list_names(own.read_bytes(), rule)) if own else set()
    for mine in carried.get(rule['file'].casefold(), ()):
        for name in _list_names(mine.read_bytes(), rule):
            if not rule.get('each') or _file_of(game, rule['each'].format(name=name), carried, rules):
                out.add(name)
    return out


def _values(game, file, need, carried, rules, seen=()):
    """(the values a settings file has for a key, a file it is made of that is missing or None). A file without the key has the
    ones of the files it is made of (need base: the word before their names, base_file: their route)."""
    text = names.strip_comments(modmerge.decode(file.read_bytes())[0])
    found = re.findall(rf'(?im)^\s*"?{re.escape(need["key"])}"?\s+"?([^\s"]+)', text)
    for name in re.findall(rf'(?im)^\s*{re.escape(need["base"])}\s+"?([^\s"]+)', text) if need.get('base') else ():
        route = need['base_file'].format(name=name)
        base = _file_of(game, route, carried, rules)
        if base is None:
            return found, route
        if route.casefold() in seen:
            continue
        more, gone = _values(game, base, need, carried, rules, (*seen, route.casefold()))
        if gone:
            return found, gone
        found = found or more
    return found, None


def _with_files(game, rule, text, carried, rules):
    """(the list, [(name, why)] taken out): a list whose names each have a file keeps a name only when that file is in the game or
    in a mod, and when every name the file reads of another list (rule needs: key, list) can be in that list here. The game ends
    on a listed name without its file."""
    if not rule.get('each'):
        return text, []
    lines, lost = text.replace('\r\n', '\n').split('\n'), []
    for at, name in reversed(names.list_names(text, rule.get('line', '{name}'))):
        file = _file_of(game, rule['each'].format(name=name), carried, rules)
        why = None if file else f"neither this game nor a mod has {rule['each'].format(name=name)}"
        for need in rule.get('needs', ()) if file else ():
            other = next(r for r in name_lists() if r['file'] == need['list'])
            found, gone = _values(game, file, need, carried, rules)
            missing = sorted(set(found) - _listed(game, other, carried, rules))
            if gone:
                why = f'neither this game nor a mod has {gone}, which it is made of'
            elif missing:
                why = f"its {need['key']} {missing[0]} is not in {need['list']} of this game or a mod"
        if why:
            del lines[at]
            lost.append((name, why))
    return ('\r\n' if '\r\n' in text else '\n').join(lines), lost[::-1]


def list_faults(game, roots, rules):
    """[text]: what is wrong with the lists of names in these mod folders as the game would read them, without a game: a listed name
    whose file neither the game nor a mod has, a file that reads a name another list lacks, a name of the game's own list that a
    mod's copy lost. The game ends its level load on each of these."""
    carried, out = {}, []
    for root in roots:
        for route, path in modmerge._files(Path(root) / rules['dir']).items():
            carried.setdefault(route.casefold(), []).append(path)
    for rule in name_lists():
        own = game_file(game, rule['file'], rules)
        stock = _list_names(own.read_bytes(), rule) if own else []
        for path in carried.get(rule['file'].casefold(), ())[-1:]:  # the game reads only the last copy
            text = modmerge.decode(path.read_bytes())[0]
            have = {name for _, name in names.list_names(text, rule.get('line', '{name}'))}
            where = f"{path.relative_to(Path(game)).as_posix() if path.is_relative_to(Path(game)) else path}"
            out += [f'{where}: {name} is left out, {why}'.replace('is left out, ', '') for name, why in _with_files(game, rule, text, carried, rules)[1]]
            out += [f"{where}: {name} of the game's own list is missing" for name in stock if name not in have and rule.get('each')]
    return out


def carry(folder, game, rules):
    """Note in a mod folder which files of this game its overrides were made from. What is noted already stays.
    The archive is written also when it is empty: it is the mark of a mod that takes part."""
    folder, bases = Path(folder), read_bases(folder)
    there = modmerge._files(folder / rules['dir'])
    more = {route: path.read_bytes() for route in there if route not in bases and (path := game_file(game, route, rules))}
    scripts = _listed_names(there, rules)
    for route, path in script_lists(game, rules).items():
        if LISTED + route not in bases and scripts & {name.casefold() for _, rows, _ in names._list_blocks(modmerge.decode(path.read_bytes())[0]) for name, _ in rows}:
            more[LISTED + route] = path.read_bytes()
    own = {route: p for route in modmerge._files(folder) if (p := folder / route).suffix.casefold() in rules['merge']['scripts']}
    files, carried = {**own, **{route: folder / rules['dir'] / route for route in there}}, None
    while carried != len(more):  # the lists of names of this game that the mod reads, with the file of each name, and what those read
        carried = len(more)
        for rule in name_lists():
            path = game_file(game, rule['file'], rules)
            if path is None:
                continue
            read = _reads(files, rule, {rule['file']})
            listed = [name for name in _list_names(path.read_bytes(), rule) if name in read or rule.get('each', '').format(name=name) in there]
            if not listed:
                continue
            if rule['file'] not in there and LISTED + rule['file'] not in bases:
                more[LISTED + rule['file']] = path.read_bytes()
            for name in listed if rule.get('each') else ():
                route = rule['each'].format(name=name)
                if route not in there and LISTED + route not in bases and (each := game_file(game, route, rules)):
                    more[LISTED + route] = files[LISTED + route] = each.read_bytes()
    made = set()  # the scripts of the game that start a part which the mod has, with a call without arguments
    for path in files.values():
        if not isinstance(path, bytes) and path.suffix.casefold() in rules['merge']['scripts']:
            made.update(names.MAKES.findall(names.plain_of(path)))
    for route, starts in _starts(str(game), tuple(rules['merge']['base_roots']), tuple(rules['merge']['scripts'])).items():
        if route not in there and LISTED + route not in bases and starts & made:
            more[LISTED + route] = game_file(game, route, rules).read_bytes()
    if more or not takes_part(folder):
        (folder / BASES).write_bytes(packed({**bases, **more}))
    return sorted(more)


@functools.cache
def _starts(game, roots, kinds):
    """{route: {function}} of the calls without arguments, each a line, in the scripts of a game."""
    out = {}
    for root in reversed(roots):
        for path in (Path(game) / root / 'scripts').rglob('*'):
            if path.suffix.casefold() in kinds and path.is_file():
                found = {m[1] for line in names.plain_of(path).split('\n') if (m := names.STARTS.fullmatch(line.strip()))}
                if found:
                    out[path.relative_to(Path(game) / root).as_posix()] = found
    return out


def _replaces(base, mine):
    """Whether a mod's file is a new one in the place of the game's: it keeps less than half of its lines."""
    base, mine = ([line.strip() for line in modmerge.decode(raw)[0].splitlines() if line.strip()] for raw in (base, mine))
    kept = sum(block.size for block in modmerge.SequenceMatcher(None, base, mine, autojunk=False).get_matching_blocks())
    return kept * 2 < len(base)


def _additions(game, root, have, rules, closed, there):
    """{route: bytes} of the game files that get a function which scripts of this mod call and the game lacks.
    closed: {route: functions} that the game has and keeps to 1 file. there(name): whether the game has it."""
    from ai_authoring.npc_mods import edit_script

    data = json.loads(ADDITIONS.read_text(encoding='utf-8'))
    rows, out = data['functions'], {}
    texts = [p.read_bytes() for p in root.rglob('*') if p.suffix.casefold() in rules['merge']['scripts']]
    for name, row in data['members'].items():
        source = game_file(game, row['script'], rules)
        if source is None or not any(re.search(rb'\.' + name.encode() + rb'\b', t) for t in texts):
            continue
        text, encoding = modmerge.decode(out.get(row['script']) or have.get(row['script']) or source.read_bytes())
        if not re.search(rf'\b{name}\b', names.strip_comments(text)) and (more := names.with_member(text, row['struct'], row['line'])):
            out[row['script']] = modmerge.encode(more, encoding)
    for enum, row in data['enums'].items():
        source = None if enum == '_doc' else game_file(game, row['script'], rules)
        if source and any(re.search(rf'\b{enum}\.(?:{"|".join(row["names"])})\b'.encode(), t) for t in texts):
            text, encoding = modmerge.decode(out.get(row['script']) or have.get(row['script']) or source.read_bytes())
            if (more := names.with_names(text, enum, row['names'])) != text:
                out[row['script']] = modmerge.encode(more, encoding)
    called = list(texts)
    left, more = {name: row for name, row in rows.items() if not there(name) and game_file(game, row['script'], rules)}, True
    while more:  # an added function can need another one
        more = False
        for name, row in list(left.items()):
            if not any(re.search(rb'\b' + re.escape(name).encode() + rb'\b', t) for t in called):
                continue
            del left[name]
            text, encoding = modmerge.decode(out.get(row['script']) or have.get(row['script']) or game_file(game, row['script'], rules).read_bytes())
            if not re.search(rf'(?m)^\s*(?:global\s+function\s+{re.escape(name)}\b|[\w<>]+\s+function\s+{re.escape(name)}\s*\()', text):
                out[row['script']] = modmerge.encode(edit_script(text, row['edits']), encoding)
                called += ['\n'.join(edit['text']).encode() for edit in row['edits']]
                more = True
    starts = re.compile(rb'\bfunction\s+(?:' + '|'.join(map(re.escape, names.CALLBACK_PREFIX.values())).encode() + rb')')
    own = [p.read_bytes() for p in names.scripts(root, rules) if not p.is_relative_to(root / rules['dir'])]
    for row in data['calls']['rows'] if any(starts.search(t) for t in own) else ():
        source = game_file(game, row['script'], rules)
        if source is None:
            continue
        text, encoding = modmerge.decode(out.get(row['script']) or have.get(row['script']) or source.read_bytes())
        if (more := names.called_after(text, row['call'], row['after'])) != text:
            out[row['script']] = modmerge.encode(more, encoding)
    for route, functions in closed.items():
        raw = out.get(route) or have.get(route) or game_file(game, route, rules).read_bytes()
        text, encoding = modmerge.decode(raw)
        if (more := names.share(text, functions)) != text:
            out[route] = modmerge.encode(more, encoding)
    return out


def _registrations(game, mods, texts, rules, used):
    """{mod folder: bytes} and their route: the script that registers names, with the names that mods use and neither the game nor a mod registers.
    texts: {mod folder: {path: text}}. Every mod that uses 1 of them brings all that are missing, in the same order, so that mods agree.
    A line that RUT gave another mod doesn't count as there: the user can switch that mod off."""
    from ai_authoring.npc_mods import edit_script

    rule = json.loads(ADDITIONS.read_text(encoding='utf-8'))['registered']
    route, out = rule['script'], {}
    if game_file(game, route, rules) is None:
        return route, out
    plain = {root: names.strip_comments('\n'.join(files.values())) for root, files in texts.items()}
    given = {row['line'] for row in rule['names'].values()}
    have = {m[2] for text in plain.values() for line in text.split('\n') if line.strip() not in given and (m := names.REGISTERS.match(line))}
    made = used.loaded.union(*(names.MAKES.findall(text) for text in plain.values()))
    lines = {name: row['line'] for name, row in rule['names'].items()
             if name not in have and not used.registered(name) and (not row.get('function') or name in made)}
    if not lines:
        return route, out
    reads = re.compile(rf'(?:"|\b(?:{"|".join(rule["reads"])})\s*\.\s*)(?:{"|".join(map(re.escape, lines))})\b')
    for name, root, bases, overrides, now, new in mods:
        if takes_part(root) and reads.search(plain[root]):
            text, encoding = modmerge.decode(new.get(route) or (overrides[route] if route in overrides else game_file(game, route, rules)).read_bytes())
            text = '\n'.join(line for line in text.split('\n') if line.strip() not in lines.values())
            out[root] = modmerge.encode(edit_script(text, [{'in': rule['in'], 'at': rule['after'], 'do': 'after', 'text': [f'\t{line}' for line in lines.values()]}]), encoding)
    return route, out


def _function(text, name):
    rows = [row for row in names.definitions(text) if row[:2] == ('function', name)]
    return rows[0][2:] if len(rows) == 1 else None


def _swapped(text, name, source):
    """Text with the function of this name as source has it, or None when one of them does not have it once or both are the same."""
    here, there = _function(text, name), _function(source, name)
    if here is None or there is None:
        return None
    lines, new = text.split('\n'), source.split('\n')[there[0]:there[1] + 1]
    if lines[here[0]:here[1] + 1] == new:
        return None
    lines[here[0]:here[1] + 1] = new
    return '\n'.join(lines)


def closed_names(game, wanted, found, rules):
    """[(route, name)] of the wanted types and constants that exactly 1 script of the game declares, and for itself alone.
    found: the script set of the game with its mods."""
    places, roots = {}, [(Path(game) / root).resolve() for root in rules['merge']['base_roots']]
    for route, path in found['files'].items() if wanted else ():
        if (source := game_file(game, route, rules)) is None:
            continue
        text = found.get('texts', {}).get(route) or modmerge.decode(path.read_bytes())[0]
        for m in names.DECLARES.finditer(names.strip_comments(text.replace('\r\n', '\n'))):
            if (name := m['type'] or m['const']) in wanted:
                places.setdefault(name, []).append((source.resolve(), bool(m['shared'])))
    return [(next(source.relative_to(root).as_posix() for root in roots if source.is_relative_to(root)), name)  # the route as the game spells it
            for name, [(source, shared), *more] in sorted(places.items()) if not more and not shared]


def _shared_changes(whole, functions):
    """A function that every mod brings as the game it was made from has it, and that 1 of them also changed, is the changed one
    in all of them: else the merge of the mods sees 2 versions against this game's and the first mod's wins without the change."""
    for row in functions:
        brings = [(new, route, [modmerge.decode(raw)[0].replace('\r\n', '\n') for raw in (raws[0], raws[2])])
                  for _, route, new, _, *raws in whole if row['script'].casefold() == route.casefold()]
        plain = [names.with_function_of(base, mine, row['function']) == base for _, _, (base, mine) in brings]
        changed = next((mine for (_, _, (_, mine)), same in zip(brings, plain) if not same), None)
        for (new, route, _), same in zip(brings, plain):
            if same and changed is not None and route in new:
                text, encoding = modmerge.decode(new[route])
                newline = '\r\n' if '\r\n' in text else '\n'
                text = names.with_function_of(text.replace('\r\n', '\n'), changed, row['function'])
                new[route] = modmerge.encode(text.replace('\n', newline), encoding)


def repair(game, mods, rules, log=None):
    """[warning]: check the scripts of the game with the new overrides as every side compiles them, and put right what a merge left
    wrong. A fault in a function is tried with other versions of it: for a call with the wrong number of arguments the called
    function as the game the mod was made for has it, then the function as the mod has it, then as this game has it. The first
    one that leaves the whole set with fewer faults stays. So a result is never worse than the game alone, and says what it lost.
    mods: the rows of plan(); their new files are changed in place."""
    import script_faults  # noqa: PLC0415  (ReWire)

    game, kinds = Path(game), tuple(rules['merge']['scripts'])
    say = log or (lambda text: None)
    stock = script_faults.faults_later(script_faults.script_set(game, rules))  # works while the first check of the set with the mods does
    found = script_faults.script_set(game, rules, [root for _, root, *_ in mods])
    settled = False
    carried = {}
    for row in mods:
        for route, path in row[3].items():
            carried.setdefault(route.casefold(), []).append(path)
    engine = script_faults.engine_names(game, engine_lists(game, carried, rules))
    values = {rule['enum']: (_listed(game, rule, carried, rules), _listed(game, rule, {}, rules)) for rule in name_lists() if rule.get('enum')}
    raw = lambda row, route: row[5].get(route) or row[3][route].read_bytes()  # noqa: E731
    held = {}  # route: (the new files of its mods, the text the game gets)

    def texts(route):
        """(the text the game gets for a route, the rows of the mods that change it)"""
        rows = [row for row in mods if route in row[3] or route in row[5]]
        key = tuple(row[5].get(route) for row in rows)
        if held.get(route, (None,))[0] != key:
            held[route] = key, joined(route, rows)
        return held[route][1], rows

    def joined(route, rows):
        if len(rows) == 1:
            return modmerge.decode(raw(rows[0], route))[0]
        source = game_file(game, route, rules)
        base = source.read_bytes() if source else next((row[2][route] for row in rows if route in row[2]), None)
        if base is None:
            return modmerge.decode(raw(rows[-1], route))[0]
        kind = PurePosixPath(route).suffix.casefold()
        data, _ = modmerge.merge_files(base, [(row[0], raw(row, route)) for row in rows], kind in rules['merge']['keyvalues'], kind in kinds)
        return modmerge.decode(data)[0]

    routes = {route for row in mods for route in (*row[3], *row[5])
              if PurePosixPath(route).suffix.casefold() in kinds or route in script_lists(game, rules)}

    def check(sides=script_faults.SIDES):
        nonlocal stock, settled
        found['texts'] = {route.casefold(): texts(route)[0] for route in routes}
        later = script_faults.faults_later(found, sides=sides)
        if not settled:
            stock, settled = stock(), True
        return script_faults.beyond(later(), stock, engine, values)

    warnings, tried, faults = [], set(), check()
    for (side, kind, what), rows in sorted(faults.items()):  # a start that was brought back for a side that does not have the function
        route = next((r for r in routes if r.casefold() == rows[0][0]), None)
        source = game_file(game, route, rules) if route and kind == 'undefined' else None
        if source is None:
            continue
        plain = lambda text: [line.strip() for line in names.strip_comments(text.replace('\r\n', '\n')).split('\n')]  # noqa: E731
        theirs = set(plain(modmerge.decode(source.read_bytes())[0]))
        for row in texts(route)[1]:
            if not takes_part(row[1]):
                continue
            text, coding = modmerge.decode(raw(row, route))
            lines = text.replace('\r\n', '\n').split('\n')
            left = [line for line, bare in zip(lines, plain(text)) if not ((start := names.STARTS.fullmatch(bare)) and start[1] == what and bare not in theirs)]
            if len(left) != len(lines):
                row[5][route] = modmerge.encode(('\r\n' if '\r\n' in text else '\n').join(left), coding)
                warnings.append(f'{row[0]}: {route}: the start {what}() of the game of the mod was left out, {side} has no such function')
    faults = check() if warnings else faults
    size = lambda value: sum(map(len, value.values()))  # noqa: E731
    if opened := closed_names(game, {what for _, kind, what in faults if kind == 'undefined'}, found, rules):
        before, told = [dict(row[5]) for row in mods], []
        for route, name in opened:
            reads = {place for (_, kind, what), rows in faults.items() if (kind, what) == ('undefined', name) for place, _ in rows}
            user = next((row for row in mods if takes_part(row[1]) and (any(Path(place).is_relative_to(row[1]) for place in reads if Path(place).is_absolute())
                         or any(r.casefold() in reads for r in (*row[3], *row[5])))), None)
            if user is None:
                continue
            source = game_file(game, route, rules).read_bytes()
            owner = next((row for row in mods if takes_part(row[1]) and (route in row[3] or route in row[5])), user)
            text, coding = modmerge.decode(raw(owner, route) if route in owner[3] or route in owner[5] else source)
            owner[5][route] = modmerge.encode(names.share(text, [name]), coding)
            owner[4].setdefault(route, source)
            routes.add(route)
            told.append(f'{owner[0]}: {route}: {name} was opened to all scripts, {user[0]} reads it and the game keeps it to this script')
        now = check() if told else faults
        if size(now) < size(faults):
            faults = now
            warnings += told
        else:
            for row, new in zip(mods, before):
                row[5].clear()
                row[5].update(new)
    if faults:
        say(f'{len(faults)} script faults with the mods that the game alone lacks')
    while True:
        todo = [(key, rows) for key, rows in sorted(faults.items()) if (key, rows[0]) not in tried]
        if not todo:
            break
        key, rows = todo[0]
        tried.add((key, rows[0]))
        side, kind, what = key
        route = next((r for r in routes if r.casefold() == rows[0][0]), None)
        if route is None or not rows[0][1]:
            continue
        text, owners = texts(route)
        inside = next((name for k, name, first, last in names.definitions(text) if k == 'function' and first < rows[0][1] <= last + 1), None)
        source = game_file(game, route, rules)
        if inside is None:
            continue
        called = what.split(':')[0] if kind == 'arguments' else None
        ways = []
        for row in owners:
            if not takes_part(row[1]):
                continue
            coding = modmerge.decode(raw(row, route))[1]
            mine = modmerge.decode(raw(row, route))[0].replace('\r\n', '\n')
            old = modmerge.decode(row[2][route])[0].replace('\r\n', '\n') if route in row[2] and row[2][route] != (source.read_bytes() if source else None) else None
            first = modmerge.decode(row[3][route].read_bytes())[0].replace('\r\n', '\n') if route in row[3] else None
            theirs = modmerge.decode(source.read_bytes())[0].replace('\r\n', '\n') if source else None
            for why, name, other in ((f'{called} as the game of the mod has it', called, old), (f'{inside} as the mod has it', inside, first),
                                     (f'{inside} as this game has it', inside, theirs)):
                if name and other and (new := _swapped(mine, name, other)) is not None:
                    ways.append((row, why, modmerge.encode(new, coding)))
        for row, why, data in ways:
            before = row[5].get(route)
            row[5][route] = data
            now = check((side,))
            if key not in now and sum(map(len, now.values())) < sum(len(r) for k, r in faults.items() if k[0] == side):
                faults = {**{k: r for k, r in faults.items() if k[0] != side}, **now}
                warnings.append(f'{row[0]}: {route}: {kind} {what} in {inside} was put right with {why}')
                say(warnings[-1])
                break
            if before is None:
                del row[5][route]
            else:
                row[5][route] = before
    faults = check()
    for (side, kind, what), rows in sorted(faults.items()):
        warnings.append(f'Script fault left on {side}: {kind} {what}, {rows[0][0]} line {rows[0][1]}')
    if faults:
        say(f'{len(faults)} script faults left')
    return warnings


def plan(game, folders, rules):
    """What puts the overrides of these mods onto the files the game has now: {writes: {route: bytes}, files: [...], warnings: [...]}."""
    writes, report, warnings, apart = {}, [], [], []
    used, mods, whole = names.Used(Path(game), rules), [], []
    lists, later, read = name_lists(), [], {}
    kept = json.loads(ADDITIONS.read_text(encoding='utf-8'))['kept']
    for name in folders:
        root = packs.folder(game, name)
        bases, overrides = read_bases(root), modmerge._files(root / rules['dir'])
        now, new = dict(bases), {}
        if not takes_part(root):  # its scripts are read below, as what the game loads beside the others; nothing of it is written
            apart.append(name)
        for route, path in overrides.items() if takes_part(root) else ():
            source = game_file(game, route, rules)
            if source is None:
                continue
            theirs = source.read_bytes()
            base = bases.get(route)
            if base == theirs:
                if (rule := list_rule(route)) and path.read_bytes() != theirs:  # the rules of a list hold also for a copy made from this game
                    later.append((now, new, rule, base, theirs, path.read_bytes()))
                continue
            now[route] = theirs
            if base is None:
                continue  # by somebody else, for the game it was installed in
            mine = path.read_bytes()
            if mine == theirs:
                continue
            row = {'mod': name, 'path': route, 'clashes': [], 'whole': False}
            try:
                listed = list_rule(route)
                if any(b'\0' in raw and raw[:2] not in (b'\xff\xfe', b'\xfe\xff') for raw in (base, theirs, mine)):
                    row['whole'] = True
                elif listed:
                    later.append((now, new, listed, base, theirs, mine))
                elif _replaces(base, mine):
                    row['whole'] = True
                else:
                    kind = PurePosixPath(route).suffix.casefold()
                    script, old, stock, ours = kind in rules['merge']['scripts'], base, theirs, mine
                    if script:
                        encoding = modmerge.decode(theirs)[1]
                        old, stock, ours = (modmerge.encode(t, encoding) for t in names.settled(*(modmerge.decode(raw)[0] for raw in (base, theirs, mine))))
                    data, clashes = modmerge.merge_files(old, [('', stock), (name, ours)], kind in rules['merge']['keyvalues'], script)
                    row['clashes'] = [c['where'] for c in clashes]
                    if script:
                        whole.append((name, route, new, data, base, theirs, mine))
                    if data != mine:
                        new[route] = data
            except (ValueError, IndexError, UnicodeError) as error:
                now[route] = base  # tried again the next time
                warnings.append(f'{name}: {route} could not be put onto the file of this game and stays as it is: {error}')
                continue
            report.append(row)
        for route, raw in bases.items():  # scripts of the mod that only the game it was made for loads
            source = game_file(game, route[len(LISTED):], rules) if route.startswith(LISTED) else None
            if source is None:
                continue
            route = route[len(LISTED):]
            text, encoding = modmerge.decode(new.get(route) or (overrides[route].read_bytes() if route in overrides else source.read_bytes()))
            more = names.listed_again(text, modmerge.decode(raw)[0], _listed_names(overrides, rules), _rules()['sides'])
            if more != text:
                new[route] = modmerge.encode(more, encoding)
                now.setdefault(route, source.read_bytes())
                report.append({'mod': name, 'path': route, 'clashes': [], 'whole': False, 'listed': True})
        for at, rule in enumerate(lists):
            source = game_file(game, rule['file'], rules)
            own = {path.relative_to(root).as_posix(): path for path in names.scripts(root, rules)}
            old = _list_names(bases.get(rule['file']) or bases.get(LISTED + rule['file']) or b'', rule)
            with_it = {route: raw for other in lists if other.get('each') for name in _list_names(bases.get(other['file']) or bases.get(LISTED + other['file']) or b'', other)
                       if (raw := bases.get(route := LISTED + other['each'].format(name=name)))}  # the files of names that came with the mod
            mine = _reads({**own, **overrides, **with_it}, rule, {rule['file']}) | {name for name in old if rule.get('each', '').format(name=name) in overrides}
            read.setdefault(at, set()).update(mine)
            if source and rule['file'] not in overrides and LISTED + rule['file'] in bases and (mine & set(old)) - set(_list_names(source.read_bytes(), rule)):
                later.append((now, new, rule, bases[LISTED + rule['file']], source.read_bytes(), bases[LISTED + rule['file']]))  # reads a name that this game lacks
        for path in names.scripts(root, rules):
            route = path.relative_to(root / rules['dir']).as_posix() if path.is_relative_to(root / rules['dir']) else None
            source = game_file(game, route, rules) if route else None
            used.add(modmerge.decode(new.get(route) or path.read_bytes())[0], modmerge.decode(source.read_bytes())[0] if source else '')
            used.quote(modmerge.decode(path.read_bytes())[0])
            used.makes(modmerge.decode(path.read_bytes())[0])
        mods.append((name, root, bases, overrides, now, new))
    carried = {}
    for _, _, _, overrides, _, _ in mods:
        for route, path in overrides.items():
            carried.setdefault(route.casefold(), []).append(path)
    out_of = {}
    for now, new, rule, base, theirs, mine in later:  # what every mod reads is known now
        route, wanted = rule['file'], read[lists.index(rule)]
        # a name with a file of its own is never lost: the game ends when one of its own things names it
        needed = functools.partial(used.reads, rule['enum']) if rule.get('enum') else (lambda name: True) if rule.get('each') else lambda name: False
        text = names.list_merged(*(modmerge.decode(raw)[0] for raw in (base, theirs, mine)), needed, wanted.__contains__, rule.get('line', '{name}'))
        who = next(row[0] for row in mods if row[5] is new)
        text, lost = _with_files(game, rule, text, carried, rules)  # the files a mod was made from are for comparing: none is given to a game that lacks it
        for name, why in lost:
            out_of.setdefault((rule['file'], name, why), []).append(who)
        if base == theirs and sorted(_names(text, rule)) == sorted(_names(modmerge.decode(mine)[0], rule)):
            continue  # its own order and notes stay
        if (data := modmerge.encode(text, modmerge.decode(theirs)[1])) != (mine if route in now else theirs):
            new[route] = data
            now.setdefault(route, theirs)
    warnings += [f'{file}: {name} is left out, {why} (named by {len(who)} mods: {", ".join(sorted(who)[:3])}{" and others" if len(who) > 3 else ""})'
                 for (file, name, why), who in out_of.items()]
    import script_faults  # noqa: PLC0415  (ReWire)
    used.loaded = frozenset(script_faults.functions_made(script_faults.script_set(Path(game), rules)))
    for name, root, bases, overrides, now, new in mods:  # the parts that this game took out and the mods bring are started again
        for held, raw in bases.items():
            route = held[len(LISTED):]
            source = game_file(game, route, rules) if held.startswith(LISTED) and PurePosixPath(route).suffix.casefold() in rules['merge']['scripts'] else None
            if source is None or route in overrides:
                continue
            text, encoding = modmerge.decode(new.get(route) or source.read_bytes())
            more, lost = names.with_calls(text.replace('\r\n', '\n'), modmerge.decode(raw)[0].replace('\r\n', '\n'), used.brought)
            warnings += [f'{name}: {route}: no place was found for {line}, which the game of the mod has' for line in lost]
            if more != text.replace('\r\n', '\n'):
                new[route] = modmerge.encode(more.replace('\n', '\r\n' if '\r\n' in text else '\n'), encoding)
                now.setdefault(route, source.read_bytes())
                report.append({'mod': name, 'path': route, 'clashes': [], 'whole': False, 'started': True})
    makers = functools.cache(lambda: names.shared_makers(Path(game), rules))
    for name, route, new, data, *raws in whole:  # what every mod uses is known now
        text, encoding = modmerge.decode(data)
        text = names.whole(text, *(modmerge.decode(raw)[0] for raw in raws), used, kept['registers'],
                           [row['function'] for row in kept['functions'] if row['script'].casefold() == route.casefold()])
        text, moves = names.moved_out(text, *(modmerge.decode(raw)[0].replace('\r\n', '\n') for raw in raws), lambda n: len(makers().get(n, ())) == 1)
        for function, (old, changed) in moves.items():  # the mod's change goes to where the game has the function now
            other = next(iter(makers()[function]))
            source = game_file(game, other, rules).read_bytes()
            held = next(row for row in mods if row[5] is new)
            there, coding = modmerge.decode(new.get(other) or (held[3][other].read_bytes() if other in held[3] else source))
            new[other] = modmerge.encode(names.moved_in(there, function, old, changed), coding)
            held[4].setdefault(other, source)
            report.append({'mod': name, 'path': other, 'clashes': [], 'whole': False, 'moved': function})
        mine = modmerge.decode(raws[2])[0]
        if names.sound(mine) and not names.sound(text):
            warnings.append(f'{name}: {route} does not fit the file of this game and stays as it is')
            text = mine
            new.pop(route, None)
        if (data := modmerge.encode(text, encoding)) != raws[2]:
            new[route] = data
    _shared_changes(whole, kept['functions'])
    news = {root: new for _, root, _, _, _, new in mods}
    closed = names.not_shared(Path(game), [root for _, root, *_ in mods], rules,
                              lambda root, route, path: modmerge.decode(news[root].get(route) or path.read_bytes())[0])
    texts = {}
    for name, root, bases, overrides, now, new in mods:
        try:
            for route, data in _additions(game, root, {**{r: p.read_bytes() for r, p in overrides.items()}, **new}, rules, closed.get(root, {}), used.there).items() if takes_part(root) else ():
                new[route] = data
                now[route] = game_file(game, route, rules).read_bytes()
                report.append({'mod': name, 'path': route, 'clashes': [], 'whole': False, 'added': True})
        except ValueError as error:
            warnings.append(f'{name}: a function that the game lacks could not be added: {error}')
        for route, path in overrides.items() if takes_part(root) else ():
            if path.suffix.casefold() in rules['merge']['scripts']:  # as the compiler wants them, also what an older build of the mod has wrong
                text, encoding = modmerge.decode(new.get(route) or path.read_bytes())
                source = game_file(game, route, rules)
                if (right := modmerge.globals_first(text, modmerge.decode(source.read_bytes())[0] if source else '')) != text:
                    new[route] = modmerge.encode(right, encoding)
        texts[root] = {(path := p.relative_to(root).as_posix()): modmerge.decode(new.get(path[len(rules['dir']) + 1:]) or p.read_bytes())[0]
                       for p in names.scripts(root, rules)}
    try:
        route, brought = _registrations(game, mods, texts, rules, used)
    except ValueError as error:
        route, brought = None, {}
        warnings.append(f'Names that the game does not register could not be added: {error}')
    for name, root, *_, now, new in mods:
        if root in brought:
            new[route], now[route] = brought[root], game_file(game, route, rules).read_bytes()
            texts[root][f"{rules['dir']}/{route}"] = modmerge.decode(new[route])[0]
            report.append({'mod': name, 'path': route, 'clashes': [], 'whole': False, 'added': True})
    for (root, path), functions in names.clashes(Path(game), texts, rules).items():
        if not takes_part(root):
            continue
        name, *_, now, new = next(row for row in mods if row[1] == root)
        text = names.renamed(texts[root][path], functions, re.sub(r'\W', '', name))
        report.append({'mod': name, 'path': path, 'clashes': [], 'whole': False, 'renamed': functions})
        if path.startswith(rules['dir'] + '/'):
            new[path[len(rules['dir']) + 1:]] = modmerge.encode(text, modmerge.decode((root / path).read_bytes())[1])
        else:
            writes[f"{rules['mods_dir']}/{name}/{path}"] = modmerge.encode(text, modmerge.decode((root / path).read_bytes())[1])
    final = {}  # a start that was brought back stays only when its function is in the scripts as they are now
    for name, root, bases, overrides, now, new in mods:
        for path in names.scripts(root, rules):
            route = path.relative_to(root / rules['dir']).as_posix() if path.is_relative_to(root / rules['dir']) else None
            final[root, route or path] = modmerge.decode(new.get(route) or path.read_bytes())
    made = {found for text, _ in final.values() for found in names.MAKES.findall(names.strip_comments(text))}
    quoted = names.Used(Path(game), rules)
    for text, _ in final.values():
        quoted.quote(text)
    functions = [rule['call'] for rule in kept['registers'] if rule.get('function')]
    used.reads('', '')  # a name that stands by itself in any script is a name of the scripts: a function, a member of a struct, a variable
    standing = made | used.loaded | names.standing(used._texts) | set().union(*(names.standing(names.strip_comments(text)) for text, _ in final.values()))
    for (root, route), (text, encoding) in final.items():
        row = next(row for row in mods if row[1] == root)
        if not takes_part(root):
            continue
        source = game_file(game, route, rules) if isinstance(route, str) else None
        old = {line.strip() for line in names.strip_comments(modmerge.decode(row[2][route])[0]).split('\n')} if source and route in row[2] else set()
        theirs = {line.strip() for line in names.strip_comments(modmerge.decode(source.read_bytes())[0]).split('\n')} if source else set()

        def stays(plain):
            if (found := names.STARTS.fullmatch(plain)) and used.brought(found[1]) and found[1] not in made:
                return False
            if plain in old and plain not in theirs and (found := names.REGISTERS.match(plain)):  # a registration that was brought back
                if any(fnmatch.fnmatchcase(found[1], call) for call in functions) and found[2] not in made and found[2] not in used.loaded:
                    return False  # it registers a function that no script has any more
                reads = [rule['read'] for rule in kept['registers'] if rule.get('read') and rule['call'] == found[1]]
                return quoted.quoted(found[2]) or any(used.reads(read, found[2]) for read in reads)
            return True

        lines = text.split('\n')
        left = [line for line, plain in zip(lines, names.strip_comments(text).split('\n')) if stays(plain.strip())]
        spelled, changed = names.engine_spelled('\n'.join(left), standing) if isinstance(route, str) else ('', ())
        if len(left) != len(lines) or changed:
            row[5][route] = modmerge.encode(spelled if changed else '\n'.join(left), encoding)
        if changed and source is not None:
            row[4].setdefault(route, source.read_bytes())
        for was, name, count in changed:
            warnings.append(f'{row[0]}: {route}: {count} calls of {was} were written as {name}, the name that the engine has')
    try:
        warnings += repair(game, mods, rules, lambda text: print(text, file=sys.stderr, flush=True))
    except (ValueError, IndexError, UnicodeError, OSError) as error:
        warnings.append(f'The scripts could not be checked: {error}')
    for name, root, bases, overrides, now, new in mods:
        if not takes_part(root):
            if new:
                raise AssertionError(f'{name} is left as it is and got changes: {sorted(new)}')
            continue
        place = f"{rules['mods_dir']}/{name}"
        writes.update({f"{place}/{rules['dir']}/{route}": data for route, data in new.items()})
        now = {route: data for route, data in now.items() if route in overrides or route in new or route.startswith(LISTED)}
        if now != bases:
            writes[f'{place}/{BASES}'] = packed(now)  # also when empty: the mod still takes part
    if apart:
        print(f'{len(apart)} mods do not say what their files were made from ({BASES}) and are left exactly as they are: ' + ', '.join(apart), file=sys.stderr, flush=True)
    return {'writes': writes, 'files': report, 'warnings': warnings, 'left': apart}

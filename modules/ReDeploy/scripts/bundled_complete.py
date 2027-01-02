"""Whether an installed bundled mod is whole and was made by the recipe RUT has now.

The receipt of an install keeps every file of the mod folders with its size, time and hash, and the version of the recipe. A file that is
gone or empty makes the mod incomplete. One with other content was changed by the user or by a merge: that is no fault, and it is hashed
only when its size or time is another. A receipt from before has no list: then the folder must hold what its own lists name."""

import contextlib
import functools
import hashlib
import json
import re
import shutil
import sys
import time
import zipfile
import zlib
from pathlib import Path

import universal_redeploy as redeploy  # puts the folders of the others on the path
import kept_results
import mod_banks
import rut_paths
import rut_reads
import rut_scratch
from universal_resources import file_threads
from universal_transactions import sha256, write_atomic

MANIFEST = 'mod.json'
# What of it a make never reads. Anything else in it, also what is new there, counts as something that the mod is made from.
ABOUT_INSTALLS = frozenset(('label', 'about', 'category', 'order', 'required', 'neededWhen', 'needs', 'needsWhy', 'usedBy', 'worksWithout', 'plugins', 'holds'))
LEFT = re.compile(r'(^|/)(__pycache__/|\.)|\.(pyc|log)$|\.before-[^/]*$')  # what programs and editors leave in a folder of RUT


def own_files(mod):
    """What the mod's folder in RUT holds, as 1 value."""
    with rut_reads.quiet():
        return kept_results.digest(json.dumps([[route, counts(mod['folder'] / route)] for route, *_ in kept_results.tree(mod['folder'])
                                               if not route.endswith('/') and not LEFT.search(route)]))


def counts(path):
    """What a file of a mod's folder in RUT says for making the mod, as 1 value: of its mod.json not what only the list and an install read."""
    if Path(path).name == MANIFEST:
        with contextlib.suppress(ValueError, AttributeError):
            value = json.loads(Path(path).read_text(encoding='utf-8-sig'))
            return kept_results.digest(json.dumps({key: row for key, row in value.items() if key not in ABOUT_INSTALLS}, sort_keys=True))
    return kept_results.of_file(path)


@rut_reads.unseen  # a mark in the receipt, nothing in the mod comes from it
def recipe_version(mod):
    """The content of the mod's folder in RUT, with the code of RUT that its recipe can reach. The same in every copy of RUT.
    While no file of both has another size or time, the last answer holds and no file is read."""
    own = [row for row in kept_results.tree(mod['folder']) if not row[0].endswith('/') and not LEFT.search(row[0])]
    state = kept_results.digest(json.dumps([sys.version, own, _code_state() if mod['recipe'] else '']))
    place = rut_paths.WORKSPACE / 'cache/code-versions' / f"recipe-{kept_results.digest(str(mod['folder']))[:32]}.json"
    with contextlib.suppress(OSError, ValueError, KeyError, TypeError):
        kept = json.loads(place.read_bytes())
        if kept['state'] == state:
            return kept['version']
    version = _recipe_version(mod, [route for route, *_ in own])
    with contextlib.suppress(OSError):  # only saves time
        place.parent.mkdir(parents=True, exist_ok=True)
        write_atomic(place, json.dumps({'state': state, 'version': version}).encode())
    return version


def _recipe_version(mod, routes):
    from code_version import code_version
    rows = [[route, counts(mod['folder'] / route)] for route in routes]
    code = ''
    if mod['recipe']:
        code = code_version([(mod['folder'] / mod['recipe'], None)], _code(), rut_paths.WORKSPACE / 'cache/code-versions')
    return hashlib.sha256(json.dumps([rows, code]).encode()).hexdigest()


@functools.lru_cache(None)  # the code that this program runs is the one it began with
def _code_rows():
    return [(top, *row) for top in ('app', 'foundation', 'modules') for row in kept_results.tree(rut_paths.ROOT / top)
            if row[0].endswith('.py') and not LEFT.search(row[0])]


@functools.lru_cache(None)
def _code_state():
    return kept_results.digest(json.dumps(_code_rows()))


def _code():
    return [rut_paths.ROOT / top / route for top, route, *_ in _code_rows()]


def folders(found, mod):
    """{the folder name it was installed as: where it is now} of the mods of a bundled mod, from scan()['mods']."""
    return {row['folder']: Path(row['path']) for row in _rows(found, mod)}


def _rows(found, mod):
    names = {m.casefold() for m in mod['mods']}
    return [row for row in found if row['id'].casefold() in names]


def _held(root):
    return {route: [size, stamp] for route, size, stamp in kept_results.tree(root) if not route.endswith('/')}


def files(places):
    """{folder: {file: [size, time, hash]}} for the receipt."""
    rows = [(name, root / route, route, row) for name, root in places.items() for route, row in _held(root).items()]
    with file_threads() as pool:
        hashes = pool.map(lambda row: sha256(row[1]), rows)
        out = {name: {} for name in places}
        for (name, _, route, row), value in zip(rows, hashes):
            out[name][route] = [*row, value]
    return out


def lacks(found, receipt, mod):
    """{folder: [files that are missing]} of an installed mod. Empty when it is whole."""
    listed = receipt.get('mod_files')
    out = {}
    for mine in _rows(found, mod):
        name, root = mine['folder'], Path(mine['path'])
        there = {route.casefold(): row for route, row in _held(root).items()}
        if listed is not None:
            gone = [route for route, (size, *_) in listed.get(name, {}).items() if not (row := there.get(route.casefold())) or size and not row[0]]
        else:
            payload = mod['folder'] / mod['payload'] / redeploy.MODS_DIR / name if mod['payload'] else None
            named = {*mod['holds'], *(row['path'] for row in mine.get('issues', ()) if row['kind'] == 'missing_pak'),
                     *mine.get('ownership', {}).get('declared_missing', ()), *(route for route, (size, _) in (_held(payload) if payload else {}).items() if size)}
            gone = [route for route in named if not there.get(route.casefold(), (0,))[0]]
        if gone:
            out[name] = sorted(gone)
    return out


def changed(places, receipt):
    """[file] with other content than was installed. Only one with another size or time is read."""
    out = []
    for name, root in places.items():
        there = _held(root)
        for route, (size, stamp, value) in (receipt.get('mod_files') or {}).get(name, {}).items():
            if (row := there.get(route)) and row != [size, stamp] and (row[0] != size or sha256(root / route) != value):
                out.append(f'{name}/{route}')
    return out


TEXTS = 'made-texts.zip'  # beside the list: the scripts and other texts of the mod, so that 1 that is changed or lost needs no make
LIST, MAKING = 'made.json', 'making'  # beside the output folder of a mod that is made; the folder it is made in until it is whole


def _is_text(path):
    with path.open('rb') as file:
        return b'\0' not in file.read(8192)


def finish(work, mods, recipe=None, own=None):
    """A made mod is whole: write the list of its files, keep its texts and give its output folder the name that an install looks for.
    recipe: the version of the recipe that made it, own: own_files() of then. Both go into the receipt of the game."""
    made = work / MAKING / 'output'
    rows = _held(made)
    with file_threads() as pool, zipfile.ZipFile(work / TEXTS, 'w', zipfile.ZIP_DEFLATED) as texts:
        for route, text in zip(rows, pool.map(_is_text, [made / route for route in rows])):
            if text:
                texts.write(made / route, route)
    (work / LIST).write_text(json.dumps({'mods': mods, 'files': rows, 'recipe': recipe, 'own': own}), encoding='utf-8', newline='\n')
    rut_scratch.publish(work / MAKING / 'output', work / 'output')
    shutil.rmtree(work / MAKING, ignore_errors=True)
    return work / 'output'


def made_by(mod, output):
    """The version of the recipe that made this copy of a mod. None when that is not known: it is never guessed from the recipe of now."""
    if not mod['recipe']:
        return recipe_version(mod)
    with contextlib.suppress(OSError, ValueError, AttributeError, TypeError):
        return json.loads((Path(output).parent / LIST).read_text(encoding='utf-8')).get('recipe')


def made_of(output):
    """{'own': own_files() of when this copy of a mod was made, 'used': the record of rut_reads}, for older()."""
    import bundled_made

    with contextlib.suppress(OSError, ValueError, AttributeError, TypeError):
        own = json.loads((Path(output).parent / LIST).read_text(encoding='utf-8')).get('own')
        return own and {'own': own, 'used': json.loads((Path(output).parent / bundled_made.USED).read_bytes())}


def made_list(output):
    """{file: [size, time]} of a made mod, or None when it has no list."""
    try:
        return json.loads((Path(output).parent / LIST).read_text(encoding='utf-8'))['files']
    except FileNotFoundError:
        return None


def unfinished(work, report=lambda text: None):
    """Why the made mod in a folder cannot be installed, or None when it is whole. One that is being made now is waited for."""
    work = Path(work)
    if (lock := work / f'{MAKING}.lock').is_file():
        said = False
        while True:
            with contextlib.suppress(FileNotFoundError), lock.open('a+b') as stream:
                if rut_scratch.hold(stream):
                    break
            if not lock.is_file():
                break
            if not said:
                report(f'{work.name} is being made by another program. Waiting for its end')
                said = True
            time.sleep(0.5)
    try:
        rows = made_list(work / 'output')
    except (OSError, ValueError, KeyError) as error:
        return f'the list of its files cannot be read: {error}'
    if not (work / 'output').is_dir():
        return 'it was not finished'
    if rows is None:
        return 'it has no list of its files, so it may be unfinished'
    wrong, more = _differing(work, rows)
    found = [f'{len(names)} files {text}, first {names[0]}' for names, text in ((wrong, 'are not as they were made'), (more, 'are there that were not made')) if names]
    return ' and '.join(found) or None


def _texts(work):
    """{file: its checksum} of the texts that are kept beside a made mod."""
    try:
        with zipfile.ZipFile(Path(work) / TEXTS) as texts:
            return {row.filename: row.CRC for row in texts.infolist()}
    except (OSError, zipfile.BadZipFile):
        return {}


def _differing(work, rows):
    """([files that are another or gone], [files that are there and were not made]) of a made mod. A text is read, of the rest the size counts."""
    output = Path(work) / 'output'
    there, texts = _held(output), _texts(work)
    wrong = {route for route, row in rows.items() if route not in there or there[route][0] != row[0]}
    same = [route for route in rows if route in texts and route not in wrong]
    with file_threads() as pool:
        wrong |= {route for route, sum_ in zip(same, pool.map(lambda route: zlib.crc32((output / route).read_bytes()), same)) if sum_ != texts[route]}
    return sorted(wrong), sorted(there.keys() - rows.keys())


def mend(work, mod, into, lay, report):
    """Make only what is wrong in a made mod again: the folder `into` gets the mod as it was made, with its other files as they are.
    lay(source, output, leave): see universal_bundled_mods._lay(). Gives why it cannot be done, or None. Nothing in work is changed."""
    import bundled_made

    work, into = Path(work), Path(into)
    try:
        rows = made_list(work / 'output')
    except (OSError, ValueError, KeyError) as error:
        rows = None
        report(f"{mod['label']}: the list of its files cannot be read: {error}")
    if rows is None:  # then it must hold what every copy of this mod holds
        if why := lacking(work, mod):
            return why
        wrong, more, listed = [], [], {'mods': mod['mods'], 'files': _held(work / 'output')}
    elif not (work / 'output').is_dir():
        return 'it was not finished'
    else:
        wrong, more = _differing(work, rows)
        listed = json.loads((work / LIST).read_text(encoding='utf-8'))
        if lost := sorted({*wrong} - _texts(work).keys()):
            return f'{len(lost)} files are not as they were made and no copy of them is kept, first {lost[0]}'
    lay(work / 'output', into / 'output', {*wrong, *more})
    if wrong:
        with zipfile.ZipFile(work / TEXTS) as texts:
            for route in wrong:
                texts.extract(route, into / 'output')
    (into / LIST).write_text(json.dumps(listed), encoding='utf-8', newline='\n')
    for name in (TEXTS, bundled_made.USED):
        if (work / name).is_file():
            shutil.copyfile(work / name, into / name)
    for names, text in (wrong, 'made new'), (more, 'left out, this mod was made without them'):
        if names:
            report(f"{mod['label']}, {len(names)} files {text}: {', '.join(names)}")
    report(f"{mod['label']}: the other {len(listed['files']) - len(wrong)} files stay as they were made")
    return None


def lacking(work, mod):
    """Why a made mod without a list cannot be whole, by what every copy of it must hold, or None."""
    output = Path(work) / 'output'
    if not output.is_dir():
        return 'it was not finished'
    if (Path(work) / 'work').exists():
        return 'the program that made it has not ended, its work folder is there'
    made = {settings_id(path) for path in (output / redeploy.MODS_DIR).glob('*')}
    lost = [name for name in mod['mods'] if name.casefold() not in made]
    lost += [f'{redeploy.MODS_DIR}/*/{name}' for name in mod['holds'] if not any((output / redeploy.MODS_DIR).glob(f'*/{name}'))]
    ship = output / mod_banks.SHIP
    lost += [f'{mod_banks.SHIP}/{name}.mbnk' for folder in (output / redeploy.MODS_DIR).glob('*') for name in redeploy.sharedaudio.banks_of(folder)
             if not (ship / f'{name}.mbnk').is_file()]
    if lost:
        return 'it lacks ' + ', '.join(lost)
    return None


def adopt(work, mod):
    """Write the list for a mod that an older RUT made, after a look at what it must hold. Gives why not, or None."""
    if why := lacking(work, mod):
        return why
    output = Path(work) / 'output'
    (Path(work) / LIST).write_text(json.dumps({'mods': mod['mods'], 'files': _held(output)}), encoding='utf-8', newline='\n')
    return None


def settings_id(folder):
    """The id of the mod in a folder, lower case, or '' when it holds none."""
    return redeploy._settings(folder)[0].get(redeploy.ID_KEY.casefold(), '').casefold() if (folder / redeploy.SETTINGS_FILE).is_file() else ''


def absent(game, output, found):
    """[file] of a made mod that the game does not have after its install. A mod folder can have got another name, so its id counts."""
    places = {row['id'].casefold(): Path(row['path']) for row in found}
    joined = {name.casefold() for name in (*redeploy.PROFILE['mod_system']['mod_lists'], redeploy.SOUNDS['mod_list'], redeploy.SHARED_AUDIO['list'])}
    held, ids, out, top = {}, {}, [], redeploy.MODS_DIR.casefold()
    for route, (size, _) in sorted(made_list(output).items()):
        parts = route.split('/')
        if route.casefold() == mod_banks.PROJECT.casefold():
            continue  # its rows are joined with those of the game
        if parts[0].casefold() == top and len(parts) > 2:
            name = parts[1]
            if name not in ids:
                ids[name] = places.get(settings_id(output / parts[0] / name)) or Path(game) / parts[0] / name
                held[name] = {row.casefold(): value[0] for row, value in _held(ids[name]).items()}
            rest = '/'.join(parts[2:]).casefold()
            now = held[name].get(rest)
            if now is None and rest in joined:
                continue  # RUT joined it with those of other mods
        else:
            path = Path(game) / route
            now = path.stat().st_size if path.is_file() else None
        if now is None or size and not now:
            out.append(route)
    return out


def older(receipt, mod, used=None):
    """Why RUT would make an installed mod in another way now, or None. used: made_of() of when it was made. With that only what the
    make really used counts, without it all code that the recipe can reach."""
    if not receipt.get('recipe') or receipt['recipe'] == recipe_version(mod):
        return None
    if not used:
        return 'it is not known what it was made with'
    if used['own'] != own_files(mod):
        return 'the files of this mod in RUT are others'
    import universal_tf2port

    return rut_reads.changed(used['used'], universal_tf2port.code_versions())


def parts(places, receipt, gone, outputs):
    """{folder: {file: the same file in a finished copy of the mod}}, or None when not every missing file is in one, by its hash."""
    found = {}
    for name, routes in gone.items():
        for route in routes:
            want = (receipt.get('mod_files') or {}).get(name, {}).get(route)
            source = next((path for top in outputs if want and (path := top / name / route).is_file()
                           and path.stat().st_size == want[0] and sha256(path) == want[2]), None)
            if source is None:
                return None
            found.setdefault(name, {})[route] = source
    return found

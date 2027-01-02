"""Mods that come with RUT: list, install with everything they need, and remove (universal_worker.py bundled).

Each mod is a folder mods/<id> with a mod.json. One that only installs a plugin has it in the plugin's folder, plugins/<name>.
Nothing here names a mod; a new folder is a new mod.
mod.json (format resource-bundled-mod-v1):
  id             default the name of the folder
  label, about   shown text
  category       a key of mods/categories.json, whose order is the list's order
  order          place in the category
  required       true: installed before any other bundled mod. When it fails, only what needs it is left out
  neededWhen     rows of facts about the game's files; the mod is required in a game that fits 1 of them. A row has
                 about       what the game lacks
                 file, bytes a file of the game and a byte pattern (?? = any) that it holds
                 unlessText  a text; the row does not fit when a file of "in" (glob patterns in the game folder) holds it
  needs          ids of bundled mods installed first
  sources        games whose own files the recipe reads (keys of the tf2port profile's "sources")
  plugins        plugin folders of RUT installed through RePlug
  mods           ids (mod.vdf) of the mods it installs; they tell whether it is installed
  payload        folder with our own files, laid out like the game folder
  recipe         Python file with build(job), which makes the rest from the user's own games. Its scripts(job), when it has one,
                 is the part of build that changes the game's scripts; it also runs before an install, to find what does not fit
  sounds         name of the sound bank for what the animations of the port play, default its own; mods may share 1 bank.
                 A recipe that makes a bank itself does not need it. false: the mod plays nothing of its own, its copies of the
                 game's scripts only name what the game names itself
A mod can be offered only when its folder has all it names; until then the list says what is missing.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_reads  # noqa: E402
import rut_scratch  # noqa: E402

if __name__ == '__main__':
    rut_reads.start()  # before anything else of RUT is read

from dataclasses import dataclass, field  # noqa: E402
from typing import Callable  # noqa: E402
import argparse  # noqa: E402
import contextlib  # noqa: E402
import functools  # noqa: E402
import glob  # noqa: E402
import importlib.util  # noqa: E402
import json  # noqa: E402
import os  # noqa: E402
import re  # noqa: E402
import shutil  # noqa: E402
import time  # noqa: E402

sys.path.append(str(rut_paths.ROOT / 'modules/ReAudition/audio_authoring'))
import rut_job_log  # noqa: E402
import mod_banks  # noqa: E402
import port_sounds  # noqa: E402
import sound_names  # noqa: E402
from bank_states import is_authored  # noqa: E402
from bundled_progress import Progress, measured  # noqa: E402
import bundled_complete  # noqa: E402
import bundled_kept  # noqa: E402
import bundled_made  # noqa: E402
import bundled_preflight  # noqa: E402
import replaced_names  # noqa: E402
import step_graph  # noqa: E402
import universal_mod_packs as packs  # noqa: E402
import universal_mod_rebase as modrebase  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402
import universal_replug as replug  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from universal_cleanup import cache_session  # noqa: E402
from universal_map_delivery_run import GameRunning  # noqa: E402
from universal_mod_files import add_start_functions  # noqa: E402
from universal_transactions import inside, same_content, sha256, until_released, write_atomic  # noqa: E402

FOLDER = rut_paths.MODS
FORMAT = 'resource-bundled-mod-v1'
RECEIPT = 'bundled-mods.json'  # in ReDeploy's backup folder of the game
LISTS = ('needs', 'sources', 'plugins', 'mods', 'game_scripts', 'holds')  # holds: files of its mod that other mods read
GAME_SCRIPTS = 'platform/scripts/vscripts'


@dataclass
class Job:
    """What a recipe gets. It writes only below output (laid out like the game folder) and work (scratch).

    A recipe can write only inside make(): what it leaves is not finished until its sounds have the names of the sound bank.
    addition: id of the mod to make beside the installed one, with only what that lacks. Its paks and banks have their own names.
    """

    game: Path
    sources: dict
    place: Path
    work: Path
    report: Callable = field(default=lambda text: None)
    addition: str | None = None
    recipe_runs: bool = False
    mod: dict = field(default_factory=dict)

    @property
    def output(self):
        if not self.recipe_runs:
            raise RuntimeError('A recipe only runs in universal_bundled_mods.make(), which also finishes what the recipe leaves')
        return self.place

    def folder_of(self, name):
        """The folder of a mod that this one needs: in the game, or where it is being made beside this one."""
        there = packs.folder(self.game, name)
        return there if there.is_dir() else bundled_made.beside(self.mod, name) or there

    def own_name(self, name):
        """The name of a pak or bank of this mod: another one when it stands beside the mod that has name."""
        return f'{name}_{self.addition.casefold()}' if self.addition else name

    @contextlib.contextmanager
    def finished(self, mod):
        """Run a recipe in this block. What it left gets its sounds and its missing start functions at the end."""
        self.recipe_runs = True
        try:
            yield self
        finally:
            self.recipe_runs = False
        _sounds(mod, self)
        _start_functions(self)


def read_manifest(path):
    try:
        value = json.loads(path.read_text(encoding='utf-8-sig'))
    except ValueError as error:
        raise ValueError(f'{path} is not valid JSON: {error}') from error
    if not isinstance(value, dict) or value.get('format') != FORMAT:
        raise ValueError(f'{path} is not in the format {FORMAT}')
    for key in ('label', 'about', 'category'):
        if not isinstance(value.get(key), str) or not value[key].strip():
            raise ValueError(f'{path} has no {key}')
    for key in LISTS:
        rows = value.setdefault(key, [])
        if not isinstance(rows, list) or not all(isinstance(r, str) and r for r in rows):
            raise ValueError(f'{path}: {key} is not a list of names')
    folder = path.parent
    for key in ('payload', 'recipe'):
        if value.get(key) is not None and not inside(folder / value[key], folder, strict=True):
            raise ValueError(f'{path}: {key} is outside the mod folder')
    for row in value.setdefault('neededWhen', []):
        if not (row.get('file') and row.get('bytes')) and not (row.get('unlessText') and row.get('in')):
            raise ValueError(f'{path}: a row of neededWhen has neither file and bytes nor unlessText and in')
    if not value['plugins'] and not value['mods']:
        raise ValueError(f'{path} installs no plugin and no mod')
    return {'order': 0, 'required': False, 'payload': None, 'recipe': None, 'sounds': None, 'id': folder.name, **value, 'folder': folder}


@rut_reads.unseen  # of each mod what it is made from counts by itself, see bundled_complete.counts(), and not that of all others
def catalog(folder=None):
    """({id: manifest} in list order, [{id, label}] categories). A wrong manifest or an unknown need is an error."""
    folder = folder or FOLDER
    categories = json.loads((folder / 'categories.json').read_text(encoding='utf-8'))
    place = {row['id']: at for at, row in enumerate(categories)}
    mods = [read_manifest(path) for path in rut_paths.mod_entries(folder).values()]
    for mod in mods:
        if mod['category'] not in place:
            raise ValueError(f"{mod['id']} has an unknown category: {mod['category']}")
    mods = {m['id']: m for m in sorted(mods, key=lambda m: (place[m['category']], m['order'], m['id']))}
    for ident in mods:
        resolve(mods, [ident])
    return mods, categories


def _lacks(game, rows):
    """What the game lacks by its own files: the "about" of each row that fits."""
    read = functools.cache(lambda path: path.read_bytes())
    out = []
    for row in rows:
        if row.get('file'):
            path = game / row['file']
            pattern = b''.join(b'.' if b == '??' else re.escape(bytes.fromhex(b)) for b in row['bytes'].split())
            if not path.is_file() or not re.search(pattern, read(path), re.DOTALL):
                continue
        text = row.get('unlessText', '').encode()
        if text and any(text in read(path) for given in row['in'] for path in game.glob(given)):
            continue
        out.append(row.get('about', ''))
    return out


def for_game(game, mods):
    """The mods, with those required that this game needs by its files, and what the game lacks without them."""
    lacks = {i: _lacks(game, m['neededWhen']) for i, m in mods.items()}
    return {i: {**m, 'required': m['required'] or bool(lacks[i]), 'lacks': lacks[i]} for i, m in mods.items()}


def resolve(mods, wanted):
    """The wanted ids and all they need, each after what it needs."""
    out = []

    def add(ident, asking):
        if ident not in mods:
            raise ValueError(f'No bundled mod named {ident}' + (f' (needed by {asking[-1]})' if asking else ''))
        if ident in asking:
            raise ValueError('Bundled mods need each other in a circle: ' + ', '.join([*asking, ident]))
        if ident in out:
            return
        for need in mods[ident]['needs']:
            add(need, [*asking, ident])
        out.append(ident)

    for ident in [m for m, row in mods.items() if row['required']] + list(wanted):
        add(ident, [])
    return out


def _receipt_path(game):
    return game / redeploy.BACKUP_DIR / RECEIPT


def _used_path(game, ident):
    """What an installed mod was made with, see bundled_complete.made_of()."""
    return game / redeploy.BACKUP_DIR / 'used-of-rut' / f'{ident}.json'


def _used(game, ident, version):
    """It stands for 1 version of the recipe, so that of another make never counts."""
    with contextlib.suppress(OSError, ValueError, KeyError):
        row = json.loads(_used_path(game, ident).read_bytes())
        return row['made'] if row['recipe'] == version else None


def _rows(game):
    path = _receipt_path(game)
    return json.loads(path.read_text(encoding='utf-8')) if path.is_file() else {}


def _journal(game, transaction):
    try:
        return json.loads((game / redeploy.BACKUP_DIR / transaction / redeploy.BACKUPS.journal).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return None


def _undone(game, transaction):
    """True when a transaction was rolled back, and that was not itself rolled back."""
    by = (_journal(game, transaction) or {}).get('rolled_back_by')
    return bool(by) and not _undone(game, by)


def _can_change(game, transaction):
    """True when a transaction is undone, or it or what undid it last can still be rolled back."""
    if _undone(game, transaction):
        return True
    while by := (_journal(game, transaction) or {}).get('rolled_back_by'):
        transaction = by
    return redeploy.BACKUPS.can_undo(game, transaction)


def _standing(game, row):
    """The row that counts: the one from before every change that ReDeploy rolled back since."""
    while row and row.get('transaction') and _undone(game, row['transaction']):
        row = row.get('before')
    return row


def _receipt(game):
    """What each installed bundled mod brought, by its id."""
    rows = {ident: _standing(game, row) for ident, row in _rows(game).items()}
    return {ident: row for ident, row in rows.items() if row and not row.get('removed')}


def _record(game, ident, row, transaction):
    """Note what a transaction made of a bundled mod (row None: removed). The row from before stays with it for as long as it can be rolled back."""
    rows = _rows(game)
    before = _standing(game, rows.get(ident))
    row = row or {'removed': True}
    if transaction and _can_change(game, transaction):
        row = {**row, 'transaction': transaction, 'before': before}
    link = row
    while link.get('before'):  # a change whose backup is gone cannot be undone, so what was before it is not needed
        link['before'] = link = dict(link['before'])
        if not (link.get('transaction') and _can_change(game, link['transaction'])):
            link.pop('before', None)
            link.pop('transaction', None)
    if row.get('removed') and 'transaction' not in row:
        rows.pop(ident, None)
    else:
        rows[ident] = row
    _receipt_path(game).parent.mkdir(parents=True, exist_ok=True)
    write_atomic(_receipt_path(game), (json.dumps(rows, indent=2) + '\n').encode())


def _state(game):
    """What tells which bundled mods are there: enabled mod ids and RePlug's view of the plugins that come with RUT."""
    scan = redeploy.scan(game)
    shown = replug.listing(game)
    return {
        'mods': {m['id'].casefold() for m in scan['mods'] if m['valid'] and m['enabled']},
        'found': scan['mods'],
        'plugins': {info['id']: info for info in shown['bundled']},
    }


def _plugin_files(state, name):
    """The DLLs that bring a plugin, in lower case: its own, and the pack it is a part of."""
    info = state['plugins'].get(name, {'files': []})
    packs_of = [i for i in state['plugins'].values() if name in [p['id'] for p in i.get('parts', ())]]
    return [f.replace('\\', '/').rsplit('/', 1)[-1].lower() for i in (info, *packs_of) for f in i['files']]


def _missing(mod, state):
    """What RUT itself lacks to install this mod."""
    out = []
    for name in mod['plugins']:
        info = state['plugins'].get(name)
        if info is None:
            out.append(f'RUT has no plugin {name}')
        elif not info['installed'] and not info['sources']:
            out.append(f"{info['label']} is not built")
    out += [f'{mod[key]} is not in the mod folder' for key in ('payload', 'recipe') if mod[key] and not (mod['folder'] / mod[key]).exists()]
    if mod['mods'] and not mod['payload'] and not mod['recipe']:
        out.append('It has no files and no recipe yet')
    return out


def _installed(mod, state):
    return all(m.casefold() in state['mods'] for m in mod['mods']) and all(
        state['plugins'].get(p, {}).get('installed') for p in mod['plugins']
    )


def _sources(names, chosen=None):
    profile = tf2port.load_profile()
    return {n: tf2port.find_source(profile, n, (chosen or {}).get(n)) for n in names}


def listing(game, chosen=None):
    game = redeploy.game_root(game)
    mods, categories = catalog()
    mods = for_game(game, mods)
    state, receipt = _state(game), _receipt(game)
    found = _sources({s for m in mods.values() for s in m['sources']}, chosen)
    games = tf2port.load_profile()['sources']
    rows = []
    for ident, mod in mods.items():
        chain = [i for i in resolve(mods, [ident]) if i == ident or not _installed(mods[i], state)]
        missing = [(f"{mods[i]['label']}: " if i != ident else '') + text for i in chain for text in _missing(mods[i], state)]
        sources = dict.fromkeys(s for i in chain for s in mods[i]['sources'])
        rows.append({
            'id': ident, **{k: mod[k] for k in ('label', 'about', 'category', 'required', 'needs')},
            'installed': _installed(mod, state), 'installed_by_rut': ident in receipt,
            'available': not missing, 'missing': missing,
            'also': [mods[i]['label'] for i in chain if i != ident],
            'sources': [{'id': s, 'game': games[s].get('id', s), 'label': games[s]['label'], 'found': found[s] is not None} for s in sources],
        })
    return {'ok': True, 'game': str(game), 'categories': categories, 'mods': rows}


def _check_settings(folder):
    """The game leaves out a mod with wrong settings, such as a digit in its id, and says so only in its log."""
    for root in sorted(p for p in (folder / redeploy.MODS_DIR).glob('*') if (p / redeploy.SETTINGS_FILE).is_file()):
        if problems := redeploy._settings(root)[1]:
            raise ValueError(f'The game would leave out the mod {root.name}: ' + '; '.join(problems))


@contextlib.contextmanager
def _for_game(game):
    """Everything the build asks or starts without naming a game means this one, not the game of the settings."""
    before = os.environ.get(redeploy.GAME_ENV)
    os.environ[redeploy.GAME_ENV] = str(game)
    try:
        yield
    finally:
        if before is None:
            del os.environ[redeploy.GAME_ENV]
        else:
            os.environ[redeploy.GAME_ENV] = before


def _recipe(mod):
    path = mod['folder'] / mod['recipe']
    spec = importlib.util.spec_from_file_location('rut_bundled_' + mod['id'].replace('-', '_'), path)
    recipe = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(recipe)
    return recipe


def change_scripts(mod, game, sources, work):
    """What a recipe can tell before it converts anything, below work: its check, or else its changes to the scripts of the game.
    Raises what does not fit."""
    tf2port._porter_modules()
    recipe = _recipe(mod)
    ahead = getattr(recipe, 'check', None) or getattr(recipe, 'scripts', None)
    if not ahead:
        return
    output, scratch = work / 'output', work / 'work'
    scratch.mkdir(parents=True)
    if mod['payload']:
        shutil.copytree(mod['folder'] / mod['payload'], output, dirs_exist_ok=True)
    job = Job(game, sources, output, scratch, recipe_runs=True, mod=mod)
    with _for_game(game):
        ahead(job)


def make(mod, game, sources, work, report, addition=None):
    """Make everything a bundled mod installs, below a new folder work/output. Installs and staged packages both come from here.
    That folder is there only when the mod is whole, with the list of its files beside it: see bundled_complete. addition: see Job."""
    version = (bundled_complete.recipe_version(mod), bundled_complete.own_files(mod)) if mod['recipe'] else ()
    with (lock := work / f'{bundled_complete.MAKING}.lock').open('a+b') as stream:  # an install that wants this mod waits for it
        rut_scratch.hold(stream)
        output = _make(mod, game, sources, work, report, addition, version)
    with contextlib.suppress(OSError):  # an install looks at it now: nobody holds it, so the mod counts as ended
        lock.unlink()
    return output


def _make(mod, game, sources, work, report, addition, version=()):
    tf2port._porter_modules()
    from resource_model.concurrency import limit_root

    limit_root()  # the memory limit counts everything the build starts, whoever calls this
    output = work / bundled_complete.MAKING / 'output'
    bundled_kept.whole(mod, game, sources, output, report, addition, lambda told: _fill(mod, game, sources, output, work / 'work', told, addition))
    return bundled_complete.finish(work, mod.get('mods', []), *version)


def _fill(mod, game, sources, output, scratch, report, addition):
    """Make the mod into the new folder output."""
    output.mkdir(parents=True)
    scratch.mkdir()
    if mod['payload']:
        shutil.copytree(mod['folder'] / mod['payload'], output, dirs_exist_ok=True)
    _check_settings(output)  # before a build of many minutes
    if mod['recipe']:
        recipe = _recipe(mod)
    job = Job(game, {s: sources[s] for s in mod['sources']}, output, scratch, report, addition, mod=mod)
    # Each program of the build trims the kept work when it ends, but not while this lease is held.
    with cache_session(rut_paths.WORKSPACE / 'cache/source-content'), job.finished(mod):
        if mod['recipe']:
            with _for_game(game):
                recipe.build(job)
        if addition:
            _name_addition(mod, output, addition)
    for folder in sorted(p for p in (output / redeploy.MODS_DIR).glob('*') if p.is_dir()):
        modrebase.carry(folder, game, redeploy.OVERRIDES)
    _check_settings(output)


def _name_addition(mod, output, addition):
    """Give the mod a recipe made as an addition its own folder."""
    roots = [p for p in (output / redeploy.MODS_DIR).iterdir() if p.is_dir()]
    if [redeploy._settings(p)[0].get(redeploy.ID_KEY.casefold()) for p in roots] != [addition]:
        raise ValueError(f"{mod.get('label', mod['id'])} cannot be made as an addition to what is installed")
    if roots[0].name != addition:
        tf2port.rename_mod(roots[0], addition)


def _sounds(mod, job):
    """The sounds that a finished port names, for a mod that has no sound bank yet: in its animations, settings and texts,
    and in the game's own scripts that only run because of this mod (game_scripts, file name patterns)."""
    if mod['sounds'] is False:
        return
    # mod['mods'] has the ids of the mods, and a folder can have another name.
    folders = sorted(p for p in (job.place / redeploy.MODS_DIR).glob('*') if p.is_dir())
    packages = sorted(p for folder in folders for p in (folder / 'paks/Win64').glob('*.rpak'))
    asks = packages or any(sound_names.text_files(folders))
    if not asks or any((job.place / mod_banks.SHIP).glob('*.mbnk')):
        return
    owner = packages[0].parents[2] if packages else folders[0]
    made = mod_banks.add_bank(
        job.game, owner, job.place, job.work / 'port-sounds', job.own_name(mod['sounds'] or 'resource_' + mod['id'].replace('-', '_')),
        sources=list(job.sources.values()), packages=packages,
        scripts=[*folders, *(p for shape in mod['game_scripts'] for p in sorted((job.game / GAME_SCRIPTS).rglob(shape)) if p.is_file())])
    for _, text in port_sounds.messages(made):
        job.report(text)


def _start_functions(job):
    tf2port._porter_modules()
    import material_callbacks

    for folder in sorted(p for p in (job.place / redeploy.MODS_DIR).glob('*') if p.is_dir()):
        material_callbacks.add(folder, job.report)
        if added := add_start_functions(folder):
            job.report(f'{folder.name}: start functions added for the sides without one, in ' + added[0].name)


def _check_slots(game, output):
    """Refuse widgets that read an engine slot, such as a font, that neither the game nor an enabled mod fills: the game would crash."""
    rule = redeploy._rule('engine_slot')
    if not rule:
        return
    from rui_engine_slots import package_slots

    decoder = rut_paths.ROOT / 'build/resource_universal.exe'
    missing, filled = {}, {}
    made = sorted((output / redeploy.MODS_DIR).glob(f'*/{redeploy.PAKS_DIR}/*/*.rpak'))
    tf2port._porter_modules()
    from resource_model.concurrency import ProgramPool

    with ProgramPool(name='engine slots of a package', size=lambda pak, decoder: pak.stat().st_size) as pool:
        rows = list(pool.map(package_slots, made, [decoder] * len(made)))
    for found in rows:
        for kind, row in found.items():
            filled.setdefault(kind, set()).update(row['provides'])
            for slot, users in row['requires'].items():
                missing.setdefault((kind, slot), []).extend(users)
    if not (missing := {key: users for key, users in missing.items() if key[1] not in filled[key[0]]}):
        return
    mods = [Path(m['path']) for m in redeploy.scan(game)['mods'] if m['valid'] and m['enabled']]
    # A package of a mod can be any type; reading its slots is only worth it while something is still missing.
    paks = [p for name in rule['game_paks'] for p in sorted((game / redeploy.PAKS_DIR).glob(f'*/{name}'))]
    paks += [p for mod in mods for p in sorted((mod / redeploy.PAKS_DIR).glob('*/*.rpak'))]
    for pak in paks:
        if not missing:
            return
        rows = package_slots(pak, decoder)
        missing = {key: users for key, users in missing.items() if key[1] not in rows[key[0]]['provides']}
    if missing:
        raise ValueError('Nothing installed fills ' + '; '.join(f'{kind} {slot}, which {users[0]} uses' for (kind, slot), users in sorted(missing.items())))


def _kept_banks(game, output):
    """The sound banks of output that replace an installed one of the same name and keep all its events.
    Several mods share 1 bank, and mod_banks.add_bank makes it with the events of the installed one."""
    events = mod_banks.replaced_events
    return [bank.stem for bank in sorted((output / mod_banks.SHIP).glob('*.mbnk'))
            if events(game / mod_banks.SHIP / bank.name) <= events(bank)]


def _bank_file(path, banks):
    """Whether a file is part of 1 of these banks: the bank, its digest, or a stream (bank name, _, language)."""
    return any(path.stem == bank or path.name.startswith(bank + '_') for bank in banks)


def _bank_of(path):
    """The name of the bank in its folder that a file is part of, or None."""
    return max((bank.stem for bank in path.parent.glob('*.mbnk') if _bank_file(path, [bank.stem])), key=len, default=None)


def _unrecorded_banks(game, output, receipt):
    """The sound banks of output that an installed mod brought before installs were written down: the game does not list them
    as its own and no other mod has them on record."""
    ship = output / mod_banks.SHIP
    listed = {name.casefold() for name in mod_banks.stock_banks(game)}
    recorded = {route.casefold() for row in receipt.values() for route in row.get('files', {})}
    return [bank.stem for bank in sorted(ship.glob('*.mbnk'))
            if bank.stem.casefold() not in listed and f'{mod_banks.SHIP}/{bank.name}'.casefold() not in recorded]


def _claims(game, ident, output, receipt, again=False, mine=lambda route: True):
    """{route: sha256} of what output puts outside mod folders. A file there that is not this mod's own is refused.
    again: the mod is installed already, so a bank nobody has on record is its own.
    mine: whether a route is this mod's, for an output that holds several."""
    prefix = redeploy.MODS_DIR.casefold() + '/'
    own = receipt.get(ident, {}).get('files', {})
    out, kept = {}, None
    for path in redeploy._tree(output):
        route = path.relative_to(output).as_posix()
        if route.casefold().startswith(prefix) or not (route == mod_banks.PROJECT or mine(route)):
            continue
        there = game / route
        if route == mod_banks.PROJECT and there.is_file():
            # Shared by every mod with sounds: it only gets longer, and it stays when a mod is removed.
            if not mod_banks.grows(there, path):
                raise ValueError(f'{route} in the game was changed while the sounds were made')
            continue
        out[route] = sha256(path)
        if there.is_file() and sha256(there) not in (out[route], own.get(route)):
            if kept is None:
                kept = _kept_banks(game, output)
                if again and ident not in receipt:
                    kept += _unrecorded_banks(game, output, receipt)
            if path.parent == output / mod_banks.SHIP and _bank_file(path, kept):
                continue
            raise ValueError(f'{route} is already in the game and is not from this mod')
    return out


def in_place(game, output):
    """Lay the made mods out like the installed ones, for an update of the assets alone: a pak goes into the mod that loads the
    pak of that name now, and every mod folder keeps the settings it has in the game. Returns the folders."""
    state = {m['folder'].casefold(): m for m in redeploy.scan(game)['mods']}
    mods, name_of = output / redeploy.MODS_DIR, redeploy.PAKS['preload_list']
    made = sorted(p for p in mods.iterdir() if (p / redeploy.SETTINGS_FILE).is_file())
    if absent := [p.name for p in made if p.name.casefold() not in state]:
        raise ValueError('Only an installed mod can get new assets alone: ' + ', '.join(absent))
    holders = {}
    for mod in state.values():
        for pak in redeploy._loaded_paks(Path(mod['path']), mod['paks']) if mod['load_state'] == 'enabled' else ():
            holders.setdefault((pak.parent.name.casefold(), pak.name.casefold()), []).append(mod['folder'])
    lists, moved = {}, set()
    for folder in made:
        for listed in sorted(folder.glob(f'{redeploy.PAKS_DIR}/*/{name_of}')):
            names = redeploy._rson_arrays(listed).get(redeploy.PAKS['preload_key'], [])
            for name in names:
                there = holders.get((listed.parent.name.casefold(), name.casefold()), [folder.name])
                if len(there) > 1 and folder.name.casefold() not in (t.casefold() for t in there):
                    raise ValueError(f'{name} is loaded by several installed mods: ' + ', '.join(there))
                target = folder.name if folder.name.casefold() in (t.casefold() for t in there) else there[0]
                place = mods / target / listed.parent.relative_to(folder)
                lists.setdefault(place / name_of, []).append(name)
                if target != folder.name:
                    place.mkdir(parents=True, exist_ok=True)
                    for path in sorted(listed.parent.glob(glob.escape(Path(name).stem) + '.*')):
                        rut_scratch.publish(path, place / path.name)
                    moved.add((folder.name, target))
            listed.unlink()
    for path, names in lists.items():
        path.write_text(redeploy.PAKS['preload_key'] + ':\n[\n' + ''.join(f'    {n}\n' for n in names) + ']\n', encoding='utf-8', newline='\n')
    for old, target in sorted(moved):
        tf2port.follow_streams(mods / target, old)
    folders = sorted({p.name for p in made} | {target for _, target in moved})
    for name in folders:
        shutil.copyfile(Path(state[name.casefold()]['path']) / redeploy.SETTINGS_FILE, mods / name / redeploy.SETTINGS_FILE)
    return folders


def _take_back(game, steps):
    """Undo these changes, the last one first. Gives the causes of those that stay."""
    left = []
    for what, module, transaction in reversed(steps):
        try:
            module.rollback(game, transaction)
        except (ValueError, OSError, RuntimeError) as error:
            left.append(f'{what} could not be put back as it was: {error}')
    return left


def _clashes(game):
    """{what clashes: row} of the installed mods, each mod by its id, because an update can give its folder another name."""
    state = redeploy.scan(game)
    ids = {m['folder']: (m['id'] or m['folder']).casefold() for m in state['mods']}
    return {(row['kind'], row['key'].casefold(), frozenset(ids.get(name, name.casefold()) for name in row['mods'])): row for row in state['conflicts']}


def _left_behind(game, before, done, lost, names):
    """What the installed mods clash in because the updates of lost, mod ids, failed: a part can move from 1 mod to another, and the
    checks of each install counted on the updates after it. done: ids of the mods that were installed. names: what was renamed."""
    lost = {name.casefold() for name in lost}
    groups = {}
    for key, row in _clashes(game).items():
        if key not in before and key[2] & lost:
            groups.setdefault((row['kind'], row['message'], tuple(row['mods'])), []).append(row['key'])
    texts = [f"{' and '.join(mods)}: {message}. " + (f'{len(keys)} times, first: ' if len(keys) > 1 else '') + keys[0]
             for (_, message, mods), keys in groups.items()]
    fresh = {m['folder']: m['path'] for m in redeploy.scan(game)['mods'] if m['load_state'] == 'enabled' and m['id'].casefold() in done}
    unread = {}
    for check in (redeploy.check_images, redeploy.check_effect_names) if fresh else ():
        try:
            check(game, fresh, unread=unread)
        except (ValueError, OSError, RuntimeError) as error:
            texts.append(str(error))
    texts += [f'{redeploy._short(Path(path), game)} cannot be read, so it was not compared: {cause}' for path, cause in unread.items()]
    return texts + replaced_names.lines([row for row in names if row['id'].casefold() in lost])


class Refused(ValueError):
    """What stops some mods of a group, each with its own cause."""

    def __init__(self, causes):
        super().__init__('; '.join(map(str, causes.values())))
        self.causes = causes


@dataclass
class Ready:
    """A mod that is made and waits to go into the game.

    key: the id it gets in the list of installed mods. output: what it installs, laid out like the game, or None for plugins alone.
    places: see in_place(). folder: the scratch folder that holds it, or None."""

    ident: str
    key: str
    mod: dict
    output: Path | None
    places: list = field(default_factory=list)
    folder: rut_scratch.TemporaryDirectory | None = None


def _top(route):
    """What only 1 mod of a group can bring: a mod folder as a whole, or 1 file outside of them."""
    parts = route.casefold().split('/')
    return '/'.join(parts[:2]) if parts[0] == redeploy.MODS_DIR.casefold() else '/'.join(parts)


def _lay(source, output, leave=(), aside=()):
    """Put a copy of a made mod into output, which can hold others. What is made of it there never changes the mod itself: paks,
    their streams and those of sounds are replaced and not written into, so they are links to the same file where the drive allows that.
    aside: {route: path} of files that go to another place."""
    def put(row):
        path, target = row
        if target.exists():
            return  # the same file of another mod, see Putting.lots
        if target.suffix.casefold() == '.mstr' or redeploy.PAKS_DIR.casefold() in target.parent.as_posix().casefold():
            try:
                os.link(path, target)
                return
            except OSError:
                pass
        shutil.copyfile(path, target)

    rows = [(path, aside[route] if route in aside else output / route) for path in redeploy._tree(source) if (route := path.relative_to(source).as_posix()) not in leave]
    for folder in sorted({target.parent for _, target in rows}):
        folder.mkdir(parents=True, exist_ok=True)
    rut_scratch.by_folder(put, rows, lambda row: row[1])


class Putting:
    """Puts mods that are made into the game: as many as possible in 1 step.

    A step is 1 transaction: the sounds of all its mods get their places at once. The packs are taken apart and made again once, and the
    scripts of all mods are merged and checked once, by finish(). When a step fails, everything of it goes back and the mod
    that stops it is found, so the others still go in."""

    def __init__(self, game, mods, order, state, update, other_mods, report, refuse, lost, due):
        self.game, self.mods, self.order, self.state, self.update = game, mods, order, state, update
        self.other_mods, self.report, self.refuse, self.lost = other_mods, report, refuse, lost
        self.due = due  # the batch of redeploy that does the work on the whole game once, after the last mod
        self.done, self.renamed, self.found, self.steps, self.entered = [], [], [], [], []  # steps: what to undo when that work fails
        self.receipt, self.settled = _receipt(game), 0  # as they were after the last finish()

    def _joins(self, one):
        """Whether the sounds of a mod get their rows in the game's sound project together with those of others. Else the project it
        was made with goes in as it is."""
        made, installed = one.output / mod_banks.PROJECT, self.game / mod_banks.PROJECT
        if not made.is_file():
            return True
        return installed.is_file() and mod_banks._settings(installed) == mod_banks._settings(made) and all(
            is_authored(bank, installed) for bank in (one.output / mod_banks.SHIP).glob('*.mbnk'))

    def _banks(self, one):
        """The names of its sound banks that can be joined with others of the same name."""
        installed = self.game / mod_banks.PROJECT
        return {bank.stem for bank in (one.output / mod_banks.SHIP).glob('*.mbnk') if installed.is_file() and is_authored(bank, installed)} if one.output else set()

    def lots(self, batch):
        """The mods in as few groups as possible, each in 1 step after the other. 2 that bring the same file with other content follow
        each other. A sound bank that several bring is no cause for that: fit() joins them all at once."""
        lots, at = [], {}
        for one in batch:
            files, banks = {}, self._banks(one)
            for path in redeploy._tree(one.output) if one.output else ():
                route = path.relative_to(one.output).as_posix()
                files[_top(route)] = path
            joins = not one.output or self._joins(one)
            if joins:
                files.pop(mod_banks.PROJECT.casefold(), None)
            first = max([at[i] for i in resolve(self.mods, [one.ident]) if i in at], default=0)
            for n, lot in enumerate(lots):
                joined = banks & lot['banks'] if joins and lot['joins'] else set()
                if any(top in lot['files'] and (top.startswith(redeploy.MODS_DIR.casefold() + '/') or not (
                        path.parent == one.output / mod_banks.SHIP and _bank_of(path) in joined) and not same_content(path, lot['files'][top]))
                       for top, path in files.items()):
                    first = n + 1
            n = next((n for n in range(first, len(lots)) if joins and lots[n]['joins'] and lots[n]['places'] == bool(one.places)), len(lots))
            if n == len(lots):
                lots.append({'mods': [], 'files': {}, 'banks': set(), 'joins': joins, 'places': bool(one.places)})
            lots[n]['mods'].append(one)
            lots[n]['files'].update(files)
            lots[n]['banks'] |= banks
            at[one.ident] = n
        return [lot['mods'] for lot in lots]

    def _plugins(self, one, row, put, steps):
        for name in () if one.places else one.mod['plugins']:
            if name in put:
                continue
            shown = _state(self.game)['plugins']
            info = shown[name]
            # One that runs inside a pack is there already, and only the pack itself can update it.
            packs_of = {p.casefold() for p in info.get('inside', ())}
            if not info['installed'] or (self.update and info['sources'] and (
                    not packs_of or packs_of & {Path(s).name.casefold() for s in info['sources']})):
                with until_released():  # until the mod is in
                    value = replug.install(self.game, info['sources'])
                put |= {name, *(p for p, other in shown.items() if other['sources'] == info['sources'])}  # 1 pack brings several
                steps.append((f'The plugin {name}', replug, value['transaction']))
                row['plugins'].append(value['transaction'])
                row['notes'] += [f"{note['plugin']}: {note['detail']}" for note in value.get('notes', [])]

    def _prepare(self, lot, output, work, receipt):
        """Put what the mods of a lot install into 1 folder that fits this game. Gives the files outside mod folders of each, and the mod
        of each folder and file."""
        game, owners, more = self.game, {}, {}
        for n, one in enumerate(lot):
            leave, aside = [mod_banks.PROJECT] if self._joins(one) else [], {}
            for name in sorted(self._banks(one)):
                ours = [p for p in (one.output / mod_banks.SHIP).iterdir() if _bank_of(p) == name]
                there = output / mod_banks.SHIP
                if (there / (name + '.mbnk')).is_file() and not all((there / p.name).is_file() and same_content(p, there / p.name) for p in ours):
                    aside |= {f'{mod_banks.SHIP}/{p.name}': work / f'same-bank-{n}' / p.name for p in ours}
                    more.setdefault(name.casefold(), []).append(work / f'same-bank-{n}' / (name + '.mbnk'))
            _lay(one.output, output, leave, aside)
            for path in redeploy._tree(one.output):
                if (route := path.relative_to(one.output).as_posix()) not in leave:
                    owners.setdefault(_top(route), set()).add(one.ident)
        ids = {one.ident: {redeploy._settings(p)[0].get(redeploy.ID_KEY.casefold(), '').casefold()
                           for p in (one.output / redeploy.MODS_DIR).glob('*') if (p / redeploy.SETTINGS_FILE).is_file()} for one in lot}
        if absent := {one.ident: ValueError(f"{one.mod['label']} did not make " + ', '.join(names)) for one in lot
                      if not one.places and (names := [m for m in one.mod['mods'] if m.casefold() not in ids[one.ident]])}:
            raise Refused(absent)
        _check_slots(game, output)
        steps = [step_graph.Step('banks', lambda: mod_banks.fit(game, output, work / 'banks', more))]
        if not lot[0].places:
            steps.append(step_graph.Step('folders', lambda: tf2port.order_folders(tf2port.Tools(), game, output)))
        done = step_graph.run(steps, 'sound places and folders')  # the one reads the banks, the other the packages
        moved = done['banks']
        for old, name in done.get('folders', {}).items():
            self.report(f'{old} goes into the folder {name}, so that it loads after the mods it needs')
            owners[_top(f'{redeploy.MODS_DIR}/{name}')] = owners.pop(_top(f'{redeploy.MODS_DIR}/{old}'))
        for bank in moved:
            self.report(f'The sounds of {bank} were given a free place in the sound list of the game')
        for path in (output / mod_banks.SHIP).glob('*'):  # a bank can have got streams of more languages
            if (top := _top(path.relative_to(output).as_posix())) not in owners and top != mod_banks.PROJECT.casefold():
                owners[top] = set().union(*(owners[_top(bank.relative_to(output).as_posix())] for bank in path.parent.glob('*.mbnk')
                                            if _bank_file(path, [bank.stem]) and _top(bank.relative_to(output).as_posix()) in owners))
        files, wrong = {}, {}
        for one in lot:
            try:
                files[one.ident] = _claims(game, one.key, output, receipt, _installed(one.mod, self.state),
                                           lambda route, ident=one.ident: ident in owners.get(_top(route), ()))
            except ValueError as error:
                wrong[one.ident] = error
        if wrong:
            raise Refused(wrong)
        return files, owners

    def _put(self, lot, before, steps):
        """1 step. before: the rows of this batch that are in already."""
        game, made = self.game, [one for one in lot if one.output]
        receipt = {**_receipt(game), **{row['id']: row for row in before}}
        rows = {one.ident: {'id': one.key, 'label': one.mod['label'] if one.key == one.ident else one.key, 'plugins': [], 'transaction': None,
                            'files': {}, 'notes': []} for one in lot}
        here = {one.ident for one in lot} | {row['id'] for row in (*before, *self.done)}
        with rut_scratch.TemporaryDirectory(prefix='bundled-', dir=rut_paths.WORKSPACE) as folder:
            output = Path(folder) / 'output'
            if made:
                with rut_job_log.part('sound places and folders', ', '.join(one.ident for one in made)):
                    files, owners = self._prepare(made, output, Path(folder), receipt)
                for ident, own in files.items():
                    rows[ident]['files'] = own
            put = set()  # plugins that are in
            while True:
                redeploy.wait_until_closed(game, self.report)  # only from here on are files of the game changed
                try:
                    self.due.take_apart()  # the packs are made again once, after all plugins and mods
                    for one in lot:
                        self._plugins(one, rows[one.ident], put, steps)
                    if made:
                        places = [name for one in made for name in one.places]
                        with until_released():  # until the scripts of all are merged
                            # An older mod that this run updates later does not count: a part can move from 1 mod to another.
                            value = redeploy.install(
                                game, output, replace=True, enable='keep', voices=False,
                                without=[m for i in self.order if i not in here and i not in self.lost for m in self.mods[i]['mods']],
                                other_mods=self.other_mods, take_over=places, assets_only=bool(places))
                    break
                except GameRunning:  # started again since the wait: nothing of this step was changed
                    self.report('The game was started again')
        if not made:
            return list(rows.values())
        if not value['ok']:
            causes = {}
            for clash in value['collisions']:
                for ident in owners.get(_top(clash['path']), ()) if clash['blocking'] else ():
                    causes.setdefault(ident, []).append(f"{clash['message']}: {clash['path']}")
            if causes:
                raise Refused({ident: ValueError('; '.join(texts)) for ident, texts in causes.items()})
            raise ValueError('; '.join(e['message'] for e in value['errors']))
        steps.append((' and '.join(one.mod['label'] for one in made), redeploy, value['transaction']))
        self.found += value['replaced_later']
        last = rows[made[-1].ident]

        def note(text):
            name = text.split(': ')[0].casefold()  # the mod folder that a text is about
            row = rows[next(iter(owners.get(f'{redeploy.MODS_DIR}/{name}'.casefold(), ())), made[-1].ident)]
            row['notes'].append(text)

        for clash in value['collisions']:
            if clash['kind'] == 'sound_files':
                self.report('Warning: ' + clash['message'])
                last['notes'].append(clash['message'])
        for text in value.get('warnings', []):
            self.report(text)
            note(text)
        for one in made:
            rows[one.ident].update(transaction=value['transaction'], merged=[])
        return list(rows.values())

    def _batch(self, batch):
        while batch := [one for one in batch if one.ident not in self.lost]:
            steps, rows, self.found = [], [], []  # steps: what to undo when this batch fails
            try:
                lots = self.lots(batch)
                for n, lot in enumerate(lots):
                    names = ', '.join(one.mod['label'] for one in lot)
                    self.report(f'Installing {names}' if len(lots) == 1 else f'Installing group {n + 1} of {len(lots)}: {names}')
                    with rut_job_log.item('mods', names, text=f'group {n + 1} of {len(lots)}, {len(lot)} mods'):
                        rows += self._put(lot, rows, steps)
            except BaseException as error:
                left = _take_back(self.game, steps)
                for text in left:
                    self.report('Warning: ' + text)
                if isinstance(error, replaced_names.Question) or not isinstance(error, (ValueError, OSError, RuntimeError)):
                    raise
                causes = error.causes if isinstance(error, Refused) else {batch[0].ident: error} if len(batch) == 1 else {}
                for ident, cause in causes.items():
                    if ident not in self.lost:
                        self.refuse(ident, ValueError('. '.join([str(cause), *left])) if left else cause)
                if not causes:
                    self.report(f'{len(batch)} mods could not go in together, so they go in as 2 halves: {error}')
                    self._batch(batch[:len(batch) // 2])
                    batch = batch[len(batch) // 2:]
                continue
            for one, row in zip([one for lot in lots for one in lot], rows):
                _record(self.game, one.key, {'files': row['files'], **({'mods': one.mod['mods'], 'of': one.ident} if one.key != one.ident else {})}, row['transaction'])
            self.done += rows
            self.renamed += self.found
            self.steps += steps
            self.entered += batch
            return

    def go_in(self, batch):
        """Put these mods into the game, which come in the order of an install. What a later mod needs to be made is there after that."""
        self._batch(batch)

    def finish(self):
        """The work on the whole game for all mods that are in. When it fails, the mod that stops it is found and only that one goes."""
        try:
            value = self.due.settle(self.report)
        except (ValueError, OSError, RuntimeError) as error:
            entered, before = self.entered, self.receipt
            left = _take_back(self.game, self.steps)
            for one in entered:
                _record(self.game, one.key, before.get(one.key), None)
            self.done, self.steps, self.entered = self.done[:self.settled], [], []
            if not entered:
                raise
            if left or len(entered) < 2:
                for one in entered:
                    self.refuse(one.ident, ValueError('. '.join([str(error), *left])))
                return
            self.report(f'The scripts of {len(entered)} mods could not be merged together, so they go in as 2 halves: {error}')
            for half in (entered[:len(entered) // 2], entered[len(entered) // 2:]):
                self._batch(half)
                self.finish()
            return
        for text in value['warnings']:
            self.report(text)
        for row in value['voices']:
            self.report(f"{row['plugin']}: {row['detail']}")
        if self.entered:
            self.done[-1]['merged'] = value['merged']
            self.done[-1]['notes'] += value['warnings']
        self.release()
        self.receipt, self.settled = _receipt(self.game), len(self.done)

    def release(self):
        """The mods stay, so the copies for undoing them go."""
        for what, module, transaction in self.steps:
            try:
                if transaction:
                    (replug.HISTORY if module is replug else redeploy.BACKUPS).release(self.game, transaction)
            except (ValueError, OSError) as error:
                self.report(f'Warning: the backup of the change of {what} stays: {error}')
        self.steps, self.entered = [], []


@contextlib.contextmanager
def _alone(game, report):
    """Only 1 install or removal at a time changes a game: a 2nd one waits for the end of the first."""
    path = game / redeploy.BACKUP_DIR / 'bundled-mods.lock'
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open('a+b') as stream:
        if not rut_scratch.hold(stream):
            report('Another install into this game is running. Waiting for its end')
            while not rut_scratch.hold(stream):
                time.sleep(0.5)
        yield


def install(game, wanted, chosen=None, update=False, report=lambda text: None, other_mods=None, addition=None, assets_only=False, kept=None, as_packs=False):
    """Install the wanted mods and what they need, in order. Everything is checked before the first change.

    addition: a new mod id. The 1 wanted mod stays as it is, and what it would bring and no installed mod has goes into a mod of that id.

    assets_only: the wanted mods are installed, maybe by somebody else or in another layout. Only their paks and sounds are
    made again and put where the installed ones are; settings, scripts, plugins and every other pak stay.

    kept: a folder with mods that make() made before, each as <id>/output. They go in as they are; the others are made now, and
    each of them is kept until it is in the game: a later try does not make it again, see bundled_made.

    as_packs: put the mods into the packs they belong to.

    other_mods: as for redeploy.install. It is asked for before the mods are made, which can take long."""
    if assets_only and addition:
        raise ValueError('An addition is a new mod, so it cannot be an update of assets alone')
    game = redeploy.game_root(game)
    with _alone(game, report), redeploy.batch(game) as due:
        with contextlib.ExitStack() as mended:
            value = _install(game, wanted, chosen, update, report, other_mods, addition, assets_only, kept, due, mended)
        # Chosen before the batch makes the packs, so that the mods are put into them once.
        made = packs.adopt(game, [row['id'] for row in value['installed']]) if as_packs else None
    if made:
        value['packs'] = due.packs['packs']
        value.setdefault('warnings', []).extend([*made['warnings'], *due.packs['warnings']])
    return value


def check_made(game, kept, write=False):
    """Every made mod against its list of files, and the game against every one that is installed: all faults of all mods at once."""
    game = redeploy.game_root(game)
    mods, found = for_game(game, catalog()[0]), redeploy.scan(game)['mods']
    there, rows = {row['id'].casefold() for row in found}, []
    for work in sorted(Path(kept).iterdir()):
        if work.name not in mods or not work.is_dir():
            continue
        mod, why = mods[work.name], None
        if bundled_complete.made_list(work / 'output') is None:
            why = bundled_complete.adopt(work, mod) if write else 'it has no list of its files'
        why = why or bundled_complete.unfinished(work)
        inside = {m.casefold() for m in mod['mods']} <= there
        gone = bundled_complete.absent(game, work / 'output', found) if inside and not why else []
        rows.append({'id': work.name, 'installed': inside, 'unfinished': why, 'missing': gone})
    return {'ok': not any(row['unfinished'] or row['missing'] for row in rows), 'mods': rows,
            'errors': [{'message': f"{row['id']}: {row['unfinished'] or str(len(row['missing'])) + ' files are missing in the game'}"}
                       for row in rows if row['unfinished'] or row['missing']]}


def _whole_needs(game, mods, wanted, order, state, receipt, chosen, kept, due, report):
    """The order with the mods that are installed and not whole, or made by the recipe of an older RUT: others read their files. A file that
    a finished copy of the same mod has is put back by itself. Where a source game is gone, an older one that is whole stays."""
    again, back = set(), []
    for ident in resolve(mods, wanted):
        mod, row = mods[ident], receipt.get(ident, {})
        if ident in order or not mod['mods']:
            continue
        gone = bundled_complete.lacks(state['found'], row, mod)
        if gone:
            count = sum(map(len, gone.values()))
            report(f"{mod['label']} is installed but {count} of its files are missing, first {next(iter(gone.values()))[0]}")
            places = bundled_complete.folders(state['found'], mod)
            found = bundled_complete.parts(places, row, gone, [Path(kept) / ident / 'output' / redeploy.MODS_DIR] if kept else [])
            if found:
                back += [(ident, f'{redeploy.MODS_DIR}/{name}/{route}', source) for name, files in found.items() for route, source in files.items()]
            else:
                again.add(ident)
        elif why := bundled_complete.older(row, mod, _used(game, ident, row.get('recipe'))):
            if any(source is None for source in _sources(set(mod['sources']), chosen).values()) and not (kept and (Path(kept) / ident / 'output').is_dir()):
                report(f"{mod['label']} was made by an older RUT and stays as it is: the game it is made from was not found")
            else:
                report(f"{mod['label']} was made by an older RUT and is made again: {why}. Its steps that used nothing of that stay")
                again.add(ident)
        elif row and 'mod_files' not in row:  # whole: from now on the files it has now count
            _note_files(game, [(ident, mod)], state['found'], {})
    if back:
        redeploy.wait_until_closed(game, report)
        due.take_apart()
        with redeploy.BACKUPS.begin(game, 'put back', ', '.join(sorted({ident for ident, *_ in back}))) as txn:
            for _, route, source in back:
                txn.change(route, source=source)
        due.note('files put back')
        report(f'{len(back)} missing files were put back')
    for ident in again:
        for name in bundled_complete.changed(bundled_complete.folders(state['found'], mods[ident]), receipt.get(ident, {})):
            report(f'{name} was changed since it was installed; the version of the new install takes its place')
    return [i for i in resolve(mods, wanted) if i in order or i in again]


def _note_files(game, mods, found, versions, gone=None, used=None):
    """Keep what the folders of these mods hold, [(id in the receipt, mod)], with the version of the recipe that made each, {id: version}.
    gone: {id: [files that should be there and are not]}, so that the next install that needs the mod puts them right.
    used: {id: made_of()}."""
    rows, places = _rows(game), {ident: bundled_complete.folders(found, mod) for ident, mod in mods}
    files = bundled_complete.files({name: root for held in places.values() for name, root in held.items()})
    for ident, mod in mods:
        for route in (gone or {}).get(ident, ()):
            _, _, name, rest = ('/' + route).split('/', 3) if route.count('/') > 1 else ('', '', '', route)
            if places[ident]:
                files[name if name in places[ident] else next(iter(places[ident]))][rest] = [1, 0, '']
        if ident in rows:
            if (used or {}).get(ident):
                (place := _used_path(game, ident)).parent.mkdir(parents=True, exist_ok=True)
                write_atomic(place, json.dumps({'recipe': versions.get(ident), 'made': used[ident]}).encode())
            rows[ident] = {**rows[ident], 'mod_files': {name: files[name] for name in places[ident]}, **({'recipe': versions[ident]} if ident in versions else {})}
    write_atomic(_receipt_path(game), (json.dumps(rows, indent=2) + '\n').encode())


def _install(game, wanted, chosen, update, report, other_mods, addition, assets_only, kept, due, mended):
    mods = for_game(game, catalog()[0])
    state, receipt = _state(game), _receipt(game)
    if addition:
        if len(wanted) != 1 or wanted[0] not in mods or not _installed(mods[wanted[0]], state):
            raise ValueError('An addition is made to 1 installed mod')
        mods = {**mods, wanted[0]: {**mods[wanted[0]], 'mods': [addition], 'plugins': []}}
    order = list(wanted) if addition else [
        i for i in resolve(mods, wanted) if not _installed(mods[i], state) or ((update or assets_only) and i in wanted)]
    if not addition and not assets_only:
        order = _whole_needs(game, mods, wanted, order, state, receipt, chosen, kept, due, report)
        if left := [mods[i]['label'] for i in wanted if i in mods and i not in order]:
            report(f"{', '.join(left)}: installed already and left as it is. An update (--update) makes and installs it again")
    problems = [f"{mods[i]['label']}: {text}" for i in order for text in _missing(mods[i], state)]
    ready, origin = set(), {}  # the mods that are made already, and where

    def use(ident, place):
        """Take a made mod. Of one that is not as it was made, only the files that are wrong are made again."""
        if why := bundled_complete.unfinished(place, report):
            report(f"The made {mods[ident]['label']} in {place}: {why}")
            whole = mended.enter_context(rut_scratch.TemporaryDirectory(prefix='mended-', dir=rut_paths.WORKSPACE))
            if why := bundled_complete.mend(place, mods[ident], whole, _lay, report):
                report(f"Warning: the made {mods[ident]['label']} in {place} is not used, {why}")
                return
            place = Path(whole)
        ready.add(ident)
        origin[ident] = place

    for i in order if kept and not addition else ():
        if mods[i]['mods'] and (Path(kept) / i).is_dir():
            use(i, Path(kept) / i)
    names = {s for i in order if i not in ready for s in mods[i]['sources']}  # one that is made needs no other game
    sources = _sources(names, chosen)
    labels = tf2port.load_profile()['sources']
    problems += [f"{labels[s]['label']} was not found; choose its folder" for s in sorted(names) if sources[s] is None]
    if problems:
        raise ValueError('; '.join(problems))
    if other_mods is None:
        again = {m.casefold() for i in order for m in mods[i]['mods']}
        folders = [m['folder'] for m in redeploy.scan(game)['mods'] if m['id'].casefold() in again]
        rows = replaced_names.find(game, dict.fromkeys(folders), unread={}) if folders else []
        if any(not row['made_by_rut'] for row in rows):
            raise replaced_names.Question(rows, certain=False)
    plan = [measured(mods[i]['folder']).get('seconds') if mods[i]['recipe'] else 0 for i in order]
    lost, failures = {}, []  # {id: why it is not installed}
    clashes = _clashes(game) if len(order) > 1 else {}

    def refuse(ident, error):
        """Only what needs this mod cannot be installed without it."""
        failures.append(error)
        lost[ident] = '. '.join([str(error).rstrip('.'), *(['The game still has: ' + '; '.join(mods[ident]['lacks'])] if mods[ident]['lacks'] else [])])
        for other in order[order.index(ident) + 1:]:  # Each comes after what it needs.
            if need := next((n for n in lost if n in mods[other]['needs']), None):
                lost.setdefault(other, f"it needs {mods[need]['label']}")
        report(f"Warning: {mods[ident]['label']} was not installed: {lost[ident]}")

    makers = [i for i in order if i not in ready and mods[i]['mods'] and mods[i]['recipe']]
    stored = bundled_made.places(game, mods, makers, sources) if makers and not addition else {}
    uses = mended.enter_context(bundled_made.Uses())
    for i, place in stored.items():
        uses.add(place)
        if (place / 'output').is_dir():
            use(i, place)
        if i not in ready and place.is_dir():
            bundled_made.drop(place, 'it is not whole', uses)
    # All faults that need no conversion, of all mods, before the first one is made.
    for ident, texts in bundled_preflight.faults(game, [mods[i] for i in order if i not in ready and mods[i]['mods']], sources, report,
                                                finished=[mods[i] for i in order if i in ready]).items():
        refuse(ident, ValueError('; '.join(texts)))
    if order:
        redeploy.start_early(game)
    putting = Putting(game, mods, order, state, update, other_mods, report, refuse, lost, due)
    made_ready = []  # every mod that was made, until all is in
    waiting = []  # mods that are made and not in the game yet

    def go_in():
        batch, waiting[:] = list(waiting), []
        for one in [one for one in batch if one.output and not one.output.is_dir()]:
            report(f"Warning: the made {one.mod['label']} in {one.output.parent} is gone, so this mod is made again")
            at = batch.index(one)
            batch.remove(one)
            made_ready.remove(one)
            ready.discard(one.ident)
            if names := set(one.mod['sources']) - sources.keys():
                sources.update(_sources(names, chosen))
            try:
                batch.insert(at, get_ready(order.index(one.ident), one.ident))
                made_ready.append(batch[at])
            except (ValueError, OSError, RuntimeError) as error:
                refuse(one.ident, error)
        putting.go_in(batch)

    def make_beside(at):
        """Make the mod at this place of the order and all after it that can be made now, each in its own program. 1 alone is made here.
        A mod that reads what another one of this install brings waits until that one is in the game."""
        left = [i for i in order[at:] if i not in lost]
        open_ = [i for i in left if i in stored and i not in ready]
        if len(open_) < 2 or order[at] not in open_:
            return
        if waiting and {one.ident for one in waiting} & set(resolve(mods, open_)):
            go_in()
        outside = {*left, *(one.ident for one in waiting)}
        now = [i for i in open_ if i not in lost and not outside & set(resolve(mods, [i])[:-1])]
        if len(now) < 2:
            return

        def failed(ident, error):
            refuse(ident, error)
            return set(lost)

        bundled_made.Making(game, mods, chosen, {i: stored[i] for i in now}, report, failed).run()
        ready.update(i for i in now if i not in lost)
        origin.update((i, stored[i]) for i in now if i not in lost)

    def get_ready(at, ident):
        mod, places = mods[ident], assets_only and ident in wanted
        report(f"{mod['label']}")
        if ident in ready:
            report('Already made, nothing is built again')
        if ident in ready and not places:
            return Ready(ident, ident, mod, origin[ident] / 'output')
        if not mod['mods']:
            return Ready(ident, addition or ident, mod, None)
        scratch = rut_scratch.TemporaryDirectory(prefix='bundled-', dir=rut_paths.WORKSPACE)
        try:
            folder = Path(scratch.name)
            if ident in ready:
                output = origin[ident] / 'output'
            else:
                with rut_job_log.item('mod', mod['label'], text=f'{at + 1} of {len(order)}'), \
                        contextlib.redirect_stderr(Progress(sys.stderr, mod['folder'], folder, plan, at)):
                    made = folder / 'made'
                    made.mkdir()
                    output = make(mod, game, sources, made, report, addition)
                    if ident in stored:
                        output = bundled_made.keep(output, stored[ident], game, report)
            if places:  # their layout is changed
                _lay(output, folder / 'output')
                output = folder / 'output'
            return Ready(ident, addition or ident, mod, output, in_place(game, output) if places else [], scratch)
        except BaseException:
            scratch.cleanup()
            raise

    try:
        for at, ident in enumerate(order):
            if ident not in lost and ident not in ready and {one.ident for one in waiting} & set(resolve(mods, [ident])):
                go_in()  # a recipe can read what the mods it needs have in the game
            if ident in lost:
                report(f"{mods[ident]['label']}: not installed, {lost[ident]}")
                continue
            try:
                if ident not in ready:
                    make_beside(at)
                    if ident in lost:
                        continue
                made_ready.append(get_ready(at, ident))
                waiting.append(made_ready[-1])
            except (ValueError, OSError, RuntimeError) as error:
                if isinstance(error, replaced_names.Question):
                    raise
                refuse(ident, error)
        go_in()
        putting.finish()
    finally:
        putting.release()
        found = redeploy.scan(game)['mods'] if putting.done and not addition and not assets_only else []
        gone = {one.ident: names for one in made_ready if found and one.output and one.key in {row['id'] for row in putting.done}
                and (names := bundled_complete.absent(game, one.output, found))}  # before the copies go
        inside = {row['id'] for row in putting.done}
        versions = {one.ident: bundled_complete.made_by(mods[one.ident], one.output) for one in made_ready
                    if one.key in inside and one.ident in mods and mods[one.ident]['mods']}  # also before the copies go
        used = {one.ident: bundled_complete.made_of(one.output) for one in made_ready if one.ident in versions and mods[one.ident]['recipe']}
        for one in made_ready:
            if one.folder:
                one.folder.cleanup()
            if one.ident in stored and one.key in inside:
                bundled_made.drop(stored[one.ident], 'it is in the game', uses)
    done = putting.done
    if not addition and (whole := [(row['id'], mods[row['id']]) for row in done if row['id'] in mods and mods[row['id']]['mods']]):
        with rut_job_log.part('list of files', ', '.join(ident for ident, _ in whole)):
            _note_files(game, whole, found, versions, gone, used)
    if failures and not done and len(failures) == 1:
        raise failures[0]
    errors = [{'message': f"{mods[i]['label']} was not installed: {why}"} for i, why in lost.items()]
    for i, names in gone.items():
        errors.append({'message': f"{mods[i]['label']} is not whole in the game, {len(names)} files are missing: {', '.join(names)}"})
        report('Warning: ' + errors[-1]['message'])
    if done and (behind := [m for i in lost if _installed(mods[i], state) for m in mods[i]['mods']]):
        fresh = {m.casefold() for row in done for m in mods.get(row['id'], mods[order[0]])['mods']}
        for text in _left_behind(game, clashes, fresh, behind, putting.renamed):
            report('Warning: ' + text)
            errors.append({'message': text})
    return {'ok': not errors, 'installed': done, 'restart_required': bool(done), **({'errors': errors, 'not_installed': lost} if errors else {})}


def make_into(game, ident, chosen, into):
    """Make 1 mod for an install that makes several side by side. Its folder is there only when it is whole."""
    game = redeploy.game_root(game)
    mods = for_game(game, catalog()[0])
    mod = {**mods[ident], 'before': resolve(mods, [ident])[:-1]}
    with rut_scratch.TemporaryDirectory(prefix='bundled-', dir=rut_paths.WORKSPACE) as scratch:
        work = Path(scratch, 'made')
        work.mkdir()
        output = make(mod, game, _sources(mod['sources'], chosen), work, lambda text: print(text, flush=True))
        bundled_made.publish(output.parent, into, game)
    return {'ok': True, 'made': ident}


def _resolved(change):
    return lambda game, *args: packs.on_parts(change)(redeploy.game_root(game), *args)


@_resolved
def remove(game, ident):
    """Take out the mods and files a bundled mod installed. Its plugins stay when another installed mod uses them."""
    game = redeploy.game_root(game)
    mods = for_game(game, catalog()[0])
    state, receipt = _state(game), _receipt(game)
    if (of := receipt.get(ident, {}).get('of')) in mods:  # an addition
        mods[ident] = {**mods[of], 'id': ident, 'label': ident, 'mods': receipt[ident]['mods'], 'plugins': []}
    if ident not in mods:
        raise ValueError(f'No bundled mod named {ident}')
    mod = mods[ident]
    if ident not in receipt:
        raise ValueError(f"{mod['label']} was not installed by RUT")
    others = [m for i, m in mods.items() if i != ident and _installed(m, state)]
    users = [m['label'] for m in others if ident in m['needs'] or (mod['required'] and m['id'] in receipt)]
    if users:
        raise ValueError(f"{mod['label']} is needed by " + ', '.join(users))
    files = [r for r, digest in receipt[ident]['files'].items() if (game / r).is_file() and sha256(game / r) == digest]
    value = redeploy.uninstall(game, mod['mods'], files) if mod['mods'] else {'transaction': None}
    owned = {p['name'].lower(): p['name'] for p in replug.listing(game)['plugins'] if p['installed_by_rut']}
    used = {f for m in others for p in m['plugins'] for f in _plugin_files(state, p)}
    names = [owned[f] for f in dict.fromkeys(f for p in mod['plugins'] for f in _plugin_files(state, p)) if f in owned and f not in used]
    if names:
        replug.remove(game, names)
    _record(game, ident, None, value['transaction'])
    return {'ok': True, 'removed': ident, 'transaction': value['transaction'], 'plugins': names, 'restart_required': True}


def main(args):
    if args[:1] == ['needs']:
        import bundled_needs
        return bundled_needs.main(args[1:])
    p = argparse.ArgumentParser(prog='universal_worker.py bundled', description='Mods that come with RUT')
    sub = p.add_subparsers(dest='action', required=True)
    for name, text in (('list', 'What can be installed'), ('install', 'Install mods and what they need'), ('remove', 'Remove a mod'),
                       ('make', 'Make 1 mod into a folder and leave the game as it is')):
        q = sub.add_parser(name, help=text)
        q.add_argument('--game', help='Game folder (default: the one ReDeploy uses)')
        if name != 'remove':
            q.add_argument('--source', action='append', default=[], metavar='GAME=FOLDER', help='Folder of a source game: its install, its packed files or its unpacked files. Give it again for another folder of the same game; the first one counts most')
        if name == 'install':
            q.add_argument('ids', nargs='+')
            redeploy.add_other_mods(q)
            q.add_argument('--update', action='store_true', help='Make and install the named mods again')
            q.add_argument('--made', type=Path, help='Folder with mods that are made already, each as <id>/output; they are not built again')
            q.add_argument('--assets-only', action='store_true', help='Update only the paks and sounds of the named mods, in the installed mods that hold them; settings, scripts and other paks stay')
            q.add_argument('--addition', metavar='ID', help='Leave the named mod as it is and install what it would bring and no installed mod has as a new mod of this id')
        if name in ('remove', 'make'):
            q.add_argument('id')
        if name == 'make':
            q.add_argument('--into', type=Path, required=True, help='The new folder, which gets <folder>/output')
    sub.add_parser('needs', help='What each mod needs, from its files, and whether its scripts work with nothing else')
    q = sub.add_parser('check', help='Compare made mods with their lists of files, and the game with them')
    q.add_argument('--game', help='Game folder (default: the one ReDeploy uses)')
    q.add_argument('--made', type=Path, required=True, help='Folder with made mods, each as <id>/output')
    q.add_argument('--list', action='store_true', help='Write the list of files of each one that has none, when it holds what it must')
    opts = p.parse_args(args)
    try:
        chosen = {}
        for name, folder in (s.split('=', 1) for s in getattr(opts, 'source', None) or []):
            chosen.setdefault(name, []).append(folder)
        if opts.action == 'list':
            value = listing(opts.game, chosen)
        elif opts.action == 'install':
            value = install(opts.game, opts.ids, chosen, opts.update, lambda text: print(text, file=sys.stderr, flush=True),
                            opts.other_mods, opts.addition, opts.assets_only, opts.made, as_packs=True)
        elif opts.action == 'make':
            value = make_into(opts.game, opts.id, chosen, opts.into)
        elif opts.action == 'check':
            value = check_made(opts.game, opts.made, opts.list)
        else:
            value = remove(opts.game, opts.id)
    except (ValueError, OSError, RuntimeError) as error:
        value = redeploy.failed(error)
    print(json.dumps(value))
    return 0 if value['ok'] else 1


if __name__ == '__main__':
    with rut_job_log.job('bundled', sys.argv[1:], listed=True) as job:
        job['code'] = main(sys.argv[1:])
    sys.exit(job['code'])

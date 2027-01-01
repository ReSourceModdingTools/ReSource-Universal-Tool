"""Mods that come with RUT: list, install with everything they need, and remove (universal_worker.py bundled).

Each mod is a folder mods/<id> with a mod.json. One that only installs a plugin has it in the plugin's folder, plugins/<name>.
Nothing here names a mod; a new folder is a new mod.
mod.json (format resource-bundled-mod-v1):
  id             default the name of the folder
  label, about   shown text
  category       a key of mods/categories.json, whose order is the list's order
  order          place in the category
  required       true: installed before any other bundled mod
  needs          ids of bundled mods installed first
  sources        games whose own files the recipe reads (keys of the tf2port profile's "sources")
  plugins        plugin folders of RUT installed through RePlug
  mods           ids (mod.vdf) of the mods it installs; they tell whether it is installed
  payload        folder with our own files, laid out like the game folder
  recipe         Python file with build(job), which makes the rest from the user's own games
  sounds         name of the sound bank for what the animations of the port play, default its own; mods may share 1 bank.
                 A recipe that makes a bank itself does not need it. false: the mod plays nothing of its own, its copies of the
                 game's scripts only name what the game names itself
A mod can be offered only when its folder has all it names; until then the list says what is missing.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402

from dataclasses import dataclass, field  # noqa: E402
from typing import Callable  # noqa: E402
import argparse  # noqa: E402
import contextlib  # noqa: E402
import glob  # noqa: E402
import importlib.util  # noqa: E402
import json  # noqa: E402
import shutil  # noqa: E402

sys.path.append(str(rut_paths.ROOT / 'modules/ReAudition/audio_authoring'))
import rut_job_log  # noqa: E402
import mod_banks  # noqa: E402
import port_sounds  # noqa: E402
import sound_names  # noqa: E402
from bundled_progress import Progress, measured  # noqa: E402
import replaced_names  # noqa: E402
import universal_mod_packs as packs  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402
import universal_replug as replug  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from universal_cleanup import cache_session  # noqa: E402
from universal_map_delivery_run import GameRunning  # noqa: E402
from universal_mod_files import add_start_functions  # noqa: E402
from universal_transactions import inside, keeping, sha256, write_atomic  # noqa: E402

FOLDER = rut_paths.MODS
FORMAT = 'resource-bundled-mod-v1'
MANIFEST = 'mod.json'
RECEIPT = 'bundled-mods.json'  # in ReDeploy's backup folder of the game
LISTS = ('needs', 'sources', 'plugins', 'mods', 'game_scripts')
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
    recipe_runs: bool = field(default=False, init=False)

    @property
    def output(self):
        if not self.recipe_runs:
            raise RuntimeError('A recipe only runs in universal_bundled_mods.make(), which also finishes what the recipe leaves')
        return self.place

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
    if not value['plugins'] and not value['mods']:
        raise ValueError(f'{path} installs no plugin and no mod')
    return {'order': 0, 'required': False, 'payload': None, 'recipe': None, 'sounds': None, 'id': folder.name, **value, 'folder': folder}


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


def make(mod, game, sources, work, report, addition=None):
    """Make everything a bundled mod installs, below a new folder work/output. Installs and staged packages both come from here.
    addition: see Job."""
    tf2port._porter_modules()
    from resource_model.concurrency import limit_root

    limit_root()  # the memory limit counts everything the build starts, whoever calls this
    output, scratch = work / 'output', work / 'work'
    output.mkdir()
    scratch.mkdir()
    if mod['payload']:
        shutil.copytree(mod['folder'] / mod['payload'], output, dirs_exist_ok=True)
    _check_settings(output)  # before a build of many minutes
    if mod['recipe']:
        path = mod['folder'] / mod['recipe']
        spec = importlib.util.spec_from_file_location('rut_bundled_' + mod['id'].replace('-', '_'), path)
        recipe = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(recipe)
    job = Job(game, {s: sources[s] for s in mod['sources']}, output, scratch, report, addition)
    # Each program of the build trims the kept work when it ends, but not while this lease is held.
    with cache_session(rut_paths.WORKSPACE / 'cache/source-content'), job.finished(mod):
        if mod['recipe']:
            recipe.build(job)
        if addition:
            _name_addition(mod, output, addition)
    _check_settings(output)
    return output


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
    for pak in sorted((output / redeploy.MODS_DIR).glob(f'*/{redeploy.PAKS_DIR}/*/*.rpak')):
        for kind, row in package_slots(pak, decoder).items():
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


def _unrecorded_banks(game, output, receipt):
    """The sound banks of output that an installed mod brought before installs were written down: the game does not list them
    as its own and no other mod has them on record."""
    ship = output / mod_banks.SHIP
    listed = {name.casefold() for name in mod_banks.stock_banks(game)}
    recorded = {route.casefold() for row in receipt.values() for route in row.get('files', {})}
    return [bank.stem for bank in sorted(ship.glob('*.mbnk'))
            if bank.stem.casefold() not in listed and f'{mod_banks.SHIP}/{bank.name}'.casefold() not in recorded]


def _claims(game, ident, output, receipt, again=False):
    """{route: sha256} of what output puts outside mod folders. A file there that is not this mod's own is refused.
    again: the mod is installed already, so a bank nobody has on record is its own."""
    prefix = redeploy.MODS_DIR.casefold() + '/'
    own = receipt.get(ident, {}).get('files', {})
    out, kept = {}, None
    for path in redeploy._tree(output):
        route = path.relative_to(output).as_posix()
        if route.casefold().startswith(prefix):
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


def install(game, wanted, chosen=None, update=False, report=lambda text: None, other_mods=None, addition=None, assets_only=False, kept=None):
    """Install the wanted mods and what they need, in order. Everything is checked before the first change.

    addition: a new mod id. The 1 wanted mod stays as it is, and what it would bring and no installed mod has goes into a mod of that id.

    assets_only: the wanted mods are installed, maybe by somebody else or in another layout. Only their paks and sounds are
    made again and put where the installed ones are; settings, scripts, plugins and every other pak stay.

    kept: a folder with mods that make() made before, each as <id>/output. They go in as they are; the others are made now.

    other_mods: as for redeploy.install. It is asked for before the mods are made, which can take long."""
    if assets_only and addition:
        raise ValueError('An addition is a new mod, so it cannot be an update of assets alone')
    game = redeploy.game_root(game)
    mods, _ = catalog()
    state, receipt = _state(game), _receipt(game)
    if addition:
        if len(wanted) != 1 or wanted[0] not in mods or not _installed(mods[wanted[0]], state):
            raise ValueError('An addition is made to 1 installed mod')
        mods = {**mods, wanted[0]: {**mods[wanted[0]], 'mods': [addition], 'plugins': []}}
    order = list(wanted) if addition else [
        i for i in resolve(mods, wanted) if not _installed(mods[i], state) or ((update or assets_only) and i in wanted)]
    problems = [f"{mods[i]['label']}: {text}" for i in order for text in _missing(mods[i], state)]
    names = {s for i in order for s in mods[i]['sources']}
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
    done = []
    project = game / mod_banks.PROJECT
    before = sha256(project) if project.is_file() else None
    plan = [measured(mods[i]['folder']).get('seconds') if mods[i]['recipe'] else 0 for i in order]
    lost, failures = {}, []  # {id: why it is not installed}
    clashes, renamed = _clashes(game) if len(order) > 1 else {}, []
    for at, ident in enumerate(order):
        if ident in lost:
            report(f"{mods[ident]['label']}: not installed, {lost[ident]}")
            continue
        receipt, steps = _receipt(game), []  # steps: what to undo when this mod fails
        try:
            mod, key = mods[ident], addition or ident
            report(f"{mod['label']}")
            with rut_job_log.item('mod', mod['label'], text=f'{at + 1} of {len(order)}'), \
                 rut_scratch.TemporaryDirectory(prefix='bundled-', dir=rut_paths.WORKSPACE) as folder:
                if ready := kept and not addition and mod['mods'] and (Path(kept) / ident / 'output').is_dir():
                    report('Already made, nothing is built again')
                    output = Path(shutil.copytree(Path(kept) / ident / 'output', Path(folder) / 'output'))  # the layout is changed below
                with contextlib.nullcontext() if ready else contextlib.redirect_stderr(Progress(sys.stderr, mod['folder'], folder, plan, at)):
                    output = output if ready else make(mod, game, sources, Path(folder), report, addition) if mod['mods'] else None
                places = in_place(game, output) if output and assets_only and ident in wanted else []
                if output:
                    _check_slots(game, output)
                    for old, name in ({} if places else tf2port.order_folders(tf2port.Tools(), game, output)).items():
                        report(f'{old} goes into the folder {name}, so that it loads after the mods it needs')
                    for bank in mod_banks.fit(game, output, Path(folder) / 'banks'):
                        report(f'The sounds of {bank} were given a free place in the sound list of the game')
                files = _claims(game, key, output, receipt, _installed(mod, state)) if output else {}
                row = {'id': key, 'label': addition or mod['label'], 'plugins': [], 'transaction': None, 'files': files, 'notes': []}
                put = set()  # plugins that are in
                while True:
                    redeploy.wait_until_closed(game, report)  # only from here on are files of the game changed
                    try:
                        with packs.flat(game):  # the packs are made again once, after the plugins and the mod
                            for name in () if places else mod['plugins']:
                                if name in put:
                                    continue
                                shown = _state(game)['plugins']
                                info = shown[name]
                                # One that runs inside a pack is there already, and only the pack itself can update it.
                                packs_of = {p.casefold() for p in info.get('inside', ())}
                                if not info['installed'] or (update and info['sources'] and (
                                        not packs_of or packs_of & {Path(s).name.casefold() for s in info['sources']})):
                                    with keeping(True):  # until the mod is in
                                        value = replug.install(game, info['sources'])
                                    put |= {name, *(p for p in mod['plugins'] if shown[p]['sources'] == info['sources'])}  # 1 pack brings several
                                    steps.append((f'The plugin {name}', replug, value['transaction']))
                                    row['plugins'].append(value['transaction'])
                                    row['notes'] += [f"{note['plugin']}: {note['detail']}" for note in value.get('notes', [])]
                            if output:
                                # An older mod that this run updates later does not count: a part can move from 1 mod to another.
                                value = redeploy.install(
                                    game, output, replace=True, enable='keep', voices=False,
                                    without=[m for i in order[at + 1:] if i not in lost for m in mods[i]['mods']],
                                    other_mods=other_mods, take_over=places, assets_only=bool(places))
                        break
                    except GameRunning:  # started again since the wait: nothing of this step was changed
                        report('The game was started again')
                if output:
                    for clash in value['collisions']:
                        if clash['kind'] == 'sound_files':
                            report('Warning: ' + clash['message'])
                            row['notes'].append(clash['message'])
                    if not value['ok']:
                        raise ValueError('; '.join(e['message'] for e in value['errors']))
                    steps.append((mod['label'], redeploy, value['transaction']))
                    renamed += value['replaced_later']
                    made = {m['id'].casefold() for m in value['mods']}
                    if absent := [m for m in mod['mods'] if not places and m.casefold() not in made]:
                        raise ValueError(f"{mod['label']} did not make " + ', '.join(absent))
                    for text in value.get('warnings', []):
                        report(text)
                        row['notes'].append(text)
                    row.update(transaction=value['transaction'], merged=value.get('merged', []))
            _record(game, key, {'files': files, **({'mods': mod['mods'], 'of': ident} if addition else {})}, row['transaction'])
            done.append(row)
        except BaseException as error:
            left = _take_back(game, steps)
            for text in left:
                report('Warning: ' + text)
            if isinstance(error, replaced_names.Question) or not isinstance(error, (ValueError, OSError, RuntimeError)):
                raise
            if left:
                error = ValueError('. '.join([str(error), *left]))
            # Each mod is 1 change of its own. Only what needs this one cannot be installed without it.
            failures.append(error)
            lost[ident] = str(error)
            for other in order[at + 1:]:  # Each comes after what it needs.
                if need := next((n for n in lost if n in mods[other]['needs'] or mods[n]['required']), None):
                    lost.setdefault(other, f"it needs {mods[need]['label']}")
            report(f"Warning: {mods[ident]['label']} was not installed: {error}")
        else:
            for transaction in row['plugins']:
                try:
                    replug.HISTORY.release(game, transaction)
                except (ValueError, OSError) as error:
                    report(f'Warning: the backup of the plugin change {transaction} stays: {error}')
    if failures and not done and len(failures) == 1:
        raise failures[0]
    for row in redeploy.refresh_voices(game, before):
        report(f"{row['plugin']}: {row['detail']}")
    errors = [{'message': f"{mods[i]['label']} was not installed: {why}"} for i, why in lost.items()]
    if done and (behind := [m for i in lost if _installed(mods[i], state) for m in mods[i]['mods']]):
        fresh = {m.casefold() for row in done for m in mods.get(row['id'], mods[order[0]])['mods']}
        for text in _left_behind(game, clashes, fresh, behind, renamed):
            report('Warning: ' + text)
            errors.append({'message': text})
    return {'ok': not errors, 'installed': done, 'restart_required': bool(done), **({'errors': errors, 'not_installed': lost} if errors else {})}


def _resolved(change):
    return lambda game, *args: packs.on_parts(change)(redeploy.game_root(game), *args)


@_resolved
def remove(game, ident):
    """Take out the mods and files a bundled mod installed. Its plugins stay when another installed mod uses them."""
    game = redeploy.game_root(game)
    mods, _ = catalog()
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
    p = argparse.ArgumentParser(prog='universal_worker.py bundled', description='Mods that come with RUT')
    sub = p.add_subparsers(dest='action', required=True)
    for name, text in (('list', 'What can be installed'), ('install', 'Install mods and what they need'), ('remove', 'Remove a mod')):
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
        if name == 'remove':
            q.add_argument('id')
    opts = p.parse_args(args)
    try:
        chosen = {}
        for name, folder in (s.split('=', 1) for s in getattr(opts, 'source', None) or []):
            chosen.setdefault(name, []).append(folder)
        if opts.action == 'list':
            value = listing(opts.game, chosen)
        elif opts.action == 'install':
            value = install(opts.game, opts.ids, chosen, opts.update, lambda text: print(text, file=sys.stderr, flush=True),
                            opts.other_mods, opts.addition, opts.assets_only, opts.made)
            if made := packs.adopt(redeploy.game_root(opts.game), [row['id'] for row in value['installed']]):
                value['packs'] = made['packs']
                value.setdefault('warnings', []).extend(made['warnings'])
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

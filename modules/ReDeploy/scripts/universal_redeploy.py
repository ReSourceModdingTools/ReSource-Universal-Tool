"""ReDeploy: manager for mods installed in an R5 SDK game (Season 3 / R5Valkyrie).

Discovers installed mods exactly the way the SDK mod system does, shows which mod owns
each file, the conflicts between mods, the pak residency/load cost derivable from the
pak headers and lists, and enables/disables mods through the SDK status list with a
backed-up, journaled rollback.

Ground truth (SDK source shipped with the game, r5sdkbuildstuff/src):
- pluginsystem/modsystem.h: mods live under "mods"; status list "mods/mods.vdf";
  required list "mods/required_mods.vdf"; settings file "mod.vdf"; MAX_MODS_TO_LOAD.
- tier2/fileutils.cpp RecursiveFindFilesMatchingName: every mod.vdf below "mods" is a
  mod; the walk is depth-first in directory enumeration order and never enters folders
  whose name starts with ".".
- pluginsystem/modsystem.cpp: a mod is skipped when mod.vdf misses a required key or has
  an invalid id, or when its id (with "." replaced by "_") was already taken by an earlier
  mod. Ids absent from mods.vdf are enabled; listed ids are matched case-insensitively
  (UtlStringLessFunc = Q_stricmp). Each loaded mod folder is appended to the GAME search
  path (PATH_ADD_TO_TAIL), so for loose files the earliest mod wins.
- engine/cmodel_bsp.cpp: per enabled mod, paks/<read path>/preload.rson "Paks" are loaded
  at startup and stay resident; scripts/levels/settings/<level>.kv "PakList" paks (own_level_dir) load per
  level with a context (0 server, 1 client, 2 both); "PakLoadOnPlaylists" filters level paks.
- RPak header fields come from formats/profiles/formats/rpak-container.json (format_profiles).

Every name, list, key, rule and location above comes from foundation/profiles/redeploy/mod-system.json,
deep-merged with universal-settings.json "redeploy" and an optional --profile file.

Mutations (enable, disable, install, rollback) require the game to be closed and journal
byte-exact backups under the profile's backups.dir (default platform/RUT-backups).
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import game_libraries
import rut_paths
import rut_scratch
import rut_job_log
import target_games
from pathlib import Path, PurePosixPath
import argparse
import contextlib
import functools
import json
import os
import pickle
import re
import struct
import sys
import time

HOME = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(HOME))
sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'modules/RePort/porting/resource_model'))
sys.path.append(str(Path(__file__).resolve().parents[3] / 'modules/ReInterface/rui'))  # rui_engine_slots
sys.path.append(str(Path(__file__).resolve().parents[3] / 'modules/ReInterface/vgui'))

import kept_results  # noqa: E402
import merge_ahead  # noqa: E402
import universal_mod_archives as archives  # noqa: E402
import step_graph  # noqa: E402
import universal_mod_fit as modfit  # noqa: E402
import universal_mod_files as modfiles  # noqa: E402
import universal_mod_merge as modmerge  # noqa: E402
import universal_mod_packs as packs  # noqa: E402
import universal_mod_rebase as modrebase  # noqa: E402
import universal_patch_lists as patchlists  # noqa: E402
import universal_map_names as mapnames  # noqa: E402
import universal_shared_audio as sharedaudio  # noqa: E402
import vgui_hud  # noqa: E402
from universal_resources import file_threads, program_jobs  # noqa: E402
from universal_rpak_models import models_past_memory  # noqa: E402
from universal_transactions import BACKUP_HELP, Change, Store, asked, keeps_backups, inside as _inside, last_change, rel as _rel, same_content, sha256 as _sha256, write_atomic  # noqa: E402

PROFILE_FILE = (Path(__file__).resolve().parents[3] / 'foundation/profiles/redeploy/mod-system.json')
SETTINGS_KEY = 'redeploy'  # universal-settings.json key deep-merged over PROFILE_FILE
SCHEMA = 'rut-redeploy-v1'  # output contract versions of this module
JOURNAL_SCHEMA = 'rut-redeploy-transaction-v1'
PROFILE = {}


def _merge(base, extra):
    out = dict(base)
    for key, value in (extra or {}).items():
        out[key] = _merge(out[key], value) if isinstance(value, dict) and isinstance(out.get(key), dict) else value
    return out


def configure(profile=None, use_settings=False):
    """Load the ReDeploy profile: PROFILE_FILE, then settings["redeploy"], then the --profile file."""
    global PROFILE, MODS_DIR, STATUS_LIST, REQUIRED_LIST, SETTINGS_FILE, MAX_MODS_TO_LOAD, HIDDEN_PREFIX
    global REQUIRED_KEYS, ID_KEY, ID_NORMALIZE, STATUS, SETTINGS_LISTS, SCRIPT_ROOT, SCRIPT_LIST, SCRIPT_LIST_KEY
    global SHARED_AUDIO, PATCH_LISTS, SEARCH_PATH_STATES, ORDER_BASIS, PAKS, PAKS_DIR, OVERRIDES, OVERRIDES_DIR, CONFLICT_RULES, MANIFEST
    global BACKUPS, BACKUP_DIR, PACKS_DIR, INSTALL, GAME, SOUNDS
    data = json.loads(PROFILE_FILE.read_text(encoding='utf-8-sig'))
    if use_settings:
        try:
            import universal_worker

            data = _merge(data, universal_worker.settings().get(SETTINGS_KEY))
        except (ImportError, OSError, ValueError):
            pass
    if profile:
        data = _merge(data, json.loads(Path(profile).read_text(encoding='utf-8-sig')))
    PROFILE = data
    ms = data['mod_system']
    MODS_DIR, STATUS_LIST, REQUIRED_LIST = ms['mods_dir'], ms['status_list'], ms['required_list']
    SETTINGS_FILE, MAX_MODS_TO_LOAD, HIDDEN_PREFIX = ms['settings_file'], ms['max_mods'], ms['hidden_prefix']
    REQUIRED_KEYS, ID_KEY, ID_NORMALIZE, STATUS = tuple(ms['required_keys']), ms['id_key'], ms['id_normalize'], ms['status_values']
    SETTINGS_LISTS, SCRIPT_ROOT, SCRIPT_LIST, SCRIPT_LIST_KEY = ms['settings_lists'], ms['script_root'], ms['script_list'], ms['script_list_key']
    SEARCH_PATH_STATES, ORDER_BASIS = tuple(ms['search_path_load_states']), ms['order_basis']
    PAKS, OVERRIDES, CONFLICT_RULES, MANIFEST = data['paks'], data['overrides'], data['conflicts'], data['producer_manifest']
    PAKS_DIR, OVERRIDES_DIR, SHARED_AUDIO = PAKS['dir'], OVERRIDES['dir'], data['shared_audio']
    PATCH_LISTS = data['patch_lists']
    b = data['backups']
    BACKUP_DIR = b['dir']
    PACKS_DIR = data['packs']['dir']
    BACKUPS = Store(b['dir'], b['prefix'], JOURNAL_SCHEMA, b['journal'], b['before'])
    INSTALL, GAME, SOUNDS = data['install'], data['game'], data['sound_banks']
    return data


configure()


def normalized_id(mod_id):
    """The id the SDK compares (mod_system.id_normalize replacements)."""
    for old, new in ID_NORMALIZE.items():
        mod_id = mod_id.replace(old, new)
    return mod_id


def _rule(kind):
    rule = CONFLICT_RULES.get(kind) or {}
    return rule if rule.get('enabled', True) else None


def _winner(rule, group):
    return {'first': group[0], 'last': group[-1]}.get(rule.get('winner'))


# ---------------------------------------------------------------- readers


def _text(path):
    return decoded(Path(path).read_bytes())


def decoded(raw):
    if raw[:2] in (b'\xff\xfe', b'\xfe\xff'):
        return raw.decode('utf-16')
    return raw.decode('utf-8-sig', 'replace')


def _kv(path):
    from formats.resource_kv.resource_kv import parse

    return parse(_text(path))


def _kv_children(entries, key):
    for entry in entries:
        if entry.key.casefold() == key.casefold():
            return entry.children
    return None


def _rson_arrays(path):
    """{key: [strings]} of the "Key: [ ... ]" arrays of an RSON file (preload.rson, scripts.rson)."""
    text = re.sub(r'//[^\r\n]*|/\*[\s\S]*?\*/', '', _text(path))
    out = {}
    for key, body in re.findall(r'([A-Za-z_][A-Za-z0-9_]*)\s*:\s*\[([^\]]*)\]', text):
        items = [s.strip().strip('"') for s in re.split(r'[\s,]+', body)]
        out.setdefault(key, []).extend(s for s in items if s)
    return out


def rpak_info(path):
    """Container facts from the RPak header; fields come from the format layout profile."""
    from format_profiles import rpak_header
    import struct

    path = Path(path)
    info = {'bytes': path.stat().st_size}
    with path.open('rb') as stream:
        head = stream.read(1 << 16)
    magic = PAKS['magic'].encode('ascii')
    if head[: len(magic)] != magic:
        return {**info, 'error': 'not an RPak'}
    try:
        version = struct.unpack_from('<H', head, rpak_header('version', '*'))[0]
    except (KeyError, ValueError):
        return {**info, 'error': 'format profile has no RPak version field'}
    except struct.error:
        return {**info, 'error': 'the file ends inside its header'}
    info['version'] = version
    try:
        size = rpak_header('size', version)
        info['compressed_bytes'] = struct.unpack_from('<Q', head, rpak_header('compressed_size', version))[0]
        info['decompressed_bytes'] = struct.unpack_from('<Q', head, rpak_header('decompressed_size', version))[0]
    except (KeyError, ValueError, struct.error) as exc:
        return {**info, 'error': f'no header layout for RPak version {version}: {exc}'}
    if info['compressed_bytes'] != info['decompressed_bytes']:
        # The stream tables sit inside the compressed body; listing them needs decompression.
        info['streams_known'] = False
        return info
    try:
        tables = struct.unpack_from('<HH', head, rpak_header('stream_table_sizes', version))
    except (KeyError, ValueError, struct.error):
        info['streams_known'] = False
        return info
    end = size + sum(tables)
    if end > len(head):
        with path.open('rb') as stream:
            head = stream.read(end)
    if end > len(head):
        return {**info, 'error': 'truncated stream tables'}
    streams, at = [], size
    for optional, length in enumerate(tables):
        names = head[at : at + length].split(b'\0')
        at += length
        streams += [{'ref': n.decode('utf-8', 'replace').replace('\\', '/'), 'optional': bool(optional)} for n in names if n]
    info['streams_known'] = True
    info['streams'] = streams
    return info


_READ = {}  # {(what, file): (state of the file, answer)}


def _once(read, path):
    """read(path), kept in this program while the file stays the same. 1 install looks at every mod several times. The answer is shared: do not change it."""
    stat = path.stat()
    key, state = (read, str(path)), (stat.st_size, stat.st_mtime_ns, stat.st_ino)
    if (kept := _READ.get(key)) is None or kept[0] != state:
        kept = _READ[key] = state, read(path)
    return kept[1]


# ---------------------------------------------------------------- game root


def configured_game_roots():
    """The game chosen in RUT (dependencies.gamePaks or a folder above it, and the name of the game); without one, the launcher libraries."""
    wanted = None
    try:
        import universal_worker

        value = universal_worker.settings()
        wanted = target_games.find(value.get('game'))
        for key in GAME['settings_path']:
            value = (value or {}).get(key) if isinstance(value, dict) else None
    except (ImportError, OSError, ValueError):
        value = None
    found = [Path(value), *Path(value).parents] if isinstance(value, str) and value else []
    game, stores = game_profile(), _game_profiles().get('discovery', {})
    executable = game.get('executable')
    # The chosen game is the answer, also before it has a mod.
    if executable and (chosen := [p for p in found if (p / executable).is_file()]):
        return chosen[:1]
    if wanted:  # its folder is gone or was never set: looked for, and never replaced by another game
        if folder := target_games.installed(wanted):
            return [folder]
        raise ValueError(target_games.missing(wanted))
    # Then the launcher libraries of the game profile: builds holding its executable.
    for folder in game_libraries.roots((game.get('discovery') or {}).get('libraryRoots', ()), stores.get('registryHives', ())):
        if folder.is_dir() and executable:
            found += sorted(p for p in folder.iterdir() if (p / executable).is_file())
    return found


def _game_profiles():
    try:
        return json.loads((HOME / GAME['game_profiles']).read_text(encoding='utf-8-sig'))
    except (OSError, ValueError):
        return {}


def game_profile():
    """The runtime game profile named by game.profile (executable, discovery)."""
    games = _game_profiles().get('games', {})
    return games.get(GAME['profile']) or next((g for g in games.values() if GAME['profile'] in g.get('aliases', ())), {})


def _timed(name):
    """How often a step on the whole game ran and how long it took stands in the log of the job."""
    def wrap(step):
        @functools.wraps(step)
        def run(*args, **options):
            with rut_job_log.part(name, Path(args[0]).name):
                return step(*args, **options)
        return run
    return wrap


def _home(path):
    """The game folder as the user chose it (absolute, links kept), so reports name the folder from the settings.

    Links (junctions, symlinks, substituted drives) are followed only inside containment checks, by _inside.
    """
    return Path(os.path.abspath(path))


GAME_ENV = 'RUT_BUILD_GAME'  # the game that a running build is for, also for the programs it starts


def game_root(value=None):
    value = value or os.environ.get(GAME_ENV)
    candidates = [target_games.folder_of(value)] if value else configured_game_roots()
    executable = game_profile().get('executable')
    for folder in candidates:
        if (folder / MODS_DIR).is_dir() or (executable and (folder / executable).is_file()):
            target_games.tell(_home(folder))
            return _home(folder)
    if value:
        raise ValueError(f'Not a game folder (it has no {MODS_DIR} folder and no game program): {value}')
    raise ValueError('RUT did not find the game. Choose the game folder.')


# ---------------------------------------------------------------- discovery


def _walk(mods_root, unreadable):
    """(mod roots in SDK order, every file) below mods_root, mirroring RecursiveFindFilesMatchingName."""
    roots, files = [], []

    def visit(folder):
        try:
            entries = list(os.scandir(folder))
            if folder == mods_root and (made := packs.composed(mods_root)):  # the parts of a pack are the mods, the pack shows them to the game
                entries = [e for e in entries if e.name not in made]
                names = {e.name.casefold() for e in entries}
                for pack in made:
                    entries += [e for e in os.scandir(packs.parts_folder(mods_root, pack)) if e.name.casefold() not in names]
            entries.sort(key=lambda e: e.name.upper())
        except OSError as exc:
            unreadable.append({'path': str(folder), 'error': exc.strerror or str(exc)})
            return
        for entry in entries:
            try:
                is_dir = entry.is_dir(follow_symlinks=False)
            except OSError:
                is_dir = False
            if is_dir:
                if not (HIDDEN_PREFIX and entry.name.startswith(HIDDEN_PREFIX)):
                    visit(Path(entry.path))
                continue
            if not entry.is_file(follow_symlinks=False):
                continue
            files.append(Path(entry.path))
            if entry.name.casefold() == SETTINGS_FILE.casefold():
                roots.append(Path(folder))

    mods_root = Path(mods_root)
    visit(mods_root)
    return roots, files


def _status_list(game):
    """({casefold id: (enabled, raw value)}, path) from mods/mods.vdf; KeyValues GetBool semantics."""
    path = game / MODS_DIR / STATUS_LIST
    raw = packs.status(game)
    return {key: (switched_on(value), value) for key, value in _status_values(decoded(raw) if raw else None).items()}, path


def switched_on(value):
    """Whether a value of mods.vdf turns a mod on, as KeyValues GetBool reads it."""
    try:
        return float(value) != 0
    except ValueError:
        return value.casefold() in {w.casefold() for w in STATUS['true_words']}


def _required(game):
    path = game / MODS_DIR / REQUIRED_LIST
    if not path.is_file():
        return set()
    entries = _kv(path)
    return {e.key.casefold() for e in (entries[0].children if entries else ()) if e.key}


def _settings(root):
    entries = _kv(root / SETTINGS_FILE)
    body = entries[0].children if entries else []
    fields = {e.key.casefold(): e.value for e in body if e.value is not None}
    problems = [f'{SETTINGS_FILE} is missing "{key}"' for key in REQUIRED_KEYS if not (fields.get(key.casefold()) or '').strip()]
    mod_id = fields.get(ID_KEY.casefold()) or ''
    if mod_id and (error := modfiles.mod_id_error(mod_id)):
        problems.append(error)
    localization = [e.key for e in (_kv_children(body, SETTINGS_LISTS['localization']) or ())]
    playlists = [e.key for e in (_kv_children(body, SETTINGS_LISTS['playlist_filter']) or ()) if (e.value or '0').strip() not in ('0', '')]
    convars = [e.key for e in (_kv_children(body, SETTINGS_LISTS['convars']) or ())]
    return fields, problems, localization, playlists, convars


def _markers(root):
    """Producer manifests at the mod root: JSON objects naming a "schema" or "format"."""
    found = []
    for path in sorted(root.glob(MANIFEST['glob'])):
        try:
            value = json.loads(_text(path))
        except (OSError, ValueError):
            continue
        if not isinstance(value, dict):
            continue
        kind = next((value[k] for k in MANIFEST['kind_keys'] if isinstance(value.get(k), str)), None)
        if kind is None:
            continue
        key = MANIFEST['path_key']
        files = value.get(MANIFEST['files_key'])
        rows = [dict(r, path=r[key]) for r in (files if isinstance(files, list) else ()) if isinstance(r, dict) and isinstance(r.get(key), str)]
        found.append({'file': path.name, 'schema': kind, 'rows': rows})
    return found


def _engine_slots(rpaks, loaded):
    """Engine slots the listed paks of one mod fill and read, per slot kind (rui_engine_slots)."""
    import struct
    from rui_engine_slots import package_slots

    out, unread = {}, []
    for key in sorted(loaded):
        name = rpaks[key].name
        try:
            kinds = _once(package_slots, rpaks[key])
        except (OSError, ValueError, KeyError, IndexError, struct.error) as exc:
            # Not readable without decoding: what it fills or reads is unknown, never guessed.
            unread.append({'pak': name, 'message': str(exc)})
            continue
        for kind, row in kinds.items():
            if not (row['provides'] or row['requires'] or row['unread']):
                continue
            slots = out.setdefault(kind, {'provides': {}, 'requires': {}, 'unread': []})
            for index, label in sorted(row['provides'].items()):
                slots['provides'].setdefault(str(index), {'name': label, 'pak': name})
            for index, users in sorted(row['requires'].items()):
                use = slots['requires'].setdefault(str(index), {'paks': [], 'users': []})
                use['paks'].append(name)
                use['users'] += sorted(users)
            slots['unread'] += [{'pak': name, 'user': user} for user in row['unread']]
    return out, unread


def own_level_dir(folder):
    """Where a mod keeps its level lists, relative to the mod: the place only the mod's own look-up finds, so its paks load
    once (foundation/map_pak_lists.hpp has the reason)."""
    return f'{MODS_DIR}/{folder}/{PAKS["level_settings_dir"]}'


def _renamed(rel, old, new):
    """A file of a mod as its folder gets another name, which the mod's own place for level lists holds too."""
    place = PurePosixPath(own_level_dir(old).casefold())
    if PurePosixPath(rel.casefold()).is_relative_to(place):
        return f'{own_level_dir(new)}/{PurePosixPath(*PurePosixPath(rel).parts[len(place.parts):])}'
    return rel


def level_settings(root):
    """Level list files the game reads for a mod folder; one in the shared place hides one in the mod's own place."""
    out = {}
    for place in (own_level_dir(root.name), PAKS['level_settings_dir']):
        if (root / place).is_dir():
            out.update({p.stem.casefold(): p for p in (root / place).glob('*' + PAKS['level_settings_suffix'])})
    return [out[k] for k in sorted(out)]


def _bank_list(path):
    """The names in a banks.rson."""
    return re.findall(r'^\s*name\s*:\s*"([^"]+)"', _text(path), re.M) if path.is_file() else []


def sound_files(game, lists, added=()):
    """How many sound files the game keeps open with these banks.rson files, by bank. added: files about to be installed."""
    folder = PurePosixPath(SOUNDS['dir'])
    names = {f.name.casefold() for f in (game / folder).iterdir() if f.is_file()} if (game / folder).is_dir() else set()
    names |= {PurePosixPath(a).name.casefold() for a in added if PurePosixPath(a).parent == folder}
    banks = {}
    for bank in sorted({b.casefold() for path in lists for b in _bank_list(path)}):
        kinds = {}
        for name in names:
            found = re.fullmatch(re.escape(bank) + r'(?:_(?!patch_)([a-z]+))?(?:_patch_\d+)?(\.\w+)', name)
            if found and found[2] in (SOUNDS['bank_suffix'], SOUNDS['stream_suffix']):
                kinds[found[1]] = kinds.get(found[1], 0) + 1
        shared = sum(kinds.pop(kind, 0) for kind in (None, SOUNDS['stream_word']))
        banks[bank] = shared + max(kinds.values(), default=0)  # 1 language at a time
    return {'open': sum(banks.values()), 'limit': SOUNDS['max_open_files'], 'banks': banks}


def _sound_text(count):
    return (f'The sound banks of the enabled mods need {count["open"]} open files and the game can keep {count["limit"]} open. '
            'The banks past that make no sound, and the game stops with "is not a Miles Stream". Disable a mod with a sound bank')


def _paks(game, root, rel_files):
    """Pak lists, residency and stream references of one mod, per pak read folder."""
    out, scoped, issues = {}, set(), []
    pak_root = root / PAKS_DIR
    platforms = sorted(p.name for p in pak_root.iterdir() if p.is_dir()) if pak_root.is_dir() else []
    levels = level_settings(root)
    contexts = PAKS['contexts']
    places = [(where, base, base.resolve()) for where, base in (('game', game), ('mod', root))]
    level_lists = {}
    for path in levels:
        scoped.add(_rel(path, root))
        try:
            rows = _kv_children(_kv(path)[0].children, PAKS['level_pak_key']) or []
        except (OSError, ValueError, IndexError) as exc:
            issues.append({'kind': 'unreadable_level_settings', 'path': _rel(path, root), 'message': str(exc)})
            continue
        level_lists[path.stem] = [
            {'pak': e.key, 'context': contexts[int(e.value)] if (e.value or '').strip().isdigit() and int(e.value) < len(contexts) else 'never'}
            for e in rows
        ]
    for platform in platforms:
        folder = pak_root / platform
        preload = []
        listing = folder / PAKS['preload_list']
        if listing.is_file():
            scoped.add(_rel(listing, root))
            try:
                preload = _rson_arrays(listing).get(PAKS['preload_key'], [])
            except (OSError, ValueError) as exc:
                issues.append({'kind': 'unreadable_preload', 'path': _rel(listing, root), 'message': str(exc)})
        rpaks = {p.name.casefold(): p for p in folder.iterdir() if p.is_file() and p.suffix.casefold() == PAKS['suffix'].casefold()}
        info = {}
        for key, path in rpaks.items():
            try:
                info[key] = dict(_once(rpak_info, path))
                if 'streams' in info[key]:
                    info[key]['streams'] = [dict(ref) for ref in info[key]['streams']]
                for model, past in _once(models_past_memory, path) or ():
                    issues.append({'kind': 'model_data_past_end', 'path': _rel(path, root), 'message': f'{model}: {past} bytes'})
            except (OSError, ValueError) as exc:
                info[key] = {**info.get(key, {}), 'error': str(exc)}
        referenced, missing, unknown = set(), set(), set()

        def cost(name):
            row = info.get(name.casefold())
            if row is None:
                if name.casefold() not in missing:
                    missing.add(name.casefold())
                    issues.append({'kind': 'missing_pak', 'path': f'{PAKS_DIR}/{platform}/{name}', 'message': 'The mod lists this RPAK but does not have it. Install the mod again.'})
                return 0
            referenced.add(name.casefold())
            scoped.add(_rel(rpaks[name.casefold()], root))
            if 'decompressed_bytes' not in row:
                # Header not readable with the format profile: cost is unknown, never guessed.
                unknown.add(rpaks[name.casefold()].name)
                return 0
            return row['decompressed_bytes']

        always = sum(cost(n) for n in preload)
        per_level = {level: sum(cost(r['pak']) for r in rows if r['context'] != 'never') for level, rows in level_lists.items()}
        streams = {}
        for key, row in info.items():
            for ref in row.get('streams', ()):
                # Stream names are GAME-path relative; the GAME search path is the game root
                # followed by the mod folders, so look in the root, then this mod. Other mods
                # are resolved by scan() once the load order is known.
                ref.update(resolved_in=None, bytes=0, referenced_by=rpaks[key].name)
                for where, base, real in places:
                    target = (base / ref['ref']).resolve()
                    if target.is_relative_to(real) and target.is_file():
                        ref.update(resolved_in=where, bytes=target.stat().st_size)
                        break
                streams[ref['ref'].casefold()] = ref
        patch_list = None
        for name in preload if _rule('patch_list') else ():
            if path := rpaks.get(name.casefold()):
                try:
                    patch_list = patch_list or _once(patchlists.read, path)
                except (OSError, ValueError, struct.error) as exc:
                    issues.append({'kind': 'unreadable_pak', 'path': _rel(path, root), 'message': str(exc)})
        slots, slots_unread = _engine_slots(rpaks, referenced) if _rule('engine_slot') else ({}, [])
        out[platform] = {
            'preload': preload,
            'patch_list': patch_list,
            'patch_files': sorted(p.name for p in rpaks.values() if re.search(r'\(\d+\)$', p.stem)),
            'engine_slots': slots,
            'engine_slots_unread': slots_unread,
            'levels': {lv: rows for lv, rows in level_lists.items()},
            'rpaks': [{'file': rpaks[k].name, **v} for k, v in sorted(info.items())],
            'unlisted': sorted(rpaks[k].name for k in info if k not in referenced),
            'residency': {
                'always_bytes': always,
                'level_bytes': per_level,
                'stream_bytes': sum(s['bytes'] for s in streams.values()),
                'disk_bytes': sum(v.get('bytes', 0) for v in info.values()),
                # Installed rpaks no preload or level list names: on disk, loaded by no list.
                'unlisted_bytes': sum(v.get('decompressed_bytes', 0) for k, v in info.items() if k not in referenced),
                'unknown_paks': sorted(unknown),
            },
        }
    return out, scoped, issues


def missing_plugins(game, root):
    """Why the mod in root lacks something: a sentence for each plugin it asks for that this game does not load."""
    from universal_mod_rpak_only import requirements
    import universal_replug as replug

    wanted = [row['file'] for row in requirements(root).get('plugins', [])]
    if not wanted:
        return []
    layout = replug.Layout(game)
    wanted = [file for file in wanted if not layout.loads(file)]
    labels = {file.casefold(): info['label'] for info in replug.bundled_plugins()[0] for file in info['files']} if wanted else {}
    out = []
    for file in wanted:
        problem = 'is installed but switched off' if layout.target(file).is_file() else 'is not installed'
        where = 'Install it in ReDeploy' if file.casefold() in labels else 'It does not come with RUT'
        out.append(f'Needs the plugin {labels.get(file.casefold(), file)}, which {problem}. {where}.')
    return out


def _plugin_problems(game, root):
    try:
        return missing_plugins(game, root)
    except (OSError, ValueError, KeyError, AttributeError, TypeError) as exc:
        return [f'The plugins this mod needs could not be checked: {exc}']


def _screen_problems(rel_files):
    """Labels that a screen in the 3D world shows by itself: drawing one ends the game."""
    top = OVERRIDES_DIR.casefold() + '/'
    names = {rel.casefold().removeprefix(top): path for rel, path in rel_files.items() if rel.casefold().startswith(top)}
    try:
        if vgui_hud.SCREENS not in names:
            return []
        found = vgui_hud.world_screen_labels(lambda path: _text(path), names)
    except (OSError, ValueError, KeyError, IndexError, AttributeError, TypeError) as exc:
        return [{'kind': 'unreadable_screens', 'path': vgui_hud.SCREENS, 'message': f'The screens of this mod could not be checked: {exc}'}]
    return [
        {'kind': 'visible_label', 'path': route, 'message': f'The screen {name} shows {len(labels)} label{"s" * (len(labels) != 1)} in the 3D world, which ends the game: {", ".join(labels)}. '
         'Start them hidden and draw their text with a RUI, as the HUD parts do'}
        for name, route, labels in found
    ]


def _mod(game, root, files, order, status, required, verify):
    mods_root = game / MODS_DIR
    rel_files = {_rel(f, root): f for f in files}
    route = packs.route(mods_root, root)
    mod = {'folder': route, 'path': str(root), 'order': order, 'problems': [], 'issues': []}
    try:
        fields, problems, localization, playlists, convars = _settings(root)
    except (OSError, ValueError, IndexError) as exc:
        fields, problems, localization, playlists, convars = {}, [f'mod.vdf unreadable: {exc}'], [], [], []
    mod.update({k: fields.get(k.casefold(), '') for k in REQUIRED_KEYS})
    mod['id'] = fields.get(ID_KEY.casefold(), '')
    mod['problems'] = problems
    mod['valid'] = not problems
    listed, raw = status.get(mod['id'].casefold(), (None, None)) if mod['id'] else (None, None)
    mod['status_listed'] = listed is not None
    mod['status_value'] = raw
    mod['enabled'] = True if listed is None else listed
    priority = (fields.get(OVERRIDES['priority_key'].casefold()) or str(OVERRIDES['default_priority'])).strip()
    mod['override_priority'] = int(priority) if re.fullmatch(r'[+-]?\d+', priority) else None
    overridable = '/' not in route or not OVERRIDES['direct_children_only']
    mod['required'] = mod['id'].casefold() in required if mod['id'] else False
    mod['playlist_filter'] = playlists
    mod['convars'] = convars
    scoped = {SETTINGS_FILE}
    mod['localization'] = {'files': localization, 'missing': [p for p in localization if p.replace('\\', '/') not in rel_files]}
    scoped.update(p.replace('\\', '/') for p in localization)
    scripts = []
    if SCRIPT_LIST in rel_files:
        scoped.add(SCRIPT_LIST)
        try:
            scripts = _rson_arrays(rel_files[SCRIPT_LIST]).get(SCRIPT_LIST_KEY, [])
        except (OSError, ValueError) as exc:
            mod['issues'].append({'kind': 'unreadable_scripts', 'path': SCRIPT_LIST, 'message': str(exc)})
    script_root = PurePosixPath(SCRIPT_ROOT)
    mod['scripts'] = {'count': len(scripts), 'missing': [s for s in scripts if str(script_root / s) not in rel_files]}
    try:
        mod['paks'], pak_scoped, pak_issues = _paks(game, root, rel_files)
    except OSError as exc:
        mod['paks'], pak_scoped, pak_issues = {}, set(), [{'kind': 'unreadable_paks', 'message': str(exc)}]
    scoped |= pak_scoped
    mod['issues'] += pak_issues
    mod['issues'] += [{'kind': 'needs_plugin', 'message': text} for text in _plugin_problems(game, root)]
    mod['issues'] += _screen_problems(rel_files)
    markers = _markers(root)
    mod['producers'] = [{'file': m['file'], 'schema': m['schema'], 'declared_files': len(m['rows'])} for m in markers]
    declared = {}
    for marker in markers:
        for row in marker['rows']:
            declared[row['path'].replace('\\', '/')] = (marker['file'], row)
    marker_names = {m['file'] for m in markers}
    rows = []
    for rel, path in sorted(rel_files.items()):
        try:
            size = path.stat().st_size
        except FileNotFoundError:
            continue  # a plugin's file of a running game, gone since the folder was listed
        scope = 'metadata' if rel in marker_names else 'mod' if rel in scoped else 'search_path'
        if overridable and rel.casefold().startswith(OVERRIDES_DIR.casefold() + '/'):
            scope = 'override'
        row = {'path': rel, 'bytes': size, 'scope': scope}
        if rel in declared:
            row['declared_by'] = declared[rel][0]
            expected = declared[rel][1]
            expected_size = expected.get(MANIFEST['size_key'])
            row['state'] = 'size_mismatch' if isinstance(expected_size, int) and expected_size != size else 'declared'
        elif declared and rel not in marker_names:
            row['state'] = 'undeclared'
        rows.append(row)
    if verify:
        hash_key = MANIFEST['hash_key']
        targets = [(r, rel_files[r['path']]) for r in rows if r['path'] in declared and declared[r['path']][1].get(hash_key)]
        with file_threads() as pool:
            for (row, _), digest in zip(targets, pool.map(lambda t: _sha256(t[1]), targets)):
                row['state'] = 'verified' if digest == declared[row['path']][1][hash_key] else 'modified'
    present = {r['path'] for r in rows}
    missing = sorted(p for p in declared if p not in present)
    mod['ownership'] = {
        'files': len(rows),
        'bytes': sum(r['bytes'] for r in rows),
        'declared_missing': missing,
        'modified': [r['path'] for r in rows if r.get('state') in ('modified', 'size_mismatch')],
        'undeclared': [r['path'] for r in rows if r.get('state') == 'undeclared'],
        'search_path_files': sum(r['scope'] == 'search_path' for r in rows),
    }
    mod['_files'] = rows
    return mod


_lists = {}  # game: [how many blocks keep its list, (what it was made from, the list)]


@contextlib.contextmanager
def kept_list(game):
    """In this block scan() reads the mods again only when something changed in the game since the last time."""
    key = _batch_key(_home(game))
    row = _lists.setdefault(key, [0, None])
    row[0] += 1
    try:
        yield
    finally:
        row[0] -= 1
        if not row[0]:
            del _lists[key]


def _listed_from(game):
    """What a list of the mods depends on: the names, sizes and times of the files of the mods and plugins, and the changes of this program."""
    found, folders = [], [str(game / MODS_DIR), str(game / 'plugins')]
    while folders:
        try:
            with os.scandir(folder := folders.pop()) as entries:
                for entry in entries:
                    if entry.is_dir():  # Windows writes its time later, and what is in it tells the same
                        found.append((entry.path, None, None))
                        folders.append(entry.path)
                    else:
                        stat = entry.stat()
                        found.append((entry.path, stat.st_size, stat.st_mtime_ns))
        except FileNotFoundError:
            found.append((folder, None, None))
    for path in (game / BACKUP_DIR / DUE, game / SOUNDS['game_list']):
        stat = path.stat() if path.is_file() else None
        found.append((str(path), stat and stat.st_size, stat and stat.st_mtime_ns))
    return last_change(), sorted(found, key=lambda row: row[0])


def scan(game, *, verify=False, files=False):
    """The mods of a game. In a block of kept_list() it is read once for as long as nothing changes; each caller gets a copy of its own."""
    game = _home(game)
    row = None if verify else _lists.get(_batch_key(game))
    if row is None:
        return _scan(game, verify, files)
    made_from = _listed_from(game)  # before the list is read: a change beside it counts for the next time
    if (kept := row[1]) is None or kept[0] != made_from:
        row[1] = kept = made_from, pickle.dumps(_scan(game, False, True))
    result = pickle.loads(kept[1])
    for mod in () if files else result['mods']:
        mod.pop('files', None)
    return result


@_timed('list of the mods')
def _scan(game, verify, files):
    mods_root = game / MODS_DIR
    result = {'ok': True, 'schema': SCHEMA, 'game': str(game), 'mods_folder': str(mods_root), 'order_basis': ORDER_BASIS}
    if not mods_root.is_dir():
        return {**result, 'mods': [], 'dependencies': [], 'conflicts': [], 'unreadable': [], 'loose_files': [], 'packs': [], 'totals': {}}
    unreadable = []
    roots, all_files = _walk(mods_root, unreadable)
    status, _ = _status_list(game)
    required = _required(game)
    owners = {}
    holders, loose = {root: root for root in roots}, []
    for path in all_files:
        folder = path.parent
        if folder not in holders:  # the mod of the nearest folder above that is one
            holders[folder] = next((holders[p] for p in folder.parents if p in holders), None)
        owner = holders[folder]
        if owner is None:
            loose.append(packs.route(mods_root, path))
        else:
            owners.setdefault(owner, []).append(path)
    mods = [_mod(game, root, owners.get(root, []), i, status, required, verify) for i, root in enumerate(roots)]
    # SDK load state: invalid settings, duplicate normalized id, MAX_MODS_TO_LOAD.
    taken = {}
    for mod in mods:
        if mod['order'] >= MAX_MODS_TO_LOAD:
            mod['load_state'], mod['skip_reason'] = 'skipped', f'beyond the mod system limit of {MAX_MODS_TO_LOAD} mods (profile mod_system.max_mods)'
        elif not mod['valid']:
            mod['load_state'], mod['skip_reason'] = 'skipped', '; '.join(mod['problems'])
        elif (key := normalized_id(mod['id'])) in taken:
            mod['load_state'], mod['skip_reason'] = 'skipped', f'id already used by {taken[key]}'
        else:
            taken[key] = mod['folder']
            mod['load_state'] = 'enabled' if mod['enabled'] else 'disabled'
    _resolve_streams(mods)
    result['mods'] = mods
    result['packs'] = packs.listing(game)
    inside = {part['folder']: row['id'] for row in result['packs'] for part in row['parts']}
    labels = {row['id']: row['label'] for row in result['packs']}
    for mod in mods:
        mod['pack'] = inside.get(mod['folder'])
        mod['pack_label'] = labels.get(mod['pack'], 'None')
    result['dependencies'] = dependencies(mods)
    for mod in mods:
        mod['depends_on'] = sorted({p['mod'] for r in result['dependencies'] if r['mod'] == mod['folder'] for p in r['providers']})
        mod['needed_by'] = sorted({r['mod'] for r in result['dependencies'] if any(p['mod'] == mod['folder'] for p in r['providers'])})
    result['conflicts'] = conflicts(mods, result['dependencies'])
    _choices(game, mods, result['conflicts'])
    bank_mods = [m for m in mods if m['load_state'] == 'enabled' and any(r['path'] == SOUNDS['mod_list'] for r in m['_files'])]
    count = sound_files(game, [game / SOUNDS['game_list'], *(Path(m['path']) / SOUNDS['mod_list'] for m in bank_mods)])
    result['sound_files'] = count
    if (rule := _rule('sound_files')) and count['open'] > count['limit']:
        result['conflicts'].append({
            'kind': 'sound_files', 'severity': rule.get('severity', 'warning'), 'key': SOUNDS['dir'],
            'mods': [m['folder'] for m in bank_mods], 'winner': None, 'message': _sound_text(count)})
    result['unreadable'] = unreadable
    result['older_scripts'] = [  # renew() puts all of them right
        *older_scripts(game), *(f'changed in {change}' for change in due(game)), *(f'merged from other mods: {route}' for route in other_mods(game, roots))]
    result['loose_files'] = loose
    result['totals'] = {
        'mods': len(mods),
        'enabled': sum(m['load_state'] == 'enabled' for m in mods),
        'disabled': sum(m['load_state'] == 'disabled' for m in mods),
        'skipped': sum(m['load_state'] == 'skipped' for m in mods),
        'conflicts': len(result['conflicts']),
        'bytes': sum(m['ownership']['bytes'] for m in mods),
        'always_resident_bytes': {
            p: sum(m['paks'].get(p, {}).get('residency', {}).get('always_bytes', 0) for m in mods if m['load_state'] in PAKS['resident_load_states'])
            for p in sorted({p for m in mods for p in m['paks']})
        },
    }
    for mod in mods:
        rows = mod.pop('_files')
        if files:
            mod['files'] = rows
    return result


def _loaded_paks(root, paks):
    """The paks of 1 mod folder that a preload or level list loads."""
    out = []
    for platform, row in paks.items():
        listed = [*row['preload'], *(r['pak'] for rows in row['levels'].values() for r in rows if r['context'] != 'never')]
        out += [root / PAKS_DIR / platform / name for name in listed]
    return [pak for pak in out if pak.is_file()]


def game_paks(game):
    """The paks of the game itself, each in the version the game opens."""
    import package_listings

    out, lists = [], {}
    for folder in sorted(p for p in (game / PAKS_DIR).iterdir() if p.is_dir()) if (game / PAKS_DIR).is_dir() else ():
        # name(01).rpak is a patch of name.rpak: the last one stands for the whole chain.
        chains = {}
        # An update can leave patches behind that the game does not open any more.
        for pak in (p for p in folder.iterdir() if p.suffix.casefold() == PAKS['suffix'].casefold() and not package_listings.never_opened(p, lists)):
            stem, revision = re.fullmatch(r'(.*?)(?:\((\d+)\))?', pak.stem).groups()
            chains.setdefault(stem.casefold(), []).append((int(revision or 0), pak))
        out += [max(chain)[1] for _, chain in sorted(chains.items())]
    return out


def _pak_size(pak):
    return pak.stat().st_size


def _images(pak):
    """([[guid, [[hash, name]]]], cause): what a package draws does not change until the package does."""
    import atlas_names
    import package_listings
    try:
        return package_listings.remembered(rut_paths.HOST, pak, 'atlases', lambda path: [
            [a['guid'], list(a['names'].items())] for a in atlas_names.atlases(path, rut_paths.HOST)]), None
    except (ValueError, OSError) as exc:
        return [], str(exc)


_early = {}  # (game, part): the thread that reads what every install asks of the game itself


def _early_packages(game):
    """Read the packages of the game for shared_images()."""
    import package_listings
    import universal_tf2port as tf2port

    tools, paks = tf2port.Tools(), game_paks(game)
    rows = package_listings.listed(rut_paths.HOST, paks, tools.list, tools.cache, {}) if paks else []
    drawn = list(dict.fromkeys(Path(row['package']) for row in rows if row['type'] == 'uimg'))
    with program_jobs('atlases', size=_pak_size) as pool:
        list(pool.map(_images, drawn))


def _early_scripts(game):
    """Read the scripts and programs of the game for rebase_plan()."""
    import script_faults

    found = script_faults.script_set(game, {**OVERRIDES, 'mods_dir': MODS_DIR})
    jobs = [script_faults.faults_later(found), script_faults.program_names_later(game)]
    script_faults.functions_made(found)
    for job in jobs:
        job()


EARLY = {'packages': _early_packages, 'scripts': _early_scripts}


def start_early(game):
    """Read the packages and scripts of the game itself beside the making of the mods: no mod changes what is found, and it stays for the
    next time. Who needs a part waits with wait_early(); what fails here is read again there, and is reported there."""
    import threading

    game = _home(game)

    def run(part):
        started = time.time()
        try:
            EARLY[part](game)
        except Exception as error:  # the step that needs it does it again and says what is wrong
            print(f'The early look at the {part} of the game stopped: {error}', file=sys.stderr, flush=True)
        print(f'The {part} of the game were read beside the other work in {time.time() - started:.1f} s', file=sys.stderr, flush=True)
    for part in EARLY:
        if (key := (_batch_key(game), part)) not in _early:
            _early[key] = threading.Thread(target=run, args=(part,), daemon=True)
            _early[key].start()


def wait_early(game, part):
    if thread := _early.get((_batch_key(game), part)):
        thread.join()


def shared_images(game, added=(), without=(), unread=None):
    """Image names in more than 1 atlas, over the paks enabled mods load and the paks of the game. Reads only.

    added: {folder below mods: path} of mods that are about to be installed, in place of the ones there. Only names they share count.
    without: folders of installed mods to leave out, because they are replaced next.
    widgets: interfaces that more than 1 mod brings, of which 1 shows.
    unread: a dict that gets {pak: cause} of those that are not compared.
    """
    import atlas_names
    import package_listings
    import universal_tf2port as tf2port

    game, added = _home(game), {folder.casefold(): Path(path) for folder, path in dict(added).items()}
    gone = added.keys() | {folder.casefold() for folder in without}
    tools = tf2port.Tools()

    failed = {}

    def assets(paks):
        return package_listings.listed(rut_paths.HOST, paks, tools.list, tools.cache, failed) if paks else []

    fresh = [pak for root in added.values() for pak in _loaded_paks(root, _paks(game, root, ())[0])]
    result = {'ok': True, 'game': str(game), 'atlases': 0, 'names': [], 'replaced': [], 'widgets': [], 'game_only': [], 'unreadable': []}
    if added and not any(row['type'] in ('uimg', 'ui') for row in assets(fresh)):
        return result
    paks = [pak for mod in scan(game)['mods'] if mod['load_state'] == 'enabled' and mod['folder'].casefold() not in gone
            for pak in _loaded_paks(Path(mod['path']), mod['paks'])] + fresh
    of_mods = {str(pak.resolve()) for pak in paks}
    new = {str(pak.resolve()) for pak in fresh} if added else of_mods
    paks += game_paks(game)
    paks = list(dict.fromkeys(paks))
    wait_early(game, 'packages')
    rows = assets(paks)
    drawn = {row['package'] for row in rows if row['type'] == 'uimg'}
    found, unreadable, widgets = [], result['unreadable'], {}
    for row in rows:
        if row['type'] == 'ui' and row['package'] in of_mods:
            widgets.setdefault(row['name'], set()).add(row['package'])

    wanted = [pak for pak in paks if str(pak.resolve()) in drawn]
    with program_jobs('atlases', size=_pak_size) as pool:
        for pak, (rows_of, cause) in zip(wanted, pool.map(_images, wanted)):
            found += [{'package': str(pak), 'guid': guid, 'names': dict(map(tuple, names))} for guid, names in rows_of]
            if cause:
                failed[pak] = cause
    unreadable += [{'pak': _short(pak, game), 'message': cause} for pak, cause in failed.items()]
    if unread is not None:
        unread.update(failed)
    result['atlases'] = len(found)
    for kind, rows in atlas_names.shared(found).items():
        for row in rows:
            full = {str(Path(p).resolve()) for p in row['paks']}
            row['paks'] = [_short(p, game) for p in row['paks']]
            # The game itself has versions of a pak that it never loads together.
            if full & new:
                result[kind].append(row)
            elif not full & of_mods:
                result['game_only'].append(row)
    result['widgets'] = [{'name': name, 'paks': sorted(_short(p, game) for p in there)} for name, there in sorted(widgets.items())
                         if len(there) > 1 and there & new]
    result['ok'] = not result['names']
    return result


def old_paks(game, root, target):
    """What replacing the installed mod folder target by the one at root does to its models: (kept, lost). Reads only.

    kept: {platform: [(pak, files below target)]}: preloaded paks with models that the new version does not have. They stay.
    lost: the names of the models that go, because their pak cannot stay: it shares an asset with the new version (both would
    load), needs an asset that goes, has a file name the new version uses, or holds images or effects, which count per name.
    """
    import package_listings
    import universal_tf2port as tf2port

    tools, kept, lost = tf2port.Tools(), {}, set()

    def packs(folder):
        out = {}
        for platform, row in _paks(game, folder, ())[0].items():
            paks = _loaded_paks(folder, {platform: row})
            out[platform] = {'preload': row['preload'], 'paks': {pak.resolve(): {} for pak in paks}}
            for r in package_listings.listed(rut_paths.HOST, paks, tools.list, tools.cache):
                if r.get('guid'):
                    out[platform]['paks'][Path(r['package'])][tf2port.guid_key(r['guid'])] = r
        return out

    target, new = Path(target).resolve(), packs(root)
    for platform, old in packs(target).items():
        there = {guid for rows in new.get(platform, {'paks': {}})['paks'].values() for guid in rows}
        going = {guid for rows in old['paks'].values() for guid in rows} - there
        models = {pak: {r['name'] for guid, r in rows.items() if r['type'] == 'mdl_' and guid not in there} for pak, rows in old['paks'].items()}
        stay = set()
        for pak, rows in old['paks'].items():
            if not models[pak]:
                continue
            info = rpak_info(pak)
            files = [pak, *(f for f in (pak.parent / Path(row['ref']).name for row in info.get('streams', ())) if f.is_file())]
            needs = {tf2port.guid_key(d) for r in rows.values() for d in r.get('dependencies') or ()}
            if (pak.name not in old['preload'] or not info.get('streams_known', True) or rows.keys() & there or (needs - rows.keys()) & going
                    or {r['type'] for r in rows.values()} & {'uimg', 'efct'} or any((root / _rel(f, target)).exists() for f in files)):
                lost |= models[pak]
            else:
                stay |= models[pak]
                kept.setdefault(platform, []).append((pak.name, [_rel(f, target) for f in files]))
        lost -= stay
    return kept, sorted(lost)


def _short(path, game):
    path = Path(path)
    return _rel(path, game) if path.is_relative_to(game) else path.as_posix()


def check_images(game, added, without=(), unread=None):
    """Refuse mods that share an image name with the game or with another enabled mod: the game would hang when it closes."""
    if rows := shared_images(game, added, without, unread)['names']:
        raise ValueError(
            f'The game would hang when it closes: {len(rows)} images are in more than 1 atlas. First: {rows[0]["name"] or rows[0]["hash"]} in '
            + ' and '.join(rows[0]['paks']) + '. Update or turn off the other mod, or convert the images again.')


def check_effect_names(game, added, without=(), unread=None):
    """Refuse mods that together start more particle effects than the game can name: it would stop while it loads a map."""
    import effect_names

    added = {folder: Path(path) for folder, path in dict(added).items()}
    gone = {folder.casefold() for folder in (*added, *without)}
    mods = {mod['folder']: (Path(mod['path']), _loaded_paks(Path(mod['path']), mod['paks']))
            for mod in scan(game)['mods'] if mod['load_state'] == 'enabled' and mod['folder'].casefold() not in gone}
    mods.update({folder: (root, _loaded_paks(root, _paks(game, root, ())[0])) for folder, root in added.items()})
    effect_names.check(game, mods, unread=unread)


def _unread_texts(game, unread, own):
    """A line for each file of another mod, or of the game, that the checks went on without. A file below own, the folders of the mods that
    are turned on, is an error: the game could not read it either."""
    mods = game / MODS_DIR
    texts = {path: f'{_short(Path(path), game)} ' + ('cannot be read: ' if Path(path).is_relative_to(mods) else 'of the game cannot be read, so no mod was compared with it: ')
             + cause for path, cause in unread.items()}
    if mine := [text for path, text in texts.items() if any(Path(path).resolve().is_relative_to(Path(root).resolve()) for root in own)]:
        raise ValueError('; '.join(mine))
    return [text + ('. Its mod was not compared with the others' if Path(path).is_relative_to(mods) else '') for path, text in texts.items()]


def _resolve_streams(mods):
    """Resolve each starpak reference like the GAME search path: game root, then mods in load order."""
    provided = {}
    for mod in mods:
        if mod.get('load_state') in SEARCH_PATH_STATES:
            for row in mod['_files']:
                if row['scope'] == 'search_path':
                    provided.setdefault(row['path'].casefold(), (mod['folder'], row['bytes']))
    for mod in mods:
        own = {row['path'].casefold() for row in mod['_files'] if row['scope'] == 'search_path'}
        for platform in mod['paks'].values():
            unique = {}
            for rpak in platform['rpaks']:
                for ref in rpak.get('streams', ()):
                    key = ref['ref'].casefold()
                    if ref['resolved_in'] != 'game':
                        winner, size = provided.get(key, (None, 0))
                        if winner is None and key in own:
                            winner = mod['folder']  # the mod itself when it is not enabled
                        if winner is not None and winner != mod['folder']:
                            ref.update(resolved_in='mod:' + winner, bytes=size)
                            mod['issues'].append({'kind': 'stream_from_other_mod', 'path': ref['ref'], 'provider': winner, 'optional': ref['optional'], 'message': f'{ref["referenced_by"]} takes its texture streams from another mod. Keep that mod installed.'})
                        elif winner is None:
                            mod['issues'].append({'kind': 'missing_stream', 'path': ref['ref'], 'optional': ref['optional'], 'message': f'{ref["referenced_by"]} needs this file. Install the mod again.'})
                    unique[key] = ref
            platform['residency']['stream_bytes'] = sum(r['bytes'] for r in unique.values())


def dependencies(mods):
    """Engine slots a mod reads that it does not fill itself and another mod does (profile conflicts.engine_slot).

    A slot no mod fills is left to the game's own packages and gives no row.
    """
    rule = _rule('engine_slot')
    if not rule:
        return []
    loaded_states = rule.get('load_states', PAKS['resident_load_states'])

    def state(mod):
        return mod.get('load_state', 'enabled' if mod['enabled'] else 'disabled')

    fills = {}
    for mod in mods:
        for platform, row in mod['paks'].items():
            for kind, slots in row.get('engine_slots', {}).items():
                for slot, how in slots['provides'].items():
                    fills.setdefault((platform, kind, slot), []).append((mod, how))
    out = []
    for mod in mods:
        if state(mod) == 'skipped':
            continue
        for platform, row in mod['paks'].items():
            for kind, slots in row.get('engine_slots', {}).items():
                for slot, use in slots['requires'].items():
                    owners = fills.get((platform, kind, slot), [])
                    if not owners or any(m is mod for m, _ in owners):
                        continue
                    providers = [
                        {'mod': m['folder'], 'id': m['id'], 'pak': how['pak'], 'name': how['name'], 'loaded': state(m) in loaded_states}
                        for m, how in owners
                    ]
                    out.append({
                        'mod': mod['folder'], 'id': mod['id'], 'platform': platform, 'kind': kind, 'slot': slot,
                        'paks': use['paks'], 'users': len(use['users']), 'providers': providers,
                        'loaded': state(mod) in loaded_states, 'satisfied': any(p['loaded'] for p in providers),
                    })
    return out


def _dependency_text(row):
    names = ', '.join(sorted({p['mod'] for p in row['providers']}))
    return f'{row["mod"]} reads {row["kind"]} slot {row["slot"]} ({row["users"]} uses), which only {names} fills'


def conflicts(mods, needs=None):
    """Conflicts between mods, by the kinds and rules of the profile's "conflicts" section."""
    out = []

    def state(mod):
        return mod.get('load_state', 'enabled' if mod['enabled'] else 'disabled')

    def emit(kind, rule, key, group, folders=None, **extra):
        winner = _winner(rule, group)
        out.append({
            'kind': kind, 'severity': rule.get('severity', 'warning'), 'key': key,
            'mods': folders or [m['folder'] for m in group], 'winner': winner['folder'] if winner else None, **extra,
        })

    if rule := _rule('duplicate_id'):
        groups = {}
        for mod in mods:
            if mod['valid'] and mod['id']:
                groups.setdefault(normalized_id(mod['id']), []).append(mod)
        for key, group in groups.items():
            if len(group) > 1:
                emit('duplicate_id', rule, key, group, message='The game loads only the first mod with this id and skips the others')
    if rule := _rule('shadowed_file'):
        paths = {}
        for mod in mods:
            if state(mod) in rule.get('load_states', SEARCH_PATH_STATES):
                for row in mod['_files']:
                    if row['scope'] == 'search_path':
                        paths.setdefault(row['path'].casefold(), []).append((mod, row))
        for _, rows in sorted(paths.items()):
            if len(rows) > 1:
                group = [m for m, _ in rows]
                emit(
                    'shadowed_file', rule, rows[0][1]['path'], group,
                    same_size=len({r['bytes'] for _, r in rows}) == 1,
                    disabled_mods=[m['folder'] for m in group if state(m) == 'disabled'],
                    message='Same file in several mods. The first one in the list wins',
                )
    if rule := _rule('override_file'):
        ids = {}
        for mod in mods:
            if mod['id'] and any(r['scope'] == 'override' for r in mod['_files']):
                ids.setdefault(mod['id'].casefold(), []).append(mod)
        values = set(OVERRIDES['status_values'])
        mounted = [g[0] for g in ids.values() if len(g) == 1 and g[0]['status_value'] in values and g[0]['override_priority'] is not None]
        mounted.sort(key=lambda m: (m['override_priority'], m['id'].casefold()))
        overrides = {}
        for mod in mounted:
            for row in mod['_files']:
                if row['scope'] == 'override':
                    key = row['path'][len(OVERRIDES_DIR) + 1 :]
                    overrides.setdefault(key.casefold(), (key, []))[1].append(mod)
        for _, (key, group) in sorted(overrides.items()):
            merged = group[-1]['folder'].casefold() == OVERRIDES['merge']['folder'].casefold()
            if len(group) > 1:
                emit('override_file', {**rule, 'severity': 'info'} if merged else rule, key, group,
                     priorities=[m['override_priority'] for m in group],
                     message='Changed by several mods; ReDeploy merged the changes' if merged else
                     'Same overrides path; mounted by priority then id (core_script_overrides plugin)')
    if rule := _rule('pak_name'):
        paks = {}
        for mod in mods:
            if state(mod) in rule.get('load_states', ('enabled',)):
                for platform, row in mod['paks'].items():
                    names = {n.casefold() for n in row['preload']} | {r['pak'].casefold() for rows in row['levels'].values() for r in rows}
                    for name in names:
                        paks.setdefault((platform, name), []).append(mod)
        for (platform, name), group in sorted(paks.items()):
            if len(group) > 1:
                emit('pak_name', rule, f'{PAKS_DIR}/{platform}/{name}', group,
                     message='Several mods load an RPAK with this file name. Not known which one the game uses')
    if rule := _rule('patch_list'):
        groups, files = {}, {}
        for mod in mods:
            if state(mod) in rule.get('load_states', ('enabled',)):
                for platform, row in mod['paks'].items():
                    if row['patch_list']:
                        groups.setdefault((platform, row['patch_list']['guid']), []).append((mod, row['patch_list']))
                    for name in row['patch_files']:
                        files.setdefault((platform, name.casefold()), []).append(mod)
        for (platform, _), rows in sorted(groups.items()):
            if len(rows) < 2:
                continue
            made = [m for m, _ in rows if m['folder'].casefold() == PATCH_LISTS['folder'].casefold()]
            winner = next(m for m, row in rows if row is patchlists.used([row for _, row in rows]))
            merged, others = made[:1] == [winner], [m for m, _ in rows if m not in made]
            if merged and len(others) < 2:
                continue
            emit('patch_list', {**rule, 'severity': 'info'} if merged else rule, f'{PAKS_DIR}/{platform}', others, platform=platform,
                 message='Several mods patch packages; ReDeploy merged their patch lists' if merged else
                 f'Each of these mods brings its own patch list and the game uses only the one of {winner["folder"]}, so the patches of the others '
                 'are not loaded. Turn a mod off and on in ReDeploy to merge the lists')
        for (platform, name), group in sorted(files.items()):
            if len(group) > 1:
                emit('patch_list', {**rule, 'winner': 'first'}, f'{PAKS_DIR}/{platform}/{name}', group, platform=platform,
                     message='These mods bring the same patch file; the game opens only the first one')
    if rule := _rule('engine_slot'):
        by_folder = {m['folder']: m for m in mods}
        for row in dependencies(mods) if needs is None else needs:
            if row['loaded'] and not row['satisfied']:
                group = [by_folder[row['mod']]] + [by_folder[p['mod']] for p in row['providers']]
                emit('engine_slot', rule, f'{row["kind"]} slot {row["slot"]}', group, platform=row['platform'],
                     slot_kind=row['kind'], slot=row['slot'], users=row['users'], providers=row['providers'],
                     message=_dependency_text(row) + '; none of them is loaded, so the game can crash when it is used')
    return out


def _choices(game, mods, found):
    """Mark the conflicts the user can settle: "decide" says how. "settled": the winner stands above the others by its
    own priority, so somebody chose it. A shared file counts only when the game reads the one copy that wins and the
    copies differ: a file below a folder the game itself has, not a list read from each mod in turn."""
    rows = {m['folder']: m for m in mods}
    roots = {p.name.casefold() for base in (game, *(game / r for r in OVERRIDES['merge']['base_roots'])) if base.is_dir()
             for p in base.iterdir() if p.is_dir()}
    lists = {x.casefold() for x in (*PROFILE['mod_system']['mod_lists'], SOUNDS['mod_list'], SHARED_AUDIO['list'], SHARED_AUDIO['marker'])}
    for row in found:
        row['decide'], row['settled'] = None, False
        if row['kind'] == 'duplicate_id':
            row['decide'] = 'remove'
            continue
        if row['kind'] not in ('shadowed_file', 'override_file') or row['severity'] == 'info':
            continue
        copy = row['key'] if row['kind'] == 'shadowed_file' else f'{OVERRIDES_DIR}/{row["key"]}'
        group = [m for m in row['mods'] if rows[m]['load_state'] == 'enabled']
        if len(group) < 2:
            continue
        if row['kind'] == 'shadowed_file' and (row['key'].split('/')[0].casefold() not in roots or row['key'].casefold() in lists
                                               or '/' not in row['key']):
            continue
        paths = [Path(rows[m]['path']) / copy for m in group]
        if len({p.stat().st_size for p in paths}) > 1 or len({_sha256(p) for p in paths}) > 1:
            row['decide'] = 'file' if row['kind'] == 'shadowed_file' else 'priority'
            row['settled'] = row['decide'] == 'priority' and all(
                rows[row['winner']]['override_priority'] > rows[m]['override_priority'] for m in group if m != row['winner'])


def inspect(game, ident, *, verify=False):
    result = scan(game, verify=verify, files=True)
    mod = _find(result['mods'], ident)
    involved = [c for c in result['conflicts'] if mod['folder'] in c['mods']]
    return {'ok': True, 'schema': SCHEMA, 'game': result['game'], 'mod': mod, 'conflicts': involved}


def _find(mods, ident):
    key = str(ident).replace('\\', '/').strip('/').casefold()
    hits = [m for m in mods if m['folder'].casefold() == key] or [m for m in mods if m['id'].casefold() == key]
    if not hits:
        raise ValueError(f'No installed mod has the folder or id "{ident}"')
    if len(hits) > 1:
        raise ValueError(f'"{ident}" matches several mods ({", ".join(m["folder"] for m in hits)}). Name the folder of the one you mean.')
    return hits[0]


# ---------------------------------------------------------------- mutations


def _game_closed(game):
    # Shared fail-closed check from map delivery: the executables are the ones in the game root.
    from universal_map_delivery_run import _game_closed as closed

    closed(game)


def wait_until_closed(game, report=lambda text: None, every=2.0):
    """Return once no program of the game folder runs. What is made beside the game needs no closed game, only the change of its files."""
    from universal_map_delivery_run import GameRunning

    waiting = False
    while True:
        try:
            _game_closed(game)
            break
        except GameRunning:
            if not waiting:
                report('Ready to install. Waiting until the game is closed')
            waiting = True
            time.sleep(every)
    if waiting:
        report('The game is closed. Installing')


def status_text(text, mod_id, enabled):
    """Status list text with mod_id set to the profile's enabled/disabled value, editing in place and keeping the layout."""
    value = STATUS['write_enabled'] if enabled else STATUS['write_disabled']
    if text is None:
        return modfiles.kv_quote(STATUS['list_root']) + '\n{\n\t' + modfiles.kv_quote(mod_id) + '\t\t"' + value + '"\n}\n'
    pattern = r'^(\s*"' + re.escape(mod_id) + r'"\s+"?)([^"\r\n]*)'
    listed = list(re.finditer(pattern, text, re.M | re.I))
    if listed:
        for match in reversed(listed):
            text = text[: match.start(2)] + value + text[match.end(2) :]
        return text
    close = text.rfind('}')
    if close < 0:
        raise ValueError('mods.vdf has no mod list to extend')
    line = '\r\n' if '\r\n' in text else '\n'
    head = text[:close]
    if not head.endswith('\n'):
        head += line
    return head + '\t' + modfiles.kv_quote(mod_id) + '\t\t"' + value + '"' + line + text[close:]


def without_status(text, mod_id):
    """Status list text without the lines of mod_id, for a mod that is no longer there."""
    return re.sub(r'^[ \t]*"' + re.escape(mod_id) + r'"[ \t]+"?[^"\r\n]*"?[^\r\n]*(?:\r?\n|$)', '', text, flags=re.M | re.I)


def _encode_like(raw, text):
    if raw[:2] == b'\xff\xfe':
        return b'\xff\xfe' + text.encode('utf-16-le')
    if raw[:2] == b'\xfe\xff':
        return b'\xfe\xff' + text.encode('utf-16-be')
    return (b'\xef\xbb\xbf' if raw[:3] == b'\xef\xbb\xbf' else b'') + text.encode('utf-8')


def _status_values(text):
    from formats.resource_kv.resource_kv import parse

    entries = parse(text) if text else ()
    return {e.key.casefold(): (e.value or '').strip() for e in (entries[0].children if entries else ())}


def _mounted(game, text, roots=None):
    """[{folder, id, priority}] of the mods whose overrides status list text mounts, in mount order: the last one is read. Without the generated mod.
    roots: the mod folders, when a walk found them already."""
    merge = OVERRIDES['merge']
    values, ids = _status_values(text), {}
    unreadable = []
    for root in _walk(game / MODS_DIR, unreadable)[0] if roots is None else roots:
        if OVERRIDES['direct_children_only'] and '/' in packs.route(game / MODS_DIR, root):
            continue
        if root.name.casefold() == merge['folder'].casefold() or not (root / OVERRIDES_DIR).is_dir():
            continue
        try:
            fields = _settings(root)[0]
        except (OSError, ValueError, IndexError):
            continue
        mod_id = fields.get(ID_KEY.casefold()) or ''
        priority = (fields.get(OVERRIDES['priority_key'].casefold()) or str(OVERRIDES['default_priority'])).strip()
        if mod_id and re.fullmatch(r'[+-]?\d+', priority):
            ids.setdefault(mod_id.casefold(), []).append({'folder': packs.route(game / MODS_DIR, root), 'id': mod_id, 'priority': int(priority)})
    mounted = [g[0] for key, g in ids.items() if len(g) == 1 and values.get(key) in OVERRIDES['status_values']]
    return sorted(mounted, key=lambda m: (m['priority'], m['id'].casefold()))


@_timed('merge of the scripts')
def merge_plan(game, text):
    """The generated mod for the overrides that status list text mounts, and that text with the mod's own status."""
    mounted, values = _mounted(game, text), _status_values(text)
    value = modmerge.plan(game, mounted, {**OVERRIDES, 'mods_dir': MODS_DIR, 'settings_file': SETTINGS_FILE})
    own = OVERRIDES['merge']['mod'][ID_KEY]
    if value['enabled'] or own.casefold() in values:
        text = status_text(text, own, value['enabled'])
    return value, text


@_timed('shared sounds')
def audio_plan(game, text):
    """The shared sound bank for the mods that status list text enables, and that text with the mod's own status."""
    values, rows, askers, unreadable = _status_values(text), [], [], []
    for root in _walk(game / MODS_DIR, unreadable)[0]:
        try:
            mod_id = _settings(root)[0].get(ID_KEY.casefold()) or ''
        except (OSError, ValueError, IndexError):
            continue
        route, enabled = f'{MODS_DIR}/{packs.route(game / MODS_DIR, root)}', values.get(mod_id.casefold()) in SHARED_AUDIO['status_values']
        if enabled:
            askers.append(route)
        if (root / SHARED_AUDIO['marker']).is_file():
            rows.append({'root': route, 'enabled': enabled})
    value = sharedaudio.plan(game, rows, {**SHARED_AUDIO, 'mods_dir': MODS_DIR, 'settings_file': SETTINGS_FILE}, askers)
    own = SHARED_AUDIO['mod'][ID_KEY]
    if value['banks'] or own.casefold() in values:
        text = status_text(text, own, bool(value['banks']))
    return value, text


@_timed('patch lists')
def patch_plan(game, text):
    """The shared patch list for the mods that status list text leaves on, and that text with the mod's own status."""
    values, mods, unreadable = _status_values(text), [], []
    for root in _walk(game / MODS_DIR, unreadable)[0]:
        try:
            mod_id = _settings(root)[0].get(ID_KEY.casefold()) or ''
        except (OSError, ValueError, IndexError):
            continue
        if root.name.casefold() == PATCH_LISTS['folder'].casefold() or values.get(mod_id.casefold(), PATCH_LISTS['status_values'][0]) not in PATCH_LISTS['status_values']:
            continue
        platforms = {}
        for listing in sorted((root / PAKS_DIR).glob(f'*/{PAKS["preload_list"]}')):
            try:
                platforms[listing.parent.name] = _rson_arrays(listing).get(PAKS['preload_key'], [])
            except (OSError, ValueError):
                continue  # scan() reports it
        mods.append({'root': f'{MODS_DIR}/{packs.route(game / MODS_DIR, root)}', 'platforms': platforms})
    value = patchlists.plan(game, mods, {**PATCH_LISTS, 'mods_dir': MODS_DIR, 'settings_file': SETTINGS_FILE, 'paks_dir': PAKS_DIR,
                                         'preload_list': PAKS['preload_list'], 'preload_key': PAKS['preload_key']})
    own = PATCH_LISTS['mod'][ID_KEY]
    if value['merged'] or own.casefold() in values:
        text = status_text(text, own, bool(value['merged']))
    return value, text


@_timed('lists of maps')
def names_plan(game, text):
    """The maps of the mods that status list text enables in the game's own lists of map names, and that text with the mod's own status."""
    own, values, folders = mapnames.profile(), _status_values(text), []
    for root in _walk(game / MODS_DIR, [])[0]:
        try:
            mod_id = _settings(root)[0].get(ID_KEY.casefold()) or ''
        except (OSError, ValueError, IndexError):
            continue
        if root.name.casefold() != own['folder'].casefold() and values.get(mod_id.casefold()) in OVERRIDES['status_values']:
            folders.append(packs.route(game / MODS_DIR, root))
    value = mapnames.plan(game, folders, {**OVERRIDES, 'mods_dir': MODS_DIR, 'settings_file': SETTINGS_FILE})
    if value['maps'] or own['mod'][ID_KEY].casefold() in values:
        text = status_text(text, own['mod'][ID_KEY], bool(value['maps']))
    return value, text


def _needed(audio):
    """What to say about the banks that are in the shared bank although their mod is off."""
    return [f'The sound bank {bank} stays in the shared bank although its mod is off: {root} asks for {len(events)} of its events, such as {events[0]}'
            for bank, asked in sorted(audio['needed'].items()) for root, events in asked.items()] + [
                f'{PurePosixPath(root).name} names the sound bank {name}, which the game does not have, so its sounds are silent. Install the mod again'
                for root, names in sorted(audio['absent'].items()) for name in names]


@_timed('check of the name lists')
def broken_lists(game, text):
    """What is wrong with the lists of names that the game reads with the mods that status list text enables. It ends a level load on them."""
    merge, rules = OVERRIDES['merge'], {**OVERRIDES, 'mods_dir': MODS_DIR, 'settings_file': SETTINGS_FILE}
    roots = [packs.folder(game, mod['folder']) for mod in _mounted(game, text)]
    if _status_values(text).get(merge['mod'][ID_KEY].casefold()) in OVERRIDES['status_values'] and (made := packs.folder(game, merge['folder'])).is_dir():
        roots.append(made)
    return modrebase.list_faults(game, roots, rules)


@_timed('mods onto the scripts of this game')
def rebase_plan(game):
    """What puts the overrides of every installed mod onto the scripts the game has now, for example after an update of the game."""
    folders = []
    for root in _walk(game / MODS_DIR, [])[0]:
        name = packs.route(game / MODS_DIR, root)
        if name.casefold() not in (OVERRIDES['merge']['folder'].casefold(), mapnames.profile()['folder'].casefold()):  # made new from the others
            folders.append(name)
    wait_early(game, 'scripts')
    began = time.time()
    value = modrebase.plan(game, folders, {**OVERRIDES, 'mods_dir': MODS_DIR})
    kept_results.drop_unused(game, began)
    return value


_complete = set()  # the games whose last merge read everything as it is now
MERGED = 'merged-state.json'  # in the folder of the backups: what the game and RUT were like when the last merge ended, and its answer
CODE = ('app', 'foundation', 'modules')
CHANGING = ('logs', 'screenshots')  # folders that a running game writes


def merged_state(game):
    """{part: digest} of everything a merge can read, by name, size and time: the game with its mods and packs, and the code and rules of RUT."""
    game = _home(game)
    own = BACKUP_DIR.casefold().strip('/') + '/'
    rows = [row for row in kept_results.tree(game) if not (name := row[0].casefold()).startswith(own)
            and not any(part in CHANGING for part in name.split('/')) and not name.endswith(('/', '.log'))]
    code = [[row for row in kept_results.tree(rut_paths.ROOT / place) if row[0].endswith(('.py', '.json'))] for place in CODE]
    host = [(str(path), path.stat().st_size, path.stat().st_mtime_ns) for path in [Path(rut_paths.HOST)] if path.is_file()]
    top = {}
    for name, *row in rows:
        place = '/'.join(name.split('/')[:2 if name.casefold().startswith(f'{MODS_DIR}/'.casefold()) else 1])
        top.setdefault(place, []).append([name, *row])
    parts = {**top, 'RUT': [sys.version, PROFILE, code, host]}
    return {name: kept_results.digest(json.dumps(value)) for name, value in parts.items()}


def _whole_merge(game, others):
    """A merge read everything as it is now, unless another program wrote into the mods meanwhile: others, from _others_wrote."""
    if others:
        print(f'The next merge reads everything again: {", ".join(others[:5])} came into the mods while this one ran', file=sys.stderr, flush=True)
    else:
        _complete.add(_batch_key(game))


def _others_wrote(game, began, txn=None):
    """The files that another program wrote into the mods while a merge ran. It may have read them before that."""
    ours = {row['path'].casefold() for row in txn.journal['files']} if txn else set()
    return [route for route, _, stamp in kept_results.tree(game / MODS_DIR) if stamp >= began and f'{MODS_DIR}/{route}'.casefold() not in ours]


def _note_merged(game, answer):
    """The merge of a game is complete and its packs are made: the next one with the same state has this answer."""
    key = _batch_key(_home(game))
    if key not in _complete:
        return
    _complete.discard(key)
    try:
        if not due(game):
            answer = {name: value for name, value in answer.items() if name not in ('backup', 'packs')}
            answer.update(changed=False, transaction=None, voices=[], rebased=[])
            write_atomic(_home(game) / BACKUP_DIR / MERGED, json.dumps({'state': merged_state(game), 'answer': answer}).encode())
    except (OSError, TypeError) as error:
        print(f'The end of the merge could not be noted, so the next one reads everything again: {error}', file=sys.stderr, flush=True)


def _merged_before(game):
    """The answer of the last merge when nothing that it reads has changed since, else None."""
    try:
        kept = json.loads((_home(game) / BACKUP_DIR / MERGED).read_bytes())
        if due(game):
            return None
        now, then = merged_state(game), kept['state']
        if now == then:
            return kept['answer']
        other = sorted(name for name in {*now, *then} if now.get(name) != then.get(name))
        print(f'Changed since the last merge: {", ".join(other[:8])}' + (f' and {len(other) - 8} more' if len(other) > 8 else ''), file=sys.stderr, flush=True)
        return None
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        return None


@_timed('packages that lack assets')
def fit_plan(game, folder):
    """What makes the packages of every installed mod load in this game, with its own files and what RUT brings. folder: for the new packages,
    None to make none."""
    return modfit.plan(game, {**PAKS, 'mods_dir': MODS_DIR}, folder)


def _fit_text(value):
    """Lines for the user about a fit_plan."""
    return [f"{row['package']}: {len(row['added'])} assets that this game lacks added, {len(row['taken'])} that need what it lacks left out"
            for row in value['files']] + value['warnings']


def older_scripts(game):
    """The files of mods that were made from another version of a file than the game has now. merge puts that right."""
    out = []
    for root in packs.entries(game / MODS_DIR).values():
        for route, raw in modrebase.read_bases(root).items():
            path = modrebase.game_file(game, route, OVERRIDES)
            if path and (path.stat().st_size != len(raw) or path.read_bytes() != raw):
                out.append(f'{root.name}: {route}')
    return out


def other_mods(game, roots=None):
    """The merged files that were made from other mods than mods.vdf switches on now, as after an edit by hand. merge puts that right.
    roots: as in _mounted()."""
    text, merge = decoded(packs.status(game) or b''), OVERRIDES['merge']
    found = modmerge.unfit(game, _mounted(game, text, roots), {**OVERRIDES, 'mods_dir': MODS_DIR, 'settings_file': SETTINGS_FILE})
    if not found and (packs.real(game, f"{MODS_DIR}/{merge['folder']}") / modmerge.MERGED_FOR).is_file() \
            and _status_values(text).get(merge['mod'][ID_KEY].casefold()) not in OVERRIDES['status_values']:
        return [merge['folder']]  # the merge fits, and is switched off itself
    return found


def renew(game):
    """merge, only when the game has other scripts now than the mods in it were put onto, as after an update of the game, when other mods
    are switched on than the merge was made from, or when the program that changed mods was ended before its merge. RUT does it by
    itself when it starts and before it starts a game."""
    home = _home(game)
    older, left, other = older_scripts(home), due(home), other_mods(home)
    found = {'older': older, 'other_mods': other}
    if older or left or other or due(home, 'voices'):
        return {**merge(game), **found, 'due': left}
    return {'ok': True, 'changed': False, **found, 'warnings': broken_lists(home, decoded(packs.status(home) or b''))}


def _rebase_text(value):
    """Lines for the user about a rebase_plan."""
    count = len({(row['mod'], row['path']) for row in value['files']})
    return ([f'{count} changed game files of your mods were put onto the files of this game'] if count else []) + value['warnings']


DUE = 'merge-due.json'  # in the folder of the backups: what changed since the work on the whole game was last done
_batches = {}  # game: its open Batch


class Batch:
    """Several changes of the mods of 1 game, with the work that reads all mods once, at the end. See batch()."""

    def __init__(self, game):
        self.game, self.due, self.project, self.parts, self.open = game, [], _project_hash(game), False, contextlib.ExitStack()
        self.voices = []  # the rules of voices that a plugin of this batch brings: made once, for the sound project as it is at the end
        self.merged = None  # the answer of the merge of this batch
        self.packs = {'packs': [], 'warnings': []}  # what became of the packs, filled at its end
        self.later = False  # another program changes the next mod: the last one, or renew(), does the work

    def take_apart(self):
        """The packs are taken apart by the first change and made again at the end of the batch."""
        if not self.parts:
            self.packs = self.open.enter_context(packs.flat(self.game))
            self.parts = True

    def note(self, what):
        """what: the id of a change."""
        if what not in self.due:
            self.due.append(what)
            _note_due(self.game, self.due)

    def note_voices(self, rules, wanted):
        """Voices that are made at the end, or not any more because their plugin is taken out again."""
        self.voices = [*(row for row in self.voices if row != rules), *([rules] if wanted else [])]
        _note_due(self.game, self.due, self.voices)

    def settle(self, report=None):
        """Do the work that is due now: {merged, warnings, voices, transaction}. A caller that undoes its changes when it fails calls it itself.
        report: with it, an open game is waited for, and the function is told so. Without it, an open game is an error."""
        if not self.due and not self.voices:
            return {'merged': [], 'warnings': [], 'voices': [], 'transaction': None}
        self.take_apart()
        del _batches[_batch_key(self.game)]
        try:
            value = self.merged = merge_now(self.game, project=self.project, report=report)
        finally:
            _batches[_batch_key(self.game)] = self
        self.due, self.voices, self.project = [], [], _project_hash(self.game)
        return value


def open_batch(game):
    """The batch that this program has open for a game, or None."""
    return _batches.get(_batch_key(game))


def _note_due(game, changes, voices=None):
    path = game / BACKUP_DIR / DUE
    path.parent.mkdir(parents=True, exist_ok=True)
    write_atomic(path, json.dumps({'changes': sorted({*due(game), *changes}), 'voices': due(game, 'voices') if voices is None else voices}).encode('utf-8'))


def _batch_key(game):
    return os.path.normcase(os.path.abspath(game))


def due(game, what='changes'):
    """The changes whose work on the whole game is still to come, as after a program that was stopped in a batch. Or the 'voices'."""
    try:
        return json.loads((Path(game) / BACKUP_DIR / DUE).read_text(encoding='utf-8')).get(what, [])
    except FileNotFoundError:
        return []
    except (OSError, ValueError, AttributeError):  # cut short by a stop: something was due
        return ['a stopped change'] if what == 'changes' else []


@contextlib.contextmanager
def batch(game):
    """For a block that changes several mods of a game. Each change in it only notes that the work on the whole game is due: the merge
    and check of the scripts, the packages that lack assets, the lists of maps and patches, the shared sounds and the voices. It runs
    once at the end, also when a change or the block fails. A program that is ended before it leaves a note: renew() does it then."""
    game = _home(game)
    key = _batch_key(game)
    if key in _batches:
        yield _batches[key]
        return
    here = _batches[key] = Batch(game)
    try:
        with kept_list(game), here.open:
            try:
                yield here
            except BaseException as error:
                try:
                    here.settle()
                except (ValueError, OSError, RuntimeError) as left:
                    error.add_note(f'The scripts of the mods are not merged yet, this is done at the next start: {left}')
                    print(f'Warning: the scripts of the mods are not merged yet, this is done at the next start: {left}', file=sys.stderr, flush=True)
                raise
            if not here.later:
                here.settle()
    finally:
        del _batches[key]
    if here.merged:
        _note_merged(game, here.merged)


def _changes(change):
    """packs.on_parts for a function of this module that changes mods: in a batch the packs stay apart until its end."""
    inner = packs.on_parts(change)

    @functools.wraps(change)
    def run(game, *args, **options):
        here = _batches.get(_batch_key(_home(game)))
        if here and not options.get('dry_run'):
            here.take_apart()
        return inner(game, *args, **options)
    return run


def _status(game, txn, raw, text):
    data = _encode_like(raw or b'', text)
    if data != raw:
        txn.change(f'{MODS_DIR}/{STATUS_LIST}', data, edited=True)


def _finish(game, txn, raw, text, rebased=None):
    """(merged files, warnings): put the overrides onto the scripts of this game, write the merged overrides, the shared sound bank
    and then the status list, once, in an open transaction. In a batch only the status list, and the rest is done at its end."""
    if here := _batches.get(_batch_key(game)):
        here.note(txn.id)
        txn.journal['merged_later'] = True
        _status(game, txn, raw, text)
        return [], []
    with rut_scratch.TemporaryDirectory(prefix='mod-fit-') as work:
        return _whole(game, txn, raw, text, rebased, fit_plan(game, work))


def _whole(game, txn, raw, text, rebased, fitted, ahead=None):
    rebased = rebased or rebase_plan(game)
    for route, data in rebased['writes'].items():
        txn.change(route, data, edited=True)
    for route, file in fitted['writes'].items():
        txn.change(route, source=file, edited=True)
    names, text = names_plan(game, text)  # before the merge: another mod can change the same script
    for route, data in names['writes'].items():
        txn.change(route, data)
    value, text = merge_plan(game, text)
    for route, data in value['writes'].items():
        txn.change(route, data)
    audio, text = audio_plan(game, text)
    sharedaudio.write(game, txn, audio, ahead)
    patches, text = patch_plan(game, text)
    patchlists.write(txn, patches)
    _status(game, txn, raw, text)
    return value['files'], _rebase_text(rebased) + _fit_text(fitted) + _needed(audio) + names['warnings'] + broken_lists(game, text)


def merge(game, dry_run=False, project=None):
    """Rebuild the merged overrides now, for example after a mod or a game file was edited by hand. With nothing changed since the last
    merge its answer holds, and no mod is read."""
    whole = not dry_run and _batch_key(_home(game)) not in _batches
    if whole and (kept := _merged_before(game)) is not None:
        print('Nothing that the merge reads has changed since the last one, so its result stands', file=sys.stderr, flush=True)
        return kept
    value = merge_now(game, dry_run, project)
    if whole:
        _note_merged(game, value)
    return value


@_changes
def merge_now(game, dry_run=False, project=None, report=None):
    game, began = _home(game), time.time_ns()
    if not dry_run and (here := _batches.get(_batch_key(game))):
        here.note('merge')
        return {'ok': True, 'changed': False, 'merged': [], 'warnings': [], 'dry_run': False, 'transaction': None}
    brought, project = due(game, 'voices'), project or _project_hash(game)  # project: of before the batch that this ends
    raw = packs.status(game)
    before = decoded(raw) if raw is not None else None
    names, text = names_plan(game, before)
    value, text = merge_plan(game, text)
    audio, text = audio_plan(game, text)
    # The sounds read no script, and the scripts read no sound: the sounds are made beside the work on the scripts.
    with contextlib.nullcontext() if dry_run else merge_ahead.Ahead(game, audio, text, functools.partial(_voices_due, game, project, brought)) as ahead, \
            rut_scratch.TemporaryDirectory(prefix='mod-fit-') as work:
        patches, text = patch_plan(game, text)
        # The one reads only the scripts of the mods, the other only their packages.
        steps = step_graph.run([
            step_graph.Step('scripts', lambda: rebase_plan(game)),
            step_graph.Step('packages', lambda: fit_plan(game, None if dry_run else work)),
        ], 'plans of a merge')
        rebased, fitted = steps['scripts'], steps['packages']
        changed = bool(rebased['writes'] or names['writes'] or value['writes'] or audio['writes'] or audio['build'] or patches['writes'] or patches['build']
                       or fitted['chosen']) or text != before
        out = {'ok': True, 'changed': changed, 'merged': value['files'], 'shared_audio': audio['banks'], 'patches': patches['merged'], 'dry_run': dry_run, 'transaction': None,
               'rebased': rebased['files'], 'map_names': names['maps'], 'warnings': rebased['warnings'] + _needed(audio) + names['warnings']}
        if not changed:
            out['warnings'] = out['warnings'] + broken_lists(game, text)
        if dry_run:
            return out
        if not changed:
            ours = _others_wrote(game, began)
            out['voices'] = refresh_voices(game, project, brought, ahead)
            (game / BACKUP_DIR / DUE).unlink(missing_ok=True)
            _whole_merge(game, ours)
            return out
        if report:
            wait_until_closed(game, report)  # the plans are made, and the game changes only from here on
        else:
            _game_closed(game)
        with _begin(game, 'merge', OVERRIDES['merge']['mod'][ID_KEY]) as txn:
            txn.journal['merges'] = due(game)
            out['merged'], out['warnings'] = _whole(game, txn, raw, before, rebased, fitted, ahead)
        ours = _others_wrote(game, began, txn)
        voices = refresh_voices(game, project, brought, ahead)
        (game / BACKUP_DIR / DUE).unlink(missing_ok=True)
        _whole_merge(game, ours)
        return {**out, 'voices': voices, 'transaction': txn.id, 'backup': str(txn.folder)}


def _begin(game, action, target):
    return BACKUPS.begin(game, action, target)


def _project_hash(game):
    import mod_banks  # universal_shared_audio put its folder on the path
    path = game / mod_banks.PROJECT
    return _sha256(path) if path.is_file() else None


def _voices_due(game, before, brought, now):
    """The files of rules of the voices that have to be made when the sound project was before and is now. now None: any that may have to be."""
    import universal_replug as replug
    again = now is None or now != before or replug.voices_misfit(game)
    return [replug.ROOT / rules for _, rules in replug.voices_to_make(game, brought, again)]


@_timed('voices')
def refresh_voices(game, before, brought=(), ahead=None):
    """Voice banks hold a copy of the game's sound project, so they are made again when its hash is not the one before,
    and when one has its plays as another build of the game reads them. ahead: merge_ahead.Ahead that may have them already."""
    import universal_replug as replug
    if _batch_key(game) in _batches:
        return []
    if _project_hash(game) is None or _project_hash(game) == before and not replug.voices_misfit(game):
        return replug.refresh_voices(game, brought, False, ahead) if brought else []
    return replug.refresh_voices(game, brought, True, ahead)


def _needs_text(mod):
    return [f'{mod["folder"]}: {issue["message"]}' for issue in mod.get('issues', ()) if issue['kind'] == 'needs_plugin']


@_changes
def set_enabled(game, ident, enabled, force=False):
    game = _home(game)
    state = scan(game)
    rel = f'{MODS_DIR}/{STATUS_LIST}'
    path = game / rel
    raw = path.read_bytes() if path.is_file() else None
    before = decoded(raw) if raw is not None else None
    if (pack := packs.named(ident)) and pack['id'] in packs.wanted(game):  # all its parts; those that were off stay off when it comes back
        text, slept, asleep = packs.switch(game, before, None, pack, enabled)
        mods = []
        mod = {'folder': pack['folder'], 'id': pack['id']}
    else:
        mod = _find(state['mods'], ident)
        mods = [m for m in state['mods'] if m['id'].casefold() == mod['id'].casefold()]
        text, slept, asleep = packs.switch(game, before, mod['id'], None, enabled)
        if not mod['valid']:
            raise ValueError(f'{mod["folder"]} is skipped by the game ({"; ".join(mod["problems"])}). Fix its mod.vdf first.')
    shared = [m['folder'] for m in mods]
    was, now = _status_values(before) if before is not None else {}, _status_values(text)
    mods += [m for m in state['mods'] if m not in mods and was.get(m['id'].casefold()) != now.get(m['id'].casefold())]
    same = [m['folder'] for m in mods]
    # Slots another loaded mod reads and only this status change leaves empty (or this mod reads and nothing loaded fills).
    if enabled:
        breaks = [r for r in state['dependencies'] if r['mod'] in same and not r['satisfied']]
    else:
        breaks = [r for r in state['dependencies'] if r['loaded'] and r['mod'] not in same
                  and any(p['loaded'] and p['mod'] in same for p in r['providers'])
                  and not any(p['loaded'] and p['mod'] not in same for p in r['providers'])]
    broken = [_dependency_text(r) for r in breaks]
    if broken and not enabled and not force and (_rule('engine_slot') or {}).get('on_disable') == 'refuse':
        raise ValueError('Other mods need ' + mod['folder'] + ' and the game would crash without it: ' + '; '.join(broken)
                         + '. Disable those mods first.')
    unread, own = {}, {m['folder']: Path(m['path']) for m in mods}
    if enabled and not force:
        check_effect_names(game, own, unread=unread)
    unchecked = _unread_texts(game, unread, own.values())
    _game_closed(game)
    data = _encode_like(raw or b'', text)
    waits = list(packs.waits(text, asleep).values())
    if raw == data and asleep == slept:
        return {'ok': True, 'changed': False, 'mod': mod['folder'], 'id': mod['id'], 'enabled': enabled, 'transaction': None, 'shares_status_with': same,
                'warnings': waits}
    project = _project_hash(game)
    with _begin(game, 'enable' if enabled else 'disable', mod['id']) as txn:
        merged, needed = _finish(game, txn, raw, text)
        if asleep != slept:
            txn.change(packs.home_route(packs.ASLEEP), packs.as_json(asleep) if asleep else None)
    voices = refresh_voices(game, project)
    warnings = [text + ('; enable one of them too, the game crashes on an empty slot' if enabled else '; it now reads an empty slot and the game crashes on use')
                for text in broken] + needed + unchecked
    for row in mods:
        if enabled:
            warnings += _needs_text(row)
        elif (loose := row['ownership']['search_path_files']) and not packs.holds(game, row['id']):
            warnings.append(f'{row["folder"]}: {loose} loose files stay on the GAME search path while disabled (SDK code read; paks, scripts and overrides stop)')
        if not enabled and row['required']:
            warnings.append(f'{row["id"]} is listed in {MODS_DIR}/{REQUIRED_LIST}')
    if len(shared) > 1:
        warnings.append('The status list is keyed by id; this also applies to ' + ', '.join(f for f in shared if f != mod['folder']))
    warnings += waits
    return {
        'ok': True, 'changed': True, 'mod': mod['folder'], 'id': mod['id'], 'enabled': enabled,
        'transaction': txn.id, 'backup': str(txn.folder), 'shares_status_with': same, 'warnings': warnings, 'breaks': breaks,
        'merged': merged, 'voices': voices,
    }


@_changes
def uninstall(game, ids, files=()):
    """Delete the folders of these mods and the given files, and take the mods out of the status list, in one transaction."""
    game = _home(game)
    wanted = {i.casefold() for i in ids}
    folders = [m['folder'] for m in scan(game)['mods'] if m['id'].casefold() in wanted]
    _game_closed(game)
    path = game / MODS_DIR / STATUS_LIST
    raw = path.read_bytes() if path.is_file() else None
    text = _text(path) if raw is not None else None
    project = _project_hash(game)
    with _begin(game, 'uninstall', ', '.join(ids)) as txn:
        routes = [_rel(f, game) for folder in folders for f in _tree(game / MODS_DIR / folder)]
        txn.changes(map(Change, dict.fromkeys([*routes, *files])))
        if text is not None:
            for ident in ids:
                text = without_status(text, ident)
        merged = _finish(game, txn, raw, text)[0] if text is not None else []
    for folder in folders:
        _drop_folders(game / MODS_DIR / folder)
    voices = refresh_voices(game, project)
    return {'ok': True, 'mods': folders, 'transaction': txn.id, 'backup': str(txn.folder), 'merged': merged, 'voices': voices}


def _drop_folders(root):
    for sub in sorted((p for p in root.rglob('*') if p.is_dir()), key=lambda p: -len(p.parts)):
        _drop_empty(sub)
    _drop_empty(root)


@_changes
def remove(game, ident):
    """Take 1 mod out of the game. One that comes with RUT goes with the files and plugins RUT installed for it."""
    game = _home(game)
    state = scan(game)
    if (pack := packs.named(ident)) and pack['id'] in packs.wanted(game):
        raise ValueError(f'{pack["label"]} is made of several mods. Remove the parts you do not want, or switch the whole pack off')
    mod = _find(state['mods'], ident)
    import universal_bundled_mods as bundled
    receipt = bundled._receipt(game)
    for row in bundled.catalog()[0].values():
        if row['id'] in receipt and mod['id'].casefold() in {m.casefold() for m in row['mods']}:
            return bundled.remove(game, row['id'])
    if any(m['folder'] != mod['folder'] and Path(m['path']).is_relative_to(mod['path']) for m in state['mods']):
        raise ValueError(f'{mod["folder"]} has other mods in its folder. Remove those first.')
    shared = any(m['folder'] != mod['folder'] and m['id'].casefold() == mod['id'].casefold() for m in state['mods'])
    _game_closed(game)
    path = game / MODS_DIR / STATUS_LIST
    raw = path.read_bytes() if path.is_file() else None
    text = _text(path) if raw is not None else None
    project = _project_hash(game)
    root, merged = game / MODS_DIR / mod['folder'], []
    with _begin(game, 'uninstall', mod['folder']) as txn:
        for file in _tree(root):
            txn.change(_rel(file, game))
        if text is not None:
            if mod['id'] and not shared:
                text = without_status(text, mod['id'])
            merged = _finish(game, txn, raw, text)[0]
    _drop_folders(root)
    return {'ok': True, 'removed': mod['folder'], 'transaction': txn.id, 'backup': str(txn.folder), 'merged': merged,
            'voices': refresh_voices(game, project)}


def _with_priority(text, value):
    """The settings text of a mod with its overridePriority set, the rest as it is."""
    key = OVERRIDES['priority_key']
    pattern = r'^(\s*"?' + re.escape(key) + r'"?[ \t]+)("[^"\r\n]*"|[^\s"]+)'
    if re.search(pattern, text, re.M | re.I):
        return re.sub(pattern, lambda m: f'{m[1]}"{value}"', text, flags=re.M | re.I)
    line = '\r\n' if '\r\n' in text else '\n'
    beside = re.search(r'^([ \t]*)"?' + re.escape(ID_KEY) + r'"?[ \t]+("[^"\r\n]*"|[^\s"]+)[^\r\n]*', text, re.M | re.I)
    if not beside:
        raise ValueError(f'{SETTINGS_FILE} has no line for its {ID_KEY}')
    return text[: beside.end()] + f'{line}{beside[1]}"{key}"\t"{value}"' + text[beside.end():]


@_changes
def prefer(game, ident, over):
    """Let 1 mod win the files it shares with others, in one transaction. A changed game file (overrides) follows the
    priority of the mod. A loose file follows the folder order, which other RUT parts find a mod by, so the copies in front
    of the winner's are taken out instead. They are always kept: a rollback or restore puts them back."""
    game = _home(game)
    state = scan(game)
    rows = {m['folder']: m for m in state['mods']}
    mod, others = _find(state['mods'], ident), {_find(state['mods'], o)['folder'] for o in over}
    name = mod['folder']
    ahead, out = [], []
    for row in state['conflicts']:
        if name not in row['mods'] or row['winner'] == name or not others & set(row['mods']):
            continue
        if row['decide'] == 'priority':
            ahead += [rows[m]['override_priority'] for m in row['mods'] if m in others]
        elif row['decide'] == 'file':
            out += [f'{MODS_DIR}/{m}/{row["key"]}' for m in row['mods'][: row['mods'].index(name)] if m in others]
    if not ahead and not out:
        return {'ok': True, 'changed': False, 'mod': name, 'transaction': None}
    _game_closed(game)
    path = game / MODS_DIR / STATUS_LIST
    raw = path.read_bytes() if path.is_file() else None
    project = _project_hash(game)
    with _begin(game, 'prefer', name) as txn:
        if ahead:
            file = Path(mod['path']) / SETTINGS_FILE
            before = file.read_bytes()
            text = _with_priority(_text(file), max(max(ahead) + 1, mod['override_priority']))
            txn.change(_rel(file, game), _encode_like(before, text), kept=True)
        for route in out:
            txn.change(route, kept=True)
        merged = _finish(game, txn, raw, _text(path))[0] if raw is not None else []
    return {'ok': True, 'changed': True, 'mod': name, 'files_out': out, 'transaction': txn.id, 'backup': str(txn.folder),
            'merged': merged, 'voices': refresh_voices(game, project)}


def _drop_empty(folder):
    try:
        folder.rmdir()
    except OSError:
        pass


def history(game):
    game = _home(game)
    rows = BACKUPS.history(game)
    return {'ok': True, 'schema': SCHEMA, 'game': str(game), 'backups': str(game / BACKUP_DIR), 'transactions': rows}


@_changes
def rollback(game, transaction):
    game = _home(game)
    _, journal = BACKUPS._named(game, transaction)
    if journal.get('merged_later') and not journal.get('rolled_back_by'):  # its part of the merged files goes with it
        with batch(game) as here:
            for _, later in list(BACKUPS._journals(game))[::-1]:
                if transaction in later.get('merges', ()) and not later.get('rolled_back_by') and BACKUPS.can_undo(game, later['id']):
                    _roll_back(game, later['id'])
                    for other in later['merges']:
                        here.note(other)
            here.note(transaction)
            return _roll_back(game, transaction)
    out = _roll_back(game, transaction)
    if journal.get('merges'):  # the mods stay, so the next start merges them again
        _note_due(game, journal['merges'])
    return out


def _roll_back(game, transaction):
    project = _project_hash(game)

    def make(txn):
        path = game / MODS_DIR / STATUS_LIST
        sharedaudio.write(game, txn, audio_plan(game, _text(path) if path.is_file() else None)[0])

    out = {'ok': True, **BACKUPS.rollback(game, transaction, _game_closed, make)}
    return {**out, 'voices': refresh_voices(game, project)}


@_changes
def restore(game, transaction):
    """Put back what a transaction without a backup replaced and RUT did not write, then fit the generated files to it."""
    game = _home(game)
    out = BACKUPS.restore(game, transaction, _game_closed)
    return {'ok': True, **out, 'merged': merge(game)['merged']}


# ---------------------------------------------------------------- install


def _tree(folder):
    """Every regular file below folder (no links followed), sorted."""
    out, left = [], [str(folder)]
    while left:
        try:
            with os.scandir(left.pop()) as found:
                entries = sorted(found, key=lambda entry: entry.name)
        except OSError:  # it went away
            continue
        out += [Path(entry.path) for entry in entries if entry.is_file(follow_symlinks=False)]
        left += [entry.path for entry in reversed(entries) if entry.is_dir(follow_symlinks=False) and not entry.is_junction()]
    return out


def _other_mods(game, root, target, fields, installed, coming):
    """Collisions with mods that are not an older version of the one in root: its folder, or a pak name, belongs to another mod.

    target: its folder below mods. coming: folders whose installed mod this install or the caller replaces."""
    def said(row, key):
        return str(row.get(key) or '').strip().casefold()

    def titled(row):
        return f'{row.get("name") or row.get("id") or "A mod without readable settings"} by {row.get("author") or "an unknown author"}'

    out, own = [], next((m for m in installed if m['folder'].casefold() == target.casefold()), None)
    new = titled({'name': fields.get('name'), 'id': fields.get(ID_KEY.casefold()), 'author': fields.get('author')})
    if own and (normalized_id(own['id']) != normalized_id(fields.get(ID_KEY.casefold(), '')) or said(own, 'author') != said(fields, 'author')):
        out.append({'kind': 'other_mod', 'blocking': True, 'path': f'{MODS_DIR}/{target}', 'installed': own['folder'],
                    'message': f'{new} would replace another mod in the folder {own["folder"]}: {titled(own)}. To keep both, give the new mod '
                               f'its own folder and id. To replace the installed one, remove it first.'})
    names = lambda mod: {(p.parent.name, p.name.casefold()) for p in _loaded_paks(Path(mod['path']), mod['paks'])}  # noqa: E731
    before = names(own) if own else set()  # an update keeps the names it had
    fresh = {(p.parent.name, p.name.casefold()): p for p in _loaded_paks(root, _paks(game, root, {_rel(p, root): p for p in _tree(root)})[0])}
    for other in installed:
        if other['load_state'] == 'enabled' and other['folder'].casefold() not in coming:
            for key in sorted((fresh.keys() - before) & names(other)):
                out.append({'kind': 'other_pak', 'blocking': True, 'path': f'{MODS_DIR}/{target}/{_rel(fresh[key], root)}', 'installed': other['folder'],
                            'message': f'{new} and the installed {titled(other)} (folder {other["folder"]}) both load an RPAK named {fresh[key].name}. '
                                       f'Give the RPAK of the new mod its own name, or turn the installed mod off first'})
    return out


def _updated_list(installed, coming):
    """The pak list of an installed mod with the paks of an update: the new run stands where the first of them stood."""
    new = {name.casefold() for name in coming}
    at = next((i for i, name in enumerate(installed) if name.casefold() in new), len(installed))
    return [*installed[:at], *coming, *(name for name in installed[at:] if name.casefold() not in new)]


def install_plan(game, source, *, folder=None, replace=False, without=(), take_over=(), assets_only=False):
    """What `install` would copy, from a mod folder or a game overlay (export) folder; nothing is written.

    without, take_over, assets_only: as for install."""
    game, source = _home(game), _home(source)
    if not source.is_dir():
        raise ValueError(f'Not a folder: {source}')
    if _inside(game, source) or _inside(source, game):
        raise ValueError('The source folder must be outside the game folder')
    skipped, backed = [], ' and backed up' if keeps_backups() else ''
    if any(p.name.casefold() == SETTINGS_FILE.casefold() for p in source.iterdir() if p.is_file()):
        layout, roots = 'mod', [source]
        prefix = PurePosixPath(MODS_DIR, folder or source.name)
        entries = [(f, str(prefix / _renamed(_rel(f, source), source.name, prefix.name))) for f in _tree(source)]
        targets = {source: str(prefix)}
    else:
        if folder:
            raise ValueError('--folder applies to a single mod folder, not to an overlay')
        unreadable = []
        mods_src = next((p for p in source.iterdir() if p.is_dir() and p.name.casefold() == MODS_DIR.casefold()), None)
        roots = _walk(mods_src, unreadable)[0] if mods_src else []
        if unreadable:
            raise ValueError('These folders could not be read: ' + ', '.join(u['path'] for u in unreadable))
        if not roots:
            raise ValueError(f'{source} is not a mod folder. A mod folder has a {SETTINGS_FILE} in it. If the mod is 1 folder deeper, choose that folder.')
        layout = 'overlay'
        manifests = {m['file'] for m in _markers(source)} if INSTALL['skip_root_manifests'] else set()
        entries = []
        for f in _tree(source):
            rel = _rel(f, source)
            if rel in manifests:
                skipped.append(rel)
            else:
                entries.append((f, PurePosixPath(MODS_DIR, *PurePosixPath(rel).parts[1:]).as_posix() if PurePosixPath(rel).parts[0] == mods_src.name else rel))
        targets = {r: PurePosixPath(MODS_DIR, _rel(r, mods_src)).as_posix() for r in roots}
    at = lambda route: packs.real(game, route)  # noqa: E731  (a part of a pack is in the pack's folder)
    if assets_only:
        if missing := [t for t in targets.values() if not (at(t) / SETTINGS_FILE).is_file()]:
            raise ValueError('Only an installed mod can get new assets alone: ' + ', '.join(missing))
        inside = lambda rel, *parts: any(PurePosixPath(rel).is_relative_to(PurePosixPath(t, *parts)) for t in targets.values())  # noqa: E731
        entries = [(f, rel) for f, rel in entries if not inside(rel) or inside(rel, PAKS_DIR) or inside(rel, PurePosixPath(SOUNDS['mod_list']).parent)]
    collisions, mods, ids = [], [], {}
    installed = scan(game)['mods']
    coming = {_rel(game / t, game / MODS_DIR).casefold() for t in targets.values()} | {name.casefold() for name in without}
    agreed = {name.casefold() for name in take_over}
    for root in roots:
        target = str(targets[root])
        try:
            fields, problems, *_ = _settings(root)
        except (OSError, ValueError, IndexError) as exc:
            fields, problems = {}, [f'{SETTINGS_FILE} unreadable: {exc}']
        mod_id = fields.get(ID_KEY.casefold(), '')
        mods.append({'source': str(root), 'folder': _rel(game / target, game / MODS_DIR), 'id': mod_id, 'problems': problems})
        if problems:
            collisions.append({'kind': 'invalid_mod', 'blocking': True, 'path': target, 'message': '; '.join(problems)})
            continue
        for text in _plugin_problems(game, root):
            collisions.append({'kind': 'needs_plugin', 'blocking': False, 'path': target, 'message': text})
        key = normalized_id(mod_id)
        if key in ids:
            collisions.append({'kind': 'duplicate_id', 'blocking': True, 'id': mod_id, 'path': target, 'message': f'It has the same id as {ids[key]} in the folder you chose'})
        ids[key] = target
        folder_rel = _rel(game / target, game / MODS_DIR).casefold()
        for other in installed:
            if other['id'] and normalized_id(other['id']) == key and other['folder'].casefold() != folder_rel:
                collisions.append({'kind': 'mod_id', 'blocking': True, 'id': mod_id, 'path': target, 'installed': other['folder'],
                                   'message': f'Installed mod {other["folder"]} already uses this id, and the game loads only 1 mod per id'})
        if folder_rel not in agreed:
            collisions += _other_mods(game, root, mods[-1]['folder'], fields, installed, coming)
        if at(target).exists():
            collisions.append({'kind': 'mod_folder', 'blocking': not replace, 'path': target,
                               'message': 'This mod folder is already installed' + ('. Its assets are updated, everything else stays' if replace and assets_only else '. It is replaced' + backed if replace else '. Turn on "Replace the installed mod folder" to update it')})
    planned = {rel.casefold() for _, rel in entries}
    if _rule('sound_files'):  # with every mod of the source enabled
        kept = [m for m in installed if m['load_state'] == 'enabled' and m['folder'].casefold() not in {x['folder'].casefold() for x in mods}]
        count = sound_files(game, [game / SOUNDS['game_list'], *(Path(m['path']) / SOUNDS['mod_list'] for m in kept),
                                   *(root / SOUNDS['mod_list'] for root in roots)], [rel for _, rel in entries])
        if count['open'] > count['limit'] and any((root / SOUNDS['mod_list']).is_file() for root in roots):
            collisions.append({'kind': 'sound_files', 'blocking': False, 'path': SOUNDS['dir'], 'message': _sound_text(count)})
    copy, identical, overwrite = [], [], []
    there = [(src, at(rel)) for src, rel in entries if at(rel).is_file()]
    with file_threads() as pool:
        same = dict(zip((dest for _, dest in there), pool.map(lambda pair: same_content(*pair), there)))
    own = tuple(f'{target}/'.casefold() for target in targets.values())
    for src, rel in entries:
        if PurePosixPath(rel).suffix.casefold() == '.rpak':
            for ref in (row['ref'] for row in rpak_info(src).get('streams', ())):
                if ref.casefold() not in planned and ref.casefold().startswith(f'{MODS_DIR}/'.casefold()) and (
                        not at(ref).is_file() or replace and not assets_only and ref.casefold().startswith(own)):
                    collisions.append({'kind': 'missing_stream', 'blocking': True, 'path': rel,
                                       'message': f'Reads {ref}, which would not be there, and the game stops at that. Was the mod folder renamed? Make the mod again for this folder.'})
        dest = at(rel)
        if dest.is_dir():
            collisions.append({'kind': 'file', 'blocking': True, 'path': rel, 'message': 'The game folder has a folder with the name of this file'})
        elif dest not in same:
            copy.append((src, rel))
        elif same[dest]:
            identical.append(rel)
        else:
            overwrite.append((src, rel))
            inside = any(PurePosixPath(rel).is_relative_to(t) for t in targets.values())
            if not inside:
                collisions.append({'kind': 'file', 'blocking': not replace, 'path': rel,
                                   'message': 'The game folder has a different file here' + ('. It is replaced' + backed if replace else '. Turn on "Replace the installed mod folder" to replace it')})
    remove = []
    if replace and not assets_only:
        for target in targets.values():
            if at(target).is_dir():
                remove += [r for r in (f'{target}/{_rel(f, at(target))}' for f in _tree(at(target))) if r.casefold() not in planned]
    lists = {}
    for root in roots if remove or overwrite else ():
        target = PurePosixPath(targets[root])
        if not replace or not (at(target) / PAKS_DIR).is_dir():
            continue
        if assets_only:
            for own in root.glob(f'{PAKS_DIR}/*/{PAKS["preload_list"]}'):
                there = at(target) / _rel(own, root)
                names = _updated_list(*(_rson_arrays(path).get(PAKS['preload_key'], []) if path.is_file() else [] for path in (there, own)))
                lists[f'{target}/{_rel(own, root)}'] = (PAKS['preload_key'] + ':\n[\n' + ''.join(f'    {n}\n' for n in names) + ']\n').encode('utf-8')
            continue
        kept, lost = old_paks(game, root, at(target))
        for platform, rows in kept.items():
            stays = {str(target / rel).casefold() for _, files in rows for rel in files}
            remove = [r for r in remove if r.casefold() not in stays]
            route = str(target / PAKS_DIR / platform / PAKS['preload_list'])
            own = root / PAKS_DIR / platform / PAKS['preload_list']
            names = [name for name, _ in rows] + (_rson_arrays(own).get(PAKS['preload_key'], []) if own.is_file() else [])
            lists[route] = (PAKS['preload_key'] + ':\n[\n' + ''.join(f'    {n}\n' for n in names) + ']\n').encode('utf-8')
            collisions.append({'kind': 'kept_models', 'blocking': False, 'path': str(target),
                               'message': 'Stays, because the new version does not have its models: ' + ', '.join(name for name, _ in rows)})
        if lost:
            collisions.append({'kind': 'lost_models', 'blocking': False, 'path': str(target),
                               'message': f'{len(lost)} models of the installed version are not in the new one and go: ' + ', '.join(lost)})
    remove = [r for r in remove if r not in lists]
    copy, overwrite = ([(src, rel) for src, rel in rows if rel not in lists] for rows in (copy, overwrite))
    identical = [rel for rel in identical if rel not in lists]
    return {
        'ok': not any(c['blocking'] for c in collisions), 'schema': SCHEMA, 'action': 'install', 'game': str(game),
        'source': str(source), 'layout': layout, 'mods': mods, 'collisions': collisions, 'metadata_skipped': skipped,
        'files': {
            'copy': len(copy), 'overwrite': [r for _, r in overwrite], 'identical': identical, 'remove': remove,
            'bytes': sum(s.stat().st_size for s, _ in copy + overwrite),
        },
        '_writes': copy + overwrite,
        '_lists': lists,
    }


@_changes
def install(game, source, *, folder=None, replace=False, enable=None, dry_run=False, voices=True, without=(), other_mods=None, take_over=(), assets_only=False):
    """Copy a mod or overlay folder into the game as one transaction, then enable its mods.

    enable: True, False, or 'keep': a mod that is installed and turned off stays off, every other one is enabled.
    without: folders or ids of installed mods that the caller replaces next.
    other_mods: what happens to mods RUT did not make that use a name this install replaces: 'update' or 'keep'. Without it such an
    install stops with a replaced_names.Question before it changes anything.
    take_over: folders of installed mods by somebody else, or with another id, that the user agreed to replace. Without it they stay
    and the install is refused.
    A caller that changes several mods does it in a batch(): the merged files are then made once, at its end.
    assets_only: the installed mod keeps its settings, scripts and every pak the new version lacks; only paks and sounds are updated or added.
    """
    import replaced_names

    game, installed = _home(game), scan(game)['mods']
    off = {m['id'].casefold() for m in installed if m['valid'] and m['load_state'] == 'disabled'} if enable == 'keep' else set()
    left = {name.casefold() for name in without}
    without = [m['folder'] for m in installed if left & {m['folder'].casefold(), m['id'].casefold()}]
    shown = folder or Path(source).name
    with rut_job_log.part('compare with the game', shown):
        plan = install_plan(game, source, folder=folder, replace=replace, without=without, take_over=take_over, assets_only=assets_only)
    writes, lists = plan.pop('_writes'), plan.pop('_lists')
    enable = INSTALL['enable'] if enable is None else enable
    turned_on = [m for m in plan['mods'] if enable and m['id'].casefold() not in off]
    plan.update(dry_run=dry_run, enable=bool(enable), transaction=None)
    if not plan['ok']:
        plan['errors'] = [{'message': c['message'] + ': ' + c['path']} for c in plan['collisions'] if c['blocking']]
        return plan
    unread, drawn, later = {}, {}, []  # files the checks went on without; drawn: of which only the images count
    if turned_on:
        added = {mod['folder']: mod['source'] for mod in turned_on}
        with rut_job_log.part('check of image names', shown):
            check_images(game, added, without, drawn)
        with rut_job_log.part('check of effect names', shown):
            check_effect_names(game, added, without, unread)
    sources = {mod['folder']: mod['source'] for mod in plan['mods']}
    with rut_job_log.part('names that other mods use', shown):
        names = replaced_names.find(game, sources, without, assets_only=assets_only, unread=unread, later=later if without else None)
    plan.setdefault('warnings', []).extend(_unread_texts(game, unread, sources.values()) + _unread_texts(game, {
        pak: cause for pak, cause in drawn.items() if pak not in unread}, ()))
    plan.update(replaced_names=names, replaced_later=later, updated_mods=[])
    if dry_run:
        plan['collisions'] += [{'kind': 'replaced_name', 'blocking': False, 'path': f'{MODS_DIR}/{row["mod"]}/{row["file"]}', 'message': text}
                               for row in names for text in replaced_names.lines([row])]
        return plan
    if other_mods is None and any(not row['made_by_rut'] for row in names):
        raise replaced_names.Question(names)
    _game_closed(game)
    project = _project_hash(game)
    with rut_scratch.TemporaryDirectory(prefix='sounds-', dir=rut_paths.WORKSPACE) as sounds, _begin(game, 'install', ', '.join(m['id'] for m in plan['mods'])) as txn:
        with rut_job_log.part('sound banks that come along', shown):
            files, said = sharedaudio.brought(game, source, [mod['source'] for mod in plan['mods']], sounds)
        if files:
            have = {route.casefold() for route in files}
            writes = [row for row in writes if row[1].casefold() not in have] + [(path, route) for route, path in files.items()]
            plan['sound_banks'] = sorted(PurePosixPath(route).stem for route in files if route.endswith('.mbnk'))
        plan.setdefault('warnings', []).extend(said)
        txn.changes([*(Change(rel) for rel in plan['files']['remove']), *(Change(rel, source=src) for src, rel in writes),
                     *(Change(rel, data) for rel, data in lists.items())])
        if other_mods == 'update':
            plan['updated_mods'] = replaced_names.update(game, txn, names)
        path = game / MODS_DIR / STATUS_LIST
        raw = path.read_bytes() if path.is_file() else None
        text = _text(path) if raw is not None else None
        for mod in turned_on:
            text = status_text(text, mod['id'], True)
        if text is not None:
            plan['merged'], needed = _finish(game, txn, raw, text)
            plan.setdefault('warnings', []).extend(needed)
    plan.update(transaction=txn.id, backup=str(txn.folder))
    plan['warnings'] = plan.get('warnings', []) + txn.said
    import package_listings
    package_listings.copied(rut_paths.HOST, [(src, game / rel) for src, rel in writes])
    if voices:
        plan['voices'] = refresh_voices(game, project)
    state = scan(game)
    folders = {m['folder'].casefold() for m in plan['mods']}
    rows = {m['folder'].casefold(): m for m in state['mods']}
    for mod in plan['mods']:
        row = rows.get(mod['folder'].casefold(), {})
        mod.update(load_state=row.get('load_state'), skip_reason=row.get('skip_reason'))
    plan['warnings'] = plan.get('warnings', []) + [text for m in plan['mods'] for text in _needs_text(rows.get(m['folder'].casefold(), {}))]
    if plan['updated_mods']:
        plan['warnings'].append('Names changed in ' + ', '.join(sorted({row['mod'] for row in plan['updated_mods']})) + '. The history can put the old files back.')
    done = {id(row) for row in plan['updated_mods']}
    plan['warnings'] += replaced_names.lines([row for row in names if id(row) not in done])
    plan['conflicts'] = [c for c in state['conflicts'] if folders & {f.casefold() for f in c['mods']}]
    return plan


def _mod_sources(folder):
    """The folders below an unpacked archive that `install` takes: mod folders, and exports with a mods folder."""
    below = sorted((p for p in folder.iterdir() if p.is_dir() and not (HIDDEN_PREFIX and p.name.startswith(HIDDEN_PREFIX))), key=lambda p: p.name.casefold())
    if any(p.name.casefold() == SETTINGS_FILE.casefold() for p in folder.iterdir() if p.is_file()) or any(
            p.name.casefold() == MODS_DIR.casefold() and _walk(p, [])[0] for p in below):
        return [folder]
    return [source for p in below for source in _mod_sources(p)]


def _installed_folder(game, source):
    """The folder of the installed mod with the id of this one, or None. For a mod that is named by its archive only."""
    try:
        mod_id = _settings(source)[0].get(ID_KEY.casefold(), '')
    except (OSError, ValueError, IndexError):
        return None
    return next((m['folder'] for m in scan(game)['mods'] if mod_id and m['id'] and normalized_id(m['id']) == normalized_id(mod_id)), None)


def install_from(game, source, **options):
    """install, from a folder or from a .zip (universal_mod_archives.py).

    The answer for an archive has its first mod in source, or no source without a mod. more: the other mods, plugins: the plugins that are in no mod, each as a
    path through the archive that can be installed next.
    """
    where = archives.split(source)
    if not where:
        return install(game, source, **options)
    archive, inside = where
    with archives.opened(source) as folder:
        top = folder.parents[len(inside.parts) - 1] if inside.parts else folder
        named = lambda path: str(archive / Path(path).relative_to(top))  # noqa: E731
        found = _mod_sources(folder) if folder.is_dir() else []
        plugins = [named(p) for p in archives.plugin_files(folder, found)]
        if not found and not plugins:
            raise ValueError(f'{Path(source).name} has no mod and no plugin in it. A mod has a {SETTINGS_FILE}, a plugin is a .dll file')
        more = [named(p) for p in found[1:]]
        if not found:
            answer = {'ok': False, 'errors': [{'message': f'{Path(source).name} has plugins and no mod'}]}
        elif more and not options.get('dry_run'):
            raise ValueError(f'{Path(source).name} has {len(found)} mods. Install them 1 at a time: ' + ', '.join(map(named, found)))
        else:
            if found[0] == top and any(p.name.casefold() == SETTINGS_FILE.casefold() for p in top.iterdir()):
                options['folder'] = options.get('folder') or _installed_folder(game, top)
            try:
                answer = install(game, found[0], **options)
            except (ValueError, OSError, RuntimeError) as exc:
                if not more and not plugins:
                    raise
                answer = failed(exc)  # the rest of the archive can still be installed
            answer['source'] = named(found[0])
            for mod in answer.get('mods', ()):
                mod['root_files'] = [p.name for p in Path(mod['source']).iterdir() if p.is_file()]
                mod['source'] = named(mod['source'])
        return {**answer, 'archive': str(archive), 'more': more, 'plugins': plugins}


# ---------------------------------------------------------------- CLI

READ_ONLY = ('scan', 'inspect', 'conflicts', 'history', 'locate', 'images', 'missing', 'map')


def add_other_mods(command):
    command.add_argument('--other-mods', choices=('update', 'keep'), help='Mods RUT did not make that use a name this install replaces: change the '
                         'name in them (the old files are kept, restore or rollback puts them back), or leave them. Without it the install lists them and stops')


def failed(exc):
    """The answer of a worker that stopped. An install that waits for the user's word says so in question."""
    return {'ok': False, 'errors': [{'message': str(exc)}], **({'question': exc.value} if hasattr(exc, 'value') and isinstance(exc.value, dict) else {})}


def parser():
    p = argparse.ArgumentParser(prog='universal_worker.py redeploy', description='Installed mod manager (ReDeploy)')
    sub = p.add_subparsers(dest='action', required=True)

    def add(name, help_text, mod=False):
        q = sub.add_parser(name, help=help_text)
        q.add_argument('--game', help='Game folder (default: derived from RUT settings dependencies.gamePaks)')
        if mod:
            q.add_argument('--mod', required=True, help='Mod folder (relative to mods) or mod id')
        return q

    add('locate', 'Print the game folder ReDeploy would use')
    q = add('scan', 'List installed mods, ownership, conflicts and residency')
    q.add_argument('--verify', action='store_true', help='Hash files declared by producer manifests')
    q.add_argument('--files', action='store_true', help='Include the per-file ownership rows')
    q = add('inspect', 'One mod with its files and conflicts', mod=True)
    q.add_argument('--verify', action='store_true')
    add('conflicts', 'Only the conflicts between mods')
    add('images', 'Image names that are in more than 1 atlas of the enabled mods and the game: these hang the game when it closes')
    q = add('missing', 'Assets that the enabled mods name or need and that neither they nor this game have, and those the game loads for some maps only. Changes nothing')
    q.add_argument('--built', action='append', default=[], help='Check the built mods in this folder instead of the installed ones; can be given more than once')
    q = add('map', 'Write a page with every installed mod and plugin: what it does, what it needs and what could go. Changes nothing in the game')
    q.add_argument('--output', required=True, help='Folder for index.html and installed-map.md')
    q.add_argument('--notes', help='JSON with your own descriptions of mods and plugins (default: notes.json in the output folder)')
    add('enable', 'Enable a mod in mods/mods.vdf', mod=True)
    q = add('disable', 'Disable a mod in mods/mods.vdf', mod=True)
    q.add_argument('--force', action='store_true', help='Disable even when conflicts.engine_slot.on_disable is "refuse" and loaded mods read slots only this mod fills')
    add('remove', 'Take a mod out of the game', mod=True)
    q = add('prefer', 'Let a mod win the files it shares with other mods', mod=True)
    q.add_argument('--over', required=True, action='append', help='Folder or id of a mod that has the files too; can be given more than once')
    add('history', 'ReDeploy transactions that can be rolled back')
    q = add('rollback', 'Restore the files changed by a transaction', mod=False)
    q.add_argument('--transaction', required=True)
    q = add('restore', 'Put back the files RUT did not write that a transaction without a backup replaced')
    q.add_argument('--transaction', required=True)
    q = add('delete-backup', 'Delete the backup of a transaction')
    q.add_argument('--transaction', required=True)
    add('compress-backups', 'Compress the backups that are not yet, and delete those that nothing can use any more')
    q = add('install', 'Copy a mod folder or an export (game overlay) folder into the game, journaled, then enable it')
    q.add_argument('--source', required=True, help='Folder holding the mod settings file, or an export folder with a mods folder; or a .zip with them')
    q.add_argument('--folder', help='Target folder name under mods (single mod folder only; default: the source folder name)')
    q.add_argument('--replace', action='store_true', help='Update an installed mod folder and overwrite differing files')
    add_other_mods(q)
    q.add_argument('--assets-only', action='store_true', help='Update only the paks and sounds of an installed mod; its settings, scripts and other paks stay')
    q.add_argument('--take-over', action='append', default=[], metavar='FOLDER',
                   help='Replace the installed mod in this folder although it is another mod or by another author')
    q.add_argument('--no-enable', dest='enable', action='store_false', default=None, help='Copy only; leave the status list untouched')
    q.add_argument('--dry-run', action='store_true', help='Report the plan and collisions without writing')
    q.add_argument('--merge-later', action='store_true', help='More mods follow: the last install without this, or merge --when-older, merges the scripts of all')
    q = add('merge', 'Rebuild the generated mod that combines files several enabled mods override')
    q.add_argument('--dry-run', action='store_true', help='Report what would be merged without writing')
    q.add_argument('--when-older', action='store_true', help='Only when the game has other scripts now than the mods were put onto')
    for name, text in (('pack', 'Make 1 mod of the installed mods that belong together (packs). Their files, names and settings stay'),
                       ('unpack', 'Make separate mods of the packs again')):
        q = add(name, text)
        q.add_argument('--pack', action='append', default=[], metavar='ID', help='Only this pack; can be given more than once (default: all)')
        q.add_argument('--dry-run', action='store_true', help='Show what each pack would hold without writing')
    for action in sub.choices.values():
        action.add_argument('--backup', choices=('on', 'off'), help=BACKUP_HELP)
        action.add_argument('--profile', help='JSON deep-merged over foundation/profiles/redeploy/mod-system.json and settings["redeploy"]')
    return p


def run(opts):
    sys.modules.setdefault('universal_redeploy', sys.modules[__name__])  # run as a program: the other modules share this profile
    configure(opts.profile, use_settings=True)
    game = game_root(opts.game)
    if opts.action == 'locate':
        return {'ok': True, 'game': str(game), 'mods_folder': str(game / MODS_DIR)}
    if opts.action == 'scan':
        return scan(game, verify=opts.verify, files=opts.files)
    if opts.action == 'inspect':
        return inspect(game, opts.mod, verify=opts.verify)
    if opts.action == 'conflicts':
        result = scan(game)
        return {'ok': True, 'schema': SCHEMA, 'game': result['game'], 'conflicts': result['conflicts']}
    if opts.action == 'images':
        return {'schema': SCHEMA, **shared_images(game)}
    if opts.action == 'missing':
        import name_audit
        return {'schema': SCHEMA, **name_audit.missing(game, opts.built), **({} if opts.built else {'lists': broken_lists(game, decoded(packs.status(game) or b''))})}
    if opts.action == 'map':
        import installed_map
        return installed_map.make(game, opts.output, opts.notes)
    if opts.action in ('enable', 'disable'):
        return set_enabled(game, opts.mod, opts.action == 'enable', force=getattr(opts, 'force', False))
    if opts.action == 'remove':
        return remove(game, opts.mod)
    if opts.action == 'prefer':
        return prefer(game, opts.mod, opts.over)
    if opts.action == 'history':
        return history(game)
    if opts.action == 'rollback':
        return rollback(game, opts.transaction)
    if opts.action == 'restore':
        return restore(game, opts.transaction)
    if opts.action == 'delete-backup':
        return {'ok': True, **BACKUPS.delete_backup(_home(game), opts.transaction)}
    if opts.action == 'compress-backups':
        done = BACKUPS.compress_backups(_home(game))
        return {'ok': True, **done, 'warnings': done['problems']}
    if opts.action == 'install':
        put_in = functools.partial(install_from, game, opts.source, folder=opts.folder, replace=opts.replace, enable=opts.enable, dry_run=opts.dry_run,
                                   other_mods=opts.other_mods, take_over=opts.take_over, assets_only=opts.assets_only)
        if opts.dry_run or not (opts.merge_later or due(_home(game))):
            return put_in()
        with batch(game) as here:  # without --merge-later this does also what the installs before it left
            here.later = opts.merge_later
            return put_in()
    if opts.action == 'merge' and opts.when_older and not opts.dry_run:
        return renew(game)
    if opts.action == 'merge':
        return merge(game, dry_run=opts.dry_run)
    if opts.action == 'pack':
        return packs.pack(game, opts.pack, opts.dry_run)
    if opts.action == 'unpack':
        return packs.unpack_packs(game, opts.pack, opts.dry_run)
    raise ValueError('Unknown action ' + opts.action)


def main(args):
    opts = parser().parse_args(args)
    try:
        with asked(opts.backup):
            result = run(opts)
    except (ValueError, OSError, RuntimeError) as exc:
        result = failed(exc)
    print(json.dumps(result, ensure_ascii=True))
    return 0 if result.get('ok') else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))

"""Port the source-game (TF|2) assets a mod needs on the player's own PC, from the player's own install.

A shared mod carries no TF|2 data. It carries a manifest (source-content.json) that names what it needs. RUT finds the
player's TF|2 install, runs the existing porter on exactly those assets and installs the result as a separate local mod
through ReDeploy, so ReDeploy can roll it back. The shared mod and the stock game files are never changed.

  derive  what a mod needs from TF|2, read from its paks
  share   a copy of the mod without the TF|2 content, with the manifest; only content this PC could make again is removed
  check   is TF|2 installed, what is present, what can be ported, what cannot and why
  port    port the missing assets, build the local mod and optionally install it

Games, folders, routes and porter options are data: modules/ReDeploy/profiles/tf2port/source-content.json.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import argparse
from concurrent.futures import FIRST_COMPLETED, wait
import fnmatch
import functools
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import weakref

import game_libraries
import package_listings
import rut_job_log
import rut_paths
import rut_reads
import rut_scratch
import source_folders
from universal_cleanup import cache_session
import universal_redeploy as redeploy
from universal_resources import file_threads
from universal_mod_archives import opened
from universal_mod_files import mod_vdf
from universal_transactions import inside, same_content, sha256

ROOT = Path(__file__).resolve().parents[2]
PROFILE_FILE = (Path(__file__).resolve().parents[2] / 'modules/ReDeploy/profiles/tf2port/source-content.json')
MANIFEST_SCHEMA = 'resource-source-content-v1'
LOCAL_SCHEMA = 'resource-local-content-v1'
RESULT_SCHEMA = 'resource-source-content-result-v1'
COMMAND_CHARS = 30000  # CreateProcess takes 32,767 characters; long queries are split, never cut


def load_profile(path=None):
    data = json.loads(PROFILE_FILE.read_text(encoding='utf-8'))
    if path:
        data = redeploy._merge(data, json.loads(Path(path).read_text(encoding='utf-8-sig')))
    for ident, row in list(data['sources'].items()):
        row['id'] = ident
        data['sources'].update(dict.fromkeys(row.get('aliases', ()), row))
    return data


def say(text):
    print(text, file=sys.stderr, flush=True)


def stage(key, done=0, total=0):
    """1 progress line for a caller that shows it: the step (read, convert, check) and how many source files are through."""
    rut_job_log.step(key, total or None, done)
    with rut_job_log.quiet():
        say(f'tf2port-stage {key} {done} {total}')


def guid_key(value):
    return f'0x{int(str(value), 16):016x}'


def _porter_modules():
    if (path := str(ROOT / 'modules/RePort/porting')) not in sys.path:
        sys.path.insert(0, path)


def _argv_file():
    _porter_modules()
    from research_argv import command

    return command


def name_guid(name):
    _porter_modules()
    from resource_model.identity import asset_guid

    return guid_key(hex(asset_guid(name)))


# ---------------------------------------------------------------- the existing tools


class Tools:
    """ReSearch (list, index, locate, export) and the porter, as the commands RUT already has."""

    def __init__(self, cache=None):
        self.cache = (rut_paths.WORKSPACE / 'cache/source-content')

    @property
    def host(self):
        """The native program of every step, the porter included."""
        return os.environ.get('RESOURCE_RESEARCH_HOST') or rut_paths.HOST

    def _json(self, args):
        with rut_scratch.TemporaryDirectory() as folder:
            command = _argv_file()([self.host, *args], Path(folder) / 'research.json')
            done = subprocess.run(command, capture_output=True, text=True, encoding='utf-8', errors='replace')
        try:
            return json.loads(done.stdout[done.stdout.index('{'):])
        except ValueError:
            raise RuntimeError((done.stderr or done.stdout).strip()[-500:] or f'ReSearch stopped with code {done.returncode}') from None

    def list(self, packages, *filters):
        loose = [p for p in packages if Path(p).is_dir()]
        if loose:
            packed = [p for p in packages if p not in loose]
            return [row for folder in loose for row in loose_files(folder, *filters)] + (self.list(packed, *filters) if packed else [])
        return package_listings.together(lambda some: package_listings.assets(self._json(['list', *some, *filters])), packages)

    def listed(self, packages, failed=None):
        """list() for packages of a game: type, GUID, name, package and dependencies, kept until the package changes.
        failed: a dict for the packages that cannot be read, see package_listings.listed()."""
        return package_listings.listed(self.host, packages, self.list, self.cache, failed)

    def index(self, name, folders):
        """Index folders (unchanged packages are reused). Returns the cache file and the packages that could not be read."""
        self.cache.mkdir(parents=True, exist_ok=True)
        key = hashlib.sha256('\n'.join(sorted(str(f).casefold() for f in folders)).encode()).hexdigest()[:16]
        cache = self.cache / f'{name}-{key}.cache'
        data = self._json(['index', *folders, '--cache', cache])
        if not data.get('packages'):
            raise RuntimeError(data.get('error') or 'No package could be indexed')
        return cache, data.get('errors', [])

    def locate(self, cache, *, guids=(), names=()):
        """{guid or name: [candidate]} for exact GUIDs and exact names."""
        out, batch, size = {}, [], 0

        def flush():
            for row in self._json(['locate', '--cache', cache, *batch])['queries'] if batch else ():
                out[row['query']] = row['candidates']

        for flag, value in [('--guid', g) for g in guids] + [('--name-exact', n) for n in names]:
            cost = len(flag) + len(value) + 4
            if size + cost > COMMAND_CHARS:
                flush()
                batch, size = [], 0
            batch += [flag, value]
            size += cost
        flush()
        found = {g: out.get(g[2:], []) for g in guids}
        found.update({n: out.get(n, out.get(n.casefold(), [])) for n in names})
        return found

    def extract(self, package, name, folder):
        """One archive file, decoded, below folder."""
        return self.extract_all(package, [name], folder)[0]

    def extract_all(self, package, names, folder):
        """Files of 1 archive, decoded, below folder. 1 run reads them all, on every core."""
        if Path(package).is_dir():  # Files of a folder are read where they are.
            paths = [Path(package) / n for n in names]
            if lacking := [n for n, path in zip(names, paths) if not path.is_file() or not source_folders.within(path, package)]:
                raise RuntimeError(f'{", ".join(lacking)} is not in {package}')
            return paths
        self._json(['export', package, *(a for n in names for a in ('--name-exact', n)), '--model-format', 'native', '--no-auto-dependencies', '--out', folder])
        paths = [Path(folder) / n for n in names]
        if lacking := [n for n, path in zip(names, paths) if not path.is_file()]:
            raise RuntimeError(f'{", ".join(lacking)} could not be read from {Path(package).name}')
        return paths

    def export(self, package, guid, folder):
        """One asset of a package, as ReSearch exports it, below folder."""
        export_data(self, package, ['--guid', guid], folder)

    def porter(self, args):
        """Run one porting command. Returns its JSON result; the porter's own messages go to stderr.

        What a port converts is kept until its source, options or code change, and the next one that needs it takes it from there."""
        if args[0] == 'port':
            args = [*args, '--work-cache', self.cache]
        command = [sys.executable, str(rut_paths.ROOT / 'app/scripts/universal_worker.py'), '--host', str(self.host), 'porting', *map(str, args), '--json']
        # What the porter makes here is work in progress: the finished mod is delivered from it and the rest is deleted.
        env = {**os.environ, 'RESOURCE_PROJECT_RECORD': 'off'}
        with rut_scratch.TemporaryDirectory() as folder, tempfile.TemporaryFile() as out:
            command = _argv_file()(command, Path(folder) / 'porter.json', option='--worker-argv', program=2)
            with subprocess.Popen(command, env=env, stdout=out, stderr=subprocess.PIPE, text=True, encoding='utf-8', errors='replace') as done:
                last = ''
                for line in done.stderr:
                    with rut_job_log.quiet():  # The command writes the same log itself.
                        sys.stderr.write(line)
                    last = line.strip() or last
            out.seek(0)
            text = out.read().decode('utf-8', 'replace')
        try:
            data = json.loads(text[text.index('{'):])
        except ValueError:
            data = {'status': 'failed', 'fault': True, 'error': last or f'The porter stopped with code {done.returncode}'}
        return data


def export_data(tools, package, options, folder):
    """Export tables, settings or other small assets of a package, chosen by options, into a new folder. ReSearch unpacks the
    whole package for them, so they are kept until a package beside it or ReSearch changes. Returns the result of ReSearch.
    package: can also be a list of packages of 1 folder, for assets that need each other."""
    folder = Path(folder)
    package, *more = package if isinstance(package, (list, tuple)) else [package]
    options = [*map(str, more), *options]

    def produce():
        result = tools._json(['export', package, *options, '--no-auto-dependencies', '--out', folder])
        if result.get('passed') is False:
            raise Unfinished(result)
        return result

    cache = getattr(tools, 'cache', None)
    try:
        if cache is None or folder.exists():
            return produce()
        _porter_modules()
        from porting_core import shader_module

        store = shader_module('batch_work_cache')
        import port_jobs  # it needs the folder of the store

        with store.cache_scope(cache) as held:
            key = held and port_jobs.data_key(tools.host, package, options)
            found, _ = port_jobs.project(held, key, folder, produce)
            if key:
                store.used_for(held, ['export', str(package), *map(str, options)], Path(package).parent, key)
            return found
    except Unfinished as found:
        return found.args[0]


NATIVE_SOURCES = {'.cpp', '.hpp', '.inl', '.h', '.c'}  # they are in the native program, which says itself when it changes
PORT_CODE = ('app/scripts', 'foundation/scripts', 'modules/RePort', 'modules/RePackage', 'modules/ReMDL')


@functools.lru_cache(maxsize=None)
@rut_reads.unseen
def port_code(folders=PORT_CODE):
    """What every file of RUT in these folders holds, for a finished step of which it is not known what it used."""
    files = [p for name in folders for p in source_folders.files_below(rut_paths.ROOT / name) if p.suffix not in {'.pyc', *NATIVE_SOURCES}]
    files = sorted((p.relative_to(rut_paths.ROOT).as_posix(), p) for p in files)
    return [[name, hashlib.sha256(path.read_bytes()).hexdigest()] for name, path in files]


def code_versions():
    """{name: function() that gives its value} of what steps use of RUT more closely than by whole files, see rut_reads.changed()."""
    _porter_modules()
    import port_jobs

    return {'converter': functools.cache(lambda: port_jobs.converter_version(rut_paths.WORKSPACE / 'cache/source-content'))}


class _Used:
    """Which files of RUT the last run of a step used. code: what stands for them in the key of its kept result."""

    def __init__(self, folder, inputs, folders):
        self.inputs = hashlib.sha256(json.dumps(inputs).encode()).hexdigest()
        self.file = folder / (hashlib.sha256(json.dumps(inputs['place'][1:] and inputs['place'] or inputs).encode()).hexdigest()[:40] + '.json')
        try:
            held = json.loads(self.file.read_bytes())
        except (OSError, ValueError):
            held = {}
        self.record = held.get('record') if held.get('inputs') == self.inputs else None
        self.why = rut_reads.changed(self.record, code_versions()) if self.record else ''
        if self.record and not self.why:
            self.code = held['code']
        else:
            self.code = hashlib.sha256(json.dumps([folders() if callable(folders) else port_code(folders), rut_reads.now(self.record)]).encode()).hexdigest()

    def made(self, write):
        """The step ran: note what it used, when that is known and nothing of it changed meanwhile."""
        self.record = rut_reads.used()
        if self.record:
            write(self.file, json.dumps({'inputs': self.inputs, 'code': self.code, 'record': self.record}).encode())


def file_states(files):
    """[path, size, date] of files. A file that changed has another state."""
    return [[os.path.normcase(str(p)), info.st_size, info.st_mtime_ns] for p in sorted(set(map(Path, files))) for info in (p.stat(),)]


def game_files(game):
    """The packages of the target game with what they stream: what a conversion can read there."""
    return [p for p in (Path(game) / 'paks/Win64').iterdir() if p.is_file()] if game else []


def kept_folder(tools, folder, asked, files, make, code=PORT_CODE, label='', place=()):
    """What make() says in JSON, with the new folder that it fills. Both are taken from the last time as long as what it reads
    is the same: what was asked, the files that it can read, RUT's program and the files of RUT that the step used the last time.
    As long as those are not known, all in the folders `code` count, or what code() gives. The log names a step that runs.

    place: (game folder, names of the mod and the step). Of each place only the result of the newest run stays kept."""
    _porter_modules()
    from porting_core import shader_module

    store = shader_module('batch_work_cache')
    import port_jobs  # it needs the folder of the store

    folder, label = Path(folder), label or Path(folder).name
    asked = json.loads(json.dumps(asked, default=str))
    with rut_job_log.timed('step', f'finished {label}'), store.cache_scope(getattr(tools, 'cache', None)) as held:
        inputs = {'program': file_states([Path(tools.host)]), 'asked': asked, 'files': file_states(files), 'place': [label, *map(str, place)]}
        used = held and _Used(held / 'used-of-rut', inputs, code)
        inputs['code'] = used and used.code
        key = held and port_jobs.asked(store._identity('jobs', inputs)[1], ' '.join((label, *map(str, place))), inputs)
        found, hit = port_jobs.project(held, key, folder, make)
        if key and place:
            store.used_for(held, [label, *map(str, place[1:])], place[0], key)
        if used:
            if hit:
                rut_reads.also(used.record)  # a mod that is kept whole depends on it too
            else:
                used.made(store._atomic)
    if used and used.why:
        rut_job_log.info(f'{label}: {used.why}')
    rut_job_log.info(f'{label}: {"nothing that it reads changed, so it is the one of the last time" if hit else "made"}')
    return found


def made_once(tools, folder, asked, files, make, place=()):
    """The finished pak of make(), and what it says about it in JSON, from the new folder that keeps both, see kept_folder().
    make() returns (pak, about) or raises. place: as in kept_folder()."""
    folder = Path(folder)

    def produce():
        pak, about = make()
        folder.mkdir(parents=True)
        for path in (pak, *(s for row in redeploy.rpak_info(pak).get('streams', ()) if (s := stream_beside(pak, row['ref'])))):
            shutil.move(path, folder / path.name)
        return {'pak': str(folder / pak.name), 'about': about}

    made = kept_folder(tools, folder, asked, files, produce, label='pak', place=place)
    return Path(made['pak']), made['about']


class Change:
    """A step between the conversion and the packing of a port that says what it reads, so that the finished pak can be kept.

    step(manifests) returns (the manifests to pack, what it found as JSON), reads() what it depends on besides the manifests
    as JSON: it may wait for that. take(found) gets what was found, also when the pak is the one of the last time."""

    def __init__(self, step, reads, take=lambda found: None):
        self.step, self.reads, self.take, self.found = step, reads, take, None

    def __call__(self, manifests):
        manifests, self.found = self.step(manifests)
        self.take(self.found)
        return manifests


def in_turn(*steps):
    """1 change step that runs these in their order, or None without any. Its pak can be kept when each of them is a Change."""
    steps = [step for step in steps if step]
    if len(steps) < 2:
        return steps[0] if steps else None
    if not all(isinstance(step, Change) for step in steps):
        return lambda manifests: functools.reduce(lambda made, step: step(made), steps, manifests)

    def run(manifests):
        found = []
        for one in steps:
            manifests, out = one.step(manifests)
            found.append(out)
        return manifests, found

    return Change(run, lambda: [one.reads() for one in steps], lambda found: [one.take(out) for one, out in zip(steps, found)])


class Unfinished(Exception):
    """An export with errors. Who asked for it decides what they mean, and it is not kept."""


def loose_files(folder, *filters):
    """The files below a folder, as ReSearch lists those of an archive. Takes its --match and --type filters."""
    wanted = list(zip(filters[::2], filters[1::2]))
    if unknown := {flag for flag, _ in wanted} - {'--match', '--type'}:
        raise ValueError(f'A folder cannot be listed with {", ".join(sorted(unknown))}')
    folder, rows = Path(folder), []
    for path in sorted(source_folders.files_below(folder)):
        name, kind = path.relative_to(folder).as_posix(), path.suffix[1:].casefold()
        plain = name.casefold()
        # A pattern with * or ? describes the whole name, any other text a part of it.
        if all(kind == value.casefold() if flag == '--type'
               else fnmatch.fnmatchcase(plain, value.casefold()) if any(c in value for c in '*?') else value.replace('\\', '/').casefold() in plain
               for flag, value in wanted):
            rows.append({'name': name, 'type': kind, 'package': str(folder)})
    return rows


# ---------------------------------------------------------------- the source install


def _steam_install(source_id):
    sys.path.insert(0, str(rut_paths.ROOT / 'modules/ReAudition/audio_authoring'))
    try:
        import audio_profiles
        import reaudition_tf2

        row = audio_profiles.profile(source_id)
        known = source_id in (row['id'], *row.get('aliases', ()))
        return reaudition_tf2.steam_install(row['steam_app']) if known and row.get('steam_app') else None
    finally:
        sys.path.pop(0)


def source_games(profile):
    """{source id: its executable, label and discovery}, with the games that are no source: a folder can be one of those."""
    games = json.loads((ROOT / profile['game_profiles']).read_text(encoding='utf-8-sig'))
    return {**games['games'], **{row['id']: row['game'] for row in profile['sources'].values() if row.get('game')}}, games['discovery']


def installed_source(profile, source_id):
    """The folder that the store or the installer of the game names, or None."""
    source, (games, stores) = profile['sources'][source_id], source_games(profile)
    game = games[source['id']]
    discovery = game.get('discovery', {})

    def candidates():
        if steam := _steam_install(source['id']):
            yield steam
        yield from map(Path, game_libraries.registry_values(discovery, stores['registryHives']))
        for store in game_libraries.roots(stores['storeRoots'], stores['registryHives']):
            for name in discovery.get('folderNames', ()):
                yield store / name

    return next((Path(os.path.abspath(c)) for c in candidates()
                 if (c / game['executable']).is_file() and any((c / n).is_dir() for n in source['content'])), None)


def find_source(profile, source_id, chosen=None):
    """The folder of the source game, or None. With others it is a source_folders.GameFolder.

    chosen, 1 folder or several, is used as it is. Without it these are the folders of the settings and then the install.
    """
    source, (games, _) = profile['sources'][source_id], source_games(profile)
    source_id = source.get('id', source_id)
    found = []
    for folder in [chosen] if isinstance(chosen, (str, Path)) else chosen or source_folders.saved(source_id):
        folder = Path(os.path.abspath(folder))
        if problem := source_folders.refusal(source_id, profile['sources'], games, folder):
            if chosen:
                raise ValueError(problem)
            say(f'A folder that was chosen for {source["label"]} is left out. {problem}')
        else:
            found.append(folder)
    if not chosen and (install := installed_source(profile, source_id)) and install not in found:
        found.append(install)
    return source_folders.GameFolder(*found) if len(found) > 1 else found[0] if found else None


def source_parts(root):
    """What each folder of a source game holds: root is what find_source gave, or 1 folder of someone."""
    profile = load_profile()
    return [source_folders.Part(profile['sources'][profile['default_source']], None, folder) for folder in source_folders.folders(root)]


def packed_model_version(tools, part):
    """The version of a model in the packed files of a folder, or None when they have no model of their own version."""
    for archive in part.archives:
        name = next((row['name'] for row in tools.list([archive], '--type', 'mdl')), None)
        if name:
            with rut_scratch.TemporaryDirectory() as work:
                return source_folders.header_version(tools.extract(archive, name, work))
    return None


def source_report(tools, profile, folder=None):
    """What the settings show: every source game with its folders, and whether folder can be chosen for it."""
    games, rows = source_games(profile)[0], []
    version = None
    if folder:
        folder = Path(os.path.abspath(folder))
    for key, data in profile['sources'].items():
        source_id, places = data.get('id', key), []
        if any(row['id'] == source_id for row in rows):
            continue  # another way to read the same game
        chosen, install = [Path(os.path.abspath(f)) for f in source_folders.saved(source_id)], installed_source(profile, key)
        for place in dict.fromkeys([*chosen, *([install] if install else ())]):
            part = source_folders.Part(data, games[source_id].get('executable'), place)
            places.append({'folder': str(place), 'chosen': place in chosen, 'kinds': part.kinds(),
                           'problem': source_folders.refusal(key, profile['sources'], games, place, part=part)})
        row = {'id': source_id, 'label': data['label'], 'folders': places, 'expected': source_folders.expected(data)}
        if folder:
            part = source_folders.Part(data, games[source_id].get('executable'), folder)
            if version is None and part.archives and not part.installed and part.model_version() is None:
                version = packed_model_version(tools, part)
            row['candidate'] = {'folder': str(folder), 'kinds': part.kinds(), 'problem': source_folders.refusal(key, profile['sources'], games, folder, version, part)}
        rows.append(row)
    return {'ok': True, 'schema': RESULT_SCHEMA, 'sources': rows}


class Source:
    """Lookups in the folders of one source game. The full index is made only when a recorded location does not answer.

    root is the folder that counts most, and folders are all of them. loose: the game is 1 folder of unpacked files and nothing else.
    """

    def __init__(self, tools, profile, source_id, root):
        self.tools, self.root, self.id, self.data = tools, Path(root), source_id, profile['sources'][source_id]
        self.folders = source_folders.folders(root)
        self.loose = len(self.parts) == 1 and len(self.parts[0].bases) == 1 and not self.parts[0].packages
        if self.loose:
            self.root, = self.parts[0].bases
        self._cache = self._models = None
        self._surfaces, self._making_surfaces = {}, threading.Lock()
        self._holders, self._contents, self._loose, self._newest = {}, {}, None, {}
        self._reading, self._reading_loose = threading.Lock(), threading.Lock()
        self._skins, self._reading_skins = None, threading.Lock()
        self._companions, self._reading_companions = None, threading.Lock()
        self._cockpits, self._reading_cockpits = None, threading.Lock()
        self._files, self._store = {}, None  # (archive, name): (file, SHA-256), and the folder that holds the files
        self._once, self._lock, self._pool = threading.Lock(), threading.Lock(), file_threads()
        self.unreadable = []

    @functools.cached_property
    def parts(self):
        """What each folder holds, the one that counts most first."""
        return [source_folders.Part(self.data, None, folder) for folder in self.folders]

    @functools.cached_property
    def paths(self):
        """What the lookups take: a folder where there is one, with others when the game has several."""
        return source_folders.GameFolder(*self.folders) if len(self.folders) > 1 else self.root

    def file(self, name):
        """A file of the installed game by its place there: a package, or a program that is read as data."""
        for part in self.parts:
            plain = PurePosixPath(name).name
            for path in (part.folder / name, part.folder / plain, *(p for p in part.packages if p.name.casefold() == plain.casefold())):
                if path.is_file() and source_folders.within(path, part.folder):
                    return path
        raise ValueError(f'{PurePosixPath(name).name} of {self.data["label"]} is needed. It comes with the installed game: choose the folder of that too')

    def package(self, stem, suffix='.rpak'):
        """The latest revision of an RPAK or of a file beside it, for example ui -> ui(11).rpak, from the first folder that has one."""
        for part in self.parts:
            beside = part.paks if suffix == '.rpak' else [p for folder in dict.fromkeys(p.parent for p in part.paks) for p in folder.glob('*' + suffix)]
            if found := [p for p in beside if self.revision(p)[0] == stem.casefold()]:
                return max(found, key=lambda p: (self.revision(p)[1], str(p).casefold()))
        raise ValueError(f'{stem}{suffix} is not in {" or ".join(map(str, self.folders))}. {self.data["label"]} keeps it in {" or ".join(self.data["content"])}')

    def _index(self):
        with self._once:  # units ask at the same time, and the index is made once
            if self._cache is None:
                say(f'Reading the {self.data["label"]} packages. The first time takes a minute or more.')
                folders = [folder for part in self.parts for folder in part.indexed]
                self._cache, self.unreadable = self.tools.index('source', folders)
            return self._cache

    def archives(self):
        """What holds the loose files of the game, that which counts most first: folder by folder, its unpacked files, its archives
        for the whole game, those of 1 map. A folder with unpacked files is 1 archive."""
        shared = self.data.get('shared_archives', ())
        return [a for part in self.parts for a in (
            *part.bases, *sorted(part.archives, key=lambda a: (not any(re.search(p, a.name) for p in shared), a.name.casefold())))]

    def packed_files(self):
        """Every package and archive of the game with what lies beside them. Nothing for a game with unpacked files: they are too many to look at."""
        if any(part.bases for part in self.parts):
            return []
        folders = {p.parent for part in self.parts for p in (*part.packages, *part.archives)}
        return [p for folder in folders for p in folder.iterdir() if p.is_file()]

    @functools.cached_property
    def _places(self):
        """{archive: (what counts first of it: its folder, unpacked or packed, place in archives())}"""
        group = {_same_file(a): (at, a not in part.bases) for at, part in enumerate(self.parts) for a in (*part.bases, *part.archives)}
        return {_same_file(a): (group[_same_file(a)], at) for at, a in enumerate(self.archives())}

    def rel(self, package):
        """The name of a package or an unpacked folder, without the place of the game on this PC. resolve() is the way back."""
        for at, folder in enumerate(self.folders if not self.loose else (self.root,)):
            if Path(package).is_relative_to(folder):
                return f'{at}:' * bool(at) + Path(package).relative_to(folder).as_posix()
        raise ValueError(f'{package} is in no folder of {self.data["label"]}')

    def resolve(self, name):
        """The path that rel() gave this name."""
        at, _, rest = name.rpartition(':')
        folders = self.folders if not self.loose else (self.root,)
        return folders[int(at)] / rest if at.isdigit() and int(at) < len(folders) else folders[0] / rest

    def holders(self, guids):
        """{guid: [package]} from the index."""
        if not any(part.packages for part in self.parts):
            return {g: [] for g in guids}
        if lacking := sorted(set(guids) - self._holders.keys()):
            found = self.tools.locate(self._index(), guids=lacking)
            self._holders.update({g: self._first({str(c['package']) for c in rows}) for g, rows in found.items()})
        return {g: self._holders[g] for g in guids}

    def _first(self, packages):
        """Those of these packages that lie in the first folder with any: a copy in a later folder is the same asset again."""
        for part in self.parts:
            if found := sorted(p for p in packages if len(self.parts) == 1 or Path(p).is_relative_to(part.folder)):
                return found
        return []

    def superseded(self, package):
        """Whether a later revision of the package lies beside it. The game loads only the last one."""
        folder = Path(package).parent
        with self._reading:
            if folder not in self._newest:
                newest = self._newest[folder] = {}
                for path in folder.glob('*' + Path(package).suffix):
                    name, number = self.revision(path)
                    newest[name] = max(number, newest.get(name, 0))
        name, number = self.revision(package)
        return number < self._newest[folder].get(name, 0)

    def revision(self, package):
        """(name without the revision, revision) of a package file. The first one has no number."""
        stem = Path(package).stem
        found = re.search(self.data['patch_suffix'], stem)
        return (stem[: found.start()].casefold(), int(found[1])) if found else (stem.casefold(), 0)

    def loaded(self, guids):
        """holders, without the superseded packages where the game has a later one with the asset."""
        return {g: [p for p in found if not self.superseded(p)] or found for g, found in self.holders(guids).items()}

    def packages_with(self, names):
        """{material name: [package]} by GUID, which is the hash of the name."""
        keys = {n: name_guid(n) for n in names}
        found = self.holders(set(keys.values()))
        return {n: found[k] for n, k in keys.items()}

    def loose_file(self, kind, archive, name):
        """(archive, name in it) of a loose material or texture, first from the given archive, else None."""
        kinds = [[part.replace('\\', '/').casefold() for part in self.data[k]] for k in ('loose_material', 'loose_texture')]
        with self._reading_loose:  # models ask at the same time, and a list that is still being made would lack materials
            if self._loose is None:
                archives, loose = self.archives(), {}
                for first in dict.fromkeys(first for first, _ in kinds):
                    for row in self.tools.list(archives, '--match', first) if archives else ():
                        found = row['name'].replace('\\', '/').casefold()
                        if any(found.startswith(a) and found.endswith(b) for a, b in kinds):
                            loose.setdefault(found, []).append((row['package'], row['name']))
                self._loose = loose
        first, last = (part.replace('\\', '/').casefold() for part in self.data[kind])
        holders = self._loose.get(first + name.replace('\\', '/').casefold().removeprefix(first).removesuffix(last) + last, ())
        return min(holders, default=None, key=lambda h: (self._places[_same_file(h[0])][0], _same_file(h[0]) != _same_file(archive), h))

    def loose_rows(self, archive, name):
        """[(archive, name)] of what a loose material needs: its own file, its textures and the materials it names, each of which
        can be in another archive. None if it is no loose file."""
        if not (first := self.loose_file('loose_material', archive, name)):
            return None
        _porter_modules()
        from port_materials import material_texture_references
        rows, ending = [first], self.data['loose_material'][1]
        for holder in rows:
            if not holder[1].casefold().endswith(ending):
                continue
            (path, _), = self.files([holder])
            text = Path(path).read_text(encoding='utf-8-sig', errors='replace')
            try:
                names = material_texture_references(text)
            except ValueError:
                names = ()  # the porter reads this material too and says what is wrong with it
            named = [self.loose_file('loose_texture', archive, t) for t in names]
            named += [self.loose_file('loose_material', archive, m) for m in re.findall(rf'(?i)"([^"\n]+{re.escape(ending)})"', text)]
            rows += [row for row in dict.fromkeys(named) if row and row not in rows]
        return rows

    def contents(self, packages):
        """{package: {guid: dependencies}}, read from the packages themselves, all in 1 run: revisions share their base."""
        def read(paths):
            tables = {os.path.normcase(p): {} for p in paths}
            for row in self.tools.listed(paths):
                if row.get('guid'):
                    tables[os.path.normcase(row['package'])][guid_key(row['guid'])] = {guid_key(d) for d in row.get('dependencies', ())}
            return tables

        keys = {p: os.path.normcase(p) for p in packages}  # callers write the same path in different ways
        with self._lock:  # units ask at the same time, and each package is read once
            if lacking := {k: p for p, k in keys.items() if k not in self._contents}:
                self._contents.update(dict.fromkeys(lacking, self._pool.submit(read, list(lacking.values()))))
            asked = {p: self._contents[k] for p, k in keys.items()}
        return {p: tables.result()[keys[p]] for p, tables in asked.items()}

    def models(self):
        """{file stem as the porter spells it: [(archive, name)]}"""
        with self._once:
            if self._models is None:
                archives, models = self.archives(), {}
                for row in self.tools.list(archives, '--type', self.data['model_type']) if archives else ():
                    stem = porter_stem(PurePosixPath(row['name'].replace('\\', '/')).stem)
                    models.setdefault(stem, []).append((row['package'], row['name']))
                self._models = models
            return self._models

    def files(self, rows):
        """[(file, SHA-256)] of (archive, name) rows. Each file is read from its archive 1 time and kept until this source is gone."""
        def read(group):
            archive, names = group
            paths = self.tools.extract_all(archive, names, rut_scratch.make(parent=self._store.name))
            return {(archive, n): (path, sha256(path)) for n, path in zip(names, paths)}

        with self._reading:
            lacking = {}
            for archive, name in dict.fromkeys(rows):
                if (archive, name) not in self._files:
                    lacking.setdefault(archive, []).append(name)
            if lacking:
                if self._store is None:
                    self._store = rut_scratch.TemporaryDirectory()
                    weakref.finalize(self, self._store.dropped)  # also at the end of the process
                for found in side_by_side(read, lacking.items(), 'export'):
                    self._files.update(found)
        return [self._files[tuple(row)] for row in rows]

    def find_model(self, stem, digest, hint=None):
        """(archive, name, SHA-256) of the model whose content starts with digest, else None."""
        return self.find_models([(stem, digest, hint)])[0]

    def find_models(self, wanted):
        """find_model for many (stem, digest, hint) rows. Each round reads the next candidate of every row still open together."""
        listed, out, open_rows = self.models(), [None] * len(wanted), {}
        for at, (stem, _, hint) in enumerate(wanted):
            rows = list(dict.fromkeys(listed.get(stem, ())))
            if hint:
                rows.sort(key=lambda r: (self.rel(r[0]) != hint[0], r[1] != hint[1]))
            if rows:
                open_rows[at] = rows
        while open_rows:
            asked = {at: rows.pop(0) for at, rows in open_rows.items()}
            for (at, row), (_, found) in zip(asked.items(), self.files(list(asked.values()))):
                if found.startswith(wanted[at][1]):
                    out[at] = (*row, found)
            open_rows = {at: rows for at, rows in open_rows.items() if rows and not out[at]}
        return out

    def named_model(self, name):
        """(archive, name, SHA-256) of a model known by its path. The archives of the whole game come before those of 1 map."""
        return self.named_models([name])[0]

    def named_models(self, names):
        """named_model for many names, read together."""
        listed, found = self.models(), []
        for name in names:
            name = name.replace('\\', '/').casefold()
            rows = [r for r in listed.get(porter_stem(PurePosixPath(name).stem), ()) if r[1].replace('\\', '/').casefold() == name]
            found.append(min(rows, default=None, key=lambda r: self._places[_same_file(r[0])]))
        known = iter(self.files([row for row in found if row]))
        return [row and (*row, next(known)[1]) for row in found]

    def companions(self, row):
        """[(archive, name)] of the files that a packed model keeps beside it, from its own archive where that has them."""
        (path, _), = self.files([row])
        _porter_modules()
        from resource_model.companions import EMBEDDED, SUFFIXES
        if (source_folders.header_version(path) or EMBEDDED) >= EMBEDDED:
            return []
        with self._reading_companions:
            if self._companions is None:
                found = {}
                for kind in dict.fromkeys(s.rpartition('.')[2] for s in SUFFIXES):
                    for other in self.tools.list(self.archives(), '--type', kind):
                        found.setdefault(other['name'].replace('\\', '/').casefold(), []).append((other['package'], other['name']))
                self._companions = found
        stem, own = str(PurePosixPath(row[1].replace('\\', '/')).with_suffix('')).casefold(), _same_file(row[0])
        return [min(rows, key=lambda r: (_same_file(r[0]) != own, self._places[_same_file(r[0])])) for s in SUFFIXES if (rows := self._companions.get(stem + s))]

    def runtime_skins(self):
        """{model file name: entry} of the skins that the game adds to its models. Empty for a game without such a list."""
        _porter_modules()
        import runtime_skins

        return runtime_skins.registry(self._skin_list())

    def _skin_list(self):
        _porter_modules()
        import runtime_skins

        with self._reading_skins:
            if self._skins is None:
                guid = name_guid(runtime_skins.LIST)
                skins = {'data': []}
                if packages := self.holders([guid])[guid]:
                    with rut_scratch.TemporaryDirectory() as folder:
                        self.tools.export(runtime_skins.newest(packages), guid, folder)
                        skins = runtime_skins.exported(folder)
                self._skins = skins  # only a whole list: after an error the next question reads it again
            return self._skins

    def cockpits(self):
        """Models, in lower case, that the player settings of the game name as a cockpit. Empty for a game without such settings."""
        with self._reading_cockpits:
            if self._cockpits is None:
                cockpits = set()
                if rule := self.data.get('cockpits'):
                    folder, key = rule
                    archives, first = self.archives(), {}
                    rank = {_same_file(a): at for at, a in enumerate(archives)}
                    rows = self.tools.list(archives, '--match', folder) if archives else ()
                    for row in sorted(rows, key=lambda r: rank[_same_file(r['package'])]):
                        first.setdefault(row['name'].replace('\\', '/').casefold(), (row['package'], row['name']))
                    paths = [path for path, _ in self.files(first.values())]
                    line = re.compile(rf'^\s*"?{re.escape(key)}"?\s+"([^"\r\n]+)"', re.I | re.M)
                    for path in paths:
                        cockpits.update(re.sub(r'[\\/]+', '/', m).casefold() for m in line.findall(Path(path).read_text(encoding='utf-8', errors='replace')))
                self._cockpits = cockpits
            return self._cockpits

    def model_files(self, names):
        """The files of these models and of the models that hold their animations."""
        _porter_modules()
        from port_models import included_routes

        seen, waiting, out = set(), list(names), []
        while waiting := list(dict.fromkeys(n for n in waiting if n.casefold() not in seen)):
            seen |= {n.casefold() for n in waiting}
            files = [path for path, _ in self.files([row[:2] for row in self.named_models(waiting) if row])]
            out += files
            waiting = [n for path in files for n in included_routes(Path(path).read_bytes())]
        return out

    def surfaces(self, folder):
        """The surface names and numbers of the source game, or None. Collision triangles name surfaces by number.

        The file is made once for each folder: a port deletes its work folder, and other ports of this Source go on."""
        with self._making_surfaces:
            return self._made_surfaces(folder)

    def _made_surfaces(self, folder):
        key = str(folder)
        if key not in self._surfaces and (name := self.data.get('surfaces')):
            def extract(names):
                loose = {n: base / n for part in reversed(self.parts) for base in part.bases for n in names if (base / n).is_file()}
                packed = [n for n in names if n not in loose] if any(part.packages for part in self.parts) else []
                found = self.tools.locate(self._index(), names=packed) if packed else {}
                made = {n: shutil.copyfile(path, _made(Path(folder) / n)) for n, path in loose.items()}
                made |= {n: self.tools.extract(rows[0]['package'], n, folder) for n, rows in found.items() if rows}
                return [made[n] for n in names if n in made]
            if listed := extract([name]):
                extract([n.replace('\\', '/').casefold() for n in re.findall(self.data['surface_file'], listed[0].read_text(encoding='utf-8-sig'))])
                _porter_modules()
                from resource_model.surface_cache import create_surface_cache, resolve_titanfall2_surface_cache
                made = str(Path(folder) / 'surface-ids.json')
                Path(made).unlink(missing_ok=True)  # an earlier port in this work folder
                create_surface_cache(listed[0], made, engine_profile='titanfall2')
                resolve_titanfall2_surface_cache(made)
                self._surfaces[key] = made
        return self._surfaces.get(key)


def _made(path):
    path.parent.mkdir(parents=True, exist_ok=True)
    return path


def porter_stem(stem):
    return re.sub('[^a-z0-9_]', '_', stem.casefold()).strip('_')


# ---------------------------------------------------------------- what a mod needs


def material_sources(name, rule):
    """Source names a ported material can come from, longest first."""
    folder, _, leaf = name[: -len(rule['extension'])].rpartition('/')
    parts = leaf.split(rule['separator'])
    return [f'{folder}/{rule["separator"].join(parts[:n])}{rule["extension"]}' for n in range(len(parts), 0, -1)]


def mod_paks(folder):
    """{pak file: {guid: asset}} of a mod folder."""
    return sorted(p for p in (Path(folder) / redeploy.PAKS_DIR).rglob('*' + redeploy.PAKS['suffix']) if p.is_file())


def pak_lists(folder):
    """{pak file name in lower case: {platform: {'preload': bool, 'levels': {level: context}}}}"""
    listed, _, _ = redeploy._paks(Path(folder), Path(folder), ())
    out = {}
    for platform, data in listed.items():
        for name in data['preload']:
            out.setdefault(name.casefold(), {}).setdefault(platform, {'preload': False, 'levels': {}})['preload'] = True
        for level, rows in data['levels'].items():
            for row in rows:
                if row['context'] != 'never':
                    out.setdefault(row['pak'].casefold(), {}).setdefault(platform, {'preload': False, 'levels': {}})['levels'][level] = row['context']
    return out


def derive(tools, source, profile, folder=None, requirements=None):
    """The source assets a mod needs: from its own paks and from a list of names it uses but does not carry."""
    rules, assets, holders = profile['evidence'], {}, {}
    for pak, rows in listings(tools, mod_paks(folder) if folder else ()).items():
        for row in rows:
            if row.get('guid'):
                key = guid_key(row['guid'])
                assets.setdefault(key, {**row, 'guid': key, 'dependencies': [guid_key(d) for d in row.get('dependencies', ())]})
                holders.setdefault(key, set()).add(pak.relative_to(folder).as_posix())
    wanted = {}
    for row in (requirements or {}).get('assets', ()):
        kind = profile['requirement_types'].get(row['type'], row['type'])
        name = row['name'].replace('\\', '/').casefold()
        key = name_guid(name)
        wanted[key] = {'guid': key, 'type': kind, 'name': name, 'dependencies': [], 'used_by': row.get('used_by', [])}
    everything = {**wanted, **assets}
    # Materials: the source name is the longest part of the ported name that the source game has.
    tries = {k: material_sources(a['name'], rules['matl']) for k, a in everything.items() if a['type'] == 'matl' and a['name'].endswith(rules['matl']['extension'])}
    known = source.packages_with(sorted({n for names in tries.values() for n in names})) if tries else {}
    origin = {k: found for k, names in tries.items() if (found := next((n for n in names if known[n]), None))}
    units, unknown = [], []
    reached = set()
    for key, asset in sorted(everything.items(), key=lambda kv: kv[1]['name']):
        if asset['type'] != 'mdl_' or not (match := re.match(rules['mdl_']['route'], asset['name'])):
            continue
        model = source.find_model(match['stem'], match['hash'])
        if not model:
            unknown.append({'guid': key, 'type': 'mdl_', 'name': asset['name'], 'reason': f'No model in this {source.data["label"]} install has the content this one was made from'})
            continue
        closure, queue = set(), [key]
        while queue:
            for dep in everything.get(queue.pop(), {}).get('dependencies', ()):
                if dep in everything and dep not in closure:
                    closure.add(dep)
                    queue.append(dep)
        reached |= closure
        units.append({'type': 'mdl_', 'guid': key, 'name': asset['name'], 'source': model[1], 'archive': source.rel(model[0]), 'sha256': model[2],
                      'materials': sorted({origin[k] for k in closure if k in origin}) if key in assets else None, 'used_by': asset.get('used_by', [])})
    lone = {}
    for key, name in origin.items():
        if key not in reached:
            lone.setdefault(name, []).append(key)
    for name, keys in sorted(lone.items()):
        units.append({'type': 'matl', 'guid': keys[0], 'name': everything[keys[0]]['name'], 'source': name, 'materials': [name],
                      'used_by': sorted({u for k in keys for u in everything[k].get('used_by', [])})})
    for key, asset in wanted.items():
        if key not in {u['guid'] for u in units} and key not in origin and key not in {u['guid'] for u in unknown}:
            unknown.append({'guid': key, 'type': asset['type'], 'name': asset['name'], 'reason': f'Its {source.data["label"]} source is not known'})
    return {'units': units, 'unknown': unknown, 'assets': assets, 'holders': holders, 'identified': {u['guid'] for u in units} | set(origin)}


# ---------------------------------------------------------------- porting


def closure(roots, tables):
    """GUIDs the roots use, directly or through other assets, as far as the tables know them."""
    seen, queue = set(roots), list(roots)
    while queue:
        key = queue.pop()
        for table in tables:
            for dep in table.get(key, ()):
                if dep not in seen:
                    seen.add(dep)
                    queue.append(dep)
    return seen


def choose_packages(named, holders, contents, rank, absent):
    """Packages for the materials a model names and for all those materials use, or None.

    A named material needs exactly 1 provider, because the porter refuses 2. What it uses may come from any package.
    holders(guids) gives the packages of each GUID, contents(packages) their tables. GUIDs that no package of the game
    has are added to absent: the porter decides about those.
    """
    named, dead_ends = set(named), set()

    def extend(chosen):
        while True:
            have = set().union(*chosen.values()) if chosen else set()
            first = named - have
            lacking = first or closure(named, chosen.values()) - have - absent
            if not lacking:
                return list(chosen)
            found = holders(lacking)
            if first:
                break
            absent.update(g for g in lacking if not found.get(g))
            lacking -= absent
            if lacking:
                break
        held = frozenset(named & have)
        if first and held in dead_ends:
            return None
        tables = contents(sorted({p for g in lacking for p in found.get(g, ())} - chosen.keys()))
        fits = {p: t for p, t in tables.items() if not (held & t.keys())}
        outside = lambda t: len(closure(named & t.keys(), [t]) - t.keys() - absent) if first else 0  # noqa: E731
        # The package with the most can leave a rest that only comes together with what it has already, so the others follow.
        for best in sorted(fits, key=lambda p: (len(fits[p].keys() & lacking), -outside(fits[p]), rank(p)), reverse=True):
            if done := extend({**chosen, best: fits[best]}):
                return done
        if first:
            dead_ends.add(held)
        return None

    return extend({})


def _same_file(path):
    return os.path.normcase(os.path.realpath(path))


def side_by_side(work, items, name=None):
    """Results in order. Each item waits for programs of its own, so they run together, as many as fit in the memory.
    name: the kind of program. What it needs is then known from the last time."""
    _porter_modules()
    from resource_model.concurrency import ProgramPool

    with ProgramPool(name=name) as pool:
        yield from pool.map(work, items)


class Run:
    """Units that the porter converts together."""

    def __init__(self, units, mode, pack, number, folder):
        self.units, self.mode, self.pack, self.number, self.folder, self.result = units, mode, pack, number, folder, None
        self.again = False  # a second try after an error that was not about the units


class Port:
    """Port units with the existing porter: 1 run for units that share packages and collision mode, then 1 merged pak."""

    def __init__(self, tools, source, profile, targets, work, surfaces=None, change=None, whole=False, outside=False):
        self.tools, self.source, self.profile, self.targets, self.work, self.surfaces = tools, source, profile, targets, Path(work), surfaces
        self.runs, self.change, self.whole, self.checked = 0, change, whole, False
        self.outside = outside  # the pak may need assets of other mods, which change left out
        self.archives = {}  # model file: the archive it came from
        self.rank = lambda p: (source.revision(p)[1], str(p).casefold())

    def prepare(self, units):
        """Find every source file. Returns (ready units, blocked units with a reason)."""
        ready, blocked = [], []
        for unit in self.read(units):
            (blocked if 'reason' in unit else ready).append(unit)
        if unknown := [u for u in ready if u.get('materials') is None]:
            for unit, (materials, loose, draws) in zip(unknown, self.model_materials([(u['file'], self.archives[u['file']]) for u in unknown])):
                unit['materials'], unit['loose'], unit['draws'] = materials, loose, draws
        out = []
        self.source.holders({name_guid(m) for u in ready if not u.get('packages') for m in u['materials']})  # 1 question for all of them
        for unit in side_by_side(self.choose, ready, 'choose'):
            (blocked if 'reason' in unit else out).append(unit)
        return out, blocked

    def read(self, units):
        """The units with their source files, or with the reason why they have none. All files of a step are read together."""
        units = [{k: v for k, v in unit.items() if k != 'reason'} for unit in units]
        models, label = [u for u in units if u['type'] == 'mdl_'], self.source.data['label']
        wanted = [(porter_stem(PurePosixPath(u['source']).stem), u['sha256'], (u['archive'], u['source'])) for u in models]
        for at, (unit, found) in enumerate(zip(models, self.source.find_models(wanted))):
            stage('read', at + 1, len(models))
            if not found:
                unit['reason'] = f'This {label} install has a different version of the model'
                continue
            folder = self.work / 'models' / hashlib.sha256(found[1].encode()).hexdigest()[:16]
            unit['file'] = self.place(found, folder / found[1])
            self.archives[unit['file']] = found[0]
        found = [u for u in models if 'file' in u]
        for unit, lacking in zip(found, self.include([(u['file'], self.source.root if self.source.loose else self.work / 'models' / u['file'].relative_to(self.work / 'models').parts[0]) for u in found])):
            if lacking:
                unit['reason'] = f'{lacking}, which holds its animations, is not in the {label} files that RUT was given'
        self.place_skins([u for u in found if 'reason' not in u])
        return units

    def place_skins(self, units):
        """Put the skins that the source game adds to these models beside them. Their materials belong to the unit."""
        import runtime_skins

        def present(routes):
            return {route for route, packages in self.source.packages_with(routes).items() if packages}

        added = runtime_skins.place({u['file'] for u in units}, self.source.runtime_skins(), present) if units else {}
        for unit in units:
            if unit.get('materials') is not None and unit['file'] in added:
                unit['materials'] = sorted({*unit['materials'], *added[unit['file']]})

    def place(self, found, target):
        """Give a file of the source its place in the work folder, without a second copy where the drive allows it."""
        if self.source.loose:  # It stays where it is, with its companions and materials beside it, and is never written or linked.
            return self.source.files([found[:2]])[0][0]
        self.bring([found[:2], *self.source.companions(found[:2])], target.parents[len(Path(found[1]).parts) - 1])
        return target

    def bring(self, rows, folder):
        """Put files of the source below folder. One that RUT took out of an archive needs no second copy; an unpacked one is never linked."""
        for (archive, name), (path, _) in zip(rows, self.source.files(rows)):
            target = folder / name
            if target.is_file():
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            try:
                if Path(archive).is_dir():
                    raise OSError
                os.link(path, target)
            except OSError:
                shutil.copyfile(path, target)

    def include(self, models):
        """Put the models that hold the animations of these (file, folder) beside them, under the paths they name them by.

        Returns the name of a missing one, or None, for each.
        """
        _porter_modules()
        from port_models import included_routes

        lacking, seen, waiting = [None] * len(models), [set() for _ in models], [(at, path) for at, (path, _) in enumerate(models)]
        while waiting:
            asked = []
            for at, path in waiting:
                for name in included_routes(Path(path).read_bytes()):
                    if name.casefold() not in seen[at]:
                        seen[at].add(name.casefold())
                        asked.append((at, name))
            waiting = []
            for (at, name), found in zip(asked, self.source.named_models([name for _, name in asked])):
                if not found:
                    lacking[at] = lacking[at] or name
                else:
                    waiting.append((at, self.place(found, models[at][1] / found[1])))
        return lacking

    def choose(self, unit):
        """The unit with the packages that hold its materials, or with the reason why there are none."""
        named = {name_guid(m) for m in unit['materials']}
        absent = set(unit.get('absent', ()))
        packages = self.recorded(unit, named, absent)
        if packages is None:
            for holders in (self.source.loaded, self.source.holders):
                absent = set()
                packages = choose_packages(named, holders, self.source.contents, self.rank, absent)
                if packages is not None:
                    break
        if packages is None:
            where = self.source.holders(named)
            gone = sorted(m for m in unit['materials'] if not where[name_guid(m)])
            label = self.source.data['label']
            return {**unit, 'reason': f'{len(gone)} of its materials are not in the {label} files that RUT was given: {", ".join(gone)}. The game keeps them in its .rpak files' if gone else f'RUT found no set of {label} packages that holds each of its materials exactly once'}
        return {**unit, 'packages': sorted(map(self.source.rel, packages)), 'absent': sorted(absent)}

    def recorded(self, unit, named, absent):
        """The packages the author's PC used, when this install has them and they still answer. Needs no index."""
        paths = [self.source.resolve(p) for p in unit.get('packages', ())]
        if not all(p.is_file() and any(inside(p, folder) for folder in self.source.folders) and not self.source.superseded(p) for p in paths) or (named and not paths):
            return None
        tables = self.source.contents(list(map(str, paths)))
        if any(sum(g in t for t in tables.values()) != 1 for g in named):
            return None
        lacking = closure(named, tables.values()) - set().union(*tables.values()) - absent
        return None if lacking else list(tables)

    def model_materials(self, models):
        """(RPAK materials, archives of the loose ones, {material: kind of vertices it draws}) of each (file, archive) known by name only: the porter says which ones it looks for.

        1 run answers for all of them. Nearly all the time of a run is the start of the program.
        """
        plan = self.tools.porter(['plan', *(path for path, _ in models), '--physics', 'omit'])
        rows = {}
        for row in plan.get('rows', plan.get('assets', ())):
            rows.setdefault(_same_file(row['path']), []).append(row)
        asked, (first, last) = [], self.source.data['loose_material']
        for path, _ in models:
            if _same_file(path) not in rows:
                raise ValueError(f'{Path(path).name}: {porter_reason(plan)}')
            own = rows[_same_file(path)]
            missing = [m.rpartition('missing material ')[2] for r in own for m in r.get('missing_dependencies', ()) if 'missing material ' in m]
            # What the porter found in an archive by itself is asked for too: the textures of such a material can be in another one.
            packed = [d['name'].replace('\\', '/') for r in own for d in r.get('packaged_dependencies', ())]
            packed = [n[len(first):-len(last)] for n in packed if n.casefold().startswith(first.casefold()) and n.casefold().endswith(last.casefold())]
            asked.append(list({m.replace('\\', '/').casefold(): m for m in (*missing, *packed)}.values()))
        names = {m: [f'material/{m}{s}.rpak'.replace('\\', '/').casefold().replace('material/material/', 'material/') for s in ('', *self.source.data['material_suffixes'])]
                 for materials in asked for m in materials}
        known = self.source.packages_with(sorted({n for v in names.values() for n in v})) if names else {}
        for (path, archive), materials in zip(models, asked):
            out, loose = [], set()
            for name in materials:
                found = next((n for n in names[name] if known[n]), None)
                if not found and (holders := self.source.loose_rows(archive, name)):
                    # The porter reads archives itself. Unpacked files go beside the model, where it looks for them.
                    loose.update(self.source.rel(a) for a, _ in holders if not Path(a).is_dir())
                    if not self.source.loose:
                        self.bring([row for row in holders if Path(row[0]).is_dir()], self.work / 'models' / Path(path).relative_to(self.work / 'models').parts[0])
                    continue
                out.append(found or names[name][0])
            own = rows[_same_file(path)]
            draws = {m: r['draw_family'] for r in own if r.get('draw_family') for m in (*r.get('direct_materials', ()), *(m.replace('\\', '/').casefold() for m in materials))}
            yield sorted(out), sorted(loose), draws

    def run(self, units, mode, pack, name, number=0, extra=()):
        out, options = self.work / f'run{number}', self.profile['port']
        request = {'schema': 'resource-port-selection-v1', 'source_reader': 'resource-retriever', 'files': [str(u['file']) for u in units if u['type'] == 'mdl_'],
                   'packages': [str(self.source.resolve(p)) for p in sorted({p for u in units for p in u['packages']})],
                   'assets': [{'guid': name_guid(u['source']), 'name': u['source'], 'type': 'matl', 'container_type': 'RPAK'} for u in units if u['type'] == 'matl']}
        path = self.work / f'run{number}.json'
        path.write_text(json.dumps(request), encoding='utf-8')
        args = ['port', '--request', path, '--output', out, '--name', name, '--target', self.source.data['target'], '--physics', mode,
                '--material-policy', options['material_policy'], '--deduplicate', '--no-sounds']
        if any(u['type'] == 'matl' and u.get('guid') for u in units):  # a mod that is there already names it
            args.append('--keep-material-names')
        # The archives of a model also hold the loose materials that are in no RPAK.
        archives = {a for u in units if u['type'] == 'mdl_' for a in (u['archive'], *u.get('loose', ()))}
        for package in [*request['packages'], *sorted(str(path) for path in map(self.source.resolve, archives) if path.is_file())]:
            args += ['--source-package', package]
        for package in self.targets:
            args += ['--target-package', package]
        if self.surfaces and mode == 'map':
            args += ['--model-surface-manifest', self.surfaces]
            if surfaces := self.source.surfaces(self.work / 'surfaces'):
                args += ['--model-source-surface-cache', surfaces]
        result = self.tools.porter([*args, *extra] + (['--pack'] if pack else ['--merged-later', *(['--check-inputs'] if self.checked else [])]))
        # Mode map can still make a model without collision. The porter records the mode it used for each model.
        records = [json.loads(p.read_text(encoding='utf-8')) for p in out.glob('*/job_*/model-conversion.json')]
        result['visual_only'] = {r['source_sha256'] for r in records if r['physics']['mode'] == 'omit'}
        return result

    def groups(self, units):
        """Units that 1 run can convert: no material of the group has 2 providers, or draws 2 kinds of vertices (a run makes each material once)."""
        groups = []
        for unit in units:
            for group in groups:
                packages = {p for u in (*group['units'], unit) for p in u['packages']}
                named = {name_guid(m) for u in (*group['units'], unit) for m in u['materials']}
                tables = self.source.contents([str(self.source.resolve(p)) for p in sorted(packages)]).values()
                draws = unit.get('draws', {})
                if any(kind != draws.get(m, kind) for u in group['units'] for m, kind in u.get('draws', {}).items()):
                    continue
                if group['collision'] == unit['collision'] and self.is_cockpit(group['units'][0]) == self.is_cockpit(unit) and all(sum(g in t for t in tables) == 1 for g in named):
                    group['units'].append(unit)
                    break
            else:
                groups.append({'collision': unit['collision'], 'units': [unit]})
        return groups

    def is_cockpit(self, unit):
        return unit['type'] == 'mdl_' and unit['source'].replace('\\', '/').casefold() in self.source.cockpits()

    def keep_whole(self, run):
        """Turn off streaming for the textures of a run with a cockpit.

        Season 3 loads the large mips of a texture when the drawn pixels ask for them. It reads those requests after the view
        model and draws the cockpit later, so nothing ever asks for the mips of a cockpit and it would stay at the smallest ones.
        """
        if not any(map(self.is_cockpit, run.units)):
            return
        path = Path(run.result['manifest'])
        data = json.loads(path.read_text(encoding='utf-8-sig'))
        for entry in data['files']:
            if entry['_type'] == 'txtr':
                entry['disableStreaming'] = True
        path.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8')

    def other_modes(self, unit, mode):
        tried = {*unit.get('tried', ()), mode}
        return [m for m in self.profile['port']['collision'] if m not in tried]

    def port(self, units, name):
        """(pak or None, ported units, blocked units). When every unit is needed (whole), it stops at the first one that cannot be ported."""
        kept = isinstance(self.change, Change) or not self.change
        if not kept or getattr(self.tools, 'cache', None) is None or not (files := self.source.packed_files()):
            return self.make(units, name)
        surfaces = Path(self.surfaces).read_bytes().hex() if self.surfaces else None
        options = {key: value for key, value in vars(self.tools).items() if key != 'cache'}
        asked = [units, name, self.profile, self.whole, self.outside, surfaces, options]
        ready = None

        def make():
            pak, ported, blocked = ready or self.make(units, name)
            if blocked or not pak:
                raise Unfinished(pak, ported, blocked)
            return pak, [[public(u) for u in ported], self.change and self.change.found]

        try:
            if self.change:
                seen = Path(self.tools.cache) / 'asked' / hashlib.sha256(json.dumps(asked, sort_keys=True, default=str).encode()).hexdigest()
                if not seen.is_file():  # Nothing is kept, so the conversion does not wait for what the change step reads.
                    ready = self.make(units, name)
                asked.append(self.change.reads())
            # A pak streams what the game has from the files beside the packages that hold it.
            beside = [p for folder in {Path(t).parent for t in self.targets} for p in folder.iterdir() if p.is_file()]
            pak, (ported, found) = made_once(self.tools, self.work / 'finished', asked, [*files, *beside], make,
                                            place=(Path(self.targets[0]).parent, name) if self.targets else ())
        except Unfinished as error:
            return error.args
        if self.change:
            if self.change.found is None:
                self.change.take(found)
            seen.parent.mkdir(parents=True, exist_ok=True)
            seen.touch()
        return pak, ported, []

    def make(self, units, name):
        """port() without a look at what is kept."""
        self.packing_tools()
        ready, blocked = self.prepare(units)
        modes = self.profile['port']['collision']
        ready = [{**u, 'collision': u['collision'] if u.get('collision') in modes else modes[0] if u['type'] == 'mdl_' else modes[-1]} for u in ready]
        groups = self.groups(ready)
        runs = [self.new_run(g['units'], g['collision'], len(groups) == 1 and not self.change and not any(map(self.is_cockpit, g['units']))) for g in groups]
        while True:
            self.convert(runs, blocked, name)
            if not runs or (self.whole and blocked):
                return None, [], blocked
            ported = [{**u, 'collision': 'omit'} if u.get('sha256') in r.result['visual_only'] else u for r in runs for u in r.units]
            if len(runs) == 1 and runs[0].result.get('rpak'):
                return Path(runs[0].result['rpak']), ported, blocked
            for run in runs:
                self.keep_whole(run)
            manifests = [Path(r.result['manifest']) for r in runs]
            if self.change:
                manifests = self.change(manifests)
            folder = self.new_folder()
            merged = self.merge(folder, manifests, name, '--pack')
            if merged.get('status') == 'complete':
                for run in runs:
                    self.drop(run.folder)
                return Path(merged['rpak']), ported, blocked
            self.drop(folder)
            reason = porter_reason(merged)
            say(f'The {len(runs)} converted parts cannot be packed together: {reason}')
            if self.checked or not self.find_unpackable(runs, blocked, name):
                return None, [], blocked + [{**u, 'reason': reason} for u in ported]

    def packing_tools(self):
        """Stop before any work when a program that packs and checks the result is missing."""
        lacking = [row for row in self.tools.porter(['dependencies']).get('dependencies', ()) if not row['exists']]
        if lacking:
            raise RuntimeError('Nothing can be packed, a program is missing: ' + '; '.join(
                f'{row["id"]} ({row["description"]})' + (f' at {row["path"]}' if row['path'] else '') for row in lacking))

    def new_run(self, units, mode, pack=False):
        self.runs += 1
        return Run(units, mode, pack, self.runs, self.work / f'run{self.runs}')

    def drop(self, folder):
        """Delete a folder of this port that nothing reads any more. Together they are many times the size of the result."""
        try:
            if folder.is_dir():
                rut_scratch.remove(folder)
        except OSError as error:  # another program reads a file: it goes with the work folder at the end
            say(f'{folder} could not be deleted yet: {error}')

    def new_folder(self):
        self.runs += 1
        return self.work / f'merged{self.runs}'

    def merge(self, folder, manifests, name, *options):
        return self.tools.porter(['merge', *manifests, '--output', folder, '--name', name, '--link', *(['--allow-external'] if self.outside else []), *options])

    def extra(self, run, earlier):
        """More porter options for a run, or None while it has to wait for one of the earlier runs."""
        return []

    @staticmethod
    def units_size(units):
        """How much there is to convert, for the order of the runs and the memory they need: materials, and the megabytes of the models."""
        models = [Path(u['file']) for u in units if u.get('file')]
        return 1 + len({m for u in units for m in u.get('materials') or ()}) + sum(p.stat().st_size for p in models if p.is_file()) // 2**20

    def convert(self, runs, blocked, name):
        """Convert every run without a result, together as far as memory allows. runs keeps its order, so the pak does not
        depend on which run ends first. Runs that fail leave it; what cannot be ported goes to blocked."""
        _porter_modules()
        from resource_model.concurrency import ProgramPool

        total = sum(len(r.units) for r in runs)
        report = lambda: stage('convert', sum(len(r.units) for r in runs if r.result), total)  # noqa: E731
        report()
        started = {}
        # The largest first, so that no long run is left over when the others are done.
        sizes = {}
        size = lambda run: sizes.get(run.number) or sizes.setdefault(run.number, self.units_size(run.units))  # noqa: E731
        with ProgramPool(name='porter', size=lambda units, *_: self.units_size(units)) as pool:
            while True:
                full = False
                for at, run in sorted(enumerate(runs), key=lambda row: -size(row[1])) if not (self.whole and blocked) else ():
                    if run.result or run in started.values() or (extra := self.extra(run, runs[:at])) is None:
                        continue
                    if full := not pool.fits(size(run)):
                        break
                    started[pool.submit(self.run, run.units, run.mode, run.pack, name, run.number, extra)] = run
                if not started:
                    return
                # Memory can also become free without the end of a run.
                for future in wait(started, timeout=1 if full else None, return_when=FIRST_COMPLETED).done:
                    self.settle(runs, started.pop(future), future.result(), blocked)
                    report()

    def settle(self, runs, run, result, blocked):
        """Keep the result of a run, or put what is to be tried next in its place."""
        if result.get('status') == 'complete':
            run.result = result
            return
        members, retry = run.units, []
        if result.get('status') == 'cancelled':
            raise InterruptedError(porter_reason(result))
        refused = self.refused(members, result)
        ours = result.get('cause') == 'program' and not refused and not self.named(members, result)
        if result.get('fault') or ours and run.again:
            # Only a model that cannot be carried as it is gets another try. Without this, a fault in RUT would end as a good
            # port that lacks the collision of every model.
            self.drop(run.folder)
            names = ', '.join(u['name'] for u in members[:3]) + (f' and {len(members) - 3} more' if len(members) > 3 else '')
            raise RuntimeError(f'{names}: {porter_reason(result)}')
        if ours:
            say(f'This is not about a model, the same {len(members)} are tried 1 more time: {porter_reason(result)}')
            retry = [self.new_run(members, run.mode, run.pack)]
            retry[0].again = True
        elif refused or len(members) == 1:
            # The porter says which ones it cannot make: only those get another try, all with the same mode in 1 run.
            modes = {}
            for unit in members:
                reason = refused.get(unit['source']) or (porter_reason(result) if len(members) == 1 else None)
                if reason is None:
                    continue
                if unit['type'] == 'mdl_' and (left := self.other_modes(unit, run.mode)):
                    modes.setdefault(left[0], []).append({**unit, 'collision': left[0], 'tried': [*unit.get('tried', ()), run.mode]})
                else:
                    blocked.append({**unit, 'reason': reason})
            retry = [self.new_run(units, mode) for mode, units in modes.items()]
            if good := [u for u in members if u['source'] not in refused] if len(members) > 1 else []:
                if result.get('manifest') and not (run.pack and retry):
                    run.units, run.result = good, result
                    retry.insert(0, run)
                else:
                    retry.insert(0, self.new_run(good, run.mode))
        else:
            # A run stops at its first problem. Halves find it in few runs, and what converts stays converted.
            half = len(members) // 2
            retry = [self.new_run(part, run.mode) for part in (members[:half], members[half:])]
        if run not in retry:
            self.drop(run.folder)
        at = runs.index(run)
        runs[at:at + 1] = retry

    @staticmethod
    def refused(units, result):
        """{source: reason} of the units the porter refused by name. Empty when it names one that is not among the units."""
        files = {_same_file(u['file']): u['source'] for u in units if u.get('file')}
        rows = {files.get(_same_file(row['path'])): str(row['reason']) for row in result.get('failed') or ()}
        return {} if None in rows else rows

    @staticmethod
    def named(units, result):
        """Whether an error names a model, a material or a package of these units."""
        text = porter_reason(result).replace('\\', '/').casefold()
        names = {str(n).replace('\\', '/').casefold() for u in units for n in (u['name'], u['source'], *u.get('materials', ()), *u.get('packages', ()))}
        return any(name in text or name.rpartition('/')[2] in text for name in names if name) or any(
            str(name_guid(m)).casefold() in text for u in units for m in u.get('materials', ()))

    def find_unpackable(self, runs, blocked, name):
        """Check what each run converted on its own, without converting it again. Returns whether a run was at fault."""
        self.checked = True
        _porter_modules()
        from resource_model.concurrency import ProgramPool

        at_fault, waiting, started = False, list(runs), {}
        with ProgramPool(name='porter merge') as pool:
            while waiting or started:
                while waiting and pool.fits():
                    run = waiting.pop(0)
                    folder = self.new_folder()
                    started[pool.submit(self.merge, folder, [run.result['manifest']], name)] = run, folder
                for future in wait(started, timeout=1 if waiting else None, return_when=FIRST_COMPLETED).done:
                    (run, folder), result = started.pop(future), future.result()
                    self.drop(folder)
                    if result.get('status') != 'complete':
                        at_fault = True
                        self.settle(runs, run, result, blocked)
        return at_fault


def porter_reason(result):
    """The porter's own reason without the working folder it names."""
    return re.sub(r'^\S+ \([A-Za-z]:[^)]*\): ', '', str(result.get('error') or 'The porter gave no reason'))


def check_effects(paks, game=None, report=lambda text: None):
    """Refuse paks, in load order, with effects that crash the game: while it loads, or when they play.

    game: the game folder. A material that neither the paks nor the game have is then reported.
    Returns {pak: its assets}.
    """
    _porter_modules()
    from efct_pack import check_materials, check_registration, material_asset

    tools = Tools()
    rows = listings(tools, paks, kept=False)
    effects = check_registration([p for p in paks if any(row['type'] == 'efct' for row in rows[p])])
    if not effects:
        return rows
    elsewhere = check_materials(effects, {int(row['guid'], 16) for found in rows.values() for row in found if row.get('guid')})
    if game and elsewhere:
        lists, unread = readable_lists(tools, package_listings.opened(Path(game) / 'paks/Win64'))
        for pak, error in unread.items():
            report(f'{pak.name} was not searched for particle materials: {error}')
        known = {guid_key(row['guid']) for found in lists.values() for row in found if row['type'] == 'matl'}
        if absent := [f'{name} ({kind})' for name, kind in elsewhere if name_guid(material_asset(name, kind)) not in known]:
            report('No pak has these particle materials: ' + ', '.join(absent))
    return rows


def check_loading(paks, game=None, report=lambda text: None):
    """Refuse paks, in load order, that crash the game (effects, see check_effects) or hang it: when it closes (image names)
    or while it loads (skin mods)."""
    rows = check_effects(paks, game, report)
    from atlas_names import check
    from port_packages import doubled_skin_mods

    if doubled := doubled_skin_mods(paks):
        raise ValueError('These materials replace the same one for the same skin mod, which hangs the game: ' + ', '.join(
            f'0x{material:016x} in {pak.name} and 0x{other:016x} in {first.name}' for pak, material, first, other in doubled))

    check([p for p in paks if any(row['type'] == 'uimg' for row in rows[p])], rut_paths.HOST)
    return rows


def require_plugin(folder, file, contract=1):
    """Say in the requirements of a mod that it needs this plugin. What they already say stays."""
    path = Path(folder) / 'resource_requirements.json'
    data = json.loads(path.read_text(encoding='utf-8')) if path.is_file() else {'format': 'resource-mod-requirements-v1'}
    plugins = data.setdefault('plugins', [])
    if all(row['file'].casefold() != file.casefold() for row in plugins):
        plugins.append({'file': file, 'contract': contract})
        path.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8', newline='\n')


def name_weapons(folder, key):
    """List every weapon a mod brings under this key of its requirements, where a plugin reads which weapons it handles.
    The list moves with the files, so it also counts when the mod is a part of a pack."""
    names = sorted(p.stem.casefold() for p in (Path(folder) / 'scripts/weapons').glob('*.txt'))
    if not names:
        return
    path = Path(folder) / 'resource_requirements.json'
    data = json.loads(path.read_text(encoding='utf-8')) if path.is_file() else {'format': 'resource-mod-requirements-v1'}
    data[key] = sorted({*data.get(key, ()), *names})
    path.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8', newline='\n')


def bind_streams(pak, target, directory, streams):
    """Write a copy of a pak that opens these stream files in this directory of the game.

    The game looks for a stream path in its own folder first and then in every mod in load order. A path without the mod folder
    therefore opens any older file of the same name, and the offsets of this pak do not fit that file.
    """
    if not streams:
        shutil.copyfile(pak, target)
        return
    _porter_modules()
    from mod_stream_paths import relocate

    Path(target).write_bytes(relocate(Path(pak).read_bytes(), directory, streams)[0])


def rename_mod(folder, name):
    """Give a finished mod folder another name. Its paks name the place of their stream files with the folder, so they change with it."""
    folder = Path(folder)
    target = folder.with_name(name)
    folder.rename(target)
    follow_streams(target, folder.name)
    return target


def follow_streams(target, name):
    """Let the paks in this mod folder open their stream files here and not in the mod folder of that name, where they were made."""
    target, old = Path(target), PurePosixPath(redeploy.MODS_DIR, name)
    for pak in sorted(target.glob(f'{redeploy.PAKS_DIR}/*/*.rpak')):
        info = redeploy.rpak_info(pak)
        if info.get('streams_known') is False:
            raise ValueError(f'{pak.name} is compressed, so the place of its stream files cannot be changed')
        places = {}
        for ref in (PurePosixPath(row['ref']) for row in info.get('streams', ())):
            if ref.is_relative_to(old):
                places.setdefault(ref.parent.relative_to(old), set()).add(ref.name)
        for place, streams in places.items():
            bound = pak.with_name(pak.name + '.new')
            bind_streams(pak, bound, str(PurePosixPath(redeploy.MODS_DIR, target.name, place)), streams)
            bound.replace(pak)


CREATED = 8  # RPak header: creation time


def newer_than_installed(pak, mod):
    """Date a pak after everything the mod has in the game now. Of 2 loaded paks with the same asset the game uses the newer one."""
    def created(path):
        with path.open('rb') as stream:
            return struct.unpack_from('<q', stream.read(CREATED + 8), CREATED)[0]

    if there := [created(p) for p in Path(mod).glob(f'{redeploy.PAKS_DIR}/*/*.rpak')]:
        if created(pak) <= max(there):
            with pak.open('r+b') as stream:
                stream.seek(CREATED)
                stream.write(struct.pack('<q', max(there) + 1))


def stream_beside(pak, ref):
    """The stream file a pak brings: beside it or, when it was staged before, in the platform folder its path names. Else None."""
    ref = Path(ref)
    places = [pak.parent / ref.name]
    if ref.as_posix().casefold().startswith(f'{redeploy.MODS_DIR}/'.casefold()):
        places.append(pak.parent.parent / ref.parent.name / ref.name)
    return next((path for path in places if path.is_file()), None)


def live_materials(pak, report):
    """{material: (values, sinks, text)} of a finished package whose values the running game sets."""
    import port_sounds
    import port_vmt_live
    import rut_scratch

    with rut_scratch.TemporaryDirectory(prefix='rut-live-') as work:
        failed = {}
        port_sounds.unpack([pak], work, failed)
        if failed:
            report(f'{pak.name} could not be unpacked, so it is not known if its materials follow the running game: {failed[pak]}')
            return {}
        return port_vmt_live.packaged(port_sounds._flat(pak, work))


def stage_paks(paks, folder, platform, preload=True, installed=None, *, game=None, report=lambda text: None, after=()):
    """Copy paks and their stream files into a mod folder and list them for loading. The list is written for exactly these paks.

    A pak names the place of its stream files, and only a game that draws opens them. So all platforms of a mod folder use 1 copy.

    installed: the name of the mod folder in the game, when this folder has another one for now.
    after: names of paks that are in this folder already and load before these.
    game, report: see check_effects. With the game a pak is also dated after the ones it replaces there.
    """
    paks = [Path(p) for p in paks]
    content = check_loading(paks, game, report)
    target = Path(folder) / redeploy.PAKS_DIR / platform
    target.mkdir(parents=True, exist_ok=True)
    for pak in paks:
        # the packer streams what the game already has from the game's own files
        streams = {s.name: s for row in redeploy.rpak_info(pak).get('streams', ()) if (s := stream_beside(pak, row['ref']))}
        home = next((d for d in sorted(target.parent.iterdir()) if d != target and not any(
            not (d / s).is_file() or not same_content(path, d / s) for s, path in streams.items())), target)
        for stream, path in streams.items():
            if (target / stream).is_file() and os.path.samefile(path, target / stream):
                continue
            (target / stream).unlink(missing_ok=True)
            if home == target:  # nothing writes into a stream file, so 1 file can be in both places
                rut_scratch.link_files([(path, target / stream)], stream)
        place = f'{redeploy.MODS_DIR}/{installed or Path(folder).name}/{redeploy.PAKS_DIR}/{home.name}'
        bind_streams(pak, target / pak.name, place, streams)
        if game:
            newer_than_installed(target / pak.name, redeploy.packs.folder(game, installed or Path(folder).name))
    import port_camos

    if any(row.get('guid') and guid_key(row['guid']) == name_guid(port_camos.list_route(p.stem)) for p in paks for row in content[p]):
        require_plugin(folder, port_camos.PLUGIN_FILE)
    import port_vmt_live

    live = {name: row for p in paks if any(row['type'] == 'matl' for row in content[p]) for name, row in live_materials(target / p.name, report).items()}
    if live:
        import material_callbacks

        material_callbacks.note(folder, set().union(*(material_callbacks.named(text) for _, _, text in live.values())))
        require_plugin(folder, port_vmt_live.PLUGIN_FILE)
        report(f'{len(live)} materials follow the running game through {port_vmt_live.PLUGIN_FILE}')
    from weapons import material_models

    material_models.write_all(folder, target, paks, content, report)
    if preload:
        rows = ''.join(f'    {Path(p).name}\n' for p in [*after, *paks])
        (target / redeploy.PAKS['preload_list']).write_text(f'{redeploy.PAKS["preload_key"]}:\n[\n{rows}]\n', encoding='utf-8', newline='\n')


def model_identity(archive, name, sha256):
    """What the names of a ported model are made from: see resource_model.source_identity."""
    _porter_modules()
    from resource_model.source_identity import source_identity

    return source_identity(Path(archive) / name, sha256) if Path(archive).is_dir() else sha256


def ported_routes(profile, routes, source, sha256):
    """Which of these model routes a porter gave this source model: the file has its name, the folder the start of its hash."""
    stem = porter_stem(PurePosixPath(source.replace('\\', '/')).stem)
    return [r for r in routes if (m := re.match(profile['evidence']['mdl_']['route'], r)) and PurePosixPath(r).stem == stem and sha256.startswith(m['hash'])]


def finished_routes(tools, profile, pak, units):
    """{source path: its route in the finished pak}. A model that only holds animations has no geometry there: its rig stands for it."""
    names = [a['name'] for a in made(tools, pak).values() if a['type'] in ('mdl_', 'arig')]
    routes = {}
    for unit in units:
        stem = porter_stem(PurePosixPath(unit['source']).stem)
        hits = ported_routes(profile, names, unit['source'], unit.get('identity', unit['sha256'])) or [
            n for n in names if re.match(profile['evidence']['mdl_']['library_route'], n) and PurePosixPath(n).stem == stem]
        if len(hits) != 1:
            raise ValueError(f'{unit["name"]} is {"more than once" if hits else "not"} in the finished pak')
        routes[unit['name']] = hits[0]
    return routes


def port_models(names, folder, pack, *, game, source_root, work, source_id=None, change=None, tools=None, source=None, camos=True,
                drawn=None, addition=None, report=lambda text: None):
    """Port models known by their source path into 1 pak of the mod folder, for clients and servers.

    Returns {source path: route in the game}. change(manifests) returns the manifests to pack. It leaves the converted files as
    they are, because the project records them, and gives a changed copy its own folder. drawn(routes) returns more paks that only a client loads,
    after the models. source is a Source that already read things. A model that cannot be ported is an
    error: a mod that names it would crash or show the error model. work is this port's own folder and is removed at the end.
    addition: an Installed. Only what it does not have is ported, and the routes are those of the new models: none when nothing
    is new. The routes of the others are in addition.routes.
    """
    profile, tools = load_profile(), tools or Tools()
    source = source or Source(tools, profile, source_id or profile['default_source'], source_root)
    label, units = source.data['label'], []
    names = list(names)
    for name, found in zip(names, source.named_models(names)):
        if not found:
            raise ValueError(f'{name} is not in the {label} files that RUT was given')
        units.append({'type': 'mdl_', 'name': name, 'source': found[1], 'archive': source.rel(found[0]), 'sha256': found[2], 'materials': None,
                      'identity': model_identity(*found)})
    if addition:
        units, old = addition.new_units(profile, units), len(units)
        report(f'{old - len(units)} of {old} models are installed already')
        if not units:
            return {}
        change = in_turn(change, addition.leaves_out(report))
    try:
        report(f'Converting {len(units)} models from {label}')
        Path(work).mkdir(parents=True, exist_ok=True)
        pak, ported, blocked = Port(tools, source, profile, templates(profile, game, ()), work, surface_manifest(profile, game), change, whole=True, outside=addition is not None).port(units, pack)
        if blocked or not pak:
            raise ValueError('; '.join(f'{u["name"]}: {u["reason"]}' for u in blocked) or f'No {label} model could be ported')
        routes = finished_routes(tools, profile, pak, ported)
        more = drawn(routes) if drawn else []
        for platform in profile['port']['platforms']:
            # A dedicated server draws nothing, but it places the models and tests against them.
            stage_paks([pak, *more] if platform == profile['port']['drawing_platform'] else [pak], folder, platform, game=game if more else None, report=report)
        return routes
    finally:
        if Path(work).is_dir():
            rut_scratch.remove(work)  # the converted files are many times the size of the pak, and a mod can port models more than once


def pack_name(mod_id, source_id):
    return f'{source_id}_local_{hashlib.sha256(redeploy.normalized_id(mod_id).encode()).hexdigest()[:16]}'


def listings(tools, paks, kept=True):
    """{pak: its assets}, all read in 1 run. kept: they are paks of a game or a mod, and their lists stay until they change.
    The paks of a job are gone after it, so nothing of them is kept."""
    paks = list(dict.fromkeys(paks))
    if not paks:
        return {}
    rows = (tools.listed if kept else tools.list)(paks)
    if len(paks) == 1:
        return {paks[0]: rows}
    files = _by_file(rows)
    return {pak: files.get(_same_file(pak), []) for pak in paks}


def _by_file(rows):
    """{the file of a package: its rows}. Windows is asked once for each package, not for each of its many rows."""
    named, files = {}, {}  # {package as a row names it: its rows}
    for row in rows:
        named.setdefault(row['package'], []).append(row)
    for package, found in named.items():
        files.setdefault(_same_file(package), []).extend(found)
    return files


def readable_lists(tools, paks):
    """({pak: its assets}, {pak: why it cannot be read}) of paks of a game."""
    paks, causes = list(dict.fromkeys(paks)), {}
    files = _by_file(tools.listed(paks, causes) if paks else ())
    causes = {_same_file(pak): cause for pak, cause in causes.items()}
    failed = {pak: cause for pak in paks if (cause := causes.get(_same_file(pak)))}
    return {pak: files.get(_same_file(pak), []) for pak in paks if pak not in failed}, failed


def by_guid(rows):
    return {guid_key(a['guid']): a for a in rows if a.get('guid')}


def made(tools, pak):
    """{GUID: asset} of a pak that this job made."""
    return by_guid(tools.list([pak])) if pak else {}


# ---------------------------------------------------------------- share


def _drop_entries(path, names, kind):
    """Remove pak names from preload.rson or a level's settings, keeping the rest of the file as it is."""
    raw = path.read_bytes()
    text = redeploy._text(path)
    for name in names:
        token = re.escape(name)
        if kind == 'preload':
            text = re.sub(rf'(?im)(?:^[ \t]*"?{token}"?[ \t]*,?[ \t]*(?:\r?\n|$))|(?<=[\s,\[])"?{token}"?(?=[\s,\]])[ \t]*,?', '', text)
        else:
            text = re.sub(rf'(?im)^[ \t]*"{token}"[ \t]+"[^"]*"[ \t]*(?:\r?\n|$)|"{token}"[ \t]+"[^"]*"', '', text)
    path.write_bytes(redeploy._encode_like(raw, text))


def share(tools, source, profile, source_id, folder, out, targets, work, requirements=None, surfaces=None):
    """A copy of a mod that holds no recognised source content, with the manifest of what it needs."""
    folder, out = Path(folder).resolve(), Path(out).resolve()
    if (folder / profile['local_marker']).is_file():
        raise ValueError(f'This mod holds {source.data["label"]} content made on this PC. It cannot be shared.')
    if out.exists():
        raise ValueError('Choose an output folder that does not exist')
    if inside(out, folder) or inside(folder, out):
        raise ValueError('The output folder must be outside the mod folder')
    fields, problems, *_ = redeploy._settings(folder)
    if problems:
        raise ValueError('; '.join(problems))
    mod_id = fields[redeploy.ID_KEY.casefold()]
    need = derive(tools, source, profile, folder, requirements)
    result = {'schema': RESULT_SCHEMA, 'mod': mod_id, 'unknown': need['unknown'], 'out': None}
    if not need['units']:
        return {**result, 'ok': True, 'needs': 0, 'message': f'No {source.data["label"]} content was recognised in this mod. Share it as it is.'}
    pak, ported, blocked = Port(tools, source, profile, targets, work, surfaces).port(need['units'], pack_name(mod_id, source_id))
    again = made(tools, pak)
    remove, mixed, kept_unknown = [], [], 0
    for path in mod_paks(folder):
        rel = path.relative_to(folder).as_posix()
        held = {k for k, h in need['holders'].items() if rel in h}
        if held and held <= again.keys():
            remove.append(path)
        elif held & need['identified']:
            mixed.append({'pak': rel, 'recognised': len(held & need['identified']), 'cannot_be_made_again': [need['assets'][k]['name'] for k in sorted(held - again.keys())]})
        else:
            kept_unknown += len(held)
    result.update(needs=len(ported), blocked=[public(u) for u in blocked], unrecognised_assets=kept_unknown)
    if mixed:
        return {**result, 'ok': False, 'mixed': mixed, 'errors': [{'message': f'{len(mixed)} paks mix {source.data["label"]} content with content that cannot be made again on another PC. Pack the 2 kinds separately, then share.'}]}
    lists = pak_lists(folder)
    load = {}
    for path in remove:
        for platform, row in lists.get(path.name.casefold(), {}).items():
            if path.relative_to(folder).parts[1] == platform:
                target = load.setdefault(platform, {'preload': False, 'levels': {}})
                target['preload'] |= row['preload']
                for level, context in row['levels'].items():
                    target['levels'][level] = context if target['levels'].get(level, context) == context else redeploy.PAKS['contexts'][-1]
    streams = lambda paths: {Path(s['ref']).name.casefold() for p in paths for s in redeploy.rpak_info(p).get('streams', ())}  # noqa: E731
    orphans = streams(remove) - streams([p for p in mod_paks(folder) if p not in remove])
    skip = set(remove) | {p for r in remove for p in r.parent.iterdir() if p.name.casefold() in orphans}
    guids = {k for k, h in need['holders'].items() if any(p.relative_to(folder).as_posix() in h for p in remove)}
    manifest = {
        'schema': MANIFEST_SCHEMA, 'source': source_id, 'mod': mod_id, 'load': load,
        'units': [public(u) for u in ported],
        'assets': [{'guid': k, 'type': need['assets'][k]['type'], 'name': need['assets'][k]['name']} for k in sorted(guids)],
    }
    staged = out.with_name(out.name + '.partial')
    try:
        staged.mkdir()
        rut_scratch.own(staged)
        shutil.copytree(folder, staged, dirs_exist_ok=True, ignore=lambda d, names: [n for n in names if Path(d) / n in skip])
        names = {p.name for p in remove}
        for listing in (staged / redeploy.PAKS_DIR).rglob(redeploy.PAKS['preload_list']):
            here = {p.name for p in remove if p.parent.name == listing.parent.name}
            _drop_entries(listing, here, 'preload')
            left = redeploy._rson_arrays(listing)
            if {n.casefold() for n in left.get(redeploy.PAKS['preload_key'], ())} & {n.casefold() for n in here}:
                raise RuntimeError(f'{listing.name} could not be edited')
            if not any(left.values()):
                listing.unlink()
        own = staged / redeploy.own_level_dir(folder.name)
        for place in (staged / redeploy.PAKS['level_settings_dir'], own):
            for settings in place.glob('*' + redeploy.PAKS['level_settings_suffix']):
                _drop_entries(settings, names, 'level')
        if own.is_dir() and out.name.casefold() != folder.name.casefold():  # the place names the mod's folder
            target = staged / redeploy.own_level_dir(out.name)
            target.parent.mkdir(parents=True, exist_ok=True)
            own.rename(target)
        (staged / profile['manifest']).write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
        rut_scratch.replace(staged, out)
    finally:
        shutil.rmtree(staged, ignore_errors=True)
    return {**result, 'ok': True, 'out': str(out), 'removed': [p.relative_to(folder).as_posix() for p in remove], 'assets': len(guids),
            'message': f'{len(guids)} assets from {source.data["label"]} were left out. Players make them from their own install.'}


def public(unit):
    """A unit as it is written to a manifest or a report: names and hashes, no local paths."""
    return {k: v for k, v in unit.items() if k != 'file'}


# ---------------------------------------------------------------- check and port


def read_manifest(path, profile):
    path = Path(path)
    data = json.loads((path / profile['manifest'] if path.is_dir() else path).read_text(encoding='utf-8-sig'))
    if data.get('schema') != MANIFEST_SCHEMA or data.get('source') not in profile['sources']:
        raise ValueError('Not a list of needed game content that this RUT version can read')
    for unit in data['units']:
        for value in (unit['source'], unit.get('archive', ''), *unit.get('packages', ())):
            parts = PurePosixPath(value.replace('\\', '/'))
            if parts.is_absolute() or ':' in value or '..' in parts.parts:
                raise ValueError('The list of needed game content names a file outside the game: ' + value)
    for platform, row in data['load'].items():
        for name in (platform, *row['levels']):
            if not re.fullmatch(r'[A-Za-z0-9_.-]+', name) or set(name) == {'.'}:
                raise ValueError('The list of needed game content has an invalid folder or level name: ' + name)
    return data


def installed_assets(tools, game, without=()):
    """{GUID: asset} of the paks of the enabled mods. Stock paks cannot hold ported content: its GUIDs were free there.
    without: folders of mods that do not count."""
    without = {name.casefold() for name in without}
    found, paks = {}, []
    for mod in redeploy.scan(game)['mods']:
        if mod['load_state'] not in redeploy.PAKS['resident_load_states'] or mod['folder'].casefold() in without:
            continue
        root = Path(mod['path'])
        listed = pak_lists(root)
        paks += [pak for pak in mod_paks(root) if pak.name.casefold() in listed]
    lists, failed = readable_lists(tools, paks)
    unread = [{'pak': redeploy.packs.route(Path(game) / redeploy.MODS_DIR, pak), 'message': str(exc)} for pak, exc in failed.items()]
    for rows in lists.values():
        found.update(by_guid(rows))
    return found, unread


def installed_guids(tools, game, without=()):
    """The GUIDs of installed_assets."""
    found, unread = installed_assets(tools, game, without)
    return set(found), unread


class Installed:
    """What the enabled mods of a game have, for the mod in the folder named own, which only adds to them. An asset is there when its GUID is.

    The route of a model and of its animations holds the start of the hash of its source, so another source is another asset.
    A material or an image has the route of its source: the installed one keeps its look, and the new models wear it too.
    """

    def __init__(self, tools, game, own):
        self.assets, unread = installed_assets(tools, game, [own])
        if unread:
            raise ValueError('RUT cannot tell what is installed: ' + '; '.join(f'{row["pak"]}: {row["message"]}' for row in unread))
        self.models = [a['name'] for a in self.assets.values() if a['type'] == 'mdl_']
        self.routes = {}  # {source path: route} of the models new_units found here

    def new_units(self, profile, units):
        found = {u['name']: ported_routes(profile, self.models, u['source'], u.get('identity', u['sha256'])) for u in units}
        self.routes.update((name, routes[0]) for name, routes in found.items() if routes)
        return [u for u in units if not found[u['name']]]

    def leaves_out(self, report=lambda text: None):
        """The change step of port_models that takes the assets that are installed out of the manifests."""
        return Change(self.leave_out, lambda: sorted(self.assets), lambda count: report(f'{count} assets come from the installed mods'))

    def leave_out(self, manifests):
        """(the manifests without the assets that are installed, how many those are). The files stay where they are."""
        _porter_modules()
        from port_packages import _entry_guid

        result, left = [], set()
        for manifest in map(Path, manifests):
            build = json.loads(manifest.read_text(encoding='utf-8'))
            guids = [guid_key(f'{_entry_guid(entry):x}') for entry in build['files']]
            if there := self.assets.keys() & guids:
                left |= there
                build['files'] = [entry for entry, guid in zip(build['files'], guids) if guid not in there]
                manifest = manifest.with_name(manifest.stem + '_new.json')
                manifest.write_text(json.dumps(build, indent=2) + '\n', encoding='utf-8')
            if build['files']:
                result.append(manifest)
        return result, len(left)


def load_order(folder):
    """The game loads the paks of its mods in the order of the folder names, without upper and lower case."""
    return Path(folder).name.upper()


def loaded_too_late(tools, game, folder, pak):
    """{mod folder: [assets]} that `pak` in the mod `folder` needs and only a mod after it has.
    The game never waits for a later pak: it ends with "Failed to resolve asset dependency"."""
    own = made(tools, pak)
    needed = {guid_key(guid) for asset in own.values() for guid in asset['dependencies']} - own.keys()
    before, after = set(), {}
    roots = sorted((p for p in redeploy.packs.entries(Path(game) / redeploy.MODS_DIR).values() if p.is_dir() and p.name.upper() != load_order(folder)), key=load_order)
    paks = {root: mod_paks(root) for root in roots}
    lists = listings(tools, [pak for found in paks.values() for pak in found])
    for root in roots:
        for found in paks[root]:
            guids = needed & by_guid(lists[found]).keys()
            if load_order(root) < load_order(folder):
                before |= guids
            elif guids:
                after.setdefault(root.name, set()).update(guids)
    return {name: sorted(guids - before) for name, guids in after.items() if guids - before}


def _pak_assets(paks):
    """(GUIDs the paks of a mod have, GUIDs of others that they need). paks: the assets of each."""
    own, needed = set(), set()
    for assets in map(by_guid, paks):
        own |= assets.keys()
        needed |= {guid_key(guid) for asset in assets.values() for guid in asset['dependencies']}
    return own, needed - own


def order_folders(tools, game, output):
    """Give new mods in `output` folder names that load after the mods whose assets they need, and refuse an order the game
    cannot load. A mod that is installed keeps its folder. Returns {folder it had: folder it has now}."""
    mods = Path(game) / redeploy.MODS_DIR
    staged = [p for p in sorted((Path(output) / redeploy.MODS_DIR).iterdir()) if p.is_dir() and mod_paks(p)]
    if not staged:
        return {}
    ids = {redeploy.normalized_id(m['id']): m['folder'] for m in redeploy.scan(game)['mods'] if m['id']}
    fields = {p: redeploy._settings(p)[0].get(redeploy.ID_KEY.casefold(), '') for p in staged}
    names = {p: ids.get(redeploy.normalized_id(fields[p]), p.name) for p in staged}
    kept = {p for p in staged if redeploy.normalized_id(fields[p]) in ids}
    replaced = {name.upper() for name in names.values()}
    there = [p for p in redeploy.packs.entries(mods).values() if p.is_dir() and p.name.upper() not in replaced]
    lists = {}
    for roots, installed in ((there, True), (staged, False)):
        paks = {root: mod_paks(root) for root in roots}
        found = listings(tools, [pak for mine in paks.values() for pak in mine], installed)
        lists.update({root: [found[pak] for pak in mine] for root, mine in paks.items()})
    assets = {root: _pak_assets(rows) for root, rows in lists.items()}
    names.update((p, p.name) for p in there)
    always = None

    def late():
        """[(mod, mods after it that it needs)], for the mods a staged one takes part in."""
        nonlocal always
        out = []
        for root, (_, needed) in assets.items():
            before = set().union(*(assets[p][0] for p in assets if load_order(names[p]) < load_order(names[root])))
            waits = {p: assets[p][0] & needed - before for p in assets if load_order(names[p]) > load_order(names[root])}
            if any(waits.values()) and always is None:
                stock = Path(game) / redeploy.PAKS_DIR
                paks = sorted({pak for kind in redeploy.PAKS['always_loaded'] for pak in stock.glob(f'*/{kind}')})
                always = {guid_key(row['guid']) for row in tools.listed(paks) if row.get('guid')} if paks else set()
            if after := [p for p, guids in waits.items() if guids - (always or set()) and (root in staged or p in staged)]:
                out.append((root, after))
        return out

    for _ in staged:
        for root, after in late():
            if root in staged and root not in kept:
                names[root] = f'{max((names[p] for p in after), key=load_order)}_{root.name}'
    if wrong := late():
        raise ValueError('; '.join(f'{names[root]} needs assets of {", ".join(sorted(names[p] for p in after))}, which the game loads after it'
                                   for root, after in wrong))
    moved = {p.name: names[p] for p in staged if p.name != names[p]}
    for old, name in moved.items():
        rename_mod(Path(output) / redeploy.MODS_DIR / old, name)
    return moved


def check(tools, profile, manifest, game=None, source_root=None, work=None):
    """What the player has, what can be ported and what is skipped without it. Writes nothing to a game."""
    label = profile['sources'][manifest['source']]['label']
    present, unread = installed_guids(tools, game) if game else (set(), [])
    needed = [a for a in manifest['assets'] if a['guid'] not in present]
    root = find_source(profile, manifest['source'], source_root)
    units = [u for u in manifest['units'] if u['guid'] not in present]
    result = {'ok': True, 'schema': RESULT_SCHEMA, 'mod': manifest['mod'], 'source': manifest['source'], 'label': label,
              'source_root': str(root) if root else None, 'needed': len(manifest['assets']), 'present': len(manifest['assets']) - len(needed),
              'unread': unread, 'can_port': [], 'cannot_port': []}
    if needed and not units:
        units = manifest['units']
    if not needed:
        result.update(state='complete', message=f'All {label} content of this mod is installed.')
    elif root is None:
        result.update(state='no_source', cannot_port=[{**public(u), 'reason': f'{label} is not installed'} for u in units],
                      message=f'This mod needs {len(needed)} assets from {label}. {label} was not found on this PC.')
    else:
        with rut_scratch.TemporaryDirectory(dir=work) as folder:
            ready, blocked = Port(tools, Source(tools, profile, manifest['source'], root), profile, (), folder).prepare(units)
        result.update(can_port=[public(u) for u in ready], cannot_port=[public(u) for u in blocked], state='offer' if ready else 'blocked')
        result['message'] = (f'This mod needs {len(needed)} assets from {label}. RUT can port them from your install.' if not blocked else
                             f'This mod needs {len(needed)} assets from {label}. RUT can port {len(ready)} of {len(units)} source files from your install.')
    if needed:
        skipped = sorted({a['name'] for a in needed if a['type'] in ('mdl_', 'matl')})
        result['if_declined'] = {'message': f'The mod still works. {len(needed)} assets from {label} are missing, so models that use them show the game\'s error model.', 'assets': skipped}
    return result


def port(tools, profile, manifest, out, *, game=None, source_root=None, targets=(), install=False, dry_run=False, work=None, surfaces=None, other_mods=None):
    """Port the needed content into a local mod folder and optionally install it with ReDeploy."""
    root = find_source(profile, manifest['source'], source_root)
    label = profile['sources'][manifest['source']]['label']
    if root is None:
        raise ValueError(f'{label} was not found on this PC')
    out = Path(out).resolve()
    if out.exists():
        raise ValueError('Choose an output folder that does not exist')
    if inside(out, root) or (game and inside(out, game)):
        raise ValueError('The output folder must be outside the game folders')
    if install and not dry_run:
        redeploy._game_closed(Path(game))
    mod_id = manifest['mod'] + profile['local_id_suffix']
    name = pack_name(manifest['mod'], manifest['source'])
    with cache_session(tools.cache), rut_scratch.TemporaryDirectory(dir=work) as folder:  # nothing kept is trimmed before the end
        pak, ported, blocked = Port(tools, Source(tools, profile, manifest['source'], root), profile, targets, folder, surfaces).port(manifest['units'], name)
        stage('check')
        content = made(tools, pak)
        wanted = {a['guid']: a for a in manifest['assets']}
        absent = [wanted[k] for k in sorted(wanted.keys() - content.keys())]
        result = {'ok': bool(pak) and len(absent) < len(wanted), 'schema': RESULT_SCHEMA, 'mod': manifest['mod'], 'local_mod': mod_id, 'ported': len(wanted) - len(absent),
                  'needed': len(wanted), 'cannot_port': [public(u) for u in blocked], 'missing': absent, 'out': None, 'transaction': None,
                  'without_collision': [u['name'] for u in ported if u['type'] == 'mdl_' and u['collision'] == 'omit']}
        if not result['ok']:
            return {**result, 'errors': [{'message': f'No {label} content could be ported. The mod works without it.'}]}
        staged = Path(folder) / 'mod'
        for platform, load in manifest['load'].items():
            stage_paks([pak], staged, platform, load['preload'], installed=out.name)
        levels = {}
        for load in manifest['load'].values():
            for level, context in load['levels'].items():
                levels[level] = context if levels.get(level, context) == context else redeploy.PAKS['contexts'][-1]
        for level, context in levels.items():
            path = staged / redeploy.own_level_dir(out.name) / (level + redeploy.PAKS['level_settings_suffix'])
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(f'"{level}"\n{{\n    "{redeploy.PAKS["level_pak_key"]}"\n    {{\n        "{pak.name}" "{redeploy.PAKS["contexts"].index(context)}"\n    }}\n}}\n', encoding='utf-8', newline='\n')
        (staged / redeploy.SETTINGS_FILE).write_text(mod_vdf({
            'name': f'{manifest["mod"]} local content', 'id': mod_id, 'author': 'ReSource Universal Tool', 'version': '1.0.0',
            'description': f'Content made on this PC from its own {label} install. Do not share this folder.'}), encoding='utf-8')
        import material_callbacks

        material_callbacks.add(staged, stage)
        files = [{'path': p.relative_to(staged).as_posix(), 'bytes': p.stat().st_size, 'sha256': sha256(p)} for p in sorted(staged.rglob('*')) if p.is_file()]
        (staged / profile['local_marker']).write_text(json.dumps({'schema': LOCAL_SCHEMA, 'source': manifest['source'], 'mod': manifest['mod'], 'redistribute': False, 'files': files}, indent=2) + '\n', encoding='utf-8')
        out.parent.mkdir(parents=True, exist_ok=True)
        with rut_scratch.TemporaryDirectory(prefix=out.name + '.partial-', dir=out.parent) as beside:
            rut_scratch.publish(shutil.copytree(staged, Path(beside) / out.name), out)
    result['out'] = str(out)
    if install or dry_run:
        done = redeploy.install(game, out, replace=True, enable=True, dry_run=dry_run, other_mods=other_mods)
        result.update(ok=done['ok'], install=done, transaction=done.get('transaction'), errors=done.get('errors', []))
    result['message'] = f'{result["ported"]} of {result["needed"]} assets were ported from {label}.' + (
        f' Models without collision: {len(result["without_collision"])}.' if result['without_collision'] else '')
    return result


# ---------------------------------------------------------------- CLI


def templates(profile, game, chosen):
    return list(chosen) or [str(p) for t in profile['port']['templates'] if game and (p := Path(game) / t).is_file()]


def surface_manifest(profile, game):
    """The surface list of the target install: collision hulls get their surface ids from it by name."""
    path = Path(game) / profile['port']['surfaces'] if game else None
    return str(path) if path and path.is_file() else None


def parser():
    p = argparse.ArgumentParser(prog='universal_worker.py tf2port', description='Port the TF|2 assets a mod needs from the TF|2 install on this PC')
    sub = p.add_subparsers(dest='action', required=True)

    def add(name, text, *, mod):
        q = sub.add_parser(name, help=text)
        q.add_argument('--mod', required=mod, help='Mod folder, or for check and port also its source-content.json')
        q.add_argument('--source-root', action='append', help='Folder with TF|2: the installed game, its packed files or its unpacked ones. Can be given several times, the first counts most (default: the folders of the settings, then the install that Steam, the registry or a store folder names)')
        q.add_argument('--game', help='Season 3 game folder (default: the one ReDeploy uses)')
        q.add_argument('--profile', help='JSON deep-merged over modules/ReDeploy/profiles/tf2port/source-content.json')
        q.add_argument('--work', help='Folder for temporary files (default: the system one)')
        q.add_argument('--cache', help='Folder for the package index (default: cache/source-content)')
        return q

    add('locate', 'Print the TF|2 install RUT would use', mod=False)
    q = add('sources', 'List the source games with the folders RUT uses for each, and what is in them', mod=False)
    q.add_argument('--folder', help='Also tell for which of the games this folder can be chosen')
    q = add('derive', 'List the TF|2 assets a mod needs, read from its paks', mod=False)
    q.add_argument('--requirements', help='JSON {"assets": [{"type": "model or material", "name": ...}]} of names a map uses but does not carry')
    q = add('share', 'Write a copy of a mod without its TF|2 content, with the list of what it needs', mod=True)
    q.add_argument('--requirements', help='As for derive')
    q.add_argument('--out', required=True, help='New folder')
    q.add_argument('--target-package', action='append', default=[], help='Season 3 RPAK with templates for the porter')
    add('check', 'Is TF|2 installed, what is present, what can be ported', mod=True)
    q = add('port', 'Port what a mod needs into a local mod folder', mod=True)
    q.add_argument('--out', required=True, help='New folder for the local mod; its name is the folder name in the game')
    q.add_argument('--target-package', action='append', default=[], help='Season 3 RPAK with templates for the porter')
    q.add_argument('--install', action='store_true', help='Install the local mod with ReDeploy (undo: redeploy rollback --transaction ID)')
    redeploy.add_other_mods(q)
    q.add_argument('--dry-run', action='store_true', help='Port, then only report what the install would change')
    return p


def run(opts, tools=None):
    profile = load_profile(opts.profile)
    tools = tools or Tools(opts.cache)
    source_id = profile['default_source']
    try:
        game = redeploy.game_root(opts.game) if opts.action in ('share', 'check', 'port') else None
    except ValueError:
        if opts.game or getattr(opts, 'install', False) or getattr(opts, 'dry_run', False):
            raise
        game = None
    if opts.action == 'sources':
        return source_report(tools, profile, opts.folder)
    if opts.action == 'locate':
        root = find_source(profile, source_id, opts.source_root)
        return {'ok': root is not None, 'schema': RESULT_SCHEMA, 'source': source_id, 'source_root': str(root) if root else None}
    if opts.action in ('check', 'port'):
        manifest = read_manifest(opts.mod, profile)
        if opts.action == 'check':
            return check(tools, profile, manifest, game, opts.source_root, opts.work)
        return port(tools, profile, manifest, opts.out, game=game, source_root=opts.source_root, targets=templates(profile, game, opts.target_package), install=opts.install, dry_run=opts.dry_run, work=opts.work, surfaces=surface_manifest(profile, game),
                    other_mods=opts.other_mods)
    root = find_source(profile, source_id, opts.source_root)
    if root is None:
        raise ValueError(f'{profile["sources"][source_id]["label"]} was not found on this PC')
    source = Source(tools, profile, source_id, root)
    requirements = json.loads(Path(opts.requirements).read_text(encoding='utf-8-sig')) if opts.requirements else None
    if opts.action == 'share':
        with rut_scratch.TemporaryDirectory(dir=opts.work) as work:
            return share(tools, source, profile, source_id, opts.mod, opts.out, templates(profile, game, opts.target_package), work, requirements, surface_manifest(profile, game))
    if not opts.mod and not requirements:
        raise ValueError('Give --mod or --requirements')
    need = derive(tools, source, profile, Path(opts.mod).resolve() if opts.mod else None, requirements)
    return {'ok': True, 'schema': RESULT_SCHEMA, 'source': source_id, 'units': need['units'], 'unknown': need['unknown'],
            'recognised': len(need['identified']), 'assets': len(need['assets']), 'unreadable_packages': source.unreadable}


def main(args):
    opts = parser().parse_args(args)
    try:
        with opened(getattr(opts, 'mod', None)) as opts.mod:  # the mod can be in a .zip
            result = run(opts)
    except (ValueError, OSError, RuntimeError, KeyError) as exc:
        result = {'schema': RESULT_SCHEMA, **redeploy.failed(exc)}
    print(json.dumps(result, ensure_ascii=True))
    return 0 if result.get('ok') else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))

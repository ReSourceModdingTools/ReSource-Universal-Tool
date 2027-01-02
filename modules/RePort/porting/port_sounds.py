"""Bring across the sounds that ported animations and scripts ask for.

A port keeps its source animation events, so every sound they name has to exist
in the target game. This module reads the names from the ported data, compares the
sounds both games have a name for, and exports what the target lacks from the source
game's own bank as an installable audio mod. A name that is another sound in the
target gets a new one (sound_names.py), also in the ported data. Names found in
neither game are reported. Nothing here names a sound: the event types and the footstep name format
are engine format data (sound_events.json), and the footstep prefix of a model comes
from the source game's AI settings.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import package_listings  # noqa: E402
import rut_job_log  # noqa: E402
import rut_scratch  # noqa: E402
import universal_mod_packs as packs  # noqa: E402

from collections import Counter
from contextlib import nullcontext
import csv
from functools import lru_cache
from hashlib import file_digest, sha256
import json
import os
import re
import shutil
import struct
import subprocess
import threading

from universal_resources import file_threads  # noqa: E402

HERE = Path(__file__).resolve().parent
AUDIO = rut_paths.ROOT / 'modules/ReAudition/audio_authoring'
MAP_SCRIPTS = rut_paths.ROOT / 'modules/ReBuild/scripts'
for folder in (AUDIO, MAP_SCRIPTS, rut_paths.ROOT):
    if str(folder) not in sys.path:
        sys.path.append(str(folder))

from kept_sounds import digest, kept, stamp  # noqa: E402
import sound_names  # noqa: E402
import sound_references  # noqa: E402
from sound_names import QUOTED, STEPS, event_key  # noqa: E402

SETTING = re.compile(r'^\s*"?([A-Za-z0-9_]+)"?\s+"([^"\r\n]*)"', re.M)


QUOTED_PAIR = re.compile(r'"([^"\r\n]+)"[ \t]+"([^"\r\n]*)"')
READING = threading.Lock()
BANK_NAME = re.compile(r'\bname\s*:\s*"([^"\r\n]+)"')


def _uncommented(path):
    return re.sub(r'//[^\n]*', '', path.read_text(encoding='utf-8-sig', errors='replace'))


@lru_cache(maxsize=None)
def _format():
    return json.loads((HERE / 'sound_events.json').read_text(encoding='utf-8'))


def _sound_rows(data):
    """(kind, place of the row, its size, room for the name, the name) of every sound event of one Season 3 rseq."""
    from resource_model.animations import Reader, _name, studio

    reader = Reader(data)
    count, at = reader.unpack('<ii', 24)
    stride, size = studio('seqdesc_event_stride', 7), studio('seqdesc_event_name_size', 7)
    reader.range(at, count * stride)
    for index in range(count):
        row = at + index * stride
        _, number, _ = reader.unpack('<fii', row)
        kind = _name(reader, row, 12 + size)
        option = bytes(reader.slice(row + 12, size)).split(b'\0', 1)[0].decode('utf-8', 'replace').strip()
        event = _sound_event(kind, number)
        if event == 'footstep' or event and option:
            yield event, row, stride, size, option


def sequence_rows(data):
    """(place of the row, its size, room for the name, the name) of the events that name a whole sound, and of steps, without a name."""
    for kind, *row in _sound_rows(data):
        if kind != 'by_type':
            yield tuple(row)


def sounds_by_type(data):
    """The names in one rseq that the engine puts the footstep type of the NPC or player in front of."""
    return {text for kind, *_, text in _sound_rows(data) if kind == 'by_type'}


def _sound_event(name, number):
    """'named' for an event of a sequence that plays the sound it names, 'by_type' for one that names it without the
    footstep type, 'footstep' for a step, else None."""
    return next((kind for kind in ('named', 'by_type', 'footstep') if name in _format()[kind] or (not name and number in _format()[kind].values())), None)


def names_sound(name, number):
    """Whether an event of a sequence plays the sound that its text names."""
    return _sound_event(name, number) == 'named'


def model_sounds(data):
    """The sounds that the sequences of a source model name."""
    from resource_model.animations import model_sequence_events

    options = {option for name, number, option in model_sequence_events(data) if _sound_event(name, number) == 'named'}
    return {text for option in options if (text := option.decode('utf-8', 'replace').strip())}


def _native(args):
    from modules.RePort.porting.research_argv import command
    from universal_pipeline import configured_timeout

    with rut_scratch.TemporaryDirectory() as work:
        result = subprocess.run(
            command([str(rut_paths.HOST), *map(str, args)], Path(work) / 'request.argv.json'),
            stdin=subprocess.DEVNULL,
            capture_output=True,
            timeout=configured_timeout('subprocessTimeoutSeconds'),
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
    if result.returncode:
        raise ValueError(
            f'ReSearch {args[0]} failed: ' + result.stderr[-512:].decode('utf-8', 'replace').strip()
        )
    return result.stdout


def _inventory(files, *filters, form='csv', failed=None):
    """What these files hold. failed: a dict that gets {file: cause} of those that cannot be read, and the others are returned."""
    def rows(paths):
        text = _native(['list', *paths, *filters, '--format', form]).decode('utf-8-sig')
        return list(csv.DictReader(text.splitlines()))

    if failed is None:
        return rows(files)
    from resource_model.concurrency import ProgramPool

    with ProgramPool(name='list') as pool:
        found, unread = package_listings._found(rows, list(files), pool, True)
    failed.update(unread)
    return found


def tell_unread(failed, what):
    """Name the files that what was done without."""
    for path, cause in failed.items():
        print(f'Not read, so {what} goes on without it: {path}: {cause}', file=sys.stderr)


@rut_job_log.tracked('sounds', name=lambda packages, *a: ', '.join(Path(p).name for p in packages))
def package_content(packages, work):
    """([(rseq bytes, GUID)], model names, packages with settings) of target packages."""
    packages = [Path(p) for p in packages]
    if not packages:
        return [], set(), []
    rows, sequences = _inventory(packages), []
    models = {row['asset_name'] for row in rows if row['type'].startswith('mdl')}
    holders = lambda kind: {row['file_name'] for row in rows if row['type'] == kind}  # noqa: E731
    animated = [p for p in packages if p.name in holders('aseq')]
    settings = [p for p in packages if p.name in holders('stgs')]
    unpack([*animated, *settings], work)
    # Packages may own different versions of the same GUID, and each one's sounds count: read them 1 at a time.
    for index, package in enumerate(animated):
        data = unpacked(package, work)
        if is_patch(data):
            sequences += _exported_sequences(package, Path(work) / f'patch-{index}')
            continue
        content = sound_names.Package(data)
        sequences += [(data[start:end], f'0x{guid:016x}') for guid, start, end in content.sequences()]
    return sequences, models, settings


def _different(packages):
    """The packages without the copies: a mod can hold 1 package for each folder the game reads."""
    packages = list(packages)
    sizes = Counter(p.stat().st_size for p in packages)
    keep = {}
    for package in packages:
        size, digest = package.stat().st_size, package
        if sizes[size] > 1:
            with package.open('rb') as file:
                digest = file_digest(file, 'sha256').digest()
        keep.setdefault(digest, package)
    return list(keep.values())


def ended_texts(data, letters):
    """The texts of this many or more letters that end with a zero byte. Every run is read once: a search that tries again
    from each letter of a long run without an end, such as the pixels of a texture, takes the square of its length."""
    return {text.decode('ascii') for text, end in re.findall(rb'([ -~]{%d,}+)(\0?)' % letters, data) if end}


def names_said(folders, packages, wanted, failed=None):
    """The event keys of wanted that texts or packages say: scripts, settings, and the events of sequences. failed: as in _inventory."""
    found = set()
    for path in sound_names.text_files(folders):
        text = sound_names._text(path)
        script = path.suffix.lower() in sound_names.SCRIPTS
        names = (m[1] for m in sound_names.SCRIPT.finditer(text) if m[1]) if script else sound_names.quoted(path, text)
        found |= wanted.intersection(map(event_key, names))
    found |= sound_names.joined_names(folders, wanted - found)[0]
    packages = [Path(p) for p in packages] if wanted - found else []
    if packages:
        holders = {row['file_name'] for row in _inventory(packages, failed=failed) if row['type'] in ('aseq', 'stgs')}
        packages = _different(p for p in packages if p.name in holders)
        with rut_scratch.TemporaryDirectory(prefix='names-said-', dir=rut_paths.WORKSPACE) as work:
            unpack(packages, work, failed)
            for package in packages if failed is None else [p for p in packages if p not in failed]:
                found |= wanted.intersection(map(event_key, ended_texts(unpacked(package, work), min(map(len, wanted)))))
    return found


def _exported_sequences(package, folder):
    """The sequences of a patch: it is complete only together with the package it changes."""
    guids = {row['asset_name'].casefold(): row['guid'] for row in _inventory([package], '--type', 'aseq')}
    _native(['export', package, '--type', 'aseq', '--no-auto-dependencies', '--out', folder])
    return [(p.read_bytes(), guids.get(p.relative_to(folder).as_posix().casefold())) for p in sorted(folder.rglob('*.rseq'))]


def is_patch(data):
    return struct.unpack_from('<H', data, 80)[0] != 0


def _flat(package, work):
    """The file with the bytes of a package without compression. Packages with the same content share 1."""
    package = Path(package)
    with package.open('rb') as file:
        head = file.read(56)
        if head[:6] != b'RPak\x08\x00' or head[24:32] == head[48:56]:
            return package
        file.seek(0)
        return Path(work) / file_digest(file, 'sha256').hexdigest() / 'flat.rpak'


def unpack(packages, work, failed=None):
    """Take the compression off packages, all at the same time and each content once.

    failed: a dict that gets {package: cause}. Without it the error names every package that failed, after the others are done."""
    from pilots.player_settings import repackage

    causes, flats = {}, {}

    def place(package):
        try:
            return _flat(package, work)
        except OSError as error:
            causes[package] = str(error)

    def one(item):
        flat, same = item
        try:
            if not flat.is_file():
                made = flat.with_name('new.rpak')
                made.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(same[0], made)
                repackage('-decompress', made)
                rut_scratch.replace(made, flat)
        except (OSError, RuntimeError, ValueError) as error:
            causes.update(dict.fromkeys(same, str(error)))

    with file_threads() as pool:
        for package, flat in zip(packages, pool.map(place, packages)):
            if flat and flat != Path(package):
                flats.setdefault(flat, []).append(package)
    from resource_model.concurrency import ProgramPool

    with ProgramPool(name='unpack') as pool:
        list(pool.map(one, flats.items()))
    if failed is not None:
        failed.update(causes)
    elif causes:
        raise ValueError('Not unpacked: ' + '; '.join(f'{package}: {cause}' for package, cause in causes.items()))


def unpacked(package, work):
    """The bytes of a package without compression."""
    unpack([package], work)
    return _flat(package, work).read_bytes()


@lru_cache(maxsize=None)
def stock_packages(install):
    """The newest file of every client package of the game."""
    newest = {}
    for path in package_listings.opened(Path(install) / 'paks/Win64'):
        name = re.fullmatch(r'(.*?)(?:\((\d+)\))?', path.stem)
        key, number = name[1].casefold(), int(name[2] or 0)
        if key not in newest or number > newest[key][0]:
            newest[key] = number, path
    return sorted(path for _, path in newest.values())


def stock_guids(install):
    """GUIDs of the animations and settings of the game, from the package tables. Read once, also when several threads ask at the same time."""
    with READING:
        return _stock_guids(install)


@lru_cache(maxsize=None)
def _stock_guids(install):
    packages, failed = stock_packages(install), {}
    guids = {row['guid'] for row in _inventory(packages, '--type', 'aseq,stgs', form='guids', failed=failed)} if packages else set()
    tell_unread(failed, 'the list of the own assets of the game')
    return guids


def _stamps(packages):
    """The reader and these packages with every file of their patch chains."""
    folders = {}
    return [package_listings._identity(rut_paths.HOST, Path(p).resolve(), folders) for p in packages]


@lru_cache(maxsize=None)
def _layouts(package):
    """{GUID: layout} of the settings layouts in a package."""
    def read():
        if not _inventory([package], '--type', 'stlt'):
            return {}
        with rut_scratch.TemporaryDirectory() as work:
            _native(['export', package, '--type', 'stlt', '--no-auto-dependencies', '--out', work])
            found = [json.loads(p.read_text(encoding='utf-8')) for p in Path(work).rglob('*.structured.json')]
        return {int(row['guid'], 16): row['data'] for row in found if row.get('asset_type') == 'stlt'}

    return kept('sound-layouts', [(__file__, '_layouts')], _stamps([package]), read)


@lru_cache(maxsize=None)
def _layout_packages(install):
    """The packages of the game with layouts. Builds of Season 3 keep them in different ones."""
    packages = stock_packages(install)

    def read():
        failed = {}
        rows = _inventory(packages, '--type', 'stlt', failed=failed) if packages else []
        tell_unread(failed, 'the settings layouts of the game')
        return sorted({row['file_name'] for row in rows})

    holders = kept('layout-packages', [(__file__, '_layout_packages')], _stamps(packages), read)
    return [p for p in packages if p.name in holders]


def settings_layouts(install, package):
    with READING:
        packages = _layout_packages(install)
    return {guid: row for path in [*packages, package] for guid, row in _layouts(path).items()}


def _settings_texts(data, layouts):
    """[(GUID, field, value)] of the texts in the settings of an unpacked package."""
    return kept('sound-settings', [(__file__, '_settings_texts'), (sound_names.__file__, 'Package')],
                [digest(data), digest(json.dumps(layouts, sort_keys=True).encode())],
                lambda: [(guid, field, value) for guid, field, value, _ in sound_names.Package(data).settings(layouts) if value])


def source_install(paths):
    """(game root, bank) of a game with an importable bank: the port's own source files, then the folders and installs of the games."""
    import audio_profiles
    from source_folders import files_below, folders, within
    import universal_tf2port as tf2port
    from miles_v13_import import u32

    profiles = [row for row in audio_profiles.profiles() if row.get('bank_version') == 13]

    def first(banks, row):
        for path in banks:
            with path.open('rb') as stream:
                head = stream.read(8)
            if len(head) == 8 and u32(head, 4) == row['bank_version']:
                return path
        return None

    def bank(root, row):
        return first((p for folder in row['bank_folders'] for p in sorted((root / folder).glob('*.mbnk')) if within(p, root)), row)

    def beside(root, row):
        """A bank anywhere in a folder with files of the game."""
        return first((p for p in files_below(root) if p.suffix.casefold() == '.mbnk'), row) if root.is_dir() else None

    games = tf2port.load_profile()['sources']
    for given in paths:
        places = [folder.resolve() for folder in folders(given)]
        for find, roots in ((bank, [p for place in places for p in (place, *place.parents)]), (beside, places)):
            for root in dict.fromkeys(roots):
                for row in profiles:
                    if root.is_dir() and (found := find(root, row)):
                        return given if len(places) > 1 else root, found
    for row in profiles:
        game = tf2port.find_source(tf2port.load_profile(), row['id']) if row['id'] in games else None
        for find in (bank, beside) if game else ():
            for root in folders(game):
                if found := find(root, row):
                    return game, found
    for row in profiles:
        folder = audio_profiles.default_banks(row['id'])
        for root in Path(folder).resolve().parents if folder else ():
            if found := bank(root, row):
                return root, found
    return None, None


def target_ship(paths):
    """The audio/ship folder of the Season 3 install that owns any of these paths, else the detected one."""
    for path in paths:
        for root in (Path(path).resolve(), *Path(path).resolve().parents):
            ship = root / 'audio/ship'
            if (ship / 'audio.mprj').is_file():
                return ship
    import audio_profiles

    ship = audio_profiles.default_banks(audio_profiles.default_profile()['id'])
    return Path(ship) if ship and (Path(ship) / 'audio.mprj').is_file() else None


def own_banks(ship):
    """Names of the banks in the list of the game itself."""
    path = Path(ship).parents[1] / 'platform/scripts/audio/banks.rson'
    return BANK_NAME.findall(_uncommented(path)) if path.is_file() else []


def source_tag(bank):
    """The letters that mark a name of this source game."""
    import audio_profiles
    from miles_v13_import import u32

    with Path(bank).open('rb') as stream:
        version = u32(stream.read(8), 4)
    return next(row['id'] for row in audio_profiles.profiles() if row.get('bank_version') == version)[:3]


def _status_pairs(install):
    import universal_redeploy as redeploy

    return QUOTED_PAIR.findall(re.sub(r'//[^\n]*', '', redeploy.decoded(packs.status(install))))


def loaded_banks(ship):
    """Banks the install loads: its own bank list plus the lists of its enabled mods."""
    install = Path(ship).parents[1]
    listed = [install / 'platform/scripts/audio/banks.rson']
    switches = install / 'mods/mods.vdf'
    if switches.is_file():
        enabled = {k.casefold() for k, v in _status_pairs(install) if v == '1'}
        for root in packs.entries(install / 'mods').values():
            if not (path := root / 'mod.vdf').is_file():
                continue
            try:
                pairs = QUOTED_PAIR.findall(_uncommented(path))
            except OSError as error:
                print(f'Sounds of mod {path.parent.name} were not checked: {error}', file=sys.stderr)
                continue
            identity = dict((k.casefold(), v) for k, v in pairs).get('id', '')
            if identity.casefold() in enabled:
                listed.append(path.parent / 'scripts/audio/banks.rson')
    names = [n for path in listed if path.is_file() for n in BANK_NAME.findall(_uncommented(path))]
    return [ship / (n + '.mbnk') for n in dict.fromkeys(names) if (ship / (n + '.mbnk')).is_file()]


def footstep_types(game, models, work):
    """Footstep prefixes the AI settings of a source game, packed or as loose files, give to these models."""
    wanted = {Path(name.replace('\\', '/')).stem.casefold() for name in models}
    if not wanted:
        return set()
    import universal_tf2port as tf2port

    parts = tf2port.source_parts(game)
    packages = [archive for part in parts for archive in sorted(part.archives)]
    match = ['--match', '*scripts/aisettings*']
    failed = {}
    owners = {row['file_name'] for row in _inventory(packages, *match, failed=failed)} if packages else set()
    if packages := [p for p in packages if p.name in owners]:
        try:
            _native(['export', *packages, *match, '--out', work])
        except ValueError:
            for package in packages:  # in their order: a later one has the newer file
                try:
                    _native(['export', package, *match, '--out', work])
                except ValueError as error:
                    failed[package] = str(error)
    tell_unread(failed, 'the search for the steps of these models')
    settings = {}
    loose = [base / 'scripts/aisettings' for part in reversed(parts) for base in part.bases]
    for path in (p for folder in (work, *loose) for p in Path(folder).rglob('*.txt')):  # the last one counts
        text = re.sub(r'//[^\n]*', '', path.read_text(encoding='utf-8', errors='replace'))
        settings[path.stem.casefold()] = [(k.casefold(), v) for k, v in SETTING.findall(text)]

    def inherited(name):
        seen = set()
        while name in settings and name not in seen:
            seen.add(name)
            values = dict(settings[name])
            if values.get('footstep_type'):
                return values['footstep_type']
            name = values.get('baseclass', '').casefold()
        return None

    return {
        prefix
        for name, rows in settings.items()
        if any(v.lower().endswith('.mdl') and Path(v.replace('\\', '/')).stem.casefold() in wanted for _, v in rows)
        and (prefix := inherited(name))
    }


def footstep_families(keys):
    """{footstep type: its event keys} of a game."""
    shape = re.compile('(.+?)_(?:' + '|'.join(map(re.escape, _format()['footstep_movements'])) + ')_.+')
    out = {}
    for key in keys:
        if found := shape.fullmatch(key):
            out.setdefault(found[1], set()).add(key)
    return out


def _importable(bank, names):
    """Split names by whether the shared importer can carry the event and everything it calls."""
    from miles_v13_import import called, unsupported

    ready, blocked = [], {}
    for name in sorted(names):
        pending, seen = [name], set()
        try:
            while pending:
                key = pending.pop()
                if key.casefold() in seen:
                    continue
                seen.add(key.casefold())
                event = bank.event(key)
                if reason := unsupported(bank, event):
                    raise ValueError(f'{reason} has no target equivalent')
                pending.extend(called(event))
            ready.append(name)
        except (KeyError, ValueError) as error:
            blocked[name] = str(error)
    return ready, blocked


def _alike(a, b):
    """A worker process compares 2 recordings."""
    from miles_same_sound import alike

    return alike(a, b)


def compare(bank, keys, known, ship, banks, project):
    """(SameSounds, {event key: why the target's event of that name is another sound}). A bank that cannot be read is another."""
    import miles_same_sound

    keys, same = sorted(keys), miles_same_sound.SameSounds(bank, ship, banks, project)

    def heard():
        reasons = _reasons(same, [key for key in keys if key in same.rows], known)
        if same.failed:
            raise _Unsure(reasons)
        return reasons

    try:
        reasons = kept('same-sounds', [(__file__, '_reasons'), (miles_same_sound.__file__, 'SameSounds')],
                       [same.basis(), [[key, known[key]] for key in keys]], heard)
    except _Unsure as unsure:
        reasons = unsure.args[0]
    return same, {key: reason for key in keys if (reason := reasons.get(key, 'bank not readable'))}


class _Unsure(Exception):
    """A comparison that could not read every file. Its answers hold for this time only."""


def _reasons(same, keys, known):
    """{event key: SameSounds.why() of it}, on all cores."""
    from concurrent.futures import ThreadPoolExecutor
    from concurrent.futures.process import BrokenProcessPool

    import miles_same_sound
    from resource_model.concurrency import available_workers, discard_pool, process_pool

    workers, broken = available_workers(), []
    processes, shared = process_pool(workers)
    with nullcontext() if shared else processes, ThreadPoolExecutor(workers) as pool:

        def alike(a, b):
            if not broken:
                try:
                    return processes.submit(_alike, a, b).result()
                except BrokenProcessPool:
                    # A decoder ended its worker. Every recording still waiting gets a process of its own.
                    broken.append(processes)
            return miles_same_sound.alike(a, b, isolated=True)

        same.alike = alike
        reasons = dict(zip(keys, pool.map(lambda key: same.why(known[key]), keys)))
    if broken:
        discard_pool(broken[0])
    return reasons


def _export(out, bank, names, ship, bank_name, *, stock_project=None, **options):
    """export_map_events. A package that was made before from the same is put together from what was kept of it and
    from the recordings the game has installed, which are too large to keep twice."""
    import miles_v13_import

    out, ship, made = Path(out), Path(ship), []

    def package():
        made.append(miles_v13_import.export_map_events(bank, names, ship, bank_name, out, stock_project=stock_project, **options))
        files = {}
        for path in sorted(p for p in out.rglob('*') if p.is_file()):
            large = path.suffix.casefold() == '.mstr'
            files[path.relative_to(out).as_posix()] = _hash(path) if large else path.read_bytes()
        return files

    from bank_states import ranges
    from reaudition_legacy_export import open_sources

    game, profiles = ship.resolve().parents[1], rut_paths.ROOT / 'formats/profiles/formats'
    streams = [path for pair in open_sources(bank)[0].patches for path in (pair.base, pair.localized) if path]
    libraries = [path for name in ('gamesdk.dll', 'mileswin64.dll', 'binkawin64.dll') if (path := game / name).is_file()]
    texts = [Path(stock_project or ship / 'audio.mprj'), game / 'platform/scripts/audio/banks.rson',
             Path(miles_v13_import.__file__).with_name('Install-S3AudioMod.ps1'), *sorted(profiles.glob('*.json'))]
    # The new bank takes state numbers that no other one has, and it plays events of some of them.
    numbers = sorted((name, *row) for name, row in ranges(ship).items() if name.casefold() != bank_name.casefold())
    stock, aliases = ({key: [*row[:2], sorted(row[2])] for key, row in (options.get(kind) or {}).items()} for kind in ('stock', 'aliases'))
    others = sorted({'general', *(row[0] for rows in (stock, aliases) for row in rows.values())})
    files = kept('sound-package', [(miles_v13_import.__file__, 'export_map_events')], [
        names, bank_name, {**options, 'stock': stock, 'aliases': aliases}, list(stock), list(aliases),
        [stamp(path) for path in (bank, *streams, *libraries, *(ship / f'{name}.mbnk' for name in others))], numbers,
        [[path.name, digest(path.read_bytes())] for path in texts if path.is_file()]], package)
    if made:
        return
    with rut_scratch.TemporaryDirectory(dir=out.parent) as temp:
        staging = Path(temp) / 'package'
        for name, content in files.items():
            path = staging / name
            path.parent.mkdir(parents=True, exist_ok=True)
            if isinstance(content, bytes):
                path.write_bytes(content)
            elif not (ship / path.name).is_file() or _hash(ship / path.name, path) != content:
                break
        else:
            if out.is_dir():
                out.rmdir()
            rut_scratch.publish(staging, out)
            return
    package()


def _hash(path, copy=None):
    """The hash of a file, which is copied on the way."""
    found = sha256()
    with Path(path).open('rb') as file, open(copy or os.devnull, 'wb') as target:
        while block := file.read(1 << 24):
            found.update(block)
            target.write(block)
    return found.hexdigest()


class Ahead:
    """What a delivery worked out while the port still converts. The delivery of the finished port uses what is still true."""

    def __init__(self):
        self.asked = self.compared = self.package = None

    def compare(self, bank, keys, *of):
        asked = str(bank.path), *map(str, of[1:])
        if self.compared is None or self.asked != asked or not keys <= self.compared[0]:
            self.asked, self.compared = asked, (set(keys), *compare(bank, keys, *of))
        _, same, differs = self.compared
        return same, {key: differs[key] for key in sorted(keys) if key in differs}

    def export(self, out, *args, **options):
        """export_map_events, or its earlier result when the same is asked for again."""
        if self.package and self.package[1:] == (args, options) and self.package[0].is_dir():
            shutil.move(self.package[0], out)
        else:
            _export(out, *args, **options)
        self.package = Path(out), args, options


def _everything_called(bank, names, known):
    """The keys of these source events and of all they play and stop."""
    from miles_v13_import import called

    seen, pending = set(), list(names)
    while pending:
        key = event_key(pending.pop())
        if key not in seen and key in known:
            seen.add(key)
            pending.extend(called(bank.event(known[key])))
    return seen


def _rename_packages(packages, rows, names, steps, spared, fields, origin, install, work, place):
    """Say the new names in packages. rows: {sound event row of a sequence: the new row}. Returns what changed."""
    kinds = {}
    for row in _inventory(packages) if packages else ():
        kinds.setdefault(Path(row['file_name']).name, set()).add(row['type'])
    packages = [p for p in packages if (rows and 'aseq' in kinds.get(p.name, ())) or 'stgs' in kinds.get(p.name, ())]
    unpack(packages, work)
    same = {}  # The server has the packages of the client: the same content is changed once.
    for package in packages:
        with _flat(package, work).open('rb') as file:
            same.setdefault(file_digest(file, 'sha256').digest(), []).append(package)
    changed, found = {}, set()
    for group in same.values():
        data, count = bytearray(unpacked(group[0], work)), 0
        content = sound_names.Package(data)
        for _, start, end in content.sequences() if rows else ():
            for at, stride, *_ in sequence_rows(memoryview(data)[start:end].toreadonly()):
                old = bytes(data[start + at : start + at + stride])
                if old in rows:
                    data[start + at : start + at + stride] = rows[old]
                    found.add(old)
                    count += 1
        if any('stgs' in kinds[p.name] for p in group):
            for guid, field, value, at in list(content.settings(settings_layouts(install, group[0]))):
                new = (steps if field.casefold() == 'footstep_type' else names).get(event_key(value))
                if new and field in fields and guid not in spared and origin().of_name(value):
                    if len(new.encode()) != len(value.encode()):
                        raise ValueError(f'{group[0].name} has no room for the sound name {new}')
                    data[at : at + len(new)] = new.encode()
                    count += 1
        for package in group if count else ():
            changed[str(sound_names.save(place(package), data))] = count
    if rows.keys() - found:
        raise ValueError(f'{len(rows.keys() - found)} sound events of the animations were not found in their packages')
    return changed


def deliver(name, out, *, target, sources=(), sequences=(), models=(), scripts=(), packages=(), supplied=(), apply=True, events=(),
            banks=None, project=None, renames=None, copies=None, ahead=None):
    """Export the sounds one port asks for and the target lacks to `out`. `supplied` are banks the port already ships.

    events: more source events to bring. banks: the target's banks to look in, default all it loads. project: used for
    the target's audio.mprj. The target's event is used when it is the same sound. A name that is another sound there gets a
    new name, which the sequences, the scripts and the packages of the port then say. Files of the game itself are only read.
    copies: a folder for the changed files instead. renames: source event -> a new name of the caller's choice, which its
    scripts say already. ahead: the Ahead of an earlier delivery with the same games.
    """
    from miles_v13_import import LegacyBank, called
    from universal_map_audio_names import miles_inventory

    ahead = ahead or Ahead()
    report = dict(schema='resource-port-sounds-v1', status='complete', requested=0, exported=[], unresolved=[])
    with rut_scratch.TemporaryDirectory() as temp, file_threads() as early:
        temp = Path(temp)
        extracted, packed_models, settings_packs = package_content(packages, temp / 'flat')
        rows, walks, typed = [], False, set()  # rows: (GUID, row, room, name) of the sound events in the sequences
        for data, guid in [*((Path(p).read_bytes(), None) for p in sequences), *extracted]:
            typed |= sounds_by_type(data)
            for at, stride, room, text in sequence_rows(data):
                walks |= not text
                if text:
                    rows.append((guid, data[at : at + stride], room, text))
        explicit = {event_key(old): (old, new) for old, new in (renames or {}).items()}
        if not rows and not explicit and not walks and not typed and not scripts and not events and not settings_packs:
            return dict(report, status='not-applicable')
        ship = target_ship(target)
        if ship is None:
            return dict(
                report,
                status='unavailable',
                requested=len({row[3] for row in rows} | set(events)),
                reason='No Season 3 install with audio/ship was found.',
            )
        install = Path(ship).parents[1]
        bank_name = re.sub(r'[^a-z0-9_]+', '_', name.casefold()).strip('_') + '_audio'
        banks = [p for p in (loaded_banks(ship) if banks is None else banks) if p.stem.casefold() != bank_name]
        own, unread = {n.casefold() for n in own_banks(ship)} or {p.stem.casefold() for p in banks}, {}
        inventory = miles_inventory(rut_paths.HOST, [*banks, *supplied], unread)
        present = {event_key(event): (Path(owner).stem, event) for owner, event in inventory}
        # Without the sounds of the game itself, or of the port, every new name would be a guess.
        if needed := [f'{path}: {cause}' for path, cause in unread.items() if path.stem.casefold() in own or path in set(map(Path, supplied))]:
            raise ValueError('Sound bank not read: ' + '; '.join(needed))
        if unread:
            tell_unread(unread, 'the comparison with the sounds of other mods')
            report['unread'] = [f'{path}: {cause}' for path, cause in unread.items()]
        game, bank_path = source_install(sources)
        bank = LegacyBank(bank_path) if bank_path else None
        known = {event_key(event): event for event in bank.events} if bank else {}
        for old, new in explicit.values():
            if event_key(new) in present or event_key(new) in known:
                raise ValueError(f'The new sound name {new} is in use')
        families = footstep_families(known)
        for start, keys in families.items():
            keys.update(key for text in typed if (key := f'{start}_{event_key(text)}') in known)
        names = sound_names.new_names(
            known.values(), {key for key, (owner, _) in present.items() if owner.casefold() in own}, source_tag(bank_path), families,
        ) if bank else {}
        new_steps = {start: names[k := min(keys)][: len(names[k]) - len(k) + len(start)] for start, keys in families.items()}
        # A port that was made before says the new names already.
        back = {event_key(new): key for key, new in names.items()}
        back_steps = {event_key(new): start for start, new in new_steps.items()}
        # Which names a family has besides its steps depends on the animations of the port. One that another port gave stays.
        for event in events:
            key = event_key(event)
            for new, start in back_steps.items():
                old = start + key[len(new):]
                if key.startswith(new + '_') and old in known and key not in back and key not in known:
                    names[old], back[key] = event, old

        # Three slow readings that do not need each other: the texts of both games and the list of the game's own assets.
        if bank and (rows or settings_packs):
            early.submit(stock_guids, install)
        texts_of = [early.submit(sound_names.game_texts, *of) for of in ((game, None), (install, install / 'platform/scripts'))
                    ] if bank and (scripts or settings_packs) else None

        @lru_cache(maxsize=None)
        def origin():
            if texts_of is None:
                return sound_names.Origin(sound_names.game_texts(game, None), sound_names.game_texts(install, install / 'platform/scripts'))
            return sound_names.Origin(*(text.result() for text in texts_of))

        def games():
            return [origin().source, origin().target]

        is_sound = sound_names.Sounds(known.keys() | present.keys(), games)
        values = {}
        inside = lambda path, folder: Path(path).resolve().is_relative_to(Path(folder).resolve())  # noqa: E731
        inputs = [p for p in map(Path, scripts) if p.is_dir()]

        def place(path):
            if copies is None:
                return path
            base = next((folder for folder in inputs if inside(path, folder)), path.parent)
            return Path(copies) / base.name / path.relative_to(base)

        ported = [p for p in scripts if not inside(p, install) or inside(p, install / 'mods')]
        settings = [
            row for package in settings_packs
            for row in _settings_texts(unpacked(package, temp / 'flat'), settings_layouts(install, package))
        ]
        for field, value in {row[1:] for row in settings}:
            values.setdefault(field, set()).add(event_key(value))
        asking = {field for field, keys in values.items() if field.casefold() == 'footstep_type'
                  or not (known.keys().isdisjoint(keys) and back.keys().isdisjoint(keys))
                  and is_sound.field(field.casefold(), {back.get(key, key) for key in keys})}
        settings = [row for row in settings if row[1] in asking]
        spared = {int(guid, 16) for guid in stock_guids(install)} if settings else set()

        # Everything the port asks for, by event key.
        wanted = {event_key(text): text for *_, text in rows}
        wanted.update((event_key(event), event) for event in events)
        said = [n for path in sound_names.text_files(scripts) for n in QUOTED.findall(sound_names._text(path))]
        said += [value for _, field, value in settings if field.casefold() != 'footstep_type']
        wanted.update((key, n) for n in said if (key := event_key(n)) in known or key in back)
        # A name with a part that only the running game knows: every sound of the source game that fits can be asked for.
        fitting, between = sound_names.joined_names(scripts, known)
        wanted.update((key, known[key]) for key in fitting if key not in wanted)
        # The port also plays what the game's own tables, functions and models say for it. Those files keep their names.
        if scripts and bank:
            through, files, named, absent = sound_references.followed(scripts, *games())
            played = sound_references.model_sounds(named - {sound_references._model(m) for m in packed_models}, stock_packages(install))
            heard_there = {event_key(text): text for text in played}
            through.update(heard_there)
            indirect = {key: n for key, n in through.items() if key in known and key not in wanted}
            wanted.update(indirect)
            wanted.update((key, n) for key, n in heard_there.items() if key not in known and key not in back and key not in present)
            report.update(indirect=sorted(known[key] for key in indirect), followed=sorted(files), absent_tables=sorted(absent))
        steps = {event_key(m[2]) for path in sound_names.text_files(ported) for m in STEPS.finditer(sound_names._text(path))}
        steps |= {event_key(value) for guid, field, value in settings if field.casefold() == 'footstep_type' and guid not in spared}
        prefixes = set()
        if (walks or typed) and bank:
            roots = dict.fromkeys([game, *(root for root in sources if Path(root).is_dir())])
            prefixes = {event_key(p) for at, root in enumerate(roots)
                        for p in footstep_types(root, {*models, *packed_models}, temp / f'settings-{at}')}
        wanted.update((key, key) for p in prefixes | steps for key in families.get(back_steps.get(p, p), ()))
        wanted.update((key, old) for key, (old, _) in explicit.items())
        forced = {back[key] for key in wanted if key in back and key not in known}
        wanted = {back.get(key, key) if key not in known else key: text for key, text in wanted.items()}

        ready, blocked, differs, kept, joined = [], {}, {}, [], set()
        new, stock, aliases, new_types = {}, {}, {}, {}
        lost = [text for key, text in wanted.items() if key not in known and key not in present]
        sounds = known.keys() | present.keys()
        lost += [text for text in typed if not any(f'{p}_{event_key(text)}' in sounds for p in prefixes | steps)]
        if bank:
            importable, blocked = _importable(bank, {known[key] for key in wanted if key in known})
            asked = {event_key(event) for event in importable}
            carried = {event_key(event) for owner, event in inventory if Path(owner).stem in {Path(p).stem for p in supplied}}
            compared = (_everything_called(bank, asked, known) & present.keys()) - explicit.keys() - carried
            same, differs = ahead.compare(bank, compared, known, ship, [*banks, *supplied], project)

            # A name that is another sound in the target only has to change where it means the sound of the source game.
            meant = {event_key(event) for event in events} | explicit.keys() | forced
            meant |= {event_key(v) for guid, _, v in settings if event_key(v) in differs and guid not in spared and origin().of_name(v)}
            texts, types, joined = sound_names.text_names(ported, {key: key in differs for key in known}, origin, is_sound)
            meant |= {key for key, ours in texts.items() if ours}
            if ported:
                there = known.keys() | present.keys() | back.keys() | explicit.keys()
                report['unknown'] = sound_names.unknown(ported, there, origin().said, is_sound)
            in_sequences = {}
            for guid, _, _, text in rows:
                in_sequences.setdefault(event_key(text), set()).add(guid)
            for key in in_sequences.keys() & differs.keys() - meant:
                if None in in_sequences[key] or in_sequences[key] - stock_guids(install):
                    meant.add(key)
            types = {event_key(p) for p in types}
            types |= {event_key(v) for guid, field, v in settings
                      if field.casefold() == 'footstep_type' and guid not in spared and origin().of_name(v)}
            new_types = {p: new_steps[p] for p in types & families.keys() if families[p] & differs.keys()}
            new_types.update((back_steps[p], new_steps[back_steps[p]]) for p in steps & back_steps.keys())
            families_there = footstep_families(present)
            walked = {key for p in new_types for key in families[p]}
            kept = sorted(known[key] for key in asked & differs.keys() - meant - walked)

            # What goes into the bank: all that is asked for and what it plays and stops, except what the target has.
            pending, seen = sorted(asked - {event_key(n) for n in kept}), set()
            while pending:
                key = pending.pop()
                if key in seen:
                    continue
                seen.add(key)
                if key in explicit:
                    new[key] = explicit[key][1]
                elif key in differs or key in forced or key in walked and key not in present:
                    new[key] = names[key]
                elif key in present:
                    stock[key] = present[key]
                    continue
                if key not in explicit and event_key(new.get(key, '')) in present:
                    stock[key] = present[event_key(new[key])]  # a bank this port needs has brought it
                    continue
                ready.append(known[key])
                pending.extend(event_key(n) for n in called(bank.event(known[key])))
            for p in new_types:
                for key in families[p] | families_there.get(p, set()):
                    alias = new_types[p] + present[key][1][len(p):] if key in present else ''
                    if alias and key not in new and event_key(alias) not in present:
                        aliases[alias] = present[key]
            heard = lambda row: (*row, same.inputs(row[1]) if event_key(row[1]) in same.rows else ())  # noqa: E731
            stock = {known[key]: heard(row) for key, row in stock.items()}
            aliases = {alias: heard(row) for alias, row in aliases.items()}
        report.update(
            requested=len(wanted),
            source_bank=str(bank_path) if bank_path else None,
            footstep_types=sorted(prefixes | new_types.keys()),
            stock=sorted(known[k] for k in wanted if k in known and k in present and k not in differs and k not in new),
            missing=len(ready),
            blocked=blocked,
            renamed={known[key]: text for key, text in sorted(new.items())},
            differs={known[key]: reason for key, reason in sorted(differs.items())},
            kept=kept,
            joined=sorted(set(joined) - between),
            unresolved=sorted(lost),
        )
        ready.sort()
        if apply and (ready or aliases):
            Path(out).parent.mkdir(parents=True, exist_ok=True)
            ahead.export(Path(out), bank_path, ready, ship, bank_name, stock_project=project, stock=stock, aliases=aliases,
                         renames={known[key]: text for key, text in new.items()})
            import mod_banks

            for path in Path(out).glob('mods/*/' + mod_banks.LIST):
                mod_banks.write_lists(path.parents[2], bank_name, (mod_banks.SHARED_LIST,))
            report.update(output=str(out), bank=bank_name)
        if apply and (new or new_types):
            spoken = {key: text for key, text in new.items() if key not in explicit}
            changed = sound_names.rename_texts(ported, spoken, new_types, origin, is_sound, place) if spoken or new_types else {}
            swaps = {}  # row -> the row with the new name
            for guid, row, room, text in rows:
                if (text_new := new.get(event_key(text))) and not (guid and guid in stock_guids(install)):
                    if len(text_new.encode()) >= room:
                        raise ValueError(f'The sound name {text_new} is too long for an animation')
                    swaps[row] = row[:12] + text_new.encode().ljust(room, b'\0') + row[12 + room :]
            for path in map(Path, sequences):
                data = path.read_bytes()
                fixed = bytearray(data)
                for at, stride, *_ in sequence_rows(data):
                    fixed[at : at + stride] = swaps.get(data[at : at + stride], data[at : at + stride])
                if fixed != data:
                    changed[str(sound_names.save(place(path), fixed))] = 1
            # The server has the same packages in a folder of its own.
            files = {p for path in map(Path, packages) for p in (
                path.parent.parent.rglob('*.rpak') if path.parent.parent.name.casefold() == 'paks' else [path])}
            files = {p for p in files if not inside(p, install) or inside(p, install / 'mods')}
            if packages:
                fields = {field for _, field, _ in settings}
                changed.update(_rename_packages(
                    sorted(files), swaps, new, new_types, spared, fields, origin, install, temp / 'flat', place))
            report['changed'] = changed
        report['exported' if apply else 'available'] = ready
    return report


def deliver_or_warn(*args, **options):
    """deliver() for a port that is otherwise complete: a sound problem is reported, never hidden."""
    try:
        return deliver(*args, **options)
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        return dict(schema='resource-port-sounds-v1', status='unavailable', reason=f'{type(error).__name__}: {error}')


def messages(report):
    """Plain lines for a port log: (is warning, text)."""
    if report['status'] == 'unavailable':
        return [(True, 'Sounds of this port were not brought across. ' + report['reason'])]
    rows = []
    if report.get('exported'):
        text = f"{len(report['exported'])} missing sounds exported from the source game to {report['output']}."
        rows.append((False, text))
    if report.get('blocked'):
        reasons = {}
        for name, reason in report['blocked'].items():
            reasons.setdefault(reason, []).append(name)
        for reason, names in reasons.items():
            rows.append((True, f'{len(names)} sounds could not be converted, {reason}: ' + ', '.join(names)))
    if report.get('available'):
        text = f"{len(report['available'])} sounds are missing and can be exported from the source game."
        rows.append((True, text))
    if report.get('renamed'):
        rows.append((False, f"{len(report['renamed'])} sounds have a name Season 3 uses for another sound. They have a new name, "
                     'also in the files of this port.'))
    if report.get('joined'):
        rows.append((True, 'Scripts put these sound names together while the game runs, so they were not checked: '
                     + ', '.join(report['joined'])))
    if report.get('absent_tables'):
        rows.append((True, 'Season 3 and this port do not have these impact tables, so their sounds cannot play: '
                     + ', '.join(report['absent_tables'])))
    if report.get('unknown'):
        rows.append((True, f"{len(report['unknown'])} sounds that the ported files name do not exist: " + ', '.join(sorted(report['unknown']))))
    if report.get('unresolved'):
        rows.append((True, f"{len(report['unresolved'])} sounds are in neither game's banks: "
                     + ', '.join(report['unresolved'])))
    return rows

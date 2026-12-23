"""Bring across the sounds that ported animations and scripts ask for.

A port keeps its source animation events, so every sound they name has to exist
in the target game. This module reads the names from the ported data, removes the
ones the target's Miles banks already define, and exports the rest from the source
game's own bank as an installable audio mod. Names found in neither game are
reported. Nothing here names a sound: the event types and the footstep name format
are engine format data (sound_events.json), and the footstep prefix of a model comes
from the source game's AI settings.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)

import csv
from functools import lru_cache
import json
import re
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
AUDIO = rut_paths.ROOT / 'modules/ReAudition/audio_authoring'
MAP_SCRIPTS = rut_paths.ROOT / 'modules/ReBuild/scripts'
for folder in (AUDIO, MAP_SCRIPTS, rut_paths.ROOT):
    if str(folder) not in sys.path:
        sys.path.append(str(folder))

SCRIPT_SUFFIXES = {'.nut', '.gnut', '.txt'}
QUOTED = re.compile(r'"([^"\r\n]+)"')
SETTING = re.compile(r'^\s*"?([A-Za-z0-9_]+)"?\s+"([^"\r\n]*)"', re.M)


QUOTED_PAIR = re.compile(r'"([^"\r\n]+)"[ \t]+"([^"\r\n]*)"')
BANK_NAME = re.compile(r'\bname\s*:\s*"([^"\r\n]+)"')


def _uncommented(path):
    return re.sub(r'//[^\n]*', '', path.read_text(encoding='utf-8-sig', errors='replace'))


@lru_cache(maxsize=None)
def _format():
    return json.loads((HERE / 'sound_events.json').read_text(encoding='utf-8'))


def event_key(name):
    """The spelling the engine looks an event up by."""
    return name.strip().replace('.', '_').casefold()


def sequence_sounds(data):
    """(sound names, uses footsteps) of one Season 3 rseq."""
    from resource_model.animations import Reader, _name, studio

    reader = Reader(data)
    count, at = reader.unpack('<ii', 24)
    stride, size = studio('seqdesc_event_stride', 7), studio('seqdesc_event_name_size', 7)
    reader.range(at, count * stride)
    named, footstep = _format()['named'], _format()['footstep']
    names, steps = set(), False
    for index in range(count):
        row = at + index * stride
        _, number, _ = reader.unpack('<fii', row)
        kind = _name(reader, row, 12 + size)
        option = bytes(reader.slice(row + 12, size)).split(b'\0', 1)[0].decode('utf-8', 'replace').strip()
        if kind in named or (not kind and number in named.values()):
            if option:
                names.add(option)
        elif kind in footstep or (not kind and number in footstep.values()):
            if option:
                names.add(option)
            else:
                steps = True
    return names, steps


def script_sounds(folders, known):
    """Quoted names in scripts and settings that are events of the source bank."""
    found = {}
    for folder in folders:
        for path in Path(folder).rglob('*'):
            if path.suffix.lower() in SCRIPT_SUFFIXES and path.is_file():
                for name in QUOTED.findall(path.read_text(encoding='utf-8', errors='replace')):
                    if event_key(name) in known:
                        found.setdefault(event_key(name), name)
    return set(found.values())


def _native(args):
    from modules.RePort.porting.research_argv import command
    from universal_pipeline import configured_timeout

    with tempfile.TemporaryDirectory() as work:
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


def _inventory(files, *filters):
    text = _native(['list', *files, *filters, '--format', 'csv']).decode('utf-8-sig')
    return list(csv.DictReader(text.splitlines()))


def package_content(packages, work):
    """Extracted rseq files and model names of target packages."""
    packages = [Path(p) for p in packages]
    if not packages:
        return [], set()
    rows = _inventory(packages)
    models = {row['asset_name'] for row in rows if row['type'].startswith('mdl')}
    owners = {row['file_name'] for row in rows if row['type'] == 'aseq'}
    # Packages may own different versions of the same GUID, and each one's sounds count: read them 1 at a time.
    for index, package in enumerate(p for p in packages if p.name in owners):
        _native(
            ['export', package, '--type', 'aseq', '--no-auto-dependencies', '--out', Path(work) / str(index)]
        )
    return sorted(Path(work).rglob('*.rseq')), models


def source_install(paths):
    """(game root, bank) of a game with an importable bank: the port's own source files, then installed games."""
    import audio_profiles
    from miles_v13_import import u32

    profiles = [row for row in audio_profiles.profiles() if row.get('bank_version') == 13]

    def bank(root, row):
        for folder in row['bank_folders']:
            for path in sorted((root / folder).glob('*.mbnk')):
                with path.open('rb') as stream:
                    head = stream.read(8)
                if len(head) == 8 and u32(head, 4) == row['bank_version']:
                    return path
        return None

    roots = dict.fromkeys(p for path in paths for p in (Path(path).resolve(), *Path(path).resolve().parents))
    for root in roots:
        for row in profiles:
            if root.is_dir() and (found := bank(root, row)):
                return root, found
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


def loaded_banks(ship):
    """Banks the install loads: its own bank list plus the lists of its enabled mods."""
    install = Path(ship).parents[1]
    listed = [install / 'platform/scripts/audio/banks.rson']
    switches = install / 'mods/mods.vdf'
    if switches.is_file():
        enabled = {k.casefold() for k, v in QUOTED_PAIR.findall(_uncommented(switches)) if v == '1'}
        for path in sorted((install / 'mods').glob('*/mod.vdf')):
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
    """Footstep prefixes the source game's AI settings give to these models."""
    wanted = {Path(name.replace('\\', '/')).stem.casefold() for name in models}
    packages = sorted((Path(game) / 'vpk').glob('*_dir.vpk'))
    if not wanted or not packages:
        return set()
    match = ['--match', '*scripts/aisettings*']
    owners = {row['file_name'] for row in _inventory(packages, *match)}
    packages = [p for p in packages if p.name in owners]
    if not packages:
        return set()
    _native(['export', *packages, *match, '--out', work])
    settings = {}
    for path in Path(work).rglob('*.txt'):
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


def footstep_events(prefixes, known):
    """Every surface event of these prefixes that the source bank defines."""
    if not prefixes:
        return set()
    shape = re.compile(
        '(?:' + '|'.join(re.escape(event_key(p)) for p in sorted(prefixes)) + ')_(?:'
        + '|'.join(map(re.escape, _format()['footstep_movements'])) + ')_.+'
    )
    return {name for name in known if shape.fullmatch(name)}


def _importable(bank, names):
    """Split names by whether the shared importer can carry the event and everything it calls."""
    from reaudition_legacy_export import localized_sources

    ready, blocked = [], {}
    localized = localized_sources(bank.data)
    for name in sorted(names):
        pending, seen = [name], set()
        bank.sources = set()
        try:
            while pending:
                key = pending.pop()
                if key.casefold() in seen:
                    continue
                seen.add(key.casefold())
                for action in bank.event(key)['actions']:
                    if 'childEvent' in action:
                        pending.append(action['childEvent'])
                    elif action.get('action') == 'stop':
                        pending.append(action['target'].rsplit('/', 1)[-1])
                    elif action.get('action') not in (None, 'stop_bus', 'marker'):
                        raise ValueError(f"action {action['action']} has no target equivalent")
            if any(source.casefold() in localized for source in bank.sources):
                raise ValueError('its voice recording is stored per language, which the v13 importer cannot read')
            ready.append(name)
        except (KeyError, ValueError) as error:
            blocked[name] = str(error)
    return ready, blocked


def deliver(name, out, *, target, sources=(), sequences=(), models=(), scripts=(), packages=(), supplied=(), apply=True):
    """Export the missing sounds of one port to `out`. `supplied` are banks the port already ships."""
    from miles_v13_import import LegacyBank, export_map_events
    from universal_map_audio_names import miles_inventory

    report = dict(schema='resource-port-sounds-v1', status='complete', requested=0, exported=[], unresolved=[])
    with tempfile.TemporaryDirectory() as temp:
        extracted, packed_models = package_content(packages, Path(temp) / 'sequences')
        requested, steps = set(), False
        for path in [*sequences, *extracted]:
            names, walks = sequence_sounds(Path(path).read_bytes())
            requested |= names
            steps |= walks
        if not requested and not steps and not scripts:
            return dict(report, status='not-applicable')
        ship = target_ship(target)
        if ship is None:
            return dict(
                report,
                status='unavailable',
                requested=len(requested),
                reason='No Season 3 install with audio/ship was found.',
            )
        bank_name = re.sub(r'[^a-z0-9_]+', '_', name.casefold()).strip('_') + '_audio'
        banks = [p for p in loaded_banks(ship) if p.stem.casefold() != bank_name]
        present = {event_key(event) for _, event in miles_inventory(rut_paths.HOST, [*banks, *supplied])}
        game, bank_path = source_install(sources)
        bank = LegacyBank(bank_path) if bank_path else None
        known = {event_key(event): event for event in bank.events} if bank else {}
        requested |= script_sounds(scripts, known)
        prefixes = set()
        if steps and bank:
            prefixes = footstep_types(game, {*models, *packed_models}, Path(temp) / 'settings')
        wanted = {event_key(n): n for n in requested}
        wanted.update((n, n) for n in footstep_events(prefixes, known))
        missing = {key: text for key, text in wanted.items() if key not in present}
        ready, blocked = _importable(bank, {known[k] for k in missing if k in known}) if bank else ([], {})
        report.update(
            requested=len(wanted),
            source_bank=str(bank_path) if bank_path else None,
            footstep_types=sorted(prefixes),
            missing=len(missing),
            blocked=blocked,
            unresolved=sorted(text for key, text in missing.items() if key not in known),
        )
        if ready and apply:
            Path(out).parent.mkdir(parents=True, exist_ok=True)
            export_map_events(bank_path, ready, ship, bank_name, Path(out))
            report.update(output=str(out), bank=bank_name)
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
    if report.get('unresolved'):
        rows.append((True, f"{len(report['unresolved'])} sounds are in neither game's banks: "
                     + ', '.join(report['unresolved'])))
    return rows

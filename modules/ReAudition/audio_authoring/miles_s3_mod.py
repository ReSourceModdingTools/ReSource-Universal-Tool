"""Export an installable audio package for the S3 DEVSDK build."""

import ctypes as c
import functools
from hashlib import sha256
import itertools
import json
import math
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import time
from uuid import uuid4

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_job_log  # noqa: E402

import audio_profiles
import rut_scratch
from universal_mod_files import add_start_functions
from miles_v40_pack import build_project, checked_name

BINK_PROFILE = (Path(__file__).resolve().parents[3] / 'formats/profiles/formats/bink-audio.json')


def sdk_mod_id(bank):
    # Period-prefixed letters encode digits without colliding with valid bank names.
    suffix = ''.join('.' + chr(ord('a') + int(char)) if char.isdigit() else char for char in bank)
    return 'ReSource.Audio.' + suffix


def file_hash(path):
    with path.open('rb') as file:
        return sha256(file.read()).hexdigest()


def _pe_image(path):
    """Export table and RVA reader of a PE file, read from disk (no code runs)."""
    data = Path(path).read_bytes()
    if len(data) < 0x40 or data[:2] != b'MZ':
        raise ValueError(f'{Path(path).name} is not a Windows DLL.')
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    if data[pe : pe + 4] != b'PE\0\0':
        raise ValueError(f'{Path(path).name} is not a Windows DLL.')
    count, optional = struct.unpack_from('<H', data, pe + 6)[0], struct.unpack_from('<H', data, pe + 20)[0]
    magic = struct.unpack_from('<H', data, pe + 24)[0]
    directories = pe + 24 + (112 if magic == 0x20B else 96)
    sections = [struct.unpack_from('<IIII', data, pe + 24 + optional + 40 * i + 8) for i in range(count)]

    def offset(rva):
        for size, address, raw_size, raw in sections:
            if address <= rva < address + max(size, raw_size):
                return rva - address + raw
        raise ValueError(f'{Path(path).name} has an export outside its sections.')

    def read(rva, size):
        start = offset(rva)
        return data[start : start + size]

    exports = {}
    export_rva = struct.unpack_from('<I', data, directories)[0]
    if export_rva:
        base = offset(export_rva)
        names, functions, name_table, ordinals = struct.unpack_from('<I', data, base + 24)[0], *struct.unpack_from(
            '<III', data, base + 28
        )
        for i in range(names):
            start = offset(struct.unpack_from('<I', data, offset(name_table) + 4 * i)[0])
            name = data[start : data.index(b'\0', start)].decode('ascii', 'replace')
            ordinal = struct.unpack_from('<H', data, offset(ordinals) + 2 * i)[0]
            exports[name] = struct.unpack_from('<I', data, offset(functions) + 4 * ordinal)[0]
    return exports, read


def library_version(path, loaded=None):
    """The DLL's own version: Miles' exported version query when loaded, else its VERSIONINFO file version."""
    query = getattr(loaded, 'MilesGetVersionString', None) if loaded is not None else None
    if query is not None:
        query.restype, query.argtypes = c.c_char_p, ()
        found = query()
        if found:
            return found.decode('ascii', 'replace')
    text = str(Path(path))
    if os.name == 'nt':
        version = c.WinDLL('version', winmode=0x800)
        size = version.GetFileVersionInfoSizeW(text, None)
        block = c.create_string_buffer(size) if size else None
        value, length = c.c_void_p(), c.c_uint32()
        if (
            block
            and version.GetFileVersionInfoW(text, 0, size, block)
            and version.VerQueryValueW(block, '\\', c.byref(value), c.byref(length))
            and length.value >= 52
        ):
            high, low = struct.unpack_from('<II', c.string_at(value.value, 52), 8)
            return f'{high >> 16}.{high & 0xffff}.{low >> 16}.{low & 0xffff}'
    return 'not stated in the file'


def require_exports(path, names, role):
    """Accept any build of a library that exports every function ReAudition calls."""
    exports, _ = _pe_image(path)
    missing = [name for name in names if name not in exports]
    if missing:
        raise ValueError(
            f'{role} {Path(path).name} (version {library_version(path)}) does not provide '
            f'{", ".join(missing)}, which ReAudition calls.'
        )


def library_function(library, path, name, role='Miles'):
    """ctypes export lookup that names the found version when the export is absent."""
    try:
        return getattr(library, name)
    except AttributeError:
        raise ValueError(
            f'{role} {Path(path).name} (version {library_version(path, library)}) does not provide '
            f'{name}, which ReAudition calls.'
        ) from None


MILES_RUNTIME_PROFILE = BINK_PROFILE.with_name('miles-runtime.json')


def miles_runtime(library, path, feature='Live preview'):
    """Build-internal rows of the loaded Miles DLL, from miles-runtime.json by the DLL's own version."""
    version = library_version(path, library)
    profile = json.loads(MILES_RUNTIME_PROFILE.read_text(encoding='utf-8'))
    for row in profile['builds']:
        if row['version'] == version:
            return {key: int(value, 16) for key, value in row.items() if key in profile['fields']}
    raise ValueError(
        f'{feature} reads internal rows of the Miles runtime. Miles {Path(path).name} is version '
        f'{version}, which has no entry in formats/profiles/formats/miles-runtime.json.'
    )


def _version_key(text):
    return tuple(int(part) for part in str(text).split('.')[:4] if part.isdigit())


def bink_decoder(path):
    """Decoder-table RVA and ABI name of a Bink Audio driver, from its export and bink-audio.json."""
    exports, read = _pe_image(path)
    version = library_version(path)
    name = Path(path).name
    entry = exports.get('MilesDriverRegisterBinkAudio')
    if entry is None:
        raise ValueError(
            f'Bink Audio codec {name} (version {version}) does not provide '
            'MilesDriverRegisterBinkAudio, which ReAudition calls to register the decoder.'
        )
    code = read(entry, 7)
    if code[:3] != b'\x48\x8d\x15':
        raise ValueError(
            f'Bink Audio codec {name} (version {version}): MilesDriverRegisterBinkAudio does not '
            'pass a decoder table, so ReAudition cannot find the decode functions.'
        )
    table = entry + 7 + struct.unpack_from('<i', code, 3)[0]
    profile = json.loads(BINK_PROFILE.read_text(encoding='utf-8'))
    header = profile['table_header']
    if struct.unpack('<II', read(table, 8)) != (header['version'], header['type']):
        raise ValueError(
            f'Bink Audio codec {name} (version {version}) has a decoder table of another kind '
            'than the one ReAudition calls.'
        )
    found = _version_key(version)
    rows = [row for row in profile['decoder_abis'] if _version_key(row['from_version']) <= found]
    if not found or not rows:
        raise ValueError(
            f'Bink Audio codec {name} (version {version}) matches no decoder ABI in '
            'formats/profiles/formats/bink-audio.json.'
        )
    return table, max(rows, key=lambda row: _version_key(row['from_version']))['abi']


def write_bank_digest(path, events):
    names = bytearray()
    rows = bytearray()
    for event, distance, duration in events:
        rows.extend(struct.pack('<IIIff', len(names), 0, 0, distance, duration))
        names.extend(event.encode('ascii') + b'\0')
    header = struct.pack('<4s5I', b'FDMR', 0x10000, len(events), 0, 0, len(names))
    path.write_bytes(header + rows + names)


@rut_job_log.tracked('sound bank', name=lambda ship, spec, *a, **k: spec['bank'])
def export_mod(ship, spec, base, out, *, stock_project=None, side_project=False):
    """Write an audio mod package. side_project: the changed project keeps the bank's name beside the untouched
    stock project, and whoever loads it at run time writes the mod's bank list; install_files() installs it."""
    bank = checked_name(spec['bank'])
    sdk = ship.resolve().parents[1]
    sdk_hash = file_hash(sdk / 'gamesdk.dll')
    out = out.resolve()
    if out.exists() and (not out.is_dir() or any(out.iterdir())):
        raise FileExistsError('Choose an empty directory for the installable mod package.')
    out.parent.mkdir(parents=True, exist_ok=True)

    with rut_scratch.TemporaryDirectory(prefix='.s3-audio-mod-', dir=out.parent) as temp:
        staging = Path(temp) / 'package'
        output_ship = staging / 'audio' / 'ship'
        result = build_project(ship, spec, base, output_ship, stock_project=stock_project)
        project_name = 'audio.mprj'
        if side_project:
            project_name = f'{bank}.mprj'
            (output_ship / 'audio.mprj').rename(output_ship / project_name)
        python = Path(sys.executable).with_name('python.exe')
        metadata = subprocess.run(
            [str(python), '-B', str(Path(__file__).resolve()), str(sdk), str(output_ship), bank, project_name,
             str(ship.resolve()), *result['sourceBanks']],
            capture_output=True,
            text=True,
            timeout=audio_profiles.worker_timeout(
                "bank_metadata", sum(f.stat().st_size for f in output_ship.iterdir() if f.is_file())
            ),
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
        if metadata.returncode:
            details = metadata.stderr.strip().splitlines()
            raise ValueError(
                f'Miles could not read the exported event metadata. '
                f'{details[-1] if details else f"Worker exit code {metadata.returncode}"}'
            )
        events = json.loads(metadata.stdout)
        if [row[0] for row in events] != list(result['events']):
            raise ValueError('Miles event names differ from the authored project.')
        write_bank_digest(output_ship / f'{bank}.mbnk_digest', events)

        mod_id = sdk_mod_id(bank)
        mod = staging / 'mods' / mod_id
        scripts = mod / 'scripts'
        audio = scripts / 'audio'
        scripts.mkdir(parents=True)
        if not side_project:
            audio.mkdir()
            (audio / 'banks.rson').write_text(f'{{\n    name: "{bank}"\n}}\n', encoding='ascii')
        (mod / 'mod.vdf').write_text(
            f'"Mod"\n{{\n    "id" "{mod_id}"\n    "name" "{bank}"\n'
            '    "author" "ReAudition"\n    "description" "Custom Miles audio bank."\n'
            '    "version" "1.0.0"\n}\n',
            encoding='ascii',
        )
        if game_script := result.get('gameScript'):
            vscripts = scripts / 'vscripts'
            vscripts.mkdir()
            (output_ship / game_script).rename(vscripts / game_script)
            (vscripts / 'scripts.rson').write_text(
                f'When: "SERVER"\nScripts:\n[\n    {game_script}\n]\n', encoding='ascii'
            )
            add_start_functions(mod)
            result['gameScript'] = (vscripts / game_script).relative_to(staging).as_posix()

        stock = Path(stock_project or ship / 'audio.mprj')
        if side_project:
            if not any(scripts.iterdir()):
                scripts.rmdir()
        else:
            manifest = dict(
                modId=mod_id,
                install=str(sdk),  # the default of Install-S3AudioMod.ps1
                project=file_hash(stock),
                sdk=sdk_hash,
                bankList=file_hash(sdk / 'platform' / 'scripts' / 'audio' / 'banks.rson'),
            )
            (staging / 'audio-mod.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='ascii')
            shutil.copyfile(Path(__file__).with_name('Install-S3AudioMod.ps1'), staging / 'Install-S3AudioMod.ps1')
        if out.exists():
            out.rmdir()
        rut_scratch.publish(staging, out)
    return dict(
        result,
        package=str(out),
        modId=mod_id,
        installer=None if side_project else str(out / 'Install-S3AudioMod.ps1'),
        project=f'audio/ship/{project_name}',
        stockProject=dict(size=stock.stat().st_size, sha256=file_hash(stock)),
        bankList=f'mods/{mod_id}/scripts/audio/banks.rson',
        eventRoutes={name: name for name in result['events']},
        qualifiedEventRoutes={name: f'/{bank}/{name}' for name in result['events']},
    )


def game_running(game):
    """True while the game of this folder runs; the same game in another folder does not count."""
    for part in ('formats/scripts', 'modules/ReBuild/scripts'):
        folder = str(Path(__file__).resolve().parents[3] / part)
        if folder not in sys.path:
            sys.path.append(folder)
    from universal_map_delivery_run import GameRunning, _game_closed

    try:
        _game_closed(game)
    except GameRunning:
        return True
    return False


def _inside(game, relative):
    path = (game / relative.replace('\\', '/')).resolve()
    if not path.is_relative_to(game):
        raise ValueError(f'{relative} lies outside the game folder.')
    return path


def _on_parts(change):
    """The change works on the mods themselves, also when the game has them in a pack of ReDeploy."""
    @functools.wraps(change)
    def run(game, *args):
        import universal_mod_packs as packs

        with packs.flat(Path(game).resolve()):
            return change(game, *args)
    return run


def _mod_row(game, mod_id, present):
    """Add or remove the mod's row in the SDK mod list; every other byte stays."""
    path = game / 'mods' / 'mods.vdf'
    text = path.read_bytes().decode('utf-8') if path.is_file() else '"ModList"\r\n{\r\n}\r\n'
    row = re.compile(r'^[ \t]*"' + re.escape(mod_id) + r'"[ \t]+"[^"\r\n]*"[^\r\n]*(?:\r?\n|\Z)', re.M | re.I)
    if present:
        closing = re.search(r'^\s*\}\s*\Z', text, re.M)
        if row.search(text) or not closing or not re.match(r'\ufeff?\s*"ModList"\s*\{', text):
            raise ValueError(f'The mod list already contains {mod_id}, or its layout could not be recognized.')
        newline = '\r\n' if '\r\n' in text else '\n'
        changed = f'{text[: closing.start()]}\t"{mod_id}"\t\t"1"{newline}{text[closing.start() :]}'
    else:
        changed = row.sub('', text)
    if changed != text:
        # A new file takes the place of the old one, so other hard links to it keep their content.
        path.parent.mkdir(parents=True, exist_ok=True)
        staged = path.with_name(f'{path.name}.{uuid4().hex}')
        staged.write_bytes(changed.encode('utf-8'))
        rut_scratch.replace(staged, path)


@_on_parts
def uninstall_files(game, manifest_path):
    """Remove what install_files() wrote: the listed files, the run-time bank list, the mod and the manifest."""
    game = Path(game).resolve()
    if game_running(game):
        raise ValueError('Close the game before removing audio files.')
    manifest_file = _inside(game, manifest_path)
    manifest = json.loads(manifest_file.read_text(encoding='utf-8'))
    bank_list = _inside(game, manifest['bank_list'])
    mod = game / 'mods' / bank_list.relative_to(game / 'mods').parts[0]
    targets = [_inside(game, name) for name in manifest['files']]
    if _inside(game, manifest['stock_project']['file']) in targets:
        raise ValueError('The manifest lists the stock project as an added file.')
    _mod_row(game, mod.name, False)
    removed = []
    for path in [*targets, bank_list, manifest_file]:
        if path.is_file():
            path.unlink()
            removed.append(path.relative_to(game).as_posix())
    if mod.is_dir():
        for folder in sorted((p for p in mod.rglob('*') if p.is_dir()), key=lambda p: -len(p.parts)):
            if not any(folder.iterdir()):
                folder.rmdir()
        if not any(mod.iterdir()):
            mod.rmdir()
    return dict(removed=removed, modFolderLeft=mod.is_dir())


@_on_parts
def install_files(game, package, manifest_path, manifest):
    """Install a side_project package. Only new files are added; an earlier install by this manifest is replaced."""
    game, package = Path(game).resolve(), Path(package).resolve()
    if game_running(game):
        raise ValueError('Close the game before installing audio files.')
    stock = _inside(game, manifest['stock_project']['file'])
    if file_hash(stock) != manifest['stock_project']['sha256']:
        raise ValueError('The installed audio project has changed since this package was made. Make it again.')
    manifest_file = _inside(game, manifest_path)
    own = set()
    if manifest_file.is_file():
        own = {_inside(game, name) for name in json.loads(manifest_file.read_text(encoding='utf-8'))['files']}
    targets = {name: _inside(game, name) for name in manifest['files']}
    for path in targets.values():
        if path.exists() and path not in own:
            raise FileExistsError(f'{path} exists and was not written by this step.')
    if own:
        uninstall_files(game, manifest_path)
    mod_id = Path(manifest['bank_list'].replace('\\', '/')).parts[1]
    written = []
    _mod_row(game, mod_id, True)
    try:
        for name, path in targets.items():
            path.parent.mkdir(parents=True, exist_ok=True)
            written.append(path)
            shutil.copyfile(package / name.replace('\\', '/'), path)
        manifest_file.parent.mkdir(parents=True, exist_ok=True)
        written.append(manifest_file)
        manifest_file.write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8', newline='\n')
    except OSError:
        for path in written:
            path.unlink(missing_ok=True)
        if (game / 'mods' / mod_id).is_dir() and not any((game / 'mods' / mod_id).iterdir()):
            (game / 'mods' / mod_id).rmdir()
        _mod_row(game, mod_id, False)
        raise


def read_native_event_metadata(sdk, ship, bank, project='audio.mprj', stock=None, source_banks=()):
    """Run in the exporter child, with Miles' Null Output Mixer. source_banks: the banks in stock that hold
    recordings of this one; the game has them loaded, and without them Miles reads a source that is not there."""
    c.WinDLL('kernel32', winmode=0x800).SetErrorMode(0x8003)
    miles_path = sdk / 'mileswin64.dll'
    miles = c.WinDLL(str(miles_path), winmode=0x900)
    ptr, text, u32, i32, f32 = c.c_void_p, c.c_char_p, c.c_uint32, c.c_int32, c.c_float

    def api(name, result, *args):
        function = library_function(miles, miles_path, 'Miles' + name)
        function.restype, function.argtypes = result, args
        return function

    def path(name, folder=ship):
        return os.fsencode(folder / name)

    params = u32(1)
    api('SetStartupParameters', None, c.POINTER(u32))(c.byref(params))
    api('AsyncSetCallbacks', None, *([ptr] * 7))(*([None] * 7))
    if api('Startup', i32, ptr)(None) != 1:
        raise ValueError('Miles startup failed.')
    config = (c.c_uint64 * 8)()
    config[0] = api('OutputGetNull', ptr)()
    config[2] = audio_profiles.bank_format()["mix_rate"] << 32 | audio_profiles.bank_format()["authoring_channels"]
    driver = api('DriverCreate', ptr, ptr)(config)
    if not driver:
        raise ValueError('Miles Null Output Mixer is unavailable.')
    api('ServiceDriverStartup', None, ptr)(driver)
    service = api('ServiceDrivers', u32)

    def wait(status):
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            service()
            value = status()
            if value == 1:
                return
            if value < 0:
                raise ValueError(f'Miles load failed with status {value}.')
            time.sleep(0.002)
        raise ValueError('Miles load timed out.')

    if api('ProjectLoad', i32, ptr, text, text, text)(driver, path(project), b'english', b'audio') != 1:
        raise ValueError('Miles rejected the exported project.')
    project_status = api('ProjectGetStatus', i32, ptr)
    wait(lambda: project_status(driver))
    load = api('BankLoad', ptr, ptr, text, text, text, text)
    patch = api('BankPatch', i32, ptr, text, text)
    status = api('BankGetStatus', i32, ptr, c.POINTER(i32))
    patches = i32()
    for name, folder in (*((name, stock) for name in source_banks), (bank, ship)):
        streams = [name + '_stream', name + '_english']
        handle = load(driver, path(name + '.mbnk', folder), *(path(s + '.mstr', folder) for s in streams), name.encode('ascii'))
        if not handle:
            raise ValueError(f'Miles rejected the bank {name}.')
        for number in itertools.count(1):   # the bank is ready when its patches are there too
            files = [f'{s}_patch_{number}.mstr' for s in streams]
            if not all((folder / file).is_file() for file in files):
                break
            if patch(handle, *(path(file, folder) for file in files)) != 1:
                raise ValueError(f'Miles rejected patch {number} of the bank {name}.')
        wait(lambda: status(handle, c.byref(patches)))

    count = api('BankGetEventCount', u32, ptr)(handle)
    get_template = api('BankGetEventTemplateId', None, ptr, u32, ptr)
    detail = api('EventGetDetails', u32, ptr, ptr, c.POINTER(text), c.POINTER(u32), c.POINTER(f32), c.POINTER(f32), ptr)
    rows = []
    for index in range(count):
        template = (u32 * 2)()
        get_template(handle, index, template)
        name, flags, distance, duration = text(), u32(), f32(), f32()
        if detail(driver, template, c.byref(name), c.byref(flags), c.byref(distance), c.byref(duration), None) != 1:
            raise ValueError(f'Miles could not enumerate event {index}.')
        if not name.value or not all(math.isfinite(value) for value in (distance.value, duration.value)):
            raise ValueError(f'Miles returned invalid metadata for event {index}.')
        rows.append((name.value.decode('ascii'), distance.value, duration.value))
    return rows


if __name__ == '__main__':
    install, ship, bank_name, project_file, stock, *banks = sys.argv[1:]
    print(json.dumps(read_native_event_metadata(Path(install), Path(ship), bank_name, project_file, Path(stock), banks)))

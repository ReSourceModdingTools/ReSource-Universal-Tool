"""Export an installable audio package for the S3 DEVSDK build."""

import ctypes as c
from hashlib import sha256
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import time
from uuid import uuid4

import audio_profiles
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


def export_mod(ship, spec, base, out, *, stock_project=None):
    bank = checked_name(spec['bank'])
    sdk = ship.resolve().parents[1]
    sdk_hash = file_hash(sdk / 'gamesdk.dll')
    out = out.resolve()
    if out.exists() and (not out.is_dir() or any(out.iterdir())):
        raise FileExistsError('Choose an empty directory for the installable mod package.')
    out.parent.mkdir(parents=True, exist_ok=True)

    with TemporaryDirectory(prefix='.s3-audio-mod-', dir=out.parent) as temp:
        staging = Path(temp) / 'package'
        output_ship = staging / 'audio' / 'ship'
        result = build_project(ship, spec, base, output_ship, stock_project=stock_project)
        python = Path(sys.executable).with_name('python.exe')
        metadata = subprocess.run(
            [str(python), '-B', str(Path(__file__).resolve()), str(sdk), str(output_ship), bank],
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
        audio.mkdir(parents=True)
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
            result['gameScript'] = (vscripts / game_script).relative_to(staging).as_posix()

        manifest = dict(
            modId=mod_id,
            project=file_hash(Path(stock_project or ship / "audio.mprj")),
            sdk=sdk_hash,
            bankList=file_hash(sdk / 'platform' / 'scripts' / 'audio' / 'banks.rson'),
        )
        (staging / 'audio-mod.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='ascii')
        shutil.copyfile(Path(__file__).with_name('Install-S3AudioMod.ps1'), staging / 'Install-S3AudioMod.ps1')
        # A Windows temporary directory can grant access only to its creator.
        # Copy into a sibling that inherits the same access as the output folder.
        publication = out.parent / f'.s3-audio-publish-{uuid4().hex}'
        publication.mkdir()
        try:
            shutil.copytree(staging, publication, dirs_exist_ok=True)
            if out.exists():
                out.rmdir()
            publication.rename(out)
        finally:
            if publication.exists():
                shutil.rmtree(publication)
    return dict(
        result,
        package=str(out),
        modId=mod_id,
        installer=str(out / 'Install-S3AudioMod.ps1'),
        eventRoutes={name: name for name in result['events']},
        qualifiedEventRoutes={name: f'/{bank}/{name}' for name in result['events']},
    )


def read_native_event_metadata(sdk, ship, bank):
    """Run in the exporter child, with Miles' Null Output Mixer."""
    c.WinDLL('kernel32', winmode=0x800).SetErrorMode(0x8003)
    miles_path = sdk / 'mileswin64.dll'
    miles = c.WinDLL(str(miles_path), winmode=0x900)
    ptr, text, u32, i32, f32 = c.c_void_p, c.c_char_p, c.c_uint32, c.c_int32, c.c_float

    def api(name, result, *args):
        function = library_function(miles, miles_path, 'Miles' + name)
        function.restype, function.argtypes = result, args
        return function

    def path(name):
        return os.fsencode(ship / name)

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

    if api('ProjectLoad', i32, ptr, text, text, text)(driver, path('audio.mprj'), b'english', b'audio') != 1:
        raise ValueError('Miles rejected the exported project.')
    project_status = api('ProjectGetStatus', i32, ptr)
    wait(lambda: project_status(driver))
    handle = api('BankLoad', ptr, ptr, text, text, text, text)(
        driver, path(f'{bank}.mbnk'), path(f'{bank}_stream.mstr'), path(f'{bank}_english.mstr'), bank.encode('ascii')
    )
    if not handle:
        raise ValueError('Miles rejected the exported bank.')
    status = api('BankGetStatus', i32, ptr, c.POINTER(i32))
    patches = i32()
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
    install, ship, bank_name = sys.argv[1:]
    print(json.dumps(read_native_event_metadata(Path(install), Path(ship), bank_name)))

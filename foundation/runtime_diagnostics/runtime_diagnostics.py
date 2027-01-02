"""Build, deploy and inspect retained ReSource runtime diagnostics, entirely locally."""

from __future__ import annotations

import sys
from pathlib import Path

sys.path[:0] = [str(Path(__file__).resolve().parents[2] / 'foundation/scripts'), str(Path(__file__).resolve().parents[2])]
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402
import target_games  # noqa: E402
from foundation.runtime_diagnostics import live_cli, live_files, live_look  # noqa: E402

import argparse
import ctypes
from concurrent.futures import ThreadPoolExecutor
import hashlib
import html
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parent
COMPONENTS = {
    'graphics': ('ReSourceGraphicsDebug', 'rsgd_main.cpp', 'ReSourceGraphicsDebug.dll'),
    'cpu': ('RSCPUD', 'rscpud.cpp', 'RSCPUD.dll'),
    'capacity': ('engine_capacity', 'asset_tracker_plugin.cpp', 'resource_s3_asset_limit.dll'),
}
PROFILES = json.loads((ROOT / 'game-profiles.json').read_text(encoding='utf-8'))
GAMES = PROFILES['games']
LAYOUT = PROFILES['components']
# Setting domains from game-profiles.json: [minimum, maximum or None for unbounded].
GRAPHICS_SETTINGS = {k: tuple(v) for k, v in LAYOUT['graphics']['settings'].items()}
CPU_SETTINGS = {k: tuple(v) for k, v in LAYOUT['cpu']['settings'].items()}
SDK_BEFORE = '1fce31c3918f4af9be65b9f4f3e3ec253deff0e0f50c1d70a4c56ee2777da804'
SDK_AFTER = 'fa64539014f2990effff449b7223089ed2e56bdcb1cf8a6eaa4469ba291da735'


def sha(path):
    h = hashlib.sha256()
    with Path(path).open('rb') as f:
        for b in iter(lambda: f.read(1024 * 1024), b''):
            h.update(b)
    return h.hexdigest()


def emit(value):
    print(json.dumps(value, indent=2, ensure_ascii=False))
    return value


def config():
    p = ROOT / 'tool-settings.json'
    return json.loads(p.read_text(encoding='utf-8')) if p.exists() else {}


def configure(values):
    """Remember build folders for the next build."""
    data = config() | {key: str(value) for key, value in values.items() if value}
    (ROOT / 'tool-settings.json').write_text(json.dumps(data, indent=2), encoding='utf-8')
    return data


class MissingFolder(ValueError):
    """A folder nobody named and RUT did not find. needs: the option that names it, None for a plain argument."""

    def __init__(self, needs, message):
        super().__init__(message)
        self.needs = needs


def required_path(value, description):
    needs = description.split()[0].lstrip('-') if description.startswith('--') else None
    if not value:
        raise MissingFolder(needs, f'{description} is required; pass the explicit option or configure it first')
    p = Path(value).expanduser().resolve()
    if not p.exists():
        raise MissingFolder(needs, f'{description} not found: {p}')
    return p


def version_key(name):
    """Dotted numeric version sort key; non-numeric parts sort lowest instead of raising."""
    return tuple(int(x) if x.isdigit() else -1 for x in name.split('.'))


def toolchain(args):
    c = config()
    sdk = required_path(args.sdk_source or c.get('sdk_source'), '--sdk-source')
    msvc = args.msvc_root or c.get('msvc_root')
    if not msvc:
        found = []
        roots = (('ProgramFiles', 'C:/Program Files'), ('ProgramFiles(x86)', 'C:/Program Files (x86)'))
        for variable, default in roots:
            found +=Path(os.environ.get(variable, default)).glob('Microsoft Visual Studio/*/*/VC/Tools/MSVC/*')
        found = [p for p in found if (p / 'bin/Hostx64/x64/cl.exe').exists()]
        msvc = max(found, key=lambda p: version_key(p.name)) if found else None
    msvc = required_path(msvc, '--msvc-root (MSVC version directory)')
    kit = required_path(
        args.windows_sdk_root
        or c.get('windows_sdk_root')
        or Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) / 'Windows Kits/10',
        '--windows-sdk-root',
    )
    version = args.windows_sdk_version or c.get('windows_sdk_version')
    if not version:
        versions = [
            p.name
            for p in (kit / 'Include').glob('*')
            if (p / 'um/Windows.h').exists() and (kit / 'Lib' / p.name / 'um/x64/kernel32.lib').exists()
        ]
        version = max(versions, key=version_key) if versions else None
    if not version:
        raise MissingFolder('windows-sdk-root', f'No complete Windows SDK version found in {kit}')
    include = [
        msvc / 'include',
        *[kit / 'Include' / version / x for x in ('ucrt', 'shared', 'um', 'winrt')],
        sdk / 'src/thirdparty',
        sdk / 'src/thirdparty/detours/include',
        sdk / 'src/thirdparty/imgui',
    ]
    libraries = [msvc / 'lib/x64', kit / 'Lib' / version / 'ucrt/x64', kit / 'Lib' / version / 'um/x64']
    env = os.environ.copy()
    env['INCLUDE'] = ';'.join(map(str, include))
    env['LIB'] = ';'.join(map(str, libraries))
    env['PATH'] = str(msvc / 'bin/Hostx64/x64') + os.pathsep + env.get('PATH', '')
    return sdk, msvc / 'bin/Hostx64/x64/cl.exe', env


def chosen(component):
    return list(COMPONENTS) if component == 'all' else [component]


def build(args):
    sdk, compiler, env = toolchain(args)
    out = Path(args.out).resolve() if args.out else ROOT / 'build'
    out.mkdir(parents=True, exist_ok=True)
    names = chosen(args.component)
    # Components compile into separate object folders and DLLs, so they build concurrently;
    # /MP inside each cl invocation spreads multi-file components over the remaining cores.
    with ThreadPoolExecutor(max_workers=len(names)) as pool:
        jobs = [pool.submit(build_component, n, sdk, compiler, env, out) for n in names]
        failures = [job.exception() for job in jobs]
    failures = [e for e in failures if e]
    if failures:
        raise failures[0] if len(failures) == 1 else RuntimeError('\n\n'.join(map(str, failures)))
    available = [
        dict(component=n, path=str(out / dll), sha256=sha(out / dll), bytes=(out / dll).stat().st_size)
        for n, (_, _, dll) in COMPONENTS.items()
        if (out / dll).exists()
    ]
    receipt = dict(
        built=available,
        builtThisInvocation=names,
        installed=False,
        sdkSource=str(sdk),
        sourceCheckpoint=json.loads((ROOT / 'source-checkpoint.json').read_text(encoding='utf-8')),
    )
    (out / 'build-result.json').write_text(json.dumps(receipt, indent=2), encoding='utf-8')
    return emit(receipt)


def build_component(name, sdk, compiler, env, out):
    """Compile one component into its own object folder; raises with the build log tail on failure."""
    folder, source, dll = COMPONENTS[name]
    src = rut_paths.folder(folder)
    obj = out / name
    obj.mkdir(exist_ok=True)
    files = [src / source, rut_paths.ROOT / 'foundation/plugin_output.cpp']
    libs = ['kernel32.lib', 'user32.lib', 'psapi.lib']
    flags = []
    if name == 'graphics':
        files += [
            sdk / 'src/thirdparty/imgui' / f
            for f in (
                'imgui.cpp',
                'imgui_draw.cpp',
                'imgui_tables.cpp',
                'imgui_widgets.cpp',
                'backends/imgui_impl_dx11.cpp',
                'backends/imgui_impl_win32.cpp',
            )
        ]
        libs += [
            'advapi32.lib',
            'bcrypt.lib',
            'd3d11.lib',
            'd3dcompiler.lib',
            'dxguid.lib',
            'dwmapi.lib',
            'imm32.lib',
            'delayimp.lib',
            'gdi32.lib',
            'ole32.lib',
            'windowscodecs.lib',
            str(sdk / 'lib/libdetours/Release/libdetours.lib'),
        ]
        flags = ['/LTCG', '/DELAYLOAD:d3d11.dll', '/DELAYLOAD:d3dcompiler_47.dll']
    elif name == 'cpu':
        libs += ['dbghelp.lib']
    else:
        libs += ['bcrypt.lib', 'advapi32.lib', str(sdk / 'lib/libdetours/Release/libdetours.lib')]
        flags = ['/DYNAMICBASE', '/NXCOMPAT', '/GUARD:CF', '/LTCG']
    for p in files:
        if not p.is_file():
            raise ValueError(f'Build dependency missing: {p}')
    command = [
        str(compiler),
        '/nologo',
        '/W4',
        '/std:c++20',
        '/O2',
        '/EHsc',
        '/MT',
        '/utf-8',
        # Keep build-machine folders out of __FILE__ strings embedded in the shipped DLLs.
        *(f'/d1trimfile:{folder}{os.sep}' for folder in (sdk, ROOT)),
        '/MP',
        '/LD',
        *(['/guard:cf'] if name == 'capacity' else []),
        *map(str, files),
        '/Fo' + str(obj) + '/',
        '/Fe' + str(out / dll),
        '/link',
        *flags,
        *libs,
    ]
    result = subprocess.run(
        command, cwd=obj, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace'
    )
    (obj / 'build.log').write_text(result.stdout, encoding='utf-8')
    if result.returncode:
        raise RuntimeError(f'{name} compilation failed; see {obj / "build.log"}\n{result.stdout[-3000:]}')


def game_layout(game, root):
    root = required_path(root, '--game-root')
    exe = root / GAMES[game]['executable']
    if not exe.is_file():
        raise ValueError(f'Game executable missing: {exe}')
    return root, root / GAMES[game]['pluginDir']


def installed_path(plugins, component):
    return plugins / LAYOUT[component]['installPath']


def carrying_pack(root):
    """Names the plugin pack that the game loads with a component inside, or None for one that is in no pack."""
    import universal_replug

    layout = universal_replug.Layout(root)
    return lambda component: layout.carrier(COMPONENTS[component][2])


def install(args):
    root, plugins = game_layout(args.game, args.game_root)
    names = chosen(args.component)
    game = GAMES[args.game]
    unsupported = [n for n in names if n not in game['components']]
    if unsupported:
        raise ValueError(
            f"{game['label']} does not support {', '.join(unsupported)}; choose from {', '.join(game['components'])}"
        )
    pack_of = carrying_pack(root)
    for name in names:
        if pack := pack_of(name):
            raise ValueError(f'{COMPONENTS[name][2]} is inside {pack}, which the game loads. Install that one with RePlug.')
    source = Path(args.build_dir).resolve() if args.build_dir else ROOT / 'build'
    paths = [(source / COMPONENTS[n][2], installed_path(plugins, n)) for n in names]
    for s, d in paths:
        if not s.is_file():
            raise ValueError(f'Supply your own diagnostic plugins with --build-dir. Missing {s}')
    # Copy to temporary siblings before publishing; loaded DLLs fail normally, never kill the game.
    backup = root / 'platform/runtime-diagnostics-backups' / time.strftime('%Y%m%d-%H%M%S')
    result = []
    for s, d in paths:
        d.parent.mkdir(parents=True, exist_ok=True)
        if d.exists():
            backup.mkdir(parents=True, exist_ok=True)
            shutil.copy2(d, backup / d.name)
        temp = d.with_name(d.name + '.rut-staged')
        shutil.copy2(s, temp)
        try:
            rut_scratch.replace(temp, d, patience=2)
        except OSError as error:
            temp.unlink(missing_ok=True)
            raise RuntimeError(
                f'Could not replace {d}; close the game normally before installation. No process was stopped.'
            ) from error
        result.append(dict(path=str(d), sha256=sha(d), bytes=d.stat().st_size))
    if game.get('pluginListing'):
        listing = plugins / game['pluginListing']
        old = listing.read_text(encoding='utf-8-sig') if listing.exists() else ''
        lines = old.splitlines()
        for n in names:
            if not LAYOUT[n].get('listed'):
                continue
            dll = Path(LAYOUT[n]['installPath']).name
            if LAYOUT[n].get('listFirst'):
                lines = [v for v in lines if v.strip() != dll]
                lines.insert(0, dll)
            elif dll not in [v.strip() for v in lines]:
                lines.append(dll)
        if '\n'.join(lines).strip() != old.strip():
            backup.mkdir(parents=True, exist_ok=True)
            if listing.exists():
                shutil.copy2(listing, backup / 'plugins.txt')
            live_files.write(listing, '\n'.join(lines) + '\n')
    receipt = dict(
        installed=result,
        backup=str(backup),
        game=args.game,
        runtimeVerified=False,
        notice='Restart required. RSCPUD needs the graphics plugin for the shared in-game panel.',
    )
    live_files.write(plugins / 'runtime-diagnostics-install.json', json.dumps(receipt, indent=2))
    return emit(receipt)


def inspect_capture(args):
    path = required_path(args.capture, 'capture directory')
    result = {
        'capture': str(path),
        'metadata': {},
        'streams': {},
        'limits': 'Missing payloads or unobserved shader bytecode do not prove absent rendering. '
        'Sampling/readback perturbs timing.',
    }
    for name in ('manifest.json', 'settings.json', 'summary.json', 'engine-profile.json'):
        p = path / name
        if p.exists():
            try:
                result['metadata'][name] = json.loads(p.read_text(encoding='utf-8-sig'))
            except (ValueError, UnicodeError) as e:
                result['metadata'][name] = {'error': str(e)}
    for p in path.glob('*.jsonl'):
        count = bad = 0
        with p.open(encoding='utf-8-sig', errors='replace') as f:
            for line in f:
                if not line.strip():
                    continue
                count += 1
                try:
                    json.loads(line)
                except ValueError:
                    bad += 1
        result['streams'][p.name] = dict(records=count, invalidRecords=bad, bytes=p.stat().st_size)
    result['files'] = sum(1 for p in path.rglob('*') if p.is_file())
    if args.action == 'report':
        if (path / 'samples.jsonl').exists():
            subprocess.run([sys.executable, str(ROOT / 'sources/RSCPUD/report.py'), str(path)], check=True)
        else:
            (path / 'rut-summary.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
            (path / 'rut-report.html').write_text(
                '<!doctype html><meta charset="utf-8"><title>RSGD capture</title><h1>RSGD capture inventory</h1><pre>'
                + html.escape(json.dumps(result, indent=2))
                + '</pre>',
                encoding='utf-8',
            )
    return emit(result)


PICTURES = ('.png', '.jpg', '.jpeg', '.bmp', '.tif', '.tiff')


def read_finished(path):
    """The text of a file that another program moves into place, or None while it is not there or still held."""
    try:
        return path.read_text(encoding='utf-8')
    except (FileNotFoundError, PermissionError):
        return None


def take_pictures(args):
    """Ask the running game for 1 picture or a series, and wait until they are saved."""
    root, plugins = game_layout(args.game, args.game_root)
    if not installed_path(plugins, 'graphics').is_file() and not carrying_pack(root)('graphics'):
        raise ValueError(
            f"{COMPONENTS['graphics'][0]} is not installed in {root}. Install it with RePlug or the install action"
        )
    base = root / 'platform' / COMPONENTS['graphics'][0]
    base.mkdir(parents=True, exist_ok=True)
    out = Path(args.output).resolve() if args.output else base / time.strftime('screenshots-%Y%m%d-%H%M%S')
    if out.exists() and any(out.iterdir()):
        raise ValueError(f'The output folder is not empty: {out}')
    if args.delay_ms:
        time.sleep(args.delay_ms / 1000)
    request = base / 'screenshots.request'
    order = dict(
        count=args.count,
        intervalMs=args.interval_ms,
        sheet=args.sheet,
        columns=args.columns,
        tileWidth=args.tile_width,
        folder=str(out),
    )
    part = request.with_name(request.name + '.part')
    part.write_text(json.dumps(order), encoding='utf-8')
    part.replace(request)
    # The time limit is for silence: every new picture starts it again.
    result, seen, limit = out / 'screenshots.json', -1, args.timeout + args.interval_ms / 1000
    last = time.monotonic()
    while (text := read_finished(result)) is None:
        now = len(list(out.glob('*.png'))) if out.exists() else -1
        if now != seen:
            seen, last = now, time.monotonic()
            if now > 0:
                print(f'{now} of {args.count} pictures', file=sys.stderr, flush=True)
        if time.monotonic() - last > limit:
            if request.exists():
                request.unlink(missing_ok=True)
                raise RuntimeError(
                    f'The game did not take the request in {limit:g} s. It has to run, past its first window, '
                    f'with {COMPONENTS["graphics"][0]} loaded'
                )
            raise RuntimeError(f'The game stopped after {max(seen, 0)} of {args.count} pictures; see {base / "status.txt"}')
        time.sleep(0.02)
    done = json.loads(text)
    if done['error']:
        raise RuntimeError(f"The pictures could not be saved: {done['error']}")
    return dict(
        folder=str(out),
        pictures=[dict(s, file=str(out / s['file'])) for s in done['shots']],
        contactSheet=str(out / done['sheet']) if done['sheet'] else None,
    )


def screenshot(args):
    return emit(take_pictures(args))


def live_pictures(game, order):
    """Pictures of the running Season 3 game with the defaults of the screenshot command."""
    args = build_parser().parse_args(['screenshot', '--game', 'apex', '--game-root', str(game)])
    vars(args).update(order)
    return take_pictures(args)


def picture_call(name, *values, build_dir=None):
    """Call a picture function of the graphics plugin without a game: texts first, then numbers."""
    source = Path(build_dir).resolve() if build_dir else ROOT / 'build'
    call = getattr(ctypes.CDLL(str(required_path(source / COMPONENTS['graphics'][2], 'graphics plugin'))), name)
    call.argtypes = [ctypes.c_wchar_p if isinstance(v, str) else ctypes.c_int for v in values] + [ctypes.c_char_p, ctypes.c_uint]
    call.restype = ctypes.c_bool
    error = ctypes.create_string_buffer(1024)
    if not call(*values, error, len(error)):
        raise RuntimeError(f"The pictures could not be worked on: {error.value.decode('utf-8', 'replace')}")


def compare_pictures(before, after, folder, area=None, tile_width=480):
    """What changed between pictures from before and after something, measured against the ones from before."""
    names = ['\n'.join(map(str, files)) for files in (before, after)]
    picture_call('RSGD_Compare', *names, str(folder), *(area or (0, 0, 0, 0)), tile_width)
    return live_look.read(folder)


def number_order(name):
    """Sorts names with their numbers as numbers, so picture 10 comes after picture 9."""
    parts = re.split(r'(\d+)', name.lower())
    return [(not part.isdigit(), int(part) if part.isdigit() else 0, part) for part in parts if part]


def contact_sheet(args):
    """Put every picture of a folder on 1 page, in the order of their names."""
    folder = required_path(args.pictures, 'picture folder')
    out = Path(args.output).resolve() if args.output else folder / 'contact-sheet.png'
    files = [p for p in folder.iterdir() if p.suffix.lower() in PICTURES and p.resolve() != out]
    files.sort(key=lambda path: number_order(path.name))
    if not files:
        raise ValueError(f'There are no pictures in {folder}')
    out.parent.mkdir(parents=True, exist_ok=True)
    names, labels = '\n'.join(map(str, files)), '\n'.join(p.stem for p in files)
    picture_call('RSGD_ContactSheet', names, labels, str(out), args.columns, args.tile_width, build_dir=args.build_dir)
    return emit(dict(contactSheet=str(out), pictures=len(files)))


def new_lines(path, quiet):
    """The lines added to a growing text file from now on, as 1 list each time. Ends after quiet seconds without a new one."""
    with open(path, encoding='utf-8', errors='replace') as stream:
        stream.seek(0, 2)
        rest, last = '', time.monotonic()
        while time.monotonic() - last < quiet:
            if text := stream.read():
                *lines, rest = (rest + text).split('\n')
                last = time.monotonic()
                yield lines
            else:
                time.sleep(0.05)


def step_pictures(args):
    """A picture at each step a running test writes into its log. One that fails is told, and the next step gets its own."""
    wanted, out = re.compile(args.pattern), Path(args.output).resolve()
    out.mkdir(parents=True, exist_ok=True)
    taken = failed = 0
    with (out / 'steps.jsonl').open('a', encoding='utf-8') as index:
        for lines in new_lines(args.log, args.quiet):
            # Steps that end in the same moment look the same: they share 1 picture.
            steps = [line[found.start() :].strip() for line in lines if (found := wanted.search(line))]
            if not steps:
                continue
            stamp = time.strftime('%H%M%S') + f'-{taken + failed:04}'
            name = f"{stamp} {re.sub(r'[^A-Za-z0-9_]+', ' ', steps[-1])[:60].strip()}.png"
            row = dict(file=name, steps=steps)
            work = out / f'.{stamp}'
            try:
                shot = live_pictures(game_layout(args.game, args.game_root)[0], dict(output=str(work)))['pictures'][0]
                os.replace(shot['file'], out / name)
                taken += 1
            except (OSError, RuntimeError, ValueError) as error:
                row, failed = dict(row, file=None, error=str(error)), failed + 1
            shutil.rmtree(work, ignore_errors=True)
            index.write(json.dumps(row) + '\n')
            index.flush()
            print(row.get('error') or name, flush=True)
    return emit(dict(folder=str(out), pictures=taken, failed=failed))


def read_settings(root, component):
    """The settings file the plugin keeps in the game, and what it says; empty until the plugin ran once."""
    path = Path(root) / 'platform' / COMPONENTS[component][0] / 'settings.json'
    return path, json.loads(path.read_text(encoding='utf-8')) if path.exists() else {}


def settings(args):
    root, _ = game_layout(args.game, args.game_root)
    path, values = read_settings(root, args.component)
    if args.values:
        for assignment in args.values:
            key, sep, raw = assignment.partition('=')
            if not sep:
                raise ValueError('Settings use key=JSON-value')
            value = json.loads(raw)
            allowed = CPU_SETTINGS if args.component == 'cpu' else GRAPHICS_SETTINGS
            if (
                key not in allowed
                or type(value) is not int
                or value < allowed[key][0]
                or (allowed[key][1] is not None and value > allowed[key][1])
            ):
                raise ValueError(f'Invalid {key}; accepted bounds: {allowed}')
            values[key] = value
        if args.component == 'cpu':
            values['version'] = 1
        path.parent.mkdir(parents=True, exist_ok=True)
        live_files.write(path, json.dumps(values, indent=2))
    return emit(
        dict(
            path=str(path),
            settings=values,
            notice='Changes apply on the next plugin initialization. Use F9 for live settings; '
            'game exit can overwrite edited settings.',
        )
    )


def status(args):
    root, plugins = game_layout(args.game, args.game_root)
    entries = []
    pack_of = carrying_pack(root)
    for name, (_, _, dll) in COMPONENTS.items():
        staged = ROOT / 'build' / dll
        installed = installed_path(plugins, name)
        staged_hash = sha(staged) if staged.exists() else None
        installed_hash = sha(installed) if installed.exists() else None
        entries.append(
            dict(
                component=name,
                staged=str(staged),
                stagedSha256=staged_hash,
                installed=str(installed),
                installedSha256=installed_hash,
                matchesStaged=bool(staged_hash and staged_hash == installed_hash),
                insidePack=pack_of(name),
            )
        )
    return emit(
        dict(
            game=args.game,
            components=entries,
            liveProcessInspected=False,
            notice='On-disk hashes only; a running process may still have the previous DLL loaded. '
            'Current CPU watchdog source is included in staged builds.',
        )
    )


def sdk_accessor(args):
    sdk = required_path(args.sdk_source, '--sdk-source')
    target = sdk / 'src/rtech/pak/pakparse.cpp'
    if not target.is_file():
        raise ValueError(f'SDK source missing: {target}')
    before = sha(target)
    reference = (Path(__file__).resolve().parents[2] / 'plugins/engine_capacity/pakparse-authoritative-pool.cpp')
    if sha(reference) != SDK_AFTER:
        raise ValueError('Retained SDK accessor reference hash changed; review it before applying')
    if before == SDK_AFTER:
        if args.output:
            output = Path(args.output).resolve()
            if output == target.resolve():
                raise ValueError('--output must not be the SDK source file')
            output.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(target, output)
        return emit(
            dict(
                target=str(target), sha256=before, changed=False, status='already identical to retained accessor repair'
            )
        )
    if before != SDK_BEFORE and args.expected_sha256 != before:
        raise ValueError(
            f'Unsupported SDK source SHA256 {before}; no changes made. Review this source and supply '
            '--expected-sha256 to allow a structurally checked patch, or merge the retained reference manually.'
        )
    text = target.read_bytes().decode('utf-8-sig')
    anchor = 'static void Pak_TryLogMaterialDependency('
    if (
        'PakTrackerPoolView' in text
        or 'Pak_GetTrackedAssets' in text
        or text.count(anchor) != 1
        or text.count('g_pakGlobals->trackedAssets[') != 2
        or text.count('trackerIndex >= PAK_MAX_TRACKED_ASSETS') != 1
    ):
        raise ValueError('SDK source does not match the retained accessor patch structure; no changes made')
    ref = reference.read_bytes().decode('utf-8-sig')
    helper = ref[ref.index('// Preserve the stock PakGlobalState_s layout') : ref.index(anchor)]
    patched = (
        text.replace(anchor, helper + anchor, 1)
        .replace('g_pakGlobals->trackedAssets[', 'Pak_GetTrackedAssets()[')
        .replace('trackerIndex >= PAK_MAX_TRACKED_ASSETS', 'trackerIndex >= Pak_GetTrackedAssetCapacity()')
    )
    data = patched.encode('utf-8-sig')
    after = hashlib.sha256(data).hexdigest()
    if before == SDK_BEFORE and after != SDK_AFTER:
        raise ValueError('Known source did not reproduce the retained repair hash; no changes made')
    result = dict(
        target=str(target),
        beforeSha256=before,
        afterSha256=after,
        changed=False,
        status='patch available; choose --output to export a patched copy',
        sdkBuilt=False,
        gameInstalled=False,
    )
    if args.output:
        output = Path(args.output).resolve()
        if output == target.resolve():
            raise ValueError('--output must not be the SDK source file')
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_bytes(data)
        result.update(output=str(output), status='patched source exported')
    return emit(result)


def at_least(low):
    def number(text):
        value = int(text)
        if value < low:
            raise argparse.ArgumentTypeError(f'must be at least {low}')
        return value

    return number


def more_than_zero(text):
    value = float(text)
    if not value > 0:
        raise argparse.ArgumentTypeError('must be more than 0')
    return value


def game_options(command):
    """Both may be left out: then it is the game chosen in RUT. --game also takes the name of a game to build for."""
    names = [n for g in target_games.targets() for n in (g['id'], *g.get('aliases', ()))]
    command.add_argument('--game', choices=[*GAMES, *names])
    command.add_argument('--game-root', metavar='FOLDER')
    command.set_defaults(takes_game=True)


def chosen_game(args):
    """Fills in the profile and the folder of the game."""
    target = target_games.find(args.game) if args.game not in GAMES else None
    if args.game_root:
        args.game_root = str(target_games.folder_of(args.game_root))
    else:
        choice = target_games.Choice(target, target_games.installed(target)) if target else target_games.current()
        if not choice.folder:
            raise ValueError(target_games.missing(choice.game) if choice.game else 'Name the game: --game <name> or --game-root <folder>.')
        args.game_root = str(choice.folder)
    if args.game not in GAMES:
        found = target_games.recognise(target_games.install_root(args.game_root))
        if target and found and found is not target:
            raise ValueError(f'{args.game_root} holds {found["label"]}, not {target["label"]}.')
        if not (target := target or found):
            raise ValueError('This folder is none of the known games. Name its profile with --game: ' + ', '.join(GAMES))
        args.game = target['profile']
    target_games.tell(args.game_root)


def build_parser():
    p = argparse.ArgumentParser(description=__doc__)
    commands = p.add_subparsers(dest='action', required=True)
    b = commands.add_parser('build', help='Compile retained sources without installing')
    b.add_argument('--component', choices=[*COMPONENTS, 'all'], default='all')
    for key in ('sdk-source', 'msvc-root', 'windows-sdk-root', 'windows-sdk-version', 'out'):
        b.add_argument('--' + key, metavar=None if key.endswith('version') else 'FOLDER')
    b.set_defaults(handler=build)
    i = commands.add_parser('install', help='Explicitly install built DLLs; never launch or stop a game')
    i.add_argument('--component', choices=[*COMPONENTS, 'all'], default='all')
    game_options(i)
    i.add_argument('--build-dir', metavar='FOLDER')
    i.set_defaults(handler=install)
    for action in ('inspect', 'report'):
        c = commands.add_parser(
            action, help='Read a capture locally' + (' and generate a report' if action == 'report' else '')
        )
        c.add_argument('capture', metavar='FOLDER')
        c.set_defaults(handler=inspect_capture)
    def sheet_options(command):
        command.add_argument('--columns', type=at_least(0), default=0, help='Pictures in a row; 0 makes the page about square')
        command.add_argument('--tile-width', type=at_least(1), default=480, metavar='PIXELS')

    sc = commands.add_parser('screenshot', help='Save 1 picture or a series from the running game')
    game_options(sc)
    sc.add_argument('--count', type=at_least(1), default=1, help='How many pictures')
    sc.add_argument('--interval-ms', type=at_least(0), default=250, help='Time between pictures; 0 takes every frame')
    sc.add_argument('--delay-ms', type=at_least(0), default=0, help='Wait before the first picture')
    sc.add_argument('--output', metavar='FOLDER', help='A new or empty folder')
    sc.add_argument('--sheet', action='store_true', help='Also put the pictures on 1 contact sheet')
    sc.add_argument('--timeout', type=at_least(1), default=20, metavar='SECONDS', help='Give up after this long without a picture')
    sheet_options(sc)
    sc.set_defaults(handler=screenshot)
    sp = commands.add_parser('step-pictures', help='Save a picture at each step that a running test writes into its log')
    game_options(sp)
    sp.add_argument('--log', metavar='FILE', required=True, help='The text file the output of start --follow goes to')
    sp.add_argument('--pattern', metavar='EXPRESSION', required=True, help='Each new line that matches gets a picture')
    sp.add_argument('--output', metavar='FOLDER', required=True, help='The pictures, and steps.jsonl with the step of each')
    sp.add_argument('--quiet', type=at_least(1), default=300, metavar='SECONDS', help='End after this long without a new line')
    sp.set_defaults(handler=step_pictures)
    cs = commands.add_parser('contact-sheet', help='Put the pictures of a folder on 1 page')
    cs.add_argument('pictures', metavar='FOLDER')
    cs.add_argument('--output', metavar='FILE.png')
    cs.add_argument('--build-dir', metavar='FOLDER')
    sheet_options(cs)
    cs.set_defaults(handler=contact_sheet)
    s = commands.add_parser('settings', help='Read or update persisted game capture settings')
    game_options(s)
    s.add_argument('--component', choices=['graphics', 'cpu'], default='graphics')
    s.add_argument('--set', dest='values', action='append')
    s.set_defaults(handler=settings)
    st = commands.add_parser('status', help='Compare staged and installed DLL hashes without touching a process')
    game_options(st)
    st.set_defaults(handler=status)
    sa = commands.add_parser(
        'sdk-accessor', help='Inspect or export the authoritative tracker pool SDK source repair; never edits the SDK'
    )
    sa.add_argument('--sdk-source', metavar='FOLDER', required=True)
    sa.add_argument(
        '--expected-sha256', help='Explicitly reviewed current source identity for a structurally checked patch'
    )
    sa.add_argument('--output', metavar='NEW_FILE.cpp')
    sa.set_defaults(handler=sdk_accessor)
    c = commands.add_parser('configure', help='Persist local build dependency paths')
    for key in ('sdk-source', 'msvc-root', 'windows-sdk-root', 'windows-sdk-version'):
        c.add_argument('--' + key, metavar=None if key.endswith('version') else 'FOLDER')

    keys = ('sdk_source', 'msvc_root', 'windows_sdk_root', 'windows_sdk_version')
    c.set_defaults(handler=lambda a: emit(configure({key: getattr(a, key) for key in keys})))
    live_cli.add_commands(commands, more_than_zero, at_least, live_pictures, compare_pictures)
    return p


def main(argv=None):
    p = build_parser()
    args = p.parse_args(argv)
    try:
        if getattr(args, 'takes_game', False):
            chosen_game(args)
        elif getattr(args, 'game_root', None):
            args.game_root = str(target_games.folder_of(args.game_root))
        args.handler(args)
        return 0
    except live_cli.NotDone as e:
        return e.code
    except (ValueError, OSError, RuntimeError, subprocess.CalledProcessError) as e:
        print(f'Runtime diagnostics: {e}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())

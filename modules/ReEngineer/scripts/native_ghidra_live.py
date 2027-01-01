"""Ghidra's own Debugger on a live game: checks, then hands over to ResourceGhidraLive.java inside Ghidra.

    native-analysis ghidra-live --session DIR

DIR/request.json (written by ReEngineer) holds: action attach or launch, executable, and for attach pid, for launch
arguments and directory; optional ghidra, project (.gpr), python and folders to search for analyzed projects.
DIR/status.json reports every stage. Nothing is installed, and no protection is bypassed: a target that is protected
or refuses a debugger stops here with the reason.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import ctypes
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import time
from ctypes import wintypes
from pathlib import Path

import native_analysis as n

from foundation.runtime_diagnostics import live_other

LAUNCHERS = {'attach': 'local-dbgeng-attach.bat', 'launch': 'local-dbgeng-ext.bat'}
SOURCE_PACKAGES = ('ghidradbg', 'ghidratrace')  # Ghidra's launchers load these from its own pypkg/src
DEBUG_ONLY_THIS_PROCESS = 0x2
CREATE_PROCESS_NO_DEBUG_HEAP = 0x400  # the game keeps the heap it has without a debugger
HIDDEN = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
HOLDER = 'ghidra-live'


class Status:
    def __init__(self, session, request):
        self.file = session / 'status.json'
        self.value = dict(
            schema='resource-ghidra-live-v1', state='working', action=request['action'], launched=False, message='', steps=[]
        )

    def step(self, name, title, detail=''):
        self.value['steps'].append(dict(id=name, name=title, state='active', detail=detail))
        self.value['message'] = title
        self.save()

    def done(self, detail):
        self.value['steps'][-1].update(state='done', detail=detail)
        self.save()

    def fail(self, detail, **more):
        if self.value['steps']:
            self.value['steps'][-1].update(state='failed', detail=detail)
        self.value.update(state='failed', message=detail, **more)
        self.save()

    def save(self):
        n.write(self.file, self.value)


class Missing(ValueError):
    """Python packages the user has to approve."""

    def __init__(self, text, packages, command):
        super().__init__(text)
        self.more = dict(packages=packages, command=command)


# ---- Ghidra, Java and Python


def ghidra_tools(requested):
    from native_investigation import ghidra_home

    home = ghidra_home(requested or None)
    folder = home / 'Ghidra/Debug/Debugger-agent-dbgeng/data/debugger-launchers'
    for name in LAUNCHERS.values():
        if not (folder / name).is_file():
            raise ValueError(f'{home} has no dbgeng debugger ({name}). Choose a Ghidra that ships it.')
    return home


def normal(name):
    return re.sub(r'[-_.]+', '-', name).lower()


def shipped_wheels(home):
    """Wheels in Ghidra's own folders by package: {package: [(version, python tag, file, requirements)]}."""
    import zipfile

    wheels = {}
    for folder in sorted((home / 'Ghidra/Debug').glob('*/pypkg/dist')):
        for file in sorted(folder.glob('*.whl')):
            name, version, tag = file.name.split('-')[:3]
            with zipfile.ZipFile(file) as archive:
                metadata = next(x for x in archive.namelist() if x.endswith('.dist-info/METADATA'))
                text = archive.read(metadata).decode('utf-8', 'replace')
            needs = [x.strip() for x in re.findall(r'^Requires-Dist: (.*)$', text, re.M)]
            # Requirements with a marker are extras or for Python versions these wheels do not run on.
            needs = [normal(re.match(r'[\w.-]+', x).group()) for x in needs if ';' not in x]
            wheels.setdefault(normal(name), []).append((version, tag, file, needs))
    return wheels


def required(wheels):
    found, queue = [], list(SOURCE_PACKAGES)
    while queue:
        name = queue.pop(0)
        if name in found:
            continue
        found.append(name)
        for item in wheels.get(name, []):
            queue.extend(item[3])
    return [x for x in found if x not in SOURCE_PACKAGES]


def pythons(requested):
    if requested:
        return [Path(requested).resolve(strict=True)]
    found = [Path(sys.executable)]
    launcher = shutil.which('py')
    if launcher:
        listed = subprocess.run([launcher, '-0p'], capture_output=True, text=True, creationflags=HIDDEN).stdout
        found += [Path(x) for x in re.findall(r'([A-Za-z]:\\.*python[\w.]*\.exe)', listed)]
    found += [Path(x) / 'python.exe' for x in os.environ.get('PATH', '').split(os.pathsep) if x]
    unique = {}
    for item in found:
        # The Store alias in WindowsApps is an empty stub that opens the Store.
        if item.is_file() and item.stat().st_size:
            unique.setdefault(os.path.normcase(item.resolve()), item.resolve())
    return list(unique.values())


PROBE = """
import importlib.metadata as m, json, os, sys
sys.path[:0] = json.loads(sys.argv[1])
have = {}
for name in json.loads(sys.argv[2]):
    try: have[name] = m.version(name)
    except m.PackageNotFoundError: pass
error = ''
try:
    import ghidratrace.client, ghidradbg.commands
except BaseException as e:
    error = type(e).__name__ + ': ' + str(e)
print('\\n' + json.dumps(dict(version=list(sys.version_info[:2]), have=have, error=error)), flush=True)
os._exit(0)
"""


def debug_engine():
    """Folder with dbgeng.dll: the Windows Kits debugger when installed, else the engine Windows itself has."""
    for base in filter(None, (os.environ.get('ProgramFiles(x86)'), os.environ.get('ProgramFiles'))):
        for folder in sorted(Path(base).glob('Windows Kits/*/Debuggers/x64'), reverse=True):
            if (folder / 'dbgeng.dll').is_file():
                return folder
    folder = Path(os.environ['SystemRoot']) / 'System32'
    if (folder / 'dbgeng.dll').is_file():
        return folder
    raise ValueError('Windows has no dbgeng.dll')


def choose_python(home, requested, engine):
    wheels = shipped_wheels(home)
    needed = required(wheels)
    sources = [str(x) for x in sorted((home / 'Ghidra/Debug').glob('*/pypkg/src'))]
    environment = dict(os.environ, WINDBG_DIR=str(engine))
    best = None
    problems = []
    for python in pythons(requested):
        run = subprocess.run(
            [str(python), '-c', PROBE, json.dumps(sources), json.dumps(needed)],
            capture_output=True,
            text=True,
            env=environment,
            creationflags=HIDDEN,
        )
        try:
            seen = json.loads(run.stdout.strip().splitlines()[-1])
        except (IndexError, ValueError):
            problems.append(f'{python} did not run')
            continue
        version = '.'.join(map(str, seen['version']))
        if not seen['error']:
            return python, version
        tag = 'cp' + ''.join(map(str, seen['version']))
        packages, unsuited = [], []
        for name in needed:
            if name in seen['have']:
                continue
            fits = [w for w in wheels.get(name, []) if w[1].startswith('py') or w[1] == tag]
            (packages if fits else unsuited).append((name, fits[-1] if fits else None))
        if unsuited:
            problems.append(f'Python {version} has no {unsuited[0][0]} package in this Ghidra')
        elif not packages:
            problems.append(f'{python}: {seen["error"]}')
        elif best is None or seen['version'] > best[0]:
            best = (seen['version'], python, packages)
    if best is None:
        raise ValueError('No Python can run Ghidra\'s debugger. ' + '. '.join(problems))
    version, python, packages = best
    folders = sorted({str(x[1][2].parent) for x in packages})
    command = ' '.join(
        [f'& "{python}" -m pip install --no-index']
        + [f'--find-links "{x}"' for x in folders]
        + [f'{name}=={item[0]}' for name, item in packages]
    )
    names = [f'{name} {item[0]}' for name, item in packages]
    raise Missing(
        f'Ghidra\'s debugger needs {len(names)} Python packages in {python}. Ghidra ships them, nothing is downloaded. '
        'RUT does not install them by itself: run the command below in PowerShell if you agree, then try again.',
        names,
        command,
    )


# ---- the target

kernel = ctypes.WinDLL('kernel32', use_last_error=True) if os.name == 'nt' else None
QUERY_LIMITED = 0x1000
ALL_ACCESS = 0x1FFFFF
ACCESS_DENIED = 5


def open_process(pid, access):
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.OpenProcess.argtypes = (wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)
    kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
    return kernel.OpenProcess(access, False, pid)


def process_image(pid):
    handle = open_process(pid, QUERY_LIMITED)
    if not handle:
        code = ctypes.get_last_error()
        if code == ACCESS_DENIED:
            raise ValueError(f'Windows does not let RUT read process {pid}. It is protected or runs as administrator.')
        raise ValueError(f'Process {pid} is no longer running')
    try:
        size = wintypes.DWORD(32768)
        text = ctypes.create_unicode_buffer(size.value)
        kernel.QueryFullProcessImageNameW.argtypes = (
            wintypes.HANDLE,
            wintypes.DWORD,
            wintypes.LPWSTR,
            ctypes.POINTER(wintypes.DWORD),
        )
        if not kernel.QueryFullProcessImageNameW(handle, 0, text, ctypes.byref(size)):
            raise ValueError(f'Windows does not name the program of process {pid} (error {ctypes.get_last_error()})')
        return Path(text.value)
    finally:
        kernel.CloseHandle(handle)


def check_debuggable(pid):
    handle = open_process(pid, ALL_ACCESS)
    if not handle:
        raise ValueError(
            f'Process {pid} refuses a debugger (Windows error {ctypes.get_last_error()}). '
            'It is protected or runs as administrator while RUT does not. RUT does not bypass this.'
        )
    try:
        present = wintypes.BOOL()
        kernel.CheckRemoteDebuggerPresent.argtypes = (wintypes.HANDLE, ctypes.POINTER(wintypes.BOOL))
        if kernel.CheckRemoteDebuggerPresent(handle, ctypes.byref(present)) and present.value:
            raise ValueError('Another debugger is already attached to this game. Detach it first.')
    finally:
        kernel.CloseHandle(handle)


def running_anticheat():
    """Display names of the anti-cheat services (foundation/profiles/anticheat-services.json) that run now."""
    services = json.loads((Path(__file__).resolve().parents[3] / 'foundation/profiles/anticheat-services.json').read_text(encoding='utf-8'))['services']
    api = ctypes.WinDLL('advapi32', use_last_error=True)
    for name in ('OpenSCManagerW', 'OpenServiceW'):
        getattr(api, name).restype = wintypes.HANDLE
    api.OpenSCManagerW.argtypes = (wintypes.LPCWSTR, wintypes.LPCWSTR, wintypes.DWORD)
    api.OpenServiceW.argtypes = (wintypes.HANDLE, wintypes.LPCWSTR, wintypes.DWORD)
    api.QueryServiceStatus.argtypes = (wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD * 7))
    api.CloseServiceHandle.argtypes = (wintypes.HANDLE,)
    manager = api.OpenSCManagerW(None, None, 1)  # SC_MANAGER_CONNECT
    if not manager:
        raise ValueError(f'Windows does not list its services (error {ctypes.get_last_error()})')
    found = []
    try:
        for name, label in services.items():
            service = api.OpenServiceW(manager, name, 4)  # SERVICE_QUERY_STATUS
            if not service:
                continue
            state = (wintypes.DWORD * 7)()
            if api.QueryServiceStatus(service, ctypes.byref(state)) and state[1] != 1:  # SERVICE_STOPPED
                found.append(label)
            api.CloseServiceHandle(service)
    finally:
        api.CloseServiceHandle(manager)
    return sorted(set(found))


def check_target(request):
    """The options for Ghidra's launcher script, after every refusal that can be known beforehand."""
    blocked = running_anticheat()
    if blocked:
        raise ValueError(
            f'{" and ".join(blocked)} is running. RUT does not attach a debugger beside anti-cheat and does not disable it.'
        )
    if request['action'] == 'attach':
        pid = int(request['pid'])
        image = process_image(pid)
        check_debuggable(pid)
        return image, dict(OPT_TARGET_PID=str(pid), OPT_ATTACH_FLAGS='0')
    image = Path(request['executable']).resolve(strict=True)
    directory = Path(request.get('directory') or image.parent).resolve(strict=True)
    # Ghidra's script passes the path to Windows without quotes. Windows then tries every part before a space first.
    parts = str(image).split(' ')
    for i in range(1, len(parts)):
        shorter = ' '.join(parts[:i])
        for other in (shorter, shorter + '.exe'):
            if Path(other).is_file():
                raise ValueError(f'Windows would start {other} instead, because the game path has a space')
    return image, dict(
        OPT_TARGET_IMG=str(image),
        # An empty variable does not reach Ghidra's script, which then fails; a space does and changes nothing.
        OPT_TARGET_ARGS=request.get('arguments') or ' ',
        OPT_TARGET_DIR=str(directory),
        OPT_CREATE_FLAGS=str(DEBUG_ONLY_THIS_PROCESS | CREATE_PROCESS_NO_DEBUG_HEAP),
    )


# ---- the analyzed project


def find_project(sha, home, chosen, folders):
    if chosen:
        project = Path(chosen).resolve(strict=True)
        if project.suffix.lower() != '.gpr':
            raise ValueError('Choose a Ghidra project file (.gpr)')
        return project
    version = n.digest(home / 'Ghidra/application.properties')
    base = Path(os.environ.get('LOCALAPPDATA', str(Path.home() / '.cache'))) / 'ReSource/native-analysis'
    found, seen = [], set()
    for root in [*map(Path, filter(None, folders)), (rut_paths.WORKSPACE / 'research'), base]:
        if not root.is_dir():
            continue
        for folder, names, files in os.walk(root):
            key = os.path.normcase(os.path.realpath(folder))
            if key in seen:
                names.clear()
                continue
            seen.add(key)
            names[:] = [x for x in names if not x.endswith('.rep') and x != 'export']
            if 'identity.json' not in files:
                continue
            here = Path(folder)
            try:
                identity = json.loads((here / 'identity.json').read_text(encoding='utf-8'))
            except (OSError, ValueError):
                continue
            if not isinstance(identity, dict) or identity.get('binarySha256') != sha:
                continue
            for project in (here / 'database').glob('*.gpr'):
                try:
                    report = json.loads((here / 'report.json').read_text(encoding='utf-8'))
                except (OSError, ValueError):
                    report = {}
                rank = (
                    identity.get('ghidra') == version,
                    bool(report.get('decompilationComplete')),
                    bool(report.get('passed')),
                    project.stat().st_mtime,
                )
                found.append((rank, project))
    if not found:
        raise ValueError(
            f'No analyzed Ghidra project for this exact file (SHA-256 {sha}). '
            'Run Analyze on it first, or choose the project file.'
        )
    return max(found)[1]


def held(file):
    """True while another process holds a lock on the file."""
    import msvcrt

    try:
        with open(file, 'r+b') as handle:
            msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
            handle.seek(0)
            msvcrt.locking(handle.fileno(), msvcrt.LK_UNLCK, 1)
    except FileNotFoundError:
        return False
    except OSError:
        return True
    return False


# ---- start


def start_ghidra(home, project, session):
    java, classes = n.compiled_adapter(home, ('ResourceGhidraLive.java',), session / 'compiler.log', debug=True)
    vmargs = []
    for line in (home / 'support/launch.properties').read_text().splitlines():
        key, _, value = line.partition('=')
        if key in ('VMARGS', 'VMARGS_WINDOWS') and value:
            vmargs.append(value)
    # Same class path as Ghidra's own start script plus the adapter; Ghidra adds its modules itself.
    path = os.pathsep.join([str(home / 'Ghidra/Framework/Utility/lib/Utility.jar'), str(classes)])
    arguments = [*vmargs, '-cp', path, 'ghidra.Ghidra', 'ResourceGhidraLive', str(project), str(session)]
    file = session / 'java-arguments.txt'
    file.write_text('\n'.join(json.dumps(x, ensure_ascii=False) for x in arguments), encoding='utf-8')
    with (session / 'ghidra.log').open('wb') as log:
        return subprocess.Popen(
            [str(java), '@' + str(file)],
            stdin=subprocess.DEVNULL,
            stdout=log,
            stderr=subprocess.STDOUT,
            creationflags=HIDDEN | getattr(subprocess, 'CREATE_NEW_PROCESS_GROUP', 0),
        )


def run(session, request, status):
    previous = {}
    alive = held(session / 'alive.lock')
    if alive:
        previous = json.loads((session / 'status.json').read_text(encoding='utf-8'))
        if previous.get('state') == 'connected':
            raise RuntimeError('Ghidra is still connected to a game. Detach first.')
    status.value.update({k: previous[k] for k in ('ghidraPid', 'project') if k in previous})
    status.step('tools', 'Check Ghidra')
    home = ghidra_tools(request.get('ghidra'))
    engine = debug_engine()
    python, version = choose_python(home, request.get('python'), engine)
    status.done(f'{home.name} with Python {version}')

    status.step('target', 'Check the game')
    image, options = check_target(request)
    sha = n.digest(image)
    status.done(str(image))

    status.step('project', 'Find its analyzed project')
    project = find_project(sha, home, request.get('project'), request.get('folders') or [])
    if alive and os.path.normcase(previous.get('project', '')) != os.path.normcase(str(project)):
        raise ValueError('The Ghidra that RUT opened shows another project. Close it, then try again.')
    if not alive and held(project.with_suffix('.lock')):
        raise ValueError(f'{project} is open in another Ghidra. Close it there, then try again.')
    status.value['project'] = str(project)
    status.done(str(project))

    game = request['action'] == 'launch' and live_other.is_game(image)
    if game:  # a test game like every other: it goes on after script errors and shows no error box
        own = shlex.split(options['OPT_TARGET_ARGS'], posix=False)
        options['OPT_TARGET_ARGS'] = ' '.join(live_other.options(image, own, HOLDER))
    options.update(OPT_PYTHON_EXE=str(python), WINDBG_DIR=str(engine))
    command = dict(action=request['action'], executable=str(image), sha256=sha, options=options)
    if request['action'] == 'attach':
        command['pid'] = int(request['pid'])
    if alive:
        if game:
            live_other.follow(image, HOLDER, previous['ghidraPid'], session / 'game.log')
        n.write(session / 'command.json', command)
        return
    status.step('start', 'Start Ghidra')
    (session / 'command.json').unlink(missing_ok=True)
    child = start_ghidra(home, project, session)
    status.value['ghidraPid'] = child.pid
    status.done(f'Process {child.pid}')
    if game:
        live_other.follow(image, HOLDER, child.pid, session / 'game.log')
    n.write(session / 'command.json', command)
    while not held(session / 'alive.lock'):
        if child.poll() is not None:
            log = (session / 'ghidra.log').read_text(encoding='utf-8', errors='replace').strip().splitlines()
            raise ValueError('Ghidra closed while starting. ' + (log[-1] if log else ''))
        time.sleep(0.1)


def main(argv):
    import argparse

    p = argparse.ArgumentParser(prog='native-analysis ghidra-live', description=__doc__)
    p.add_argument('--session', required=True)
    a = p.parse_args(argv)
    session = Path(a.session).resolve(strict=True)
    request = json.loads((session / 'request.json').read_text(encoding='utf-8'))
    if request.get('action') not in LAUNCHERS:
        raise ValueError('The request needs action attach or launch')
    status = Status(session, request)
    try:
        run(session, request, status)
    except RuntimeError as error:  # another game is connected: its status stays as it is
        print(error, file=sys.stderr)
        return 1
    except Missing as error:
        status.fail(str(error), **error.more)
        return 1
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        status.fail(str(error))
        return 1
    return 0

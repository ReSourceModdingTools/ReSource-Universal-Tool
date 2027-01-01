#!/usr/bin/env python3
"""Loads mod packages on a map together with every installed mod, in a hard-linked copy of the game.

  package_map_load.py --game GAME --work DIR --map MAP [--package DIR]... [--on MOD]... [--off MOD]... [--keep]

GAME is only read. A package is a folder with the layout of the game folder (mods/, bin/, ...).
Passes when the map reaches the spawn state, the game is still running afterwards and no script error came.
The game's own error box is read, so a fatal error is reported with its text.
"""
import argparse, collections, ctypes, glob, os, re, shutil, struct, subprocess, sys, threading, time
from ctypes import wintypes as W
from pathlib import Path

sys.path[:0] = [str(Path(__file__).resolve().parents[1]), str(Path(__file__).resolve().parents[1] / 'foundation/scripts')]
from foundation.runtime_diagnostics import live_cli, live_log  # noqa: E402

# containers the game only reads: these are linked. Everything else can be written by the game and is copied.
LINKED = {'.rpak', '.starpak', '.vpk', '.mstr', '.mbnk', '.bsp', '.bsp_lump', '.bik', '.dll', '.dds'}
UNUSED = {'.log', '.pdb', '.lib', '.obj', '.iobj', '.pch', '.ipch', '.dmp', '.bak', '.id0', '.id1', '.nam', '.til', '.jsonl', '.html', '.db'}
UNUSED_DIRS = {'logs', 'screenshots', 'debugger', 'ReSourceGraphicsDebug', 'resource-map-mod-backups', 'r5sdkbuildstuff', '.resource-universal-plugins'}


def make_copy(game, copy):
    """Returns the mods that can't be copied completely, with the first unreadable file of each."""
    left, linked, copied = {}, 0, 0

    def leave_out(rel):                    # a mod is copied whole or not at all
        part = rel.split('/')
        left.setdefault('/'.join(part[:2]) if part[0] == 'mods' else rel, rel)

    def closed(error):
        leave_out(os.path.relpath(error.filename, game).replace('\\', '/'))
    for folder, dirs, files in os.walk(game, onerror=closed):
        rel = os.path.relpath(folder, game).replace('\\', '/')
        rel = '' if rel == '.' else rel + '/'
        dirs[:] = [d for d in dirs if d not in UNUSED_DIRS and not d.startswith('backup.')]
        os.makedirs(os.path.join(copy, rel), exist_ok=True)
        for name in files:
            ext = os.path.splitext(name)[1].lower()
            if ext in UNUSED or '.before-' in name or '.rebuilt-' in name or '.bak-' in name:
                continue
            source, target = os.path.join(folder, name), os.path.join(copy, rel, name)
            try:
                if ext in LINKED:
                    os.link(source, target); linked += 1
                else:
                    shutil.copyfile(source, target); copied += os.path.getsize(target)
            except PermissionError:
                leave_out(rel + name)
    print(f'copy: {linked} linked, {copied / 1e6:.0f} MB copied')
    for item in left:
        if item.startswith('mods/'):
            shutil.rmtree(os.path.join(copy, item), ignore_errors=True)
        print('NOT IN THE COPY, unreadable:', item, '(' + left[item] + ')')
    return left


def add_package(package, copy):
    for folder, _, files in os.walk(package):
        rel = os.path.relpath(folder, package)
        os.makedirs(os.path.join(copy, rel), exist_ok=True)
        for name in files:
            target = os.path.join(copy, rel, name)
            if os.path.exists(target):
                os.remove(target)          # never write into a linked file
            link = os.path.splitext(name)[1].lower() in LINKED
            (os.link if link else shutil.copyfile)(os.path.join(folder, name), target)


def set_mods(copy, on, off):
    path = os.path.join(copy, 'mods/mods.vdf')
    text = open(path, encoding='utf-8').read()
    for name, value in [(n, '1') for n in on] + [(n, '0') for n in off]:
        text, count = re.subn(r'("' + re.escape(name) + r'"\s+)"[01]"', r'\g<1>"' + value + '"', text)
        if not count:
            text = text.rstrip()[:-1] + f'\t"{name}"\t\t"{value}"\n}}\n'
    open(path, 'w', encoding='utf-8', newline='\n').write(text)


k = ctypes.WinDLL('kernel32', use_last_error=True); nt = ctypes.WinDLL('ntdll'); u = ctypes.WinDLL('user32', use_last_error=True)
V, S = ctypes.c_void_p, ctypes.c_size_t
k.ReadProcessMemory.argtypes = [V, V, V, S, V]; k.WriteProcessMemory.argtypes = [V, V, V, S, V]
k.VirtualProtectEx.argtypes = [V, V, S, W.DWORD, V]
nt.NtQueryInformationProcess.argtypes = [V, ctypes.c_int, V, W.ULONG, V]; nt.NtResumeProcess.argtypes = [V]
u.CreateDesktopW.restype = V; u.CreateDesktopW.argtypes = [W.LPCWSTR, V, V, W.DWORD, W.DWORD, V]; u.SetThreadDesktop.argtypes = [V]


class STARTUP(ctypes.Structure):
    _fields_ = [('cb', W.DWORD), ('r', W.LPWSTR), ('desk', W.LPWSTR), ('title', W.LPWSTR)] + \
        [(c, W.DWORD) for c in 'x y w h cx cy fill flags'.split()] + \
        [('show', W.WORD), ('n2', W.WORD), ('p2', V), ('i', V), ('o', V), ('e', V)]


class PROCESS(ctypes.Structure):
    _fields_ = [('h', V), ('t', V), ('pid', W.DWORD), ('tid', W.DWORD)]


class Game:
    """The game on its own desktop and with its own settings folder, so it can't touch the user's."""
    def __init__(self, exe, args, cwd, folders, desktop):
        data = open(exe, 'rb').read()
        self.desk = u.CreateDesktopW(desktop, None, None, 0, 0x10000000, None)
        si, pi = STARTUP(), PROCESS(); si.cb = ctypes.sizeof(si); si.desk = desktop
        line = ctypes.create_unicode_buffer(subprocess.list2cmdline([exe] + args))
        if not self.desk or not k.CreateProcessW(None, line, None, None, False, 0x4000 | 4, None, cwd, ctypes.byref(si), ctypes.byref(pi)):
            raise ctypes.WinError(ctypes.get_last_error())
        self.h, self.pid, self.code, self.added = pi.h, pi.pid, None, None
        try:
            info, base = (ctypes.c_uint64 * 6)(), ctypes.c_uint64()
            nt.NtQueryInformationProcess(self.h, 0, info, 48, None)
            k.ReadProcessMemory(self.h, info[1] + 16, ctypes.byref(base), 8, None)
            self.base = base.value
            for old, new in folders:
                old, new = b'/Respawn/' + old + b'\0', b'/Respawn/' + new + b'\0'
                assert data.count(old) == 1 and len(old) == len(new), 'settings folder name not found once in the exe'
                at, prot = base.value + self.rva(data, data.index(old)), W.DWORD()
                k.VirtualProtectEx(self.h, at, len(old), 4, ctypes.byref(prot))
                k.WriteProcessMemory(self.h, at, new, len(new), None)
                k.VirtualProtectEx(self.h, at, len(old), prot.value, ctypes.byref(prot))
                back = ctypes.create_string_buffer(len(new))
                k.ReadProcessMemory(self.h, at, back, len(new), None)
                assert back.raw == new, 'settings folder not redirected'
        except BaseException:
            self.stop(); raise
        nt.NtResumeProcess(self.h)

    @staticmethod
    def rva(data, at):
        pe, = struct.unpack_from('<I', data, 60); count, = struct.unpack_from('<H', data, pe + 6); opt, = struct.unpack_from('<H', data, pe + 20)
        for i in range(count):
            va, size, raw = struct.unpack_from('<III', data, pe + 24 + opt + 40 * i + 12)
            if raw <= at < raw + size:
                return at - raw + va
        raise ValueError('not in a section')

    def read(self, at, size):
        data, got = ctypes.create_string_buffer(size), S()
        return data.raw if k.ReadProcessMemory(self.h, V(at), data, size, ctypes.byref(got)) else None

    def materials(self):
        """Material objects in use: the engine's own pool plus the pool that the Engine Capacity plugin adds to it.
        A pool is (free head, high water, stride, capacity, buffer, used); Season 3 exe, allocator at image offset 0x27181348."""
        pools, own = [], self.read(self.base + 0x27181348 + 16, 32)
        if not own: return None
        pools.append(struct.unpack('<4IQI', own[:28]))
        if not self.added:
            self.find_added_pool()
        if self.added:
            more = self.read(self.added, 32)
            if more: pools.append(struct.unpack('<4IQI', more[:28]))
        return sum(pool[5] for pool in pools), sum(pool[3] for pool in pools)

    def find_added_pool(self):
        names, need = (W.HMODULE * 1024)(), W.DWORD()
        psapi = ctypes.WinDLL('psapi'); psapi.EnumProcessModulesEx.argtypes = [V, V, W.DWORD, V, W.DWORD]
        psapi.GetModuleBaseNameW.argtypes = [V, V, W.LPWSTR, W.DWORD]; psapi.GetModuleInformation.argtypes = [V, V, V, W.DWORD]
        if not psapi.EnumProcessModulesEx(self.h, names, ctypes.sizeof(names), ctypes.byref(need), 3): return
        for module in names[:need.value // 8]:
            name = ctypes.create_unicode_buffer(260); psapi.GetModuleBaseNameW(self.h, module, name, 260)
            if name.value.lower() != 'resource_s3_asset_limit.dll': continue
            info = (ctypes.c_uint64 * 3)(); psapi.GetModuleInformation(self.h, module, info, 24)
            image = self.read(module, info[1] & 0xffffffff) or b''
            # the added pool has the engine's stride (0x130) and its buffer lies outside the exe and the plugin
            for at in range(0, len(image) - 32, 8):
                head, high, stride, capacity, buffer, used = struct.unpack_from('<4IQI', image, at)
                if stride == 0x130 and capacity and high == capacity - 1 and head <= capacity and used <= capacity and buffer and not buffer & 0xffff:
                    self.added = module + at; return

    def poll(self):
        if self.code is None and k.WaitForSingleObject(V(self.h), 0) == 0:
            c = W.DWORD(); k.GetExitCodeProcess(V(self.h), ctypes.byref(c)); self.code = c.value
        return self.code

    def stop(self):
        k.TerminateProcess(V(self.h), 77); k.WaitForSingleObject(V(self.h), 15000)

    def boxes(self, found):
        """Collects the text of this game's error boxes until it ends."""
        kind = ctypes.WINFUNCTYPE(ctypes.c_bool, W.HWND, W.LPARAM)

        def text(h, _):
            b, r = ctypes.create_unicode_buffer(4096), S()
            u.SendMessageTimeoutW(W.HWND(h), 13, S(4096), b, 2, 300, ctypes.byref(r))
            if b.value and b.value not in found: found.append(b.value)
            return True

        def window(h, _):
            pid, name = W.DWORD(), ctypes.create_unicode_buffer(64)
            u.GetWindowThreadProcessId(W.HWND(h), ctypes.byref(pid)); u.GetClassNameW(W.HWND(h), name, 64)
            if pid.value == self.pid and name.value == '#32770':
                text(h, 0); u.EnumChildWindows(W.HWND(h), child, 0)
            return True
        child, top = kind(text), kind(window)
        u.SetThreadDesktop(self.desk)
        while self.poll() is None:
            u.EnumWindows(top, 0); time.sleep(0.03)


def remove(path):
    for _ in range(20):                    # Windows frees the files of an ended process late
        shutil.rmtree(path, ignore_errors=True)
        if not os.path.exists(path): return
        time.sleep(1)
    print('STILL THERE:', path)


def run(copy, game_map, port, seconds, settle):
    saved = os.path.join(os.environ['USERPROFILE'], 'Saved Games', 'Respawn')
    tag = f'{port:04x}'
    folders = [(b'Apex_fnf', ('Apex' + tag).encode()), (b'Apex', tag.encode())]
    own = [os.path.join(saved, new.decode()) for _, new in folders]
    for path in own:
        if os.path.exists(path): sys.exit('settings folder of an earlier run is still there: ' + path)
    spawned = code = None
    logs = os.path.join(copy, 'platform/logs'); shutil.rmtree(logs, ignore_errors=True)
    found, fill, state, start, game = [], [], '', time.time(), None
    try:
        os.makedirs(own[0] + '/local'); os.makedirs(own[1] + '/local')
        for name in ('settings.cfg', 'videoconfig.txt'):
            source = os.path.join(saved, 'Apex_fnf/local', name)
            if os.path.isfile(source): shutil.copyfile(source, os.path.join(own[0], 'local', name))
        game = Game(os.path.join(copy, 'r5apex.exe').replace('/', '\\'), ['-multiple', '-allowmultiple', '-port', str(port), '+clientport', str(port + 10),
                    *live_log.GAMES['apex']['liveTest']['arguments'].split(), '-windowed', '-w', '640', '-h', '360', '-nosound', '+map', game_map], copy.replace('/', '\\'), folders, 'rut' + tag)
        threading.Thread(target=game.boxes, args=(found,), daemon=True).start()
        spawned = None
        while time.time() - start < seconds and game.poll() is None:
            time.sleep(0.25)
            ids = game.materials()
            if ids and (not fill or fill[-1][1] != ids): fill.append((round(time.time() - start, 1), ids))
            if found: time.sleep(6); break           # the log is written every 5 s
            state = ''.join(open(f, errors='replace').read() for f in glob.glob(logs + '/*/*.log'))
            if 'SIGNONSTATE_SPAWN' in state: spawned = spawned or time.time()
            if spawned and time.time() - spawned > settle: break
        code = game.poll()
    finally:
        if game and game.poll() is None: game.stop()
        for path in own: remove(path)
    state = ''.join(open(f, errors='replace').read() for f in glob.glob(logs + '/*/*.log'))
    try:
        errors = live_log.count_errors(live_log.Reader(copy).new())
    except ValueError as error:  # the game wrote no log
        errors = dict(count=0, bySide={}, different=[]); print(error)
    good = spawned is not None and code is None and not found and not errors['count']
    print('PASS' if good else 'FAIL', f'{game_map}: spawned={spawned is not None} seconds={time.time() - start:.0f} ended by itself={code}')
    for text in found: print('error box:', text)
    if errors['count']: print(live_cli.errors_text(errors))
    print('materials in use of the room for them (seconds, (used, room)):', fill[:3], '...', fill[-5:])
    if fill: print('most materials in use:', max(count[1][0] for count in fill))
    paks = list(dict.fromkeys(re.findall(r"Loading pak file: '([^']+)'", state)))
    print(f'{len(paks)} paks in the log, last: {paks[-1:]}')
    return good


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument('--game', required=True); a.add_argument('--work', required=True); a.add_argument('--map', required=True)
    a.add_argument('--package', action='append', default=[]); a.add_argument('--on', action='append', default=[]); a.add_argument('--off', action='append', default=[])
    a.add_argument('--port', type=int, default=37275); a.add_argument('--seconds', type=int, default=280)
    a.add_argument('--settle', type=int, default=20, help='seconds the game must keep running after the spawn')
    a.add_argument('--keep', action='store_true', help='keep the copy, and use the one that is there')
    o = a.parse_args()
    copy = os.path.abspath(os.path.join(o.work, 'game'))
    if os.path.normcase(copy).startswith(os.path.normcase(os.path.abspath(o.game))): sys.exit('the work folder is inside the game')
    if not os.path.exists(copy): make_copy(os.path.abspath(o.game), copy)
    elif not o.keep: sys.exit('there is a copy already; use --keep or delete it: ' + copy)
    for package in o.package: add_package(os.path.abspath(package), copy)
    set_mods(copy, o.on, o.off)
    good = run(copy, o.map, o.port, o.seconds, o.settle)
    if not o.keep: remove(copy)
    return 0 if good else 1


if __name__ == '__main__':
    sys.exit(main())

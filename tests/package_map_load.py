#!/usr/bin/env python3
"""Loads mod packages on a map together with every installed mod, in a hard-linked copy of the game.

  package_map_load.py --game GAME --work DIR --map MAP [--package DIR]... [--on MOD]... [--off MOD]... [--keep]

GAME is only read. A package is a folder with the layout of the game folder (mods/, bin/, ...).
Passes when the map reaches the spawn state, the game is still running afterwards and no script error came.
The game's own error box is read, so a fatal error is reported with its text.
"""
import argparse, ctypes, glob, os, re, shutil, struct, sys, time
from ctypes import wintypes as W
from pathlib import Path

sys.path[:0] = [str(Path(__file__).resolve().parents[1]), str(Path(__file__).resolve().parents[1] / 'foundation/scripts')]
from foundation.runtime_diagnostics import live_game, live_notice, live_process  # noqa: E402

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


class Materials:
    """Counts the material objects of the running game, which live_game started apart."""
    def __init__(self, game):
        self.game, self.added = game, None

    def count(self):
        """Material objects in use: the engine's own pool plus the pool that the Engine Capacity plugin adds to it.
        A pool is (free head, high water, stride, capacity, buffer, used); Season 3 exe, allocator at image offset 0x27181348."""
        pools, own = [], self.game.read(self.game.base + 0x27181348 + 16, 32)
        if not own: return None
        pools.append(struct.unpack('<4IQI', own[:28]))
        if not self.added:
            self.find_added_pool()
        if self.added:
            more = self.game.read(self.added, 32)
            if more: pools.append(struct.unpack('<4IQI', more[:28]))
        return sum(pool[5] for pool in pools), sum(pool[3] for pool in pools)

    def find_added_pool(self):
        names, need, V, handle = (W.HMODULE * 1024)(), W.DWORD(), ctypes.c_void_p, self.game.handle
        psapi = ctypes.WinDLL('psapi'); psapi.EnumProcessModulesEx.argtypes = [V, V, W.DWORD, V, W.DWORD]
        psapi.GetModuleBaseNameW.argtypes = [V, V, W.LPWSTR, W.DWORD]; psapi.GetModuleInformation.argtypes = [V, V, V, W.DWORD]
        if not psapi.EnumProcessModulesEx(handle, names, ctypes.sizeof(names), ctypes.byref(need), 3): return
        for module in names[:need.value // 8]:
            name = ctypes.create_unicode_buffer(260); psapi.GetModuleBaseNameW(handle, module, name, 260)
            if name.value.lower() != 'resource_s3_asset_limit.dll': continue
            info = (ctypes.c_uint64 * 3)(); psapi.GetModuleInformation(handle, module, info, 24)
            image = self.game.read(module, info[1] & 0xffffffff) or b''
            # the added pool has the engine's stride (0x130) and its buffer lies outside the exe and the plugin
            for at in range(0, len(image) - 32, 8):
                head, high, stride, capacity, buffer, used = struct.unpack_from('<4IQI', image, at)
                if stride == 0x130 and capacity and high == capacity - 1 and head <= capacity and used <= capacity and buffer and not buffer & 0xffff:
                    self.added = module + at; return


def remove(path):
    for _ in range(20):                    # Windows frees the files of an ended process late
        shutil.rmtree(path, ignore_errors=True)
        if not os.path.exists(path): return
        time.sleep(1)
    print('STILL THERE:', path)


def run(copy, game_map, seconds, settle):
    logs = os.path.join(copy, 'platform/logs'); shutil.rmtree(logs, ignore_errors=True)
    found, fill, state, start, spawned, code = [], [], '', time.time(), None, None
    begun = live_game.begin(copy, game_map, '-windowed -w 640 -h 360 -nosound', holder='package-map-load', configured='+map {map}', apart=True)
    watch = live_notice.Watch(begun, lambda text: print(text, flush=True), seconds)
    try:
        materials = Materials(begun.process)
        while time.time() - start < seconds and begun.alive():
            time.sleep(0.25)
            ids = materials.count()
            if ids and (not fill or fill[-1][1] != ids): fill.append((round(time.time() - start, 1), ids))
            found += [text for text in live_process.boxes(begun.process.pid, begun.ours['desktop']) if text not in found]
            if found: time.sleep(6); break           # the log is written every 5 s
            state = ''.join(open(f, errors='replace').read() for f in glob.glob(logs + '/*/*.log'))
            if 'SIGNONSTATE_SPAWN' in state: spawned = spawned or time.time()
            if spawned and time.time() - spawned > settle: break
        code = begun.process.poll()
    finally:
        end = watch.finish(20)
    state = ''.join(open(f, errors='replace').read() for f in glob.glob(logs + '/*/*.log'))
    good = spawned is not None and code is None and not found and end.get('passed', False)
    print('PASS' if good else 'FAIL', f'{game_map}: spawned={spawned is not None} seconds={time.time() - start:.0f} ended by itself={code}')
    for text in found: print('error box:', text)
    print('materials in use of the room for them (seconds, (used, room)):', fill[:3], '...', fill[-5:])
    if fill: print('most materials in use:', max(count[1][0] for count in fill))
    paks = list(dict.fromkeys(re.findall(r"Loading pak file: '([^']+)'", state)))
    print(f'{len(paks)} paks in the log, last: {paks[-1:]}')
    return good


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument('--game', required=True); a.add_argument('--work', required=True); a.add_argument('--map', required=True)
    a.add_argument('--package', action='append', default=[]); a.add_argument('--on', action='append', default=[]); a.add_argument('--off', action='append', default=[])
    a.add_argument('--seconds', type=int, default=280)
    a.add_argument('--settle', type=int, default=20, help='seconds the game must keep running after the spawn')
    a.add_argument('--keep', action='store_true', help='keep the copy, and use the one that is there')
    o = a.parse_args()
    copy = os.path.abspath(os.path.join(o.work, 'game'))
    if os.path.normcase(copy).startswith(os.path.normcase(os.path.abspath(o.game))): sys.exit('the work folder is inside the game')
    if not os.path.exists(copy): make_copy(os.path.abspath(o.game), copy)
    elif not o.keep: sys.exit('there is a copy already; use --keep or delete it: ' + copy)
    for package in o.package: add_package(os.path.abspath(package), copy)
    set_mods(copy, o.on, o.off)
    good = run(copy, o.map, o.seconds, o.settle)
    if not o.keep: remove(copy)
    return 0 if good else 1


if __name__ == '__main__':
    sys.exit(main())

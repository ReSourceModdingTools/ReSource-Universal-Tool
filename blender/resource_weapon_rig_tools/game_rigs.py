# SPDX-License-Identifier: GPL-3.0-or-later
"""Respawn's rigs, taken from the installed game's packs with ReSource Universal Tool.

Rigs that mods bring along, such as ported ones, count too. They are kept in the user's local ReSource folder. Only packs that are new or changed are read again.
"""
import csv
import hashlib
import json
import os
import re
import shutil
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor

STORE = os.path.join(os.environ.get('LOCALAPPDATA', tempfile.gettempdir()), 'ReSource Universal Tool', 'blender-rigs')
INDEX = os.path.join(STORE, 'index.json')
MADE = os.path.join(STORE, 'made.json')
PACK = re.compile(r'(.+?)(?:\((\d+)\))?\.rpak', re.IGNORECASE)
VERSION = 2     # of the index and the folders beside it
AT_ONCE = 4     # packs are unpacked in memory, so only a few at a time


class GameError(Exception):
    pass


def run(tool, *arguments, folder=None):
    return subprocess.run([tool, *arguments], cwd=folder, capture_output=True, text=True, errors='replace',
                          creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))


def game_folder(tool):
    found = re.search(r'^Game: (.+)$', run(tool, 'setup').stdout, re.MULTILINE)
    if not found or not os.path.isdir(found[1].strip()):
        raise GameError('ReSource Universal Tool does not know where the game is. Open it once and choose the game')
    return found[1].strip()


def opened(tool, folder, names):
    """Of these packs of a folder, the ones the game opens. An update can leave patches of older versions behind."""
    if not any(PACK.fullmatch(name)[2] for name in names):
        return names
    result = run(tool, 'packages', folder)
    if result.returncode:
        raise GameError(f'The packs in {folder} could not be read: {result.stderr.strip()}')
    known = {os.path.basename(line.strip()).lower() for line in result.stdout.splitlines()}
    return [name for name in names if name.lower() in known]


def packs(tool, folder):
    """The newest patch of every pack that the game opens: {file name: [size, time]}."""
    newest = {}
    with os.scandir(folder) as entries:
        entries = {entry.name: entry for entry in entries if PACK.fullmatch(entry.name) and entry.is_file()}
        for entry in map(entries.get, opened(tool, folder, list(entries))):
            name = PACK.fullmatch(entry.name)
            if name:
                number = int(name[2] or 0)
                if number >= newest.get(name[1].lower(), (0,))[0]:
                    newest[name[1].lower()] = (number, entry.name, entry.stat())
    return {name: [stat.st_size, stat.st_mtime_ns] for _, name, stat in newest.values()}


def pack_files(tool, folder, skipped=()):
    """{pack path: [size, time]} of the game and its mods, without the skipped mods."""
    found = {}
    places = [root for root, _, _ in os.walk(os.path.join(folder, 'paks', 'Win64'))]
    mods = os.path.join(folder, 'mods')
    if os.path.isdir(mods):
        for entry in sorted(os.scandir(mods), key=lambda entry: entry.name.lower()):
            # The game takes a folder for a mod by its mod.vdf.
            if entry.is_dir() and entry.name.lower() not in skipped and os.path.isfile(os.path.join(entry.path, 'mod.vdf')):
                # The server's own packs (Win64_server) hold the same files again.
                places += [root for root, _, _ in os.walk(entry.path)
                           if 'win64' in os.path.relpath(root, entry.path).lower().replace('\\', '/').split('/')]
    for place in places:
        for name, stamp in packs(tool, place).items():
            found[os.path.join(place, name).replace('\\', '/')] = stamp
    return found


def load(path, empty):
    try:
        with open(path, encoding='utf-8') as stream:
            return json.load(stream)
    except (OSError, ValueError):
        return empty


def save(path, value):
    os.makedirs(STORE, exist_ok=True)
    with open(path + '.new', 'w', encoding='utf-8', newline='\n') as stream:
        json.dump(value, stream)
    os.replace(path + '.new', path)


def read_table(path, names):
    """{pack: [[asset name, guid]]} from a list written by ReSource Universal Tool. It names packs without folder."""
    found = {name: [] for name in names}
    packs = {os.path.basename(name).lower(): name for name in names}
    with open(path, encoding='utf-8', newline='') as stream:
        for row in csv.DictReader(stream):
            found[packs[row['file_name'].lower()]].append([row['asset_name'], row['guid']])
    return found


def in_groups(work, names):
    """work(names) -> {name: result}, a few groups at once."""
    # The command line of 1 call has a limit, so a group is kept short. Packs of different mods can have
    # the same file name, and those go into different groups.
    groups = []
    for name in names:
        file = os.path.basename(name).lower()
        group = next((group for group in groups if len(group) < 60 and file not in group), None)
        if group is None:
            groups.append(group := {})
        group[file] = name
    groups = [list(group.values()) for group in groups]
    found = {}
    with ThreadPoolExecutor(AT_ONCE) as workers:
        for part in workers.map(work, groups):
            found.update(part)
    return found


def list_assets(tool, kind, names):
    """{pack: [[asset name, guid]]}. A pack that cannot be read has none and does not hide the others."""
    with tempfile.TemporaryDirectory(prefix='resource_list_') as temporary:
        table = os.path.join(temporary, 'assets.csv')
        if run(tool, 'list', *names, '--type', kind, '--format', 'csv', '--list', table).returncode == 0:
            return read_table(table, names)
    if len(names) == 1:
        return {names[0]: []}
    middle = len(names) // 2
    return {**list_assets(tool, kind, names[:middle]), **list_assets(tool, kind, names[middle:])}


def assets(tool, folder, kind, index, skipped=()):
    """{pack: [[size, time], [[asset name, guid]]]} of 1 asset type, kept in the index file until a pack changes."""
    known = load(index, {})
    known = known.get('packs', {}) if known.get('folder') == folder else {}
    now = pack_files(tool, folder, skipped)
    changed = [path for path in now if known.get(path, [None])[0] != now[path]]
    if changed or len(known) != len(now):
        listed = in_groups(lambda names: list_assets(tool, kind, names), changed)
        known = {path: [now[path], listed[path] if path in listed else known[path][1]] for path in now}
        save(index, {'folder': folder, 'packs': known})
    return known


def list_rigs(tool, folder, names):
    """{pack: [rig names]}. A pack that cannot be read has none and does not hide the others."""
    with tempfile.TemporaryDirectory(prefix='resource_rigs_') as temporary:
        table = os.path.join(temporary, 'rigs.csv')
        result = run(tool, 'list', *names, '--type', 'arig', '--format', 'csv', '--list', table, folder=folder)
        if result.returncode == 0:
            return {name: [asset.lower() for asset, _ in rows] for name, rows in read_table(table, names).items()}
    if len(names) == 1:
        return {names[0]: []}
    middle = len(names) // 2
    return {**list_rigs(tool, folder, names[:middle]), **list_rigs(tool, folder, names[middle:])}


def kept(folder, pack):
    """Where the rigs of a pack are kept: the same place below the store as the pack has below the game."""
    return os.path.join(STORE, 'packs', os.path.relpath(pack, folder))


def export_pack(tool, folder, pack):
    """Copies the rigs of 1 pack to the store."""
    target = kept(folder, pack)
    shutil.rmtree(target, ignore_errors=True)
    with tempfile.TemporaryDirectory(prefix='resource_rigs_') as temporary:
        output = os.path.join(temporary, 'out')
        run(tool, 'export', pack, '--match', '.rrig', '--no-auto-dependencies', '--model-format', 'native',
            '--out', output, folder=folder)
        for root, _, files in os.walk(output):
            for file in files:
                if file.lower().endswith('.rrig'):
                    place = os.path.join(target, os.path.relpath(root, output))
                    os.makedirs(place, exist_ok=True)
                    shutil.copyfile(os.path.join(root, file), os.path.join(place, file))


def refresh(tool, folder):
    known = load(INDEX, {})
    if known.get('version') != VERSION or known.get('folder') != folder:
        known = {}
        shutil.rmtree(os.path.join(STORE, 'packs'), ignore_errors=True)
    known = known.get('packs', {})
    now = pack_files(tool, folder)
    changed = [name for name in now if known.get(name, [None])[0] != now[name]]
    gone = [name for name in known if name not in now]
    if not changed and not gone:
        return
    if changed:
        listed = in_groups(lambda names: list_rigs(tool, folder, names), changed)
        with ThreadPoolExecutor(AT_ONCE) as workers:
            holding = [name for name in changed if listed.get(name)]
            list(workers.map(lambda name: export_pack(tool, folder, name), holding))
        for name in changed:
            if not listed.get(name):
                shutil.rmtree(kept(folder, name), ignore_errors=True)
    else:
        listed = {}
    for name in gone:
        shutil.rmtree(kept(folder, name), ignore_errors=True)
    save(INDEX, {'version': VERSION, 'folder': folder, 'packs': {name: [now[name], listed[name] if name in listed else known[name][1]]
                                             for name in now}})


def made_before():
    """Rigs exported from Blender. They are not originals, also after they were packed for the game."""
    return set(load(MADE, []))


def remember_made(signature):
    save(MADE, sorted(made_before() | {signature}))


def find(tool):
    """Files of every different rig in the game and its mods. 2 rigs can have the same name and other bones."""
    folder = game_folder(tool)
    if not os.path.isdir(os.path.join(folder, 'paks', 'Win64')):
        raise GameError(f'The game has no {os.path.join(folder, "paks", "Win64")}')
    refresh(tool, folder)
    seen, result = set(), []
    for root, folders, files in os.walk(os.path.join(STORE, 'packs')):
        folders.sort()
        for file in sorted(files):
            path = os.path.join(root, file)
            with open(path, 'rb') as stream:
                content = hashlib.sha256(stream.read()).digest()
            if content not in seen:
                seen.add(content)
                result.append(path)
    if not result:
        raise GameError("Respawn's rigs could not be read from the game's packs")
    return result

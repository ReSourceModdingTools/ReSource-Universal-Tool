"""The bundled mods that recipes make: side by side, each in its own program, and kept until they are installed.

A made mod is a folder <id>-<key> with what make() left. The key names everything it was made from: the mod's folder, the
game's own files, the source games, RUT's program, and the same of the mods it needs. Which files of RUT the make used stands beside it, see
rut_reads. So a second try after a failure goes on from there, a change of any of them makes the mod again, and nothing else does.
Several installs can run at once and share these folders: each says which ones it counts on (Uses), and only what nobody else counts on is deleted.
The programs share RUT's 1 account of memory and cores: each job asks that.
"""

import functools
import hashlib
import json
import os
import re
import secrets
import shutil
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
from pathlib import Path

import rut_file_lock
import rut_job_log
import rut_paths
import rut_reads
import rut_scratch
import source_folders
import universal_tf2port
from bundled_progress import TAG, Progress, measured
from universal_resources import WorkerLifetime, file_threads

CODE = ('app', 'foundation', 'modules')  # folders of RUT whose files make mods
GAME = ('paks/Win64', 'platform/scripts')  # what of the game is read. What installs change in it belongs to the install
MADE_FOR = 'made-for.txt'  # beside a made mod: the game folder. The key has it too, but nobody can read it there
USED = 'used-of-rut.json'  # beside a made mod: the record of rut_reads
KEPT = re.compile(r'(.+)-(?:[0-9a-f]{16}|([0-9a-f]{32}))')  # the name of a kept mod, see places(). Older ones have 16 digits
IN_USE = '.in-use'  # folder of the store with 1 file for each install and folder that it counts on, see Uses
CHILD = 'RUT_MAKING'  # {mod id: folder} for the program that makes 1 of them


def store():
    return rut_paths.WORKSPACE / 'cache/made-mods'


def _beside(place, ending):
    folder = place.parent / IN_USE
    folder.mkdir(parents=True, exist_ok=True)
    return folder / f'{place.name}.{ending}'


class Uses:
    """The kept mods that 1 install counts on. Nobody deletes them until it ends, in whatever way: Windows removes its files with it."""

    def __init__(self):
        self.files, self.open = {}, ExitStack()

    def __enter__(self):
        return self

    def __exit__(self, *error):
        self.files.clear()
        return self.open.__exit__(*error)

    def add(self, place):
        """Also for a mod that is not made yet. What is there after this stays."""
        if place in self.files:
            return
        try:
            with rut_file_lock.file_lock(_beside(place, 'lock')):  # not in the middle of a deletion
                file = _beside(place, f'{secrets.token_hex(8)}.used')
                self.open.enter_context(rut_file_lock.file_lock(file))
                self.files[place] = file
        except OSError as error:
            rut_job_log.warn(f'{place} could not be marked as in use, so another install can delete it: {error}')


def _files(root, top=''):
    """(path, size, time) of every file, without what programs leave behind."""
    with os.scandir(root) as rows:
        for row in sorted(rows, key=lambda row: row.name):
            if row.is_dir():
                if row.name != '__pycache__' and not row.name.startswith('.'):
                    yield from _files(row.path, f'{top}{row.name}/')
            elif not row.name.endswith(('.pyc', '.log')):
                found = row.stat()
                yield f'{top}{row.name}', found.st_size, found.st_mtime_ns


@rut_reads.unseen
def state(*roots):
    """What a few folders or files hold now, as 1 value."""
    value = hashlib.sha256()
    for root in map(Path, roots):
        rows = _files(root) if root.is_dir() else [(root.name, root.stat().st_size, root.stat().st_mtime_ns)] if root.is_file() else []
        value.update(f'{root}\n'.encode())
        for row in rows:
            value.update(f'{row}\n'.encode())
    return value.hexdigest()


def places(game, mods, order, sources):
    """{id: the folder where the mod of that id is kept} for the mods in order."""
    import bundled_complete

    roots = [rut_paths.HOST, *(game / name for name in GAME)]
    games = {name: list(source_folders.folders(root)) for name, root in sources.items() if root is not None}
    with file_threads() as pool:
        common = ''.join(pool.map(state, roots))
        games = {name: ''.join(pool.map(state, folders)) for name, folders in games.items()}
    keys, code = {}, functools.cache(lambda: state(*(rut_paths.ROOT / name for name in CODE)))

    def key(ident):
        if ident not in keys:
            mod = mods[ident]
            rows = [common, bundled_complete.own_files(mod), *(games.get(s, '') for s in mod['sources']), *(key(n) for n in sorted(mod['needs']))]
            asked = hashlib.sha256('\n'.join(rows).encode()).hexdigest()[:16]
            there = [(found[2], p) for p in sorted(store().glob(f'{ident}-{asked}*')) if (found := KEPT.fullmatch(p.name)) and found[2]]
            keys[ident] = next((last for last, place in there if stays(mod['label'], place)), None) or asked + code()[:16]
        return keys[ident]

    return {ident: store() / f'{ident}-{key(ident)}' for ident in order}


def stays(label, place):
    """Whether all files of RUT that this made mod came from are as they were."""
    try:
        why = rut_reads.changed(json.loads((place / USED).read_bytes()), universal_tf2port.code_versions())
    except (OSError, ValueError):
        why = 'it is not known what was used'
    if why:
        rut_job_log.info(f'{label} is made again: {why}')
    return not why


def _made_for(place):
    """The game folder that a kept mod was made for, or None when that is not known or gone."""
    try:
        game = (place / MADE_FOR).read_text(encoding='utf-8')
        return os.path.normcase(game) if os.path.isdir(game) else None
    except OSError:
        return None


def publish(work, place, game):
    """Keep what make() left in work. Older ones of the same mod for the same game go, they can never be used again.
    One for another game is as new as this one. An install beside this one that was about to put it in had nothing left.
    Only a folder named as in places() is one: beside a folder that the user chose, nothing is touched."""
    place.parent.mkdir(parents=True, exist_ok=True)
    shutil.rmtree(work / 'work', ignore_errors=True)
    kept = KEPT.fullmatch(place.name)
    game = os.path.abspath(game)
    (work / MADE_FOR).write_text(game, encoding='utf-8')
    if used := rut_reads.used():
        (work / USED).write_text(json.dumps(used), encoding='utf-8')
    rut_scratch.publish(work, place)
    if not kept:
        return
    for old in place.parent.iterdir():
        if old != place and (other := KEPT.fullmatch(old.name)) and other[1] == kept[1] and _made_for(old) in (None, os.path.normcase(game)):
            drop(old, 'a newer one is made')


def keep(output, place, game, report):
    """publish() for a mod that goes into the game now. The folder of its files: the kept one, or output when it cannot be kept."""
    try:
        publish(output.parent, place, game)
    except OSError as error:
        report(f'Warning: this mod is not kept for another try: {error}')
    return output if output.is_dir() else place / 'output'


def drop(place, why, mine=None):
    """Delete a kept mod, unless another install counts on it: mine are the Uses of this one. Returns whether it is gone."""
    try:
        with rut_file_lock.file_lock(_beside(place, 'lock')):
            own = mine.files.get(place) if mine else None
            others = [p for p in place.parent.joinpath(IN_USE).glob(f'{place.name}.*.used') if p != own and rut_file_lock._state(p) == 'held']
            if others:
                rut_job_log.info(f'The kept {place} stays, {len(others)} other installs count on it ({why})')
                return False
            if place.is_dir():
                rut_scratch.remove(place)
                rut_job_log.info(f'The kept {place} was deleted: {why}')
            return True
    except (OSError, RuntimeError) as error:
        print(f'Warning: {place} could not be deleted: {error}', file=sys.stderr, flush=True)
        return False


def beside(mod, name):
    """The folder mods/<name> of a mod that is being made in the same run and that this one needs, or None. Waits for it."""
    rows = json.loads(os.environ.get(CHILD) or '{}')
    left = {need: Path(folder) for need, folder in rows.items() if need in mod['before']}
    while left:
        for need, folder in list(left.items()):
            if folder.is_dir():
                del left[need]
                if (found := folder / 'output/mods' / name).is_dir():
                    return found
        if left:
            time.sleep(0.2)
    return None


class _Lines:
    """Takes the lines of 1 mod's progress: how far it is goes to all.tell, every other line on with the mod's name."""

    def __init__(self, run, mod):
        self.run, self.mod = run, mod

    def write(self, text):
        for line in text.splitlines():
            if line.startswith(TAG + ' '):
                self.run.tell(self.mod['id'], *map(int, line.split()[3:5]))
            elif line.strip():
                self.run.report(f"[{self.mod['label']}] {line}")

    def flush(self):
        pass


def run(mod, game, chosen, place, running, report, started):
    """Make 1 mod in its own program, into place. Raises with what stopped it."""
    script = Path(__file__).with_name('universal_bundled_mods.py')
    command = [sys.executable, '-u', '-X', 'utf8', str(script), 'make', mod['id'], '--game', str(game), '--into', str(place)]
    for name in mod['sources']:
        folders = (chosen or {}).get(name) or []
        for folder in [folders] if isinstance(folders, (str, Path)) else folders:
            command += ['--source', f'{name}={folder}']
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, text=True, encoding='utf-8',
                          errors='replace', env={**os.environ, CHILD: json.dumps(running)}) as child:
        life = WorkerLifetime(child)  # what it starts ends with it, and it ends with this program
        started(life)
        answer = None
        try:
            for line in child.stdout:
                if line.startswith('{"ok"'):
                    answer = json.loads(line)
                else:
                    report(line)
        finally:
            life.close()
    if answer is None or not answer['ok']:
        raise ValueError('; '.join(e['message'] for e in answer['errors']) if answer else f'its program ended with {child.returncode} and gave no answer')


class Making:
    """Makes the mods of 1 install side by side. failed(id, error) hears of each failure at once and gives all ids that are lost."""

    def __init__(self, game, mods, chosen, where, report, failed):
        self.game, self.mods, self.chosen, self.where, self.report, self.failed = game, mods, chosen, where, report, failed
        self.lives, self.lost, self.lock = {}, set(), threading.RLock()
        self.seconds = {ident: measured(mods[ident]['folder']).get('seconds') for ident in where}
        self.far, self.over, self.said = {}, set(), None

    def tell(self, ident, part, left):
        with self.lock:
            self.far[ident] = part, left
            whole = sum(self.seconds.values()) if None not in self.seconds.values() else 0
            parts = int(sum(self.seconds[i] * max(0, self.far.get(i, (0, 0))[0]) for i in self.where) / whole) if whole else -1
            line = f'{TAG} {min(len(self.over) + 1, len(self.where))} {len(self.where)} {parts} {max(v[1] for v in self.far.values()) if whole else -1}'
            if line != self.said:
                self.said = line
                with rut_job_log.quiet():
                    print(line, file=sys.stderr, flush=True)

    def _make(self, ident):
        with self.lock:
            if ident in self.lost:
                return
        mod, start = self.mods[ident], time.monotonic()
        lines = Progress(_Lines(self, mod), mod['folder'], self.where[ident])

        def started(life):
            with self.lock:
                self.lives[ident] = life
                if ident in self.lost:
                    life.close()

        try:
            with rut_job_log.item('mod', mod['label'], text='being made'):
                run(mod, self.game, self.chosen, self.where[ident], {i: str(p) for i, p in self.where.items()}, lines.write, started)
        except Exception as error:
            with self.lock:
                if ident not in self.lost:  # else its program was ended, because one it needs had failed
                    self.lost |= {ident, *self.failed(ident, error)}
                    for other in self.lost & set(self.lives):
                        self.lives[other].close()
        else:
            self.report(f"{mod['label']} is made, {time.monotonic() - start:.0f} s")
        finally:
            with self.lock:
                self.over.add(ident)
                self.tell(ident, 1000, 0)

    def run(self):
        """The longest first, so that none of them is left alone at the end."""
        order = sorted(self.where, key=lambda ident: -(self.seconds[ident] or float('inf')))
        self.report(f'Making {len(order)} mods side by side: ' + ', '.join(self.mods[i]['label'] for i in order))
        try:
            with ThreadPoolExecutor(len(order)) as pool:  # each program waits by itself for memory and cores
                list(pool.map(self._make, order))
        finally:
            for life in self.lives.values():
                life.close()

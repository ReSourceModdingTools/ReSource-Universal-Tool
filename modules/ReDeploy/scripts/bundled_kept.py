"""A whole made bundled mod, kept for as long as nothing that it can be made from is another.

Before any step starts, 1 look decides for the whole mod. It covers all files of RUT that the make used the last time (rut_reads), RUT's
program, all files of the mod's folder, of the game and of the source games. Files that installs write again with the same content (scripts, mods, sounds) count by content, the
packages and programs by size and time. So a mod that is made again with nothing changed is taken over, with all that was
reported when it was made. When anything is another, the steps of the mod decide for themselves, each by what it reads.
"""

import json
import os
import sys
import threading
import time
from pathlib import Path

import bundled_complete
import bundled_made
import kept_results
import rut_job_log
import rut_paths
import rut_reads
import rut_scratch
import source_folders
from universal_resources import file_threads
from universal_transactions import sha256

OWN = (*bundled_made.CODE, 'formats', 'plugins', 'mods', 'blender', 'vendor')  # all folders of RUT that a make can read, also those of other mods
BY_CONTENT = ('audio', 'mods', 'platform')  # folders of a game that installs write in
RECORDS = 'rut-backups'  # what installs note about themselves, with their times
LOGS = ('.log', '.dmp', '.pyc', '.tmp')
MEMORY = 'cache/file-contents'  # {file: [size, time, hash]} of each folder that was looked at
_saving = threading.Lock()
_known = {}  # the same for this process


def _files(root):
    """[(route, size, time)] of the files of a folder, without what programs note while they run."""
    return [row for row in kept_results.tree(root) if not row[0].endswith('/') and not row[0].casefold().endswith(LOGS)
            and not {'__pycache__', RECORDS, 'logs'} & {*row[0].casefold().split('/')[:-1]}]


@rut_reads.unseen
def contents(*roots):
    """[{route: content}] of the files of the folders. Only files with another size or time than the last time are read, all in 1 pool."""
    places = [Path(rut_paths.WORKSPACE) / MEMORY / (kept_results.digest(os.path.normcase(str(root)))[:32] + '.json') for root in roots]
    looked, asked = [], []
    for root, place in zip(roots, places):
        try:
            noted = json.loads(place.read_bytes())
        except (OSError, ValueError):
            noted = None
        known = noted or _known.get(str(root), {})
        looked.append((rows := _files(root), known, noted))
        asked += [(root, *row) for row in rows if known.get(row[0], ())[:2] != [*row[1:]]]
    with file_threads() as pool:
        new = dict(zip(((root, route) for root, route, *_ in asked), pool.map(rut_reads.unseen(lambda row: [row[2], row[3], sha256(Path(row[0], row[1]))]), asked)))
    found = []
    for root, place, (rows, known, noted) in zip(roots, places, looked):
        held = _known[str(root)] = {route: new.get((root, route)) or known[route] for route, *_ in rows}
        if held != noted:
            with _saving:
                try:
                    place.parent.mkdir(parents=True, exist_ok=True)
                    kept_results._write(place, json.dumps(held, separators=(',', ':')))
                except OSError as error:
                    rut_job_log.info(f'The contents of {root} could not be noted, so the next look reads them again: {error}')
        found.append({route: row[2] for route, row in held.items()})
    return found


def own():
    """All of RUT that a make can read, for a mod of which it is not known what its make used."""
    folders = [folder for name in OWN if (folder := rut_paths.ROOT / name).is_dir()]
    return [[folder.name, rows] for folder, rows in zip(folders, contents(*folders))]


def state(mod, game, sources, addition):
    """Everything besides RUT itself that a mod can be made from, as a value for JSON. None while a mod that it needs is still being made beside it,
    and for a mod that is not in a folder of its own."""
    beside = [Path(folder) for need, folder in json.loads(os.environ.get(bundled_made.CHILD) or '{}').items() if need in mod.get('before', ())]
    if 'folder' not in mod or not all(folder.is_dir() for folder in beside):
        return None
    game = Path(game)
    tops = sorted(p.name for p in game.iterdir() if p.is_dir() and p.name.casefold() not in (RECORDS, 'logs'))
    read = [Path(mod['folder']), *(game / top for top in tops if top.casefold() in BY_CONTENT), *beside]
    seen = [game / top for top in tops if top.casefold() not in BY_CONTENT]
    seen += [folder for name in mod['sources'] for folder in source_folders.folders(sources[name])]
    with file_threads() as pool:
        by_content, by_time = pool.submit(contents, *read), pool.map(_files, seen)
        own = by_content.result()
        if (Path(mod['folder']) / bundled_complete.MANIFEST).is_file():
            own[0][bundled_complete.MANIFEST] = bundled_complete.counts(Path(mod['folder']) / bundled_complete.MANIFEST)
        loose = [(p.name, p.stat().st_size, p.stat().st_mtime_ns) for p in sorted(game.iterdir()) if p.is_file() and not p.name.casefold().endswith(LOGS)]
        settings = Path(os.environ.get('RUT_SETTINGS', rut_paths.WORKSPACE / 'universal-settings.json'))
        return {
            'read': [[str(root) if root.is_relative_to(game) else root.name, rows] for root, rows in zip(read, own)],
            'seen': [[str(root), rows] for root, rows in zip(seen, by_time)],
            'game': [str(game), loose], 'program': kept_results.of_file(rut_paths.HOST), 'python': sys.version, 'addition': addition,
            'settings': kept_results.of_file(settings) if settings.is_file() else '',
        }


def whole(mod, game, sources, folder, report, addition, make):
    """Fill the new folder with the mod: with the one of the last time, or with make(report)."""
    began = time.monotonic()
    with rut_job_log.timed('step', 'look whether the whole mod can stay'):
        try:
            now = state(mod, game, sources, addition)
        except OSError as error:  # a file in use says nothing about the mod, and its steps look for themselves
            rut_job_log.info(f'The whole mod is not compared with the last time: {error}')
            now = None
    if now is None:
        return make(report)
    import universal_tf2port as tf2port

    said, ran = [], []

    def noted(text):
        said.append(text)
        if report:
            report(text)

    def content(value):
        return kept_results.digest(json.dumps(value, sort_keys=True))

    def made():
        ran.append(True)
        make(noted)
        # What changed while the mod was made can be in it or not, so such a result never stands for what was there before.
        try:
            after = content(state(mod, game, sources, addition))
            if used and not rut_reads.used() and own() != used[0]:
                after = 'RUT changed, and it is not known what the make used of it'
        except OSError as error:
            after = str(error)
        return {'lines': [str(line) for line in said], 'after': after}

    asked, used = content(now), []

    def code():
        used.append(own())
        return used[0]

    found = tf2port.kept_folder(tf2port.Tools(), folder, [mod['id'], asked], [], made, code, 'whole mod', place=(game, mod['id'], addition or ''))
    if found['after'] != asked:
        if ran:
            rut_job_log.info('Something that the mod can be made from changed while it was made, so the next make does not take it over')
            return
        rut_scratch.remove(folder)
        make(report)
    elif not ran and report:
        for line in found['lines']:
            report(line)
        report(f'Nothing that this mod is made from changed, so the one of the last time is used ({time.monotonic() - began:.1f} s)')

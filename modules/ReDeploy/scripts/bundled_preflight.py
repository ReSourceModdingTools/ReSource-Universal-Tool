"""What can stop an install and needs no conversion: RUT's own programs and the changes to the game's scripts.

All of it runs side by side for all mods before the first one is made, so every fault is known in the first minute."""

import json
import os
from pathlib import Path
import subprocess

import rut_job_log
import rut_paths
import rut_scratch

PROGRAMS = rut_paths.ROOT / 'foundation/profiles/programs.json'


def _answer(command, says):
    """Why a program does not run, or nothing."""
    try:
        done = subprocess.run([str(part) for part in command], capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=120,
                              stdin=subprocess.DEVNULL, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    except (OSError, subprocess.TimeoutExpired) as error:
        return str(error)
    answer = (done.stdout + done.stderr).strip()
    return None if says.casefold() in answer.casefold() else answer[:400] or f'it ended with code {done.returncode}'


def program_faults(root=rut_paths.ROOT, rows=None, host=None):
    """A line for each program of RUT that is missing or does not start."""
    from universal_resources import program_jobs

    if rows is None:
        rows = json.loads(PROGRAMS.read_text(encoding='utf-8'))['programs']
    faults, commands = [], []
    for row in rows:
        files = [Path(root) / row[key] for key in ('with', 'path') if row.get(key)]
        if lost := [path for path in files if not path.is_file()]:
            faults += [f'{path} is missing' for path in lost]
        else:
            commands.append((files[-1], [*files, *row.get('arguments', ())], row['says']))
    if host is not None:
        if Path(host).is_file():
            commands.append((Path(host), [host, '--help'], 'ReSearch'))
        else:
            faults.append(f'{host} is missing')
    with program_jobs('program start') as pool:
        for (path, *_), fault in zip(commands, pool.map(lambda row: _answer(*row[1:]), commands)):
            if fault:
                faults.append(f'{path} does not start: {fault}')
    return list(dict.fromkeys(faults))


def _script_fault(mod, game, sources, folder):
    """Runs in a process of its own. Changes the game's scripts as the recipe does, into a folder that is thrown away."""
    import universal_bundled_mods as bundled

    try:
        bundled.change_scripts(mod, game, sources, Path(folder))
    except (ValueError, OSError, RuntimeError) as error:
        return str(error) or type(error).__name__
    return None


def faults(game, mods, sources, report=lambda text: None, finished=()):
    """{id: [what stops it]} of the mods that are made here. finished: those that only go in, which needs programs of RUT too.
    A missing program stops all of them."""
    import universal_tf2port as tf2port
    tf2port._porter_modules()
    from resource_model.concurrency import worker_pool

    found = {mod['id']: [] for mod in (*mods, *finished)}
    mods = [mod for mod in mods if mod['recipe']]
    if not found:
        return {}
    report('Checking RUT' + (f' and the scripts of {len(mods)} mods before anything is made' if mods else ''))
    with rut_job_log.item('step', 'check before the install'), rut_scratch.TemporaryDirectory(prefix='check-', dir=rut_paths.WORKSPACE) as folder:
        # Putting a finished mod in reads packages and nothing else, so only the program for that has to be there.
        for fault in program_faults(rows=None if mods else [], host=tf2port.Tools().host):
            for rows in found.values():
                rows.append(f'a part of RUT does not work: {fault}. Unpack RUT again, or build it when this is its source')
        if not mods:
            return {ident: rows for ident, rows in found.items() if rows}
        with worker_pool(min(len(mods), os.cpu_count() or 1)) as pool:
            jobs = {mod['id']: pool.submit(_script_fault, mod, game, {s: sources[s] for s in mod['sources']}, Path(folder) / mod['id']) for mod in mods}
            for ident, job in jobs.items():
                if fault := job.result():
                    found[ident].append(fault)
    return {ident: rows for ident, rows in found.items() if rows}

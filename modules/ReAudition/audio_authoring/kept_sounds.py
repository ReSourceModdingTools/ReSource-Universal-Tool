"""What was worked out about sounds before, from the same game files with the same code: the work cache of the porter."""

import functools
import hashlib
import json
import marshal
import os
from pathlib import Path
import re
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_job_log  # noqa: E402
import rut_paths  # noqa: E402
import rut_reads  # noqa: E402

PORTING = rut_paths.ROOT / 'modules/RePort/porting'
if str(PORTING) not in sys.path:
    sys.path.append(str(PORTING))

IMPORT = re.compile(rb'^\s*(?:from|import)[ \t]+([\w.]+(?:[ \t]*,[ \t]*[\w.]+)*)', re.M)


@functools.lru_cache(maxsize=None)
def _imported(file):
    """The files of the sound code and the porter that this one can load, itself included."""
    places = {}
    for folder in (Path(__file__).resolve().parent, PORTING, PORTING / 'resource_model'):
        places.update((path.stem, path) for path in folder.glob('*.py'))
    found, waiting = set(), [Path(file).resolve()]
    while waiting:
        path = waiting.pop()
        if path not in found:
            found.add(path)
            names = re.split(rb'[\s,.]+', b' '.join(IMPORT.findall(path.read_bytes())))
            waiting += {places[name.decode()] for name in names if name.decode() in places}
    return found


@functools.lru_cache(maxsize=None)
def _version(roots):
    from code_version import code_version

    with rut_reads.quiet():
        files = sorted(set().union(*(_imported(file) for file, _ in roots)))
        # Following the code takes longer than some of the work, so its version is kept for the same files.
        same = [[Path(file).name, name] for file, name in roots], [[path.name, digest(path.read_bytes())] for path in files]
        version = _cached('sound-code', same, lambda: code_version(roots, files).encode()).decode()
    rut_reads.reached(roots, files, version)
    return version


def _cached(kind, bound, make):
    from porting_core import shader_module

    store = shader_module('batch_work_cache')
    with store.worker_scope(rut_paths.WORKSPACE / 'cache/source-content'):
        return store.cached_bytes(kind, json.dumps(bound, sort_keys=True).encode(), make)


def stamp(path):
    """Which file this is, for files that are too large to read each time."""
    info = os.stat(path)
    return [os.path.normcase(str(path)), info.st_size, info.st_mtime_ns, info.st_ino]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def kept(kind, roots, bound, make):
    """make(), a value of plain Python types, or what it gave before.

    roots: (file, name) of the functions that do the work. bound: everything else the result depends on, as JSON.
    """
    bound = [_version(tuple(roots)), marshal.version, sys.version, bound]
    began, made = time.monotonic(), []

    def produce():
        made.append(True)
        return marshal.dumps(make())

    value = marshal.loads(_cached(kind, bound, produce))
    # What the sounds are is in their digests, so the same one has the same name and only the code can differ.
    rut_job_log.kept(kind, hashlib.sha256(json.dumps(bound[3], sort_keys=True).encode()).hexdigest()[:16],
                     {'code': bound[0], 'format': bound[1], 'python': bound[2]}, not made, time.monotonic() - began)
    return value

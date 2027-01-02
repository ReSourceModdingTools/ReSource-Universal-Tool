"""Layout of the ReSource Universal Tool, shared by every Python entry point.

Source folders are grouped by level (foundation, formats, engine, plugins, mods, modules/<Module>, app). Scripts live in the
`scripts` folder of the level or module they belong to and are found by looking, so a new folder needs no entry here.
WORKSPACE holds everything that is not source: settings, projects, caches, logs. It is created beside the tool on first
use; RUT_WORKSPACE overrides it. The native host resolves the same places through rsr::script_path(),
rsr::tool_folder() and rsr::workspace_root().
"""

import json
import os
import sys
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parent
ROOT = SCRIPTS.parents[1]
MODS = ROOT / 'mods'  # the mods that come with RUT
# The program that runs a job names itself for the scripts it starts, so 1 job never mixes 2 builds.
HOST = Path(os.environ.get('RESOURCE_RESEARCH_HOST') or ROOT / 'build' / 'resource_universal.exe')


def _workspace():
    given = os.environ.get('RUT_WORKSPACE')
    choices = [Path(given)] if given else [ROOT.with_name(ROOT.name + ' Workspace')]
    if os.environ.get('LOCALAPPDATA'):
        choices.append(Path(os.environ['LOCALAPPDATA'], ROOT.name + ' Workspace'))
    for folder in choices:
        try:
            folder.mkdir(parents=True, exist_ok=True)
            return folder
        except OSError:
            continue
    raise OSError('No writable workspace folder: ' + ', '.join(map(str, choices)))


WORKSPACE = _workspace()


def _shared_cache():
    given, local = os.environ.get('RUT_SHARED_CACHE'), os.environ.get('LOCALAPPDATA')
    return Path(given) if given else Path(local, 'ReSource', 'cache') if local else WORKSPACE / 'cache'


SHARED_CACHE = _shared_cache()  # what does not depend on a workspace, 1 for all on this PC; native: rsr::shared_cache_folder()


def user_settings():
    """What the user set in RUT (universal-settings.json), without the defaults."""
    path = Path(os.environ.get('RUT_SETTINGS', WORKSPACE / 'universal-settings.json'))
    try:
        return json.loads(path.read_text(encoding='utf-8-sig'))
    except FileNotFoundError:
        return {}


def folders(name):
    """Every folder called name in a level or in a module or plugin, lowest path first."""
    return sorted(p for pattern in ('*/', '*/*/') for p in ROOT.glob(pattern + name) if p.is_dir())


def folder(name):
    found = folders(name)
    if not found:
        raise FileNotFoundError(f'No folder {name} in {ROOT}')
    return found[0]


def script(name):
    """A top-level script by file name, wherever its level or module keeps it."""
    return next((p / name for p in folders('scripts') if (p / name).is_file()), SCRIPTS / name)


def mod_entries(mods=None):
    """{id: mod.json} of everything RUT can install into a game: the mods in the mods folder, and the plugins beside it that
    have such an entry. The id is the folder's name unless the entry has its own."""
    mods, found = Path(mods or MODS), {}
    for path in [p for folder in (mods, mods.with_name('plugins')) for p in sorted(folder.glob('*/mod.json'))]:
        try:
            value = json.loads(path.read_text(encoding='utf-8-sig'))
        except ValueError as error:
            raise ValueError(f'{path} is not valid JSON: {error}') from error
        ident = isinstance(value, dict) and value.get('id') or path.parent.name
        if ident in found:
            raise ValueError(f'{path} and {found[ident]} have the same id: {ident}')
        found[ident] = path
    return found


def extended_path(path, *, force=False):
    """The path in the form Windows takes at any length. Without force only paths near the limit change."""
    if os.name != 'nt' or (not force and len(str(path)) < 240):
        return path
    name = os.path.abspath(path)
    if name.startswith('\\\\?\\'):
        return Path(name)
    if name.startswith('\\\\'):
        return Path('\\\\?\\UNC\\' + name[2:])
    return Path('\\\\?\\' + name)


def _keep_compiled():
    """Python compiles every script it loads. RUT starts it without room for the result, to keep .pyc files out of the
    source folders, so each start compiled everything again. They go to the workspace; Python checks them by the time
    and size of the script."""
    sys.pycache_prefix = str(extended_path(WORKSPACE / 'cache/python', force=True))
    sys.dont_write_bytecode = False


def bootstrap():
    for path in map(str, reversed([SCRIPTS, *(p for p in folders('scripts') if p != SCRIPTS)])):
        if path not in sys.path:
            sys.path.insert(0, path)
    if str(ROOT) not in sys.path:
        sys.path.append(str(ROOT))


def _guard_tests():
    """A test has accounts of memory and cores of its own, also in the programs it starts, so that it never stops the work of
    this PC. Each test method has RUT_TEST_SECONDS: after them the stacks of all threads are printed and the program ends."""
    started = Path(sys.argv[0] if sys.argv and sys.argv[0] else '.').resolve()
    if started.parent != ROOT / 'tests' and started.parent.name not in ('unittest', 'pytest'):
        return
    os.environ.setdefault('RUT_ACCOUNT', f'-test-{os.getpid()}')
    import faulthandler
    import unittest

    run, seconds = unittest.TestCase.run, float(os.environ.get('RUT_TEST_SECONDS') or 300)

    def limited(self, result=None):
        try:  # sys.__stderr__, because a test may replace sys.stderr by something without a file
            faulthandler.dump_traceback_later(seconds, exit=True, file=sys.__stderr__)
        except (AttributeError, OSError, RuntimeError, ValueError):
            return run(self, result)
        try:
            return run(self, result)
        finally:
            faulthandler.cancel_dump_traceback_later()

    unittest.TestCase.run = limited


_keep_compiled()
bootstrap()
_guard_tests()

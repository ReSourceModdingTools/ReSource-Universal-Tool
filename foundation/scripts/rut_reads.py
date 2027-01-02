"""Which files of RUT a run really uses: every module it loads, every file it opens and every folder it lists, in this
program and in all Python programs that it starts.

Of a module that is the functions and classes that ran, the classes these name, its values, and what runs when it is loaded. A function that
never ran did nothing to the result, so a change of it is none for the work. Comments and descriptions are none either.
A module whose start was not seen, or that is read as a file, counts as a whole.

Finished work is kept as long as what it was made from is the same. Of RUT itself that is what was used for it, not every
file that RUT has: a change of a file that was never read cannot change the result. So the record comes from the run.

start() begins it, used() gives the record so far, same() says whether all in a record is still as it was. A result that is
taken from a cache instead of being made hands its own record on with also(), so that what holds it knows all behind it.
What only makes keys of a cache is no use of the files: unseen().

Native programs of RUT do not say what they open. Of those, every file whose name stands in the program counts as
used, without the Python files: a native program starts Python for them, which says it.
"""

import atexit
import contextlib
import functools
import importlib.util
import itertools
import json
import os
from pathlib import Path
import re
import sys
import threading

FOLDER = 'RUT_READS'  # for the programs that are started: the folder of the notes
TOP = 'RUT_READS_ROOT'
ONLY_NOTES = {f'foundation/scripts/{name}.py' for name in ('rut_job_log', 'rut_trace', 'rut_trace_report', 'rut_reads', 'reads_site/sitecustomize')}  # they write down what happens
WATCHER = 3  # a free number of sys.monitoring
LOGS = ('.log', '.dmp', '.tmp', '.lock')
WRITES = os.O_WRONLY | os.O_CREAT | os.O_TRUNC | os.O_APPEND
_here = threading.local()
_notes = None  # the _Notes of this program


def _source(path):
    """The script behind a compiled file, which Python loads without a look into the script itself. They stand beside it or, with
    sys.pycache_prefix, in a folder of their own, by the same path without the drive."""
    try:
        found = importlib.util.source_from_cache(path)
    except ValueError:
        return path
    top = os.path.normcase(sys.pycache_prefix or '')
    if top and not os.path.splitdrive(found)[0]:
        return os.path.splitdrive(_notes.root if _notes else path)[0] + found
    return found


class _Notes:
    def __init__(self, folder, root):
        self.folder, self.root = str(folder), os.path.normcase(os.path.abspath(root)) + os.sep
        self.said, self.found, self.code = set(), {}, {}
        self.watches = False  # whether the functions that run are noted
        self.out = os.open(os.path.join(self.folder, f'{os.getpid()}-{os.urandom(4).hex()}.txt'), os.O_WRONLY | os.O_CREAT | os.O_APPEND | getattr(os, 'O_NOINHERIT', 0))

    def route(self, path):
        """The path below RUT, or None for another one, a log and what programs leave behind."""
        if isinstance(path, bytes):
            path = os.fsdecode(path)
        elif not isinstance(path, str):
            try:
                path = os.fspath(path)
            except TypeError:  # an open file
                return None
        if path.endswith('.pyc'):
            path = _source(path)
        full = os.path.normcase(os.path.abspath(path))
        if not (full + os.sep).startswith(self.root):
            return None
        route = full[len(self.root):].replace(os.sep, '/')
        if route.startswith('.') or '/.' in route or '__pycache__' in route or route.endswith(LOGS) or route in ONLY_NOTES:
            return None
        return route

    def say(self, *row):
        if row not in self.said and self.out is not None:
            self.said.add(row)
            os.write(self.out, (json.dumps(row) + '\n').encode())  # 1 write for each line, so lines never mix

    def close(self):
        """The program ends. What runs after this, e.g. saving the measured memory of jobs, is not noted and must not fail for it."""
        out, self.out = self.out, None
        if out is not None:
            os.close(out)

    def file(self, path, kind='file'):
        """kind: 'module' for one that is loaded, of which the parts that run count."""
        if (kind, path) in self.found:
            return
        self.found[kind, path] = True
        if route := self.route(path):
            try:
                now = os.stat(os.path.join(self.root, route))
                self.say('file' if kind == 'file' else 'code', route, now.st_size, now.st_mtime_ns)
            except OSError:
                self.say('file', route, None, None)

    def ran(self, code):
        if (file := code.co_filename) not in self.code:
            self.code[file] = None if file.startswith('<') else self.route(file)
        if route := self.code[file]:
            name = code.co_qualname.partition('.')[0]
            self.say('ran', route, '' if name.startswith('<') else name)

    def listing(self, path):
        if (route := self.route('.' if path is None else path)) is not None:
            self.say('folder', route)

    def started(self, program, args):
        """The files and folders of RUT that a program is handed. They stand in its arguments. A Python program notes for itself what it uses,
        unless it is told to look at no settings from outside."""
        args = [a or b for a, b in re.findall(r'"([^"]+)"|(\S+)', args)] if isinstance(args, str) else [os.fsdecode(part) for part in args or ()]
        if os.path.basename(args[0] if args else '').casefold().startswith('python'):
            options = itertools.takewhile(lambda part: part.startswith('-') and part not in ('-c', '-m'), args[1:])
            if not any(re.fullmatch('-[a-zA-Z]*[IES][a-zA-Z]*', part) for part in options):
                return
        for path in [os.fsdecode(program or ''), *args]:
            if len(path) < 4 or not (route := self.route(path)) or self.route(path) in self.said:
                continue
            full = os.path.join(self.root, route)
            if os.path.isdir(full):
                self.say('tree', route)
            elif os.path.isfile(full):
                self.file(full)
                if full.endswith('.exe'):
                    self.say('program', route)

    def event(self, name, args):
        if getattr(_here, 'quiet', 0):
            return
        if name == 'open':
            if isinstance(args[0], int) or (isinstance(args[1], str) and not {'r', '+'} & set(args[1])) or (args[1] is None and (args[2] or 0) & WRITES):
                return
            loads = self.watches and _caller().startswith(('<frozen importlib', '<frozen runpy', '<frozen zipimport'))
            self.file(args[0], 'module' if loads else 'file')
        elif name == 'import':
            self.say('module', args[0])
        elif name in ('os.listdir', 'os.scandir'):
            if not _caller().startswith('<frozen importlib'):  # a module that is looked for counts by its name
                self.listing(args[0])
        elif name == 'subprocess.Popen':
            self.started(args[0], args[1])


def _caller():
    """The file of the code that did what _hook() hears of, or '' when that was Python itself, as at its start."""
    try:
        return sys._getframe(3).f_code.co_filename
    except ValueError:
        return ''


def _hook(name, args):
    if _notes is not None and name in ('open', 'import', 'os.listdir', 'os.scandir', 'subprocess.Popen'):
        try:
            _notes.event(name, args)
        except (OSError, ValueError) as error:
            _notes.say('fault', f'{name}: {error}')  # then the record does not hold, see used()


def _ran(code, offset):
    if getattr(_here, 'quiet', 0):
        return None  # it can run again where it counts
    try:
        _notes.ran(code)
    except (OSError, ValueError) as error:
        _notes.say('fault', f'{code.co_qualname}: {error}')
    return sys.monitoring.DISABLE  # once is enough, and from now on it costs nothing


def _watch():
    """Note each function of RUT when it runs for the first time. A Python before 3.12 cannot, then modules count as whole files."""
    if watcher := getattr(sys, 'monitoring', None):
        watcher.use_tool_id(WATCHER, 'rut_reads')
        watcher.register_callback(WATCHER, watcher.events.PY_START, _ran)
        watcher.set_events(WATCHER, watcher.events.PY_START)
    return bool(watcher)


_watches = False


def _join(folder, root):
    global _notes, _watches
    first, _notes = _notes is None, _Notes(folder, root)
    if first:
        sys.addaudithook(_hook)
        _watches = _watch()
    _notes.watches = _watches
    for module in list(sys.modules.values()):  # what was loaded before this one
        if path := getattr(module, '__file__', None):
            _notes.file(path)
        if name := getattr(module, '__name__', None):
            _notes.say('module', name)


def start():
    """Note from now on what this program and those it starts use of RUT. One that was started by a program that notes has a record of its own
    from here on. It does nothing more when it is called again."""
    import rut_paths
    import rut_scratch

    if not getattr(_notes, 'own', False):
        before = _notes
        folder = rut_scratch.TemporaryDirectory(prefix='reads-')
        os.environ[FOLDER], os.environ[TOP] = folder.name, str(rut_paths.ROOT)
        # Python loads sitecustomize by itself when it starts, also in a program that the native one starts.
        site = str(Path(__file__).with_name('reads_site'))
        os.environ['PYTHONPATH'] = os.pathsep.join([site, *(p for p in os.environ.get('PYTHONPATH', '').split(os.pathsep) if p not in ('', site))])
        _join(folder.name, rut_paths.ROOT)
        _notes.own = True
        for row in before.said if before else ():
            _notes.say(*row)
        atexit.register(lambda: (_notes.close(), folder.cleanup()))


def joined():
    """For a program that was started by one that notes: take part."""
    folder = os.environ.get(FOLDER)
    if _notes is None and folder and os.path.isdir(folder):
        _join(folder, os.environ[TOP])


@contextlib.contextmanager
def quiet():
    """What this thread reads here only makes the key of a cache."""
    _here.quiet = getattr(_here, 'quiet', 0) + 1
    try:
        yield
    finally:
        _here.quiet -= 1


def unseen(function):
    @functools.wraps(function)
    def run(*args, **more):
        with quiet():
            return function(*args, **more)
    return run


def version(name, value):
    """The work depends on this value of a function that looks at RUT's code closer than by its files. See same()."""
    if _notes is not None:
        _notes.say('version', name, value)


def reached(roots, files, version):
    """The work uses a result that is kept under the version that code_version() gives for these functions, (file, name), and files."""
    if _notes is not None and not getattr(_here, 'quiet', 0):
        routes = [[_notes.route(file), name] for file, name in roots], sorted({_notes.route(file) for file in files} - {None})
        if None not in (route for route, _ in routes[0]):
            _notes.say('reached', json.dumps(routes), version)


def also(record):
    """The work uses a finished result with this record, or with None one of which that is not known."""
    if _notes is not None:
        _notes.say('record', json.dumps(record, sort_keys=True))


def _hashed(path):
    import kept_results

    return kept_results.of_file(path)


def _notes_itself(path):
    """Whether a file is Python that only Python can run. That of Blender does not know this module."""
    return path.suffix == '.py' and not re.search(rb'^\s*(import|from) bpy\b', path.read_bytes(), re.M)


@functools.lru_cache(None)
def _named_in(program, stamp):
    return {name.decode().casefold() for raw in [Path(program).read_bytes()] for text in (raw, raw.replace(b'\0', b''))
            for name in re.findall(rb'[\w.-]+\.\w{1,12}', text)}


@unseen
def _below(root, route):
    import kept_results

    return [os.path.normcase(f'{route}/{row[0]}').replace(os.sep, '/') for row in kept_results.tree(Path(root, route)) if not row[0].endswith('/') and not row[0].casefold().endswith((*LOGS, '.pyc'))
            and '__pycache__' not in row[0] and '/.' not in '/' + row[0]]


def _names(folder):
    try:
        return sorted(n for n in os.listdir(folder) if n != '__pycache__' and not n.startswith('.') and not n.casefold().endswith((*LOGS, '.pyc')))
    except OSError:
        return None


def _all(root):
    """Every file of RUT, by its route."""
    return [route for top in sorted(os.listdir(root)) if not top.startswith('.') and top != 'build' and os.path.isdir(os.path.join(root, top)) for route in _below(root, top)]


def _code_version():
    import rut_paths

    if (folder := str(Path(__file__).resolve().parents[2] / 'modules/RePort/porting')) not in sys.path:
        sys.path.append(folder)
    import code_version

    return code_version


@unseen
def _ran_parts(root, code, ran):
    """{route: [digest of the file, {name of a part: its digest}]} of the modules `code`: what ran, (route, name), with the classes that it names,
    and all values, as code that is no file of RUT can take them too."""
    version = _code_version()
    files = {os.path.realpath(os.path.join(root, route)): route for route in code}
    places = {route: file for file, route in files.items()}
    began = [(places[route], name if name in version.parts(places[route]) else None) for route, name in ran if route in places]
    began += [(file, name) for file in files for name, part in version.parts(file).items() if not part.runs]
    found = version.reached(began, [*files],
                            lambda file, name, part: part.function and (files[file], name) not in ran)
    out = {route: [_hashed(file), {}] for file, route in files.items()}
    for (file, name), part in found.items():
        out[files[file]][1][name or ''] = part.digest
    return out


@unseen
def _reached_now(asked):
    import rut_paths

    roots, files = json.loads(asked)
    root, version = Path(rut_paths.ROOT), _code_version()
    try:
        return version.code_version([(root / route, name) for route, name in roots], [path for route in files if (path := root / route).is_file()],
                                    Path(rut_paths.WORKSPACE, 'cache/code-versions'))
    except (OSError, ValueError, SyntaxError) as error:  # the function is gone
        return str(error)


@unseen
def _unknown(why):
    import rut_job_log

    rut_job_log.info(f'what this used of RUT is not known, so every change of RUT counts: {why}')


@unseen  # the look at the files for the record is no use of them
def used():
    """The record of all that was used so far, for JSON: {files: {route: digest or None}, parts, folders, lacking, versions, reached}. None when nothing is noted,
    and when a file changed after it was used, so nobody can say which state is in the work."""
    import rut_paths

    if _notes is None:
        return None
    rows = set()
    for name in os.listdir(_notes.folder):
        with open(os.path.join(_notes.folder, name), encoding='utf-8') as lines:
            rows |= {tuple(json.loads(line)) for line in lines if line.endswith('\n')}
    if fault := next((row for row in rows if row[0] == 'fault'), None):
        return _unknown(fault[1:])
    root, files, versions = _notes.root, {}, dict(row[1:] for row in rows if row[0] == 'version')
    stated = [row[1:] for row in rows if row[0] == 'file']
    plain = {route for _, route in (row for row in rows if row[0] == 'tree')}
    more = {name for route in plain for name in _below(root, route)}
    everything = _all(root)
    if programs := [Path(root, row[1]) for row in rows if row[0] == 'program'] + [p for p in [Path(rut_paths.HOST)] if p.is_file()]:
        named = set().union(*(_named_in(str(p), (p.stat().st_size, p.stat().st_mtime_ns)) for p in programs))
        more |= {route for route in everything if route.rpartition('/')[2].casefold() in named and not _notes_itself(Path(root, route))}
    folders = {row[1]: _names(Path(root, row[1])) for row in rows if row[0] == 'folder'}
    for route, size, stamp in stated:
        try:
            now = os.stat(os.path.join(root, route))
            if (now.st_size, now.st_mtime_ns) != (size, stamp):
                return _unknown(f'{route} changed meanwhile')
            files[route] = _hashed(os.path.join(root, route))
        except OSError:
            if size is not None:
                return _unknown(f'{route} is gone')
            files[route] = None
    for route in more:
        files[route] = _hashed(os.path.join(root, route))
    code = {}
    for _, route, size, stamp in (row for row in rows if row[0] == 'code'):
        try:
            now = os.stat(os.path.join(root, route))
        except OSError:
            return _unknown(f'{route} is gone')
        if (now.st_size, now.st_mtime_ns) != (size, stamp):
            return _unknown(f'{route} changed meanwhile')
        if route not in files:
            code[route] = True
    try:
        parts = _ran_parts(root, code, {row[1:] for row in rows if row[0] == 'ran'} | {(route, '') for route in code})
    except (OSError, ValueError, SyntaxError) as error:
        return _unknown(f'the code that ran cannot be read: {error}')
    reached = dict(row[1:] for row in rows if row[0] == 'reached')
    for row in rows:
        if row[0] == 'record':
            if (part := json.loads(row[1])) is None:
                return _unknown('a kept part has no record')
            for name, mine in ('files', files), ('folders', folders), ('versions', versions), ('reached', reached):
                if other := next((k for k, v in part.get(name, {}).items() if mine.setdefault(k, v) != v), None):
                    return _unknown(f'{other} was another for a kept part')
            for route, (digest, held) in part.get('parts', {}).items():
                mine = parts.setdefault(route, [digest, {}])
                if other := next((k for k, v in held.items() if mine[1].setdefault(k, v) != v), None):
                    return _unknown(f'{other} of {route} was another for a kept part')
    known = {name for route in everything if route.endswith('.py') for name in _modules(route)}
    lacking = {row[1].rpartition('.')[2].casefold() for row in rows if row[0] == 'module'} | {n for row in rows if row[0] == 'record' for n in json.loads(row[1])['lacking']}
    lacking = {name for name in lacking if name not in known and name not in sys.stdlib_module_names}
    return {'files': files, 'parts': parts, 'folders': folders, 'lacking': sorted(lacking), 'versions': versions, 'reached': reached}


def now(record):
    """What the files of a record hold now, for a key."""
    import rut_paths

    def one(route):
        try:
            return _hashed(Path(rut_paths.ROOT, route))
        except OSError:
            return None
    with quiet():
        return [[route, one(route)] for route in sorted({*record['files'], *record.get('parts', ())})] if record else []


def _modules(route):
    return route.removesuffix('.py').casefold().split('/')  # a folder with modules can be imported too


@unseen
def changed(record, versions=None):
    """What is another than in the record, as a text for the log, or None. versions: {name: function() that gives its value now}."""
    import rut_paths

    if record is None:
        return 'it is not known what was used'
    root = Path(rut_paths.ROOT)
    for route, digest in record['files'].items():
        try:
            now = _hashed(root / route)
        except OSError:
            now = None
        if now != digest:
            return f'{route} is another'
    for route, (digest, parts) in record.get('parts', {}).items():
        try:
            file = os.path.realpath(root / route)
            if _hashed(file) == digest:
                continue
            there = _code_version().parts(file)
        except (OSError, SyntaxError) as error:
            return f'{route} cannot be read: {error}'
        other = [name for name, value in parts.items() if (now := there.get(name or None)) is None or now.digest != value]
        if other:
            return f'{other[0] or "what runs at the start"} of {route} is another'
    for asked, version in record.get('reached', {}).items():
        if _reached_now(asked) != version:
            return f'the code behind {json.loads(asked)[0][0][1]} is another'
    for route, names in record['folders'].items():
        if _names(root / route) != names:
            return f'the folder {route} holds other files'
    if record['lacking']:
        there = {name for route in _all(root) if route.endswith('.py') for name in _modules(route)}
        if found := there & {*record['lacking']}:
            return f'the module {min(found)} was not there'
    for name, value in record['versions'].items():
        if name not in (versions or {}) or versions[name]() != value:
            return f'{name} is another'
    return None

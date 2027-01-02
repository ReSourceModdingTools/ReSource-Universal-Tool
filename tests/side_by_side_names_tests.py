"""No 2 starts write the same file.

1. A function that runs side by side (handed to a pool or a thread map) must not write a file whose name is the same in every start.
2. A file in a folder that every RUT program uses (workspace, temporary folder, user folder) is written under a name of its own and
   then renamed: 2 programs can run at the same time.

The code is read, not run. `python tests/side_by_side_names_tests.py --list [folder]` shows each place with the calls that lead there."""

import ast
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PARTS = ('app', 'foundation', 'formats', 'modules', 'mods', 'blender', 'plugins', 'engine')
MAPS = {'map', 'imap', 'starmap', 'spread', 'side_by_side', '_map_io', '_each', '_ordered_io', 'listed', 'by_folder'}  # many starts of what they get
ONE = {'submit', 'Thread', 'Step'}  # 1 start for each call
UNIQUE = {'TemporaryDirectory', 'mkdtemp', 'mkstemp', 'NamedTemporaryFile', 'new_folder', 'uuid4', 'uuid1', 'token_hex', 'get_ident', 'getpid', 'time_ns'}
SCRATCH = {'rut_scratch.make', 'rut_scratch.folder'}  # these names mean something else on other objects
SHARED = {'WORKSPACE', 'gettempdir', 'home', 'LOCALAPPDATA', 'APPDATA', 'TEMP'}
WRITERS = {'write_text', 'write_bytes', 'touch'}  # called on the path
SAVERS = {'write_json', '_save', 'save', 'dump_json', 'write_if_changed'}  # the path is the 1st argument
COPIES = {'copyfile', 'copy', 'copy2', 'move'}  # the path is the 2nd argument
DEPTH = 5


def called(call):
    return call.func.attr if isinstance(call.func, ast.Attribute) else getattr(call.func, 'id', '')


def names(node):
    return {n.id for n in ast.walk(node) if isinstance(n, ast.Name)}


def words(node):
    """Names, attributes and texts of an expression, for what it is made from."""
    for n in ast.walk(node):
        yield n.id if isinstance(n, ast.Name) else n.attr if isinstance(n, ast.Attribute) else n.value if isinstance(n, ast.Constant) else ''


class Code:
    def __init__(self, files):
        """files: {name: source}"""
        self.trees, self.defs, self.everywhere, self.unread = {}, {}, {}, []
        for name, text in files.items():
            try:
                tree = ast.parse(text)
            except (SyntaxError, ValueError):
                self.unread.append(name)
                continue
            own = {}
            for node in ast.walk(tree):
                for child in ast.iter_child_nodes(node):
                    child.up = node
                if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
                    own.setdefault(node.name, []).append(node)
                    self.everywhere.setdefault(node.name, []).append((name, node))
            self.trees[name], self.defs[name] = tree, own

    def find(self, file, name):
        """The functions a name stands for: those of its file, or the only one of the program."""
        own = self.defs[file].get(name)
        if own:
            return [(file, node) for node in own]
        found = self.everywhere.get(name, [])
        return found if len(found) == 1 else []


def nodes(function):
    for part in [function.body] if isinstance(function, ast.Lambda) else function.body:
        yield from ast.walk(part)


def parameters(function):
    a = function.args
    return [x.arg for x in (*a.posonlyargs, *a.args, *a.kwonlyargs)] + [x.arg for x in (a.vararg, a.kwarg) if x]


def spread_names(function, known, test):
    """known, and every local name that is made from something for which test(expression, names) holds."""
    known, size = set(known), -1
    body = list(nodes(function))
    while len(known) != size:
        size = len(known)
        for x in body:
            pairs = ()
            if isinstance(x, ast.Assign):
                pairs = [(t, x.value) for t in x.targets]
            elif isinstance(x, (ast.AnnAssign, ast.AugAssign, ast.NamedExpr)) and x.value is not None:
                pairs = [(x.target, x.value)]
            elif isinstance(x, ast.withitem) and x.optional_vars is not None:
                pairs = [(x.optional_vars, x.context_expr)]
            elif isinstance(x, (ast.For, ast.comprehension)):
                pairs = [(x.target, x.iter)]
            for target, value in pairs:
                if test(value, known):
                    known |= {n.id for n in ast.walk(target) if isinstance(n, ast.Name) and isinstance(n.ctx, ast.Store)}
    return known


def own(expression, known):
    """Whether it differs between 2 starts."""
    return bool(names(expression) & known) or any(
        isinstance(n, ast.Call) and (called(n) in UNIQUE or ast.unparse(n.func) in SCRATCH) for n in ast.walk(expression)
    )


def written(function):
    """(node, path expression) of every file the function writes itself or has a program write."""
    for x in nodes(function):
        if isinstance(x, ast.Call):
            name, args = called(x), x.args
            mode = next((k.value for k in x.keywords if k.arg == 'mode'), None)
            if name in WRITERS and isinstance(x.func, ast.Attribute):
                yield x, x.func.value
            elif name in SAVERS and args:
                yield x, args[0]
            elif name in COPIES and len(args) > 1:
                yield x, args[1]
            elif name == 'open':
                bound = isinstance(x.func, ast.Attribute) and not (isinstance(x.func.value, ast.Name) and x.func.value.id in ('os', 'io'))
                mode = mode or (args[0] if bound and args else args[1] if not bound and len(args) > 1 else None)
                if isinstance(mode, ast.Constant) and isinstance(mode.value, str) and set(mode.value) & set('wx'):
                    yield x, x.func.value if bound else args[0]
        elif isinstance(x, (ast.List, ast.Tuple)):  # a command line: --list FILE, --out FILE
            for flag, path in zip(x.elts, x.elts[1:]):
                if isinstance(flag, ast.Constant) and flag.value in ('--list', '--out', '--output', '--log', '--report', '-o'):
                    yield x, path


def origin(function, path):
    """The expression a path was made from, when it is a name that is set 1 time."""
    for _ in range(4):
        if not isinstance(path, ast.Name):
            break
        made = [x.value for x in nodes(function) if isinstance(x, ast.Assign) and any(isinstance(t, ast.Name) and t.id == path.id for t in x.targets)]
        if len(made) != 1:
            break
        path = made[0]
    return path


def in_loop(call):
    while (call := getattr(call, 'up', None)) is not None:
        if isinstance(call, (ast.For, ast.While, ast.ListComp, ast.SetComp, ast.DictComp, ast.GeneratorExp)):
            return True
        if isinstance(call, (ast.FunctionDef, ast.Lambda)):
            return False
    return False


def is_value(node, name):
    """Whether a name is a parameter or a variable where it is used, and so not the function of that name."""
    while (node := getattr(node, 'up', None)) is not None:
        if isinstance(node, (ast.FunctionDef, ast.Lambda)):
            if name in parameters(node) or any(isinstance(x, ast.Name) and x.id == name and isinstance(x.ctx, ast.Store) for x in nodes(node)):
                return True
            if any(isinstance(x, ast.FunctionDef) and x.name == name for x in nodes(node)):
                return False
    return False


def loop_names(node):
    """The names that the loops around a place set."""
    found = set()
    while (node := getattr(node, 'up', None)) is not None and not isinstance(node, ast.FunctionDef):
        for loop in [node] if isinstance(node, ast.For) else getattr(node, 'generators', ()):
            found |= names(loop.target)
    return found


def changing(call):
    """The names whose value is another one in each turn of the loops around a start."""
    found, function, node = loop_names(call), None, call
    while (node := getattr(node, 'up', None)) is not None and function is None:
        if isinstance(node, ast.While):
            found |= {x.id for x in ast.walk(node) if isinstance(x, ast.Name) and isinstance(x.ctx, ast.Store)}
        function = node if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)) else None
    return spread_names(function, found, own) if function else found


def side_by_side(code):
    """(functions with several starts, {(file, line, path): the calls that lead there})"""
    places, seen, count = {}, set(), 0

    def look(file, function, differ, way):
        key = id(function), frozenset(differ)
        if key in seen or len(way) > DEPTH:
            return
        seen.add(key)
        way = [*way, getattr(function, 'name', 'lambda')]
        differ = spread_names(function, differ, own)
        for node, path in written(function):
            made = origin(function, path)
            if isinstance(made, (ast.BinOp, ast.JoinedStr)) and not own(path, differ) and not own(made, differ):
                places.setdefault((file, node.lineno, ast.unparse(made)), way)
        for x in nodes(function):
            if not isinstance(x, ast.Call):
                continue
            for other, target in code.find(file, called(x)):
                if target is function:
                    continue
                given = parameters(target)
                first = 1 if given[:1] == ['self'] and isinstance(x.func, ast.Attribute) else 0
                passed = {given[i + first] for i, a in enumerate(x.args) if i + first < len(given) and own(a, differ)}
                passed |= {k.arg for k in x.keywords if k.arg and own(k.value, differ)}
                if any(isinstance(a, ast.Starred) and own(a, differ) for a in x.args) or any(k.arg is None and own(k.value, differ) for k in x.keywords):
                    passed |= set(given)
                if first and own(x.func.value, differ):
                    passed.add('self')
                look(other, target, passed, way)

    for file, tree in code.trees.items():
        single = {}
        for call in ast.walk(tree):
            if not isinstance(call, ast.Call) or called(call) not in MAPS | ONE or getattr(call.func, 'id', '') == 'map':
                continue  # map() itself works in order
            for given in [*call.args, *(k.value for k in call.keywords)]:
                fixed, each, held = 0, set(), set()
                if isinstance(given, ast.Call) and called(given) == 'partial' and given.args:
                    turns = changing(call)
                    held = {i for i, a in enumerate(given.args[1:]) if own(a, turns)} if in_loop(call) else set()
                    fixed, given = len(given.args) - 1, given.args[0]
                if isinstance(given, ast.Lambda):
                    found = [(file, given)]
                elif isinstance(given, ast.Name) and is_value(call, given.id):
                    continue
                elif isinstance(given, (ast.Name, ast.Attribute)):
                    found = code.find(file, given.id if isinstance(given, ast.Name) else given.attr)
                    if isinstance(given, ast.Attribute) and names(given.value) & loop_names(call):
                        each = {'self'}  # a method of another object in each start
                else:
                    continue
                for other, function in found:
                    if called(call) in ONE and not in_loop(call):
                        single[id(function)] = single.get(id(function), 0) + 1
                        if single[id(function)] < 2:
                            continue
                    count += 1
                    own_names = [n for i, n in enumerate(parameters(function)) if i >= fixed or i in held]
                    if called(call) == 'submit' and in_loop(call) and given is call.args[0] and not any(isinstance(a, ast.Starred) for a in call.args):
                        turns = changing(call)
                        own_names = own_names[1:] if own_names[:1] == ['self'] and isinstance(given, ast.Attribute) else own_names
                        own_names = [n for n, a in zip(own_names, call.args[1:]) if own(a, turns)]
                        own_names += [k.arg for k in call.keywords if k.arg and own(k.value, turns)]
                    look(other, function, set(own_names) - {'self'} | each, [f'{file}:{call.lineno}'])
    return count, places


def programs(code):
    """{(file, line, path): function} of files in a folder of every RUT program that are written under their last name."""
    places = {}
    shared = lambda value, known: bool(names(value) & known) or any(word in SHARED for word in words(value))  # noqa: E731
    for file, tree in code.trees.items():
        top = {t.id for x in tree.body if isinstance(x, ast.Assign) and shared(x.value, set()) for t in x.targets if isinstance(t, ast.Name)}
        for function in (f for found in code.defs[file].values() for f in found):
            common, differ = spread_names(function, top, shared), spread_names(function, (), own)
            for node, path in written(function):
                made = origin(function, path)
                if (shared(path, common) or shared(made, common)) and not own(path, differ) and not own(made, differ):
                    places.setdefault((file, node.lineno, ast.unparse(made)), function.name)
    return places


def rut(root=ROOT):
    return Code({p.relative_to(root).as_posix(): p.read_text(encoding='utf-8-sig')
                 for part in PARTS for p in sorted((root / part).rglob('*.py')) if '__pycache__' not in p.parts})


if __name__ == '__main__' and sys.argv[1:2] == ['--list']:
    code = rut(Path(sys.argv[2]) if len(sys.argv) > 2 else ROOT)
    count, first = side_by_side(code)
    second = programs(code)
    print(len(code.trees), 'files', count, 'side by side', len(first), 'places;', len(second), 'places of 2 programs; unread', code.unread)
    for (file, line, path), way in sorted(first.items()):
        print('1', f'{file}:{line}', path[:90], '|', ' > '.join(way))
    for (file, line, path), name in sorted(second.items()):
        print('2', f'{file}:{line}', path[:90], '|', name)
    raise SystemExit

# Places that are right although their name is the same in several starts: (rule, file, function, path): why.
# An entry that is not found any more is named, and can be taken out.
KNOWN = {
    (1, 'app/scripts/universal_pipeline.py', 'execute', "output.parent / (output.name + '.worker.log')"): 'named after the output of the job',
    (1, 'app/scripts/universal_tf2port.py', 'produce', 'folder / path.name'): 'a new folder for each kept pak',
    (1, 'formats/scripts/native_analysis.py', 'execute', 'dest / name'): 'a batch folder for each start',
    (1, 'foundation/scripts/package_listings.py', '_place', 'place / TAG[0]'): 'a fixed text, the same from everyone',
    (1, 'modules/ReInterface/rui/rui_retail_converter.py', 'atlas_catalog', "destination / (package.stem + '_' + key)"): 'a folder for each package, and no 2 starts have the same one',
    (1, 'modules/RePort/porting/camo_sources.py', 'acquire', "workspace / 'camo-list.json'"): 'under the lease of its cache folder',
    (1, 'modules/RePort/porting/camo_sources.py', 'acquire', "workspace / 'receipt.json'"): 'under the lease of its cache folder',
    (1, 'modules/RePort/porting/port_resolution.py', '_inventory', "work / (stem + '.csv')"): 'the caller gives each start its name',
    (2, 'app/scripts/universal_worker.py', '_run', "str(folder / 'source')"): 'a private folder that was checked to be empty',
    (2, 'app/scripts/universal_worker.py', '_run', 'str(folder)'): 'a private folder that was checked to be empty',
    (2, 'formats/scripts/native_analysis.py', 'compiled_adapter', "compiler / (str(i) + '-' + jar.name)"): 'under the lock of the adapter',
    (2, 'formats/scripts/native_analysis.py', 'compiled_adapter', 'log'): 'under the lock of the adapter',
    (2, 'formats/scripts/native_analysis.py', 'compiled_adapter', "adapter_root / 'READY'"): 'under the lock of the adapter',
    (2, 'foundation/scripts/package_listings.py', '_place', 'place / TAG[0]'): 'a fixed text, the same from everyone',
    (2, 'modules/ReAudition/audio_authoring/miles_voice_lines.py', 'deliver', "package / places['manifest']"): 'the output folder of the caller',
    (2, 'modules/RePort/porting/port_packages.py', 'pack', 'target'): 'in a temporary folder of its own',
    (2, 'modules/RePort/porting/port_packages.py', 'pack', "temporary / 'build.json'"): 'in a temporary folder of its own',
}


class SideBySideNames(unittest.TestCase):
    def first(self, **files):
        return [path for _, _, path in side_by_side(Code({f'{k}.py': v for k, v in files.items()}))[1]]

    def second(self, text):
        return [path for _, _, path in programs(Code({'a.py': text}))]

    def test_the_list_of_lacking_assets_is_found(self):
        """port_resolution.py, 2027-01: every start wrote lacking.json into the folder they share."""
        bad = '''
def resolve(work, rows, pool):
    def one(row):
        (work / 'lacking.json').write_text(str(row))
    return list(pool.map(one, rows))
'''
        self.assertEqual(["work / 'lacking.json'"], self.first(a=bad))
        self.assertEqual([], self.first(a=bad.replace("'lacking.json'", "f'{row}-lacking.json'")))

    def test_the_listing_of_a_package_is_found_through_the_calls(self):
        """research_adapter.py, 2027-01: models side by side listed into the same inventory.json, 3 calls further down."""
        adapter = '''
def listing(package, work):
    target = work / 'inventory.json'
    target.write_text(package)
'''
        caller = '''
def convert(package, work):
    return listing(package, work)
def port(packages, work, pool):
    for package in packages:
        pool.submit(convert, package, work)
'''
        self.assertEqual(["work / 'inventory.json'"], self.first(adapter=adapter, caller=caller))
        self.assertEqual([], self.first(adapter=adapter, caller=caller.replace('convert, package, work', 'convert, package, work / package')))

    def test_steps_are_starts_too(self):
        bad = '''
def make(work):
    (work / 'made.json').write_text('')
def steps(works):
    return [Step(f'{w}', partial(make, works)) for w in works]
'''
        self.assertEqual(["work / 'made.json'"], self.first(a=bad))
        self.assertEqual([], self.first(a=bad.replace('partial(make, works)', 'partial(make, w)')))

    def test_a_name_that_2_programs_share_is_found(self):
        bad = '''
def keep(data):
    (WORKSPACE / 'cache/list.json').write_text(data)
'''
        good = '''
def keep(data):
    place = WORKSPACE / f'cache/{uuid4().hex}.new'
    place.write_text(data)
    place.replace(WORKSPACE / 'cache/list.json')
'''
        self.assertEqual(["WORKSPACE / 'cache/list.json'"], self.second(bad))
        self.assertEqual([], self.second(good))

    def test_rut(self):
        code = rut()
        self.assertEqual([], code.unread)
        count, first = side_by_side(code)
        self.assertGreater(count, 0)
        found = {(1, file, way[-1], path): (line, way) for (file, line, path), way in first.items()}
        found |= {(2, file, name, path): (line, [name]) for (file, line, path), name in programs(code).items()}
        new = [f'{key[1]}:{found[key][0]} {key[3]}  ({" > ".join(found[key][1])})' for key in sorted(found.keys() - KNOWN.keys())]
        self.assertEqual([], new, 'The same file is written by several starts or programs: give each its own name')
        for key in sorted(KNOWN.keys() - found.keys()):
            print('Not there any more, can be taken out of KNOWN:', *key[1:], file=sys.stderr)


if __name__ == '__main__':
    unittest.main()

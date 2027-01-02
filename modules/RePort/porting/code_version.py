"""The version of the code behind a kind of cached work: only what that work can reach.

A cache must make its entries again when the code that made them changes, and only then. A hash of all code files
throws everything away for a change in any of them. Here the definitions are followed from the functions that do the
work, through the imports of each file. Loading a file runs the rest of it, so that part counts for each file reached.

Some code is not called by a name that can be followed: a module looked up by its name as text, or handed on as a
value. Any definition of such a module counts as soon as something reached uses its name on an unknown object.
Comments, line breaks and descriptions change nothing.
"""

import ast
import functools
import hashlib
import json
from pathlib import Path
import re
import sys

import rut_reads
from rut_scratch import TemporaryDirectory, replace

DEFINITIONS = ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef


class _Part:
    """1 definition of a file (a function, a class or a plain value), or with name None everything else in it."""

    def __init__(self, file, name, node):
        self.file, self.name = file, name
        self.function = bool(getattr(node, 'body', None)) and all(isinstance(part, DEFINITIONS[:2]) for part in node.body)
        self.runs = any(isinstance(part, DEFINITIONS[:2]) for part in ast.walk(node))  # it has code that can run later, or not
        self.names, self.members, self.free, self.texts = set(), set(), set(), set()
        self.imports = {}  # name here: (module, name in it or None)
        self.loads, self.all_of = set(), set()
        bases = set()
        for part in ast.walk(node):
            if isinstance(part, ast.Attribute):
                self.free.add(part.attr)
                if isinstance(part.value, ast.Name):
                    self.members.add((part.value.id, part.attr))
                    bases.add(id(part.value))
            elif isinstance(part, ast.Name) and id(part) not in bases:
                self.names.add(part.id)
            elif isinstance(part, ast.Import):
                for alias in part.names:
                    last = alias.name.split('.')[-1]
                    self.loads.update(alias.name.split('.'))
                    self.imports[alias.asname or last] = last, None
            elif isinstance(part, ast.ImportFrom):
                module = (part.module or '').split('.')
                self.loads.update(module)
                for alias in part.names:
                    self.loads.add(alias.name)  # it can be a module of a package
                    if alias.name == '*':
                        self.all_of.add(module[-1])
                    self.imports[alias.asname or alias.name] = module[-1], alias.name
            elif isinstance(part, ast.Constant) and isinstance(part.value, str) and part.value.replace('.', '_').isidentifier():
                self.texts.update(part.value.split('.'))
        for part in ast.walk(node):
            body = getattr(part, 'body', None)
            if isinstance(part, (*DEFINITIONS, ast.Module)) and body and isinstance(body[0], ast.Expr) \
                    and isinstance(body[0].value, ast.Constant) and isinstance(body[0].value.value, str):
                part.body = body[1:]
        self.digest = hashlib.sha256(ast.dump(node).encode()).hexdigest()


@functools.lru_cache(maxsize=None)
def _parsed(file, stamp):
    named, rest = {}, []
    for node in ast.parse(Path(file).read_bytes()).body:
        if isinstance(node, DEFINITIONS):
            names = [node.name]
        elif isinstance(node, ast.Assign) and all(isinstance(t, ast.Name) for t in node.targets):
            names = [t.id for t in node.targets]
        elif isinstance(node, ast.AnnAssign) and isinstance(node.target, ast.Name):
            names = [node.target.id]
        else:
            names = []
        if not isinstance(node, DEFINITIONS) and any(isinstance(part, ast.Call) for part in ast.walk(node)):
            names = []  # it can do more than give a name to a value
        for name in names:
            named.setdefault(name, []).append(node)
        if not names:
            rest.append(node)
    parts = {name: _Part(file, name, ast.Module(nodes, [])) for name, nodes in named.items()}
    parts[None] = _Part(file, None, ast.Module(rest, []))
    return parts


@functools.lru_cache(maxsize=None)
def _digest(file, stamp):
    return hashlib.sha256(Path(file).read_bytes()).hexdigest()


@functools.lru_cache(maxsize=None)
def _resolved(file):
    return Path(file).resolve()


def _stamp(path):
    info = path.stat()
    return info.st_mtime_ns, info.st_size


class _Reach:
    def __init__(self, files, leave=None):
        self.files, self.modules, self.leave = {}, {}, leave
        for path in files:
            file = str(path)
            self.files[file] = _parsed(file, _stamp(path))
            self.modules.setdefault(path.parent.name if path.stem == '__init__' else path.stem, []).append(file)
        self.found, self.waiting = {}, []
        self.loose, self.free = set(), set()  # modules used as values, and the names used on unknown objects

    def add(self, file, name):
        part = self.files[file].get(name)
        if part and (file, name) not in self.found and not (self.leave and self.leave(file, name, part)):
            self.found[file, name] = part
            self.waiting.append(part)
            self.add(file, None)
        return part is not None

    def member(self, module, name, seen=()):
        """A name of a module: its own, or one it imported itself."""
        for file in self.modules.get(module, ()):
            self.add(file, None)
            if self.add(file, name) or (file, name) in seen:
                continue
            rest = self.files[file][None]
            if name in rest.imports:
                self.imported(*rest.imports[name], seen=(*seen, (file, name)))
            for other in rest.all_of:
                self.member(other, name, (*seen, (file, name)))

    def imported(self, module, name, seen=()):
        if name is None or name in self.modules:
            self.loose.add(name or module)
        if name:
            self.member(module, name, seen)

    def follow(self, part):
        rest = self.files[part.file][None]
        imports = {**rest.imports, **part.imports}
        for module in part.loads:
            for file in self.modules.get(module, ()):
                self.add(file, None)
        for name in part.names:
            self.add(part.file, name)
            if name in imports:
                self.imported(*imports[name])
            for module in rest.all_of | part.all_of:
                self.member(module, name)
        known = set()
        for base, name in part.members:
            if base not in imports:
                self.add(part.file, base)
                continue
            module, inner = imports[base]
            if inner is None or inner in self.modules:
                self.member(inner or module, name)
                known.add(name)
            else:
                self.member(module, inner)
        self.free |= part.free - known | part.texts
        for text in part.texts:
            self.add(part.file, text)
        self.loose |= part.texts & self.modules.keys()

    def run(self):
        while True:
            while self.waiting:
                self.follow(self.waiting.pop())
            for module in self.loose:
                for file in self.modules.get(module, ()):
                    self.add(file, None)
                    for name in self.files[file].keys() & self.free:
                        self.add(file, name)
            if not self.waiting:
                return self.found


def parts(file):
    """{name or None: part} of a file."""
    return _parsed(str(_resolved(str(file))), _stamp(Path(file)))


def reached(roots, files, leave=None):
    """{(file, name or None): part} of what `roots`, (file, name) pairs, can reach in `files`. leave(file, name, part): what is not followed."""
    roots = [(str(Path(file).resolve()), name) for file, name in roots]
    reach = _Reach(sorted({_resolved(str(f)) for f in files} | {Path(f) for f, _ in roots}), leave)
    for file, name in roots:
        if not reach.add(file, name):
            raise ValueError(f'{Path(file).name} has no {name}')
    return reach.run()


def code_version(roots, files, kept=None):
    """SHA-256 of the definitions that `roots` can reach. kept: a folder for the answers, each until a file changes."""
    version = _code_version(roots, files, kept)
    rut_reads.reached(roots, files, version)
    return version


@rut_reads.unseen
def _code_version(roots, files, kept):
    if kept is not None:
        files = sorted({_resolved(str(file)) for file in files} | {_resolved(str(file)) for file, _ in roots})
        asked = [[Path(file).name, name] for file, name in roots]
        held = [[file.parent.name, file.name, _digest(file, _stamp(file))] for file in (*files, Path(__file__))]
        answer = Path(kept) / (hashlib.sha256(json.dumps([sys.version, asked, held]).encode()).hexdigest() + '.txt')
        try:
            if re.fullmatch('[0-9a-f]{64}', version := answer.read_text()):
                return version
        except OSError:
            pass
        version = _code_version(roots, files, None)
        answer.parent.mkdir(parents=True, exist_ok=True)
        with TemporaryDirectory(dir=answer.parent) as folder:
            made = Path(folder) / answer.name
            made.write_text(version)
            replace(made, answer)
        return version
    # Without the folder of the tool: the same code is the same version in every copy of it.
    rows = sorted((Path(file).name, name or '', part.digest) for (file, name), part in reached(roots, files).items())
    return hashlib.sha256(json.dumps(rows).encode()).hexdigest()

"""Every fault that the game's compiler would find in the whole script set of a game, without the game (ReWire).

The compiler of the game ends the compile of a side at its first error, so a game start tells 1 fault. This reads all
scripts as each side (SERVER, CLIENT, UI) loads them, with the overrides and the scripts of the enabled mods, and lists:
names that nothing defines, calls with a wrong number of arguments, members that a struct or enum lacks, names defined
twice, functions that are shared and not made, shared declarations behind the first function, and places (@name@) that the
recipe of a mod had to fill.

What the engine defines stands by name in the game's programs, its plugins included (engine_names), and the values of the enums
it makes from a list of names stand in that list. A fault counts only when the same set without the mods does not have it:
what the game's own scripts do is right. beyond() puts that together, for compare() and the merge.
"""

import functools
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402,F401  (finds every scripts folder)
import kept_results  # noqa: E402
from universal_script_names import engine_name, engine_names as method_names  # noqa: E402
from script_text import active_text, condition, strip_comments  # noqa: E402

SIDES = ('SERVER', 'CLIENT', 'UI')
ROOT = 'scripts/vscripts/'
LISTS = 'scripts/vscripts/scripts.rson'
LEVELS = 'scripts/levels'
TOKEN = re.compile(r"""\$?"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])'|\d[\w.]*|[A-Za-z_]\w*|<-|::|==|!=|<=|>=|&&|\|\||\+\+|--|[-+*/%^&|]=|\.\.\.|\S""")
KEYWORDS = frozenset('''if else for foreach while do switch case default break continue return function thread delaythread wait waitthread
waitthreadsolo waitthreadsolodelay expect in typeof clone delete try catch throw unreachable untyped global const enum struct typedef null true false this
new instanceof yield resume extends class static globalize_all_functions functionref'''.split())
GENERIC = frozenset(('array', 'table'))
OPEN, CLOSE = {'(': ')', '[': ']', '{': '}'}, {')', ']', '}'}
VALUE_BEFORE_TABLE = frozenset(('=', '(', ',', 'return', '<-', '[', ':', '?', '+', '||', '&&', 'in'))


# a name for the network has to be registered before a script reads, writes or calls it; the engine stops the function that does it without
NET_USE = re.compile(r'\b(?:[GS]et\w*Net(?:Bool|Int|Float\w*|Time|Entity)|GetNetworkedVariableIndex|Remote_CallFunction_\w+)\s*\([^"\n]*"(\w+)"|\blevel\s*\.\s*nv\s*\.\s*(\w+)')
REGISTER = re.compile(r'(?<!function )\b\w*Register\w*\s*\(\s*("(\w+)"|\w)')


class File:
    """What 1 script defines for 1 side, and the places where it uses names."""

    def __init__(self, text):
        self.tokens, self.lines = [], []
        for number, line in enumerate(text.split('\n'), 1):
            for m in TOKEN.finditer(line):
                self.tokens.append('""' if m[0][0] in '"$\'' and len(m[0]) > 1 and m[0][-1] in '"\'' else m[0])
                self.lines.append(number)
        self.match = self._matches()
        self.functions, self.shared_functions, self.open = {}, set(), False  # name: [(least, most, params, first, last)]
        self.consts, self.enums, self.structs, self.typedefs, self.variables = {}, {}, {}, {}, {}  # name: shared
        self.members, self.fields = {}, {}  # enum: {member}; struct: {member: type or None}
        calls = list(REGISTER.finditer(text))
        self.registered = {m[2] for m in calls if m[2]}
        if any(not m[2] for m in calls):  # it registers the names of a list
            self.registered.update(re.findall(r'"(\w+)"', NET_USE.sub('', text)))
        self.net = [(m[1] or m[2], number) for number, line in enumerate(text.split('\n'), 1) for m in NET_USE.finditer(line)]
        self.faults, self.types = [], []  # types: [(name, line)] that the declarations outside the functions read
        t = self.tokens  # texts are empty in it and comments are gone
        self.faults += [('unfilled', f'@{t[at + 1]}@', self.lines[at]) for at, word in enumerate(t[:-2])
                        if word == '@' == t[at + 2] and is_word(t[at + 1]) and self.lines[at] == self.lines[at + 2]]
        self.methods = [(t[at + 1], self.lines[at + 1]) for at, word in enumerate(t[:-2])
                        if word == '.' and t[at + 2] == '(' and engine_name(t[at + 1])]  # the engine has it under another name
        self._top()

    def _matches(self):
        out, stack, t = {}, [], self.tokens
        for at, word in enumerate(t):
            if word in OPEN:
                stack.append(at)
            elif word in CLOSE:
                while stack and OPEN[t[stack[-1]]] != word:
                    stack.pop()  # a bracket that is never closed
                if stack:
                    out[stack.pop()] = at
        return out

    def _end(self, at):
        """The index behind the statement that starts at this token: the line ends outside every bracket."""
        t, lines, n = self.tokens, self.lines, len(self.tokens)
        while at < n:
            if t[at] in OPEN:
                at = self.match.get(at, n - 1)
            if at + 1 >= n or lines[at + 1] != lines[at]:
                return at + 1
            at += 1
        return n

    def _name(self, first, last):
        """(name, type) of a declaration in these tokens: the last word before = or the end."""
        t, at = self.tokens, first
        while at < last and t[at] != '=':
            at = self.match.get(at, at) + 1 if t[at] in OPEN else at + 1
        at = min(at, last)
        if at - 1 >= first and is_word(t[at - 1]):
            return t[at - 1], (t[first] if at - 1 == first + 1 and is_word(t[first]) else None)
        return None, None

    def _reads(self, first, last):
        """Note the types and default values that the declaration in these tokens reads. A word behind a type is the name it declares,
        as is one that stands alone between the brackets of a function."""
        t, at, inside = self.tokens, first, []
        while at < last:
            word, before = t[at], t[at - 1] if at > first else ''
            if word == '(':
                inside.append(before != 'functionref')
            elif word == ')' and inside:
                inside.pop()
            alone = inside and inside[-1] and before in ('(', ',') and t[at + 1] in (',', ')', '=')
            if is_word(word) and not alone and not (before in ('.', '>', ']', '&', ')', 'function', 'const', 'struct', 'enum') or before and is_word(before)):
                self.types.append((word, self.lines[at]))
            if before == '=' and (word in OPEN or at + 1 < last and t[at + 1] not in (',', ')')):
                at = self.match.get(at, at) if word in OPEN else at  # a value: only its first name
                while at + 1 < last and t[at + 1] not in (',', ')'):
                    at = self.match.get(at + 1, at + 1) if t[at + 1] in OPEN else at + 1
            at += 1

    def _params(self, first, last):
        """[(name, type, has default)] and whether more may follow, of the tokens between the brackets of a function."""
        t, out, more, start, at, angle = self.tokens, [], False, first, first, 0
        while at <= last:
            word = t[at] if at < last else ','
            if word in OPEN:
                at = self.match.get(at, at)
            elif word in ('<', '<-') and (angle or at == first or opens_angle(t[at - 1])):
                angle += 1
            elif word == '>' and angle:
                angle -= 1
            elif word == ',' and not angle:
                if at > start:
                    if t[start] == '...':
                        more = True
                    else:
                        name, kind = self._name(start, at)
                        out.append((name, kind, '=' in t[start:at]))
                start = at + 1
            at += 1
        return out, more

    def _top(self):
        t, n, at, first_function = self.tokens, len(self.tokens), 0, False
        while at < n:
            word, shared = t[at], False
            if word == 'global':
                shared = True
                if first_function:
                    self.faults.append(('late', ' '.join(t[at:self._end(at)][:4]), self.lines[at]))
                at += 1
                if at >= n:
                    break
                word = t[at]
                if word == 'function' and at + 1 < n and (at + 2 >= n or t[at + 2] != '('):
                    self.shared_functions.add(t[at + 1])
                    at += 2
                    continue
            if word == 'globalize_all_functions':
                self.open = True
                at += 1
            elif word == 'untyped':
                at += 1
            elif word == 'enum' and at + 2 < n and t[at + 2] == '{':
                end = self.match.get(at + 2, n - 1)
                self.enums[t[at + 1]] = shared
                self.members[t[at + 1]] = {t[i] for i in range(at + 3, end) if is_word(t[i]) and t[i + 1] in (',', '=', '}')
                                           or is_word(t[i]) and self.lines[i + 1] != self.lines[i] and (t[i - 1] in ('{', ',') or self.lines[i - 1] != self.lines[i])}
                at = end + 1
            elif word == 'struct':
                named = at + 1 < n and t[at + 1] != '{'
                brace = at + 1 + named
                if brace >= n or t[brace] != '{':
                    at += 1
                    continue
                end = self.match.get(brace, n - 1)
                name = t[at + 1] if named else '{' + (t[end + 1] if end + 1 < n else '') + '}'
                fields, i = {}, brace + 1
                while i < end:
                    stop = min(self._end(i), end)
                    member, kind = self._name(i, stop)
                    self._reads(i, stop)
                    if member:
                        fields[member] = kind
                    i = max(stop, i + 1)
                self.fields[name], self.structs[name] = fields, shared
                if not named and end + 1 < n:
                    self.variables[t[end + 1]] = (shared, name)
                at = end + 1 + (not named)
            elif word == 'const':
                end = self._end(at)
                name, _ = self._name(at + 1, end)
                if name:
                    self.consts[name] = shared
                    self._reads(at, end)
                at = end
            elif word == 'typedef':
                if at + 1 < n:
                    self.typedefs[t[at + 1]] = shared
                    self._reads(at + 2, self._end(at))
                at = self._end(at)
            else:
                made = self._function(at)
                if made:
                    first_function, at = True, made
                    continue
                end = self._end(at)
                name, kind = self._name(at, end)
                if name and end - at > 1 and t[at] not in OPEN and not (end - at > 2 and t[at + 1] in ('(', '.')):
                    self.variables[name] = (shared, kind)
                    self._reads(at, end)
                at = max(end, at + 1)

    def _function(self, at):
        """The index behind the function that starts at this token, or None."""
        t, n, line, i = self.tokens, len(self.tokens), self.lines[at], at
        while i < n and self.lines[i] == line and t[i] not in ('=', '{'):
            if t[i] == 'function' and i + 2 < n and is_word(t[i + 1]) and t[i + 2] == '(':
                close = self.match.get(i + 2)
                if close is None or close + 1 >= n or t[close + 1] != '{':
                    return None
                end = self.match.get(close + 1, n - 1)
                params, more = self._params(i + 3, close)
                self._reads(at, close)
                least = next((k for k, row in enumerate(params) if row[2]), len(params))
                self.functions.setdefault(t[i + 1], []).append((least, None if more else len(params), params, close + 1, end))
                return end + 1
            i = self.match.get(i, i) + 1 if t[i] == '(' else i + 1
        return None

    def arguments(self, open_at):
        """How many arguments stand between this bracket and its end."""
        t, close = self.tokens, self.match.get(open_at)
        if close is None:
            return None
        count, at, angle = 0 if close == open_at + 1 else 1, open_at + 1, 0
        while at < close:
            word = t[at]
            if word in OPEN:
                at = self.match.get(at, at)
            elif word in ('<', '<-') and (angle or opens_angle(t[at - 1])):
                angle += 1
            elif word == '>' and angle:
                angle -= 1
            elif word == ',' and not angle:
                count += 1
            at += 1
        return count


def opens_angle(before):
    """Whether a < behind this token opens a vector or the types of an array or table, and is not a comparison."""
    return before in GENERIC or not (before in (')', ']') or before[0].isalnum() or before[0] in '_"') or before in KEYWORDS and before not in ('this', 'null', 'true', 'false')


def is_word(text):
    return (text[0].isalpha() or text[0] == '_') and text not in KEYWORDS


@functools.lru_cache(None)
def _file(text):
    return File(text)


def read(path):
    raw = Path(path).read_bytes()
    if raw[:2] in (b'\xff\xfe', b'\xfe\xff'):
        return raw.decode('utf-16')
    return raw.decode('utf-8-sig', 'replace')


# ---------------------------------------------------------------- what the engine defines

WORD = re.compile(rb'[A-Za-z_]\w*')
NATIVE = re.compile(rb'(?<!\w)[A-Za-z_]\w*(?=\0)')


@functools.lru_cache(None)
def _program_names(path, stamp):
    name = kept_results.key('program-names', NATIVE.pattern.decode(), kept_results.of_file(path))
    if (words := kept_results.get(name)) is kept_results.MISSING:
        kept_results.put(name, words := sorted({word.decode() for word in NATIVE.findall(Path(path).read_bytes())}))
    return frozenset(word.encode() for word in words)


def engine_names(game, lists=()):
    """Every name that can be one of the engine in this game: the words that end a text in its programs and plugins. Each function and
    constant that they give to scripts is there by its name. A word that is no name of a script may be there too, so this
    tells for certain only what the engine does not have. lists: files of names that the engine makes a constant of each."""
    return frozenset().union(*(_program_names(*row) for row in _programs(game)), *(WORD.findall(strip_comments(read(path)).encode()) for path in lists))


def _programs(game):
    game = Path(game)
    return [(str(path), (path.stat().st_mtime_ns, path.stat().st_size)) for path in (*game.glob('*.exe'), *game.glob('*.dll'), *(game / 'bin').rglob('*.dll'))]


def program_names_later(game):
    """Read the programs of a game for engine_names() while the caller goes on. The names stay between runs; call the result to wait."""
    jobs = [_submit(_program_names, *row) for row in _programs(game)]
    return lambda: [job() for job in jobs] and None


# ---------------------------------------------------------------- which scripts a side loads


def listed(rson, flags):
    blocks = re.findall(r'When\s*:\s*"([^"]*)"\s*Scripts\s*:\s*\[([^\]]*)\]', strip_comments(rson), re.I)
    return [name for when, names in blocks if condition(when, flags) for name in names.split()]


def script_set(game, rules, mods=()):
    """{'files': {route below the game's roots, lower case: path}, 'lists': [(path of a scripts.rson, folder of its scripts)],
    'levels': {map: path of its list}} of a game with the overrides and scripts of these mod folders, in mount order."""
    game, files, levels = Path(game), {}, {}
    kinds = tuple(rules['merge']['scripts'])
    for base in reversed(rules['merge']['base_roots']):
        top = game / base / 'scripts'
        for path in top.rglob('*'):
            if path.suffix.casefold() in kinds and path.is_file():
                files[path.relative_to(game / base).as_posix().casefold()] = path
        for path in (game / base / LEVELS).glob('*.rson'):
            levels[path.stem.casefold()] = path
    lists = [(path, None, LISTS) for base in rules['merge']['base_roots'] if (path := game / base / LISTS).is_file()][:1]
    for mod in mods:
        mod = Path(mod)
        for path in (mod / rules['dir']).rglob('*'):
            if path.suffix.casefold() in kinds and path.is_file():
                files[path.relative_to(mod / rules['dir']).as_posix().casefold()] = path
        for path in (mod / rules['dir'] / LEVELS).glob('*.rson'):
            levels[path.stem.casefold()] = path
        if (mod / rules['dir'] / LISTS).is_file() and lists:
            lists[0] = (mod / rules['dir'] / LISTS, None, LISTS)
        if (mod / LISTS).is_file():
            lists.append((mod / LISTS, mod / ROOT, None))
    return {'files': files, 'lists': lists, 'levels': levels, 'texts': {}}


def flags_of(texts):
    """The names that an #if of these scripts can ask for and that a constant of them sets to true."""
    out = set()
    for text in texts:
        out.update(re.findall(r'(?m)^[ \t]*(?:global[ \t]+)?const[ \t]+(?:bool[ \t]+)?(\w+)[ \t]*=[ \t]*(?:true|1)[ \t]*$', text))
    return out


class Side:
    """The scripts that 1 side loads, as it compiles them."""

    @staticmethod
    def sources(found, side, developer, level=None, always=('MP', 'PC_PROG')):
        """(what an #if can ask for, [(route, path)] of the scripts) of a side."""
        on = {side: True, 'DEV': developer, **{name: True for name in always}}
        if level:
            on['MAP_' + level] = True
        routes = []
        held = found.get('texts', {})  # route: text that stands for the file, for a set that is not written yet
        for path, folder, place in found['lists'] + ([(found['levels'][level], None, None)] if level and level in found['levels'] else []):
            for name in listed(held.get(place) or read(path), on):
                route = (ROOT + name).casefold()
                own = folder / name if folder is not None and (folder / name).is_file() else None
                source = found['files'].get(route) if own is None or route in found['files'] and folder is None else own
                if source is None and own is None:
                    continue
                routes.append((route if own is None else own.as_posix(), source or own))
        return on, routes

    def __init__(self, found, side, developer, level=None, always=('MP', 'PC_PROG')):
        self.side, self.files = side, {}
        on, routes = self.sources(found, side, developer, level, always)
        held = found.get('texts', {})
        texts = {route: strip_comments(held.get(route) or read(path)) for route, path in routes}
        consts = {**{name: True for name in flags_of(texts.values())}, **on, 'DEVELOPER': developer}
        for route, text in texts.items():
            self.files[route] = _file(active_text(text, consts))
        self.names, self.functions, self.fields, self.members = {}, {}, {}, {}  # shared name: [route]
        for route, file in self.files.items():
            shared = {*file.shared_functions, *(file.functions if file.open else ())}
            for name in shared:
                self.names.setdefault(name, []).append(route)
                if name in file.functions:
                    self.functions.setdefault(name, []).extend(file.functions[name])
            for table in (file.consts, file.enums, file.structs, file.typedefs):
                for name, is_shared in table.items():
                    if is_shared:
                        self.names.setdefault(name, []).append(route)
            for name, (is_shared, _) in file.variables.items():
                if is_shared:
                    self.names.setdefault(name, []).append(route)
            for name, is_shared in file.structs.items():
                if is_shared:
                    self.fields[name] = file.fields[name]
            for name, is_shared in file.enums.items():
                if is_shared:
                    self.members[name] = file.members[name]

    def faults(self):
        """[(kind, what, route, line)]"""
        out = []
        for name, routes in self.names.items():
            if len(routes) > 1:
                out.append(('twice', name, routes[-1], 0))
        made = {name for file in self.files.values() for name in file.functions}
        held = {field for file in self.files.values() for fields in file.fields.values() for field in fields}
        registered = set().union(*(file.registered for file in self.files.values()))
        for route, file in self.files.items():
            out += [('not registered', name, route, line) for name, line in file.net if name not in registered] if self.side != 'UI' else []
            out += [(kind, what, route, line) for kind, what, line in file.faults]
            for name in file.shared_functions - file.functions.keys() - made:
                out.append(('not made', name, route, 0))
            for name, rows in file.functions.items():
                if len(rows) > 1:
                    out.append(('twice', name, route, file.lines[rows[1][3]]))
            out += [('misnamed method', f'{name}, here {engine_name(name)}', route, line) for name, line in file.methods
                    if name not in made and name not in held]
            own = {*file.functions, *file.consts, *file.enums, *file.structs, *file.typedefs, *file.variables}
            out += [('undefined', name, route, line) for name, line in file.types if name not in own and name not in self.names]
            fields = {**self.fields, **file.fields}
            members = {**self.members, **file.members}
            kinds = {name: kind for name, (_, kind) in file.variables.items() if kind in fields}
            for name, rows in file.functions.items():
                for least, most, params, first, last in rows:
                    out += [(kind, what, route, line) for kind, what, line in self._body(file, own, fields, members, kinds, params, first, last)]
        return out

    def _body(self, file, own, fields, members, file_kinds, params, first, last):
        t, lines, out = file.tokens, file.lines, []
        local, kinds, mixed = {name for name, _, _ in params if name}, dict(file_kinds), set()
        for name, kind, _ in params:
            if name and kind in fields:
                kinds[name] = kind
            elif name:
                mixed.add(name)
        for at in range(first + 1, last):  # what the function declares, anywhere in it
            word, before = t[at], t[at - 1]
            if not is_word(word) or t[at + 1] in ('(', '.'):
                if word == '(' and before == 'function' or word == '(' and before in ('foreach', 'catch'):
                    close = file.match.get(at, at)
                    stop = next((i for i in range(at, close) if t[i] == 'in'), close) if before == 'foreach' else close
                    local.update(t[i] for i in range(at + 1, stop) if is_word(t[i]) and t[i + 1] in (',', ')', '=', 'in'))
                continue
            typed = is_word(before) or before in ('>', ']', '&', 'const') or before == ')' and self._functionref(file, at - 1)
            if typed and before != word:
                local.add(word)
                if before in fields and kinds.get(word, before) == before and word not in mixed:
                    kinds[word] = before
                else:
                    kinds.pop(word, None)
                    mixed.add(word)
                while lines[at - 2] != lines[at] and t[at + 1] == ',' and is_word(t[at + 2]) and lines[at + 2] == lines[at]:
                    at += 2  # vector origin, angles
                    local.add(t[at])
                    kinds.pop(t[at], None)
                    mixed.add(t[at])
        braces = []
        for at in range(first + 1, last):
            word, before, after = t[at], t[at - 1], t[at + 1]
            if word == '{':
                braces.append(before in VALUE_BEFORE_TABLE)
            elif word == '}' and braces:
                braces.pop()
            if not is_word(word) or before in ('.', '::') and not (before == '::' and False):
                continue
            if after == '=' and braces and braces[-1] and (before in ('{', ',') or lines[at - 1] != lines[at]):
                continue  # a key of a table
            known = word in local or word in own or word in self.names
            if not known:
                out.append(('undefined', word, lines[at]))
                if after == '.' and is_word(t[at + 2]) and t[at + 3] not in ('(', '.'):
                    out.append(('enum value', f'{word}.{t[at + 2]}', lines[at]))
                continue
            if word in local and word not in kinds:
                continue
            if after == '(' and before != 'function' and word not in local:
                rows = file.functions.get(word) or (self.functions.get(word) if word not in own else None)
                if rows and len(rows) == 1:
                    count, (least, most, *_) = file.arguments(at + 1), rows[0]
                    if count is not None and (count < least or most is not None and count > most):
                        out.append(('arguments', f'{word}: {count} given, {least if least == most else f"{least} to {most}"} expected', lines[at]))
            elif after == '.' and is_word(t[at + 2]):
                kind, i = kinds.get(word), at + 2
                if kind is None and word not in local and word in members:
                    if t[i] not in members[word]:
                        out.append(('enum member', f'{word}.{t[i]}', lines[at]))
                    continue
                while kind in fields and is_word(t[i]):
                    if t[i] not in fields[kind]:
                        out.append(('member', f'{kind}.{t[i]}', lines[at]))
                        break
                    kind = fields[kind][t[i]]
                    if t[i + 1] != '.':
                        break
                    i += 2
        return out

    @staticmethod
    def _functionref(file, close):
        opened = next((a for a, b in file.match.items() if b == close), None)
        return opened is not None and opened > 0 and file.tokens[opened - 1] == 'functionref'


_pool = None


def pool():
    """The processes that check the sides: every side, developer mode and level is 1 job, on as many cores as there is memory for.
    They stay for the whole job, so a later check finds the files it already read."""
    global _pool
    if _pool is None:
        import atexit  # noqa: PLC0415
        import os  # noqa: PLC0415
        from universal_resources import WorkerPool, pool_workers  # noqa: PLC0415
        _pool = WorkerPool(max(1, pool_workers(None, os.cpu_count() or 1, worker_mib=512)))
        atexit.register(_pool.shutdown, wait=False, cancel_futures=True)
    return _pool


def _submit(call, *args):
    """A job of the pool: call the result for its value. A job that ended for lack of memory, or whose process did, runs again here,
    after the ones before it, so that a PC with little free memory checks slower and does not stop."""
    global _pool
    import multiprocessing  # noqa: PLC0415
    from concurrent.futures.process import BrokenProcessPool  # noqa: PLC0415
    if multiprocessing.parent_process() is not None:  # already 1 of many jobs of a pool, which gave it its core and its memory
        return functools.partial(call, *args)
    try:
        job = pool().submit(call, *args)
    except BrokenProcessPool:  # by a job before this one
        _pool = None
        job = pool().submit(call, *args)

    def result():
        try:
            return job.result()
        except (MemoryError, BrokenProcessPool) as error:
            print(f'Script check: {" ".join(str(a) for a in args if isinstance(a, str))} ended in its own process ({type(error).__name__}), it runs again alone', file=sys.stderr, flush=True)
            return call(*args)
    return result


_running = {}  # the name of a result: its job, for who asks while it is made, and its value for who asks again in this program


def _kept(call, found, side, developer, level):
    """_submit() for a result that stays between runs: it depends on the scripts that the side loads, their order and its options."""
    on, routes = Side.sources(found, side, developer, level)
    held = found.get('texts', {})
    contents = [(route, kept_results.digest(text) if (text := held.get(route)) else kept_results.of_text(path, read)) for route, path in routes]
    name = kept_results.key(call.__name__.strip('_'), contents, sorted(on.items()), side, developer, level,
                            kept_results.code(__file__, sys.modules['script_text'].__file__, sys.modules['universal_script_names'].__file__),
                            [list(table.items()) for table in method_names()[1:]])
    if name in _running:
        return _running[name]
    if (value := kept_results.get(name)) is not kept_results.MISSING:
        return lambda: value
    job = _submit(call, found, side, developer, level)

    @functools.lru_cache(None)
    def result():
        try:
            value = job()
        except BaseException:
            _running.pop(name, None)  # who asks again gets another try
            raise
        kept_results.put(name, value)
        return value
    _running[name] = result
    return result


def _side_faults(found, side, developer, level):
    """{'files': [route], 'rows': [[kind, what, [[number of the file, line, line...]]]]}, each in the order found. Scripts use the same few
    names at many thousand places, which takes 10 times the room as 1 row each."""
    files, rows = {}, {}
    for kind, what, route, line in Side(found, side, developer, level).faults():
        places, file = rows.setdefault((kind, what), []), files.setdefault(route, len(files))
        if places and places[-1][0] == file:
            places[-1].append(line)
        else:
            places.append([file, line])
    return {'files': list(files), 'rows': [[*key, places] for key, places in rows.items()]}


def _side_functions(found, side, developer, level):
    return sorted({name for file in Side(found, side, developer, level).files.values() for name in file.functions})


def functions_made(found):
    """The names of all functions in the scripts that a set loads on any side."""
    return set().union(*[job() for job in [_kept(_side_functions, found, side, True, None) for side in SIDES]])


def faults_later(found, levels=(), sides=SIDES):
    """faults() that works while the caller goes on: call the result to wait for it."""
    jobs = [(side, _kept(_side_faults, found, side, developer, level)) for side in sides for level in (None, *levels)
            if not (level and side == 'UI') for developer in (True, False)]

    def result(report=None):
        out = {}
        for side, job in jobs:
            value = job()
            for kind, what, places in value['rows']:
                at = out.setdefault((side, kind, what), {})
                for file, *lines in places:
                    at.update(dict.fromkeys((value['files'][file], line) for line in lines))  # in the order found, each place once
        out = {key: list(rows) for key, rows in out.items()}
        for side in sides if report else ():
            report(side)
        return out
    return result


def faults(found, levels=(), report=None, sides=SIDES):
    """{(side, kind, what): [(route, line)]} of a script set, for a game with and without developer mode, and each of these levels."""
    return faults_later(found, levels, sides)(report)


def beyond(faults, stock, engine, values):
    """The faults of a set that are faults of the mods: not those of the game alone, no name that the engine has, and a value of an
    enum that the engine makes from a list of names only when that list lacks it. A mod's list can lose a name that the game's own scripts read.
    values: {enum: (its names with the mods, its names without them)}."""
    known = {(side, what) for side, kind, what in stock if kind == 'undefined'}
    out = {}
    for (side, kind, what), rows in faults.items():
        if kind == 'enum value':
            enum, name = what.split('.')
            now, own = values.get(enum, (None, ()))
            if now is None or name in now or (side, kind, what) in stock and name not in own:
                continue
        elif kind == 'misnamed method':  # the game's own scripts have such calls too, a mod is at fault for those in other files
            own = {route for route, _ in stock.get((side, kind, what), ())}
            rows = [row for row in rows if row[0] not in own]
            if not rows:
                continue
        elif (side, kind, what) in stock or kind == 'undefined' and ((side, what) in known or what.encode() in engine):
            continue
        out[side, kind, what] = rows
    return out


def compare(game, rules, mods, levels=(), report=None, values=None, constants=()):
    """The faults that a game has with these mod folders and lacks without them: [{side, kind, what, file, line, places}].
    values: {enum: (its names with the mods, without them)} of the enums that the engine makes from lists of names. constants: the files of names
    that it makes a constant of each."""
    later = faults_later(script_set(game, rules, mods), levels)
    stock = faults(script_set(game, rules), levels, report)
    return [{'side': side, 'kind': kind, 'what': what, 'file': rows[0][0], 'line': rows[0][1], 'places': len(rows)}
            for (side, kind, what), rows in sorted(beyond(later(report), stock, engine_names(game, constants), values or {}).items())]

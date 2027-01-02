"""What a script of the game defines at its top level, and which of that a mod needs (ReDeploy, universal_mod_rebase.py).

A merge by lines knows nothing of the script. After it, a function that the game moved can be there twice, and something that
only the other game has, a member of an enum or a function, can be gone although the mod uses it.
"""

import functools
import json
import re
from pathlib import Path

import universal_mod_merge as modmerge
from script_text import active_text, condition, globals_first, strip_comments
from universal_mod_files import CALLBACK_PREFIX, listed_scripts

HEAD = re.compile(r'^\s*(?P<shared>global\s+)?(?:(?P<kind>enum|struct)\s+(?P<name>\w+)|(?:[\w<>,.&\[\]]+\s+)*?function\s+(?P<function>\w+)\s*\()')
MEMBER = re.compile(r'\b(\w+)\.(\w+)\b')
CONST = re.compile(r'^\s*(?:global\s+)?const\s+(?:[\w<>,]+\s+)*?(\w+)\s*=')
VARIABLE = re.compile(r'(?m)^[ \t]*global[ \t]+(?!(?:function|struct|enum|const|typedef)\b)[\w.]+(?:[ \t]*<[^\n=]*>)?(?:[ \t]+functionref[^\n=]*\))?[ \t]+(\w+)[ \t]*(?==|$)')  # a variable for all scripts
THERE = re.compile(r'(?m)^[ \t]*(?:global[ \t]+)?(?:enum|struct)[ \t]+(\w+)|\bfunction[ \t]+(\w+)[ \t]*\(|^[ \t]*(?:global[ \t]+)?const\b[^=\n]*?(\w+)[ \t]*=|' + VARIABLE.pattern[4:])
WORD = re.compile(r'[A-Za-z_]\w*')


def scripts(root, rules):
    return [p for p in root.rglob('*') if p.suffix.casefold() in rules['merge']['scripts'] and p.is_file()]


@functools.lru_cache(64)
def _plain(text):
    """The lines without comments and quoted text."""
    return [re.sub(r'"(?:\\.|[^"\\])*"', '""', line) for line in strip_comments(text).split('\n')]


@functools.lru_cache(64)
def definitions(text):
    """[(kind, name, first line, last line)] of the enums, structs and functions at the top level."""
    lines, out, at = _plain(text), [], 0
    while at < len(lines):
        m, depth = HEAD.match(lines[at]), 0
        opened = False
        end = at
        while end < len(lines) and (m or '{' in lines[at]):
            depth += lines[end].count('{') - lines[end].count('}')
            opened = opened or '{' in lines[end]
            if opened and (depth <= 0 or lines[end].rstrip() == '}'):  # the 2 branches of an #if can each open a block
                break
            end += 1
        if m and opened and end < len(lines):
            out.append((m['kind'] or 'function', m['name'] or m['function'], at, end))
        elif not m and (m := CONST.match(lines[at])):
            out.append(('const', m[1], at, min(end, len(lines) - 1) if '{' in lines[at] else at))
        at = min(end, len(lines) - 1) + 1
    return out


@functools.lru_cache(64)
def members(text, first, last):
    """{member: line} of the enum on these lines."""
    out = {}
    lines = _plain(text)
    for at in range(first + 1, last):
        for part in lines[at].split(','):
            if m := re.match(r'\s*\{?\s*(\w+)\s*(?:=[^,]*)?$', part):
                out[m[1]] = at
    return out


REGISTERS = re.compile(r'\s*(\w*Register\w*)\s*\(\s*"(\w+)"')
QUOTED = re.compile(r'"(\w+)"')
MAKES = re.compile(r'(?m)^[ \t]*(?:[\w<>,\[\] ]+[ \t]+)?function[ \t]+(\w+)[ \t]*\(')


class Used:
    """The names that the mods use, and what the scripts of the game define."""

    def __init__(self, game, rules):
        self.game, self.rules = game, rules
        self._words, self._members, self._there, self._texts, self._quoted = set(), set(), None, None, set()
        self._made, self.loaded = set(), frozenset()  # loaded: the functions of the scripts the game loads, set by the plan

    def add(self, text, stock=''):
        """Count the names in the lines of a script that the file of the game lacks."""
        known = {line.strip() for line in _plain(stock)}
        text = '\n'.join(line for line in _plain(text) if line.strip() not in known)
        self._words.update(WORD.findall(text))
        self._members.update(MEMBER.findall(text))

    def quote(self, text):
        """Count the names that a script of a mod has in quotes, outside the lines that register them."""
        for line in strip_comments(text).split('\n'):
            if '"' in line and not REGISTERS.match(line):
                self._quoted.update(QUOTED.findall(line))

    def quoted(self, name):
        return name in self._quoted

    def makes(self, text):
        """Count the functions that a script of a mod makes."""
        self._made.update(MAKES.findall(strip_comments(text)))

    def brought(self, name):
        """Whether only the mods bring this function: the scripts that the game loads by itself do not make it."""
        return name in self._made and name not in self.loaded

    def member(self, enum, name):
        return (enum, name) in self._members

    def word(self, name):
        return name in self._words

    def field(self, name):
        """Whether a script of a mod reads a member of this name."""
        return any(member == name for _, member in self._members)

    def registers(self, call, name):
        """Whether a script of the game registers this name, with this function or one that is named after it."""
        self._read()
        return any(call in found or found in call for found in self._registered.get(name, ()))

    def registered(self, name):
        """Whether a script of the game registers this name with any function."""
        self._read()
        return name in self._registered

    def reads(self, enum, name):
        """Whether a script of the game reads this member of an enum."""
        self._read()
        return (enum, name) in self._read_members

    def _read(self):
        """Read the scripts of the game once: the names they register and the members they read."""
        if self._texts is None:
            self._texts = '\n'.join(plain_of(path) for base in self.rules['merge']['base_roots']
                                    for path in scripts(self.game / base / 'scripts', self.rules))
            self._registered = {}
            for call, name in re.findall(r'\b(\w*Register\w*)\s*\(\s*"(\w+)"', self._texts):
                self._registered.setdefault(name, set()).add(call)
            self._read_members = set(re.findall(r'\b(\w+)\s*\.\s*(\w+)\b', self._texts))

    def there(self, name):
        """Whether any script of the game defines this name."""
        if self._there is None:
            self._there = set()
            for base in self.rules['merge']['base_roots']:
                for path in scripts(self.game / base / 'scripts', self.rules):
                    self._there.update(m[m.lastindex] for m in THERE.finditer(plain_of(path)))
        return name in self._there


CALL = re.compile(r'(?<![\w.$])([A-Za-z_]\w*)[ \t]*\(')
SHARED = re.compile(r'(?m)^[ \t]*global[ \t]+function[ \t]+(\w+)')
OPEN_FILE = re.compile(r'(?m)^[ \t]*globalize_all_functions\b')
MAKES = re.compile(r'(?m)^(?:global[ \t]+)?[\w<>,.&\[\] \t]*\bfunction[ \t]+(\w+)[ \t]*\(')
# what a script declares beside its functions: for all scripts with "global" in front, else for itself alone
DECLARES = re.compile(r'(?m)^(?P<shared>global[ \t]+)?(?:(?:enum|struct|typedef)[ \t]+(?P<type>\w+)|const\b[^=\n]*?(?P<const>\w+)[ \t]*=)')


METHOD = re.compile(r'(\.[ \t]*)(\w+)(?=[ \t]*\()')


STANDING = re.compile(r'(?<![\w.])[A-Za-z_]\w*')


def standing(text):
    """The names in a text that do not come after a dot."""
    return set(STANDING.findall(text))


@functools.cache
def engine_names():
    """(the names the engine gives to scripts, {lower case: the one name that is spelled so}, {name of another engine version: name here})."""
    path = Path(__file__).resolve().parents[2] / 'ReWire' / 'profiles' / 'script_api' / 'engine-names.json'
    data = json.loads(path.read_text(encoding='utf-8'))
    known = set(data['names'])
    fold = {}
    for name in known:
        fold.setdefault(name.casefold(), []).append(name)
    return known, {low: found[0] for low, found in fold.items() if len(found) == 1}, data.get('renamed', {})


def engine_name(name):
    """The name that the engine has for a method that it does not know as it is written, or None."""
    known, fold, renamed = engine_names()
    return None if name in known else renamed.get(name) or fold.get(name.casefold())


def engine_spelled(text, made=()):
    """(text, [(was, name, calls)]): a method call under another spelling of exactly 1 name of the engine, or under the name that
    another version of the engine has for it, gets the name of this engine, unless the name as it is written stands by itself in a script (made): then it is a name of the scripts. The engine knows a method only by its own spelling."""
    counts = {}

    def put(m):
        name = m[2]
        right = engine_name(name)
        if right is None or name in made:
            return m[0]
        counts[name, right] = counts.get((name, right), 0) + 1
        return m[1] + right
    text = METHOD.sub(put, text)
    return text, [(was, name, count) for (was, name), count in sorted(counts.items())]


@functools.lru_cache(None)
def _plain_of(path, stamp):
    return strip_comments(modmerge.decode(path.read_bytes())[0])


def plain_of(path):
    """A script without its comments. A file is read once in a job, however many steps ask for it."""
    state = path.stat()
    return _plain_of(path, (state.st_mtime_ns, state.st_size))


def shared_makers(game, rules):
    """{function: {route}} of the functions that scripts of the game make for all scripts."""
    out = {}
    for base in rules['merge']['base_roots']:
        for path in scripts(game / base / 'scripts', rules):
            text = plain_of(path)
            shared = set(SHARED.findall(text))
            for name in MAKES.findall(text):
                if name in shared or OPEN_FILE.search(text):
                    out.setdefault(name, set()).add(path.relative_to(game / base).as_posix())
    return out


def not_shared(game, roots, rules, now):
    """{mod folder: {route: [function]}}: functions of the game that scripts of these mods name and that only their own file can call.
    now(root, route, path): the text that an override of a mod gets."""
    shared, makers, own, calls = set(), {}, set(), {}
    for base in rules['merge']['base_roots']:
        for path in scripts(game / base / 'scripts', rules):
            text = plain_of(path)
            shared.update(SHARED.findall(text))
            opened = OPEN_FILE.search(text)
            for name in MAKES.findall(text):
                if opened:
                    shared.add(name)
                makers.setdefault(name, set()).add(path.relative_to(game / base).as_posix())
    for root in roots:
        for path in scripts(root, rules):
            if path.is_relative_to(root / rules['dir']):
                route = path.relative_to(root / rules['dir']).as_posix()
                stock = next((p for p in (game / base / route for base in rules['merge']['base_roots']) if p.is_file()), None)
                known = {line.strip() for line in _plain(modmerge.decode(stock.read_bytes())[0])} if stock else set()
                lines = _plain(now(root, route, path))
                text, made = '\n'.join(lines), set(MAKES.findall('\n'.join(lines)))
                shared.update(SHARED.findall(text))
                more = set(CALL.findall('\n'.join(line for line in lines if line.strip() not in known))) - made
                calls.setdefault(root, set()).update(more)
            else:
                text = '\n'.join(_plain(modmerge.decode(path.read_bytes())[0]))
                shared.update(SHARED.findall(text))
                own.update(MAKES.findall(text))
                calls.setdefault(root, set()).update(CALL.findall(text))
    out = {}
    for root, names in calls.items():
        for name in sorted(names & makers.keys() - shared - own):
            if len(makers[name]) == 1:
                out.setdefault(root, {}).setdefault(next(iter(makers[name])), []).append(name)
    return out


def _sides(rson, prefix):
    """{script: sides} that a scripts.rson text loads."""
    out = {}
    for side in CALLBACK_PREFIX:
        for name in listed_scripts(rson, side):
            out.setdefault(prefix + name.casefold(), set()).add(side)
    return out


def _names_on(text, side, which):
    return {name for dev in (False, True) for name in which.findall(active_text(text, {side: True, 'DEV': dev}))}


def clashes(game, mods, rules):
    """{(mod folder, script): [function]}: functions that a script of a mod keeps to itself and that the game opens to every
    script on the same side. mods: {mod folder: {path in it: text}}."""
    prefix, listed = 'scripts/vscripts/', 'scripts/vscripts/scripts.rson'
    bases = [game / base for base in rules['merge']['base_roots']]
    source = next((base / listed for base in bases if (base / listed).is_file()), None)
    if source is None:
        return {}
    stock, opened = _sides(modmerge.decode(source.read_bytes())[0], prefix), {}
    for base in bases:
        for path in scripts(base / 'scripts', rules):
            route = path.relative_to(base).as_posix().casefold()
            if route not in stock:
                continue
            text = plain_of(path)
            for name in {*SHARED.findall(text), *(MAKES.findall(text) if OPEN_FILE.search(text) else ())}:
                opened.setdefault(name, []).append((route, text))
    out = {}
    for root, files in mods.items():
        own = _sides(modmerge.decode((root / listed).read_bytes())[0], prefix) if (root / listed).is_file() else {}
        for path, text in files.items():
            over = path.startswith(rules['dir'] + '/')
            route = (path[len(rules['dir']) + 1:] if over else path).casefold()
            text = strip_comments(text)
            if OPEN_FILE.search(text):
                continue
            for name in sorted(set(MAKES.findall(text)) & opened.keys() - set(SHARED.findall(text))):
                for side in (stock if over else own).get(route, ()):
                    if name in _names_on(text, side, MAKES) and any(
                            other != route and side in stock[other] and name in _names_on(theirs, side, MAKES) for other, theirs in opened[name]):
                        out.setdefault((root, path), []).append(name)
                        break
    return out


def renamed(text, names, ending):
    """The script with these functions of its own under a name that nobody else has."""
    word = re.compile(r'"(?:\\.|[^"\\\n])*"|(?<![\w.$])(?:' + '|'.join(map(re.escape, names)) + r')\b')
    return word.sub(lambda m: m[0] if m[0].startswith('"') else f'{m[0]}_{ending}', text)


def with_member(text, struct, line):
    """The script with 1 more member in this struct, or None without the struct."""
    newline = '\r\n' if '\r\n' in text else '\n'
    text = text.replace('\r\n', '\n')
    row = next((row for row in definitions(text) if row[:2] == ('struct', struct)), None)
    if row is None:
        return None
    lines = text.split('\n')
    lines.insert(row[3], '\t' + line)
    return newline.join(lines)


DIRECTIVE = re.compile(r'\s*#\s*(if|elseif|else|endif)\b(.*)')


def contexts(text):
    """Per line of a script the #if branches it stands in: ((conditions of the branches before it, its own or None for #else), ...)."""
    stack, out = [], []
    for line in _plain(text):
        if m := DIRECTIVE.match(line):
            kind, rest = m[1], re.sub(r'\s+', ' ', m[2].strip())
            if kind == 'if':
                stack.append(((), rest))
            elif kind == 'endif':
                stack and stack.pop()
            elif stack:
                stack[-1] = ((*stack[-1][0], stack[-1][1]), rest if kind == 'elseif' else None)
        out.append(tuple(stack))
    return out


def wrapped(lines, context):
    """These lines inside the #if branches of a context."""
    for before, own in reversed(context):
        if all(re.fullmatch(r'\w+', c) for c in before):  # 1 line, which a declaration can be moved with
            parts = [f'!{c}' for c in before] + ([own if re.fullmatch(r'\w+', own) or not before else f'( {own} )'] if own else [])
            head = ['#if ' + ' && '.join(parts)]
        else:
            head = [f'#if {before[0]}', *(f'#elseif {c}' for c in before[1:]), f'#elseif {own}' if own else '#else']
        lines = [*head, *lines, '#endif']
    return lines


def share(text, names):
    """The script with these functions, types and constants of it open to every script, each on the sides that make it."""
    newline = '\r\n' if '\r\n' in text else '\n'
    there = set(SHARED.findall(strip_comments(text)))
    plain, around, more = text.replace('\r\n', '\n'), None, []
    bare = strip_comments(plain)
    closed = {at for at, line in enumerate(bare.split('\n')) if (m := DECLARES.match(line)) and not m['shared'] and (m['type'] or m['const']) in names}
    if closed and len(bare.split('\n')) == len(plain.split('\n')):
        text = globals_first('\n'.join('global ' + line if at in closed else line for at, line in enumerate(plain.split('\n'))), plain)
        plain, text = text, text.replace('\n', newline)
    made = set(MAKES.findall(bare))
    for name in names:
        if name not in made:
            continue
        if name in there:
            continue
        around = around or contexts(plain)
        places = {around[row[2]] for row in definitions(plain) if row[:2] == ('function', name)}
        for context in [()] if () in places or not places else sorted(places, key=str):
            more += wrapped([f'global function {name}'], context)
    return globals_first(text.rstrip() + newline + newline.join(more) + newline, text) if more else text


def in_its_condition(text, theirs, mine):
    """Text with every function inside the #if it has in the script it came from: the game's, else the mod's. A merge by lines
    can leave a function of the mod where the game ends an #if earlier."""
    newline = '\r\n' if '\r\n' in text else '\n'
    text, theirs, mine = (t.replace('\r\n', '\n') for t in (text, theirs, mine))
    where = []
    for source in (text, theirs, mine):
        around, rows = contexts(source), {}
        for kind, name, first, last in definitions(source):
            if kind == 'function':
                rows.setdefault(name, []).append((first, last, around[first]))
        where.append({name: found[0] for name, found in rows.items() if len(found) == 1})
    lines, moved = text.split('\n'), []
    for name, (first, last, context) in where[0].items():
        wanted = (where[1].get(name) or where[2].get(name) or (0, 0, context))[2]
        if wanted != context:
            moved.append((first, last, wanted))
    if not moved:
        return text.replace('\n', newline)
    tail = []
    for first, last, wanted in sorted(moved, reverse=True):
        tail = ['', *wrapped(lines[first:last + 1], wanted)] + tail
        del lines[first:last + 1]
    return newline.join(lines + tail + [''])


TOKEN = re.compile(r'"(?:\\.|[^"\\\n])*"|//[^\n]*|/\*.*?\*/|/\*|\*/', re.S)


def sound(text):
    """Whether every comment, block and #if of the script ends."""
    if any(m[0] in ('/*', '*/') for m in TOKEN.finditer(text)):
        return False
    plain = '\n'.join(_plain(text))
    opened, closed = (len(re.findall(rf'(?m)^[ \t]*#{word}', plain)) for word in ('if', 'endif'))
    return opened == closed and plain.count('{') - plain.count('}') == 0


COMMENTED = re.compile(r'^[ \t]*//+ ?')


def switched_off(text):
    """{function: (first line, last line)} of the functions that a script holds only as // comments."""
    lines, out, at = text.split('\n'), {}, 0
    while at < len(lines):
        plain = COMMENTED.sub('', lines[at], count=1)
        m = HEAD.match(plain) if plain != lines[at] else None
        if m is None or m['function'] is None:
            at += 1
            continue
        end = at
        while end < len(lines) and (not lines[end].strip() or COMMENTED.match(lines[end])):
            end += 1
        row = next((r for r in definitions('\n'.join(COMMENTED.sub('', line, count=1) for line in lines[at:end])) if r[1] == m['function']), None)
        if row is None or row[2]:
            at += 1
            continue
        out[m['function']] = at, at + row[3]
        at += row[3] + 1
    return out


def settled(base, theirs, mine):
    """(base, theirs, mine) with the mod's version of each function that the game and the mod both changed in the same lines,
    and without the functions that the game took out of the file and the mod never changed.

    2 versions of 1 function, mixed by lines, are code that nobody wrote. So such a function is the mod's as a whole."""
    texts = [text.replace('\r\n', '\n') for text in (base, theirs, mine)]
    rows = []
    for text in texts:
        found = {}
        for kind, name, first, last in definitions(text):
            if kind == 'function':
                found.setdefault(name, []).append((first, last))
        rows.append({name: at[0] for name, at in found.items() if len(at) == 1})
    off = switched_off(texts[1])
    rows[1] = {**off, **rows[1]}  # the mod changed a function that the game took out of use: it needs its own, whole
    lines = [text.split('\n') for text in texts]
    swaps = [], [], []
    body = lambda which, name: lines[which][rows[which][name][0]:rows[which][name][1] + 1]  # noqa: E731
    for name in rows[0].keys() & rows[2].keys() - (rows[1].keys() - off.keys()):
        if body(0, name) == body(2, name) and not re.search(rf'(?m)^(?!\s*//).*\bfunction\s+{name}\s*\(', texts[1]):
            for which in (0, 2):
                swaps[which].append((*rows[which].pop(name), []))
    for name in rows[0].keys() & rows[1].keys() & rows[2].keys():
        bodies = ['\n'.join(part[at[name][0]:at[name][1] + 1]) for part, at in zip(lines, rows)]
        if bodies[2] in bodies[:2] or bodies[0] == bodies[1]:
            continue
        merged, clashes = modmerge.merge_lines(*bodies)
        if name in off and rows[1][name] == off[name] or clashes or sound(bodies[2]) and not sound(merged):
            for which, swap in enumerate(swaps[:2]):
                swap.append((*rows[which][name], bodies[2].split('\n')))
    for which, swap in enumerate(swaps):
        for first, last, new in sorted(swap, reverse=True):
            lines[which][first:last + 1] = new
    return tuple('\n'.join(part) for part in lines)


def _shared_once(text):
    """Text without a second line that opens the same function to all scripts under the same condition: the game and a mod can
    each have put the line in, and the compiler takes it only once."""
    seen, stack, out = set(), [], []
    for line, plain in zip(text.split('\n'), strip_comments(text).split('\n')):
        word = plain.strip()
        if word.startswith('#if'):
            stack.append(word)
        elif word.startswith(('#else', '#elseif')) and stack:
            stack[-1] += '\n' + word
        elif word.startswith('#endif') and stack:
            stack.pop()
        elif (found := SHARED.match(plain)) and re.fullmatch(r'\s*global\s+function\s+\w+\s*', plain):
            key = (found[1], tuple(stack))
            if key in seen:
                continue
            seen.add(key)
        out.append(line)
    return '\n'.join(out)


def _once(text, theirs, mine):
    """Text with every definition as often as 1 of its 2 sources has it. The mod's version stays, where the game has it now."""
    while True:
        found, counts = {}, [{}, {}]
        for count, source in zip(counts, (theirs, mine)):
            for kind, name, *_ in definitions(source):
                count[kind, name] = count.get((kind, name), 0) + 1
        for kind, name, first, last in definitions(text):
            found.setdefault((kind, name), []).append((first, last))
        twice = next((key for key, rows in found.items() if len(rows) == 2 and max(c.get(key, 0) for c in counts) == 1), None)
        if twice is None:
            return text
        lines = text.split('\n')
        body = lambda source, row: [line.strip() for line in source.split('\n')[row[0] + 1:row[1] + 1]]  # noqa: E731
        stock = next(body(theirs, row[2:]) for row in definitions(theirs) if row[:2] == twice)
        rows = found[twice]
        game = next((i for i, row in enumerate(rows) if body(text, row) == stock), 1)
        (a, b), (x, y) = rows[1 - game], rows[game]
        ours = lines[a + 1:b + 1]
        for first, last, new in sorted(((a, b, []), (x, y, [lines[x], *ours])), reverse=True):
            lines[first:last + 1] = new
        text = '\n'.join(lines)


def joined(text, ours, theirs):
    """Text, merged from the scripts of 2 mods, without the 2nd copy of what both brought. The later mod's version stays."""
    newline = '\r\n' if '\r\n' in text else '\n'
    text, ours, theirs = (t.replace('\r\n', '\n') for t in (text, ours, theirs))
    lines, found, counts, bodies = text.split('\n'), {}, {}, {}
    for source in (ours, theirs):
        rows, count, own = definitions(source), {}, source.split('\n')
        for kind, name, first, last in rows:
            count[kind, name] = count.get((kind, name), 0) + 1
            bodies[kind, name] = own[first:last + 1]  # of the later one at the end
        for key, number in count.items():
            counts[key] = max(counts.get(key, 0), number)
    for kind, name, first, last in definitions(text):
        found.setdefault((kind, name), []).append((first, last))
    gone = []
    for key, rows in found.items():
        if len(rows) > 1 == counts.get(key):
            keep = next((row for row in rows if lines[row[0]:row[1] + 1] == bodies[key]), rows[-1])
            gone += [row for row in rows if row != keep]
    for first, last in sorted(gone, reverse=True):
        del lines[first:last + 1]
    once, out = set(), []
    for line in lines:
        m = re.match(r'global\s+function\s+(\w+)\s*$', line)
        if gone and m and m[1] in once:
            continue
        once.add(m[1]) if m else None
        out.append(line)
    return newline.join(out)


def _with_members(text, base, used):
    """Text with the enum members of base that a mod uses, each behind the member it follows there."""
    for kind, name, first, last in definitions(base):
        if kind != 'enum':
            continue
        before = None
        for member in members(base, first, last):
            row = next((r[2:] for r in definitions(text) if r[:2] == (kind, name)), None)
            if row is None:
                break
            have = members(text, *row)
            if member in have:
                before = member
            elif used.member(name, member):
                lines = text.split('\n')
                at = have.get(before, row[0] + 1)
                end = '\r' if lines[at].endswith('\r') else ''
                code, mark, note = lines[at].rstrip('\r').partition('//')
                commas = ',' in '\n'.join(_plain(text)[row[0]:row[1]])
                if commas and before in have and not code.rstrip().endswith(','):
                    lines[at] = code.rstrip() + ',' + (' ' + mark + note if mark else '') + end
                lines.insert(at + 1, f'\t{member}' + (',' if commas else '') + end)
                text, before = '\n'.join(lines), member
    return text


def with_names(text, enum, wanted):
    """The script with these names at the end of an enum, those it lacks. The values of the others stay."""
    row = next((r[2:] for r in definitions(text) if r[:2] == ('enum', enum)), None)
    if row is None or not (have := members(text, *row)):
        return text
    last = max(have, key=have.get)
    return _with_members(text, '\n'.join([f'global enum {enum}', '{', *(f'\t{name}' for name in [last, *(n for n in wanted if n not in have)]), '}']), _Every())


class _Every:
    """In the place of Used: every name is used."""

    def member(self, name, member):
        return True


@functools.lru_cache(256)
def structs(text):
    """{name: (first line, last line, {member: line})} of the structs of a script. One without a name goes by {its variable}."""
    lines, out, at = _plain(text), {}, 0
    while at < len(lines):
        m = re.match(r'\s*(?:global\s+)?struct\b\s*(\w*)\s*(\{?)\s*$', lines[at])
        if not m:
            at += 1
            continue
        end, depth, found = at, 0, {}
        while end < len(lines):
            before = depth
            depth += lines[end].count('{') - lines[end].count('}')
            if before == 1 and depth == 1 and (row := re.match(r'\s*[\w<>,.&\[\] \t()]*?[\w>\])][ \t]+(\w+)\s*(?:=.*)?$', lines[end])):
                found[row[1]] = end
            if depth <= 0 and '}' in lines[end]:
                break
            end += 1
        if end < len(lines):
            name = m[1] or '{' + (re.search(r'\}\s*(\w*)', lines[end])[1]) + '}'
            out[name] = at, end, found
        at = end + 1
    return out


def _with_fields(text, base, used):
    """Text with the struct members of base that the text or a mod reads and that the struct lacks now. The game took them out,
    mostly with the functions that used them; what a mod still does with them needs them."""
    source, old = base.split('\n'), structs(base)
    for name, (_, _, fields) in old.items():
        for member, line in fields.items():
            row = structs(text).get(name)
            if row is None:
                break
            if member in row[2]:
                continue
            owner = rf'\b{re.escape(name[1:-1])}' if name.startswith('{') else ''
            if re.search(owner + rf'\.{re.escape(member)}\b', '\n'.join(_plain(text))) or not owner and used.field(member):
                lines = text.split('\n')
                lines.insert(row[1], source[line])
                text = '\n'.join(lines)
    return text


def moved_out(text, base, theirs, mine, elsewhere):
    """(text, {function: (base body, mod's body)}): the functions that the mod changed and that the game now makes in another
    script, taken out of this one. elsewhere(name): whether exactly 1 other script of the game makes it for all scripts."""
    found = []
    for source in (text, base, theirs, mine):
        rows = {}
        for kind, name, first, last in definitions(source):
            if kind == 'function':
                rows.setdefault(name, []).append((first, last))
        found.append({name: at[0] for name, at in rows.items() if len(at) == 1})
    out, lines = {}, text.split('\n')
    body = lambda which, source, name: source.split('\n')[found[which][name][0]:found[which][name][1] + 1]  # noqa: E731
    for name in sorted(found[0].keys() & found[1].keys() & found[3].keys() - found[2].keys(), key=lambda n: -found[0][n][0]):
        if body(1, base, name) == body(3, mine, name) or not elsewhere(name):
            continue
        out[name] = body(1, base, name), body(3, mine, name)
        first, last = found[0][name]
        del lines[first:last + 1]
    if out:
        lines = [line for line in lines if not ((m := re.match(r'\s*global\s+function\s+(\w+)\s*$', line)) and m[1] in out)]
    return '\n'.join(lines), out


def moved_in(text, name, old, new):
    """The script of the game that makes this function now, with what the mod changed in it. old, new: the lines of the function
    in the game the mod was made for, and in the mod."""
    newline = '\r\n' if '\r\n' in text else '\n'
    lines = text.replace('\r\n', '\n').split('\n')
    rows = [row for row in definitions('\n'.join(lines)) if row[:2] == ('function', name)]
    if len(rows) != 1:
        return text
    first, last = rows[0][2:]
    merged, clashes = modmerge.merge_lines('\n'.join(old), '\n'.join(lines[first:last + 1]), '\n'.join(new))
    lines[first:last + 1] = new if clashes or not sound(merged) else merged.split('\n')
    return newline.join(lines)


def _with_definitions(text, base, mine, used):
    """Text with what base defines, the mod kept and uses, and no script of the game has any more. What that needs comes with it."""
    kept, source = {row[:2] for row in definitions(mine)}, base.split('\n')
    shared = set(re.findall(r'(?m)^\s*global\s+function\s+(\w+)\s*$', strip_comments(base)))
    rows, more, have = definitions(base), True, {name for _, name, *_ in definitions(text)}
    while more:
        more = False
        for kind, name, first, last in rows:
            if (kind, name) not in kept or name in have or used.there(name) or not used.word(name):
                continue
            lines, body = text.split('\n'), source[first:last + 1]
            if kind == 'function':
                lines += ['', *([f'global function {name}'] if name in shared else []), *body]
            else:
                at = next((row[2] for row in definitions(text) if row[0] == 'function'), len(lines))
                lines[at:at] = [*body, '']
            used.add('\n'.join(body))
            have.add(name)
            text, more = '\n'.join(lines), True
    return text


def _moved_variables(text, theirs, used):
    """Text without the variables for all scripts that this game no longer declares here, but in another script."""
    here = {m[1] for m in VARIABLE.finditer(strip_comments(theirs))}
    plain, lines = strip_comments(text).split('\n'), text.split('\n')
    return '\n'.join(line for line, bare in zip(lines, plain, strict=True)
                     if not ((m := VARIABLE.match(bare)) and m[1] not in here and '{' not in bare and used.there(m[1])))


def _shared_again(text, mine):
    """Text with every function open to all scripts that the mod's own version opens, also where the game closed it."""
    if OPEN_FILE.search(strip_comments(text)):
        return text
    for name in SHARED.findall(strip_comments(mine)):
        plain = strip_comments(text)
        if name in SHARED.findall(plain) or name not in MAKES.findall(plain):
            continue
        off = re.compile(rf'(?m)^([ \t]*)//+[ \t]*(global[ \t]+function[ \t]+{name}\b)')
        if off.search(text):
            text = off.sub(r'\1\2', text, count=1)
        else:
            row = next((r for r in definitions(text) if r[:2] == ('function', name)), None)
            if row:
                lines = text.split('\n')
                lines.insert(row[2], f'global function {name}')
                text = '\n'.join(lines)
    return text


def _with_lines(text, base, wanted):
    """(text with the lines of base that it lacks and that wanted(line without comment) names, [such lines with no place]).
    A line goes behind the line it followed in base, or before the one that followed it: only lines that the text lacks
    too may lie between them, so that it stays in its block."""
    lines = text.split('\n')
    plain = [line.strip() for line in strip_comments(text).split('\n')]
    old = base.split('\n')
    old_plain = [line.strip() for line in strip_comments(base).split('\n')]
    have, lost = set(plain), []
    for at, line in enumerate(old_plain):
        if not line or line in have or not wanted(line):
            continue
        where = None
        for step, stop in ((-1, -1), (1, len(old_plain))):
            for other in range(at + step, stop, step):
                if not old_plain[other]:
                    continue
                if plain.count(old_plain[other]) == 1 and len(old_plain[other]) > 1:
                    where = plain.index(old_plain[other]) + (1 if step < 0 else 0)
                if old_plain[other] in have:
                    break
            if where is not None:
                break
        if where is None:
            lost.append(line)
            continue
        lines.insert(where, old[at])
        plain.insert(where, line)
        have.add(line)
    return '\n'.join(lines), lost


def _with_registrations(text, base, used, rules):
    """Text with the lines of base that register a name which this game took out and that is still used: a script of a mod has
    the name in quotes, or a script of this game reads it. The mod's copy of the file holds the line, and what it brings needs
    it. rules: [{call, read}], a function that registers and what a read of its names starts with."""
    reads = {rule['call']: rule['read'] for rule in rules if rule.get('read')}
    have = {found.groups() for line in strip_comments(text).split('\n') if (found := REGISTERS.match(line))}

    def wanted(line):
        found = REGISTERS.match(line)
        if not found or not (used.quoted(found[2]) or found[1] in reads and used.reads(reads[found[1]], found[2])):
            return False
        related = lambda call: call in found[1] or found[1] in call  # noqa: E731  the game can register it in another place now
        return not used.registers(found[1], found[2]) and not any(name == found[2] and related(call) for call, name in have)

    return _with_lines(text, base, wanted)[0]


STARTS = re.compile(r'(?:thread\s+)?(\w+)\s*\(\s*\)')


def with_calls(text, base, brought):
    """(text, [lines with no place]): the calls without arguments that base makes and this game took out, to a function that
    only the mods bring: brought(name). The game of the mod starts its parts with them; this game took the parts out and
    the mods bring them back, so they have to be started again."""
    plain = strip_comments(text)
    wanted = lambda line: (found := STARTS.fullmatch(line)) is not None and brought(found[1]) and not re.search(rf'\b{found[1]}\s*\(', plain)  # noqa: E731
    return _with_lines(text, base, wanted)


def with_function_of(text, base, name):
    """Text with this function as base has it, or the text itself when one of them does not have it once."""
    rows = [[row[2:] for row in definitions(t) if row[:2] == ('function', name)] for t in (text, base)]
    if len(rows[0]) != 1 or len(rows[1]) != 1:
        return text
    (first, last), (start, end) = rows[0][0], rows[1][0]
    lines = text.split('\n')
    lines[first:last + 1] = base.split('\n')[start:end + 1]
    return '\n'.join(lines)


def whole(text, base, theirs, mine, used, registers=(), functions=()):
    """A merged script with each definition once and with what the mods need from base, the game they were made from."""
    newline = '\r\n' if '\r\n' in text else '\n'
    text, base, theirs, mine = (t.replace('\r\n', '\n') for t in (text, base, theirs, mine))
    text = _moved_variables(text, theirs, used)
    text = _with_definitions(_with_fields(_with_members(_once(_shared_once(text), theirs, mine), base, used), base, used), base, mine, used)
    text = _with_registrations(text, base, used, registers)
    text = with_calls(text, base, used.brought)[0]
    for name in functions:  # this game's version is known to fail for what mods bring
        text = with_function_of(text, mine, name)
    return _shared_once(globals_first(_shared_again(in_its_condition(text, theirs, mine), mine), theirs)).replace('\n', newline)


# ---------------------------------------------------------------- the script lists


def _list_blocks(text):
    """[(condition, [(script, line)], line of the closing bracket)] of a script list (scripts.rson)."""
    out, when, rows, inside = [], None, [], False
    for at, line in enumerate(strip_comments(text).split('\n')):
        if m := re.match(r'\s*When\s*:\s*"([^"]*)"', line, re.I):
            when = re.sub(r'\s+', '', m[1])
        if not inside and '[' in line and when is not None:
            inside, rows, line = True, [], line.split('[', 1)[1]
        if inside:
            body, closed, _ = line.partition(']')
            rows += [(name, at) for name in body.split()]
            if closed:
                out.append((when, rows, at))
                inside, when = False, None
    return out


def listed_again(text, base, wanted, sides):
    """The script list of the game with the scripts of wanted that the list of the other game loads and this one does not load
    on the same sides. Each stands behind the script it follows there, else in a block of its own at the end.
    wanted: script names as the lists write them. sides: the names a condition can ask for, each true alone."""
    newline = '\r\n' if '\r\n' in text else '\n'
    key = lambda name: name.replace('\\', '/').casefold()  # noqa: E731
    wanted = {key(name) for name in wanted}
    loads = lambda blocks: {(key(name), side) for when, rows, _ in blocks for side in sides if condition(when, {side: True}) for name, _ in rows}  # noqa: E731
    mine, theirs = _list_blocks(text), _list_blocks(base)
    have, lines, puts, ends = loads(mine), text.replace('\r\n', '\n').split('\n'), {}, {}
    where = {(when, key(name)): at for when, rows, _ in mine for name, at in rows}
    for when, rows, _ in theirs:
        on = [side for side in sides if condition(when, {side: True})]
        for number, (name, _) in enumerate(rows):
            lacking = [side for side in on if (key(name), side) not in have]
            if key(name) not in wanted or not lacking:
                continue
            have.update((key(name), side) for side in lacking)
            before = next((where[when, key(n)] for n, _ in reversed(rows[:number]) if (when, key(n)) in where), None)
            if lacking == on and before is not None:
                indent = re.match(r'\s*', lines[before])[0]
                puts.setdefault(before, []).append(indent + name)
                continue
            ends.setdefault(when if lacking == on else '||'.join(lacking), []).append(name)
    if not puts and not ends:
        return text
    out = []
    for at, line in enumerate(lines):
        out += [line, *puts.get(at, ())]
    while out and not out[-1].strip():
        out.pop()
    for when, names in ends.items():
        out += ['', f'When: "{when}"', 'Scripts:', '[', *(f'\t{name}' for name in names), ']']
    return newline.join(out) + newline


def listed_once(text, stock, sides):
    """A script list in which no side loads a script twice, which the engine refuses with an error that ends the level: several
    mods can each add the same script, in different places. The first place stays. A place that also serves a side without the
    script goes to a block of its own for that side. What the list of the game itself (stock) has twice is left alone."""
    newline = '\r\n' if '\r\n' in text else '\n'
    on = lambda when: [side for side in sides if condition(when, {side: True})]  # noqa: E731
    key = lambda name: name.replace('\\', '/').casefold()  # noqa: E731

    def twice(blocks):
        seen, out = set(), set()
        for when, rows, _ in blocks:
            for name, _ in rows:
                for side in on(when):
                    (out if (key(name), side) in seen else seen).add((key(name), side))
        return out

    blocks, lines, ends = _list_blocks(text), text.replace('\r\n', '\n').split('\n'), {}
    wrong, seen, gone = twice(blocks) - twice(_list_blocks(stock)), set(), set()
    for when, rows, _ in blocks:
        for name, at in rows:
            mine = [(key(name), side) for side in on(when)]
            if any(row in wrong and row in seen for row in mine) and lines[at].split('//')[0].split() == [name]:
                gone.add(at)
                if lacking := [row for row in mine if row not in seen]:
                    ends.setdefault('||'.join(side for _, side in lacking), []).append(name)
            seen.update(mine)
    if not gone:
        return text
    out = [line for at, line in enumerate(lines) if at not in gone]
    if ends:
        while out and not out[-1].strip():
            out.pop()
        for when, names in ends.items():
            out += ['', f'When: "{when}"', 'Scripts:', '[', *(f'\t{name}' for name in names), ']']
        out.append('')
    return newline.join(out)


def list_names(text, form='{name}'):
    """[(line number, name)] of a list of names; form is what a line with a name looks like."""
    shape = re.compile(r'\s*' + r'\s+'.join('"?' + re.escape(word).replace(re.escape('{name}'), r'([^\s"]+?)') + '"?' for word in form.split()) + r'\s*')  # a word can be in quotes
    return [(at, found[1]) for at, line in enumerate(strip_comments(text).replace('\r\n', '\n').split('\n')) if (found := shape.fullmatch(line))]


def list_merged(base, theirs, mine, needed, wanted, form='{name}'):
    """A list of names that the engine reads: the list of this game with the names the mod put in, and without the ones it took
    out unless needed(name) says that a script of this game reads them. A mod made for another game takes the place of names
    that nothing read there; here something can. A name that only the game of the mod has comes in too when wanted(name) says
    that a mod reads it."""
    newline = '\r\n' if '\r\n' in theirs else '\n'
    old, new = ([name for _, name in list_names(text, form)] for text in (base, mine))
    gone = {name for name in old if name not in new and not needed(name) and not wanted(name)}
    lines, rows = theirs.replace('\r\n', '\n').split('\n'), list_names(theirs, form)
    for at, name in reversed(rows):
        if name in gone:
            del lines[at]
    rows = list_names('\n'.join(lines), form)
    have = {name for _, name in rows}
    more = list(dict.fromkeys(name for name in new + old if name not in have and (name not in old or wanted(name))))
    last = rows[-1][0] if rows else len(lines) - 1
    indent = re.match(r'\s*', lines[last])[0] if rows else ''
    lines[last + 1:last + 1] = [indent + form.replace('{name}', name) for name in more]
    return newline.join(lines)


def called_after(text, call, after):
    """The script with the line that calls a function moved to directly behind the line that calls another one, in every
    function that makes both calls in this order with something between them."""
    lines, plain = text.replace('\r\n', '\n').split('\n'), strip_comments(text).replace('\r\n', '\n').split('\n')
    calls = lambda name, line: re.fullmatch(rf'\s*{re.escape(name)}\s*\(\s*\)\s*', line) is not None  # noqa: E731
    moves = []
    for kind, _, first, last in definitions(text):
        if kind != 'function':
            continue
        here = [at for at in range(first, last + 1) if calls(after, plain[at])]
        there = [at for at in range(first, last + 1) if calls(call, plain[at])]
        if len(here) == 1 and len(there) == 1 and there[0] > here[0] + 1:
            moves.append((here[0], there[0]))
    for here, there in sorted(moves, reverse=True):
        lines.insert(here + 1, lines.pop(there))
    return ('\r\n' if '\r\n' in text else '\n').join(lines)

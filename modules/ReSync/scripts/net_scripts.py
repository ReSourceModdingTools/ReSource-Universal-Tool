"""What the game scripts register for networking, read by following the calls inside the registration window.

The walk starts at every function that opens and closes the window, enters the functions it calls, and gives each slot
pool 2 counts: what every session registers, and the most any combination of modes, maps and playlists can.
"""

from collections import Counter
import json
from pathlib import Path
import re

PROFILE = json.loads((Path(__file__).resolve().parents[1] / 'profiles/networking.json').read_text(encoding='utf-8'))
NATIVES = PROFILE['natives']
OPEN, CLOSE = {'(': ')', '[': ']', '{': '}'}, set(')]}')
_TOKEN = re.compile(
    r'(?P<skip>[ \t\r\f\v]+|//[^\n]*|/\*.*?\*/)|(?P<line>\n)|(?P<directive>\#[^\n]*)'
    r'|(?P<string>\$?@?"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\')|(?P<name>[A-Za-z_]\w*)'
    r'|(?P<number>0[xX][0-9a-fA-F]+|\d+(?:\.\d*)?(?:[eE][-+]?\d+)?|\.\d+)|(?P<other>.)',
    re.S,
)
_CONDITION = re.compile(r'\s*(\|\||&&|!|\(|\)|[A-Za-z_]\w*|\d+)')


# ---------------------------------------------------------------- conditions


def condition(text, known):
    """True, False, or None when the answer depends on something that is not in known."""
    text = text.split('//')[0].strip()
    parts, at = [], 0
    while at < len(text):
        match = _CONDITION.match(text, at)
        if not match:
            return None
        parts.append(match[1])
        at = match.end()

    def either():
        value = both()
        while parts and parts[0] == '||':
            parts.pop(0)
            other = both()
            value = True if True in (value, other) else None if None in (value, other) else False
        return value

    def both():
        value = single()
        while parts and parts[0] == '&&':
            parts.pop(0)
            other = single()
            value = False if False in (value, other) else None if None in (value, other) else True
        return value

    def single():
        if not parts:
            return None
        part = parts.pop(0)
        if part == '!':
            value = single()
            return None if value is None else not value
        if part == '(':
            value = either()
            if parts:
                parts.pop(0)
            return value
        if part.isdigit():
            return int(part) != 0
        return {'true': True, 'false': False}.get(part, known.get(part))

    return either()


# ---------------------------------------------------------------- tokens


class Token:
    __slots__ = ('kind', 'text', 'line')

    def __init__(self, kind, text, line):
        self.kind, self.text, self.line = kind, text, line


def tokens(text):
    out, line = [], 1
    for match in _TOKEN.finditer(text):
        kind = match.lastgroup
        if kind == 'line':
            line += 1
        elif kind == 'skip':
            line += match[0].count('\n')
        else:
            out.append(Token(kind, match[0], line))
            line += match[0].count('\n')
    return out


def _balanced(row):
    depth = 0
    for token in row:
        depth += (token.text in OPEN) - (token.text in CLOSE) if token.kind == 'other' else 0
        if depth < 0:
            return False
    return depth == 0


def preprocess(row, known):
    """Tokens of the branches compiled on 1 side. Undecided branches stay, as a choice of blocks."""
    out, stack = [], []

    def close(frame):
        kept = [branch for value, branch in frame['branches'] if value is not False]
        decided = next((branch for value, branch in frame['branches'] if value is True), None)
        first_true = next((i for i, (value, _) in enumerate(frame['branches']) if value is True), None)
        undecided = [b for i, (v, b) in enumerate(frame['branches']) if v is None and (first_true is None or i < first_true)]
        if not undecided:
            return decided or []
        if decided is not None:
            undecided.append(decided)
        else:
            undecided.append([])
        if not all(map(_balanced, kept)):
            return undecided[0]
        line = next((branch[0].line for branch in undecided if branch), 0)
        result = [Token('choice', str(len(undecided)), line)]
        for branch in undecided:
            result += [Token('other', '{', line), *branch, Token('other', '}', line)]
        return result

    for token in row:
        if token.kind != 'directive':
            (stack[-1]['branches'][-1][1] if stack else out).append(token)
            continue
        word, _, rest = token.text[1:].strip().partition(' ')
        word, bracket, tail = word.partition('(')
        rest = bracket + tail + ' ' + rest
        if word == 'if':
            stack.append({'branches': [(condition(rest, known), [])]})
        elif word in ('elseif', 'elif') and stack:
            stack[-1]['branches'].append((condition(rest, known), []))
        elif word == 'else' and stack:
            stack[-1]['branches'].append((True, []))
        elif word == 'endif' and stack:
            result = close(stack.pop())
            (stack[-1]['branches'][-1][1] if stack else out).extend(result)
    while stack:
        result = close(stack.pop())
        (stack[-1]['branches'][-1][1] if stack else out).extend(result)
    return out


def matching(row, at):
    """Index of the bracket that closes row[at]; the end of the row when it is missing."""
    depth = 0
    for i in range(at, len(row)):
        if row[i].kind == 'other':
            if row[i].text in OPEN:
                depth += 1
            elif row[i].text in CLOSE:
                depth -= 1
                if depth == 0:
                    return i
    return len(row) - 1


def arguments(row, opening, closing):
    out, start, i = [], opening + 1, opening + 1
    while i < closing:
        if row[i].kind == 'other' and row[i].text in OPEN:
            i = matching(row, i)
        elif row[i].text == ',' and row[i].kind == 'other':
            out.append(row[start:i])
            start = i + 1
        i += 1
    if start < closing:
        out.append(row[start:closing])
    return out


def plain(argument):
    return ''.join(token.text for token in argument)


def literal(argument):
    """The text of a single string argument, else None."""
    if len(argument) == 1 and argument[0].kind == 'string':
        return argument[0].text.strip('"\'')
    return None


# ---------------------------------------------------------------- script set


def rson_blocks(text):
    """[(when, [script paths])] of a scripts.rson."""
    text = re.sub(r'//[^\n]*', '', text)
    for match in re.finditer(r'When\s*:\s*"([^"]*)"\s*Scripts\s*:\s*\[([^\]]*)\]', text, re.I):
        yield match[1], [name.replace('\\', '/') for name in re.split(r'[\s,]+', match[2].replace('"', ' ')) if name]


class Function:
    __slots__ = ('name', 'file', 'line', 'parameters', 'body', 'optional')

    def __init__(self, name, file, line, parameters, body, optional):
        self.name, self.file, self.line = name, file, line
        self.parameters, self.body, self.optional = parameters, body, optional


class Scripts:
    """Every function compiled for 1 side, from the game's scripts.rson and those of the mods."""

    def __init__(self, sources, side, known=None, cache=None):
        self.side = side
        self.known = {name: name == side for name in ('SERVER', 'CLIENT', 'UI')} | dict(known or {})
        self.functions, self.globals, self.missing = {}, {}, []
        self.aliases, self.numbers, self.enums, self.constants = {}, {}, {}, set()
        cache = {} if cache is None else cache
        loaded = []
        for source in sources:
            root = Path(source) / 'scripts/vscripts'
            listing = root / 'scripts.rson'
            if not listing.is_file():
                continue
            for when, names in rson_blocks(listing.read_text(encoding='utf-8', errors='replace')):
                value = condition(when, self.known)
                if value is False:
                    continue
                for name in names:
                    path = next((p for p in (root / name, *(Path(s) / 'scripts/vscripts' / name for s in sources)) if p.is_file()), None)
                    if path is None:
                        self.missing.append(name)
                    else:
                        if path not in cache:
                            try:
                                cache[path] = tokens(path.read_text(encoding='utf-8', errors='replace'))
                            except OSError as exc:
                                self.missing.append(f'{name}: {exc.strerror or exc}')
                                continue
                        loaded.append((path, value is None, cache[path]))
        # Script constants decide the #if lines that name them.
        for _, _, row in loaded:
            for i in range(len(row) - 4):
                if [t.text for t in row[i : i + 2]] == ['const', 'bool'] and row[i + 3].text == '=':
                    self.known.setdefault(row[i + 2].text, {'true': True, 'false': False}.get(row[i + 4].text))
        for path, optional, row in loaded:
            row = preprocess(row, self.known)
            self._numbers(row)
            self._functions(path, row, optional)
        self._aliases()

    def _numbers(self, row):
        """Whole-number constants and enum members, which decide how often a loop runs."""
        for i in range(len(row) - 3):
            if row[i].text == 'const' and row[i].kind == 'name':
                at = i + (1 if row[i + 2].text == '=' else 2)
                if at + 2 < len(row) and row[at + 1].text == '=':
                    end = at + 2
                    while end < len(row) and row[end].line == row[at].line and row[end].text not in (';', '//'):
                        end += 1
                    self.constants.add(row[at].text)
                    self.numbers.setdefault(row[at].text, row[at + 2 : end])
            elif row[i].text == 'enum' and row[i + 1].kind == 'name' and row[i + 2].text == '{':
                members, value, at, end = {}, -1, i + 3, matching(row, i + 2)
                while at < end:
                    if row[at].kind == 'name':
                        stop = at + 1
                        while stop < end and row[stop].text != ',' and (row[stop].line == row[at].line or row[stop - 1].text == '='):
                            stop += 1
                        given = row[at + 2 : stop] if row[at + 1].text == '=' else None
                        before = None if value is None else value + 1
                        value = before if given is None else self.number(given, members)
                        members[row[at].text] = value
                        at = stop
                    else:
                        at += 1
                self.enums.setdefault(row[i + 1].text, members)

    def number(self, row, names=None, depth=0):
        """The whole number an expression of numbers, constants and enum members stands for, else None."""
        parts, i = [], 0
        while i < len(row):
            token = row[i]
            if token.kind == 'number' and re.fullmatch(r'0[xX][0-9a-fA-F]+|\d+', token.text):
                parts.append(str(int(token.text, 0) if token.text[:2].lower() == '0x' else int(token.text)))
            elif token.kind == 'name':
                if i + 2 < len(row) and row[i + 1].text == '.' and token.text in self.enums:
                    value = self.enums[token.text].get(row[i + 2].text)
                    if value is None and [t.text for t in row[i + 2 : i + 5]] == ['len', '(', ')']:
                        value, i = len(self.enums[token.text]), i + 2
                    i += 2
                elif names and token.text in names:
                    value = names[token.text]
                else:
                    held = self.numbers.get(token.text) if depth < 16 else None
                    value = None if held is None else self.number(held, None, depth + 1)
                if value is None:
                    return None
                parts.append(f'({value})')
            elif token.text in ('+', '-', '*', '(', ')'):
                parts.append(token.text)
            else:
                return None
            i += 1
        try:
            return int(eval(''.join(parts), {'__builtins__': {}})) if parts else None
        except (SyntaxError, TypeError):
            return None

    def times(self, word, head):
        """How often the body of a loop runs, or None when only the running game knows."""
        if word == 'foreach':
            at = next((i for i, t in enumerate(head) if t.text == 'in'), None)
            over = head[at + 1 :] if at is not None else []
            if len(over) == 1 and over[0].text in self.enums:
                return len(self.enums[over[0].text])
            return len(arguments(over, 0, len(over) - 1)) if over and over[0].text == '[' and matching(over, 0) == len(over) - 1 else None
        if word != 'for':
            return None
        parts = [[]]
        for token in head:
            parts.append([]) if token.text == ';' else parts[-1].append(token)
        equals = next((i for i, t in enumerate(parts[0]) if t.text == '='), 0)
        if len(parts) != 3 or not equals or len(parts[1]) < 3:
            return None
        name, step = parts[0][equals - 1].text, plain(parts[2])
        compare = re.match(r'[<>]=?', plain(parts[1][1:3]))
        move = {f'{name}++': 1, f'++{name}': 1, f'{name}--': -1, f'--{name}': -1}.get(step)
        if move is None and (by := re.fullmatch(re.escape(name) + r'([+-])=(\d+)', step)):
            move = int(by[1] + by[2])
        if parts[1][0].text != name or not compare or not move:
            return None
        first, last = self.number(parts[0][equals + 1 :]), self.number(parts[1][1 + len(compare[0]) :])
        if first is None or last is None or (compare[0][0] == '<') != (move > 0):
            return None
        return len(range(first, last + ((1 if move > 0 else -1) if compare[0][1:] else 0), move))

    def _functions(self, path, row, optional):
        i = 0
        while i < len(row):
            token = row[i]
            if token.text == 'global' and i + 2 < len(row) and row[i + 1].text == 'function':
                self.globals.setdefault(row[i + 2].text, path)
                i += 3
                continue
            elif token.text == 'function' and i + 2 < len(row) and row[i + 1].kind == 'name' and row[i + 2].text == '(':
                closing = matching(row, i + 2)
                body = closing + 1
                while body < len(row) and row[body].text != '{' and row[body].text != 'function':
                    body += 1
                if body < len(row) and row[body].text == '{':
                    end = matching(row, body)
                    names = [
                        next((part[n - 1] for n, t in enumerate(part) if n and t.text == '='), part[-1]).text
                        for part in arguments(row, i + 2, closing)
                        if part
                    ]
                    found = Function(row[i + 1].text, path, token.line, names, row[body + 1 : end], optional)
                    self.functions.setdefault(found.name, []).append(found)
                    i = end
            i += 1

    def find(self, name, file=None):
        found = self.functions.get(name, ())
        return next((f for f in found if f.file == file), None) or next(
            (f for f in found if self.globals.get(name) == f.file), found[0] if found else None
        )

    def _aliases(self):
        """Script functions that hand their arguments to a registration native, such as the SDK wrappers."""
        natives = {NATIVES['variable'], *NATIVES['functions']}
        for name, found in self.functions.items():
            for function in found:
                texts = [t.text for t in function.body]
                for i in range(len(texts) - 2):
                    if texts[i] in natives and texts[i + 1] == '.' and texts[i + 2] in ('acall', 'call', 'pcall'):
                        self.aliases[name] = texts[i]


# ---------------------------------------------------------------- walk


def empty():
    return {'least': Counter(), 'most': Counter(), 'rows': []}


def joined(nodes):
    out = empty()
    for node in nodes:
        out['least'] += node['least']
        out['most'] += node['most']
        out['rows'] += node['rows']
    return out


def alternatives(nodes):
    """1 of the nodes runs; the names of all of them stay listed, marked as conditional."""
    out = empty()
    out['least'] = Counter(nodes[0]['least'])
    for node in nodes:
        out['least'] &= node['least']
        out['most'] |= node['most']
        out['rows'] += [{**row, 'always': False} for row in node['rows']]
    return out


def repeated(node, times):
    """The node in a loop: times runs, or None when the number is known only in the running game."""
    rows = [{**row, 'repeated': True, 'times': times and row['times'] and times * row['times']} for row in node['rows']]
    if times is None:
        return alternatives([{**node, 'rows': rows}, empty()])
    return {part: Counter({k: n * times for k, n in node[part].items() if n * times}) for part in ('least', 'most')} | {'rows': rows}


def called_names(scripts):
    """{function: names it calls}."""
    return {
        function: {
            t.text
            for i, t in enumerate(function.body[:-1])
            if t.kind == 'name' and function.body[i + 1].text == '(' and (i == 0 or function.body[i - 1].text != '.')
        }
        for found in scripts.functions.values()
        for function in found
    }


def reaching(calls, natives):
    """Functions that call 1 of the names, directly or through others."""
    names = set(natives)
    while True:
        reached = {f for f, called in calls.items() if called & names}
        if {f.name for f in reached} <= names:
            return reached
        names |= {f.name for f in reached}


class Walk:
    def __init__(self, scripts, mod_callbacks=()):
        self.scripts, self.mod_callbacks = scripts, mod_callbacks
        self.memo, self.active = {}, set()
        self.hooks = self._hooks()
        # Only functions that can reach a registration are entered; running a callback list counts as calling it.
        calls = called_names(scripts)
        for (home, target), callbacks in self.hooks.items():
            for function, called in calls.items():
                if function.file == home and any(t.text == target for t in function.body):
                    called |= {callback.name for _, callback in callbacks}
        targets = {NATIVES['variable'], NATIVES['modCallbacks'], *NATIVES['functions'], *scripts.aliases}
        self.useful = reaching(calls, targets)

    def _hooks(self):
        """{list name: [(key, function)]} for lists of callbacks that a script fills through an adder and runs later.

        The key tells the lists of a table apart, such as 1 list for each game mode; it is None for a single list.
        """
        adders = {}
        for name, found in self.scripts.functions.items():
            for function in found:
                texts = [t.text for t in function.body]
                for i in range(len(texts) - 5):
                    if texts[i + 1 : i + 4] == ['.', 'append', '('] and texts[i + 4] in function.parameters and texts[i + 5] == ')':
                        keyed = [n for n, p in enumerate(function.parameters) if i > 3 and texts[i - 4 : i] == ['[', p, ']', '.']]
                        adders[name] = (texts[i], function.parameters.index(texts[i + 4]), function.file, keyed)
        hooks = {}
        for found in self.scripts.functions.values():
            for function in found:
                body = function.body
                for i in range(len(body) - 1):
                    if body[i].text in adders and body[i + 1].text == '(':
                        target, position, home, keyed = adders[body[i].text]
                        given = arguments(body, i + 1, matching(body, i + 1))
                        if position < len(given) and len(given[position]) == 1:
                            callback = self.scripts.find(given[position][0].text, function.file)
                            key = None
                            if keyed and keyed[0] < len(given):
                                named = plain(given[keyed[0]])
                                # A variable names another list in each function; a text or a constant names the same one everywhere.
                                key = named if literal(given[keyed[0]]) is not None or named in self.scripts.constants else (named, function)
                            if callback and (key, callback) not in hooks.setdefault((home, target), []):
                                hooks[home, target].append((key, callback))
        return hooks

    def function(self, function):
        key = id(function)
        if key in self.memo:
            return self.memo[key]
        if key in self.active or function not in self.useful:
            return empty()
        self.active.add(key)
        node, _ = self._block(function.body, function)
        self.active.discard(key)
        if function.optional:
            node = alternatives([node, empty()])
        self.memo[key] = node
        return node

    def _block(self, row, home):
        """(node, whether a return may leave the function here)."""
        nodes, i = [], 0
        while i < len(row):
            node, i, leaves, always = self._statement(row, i, home)
            nodes.append(node)
            if always:
                return joined(nodes), True
            if leaves:
                rest, _ = self._block(row[i:], home)
                nodes.append(alternatives([rest, empty()]))
                return joined(nodes), True
        return joined(nodes), False

    def _statement(self, row, i, home):
        """(node, next index, may return, always returns) of the statement or token at i."""
        token = row[i]
        word = token.text if token.kind == 'name' else ''
        if token.kind == 'choice':
            nodes, leaves, i = [], False, i + 1
            for _ in range(int(token.text)):
                node, i, out, _ = self._statement(row, i, home)
                nodes.append(node)
                leaves |= out
            return alternatives(nodes), i, leaves, False
        if token.text == '{' and token.kind == 'other':
            end = matching(row, i)
            node, leaves = self._block(row[i + 1 : end], home)
            return node, end + 1, leaves, leaves and self._ends(row[i + 1 : end])
        if word == 'function':
            # A function value: its body runs later, not here.
            while i < len(row) and row[i].text != '(':
                i += 1
            i = matching(row, i) + 1 if i < len(row) else i
            if i < len(row) and row[i].text == '{':
                i = matching(row, i) + 1
            return empty(), i, False, False
        if word in ('if', 'for', 'foreach', 'while') and i + 1 < len(row) and row[i + 1].text == '(':
            end = matching(row, i + 1)
            head, _ = self._block(row[i + 2 : end], home)
            if word == 'foreach' and (called := self._hook(row, i + 2, end, home)):
                lists = {}
                for key, function in called:
                    lists.setdefault(key, []).append(alternatives([self.function(function), empty()]))
                nodes = [*lists.pop(None, []), alternatives([*map(joined, lists.values()), empty()])]
                return joined([head, *nodes]), self._skip(row, end + 1), False, False
            if end + 1 >= len(row):
                return head, end + 1, False, False
            body, after, leaves, always = self._body(row, end + 1, home)
            if word != 'if':
                # A loop that may be left early has no sure number of runs, only a highest one.
                times = self.scripts.times(word, row[i + 2 : end])
                body = repeated(body, times)
                return joined([head, alternatives([body, empty()]) if leaves else body]), after, leaves, False
            if after < len(row) and row[after].text == 'else':
                other, after, leaves2, always2 = self._body(row, after + 1, home)
                return joined([head, alternatives([body, other])]), after, leaves or leaves2, always and always2
            return joined([head, alternatives([body, empty()])]), after, leaves, False
        if word == 'switch' and i + 1 < len(row) and row[i + 1].text == '(':
            end = matching(row, i + 1)
            if end + 1 < len(row) and row[end + 1].text == '{':
                close = matching(row, end + 1)
                node, leaves = self._switch(row[end + 2 : close], home)
                return node, close + 1, leaves, False
        if word == 'return':
            end = i + 1
            while end < len(row) and row[end].line == token.line and row[end].text not in ('}', ';'):
                end = matching(row, end) + 1 if row[end].text in OPEN else end + 1
            node, _ = self._block(row[i + 1 : end], home)
            return node, end, True, True
        if token.kind == 'name' and i + 1 < len(row) and row[i + 1].text == '(' and (i == 0 or row[i - 1].text != '.'):
            return self._call(row, i, home)
        return empty(), i + 1, False, False

    def _body(self, row, i, home):
        """The statement an if, else or loop controls; an expression runs to the end of its line."""
        words = ('if', 'for', 'foreach', 'while', 'switch', 'return', 'function')
        if i >= len(row) or row[i].kind == 'choice' or row[i].text == '{' or row[i].text in words:
            return self._statement(row, i, home) if i < len(row) else (empty(), i, False, False)
        end, line = i, row[i].line
        while end < len(row) and row[end].line == line and row[end].text not in (';', 'else', '}'):
            end = matching(row, end) if row[end].text in OPEN else end
            line, end = row[end].line, end + 1
        node, _ = self._block(row[i:end], home)
        return node, end + 1 if end < len(row) and row[end].text == ';' else end, False, False

    @staticmethod
    def _ends(row):
        """Whether the last top-level statement of a block is a return."""
        depth, last = 0, False
        for token in row:
            if token.kind == 'other' and token.text in OPEN:
                depth += 1
            elif token.kind == 'other' and token.text in CLOSE:
                depth -= 1
            elif depth == 0 and token.text == 'return':
                last = True
        return last

    def _skip(self, row, i):
        if i < len(row) and row[i].text == '{':
            return matching(row, i) + 1
        line = row[i].line if i < len(row) else 0
        while i < len(row) and row[i].line == line:
            i += 1
        return i

    def _hook(self, row, start, end, home):
        words = [t.text for t in row[start:end]]
        if 'in' not in words:
            return None
        target = words[len(words) - 1 - words[::-1].index('in') + 1 :]
        # The list may be a member, as in file.callbacks.
        return self.hooks.get((home.file, target[-1])) if target and re.fullmatch(r'\w+(\.\w+|\[[^\]]*\])*', ''.join(target)) else None

    def _switch(self, row, home):
        starts, i = [], 0
        while i < len(row):
            if row[i].kind == 'other' and row[i].text in OPEN:
                i = matching(row, i)
            elif row[i].text in ('case', 'default'):
                label = i
                while i < len(row) and row[i].text != ':':
                    i += 1
                starts.append((row[label].text, i + 1, label))
            i += 1
        nodes, leaves = [], False
        for n, (_, begin, _) in enumerate(starts):
            parts = []
            for m in range(n, len(starts)):
                first = begin if m == n else starts[m][1]
                part = row[first : starts[m + 1][2] if m + 1 < len(starts) else len(row)]
                stop = self._break(part)
                node, out = self._block(part[:stop] if stop is not None else part, home)
                parts.append(node)
                leaves |= out
                if stop is not None or (out and self._ends(part)):
                    break
            nodes.append(joined(parts))
        if not any(label == 'default' for label, _, _ in starts):
            nodes.append(empty())
        node = alternatives(nodes)
        seen, rows = set(), []
        for found in node['rows']:  # A case that falls through lists the later one again.
            if (found['file'], found['line'], found['name']) not in seen:
                seen.add((found['file'], found['line'], found['name']))
                rows.append(found)
        node['rows'] = rows
        return node, leaves

    @staticmethod
    def _break(row):
        i = 0
        while i < len(row):
            if row[i].kind == 'other' and row[i].text in OPEN:
                end = matching(row, i)
                bare = row[i].text == '{' and (i == 0 or row[i - 1].text not in (')', 'else'))
                if bare and Walk._break(row[i + 1 : end]) is not None:
                    return end + 1
                i = end
            elif row[i].text == 'break':
                return i
            i += 1
        return None

    def _call(self, row, i, home):
        name, end = row[i].text, matching(row, i + 1)
        given = arguments(row, i + 1, end)
        native = self.scripts.aliases.get(name, name)
        if native == NATIVES['variable'] or native in NATIVES['functions']:
            return self._registration(native, name, given, row[i], home), end + 1, False, False
        nodes = [self._block(argument, home)[0] for argument in given]
        if name == NATIVES['modCallbacks']:
            for callback, filtered in self.mod_callbacks:
                node = self.function(callback)
                nodes.append(alternatives([node, empty()]) if filtered else node)
        elif called := self.scripts.find(name, home.file):
            nodes.append(self.function(called))
        return joined(nodes), end + 1, False, False

    def _registration(self, native, called, given, token, home):
        # The SDK wrappers take an optional first list of playlists; the entry then depends on the playlist.
        optional = called != native and bool(given) and given[0][:1] and given[0][0].text == '['
        if optional:
            given = given[1:]
        row = {
            'name': (literal(given[0]) or plain(given[0])) if given else '',
            'dynamic': not given or literal(given[0]) is None,
            'file': str(home.file),
            'line': token.line,
            'always': True,
            'repeated': False,
            'times': 1,
        }
        node = empty()
        if native == NATIVES['variable']:
            scope, kind = (plain(a) for a in (given + [[], []])[1:3])
            row |= {'kind': 'variable', 'scope': scope, 'type': kind}
            cost = PROFILE['types'].get(kind, {}).get('slots')
            if cost is None or scope not in PROFILE['scopes']:
                row['unknown'] = True
            else:
                for pool, slots in cost.items():
                    node['most'][scope, pool] = slots
            node['most']['definitions'] = 1
        else:
            types = [literal(a) for a in given[1:] if literal(a) is not None]
            known = PROFILE['functions']['arguments']
            row |= {'kind': 'function', 'target': NATIVES['functions'][native]['target'], 'arguments': types}
            node['most']['functions'] = 1
            node['most']['functionBytes'] = sum(known[t]['bytes'] for t in types if t in known)
        node['least'] = Counter(node['most'])
        node['rows'] = [row]
        return alternatives([node, empty()]) if optional else node


def windows(scripts):
    """Functions that open and close the registration window, directly or through the functions they call."""
    calls = called_names(scripts)
    opens, closes = reaching(calls, NATIVES['begin']), reaching(calls, NATIVES['end'])
    both = {f.name for f in opens & closes}
    begin = set(NATIVES['begin']) | {f.name for f in opens} - both
    end = set(NATIVES['end']) | {f.name for f in closes} - both
    return sorted((f for f in opens & closes if calls[f] & begin and calls[f] & end), key=lambda f: (str(f.file), f.line))


def scan(sources, mods=(), known=None):
    """Registrations of each window and side. sources: folders holding scripts/vscripts, the game first.

    mods: [(mod folder, {side: its init callback name}, whether only some playlists load it)] in load order.
    """
    result, cache = [], {}
    for side in PROFILE['sides']:
        scripts = Scripts([*sources, *(folder for folder, _, _ in mods)], side, known, cache)
        inits = [(f, filtered) for _, names, filtered in mods if (f := scripts.find(names.get(side, '')))]
        walk = Walk(scripts, inits)
        for root in windows(scripts):
            node = walk.function(root)
            result.append({'side': side, 'window': root.name, 'file': str(root.file), 'line': root.line, **node, 'missing': scripts.missing})
    return result

"""Translates the menu scripts of older Source games with Respawn's script language (Titanfall 1) to the script language of Season 3.

The logic stays as it is: each function, list and state of the source is written again, in the same order. What differs is the language:
 - Variables without a type are only allowed in a file that says so, and a name must be known when the game compiles it. So each variable, constant
   and enum that the source makes while it runs becomes an entry of one table, and each function gets a name of its own.
 - Methods of an element ("button.SetText( x )") are functions there ("Hud_SetText( button, x )").
 - Functions of the engine take types. Each one that the scripts use gets a wrapper that gives it these types.
 - What the engine lacks is named in the report and, when a script calls it, in the console of the game."""

import csv
import posixpath
import re
from collections import Counter

TOKEN = re.compile(
    r'(?P<space>[ \t\r]+|//[^\n]*|/\*.*?\*/)|(?P<line>\n)|(?P<text>@"(?:[^"]|"")*"|"(?:\\.|[^"\\\n])*")|(?P<char>\'(?:\\.|[^\'])\')'
    r'|(?P<number>0[xX][0-9a-fA-F]+|\d+\.\d*(?:[eE][-+]?\d+)?|\.\d+|\d+(?:[eE][-+]?\d+)?)|(?P<name>[A-Za-z_]\w*)'
    r'|(?P<sign>\.\.\.|<=>|>>>|::|<-|<<|>>|==|!=|<=|>=|&&|\|\||\+\+|--|\+=|-=|\*=|/=|%=|[-+*/%<>=!&|^~?:;,.(){}\[\]@$#])',
    re.S,
)
ASSIGNS = {'=', '<-', '+=', '-=', '*=', '/=', '%='}
ALONE = {'&&', '||', '?', ':', '=', '<-'}  # what stands left of them is no part of a comparison
FIXED = re.compile(r'"(?:\\.|[^"\\])*"|\d[\w.]*')
BINARY = {'+', '-', '*', '/', '%', '<', '>', '<=', '>=', '==', '!=', '&&', '||', '&', '|', '^', '<<', '>>', '>>>', '=', '<-', '+=', '-=', '*=', '/=', '%=', 'in', 'instanceof', '?', ':'}
PREFIX = {'-', '!', '~', '++', '--', 'typeof', 'clone', 'delete', 'thread', 'waitthread', 'resume'}
STATEMENTS = set('if else while do for foreach switch case default return break continue function local const enum class try catch throw wait yield'.split())
# Words that Season 3's language keeps for itself (The Book, F05-8.5), so a slot of a table with such a name is written in brackets.
RESERVED = set(
    'var vector entity string int float bool void array table asset struct global typedef expect ornull untyped functionref unsigned globalize_all_functions'
    ' new default case class function local const enum switch static extends constructor this null true false delegate base from'
    ' delete if else while break for do foreach in throw return typeof continue try catch parent instanceof vargc vargv thread waitthread waitthreadsolo'
    ' wait delaythread kv nv ui unreachable Assert Vector Normalize Norm Dot DotProduct DotProduct2D Cross CrossProduct CrossProduct2D Length LengthSqr'
    ' Length2D Length2DSqr Distance DistanceSqr Distance2D Distance2DSqr'.split()
)


class ScriptError(ValueError):
    pass


def slot(name):
    return f'["{name}"]' if name in RESERVED else f'.{name}'


def tokens(text, where):
    out, at, line, fresh = [], 0, 1, True
    while at < len(text):
        found = TOKEN.match(text, at)
        if not found:
            raise ScriptError(f'{where}:{line}: unknown sign {text[at]!r}')
        kind, word = found.lastgroup, found[0]
        if kind == 'line':
            fresh = True
        elif kind == 'space':
            fresh |= '\n' in word
        else:
            out.append((kind, word, line, fresh))
            fresh = False
        line += word.count('\n')
        at = found.end()
    out.append(('end', '', line, True))
    return out


class Unit:
    """One file of the source. root: its names are known to every file (IncludeScript), otherwise only the ones it makes global (IncludeFile)."""

    def __init__(self, route, text, root):
        self.route, self.root, self.key = route, root, re.sub(r'\W', '_', posixpath.splitext(posixpath.basename(route))[0]).strip('_')
        self.tokens = tokens(text, route)
        names = [(t[1], self.tokens[i + 1][1]) for i, t in enumerate(self.tokens[:-1]) if t[1] in ('function', 'Globalize', 'const', 'enum', 'class')]
        words = [t[1] for t in self.tokens]
        self.functions = {w[1] for w in names if w[0] == 'function' and w[1] != '('}
        self.shared = {words[i + 2] for i, w in enumerate(words[:-2]) if w == 'Globalize' and words[i + 1] == '('}
        self.slots = {words[i - 1] for i, w in enumerate(words) if w == '<-' and i > 1 and re.match(r'[A-Za-z_]', words[i - 1]) and words[i - 2] not in ('.', '::')}
        self.root_slots = {words[i - 1] for i, w in enumerate(words) if w == '<-' and i > 1 and words[i - 2] == '::'}
        self.values = {w[1] for w in names if w[0] in ('const', 'enum', 'class')}
        self.top, self.code, self.uses = [], {}, {}


class Translator:
    """data: see source_menus.json. known: names of the engine and scripts of Season 3 that are values there. natives: {name: (returns, [types])}."""

    def __init__(self, units, data, known, natives, prefix):
        self.units, self.data, self.known, self.natives, self.prefix = units, data, known, natives, prefix
        self.table = f'level.{prefix.lower()}'
        self.root_functions, self.root_values = {}, set()
        for unit in units:
            for name in unit.functions if unit.root else unit.functions & unit.shared:
                self.root_functions.setdefault(name, unit)
            self.root_values |= unit.values | unit.root_slots | (unit.slots if unit.root else set())
        self.unknown, self.calls, self.methods, self.strings, self.problems = Counter(), Counter(), Counter(), set(), []
        self.calls_from, self.counts = {}, {}
        self.folder, self.files = min((posixpath.dirname(u.route) for u in units), key=len, default=''), {unit.route: unit for unit in units}

    # ---- names

    def function_name(self, unit, name):
        return f'{self.prefix}_{name}' if self.root_functions.get(name) is unit else f'{self.prefix}_{unit.key}_{name}'

    def owner(self, name):
        unit = self.unit
        if name in unit.functions:
            return unit
        return self.root_functions.get(name)

    def resolve(self, name, called):
        for scope in reversed(self.scopes):
            if name in scope:
                return scope[name]
        unit = self.unit
        if (owner := self.owner(name)) and name not in self.data['instead'] and name not in self.data['includes']:
            self.used.add((owner, name))
            return self.function_name(owner, name)
        if not unit.root and name in unit.slots | {'file'}:
            return f'{self.table}.{unit.key}_file{slot(name)}' if name != 'file' else f'{self.table}.{unit.key}_file'
        if name in self.root_values:
            return self.table + slot(name)
        if name in self.data['same']:
            return name
        if name in self.data['includes'] and self.tokens[self.at + 1][0] == 'text':
            if target := self.files.get(included(self.folder, self.tokens[self.at + 1][1].strip('"'))):
                self.used.add((target, ''))
                return f'{self.prefix}_Include'
        if called or name in self.data['instead'] or name in self.natives:
            self.calls[name] += 1
            self.calls_from.setdefault(name, set()).add(unit.route)
            if self.word == '(':
                self.counts.setdefault(name, set()).add(self.values_ahead())
            return f'SourceUI_{name}'
        if name in self.known:
            return name
        self.unknown[name] += 1
        return self.table + slot(name)

    def values_ahead(self):
        """How many values the call gives that starts here."""
        at, depth, count = self.at, 0, 0
        while True:
            kind, word = self.tokens[at][:2]
            if kind in ('text', 'char', 'number', 'name'):
                count += depth == 1 and not count
            elif word in ('(', '[', '{'):
                count += depth == 1 and not count
                depth += 1
            elif word in (')', ']', '}'):
                depth -= 1
                if not depth:
                    return count
            elif word == ',' and depth == 1:
                count += 1
            elif kind == 'end':
                return count
            at += 1

    def declare(self, name):
        taken = {v for scope in self.scopes for v in scope.values()}
        new, count = f'l_{name}', 2
        while new in taken:
            new, count = f'l_{name}{count}', count + 1
        if name in self.scopes[-1]:  # a second value of 1 name, as in function( _, _ ): the first keeps its name taken
            self.scopes[-1][(name, new)] = self.scopes[-1][name]
        self.scopes[-1][name] = new
        return new

    # ---- reading

    @property
    def word(self):
        return self.tokens[self.at][1] if self.tokens[self.at][0] not in ('text', 'char') else None

    @property
    def fresh(self):
        return self.tokens[self.at][3]

    def take(self, want=None):
        kind, word, line, _ = self.tokens[self.at]
        if want is not None and word != want:
            raise ScriptError(f'{self.unit.route}:{line}: {want!r} expected, not {word!r}')
        self.at += 1
        return word

    def maybe(self, want):
        if self.word == want:
            self.at += 1
            return True
        return False

    # ---- expressions

    def expression(self, stop_at_comma=True):
        parts, asked = [self.operand()], 0
        while True:
            word = self.word
            if word == ',' and not stop_at_comma:
                self.take()
                parts.append(', ' + self.operand())
                continue
            if word not in BINARY or (word == ':' and not asked):
                self.parts = parts
                return ''.join(parts)
            if self.fresh and word in ('-',):  # the next line starts with a negative value
                return ''.join(parts)
            asked += (word == '?') - (word == ':')
            self.take()
            right = self.operand()
            if word in ('==', '!=') and right == 'null' and FIXED.fullmatch(parts[-1].split(' ', 2)[-1]) and (parts[-1][0] != ' ' or parts[-1].split(' ')[1] in ALONE):
                # A fixed text or number is never null. The source compares some, and the compiler refuses to.
                head = parts[-1][:-len(parts[-1].split(' ', 2)[-1])] if parts[-1][0] == ' ' else ''
                parts[-1] = head + ('true' if word == '!=' else 'false')
                continue
            parts.append(f' {word} {right}')

    def operand(self):
        word = self.word
        if word in PREFIX:
            self.take()
            return f'{word}{" " if word.isalpha() else ""}{self.operand()}'
        return self.after(self.primary())

    def arguments(self):
        out = []
        self.take('(')
        while not self.maybe(')'):
            out.append(self.expression())
            self.maybe(',')
        return out

    def after(self, code):
        while True:
            word = self.word
            if word == '.':
                self.take()
                name = self.take()
                if self.word == '(' and name in self.data['methods']:
                    self.methods[name] += 1
                    self.calls[f'Hud_{name}'] += 1
                    self.counts.setdefault(f'Hud_{name}', set()).add(self.values_ahead() + 1)
                    code = f'SourceUI_Hud_{name}( {", ".join([code, *self.arguments()])} )'
                elif self.word == '(' and name in self.data.get('element_functions', ()):
                    self.used.add((self.root_functions[name], name))
                    code = f'{self.function_name(self.root_functions[name], name)}( {", ".join([code, *self.arguments()])} )'
                elif name in self.data.get('element_fields', ()):
                    if self.word in ('=', '<-'):
                        code += f'.s{slot(name)}'
                        self.tokens[self.at] = (self.tokens[self.at][0], '<-', *self.tokens[self.at][2:])
                    else:
                        code = f'SourceUI_Held( {code}, "{name}" )'
                elif self.word == '(' and name == 'find':  # "not found" is null in the source and -1 in Season 3
                    code = f'SourceUI_Find( {", ".join([code, *self.arguments()])} )'
                elif self.word == '(' and name == 'bindenv':
                    self.arguments()  # a function keeps its names without a table around it
                elif self.word == '(' and name == 'call':
                    code += f'( {", ".join(self.arguments()[1:])} )'  # the same for a call that names that table
                else:
                    if self.word == '(':
                        self.methods[name] += 1
                    code += slot(name)
                    instead = self.data.get('stands_for', {}).get(re.sub(r'\["(\w+)"\]', r'.\1', code).removeprefix(f'{self.table}.'))
                    if instead and self.word not in ('<-', '='):  # a table that the source hides behind functions of its own
                        code = f'{self.table}.{instead}'
            elif word == '[' and not self.fresh:
                self.take()
                code += f'[ {self.expression()} ]'
                self.take(']')
            elif word == '(' and not self.fresh:
                values = self.arguments()
                code += f'( {", ".join(values)} )' if values else '()'
            elif word in ('++', '--') and not self.fresh:
                code += self.take()
            else:
                return code

    def primary(self):
        kind, word, line, _ = self.tokens[self.at]
        self.at += 1
        if kind == 'text':
            self.strings.add(word.strip('@"'))
            return word
        if kind == 'char':
            return str(ord(word[1:-1].encode().decode('unicode_escape')))
        if kind == 'number':
            if word[:2] in ('0x', '0X') and (bits := int(word, 16)) > 0x7fffffff:
                # The top bit is the sign of a whole number of 32 bits. The compiler takes neither such a number nor the lowest one as it is.
                return f'( {(bits & 0xffffffff) - 0x80000000 - 0x7fffffff} - 1 )'
            return '0' + word if word[0] == '.' else word + '0' if word[-1] == '.' else word
        if word == '(':
            inner = self.expression()
            self.take(')')
            return f'( {inner} )'
        if word == '[':
            values = []
            while not self.maybe(']'):
                values.append(self.expression())
                self.maybe(',')
            return f'[ {", ".join(values)} ]' if values else '[]'
        if word == '{':
            return self.table_of()
        if word == '::':
            name = self.take()
            if name in self.root_functions:
                self.used.add((self.root_functions[name], name))
                return self.function_name(self.root_functions[name], name)
            held, self.scopes = self.scopes, []
            try:
                return self.resolve(name, self.word == '(')
            finally:
                self.scopes = held
        if word == 'function':
            return self.function_value()
        if word == 'class':
            return self.class_body()
        if word == 'this':
            return 'this' if self.in_class else self.table if self.unit.root else f'{self.table}.{self.unit.key}_file'
        if word in ('null', 'true', 'false', 'vargc', 'vargv'):
            return word
        if kind == 'name' and word not in STATEMENTS:
            if word in ('getroottable', 'getconsttable') and self.word == '(':
                self.arguments()
                return self.table
            if word in self.data['sides'] and self.word == '(' and self.tokens[self.at + 1][1] == ')':
                self.at += 2
                return 'true' if self.sides[word] else 'false'
            return self.resolve(word, self.word == '(')
        raise ScriptError(f'{self.unit.route}:{line}: {word!r} is not expected here')

    def table_of(self):
        rows = []
        while not self.maybe('}'):
            if self.maybe('function'):
                name = self.take()
                rows.append(f'{name} = {self.function_value()}')
            elif self.maybe('['):
                key = self.expression()
                self.take(']')
                self.take('=')
                rows.append(f'[ {key} ] = {self.expression()}')
            else:
                kind, key = self.tokens[self.at][:2]
                self.take()
                self.take(':' if kind == 'text' else '=')
                name = f'[ {key} ]' if kind == 'text' else f'[ "{key}" ]' if key in RESERVED else key
                rows.append(f'{name} = {self.expression()}')
            self.maybe(',') or self.maybe(';')
        return '{ ' + ', '.join(rows) + ' }' if rows else '{}'

    def parameters(self):
        """(code of the parameters, statements that give the ones with a calculated default their value)"""
        out, first = [], []
        self.take('(')
        while not self.maybe(')'):
            if self.maybe('...'):
                out.append('...')
                continue
            name = self.declare(self.take())
            if self.maybe('='):
                start, value = self.at, self.expression()
                if self.at - start > 2 or self.tokens[start][0] == 'name' and value not in ('null', 'true', 'false'):
                    first.append(f'if ( {name} == null )\n\t{name} = {value}')
                    value = 'null'
                name += f' = {value}'
            out.append(name)
            self.maybe(',')
        return (f'( {", ".join(out)} )' if out else '()'), first

    def function_value(self):
        self.scopes.append({})
        head, first = self.parameters()
        caught = ''
        if self.maybe(':'):
            self.take('(')
            names = []
            while not self.maybe(')'):
                name = self.take()
                names.extend(next(([s[name]] for s in reversed(self.scopes) if name in s), []))  # a slot of the file is found without being handed over
                self.maybe(',')
            caught = f' : ( {", ".join(names)} )' if names else ''
        body = self.block(first)
        self.scopes.pop()
        return f'function{head}{caught}\n{body}'

    def class_body(self):
        held, self.in_class, rows = self.in_class, True, []
        self.take('{')
        while not self.maybe('}'):
            self.maybe('static')
            if self.maybe('function'):
                name = self.take()
                rows.append(f'{name} = {self.function_value()}')
            elif self.maybe('constructor'):
                rows.append(f'["constructor"] = {self.function_value()}')
            else:
                name = self.take()
                self.take('=')
                rows.append(f'{name} = {self.expression()}')
            self.maybe(';')
        self.in_class = held
        # Season 3 has no classes: a function that makes a table with the same content
        return 'function()\n{\n\treturn {\n' + indent(indent(',\n'.join(rows))) + '\n\t}\n}'

    # ---- statements

    def side(self):
        """True or False when the condition after "if" only asks which of the 3 scripts of the game this is, otherwise None."""
        at, turn = self.at + 1, False
        while self.tokens[at][1] == '!':
            at, turn = at + 1, not turn
        name = self.tokens[at][1]
        if name in self.data['sides'] and [t[1] for t in self.tokens[at + 1 : at + 4]] == ['(', ')', ')']:
            self.at = at + 4
            return self.sides[name] != turn
        return None

    def skipped(self, read):
        """Read a part that never runs in the scripts of the menus, without counting what it uses."""
        held = self.used, self.calls, self.unknown, self.methods, self.strings, self.calls_from
        self.used, self.calls, self.unknown, self.methods, self.strings, self.calls_from = set(), Counter(), Counter(), Counter(), set(), {}
        quiet, self.quiet = self.quiet, True
        try:
            read()
        finally:
            self.used, self.calls, self.unknown, self.methods, self.strings, self.calls_from = held
            self.quiet = quiet

    def inner(self):
        """A statement in a scope of its own, as a block."""
        if self.word == '{':
            return self.block()
        self.scopes.append({})
        code = self.statement()
        self.scopes.pop()
        return '{\n' + indent(code) + '\n}'

    def block(self, first=()):
        self.take('{')
        self.scopes.append({})
        rows = [*first]
        while not self.maybe('}'):
            rows.append(self.statement())
        self.scopes.pop()
        return '{\n' + indent('\n'.join(r for r in rows if r)) + '\n}'

    def condition(self):
        self.take('(')
        code = self.expression()
        self.take(')')
        return code

    def statement(self):
        word = self.word
        handler = getattr(self, f'do_{word}', None) if word in STATEMENTS else None
        if handler:
            self.take()
            return handler()
        if word == '{':
            return self.block()
        if word == ';':
            self.take()
            return ''
        if word in self.data['not_needed'] and self.tokens[self.at + 1][1] == '(':
            self.at += 1
            held, self.used = self.used, set()
            self.arguments()
            self.used = held
            self.maybe(';')
            return ''
        if word == 'delaythread':
            self.take()
            return f'delaythread( {self.condition()} ) {self.statement()}'
        self.expression(stop_at_comma=False)
        self.maybe(';')
        code = ''.join('\n' + part[2:] if part.startswith(', ') else part for part in self.parts)  # Season 3 has a comma between statements only in for
        signs = [part.split(' ')[1] if part[0] == ' ' else '' for part in self.parts]
        if signs.count('?') == 1 and not ASSIGNS & set(signs):  # Season 3 takes no choice whose value is not used
            first, second = signs.index('?'), signs.index(':')
            does = [''.join(self.parts[a:b])[3:] for a, b in ((first, second), (second, None))]
            return f'if ( {"".join(self.parts[:first])} )\n\t{does[0]}\nelse\n\t{does[1]}'
        if {'==', '!=', '<', '>', '<=', '>='} & set(signs) and '?' not in signs and not ASSIGNS & set(signs) and '(' not in code:
            return f'// {code}'  # a comparison whose result goes nowhere: it did nothing, and Season 3 refuses it
        return code

    def do_if(self):
        fixed = self.side()
        if fixed is None:
            code = f'if ( {self.condition()} )\n{self.inner()}'
            if self.maybe('else'):
                if self.word == 'if':  # a chain stays flat: Season 3 takes 32 scopes inside each other
                    self.scopes.append({})
                    chained = self.statement()
                    self.scopes.pop()
                    if chained.startswith('if '):
                        return f'{code}\nelse {chained}'
                    return code + (f'\nelse\n{{\n{indent(chained)}\n}}' if chained else '')
                code += f'\nelse\n{self.inner()}'
            return code
        kept = []
        for runs in (fixed, not fixed):
            if runs is not fixed and not self.maybe('else'):
                break
            if runs:
                # At the top of a file the functions in it belong to the file.
                kept.append(self.open_block() if not self.depth else self.inner())
            else:
                self.skipped(self.open_block if not self.depth else self.inner)
        return kept[0] if kept else ''

    def open_block(self):
        rows = []
        if self.maybe('{'):
            while not self.maybe('}'):
                rows.append(self.statement())
        else:
            rows.append(self.statement())
        return '\n'.join(r for r in rows if r)

    def do_while(self):
        return f'while ( {self.condition()} )\n{self.inner()}'

    def do_do(self):
        body = self.inner()
        self.take('while')
        return f'do\n{body}\nwhile ( {self.condition()} )'

    def do_for(self):
        self.take('(')
        self.scopes.append({})
        start = ''
        if not self.maybe(';'):
            start = self.do_local(False) if self.maybe('local') else self.expression(False)
            self.take(';')
        test = '' if self.word == ';' else self.expression()
        self.take(';')
        step = '' if self.word == ')' else self.expression(False)
        self.take(')')
        code = f'for ( {start}; {test}; {step} )\n{self.inner()}'
        self.scopes.pop()
        return code

    def do_foreach(self):
        self.take('(')
        names = [self.take()]
        if self.maybe(','):
            names.append(self.take())
        self.take('in')
        over = self.expression()
        self.take(')')
        self.scopes.append({})
        code = f'foreach ( {", ".join(self.declare(n) for n in names)} in {over} )\n{self.inner()}'
        self.scopes.pop()
        return code

    def do_switch(self):
        code = [f'switch ( {self.condition()} )', '{']
        self.take('{')
        self.scopes.append({})
        while not self.maybe('}'):
            if self.maybe('case'):
                code.append(f'\tcase {self.expression()}:')
                self.take(':')
                self.scopes[-1] = {}  # the local values of a case end with it in Season 3
            elif self.maybe('default'):
                self.take(':')
                code.append('\tdefault:')
                self.scopes[-1] = {}
            elif row := self.statement():
                code.append(indent(indent(row)))
        self.scopes.pop()
        return '\n'.join([*code, '}'])

    def do_return(self):
        if self.fresh or self.word in (';', '}'):
            self.maybe(';')
            return 'return'
        code = f'return {self.expression()}'
        self.maybe(';')
        return code

    def do_break(self):
        self.maybe(';')
        return 'break'

    def do_continue(self):
        self.maybe(';')
        return 'continue'

    def do_throw(self):
        return f'throw {self.expression()}'

    def do_wait(self):
        code = f'wait {self.expression()}'
        self.maybe(';')
        return code

    def do_try(self):
        code = f'try\n{self.inner()}'
        self.take('catch')
        self.take('(')
        self.scopes.append({})
        name = self.declare(self.take())
        self.take(')')
        code += f'\ncatch ( {name} )\n{self.inner()}'
        self.scopes.pop()
        return code

    def do_local(self, end=True):
        if self.maybe('function'):
            name = self.declare(self.take())
            return f'local {name} = {self.function_value()}'
        rows = []
        while True:
            name = self.take()
            value = self.expression() if self.maybe('=') else 'null'
            if name in self.scopes[-1]:  # made a second time in 1 block: the older language takes the last one
                rows.append(f'{self.scopes[-1][name]} = {value}')
            else:
                rows.append(f'local {self.declare(name)} = {value}')
            if not self.maybe(','):
                break
        if end:
            self.maybe(';')
            return '\n'.join(rows)
        return ', '.join([rows[0], *(r[6:] for r in rows[1:])])

    def do_const(self):
        name = self.take()
        self.take('=')
        code = f'{self.table}{slot(name)} <- {self.expression()}'
        self.maybe(';')
        return code

    def do_enum(self):
        name, rows, count = self.take(), [], 0
        self.take('{')
        while not self.maybe('}'):
            key = self.take()
            value = self.expression() if self.maybe('=') else str(count)
            count = int(value, 0) + 1 if re.fullmatch(r'-?(0x)?[0-9a-fA-F]+', value) else count + 1
            rows.append(f'{key} = {value}')
            self.maybe(',')
        return f'{self.table}{slot(name)} <- {{ {", ".join(rows)} }}'

    def do_class(self):
        name = self.take()
        return f'{self.table}{slot(name)} <- {self.class_body()}'

    def do_function(self):
        name, outer = self.take(), self.used
        self.used = set()
        self.depth += 1
        held, self.scopes = self.scopes, []
        code = self.function_value()
        self.scopes = held
        self.depth -= 1
        if not self.quiet:
            self.unit.code[name] = f'function {self.function_name(self.unit, name)}{code[8:]}'
            self.unit.uses[name] = self.used
        self.used = outer
        return ''

    # ---- all of it

    def read(self, unit):
        self.unit, self.tokens, self.at, self.scopes = unit, unit.tokens, 0, [{}]
        self.sides = {**self.data['sides'], **self.data.get('sides_of', {}).get(unit.route, {})}
        self.used, self.depth, self.quiet, self.in_class = set(), 0, False, False
        rows = []
        while self.tokens[self.at][0] != 'end':
            rows.append(self.statement())
        unit.top = [r for r in rows if r]
        unit.code[''] = f'function {self.prefix}_File_{unit.key}()\n{{\n' + indent('\n'.join(unit.top)) + '\n}'
        unit.uses[''] = self.used | ({(unit, 'main')} if 'main' in unit.code and not unit.root else set())

    def reached(self, first):
        """The functions that the menus can come to: from what runs when a file is loaded, and from what the engine and the server call."""
        open_, seen = [(unit, '') for unit in first], set()
        while open_:
            what = open_.pop()
            if what in seen or what[1] not in what[0].code:
                continue
            seen.add(what)
            if what[1] == '':
                open_ += [(what[0], name) for name in what[0].code if re.match(self.data['called_by_engine'], name) or name in self.data.get('also_called', ())]
            open_ += what[0].uses[what[1]]
        return seen


def indent(text):
    return '\n'.join('\t' + line if line else line for line in text.split('\n'))


def included(folder, name):
    return posixpath.join(folder, name if name.endswith('.nut') else name + '.nut').casefold()


def units_of(read, first, data):
    """The files that the first one includes, in the order in which the game loads them."""
    out, missing, seen = [], [], set()

    def add(route, root):
        if route in seen:
            return
        seen.add(route)
        try:
            text = read(route)
        except (ValueError, OSError, KeyError):
            missing.append(route)
            return
        unit = Unit(route, text, root)
        words = [t[1] for t in unit.tokens]
        for i, word in enumerate(words[:-2]):
            if word in data['includes'] and words[i + 1] == '(' and unit.tokens[i + 2][0] == 'text':
                add(included(folder, words[i + 2].strip('"')), data['includes'][word] and root)
        out.append(unit)

    folder = posixpath.dirname(first)
    for route in (*data['before'], first, *data.get('also_files', ())):
        add(route, route not in data.get('also_files', ()))
    return out, missing


def class_members(text, name):
    """(fields, {function: (values, body)}) that a script file gives to a class of the engine."""
    text = re.sub(r'//[^\n]*|/\*.*?\*/', '', text, flags=re.S)
    fields = dict.fromkeys(re.findall(rf'\b{name}\.(\w+)\s*<-', text))
    parts = re.split(rf'\bfunction\s+{name}::(\w+)\s*\(([^)]*)\)', text)
    return fields, {n: (v.strip(), re.split(rf'\n{name}\.', body)[0]) for n, v, body in zip(parts[1::3], parts[2::3], parts[3::3])}


def element_additions(units, read, element, there):
    """What the source adds to the class of its elements and Season 3 has not (there): a field is kept in the table of the element, and
    a function becomes one that gets the element as its first value. Adds the functions as a file of their own, and gives their names."""
    fields, functions = class_members(read(element['file']), element['name'])
    functions = {n: row for n, row in functions.items() if n not in there}
    taken = {n for unit in units for n in unit.functions} & set(functions)
    if taken:
        raise ScriptError(f'the source also has functions without an element of the name {", ".join(sorted(taken))}')
    text = '\n'.join(f'function {n}( {", ".join(filter(None, ("self", values)))} )\n' + re.sub(r'\bthis\b', 'self', body).strip() for n, (values, body) in functions.items())
    units.append(Unit(element['file'], text + '\n', True))
    return {'element_functions': list(functions), 'element_fields': [n for n in fields if n not in there]}


def natives_of(path, bindings, there):
    """{name: (type of the result, [types])} of the functions the engine of Season 3 has for its menus, from the tables of The Book.

    The server, the players' side and the menus can each have a function of 1 name with other values. bindings: which side a function
    belongs to, where that is known. there: the names that scripts of the menus can use, as the running game says."""
    side_of = {}
    with open(bindings, encoding='utf-8', newline='') as file:
        for row in csv.DictReader(file):
            side_of[row['name'], row['callback_va'].lower()] = row['vm_association'].casefold()
    rows = {}
    with open(path, encoding='utf-8', newline='') as file:
        for row in csv.DictReader(file):
            if row['name'] in there:
                side = side_of.get((row['name'], row['source_va'].lower()), '')
                place = 0 if re.search(r'\bui\b', side) else 3 if 'server' in side else 2 if 'client' in side else 1
                rows.setdefault(row['name'], []).append((place, row))
    out = {}
    for name, found in rows.items():
        row = min(found, key=lambda r: r[0])[1]
        out[name] = row['returns'], [p.strip().split(' ')[0] for p in row['parameters'].split(',')] if row['parameters'] else []
    return out


def engine_values(scripts):
    """Names in capitals that the scripts of Season 3 use and none of them makes: values of its engine, as UIE_CLICK."""
    used, made = set(), set()
    for text in scripts:
        text = re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"', ' ', text, flags=re.S)
        text = re.sub(r'\benum\s+\w+\s*\{[^}]*\}', ' ', text)
        used.update(re.findall(r'(?<![.\w])[A-Z][A-Z0-9_]+\b', text))
        made.update(re.findall(r'(?<!global )\bconst\s+(?:\w+\s+)?([A-Z][A-Z0-9_]+)\s*=', text))
    return used - made

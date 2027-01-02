"""Our own edits to scripts and settings files of a game, kept without any text of that file.

An edit file names its source file, a hash of its content, words to replace everywhere, and places by token number. Comments
and spaces are not counted, so only a real difference in the source stops an edit. A line end is a token: scripts need it.
"""

import difflib
import hashlib
import re

SPACE = re.compile(r'//[^\n]*|/\*.*?\*/|\s+', re.S)
TOKEN = re.compile(SPACE.pattern + r'|\$?"(?:\\.|[^"\\\n])*"|[A-Za-z_]\w*|\d+(?:\.\d*)?(?:[eE][+-]?\d+)?\w*|<-|[=!<>+\-*/%]=|&&|\|\||\+\+|--|.', re.S)


def tokens(text):
    """[(token, start, end)] without comments and spaces; any number of line ends together is 1 token."""
    out, line = [], None
    for m in TOKEN.finditer(text):
        if SPACE.fullmatch(m[0]):
            if m[0].isspace() and '\n' in m[0]:
                line = m.start() + m[0].rindex('\n')
            continue
        if line is not None and out:
            out.append(('\n', line, line + 1))
        line = None
        out.append((m[0], m.start(), m.end()))
    return out


def digest(text):
    return hashlib.sha256('\0'.join(t for t, _, _ in tokens(text)).encode()).hexdigest()


def apply(text, edits, label='The source file'):
    """edits: {'source', 'sha256', 'words': {token: token}, 'edits': [[token number, count, text]]}, in ascending order."""
    text = text.replace('\r\n', '\n')
    if digest(text) != edits['sha256']:
        raise ValueError(f'{label} ({edits["source"]}) is a different version than the one these edits were made for')
    found, words = tokens(text), edits.get('words', {})
    out, at, done, word = [], 0, 0, False  # word: whether the text so far ends in a letter, digit or _

    def add(part):
        nonlocal word
        if part:
            out.append(' ' + part if word and re.match(r'\w', part) else part)
            word = bool(re.match(r'\w', part[-1]))

    for index, count, new in [*edits['edits'], [len(found), 0, '']]:
        for token, start, stop in found[done:index]:
            add(text[at:start])
            add(words.get(token, token))
            at = stop
        end = found[index][1] if index < len(found) else len(text)
        add(text[at:end])
        add(new)
        done, at = index + count, found[index + count - 1][2] if count else end
    return ''.join(out)


def asset_constants(scripts):
    """{name: asset} of the global constants in these scripts that name an asset."""
    return dict(m for text in scripts for m in re.findall(r'(?m)^[ \t]*global[ \t]+const[ \t]+(?:asset[ \t]+)?(\w+)[ \t]*=[ \t]*(\$"[^"\n]*")', text))


LITERAL = r'-?\d+(?:\.\d*)?|"[^"\n]*"|true|false'


def lacking_constants(scripts, target):
    """{name: value} of the global constants in these scripts that are a plain value and that no script of the target game declares."""
    found = dict(m for text in scripts for m in re.findall(
        rf'(?m)^[ \t]*global[ \t]+const[ \t]+(?:\w+[ \t]+)?(\w+)[ \t]*=[ \t]*({LITERAL})[ \t]*(?://.*|/\*.*)?\r?$', text))
    there = {name for text in target for name in re.findall(r'\bconst[ \t]+(?:[\w<>]+[ \t]+)?(\w+)[ \t]*=', text)}
    return {name: value for name, value in found.items() if name not in there}


def with_constants(text, constants):
    """The text with the asset in place of each constant that another script declares: the target game can have another
    asset under that name, and an asset that only a constant names would not come along."""
    found, out, at = tokens(text), '', 0
    own = {found[i + 1][0] for i, row in enumerate(found[:-1]) if row[0] == 'asset'}
    for i, row in enumerate(found):  # const NAME = or const TYPE NAME =
        if row[0] == 'const' and (name := next((found[n - 1][0] for n in range(i + 2, len(found)) if found[n][0] == '='), None)):
            own.add(name)
    for i, (token, start, end) in enumerate(found):
        if token in constants and token not in own and (not i or found[i - 1][0] != '.'):
            out, at = out + text[at:start] + constants[token], end
    return out + text[at:]


METHODS = {'HasPusherRootParent': 'HasPusherAncestor'}  # {method of Titanfall 2: the same one in Season 3}


def season3_methods(text):
    """The script with the lifetime of a projectile set through the function of Season 3, and with its names of methods.

    In Titanfall 2 the lifetime is a key of the projectile. Season 3 has no such key: it takes the value and does nothing with it,
    and a script that reads it ends the session.
    """
    text = re.sub(r'(?<=\.)(?:' + '|'.join(METHODS) + r')(?=[ \t]*\()', lambda m: METHODS[m[0]], text)
    number = lambda value: value + '.0' if value.isdigit() else value
    return re.sub(r'(?m)^([ \t]*\w+)\.kv\.lifetime[ \t]*=[ \t]*([^\n;]*?)(?=[ \t]*;?[ \t]*(?://[^\n]*)?$)',
                  lambda m: f'{m[1]}.SetProjectileLifetime( {number(m[2])} )', text)


def highlightable_props(text):
    """The script with each prop that gets a team made ready for highlights at its creation.

    In Titanfall 2 every entity can be highlighted at any time. Season 3 only takes the highlight of a sonar for a prop that was
    made ready when it was created; for any other the script stops, and a later call does not help.
    """
    def ready(m):
        name = re.escape(m['name'])
        if not re.search(rf'\bSetTeam\s*\(\s*{name}\b', text) or re.search(rf'\b{name}\.Highlight_Enable\b', text):
            return m[0]
        return f'{m[0]}\n{m["indent"]}{m["name"]}.Highlight_Enable()'
    return re.sub(r'(?m)^(?P<indent>[ \t]*)(?:entity[ \t]+)?(?P<name>\w+)[ \t]*=[ \t]*CreateProp(?:Dynamic|Script)\w*[ \t]*\([^\n]*\)[ \t]*(?=\n|//)', ready, text)


def difference(text, wanted, source):
    """The edit file that turns text into wanted. It holds only what is new in wanted, no text of the source file."""
    text, wanted = text.replace('\r\n', '\n'), wanted.replace('\r\n', '\n')
    old, new = tokens(text), tokens(wanted)
    edits = []
    match = difflib.SequenceMatcher(None, [t for t, _, _ in old], [t for t, _, _ in new], autojunk=False)
    for kind, a, b, c, d in match.get_opcodes():
        if kind != 'equal':
            edits.append([a, b - a, wanted[new[c][1]:new[d - 1][2]] if d > c else ''])
    made = {'source': source, 'sha256': digest(text), 'edits': edits}
    if digest(apply(text, made)) != digest(wanted):
        raise ValueError(f'{source}: the edits do not give the wanted text')
    return made


def guarded(text, name, lines):
    """The script with these lines at the start of a function. $1, $2 ... are the names of its parameters."""
    found = re.search(rf'(?m)^\S[^=;\n]*\bfunction\s+{re.escape(name)}\s*\(([^)]*)\)[^{{]*\{{[ \t]*\n', text)
    if not found:
        raise ValueError(f'has no function {name}')
    names = [p.partition('=')[0].split()[-1] for p in found[1].split(',') if p.strip()]
    body = ''.join(f'\t{line}\n' for line in lines)
    return text[: found.end()] + re.sub(r'\$(\d)', lambda m: names[int(m[1]) - 1], body) + '\n' + text[found.end():]


def replaced(text, words):
    """The script with these pieces replaced. A piece it does not have is an error."""
    for old, new in words.items():
        if old not in text:
            raise ValueError(f'does not have {old}')
        text = text.replace(old, new)
    return text

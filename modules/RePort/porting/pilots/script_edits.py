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
    out, at, done = '', 0, 0

    def add(part):
        nonlocal out
        out += ' ' * bool(re.search(r'\w\Z', out) and re.match(r'\w', part)) + part

    for index, count, new in [*edits['edits'], [len(found), 0, '']]:
        for token, start, stop in found[done:index]:
            add(text[at:start])
            add(words.get(token, token))
            at = stop
        end = found[index][1] if index < len(found) else len(text)
        add(text[at:end])
        add(new)
        done, at = index + count, found[index + count - 1][2] if count else end
    return out


def asset_constants(scripts):
    """{name: asset} of the global constants in these scripts that name an asset."""
    return dict(m for text in scripts for m in re.findall(r'(?m)^[ \t]*global[ \t]+const[ \t]+(?:asset[ \t]+)?(\w+)[ \t]*=[ \t]*(\$"[^"\n]*")', text))


def with_constants(text, constants):
    """The text with the asset in place of each constant that another script declares: the target game can have another
    asset under that name, and an asset that only a constant names would not come along."""
    found, out, at = tokens(text), '', 0
    own = {found[i + 1][0] for i, row in enumerate(found[:-1]) if row[0] in ('const', 'asset')}
    for i, (token, start, end) in enumerate(found):
        if token in constants and token not in own and (not i or found[i - 1][0] != '.'):
            out, at = out + text[at:start] + constants[token], end
    return out + text[at:]


METHODS = {'HasPusherRootParent': 'HasPusherAncestor'}  # {method of Titanfall 2: the same one in Season 3}


def season3_methods(text):
    """The script with the lifetime of a projectile set through the function of Season 3, and with its names of methods.

    """The script with the lifetime of a projectile set through the function of Season 3.

    In Titanfall 2 it is a key of the projectile. Season 3 has no such key: it takes the value and does nothing with it,
    and a script that reads it ends the session.
    """
    text = re.sub(r'(?<=\.)(?:' + '|'.join(METHODS) + r')(?=[ \t]*\()', lambda m: METHODS[m[0]], text)
    number = lambda value: value + '.0' if value.isdigit() else value
    return re.sub(r'(?m)^([ \t]*\w+)\.kv\.lifetime[ \t]*=[ \t]*([^\n;]*?)(?=[ \t]*;?[ \t]*(?://[^\n]*)?$)',
                  lambda m: f'{m[1]}.SetProjectileLifetime( {number(m[2])} )', text)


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

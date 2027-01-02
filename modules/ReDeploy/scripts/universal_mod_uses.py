"""What the files of one group of mods use that only mods of another group bring.

A pack of one game has to work with every pack of the other game off, so nothing may come out of this for 2 such packs. Read from
the files as they are built, not from what the mods say they need:

    scripts    a global of another mod, in the script sides where it is read
    #base      the settings file that another settings file is built on
    names      a settings file that a script or a settings file names, such as a weapon or an NPC type

What the game itself has too is no use of another mod, also when a mod brings its own version of it.
"""

import json
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402

COMMENT = re.compile(r'/\*.*?\*/|//[^\n]*', re.S)
TEXT = re.compile(r'"(?:[^"\\\n]|\\.)*"')
GLOBAL = re.compile(r'(?m)^[ \t]*global[ \t]+(?:(const|enum|struct|function|typedef)\b[ \t]*)?([^\n={(]*)')
WORD = re.compile(r'\b[A-Za-z_]\w*\b')
BASE = re.compile(r'(?im)^[ \t]*#base[ \t]+"([^"]+)"')
ROW = re.compile(r'(?m)^[ \t]*"?([A-Za-z_]\w*)"?[ \t]+"([A-Za-z_]\w*)"')
SCRIPTS, SETTINGS = ('.nut', '.gnut'), ('.txt',)
SCRIPT_ROOT, PAK_ROOT = 'scripts/vscripts/', 'scripts/'


def _read(path):
    return path.read_bytes().decode('utf-8', 'replace').replace('\r\n', '\n')


def _rest(path, root):
    """The path of a file below scripts/, as the game asks for it; None for other files."""
    rel = path.relative_to(root).as_posix().casefold().removeprefix('overrides/')
    return rel if rel.startswith(PAK_ROOT) else None


def defined(text):
    """The globals that a script without comments and texts defines."""
    out = set()
    for kind, rest in GLOBAL.findall(text):
        words = WORD.findall(rest)
        if words:
            out.add(words[0] if kind in ('enum', 'struct', 'function') else words[-1])
    return out


def callback_keys(rows, functions):
    """The settings that name a script function, learned from the rows {(key, value)} of the game's own files and its functions."""
    return {key.casefold() for key, value in rows if value in functions}


def paths(roots):
    """{path below scripts/: [files]} of the scripts and settings below these folders."""
    out = {}
    for root in map(Path, roots):
        for path in sorted((root / 'scripts').rglob('*')) + sorted((root / 'overrides/scripts').rglob('*')):
            if path.suffix.casefold() in SCRIPTS + SETTINGS and path.is_file() and (rel := _rest(path, root)) is not None:
                out.setdefault(rel, []).append(path)
    return out


def read(roots):
    """{'globals', 'words', 'files', 'bases', 'texts'}: what the files below these folders define and use."""
    return read_files(paths(roots))


def read_files(found):
    """read() for the files that paths() lists."""
    out = {'globals': set(), 'words': {}, 'files': set(), 'bases': {}, 'texts': {}, 'rows': {}}
    for rel, path in ((rel, path) for rel, files in found.items() for path in files):
        text = COMMENT.sub('', _read(path))
        texts = {t[1:-1].casefold() for t in TEXT.findall(text)}
        out['texts'].setdefault(rel, set()).update(texts)
        if rel.endswith(SETTINGS):
            out['files'].add(rel)
            out['rows'].setdefault(rel, set()).update(ROW.findall(text))
            out['bases'].setdefault(rel, set()).update(b.replace('\\', '/').casefold() for b in BASE.findall(text))
            continue
        bare = TEXT.sub('""', text)
        out['globals'] |= defined(bare)
        out['words'].setdefault(rel, set()).update(WORD.findall(bare))
    return out


def _stems(files):
    return {f.rsplit('/', 1)[-1].rsplit('.', 1)[0]: f for f in files}


def uses(groups, stock, shared=()):
    """[{'from', 'to', 'kind', 'file', 'names'}] for groups {name: [mod folders]}. stock: the folder with the game's own scripts folder.
    shared: the groups that are always there. What they have too is no use of another group."""
    return between({name: read(roots) for name, roots in groups.items()}, read([stock]), shared)


def between(found, own, shared=()):
    """uses() for what read() gives: found for each group, own for the game."""
    known, out = _stems(own['files']), []
    for name, one in found.items():
        mine = _stems(one['files'])
        for other, two in found.items():
            if other == name:
                continue
            there = [found[s] for s in shared if s not in (name, other)]
            theirs = two['globals'] - one['globals'] - own['globals'] - set().union(*(s['globals'] for s in there))
            also = {stem for s in there for stem in _stems(s['files'])}
            files = {stem: f for stem, f in _stems(two['files']).items() if stem not in mine and stem not in known and stem not in also}
            rows = [('scripts', f, words & theirs) for f, words in one['words'].items()]
            rows += [('#base', f, {b for b in bases if b.rsplit('/', 1)[-1].rsplit('.', 1)[0] in files}) for f, bases in one['bases'].items()]
            rows += [('names', f, {t for t in texts if t in files}) for f, texts in one['texts'].items()]
            out += [{'from': name, 'to': other, 'kind': kind, 'file': f, 'names': sorted(names)} for kind, f, names in rows if names]
    return out


def needs(bundled, parts):
    """{mod id: every mod it needs, also through others} for these ids."""
    entries = rut_paths.mod_entries(bundled)

    def of(ident):
        path = entries.get(ident)
        return json.loads(path.read_text(encoding='utf-8-sig')).get('needs', []) if path else []
    out = {}
    for part in parts:
        open_, seen = [part], set()
        while open_:
            for need in of(open_.pop()):
                if need not in seen:
                    seen.add(need)
                    open_.append(need)
        out[part] = seen
    return out

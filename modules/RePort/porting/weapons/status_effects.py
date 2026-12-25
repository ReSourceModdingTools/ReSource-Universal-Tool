"""Status effects of the source game in the list of the target game.

The place of a name in scripts/status_effect_types.txt is its number, and the engine keeps that in 7 bits. The list of the target
game is full, so a new name takes the row of one that nothing uses: a second row with the same name, or a name that no script,
no settings file and not the engine itself knows. Every other name keeps its number.
"""

from pathlib import Path
import re
import sys

import rut_paths

if str(rut_paths.ROOT / 'modules/ReDeploy/scripts') not in sys.path:
    sys.path.append(str(rut_paths.ROOT / 'modules/ReDeploy/scripts'))

import universal_mod_merge as texts  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402

FILE = 'scripts/status_effect_types.txt'
LIMIT = 1 << 7
COMMENT = re.compile(r'//[^\n]*|/\*.*?\*/', re.S)
ROW = re.compile(r'(?m)^([ \t]*)(\w+)')
NAMED = re.compile(r'\beStatusEffect\s*\.\s*(\w+)')


def named(text):
    """The status effects that a script names."""
    return set(NAMED.findall(text))


def engine_words(program):
    """Every name in the program file of the game: it looks some status effects up itself."""
    return {word.decode() for word in re.findall(rb'(?<=\0)\w{3,}(?=\0)', program)}


def used_names(folders, program):
    """Every name that the scripts and weapon settings in these folders and the engine know. Lists the game writes itself do not count."""
    out = engine_words(program)
    for folder in folders:
        for path in (Path(folder) / 'scripts/vscripts').rglob('*nut'):
            out |= named(COMMENT.sub('', path.read_bytes().decode('latin1')))
        for path in (Path(folder) / 'scripts/weapons').rglob('*.txt'):
            out |= set(re.findall(r'\w+', COMMENT.sub('', path.read_bytes().decode('latin1'))))
    return out


def changed_rows(text, other):
    """The rows of the list that another mod gave a new name."""
    pairs = zip(ROW.finditer(text), ROW.finditer(other))
    return {i for i, (ours, theirs) in enumerate(pairs) if ours[2] != theirs[2]}


def with_names(text, wanted, used, kept=()):
    """text with the wanted names. used(name): whether something of the game or a mod knows the name. kept: rows that another mod renames."""
    rows = list(ROW.finditer(text))
    have = [row[2] for row in rows]
    new = sorted(set(wanted) - set(have))
    room = LIMIT - len(have)
    free = [i for i, name in enumerate(have) if name in have[:i] and i not in kept]
    if len(new) > room + len(free):
        free += [i for i, name in enumerate(have) if i not in {*free, *kept} and name not in wanted and not used(name)]
    if len(new) > room + len(free):
        raise ValueError(f'The game has no room for the status effects {", ".join(new[room + len(free):])}')
    taken = dict(zip(free, new))
    for i in sorted(taken, reverse=True):
        text = text[:rows[i].start(2)] + taken[i] + text[rows[i].end(2):]
    if rest := new[len(taken):]:
        end = [*ROW.finditer(text)][-1].end()
        end = text.find('\n', end) if '\n' in text[end:] else len(text)
        text = text[:end] + ''.join(f'\n\t{name}' for name in rest) + text[end:]
    return text


def add(game, folder, also=()):
    """Bring the status effects that the scripts of a mod name into the list. also: names that only the scripts of other mods read."""
    game, folder = Path(game), Path(folder)
    wanted = set(also)
    for path in folder.rglob('*nut'):
        wanted |= named(COMMENT.sub('', path.read_bytes().decode('latin1')))
    text, encoding = texts.decode((game / 'platform' / FILE).read_bytes())
    if wanted <= {row[2] for row in ROW.finditer(text)}:
        return []
    others = [Path(mod['path']) for mod in redeploy.scan(game)['mods'] if mod['valid'] and mod['enabled'] and Path(mod['path']).name.casefold() != folder.name.casefold()]
    others = [place for other in others for place in (other, other / 'overrides')]
    lists = [texts.decode((place / FILE).read_bytes())[0] for place in others if (place / FILE).is_file()]
    kept = set().union(*(changed_rows(text, other) for other in lists))
    known = used_names([game / 'platform', *others], (game / 'r5apex.exe').read_bytes())
    new = with_names(text, wanted, known.__contains__, kept)
    path = folder / 'overrides' / FILE
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(texts.encode(new, encoding))
    return sorted(wanted - {row[2] for row in ROW.finditer(text)})

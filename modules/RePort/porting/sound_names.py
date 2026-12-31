"""New names for the sounds of a port that Season 3 uses for another sound, and the change of every place that says them.

A name of the source game becomes the tag of that game plus the name without its first letters, so it keeps its length and
can be changed inside a finished package. The names depend on the 2 games only: every port of a sound finds the same one.
"""

from bisect import bisect_left
from functools import lru_cache
import itertools
from pathlib import Path
import re
import string
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.append(str(HERE))

TEXTS = {'.nut', '.gnut', '.txt', '.set', '.res', '.menu', '.rson'}
QUOTED = re.compile(r'"([^"\r\n]+)"')
STEPS = re.compile(r'("?\bfootstep_type\b"?\s+")([^"\r\n]+)(")', re.I)
SCRIPTS = {'.nut', '.gnut'}
SCRIPT = re.compile(r'//[^\n]*|/\*.*?\*/|"((?:\\.|[^"\\\n])*)"|([A-Za-z_][\w.]*)|<-|[()\[\]{},;=\n]', re.S)
FUNCTION = re.compile(r'\bfunction\s+(\w+)\s*\(')
SETTING = re.compile(r'//[^\n]*|"([^"\n]*)"|[^\s"{}]+|[{}\n]')
WORDS = {'if', 'while', 'for', 'foreach', 'switch', 'return', 'in', 'case', 'expect', 'string', 'var'}
JOINED = re.compile(r'"([^"\r\n]+)"\s*\+')
BETWEEN = re.compile(r'"([^"\r\n]+)"[ \t]*\+[^"\r\n]+\+[ \t]*"([^"\r\n]+)"')


def event_key(name):
    """The spelling the engine looks an event up by."""
    return name.strip().replace('.', '_').casefold()


def renamed(name, tag):
    """As long as the old name: a package and an animation have no room for more."""
    return tag[:len(name)] + name[len(tag):]


def tags(tag):
    """The tag of the source game, then others of its length for a name that is taken."""
    yield tag
    for letters in itertools.product(string.ascii_lowercase + string.digits, repeat=len(tag)):
        yield ''.join(letters)


def new_names(source, taken, tag, families=None):
    """{event key: new name} for every source event. taken: event keys of the target.

    families: start of names that the engine completes itself -> its event keys. They get 1 common new start.
    """
    known = {event_key(name): name for name in source}
    used, out = {event_key(name) for name in taken} | set(known), {}
    order, starts = sorted(used), set()
    for start, keys in sorted((families or {}).items()):
        for tagged in tags(tag):
            new = renamed(start, tagged)
            first = event_key(new) + '_'
            at = bisect_left(order, first)
            if first not in starts and not (at < len(order) and order[at].startswith(first)):
                break
        else:
            raise ValueError(f'No new name is free for {start}')
        starts.add(first)
        out.update((key, new + known[key][len(start):]) for key in sorted(keys))
        used |= {event_key(out[key]) for key in keys}
    for key in sorted(known.keys() - out.keys()):
        name = next((new for t in tags(tag) if event_key(new := renamed(known[key], t)) not in used), None)
        if name is None:
            raise ValueError(f'No new name is free for {known[key]}')
        out[key] = name
        used.add(event_key(name))
    return out


# ---------------------------------------------------------------- texts
def _line(text):
    return ' '.join(text.split()).casefold()


def text_files(folders):
    for folder in map(Path, folders):
        for path in [folder] if folder.is_file() else sorted(folder.rglob('*')):
            if path.suffix.lower() in TEXTS and path.is_file():
                yield path


def _text(path):
    return path.read_bytes().decode('latin-1')


def quoted(path, text):
    """The names a text says in quotes, without the comments of a settings text."""
    if path.suffix.lower() not in SCRIPTS:
        text = re.sub(r'//[^\n]*', '', text)
    return QUOTED.findall(text)


def script_path(path):
    """The name of a text below the scripts folder of a game or mod, else its file name."""
    parts = [part.casefold() for part in Path(path).parts]
    return '/'.join(parts[len(parts) - parts[::-1].index('scripts') :]) if 'scripts' in parts else parts[-1]


def script_slots(text):
    """(start, end, slot, text) of every quoted text in a script, and (None, None, slot, variable) of every variable in a call.

    A slot is what the text is for: (function, place of the argument), or the variable that gets it, or None.
    """
    stack, word, target, indexed = [], '', None, False  # stack: [bracket, function or the target around it, place]
    for token in SCRIPT.finditer(text):
        kind = token[0][0]
        if token[2]:
            word = token[2].rsplit('.', 1)[-1]
        if kind == '"' or token[2] and word not in WORDS:
            slot = target and ('=', target)
            for bracket, owner, place in reversed(stack):
                if bracket == '(' and owner:
                    slot = owner, place
                if bracket != '[' and (bracket != '(' or owner):
                    break
            if kind == '"':
                yield token.start(), token.end(), slot, token[0][1:-1]
            elif slot and slot[0] != '=':
                yield None, None, slot, word
        elif kind in '([{':
            stack.append([kind, target if kind == '{' else '' if word in WORDS else word, 0])
            if kind == '{':
                target = None
        elif kind in ')]}':
            if stack:
                bracket, owner, _ = stack.pop()
                target = owner if bracket == '{' else target
        elif kind in '=<':
            target = stack[-1][1] if indexed and stack else word  # a value in a table: what the table is for
        elif kind == ',' and stack and stack[-1][0] == '(':
            stack[-1][2] += 1
        elif kind in ',;\n' and not (stack and stack[-1][0] in '(['):
            target = None
        indexed = kind == ']'


def setting_slots(text):
    """The same for a settings text. A slot is (block, key), or (block, '') for the key itself."""
    blocks, row, last = [''], [], ''
    for token in SETTING.finditer(text):
        kind = token[0][0]
        if token[0].startswith('//'):
            continue
        if kind in '{}\n':
            if kind == '{':
                blocks.append(row[0] if row else last)
            elif kind == '}' and len(blocks) > 1:
                blocks.pop()
            last, row = row[0] if row else last, []
            continue
        name = token[1] if kind == '"' else token[0]
        if kind == '"' and name:
            yield token.start(), token.end(), (blocks[-1], row[0] if row else ''), name
        row.append(name.casefold().rstrip(':'))


def slots(path, text):
    return (script_slots if path.suffix.lower() in SCRIPTS else setting_slots)(text)


class Texts:
    """The lines and quoted names in the scripts and settings of 1 game."""

    def __init__(self, folders=()):
        self.lines, self.names, self.files = set(), set(), set()
        self.slots, self.uses = {}, {}  # slot -> event keys in it, variable -> the slots it is given to
        self.quoted, self.stems, self.functions = {}, {}, {}  # file -> its names, file name -> files, function -> files
        self.read(text_files(folders))

    def add(self, parts):
        """Take in what other texts have (vars() of them), as if their files were read now."""
        for name, part in parts.items():
            mine = getattr(self, name)
            if isinstance(part, set):
                mine |= part
            elif name == 'quoted':
                mine.update(part)
            else:
                for key, values in part.items():
                    if key in mine:
                        mine[key] |= values
                    else:
                        mine[key] = values

    def read(self, paths):
        for path in paths:
            self.files.add(path.name.casefold())
            text = _text(path)
            file = script_path(path)
            self.quoted[file] = quoted(path, text)  # a loose file comes last and is the one the game reads
            self.stems.setdefault(path.name.casefold(), set()).add(file)
            if path.suffix.lower() in SCRIPTS:
                for name in FUNCTION.findall(text):
                    self.functions.setdefault(name, set()).add(file)
            self.lines.update(map(_line, text.split('\n')))
            for start, _, slot, name in slots(path, text):
                if start is None:
                    self.uses.setdefault(name, set()).add(slot)
                else:
                    key = event_key(name)
                    self.names.add(key)
                    self.slots.setdefault(slot, set()).add(key)


def _kept_texts(bound, make):
    """vars() of the Texts that make() gives, or what they were before."""
    from kept_sounds import kept

    return kept('sound-texts', [(__file__, 'Texts')], bound, lambda: vars(make()))


def _loose_texts(texts, folder):
    """Add the texts of a folder. Those of each folder in it are kept, so 1 changed file does not cost reading all again."""
    from kept_sounds import digest

    paths, groups = list(text_files([folder])), {}
    # Of 2 files with 1 name the last one counts, so those are read together.
    once = len({script_path(path) for path in paths}) == len(paths)
    for path in paths:
        groups.setdefault(once and path.parent, []).append(path)
    for group in groups.values():
        bound = [[path.name, script_path(path), digest(path.read_bytes())] for path in group]

        def make(group=group):
            found = Texts()
            found.read(group)
            return found

        texts.add(_kept_texts(bound, make))


class Sounds:
    """Whether a quoted text is a sound: most of what 1 of the games puts in that place are sounds. A place they never use may be 1.

    A variable is also for sounds when most places that it is given to are.
    """

    def __init__(self, events, games):
        self.events, self.games, self.known, self.fields = events, games, {}, None

    def _share(self, slot):
        there = [game.slots[slot] for game in self.games() if slot in game.slots]
        return any(2 * len(names & self.events) >= len(names) for names in there) if there else None

    def __call__(self, slot):
        if slot is None:
            return True
        if slot not in self.known:
            sound = self._share(slot)
            if not sound and slot[0] == '=':
                uses = [self._share(use) for use in set().union(*(game.uses.get(slot[1], ()) for game in self.games()))]
                uses = [use for use in uses if use is not None]
                sound = 2 * sum(uses) > len(uses) if uses else sound
            self.known[slot] = sound is not False
        return self.known[slot]

    def sure(self, slot):
        """Whether the games use this place, and for sounds."""
        return self._share(slot) is True

    def field(self, field, values):
        """The same for a field of the settings in a package. values: what the port puts there."""
        if field not in self.known:
            if self.fields is None:
                self.fields = {}
                for slot, names in (item for game in self.games() for item in game.slots.items()):
                    if slot:
                        self.fields.setdefault(slot[1], []).append(names)
            there = set().union(*self.fields.get(field, ())) or values
            self.known[field] = 2 * len(there & self.events) >= len(there)
        return self.known[field]


@lru_cache(maxsize=2)
def game_texts(root, loose):
    """Texts of a game: those in its archives and in its loose folder. Without loose it is a source game, which can have several folders."""
    from kept_sounds import stamp
    from port_sounds import _native
    import universal_tf2port as tf2port

    parts = [] if loose or root is None else tf2port.source_parts(root)
    folders = [loose] if loose else [p for part in parts for base in part.bases if (p := base / 'scripts').is_dir()]
    archives = sorted((Path(root) / 'vpk').glob('*_dir.vpk')) if loose else [a for part in parts for a in sorted(part.archives)]

    def packed():
        with rut_scratch.TemporaryDirectory() as work:
            _native(['export', *archives, '--match', '*scripts/*', '--out', work])
            return Texts([work])

    texts = Texts()
    if archives:
        texts.add(_kept_texts([stamp(rut_paths.HOST), *map(stamp, archives)], packed))
    for folder in folders:
        _loose_texts(texts, folder)
    return texts


class Origin:
    """Whether a name in a ported text means the sound of the source game or the one of Season 3."""

    def __init__(self, source, target):
        self.source, self.target = source, target

    @property
    def said(self):
        return self.source.names | self.target.names

    def of_name(self, name):
        """A name in a ported setting. It is Season 3's own only when the source game never says it."""
        key = event_key(name)
        return key in self.source.names or key not in self.target.names

    def of_lines(self, text, file):
        """judge(line number, name) for 1 text. A line of neither game was written for the port. A line of both goes with the
        lines around it when the file may be an edited one of Season 3, which has a file of that name."""
        lines = [_line(line) for line in text.split('\n')]
        votes = [(line in self.source.lines) - (line in self.target.lines) for line in lines]
        decided = [i for i, vote in enumerate(votes) if vote]

        def judge(at, name):
            if votes[at]:
                return votes[at] > 0
            if lines[at] not in self.source.lines:
                key = event_key(name)
                return key in self.source.names or key not in self.target.names
            return file.casefold() not in self.target.files or sum(votes[i] / abs(i - at) for i in decided) >= 0

        return judge


def save(path, data):
    """Replace a file. It may be a link to a file of someone else, so it is never written through."""
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    made = path.with_name(path.name + '.new')
    made.write_bytes(data)
    rut_scratch.replace(made, path)
    return path


def _places(path, text, is_sound):
    """(line number, start, end, name) of every quoted text that is a sound."""
    at, seen = 0, 0
    for start, end, slot, name in slots(path, text):
        if start is not None and is_sound(slot, name):
            at += text.count('\n', seen, start)
            seen = start
            yield at, start, end, name


def text_names(folders, known, origin, sounds):
    """({event key: whether it means the source game}, {footstep type}, [joined names]) in ported texts.

    origin is a function that returns the Origin: reading 2 games is only done for a name both have (known maps a key to that).
    """
    found, steps, joined = {}, set(), set()
    for path in text_files(folders):
        text, judge = _text(path), None
        for at, line in enumerate(text.split('\n')):
            for match in STEPS.finditer(line):
                judge = judge or origin().of_lines(text, path.name)
                if judge(at, match[2]):
                    steps.add(match[2])
            for start in JOINED.findall(line):
                if len(start) > 3 and start.endswith(('_', '.')) and any(k.startswith(event_key(start)) for k in known):
                    joined.add(start)
        for at, _, _, name in _places(path, text, lambda slot, name: (k := event_key(name)) in known and (not known[k] or sounds(slot))):
            key = event_key(name)
            if known[key]:
                judge = judge or origin().of_lines(text, path.name)
            found[key] = found.get(key, False) or not known[key] or judge(at, name)
    return found, steps, joined


def joined_names(folders, known):
    """({event key}, {start}) for the names that scripts put together from a start, a part of the running game and an end."""
    found, starts = set(), set()
    for path in text_files(folders):
        if path.suffix.lower() not in SCRIPTS:
            continue
        for start, end in BETWEEN.findall(re.sub(r'//[^\n]*', '', _text(path))):
            first, last = event_key(start), event_key(end)
            if len(first) > 3 and first.endswith('_') and last.startswith('_'):
                keys = {k for k in known if k.startswith(first) and k.endswith(last) and len(k) > len(first) + len(last)}
                if keys:
                    found |= keys
                    starts.add(start)
    return found, starts


def unknown(folders, known, said, sounds):
    """Names in a place both games only use for sounds, that are no event and that neither game says itself.

    said: what the games say. A port can extend a file of the target game, which keeps the words of that file."""
    found = {}
    for path in text_files(folders):
        sure = lambda slot, name: slot is not None and sounds.sure(slot) and event_key(name) not in known and event_key(name) not in said  # noqa: E731
        found.update((name, path.name) for *_, name in _places(path, _text(path), sure))
    return found


def rename_texts(folders, names, steps, origin, sounds, place=lambda path: path):
    """Say the new names in ported texts. names: {event key: new name}, steps: {footstep type: new one}. Returns what changed."""
    changed = {}
    for path in text_files(folders):
        text = _text(path)
        if not any(event_key(n) in names for n in QUOTED.findall(text)) and not (steps and STEPS.search(text)):
            continue
        judge, edits = origin().of_lines(text, path.name), []
        for at, start, end, name in _places(path, text, lambda slot, name: event_key(name) in names and sounds(slot)):
            if judge(at, name):
                edits.append((start, end, f'"{names[event_key(name)]}"'))
        for match in STEPS.finditer(text):
            new = steps.get(event_key(match[2]))
            if new and judge(text.count('\n', 0, match.start()), match[2]):
                edits.append((match.start(2), match.end(2), new))
        for start, end, new in sorted(edits, reverse=True):
            text = text[:start] + new + text[end:]
        if edits:
            changed[str(save(place(path), text.encode('latin-1')))] = len(edits)
    return changed


# ---------------------------------------------------------------- packages
class Package:
    """Pages, assets and settings values of an unpacked Season 3 package."""

    def __init__(self, data):
        self.data, self.walked = data, {}
        at = lambda form, offset: struct.unpack_from(form, data, offset)  # noqa: E731
        self.at = at
        if data[:6] != b'RPak\x08\x00' or at('<Q', 24) != at('<Q', 48) or at('<H', 80)[0]:
            raise ValueError('the package is compressed or a patch')
        names, streams, segments, pages, _ = at('<5H', 72)
        pointers, assets, refs, dependencies, externals, extern_bytes = at('<6I', 84)
        page_table = 128 + names + streams + segments * 16
        table = page_table + pages * 12 + pointers * 8
        start = table + assets * 80 + refs * 8 + dependencies * 4 + externals * 4 + extern_bytes + sum(at('<2I', 116))
        self.pages = []
        for i in range(pages):
            self.pages.append(start)
            start += at('<I', page_table + i * 12 + 8)[0]
        if start != len(data):
            raise ValueError('the pages do not end with the package')
        rows = [table + i * 80 for i in range(assets)]
        self.assets = [(bytes(at('<4s', row + 76)[0]).rstrip(b'\0').decode(), at('<Q', row)[0], row) for row in rows]

    def pointer(self, address):
        page, offset = self.at('<II', address)
        return self.pages[page] + offset

    def text(self, start):
        return self.data[start : self.data.find(b'\0', start)].decode('utf-8', 'replace')

    def sequences(self):
        """(guid, start, end) of the bytes of every animation, to the end of its page."""
        ends = [*self.pages, len(self.data)]
        for kind, guid, row in self.assets:
            if kind == 'aseq':
                start = self.pointer(self.pointer(row + 16))
                yield guid, start, next(end for end in ends if end > start)

    def settings(self, layouts):
        """(guid, field, value, place) of every text in the settings assets."""
        for kind, guid, row in self.assets:
            if kind == 'stgs':
                header = self.pointer(row + 16)
                layout = layouts.get(self.at('<Q', header)[0])
                if layout is None:
                    raise ValueError(f'the layout of the settings 0x{guid:016x} is not known')
                values = self.pointer(header + 8)
                yield from ((guid, *found) for found in self._fields(layout, values, values))

    def _with_texts(self, layout):
        """The fields of a layout that are texts or hold some."""
        if id(layout) not in self.walked:  # kept with the layout, so that no other one gets its id
            self.walked[id(layout)] = layout, [
                field for field in layout['fields']
                if field['type'] == 'string' or field['type'].endswith('_array') and self._with_texts(field['layout'])]
        return self.walked[id(layout)][1]

    def _fields(self, layout, base, root):
        for field in self._with_texts(layout):
            place, kind = base + field['offset'], field['type']
            if kind == 'string':
                if self.at('<Q', place)[0]:
                    start = self.pointer(place)
                    yield field['name'], self.text(start), start
            elif kind.endswith('_array'):
                inner = field['layout']
                count = inner['array_count']
                if kind == 'dynamic_array':
                    count, offset = self.at('<Ii', place)
                    place = root + offset
                for i in range(count):
                    yield from self._fields(inner, place + i * inner['stride'], root)

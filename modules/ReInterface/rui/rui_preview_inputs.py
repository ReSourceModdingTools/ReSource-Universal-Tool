"""What the game feeds a RUI: argument names and values from its own scripts, menus and weapon settings.

A classic v39 RUI keeps no argument names, only each name's hash, type and position in the
name table, which gives its length. Scripts that set the argument name it. A widget that shows
nothing with its stored defaults waits for its script, so the preview takes the script's values;
what only a running match knows is searched for with the callback itself.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402


import csv
import hashlib
import math
import pickle
import re
import struct
import subprocess
from collections import Counter, defaultdict
from pathlib import Path
from tempfile import NamedTemporaryFile, gettempdir

from rui_image_layer import asset_path_guid
from rui_script import SCENE_GROUPS

_COMMENT = re.compile(r'"(?:\\.|[^"\\\n])*"|//[^\n]*|/\*.*?\*/', re.S)
_CALL = re.compile(r'\b\w*Rui(?:Set|Track|\w*Arg)(\w*)\s*\(')
_ASSIGN = re.compile(r'(?:^|[;{}\n])[ \t]*(?:(?:global|const|local|\w+)[ \t]+)*([\w.]+)[ \t]*=(?!=)[ \t]*([^\n;]+)')
_CONSTANT = re.compile(r'\bconst\s+(?:\w+\s+)?(\w+)\s*=\s*([^\n;]+)')
_ASSET = re.compile(r'\$"([^"]*)"')
_TEXT = re.compile(r'"((?:\\.|[^"\\])*)"')
_NUMBER = re.compile(r'[-+]?\s*(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?')
_VECTOR = re.compile(r'<([^<>]*)>')
_KEY_VALUE = re.compile(r'//[^\n]*|"((?:\\.|[^"\\])*)"|([{}])|\[[^\]\n]*\]|([^\s{}"]+)')
_WIDGET = re.compile(r'ui/(\w+)\.rpak', re.I)
_FUNCTION = re.compile(r'\bfunction\s+(\w+)\s*\(([^)]*)\)')
_CREATE = re.compile(r'\bRuiCreate\s*\(')
_GROUP = re.compile(r'\bRUI_DRAW_\w+')
_CACHE = 'rui-script-inputs-v2'
_IMAGE_CACHE = 'rui-game-images-v1'
_PALETTE_CACHE = 'rui-game-palette-v1'
_PALETTE = 'datatable/colorpalette_table.rpak'  # the name the engine loads


def _plain(text):
    """Script text without comments; strings and line breaks stay where they are."""
    return _COMMENT.sub(lambda m: m[0] if m[0].startswith('"') else re.sub(r'[^\n]', ' ', m[0]), text)


def _call_arguments(text, start):
    """Top-level arguments of the call whose bracket opens just before `start`."""
    depth, at, begin, out = 0, start, start, []
    while at < len(text):
        ch = text[at]
        if ch == '"':
            match = _TEXT.match(text, at)
            at = match.end() if match else len(text)
            continue
        if ch in '([{':
            depth += 1
        elif ch in ')]}':
            if not depth:
                out.append(text[begin:at].strip())
                return out
            depth -= 1
        elif ch == ',' and not depth:
            inside = _VECTOR.match(text, text.rfind('<', begin, at)) if '<' in text[begin:at] else None
            if not inside or inside.end() <= at:
                out.append(text[begin:at].strip())
                begin = at + 1
        at += 1
    return []


def _key_values(text):
    """Nested (key, value or children) rows of a menu or settings file."""
    root = []
    stack, key = [root], None
    for match in _KEY_VALUE.finditer(text):
        quoted, brace, bare = match.groups()
        if brace == '{':
            rows = []
            if key is not None:
                stack[-1].append((key, rows))
            stack.append(rows)
            key = None
        elif brace == '}':
            if len(stack) > 1:
                stack.pop()
            key = None
        else:
            word = quoted if quoted is not None else bare
            if word is None:
                continue
            if key is None:
                key = word
            else:
                stack[-1].append((key, word))
                key = None
            continue
    return root


def _walk(rows):
    yield rows
    for _, value in rows:
        if isinstance(value, list):
            yield from _walk(value)


def _read(path):
    return path.read_text(encoding='utf-8', errors='replace')


class ScriptInputs:
    """Every RUI argument the game's scripts and menus set: [(widget or '', type, expression, file)] by name."""

    def __init__(self):
        self.sets = defaultdict(list)
        self.built = defaultdict(list)  # (text before a computed part, text after it) -> the same rows
        self.constants = {}
        self.settings = defaultdict(list)
        self.groups = defaultdict(set)  # widget -> the draw groups scripts create it in

    def add_script(self, path):
        text = _plain(_read(path))
        for name, value in _CONSTANT.findall(text):
            self.constants.setdefault(name, value.strip())
        calls = list(_CALL.finditer(text))
        if not calls:
            return
        assigned = defaultdict(list)
        for match in _ASSIGN.finditer(text):
            assigned[match[1]].append((match.start(1), match[2].strip()))

        def latest(name, before):
            rows = assigned.get(name, ())
            earlier = [value for at, value in rows if at < before]
            return earlier[-1] if earlier else rows[0][1] if rows and '.' in name else None

        for call in calls:
            arguments = _call_arguments(text, call.end())
            at = next((i for i, a in enumerate(arguments) if i and a.startswith('"')), None)
            if at is None:
                continue
            made = latest(arguments[0], call.start()) or ''
            widget = _WIDGET.search(made)
            if not widget:
                widget = next(
                    (w for word in re.findall(r'\w+', made) if (w := _WIDGET.search(self.constants.get(word, '')))),
                    None,
                )
            value = ', '.join(arguments[at + 1 :])
            if re.fullmatch(r'\w+', value) and (source := latest(value, call.start())):
                value = source
            row = (widget[1].lower() if widget else '', call[1], value, path.name)
            literal = _TEXT.fullmatch(arguments[at])
            if literal:
                self.sets[literal[1]].append(row)
            else:
                # A name with a computed part, such as "playerName" + index.
                pieces = _TEXT.findall(arguments[at])
                tail = pieces[-1] if len(pieces) > 1 and arguments[at].endswith('"') else ''
                self.built[pieces[0], tail].append(row)

    def add_groups(self, texts):
        """Follow the asset and the draw group of every RuiCreate back to what the scripts write for them."""
        functions = [
            [(m.start(), m[1], [p.split('=')[0].split()[-1] for p in m[2].split(',') if p.split('=')[0].split()])
             for m in _FUNCTION.finditer(text)]
            for text in texts
        ]
        assigned = [None] * len(texts)
        calls = {}

        def callers(name):
            if name not in calls:
                pattern = re.compile(rf'(?<!function )\b{name}\s*\(')
                calls[name] = [
                    (file, m.start(), _call_arguments(text, m.end()))
                    for file, text in enumerate(texts)
                    if name in text
                    for m in pattern.finditer(text)
                ]
            return calls[name]

        def follow(expression, file, at, seen):
            """Every expression that can stand here, with names replaced by what they hold."""
            if not re.fullmatch(r'[\w.]+', expression) or (expression, file, at) in seen:
                return {expression}
            seen = seen | {(expression, file, at)}
            if assigned[file] is None:
                assigned[file] = defaultdict(list)
                for m in _ASSIGN.finditer(texts[file]):
                    assigned[file][m[1]].append((m.start(1), m[2].strip()))
            begin, name, parameters = next((f for f in reversed(functions[file]) if f[0] < at), (0, '', []))
            local = [(where, value) for where, value in assigned[file][expression] if begin <= where < at]
            if local:
                return follow(local[-1][1], file, local[-1][0], seen)
            if expression in parameters:
                index = parameters.index(expression)
                return {
                    value
                    for where, start, arguments in callers(name)
                    if index < len(arguments)
                    for value in follow(arguments[index], where, start, seen)
                }
            if expression in self.constants:
                return follow(self.constants[expression], file, at, seen)
            return {expression}

        for file, text in enumerate(texts):
            for call in _CREATE.finditer(text):
                arguments = _call_arguments(text, call.end())
                if len(arguments) < 3:
                    continue
                groups = {g for value in follow(arguments[2], file, call.start(), frozenset()) for g in _GROUP.findall(value)}
                for value in follow(arguments[0], file, call.start(), frozenset()):
                    for widget in _WIDGET.findall(value):
                        self.groups[widget.lower()] |= groups

    def add_menu(self, path):
        for rows in _walk(_key_values(_read(path))):
            keys = {key.casefold(): value for key, value in rows}
            values = keys.get('ruiargs')
            if not isinstance(values, list):
                continue
            widget = _WIDGET.search(keys['rui']) if isinstance(keys.get('rui'), str) else None
            for name, value in values:
                if isinstance(value, str):
                    self.sets[name].append((widget[1].lower() if widget else '', 'Menu', value, path.name))

    def add_settings(self, path):
        for rows in _walk(_key_values(_read(path))):
            for key, value in rows:
                if isinstance(value, str) and value:
                    self.settings[key.casefold()].append(value)

    def names(self):
        return self.sets


def script_folders(source):
    """The game's `scripts` folders, its mods included, for a package inside that game."""
    import universal_mod_packs as packs
    from universal_redirect_evidence import script_folders as game_scripts

    for root in Path(source).resolve().parents:
        found = game_scripts([root])
        if found:
            home = found[0].parents[1]
            return [folder.parent for folder in found] + sorted(
                {p.resolve() for base in {root, home} for mod in packs.entries(base / 'mods').values() if (p := mod / 'scripts').is_dir()}
            )
    return []


_LOADED = {}


def _game_data(package, host, kind, read):
    """Text `read(folder, files)` gives for the packages beside one, kept on disk until any of them changes."""
    folder = Path(package).parent
    stamp = hashlib.sha256(kind.encode())
    try:
        files = sorted(folder.glob('*.rpak'))
        for path in files:
            stat = path.stat()
            stamp.update(f'{path}|{stat.st_mtime_ns}|{stat.st_size}\n'.encode())
    except OSError:
        return ''
    if not files or not host:
        return ''
    key = stamp.hexdigest()
    if key in _LOADED:
        return _LOADED[key]
    cache = Path(gettempdir()) / 'ReSource' / kind / f'{key}.txt'
    try:
        text = '' if cache.is_symlink() else cache.read_text(encoding='utf-8')
    except OSError:
        text = ''
    if not text:
        text = read(folder, files)
        if text:
            try:
                cache.parent.mkdir(parents=True, exist_ok=True)
                with NamedTemporaryFile('w', dir=cache.parent, delete=False, encoding='utf-8') as out:
                    out.write(text)
                rut_scratch.replace(out.name, cache, patience=2)
            except OSError:
                pass
    _LOADED[key] = text
    return text


def _run_host(host, *arguments):
    return subprocess.run(
        [str(host), *map(str, arguments)],
        capture_output=True,
        text=True,
        encoding='utf-8',
        errors='replace',
        stdin=subprocess.DEVNULL,
        creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
    )


def game_images(package, host):
    """Hashes of the images the UI atlases beside a package hold, or None if unread."""

    def read(folder, _):
        ran = _run_host(host, 'rui-images', folder)
        # A host without the command prints its help.
        return ran.stdout if ran.returncode == 0 and ran.stdout.replace('\n', '').isdigit() else ''

    return {int(line) for line in _game_data(package, host, _IMAGE_CACHE, read).split()} or None


def game_palette(package, host):
    """The game's colour rows as linear RGB, as callbacks get them from the engine, or None if it ships no table."""

    def read(_, files):
        # The engine opens this table from the packages it loads for every map.
        for path in files:
            if not path.stem.startswith('common'):
                continue
            with rut_scratch.TemporaryDirectory() as folder:
                out = Path(folder) / 'palette'
                guid = f'{asset_path_guid(_PALETTE):016x}'
                _run_host(host, 'export', path, '--guid', guid, '--out', out, '--no-auto-dependencies')
                if table := next(out.rglob('*.csv'), None):
                    return table.read_text(encoding='utf-8-sig')
        return ''

    colours = []
    for row in csv.reader(_game_data(package, host, _PALETTE_CACHE, read).splitlines()[1:]):
        # The name, then the colours for normal sight and each accessibility setting.
        parts = [_number(part) for part in row[1].strip('<> ').split(',')] if len(row) > 1 else []
        if len(parts) != 3 or None in parts:
            return None
        colours.append(
            tuple(c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4 for c in (part / 255 for part in parts))
        )
    return colours or None


def _shipped(name, images):
    """Whether the game draws this image; an unknown name draws its "missing" image instead."""
    if images is None:
        return True
    guid = int(name, 16) if re.fullmatch(r'0x[0-9a-fA-F]+', name) else asset_path_guid(name.replace('\\', '/'))
    return (guid >> 32 ^ guid) & 0xFFFFFFFF in images


def script_inputs(source):
    """Read once per game and kept on disk until one of its files changes."""
    folders = script_folders(source)
    files = []
    for folder in folders:
        for sub, kinds, add in (
            ('vscripts', ('.nut', '.gnut'), 'add_script'),
            ('resource', ('.menu', '.res'), 'add_menu'),
            ('weapons', ('.txt',), 'add_settings'),
        ):
            for path in sorted((folder / sub).rglob('*')):
                if path.suffix.lower() in kinds and path.is_file():
                    files.append((path, add))
    if not files:
        return ScriptInputs()
    stamp = hashlib.sha256()
    for path, _ in files:
        stat = path.stat()
        stamp.update(f'{path}|{stat.st_mtime_ns}|{stat.st_size}\n'.encode())
    key = stamp.hexdigest()
    if key in _LOADED:
        return _LOADED[key]
    cache = Path(gettempdir()) / 'ReSource' / _CACHE / f'{key}.pickle'
    index = None
    try:
        if not cache.is_symlink():
            index = pickle.loads(cache.read_bytes())
    except (OSError, pickle.PickleError, EOFError, AttributeError):
        pass
    if index is None:
        index = ScriptInputs()
        scripts = [path for path, add in files if add == 'add_script']
        texts = [_plain(_read(path)) for path in scripts]
        for text in texts:  # constants first: a file may use one that another declares
            for name, value in _CONSTANT.findall(text):
                index.constants.setdefault(name, value.strip())
        for path, add in files:
            getattr(index, add)(path)
        index.add_groups(texts)
        try:
            cache.parent.mkdir(parents=True, exist_ok=True)
            with NamedTemporaryFile(dir=cache.parent, delete=False) as out:
                pickle.dump(index, out)
            rut_scratch.replace(out.name, cache, patience=2)
        except OSError:
            pass
    _LOADED[key] = index
    return index


def in_scene(manifest, index):
    """True when every place the game's scripts create this RUI in is part of the HDR scene."""
    groups = index.groups.get(str(manifest.get('name', '')).lower())
    return bool(groups) and groups <= SCENE_GROUPS


def argument_names(manifest, index):
    """{instance offset: name}: the names whose hash and length are the argument's own."""
    from rui_argument_hash import argument_hash

    names = {}
    known = index.sets
    retail = manifest.get('native_version') == 30
    for cluster in manifest.get('argument_clusters', ()):
        rows = manifest['argument_descriptors'][cluster['first'] : cluster['first'] + cluster['count']]
        rows = sorted((r for r in rows if r.get('kind') and r.get('hash')), key=lambda r: r.get('name_offset', 0))

        def fits(name, row):
            try:
                value = argument_hash(name, row.get('flags', 0), cluster['multiplier'], cluster['addend'], retail)
            except UnicodeEncodeError:
                return False
            return value >> 4 & 0xFFFF == int(row['hash'], 16)

        for at, row in enumerate(rows):
            if row.get('name'):
                names[row['offset']] = row['name']
                continue
            following = next(
                (r['name_offset'] for r in rows[at + 1 :] if r.get('name_offset', 0) > row.get('name_offset', 0)), None
            )
            length = following - row['name_offset'] - 1 if following else None
            found = [name for name in known if length in (None, len(name)) and fits(name, row)]
            if not found and length:
                # Numbered names: the length says how many digits the computed part has.
                for head, tail in index.built:
                    digits = length - len(head) - len(tail)
                    if 0 < digits < 3:
                        found += [
                            name for n in range(10**digits) if fits(name := f'{head}{n:0{digits}d}{tail}', row)
                        ]
            found = sorted(set(found), key=lambda name: not _agrees(row, known.get(name, ())))
            if len(found) == 1 or found and _agrees(row, known.get(found[0], ())) and not _agrees(
                row, known.get(found[1], ())
            ):
                names[row['offset']] = found[0]
    return names


def _agrees(row, sets):
    """Whether a script sets the name with this argument's type."""
    return any(kind.startswith(row.get('type') or '?') for _, kind, _, _ in sets)


def _number(text):
    match = _NUMBER.fullmatch(text.strip())
    return float(match[0].replace(' ', '')) if match else None


def _evaluate(expression, kind, index, created, depth=0):
    """The value a script expression states, or None when only the running game knows it."""
    text = expression.strip()
    if kind == 'Image' or kind == 'Asset':
        found = _ASSET.search(text)
        if found:
            return found[1] or None
    elif kind == 'String':
        found = _TEXT.search(text)
        if found and not text.startswith('$'):
            return found[1] or None
    elif kind == 'Bool':
        if text.lower() in ('true', 'false', '1', '0'):
            return text.lower() in ('true', '1')
    elif kind in ('Int', 'Float', 'GameTime'):
        clock = re.fullmatch(r'Time\(\s*\)(?:\s*([-+])\s*(.+))?', text)
        if clock:
            shift = _evaluate(clock[2], 'Float', index, created, depth + 1) if clock[2] else 0.0
            return None if shift is None else created + (shift if clock[1] != '-' else -shift)
        value = _number(text)
        if value is not None:
            return int(value) if kind == 'Int' else value
    elif kind in ('Color', 'Float2', 'Float3'):
        size = {'Color': 4, 'Float2': 2, 'Float3': 3}[kind]
        found = _VECTOR.search(text)
        parts = [_number(p) for p in (found[1].split(',') if found else text.replace(',', ' ').split())]
        if found and kind == 'Color' and len(parts) == 3:
            parts.append(_number(text[found.end() :].strip(' ,)')))
        if parts and None not in parts[: min(size, 3)]:
            parts = [1.0 if p is None else p for p in parts]
            if kind == 'Color' and len(parts) == 3:
                parts.append(1.0)
            if len(parts) == size:
                return parts
    if re.fullmatch(r'\w+', text) and text in index.constants and depth < len(index.constants):
        constant = index.constants[text]
        return _evaluate(constant, kind, index, created, depth + 1) if constant != text else None
    return None


def _settings_values(expression, index):
    """Values of the weapon setting an expression names, as weapon.GetWeaponSettingAsset( eWeaponVar.hud_icon )."""
    for word in re.findall(r'\w+', expression.lower()):
        parts = word.split('_')
        for at in range(len(parts) - 1):
            key = '_'.join(parts[at:])
            if key in index.settings:
                return index.settings[key]
    return []


def argument_values(row, name, widget, index, created, end):
    """Values to try for an argument, the most telling first: [(value, where it comes from)]."""
    kind, default = row.get('type'), row.get('default')
    out = []

    def add(value, origin):
        if value is not None and value != default and all(value != had or type(value) is not type(had) for had, _ in out):
            out.append((value, origin))

    sets = index.sets.get(name, ()) if name else ()
    own = [s for s in sets if s[0] == widget]
    # The scripts that open this widget speak for it; without them any script that uses the name does.
    timed = False
    if kind == 'String' and not own:
        # Another widget's words would mislead; the argument's own name says what goes here.
        add(name or 'Sample Text', '')
    for group in (own, sets):
        for _, setter, expression, file in group:
            timed |= setter == 'GameTime' or 'Time()' in expression.replace(' ', '')
            add(_evaluate(expression, kind, index, created), file)
        if out:
            break
    if kind in ('String', 'Image', 'Asset') and not out:
        for _, _, expression, _ in own or sets:
            for value in _settings_values(expression, index):
                add(value, 'weapon settings')
            if out:
                break
    if kind == 'Bool':
        add(not default, '')
    elif kind == 'GameTime' or kind == 'Float' and timed:
        add(created, '')
        add(end, '')
    elif kind == 'Float':
        add(0.5, '')
        add(1.0, '')
        add(0.0, '')
    elif kind == 'Int':
        add(1, '')
        add(0, '')
    elif kind == 'Color' and not (isinstance(default, list) and any(default[:3])):
        add([1.0] * 4, '')
    elif kind in ('Float2', 'Float3') and not (isinstance(default, list) and any(default)):
        add([1.0] * (2 if kind == 'Float2' else 3), '')
    elif kind == 'String':
        add(name or 'Sample Text', '')
    return out


# Words of each job type that name its style, its text or image, and its mask, by native version.
_JOB_WORDS = {
    39: {0: (3, 5, None), 1: (22, 3, 4), 2: (13, 3, None), 3: (13, 3, None), 4: (22, 3, 4), 5: (5, None, None)},
    30: {0: (2, 4, None), 1: (20, 2, 3), 2: (12, 2, None)},
}


def _drawn(manifest, frame, instance, strings, traced):
    """Jobs with something to show in this frame, their masks, and the shapes with a size."""
    if frame.get('hidden') or not frame.get('evaluated'):
        return set()
    styles = manifest.get('layout', {}).get('style_words', ())
    formats = _JOB_WORDS[manifest['native_version']]

    def number(offset, fallback):
        if offset + 4 > len(instance):
            return fallback
        value = struct.unpack_from('<f', instance, offset)[0]
        return value if math.isfinite(value) else fallback

    out = set()
    for index, job in enumerate(manifest.get('render_jobs', {}).get('jobs', ())):
        words, kind = job['words'], job['type']
        if kind not in formats:
            continue
        style_at, content_at, mask_at = formats[kind]
        if style_at < len(words) and (style := words[style_at] & 0xFF) < len(styles) and len(styles[style]) > 4:
            red, green, blue, opacity = styles[style][1:5]
            if number(opacity, 1.0) <= 0.0 or not any(number(at, 1.0) > 0.0 for at in (red, green, blue)):
                continue
        if content_at is not None and content_at < len(words):
            at = words[content_at]
            if kind == 0 and not (frame.get('text', {}).get(at) or strings.get(at) or at in traced[1]):
                continue
            if kind == 1 and not (frame.get('images', {}).get(at) or strings.get(at) or at in traced[0]):
                continue
        out.add(('job', index))
        if mask_at is not None and mask_at < len(words):
            at = words[mask_at]
            if frame.get('images', {}).get(at) or strings.get(at) or at in traced[0]:
                out.add(('mask', index))
    if out:
        out |= {
            ('size', at)
            for at, row in frame.get('geometry', {}).items()
            if 'size' not in row or all(side > 0.0 for side in row['size'])
        }
    return out


def _usual_image(index, images):
    """The picture scripts set most often, for an input no script fills."""
    used = Counter(
        found[1]
        for rows in index.sets.values()
        for _, setter, expression, _ in rows
        if setter == 'Image' and (found := _ASSET.search(expression)) and found[1] and _shipped(found[1], images)
    )
    return used.most_common(1)[0][0] if used else None


def _combinations(levels):
    """Rows {input: level}, level 0 being as stored, that between them hold every pair of two inputs' levels."""
    order = sorted(levels)
    missing = {
        (a, x, b, y)
        for place, a in enumerate(order)
        for b in order[place + 1 :]
        for x in range(levels[a])
        for y in range(levels[b])
    }
    waiting = sorted(missing, key=lambda pair: (-(pair[1] > 0) - (pair[3] > 0), pair))
    for pair in waiting:
        if pair not in missing:
            continue
        row = {pair[0]: pair[1], pair[2]: pair[3]}
        for at in order:
            if at not in row:
                held = list(row.items())
                row[at] = max(
                    range(levels[at]),
                    key=lambda level: sum(
                        ((at, level, b, y) if at < b else (b, y, at, level)) in missing for b, y in held
                    ),
                )
        cells = sorted(row.items())
        missing.difference_update((a, x, b, y) for place, (a, x) in enumerate(cells) for b, y in cells[place + 1 :])
        yield row


def _direct_inputs(manifest):
    """Instance words jobs read without the callback: style channels, text and images."""
    styles = manifest.get('layout', {}).get('style_words', ())
    formats = _JOB_WORDS[manifest['native_version']]
    out = set()
    for job in manifest.get('render_jobs', {}).get('jobs', ()):
        words = job['words']
        style_at, *content = formats.get(job['type'], (None,))
        out.update(words[at] for at in content if at is not None and at < len(words))
        if style_at is not None and style_at < len(words) and (style := words[style_at] & 0xFF) < len(styles):
            out.update(styles[style][1:5])
    return out


def preview_inputs(manifest, variant, traced, strings, given, index, names, times, numbers=(), meters=None, host=None):
    """The values that let a RUI show, found by running its own callback.

    `numbers` are the numbers the callback compares with, tried last as states, flags and amounts.
    `meters` {offset: number} fill counters and gauges that would read zero, when nothing is lost by it.

    `variant(values)` makes a live instance with these arguments set. Returns
    {'values': {offset: {'value', 'source'}}, 'hidden_by': [offsets], 'time': best instant}.
    """
    created, end = times[0], times[-1]
    samples = sorted({times[round((len(times) - 1) * part / 4)] for part in range(5)})
    step = min((b - a for a, b in zip(times, times[1:]) if b > a), default=None)
    rows = {r['offset']: r for r in manifest.get('argument_descriptors', ()) if r.get('kind') and r.get('type')}
    free = {at: row for at, row in rows.items() if str(at) not in given}
    widget = str(manifest.get('name', '')).lower()
    direct = _direct_inputs(manifest)
    tries = {at: argument_values(row, names.get(at), widget, index, created, end) for at, row in free.items()}
    pictures = (manifest.get('preview_bindings') or {}).get('image_dependencies') or []
    if any(row['type'] == 'Image' for row in free.values()):
        images = game_images(manifest.get('source', ''), host)
        pictures = [name for name in pictures if _shipped(name, images)]
        for at, row in free.items():
            if row['type'] == 'Image':
                tries[at] = [(name, origin) for name, origin in tries[at] if _shipped(name, images)]
        usual = pictures[0] if pictures else _usual_image(index, images)
        for at, row in free.items():
            if row['type'] == 'Image' and not row.get('default') and not tries[at] and usual:
                tries[at] = [(usual, '')]

    known = {}

    def look(values):
        sets = {**given, **{str(at): value for at, (value, _) in values.items()}}
        words = tuple((k, v) for k, v in sorted(sets.items()) if isinstance(v, str))
        if words not in known:
            known[words] = traced(sets)
        live = variant(sets)
        live.reads = set()
        held = {
            **strings,
            **{int(k): v for k, v in given.items() if str(k).isdigit() and isinstance(v, str)},
            **{at: value for at, (value, _) in values.items() if isinstance(value, str)},
        }
        shown = [_drawn(manifest, live.frame(at, None), live.instance, held, known[words]) for at in samples]
        return shown, live.reads

    def jobs(shown):
        return set().union(*shown)

    def gain(shown):
        drawn = jobs(shown)
        return sum(kind == 'job' for kind, _ in drawn), len(drawn)

    # Text, pictures and colours that stay empty until a script fills them.
    fills = {
        at: tries[at][0]
        for at, row in free.items()
        if row['type'] in ('String', 'Image', 'Asset', 'Color')
        and tries[at]
        and not (any(row['default']) if isinstance(row.get('default'), list) else row.get('default'))
    }
    chosen = {}
    shown, reads = look(chosen)
    found, further = look(fills) if fills else (shown, reads)
    if jobs(found) >= jobs(shown):
        chosen, shown, reads = dict(fills), found, further
    hidden_by = []
    if not jobs(shown):
        for states in ((), numbers):
            for at in tries:
                if states and (kind := {'Int': int, 'Float': float}.get(free[at]['type'])):
                    held = [value for value, _ in tries[at]]
                    tries[at] = tries[at] + [
                        (value, '') for value in states if type(value) is kind and value not in held
                    ]
            # Follow the callback: change one input it read, and go on from every change that made
            # it read further with what it read anew, until something draws.
            reached, frontier, best, tried = set(reads), [({}, reads | direct)], None, None
            while frontier and not best:
                following = []
                for values, fresh in frontier:
                    for at in sorted(fresh & free.keys() - values.keys()):
                        for candidate in tries[at]:
                            changed = {**values, at: candidate}
                            result, further = look({**fills, **changed})
                            if jobs(result):
                                if best is None or gain(result) > gain(best[1]):
                                    best = changed, result, further
                            elif further - reached:
                                following.append((changed, further - reached))
                                reached |= further
                frontier = following
                together = {at: len(tries[at]) + 1 for at in (reached | direct) & free.keys() if tries[at]}
                if best or together == tried:
                    continue
                # Inputs that only show something together, such as an opacity, its on switch and a time.
                tried = together
                for row in _combinations(together):
                    changed = {at: tries[at][level - 1] for at, level in row.items() if level}
                    result, further = look({**fills, **changed})
                    if jobs(result) and (best is None or gain(result) > gain(best[1])):
                        best = changed, result, further
                        if states:
                            break  # many more rows with these; the first that draws will do
                if best:
                    # Leave out what the picture does without.
                    for at in sorted(best[0]):
                        rest = {k: v for k, v in best[0].items() if k != at}
                        result, further = look({**fills, **rest})
                        if jobs(result) >= jobs(best[1]):
                            best = rest, result, further
            if best or not numbers:
                break
        if best:
            hidden_by = [
                at for at in sorted(best[0]) if not jobs(look({**fills, **{k: v for k, v in best[0].items() if k != at}})[0])
            ] or sorted(best[0])
            chosen, shown, reads = {**fills, **best[0]}, best[1], best[2]
            # The rest of a gauge or tint that the stored zeros keep invisible.
            pending = True
            while pending:
                pending = False
                for at in sorted((reads | direct) & free.keys() - chosen.keys()):
                    default = free[at].get('default')
                    if free[at]['type'] not in ('Float', 'Float2', 'Float3') or (
                        any(default) if isinstance(default, list) else default
                    ):
                        continue
                    for candidate in tries[at]:
                        result, further = look({**chosen, at: candidate})
                        if jobs(result) > jobs(shown):
                            chosen, shown, reads, pending = {**chosen, at: candidate}, result, further, True
                            break
    # Keep only what the picture needs.
    for at in sorted(chosen.keys() - set(hidden_by)):
        rest = {k: v for k, v in chosen.items() if k != at}
        result, further = look(rest)
        if jobs(result) >= jobs(shown):
            chosen, shown = rest, result
    usable = {
        at: (bool(value) if free[at]['type'] == 'Bool' else value, 'sample')
        for at, value in (meters or {}).items()
        if at in free and at not in chosen and not free[at].get('default')
    }
    # All at once, else one by one: a sample that takes something away is left out.
    for group in [usable, *({at: value} for at, value in usable.items())] if usable else ():
        result, _ = look({**chosen, **group})
        if jobs(result) >= jobs(shown):
            chosen, shown = {**chosen, **group}, result
            if group is usable:
                break
    counts = [len(drawn) for drawn in shown]
    fullest = [at for at, count in zip(samples, counts) if count == max(counts)] if any(counts) else [created]
    if len(fullest) > 1 and step:
        # An intro can start off the screen or at no size, so open where the least is moving.
        live = variant({**given, **{str(at): value for at, (value, _) in chosen.items()}})

        def moving(at):
            before, after = (live.frame(when, None) for when in (at, at + step))
            return sum(
                value != (after.get(kind) or {}).get(key)
                for kind in ('scalars', 'words', 'geometry')
                for key, value in (before.get(kind) or {}).items()
            )

        fullest.sort(key=moving)  # stable: the earliest of equals stays first
    return {
        'values': {at: {'value': value, 'source': origin} for at, (value, origin) in sorted(chosen.items())},
        'hidden_by': hidden_by,
        'time': fullest[0],
        'drawn': sorted({at for kind, at in jobs(shown) if kind == 'job'}),
    }

"""Every picture that the texts and the widgets of mods use, against what the mods, and the game they are in, hold.

A picture is used by a script, a setting or a menu file, by a default value of a widget, or by the program of a widget. Each name is
looked up by its hash, so a picture of the game counts although the game leaves the names out. The game is only read.
"""

import argparse
import bisect
import json
import re
import struct
import sys
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402

rut_paths.bootstrap()
for place in ('modules/RePort/porting', 'modules/ReInterface/rui', 'modules/ReDeploy/scripts', 'app/scripts'):
    if str(rut_paths.ROOT / place) not in sys.path:
        sys.path.append(str(rut_paths.ROOT / place))
import atlas_names  # noqa: E402
import package_listings  # noqa: E402
import port_check  # noqa: E402
import rui_adapter  # noqa: E402
import universal_mod_merge as texts  # noqa: E402
import universal_script_names as script_names  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from resource_model.concurrency import ProgramPool  # noqa: E402
from rui_retail_converter import sprite_hash  # noqa: E402
from rui_unpack import open_native_package  # noqa: E402
from weapons import lacking, material_twins  # noqa: E402

CODE = ('.nut', '.gnut')
MENUS = ('vgui',)  # the folder of materials that the engine puts before the name of a menu file's picture
COMMENT = re.compile(r'("(?:\\.|[^"\\\n])*")|//[^\n]*|/\*.*?\*/', re.S)
LITERAL = re.compile(r'(?P<before>\+\s*)?(?P<asset>\$)?"(?P<text>(?:\\.|[^"\\\n])*)"(?P<after>\s*\+)?')
WORDS = re.compile(r'[\w$.-]+(?:/[\w .$-]*[\w$-])+')
KEY = re.compile(r'\s*"?([\w.]+)"?\s+"')  # the key of a row of a settings or menu file
INLINE = re.compile(r'%\$([^%\s]+)%')  # a picture inside a text that is shown
IN_FILE = re.compile(rb'[%A-Za-z0-9_][\x20-\x7e]{2,250}/[\x20-\x7e]{1,250}')
LEA = re.compile(rb'[\x48\x4c]\x8d[\x05\x0d\x15\x1d\x25\x2d\x35\x3d]')
LEA_R10 = b'\x4c\x8d\x15'  # how an export of an adapter begins: its record


def plain_texts(folder):
    """{path below the mod folder: text} of every file that is a text, whatever its ending."""
    found = {}
    for path in sorted(Path(folder).rglob('*')):
        if path.is_file():
            with path.open('rb') as stream:
                start = stream.read(4096)
            if start and (b'\0' not in start or start[:2] in (b'\xff\xfe', b'\xfe\xff')):
                found[path.relative_to(folder).as_posix()] = texts.decode(path.read_bytes())[0]
    return found


def names_in(route, text):
    """[(name, line, what it is)]: 'asset', 'text' of a script, 'value' of another file, or 'parts' when a script puts the name together."""
    found = [(m[1], text.count('\n', 0, m.start()) + 1, 'value') for m in INLINE.finditer(text)]
    if not route.endswith(CODE):
        return found + [(m[0], text.count('\n', 0, m.start()) + 1, 'value') for m in WORDS.finditer(text)]
    text = COMMENT.sub(lambda m: m[1] or '\n' * m[0].count('\n'), text)
    for m in LITERAL.finditer(text):
        if '/' in m['text'] and not INLINE.search(m['text']):
            kind = 'parts' if m['before'] or m['after'] or '%' in m['text'] else 'asset' if m['asset'] else 'text'
            found.append((m['text'], text.count('\n', 0, m.start()) + 1, kind))
    return found


class Program:
    """A callback library: which texts the code behind an export uses."""

    def __init__(self, path):
        self.data = data = Path(path).read_bytes()
        pe = struct.unpack_from('<I', data, 60)[0]
        count, size = struct.unpack_from('<H', data, pe + 6)[0], struct.unpack_from('<H', data, pe + 20)[0]
        self.sections = [struct.unpack_from('<4I', data, pe + 24 + size + 40 * i + 8) for i in range(count)]
        exports = struct.unpack_from('<I', data, pe + 24 + 112)[0]
        at, size = struct.unpack_from('<2I', data, pe + 24 + 112 + 24)
        self.functions = sorted(struct.unpack_from('<2I', data, self.file(at) + 12 * i) for i in range(size // 12)) if size else []
        self.exports = self._exports(exports) if exports else {}

    def file(self, rva):
        return rui_adapter._rva_to_file(self.data, self.sections, rva)

    def text(self, at):
        return self.data[at:self.data.index(0, at)].decode('utf-8', 'replace')

    def _exports(self, rva):
        at = self.file(rva)
        count, functions, names, ordinals = struct.unpack_from('<4I', self.data, at + 24)
        rows = {}
        for i in range(count):
            name = self.text(self.file(struct.unpack_from('<I', self.data, self.file(names) + 4 * i)[0]))
            ordinal = struct.unpack_from('<H', self.data, self.file(ordinals) + 2 * i)[0]
            rows[name] = struct.unpack_from('<I', self.data, self.file(functions) + 4 * ordinal)[0]
        return rows

    def adapted(self, name):
        """(module, export, {image key it gives another picture}) that an export of an adapter calls, or None."""
        rva = self.exports[name]
        at = self.file(rva)
        if self.data[at:at + 3] != LEA_R10:
            return None
        record = rva + 7 + struct.unpack_from('<i', self.data, at + 3)[0]
        words = struct.unpack_from('<17I', self.data, self.file(record))
        place = lambda value: self.file((record + value) & 0xffffffff)  # noqa: E731
        start = end = place(words[1])
        while self.data[end:end + 2] != b'\0\0':
            end += 2
        other = {struct.unpack_from('<Q', self.data, place(words[12]) + 16 * i)[0] for i in range(words[11])} if words[11] else set()
        return self.data[start:end].decode('utf-16-le'), self.text(place(words[2])), other

    def texts(self, name):
        found, seen, todo = set(), set(), [self.exports[name]]
        while todo:
            rva = todo.pop()
            if rva in seen:
                continue
            seen.add(rva)
            row = bisect.bisect_right(self.functions, (rva, 1 << 40)) - 1
            known = row >= 0 and self.functions[row][0] <= rva < self.functions[row][1]
            at = self.file(rva)
            code = self.data[at:at + (self.functions[row][1] - rva if known else 64)]
            for m in LEA.finditer(code[:-4]):
                if m.end() + 4 <= len(code):
                    try:
                        text = self.file(rva + m.end() + 4 + struct.unpack_from('<i', code, m.end())[0])
                    except ValueError:
                        continue
                    if (word := re.match(rb'[\x20-\x7e]{4,250}\0', self.data[text:text + 251])) and b'/' in word[0]:
                        found.add(word[0][:-1].decode())
            for m in re.finditer(rb'[\xe8\xe9]', code[:-4]):
                target = rva + m.end() + 4 + struct.unpack_from('<i', code, m.end())[0]
                near = bisect.bisect_left(self.functions, (target, 0))
                if near < len(self.functions) and self.functions[near][0] == target:
                    todo.append(target)
        return found


def program_pictures(library, widgets=None):
    """({name: widgets}, [what could not be followed]) of the pictures that the programs of these widgets ask for."""
    programs, found, faults = {}, defaultdict(set), []
    program = Program(library)
    for export in sorted(program.exports):
        widget = export.removesuffix('__hidden')
        if widgets is not None and widget not in widgets:
            continue
        home, name, other = program, export, set()
        if row := program.adapted(export):
            module, name, other = row
            path = Path(library).parent / module
            if module not in programs:
                programs[module] = Program(path) if path.is_file() else None
            home = programs[module]
            if home is None or name not in home.exports:
                if not name.endswith('__hidden'):
                    faults.append(f'{widget}: its program {name} in {module} is not there')
                continue
        for text in home.texts(name):
            if rui_adapter.image_key(text) not in other:
                found[text].add(widget)
    return found, faults


def _in_package(package, decoder):
    """The names in the widgets of a package: their default values are texts of it. Pictures of its own atlases are names too, and there."""
    with open_native_package(Path(package), decoder) as (pak, _):
        data = bytes(pak.data)
        return sorted({name for m in IN_FILE.finditer(data) for name in (INLINE.findall(m[0].decode()) or [m[0].decode()] if data[m.end():m.end() + 1] == b'\0' else ())})


class Pictures:
    """The pictures of packages by their hash."""

    def __init__(self, host, packages, unread):
        self.owners, self.named = defaultdict(set), set()

        def read(package):
            return [[hash_, name] for atlas in atlas_names.atlases(package, host) for hash_, name in atlas['names'].items()]

        def rows(package):
            try:
                return package_listings.remembered(host, package, 'pictures', read)
            except (ValueError, OSError, RuntimeError) as error:
                unread.append(f'{Path(package).name}: its pictures: {error}')
                return []

        with ProgramPool(name='pictures') as pool:
            for package, found in zip(packages, pool.map(rows, packages)):
                for hash_, name in found:
                    self.owners[hash_].add(str(package))
                    if name:
                        self.named.add(name)

    def of(self, name):
        return self.owners.get(int(sprite_hash(name), 16), ())


def check(game, built=(), tools=None):
    """{missing, some_maps, composed, game_lacks, unread, used}: the pictures that the mods of a game folder use.

    missing: neither the mods nor the game have it. some_maps: only packages that the game does not always load have it, see only_in.
    composed: a script puts the name together from parts, so only a running game knows it. game_lacks: the game's own texts say the
    same name and do not have it. renamed: a mod has it with its own folder before the name, so the use must go through a table of the mod.
    unsure: a text of a script that looks like a picture's name and can be something else.
    built: folders that have the mods folder with the built mods in them, to check instead of the installed ones; those stay as what they can use."""
    tools = tools or tf2port.Tools()
    installed = port_check.Installed(tools, game, built)
    if built and not installed.mods:
        raise ValueError('No mod that is on in ' + ', '.join(map(str, built)))
    there = port_check.Installed(tools, game) if built else None
    checked = {mod['id'] for mod in installed.mods}
    others = [row for row in there.assets if there.paks[str(row['package'])] not in checked] if there else []
    rows = [*installed.stock, *installed.assets, *others]
    unread = list(installed.unread)
    platform = Path(installed.game) / tf2port.redeploy.PAKS_DIR / port_check.PLATFORM
    always = {str(p) for p in package_listings.opened(platform, *lacking.ALWAYS)}
    stock = {str(row['package']) for row in installed.stock}
    pictures = Pictures(tools.host, sorted({str(row['package']) for row in rows if row['type'] == 'uimg'}), unread)
    have = lacking.Have((tf2port.guid_key(row['guid']) for row in rows if row.get('guid')), (), (), (),
                        (row['name'] for row in rows if row['type'] == 'matl' and row['name']), (row['name'] for row in rows if row['type'] == 'efct' and row['name']))
    contents = {mod['id']: plain_texts(mod['path']) for mod in installed.mods}
    asked = [(mod, name, route, line, kind) for mod, files in contents.items() for route, text in files.items() for name, line, kind in names_in(route, text)]
    widgets = defaultdict(set)
    for row in installed.assets:
        if row['type'] in ('ui', 'rui'):
            widgets[str(row['package'])].add(Path(row['name'] or '').stem)
    for package, names in sorted(widgets.items()):
        mod = installed.paks[package]
        try:
            read = package_listings.remembered(tools.host, package, 'widget-names', lambda path: _in_package(path, tools.host))
            asked += [(mod, name, Path(package).name, 'default value', 'value') for name in read]
        except (ValueError, OSError, RuntimeError) as error:
            unread.append(f'{Path(package).name}: its widgets: {error}')
        library = Path(package).with_suffix('.dll')
        if library.is_file():
            try:
                found, lost = program_pictures(library, names)
                unread += [f'{library.name}: {fault}' for fault in lost]
                asked += [(mod, name, library.name, f'program of {widget}', 'value') for name, by in found.items() for widget in sorted(by)]
            except (ValueError, OSError, struct.error) as error:
                unread.append(f'{library.name}: {error}')
    asked = [row for row in asked if row[1].isascii()]  # an asset can have no other name
    # What a picture's name looks like comes from those that are there: their folders and endings. A menu file names materials.
    plain = lambda name: name.replace('\\', '/').casefold()  # noqa: E731
    shown = [row['name'] for row in rows if row['type'] == 'matl' and row['name'] and row['name'].removeprefix('material/').split('/')[0] in MENUS]
    full = {*pictures.named, *(material_twins.base(name) for name in shown)} - {None}
    tails = {}
    for name in sorted(full):
        parts = plain(name).split('/')
        for i in range(1, len(parts) - 1):
            tails.setdefault('/'.join(parts[i:]), name)
    known = {plain(name) for name in (*full, *(tail for tail in tails if tail.count('/') > 1), *{row[1] for row in asked if pictures.of(row[1])})}
    folders, parents, endings = {name.split('/')[0] for name in known if '/' in name}, {name.rpartition('/')[0] for name in known}, {Path(name).suffix for name in known}
    mixed = {plain(name).split('/')[0] for _, name, _, _, kind in asked if kind in ('asset', 'value') and Path(plain(name)).suffix not in endings}

    split = {}

    def lines_of(mod, route):
        if (mod, route) not in split:
            split[mod, route] = contents[mod].get(route, '').split('\n')
        return split[mod, route]

    def line_in(rows, line):
        return bool(rows) and line <= len(rows)

    def picture(name, kind):
        name = plain(name)
        first = name.split('/')[0]
        return Path(name).suffix in endings and (kind == 'asset' or name.rpartition('/')[0] in parents or (kind == 'value' and first in folders and first not in mixed))

    def key_of(mod, route, line):
        rows = lines_of(mod, route) if not route.endswith(CODE) and isinstance(line, int) else ()
        return (found := KEY.match(rows[line - 1])) and found[1].casefold() if line_in(rows, line) else None

    # A key that never has a picture that is there is a key for something else, such as the mesh of a sight.
    keys = {key_of(mod, route, line) for mod, name, route, line, kind in asked if kind == 'value' and (pictures.of(name) or plain(name) in tails or have('material', f'material/{name}.rpak'))}
    used = defaultdict(lambda: defaultdict(list))  # (mod, name): {where: lines}
    only = tuple(f'{folder}/' for folder in MENUS)  # these folders hold nothing but pictures
    composed, certain, written = defaultdict(list), defaultdict(bool), defaultdict(list)
    for mod, name, route, line, kind in asked:
        if kind == 'parts':
            if plain(name).split('/')[0] in folders:
                composed[mod, name].append(f'{route}:{line}')
        elif picture(name, kind):
            used[mod, name][route].append(line)
            certain[mod, name] |= kind == 'asset' or (plain(name).startswith(only) and name[-1] != '/') or kind == 'value' and ((key := key_of(mod, route, line)) is None or key in keys)
            if kind == 'value' and isinstance(line, int):
                written[mod, name].append((route, line))
    own = set()
    for path in (Path(game) / 'platform/scripts').rglob('*'):
        if path.is_file() and path.suffix in (*CODE, '.txt', '.res', '.menu'):
            own |= {name.casefold() for name, _, kind in names_in(path.as_posix(), texts.decode(path.read_bytes())[0]) if kind != 'parts'}
    branches = {}

    def in_table(mod, route, line, name):
        """Whether the line of a settings file also gives the name of the mod's own picture: it is a row of a table then."""
        rows = lines_of(mod, route)
        return line_in(rows, line) and re.search(r'[^"\s]/' + re.escape(name), rows[line - 1])

    def condition(mod, route, line):
        """The #if that a line of a script stands in."""
        if not route.endswith(CODE):
            return ''
        if (mod, route) not in branches:
            branches[mod, route] = script_names.contexts(contents[mod][route])
        rows = branches[mod, route]
        return ' in #if ' + ' > '.join(own or 'else' for _, own in rows[line - 1]) if line <= len(rows) and rows[line - 1] else ''

    missing, some_maps, game_lacks, renamed, unsure = [], [], [], [], []
    for (mod, name), files in sorted(used.items()):
        row = {'mod': mod, 'name': name, 'used': [f'{file}: {line}' if isinstance(line, str) else f'{file}:{line}' for file, lines in sorted(files.items()) for line in lines]}
        if owners := pictures.of(name):
            if all(owner in stock and owner not in always for owner in owners):
                some_maps.append({**row, 'only_in': sorted(Path(owner).name for owner in owners)})
        elif not have('asset', name):
            if (other := tails.get(plain(name))) and all(in_table(mod, route, line, name) for route, line in written[mod, name]):
                renamed.append({**row, 'there_as': other})
                continue
            if other:
                row['there_as'] = other
            row['used'] = [f'{file}:{line}{condition(mod, file, line)}' if isinstance(line, int) else f'{file}: {line}' for file, lines in sorted(files.items()) for line in lines]
            (game_lacks if name.casefold() in own else missing if certain[mod, name] else unsure).append(row)
    print(f'Pictures: {len(used)} names used by {len(contents)} mods, {len(missing)} missing, {len(unread)} not read', file=sys.stderr)
    return {'ok': not missing and not unread, 'game': str(game), 'mods': sorted(checked), 'used': len(used), 'folders': sorted(folders), 'missing': missing, 'some_maps': some_maps,
            'composed': [{'mod': mod, 'name': name, 'used': places} for (mod, name), places in sorted(composed.items())], 'game_lacks': game_lacks, 'renamed': renamed, 'unsure': unsure, 'unread': unread}


def faults(game, built=(), tools=None):
    """{mod: [a line for each picture that is missing]}, as bundled_preflight.faults gives its own."""
    found = defaultdict(list)
    for row in check(game, built, tools)['missing']:
        found[row['mod']].append(f'picture {row["name"]} is neither in the mods nor in the game: {", ".join(row["used"])}')
    return dict(found)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('game', type=Path, help='the game folder; it is only read')
    parser.add_argument('--built', action='append', default=[], metavar='FOLDER', help='check the built mods in this folder instead of the installed ones; repeat it for more')
    parser.add_argument('--out', type=Path, help='a JSON file with the whole report')
    args = parser.parse_args(argv)
    report = check(args.game, args.built)
    if args.out:
        args.out.write_text(json.dumps(report, indent=1), encoding='utf-8', newline='\n')
    for row in report['missing']:
        print(f'{row["mod"]}: {row["name"]}: {", ".join(row["used"])}')
    print(f'{report["used"]} pictures used. ' + ', '.join(f'{len(report[key])} {key}' for key in ('missing', 'some_maps', 'composed', 'game_lacks', 'renamed', 'unsure', 'unread')))
    for text in report['unread']:
        print('Not read:', text, file=sys.stderr)
    return not report['ok']


if __name__ == '__main__':
    raise SystemExit(main())

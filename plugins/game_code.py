"""Lists the places of the game's code that a plugin uses, for foundation/game_code.hpp.

Usage: game_code.py GAME [--check]

Each folder in plugins with a game_code.inl gets that file written from its own sources (the ones build-profile.json
names): every address in them that lies in the code or the constants of GAME/r5apex.exe. With --check nothing is written; it tells which
lists are out of date and which places differ in this game, so it can be run on any build of the game. It also covers the
plugins that bring the code they expect in another form: rows of an .inl, the verify lines of a .profile and the byte
patterns they search for.
"""

import json
import re
import struct
import sys
from pathlib import Path

PLUGINS = Path(__file__).resolve().parent
LENGTH = 16
NAMED = re.compile(r'(\w+)\s*=\s*(0x[0-9a-fA-F]+)\b')
ADDRESS = re.compile(r'\b0x[0-9a-fA-F]+\b')
# Numbers that are added to something else than the start of the game.
NO_ADDRESS = re.compile(r'(Offset|Signature|Stride|Size|Mask)$')
ADDED = ('image + ', 'imageBase + ', 'host + ', 'module + ')
COMMENT = re.compile(r'//[^\n]*')
ROW = re.compile(r'\{0x([0-9a-fA-F]+),\s*"([0-9a-fA-F]+)"')
PROFILE_ROW = re.compile(r'\s*0x([0-9a-fA-F]+)\s*\|\s*((?:[0-9a-fA-F]{2}\s+)*[0-9a-fA-F]{2})\s*(?:\||$)')
PATTERN = re.compile(r'"((?:(?:[0-9A-Fa-f]{2}|\?\??) ){5,}(?:[0-9A-Fa-f]{2}|\?\??)) ?"')


class Image:
    def __init__(self, path):
        self.data = data = path.read_bytes()
        pe = struct.unpack_from('<I', data, 0x3C)[0]
        count, size = struct.unpack_from('<H', data, pe + 6)[0], struct.unpack_from('<H', data, pe + 20)[0]
        self.sections = [struct.unpack_from('<4I', data, pe + 24 + size + 40 * i + 8) for i in range(count)]
        flags = [struct.unpack_from('<I', data, pe + 24 + size + 40 * i + 36)[0] for i in range(count)]
        self.fixed = [s for s, f in zip(self.sections, flags) if not f & 0x80000000]  # the game never writes there
        at, length = struct.unpack_from('<2I', data, pe + 24 + 112 + 8 * 3)  # the table of functions
        table = self.read(at, length)
        self.functions = sorted(struct.unpack_from('<2I', table, i) for i in range(0, length - 11, 12))
        self.starts = {f[0] for f in self.functions}

    def read(self, rva, length):
        for _, start, size, raw in self.sections:
            if start <= rva and rva + length <= start + size:
                return self.data[raw + rva - start:raw + rva - start + length]
        return b''

    def is_place(self, rva, named):
        # A number without a name can also be a size or a mask: it has to be the start of a function.
        if not named and (rva not in self.starts or not rva % 4096):
            return False
        return any(start <= rva < start + min(length, size) for length, start, size, _ in self.fixed)


def sources(folder):
    profile = json.loads((folder / 'build-profile.json').read_text(encoding='utf-8'))
    files = {(folder / s).resolve() for s in profile['sources']}
    files |= {f for s in files for kind in ('*.h*', '*.inl') for f in s.parent.glob(kind) if f.name != 'game_code.inl'}
    return sorted(f for f in files if folder in f.parents)


def places(folder, image):
    """{rva: name} of what the sources of a plugin name in the code of the game."""
    found = {}
    for file in sources(folder):
        text = COMMENT.sub('', file.read_text(encoding='utf-8'))
        names = {m.start(2): m.group(1) for m in NAMED.finditer(text)}
        for match in ADDRESS.finditer(text):
            name, rva = names.get(match.start(), ''), int(match.group(), 16)
            added = text[:match.start()].endswith(ADDED)
            if not NO_ADDRESS.search(name) and image.is_place(rva, name or added):
                found[rva] = found.get(rva) or name or f'{file.stem}_{rva:x}'
    return found


def listing(folder, image):
    lines = ['// Written by plugins/game_code.py from the sources of this plugin.\n',
             'constexpr game_code::Place GameCode[] = {\n']
    lines += [f'    {{0x{rva:x}, "{image.read(rva, LENGTH).hex()}", "{name}"}},\n'
              for rva, name in sorted(places(folder, image).items())]
    return ''.join(lines) + '};\n'


def compared(folder):
    """(address, bytes, name) of the code that a plugin compares by itself."""
    for file in sources(folder):
        for rva, code in ROW.findall(file.read_text(encoding='utf-8')):
            yield int(rva, 16), bytes.fromhex(code), f'{file.stem}_{rva}'
    for file in folder.glob('*.profile'):
        rows = dict(line.split('=', 1) for line in file.read_text(encoding='utf-8').splitlines()
                    if '=' in line and not line.startswith('#'))
        for key, code in rows.items():
            if key.startswith('verify_') and key[7:] in rows:
                yield int(rows[key[7:]], 0), bytes.fromhex(code), key[7:]
            elif found := PROFILE_ROW.match(code): # NAME = OFFSET | BYTES THERE | what the plugin does with them
                yield int(found[1], 16), bytes.fromhex(found[2]), key.strip()


def patterns(folder):
    for file in sources(folder):
        text = re.sub(r'"\s*\n\s*"', '', COMMENT.sub('', file.read_text(encoding='utf-8')))
        yield from PATTERN.findall(text)


def check_own(folder, image, modules):
    """Prints how the code that a plugin compares or searches by itself fits this game; the number of problems."""
    rows, searched = list(compared(folder)), list(dict.fromkeys(patterns(folder)))
    other = [name for rva, code, name in rows if image.read(rva, len(code)) != code]
    missing, several = [], []
    for pattern in searched:
        search = re.compile(b''.join(b'.' if '?' in part else re.escape(bytes.fromhex(part)) for part in pattern.split()), re.S)
        count = next((n for n in (len(search.findall(data)) for data in modules) if n), 0)
        if count != 1:
            (several if count else missing).append(f'{pattern[:35]}.. x{count}')
    if rows or searched:
        print(f'{"FAIL" if other or missing else "PASS"} {folder.name}: {len(rows)} places compared by itself, different '
              f'in this game {other}; {len(searched)} patterns, not found {missing}, found more than once {several}')
    return len(other) + len(missing)


def main():
    game, check = Path(sys.argv[1]), '--check' in sys.argv[2:]
    image, failed = Image(game / 'r5apex.exe'), 0
    for target in sorted(PLUGINS.glob('*/game_code.inl')):
        name, now = target.parent.name, target.read_text(encoding='utf-8')
        if not check:
            target.write_text(listing(target.parent, image), encoding='utf-8', newline='\n')
            print(f'{name}: {len(places(target.parent, image))} places')
            continue
        rows = re.findall(r'\{0x([0-9a-f]+), "([0-9a-f]+)", "(\w+)"\}', now)
        missing = sorted(places(target.parent, image).keys() - {int(r[0], 16) for r in rows})
        other = [r[2] for r in rows if image.read(int(r[0], 16), len(r[1]) // 2).hex() != r[1]]
        failed += bool(missing or other)
        print(f'{"FAIL" if missing or other else "PASS"} {name}: {len(rows)} places, not listed '
              f'{[hex(m) for m in missing]}, different in this game {other}')
    if check:
        modules = [image.data] + [f.read_bytes() for f in (game / 'gamesdk.dll', game / 'bin/x64_retail/client.dll')
                                  if f.is_file()]
        for folder in sorted(one for one in PLUGINS.iterdir() if (one / 'build-profile.json').is_file()):
            failed += check_own(folder, image, modules)
    return failed


if __name__ == '__main__':
    sys.exit(1 if main() else 0)

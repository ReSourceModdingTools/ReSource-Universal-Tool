"""The version of a part of the program: a hash of the machine code that the part can reach, from the compiled objects.

What is kept between runs must be made again when the code that read it changes, and only then. The program itself is
another one after every build. Here the functions and data of the part are followed through the relocations of the objects, from
1 data symbol that names where the part begins, as the linker does to drop what nobody uses. So nobody has to keep a list of
sources or raise a number.

    python reader_version.py OBJECT_LIST SOURCE.cpp

Every symbol rut_part_NAME (foundation/part_version.hpp) is a part. SOURCE.cpp gets part_versions(), and is written only when a
version changed. An object that names itself with RUT_ASIDE_FROM_PARTS counts by the names of its functions only. Objects of a release hold no machine code, it is made by the linker: there every part has the version of all.
"""
import hashlib
import json
import re
import struct
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

COMDAT, MANY_RELOCATIONS, WRITABLE, WEAK = 0x1000, 0x01000000, 0x80000000, 105
ASSOCIATED = 5
# What goes with a function for the debugger and the linker, full of symbol numbers that change with everything else in the object.
NOT_RUN = b'.debug', b'.gfids', b'.giats', b'.gljmp', b'.gehcont'
PART = b'rut_part_'
# Of an object whose code decides when and on how many cores something runs, not what comes out.
ASIDE = b'rut_aside_'


class NoCode(ValueError):
    pass


class Object:
    def __init__(self, path):
        self.path = Path(path)
        d = self.data = self.path.read_bytes()
        if d[:4] == b'\0\0\xff\xff':
            version, = struct.unpack_from('<H', d, 4)
            if version < 2:
                raise NoCode(f'{self.path.name} holds no machine code (compiled for a link that makes it)')
            count, at, symbols = struct.unpack_from('<III', d, 44)
            sections, big = 56, True
        else:
            _, count, _, at, symbols, extra, _ = struct.unpack_from('<HHIIIHH', d)
            sections, big = 20 + extra, False
        self.size, self.at, self.count = (20 if big else 18), at, symbols
        self.names, self.big = at + symbols * self.size, big
        self.sections = [struct.unpack_from('<8sIIIIIIHHI', d, sections + 40 * i) for i in range(count)]
        self.defined, self.with_it = {}, {}
        i = 0
        while i < symbols:
            a = at + i * self.size
            section, kind, more = self._place(a)
            if section > 0 and kind in (2, WEAK):
                self.defined[self._name(a)] = section, struct.unpack_from('<I', d, a + 8)[0]
            if more and kind == 3 and section > 0 and d[a + self.size + 14] == ASSOCIATED:
                # What a function does when something is thrown is in sections of its own that only go with it.
                low, high = struct.unpack_from('<H', d, a + self.size + 12)[0], struct.unpack_from('<H', d, a + self.size + 16)[0]
                if not self.sections[section - 1][0].startswith(NOT_RUN):
                    self.with_it.setdefault(low | (high << 16 if big else 0), []).append(section)
            i += 1 + more

    def _place(self, a):
        section, = struct.unpack_from('<i' if self.big else '<h', self.data, a + 12)
        return section, self.data[a + self.size - 2], self.data[a + self.size - 1]

    def _name(self, a):
        d = self.data
        if d[a:a + 4] == b'\0\0\0\0':
            a = self.names + struct.unpack_from('<I', d, a + 4)[0]
            return d[a:d.index(b'\0', a)]
        return d[a:a + 8].rstrip(b'\0')

    def symbol(self, index):
        """(section, offset in it, name, the symbol to take instead of a weak one)"""
        a = self.at + index * self.size
        section, kind, _ = self._place(a)
        other = struct.unpack_from('<I', self.data, a + self.size)[0] if kind == WEAK and section == 0 else None
        return section, struct.unpack_from('<I', self.data, a + 8)[0], self._name(a), other

    def section(self, number):
        """(its bytes, [(offset, symbol, type)])"""
        _, virtual, _, size, raw, relocations, _, count, _, flags = self.sections[number - 1]
        first = 0
        if flags & MANY_RELOCATIONS and count == 0xffff:
            count, first = struct.unpack_from('<I', self.data, relocations)[0], 1
        body = self.data[raw:raw + size] if raw else size.to_bytes(8, 'little')
        return body, list(struct.iter_unpack('<IIH', self.data[relocations + 10 * first:relocations + 10 * count]))


class Program:
    def __init__(self, parts):
        self.parts, self.owner = parts, {}
        self.aside = {name for name, part in parts.items() if any(symbol.startswith(ASIDE) for symbol in part.defined)}
        # An inline function that is in other objects too belongs to them.
        for name, part in sorted(parts.items(), key=lambda row: row[0] in self.aside):
            for symbol, place in part.defined.items():
                self.owner.setdefault(symbol, (name, *place))

    def resolve(self, name, index):
        """(object, section, offset), or the name of what the program takes from outside."""
        part = self.parts[name]
        for _ in range(8):
            section, value, symbol, other = part.symbol(index)
            if section > 0:
                # An inline function is in many objects; the linker takes 1 of them, and so does this.
                if symbol in part.defined and self.parts[name].sections[section - 1][9] & COMDAT:
                    return self.owner[symbol]
                return name, section, value
            if symbol in self.owner:
                return self.owner[symbol]
            if other is None:
                return symbol.decode('utf-8', 'replace')
            index = other
        return symbol.decode('utf-8', 'replace')

    def starters(self, name):
        """The functions of an object that run before main and give its data their first value."""
        for number, section in enumerate(self.parts[name].sections, 1):
            if section[0] == b'.CRT$XCU':
                for _, index, _ in self.parts[name].section(number)[1]:
                    target = self.resolve(name, index)
                    if not isinstance(target, str):
                        yield target[:2]

    def reach(self, name, symbol):
        """({(object, section): number} in the order in which they are found, the hash of them all)."""
        first = (name, self.parts[name].defined[symbol][0])
        numbers, order, whole = {first: 0}, [first], hashlib.sha256()
        waiting, at = {}, 0  # object: the functions that fill its data and were not reached yet
        while True:
            for where in order[at:]:
                self._add(where, numbers, order, whole)
                if where[0] not in waiting:
                    waiting[where[0]] = list(self.starters(where[0]))
                at += 1
            if at < len(order):
                continue
            for name, functions in waiting.items():
                for function in list(functions):
                    targets = [self.resolve(name, index) for _, index, _ in self.parts[function[0]].section(function[1])[1]] \
                        if function[0] == name else []
                    if function in numbers or any(t[:2] in numbers and self._data(t) for t in targets if not isinstance(t, str)):
                        functions.remove(function)
                        if function not in numbers:
                            numbers[function] = len(numbers)
                            order.append(function)
            if at == len(order):
                return numbers, whole.hexdigest()

    def _data(self, place):
        return self.parts[place[0]].sections[place[1] - 1][9] & WRITABLE

    def _add(self, where, numbers, order, whole):
        body, relocations = self.parts[where[0]].section(where[1])
        whole.update(len(body).to_bytes(8, 'little') + body)
        for section in self.parts[where[0]].with_it.get(where[1], ()):
            if (where[0], section) not in numbers:
                numbers[where[0], section] = len(numbers)
                order.append((where[0], section))
        for offset, index, kind in relocations:
            target = self.resolve(where[0], index)
            if not isinstance(target, str) and target[0] in self.aside:
                target = self.parts[where[0]].symbol(index)[2].decode('utf-8', 'replace')
            if isinstance(target, str):
                whole.update(f'{offset} {kind} {target};'.encode())
                continue
            if target[:2] not in numbers:
                numbers[target[:2]] = len(numbers)
                order.append(target[:2])
            whole.update(f'{offset} {kind} {numbers[target[:2]]} {target[2]};'.encode())


def versions(paths):
    """{part: (version, its functions and data, the objects they are in)}"""
    with ThreadPoolExecutor() as pool:
        try:
            program = Program({part.path.stem: part for part in pool.map(Object, paths)})
        except NoCode:
            held = list(pool.map(lambda path: Path(path).read_bytes(), paths))
            whole = hashlib.sha256(b''.join(hashlib.sha256(data).digest() for data in held)).hexdigest()
            names = {name for data in held for name in re.findall(rb'\brut_part_(\w+)', data)}
            return {name.decode(): (whole, 0, len(held)) for name in sorted(names)}
    found = {}
    for symbol, (name, *_) in sorted(program.owner.items()):
        if symbol.startswith(PART):
            numbers, version = program.reach(name, symbol)
            found[symbol[len(PART):].decode()] = version, len(numbers), len({where[0] for where in numbers})
    return found


def main(listed, source):
    found = versions(Path(listed).read_text('utf-8-sig').splitlines())
    if not found:
        raise SystemExit('No object names a part with RUT_VERSIONED_PART.')
    row = json.dumps({name: version for name, (version, *_) in found.items()})
    text = '#include <string>\n// Written by app/tools/reader_version.py.\nnamespace rsr\n{\nstd::string part_versions()\n{\n' \
           f'    return R"({row})";\n}}\n}}\n'
    target = Path(source)
    if not target.is_file() or target.read_text('utf-8') != text:
        target.write_text(text, 'utf-8', newline='\n')
    for name, (version, count, objects) in found.items():
        print(f'Part {name}: {version[:12]}, {count} functions and data in {objects} objects')


if __name__ == '__main__':
    main(*sys.argv[1:])

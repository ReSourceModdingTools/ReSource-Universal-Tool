"""The version of a part of the program: another one when code that the part reaches changes, and only then."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'app/tools'))
import reader_version

CODE, DATA, TABLE = 0x60000020, 0xC0000040, 0x40000040


def coff(sections, outside=()):
    """An object: sections [(section name, flags, symbol, bytes, [symbols it refers to], the symbol it goes with)], outside: symbols of
    other objects."""
    sections = [(*row, None)[:6] for row in sections]
    names = [row[2] for row in sections]
    number = {name: i for i, name in enumerate(names + list(outside))}
    raw, heads, at = b'', b'', 20 + 40 * len(sections)
    for name, flags, _, body, uses, _ in sections:
        where = at + len(raw)
        raw += body + b''.join(struct.pack('<IIH', 0, number[use], 1) for use in uses)
        heads += struct.pack('<8sIIIIIIHHI', name.encode(), 0, 0, len(body), where, where + len(body), 0, len(uses), 0, flags)
    symbols, texts = b'', b''
    for name, i in number.items():
        here = i + 1 if i < len(sections) else 0
        symbols += struct.pack('<IIIhHBB', 0, 4 + len(texts), 0, here, 0, 2, 0)
        texts += name.encode() + b'\0'
    count = len(number)
    for i, row in enumerate(sections):
        if row[5]:
            symbols += struct.pack('<8sIhHBB', row[0].encode(), 0, i + 1, 0, 3, 1) + struct.pack('<IHHIHBBH', 0, 0, 0, 0, names.index(row[5]) + 1, 5, 0, 0)
            count += 2
    return struct.pack('<HHIIIHH', 0x8664, len(sections), 0, at + len(raw), count, 0, 0) + heads + raw + symbols + \
        struct.pack('<I', 4 + len(texts)) + texts


class ReaderVersions(unittest.TestCase):
    def version(self, **change):
        now = dict(read=b'read', used=b'used', unused=b'unused', value=b'0000', start=b'start', other=b'other', caught=b'caught') | change
        command = [('.rdata', TABLE, 'rut_part_list', bytes(8), ['read']), ('.text', CODE, 'read', now['read'], ['used', 'CreateFileW'])]
        library = [('.text', CODE, 'unused', now['unused'], []), ('.text', CODE, 'used', now['used'], ['value', 'read']),
                   ('.xdata', TABLE, 'unwind', b'1', ['handler'], 'used'), ('.text$x', CODE, 'handler', now['caught'], []),
                   ('.debug$S', TABLE, 'debug', now.get('lines', b'1'), [], 'used'),
                   ('.gfids$y', TABLE, 'guards', now.get('numbers', b'1'), [], 'used'),
                   ('.data', DATA, 'value', now['value'], []), ('.data', DATA, 'nobody', b'1', []),
                   ('.text', CODE, 'fill', now['start'], ['value']), ('.text', CODE, 'fill_other', now['other'], ['nobody']),
                   ('.CRT$XCU', TABLE, 'at_start', bytes(16), ['fill', 'fill_other'])]
        if now.get('turned'):
            library.reverse()
        with tempfile.TemporaryDirectory() as folder:
            files = [Path(folder) / 'command.obj', Path(folder) / 'library.obj']
            files[0].write_bytes(coff(command, ['used', 'CreateFileW']))
            files[1].write_bytes(coff(library, ['read']))
            return reader_version.versions(files)['list'][0]

    def test_code_the_part_does_not_reach_changes_nothing(self):
        first = self.version()
        self.assertEqual([self.version(unused=b'longer than before'), self.version(other=b'2'), self.version(turned=True), self.version(lines=b'2'),
                          self.version(numbers=b'2')], [first] * 5)

    def test_code_and_data_the_part_reaches_make_another_version(self):
        made = [self.version(), self.version(read=b'2'), self.version(used=b'2'), self.version(value=b'1111'), self.version(start=b'2'),
                self.version(caught=b'2')]
        self.assertEqual(len(set(made)), 6)

    def test_code_that_only_places_work_counts_by_name(self):
        def version(pool, name='hold', aside=('rut_aside_pool',)):
            with tempfile.TemporaryDirectory() as folder:
                files = [Path(folder) / 'a_pool.obj', Path(folder) / 'command.obj']
                inline = ('.text', CODE | reader_version.COMDAT, 'inline', b'inline', ['work'])
                files[0].write_bytes(coff([('.text', CODE, name, pool, ['inline']), inline, *[('.rdata', TABLE, n, b'1', []) for n in aside]], ['work']))
                files[1].write_bytes(coff([('.rdata', TABLE, 'rut_part_list', bytes(8), [name, 'inline']), inline, ('.text', CODE, 'work', b'1', [])], [name]))
                found = reader_version.versions(files)['list']
                return found[0], found[1]

        self.assertEqual(version(b'1'), version(b'22'))
        self.assertEqual(version(b'1')[1], 3)  # the part itself, the inline function and what that one calls
        self.assertNotEqual(version(b'1'), version(b'1', 'other'))
        self.assertNotEqual(version(b'1', aside=()), version(b'22', aside=()))

    def test_objects_without_machine_code_count_as_a_whole(self):
        with tempfile.TemporaryDirectory() as folder:
            file, seen = Path(folder) / 'a.obj', set()
            for body in (b'1', b'2'):
                file.write_bytes(b'\0\0\xff\xff\1\0' + bytes(60) + b'\0rut_part_list\0' + body)
                seen.add(reader_version.versions([file])['list'][0])
            self.assertEqual(len(seen), 2)


if __name__ == '__main__':
    unittest.main()

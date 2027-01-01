"""The plugin packs: their parts, and what linking them into 1 DLL must not mix up. No game needed.

What runs is tested by plugins/plugin_loader/tests/TestPack.cpp:
plugins/build_plugin.ps1 -Plugin plugin_loader -Tests

RUT_PACK_DLLS names the folder of built packs when they are not in the repository. With object files it also looks for clashes: 2 parts with an inline function of the same name and other content, of
which the linker keeps 1 for both without a word. Each pack is built with -ObjectsDirectory FOLDER/<pack>, then
RUT_PACK_OBJECTS=FOLDER python tests/plugin_pack_tests.py
"""

import collections
import json
import os
import re
import struct
import sys
import unittest
from pathlib import Path

from plugin_output_tests import PLUGINS, exports

COMDAT, CODE = 0x1000, 0x20
# Made by the compiler for each program, or from libraries whose content follows the compiler options alone.
LIBRARY = re.compile(r'@(std|stdext|__crt\w*|Concurrency|fmt|rapidjson|spdlog|boost)@@|^(\?\?_[CRG_]|__real@|__xmm@|__ymm@|__xmm|_CT|_TI|\$|__local_stdio|_?v?\w*printf|_?v?\w*scanf)|^_?[a-z_0-9]+$')


def read(path):
    return json.loads(path.read_text('utf-8'))


def packs():
    for info in sorted(PLUGINS.glob('*/plugin.json')):
        value = read(info)
        if value.get('parts'):
            yield info.parent, value


def part_files(part):
    return read(PLUGINS / part['plugin'] / 'plugin.json')['files']


def inline_functions(path):
    """{name: (size, code)} of the functions in an object file that the linker may merge with those of others."""
    data = path.read_bytes()
    big = data[:4] == b'\0\0\xff\xff'
    if big:
        count, table, symbols = struct.unpack_from('<3I', data, 44)
        head, size = 56, 20
    else:
        count, (table, symbols) = struct.unpack_from('<H', data, 2)[0], struct.unpack_from('<2I', data, 8)
        head, size = 20, 18
    sections = [struct.unpack_from('<8s6I2HI', data, head + 40 * i) for i in range(count)]
    strings, found, at = table + symbols * size, {}, 0
    while at < symbols:
        row = data[table + at * size : table + (at + 1) * size]
        section = struct.unpack_from('<i' if big else '<h', row, 12)[0]
        kind, extra = row[-2], row[-1]
        at += 1 + extra
        if kind != 2 or section < 1:
            continue
        _, _, _, length, raw, *_, flags = sections[section - 1]
        if not flags & COMDAT or not flags & CODE:
            continue
        if row[:4] == b'\0' * 4:
            start = strings + struct.unpack_from('<I', row, 4)[0]
            name = data[start : data.index(0, start)].decode('ascii', 'replace')
        else:
            name = row[:8].rstrip(b'\0').decode('ascii', 'replace')
        found[name] = (length, data[raw : raw + length])
    return found


class PluginPackTests(unittest.TestCase):
    def test_parts_are_there_and_in_1_pack_only(self):
        owner = {}
        self.assertTrue(list(packs()))
        for folder, value in packs():
            for part in value['parts']:
                with self.subTest(pack=folder.name, part=part['plugin']):
                    base = PLUGINS / part['plugin']
                    name = read(base / 'build-profile.json')['name']
                    self.assertEqual(f'{name}.dll', part_files(part)[0])
                    self.assertNotIn(part['plugin'], owner)
                    owner[part['plugin']] = folder.name

    def test_a_pack_has_every_export_of_its_parts(self):
        for folder, value in packs():
            path = Path(os.environ.get('RUT_PACK_DLLS') or PLUGINS.parent / value['binaries']) / value['files'][0]
            if not path.is_file():
                continue
            mine = exports(path)
            self.assertIn('ResourcePackRuns', mine)
            for part in value['parts']:
                for name in part_files(part):
                    for single in PLUGINS.parent.rglob(f'plugins/{part["plugin"]}/**/{name}'):
                        with self.subTest(pack=folder.name, dll=name):
                            self.assertEqual(exports(single) - mine, set())

    @unittest.skipUnless(os.environ.get('RUT_PACK_OBJECTS'), 'needs the object files of a pack build')
    def test_no_2_parts_share_an_inline_function_by_accident(self):
        for folder in sorted(Path(os.environ['RUT_PACK_OBJECTS']).iterdir()):
            seen = collections.defaultdict(dict)
            for path in sorted(folder.glob('p*/*.obj')):
                for name, code in inline_functions(path).items():
                    if not LIBRARY.search(name):
                        seen[name].setdefault(code, set()).add(path.parent.name)
            self.assertTrue(seen, folder)
            for name, kinds in seen.items():
                parts = set().union(*kinds.values())
                # What the shared sources have too comes from 1 header; only its inlining differs, also within a part.
                if len(kinds) > 1 and len(parts) > 1 and 'pack_shared' not in parts:
                    with self.subTest(pack=folder.name, function=name):
                        self.fail(' and '.join(f'{sorted(where)} ({code[0]} bytes)' for code, where in kinds.items()))


class LeavesPackTests(unittest.TestCase):
    """A part that is a plugin of its own again takes its files over from the pack that had it."""

    class Layout:
        rel = staticmethod(lambda path: path.as_posix())
        target = staticmethod(lambda name: Path('plugins') / name)

    def test_files_and_the_earlier_dll_go_to_the_new_plugin(self):
        root = Path(__file__).resolve().parents[1]
        sys.path[:0] = [str(root / 'modules/ReDeploy/scripts'), str(root / 'foundation/scripts')]
        import universal_replug as replug

        def row(path):
            return dict(path=path, sha256='', original=None)

        def owned():
            return {'pack.dll': dict(
                name='Pack.dll', data=[row('plugins/Part.json'), row('plugins/Pack.json')],
                replaced=[dict(name='Part.dll', path='plugins/Part.dll', original='old'),
                          dict(name='Other.dll', path='plugins/Other.dll', original='other')])}

        data = {'pack.dll': [dict(to='plugins/Pack.json')], 'part.dll': [dict(to='plugins/part.json')]}
        for names in (['pack.dll', 'part.dll'], ['part.dll', 'pack.dll']):
            before = owned()
            handed = replug._hand_over(self.Layout, names, data, before)
            self.assertEqual(handed['part.dll'], ([row('plugins/Part.json')], 'old'))
            self.assertEqual(handed['pack.dll'], ([], None))
            self.assertEqual(before['pack.dll']['data'], [row('plugins/Pack.json')])
            self.assertEqual([e['name'] for e in before['pack.dll']['replaced']], ['Other.dll'])
        # Alone, the plugin gets nothing: the pack in the game still has the part inside.
        before = owned()
        self.assertEqual(replug._hand_over(self.Layout, ['part.dll'], data, before)['part.dll'], ([], None))
        self.assertEqual(before, owned())


if __name__ == '__main__':
    unittest.main()

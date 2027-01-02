"""Shared language text finder and its use by ReArmory. Stand-in game folders with made up text; no game install."""

import json
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import struct
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), *(str(ROOT / p) for p in ('foundation/scripts', 'modules/ReArmory/rearmory'))]
from formats.localization import language_sources as finder  # noqa: E402
from formats.localization.language_text import string_to_guid  # noqa: E402
from formats.resource_kv import vpk_reader  # noqa: E402
import rearmory  # noqa: E402

needs_host = unittest.skipUnless(vpk_reader.host_executable().is_file(), 'needs the RUT host')
WEAPON = 'WeaponData\n{\n\t"printname"\t"#WPN_TEST"\n\t"playermodel"\t"mdl/none.rmdl"\n\t"ammo_clip_size"\t"30"\n}\n'


def language_file(language='english', **tokens):
    rows = ''.join(f'\t\t"{k}"\t"{v}"\n' for k, v in tokens.items())
    return f'"lang"\n{{\n\t"Language"\t"{language}"\n\t"Tokens"\n\t{{\n{rows}\t}}\n}}\n'


def vpk(folder, name, data):
    """Version 1 directory VPK with 1 text entry stored in the directory itself."""
    tree = b'txt\0' + folder.encode() + b'\0' + name.encode() + b'\0'
    tree += struct.pack('<IHHIIH', zlib.crc32(data), len(data), 0x7FFF, 0, 0, 0xFFFF) + data + b'\0\0\0'
    return struct.pack('<III', 0x55AA1234, 1, len(tree)) + tree


def locl_rpak(name, **tokens):
    """RPAK version 8 with 1 locl asset: header, entries (token hash, string index), UTF-16 pool, asset name."""
    pool, entries = b'', b''
    for token, text in tokens.items():
        entries += struct.pack('<QII', string_to_guid(token), len(pool) // 2, 0)
        pool += text.encode('utf-16-le') + b'\0\0'
    at_entries, at_pool = 56, 56 + len(entries)
    at_name = at_pool + len(pool)
    page = struct.pack('<IIIIQIIIIQQ', 0, at_name, len(pool) // 2, 0, len(tokens), 0, at_entries, 0, at_pool, 0, 0)
    page += entries + pool + name.encode() + b'\0'
    tables = struct.pack('<IIQ', 0, 8, len(page)) + struct.pack('<III', 0, 8, len(page))
    tables += b''.join(struct.pack('<II', 0, at) for at in (0, 24, 32))
    asset = bytearray(80)
    struct.pack_into('<Q', asset, 0, 0x1234)
    struct.pack_into('<IIII', asset, 16, 0, 0, 0xFFFFFFFF, 0xFFFFFFFF)
    struct.pack_into('<QQ', asset, 32, 2**64 - 1, 2**64 - 1)
    struct.pack_into('<HH', asset, 48, 1, 0)
    struct.pack_into('<I', asset, 68, 56)
    asset[72], asset[76:80] = 1, b'locl'
    size = 128 + len(tables) + 80 + len(page)
    header = bytearray(128)
    struct.pack_into('<IHH', header, 0, 0x6B615052, 8, 0)
    struct.pack_into('<Q', header, 24, size)
    struct.pack_into('<Q', header, 48, size)
    struct.pack_into('<HH', header, 76, 1, 1)
    struct.pack_into('<III', header, 84, 3, 1, 0)
    return bytes(header) + tables + bytes(asset) + page


class Case(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.work = Path(work.name)
        self.game = self.work / 'game'
        self.put('game.exe', b'')
        patch = mock.patch.object(finder, '_cache_folder', lambda: self.work / 'cache')
        patch.start()
        self.addCleanup(patch.stop)

    def put(self, name, data):
        path = self.game / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data if isinstance(data, bytes) else data.encode('utf-8'))
        return path


class Finder(Case):
    def test_nothing_there(self):
        text = finder.load([self.game, self.work / 'gone'], wanted=['#A'])
        self.assertFalse(text)
        self.assertIsNone(text.get('#A'))
        self.assertEqual(len(text.problems), 1)

    def test_loose_in_any_folder_and_encoding(self):
        self.put('odd/place/words.txt', language_file(A='One').encode('utf-16'))
        self.put('notes.txt', 'plain notes')
        text = finder.load([self.game], wanted=['#A'])
        self.assertEqual((text.get('#a'), text.problems), ('One', []))

    def test_only_in_vpk(self):
        self.put('vpk/any_dir.vpk', vpk('some/folder', 'x', language_file(A='From VPK').encode('utf-16')))
        self.assertEqual(finder.load([self.game], search=False).get('A'), 'From VPK')

    @needs_host
    def test_only_in_rpak(self):
        self.put('paks/text.rpak', locl_rpak('localization_english', A='From RPAK', B='Zwei "quoted"\nlines'))
        for _ in range(2):  # the 2nd time comes from the cache
            text = finder.load([self.game], wanted=['#A'])
            self.assertEqual((text.get('#A'), text.get('#B'), text.problems), ('From RPAK', 'Zwei "quoted"\nlines', []))

    @needs_host
    def test_rpak_fills_what_loose_files_lack(self):
        self.put('a_english.txt', language_file(A='Loose'))
        self.put('paks/bad.rpak', b'RPak' + bytes(200))
        self.put('paks/text.rpak', locl_rpak('localization_english', A='Packed', B='Only packed'))
        text = finder.load([self.game], wanted=['#A', '#B'])
        self.assertEqual((text.get('A'), text.get('B')), ('Loose', 'Only packed'))
        self.assertEqual(len(text.problems), 1)
        self.assertIn('bad.rpak', text.problems[0])

    def test_damaged_file_keeps_whole_lines(self):
        self.put('a.txt', language_file(A='One', B='Two').rstrip('}\n') + '\n"C" "broken')
        self.assertEqual(finder.load([self.game]).get('B'), 'Two')

    def test_other_language_stands_in(self):
        self.put('a.txt', language_file('german', A='Eins'))
        text = finder.load([self.game], 'english')
        self.assertEqual((text.language, text.get('A')), ('german', 'Eins'))

    def test_changed_file_is_read_again(self):
        path = self.put('a.txt', language_file(A='One'))
        self.assertEqual(finder.load([self.game]).get('A'), 'One')
        path.write_text(language_file(A='Changed'), encoding='utf-8')
        self.assertEqual(finder.load([self.game]).get('A'), 'Changed')

    def test_searches_that_start_together_read_a_package_once(self):
        good, broken = (str(self.put(name, b'')) for name in ('good.rpak', 'broken.rpak'))
        reads, start = [], threading.Barrier(4)

        def reader(packages, _folder_of, _progress):
            reads.append(sorted(packages))
            time.sleep(0.3)
            return {p: ({}, True) for p in packages if p == good}, [f'{p}: broken' for p in packages if p == broken]

        def search(_):
            start.wait()
            return finder._package_text([good, broken], reader, None)

        with ThreadPoolExecutor(4) as pool:
            found = list(pool.map(search, range(4)))
        self.assertEqual(found, [({}, [f'{broken}: broken'])] * 4)
        self.assertEqual(reads, [sorted([good, broken])])
        finder._package_text([good, broken], reader, None)
        self.assertEqual(reads[1:], [[broken]])  # A later search looks again at what could not be read.

    def test_packages_without_text_are_never_opened(self):
        """1 look at the asset tables of all packages; only what holds text, or cannot be read, is opened."""
        holder = self.put('paks/text.rpak', locl_rpak('localization_english', A='From RPAK'))
        other = bytearray(locl_rpak('localization_english', A='No text'))
        at = other.index(b'locl')
        other[at : at + 4] = b'dtbl'
        empty = [self.put(f'paks/other{n}.rpak', bytes(other)) for n in range(70)]
        cut = self.put('paks/cut.rpak', holder.read_bytes()[:140])
        opened = []
        with mock.patch.object(finder, '_rpak_holders', wraps=finder._rpak_holders) as holders:
            text = finder.load([self.game], wanted=['#A'])
            opened += holders.call_args_list[0].args[0]
        self.assertEqual(text.get('A'), 'From RPAK')
        self.assertEqual(sorted(opened), sorted(map(str, (holder, cut))))
        self.assertEqual(len(empty), 70)
        self.assertTrue(any(str(cut) in line for line in text.problems))

    def test_a_missing_host_is_named_and_not_the_package(self):
        self.put('paks/text.rpak', locl_rpak('localization_english', A='From RPAK'))
        with mock.patch.dict('os.environ', {'RESOURCE_RESEARCH_HOST': str(self.work / 'gone.exe')}):
            text = finder.load([self.game], wanted=['#A'])
        self.assertIsNone(text.get('A'))
        self.assertRegex(text.problems[0], 'RUT host is not built.*gone.exe')

    def test_owner_roots(self):
        self.put('mods/x/mod.vdf', b'')
        inside = self.put('mods/x/paks/Win64/ui.rpak', b'')
        self.assertEqual(finder.owner_roots(inside), [self.game / 'mods/x', self.game])


class ReArmory(Case):
    def setUp(self):
        super().setUp()
        self.weapon = self.put('platform/scripts/weapons/mp_weapon_test.txt', WEAPON)
        self.projects = self.work / 'projects'
        self.projects.mkdir()

    def row(self):
        out = rearmory.workspace(self.projects, sources=[self.game], cache=self.work / 'armory', installed=False)
        self.assertEqual(out['status'], 'complete')
        json.dumps(out)
        return next(r for r in out['weapons'] if r['weapon'] == 'mp_weapon_test')

    def test_folder_around_another_is_read_once(self):
        """The folders of 1 request may hold each other: every file is listed once, and a new request looks again."""
        listed = []
        found = rearmory.discover([self.weapon.parent, self.game], cache=self.work / 'armory',
                                  progress=lambda _text, done, *_rest, **_more: listed.append(done))
        self.assertEqual([w['file'].name for w in found[0]], [self.weapon.name])
        self.assertEqual(max(listed), sum(path.is_file() for path in self.game.rglob('*')))
        with mock.patch.object(finder, '_find_index', wraps=finder._find_index) as find:
            with finder.one_look():
                first = finder.load([self.game], wanted=['#WPN_TEST'])
                finder.load([self.game], wanted=['#WPN_TEST'])
            self.assertEqual(find.call_count, 1)
            self.assertIsNone(first.get('WPN_TEST'))
            self.put('platform/new/x_english.txt', language_file(WPN_TEST='Test Gun').encode())
            self.assertEqual(finder.load([self.game], wanted=['#WPN_TEST']).get('WPN_TEST'), 'Test Gun')

    def test_text_absent(self):
        row = self.row()
        self.assertEqual((row['printname'], row['display_name']), ('#WPN_TEST', None))
        document = rearmory.load_document(self.weapon, localization=[self.game, self.work / 'gone'])
        self.assertNotIn('display_name', document)
        self.assertFalse([e for e in document['effective'] if 'display' in e])
        rearmory.stats(self.weapon, localization=[self.game])

    @needs_host
    def test_text_only_in_rpak(self):
        self.put('paks/text.rpak', locl_rpak('localization_english', WPN_TEST='Test Gun'))
        self.assertEqual(self.row()['display_name'], 'Test Gun')
        self.assertEqual(rearmory.load_document(self.weapon, localization=[self.game])['display_name'], 'Test Gun')

    def test_text_only_in_vpk(self):
        self.put('vpk/a_dir.vpk', vpk('resource', 'x_english', language_file(WPN_TEST='Test Gun').encode()))
        self.assertEqual(self.row()['display_name'], 'Test Gun')


if __name__ == '__main__':
    unittest.main()

"""What an install keeps for the next one: tables, finished paks and the lists of packages, each until something it depends on changes."""

from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('foundation/scripts', 'app/scripts', 'modules/RePort/porting', 'modules/ReDeploy/scripts')]

import universal_tf2port as tf2port
from weapons.source_files import SourceFiles


class Tools:
    """ReSearch, with a count of its runs."""

    def __init__(self, root):
        self.cache, self.host, self.runs, self.passed = root / 'cache', root / 'host.exe', [], True
        self.host.write_bytes(b'host')

    def _json(self, args):
        self.runs.append(args)
        folder = Path(args[-1])
        folder.mkdir(parents=True)
        (folder / 'table.csv').write_text('a,b\n')
        return {'passed': self.passed}

    def list(self, paks):
        self.runs.append(paks)
        return [{'package': str(p), 'guid': '0x1', 'name': p.name} for p in paks if p.name != 'empty.rpak']

    listed = list


class Kept(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.tools = Tools(self.root)
        self.pak = self.root / 'game/common.rpak'
        self.pak.parent.mkdir()
        self.pak.write_bytes(b'1')

    def table(self, name):
        tf2port.export_data(self.tools, self.pak, ['--type', 'dtbl'], self.root / name)
        self.assertEqual((self.root / name / 'table.csv').read_text(), 'a,b\n')
        return len(self.tools.runs)

    def test_a_table_is_exported_again_only_after_a_change(self):
        self.assertEqual([self.table('a'), self.table('b')], [1, 1])
        (self.pak.parent / 'common(01).rpak').write_bytes(b'patch')
        self.assertEqual([self.table('c'), self.table('d')], [2, 2])
        self.tools.host.write_bytes(b'another host')
        self.assertEqual(self.table('e'), 3)

    def test_a_failed_export_is_not_kept(self):
        self.tools.passed = False
        self.assertFalse(tf2port.export_data(self.tools, self.pak, [], self.root / 'a')['passed'])
        self.tools.passed = True
        self.assertTrue(tf2port.export_data(self.tools, self.pak, [], self.root / 'b')['passed'])

    def test_a_pak_is_made_again_only_after_a_change(self):
        made = []

        def port(name, asked):
            def make():
                made.append(name)
                path = self.root / f'{name}.rpak'
                path.write_bytes(b'pak')
                return path, {'units': [asked]}

            with mock.patch.object(tf2port.redeploy, 'rpak_info', return_value={}):
                pak, about = tf2port.made_once(self.tools, self.root / f'kept-{name}', asked, [self.pak], make)
            self.assertEqual((pak.parent, pak.read_bytes(), about), (self.root / f'kept-{name}', b'pak', {'units': [asked]}))

        port('a', 'x')
        port('b', 'x')
        self.assertEqual(made, ['a'])
        port('c', 'y')
        self.pak.write_bytes(b'22')
        port('d', 'x')
        self.assertEqual(made, ['a', 'c', 'd'])

    def test_several_paks_are_listed_in_1_run(self):
        paks = [self.root / f'game/{name}.rpak' for name in ('b', 'empty', 'a')]
        for path in paks:
            path.write_bytes(b'')
        lists = tf2port.listings(self.tools, paks)
        self.assertEqual({p.name: [r['name'] for r in rows] for p, rows in lists.items()}, {'b.rpak': ['b.rpak'], 'empty.rpak': [], 'a.rpak': ['a.rpak']})
        self.assertEqual(len(self.tools.runs), 1)

    def test_a_pak_that_cannot_be_read_does_not_hide_the_others(self):
        paks = [self.root / f'game/{name}.rpak' for name in 'abcde']
        plain = self.tools.list

        def listed(asked):
            if paks[3] in asked:
                raise RuntimeError('damaged')
            return plain(asked)

        self.tools.listed = listed
        lists, failed = tf2port.readable_lists(self.tools, paks)
        self.assertEqual((set(lists), {p: str(e) for p, e in failed.items()}), ({*paks} - {paks[3]}, {paks[3]: 'damaged'}))


class Facts(unittest.TestCase):
    def test_a_fact_of_a_file_is_read_again_only_after_a_change(self):
        from universal_redeploy import _once
        read = []

        def size(path):
            read.append(path)
            return len(path.read_bytes())

        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'a'
            path.write_bytes(b'1')
            self.assertEqual([_once(size, path), _once(size, path), len(read)], [1, 1, 1])
            path.write_bytes(b'22')
            self.assertEqual([_once(size, path), len(read)], [2, 2])


class Texts(unittest.TestCase):
    def test_a_text_brings_the_others_of_its_folder(self):
        with tempfile.TemporaryDirectory() as folder:
            files, asked = SourceFiles(None, None, folder), []
            files._names = {f'scripts/{n}': ('archive', f'scripts/{n}') for n in ('a.txt', 'b.txt', 'c.nut', 'deep/d.txt')}

            def read(routes):
                asked.append(sorted(routes))
                for route in routes:
                    path = Path(folder) / route
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text(path.name)

            with mock.patch.object(files, '_read', read), mock.patch.object(files, 'unpack', lambda routes: {r: Path(folder) / r for r in routes}):
                self.assertEqual([files.text('scripts/a.txt'), files.text('scripts/B.txt')], ['a.txt', 'b.txt'])
            self.assertEqual(asked, [['scripts/a.txt', 'scripts/b.txt']])


class Versions(unittest.TestCase):
    def test_a_kept_version_is_that_of_the_code(self):
        from code_version import code_version

        with tempfile.TemporaryDirectory() as folder:
            code, kept = Path(folder) / 'code.py', Path(folder) / 'kept'
            code.write_text('def made():\n    return 1\n')
            first = code_version([(code, 'made')], [code])
            self.assertEqual(first, code_version([(code, 'made')], [code], kept))
            with mock.patch('code_version.reached', side_effect=AssertionError('The code was read again.')):
                self.assertEqual(first, code_version([(code, 'made')], [code], kept))
            code.write_text('def made():\n    return 2\n')
            changed = code_version([(code, 'made')], [code], kept)
            self.assertNotEqual(first, changed)
            self.assertEqual(changed, code_version([(code, 'made')], [code]))


class Surfaces(unittest.TestCase):
    def test_where_the_files_of_a_surface_list_were_changes_nothing(self):
        from resource_model import surface_cache

        def identity(folder, content='1', sound='metal'):
            keys = 'profile', 'engine_profile', 'id_policy', 'surfaces', 'material_definitions', 'surface_order', 'name_matching'
            file = f'{folder}/scripts/surfaceproperties.txt'
            catalog = dict.fromkeys(keys, '') | {'definition_history': [{'name': 'metal', 'properties': [sound], 'source_path': file}],
                                                 'provenance': {'source_inputs': [{'path': file, 'sha256': content}]}}
            with mock.patch.object(surface_cache, 'load_surface_cache', return_value=catalog):
                return surface_cache.surface_identity('list.json')

        self.assertEqual(identity('C:/first'), identity('C:/second'))
        self.assertNotEqual(identity('C:/first'), identity('C:/first', content='2'))
        self.assertNotEqual(identity('C:/first'), identity('C:/first', sound='wood'))


if __name__ == '__main__':
    unittest.main()

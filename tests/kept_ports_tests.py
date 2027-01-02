"""What an install keeps for the next one: tables, finished paks and the lists of packages, each until something it depends on changes."""

from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import sys
import tempfile
import threading
from types import SimpleNamespace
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

    def test_3_changed_builds_leave_1_kept_result_for_each_step_and_game(self):
        import universal_cleanup as cleanup

        def kept():
            return len(list((Path(self.tools.cache) / 'jobs').glob('*.bin')))

        def run(number, games):
            """2 steps of 1 mod, 1 of them made twice with other contents, for each game in 1 run."""
            with cleanup.cache_session(self.tools.cache):
                for game in games:
                    for step, asked in (('images', 0), ('models', 0), ('models', 1)):
                        def make(text=f'{number} {asked}'):
                            made.append(step)
                            folder.mkdir()
                            (folder / 'made.txt').write_text(text)
                            return text
                        folder = self.root / f'run{len(list(self.root.glob("run*")))}'
                        said = tf2port.kept_folder(self.tools, folder, [number, asked], [self.pak], make, label=step, place=(game, 'mod'))
                        self.assertEqual((said, (folder / 'made.txt').read_text()), (f'{number} {asked}',) * 2)

        made, games = [], [self.root / 'r5r', self.root / 'r5v']
        for game in games:
            game.mkdir()
        with mock.patch.object(cleanup, 'store', lambda: self.root / 'store'), mock.patch.object(cleanup, 'config', lambda: dict(cleanup.DEFAULTS)):
            for number in range(3):
                run(number, games)
                self.assertEqual(kept(), 6)
            self.assertEqual(len(made), 18)
            run(2, games)
            self.assertEqual((len(made), kept()), (18, 6))  # nothing changed: all kept, nothing made
            run(3, games[:1])
            self.assertEqual(kept(), 6)  # the other game keeps its own
            games[0].rmdir()
            run(2, games[1:])
            self.assertEqual((len(made), kept()), (21, 3))  # that game folder is gone

    def test_several_paks_are_listed_in_1_run(self):
        paks = [self.root / f'game/{name}.rpak' for name in ('b', 'empty', 'a')]
        for path in paks:
            path.write_bytes(b'')
        lists = tf2port.listings(self.tools, paks)
        self.assertEqual({p.name: [r['name'] for r in rows] for p, rows in lists.items()}, {'b.rpak': ['b.rpak'], 'empty.rpak': [], 'a.rpak': ['a.rpak']})
        self.assertEqual(len(self.tools.runs), 1)

    def test_windows_is_asked_once_for_a_package_and_not_for_each_asset(self):
        tools = SimpleNamespace(listed=lambda paks, failed=None: [{'package': p, 'name': str(n)} for p in paks for n in range(1000)])
        with mock.patch.object(tf2port, '_same_file', side_effect=str) as asked:
            for read in (lambda: tf2port.listings(tools, ['a', 'b']), lambda: tf2port.readable_lists(tools, ['a', 'b'])[0]):
                asked.reset_mock()
                self.assertEqual({pak: len(rows) for pak, rows in read().items()}, {'a': 1000, 'b': 1000})
                self.assertLess(asked.call_count, 10)

    def test_a_pak_that_cannot_be_read_does_not_hide_the_others(self):
        paks = [self.root / f'game/{name}.rpak' for name in 'abcde']
        plain = self.tools.list

        def listed(asked, failed):
            failed[paks[3]] = 'damaged'
            return plain([pak for pak in asked if pak != paks[3]])

        self.tools.listed = listed
        lists, failed = tf2port.readable_lists(self.tools, paks)
        self.assertEqual((set(lists), failed), ({*paks} - {paks[3]}, {paks[3]: 'damaged'}))


class Steps(unittest.TestCase):
    """Only what reads something that changed is made again."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.tools, self.made, self.taken = Tools(self.root), [], []
        (self.root / 'game/paks/Win64').mkdir(parents=True)
        self.packed = self.root / 'game/paks/Win64/common.rpak'
        self.packed.write_bytes(b'1')
        self.source = SimpleNamespace(packed_files=lambda: [self.packed])
        patched = mock.patch.object(tf2port.redeploy, 'rpak_info', return_value={})
        patched.start()
        self.addCleanup(patched.stop)

    def port(self, model='m1', effects='e1', blocked=(), waits=None):
        """A port whose sequences start effects, in a work folder of its own."""
        test, number = self, len(list(self.root.glob('work*')))

        class Port(tf2port.Port):
            def make(self, units, name):
                test.made.append(name)
                self.change(['manifest'])
                if waits:
                    waits.set()
                pak = self.work / 'port.rpak'
                pak.parent.mkdir(parents=True, exist_ok=True)
                pak.write_bytes(f'{model} {effects}'.encode())
                return pak, units, list(blocked)

        def reads():
            if waits:
                self.assertTrue(waits.wait(20), 'the conversion waited for what only the change step reads')
            return effects

        change = tf2port.Change(lambda manifests: (manifests, [f'of {effects}']), reads, self.taken.append)
        port = Port(self.tools, self.source, {}, [self.packed], self.root / f'work{number}', change=change)
        return port.port([{'type': 'mdl_', 'name': 'a', 'source': 'a.mdl', 'sha256': model}], 'pack')

    def test_a_port_with_a_change_step_is_made_again_only_for_what_it_reads(self):
        first = self.port(waits=threading.Event())
        again = self.port()
        self.assertEqual((first[0].read_bytes(), first[1:]), (again[0].read_bytes(), again[1:]))
        self.assertEqual((len(self.made), self.taken), (1, [['of e1']] * 2))
        self.assertEqual(self.port(model='m2')[0].read_bytes(), b'm2 e1')
        self.assertEqual(len(self.made), 2)
        self.assertEqual(self.port(effects='e2')[0].read_bytes(), b'm1 e2')
        self.assertEqual(len(self.made), 3)
        self.packed.write_bytes(b'22')
        self.port()
        self.assertEqual(len(self.made), 4)

    def test_several_change_steps_are_1_that_can_be_kept(self):
        first, second = [], []
        steps = [tf2port.Change(lambda made, name=name: ([*made, name], name * 2), lambda name=name: name, found.append)
                 for name, found in (('a', first), ('b', second))]
        both = tf2port.in_turn(steps[0], None, steps[1])
        self.assertEqual((both(['m']), both.reads(), both.found), (['m', 'a', 'b'], ['a', 'b'], ['aa', 'bb']))
        both.take(both.found)
        self.assertEqual((first, second), (['aa'] * 2, ['bb'] * 2))
        plain = tf2port.in_turn(steps[0], lambda made: made[1:])
        self.assertEqual((plain(['m']), isinstance(plain, tf2port.Change)), (['a'], False))  # nobody knows what it reads
        self.assertIsNone(tf2port.in_turn(None))

    def test_what_could_not_be_ported_is_not_kept(self):
        for count in (1, 2):
            self.assertEqual(self.port(blocked=['reason'])[2], ['reason'])
            self.assertEqual(len(self.made), count)

    def mod(self, line, images=('rui/a',)):
        """Make the packages of a weapon mod whose recipe has this line in a script."""
        from weapons import build

        number = len(list(self.root.glob('mod*')))
        games = build.Games.__new__(build.Games)
        games.__dict__.update(game=self.root / 'game', tools=self.tools, source=self.source, work=self.root / f'mod{number}', report=lambda text: None,
                              effects=[], stock_effects=set(), images={}, stock_images={}, stock_ui_images={}, stock_widgets=set(), faces={}, label=str,
                              ui=self.packed, own_springs={}, stock_materials=[], files=None)
        games.work.mkdir()
        edits = {'source': 'a.nut', 'replace': [line]}
        with mock.patch.object(build.effect_identity, 'prefix', return_value='tf2'):
            mod = build.Mod(games, {'name': 'mod', 'namespace': 'mod', 'scripts': {'scripts/vscripts/a.nut': 'a.json'}}, games.work / 'out', lambda name: edits)
        mod.names.images, mod.names.widgets = set(images), {'ui/a'}

        def packs(*args, **options):
            out = games.work / 'mod' / ('images' if len(args) == 4 else 'widgets')
            self.made.append(out.name)
            (out / 'paks/Win64').mkdir(parents=True)
            (out / 'paks/Win64/a.rpak').write_bytes(b'pak')
            return [out / 'paks/Win64/a.rpak'] if out.name == 'images' else {'missing_images': [], 'load_order': ['a.rpak']}

        with mock.patch.object(build.assets, 'image_paks', packs), mock.patch.object(build.rui, 'convert_universal', packs):
            paks = mod.convert_images() + mod.convert_widgets()
        self.assertEqual([p.read_bytes() for p in paks], [b'pak'] * 2)
        self.assertTrue(all(p.is_relative_to(games.work) for p in paks))

    def test_a_changed_script_line_makes_no_package(self):
        self.mod('a line')
        self.assertEqual(sorted(self.made), ['images', 'widgets'])
        self.mod('another line')
        self.assertEqual(len(self.made), 2)
        self.mod('another line', images=('rui/a', 'rui/b'))
        self.assertEqual(self.made[2:], ['images'])


class Finished(unittest.TestCase):
    def test_1_program_reads_all_models_of_a_package(self):
        from weapons import build

        runs, both = [], threading.Barrier(2)

        def extract_all(package, routes, folder):
            runs.append((package.name, routes))
            both.wait(20)  # the packages are read at the same time
            return [folder / route for route in routes]

        mod = build.Mod.__new__(build.Mod)
        mod.work, mod.games = Path('work'), SimpleNamespace(tools=SimpleNamespace(extract_all=extract_all))
        mod.packages = {**{f'm{n}': 'x/a.rpak' for n in range(9)}, 'other': 'x/b.rpak'}
        mod.routes = {name: f'{name}.rmdl' for name in mod.packages}
        with mock.patch('resource_model.concurrency.ProgramPool', lambda name=None: ThreadPoolExecutor(2)):
            found = mod.finished_models(mod.packages)
        self.assertEqual(found, {n: Path('work/made', Path(p).stem, f'{n}.rmdl') for n, p in mod.packages.items()})
        self.assertEqual(sorted(runs), [('a.rpak', [f'm{n}.rmdl' for n in range(9)]), ('b.rpak', ['other.rmdl'])])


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

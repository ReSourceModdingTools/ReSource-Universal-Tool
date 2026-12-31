"""ReDeploy: mods and plugins from a .zip. Usage: python tests/redeploy_archive_tests.py"""

import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock
import warnings
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/ReDeploy/scripts'))
import universal_redeploy as redeploy  # noqa: E402
import universal_mod_archives as archives  # noqa: E402
import universal_replug as replug  # noqa: E402

VDF = '"Mod"\n{{\n\t"name"\t"{0}"\n\t"id"\t"{0}"\n\t"author"\t"a"\n\t"description"\t"d"\n\t"version"\t"1"\n}}\n'


class Archives(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        self.game, self.work = self.root / 'game', self.root / 'work'
        (self.game / 'platform/scripts').mkdir(parents=True)
        (self.game / 'mods').mkdir()
        self.work.mkdir()
        for patch in (mock.patch.object(redeploy, '_game_closed'), mock.patch.object(redeploy, 'refresh_voices', return_value=[]),
                      mock.patch.object(archives.rut_paths, 'WORKSPACE', self.work)):
            patch.start()
            self.addCleanup(patch.stop)

    def tearDown(self):
        self.assertEqual([], list(self.work.glob('archive-*')), 'the unpacked files must be gone')

    def zip(self, files, name='Pack.zip'):
        path = self.root / name
        with warnings.catch_warnings(), ZipFile(path, 'w') as z:
            warnings.simplefilter('ignore')  # 1 case has the same name twice
            for file, text in files:
                z.writestr(file, text)
        return path

    def run_worker(self, module, *args):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            module.main([args[0], '--game', str(self.game), *map(str, args[1:])])
        return json.loads(out.getvalue())

    def install(self, source, *args):
        return self.run_worker(redeploy, 'install', '--source', source, *args)

    def installed(self):
        return sorted(m['folder'] for m in redeploy.scan(self.game)['mods'])

    def files(self):
        return sorted(p for p in self.root.rglob('*') if not p.is_relative_to(self.work / 'scratch'))

    def test_a_mod_in_a_folder_of_the_archive(self):
        path = self.zip([('Download/readme.txt', 'x'), ('Download/Test.One/mod.vdf', VDF.format('Test.One')), ('Download/Test.One/scripts/a.nut', 'a')])
        plan = self.install(path, '--dry-run')
        self.assertTrue(plan['ok'], plan)
        self.assertEqual(str(path / 'Download/Test.One'), plan['source'])
        self.assertEqual(([], []), (plan['more'], plan['plugins']))
        self.assertEqual(['mod.vdf'], plan['mods'][0]['root_files'])
        self.assertEqual([], self.installed())
        self.assertTrue(self.install(plan['source'])['ok'])
        self.assertEqual(b'a', (self.game / 'mods/Test.One/scripts/a.nut').read_bytes())
        self.assertFalse((self.game / 'readme.txt').exists())

    def test_a_mod_without_a_folder_is_named_by_the_archive_or_updates_the_installed_one(self):
        files = [('mod.vdf', VDF.format('Test.One'))]
        self.assertTrue(self.install(self.zip(files, 'Test.One.zip'))['ok'])
        self.assertEqual(['Test.One'], self.installed())
        self.assertTrue(self.install(self.zip(files, 'Test.One-1.2 (3).zip'), '--replace')['ok'])
        self.assertEqual(['Test.One'], self.installed())

    def test_every_mod_of_the_archive_is_offered(self):
        path = self.zip([(f'{name}/mod.vdf', VDF.format(name)) for name in ('Test.B', 'Test.A', 'Test.C')])
        plan = self.install(path, '--dry-run')
        offered = [plan['source'], *plan['more']]
        self.assertEqual([str(path / name) for name in ('Test.A', 'Test.B', 'Test.C')], offered)
        self.assertFalse(self.install(path)['ok'])
        self.assertEqual([], self.installed())
        for source in (offered[0], offered[2]):
            answer = self.install(source)
            self.assertTrue(answer['ok'], answer)
            self.assertEqual([], answer['more'])
        self.assertEqual(['Test.A', 'Test.C'], self.installed())

    def test_an_export_with_a_mods_folder(self):
        path = self.zip([('mods/Test.A/mod.vdf', VDF.format('Test.A')), ('mods/Test.B/mod.vdf', VDF.format('Test.B'))])
        self.assertTrue(self.install(path)['ok'])
        self.assertEqual(['Test.A', 'Test.B'], self.installed())

    def test_a_file_that_leads_outside_refuses_the_archive(self):
        mod = ('Test.One/mod.vdf', VDF.format('Test.One'))
        before = self.files()
        for name in ('../evil.txt', 'Test.One/../../evil.txt', '..\\evil.txt', '/evil.txt', 'C:/evil.txt', 'C:evil.txt', 'Test.One/mod.vdf:evil'):
            with self.subTest(name):
                path = self.zip([mod, (name, 'x')])
                for source in (path, path / 'Test.One'):
                    answer = self.install(source)
                    self.assertFalse(answer['ok'])
                    self.assertIn('outside', answer['errors'][0]['message'])
                path.unlink()
                self.assertEqual(before, self.files())

    def test_what_fails_leaves_nothing_behind(self):
        mod = ('Test.One/mod.vdf', VDF.format('Test.One'))
        broken = self.zip([mod, ('Test.One/a.txt', 'findme' * 9)], 'Broken.zip')
        broken.write_bytes(broken.read_bytes().replace(b'findme', b'xxxxxx', 1))
        for path in (broken, self.zip([mod, mod], 'Twice.zip'), self.zip([('readme.txt', 'x')], 'Nothing.zip')):
            with self.subTest(path.name):
                answer = self.install(path)
                self.assertFalse(answer['ok'])
                self.assertIn(path.name, answer['errors'][0]['message'])
        with mock.patch.object(redeploy, 'install', side_effect=OSError('disk')):
            self.assertFalse(self.install(self.zip([mod]))['ok'])
        self.assertEqual([], self.installed())

    def test_plugins_of_the_archive(self):
        path = self.zip([('Test.One/mod.vdf', VDF.format('Test.One')), ('Test.One/part.dll', 'x'), ('bin/Tool.dll', 'tool'), ('readme.txt', 'x')])
        plan = self.install(path, '--dry-run')
        self.assertEqual(str(path / 'Test.One'), plan['source'])
        self.assertEqual([str(path / 'bin/Tool.dll')], plan['plugins'])
        alone = self.install(self.zip([('Tool.dll', 'tool')], 'Alone.zip'), '--dry-run')
        self.assertNotIn('source', alone)
        self.assertEqual([str(self.root / 'Alone.zip/Tool.dll')], alone['plugins'])
        loose = self.root / 'Loose.dll'
        loose.write_bytes(b'loose')
        seen = []
        with mock.patch.object(replug, 'install', side_effect=lambda game, files: seen.append([(Path(f).name, Path(f).read_bytes()) for f in files]) or {'ok': True}):
            for sources in (plan['plugins'], [path, loose]):
                self.assertTrue(self.run_worker(replug, 'install', *sources)['ok'])
        self.assertEqual([[('Tool.dll', b'tool')], [('Tool.dll', b'tool'), ('Loose.dll', b'loose')]], seen)
        self.assertFalse(self.run_worker(replug, 'install', self.zip([('a.txt', 'x')], 'None.zip'))['ok'])


if __name__ == '__main__':
    unittest.main()

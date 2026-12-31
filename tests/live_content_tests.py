"""RePlug installs, updates and removes the data files a plugin needs. Usage: python tests/live_content_tests.py"""

from pathlib import Path
import json
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/ReDeploy/scripts'))
import universal_replug as replug  # noqa: E402
from universal_transactions import keeping  # noqa: E402

PLUGIN = ROOT / 'plugins/live_content'


class DataFiles(unittest.TestCase):
    """A game folder made for the test, and a copy of the parts of RUT the installer reads."""

    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.rut, self.game = Path(work.name).resolve() / 'rut', Path(work.name).resolve() / 'game'
        profiles = json.loads(replug.PROFILES.read_text(encoding='utf-8'))['games'].values()
        profile = next(g for g in profiles if g.get('pluginDir'))
        self.write(self.game / profile['executable'], b'')
        self.dll = self.rut / 'plugins/sample/Sample.dll'
        self.write(self.dll, b'dll 1')
        self.write(self.rut / 'data/a.json', b'a 1')
        self.write(self.rut / 'data/b.bin', b'b 1')
        self.describe(('data/a.json', 'platform/sample/a.json'), ('data/b.bin', 'platform/sample/tools/b.bin'))
        for name, value in (('ROOT', self.rut), ('BUNDLED', self.rut / 'plugins')):
            self.patch(name, value)
        self.patch('_running', lambda root: False)
        self.patch('_check_plugin', lambda layout, source: None)  # the DLL here is not a real one
        self.a, self.b = self.game / 'platform/sample/a.json', self.game / 'platform/sample/tools/b.bin'

    def patch(self, name, value):
        patcher = mock.patch.object(replug, name, value)
        patcher.start()
        self.addCleanup(patcher.stop)

    @staticmethod
    def write(path, data):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def describe(self, *data, folder='sample', dll='Sample.dll'):
        info = dict(format=replug.INFO_FORMAT, label=folder, about='A test plugin.', files=[dll])
        info['data'] = [{'from': source, 'to': to} for source, to in data]
        self.write(self.rut / 'plugins' / folder / replug.INFO, json.dumps(info).encode())

    def install(self):
        return replug.install(self.game, [self.dll])

    def record(self):
        return replug._receipt(replug.Layout(self.game))

    def files(self):
        """Every file of the game with its content, without the journals and the record."""
        paths = (p for p in self.game.rglob('*') if p.is_file())
        return {p.relative_to(self.game).as_posix(): p.read_bytes() for p in paths if replug.STATE not in p.parts}

    def refused(self, call, text):
        before = self.files()
        with self.assertRaisesRegex(replug.Refused, text):
            call()
        self.assertEqual(self.files(), before)

    def test_install_records_and_remove_deletes(self):
        before = self.files()
        self.install()
        self.assertEqual((self.a.read_bytes(), self.b.read_bytes()), (b'a 1', b'b 1'))
        rows = self.record()['sample.dll']['data']
        self.assertEqual([r['path'] for r in rows], ['platform/sample/a.json', 'platform/sample/tools/b.bin'])
        self.assertEqual([r['sha256'] for r in rows], [replug._sha(self.a), replug._sha(self.b)])
        json.dumps(replug.listing(self.game))
        replug.remove(self.game, ['Sample.dll'])
        self.assertEqual(self.files(), before)
        self.assertEqual(self.record(), {})

    def test_update_replaces_adds_and_drops(self):
        self.install()
        self.write(self.rut / 'data/a.json', b'a 2')
        self.write(self.rut / 'data/c.txt', b'c 1')
        self.describe(('data/a.json', 'platform/sample/a.json'), ('data/c.txt', 'platform/sample/c.txt'))
        self.install()
        self.assertEqual(self.a.read_bytes(), b'a 2')
        self.assertFalse(self.b.exists())
        self.assertTrue((self.game / 'platform/sample/c.txt').is_file())
        self.assertEqual(len(self.record()['sample.dll']['data']), 2)

    def test_a_file_that_was_there_comes_back(self):
        self.write(self.a, b'mine')
        self.install()
        self.install()
        self.assertEqual(self.a.read_bytes(), b'a 1')
        replug.remove(self.game, ['Sample.dll'])
        self.assertEqual(self.a.read_bytes(), b'mine')

    def test_dropped_entry_puts_the_earlier_file_back(self):
        self.write(self.b, b'mine')
        self.install()
        self.describe(('data/a.json', 'platform/sample/a.json'))
        self.install()
        self.assertEqual(self.b.read_bytes(), b'mine')

    def test_changed_file_is_kept(self):
        self.install()
        self.a.write_bytes(b'edited')
        self.refused(self.install, 'changed after RUT installed it')
        self.refused(lambda: replug.remove(self.game, ['Sample.dll']), 'changed after RUT installed it')

    def test_missing_backup_refuses_removal(self):
        self.write(self.a, b'mine')
        self.install()
        for backup in (self.game / replug.STATE / 'original').iterdir():
            backup.unlink()
        self.refused(lambda: replug.remove(self.game, ['Sample.dll']), 'is missing from')

    def test_deleted_file_does_not_stop_removal(self):
        self.install()
        self.a.unlink()
        replug.remove(self.game, ['Sample.dll'])
        self.assertFalse(self.b.exists())

    def test_missing_source_is_refused_and_not_offered(self):
        (self.rut / 'data/b.bin').unlink()
        self.refused(self.install, 'does not have its file data/b.bin')
        offered = replug.listing(self.game)['bundled']
        json.dumps(offered)
        self.assertEqual(offered[0]['sources'], [])

    def test_file_of_another_plugin_is_refused(self):
        self.install()
        self.write(self.rut / 'plugins/other/Other.dll', b'dll 2')
        self.describe(('data/b.bin', 'Platform/Sample/A.json'), folder='other', dll='Other.dll')
        other = self.rut / 'plugins/other/Other.dll'
        self.refused(lambda: replug.install(self.game, [other]), 'belongs to another plugin')

    def test_two_new_plugins_cannot_share_a_file(self):
        self.write(self.rut / 'plugins/other/Other.dll', b'dll 2')
        self.describe(('data/b.bin', 'platform/sample/a.json'), folder='other', dll='Other.dll')
        other = self.rut / 'plugins/other/Other.dll'
        if loader := replug.Layout(self.game).loader:
            self.write(loader, b'loader')
        self.refused(lambda: replug.install(self.game, [self.dll, other]), 'belongs to another plugin')

    def test_paths_outside_are_rejected(self):
        for source, to in (
            ('../secret', 'platform/x'),
            ('data/a.json', '../x'),
            ('data/a.json', 'C:/x'),
            ('data/a.json', '/x'),
            ('data/a.json', replug.STATE + '/installed.json'),
        ):
            with self.subTest(source=source, to=to):
                self.describe((source, to))
                with self.assertRaises(ValueError):
                    replug.read_info(self.rut / 'plugins/sample' / replug.INFO)

    @keeping(True)
    def test_rollback_of_install_and_remove(self):
        self.write(self.a, b'mine')
        before = self.files()
        first = self.install()
        after = self.files()
        second = replug.remove(self.game, ['Sample.dll'])
        replug.rollback(self.game, second['transaction'])
        self.assertEqual(self.files(), after)
        replug.rollback(self.game, first['transaction'])
        self.assertEqual(self.files(), before)

    def test_record_from_before_data_files(self):
        self.install()
        path = self.game / replug.STATE / 'installed.json'
        value = json.loads(path.read_text(encoding='utf-8'))
        del value['plugins']['sample.dll']['data']
        path.write_text(json.dumps(value), encoding='utf-8')
        self.a.unlink()
        self.b.unlink()
        self.install()
        self.assertEqual(len(self.record()['sample.dll']['data']), 2)


class LiveContent(unittest.TestCase):
    @unittest.skipUnless(
        all(p.is_file() for p in (PLUGIN / 'ResourceLiveContent.dll',
                                  *(d['source'] for d in replug.read_info(PLUGIN / replug.INFO)['data']))),
        'the plugin or its packer is not built')
    def test_real_plugin_goes_in_and_out(self):
        profiles = json.loads(replug.PROFILES.read_text(encoding='utf-8'))['games'].values()
        for profile in (g for g in profiles if g.get('pluginDir')):
            with (
                self.subTest(game=profile['label']),
                tempfile.TemporaryDirectory() as work,
                mock.patch.object(replug, '_running', return_value=False),
            ):
                game = Path(work)
                DataFiles.write(game / profile['executable'], b'')
                dll = PLUGIN / 'ResourceLiveContent.dll'
                replug.install(game, [dll])
                data = replug.read_info(PLUGIN / replug.INFO)['data']
                for entry in data:
                    self.assertEqual((game / entry['to']).read_bytes(), entry['source'].read_bytes())
                replug.remove(game, [dll.name])
                left = [p for p in game.rglob('*') if p.is_file() and replug.STATE not in p.parts]
                self.assertEqual(left, [game / profile['executable']])


if __name__ == '__main__':
    unittest.main()

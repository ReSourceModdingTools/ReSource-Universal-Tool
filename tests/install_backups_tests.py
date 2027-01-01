"""What stays of an install: nothing with backups off, except files of others; a compressed copy with backups on."""

from pathlib import Path
from unittest import mock
import json
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = str(ROOT / 'foundation' / 'scripts')
sys.path.insert(0, SCRIPTS)
import rut_pack  # noqa: E402
import rut_paths  # noqa: E402
import rut_scratch  # noqa: E402

rut_paths.bootstrap()
import universal_transactions as transactions  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402
import universal_replug as replug  # noqa: E402
from universal_transactions import Store, keeping  # noqa: E402

STORE = Store('.store', 'test-', 'test/1')
MOD = '"Mod"\n{{\n\t"name"\t\t"{0}"\n\t"id"\t\t"{0}"\n\t"author"\t\t"a"\n\t"description"\t\t"d"\n\t"version"\t\t"{1}"\n}}\n'

# A change that is stopped right after the journal says it is done, before the copies are compressed or deleted.
STOPPED = """
import os, sys
sys.path.insert(0, sys.argv[1])
import universal_transactions as t
t.Store._settle = lambda *_: os._exit(7)
with t.keeping(sys.argv[3] == 'on'), t.Store('.store', 'test-', 'test/1').begin(sys.argv[2], 'install', 'x') as change:
    change.change('a', data=b'new')
"""


def closed(game):
    pass


class Base(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.game = Path(folder.name)
        self.settings = self.game / 'settings.json'
        patch = mock.patch.dict(os.environ, RUT_SETTINGS=str(self.settings))
        patch.start()
        self.addCleanup(patch.stop)

    def put(self, **files):
        for name, text in files.items():
            (self.game / name).write_text(text, newline='')

    def change(self, action='install', **files):
        with STORE.begin(self.game, action, 'x') as txn:
            for name, text in files.items():
                txn.change(name, None if text is None else text.encode())
        return txn

    def text(self, name):
        path = self.game / name
        return path.read_text() if path.is_file() else None

    def kept(self, txn):
        """The files a transaction still holds, without the journal and its lock."""
        return sorted(p.relative_to(txn.folder).as_posix() for p in txn.folder.rglob('*') if p.is_file() and p.parent != txn.folder)

    def row(self, txn):
        return next(r for r in STORE.history(self.game) if r['id'] == txn.id)


class Off(Base):
    def test_the_setting_is_off_until_it_is_turned_on(self):
        self.assertFalse(transactions.keeps_backups())
        self.settings.write_text(json.dumps({transactions.KEEP: True}))
        self.assertTrue(transactions.keeps_backups())
        with keeping(False):
            self.assertFalse(transactions.keeps_backups())
        defaults = json.loads((ROOT / 'foundation/profiles/universal-settings-defaults.json').read_text(encoding='utf-8-sig'))
        self.assertIs(defaults['settings'][transactions.KEEP]['default'], False)

    def test_what_rut_wrote_is_not_kept(self):
        self.change(a='1', b='1')
        txn = self.change(a='2', b=None)
        self.assertEqual(self.kept(txn), [])
        row = self.row(txn)
        self.assertEqual((row['can_rollback'], row['no_backup'], row['can_restore'], row['backup']['bytes']), (False, True, False, 0))
        with self.assertRaisesRegex(ValueError, 'no backup'):
            STORE.rollback(self.game, txn.id, closed)

    def test_a_file_of_others_is_kept_and_comes_back(self):
        self.change(b='rut 1')
        self.put(a='stock', c='mine')
        txn = self.change(a='rut', b='rut 2', c=None)
        self.assertEqual([Path(n).stem for n in self.kept(txn)], ['a', 'c'])
        self.assertTrue(self.row(txn)['can_restore'])
        later = self.change(a='rut later')  # over RUT's own file: nothing of others is lost here
        self.assertEqual(self.kept(later), [])
        STORE.restore(self.game, txn.id, closed)
        self.assertEqual([self.text(n) for n in 'abc'], ['stock', 'rut 2', 'mine'])
        again = self.change(a='rut again')  # what was put back is still a file of others
        self.assertEqual([Path(n).stem for n in self.kept(again)], ['a'])

    def test_a_caller_that_is_done_leaves_what_the_setting_keeps(self):
        self.change(b='rut 1')
        self.put(a='stock')
        with keeping(True):
            txn = self.change(a='rut', b='rut 2')
            STORE.release(self.game, txn.id)
            self.assertEqual([Path(n).stem for n in self.kept(txn)], ['a', 'b'])
        STORE.release(self.game, txn.id)
        self.assertEqual([Path(n).stem for n in self.kept(txn)], ['a'])
        self.assertEqual((self.row(txn)['can_rollback'], self.row(txn)['can_restore']), (False, True))
        STORE.restore(self.game, txn.id, closed)
        self.assertEqual([self.text(n) for n in 'ab'], ['stock', 'rut 2'])

    def test_a_restore_does_not_discard_later_work(self):
        self.put(a='stock')
        txn = self.change(a='rut')
        self.put(a='mine')
        with self.assertRaisesRegex(ValueError, 'would discard'):
            STORE.restore(self.game, txn.id, closed)
        self.assertEqual(self.text('a'), 'mine')

    def test_a_change_that_lost_nothing_can_be_undone(self):
        txn = self.change(a='new')
        STORE.rollback(self.game, txn.id, closed)
        self.assertIsNone(self.text('a'))

    def test_a_failure_in_the_middle_puts_everything_back(self):
        self.change(a='1', b='1')
        with self.assertRaisesRegex(OSError, 'full'), STORE.begin(self.game, 'install', 'x') as txn:
            txn.change('a', b'2')
            txn.change('b')
            raise OSError('full')
        self.assertEqual([self.text(n) for n in 'ab'], ['1', '1'])
        self.assertEqual(self.kept(txn), [])


class CommandLine(Base):
    """--backup counts before the setting; the practice folder of the lessons uses it."""

    def mod_change(self, *more):
        folder = self.game / 'mods' / 'practice'
        folder.mkdir(parents=True, exist_ok=True)
        (folder / 'mod.vdf').write_text(MOD.format('practice', '1'), newline='')
        with mock.patch.object(redeploy, '_game_closed'), mock.patch.object(redeploy, 'game_root', return_value=self.game), \
                mock.patch('builtins.print') as said:
            for action in ('enable', 'disable'):  # the first makes the list of mods, the second replaces it
                self.assertEqual(redeploy.main([action, '--mod', 'practice', '--game', str(self.game), *more]), 0, said.call_args)
        return redeploy.history(self.game)['transactions'][0]

    def test_on_beats_the_setting(self):
        self.assertTrue(self.mod_change('--backup', 'on')['can_rollback'])

    def test_off_beats_the_setting(self):
        self.settings.write_text(json.dumps({transactions.KEEP: True}))
        self.assertFalse(self.mod_change('--backup', 'off')['can_rollback'])

    def test_without_it_the_setting_counts(self):
        self.settings.write_text(json.dumps({transactions.KEEP: True}))
        self.assertTrue(self.mod_change()['can_rollback'])

    def test_plugins_take_it_too(self):
        for word, kept in (('on', True), ('off', False)):
            with mock.patch.object(replug, 'history', lambda _: {'ok': True, 'kept': transactions.keeps_backups()}), \
                    mock.patch('builtins.print') as said:
                replug.main(['history', '--game', str(self.game), '--backup', word])
            self.assertEqual(json.loads(said.call_args[0][0])['kept'], kept)


class On(Base):
    def setUp(self):
        super().setUp()
        self.settings.write_text(json.dumps({transactions.KEEP: True}))

    def test_the_backup_is_compressed_and_undone(self):
        text = 'the same line\n' * 100000
        self.put(a=text, b='b')
        txn = self.change(a='2', b=None, c='c')
        self.assertFalse((txn.folder / STORE.before).exists())
        backup = self.row(txn)['backup']
        self.assertEqual((backup['files'], backup['compressed']), (2, True))
        self.assertLess(backup['bytes'], len(text) // 10)
        back = STORE.rollback(self.game, txn.id, closed)
        self.assertEqual([self.text(n) for n in 'abc'], [text, 'b', None])
        self.assertEqual(self.kept(txn), [])
        self.assertEqual(self.row(txn)['backup']['bytes'], 0)
        STORE.rollback(self.game, back['transaction'], closed)
        self.assertEqual([self.text(n) for n in 'abc'], ['2', None, 'c'])

    def test_a_damaged_backup_changes_nothing(self):
        self.put(a='1' * 5000, b='1')
        for damage in (lambda data: data[: len(data) // 2], lambda data: data[:-6] + bytes(6), lambda data: b''):
            txn = self.change(a='2', b='2')
            copy = txn.folder / next(r['compressed'] for r in txn.journal['files'] if r['path'] == 'a')
            whole = copy.read_bytes()
            copy.write_bytes(damage(whole))
            with self.assertRaisesRegex(ValueError, 'damaged: a'):
                STORE.rollback(self.game, txn.id, closed)
            self.assertEqual([self.text(n) for n in 'ab'], ['2', '2'])
            copy.write_bytes(whole)
            STORE.rollback(self.game, txn.id, closed)

    def test_a_copy_that_reads_back_wrong_leaves_the_loose_one(self):
        self.put(a='1')
        with mock.patch.object(rut_pack.Packed, 'write', side_effect=ValueError('damaged')):
            txn = self.change(a='2')
        self.assertEqual(self.kept(txn), ['before/a'])
        self.assertTrue(self.row(txn)['can_rollback'])
        self.change(b='1')  # the next change tries again
        self.assertTrue(self.kept(txn)[0].startswith('compressed/a.'))
        STORE.rollback(self.game, txn.id, closed)
        self.assertEqual(self.text('a'), '1')

    def test_deleting_a_backup(self):
        self.put(a='1')
        txn = self.change(a='2')
        self.assertGreater(STORE.delete_backup(self.game, txn.id)['bytes'], 0)
        self.assertEqual((self.kept(txn), self.text('a')), ([], '2'))
        self.assertTrue(self.row(txn)['no_backup'])
        with self.assertRaisesRegex(ValueError, 'Not a transaction id'):
            STORE.delete_backup(self.game, '../x')

    def test_gzip_when_python_has_no_zstandard(self):
        self.put(a='1')
        with mock.patch.object(rut_pack, 'zstd', None):
            txn = self.change(a='2')
            self.assertEqual(self.kept(txn), ['compressed/a.gz'])
        STORE.rollback(self.game, txn.id, closed)
        self.assertEqual(self.text('a'), '1')


class Older(Base):
    def old(self, **files):
        """A transaction as RUT made it before backups were compressed."""
        with mock.patch.object(Store, '_settle'), keeping(True):
            txn = self.change(**files)
        path = txn.folder / STORE.journal
        journal = json.loads(path.read_text())
        del journal['keep']
        path.write_text(json.dumps(journal))
        return txn

    def test_a_loose_backup_stays_and_is_undone(self):
        self.put(a='1')
        txn = self.old(a='2')
        self.change(b='1')
        self.assertEqual(self.kept(txn), ['before/a'])
        STORE.rollback(self.game, txn.id, closed)
        self.assertEqual(self.text('a'), '1')

    def test_compressing_the_loose_ones(self):
        text = 'line\n' * 10000
        self.put(a=text)
        first = self.old(a='2')
        second = self.old(a='3')
        STORE.rollback(self.game, second.id, closed)
        (second.folder / STORE.before).mkdir()
        (second.folder / STORE.before / 'a').write_text('2')  # an older RUT left the copies of what it rolled back
        value = STORE.compress_backups(self.game)
        self.assertEqual((value['backups'], value['bytes_before'], value['problems']), (2, len(text) + 1, []))
        self.assertLess(value['bytes_after'], 1000)
        self.assertEqual(self.kept(second), [])
        STORE.rollback(self.game, first.id, closed)
        self.assertEqual(self.text('a'), text)


class Stopped(Base):
    def stop(self, setting):
        self.put(a='old')
        self.assertEqual(subprocess.run([sys.executable, '-c', STOPPED, SCRIPTS, str(self.game), setting]).returncode, 7)
        return next(p for p in (self.game / STORE.folder).iterdir())

    def test_the_next_change_finishes_it(self):
        for setting in ('on', 'off'):
            folder = self.stop(setting)
            self.assertTrue((folder / STORE.before / 'a').is_file())
            self.change(b=setting)
            self.assertFalse((folder / STORE.before).exists())
            row = next(r for r in STORE.history(self.game) if r['id'] == folder.name)
            self.assertEqual(row['backup']['files'], 1)  # with backups off too: the file was not RUT's
            STORE.rollback(self.game, folder.name, closed)
            self.assertEqual(self.text('a'), 'old')
            rut_scratch.remove(self.game / STORE.folder)


class Mods(Base):
    """ReDeploy itself, with backups off."""

    def setUp(self):
        super().setUp()
        self.home = self.game / 'game'
        (self.home / 'platform/scripts').mkdir(parents=True)
        for patch in (mock.patch.object(redeploy, '_game_closed'), mock.patch.object(redeploy, 'refresh_voices', return_value=[])):
            patch.start()
            self.addCleanup(patch.stop)

    def source(self, version, **files):
        root = self.game / f'source{version}' / 'Test.Mod'
        for name, text in {'mod.vdf': MOD.format('Test.Mod', version), **{f'data/{k}.txt': v for k, v in files.items()}}.items():
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).write_text(text)
        return root

    def install(self, source, **options):
        value = redeploy.install(self.home, source, **options)
        self.assertTrue(value['ok'], value.get('errors'))

    def loose(self):
        return [p for p in (self.home / redeploy.BACKUP_DIR).rglob('*')
                if p.is_file() and p.name not in (redeploy.BACKUPS.journal, redeploy.BACKUPS.lock)]

    def test_install_update_and_remove_keep_nothing(self):
        self.install(self.source(1, a='1', b='1'))
        self.install(self.source(2, a='2'), replace=True)
        self.assertFalse((self.home / 'mods/Test.Mod/data/b.txt').exists())
        redeploy.remove(self.home, 'Test.Mod')
        self.assertFalse((self.home / 'mods/Test.Mod').exists())
        self.assertEqual(self.loose(), [])

    def test_a_mod_of_the_user_comes_back(self):
        self.install(self.source(1, a='1'))
        mine = self.home / 'mods/Test.Mod/data/mine.txt'
        mine.write_text('mine')
        txn = redeploy.remove(self.home, 'Test.Mod')['transaction']
        self.assertFalse(mine.exists())
        self.assertEqual(len(self.loose()), 1)
        value = redeploy.restore(self.home, txn)
        self.assertEqual((value['files'], mine.read_text()), (['mods/Test.Mod/data/mine.txt'], 'mine'))


if __name__ == '__main__':
    unittest.main()

"""A failed change of game files puts every file back, also when 1 of them is in use."""

from pathlib import Path
from unittest import mock
import os
import subprocess
import sys
import tempfile
import unittest

SCRIPTS = str(Path(__file__).resolve().parents[1] / 'foundation' / 'scripts')
sys.path.insert(0, SCRIPTS)
import universal_transactions as transactions  # noqa: E402
from universal_transactions import Change, Store, until_released  # noqa: E402

STORE = Store('.store', 'test-', 'test/1')
REPLACE = os.replace


class SameContent(unittest.TestCase):
    def test_a_file_is_read_only_when_it_must_be_and_once(self):
        with tempfile.TemporaryDirectory() as folder:
            top, big = Path(folder), b'x' * (transactions.HEAD + 9)
            for name, data in (('a', big), ('b', big), ('c', big[:-1] + b'y'), ('d', big + b'z'), ('e', b'y' + big[1:]), ('s', b'1'), ('t', b'2')):
                (top / name).write_bytes(data)
            os.link(top / 'a', top / 'linked')
            read, hashed = [], transactions.hashlib.sha256

            def told(*args):
                read.append(1)
                return hashed(*args)

            with mock.patch.object(transactions.hashlib, 'sha256', told):
                same = lambda one, other: transactions.same_content(top / one, top / other)  # noqa: E731
                with mock.patch('builtins.open', side_effect=AssertionError('read')):
                    self.assertTrue(same('a', 'linked'))
                    self.assertFalse(same('a', 'd'))
                self.assertFalse(same('a', 'e'))
                self.assertFalse(same('s', 't'))
                self.assertEqual(len(read), 0)
                for _ in range(3):
                    self.assertTrue(same('a', 'b'))
                    self.assertFalse(same('a', 'c'))
            self.assertEqual(len(read), 3)


class Undo(unittest.TestCase):
    def attempt(self, locked):
        """Changes a, b, c while the files in locked refuse to be replaced from the given call on."""
        with tempfile.TemporaryDirectory() as folder:
            game, calls = Path(folder), {}
            for name in 'abc':
                (game / name).write_text('old ' + name)

            def replace(source, target):
                name = Path(target).name
                calls[name] = calls.get(name, 0) + (Path(target).parent == game)
                if calls[name] >= locked.get(name, 99):
                    raise PermissionError(name + ' is in use')
                REPLACE(source, target)

            with mock.patch('os.replace', replace), self.assertRaises((OSError, RuntimeError)) as caught:
                with STORE.begin(game, 'install', 'x') as change:
                    change.change('new', data=b'new')
                    for name in 'abc':
                        change.change(name, data=b'changed')
            return {path.name: path.read_text() for path in game.iterdir() if path.is_file()}, str(caught.exception)

    def test_file_in_use(self):
        for name in 'abc':
            files, _ = self.attempt({name: 1})
            self.assertEqual(files, {'a': 'old a', 'b': 'old b', 'c': 'old c'})

    def test_file_that_cannot_be_put_back(self):
        files, message = self.attempt({'b': 2, 'c': 1})
        self.assertEqual(files, {'a': 'old a', 'b': 'changed', 'c': 'old c'})
        self.assertIn('Could not be put back: b', message)


# Installs over a scratch game: replaces a, changes b 2 times, deletes c, adds new/deep/d. The program ends without any
# clean up at the given step of a file operation, as when it is stopped from outside.
STOPPED = """
import os, shutil, sys
sys.path.insert(0, sys.argv[1])
from pathlib import Path
from universal_transactions import Change, Store
import universal_transactions
game, left = Path(sys.argv[2]), [int(sys.argv[3])]
def stop(work):
    def step(*args, **named):
        left[0] -= 1
        if left[0] == 0:
            os._exit(7)
        out = work(*args, **named)
        left[0] -= 1
        if left[0] == 0:
            os._exit(7)
        return out
    return step
os.replace, os.link, shutil.move, shutil.copyfile, Path.unlink, Path.touch = map(
    stop, (os.replace, os.link, shutil.move, shutil.copyfile, Path.unlink, Path.touch))
universal_transactions._fill = stop(universal_transactions._fill)
add = universal_transactions.Transaction._add
def torn(self, rows):  # the journal can end in the middle of a line
    left[0] -= 1
    if left[0] == 0:
        with (self.folder / self.store.added).open('ab') as out:
            out.write(b'[[0, {"path": "a", "exi')
        os._exit(7)
    add(self, rows)
universal_transactions.Transaction._add = torn
with Store('.store', 'test-', 'test/1').begin(game, 'install', 'x') as change:
    change.change('a', source=game / 'source')
    change.change('b', data=b'first')
    change.change('b', data=b'second')
    change.change('c')
    change.change('new/deep/d', data=b'd')
    change.changes([Change('e'), Change('f', source=game / 'source'), Change('sub/g', data=b'g'), Change('more/h', data=b'h'),
                    Change('more/i', data=b'i'), Change('f', data=b'again'), Change('b', data=b'third')])
"""


class Stopped(unittest.TestCase):
    def files(self, game):
        return {p.relative_to(game).as_posix(): p.read_bytes() for p in game.rglob('*')
                if p.is_file() and '.store' not in p.parts}

    def test_install_stopped_at_any_step_is_undone(self):
        step, undone = 0, 0
        while True:
            step += 1
            with tempfile.TemporaryDirectory() as folder:
                game = Path(folder)
                for name in ('a', 'b', 'c', 'e', 'f', 'source', 'sub/g'):
                    (game / name).parent.mkdir(exist_ok=True)
                    (game / name).write_text('old ' + name)
                old = self.files(game)
                code = subprocess.run([sys.executable, '-c', STOPPED, SCRIPTS, folder, str(step)]).returncode
                if code == 0:
                    break
                self.assertEqual(code, 7)
                for row in STORE.history(game):
                    self.assertTrue(row['can_rollback'], step)
                    STORE.rollback(game, row['id'], lambda game: None)
                    undone += 1
                    self.assertFalse(next(r for r in STORE.history(game) if r['id'] == row['id'])['can_rollback'])
                self.assertEqual(self.files(game), old, step)
        self.assertGreater(undone, 40)

    def test_running_install_is_left_alone(self):
        with tempfile.TemporaryDirectory() as folder:
            game = Path(folder)
            with STORE.begin(game, 'install', 'x') as change:
                change.change('new', data=b'new')
                self.assertFalse(STORE.history(game)[0]['can_rollback'])
                with self.assertRaisesRegex(ValueError, 'still running'):
                    STORE.rollback(game, change.id, lambda game: None)
            self.assertTrue(STORE.history(game)[0]['can_rollback'])

    def test_change_made_after_the_stop_is_kept(self):
        with tempfile.TemporaryDirectory() as folder:
            game = Path(folder)
            for name in ('a', 'b', 'c', 'e', 'f', 'source', 'sub/g'):
                (game / name).parent.mkdir(exist_ok=True)
                (game / name).write_text('old ' + name)
            subprocess.run([sys.executable, '-c', STOPPED, SCRIPTS, folder, '25'])
            (game / 'a').write_text('mine')
            with self.assertRaisesRegex(ValueError, 'Files changed after'):
                STORE.rollback(game, STORE.history(game)[0]['id'], lambda game: None)
            self.assertEqual((game / 'a').read_text(), 'mine')

    def test_many_files_are_read_and_noted_once(self):
        """N files in 1 go: the journal is written whole when it begins and ends, and no file is read 2 times."""
        with tempfile.TemporaryDirectory() as folder, tempfile.TemporaryDirectory() as new:
            game, wanted = Path(folder), []
            for number in range(60):
                route = f'dir{number % 7}/{number}'
                (Path(new) / str(number)).write_bytes(b'new %d' % number)
                if number % 2:
                    (game / route).parent.mkdir(exist_ok=True)
                    (game / route).write_bytes(b'old %d' % number)
                wanted.append(Change(route, source=Path(new) / str(number)))
            old, whole, hashed = self.files(game), [], []
            write, sha256 = Store._write, transactions.sha256
            with mock.patch.object(Store, '_write', lambda *a: (whole.append(1), write(*a))[1]), \
                    mock.patch.object(transactions, 'sha256', lambda path: (hashed.append(path), sha256(path))[1]), until_released():
                with STORE.begin(game, 'install', 'x') as change:
                    change.changes(wanted)
                    change.journal['note'] = 'kept'
            self.assertEqual((len(whole), len(hashed)), (2, 30))
            self.assertFalse((change.folder / STORE.added).exists())
            rows = {row['path']: row for row in STORE._read(change.folder)['files']}
            self.assertEqual(rows['dir1/1']['sha256_after'], sha256(game / 'dir1/1'))
            self.assertEqual(self.files(game), {want.route: want.source.read_bytes() for want in wanted})
            STORE.rollback(game, change.id, lambda game: None)
            self.assertEqual(self.files(game), old)
            self.assertFalse([path for path in game.iterdir() if path.name in ('dir0', 'dir2') and not any(path.iterdir())])

    def test_a_copy_that_its_caller_still_holds_is_never_compressed(self):
        with tempfile.TemporaryDirectory() as folder:
            game = Path(folder)
            (game / 'a').write_text('old')
            with mock.patch.object(transactions, 'pack', side_effect=AssertionError('compressed')), \
                    mock.patch.object(transactions, 'keeps_backups', return_value=False):
                with until_released(), STORE.begin(game, 'install', 'x') as first:
                    first.change('a', data=b'1', edited=True)
                with STORE.begin(game, 'install', 'y') as second:  # does not finish the first
                    second.change('b', data=b'2')
                self.assertTrue(STORE.can_undo(game, first.id))
                STORE.release(game, first.id)
                self.assertFalse((first.folder / STORE.before).exists())
            with until_released(), STORE.begin(game, 'install', 'x') as left:
                left.change('a', data=b'3', edited=True)
            with mock.patch('rut_scratch._runs', return_value=False), STORE.begin(game, 'install', 'y'):
                pass  # the program that held it has ended: the next change finishes it
            self.assertFalse((left.folder / STORE.before).exists())

    def test_a_made_file_is_not_kept_and_made_again(self):
        with tempfile.TemporaryDirectory() as folder:
            game = Path(folder)
            (game / 'part').write_text('1')
            (game / 'made').write_text('from 1')
            with STORE.begin(game, 'install', 'x') as change:
                change.change('part', data=b'2')
                change.change('made', data=b'from 2', made=True)
                self.assertTrue((change.folder / STORE.before / 'made').is_file())  # until the change is complete
            self.assertFalse((change.folder / STORE.before / 'made').exists())
            with self.assertRaisesRegex(ValueError, 'made again'):
                STORE.rollback(game, change.id, lambda game: None)
            self.assertEqual(self.files(game), {'part': b'2', 'made': b'from 2'})
            STORE.rollback(game, change.id, lambda game: None,
                           lambda txn: txn.change('made', b'from ' + (game / 'part').read_bytes(), made=True))
            self.assertEqual(self.files(game), {'part': b'1', 'made': b'from 1'})


class Hashes(unittest.TestCase):
    def test_a_file_is_read_once_until_it_changes(self):
        with tempfile.TemporaryDirectory() as folder:
            path, other = Path(folder, 'a'), Path(folder, 'b')
            path.write_bytes(b'one')
            first = transactions.sha256(path)
            os.link(path, other)
            with mock.patch('builtins.open', side_effect=AssertionError('read again')):
                self.assertEqual([transactions.sha256(path), transactions.sha256(other)], [first] * 2)
            path.write_bytes(b'two')
            os.utime(path, ns=(1, 1))
            self.assertEqual(transactions.sha256(path), transactions.hashlib.sha256(b'two').hexdigest())


if __name__ == '__main__':
    unittest.main()

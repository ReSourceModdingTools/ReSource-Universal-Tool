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
from universal_transactions import Store  # noqa: E402

STORE = Store('.store', 'test-', 'test/1')
REPLACE = os.replace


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
from universal_transactions import Store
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
os.replace, shutil.move, shutil.copyfile, Path.unlink = map(stop, (os.replace, shutil.move, shutil.copyfile, Path.unlink))
with Store('.store', 'test-', 'test/1').begin(game, 'install', 'x') as change:
    change.change('a', source=game / 'source')
    change.change('b', data=b'first')
    change.change('b', data=b'second')
    change.change('c')
    change.change('new/deep/d', data=b'd')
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
                for name in ('a', 'b', 'c', 'source'):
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
        self.assertGreater(undone, 10)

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
            for name in ('a', 'b', 'c', 'source'):
                (game / name).write_text('old ' + name)
            subprocess.run([sys.executable, '-c', STOPPED, SCRIPTS, folder, '25'])
            (game / 'a').write_text('mine')
            with self.assertRaisesRegex(ValueError, 'Files changed after'):
                STORE.rollback(game, STORE.history(game)[0]['id'], lambda game: None)
            self.assertEqual((game / 'a').read_text(), 'mine')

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


if __name__ == '__main__':
    unittest.main()

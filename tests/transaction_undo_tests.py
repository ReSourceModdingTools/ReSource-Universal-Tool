"""A failed change of game files puts every file back, also when 1 of them is in use."""

from pathlib import Path
from unittest import mock
import os
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'foundation' / 'scripts'))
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
                calls[name] = calls.get(name, 0) + 1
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


if __name__ == '__main__':
    unittest.main()

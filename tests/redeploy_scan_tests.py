"""The list of installed mods while a running game adds and removes files."""

from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/ReDeploy/scripts'), str(ROOT / 'foundation/scripts')]
import universal_redeploy as redeploy  # noqa: E402


class Scan(unittest.TestCase):
    def test_a_file_that_goes_away_does_not_stop_the_list(self):
        with tempfile.TemporaryDirectory() as folder:
            game = Path(folder)
            (game / 'r5apex.exe').write_bytes(b'')
            mod = game / 'mods/Voices'
            mod.mkdir(parents=True)
            (mod / 'mod.vdf').write_text('"Mod"\n{\n\t"id"\t"Voices"\n\t"name"\t"Voices"\n}\n')
            stays, goes = mod / 'stays.txt', mod / 'goes.txt'
            stays.write_text('a')
            goes.write_text('b')
            walk = redeploy._walk

            def then_gone(*args):
                found = walk(*args)
                goes.unlink()
                return found

            with mock.patch.object(redeploy, '_walk', then_gone):
                mods = redeploy.scan(game, files=True)['mods']
        self.assertEqual([m['folder'] for m in mods], ['Voices'])
        self.assertEqual(mods[0]['ownership']['files'], 2)


if __name__ == '__main__':
    unittest.main()

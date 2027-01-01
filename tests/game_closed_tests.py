"""The check that a game is closed before its files change: only a program of that very folder counts."""

import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'formats' / 'scripts'), str(ROOT / 'modules' / 'ReBuild' / 'scripts')]

import universal_map_delivery_run as delivery  # noqa: E402


@unittest.skipUnless(os.name == 'nt', 'Windows only')
class GameClosed(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(self.temp.cleanup)
        name = f'rut_closed_test_{os.getpid()}.exe'
        self.folders = [Path(self.temp.name) / part for part in ('one', 'Two ü')]
        for folder in self.folders:
            folder.mkdir()
            shutil.copyfile(Path(os.environ['SystemRoot']) / 'System32' / 'PING.EXE', folder / name)
        self.name = name

    def run_in(self, folder):
        process = subprocess.Popen([str(folder / self.name), '-n', '60', '127.0.0.1'], stdout=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)

    def test_only_the_game_of_this_folder_counts(self):
        one, two = self.folders
        delivery._game_closed(one)
        self.run_in(two)
        delivery._game_closed(one)
        with self.assertRaises(delivery.GameRunning):
            delivery._game_closed(two)

    def test_a_program_whose_folder_is_unknown_counts_as_running(self):
        self.assertTrue(delivery._started_in('?', self.folders[0]))
        self.assertTrue(delivery._started_in(str(Path(self.temp.name) / 'gone' / 'x.exe'), self.folders[0]))


if __name__ == '__main__':
    unittest.main()

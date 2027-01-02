"""The check that a game is closed before its files change: only a program of that very folder counts."""

import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'formats' / 'scripts'), str(ROOT / 'modules' / 'ReBuild' / 'scripts')]

import universal_map_delivery_run as delivery  # noqa: E402
import rut_processes  # noqa: E402
from native_runtime import API  # noqa: E402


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
        return process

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
        self.run_in(self.folders[1])
        with mock.patch.object(API, 'image', side_effect=PermissionError(13, 'no')), self.assertRaises(delivery.GameRunning):
            delivery._game_closed(self.folders[0])

    def test_a_program_that_has_no_path_yet_is_asked_again(self):
        """Seen on 2027-01-02: a game that started in another folder counted as the one of this folder, and an install was undone."""
        self.run_in(self.folders[1])
        real, asked = API.image, []

        def image(api, handle):
            asked.append(handle)
            if len(asked) < 4:
                raise OSError(31, 'not yet')
            return real(api, handle)
        with mock.patch.object(API, 'image', image):
            delivery._game_closed(self.folders[0])
        self.assertEqual(len(asked), 4)

    def test_a_program_that_ended_does_not_count_while_somebody_holds_it(self):
        process = self.run_in(self.folders[0])
        process.kill()
        process.wait()  # Popen keeps its handle, so Windows keeps the process number
        delivery._game_closed(self.folders[0])

    def test_a_list_that_fails_stops_with_the_code_of_windows(self):
        import ctypes

        def fail(*_):
            raise ctypes.WinError(5)
            yield

        with mock.patch.object(rut_processes, 'entries', fail), self.assertRaisesRegex(RuntimeError, r'WinError 5\]'):
            delivery._game_closed(self.folders[0])

    def test_a_list_that_breaks_off_is_an_error(self):
        api = API()
        with self.assertRaises(OSError):
            list(rut_processes.entries(api, 2, 0, rut_processes.ProcessEntry, api.k.Process32FirstW, lambda *_: 0))

    def test_no_program_is_started_for_the_check(self):
        self.run_in(self.folders[1])
        with mock.patch.object(subprocess, 'Popen', side_effect=AssertionError('a program was started')):
            delivery._game_closed(self.folders[0])
            with self.assertRaises(delivery.GameRunning):
                delivery._game_closed(self.folders[1])


if __name__ == '__main__':
    unittest.main()

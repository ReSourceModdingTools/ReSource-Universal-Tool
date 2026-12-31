"""What is read from an installed TF|2 without a folder being asked for: its maps and its light shaders."""

import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / folder) for folder in ('app/scripts', 'foundation/scripts', 'modules/RePort/porting')]
import source_bloom  # noqa: E402
import tfc_installed  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from tfc_installed_source import map_names  # noqa: E402


class Maps(unittest.TestCase):
    def test_a_map_is_a_client_archive_of_any_language(self):
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / 'vpk').mkdir()
            for name in ('englishclient_mp_glitch.bsp.pak000_dir.vpk', 'client_mp_eden.bsp.pak000_dir.vpk',
                         'frenchclient_mp_eden.bsp.pak000_dir.vpk', 'englishclient_mp_common.bsp.pak000_dir.vpk',
                         'englishserver_mp_rise.bsp.pak000_dir.vpk', 'englishclient_frontend.bsp.pak000_dir.vpk'):
                (Path(folder) / 'vpk' / name).touch()
            self.assertEqual(map_names(folder), ['mp_eden', 'mp_glitch'])

    def test_a_missing_game_is_said_and_not_raised(self):
        with mock.patch.object(tf2port, 'find_source', return_value=None):
            answer = tfc_installed.installed_maps()
        self.assertEqual(answer['maps'], [])
        self.assertIn('was not found', answer['error'])


class Shaders(unittest.TestCase):
    def test_a_target_without_archives_is_refused(self):
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(tf2port, 'find_source', return_value=Path(folder)):
            args = SimpleNamespace(profile=None, source_game=None, target_game=Path(folder))
            with self.assertRaisesRegex(ValueError, 'No client archives'):
                source_bloom.game_shaders(args, Path(folder), source_bloom.BLOOM)


if __name__ == '__main__':
    unittest.main()

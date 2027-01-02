"""The choice of the game in the scripts. Made-up games from the data; no installed game is touched.
Usage: python tests/target_games_tests.py"""
from pathlib import Path
import contextlib
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('foundation/scripts', 'app/scripts', 'modules/ReDeploy/scripts', 'modules/ReAudition/audio_authoring')]
import game_libraries  # noqa: E402
import target_games  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402


class Games(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.at = Path(folder.name).resolve()
        self.a, self.b = target_games.targets()[:2]
        self.settings = self.at / 'settings.json'
        self.library = self.at / 'library'
        self.library.mkdir()
        for patch in (
            mock.patch.dict(os.environ, {'RUT_SETTINGS': str(self.settings), 'RUT_BUILD_GAME': '', 'RUT_SAY_GAME': ''}),
            mock.patch.object(game_libraries, 'roots', return_value=[self.library]),
            mock.patch.object(target_games, '_told', set()),
        ):
            patch.start()
            self.addCleanup(patch.stop)
        self.save()

    def save(self, **values):
        self.settings.write_text(json.dumps(values), encoding='utf-8')

    def game(self, game, place='library'):
        root = self.at / place / (game['id'] + '-build')
        root.mkdir(parents=True)
        (root / 'paks').mkdir()
        (root / target_games._profiles()['games'][game['profile']]['executable']).touch()
        file = root / game['files'][0]
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_bytes(b'MZ' + game['text'][0].encode() + b'\0')
        return root

    def test_names_and_signs(self):
        for game in target_games.targets():
            root = self.game(game)
            self.assertIs(target_games.recognise(root), game)
            for name in (game['id'], game['label'], *game['aliases']):
                self.assertIs(target_games.find(name), game)
        self.assertIsNone(target_games.find('no such game'))
        self.assertIsNone(target_games.recognise(self.at))

    def test_a_chosen_game_that_is_missing_is_not_replaced(self):
        other = self.game(self.b)
        self.save(game=self.a['id'])
        with self.assertRaisesRegex(ValueError, self.a['label'] + ' was not found'):
            redeploy.game_root()
        self.assertEqual(target_games.current(), (self.a, None))
        self.assertEqual(redeploy.game_root(self.b['id']), other)  # a given game wins
        self.assertEqual(redeploy.game_root(str(other)), other)
        mine = self.game(self.a)
        self.assertEqual(redeploy.game_root(), mine)  # and it is found when it is installed meanwhile

    def test_without_a_choice_the_first_install_answers(self):
        root = self.game(self.b)
        self.assertEqual(redeploy.game_root(), root)

    def test_the_folder_says_which_game_it_is(self):
        a, b = self.game(self.a), self.game(self.b)
        self.save(game=self.a['id'], dependencies={'gamePaks': str(b / 'paks')})
        self.assertEqual(target_games.current(), (self.b, b))
        self.assertEqual(redeploy.game_root(), b)
        with mock.patch.dict(os.environ, {'RUT_BUILD_GAME': str(a)}):  # a job keeps its game
            self.assertEqual(target_games.current(), (self.a, a))
            self.assertEqual(redeploy.game_root(), a)
            self.assertEqual(redeploy.game_root(str(b)), b)

    def test_each_game_keeps_its_folder(self):
        a, b = self.game(self.a, 'one'), self.game(self.b, 'two')
        self.save(game=self.a['id'], games={self.a['id']: str(a), self.b['id']: str(b)}, dependencies={'gamePaks': str(a)})
        self.assertEqual(target_games.expand(['x', '--game', self.b['aliases'][0], '--game-root=' + self.a['id'], '--other', self.b['id']]),
                         ['x', '--game', str(b), '--game-root=' + str(a), '--other', self.b['id']])
        target_games.use(self.b['label'])
        self.assertEqual(target_games.required(), b)
        with self.assertRaisesRegex(ValueError, 'No game is named'):
            target_games.use('no such game')

    def test_sound_banks_of_the_chosen_game(self):
        import audio_profiles

        row = audio_profiles.default_profile()
        for game in (self.a, self.b):
            banks = self.game(game) / row['bank_folders'][0]
            banks.mkdir(parents=True)
        self.save(game=self.a['id'], dependencies={'gamePaks': str(self.library / (self.a['id'] + '-build'))})
        with mock.patch.object(audio_profiles, '_settings', return_value={'milesFolders': [str(self.library / (self.b['id'] + '-build'))]}), \
                mock.patch.object(audio_profiles, '_matches', return_value=True):
            self.assertIn(self.a['id'], str(audio_profiles.default_banks()))
            with mock.patch.dict(os.environ, {'RUT_BUILD_GAME': self.b['id']}):
                self.assertIn(self.b['id'], str(audio_profiles.default_banks()))

    def test_the_game_is_told_once(self):
        root = self.game(self.a)
        said = io.StringIO()
        with mock.patch.dict(os.environ, {'RUT_SAY_GAME': '1'}), contextlib.redirect_stderr(said):
            redeploy.game_root(str(root))
            redeploy.game_root(str(root))
        self.assertEqual(said.getvalue(), f'Game: {self.a["label"]}, {root}\n')

    def test_the_worker_takes_the_game_before_any_command(self):
        a, b = self.game(self.a, 'one'), self.game(self.b, 'two')
        for root in (a, b):
            (root / 'mods').mkdir()
        self.save(game=self.a['id'], games={self.a['id']: str(a), self.b['id']: str(b)}, dependencies={'gamePaks': str(a)})
        env = {**os.environ, 'RUT_SAY_GAME': '1', 'RUT_WORKSPACE': str(self.at / 'workspace')}

        def run(*words):
            done = subprocess.run([sys.executable, '-X', 'utf8', str(ROOT / 'app/scripts/universal_worker.py'), *words],
                                  env=env, capture_output=True, text=True, encoding='utf-8')
            self.assertEqual(done.returncode, 0, done.stderr)
            return done.stderr

        self.assertIn(f'Game: {self.a["label"]}, {a}', run('redeploy', 'scan'))
        self.assertIn(f'Game: {self.b["label"]}, {b}', run('--game', self.b['id'], 'redeploy', 'scan'))
        self.assertIn(f'Game: {self.b["label"]}, {b}', run('redeploy', 'scan', '--game', self.b['id']))
        self.assertIn(f'Game: {self.b["label"]}, {b}', run('plugins', 'list', '--game', str(b)))


if __name__ == '__main__':
    unittest.main()

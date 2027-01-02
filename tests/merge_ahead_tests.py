"""The sounds of a merge that are made beside the work on its scripts, and the look at the game beside the making of the mods."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import unittest
from unittest import mock

import shared_audio_tests as fixture
from shared_audio_tests import mod_banks, redeploy, replug, shared_audio
import merge_ahead  # noqa: E402
import rut_job_log  # noqa: E402
from resource_model import concurrency  # noqa: E402

BANK = 'resource_shared_audio.mbnk'


class Ahead(fixture.SharedAudio):
    def setUp(self):
        super().setUp()
        self.makes, self.said, real = [], [], shared_audio.make
        self.faults = 0

        def make(game, value, folder):
            self.makes.append(Path(folder).parent.name)
            if len(self.makes) <= self.faults:
                raise ValueError('no room')
            return real(game, value, folder)
        # Threads in place of the worker processes, so that the calls can be counted here.
        for tool, name, value in ((shared_audio, 'make', make), (rut_job_log, 'info', self.said.append),
                                  (concurrency, 'process_pool', lambda *most, **more: (ThreadPoolExecutor(2), False))):
            patch = mock.patch.object(tool, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def workspace_is_empty(self):
        return not list((self.game.parent / 'workspace').glob('merge-ahead-*'))

    def plan(self):
        before = redeploy.decoded(redeploy.packs.status(self.game))
        return redeploy.audio_plan(self.game, before)

    def test_the_shared_bank_is_made_once_and_beside_the_scripts(self):
        redeploy.merge(self.game)
        self.assertEqual(len(self.makes), 1)
        self.assertTrue(self.makes[0].startswith('merge-ahead-'))
        self.assertTrue((self.ship / BANK).is_file())
        self.assertTrue(self.workspace_is_empty())

    def test_a_dry_run_makes_nothing(self):
        before = self.state()
        redeploy.merge(self.game, dry_run=True)
        self.assertEqual((self.makes, self.state()), ([], before))

    def test_a_step_that_fails_is_done_by_the_merge_with_the_same_result(self):
        self.faults = 1
        redeploy.merge(self.game)
        self.assertEqual(len(self.makes), 2)
        self.assertFalse(self.makes[1].startswith('merge-ahead-'))
        self.assertTrue(any('no room' in line for line in self.said))
        self.assertTrue((self.ship / BANK).is_file())

    def test_a_fault_in_the_merge_too_is_an_error_and_leaves_the_game_alone(self):
        self.faults, before = 9, self.state()
        with self.assertRaises(ValueError):
            redeploy.merge(self.game)
        self.assertEqual(self.state(), before)
        self.assertTrue(self.workspace_is_empty())

    def test_without_workers_the_merge_does_it(self):
        with mock.patch.object(concurrency, 'process_pool', side_effect=OSError('no workers')):
            redeploy.merge(self.game)
        self.assertEqual(len(self.makes), 1)
        self.assertTrue((self.ship / BANK).is_file())

    def test_a_result_counts_only_for_the_plan_and_the_project_it_was_made_from(self):
        audio, text = self.plan()
        with merge_ahead.Ahead(self.game, audio, text, lambda project: []) as ahead:
            self.assertIsNotNone(ahead.bank(audio))
            self.assertIsNone(ahead.bank({**audio, 'row': {**audio['row'], 'other': 1}}))
            path = self.game / mod_banks.PROJECT
            path.write_bytes(fixture.shared_bank.with_row(path, 'one_more')[0])
            self.assertIsNone(ahead.bank(audio))


class Voices(Ahead):
    """The voices of a merge, with a tool that only notes what it is asked."""

    def setUp(self):
        super().setUp()
        self.seen = []
        (self.game / 'voices.json').write_text('1')

        def deliver(rules_path, bank, game, out, install):
            self.seen.append(({path.name for path in (game / mod_banks.SHIP).iterdir()}, (game / 'voices.json').read_text(), install))
            return {'made': rules_path}
        tool = mock.Mock(deliver=deliver, settings_read=lambda rules: ['voices.json'])
        for name, value in (('_voice_tool', lambda: (tool, None)), ('_voice_source', lambda: self.ship)):
            patch = mock.patch.object(replug, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def test_they_see_the_new_shared_bank_before_the_game_has_it(self):
        audio, text = self.plan()
        with merge_ahead.Ahead(self.game, audio, text, lambda project: ['a', 'b']) as ahead:
            self.assertIsNone(ahead.voices('a', self.ship))  # the game does not have the bank yet, so this is not for it
            self.assertFalse((self.ship / BANK).exists())
            bank = ahead.bank(audio)
            for path in Path(bank['ship']).iterdir():
                (self.ship / path.name).write_bytes(path.read_bytes())
            (self.game / mod_banks.PROJECT).write_bytes(Path(bank['project']).read_bytes())
            for route, data in audio['writes'].items():
                (self.game / route).parent.mkdir(parents=True, exist_ok=True)
                (self.game / route).write_bytes(data) if data is not None else (self.game / route).unlink(missing_ok=True)
            (self.game / 'mods/mods.vdf').write_bytes(text.encode('utf-8'))
            self.assertEqual(ahead.voices('a', self.ship), {'made': 'a'}, self.said)
            self.assertIsNone(ahead.voices('a', self.game))
            (self.game / 'voices.json').write_text('2')
            self.assertIsNone(ahead.voices('a', self.ship))
            self.assertEqual(ahead.voices('b', self.ship), None)
        self.assertEqual((len(self.makes), len(self.seen)), (1, 2))
        self.assertTrue(all(BANK in names and not install for names, _, install in self.seen))

    def test_voices_that_are_not_due_are_not_made(self):
        audio, text = self.plan()
        now = redeploy._project_hash(self.game)
        with merge_ahead.Ahead(self.game, audio, text, lambda project: ['a'] if project in (None, now) else []) as ahead:
            self.assertIsNone(ahead.voices('a', self.ship))
        self.assertEqual(self.seen, [])


class Early(unittest.TestCase):
    """What is read beside the making of the mods: each part once, and a fault in one leaves the other and the install alone."""

    def test_each_part_runs_once_and_a_fault_stops_nothing(self):
        calls, game = [], Path('a game')

        def broken(game):
            calls.append('packages')
            raise OSError('gone')
        with mock.patch.object(redeploy, '_early', {}), mock.patch.object(redeploy, '_home', Path), \
                mock.patch.object(redeploy, 'EARLY', {'packages': broken, 'scripts': lambda game: calls.append('scripts')}):
            for _ in range(2):
                redeploy.start_early(game)
            for part in ('packages', 'scripts'):
                redeploy.wait_early(game, part)
        self.assertEqual(sorted(calls), ['packages', 'scripts'])

    def test_who_did_not_start_it_does_not_wait(self):
        with mock.patch.object(redeploy, '_early', {}):
            redeploy.wait_early(Path('a game'), 'packages')


# The tests of the fixture itself run in their own file.
for name in [name for name in vars(fixture.SharedAudio) if name.startswith('test_')]:
    setattr(Ahead, name, None)
for name in [name for name in vars(Ahead) if name.startswith('test_')]:
    setattr(Voices, name, None) if name not in vars(Voices) else None

if __name__ == '__main__':
    unittest.main()

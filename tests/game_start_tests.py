"""Every game is started by live_game, so it is held, followed and put back. Usage: python tests/game_start_tests.py"""

import json
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
from foundation.runtime_diagnostics import live_apart, live_cli, live_game, live_hold, live_notice, live_other, live_steps  # noqa: E402

PROGRAM = live_game.PROFILE['executable']
TEST = live_game.TEST

STARTS = re.compile(
    r'subprocess\.(?:Popen|run|call|check_call|check_output)\b|os\.(?:startfile|spawn\w*|exec\w*|system|popen)\(|create_subprocess'
    r'|rut_job_log\.(?:call|run_program|Popen)\b|CreateProcess\w*|spawn_process|ShellExecute\w*|_wspawn|\bsystem\(|Start-Process'
)
GAME = re.compile(
    rf"{re.escape(Path(PROGRAM).stem)}|\['executable'\]|resolve_launch|LaunchSpec|\+map\b|liveGameArguments|set\.executable", re.I
)
# What these files start instead. A file that is not here and knows the program of the game may not start programs.
OTHERS = {
    'foundation/runtime_diagnostics/live_game.py': 'the game: the 1 place that does',
    'foundation/runtime_diagnostics/live_apart.py': 'the game for live_game, on a desktop of its own',
    'foundation/runtime_diagnostics/live_other.py': 'the follower of a game that a debugger creates',
    'foundation/runtime_diagnostics/runtime_diagnostics.py': 'reads the version of a file; the report of a capture',
    'formats/game_session.cpp': 'the follower, which starts the game with live_game',
    'formats/squirrel_compile.cpp': 'the script compiler',
    'modules/ReEngineer/universal_reengineer.cpp': 'the Ghidra worker; opens folders',
    'modules/ReEngineer/scripts/native_ghidra_live.py': 'Ghidra, which creates the game: followed by live_other',
    'app/scripts/native_dxcap_capture.py': 'DXCAP, which creates the game: followed by live_other',
    'app/scripts/native_renderdoc_capture.py': 'RenderDoc, which creates the game: followed by live_other',
    'app/scripts/native_nsight.py': 'Nsight, which joins a game that runs',
    'app/scripts/native_perf_gpu_capture.py': 'a recorder of a game that runs',
    'app/scripts/universal_tf2port.py': 'converters',
    'modules/ReInterface/rui/rui_fonts.py': 'the packer',
    'tests/target_games_tests.py': 'the worker of RUT, which only looks for games',
    'modules/ReBuild/map_soak/soak_cli.py': 'the commands plan and run of RUT itself',
    'modules/ReBuild/scripts/universal_map_audio_names.py': 'a decoder',
    'modules/ReAudition/audio_authoring/miles_s3_mod.py': 'reads a file version; the list of processes',
    'tests/atlas_limit_tests.py': 'a compiler',
    'tests/bundled_body_fit_tests.py': 'converters',
    'tests/bundled_mods_tests.py': 'a RUT command',
    'tests/engine_capacity_tests.py': 'a compiler',
    'tests/mod_browser_tests.py': 'the archive program',
    'tests/source_folders_tests.py': 'mklink',
    'tests/studio_embedded_sequence_tests.py': 'a converter',
    'tests/game_start_tests.py': 'a stand-in for the game',
    'tests/live_game_tests.py': 'a stand-in for the game',
    'tests/map_soak_tests.py': 'a stand-in for the game',
}
THROUGH = {  # what uses the shared starter, and with what
    'modules/ReBuild/map_soak/soak_cli.py': 'live_game.begin(',
    'tests/package_map_load.py': 'live_game.begin(',
    'formats/game_session.cpp': 'L"runtime-diagnostics", L"start", L"--follow"',
    'modules/ReBuild/map_live_launch.inl': 'rsr::game::launch_map(',
    'modules/ReInterface/universal_rui_ui.inl': 'liveGame.start(',
    'modules/ReEngineer/scripts/native_ghidra_live.py': 'live_other.follow(',
    'app/scripts/native_dxcap_capture.py': 'live_other.follow(',
    'app/scripts/native_renderdoc_capture.py': 'live_other.follow(',
}


def knowing_starters():
    for top in ('app', 'modules', 'foundation', 'formats', 'engine', 'tests', 'plugins'):
        for file in (ROOT / top).rglob('*'):
            if file.suffix in ('.py', '.cpp', '.hpp', '.h', '.inl', '.ps1', '.bat', '.cmd') and file.is_file():
                text = file.read_text('utf-8', 'replace')
                if STARTS.search(text) and GAME.search(text):
                    yield file.relative_to(ROOT).as_posix()


class Places(unittest.TestCase):
    def test_nothing_else_starts_the_program_of_the_game(self):
        new = sorted(set(knowing_starters()) - set(OTHERS))
        self.assertEqual(new, [], 'Start the game with live_game.begin, or name here what these files start')

    def test_every_place_uses_the_shared_starter(self):
        for file, call in THROUGH.items():
            with self.subTest(file):
                self.assertIn(call, (ROOT / file).read_text('utf-8'))


class Folder(unittest.TestCase):
    def setUp(self):
        self.top = Path(tempfile.mkdtemp(prefix='rut-start-'))
        self.addCleanup(shutil.rmtree, self.top, True)
        self.game, self.saved = self.top / 'game', self.top / 'Saved Games'
        (self.game / 'platform/logs').mkdir(parents=True)
        for name in (PROGRAM, 'other.exe'):
            (self.game / name).write_bytes(b'')
        self.settings = self.saved / 'Respawn/Apex/local/settings.cfg'
        self.settings.parent.mkdir(parents=True)
        self.settings.write_text('before')

    def begin(self, seconds=30, **more):
        """A stand-in for the game that changes the settings, as the game does."""
        code = f"import time; open({str(self.settings)!r}, 'w').write('changed'); time.sleep({seconds})"
        command = [sys.executable, '-c', code]
        with (
            mock.patch.object(live_game, 'processes', lambda: iter(())),
            mock.patch.object(live_game, '_settings_files', lambda: [self.settings]),
            mock.patch.object(live_game, 'command_line', lambda game, level, *a: (level, command)),
        ):
            begun = live_game.begin(self.game, 'mp_x', **more)
        self.addCleanup(lambda: begun.process.poll() is None and begun.process.terminate())
        return begun


class Starting(Folder):
    def words(self, **more):
        import universal_worker

        given = dict(liveGameArguments='-windowed +map mp_old', gameLaunchOptions='+fps_max 0', liveGameMap='mp_default')
        with mock.patch.object(universal_worker, 'settings', lambda: given):
            return live_game.command_line(self.game, more.pop('level', 'mp_x'), **more)[1]

    def test_the_level_takes_the_place_of_another_one(self):
        words = self.words(arguments='+a 1')
        self.assertEqual(words[-3:], ['-windowed', '+map', 'mp_x'])
        for option in (*TEST['arguments'].split(), TEST['noErrorBox'], '+fps_max', '+a'):
            if option[0] in '+-':
                self.assertEqual(words.count(option), 1, option)

    def test_own_options_take_the_place_of_the_settings(self):
        words = self.words(arguments='', configured='-h 360 +map {map}', executable='other.exe')
        self.assertEqual((Path(words[0]).name, words[-4:]), ('other.exe', ['-h', '360', '+map', 'mp_x']))
        self.assertNotIn('-windowed', words)

    def test_a_program_with_another_name_is_the_running_game(self):
        begun = self.begin(executable='other.exe', holder='soak')
        self.assertEqual(live_game.running_in(self.game)['pid'], begun.process.pid)

    def test_the_end_puts_everything_back(self):
        begun, said = self.begin(holder='soak'), []
        watch = live_notice.Watch(begun, said.append, 1.0)
        for _ in range(100):
            if self.settings.read_text() == 'changed':
                break
            live_game.time.sleep(0.05)
        end = watch.finish(2.0)
        self.assertEqual(end['closed'], 'ended')  # it has no window to close
        self.assertEqual(self.settings.read_text(), 'before')
        self.assertEqual(live_hold.holders(self.game), [])
        self.assertIsNotNone(begun.process.poll())


class Apart(Folder):
    def test_settings_of_its_own_and_nothing_stays(self):
        apart = live_apart.Apart(TEST['apart'], self.saved)
        folders = [Path(folder) for folder in apart.folders()]
        self.assertTrue(folders and not any(folder.exists() for folder in folders))
        apart.make([self.settings])
        copies = [file for folder in folders for file in folder.rglob('settings.cfg')]
        self.assertEqual([file.read_text() for file in copies], ['before'])
        self.assertNotIn('{', apart.arguments)
        other = live_apart.Apart(TEST['apart'], self.saved)
        self.assertNotEqual((apart.arguments, apart.desktop), (other.arguments, other.desktop))
        for folder in folders:
            shutil.rmtree(folder, True)


class Other(Folder):
    def test_a_debugger_gets_the_options_of_a_test_game(self):
        words = live_other.options(self.game / PROGRAM, ['+map', 'a b', '+fatal_script_errors', '1'], 'ghidra-live')
        self.assertEqual(words[-4:], ['+map', 'a b', '+fatal_script_errors', '1'])
        self.assertEqual((words.count('+fatal_script_errors'), words.count('-dev')), (1, 1))
        self.assertEqual(live_other.options(self.game / 'other.exe', ['-x'], 'ghidra-live'), ['-x'])

    def test_it_does_not_take_a_folder_that_somebody_holds(self):
        live_hold.take(self.game, 'hud')
        with self.assertRaisesRegex(live_hold.Held, 'hud'):
            live_other.options(self.game / PROGRAM, [], 'ghidra-live')

    def test_the_follower_waits_for_the_game_of_that_program(self):
        with mock.patch.object(subprocess, 'Popen') as started:
            self.assertIsNone(live_other.follow(self.game / PROGRAM, 'ghidra-live', 77, self.top / 'game.log'))
            self.assertIn('not the game', live_other.follow(self.game / 'other.exe', 'ghidra-live', 77, self.top / 'x.log'))
        command = started.call_args[0][0]
        args = live_cli_arguments(command[command.index('runtime-diagnostics') + 1 :])
        self.assertEqual((args.next_start, args.holder, args.process), (True, 'ghidra-live', 77))

    def test_it_gives_up_when_that_program_is_gone(self):
        with self.assertRaisesRegex(ValueError, 'has started no game'):
            live_cli.next_start(self.game, None, 999999999)


def live_cli_arguments(words):
    from foundation.runtime_diagnostics.runtime_diagnostics import build_parser

    return build_parser().parse_args(words)


class Owners(Folder):
    """What changes a game is for the one who holds it."""

    def setUp(self):
        super().setUp()
        self.begun = self.begin(holder='hud')
        self.addCleanup(self.begun.over)

    def call(self, *words):
        args = live_cli_arguments([*words, '--game-root', str(self.game)])
        with mock.patch.object(live_game, 'processes', lambda: iter(())):
            return args.handler(args)

    def test_changes_to_the_game_of_somebody_else_are_refused(self):
        (self.top / 't.json').write_text(json.dumps(dict(format=live_steps.FORMAT, steps=[])))
        for words in (['stop'], ['send', 'status'], ['script', 'return 1'], ['reload', 'ui'], ['replay', str(self.top / 't.json')],
                      ['convar', 'x', '--set', '1'], ['notices', '--tag', 'x'], ['stop', '--holder', 'map']):  # fmt: skip
            with self.subTest(words), self.assertRaisesRegex(live_hold.Held, 'hud.*--anyway'):
                self.call(*words)
        self.assertIsNone(self.begun.process.poll())

    def test_reading_is_free(self):
        self.call('notices')
        with self.assertRaisesRegex(ValueError, 'No log yet'):  # the stand-in writes none
            self.call('read')

    def test_the_holder_may(self):
        self.call('stop', '--holder', 'HUD', '--timeout', '1')
        self.assertIsNotNone(self.begun.process.poll())

    def test_others_may_when_they_say_so(self):
        self.call('stop', '--anyway', '--timeout', '1')
        self.assertIsNotNone(self.begun.process.poll())


class WithoutAName(Folder):
    def test_a_game_started_without_a_name_is_for_callers_without_one(self):
        begun = self.begin()
        self.addCleanup(begun.over)
        live_hold.check(self.game, None)
        with self.assertRaises(live_hold.Held):
            live_hold.check(self.game, 'hud')
        live_hold.check(self.game, 'hud', True)


if __name__ == '__main__':
    unittest.main()

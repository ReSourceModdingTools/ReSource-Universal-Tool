"""The live test tools of runtime diagnostics: reading the log, console answers, script code and saved tests."""

import argparse
import contextlib
import io
import json
import os
import random
import shutil
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time
import threading
from types import SimpleNamespace
import unittest
from unittest import mock
import zlib

sys.path[:0] = [str(Path(__file__).resolve().parents[1]), str(Path(__file__).resolve().parents[1] / 'foundation/scripts')]

import rut_job_log

from foundation.runtime_diagnostics import live_check, live_cli, live_console, live_expect, live_fields, live_files, live_game, live_hang, live_hold, live_log, live_look, live_notice, live_stack, live_state, live_steps, runtime_diagnostics

STARTED = 7
FOLDER = live_log.FOLDER


def message(text, source='Script(S):', kind=4, at=1000.0):
    return dict(n=1, t=at, k=kind, l=2, s=source, g='squirrel_re', x=text + '\n')


ERROR = [
    message('SCRIPT ERROR: [SERVER] array index out of range', 'Native(S):', 3),
    message(' -> return a[5]', 'Native(S):', 3),
    message('\nCALLSTACK\n*FUNCTION [Probe()] test.nut line [52]\n', 'Native(S):', 3),
]
COMPILE_ERROR = [
    message('UI SCRIPT COMPILE ERROR: Undefined variable "GetMapName"', 'Native(U):', 3),
    message(' -> \n', 'Native(U):', 3),
    message('unnamed line [2] column [11]', 'Native(U):', 3),
]


class Folder(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.game = Path(folder.name)
        self.live = self.game / live_log.FOLDER / 'live.jsonl'
        self.live.parent.mkdir(parents=True)
        self.start(STARTED)

    def start(self, started):
        self.live.write_text(json.dumps(dict(format='x', pid=1, started=started, t=1.0)) + '\n', encoding='utf-8')

    def add(self, *messages):
        with self.live.open('a', encoding='utf-8', newline='\n') as stream:
            stream.writelines(json.dumps(m) + '\n' for m in messages)


class Log(Folder):
    def test_cursor_gives_only_what_is_new(self):
        self.add(message('one'))
        first = live_log.Reader(self.game)
        self.assertEqual([r['text'] for r in first.new()], ['one'])
        self.add(message('two', 'Script(C):'))
        rows = live_log.Reader(self.game, first.cursor).new()
        self.assertEqual([(r['text'], r['side']) for r in rows], [('two', 'client')])

    def test_named_reader_goes_on_where_it_stopped(self):
        self.add(message('one'))
        reader = live_log.Reader(self.game, name='me')
        reader.new()
        reader.keep()
        self.add(message('two'))
        self.assertEqual([r['text'] for r in live_log.Reader(self.game, name='me').new()], ['two'])

    def test_cursor_of_an_earlier_start_reads_from_the_start(self):
        self.add(message('old'))
        reader = live_log.Reader(self.game)
        reader.new()
        self.start(STARTED + 1)
        self.add(message('new'))
        again = live_log.Reader(self.game, reader.cursor)
        self.assertTrue(again.restarted)
        self.assertEqual([r['text'] for r in again.new()], ['new'])

    def test_bad_cursor_is_named(self):
        with self.assertRaises(live_log.BadCursor):
            live_log.Reader(self.game, f'{STARTED}:somewhere')

    def test_a_line_that_is_half_written_waits(self):
        self.add(message('one'))
        with self.live.open('a', encoding='utf-8') as stream:
            stream.write('{"n":2')
        reader = live_log.Reader(self.game)
        self.assertEqual(len(reader.new()), 1)
        self.assertEqual(reader.new(), [])

    def test_long_lines_stay_whole(self):
        self.add(message('x' * 100_000))
        self.assertEqual(len(live_log.Reader(self.game).new()[0]['text']), 100_000)

    def test_script_errors_are_1_item_each_and_counted(self):
        self.add(message('before'), *ERROR, *ERROR, *COMPILE_ERROR, message('after'))
        rows = live_log.Reader(self.game).new()
        self.assertEqual([r['kind'] for r in rows], ['script', *['script error'] * 3, 'script'])
        self.assertEqual(rows[1]['stack'], [dict(function='Probe()', file='test.nut', line=52)])
        self.assertEqual(rows[1]['code'], 'return a[5]')
        self.assertEqual((rows[3]['side'], rows[3]['stack'][0]['line']), ('ui', 2))
        errors = live_log.count_errors(rows)
        self.assertEqual((errors['count'], [e['times'] for e in errors['different']]), (3, [2, 1]))

    def test_filter(self):
        rows = [live_log.PluginLog.row(m) for m in (message('Alpha 1'), message('beta 2', 'Script(U):'))]
        kept = lambda **how: [r['text'] for r in filter(live_log.Filter(**how), rows)]
        self.assertEqual(kept(contains=['alpha']), ['Alpha 1'])
        self.assertEqual(kept(pattern=[r'\d$'], side=['ui']), ['beta 2'])
        self.assertEqual(kept(without=['beta']), ['Alpha 1'])

    def test_wait_gives_the_line_and_everything_read_with_it(self):
        self.add(message('one'), message('target'), message('three'))
        match = live_log.Filter(['target'])
        rows, found, _ = live_log.wait(live_log.Reader(self.game), match, 1, lambda: True)
        self.assertEqual((found['text'], len(rows)), ('target', 3))
        _, found, why = live_log.wait(live_log.Reader(self.game), live_log.Filter(['no']), 5, lambda: False)
        self.assertIsNone(found)
        self.assertIn('not running', why)

    def test_log_files_are_merged_in_time_order(self):
        folder = self.game / live_log.LOGS / 'session'
        folder.mkdir(parents=True)
        self.live.unlink()
        line = '[2027-01-01 01:00:0{}.000] [1.0] Script({}):{}\n'
        (folder / 'script.log').write_text(line.format(2, 'S', 'second') + 'more\n', encoding='utf-8')
        (folder / 'message.log').write_text(line.format(1, 'C', 'first') + line.format(2, 'S', 'second'), encoding='utf-8')
        reader = live_log.Reader(self.game)
        self.assertEqual([r['text'] for r in reader.new()][0], 'first')
        self.assertFalse(reader.log.immediate)
        self.assertEqual(live_log.Reader(self.game, reader.cursor).new(), [])


def entry(kind='command', flags=(), **more):
    bits = sum(1 << live_console.FLAGS.index(name) for name in flags)
    return dict(name='x', kind=kind, help='', flags=bits, **more)


class Answers(unittest.TestCase):
    def status(self, line='x', **item):
        item = dict(known=True, about=entry(), cheats=True, lines=[], ms=1.0, at=1000.0) | item
        return live_console.command_result(line, item)

    def test_what_became_of_a_command(self):
        self.assertEqual(self.status(lines=[message('hi')])['output'], ['hi'])
        self.assertEqual(self.status()['status'], 'no output')
        self.assertEqual(self.status(known=False, about=None)['status'], 'unknown')
        self.assertEqual(self.status(about=entry(flags=['cheat']), cheats=False)['status'], 'blocked')
        self.assertEqual(self.status(serverRan=False)['status'], 'not run')
        self.assertEqual(self.status(tooLong=511)['status'], 'not sent')

    def test_script_code_that_did_not_run_says_why(self):
        item = dict(known=True, ran=False, ok=False, lines=[], ms=1.0, at=1000.0)
        why = {reason: live_console.script_result('server', item | dict(refused=reason))['why'] for reason in live_console.REFUSED}
        self.assertEqual(len(set(why.values())), len(why))
        self.assertIn('no level is loaded', why['no machine'])
        self.assertIn('too old', live_console.script_result('server', item)['why'])

    def test_a_refusal_is_told_without_listening(self):
        args = argparse.Namespace(until=None, until_pattern=None, tag='x', listen=90.0, expect=None, delay=0)
        for status, seconds in (('not run', live_cli.FOLLOW), ('ok', 90.0)):
            heard = []

            def followed(done, known, seconds, until):
                heard.append(seconds)
                done |= dict(followed=[], scriptErrors=dict(count=0, different=[], expected=0), warnings=[])

            live_cli.listen(SimpleNamespace(followed=followed), args, dict(status=status, at=1.0), set())
            self.assertEqual(heard, [seconds])

    def test_a_console_variable_answers_with_its_value(self):
        about = entry('convar', value='750', default='750')
        self.assertEqual(self.status(about=about)['value'], '750')
        self.assertEqual(self.status(about=about)['status'], 'ok')
        changed = self.status('x 5', about=about, after='5')
        self.assertEqual((changed['before'], changed['value']), ('750', '5'))

    def test_code_with_a_value_keeps_its_line_numbers(self):
        self.assertEqual(live_console.wrap('printt( 1 )', False), 'printt( 1 )')
        self.assertEqual(live_console.wrap('int a = 1'), 'int a = 1')
        self.assertTrue(live_console.wrap('Time()').startswith('{ var liveConsoleValue = Time()'))
        body = live_console.wrap('int a = 1\nreturn a')
        self.assertEqual(body.splitlines()[1], 'return a')
        self.assertNotIn('function', live_console.wrap('"return 1"'))

    def test_script_error_is_the_reason(self):
        item = dict(known=True, ran=True, ok=False, ms=1.0, at=1000.0, lines=COMPILE_ERROR)
        result = live_console.script_result('ui', item)
        self.assertEqual(result['status'], 'error')
        self.assertIn('GetMapName', result['why'])


class Followed(Folder):
    def test_lines_no_command_caused_are_told_apart(self):
        self.add(message('answer') | dict(n=5), message('later') | dict(n=6), *ERROR)
        console = live_console.Console.__new__(live_console.Console)
        console.game, console.alive, console.given = self.game, lambda: True, set()
        done = console.followed(dict(cursor='start', commands=[]), {5}, 0.01, live_log.Filter(['later']))
        self.assertEqual([r['kind'] for r in done['followed']], ['script', 'script error'])
        self.assertEqual((done['found'], done['scriptErrors']['count']), (True, 1))


class Expected(unittest.TestCase):
    def test_printed_values_become_fields(self):
        text = '[probe] health=75 pos=<1.5, -2, 3> name="a b" alive=true speed = 2.5, end'
        self.assertEqual(
            live_expect.fields(text), dict(health=75, pos=[1.5, -2, 3], name='a b', alive=True, speed=2.5)
        )

    def test_met_or_not_with_the_real_value(self):
        rows = [dict(text='[probe] health=50'), dict(text='[probe] health=75 ready')]
        values = live_expect.known_values(rows, dict(count=3))
        convars = {'sv_cheats': '1', 'rate': '0.50'}
        met = lambda text: (lambda one: (one['met'], one['real']))(live_expect.check([text], rows, values, convars.get)[0])
        self.assertEqual(met('health=75'), (True, 75))
        self.assertEqual(met('health=60..70'), (False, 75))
        self.assertEqual(met('health>=70'), (True, 75))
        self.assertEqual(met('count!=3'), (False, 3))
        self.assertEqual(met('rate=0.5'), (True, 0.5))
        self.assertEqual(met('sv_cheats=true'), (True, 1))
        self.assertEqual(met('READY'), (True, '[probe] health=75 ready'))
        self.assertEqual(met('nothing=1'), (False, None))


class Lines(unittest.TestCase):
    def test_several_commands_in_a_line(self):
        self.assertEqual(
            live_console.parts_of('sv_cheats 1; say "a;b" ;alias x "c; d"'), ['sv_cheats 1', 'say "a;b"', 'alias x "c; d"']
        )


class Registered(unittest.TestCase):
    """What a mod adds with its live-test.json."""

    DATA = {
        'format': live_fields.FORMAT,
        'state': {
            'players': {'fields': {'heat': 'Heat( player )', 'health': 'Other( player )'}},
            'towers': {'side': 'client', 'each': 'GetTowers()', 'as': 'tower', 'fields': {'charge': 'tower.Charge()'}},
        },
        'logs': [{'name': 'tower log', 'path': 'platform/tower*.log', 'kind': 'tower', 'side': 'client'}],
        'kinds': [{'kind': 'shot', 'pattern': r'^\[shot\]'}],
    }

    def game(self, folder, enabled=True):
        mod = Path(folder) / 'mods/Towers'
        mod.mkdir(parents=True)
        fields = ('name', 'id', 'description', 'version', 'author')
        (mod / 'mod.vdf').write_text('"Mod"\n{\n' + ''.join(f'"{k}" "Towers"\n' for k in fields) + '}\n')
        (mod / 'live-test.json').write_text(json.dumps(self.DATA))
        (mod.parent / 'mods.vdf').write_text('"ModList"\n{\n"Towers" "%d"\n}\n' % enabled)
        return Path(folder)

    def test_a_mod_adds_fields_groups_logs_and_kinds(self):
        with tempfile.TemporaryDirectory() as folder:
            done = live_fields.load(self.game(folder))
            self.assertEqual(done['state']['players']['fields']['heat'], ('Heat( player )', 'Towers'))
            self.assertEqual(done['state']['towers']['side'], 'client')
            self.assertEqual(done['state']['players']['fields']['health'][1], 'RUT')
            self.assertIn('players.health is already given by RUT', done['problems'][0])
            self.assertEqual(len(done['logs']), 1)

    def test_a_mod_that_is_off_adds_nothing(self):
        with tempfile.TemporaryDirectory() as folder:
            self.assertNotIn('towers', live_fields.load(self.game(folder, enabled=False))['state'])

    def test_a_bad_field_costs_only_itself(self):
        class Console:
            def script(self, code, side, value):
                bad = 'Bad()' in code
                return dict(status='error', why='no Bad') if bad else dict(status='ok', value=dict(good=1))

            def scripts(self, parts):
                return [self.script(*part) for part in parts], '', 0

        group = dict(side='server', fields=dict(good=('1', 'RUT'), bad=('Bad()', 'Towers')))
        self.assertEqual(
            live_fields.read(Console(), group), (dict(good=1), [{'field': 'bad', 'from': 'Towers', 'why': 'no Bad'}])
        )

    def test_its_log_comes_with_the_others_and_has_its_place_in_the_cursor(self):
        with tempfile.TemporaryDirectory() as folder:
            game = self.game(folder)
            live = game / live_log.FOLDER / 'live.jsonl'
            live.parent.mkdir(parents=True)
            live.write_text(json.dumps(dict(started=STARTED, pid=1, t=1000.0)) + '\n' + json.dumps(message('[shot] at=3')) + '\n')
            tower = game / 'platform/tower1.log'
            tower.write_text('first\n')
            reader = live_log.Reader(game)
            rows = reader.new()
            self.assertEqual([(r['kind'], r['text']) for r in rows], [('shot', '[shot] at=3'), ('tower', 'first')])
            with tower.open('a') as stream:
                stream.write('second\n')
            self.assertEqual([r['text'] for r in live_log.Reader(game, reader.cursor).new()], ['second'])

    def test_the_line_pattern_is_the_one_of_the_map_soak(self):
        from modules.ReBuild.map_soak.soak_game import LOG_LINE

        self.assertEqual(live_log.LOG_LINE.pattern, LOG_LINE.pattern)


class Pictures(unittest.TestCase):
    """The comparison of the graphics plugin, on made pictures with noise of their own."""

    WIDTH, HEIGHT = 320, 180

    def picture(self, path, seed, box=None):
        dice = random.Random(seed)
        rows = []
        for y in range(self.HEIGHT):
            row = bytearray(1)
            for x in range(self.WIDTH):
                value = 90 + dice.randrange(-6, 7)
                # A corner that flickers by itself, like fire.
                if x < 40 and y < 40:
                    value += dice.choice((0, 80))
                if box and box[0] <= x < box[0] + box[2] and box[1] <= y < box[1] + box[3]:
                    value = 200
                row += bytes((value, value, value))
            rows.append(bytes(row))
        chunk = lambda kind, data: struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
        head = struct.pack('>IIBBBBB', self.WIDTH, self.HEIGHT, 8, 2, 0, 0, 0)
        path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', head) + chunk(b'IDAT', zlib.compress(b''.join(rows))) + chunk(b'IEND', b''))
        return path

    def compare(self, folder, box, area=None):
        before = [self.picture(folder / f'before{i}.png', i) for i in range(3)]
        return runtime_diagnostics.compare_pictures(before, [self.picture(folder / 'after.png', 9, box)], folder, area)

    def test_a_change_is_found_where_it_is(self):
        with tempfile.TemporaryDirectory() as name:
            done = self.compare(Path(name), (240, 120, 30, 20))
            (area,) = done['after'][0]['areas']
            self.assertEqual((area['x'], area['y'], area['width'], area['height']), (240, 120, 30, 20))
            self.assertAlmostEqual(done['after'][0]['share'], 600 / (self.WIDTH * self.HEIGHT))
            self.assertEqual(live_look.place(area, done), 'lower right')
            self.assertTrue((Path(name) / 'look.png').is_file() and (Path(name) / 'sheet.png').is_file())

    def test_noise_alone_is_no_change(self):
        with tempfile.TemporaryDirectory() as name:
            self.assertEqual(self.compare(Path(name), None)['after'][0]['areas'], [])
            self.assertFalse((Path(name) / 'sheet.png').exists())

    def test_a_movement_seen_earlier_is_no_change(self):
        """A weapon that sways may rest in the last picture from before; the earlier ones show how far it goes."""
        with tempfile.TemporaryDirectory() as name:
            folder = Path(name)
            boxes = [None, None, (100, 60, 40, 40), None, None]
            before = [self.picture(folder / f'before{i}.png', i, box) for i, box in enumerate(boxes)]
            look = lambda seed, box: runtime_diagnostics.compare_pictures(before, [self.picture(folder / 'after.png', seed, box)], folder)
            self.assertEqual(look(9, (150, 60, 40, 40))['after'][0]['areas'], [])
            self.assertEqual(len(look(9, (150, 60, 90, 90))['after'][0]['areas']), 1)

    def test_an_area_counts_from_the_whole_picture(self):
        with tempfile.TemporaryDirectory() as name:
            done = self.compare(Path(name), (240, 120, 30, 20), (200, 100, 100, 60))
            self.assertEqual((done['after'][0]['areas'][0]['x'], done['width']), (240, 100))

    def test_places_in_words(self):
        whole = dict(left=0, top=0, width=300, height=300)
        words = lambda x, y, w, h: live_look.place(dict(x=x, y=y, width=w, height=h), whole)
        self.assertEqual(words(0, 0, 300, 300), 'whole picture')
        self.assertEqual(words(140, 140, 20, 20), 'middle centre')
        self.assertEqual(words(0, 250, 300, 50), 'lower, full width')


class FakeConsole:
    def __init__(self, game, answers):
        self.game, self.answers, self.given = game, answers, set()
        self.log = live_log.open_log(game)

    def run(self, lines):
        return dict(commands=[dict(command=line) | self.answers[line] for line in lines]), set()


class Steps(Folder):
    def setUp(self):
        super().setUp()
        self.console = FakeConsole(self.game, dict(good=dict(status='ok', output=['1']), bad=dict(status='unknown', why='?')))
        self.run_steps = lambda steps, **how: live_steps.run(self.console, steps, None, **how)

    def test_stops_at_the_first_step_that_did_not_work(self):
        steps = [dict(do='command', text=text) for text in ('good', 'bad', 'good')]
        self.assertEqual(self.run_steps(steps)['notRun'], 1)
        self.assertEqual(self.run_steps(steps, go_on=True)['notRun'], 0)

    def test_a_script_error_from_anywhere_ends_it_unless_expected(self):
        steps, answer = [dict(do='command', text='good')] * 3, self.console.run
        self.console.run = lambda lines: self.add(*ERROR) or answer(lines)
        self.assertEqual(self.run_steps(steps)['notRun'], 2)
        self.assertEqual(self.run_steps(steps, go_on=True)['notRun'], 0)
        live_log.want(self.game, errors=['out of range'])
        self.assertEqual(self.run_steps(steps)['notRun'], 0)

    def test_waits_find_lines_of_the_same_read_in_order(self):
        runner = live_steps.Runner(self.console, None)
        self.add(message('one'), message('two'))
        for text in ('one', 'two'):
            self.assertEqual(runner.step(dict(do='wait', text=text, seconds=1))['line']['text'], text)

    def test_a_saved_test_passes_until_something_differs(self):
        done = self.run_steps([dict(do='command', text='good')])
        path = self.game / 'test.json'
        live_steps.save(path, 'mp_x', done['steps'])
        test = live_steps.load(path)
        self.assertTrue(live_steps.replay(self.console, test, None, exact=True)['passed'])
        self.console.answers['good'] = dict(status='ok', output=['2'])
        self.assertTrue(live_steps.replay(self.console, test, None)['passed'])
        again = live_steps.replay(self.console, test, None, exact=True)
        self.assertEqual((again['passed'], again['different'][0]['what']), (False, 'output'))

    def test_only_the_steps_of_this_start_are_noted(self):
        self.run_steps([dict(do='command', text='good')])
        self.assertEqual(len(live_steps.noted(self.game, STARTED)), 1)
        self.assertEqual(live_steps.noted(self.game, STARTED + 1), [])


class Hold(Folder):
    def test_somebody_else_waits_and_a_gone_process_counts_as_free(self):
        alive = {5: 50, 6: 60}
        with mock.patch.object(live_hold.live_game, 'started_at', alive.get):
            self.assertIsNone(live_hold.take(self.game, 'hud', 5))
            with self.assertRaisesRegex(live_hold.Held, 'hud .process 5'):
                live_hold.take(self.game, 'verify', 6)
            self.assertEqual(live_hold.take(self.game, 'hud', 6)['pid'], 5)
            del alive[6]
            live_hold.take(self.game, 'verify', 5)
            self.assertEqual([one['name'] for one in live_hold.holders(self.game)], ['verify'])
            alive[5] = 51  # another process with the same number
            self.assertEqual(live_hold.holders(self.game), [])

    def test_a_hold_made_by_hand_counts_and_an_earlier_own_one_comes_back(self):
        (self.game / 'mods-held-by-verify').mkdir()
        with self.assertRaises(live_hold.Held):
            live_hold.take(self.game, 'hud')
        before = live_hold.take(self.game, 'verify')
        live_hold.release(self.game, 'verify', before)
        self.assertEqual(live_hold.holders(self.game)[0]['name'], 'verify')
        live_hold.release(self.game, 'verify')
        self.assertEqual(live_hold.holders(self.game), [])


class Watching(Folder):
    """read --follow: script errors come at once, and the exit code says why it ended."""

    def watch(self, *options, running=(), job=False, begin=()):
        """The lines and exit code of a watcher. begin: what the game prints at each look."""
        args = runtime_diagnostics.build_parser().parse_args(['read', '--json', *options])
        steps, out = iter(begin), io.StringIO()

        def alive():
            more = next(steps, None)
            if more is None:
                return False
            self.add(*more)
            return True

        reader = live_log.Reader(self.game)
        ended = dict(crash=dict(cause=[], callStack=[], file='f') if 'crash' in running else None, lastErrors=[], lastLines=[])
        with contextlib.redirect_stdout(out), mock.patch.object(live_notice.live_game, 'ending', return_value=ended):
            code = live_cli.follow(args, reader, None, alive)
        return [json.loads(line) for line in out.getvalue().splitlines()], code

    def test_the_first_error_ends_it_whole_with_its_own_code(self):
        rows, code = self.watch('--errors', '--until-error', begin=[[message('hello')], [*ERROR, message('after')], []])
        self.assertEqual((code, len(rows)), (live_notice.NEW_ERROR, 2))
        self.assertEqual((rows[0]['stack'][0]['line'], rows[0]['side'], rows[0]['times']), (52, 'server', 1))
        self.assertIn('seenAfterMs', rows[0])
        self.assertEqual(rows[1]['cursor'], rows[0]['cursor'])

    def test_repeats_are_counted_and_never_lost(self):
        rows, code = self.watch('--errors', begin=[ERROR] * 7)
        self.assertEqual([r['times'] for r in rows[:-1]], [1, 2, 4, 7])
        self.assertIn('repeated', rows[3])
        self.assertEqual(code, live_notice.CLOSED)

    def test_a_crash_has_another_code_than_a_closed_game(self):
        self.assertEqual(self.watch('--errors', running=('crash',))[1], live_notice.BROKEN)

    def test_a_compile_error_is_told_from_a_running_one(self):
        self.add(*COMPILE_ERROR, *ERROR)
        errors = live_log.count_errors(live_log.Reader(self.game).new())
        self.assertEqual([(e['side'], e['compile']) for e in errors['different']], [('server', False), ('ui', True)])
        self.assertEqual(errors['bySide'], dict(server=1, ui=1))

    def test_errors_since_the_last_answer_come_once_and_without_its_own(self):
        self.add(*(one | dict(n=5) for one in ERROR), *(one | dict(n=9) for one in COMPILE_ERROR))
        self.assertEqual([e['side'] for e in live_log.missed(self.game, {5})['different']], ['ui'])
        self.assertEqual(live_log.missed(self.game, set())['count'], 0)
        self.add(*ERROR)
        self.assertEqual(live_log.missed(self.game, set())['count'], 1)

    def test_files_are_left_for_the_live_log_without_a_line_twice_or_lost(self):
        self.live.write_text('', encoding='utf-8')
        session = self.game / live_log.LOGS / 'one'
        session.mkdir(parents=True)
        line = lambda at, text: f"[{PluginTime(at)}] {text}\n"
        PluginTime = lambda at: live_log.PluginLog.row(message('', at=at))['time']
        (session / 'info.log').write_text(line(1, 'early') + line(3000, 'Native(S):both'), encoding='utf-8')
        reader = live_log.Reader(self.game)
        got = [r['text'] for r in reader.new()]
        header = dict(format='x', pid=1, started=STARTED, t=session.stat().st_ctime * 1000 + 1000)
        self.live.write_text(json.dumps(header) + '\n', encoding='utf-8')
        with (session / 'info.log').open('a', encoding='utf-8') as stream:
            stream.write(line(header['t'] - 1, 'late written'))
        self.add(message('live', at=header['t'] + 5))
        got += [r['text'] for r in reader.new()]
        self.assertEqual(got, ['early', 'both', 'late written', 'live'])
        self.assertTrue(reader.log.immediate)

    def test_a_folder_that_a_plugin_makes_in_the_logs_is_no_later_start(self):
        session, other = (self.game / live_log.LOGS / name for name in ('one', 'of-a-plugin'))
        session.mkdir(parents=True)
        (session / 'message.log').write_text('', encoding='utf-8')
        header = dict(format='x', pid=1, started=STARTED, t=session.stat().st_ctime * 1000 + 1)
        self.live.write_text(json.dumps(header) + '\n', encoding='utf-8')
        time.sleep(0.02)
        other.mkdir()
        (other / 'own.jsonl').write_text('{}', encoding='utf-8')
        self.assertIsInstance(live_log.open_log(self.game), live_log.PluginLog)

    def told(self, *options, begin=()):
        rows, code = self.watch(*options, begin=begin)
        return [r.get('notice') or r.get('sides') or r.get('text') or r.get('message') for r in rows[:-1]], rows[-1]

    def test_what_matters_comes_by_itself_and_the_rest_stays_in_the_log(self):
        loading = message("CHostState::State_NewGame: Loading level: 'mp_x'"), message('signon state: SIGNONSTATE_FULL')
        more = (loading, [message('noise'), message('[heat] value=1')])
        self.assertEqual(self.told('--tag', '[HEAT]', begin=more)[0], ['Level mp_x loads', 'The level can be played', '[heat] value=1'])
        self.assertIn('noise', self.told('--all', begin=([message('noise')],))[0])

    def test_a_problem_that_a_plugin_reports_is_told_once(self):
        line = '[Any Plugin] warning file=a problem="FAIL left out 3 files: b"'
        rows, _ = self.watch(begin=[[message(line)], [message(line), message('[Any Plugin] part name=c state=running')], []])
        self.assertEqual([row['notice'] for row in rows if 'notice' in row], ['Plugin Any Plugin reports: FAIL left out 3 files: b'])

    def test_a_mod_without_a_start_function_is_told_once(self):
        row = message(
            "Mod 'My (new) Mod'(\"My.Mod\") has precompiled scripts, but entry point \"UICodeCallback_My_Mod_ModInit()\" was not found!",
            'Native(U):', 3,
        )  # fmt: skip
        told = self.told(begin=[[row], [row]])[0]
        self.assertEqual(told, ['Warning: the mod My (new) Mod has no start function UICodeCallback_My_Mod_ModInit'])

    def test_marks_change_while_it_runs(self):
        def lines():
            yield [message('[jump] 1')]
            live_log.want(self.game, ['[jump]'])
            yield [message('[jump] 2')]
            live_log.want(self.game, without=['[jump]'])
            yield [message('[jump] 3')]

        self.assertEqual(self.told(begin=lines())[0], ['[jump] 2'])

    def test_a_flood_is_held_back_and_counted(self):
        flood = [[message(f'[heat] value={n}') for n in range(500)]]
        rows, _ = self.watch('--tag', '[heat]', '--together', '3', begin=flood)
        self.assertEqual([r['text'][-3:] for r in rows[:-1]], ['e=0', 'e=1', 'e=2', '499'])
        self.assertEqual(rows[3]['heldBack'], 496)

    def test_the_pace_slows_down_while_a_flood_lasts_and_recovers(self):
        now = [0.0]
        pace, told = live_notice.Pace(1, 1, lambda: now[0]), []
        for tenth in range(300):
            now[0] = tenth / 10
            told += [now[0]] * (pace.add('x', tenth) + len(pace.due()))
        self.assertEqual([round(at) for at in told], [0, 1, 3, 7, 15])
        now[0] += 100
        pace.due()
        now[0] += 100
        self.assertTrue(pace.add('x', 1))

    def test_an_expected_error_is_marked_and_does_not_count_as_a_failure(self):
        live_log.want(self.game, errors=['out of range'])
        rows, code = self.watch('--until-error', begin=[ERROR, COMPILE_ERROR])
        self.assertEqual([r.get('expected') for r in rows if r.get('kind') == live_log.SCRIPT_ERROR], ['out of range', None])
        self.assertEqual(code, live_notice.NEW_ERROR)
        errors = live_log.count_errors(live_log.Reader(self.game).new())
        self.assertEqual((errors['count'], live_log.unexpected(errors)), (2, 1))

    def test_a_group_that_could_not_be_read_gives_no_line(self):
        lines = lambda values: list(runtime_diagnostics.live_cli.group_lines('level', '{map}', values))
        self.assertEqual((lines(None), lines(dict(map='x'))), ([], ['x']))

    def test_a_mistake_in_sent_code_leaves_the_scripts_of_the_side(self):
        told = self.told(begin=[COMPILE_ERROR])[0]
        self.assertIn('COMPILE ERROR', told[0])
        self.assertNotIn('no scripts now', '\n'.join(told))

    def test_a_side_without_scripts_is_told_and_when_it_has_them_again(self):
        ui = lambda text: dict(message(text), s='Native(U):')
        of_a_file = [*COMPILE_ERROR[:2], dict(COMPILE_ERROR[2], **message('cl_probe.gnut line [2] column [11]', 'Native(U):', 3))]
        begin = [of_a_file + [ui('Script compiler finished in 1 seconds')], [ui('Starting script compiler...')], [ui('Script compiler finished in 1 seconds')]]
        told = self.told(begin=begin)[0]
        self.assertEqual(len(told), 3)
        self.assertIn('The ui side has no scripts now', told[1])
        self.assertIn('has its scripts', told[2])

    def test_a_job_ends_with_its_state(self):
        args = runtime_diagnostics.build_parser().parse_args(['read', '--job', 'x', '--errors'])
        now = dict(state='failed', step='Pack', done=1, total=4, failed=1, id='x', items=[], failures=[], error='no room', log='l', seconds=1)
        reader = mock.Mock(problems=[], cursor='x:1', status=lambda: now, problem=live_log.JobReader.problem)
        line = lambda kind: dict(time='2027-01-01 00:00:00.000', kind=kind, side='job', source='1', log='x', text=kind)
        reader.new.return_value = [line('info'), line('warn'), line('failed')]
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = live_cli.follow(args, reader, None, lambda: False)
        self.assertEqual(code, live_notice.BROKEN)
        self.assertNotIn('info', out.getvalue())
        self.assertIn('no room', out.getvalue())


class OneFailureIsNotAll(Folder):
    """A part that fails is told in the answer, and everything else still comes."""

    def args(self, **more):
        return runtime_diagnostics.build_parser().parse_args(['send', 'x', *more.pop('options', ())])

    def console(self):
        console = live_console.Console.__new__(live_console.Console)
        console.game, console.log, console.alive = self.game, live_log.open_log(self.game), lambda header=None: True
        console.given = set()
        return console

    def test_bad_registered_parts_cost_only_themselves(self):
        self.add(message('hello'))
        bad = dict(state={}, problems=['Towers: bad file'], logs=[dict(name='no path')], kinds=[dict(kind='k', pattern='(')])
        with mock.patch.object(live_fields, 'load', return_value=bad):
            reader = live_log.Reader(self.game)
            self.assertEqual([r['text'] for r in reader.new()], ['hello'])
        self.assertEqual(len(reader.problems), 3)
        self.assertIn('no path', reader.problems[1])

    def test_a_script_error_ends_the_waiting_for_a_line(self):
        console = self.console()
        done = dict(cursor=live_log.Reader(self.game, 'now').cursor, commands=[dict(command='x', status='ok', at=0, output=[])])
        self.add(*ERROR)
        failed = live_cli.listen(console, self.args(options=['--until', 'never']), done, set())
        self.assertTrue(failed)
        self.assertEqual((done['found'], done['missing']), (False, 'A script error came instead of such a line'))

    def test_a_mark_with_a_time_gives_every_line_of_that_time(self):
        for options, lines in ((['--listen', '0.4'], 2), ([], 1)):
            console = self.console()
            done = dict(cursor=live_log.Reader(self.game, 'now').cursor, commands=[dict(command='x', status='ok', at=0, output=[])])
            later = threading.Timer(0.2, self.add, [message('[me] second')])
            self.add(message('[me] first'))
            later.start()
            self.assertFalse(live_cli.listen(console, self.args(options=['--tag', '[me]', *options]), done, set()))
            self.assertEqual((len(done['followed']), done['line']), (lines, '[me] first'))
            later.join()

    def test_a_crash_ends_the_waiting_with_its_cause(self):
        # The session folder is made before the plugin loads.
        self.live.write_text(json.dumps(dict(pid=1, started=STARTED, t=4e12)) + '\n', encoding='utf-8')
        console = self.console()
        done = dict(cursor=live_log.Reader(self.game, 'now').cursor, commands=[dict(command='x', status='ok', at=0, output=[])])
        self.add(message('last words'))
        session = self.game / live_log.LOGS / 'one'
        session.mkdir(parents=True)
        (session / 'apex_crash.txt').write_text('crash:\n{\n\tgame.exe  : 01\n\tREAD: 98\n}\ncallstack:\n{\n\ta.dll : 2\n}\nregisters:\n{\n}\n')
        console.alive = lambda header=None: False
        self.assertTrue(live_cli.listen(console, self.args(options=['--until', 'never', '--expect', 'sv_x=1']), done, set()))
        self.assertEqual(done['missing'], 'The game ended before such a line')
        self.assertEqual(done['ended']['crash']['cause'], ['game.exe : 01', 'READ: 98'])
        self.assertEqual(done['ended']['crash']['callStack'], ['a.dll : 2'])
        self.assertIn('last words', done['ended']['lastLines'][-1])

    def test_pictures_that_fail_leave_the_answer(self):
        console = mock.Mock(game=self.game)
        console.script.return_value = dict(status='ok', value=[])
        order = dict(output=str(self.game / 'new'), still=True, slow=None, before=3, delay=0, count=1, area=None, tile_width=480)
        done = {}
        with live_look.Look(console, order, mock.Mock(side_effect=RuntimeError('no graphics plugin')), None) as look:
            look.after(done, 0)
        self.assertEqual(done['pictures'], dict(failed='no graphics plugin'))
        self.assertIn('Unfreeze', console.script.call_args.args[0])

    def test_times_of_an_answer(self):
        times = live_console.times(dict(at=2000.0, ms=5.0, lines=[message('x', at=2001.0)]), 1999.0)
        self.assertEqual([times[k][-3:] for k in ('sent', 'run', 'firstOutput', 'done')], ['999', '000', '001', '005'])


class Jobs(unittest.TestCase):
    def test_the_log_of_a_job_reads_like_the_one_of_a_game(self):
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(rut_job_log, 'folder', lambda: Path(folder)):
            job = Path(folder) / '20300101-000000-porting-1'
            job.mkdir()
            log = job / rut_job_log.LOG
            log.write_text('2030-01-01 00:00:00.000\tjob\t1\tporting\n', encoding='utf-8')
            reader = live_log.JobReader('porting')
            self.assertEqual([r['kind'] for r in reader.new()], ['job'])
            with log.open('a', encoding='utf-8') as stream:
                stream.write('2030-01-01 00:00:01.000\terror\t1\tno texture\n2030-01-01 00:00:01.0')
            again = live_log.JobReader('porting', reader.cursor)
            rows, found, _ = live_log.wait(again, live_log.Filter(['texture']), 1, lambda: True)
            self.assertEqual((found['kind'], len(rows)), ('error', 1))
            with self.assertRaises(live_log.BadCursor):
                live_log.JobReader('porting', 'other:5')


class Commands(unittest.TestCase):
    def test_steps_keep_the_order_they_were_given_in(self):
        args = runtime_diagnostics.build_parser().parse_args(
            ['run', '--script', 'x', '--command', 'y', '--set', 'a=b=c', '--restore', '--pictures', '2', '--script-ui', 'z']
        )
        self.assertEqual([s['do'] for s in args.steps], ['script', 'command', 'set', 'restore', 'pictures', 'script'])
        self.assertEqual((args.steps[2]['name'], args.steps[2]['value']), ('a', 'b=c'))
        self.assertEqual((args.steps[4]['count'], args.steps[4]['sheet']), (2, True))

    def test_a_command_that_did_not_work_prints_its_answer_and_fails(self):
        console = mock.Mock()
        console.run.return_value = (
            dict(
                cursor='1:2', milliseconds=1.0, followed=[], scriptErrors=dict(count=0, expected=0, different=[]),
                commands=[dict(command='x', status='unknown', why='no', output=[])],
            ),
            set(),
        )
        out = io.StringIO()
        with (
            mock.patch.object(runtime_diagnostics.live_cli, 'console_of', return_value=console),
            mock.patch.object(live_steps, 'note'),
            contextlib.redirect_stdout(out),
        ):
            code = runtime_diagnostics.main(['send', 'x', '--json'])
        self.assertEqual((code, json.loads(out.getvalue())['commands'][0]['status']), (1, 'unknown'))

    def test_script_that_worked_ends_with_code_0(self):
        done = dict(
            status='ok', side='server', milliseconds=1.0, output=[], type='int', value=2, text='2', cursor='1:2', followed=[], warnings=[],
            scriptErrors=dict(count=0, expected=0, different=[]),
        )  # fmt: skip
        console = mock.Mock()
        console.script_and_lines.return_value = (done, set())
        for status, code in (('ok', 0), ('error', 1)):
            done['status'] = status
            with (
                mock.patch.object(runtime_diagnostics.live_cli, 'console_of', return_value=console),
                mock.patch.object(live_steps, 'note'),
                contextlib.redirect_stdout(io.StringIO()),
            ):
                self.assertEqual(runtime_diagnostics.main(['script', '1+1', '--json']), code)

    def test_an_empty_side_between_2_tries_to_compile_has_no_scripts(self):
        with tempfile.TemporaryDirectory() as folder:
            there = dict(server=True, client=True, ui=True)
            rows = [dict(kind=live_log.SCRIPT_ERROR, side='ui', compile=True, text='')]
            with (
                mock.patch.object(live_console.Console, '__init__', return_value=None),
                mock.patch.object(live_console.Console, 'sides', return_value=there),
                mock.patch.object(live_game, 'Reader', return_value=mock.Mock(new=lambda: rows)),
            ):
                self.assertEqual(live_game.without_scripts(Path(folder)), ['ui'])

    def test_entity_keys_come_from_the_maps(self):
        self.assertIn('targetname', live_state.key_names())


class ScriptCheck(unittest.TestCase):
    """The scripts of the mods that are on, checked without a game."""

    def setUp(self):
        self.game = Path(tempfile.mkdtemp(prefix='rut-start-'))
        self.addCleanup(shutil.rmtree, self.game, True)
        for name, scripts in dict(On='When: "SERVER"\nScripts: [ on.nut gone.nut ]', Off='').items():
            folder = self.game / 'mods' / name / 'scripts/vscripts'
            folder.mkdir(parents=True)
            (folder / f'{name.lower()}.nut').write_text('', encoding='utf-8')
            (folder / 'scripts.rson').write_text(scripts, encoding='utf-8')
            (folder.parents[1] / 'mod.vdf').write_text(f'"Mod" {{ "id" "{name}" }}', encoding='utf-8')
        (self.game / 'mods/mods.vdf').write_text('"ModList" { "Off" "0" }', encoding='utf-8')
        self.given, self.sides = [], ('SERVER', 'UI', '')
        patch = mock.patch.object(live_check, 'program', self.program)
        patch.start()
        self.addCleanup(patch.stop)

    def program(self, arguments, given=''):
        if not given:
            return dict(checked=0, notRead=[], errors=[])
        self.given = given.splitlines()
        error = dict(file=self.given[0].partition('\t')[0], line=3, column=1, message='wrong', code='x')
        return dict(checked=len(self.given), notRead=[], errors=[error | dict(side=side) for side in self.sides])

    def test_only_mods_that_are_on_and_sides_that_load_the_file(self):
        found = live_check.check(self.game)
        self.assertEqual((found['mods'], found['checked']), (1, 1))
        self.assertEqual([(e['side'], e['message']) for e in found['errors']],
                         [('SERVER', 'scripts.rson lists a file that is not there'), ('SERVER', 'wrong'), ('', 'wrong')])  # fmt: skip
        self.assertIn('On SERVER: wrong', live_check.text(found))

    def test_mods_switched_for_the_start(self):
        found = live_check.check(self.game, on=['off'], off=['ON'])
        self.assertEqual([Path(one.partition('\t')[0]).name for one in self.given], ['off.nut'])
        self.assertEqual(found['mods'], 1)

    def test_a_check_that_cannot_run_does_not_hold_up_the_start(self):
        with mock.patch.object(live_check, 'program', side_effect=live_check.NoCheck('no program')):
            found = live_check.before_start(self.game)
        self.assertEqual((found['errors'], found['notRun']), ([], 'no program'))
        self.assertIn('not checked', live_check.text(found))


class SwitchedBack(unittest.TestCase):
    """A start switches mods, and after it only those are switched back."""

    def test_mods_installed_since_stay_on(self):
        with tempfile.TemporaryDirectory() as folder:
            game = Path(folder)
            for name in ('Mod.One', 'Mod.Two'):
                (game / 'mods' / name).mkdir(parents=True)
                (game / 'mods' / name / 'mod.vdf').write_text(
                    f'"Mod" {{ "id" "{name}" "name" "{name}" "author" "Test" "version" "1.0.0" "description" "A test" }}', encoding='utf-8')
            listed = game / 'mods/mods.vdf'
            listed.write_text('"ModList"\n{\n"Mod.One" "1"\n"Mod.Two" "0"\n}\n', encoding='utf-8')
            before, now = live_game._set_mods(game, ['Mod.Two'], ['Mod.One'])
            live_game._switch_parts(game, now)
            self.assertIn('"Mod.One" "0"', ' '.join(listed.read_text('utf-8').split()))
            # The test ends without its stop, and a mod is installed before the next start.
            listed.write_text(listed.read_text('utf-8').replace('}', '"Mod.New" "1"\n}'), encoding='utf-8')
            live_game._put_back(game, dict(switched=before))
            text = ' '.join(listed.read_text('utf-8').split())
            for line in ('"Mod.One" "1"', '"Mod.Two" "0"', '"Mod.New" "1"'):
                self.assertIn(line, text)


    def test_a_pack_is_switched_by_its_id_and_by_its_folder(self):
        with tempfile.TemporaryDirectory() as folder:
            game = Path(folder)
            for place, name in (('PackFolder', 'Some.Pack'), ('PackFolder/mods/One', 'Part.One'), ('PackFolder/mods/Two', 'Part.Two')):
                (game / 'mods' / place).mkdir(parents=True, exist_ok=True)
                (game / 'mods' / place / 'mod.vdf').write_text(
                    f'"Mod" {{ "id" "{name}" "name" "{name}" "author" "Test" "version" "1.0.0" "description" "A test" }}', encoding='utf-8')
            row = dict(id='Some.Pack', label='Some', parts=[dict(id='Part.One', folder='One'), dict(id='Part.Two', folder='Two')], left_out=[], notes=[])
            with mock.patch('universal_mod_packs.composed', return_value={'PackFolder': row}):
                from universal_mod_packs import with_parts

                for name in ('some.pack', 'PackFolder'):
                    self.assertEqual(with_parts(game, [name, 'Other']), ['Part.One', 'Part.Two', 'Other'])


class OwnFiles(unittest.TestCase):
    """A file that 2 game folders share by a hard link is only changed in the one that is written to."""

    def test_writes_and_additions_stay_in_their_folder(self):
        with tempfile.TemporaryDirectory() as folder:
            other, mine = Path(folder, 'other'), Path(folder, 'mine')
            for change in (lambda: live_files.write(mine, 'new'), lambda: live_files.append(mine, 'new')):
                other.write_bytes(b'old')
                mine.unlink(missing_ok=True)
                os.link(other, mine)
                change()
                change()
                self.assertEqual(other.read_bytes(), b'old')
                self.assertIn(mine.read_bytes(), (b'new', b'oldnewnew'))
            self.assertEqual(sorted(p.name for p in Path(folder).iterdir()), ['mine', 'other'])

    def test_no_writer_of_the_live_tool_goes_around_it(self):
        allowed = {'live_files.py', 'runtime_diagnostics.py', 'live_console.py', 'live_steps.py', 'live_other.py'}  # new names, or a file of the caller
        for path in sorted(Path(live_game.__file__).parent.glob('live_*.py')):
            if path.name not in allowed:
                self.assertNotRegex(path.read_text('utf-8'), r"\.write_(text|bytes)\(", path.name)


class EnumCheck(unittest.TestCase):
    """Members that an enum does not have, found by the program itself."""

    def setUp(self):
        try:
            live_check.program([])
        except live_check.NoCheck as error:
            self.skipTest(str(error))
        self.game = Path(tempfile.mkdtemp(prefix='rut-start-'))
        self.addCleanup(shutil.rmtree, self.game, True)
        self.write('platform', 'sh_a.nut', '''global enum eKit
{
    ONE, // TWO
    THREE = 1 << 2,
    FOUR
    #if SERVER
    ONLY_SERVER,
    #endif
}
enum eOwn { HERE }
void function A() { local a = eKit.THREE + eKit.FOUR }
void function B() { return eKit.LOST }
''')
        (self.game / 'mods/On').mkdir(parents=True)
        (self.game / 'mods/On/mod.vdf').write_text('"Mod" { "id" "On" }', encoding='utf-8')

    def write(self, where, name, text):
        file = self.game / where / 'scripts/vscripts' / name
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text, encoding='utf-8')

    def found(self):
        return [(one['mod'], one['line'], one['side'], one['message'].rpartition(' ')[2], one['inGame']) for one in live_check.check(self.game)['errors']]

    def test_members_that_are_not_there(self):
        self.write('mods/On', 'on.nut', '''void function C( table t )
{
    if ( "MAYBE" in eKit )
        print( eKit.MAYBE )
    print( eKit.TWO + "eKit.TEXT" ) // eKit.NOTE
    print( t.eKit.FIELD + eKit.len() + eOwn.NOT_MINE )
    print( eKit.ONLY_SERVER )
}
void function D()
{
    print( eKit.MAYBE )
}
#if false
int x = eKit.NEVER
#endif
''')
        every = 'SERVER, CLIENT, UI'
        self.assertEqual(self.found(), [
            ('', 12, every, 'LOST', True), ('On', 5, every, 'TWO', False),
            ('On', 7, 'CLIENT, UI', 'ONLY_SERVER', False), ('On', 11, every, 'MAYBE', False)])  # fmt: skip

    def test_a_mod_that_takes_a_member_out(self):
        self.write('platform', 'use.nut', 'void function E() { print( eKit.ONE ) }')
        self.write('mods/On/overrides', 'sh_a.nut', 'global enum eKit { THREE }')
        self.assertEqual([(line, member, own) for _, line, _, member, own in self.found()], [(1, 'ONE', False)])
        text = live_check.text(live_check.check(self.game))
        self.assertIn('use.nut:1', text)


class Standing(unittest.TestCase):
    """A hang, a slow load and a pause, with a clock and threads of the test."""

    def setUp(self):
        self.now, self.main, self.server, self.spent, self.had_read, self.asked = 100.0, 100.0, 100.0, {1: 0.0, 2: 0.0}, 0, 0
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        game = Path(self.folder.name)
        (game / FOLDER).mkdir(parents=True)

        def stacks(pid):
            self.asked += 1
            return [dict(thread=tid, name='', seconds=0, frames=[dict(address='0x140001000', function='Waits+0x4', module='r5apex.exe', offset='0x1000')]) for tid in (1, 2, 3)]

        self.stands = live_hang.Stands(
            game, 7, 'playable', clock=lambda: self.now, effort=lambda pid: (dict(self.spent), self.had_read), stacks=stacks, boxes=lambda *_: [],
            read=lambda *_: dict(main=dict(thread=1, count=1, last=self.main), server=dict(thread=2, count=1, last=self.server)))  # fmt: skip
        self.stands.system = 5.0

    def go(self, seconds, frames=(), works=None, reads=False):
        out = []
        for _ in range(round(seconds * 10)):
            self.now = round(self.now + 0.1, 3)
            for part in frames:
                setattr(self, part, self.now)
            if works:
                self.spent[works] += 0.1
            self.had_read += reads
            if found := self.stands.look():
                out.append(found)
        return out

    def test_a_game_that_waits_is_told_once_and_again_when_it_goes_on(self):
        self.assertEqual([], self.go(3, ('main', 'server')))
        found = self.go(60)
        self.assertEqual(['main'], [one.get('stands') for one in found])
        self.assertAlmostEqual(5.1, found[0]['seconds'], delta=0.2)
        self.assertEqual((False, [], 1), (found[0]['works'], found[0]['busyThreads'], self.asked))
        self.assertIn('Main thread 1', Path(found[0]['allStacks']).read_text())
        self.assertIn('THE GAME STANDS STILL: no main frame for', live_hang.text(found[0]))
        self.assertEqual(['main'], [one.get('goesOn') for one in self.go(1, ('main', 'server'))])
        # It has shown that it can take this long, so the next pause of this length is none.
        self.assertEqual([], self.go(30))

    def test_a_thread_that_never_ends_is_a_hang_as_well(self):
        self.go(1, ('main', 'server'))
        self.assertTrue(self.go(7, works=1)[0]['works'])

    def test_a_load_that_works_or_reads_is_none(self):
        for work in (dict(works=3), dict(reads=True)):
            with self.subTest(**work):
                self.spent[3] = 0.0
                self.stands.enter('loading')
                self.go(1, ('main', 'server'))
                found = self.go(25, **work)
                self.assertEqual(['main', 'main'], [one.get('stillLoading') for one in found])  # after 10 and 20 s
                self.assertEqual([], [one for one in found if 'stands' in one])
                self.go(1, ('main', 'server'))
                self.stands.longest.clear()

    def test_a_load_in_which_nothing_works_is_a_hang(self):
        self.stands.enter('loading')
        self.go(1, ('main', 'server'))
        self.go(3, works=3) if 3 in self.spent else None
        self.assertEqual(['main'], [one.get('stands') for one in self.go(12)])

    def test_the_server_alone_can_stand(self):
        self.go(1, ('main', 'server'))
        self.assertEqual(['server'], [one.get('stands') for one in self.go(12, ('main',))])

    def test_a_game_without_a_server_of_its_own_misses_none(self):
        self.assertEqual([], self.go(60, ('main',)))

    def test_the_caller_can_give_the_limit(self):
        self.stands.given = 2.0
        self.go(1, ('main', 'server'))
        self.assertAlmostEqual(2.1, self.go(4)[0]['seconds'], delta=0.2)

    def test_the_frames_of_another_start_are_not_taken(self):
        game = Path(self.folder.name)
        row = live_hang.ROW.pack(b'main', 5, 9, 2000.0, 250.0) + live_hang.ROW.pack(b'server', 0, 0, 0.0, 0.0)
        (game / FOLDER / live_hang.NOTE).write_bytes(live_hang.HEAD.pack(live_hang.MAGIC, 7, 1, 2) + row)
        self.assertEqual(dict(main=dict(thread=5, count=9, last=2.0, longest=0.25)), live_hang.beats(game, 7))
        self.assertIsNone(live_hang.beats(game, 8))


@unittest.skipUnless(os.name == 'nt', 'Windows only')
class Stacks(unittest.TestCase):
    def test_every_thread_of_a_program_is_read_and_goes_on(self):
        code = 'import threading,time; threading.Thread(target=time.sleep,args=(60,),daemon=True).start(); print(1,flush=True)\nfor _ in range(600): time.sleep(.1); print(2,flush=True)'
        with subprocess.Popen([sys.executable, '-c', code], stdout=subprocess.PIPE) as child:
            try:
                child.stdout.readline()
                found = live_stack.read(child.pid)
                self.assertGreaterEqual(len(found), 2)
                self.assertTrue(any('ntdll.dll' == (one['frames'][0]['module'] or '').lower() for one in found if one['frames']))
                self.assertTrue(any('Sleep' in (f['function'] or '') or 'Wait' in (f['function'] or '') or 'Delay' in (f['function'] or '') for one in found for f in one['frames']))
                for _ in range(3):
                    self.assertEqual(b'2', child.stdout.readline().strip())
            finally:
                child.kill()

    def test_threads_at_the_same_place_are_told_once(self):
        frames = [dict(address=None, module='a.dll', offset='0x10', function='Wait+0x2')] * 3
        text = live_stack.text([dict(thread=n, name='Job', seconds=1, frames=frames) for n in (4, 5)], frames=2)
        self.assertEqual(['Threads 4 5 (Job), 2 s of work so far', '    a.dll+0x10 Wait+0x2', '    a.dll+0x10 Wait+0x2', '    1 more'], text.splitlines())


if __name__ == '__main__':
    unittest.main()

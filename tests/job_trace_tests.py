"""The detail of the job log: every second has a cause, planted wastes are found with their place, and looking costs next to nothing."""

import json
import os
import re
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'foundation/scripts'))
import rut_trace_report as report  # noqa: E402

START = f'import sys; sys.path[:0] = [{str(ROOT / "foundation/scripts")!r}, {str(ROOT / "modules/RePort/porting/resource_model")!r}]\n'
PLANTED = START + '''
import concurrent.futures, hashlib, os, subprocess, threading, time
import rut_job_log as log

GUARD = threading.Lock()

def holder():
    with GUARD:
        time.sleep(2)  # HOLDS

def spin(seconds):
    end = time.perf_counter() + seconds
    while time.perf_counter() < end:
        pass  # SPINS

def main():
    if not os.path.exists('large.bin'):  # unchanged in the second job, so that it reads the same file again
        open('large.bin', 'wb').write(os.urandom(1 << 20) * 64)
    with log.job('planted', sys.argv[1:], listed=True):
        log.step('files')
        for _ in range(2):
            hashlib.sha256(open('large.bin', 'rb').read()).digest()  # READS
        log.step('lock')
        other = threading.Thread(target=holder)
        other.start()
        time.sleep(0.2)
        with GUARD:  # WAITS
            pass
        other.join()
        log.step('alone')
        spin(4)
        log.step('pool')
        with concurrent.futures.ProcessPoolExecutor(4) as pool:
            list(pool.map(spin, [0.5, 0.5, 0.5, 1.5]))
        log.step('programs')
        for _ in range(2):
            with subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(0.7); print(1)'], stdout=subprocess.PIPE) as done:
                done.stdout.read()  # LISTENS
        log.kept('a cache', 'thing', {'code': sys.argv[2], 'input': 'a'}, False, 0.3)

if __name__ == '__main__':
    main()
'''


def line_of(mark):
    return next(n for n, line in enumerate(PLANTED.splitlines(), 1) if line.endswith('# ' + mark))


class Planted(unittest.TestCase):
    """2 jobs with wastes whose place and size are known."""

    @classmethod
    def setUpClass(cls):
        cls.home = tempfile.TemporaryDirectory()
        cls.space = Path(cls.home.name)
        (cls.space / 'planted.py').write_text(PLANTED, encoding='utf-8')
        cls.env = {**os.environ, 'RUT_WORKSPACE': str(cls.space / 'space')}
        cls.env.pop('RUT_JOB_LOG', None)
        for word in 'one', 'two':
            subprocess.run([sys.executable, 'planted.py', 'same', word], cwd=cls.space, env=cls.env, check=True, capture_output=True, timeout=120)
        cls.folders = sorted((cls.space / 'space/logs').iterdir())
        cls.first, cls.second = (json.loads((folder / 'report.json').read_text(encoding='utf-8')) for folder in cls.folders)

    @classmethod
    def tearDownClass(cls):
        cls.home.cleanup()

    def waste(self, kind, text=''):
        return next(row for row in self.first['wastes'] if row['kind'] == kind and re.search(text, row['text']))

    def test_the_causes_add_up_to_the_time_of_the_job_and_of_each_step(self):
        self.assertAlmostEqual(sum(self.first['causes'].values()), self.first['seconds'], delta=0.02 * self.first['seconds'])
        self.assertEqual(['files', 'lock', 'alone', 'pool', 'programs'], [row['name'] for row in self.first['steps']])
        for row in self.first['steps']:
            self.assertAlmostEqual(sum(row['causes'].values()), row['seconds'], delta=max(0.05, 0.03 * row['seconds']), msg=row['name'])
        self.assertLess(self.first['causes'].get('unknown', 0), 0.1 * self.first['seconds'])

    def test_a_file_read_twice_has_its_place_and_bytes(self):
        row = next(row for row in self.first['again_files'] if row['what'] == 'read' and row['name'].endswith('large.bin'))
        self.assertEqual((2, 67.11), (row['times'], row['mb_again']))
        self.assertIn(f'planted.py:{line_of("READS")} main', next(iter(row['places'])))
        row = next(row for row in self.first['again_files'] if row['what'] == 'hash' and row['name'].endswith('large.bin'))
        self.assertEqual(2, row['times'])

    def test_a_lock_names_its_holder(self):
        row = self.waste('wait', 'GUARD')
        self.assertAlmostEqual(1.8, row['seconds'], delta=0.3)
        self.assertRegex(row['place'], rf'planted\.py:{line_of("WAITS")} main')
        self.assertRegex(row['detail'], rf'planted\.py:{line_of("HOLDS")} holder')

    def test_a_stretch_on_1_thread_names_its_code(self):
        row = self.waste('few cores', 'alone')
        self.assertAlmostEqual(4, row['seconds'], delta=0.6)
        self.assertRegex(row['place'], r'planted\.py:\d+ spin')

    def test_the_path_goes_through_the_longest_job_of_a_pool_and_through_programs(self):
        pool = next(row for row in self.first['steps'] if row['name'] == 'pool')
        self.assertGreater(pool['causes']['computing'] + pool['causes'].get('core', 0) + pool['causes'].get('unknown', 0), 1.3)
        programs = next(row for row in self.first['steps'] if row['name'] == 'programs')
        self.assertGreater(programs['causes']['program'], 1.2)
        self.assertEqual([2], [row['times'] for row in self.first['again_work'] if row['what'] == 'program'])

    def test_a_missed_result_says_which_input_changed(self):
        self.assertEqual(['not asked before in this or the last job'], list(self.first['kept']['a cache']['why']))
        self.assertEqual(['changed: code'], list(self.second['kept']['a cache']['why']))

    def test_the_second_job_is_compared_with_the_first(self):
        last = self.second['since_last']
        self.assertEqual(self.first['id'], last['id'])
        self.assertEqual({'files', 'lock', 'alone', 'pool', 'programs'}, {row['step'] for row in last['steps']})
        self.assertIn('large.bin', ''.join(next(iter(self.second['again_files']))['name']))
        self.assertGreaterEqual(self.second['again_since_last']['files']['count'], 1)
        self.assertIn('program', {row['what'] for row in self.second['again_since_last']['work']})

    def test_the_command_reads_many_jobs_at_once(self):
        done = subprocess.run([sys.executable, str(ROOT / 'app/scripts/universal_worker.py'), 'jobs', '--report', '--json'], env=self.env, capture_output=True, text=True, encoding='utf-8', timeout=60)
        value = json.loads(done.stdout)
        self.assertEqual(2, len(value['jobs']))
        lock = next(row for row in value['wastes'] if 'GUARD' in row['text'])
        self.assertEqual(2, lock['jobs'])
        self.assertAlmostEqual(3.6, lock['seconds'], delta=0.5)

    def test_the_detail_is_1_small_file_and_recording_costs_under_1_percent(self):
        for folder, value in zip(self.folders, (self.first, self.second)):
            self.assertFalse((folder / 'trace').exists())
            self.assertLess((folder / 'trace.jsonl.gz').stat().st_size, 100_000)
            self.assertLess(value['own_seconds'], 0.01 * value['seconds'] * value['processes'])
            self.assertEqual([], value['troubles'])


class Own(unittest.TestCase):
    def setUp(self):
        home = tempfile.TemporaryDirectory()
        self.addCleanup(home.cleanup)
        self.space = Path(home.name)
        self.env = {**os.environ, 'RUT_WORKSPACE': str(self.space / 'space')}
        self.env.pop('RUT_JOB_LOG', None)

    def run_code(self, code, **env):
        (self.space / 'code.py').write_text(START + code, encoding='utf-8')
        done = subprocess.run([sys.executable, 'code.py'], cwd=self.space, env={**self.env, **env}, capture_output=True, text=True, timeout=120)
        self.assertEqual(0, done.returncode, done.stderr)
        return done

    def logs(self):
        return list((self.space / 'space/logs').iterdir()) if (self.space / 'space/logs').is_dir() else []

    def test_a_short_command_leaves_nothing(self):
        self.run_code("import rut_job_log as log\nwith log.job('quick'):\n    open('x', 'w').write('1')\n")
        self.assertEqual([], self.logs())

    def test_switched_off_leaves_only_the_usual_log(self):
        self.run_code("import rut_job_log as log\nwith log.job('quick', listed=True):\n    log.step('a')\n", RUT_JOB_TRACE='0')
        names = {path.name for path in self.logs()[0].iterdir()}
        self.assertIn('job.log', names)
        self.assertFalse(names & {'report.json', 'trace.jsonl.gz', 'trace'})

    def test_a_failure_of_the_recording_does_not_reach_the_job(self):
        done = self.run_code("import rut_job_log as log, rut_trace, time\nrut_trace._look = lambda *a: 1 / 0\nrut_trace._file = lambda *a: 1 / 0\nwith log.job('quick', listed=True):\n"
                             "    log.step('a')\n    open('x', 'w').write('1')\n    time.sleep(0.3)\n    print(open('x').read())\n")
        self.assertIn('1', done.stdout)
        self.assertIn('ZeroDivisionError', (self.logs()[0] / 'report.txt').read_text(encoding='utf-8'))

    def test_a_killed_job_still_has_a_report(self):
        (self.space / 'code.py').write_text(START + "import rut_job_log as log, time\nwith log.job('endless', listed=True):\n    log.step('waits for ever')\n    time.sleep(60)\n", encoding='utf-8')
        with subprocess.Popen([sys.executable, 'code.py'], cwd=self.space, env=self.env) as job:
            time.sleep(6)
            job.kill()
        value, _ = report.build(self.logs()[0])
        self.assertGreater(value['seconds'], 2)
        self.assertEqual(['waits for ever'], [row['name'] for row in value['steps']])

    def test_the_work_never_notices_the_recording_whatever_it_is_given(self):
        """Jobs, threads, copies and arguments that are Mocks, raise when they are asked for anything, or count each question."""
        self.run_code("""import concurrent.futures, pathlib, shutil, threading, unittest.mock as mock
import rut_job_log as log, rut_trace
class Touchy:
    asked = []
    def __getattr__(self, name):
        Touchy.asked.append(name)
        raise RuntimeError('do not touch ' + name)
    def __call__(self, *args):
        return len(args)
    def __fspath__(self):
        raise RuntimeError('no path')
    __repr__ = __str__ = __eq__ = lambda self, *other: 1 / 0
    __hash__ = object.__hash__
odd = [Touchy(), mock.Mock(), mock.MagicMock(), {'name': mock.MagicMock()}, [Touchy()], float('nan'), b'x', None]
with log.job('odd', listed=True):
    assert rut_trace.on
    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        for work in (mock.Mock(return_value=7), mock.MagicMock(return_value=7)):
            for args in ((), (len,), *((value,) for value in odd)):
                work.reset_mock()
                assert pool.submit(work, *args, key=odd[0]).result() == 7
                assert len(work.mock_calls) == 1 and not work._mock_children.keys() - {'__str__'}, (work.mock_calls, work._mock_children)
        assert pool.submit(Touchy(), len, *odd).result() == 1 + len(odd)
        for value in odd[1:3]:
            assert not [name for name in value._mock_children if not name.startswith('__')] and not value.mock_calls, (value._mock_children, value.mock_calls)
        assert not Touchy.asked, Touchy.asked
    done = mock.Mock()
    for target in (done, Touchy()):
        thread = threading.Thread(target=target, name='t')
        thread.start(), thread.join()
    done.assert_called_once_with()
    for call in (lambda: open(mock.Mock()), lambda: shutil.copyfile(mock.Mock(), 'x')):
        try:
            call()
        except TypeError:
            pass
        else:
            raise AssertionError('no TypeError')
""")

    def test_looks_keep_no_stack_alive(self):
        self.run_code('import rut_job_log as log, threading, time, weakref, gc\nclass Big: pass\n'
                      "def work(seen):\n    big = Big()\n    seen.append(weakref.ref(big))\n    time.sleep(0.02)\n"
                      "with log.job('stacks', listed=True):\n    gc.disable()\n    seen = []\n    end = time.time() + 3\n    while time.time() < end:\n        work(seen)\n    time.sleep(0.3)\n    assert not [1 for one in seen if one()]\n")

    def test_1000_waits_of_a_loop_are_1_entry(self):
        self.run_code("import rut_job_log as log, time\nwith log.job('polls', listed=True):\n    for _ in range(200):\n        time.sleep(0.012)\n")
        trace = report.read(self.logs()[0])
        rows = [row for rows in trace.waits.values() for row in rows if row['c'] == 'sleep']
        self.assertLess(len(rows), 6)
        self.assertEqual(200, sum(row.get('n', 1) for row in rows))


class LongestChain(unittest.TestCase):
    """The longest chain of a job, on small traces that are written by hand."""

    @staticmethod
    def trace(spans, waits=()):
        trace = report.Trace()
        for number, given_by, kind, process, thread, begin, end, given in spans:
            row = {'k': 's', 'i': number, 'u': given_by, 'ty': kind, 'n': number, 't': thread, 'b': begin, 'e': end, 'c': end - begin, 'g': {}, 'x': {}, 'at': (process, thread)}
            trace.spans[number] = {**row, 'q': given} if given is not None else row
            trace.threads[process, thread].append(trace.spans[number])
        for process, thread, begin, end, cause, job in waits:
            trace.waits[process, thread].append({'k': 'w', 't': thread, 'b': begin, 'e': end, 'c': cause, 'd': job, 'u': f'{process}.1'})
        return trace.ready()

    def names(self, trace):
        path = report.critical_path(trace)
        self.assertAlmostEqual(trace.root['e'] - trace.root['b'], sum(row['e'] - row['b'] for row in path))
        return [(row['span']['n'], row['cause']) for row in reversed(path)]

    def test_time_in_which_a_worker_had_nothing_to_do_is_not_on_the_path(self):
        """The span of the worker process lies around its jobs and stood for all the time between them."""
        trace = self.trace(
            [('m.1', None, 'job', 'm', 1, 0, 10, None), ('m.2', 'm.1', 'pool job', 'w', 7, 6, 10, 6), ('w.1', None, 'process', 'w', 7, 1, 10, None), ('w.2', 'm.2', 'pool job', 'x', 9, 8, 10, 8)],
            [('m', 1, 6, 10, 'result', 'm.2'), ('w', 7, 8, 10, 'result', 'w.2')],
        )
        self.assertEqual([('m.1', None), ('m.2', None), ('w.2', None)], self.names(trace))

    def test_a_wait_that_lasts_into_the_first_moment_of_a_job_ends_no_path(self):
        """All that was before it was called unknown, back to the start of the job."""
        trace = self.trace(
            [('m.1', None, 'job', 'm', 1, 0, 10, None), ('m.2', 'm.1', 'pool job', 'm', 5, 6, 10, 5)],
            [('m', 1, 5, 10, 'result', 'm.2'), ('m', 5, 4, 6.0001, 'queue', None)],
        )
        found = self.names(trace)
        self.assertNotIn('unknown', [cause for _, cause in found])
        self.assertEqual(('m.1', None), found[0])

    def test_a_thread_that_slept_gave_nobody_a_result(self):
        """The thread that ends resting workers sleeps beside the whole job. It ended last and stood for all of the path."""
        trace = self.trace(
            [('m.1', None, 'job', 'm', 1, 0, 10, None), ('m.2', 'm.1', 'pool job', 'm', 5, 1, 9, 1), ('m.3', 'm.1', 'thread', 'm', 6, 1, 9.01, 1)],
            [('m', 1, 1, 9, 'signal', None)],
        )
        trace.spans['m.3']['x'] = {'sleep': 8.0}
        self.assertNotIn('m.3', [name for name, _ in self.names(trace)])


if __name__ == '__main__':
    unittest.main()

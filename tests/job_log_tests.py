"""The live log of a job: progress, failures, dead, silent and slow workers, killed jobs, and the rule that removes old logs.
Usage: python tests/job_log_tests.py"""

import gzip
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'foundation/scripts'))
import rut_job_log as log  # noqa: E402

HEAD = f'''
import os, subprocess, sys, time
from concurrent.futures import ProcessPoolExecutor
from concurrent.futures.process import BrokenProcessPool
sys.path.insert(0, {str(ROOT / 'foundation/scripts')!r})
import rut_job_log as log
log.LOOK = 0.2

@log.tracked('texture')
def make(name, how='quick'):
    if how == 'sleep':
        time.sleep(4)
    if how == 'die':
        time.sleep(1)
        os._exit(7)
    if how == 'busy':
        end = time.time() + 4
        while time.time() < end:
            pass
    if how == 'fail':
        raise ValueError('bad header in ' + name)
    return name
'''


class Jobs(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.space = Path(self.temp.name)
        self.env = {**os.environ, 'RUT_WORKSPACE': str(self.space)}
        self.env.pop(log.VARIABLE, None)
        self.env.pop('RUT_SETTINGS', None)  # the settings of this test, not those of the shell that starts it

    def begin(self, body, args='()'):
        script = self.space / 'work.py'
        text = '\n'.join('        ' + line for line in body.strip('\n').splitlines())
        script.write_text(HEAD + f"\nif __name__ == '__main__':\n    with log.job('porting', {args}) as job:\n{text}\n", encoding='utf-8')
        return subprocess.Popen([sys.executable, str(script)], env=self.env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)

    def run_job(self, body, args='()'):
        done = self.begin(body, args)
        out, err = done.communicate(timeout=60)
        folder = next((self.space / 'logs').iterdir())
        rows = [line.split('\t', 3) for line in (folder / 'job.log').read_text(encoding='utf-8').splitlines()]
        return done.returncode, rows, json.loads((folder / 'status.json').read_text(encoding='utf-8')), out + err

    def marks(self, rows, mark):
        return [text for _, m, _, text in rows if m == mark]

    def test_program_started_in_another_way(self):
        code, rows, status, _ = self.run_job('''
import subprocess
with log.another_way():
    try:
        subprocess.Popen(['no-such-program-here'])
    except OSError:
        pass
log.step('convert', 1)
''')
        self.assertEqual((code, status['state'], self.marks(rows, 'error')), (0, 'done', []))
        self.assertTrue(any('the next way is tried' in text for text in self.marks(rows, 'info')))

    def test_exit_code_that_is_an_answer(self):
        for answers, state in (('log.answers(4)', 'done'), ('pass', 'failed')):
            with self.subTest(answers):
                shutil.rmtree(self.space / 'logs', ignore_errors=True)
                code, _, status, _ = self.run_job(f'''
log.step('convert', 1)
{answers}
raise SystemExit(4)
''')
                self.assertEqual((code, status['state']), (4, state))

    def test_progress_across_worker_processes(self):
        code, rows, status, _ = self.run_job('''
log.step('convert', 3)
with ProcessPoolExecutor(2) as pool:
    for n in range(3):
        with log.item('asset', f'a{n}.vtf', counted=True):
            pool.submit(make, f'a{n}').result()
''')
        self.assertEqual((code, status['state'], status['done'], status['total']), (0, 'done', 3, 3))
        self.assertEqual(status['kinds']['texture']['done'], 3)
        self.assertIn('asset 2/3 "a1.vtf"', self.marks(rows, 'start'))
        self.assertEqual(len(self.marks(rows, 'start')), len(self.marks(rows, 'done')))
        self.assertNotEqual({p for _, m, p, t in rows if t.startswith('texture')}, {str(status['pid'])})
        self.assertTrue(self.marks(rows, 'worker'))

    def test_failing_item(self):
        code, rows, status, text = self.run_job('''
log.step('convert', 1)
with log.item('asset', 'C:/in/b.vmt', counted=True):
    make('b.vtf', 'fail')
''')
        self.assertEqual((code, status['state']), (1, 'failed'))
        self.assertEqual([f['name'] for f in status['failures']], ['b.vtf', 'C:/in/b.vmt'])
        self.assertIn('ValueError: bad header in b.vtf', self.marks(rows, 'error'))
        self.assertTrue(any('Traceback' in t for t in self.marks(rows, 'error')))
        self.assertEqual(len([t for t in self.marks(rows, 'error') if 'Traceback' in t]), 1)
        self.assertEqual(rows[-1][1], 'failed')
        self.assertIn('job.log', rows[-1][3])
        self.assertIn('job.log', text)

    def test_dead_worker(self):
        _, rows, status, _ = self.run_job('''
try:
    with ProcessPoolExecutor(1) as pool:
        pool.submit(make, 'c.vtf', 'die').result()
except BrokenProcessPool:
    pass
time.sleep(1.5)
''')
        lost = self.marks(rows, 'lost')
        self.assertEqual(len(lost), 1)
        self.assertIn('"c.vtf"', lost[0])
        self.assertIn('exit code 7', lost[0])
        self.assertEqual(status['failed'], 1)

    def test_parent_that_waits_for_a_dead_worker(self):
        _, rows, _, _ = self.run_job('''
from multiprocessing import get_context
worker = get_context('spawn').Process(target=make, args=('d.vtf', 'die'))
worker.start()
while worker.is_alive():
    time.sleep(0.1)
time.sleep(2)
''')
        self.assertIn('started it and still runs', self.marks(rows, 'lost')[0])
        self.assertTrue(self.marks(rows, 'still'))

    def test_silent_worker(self):
        _, rows, status, _ = self.run_job('''
with ProcessPoolExecutor(1) as pool:
    pool.submit(make, 'e.vtf', 'sleep').result()
''')
        still = self.marks(rows, 'still')
        self.assertTrue(any('nothing has moved' in t and 'texture "e.vtf"' in t for t in still), still)
        self.assertTrue(self.marks(rows, 'moves'))
        self.assertEqual(status['state'], 'done')

    def test_a_program_that_waits_for_a_lock_for_good_stays_still(self):
        """Its trace and the lines about its running pool go on, and neither is movement."""
        _, rows, _, _ = self.run_job('''
import threading
from concurrent.futures import ThreadPoolExecutor
lock = threading.Lock()
lock.acquire()
with ThreadPoolExecutor(2) as pool:
    [j.result() for j in [pool.submit(lock.acquire, True, 24) for _ in range(2)]]
''')
        first = next(at for at, row in enumerate(rows) if row[1] == 'beat')
        waits = rows[first:]  # before its first line about the pool the program still loads parts of itself
        self.assertGreaterEqual(len(self.marks(waits, 'still')), 2)
        self.assertLessEqual(len(self.marks(waits, 'moves')), 1, waits)  # when the wait ends

    def test_1_silent_worker_beside_busy_ones(self):
        _, rows, _, _ = self.run_job('''
with ProcessPoolExecutor(2) as pool:
    jobs = [pool.submit(make, 'f.vtf', 'sleep'), pool.submit(make, 'g.vtf', 'busy')]
    [j.result() for j in jobs]
''')
        still = self.marks(rows, 'still')
        self.assertTrue(still and all('"f.vtf" has not moved' in t for t in still), still)

    def test_slow_but_busy_worker(self):
        _, rows, _, _ = self.run_job('''
with ProcessPoolExecutor(1) as pool:
    pool.submit(make, 'h.vtf').result()
    pool.submit(make, 'i.vtf', 'busy').result()
''')
        self.assertEqual(self.marks(rows, 'still'), [])
        self.assertIn('texture "i.vtf" works for', self.marks(rows, 'slow')[0])

    def test_a_step_on_1_core_shows_beside_one_that_spreads(self):
        code, rows, status, _ = self.run_job("""
names = [f'part {i}' for i in range(4)]
log.step('alone', len(names))
for name in names[:2]:
    make(name, 'busy')
with ProcessPoolExecutor(4) as pool:
    list(pool.map(make, names))  # the workers are up before the step begins
    log.step('spread', len(names))
    list(pool.map(make, names, ['busy'] * 4))
""")
        self.assertEqual(code, 0)
        alone, spread = status['cores']['alone'], status['cores']['spread']
        # Shares and not seconds: on a busy PC a worker gets less than 1 core.
        self.assertGreater(alone['one_core_seconds'], alone['seconds'] / 2, status['cores'])
        self.assertLess(alone['cores'], 1.5, status['cores'])
        self.assertLess(spread['one_core_seconds'], spread['seconds'] / 2, status['cores'])
        self.assertGreater(spread['cores'], 2 * alone['cores'], status['cores'])
        told = self.marks(rows, 'use')
        self.assertTrue(any(re.match(r'step "alone": .* cores used, standard deviation .* on 1 core$', line) for line in told), told)

    def limits(self, **values):
        (self.space / 'universal-settings.json').write_text(json.dumps({'jobLogFewCoresSeconds': 2, 'jobLogWaitSeconds': 1, 'jobLogRepeatSeconds': 1, **values}))

    def test_slow_step_on_1_core_is_waste(self):
        self.limits(jobLogRepeatSeconds=None)
        code, rows, status, _ = self.run_job("""
log.step('alone')
make('a', 'busy')
make('b', 'busy')
""")
        told = self.marks(rows, 'waste')
        self.assertEqual(code, 0)
        self.assertRegex(told[0], r'^fewer than 2 cores busy for .*, [01]\.\d of \d+ on average in the last .*: step "alone".* At work: texture "[ab]"')
        self.assertLessEqual(len(told), 3, told)  # at 2, 4 and 8 seconds, not at every look
        self.assertEqual([row['text'] for row in status['waste']], told[-1:])

    def test_busy_cores_are_no_waste(self):
        self.limits(jobLogFewCores=0.3)
        _, rows, status, _ = self.run_job("""
log.step('alone')
make('a', 'busy')
""")
        self.assertEqual((self.marks(rows, 'waste'), status['waste']), ([], []))

    def test_limits_that_are_off_and_jobs_that_follow_others(self):
        for values in ({'jobLogFewCores': None, 'jobLogWaitSeconds': None, 'jobLogRepeatSeconds': None}, {'jobLogFollows': ['Porting']},
                       {'jobLogFollows': [Path(sys.executable).name]}):
            with self.subTest(values):
                shutil.rmtree(self.space / 'logs', ignore_errors=True)
                self.limits(**values)
                _, rows, _, _ = self.run_job("""
log.step('alone')
for _ in range(2):
    subprocess.run([sys.executable, '-c', 'import time; time.sleep(2)'])
""")
                self.assertEqual(self.marks(rows, 'waste'), [])

    def test_repeated_work_is_waste(self):
        self.limits(jobLogFewCores=None, jobLogWaitSeconds=None)
        _, rows, status, _ = self.run_job("""
for n in range(3):
    log.step('index the game')
    subprocess.run([sys.executable, '-c', 'import time; time.sleep(0.9)'])
    log.step(f'other {n}')
    time.sleep(0.9)
""")
        told = self.marks(rows, 'waste')
        self.assertTrue(any(re.match(r'step "index the game" ran 3 times, .* more than the longest', text) for text in told), told)
        self.assertTrue(any(re.match(r'program ".*time.sleep.*" ran 3 times', text) for text in told), told)
        self.assertFalse(any('other' in text for text in told), told)
        self.assertEqual(len(status['waste']), 2)

    def test_work_that_hands_on_to_itself_ran_once(self):
        self.limits(jobLogFewCores=None, jobLogWaitSeconds=None)
        _, rows, status, _ = self.run_job("""
with log.item('model', 'titan.mdl'):
    with log.item('model', 'titan.mdl'):
        time.sleep(2)
with log.item('model', 'two_ways.mdl'):
    try:
        with log.item('model', 'two_ways.mdl'):
            raise ValueError('bad hull')
    except ValueError:
        pass
for _ in range(3):
    with log.item('model', 'again.mdl'):
        time.sleep(0.9)
time.sleep(0.9)
""")
        told = self.marks(rows, 'waste')
        self.assertEqual(len([t for t in self.marks(rows, 'start') if 'titan.mdl' in t]), 1)
        self.assertEqual((status['kinds']['model']['done'], status['kinds']['model']['failed']), (5, 0))
        self.assertEqual(self.marks(rows, 'warn'), ['model "two_ways.mdl" failed on this way: bad hull'])
        self.assertEqual([t.split(' ran')[0] for t in told], ['model "again.mdl"'])

    def test_waits_are_waste(self):
        self.limits(jobLogFewCores=None)
        _, rows, _, _ = self.run_job("""
import threading
import rut_file_lock
held = subprocess.Popen([sys.executable, '-c', f'import sys, time; sys.path.insert(0, {log.__file__.rsplit(os.sep, 1)[0]!r})\\nimport rut_file_lock\\nwith rut_file_lock.file_lock("here.lock"): print(1, flush=True); time.sleep(2.5)'], stdout=subprocess.PIPE)
held.stdout.readline()
with log.item('merge', 'my mod'), rut_file_lock.file_lock('here.lock'):
    pass
held.wait()
held.stdout.close()
subprocess.run([sys.executable, '-c', 'import time; time.sleep(3)'])
""")
        told = self.marks(rows, 'waste')
        self.assertTrue(any(re.match(r'merge "my mod" waits for the lock here.lock for .*: held by process \d+', text) for text in told), told)
        self.assertTrue(any(re.match(r'merge "my mod" waited for the lock here.lock for \d', text) for text in told), told)
        self.assertTrue(any(re.match(r'waits for process \d+, which has done nothing for .*time.sleep\(3\)', text) for text in told), told)

    def test_steps_by_time_at_the_end(self):
        _, rows, _, _ = self.run_job("""
log.step('short')
time.sleep(1)
log.step('long')
make('a', 'busy')
""")
        told = [text for text in self.marks(rows, 'use') if text.startswith('by time: ')]
        self.assertRegex(told[0], r'cores on average, step "long"$')
        self.assertRegex(told[-1], r'cores on average, step "(short|start)"$')

    def test_the_look_for_waste_costs_little(self):
        """Below 1% of 1 core, also in a job with 20,000 different items and 128 programs."""
        owner = log._Owner('porting', [])
        owner.shown, state = True, owner.state
        state.steps[1] = {'name': 'convert', 'total': None, 'done': 0, 'at': 0.0}
        state.again = {('texture', f'{n}.vtf'): [1, 0.1, 0.1] for n in range(20000)}
        owner.alive = range(100, 228)
        for pid in owner.alive:
            state.parents[pid] = pid - 32 if pid >= 132 else 1
            owner.moved[pid], state.programs[pid] = 1000.0, 'a command'
        owner.cores.rows = [(1.0, 20.0)]
        began = time.process_time()
        for _ in range(100):
            owner.lost_time(1000.0)
        self.assertLess((time.process_time() - began) / 100, 0.01 * log.LOOK)

    def test_part_names_files_and_megabytes_once(self):
        _, rows, status, _ = self.run_job("""
with log.part('back up', 'my mod') as amount:
    amount.add(1500000)
    amount.add(500000)
with log.part('link', 'my mod'):
    pass
""")
        done = self.marks(rows, 'done')
        self.assertRegex(done[0], r'^back up "my mod" \(.*\) 2 files, 2\.0 MB$')
        self.assertRegex(done[1], r'^link "my mod" \([^)]*\)$')
        self.assertTrue(any(text.startswith('back up: 1 in ') for text in self.marks(rows, 'time')))

    def test_killed_job(self):
        job = self.begin('''
log.step('convert', 2)
make('j.vtf', 'sleep')
time.sleep(60)
''')
        logs = self.space / 'logs'
        end = time.time() + 20
        while time.time() < end and not list(logs.glob('*/status.json')):
            time.sleep(0.05)
        job.kill()
        job.communicate()
        folder = next(logs.iterdir())
        self.assertIn('start\t', (folder / 'job.log').read_text(encoding='utf-8'))
        shown = subprocess.run([sys.executable, str(ROOT / 'app/scripts/universal_worker.py'), 'jobs'], env=self.env, capture_output=True, text=True)
        self.assertIn('crashed', shown.stdout, shown.stderr)
        self.assertIn('texture "j.vtf"', shown.stdout)
        last = (folder / 'job.log').read_text(encoding='utf-8').splitlines()[-1]
        self.assertIn('\tcrashed\t', last)
        self.assertIn('"j.vtf"', last)

    def test_end_written_between_the_look_and_the_question(self):
        """The status is read while the job runs, then the job writes its end and leaves: it is done, not crashed."""
        folder = self.space / 'logs' / '20260101-000000-demo-1'
        folder.mkdir(parents=True)
        value = {'state': 'running', 'pid': 1, 'birth': 1, 'step': '', 'updated_unix': 0}
        (folder / 'status.json').write_text(json.dumps(value), encoding='utf-8')

        class Left:
            def birth(self, pid):
                (folder / 'status.json').write_text(json.dumps(value | {'state': 'done'}), encoding='utf-8')
                return None

        with mock.patch.object(log, '_Processes', Left):
            self.assertEqual(log.read(folder)['state'], 'done')

    def test_end_waits_for_a_reader(self):
        """Somebody reads the status for longer than a passing look: the end of the job still gets there."""
        path = self.space / 'status.json'
        path.write_text('{}', encoding='utf-8')
        reader = open(path, encoding='utf-8')
        threading.Timer(1, reader.close).start()
        self.assertTrue(log._atomic(path, {'state': 'done'}, last=True))
        self.assertEqual(json.loads(path.read_text(encoding='utf-8')), {'state': 'done'})

    def test_job_the_user_stopped(self):
        job = self.begin('''
log.step('convert', 2)
make('j.vtf', 'sleep')
time.sleep(60)
''')
        logs = self.space / 'logs'
        end = time.time() + 20
        while time.time() < end and not list(logs.glob('*/status.json')):
            time.sleep(0.05)
        job.kill()
        job.communicate()
        folder = next(logs.iterdir())
        (folder / 'cancelled').touch()  # what the window leaves
        shown = subprocess.run([sys.executable, str(ROOT / 'app/scripts/universal_worker.py'), 'jobs'], env=self.env, capture_output=True, text=True)
        self.assertIn('cancelled', shown.stdout, shown.stderr)
        self.assertNotIn('crashed', shown.stdout)
        self.assertIn('\tcancelled\t', (folder / 'job.log').read_text(encoding='utf-8').splitlines()[-1])

    def test_programs_and_secrets(self):
        _, rows, _, _ = self.run_job('''
log.step('pack')
subprocess.run([sys.executable, '-c', 'print("from the tool"); print("{1}")', '--api-key', 'abc123'], capture_output=True)
print('{"answer": 1}')
print('plain text', file=sys.stderr)
log.info('password=hunter2 https://me:pw@host/x')
''', "('--token', 'xyz789')")
        text = '\n'.join('\t'.join(row) for row in rows)
        for secret in ('abc123', 'xyz789', 'hunter2', ':pw@'):
            self.assertNotIn(secret, text)
        self.assertIn('from the tool', self.marks(rows, 'out'))
        self.assertIn('plain text', self.marks(rows, 'out'))
        self.assertNotIn('answer', text)
        self.assertIn('exit code 0', self.marks(rows, 'exit')[0])

    def test_quick_commands_leave_no_log(self):
        job = self.begin("print('{}')")
        job.communicate()
        self.assertFalse((self.space / 'logs').exists())

    def test_quick_run_of_the_queue_is_listed(self):
        for code in 0, 3:
            with self.subTest(code=code):
                _, rows, status, _ = self.run_job(f"job['code'] = {code}", "('decompile',), listed=True")
                self.assertEqual(status['state'], 'failed' if code else 'done')
                self.assertIn('porting decompile', self.marks(rows, 'job'))
                for folder in (self.space / 'logs').iterdir():
                    shutil.rmtree(folder)

    def test_events_of_a_port(self):
        _, rows, status, _ = self.run_job('''
emit = log.follow(lambda event: print(event.get('message', ''), file=sys.stderr))
emit({'kind': 'stage', 'stage': 'convert', 'count': 1})
emit({'kind': 'asset', 'id': 'a', 'status': 'Converting', 'path': 'k.mdl'})
emit({'kind': 'log', 'message': 'Warning: no camo'})
emit({'kind': 'asset', 'id': 'a', 'status': 'Converted', 'path': 'k.mdl'})
emit({'kind': 'new kind', 'x': 1})
''')
        self.assertEqual((status['done'], status['total']), (1, 1))
        self.assertEqual(self.marks(rows, 'warn'), ['Warning: no camo'])
        self.assertEqual(self.marks(rows, 'out'), [])
        self.assertIn('new kind', self.marks(rows, 'info')[0])

    def test_old_logs_go_by_the_rule(self):
        logs = self.space / 'logs'
        for name, age in (('20250101-000000-porting-1', 99), ('20260101-000000-porting-2', 1)):
            (logs / name).mkdir(parents=True)
            (logs / name / 'job.log').write_text('x' * 1000)
            (logs / name / 'status.json').write_text(json.dumps({'state': 'done'}))
            os.utime(logs / name, (time.time() - age * 86400,) * 2)
        body = "log.step('x'); time.sleep(1)"
        (self.space / 'universal-settings.json').write_text('{"jobLogKeepDays": null, "jobLogKeepMegabytes": null}')
        self.begin(body).communicate()
        self.assertEqual(len(list(logs.iterdir())), 3)
        (self.space / 'universal-settings.json').write_text('{}')
        self.begin(body).communicate()
        self.assertFalse((logs / '20250101-000000-porting-1').exists())
        self.assertTrue((logs / '20260101-000000-porting-2').exists())
        (self.space / 'universal-settings.json').write_text('{"jobLogKeepMegabytes": 0}')
        self.begin(body).communicate()
        self.assertEqual(len(list(logs.iterdir())), 1)


EXE = Path(os.environ.get('RUT_EXE') or os.environ.get('RESOURCE_RESEARCH_HOST') or ROOT / 'build/resource_universal.exe')  # the program that was just built, not an older one beside it


@unittest.skipUnless(EXE.is_file(), 'the program is not built')
class NativeJobs(unittest.TestCase):
    """The log that the program writes itself (foundation/job_log.cpp), read as the Python side reads its own."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.space = Path(self.temp.name)
        self.env = {**os.environ, 'RUT_WORKSPACE': str(self.space)}
        self.env.pop(log.VARIABLE, None)
        self.env.pop('RUT_SETTINGS', None)  # the settings of this test, not those of the shell that starts it

    def run_case(self, name, code=0, **env):
        done = subprocess.run([str(EXE), 'job-log-self-test', name], env={**self.env, **env}, capture_output=True, text=True, timeout=120)
        self.assertEqual(done.returncode, code, done.stdout + done.stderr)
        found = []
        logs = self.space / 'logs'
        for folder in sorted(logs.iterdir()) if logs.is_dir() else ():
            if (folder / 'status.json').is_file():
                rows = [line.split('\t', 3) for line in (folder / 'job.log').read_text(encoding='utf-8').splitlines()]
                self.assertTrue(all(len(row) == 4 for row in rows))
                found.append((rows, json.loads((folder / 'status.json').read_text(encoding='utf-8'))))
        return found

    def texts(self, rows, mark):
        return [text for _, m, _, text in rows if m == mark]

    def test_the_report_of_a_job_of_the_program(self):
        """Planted wastes of the program itself, with their place, and the same clock as Python's."""
        began = time.perf_counter()
        self.run_case('trace')
        ended = time.perf_counter()
        done = subprocess.run([sys.executable, '-B', str(ROOT / 'app/scripts/universal_worker.py'), 'jobs', '--report', '--json'], env=self.env, capture_output=True, text=True, timeout=120)
        self.assertEqual(done.returncode, 0, done.stderr)
        folder, = (self.space / 'logs').iterdir()
        value = json.loads((folder / 'report.json').read_text(encoding='utf-8'))
        source = (ROOT / 'tests/job_log_native_tests.cpp').read_text(encoding='utf-8').splitlines()
        places = {mark: f'tests/job_log_native_tests.cpp:{next(n for n, line in enumerate(source, 1) if line.endswith("// " + mark))} ' for mark in ('READS', 'WAITS', 'RUNS')}
        self.assertAlmostEqual(sum(value['causes'].values()), value['seconds'], delta=0.05 * value['seconds'])
        wastes = {(row['kind'], mark) for row in value['wastes'] for mark, place in places.items() if row['place'].startswith(place)}
        kinds = {mark: {kind for kind, at in wastes if at == mark} for mark in places}
        self.assertTrue(all(kinds.values()), (kinds, value['wastes']))
        self.assertIn('jobs held back', kinds['WAITS'])
        self.assertAlmostEqual(value['causes']['memory'], 0.7, delta=0.1)
        self.assertEqual([row['name'] for row in value['steps']], ['files', 'alone', 'loop', 'wait', 'programs'])
        with gzip.open(folder / 'trace.jsonl.gz', 'rt', encoding='utf-8') as lines:
            job = next(row for row in map(json.loads, lines) if row.get('ty') == 'job' and 'e' in row)
        self.assertTrue(began <= job['b'] <= job['e'] <= ended, (began, job['b'], job['e'], ended))

    def test_without_recording_only_the_usual_log(self):
        self.run_case('items', RUT_JOB_TRACE='0')
        folder, = (self.space / 'logs').iterdir()
        self.assertFalse((folder / 'trace').exists())

    def test_items_and_a_failed_one(self):
        (rows, status), = self.run_case('items')
        self.assertEqual((status['schema'], status['state'], status['done'], status['total'], status['failed']),
                         ('resource-job-status-v1', 'done', 3, 3, 1))
        self.assertEqual(self.texts(rows, 'start'), [f'texture {n}/3 "{x}.png"' for n, x in ((1, 'a'), (2, 'b'), (3, 'c'))])
        self.assertIn('bad header in b.png', self.texts(rows, 'fail')[0])
        self.assertIn('second line', self.texts(rows, 'error'))

    def test_failed_job(self):
        (rows, status), = self.run_case('fail', 3)
        self.assertEqual((status['state'], status['error']), ('failed', 'no level'))
        self.assertIn('scripts "SERVER": no level Log: ', self.texts(rows, 'failed')[0])

    def test_silent_item(self):
        (rows, status), = self.run_case('still')
        self.assertIn('bank "x.mbnk"', self.texts(rows, 'still')[0])
        self.assertEqual(status['state'], 'done')

    def test_wait_for_shared_work_is_not_a_stuck_job(self):
        found = {status['title']: (rows, status) for rows, status in self.run_case('wait')}
        rows, status = found['rebuild build']
        self.assertEqual(self.texts(rows, 'info'), ['waits for "research index"'])
        self.assertFalse(self.texts(rows, 'still'))
        self.assertEqual(len(self.texts(found['research index'][0], 'step')), 1)

    def test_stage_that_joins_its_side_task_is_not_stuck(self):
        (rows, _), = self.run_case('join')
        self.assertFalse(self.texts(rows, 'still'))
        self.assertEqual(len(self.texts(rows, 'done')), 2)

    def test_items_that_run_together_have_their_own_numbers(self):
        (rows, status), = self.run_case('together')
        self.assertEqual(self.texts(rows, 'start'), [f'package {n}/3 "{x}"' for n, x in ((1, 'a'), (2, 'b'), (3, 'c'))])
        self.assertTrue(self.texts(rows, 'done')[0].startswith('package 3/3 "c"'))
        self.assertEqual(status['done'], 3)

    def test_program_closed_during_a_job(self):
        (rows, status), = self.run_case('closed')
        self.assertEqual(status['state'], 'cancelled')
        self.assertIn('the program was closed', self.texts(rows, 'cancelled')[0])

    def test_failed_job_names_the_item_that_caused_it(self):
        (rows, _), = self.run_case('cause', 2)
        self.assertIn('stage "Bake": no light', self.texts(rows, 'failed')[0])

    def test_slow_but_busy_item(self):
        (rows, _), = self.run_case('slow')
        self.assertTrue(self.texts(rows, 'slow'))
        self.assertFalse(self.texts(rows, 'still'))

    def test_loop_reports_by_counter(self):
        running = subprocess.Popen([str(EXE), 'job-log-self-test', 'loop'], env=self.env)
        seen = []
        while running.poll() is None:
            for path in self.space.glob('logs/*/status.json'):
                try:
                    seen += [(x['done'], x['total']) for x in json.loads(path.read_text(encoding='utf-8'))['items'] if 'total' in x]
                except (OSError, ValueError):
                    pass
            time.sleep(.1)
        self.assertEqual(running.returncode, 0)
        self.assertTrue(seen and all(total == 64 for _, total in seen))
        rows = next(self.space.glob('logs/*/job.log')).read_text(encoding='utf-8').splitlines()
        self.assertLess(len([x for x in rows if '\ttime\t' not in x]), 10)
        self.assertFalse([x for x in rows if '\tstill\t' in x])

    def test_job_the_user_stopped(self):
        (rows, status), = self.run_case('cancel')
        self.assertEqual(status['state'], 'cancelled')
        self.assertTrue(self.texts(rows, 'cancelled'))

    def test_2_jobs_at_the_same_time(self):
        found = self.run_case('two')
        self.assertEqual({status['title'] for _, status in found}, {'research first', 'research second'})
        for rows, status in found:
            self.assertEqual(self.texts(rows, 'start'), [f'package "{status["title"].split()[1]}"'])

    def test_quick_work_leaves_no_log(self):
        self.assertEqual(self.run_case('quick'), [])

    def test_job_inside_a_job_and_secrets(self):
        (rows, status), = self.run_case('nested')
        self.assertEqual(status['title'], 'rebuild outer')
        self.assertIn('said inside', self.texts(rows, 'info'))
        text = '\n'.join(row[3] for row in rows)
        for secret in ('abc123', 'hunter2', 'pw@'):
            self.assertNotIn(secret, text)

    def test_helper_threads(self):
        (rows, _), = self.run_case('threads')
        self.assertIn('task "helper"', self.texts(rows, 'start'))
        self.assertNotIn('nobody hears this', '\n'.join(row[3] for row in rows))

    def test_work_without_lines_is_told(self):
        (rows, _), = self.run_case('beat')
        said = self.texts(rows, 'beat')
        self.assertTrue([x for x in said if re.match(r'run job log case: \d+ of \d+ ready, \d+ at work, .+ so far', x)], said)
        self.assertTrue([x for x in said if x.startswith('step "Light" ') and 'works: bank "large" for ' in x], said)
        self.assertFalse(self.texts(rows, 'still'))

    def test_a_job_ends_with_its_times(self):
        (rows, _), = self.run_case('times')
        times = json.loads(next(self.space.glob('logs/*/times.json')).read_text(encoding='utf-8'))
        self.assertEqual({kind: row['count'] for kind, row in times.items()},
                         {'step': 2, 'texture': 4, 'run job log case': 20, 'hash': 1, 'program cmd.exe': 1})
        reference = log.Times()
        reference.add(1.0, 'x')
        for row in times.values():
            self.assertEqual(list(row), list(reference.summary()))
            self.assertTrue(all(list(slow) == list(reference.summary()['slowest'][0]) for slow in row['slowest']))
        self.assertEqual(times['texture']['slowest'][0]['name'], 'slow')
        self.assertEqual(times['run job log case']['slowest'][0]['name'], 'number 7')
        self.assertGreater(times['run job log case']['slowest'][0]['deviations_from_average'], 3)
        self.assertEqual(times['program cmd.exe']['slowest'][0]['name'], 'level.bsp')
        said = self.texts(rows, 'time')
        self.assertTrue([x for x in said if x.startswith('texture: 4 in ') and 'standard deviation' in x], said)
        self.assertTrue([x for x in said if '"slow": +' in x and 'standard deviations' in x], said)

    def test_times_of_a_program_go_to_the_job_that_started_it(self):
        folder = self.space / 'logs/20260101-000000-porting-1'
        folder.mkdir(parents=True)
        self.run_case('times', **{log.VARIABLE: str(folder)})
        parts = [json.loads(line) for line in (folder / log.TIMES_PARTS).read_text(encoding='utf-8').splitlines()]
        state = log.State()
        for row in parts:
            state.add_times(row)
        self.assertEqual({kind: t.count for kind, t in state.times.items()}, {'run job log case': 20, 'hash': 1, 'program cmd.exe': 1})

    def test_program_of_another_job(self):
        folder = self.space / 'logs/20260101-000000-porting-1'
        folder.mkdir(parents=True)
        self.assertEqual(self.run_case('items', **{log.VARIABLE: str(folder)}), [])
        rows = [line.split('\t', 3) for line in (folder / 'job.log').read_text(encoding='utf-8').splitlines()]
        self.assertEqual(len(self.texts(rows, 'start')), 3)


if __name__ == '__main__':
    unittest.main()

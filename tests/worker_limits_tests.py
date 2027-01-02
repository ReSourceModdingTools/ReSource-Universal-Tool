"""Every job may use every core. Only memory that is really short holds work back."""

import contextlib
import os
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'app/scripts'), str(ROOT / 'modules/RePort/porting'), str(ROOT / 'modules/RePort/porting/shader_tool/converter-prototype')]

import port_jobs
import universal_resources as resources
import rut_job_log
from resource_model import concurrency, job_memory, ready_jobs


def fresh_measurements(test):
    """Nothing known from earlier jobs, and no other RUT process to look at."""
    folder = tempfile.TemporaryDirectory()
    test.addCleanup(folder.cleanup)
    for change in (
        mock.patch.object(job_memory, 'history', job_memory.History(Path(folder.name) / 'history.json')),
        mock.patch.object(job_memory.Claims, 'folder', Path(folder.name)),
    ):
        change.start()
        test.addCleanup(change.stop)
    change = mock.patch.object(concurrency, 'history', job_memory.history)
    change.start()
    test.addCleanup(change.stop)


def nothing(_):
    return os.getpid()


def has_loaded(names):
    """Of these modules, those that this worker knew before its job, and the worker. It stays at work so that each job gets its own worker."""
    time.sleep(0.5)
    return [name for name in names if name in sys.modules], os.getpid()


def loads_in_the_middle(name):
    """Was this module loaded while the job ran?"""
    before = name in sys.modules
    time.sleep(1)
    return before, name in sys.modules


def take(megabytes):
    return len(bytearray(megabytes << 20))


def only_what_the_system_has(test):
    """A limit that nothing reaches, so that only the free memory a test gives decides."""
    clean = {k: v for k, v in os.environ.items() if not k.startswith('RESOURCE_UNIVERSAL_')}
    change = mock.patch.dict(os.environ, {**clean, 'RESOURCE_UNIVERSAL_RAM_LIMIT_MIB': str(10**9)}, clear=True)
    change.start()
    test.addCleanup(change.stop)


def rest(seconds):
    time.sleep(seconds)


def work_hard(seconds):
    ends = time.process_time() + seconds
    while time.process_time() < ends:
        pass


class FreeMemoryTests(unittest.TestCase):
    """An allocation fails at whichever ends first, RAM or commit."""

    def system_with(self, ram, commit):
        def status(pointer):
            value = pointer._obj
            value.total, value.available, value.page_available = 1000 * resources.MIB, ram * resources.MIB, commit * resources.MIB
            return 1

        return mock.patch.object(resources.ctypes, 'WinDLL', lambda name: mock.Mock(GlobalMemoryStatusEx=status))

    def test_the_smaller_of_ram_and_commit_counts(self):
        for ram, commit in ((800, 300), (300, 800)):
            with self.system_with(ram, commit):
                self.assertEqual((1000 * resources.MIB, 300 * resources.MIB), resources.memory())

    def test_inner_pools_follow_the_smaller_one(self):
        clean = {k: v for k, v in os.environ.items() if k not in ('RESOURCE_UNIVERSAL_CPU_LIMIT', 'RESOURCE_UNIVERSAL_RAM_LIMIT_MIB')}
        with mock.patch.dict(os.environ, clean, clear=True), mock.patch.object(resources, 'cpu_count', lambda: 16):
            for ram, commit in ((800, 300), (300, 800)):
                with self.system_with(ram, commit):
                    self.assertEqual(3, resources.pool_workers(0, 16, worker_mib=100))


class Leases(unittest.TestCase):
    def setUp(self):
        self.rows = []
        clean = {k: v for k, v in os.environ.items() if not k.startswith('RESOURCE_UNIVERSAL_')}
        for change in (
            mock.patch.dict(os.environ, clean, clear=True),
            mock.patch.object(resources, '_read', lambda: list(self.rows)),
            mock.patch.object(resources, '_write', lambda rows: setattr(self, 'rows', list(rows))),
        ):
            change.start()
            self.addCleanup(change.stop)

    def test_jobs_at_the_same_time_all_get_every_core(self):
        with resources.lease(timeout=1) as first, resources.lease(timeout=1) as second, resources.lease(timeout=1) as third:
            self.assertEqual({resources.cpu_budget()}, {first['cpu'], second['cpu'], third['cpu']})
            self.assertEqual(3, len(self.rows))
        self.assertEqual([], self.rows)

    def test_a_guess_never_becomes_a_memory_limit(self):
        with resources.dispatch('porting', ['port']):
            self.assertNotIn('RESOURCE_UNIVERSAL_RAM_LIMIT_MIB', os.environ)
            self.assertEqual(str(resources.cpu_budget()), os.environ['RESOURCE_UNIVERSAL_CPU_LIMIT'])
        with resources.dispatch('porting', ['port', '--resource-memory-mib', '700']):
            self.assertEqual('700', os.environ['RESOURCE_UNIVERSAL_RAM_LIMIT_MIB'])
            self.assertEqual(str(os.getpid()), os.environ['RESOURCE_UNIVERSAL_RAM_ROOT'])
        self.assertNotIn('RESOURCE_UNIVERSAL_RAM_ROOT', os.environ)

    def test_a_limit_from_before_the_processors_became_less_is_lowered(self):
        for name in ('RESOURCE_UNIVERSAL_CPU_LIMIT', 'RESOURCE_UNIVERSAL_CPU_HINT'):
            with resources.dispatch('porting', ['port']), mock.patch.object(resources, 'cpu_count', lambda: 16):
                with mock.patch.dict(os.environ, {name: '32'}):
                    with resources.dispatch('porting', ['port']):  # inside the job of its parent
                        self.assertEqual('16', os.environ['RESOURCE_UNIVERSAL_CPU_LIMIT'])
                    self.assertEqual(16, resources.pool_workers(None, 99, worker_mib=1))
                    self.assertEqual(16, resources.staging_workers(99))
                    self.assertEqual(16, resources.cpu_budget())
            with mock.patch.object(resources, 'cpu_count', lambda: 16), mock.patch.dict(os.environ, {name: '32'}):
                with resources.dispatch('porting', ['port']):  # a job of its own
                    self.assertEqual('16', os.environ['RESOURCE_UNIVERSAL_CPU_LIMIT'])
            for wrong in ('0', '-1', 'many'):
                with mock.patch.dict(os.environ, {name: wrong}), self.assertRaises(ValueError):
                    resources.staging_workers(99)

    def test_a_memory_limit_above_what_is_free_is_no_error(self):
        with mock.patch.dict(os.environ, {'RESOURCE_UNIVERSAL_RAM_LIMIT_MIB': str(10**9)}):
            self.assertLessEqual(1, resources.pool_workers(None, 4))
            self.assertGreater(concurrency.free_memory(), 0)

    def test_known_memory_still_waits_for_its_turn(self):
        most = resources.memory()[0] // resources.MIB
        with resources.lease(memory_mib=most, timeout=1):
            with self.assertRaises(TimeoutError):
                with resources.lease(memory_mib=most, timeout=1):
                    pass


class Pool(unittest.TestCase):
    def setUp(self):
        only_what_the_system_has(self)
        fresh_measurements(self)

    def test_input_size_does_not_lower_the_worker_count(self):
        tasks = [(n, 1 << 30) for n in range(500)]
        groups = list(port_jobs.material_groups(tasks))
        self.assertEqual([(concurrency.resolve_execution(None, 'process', 500)['workers'], tasks)], groups)
        self.assertEqual([], list(port_jobs.material_groups([])))

    def test_a_pool_of_its_own_keeps_the_limit_of_the_run(self):
        with mock.patch.dict(os.environ, {'RESOURCE_UNIVERSAL_CPU_LIMIT': '1'}):
            with concurrency.worker_pool() as pool:
                self.assertEqual(1, pool._max_workers)
            with concurrency.worker_pool(2) as pool:
                self.assertEqual(2, pool._max_workers)

    def pool(self, free, seen=None, others=0, **kinds):
        """A pool with a reading, without workers. kinds: name = (jobs, {worker: most}, jobs not ended, workers that run one)."""
        pool = concurrency.MeasuredPool(32)
        self.addCleanup(pool.shutdown)
        pool._kinds = {kind: list(row[:3]) for kind, row in kinds.items()}
        pool._running = sum(row[2] for row in kinds.values())
        pool._read_at, pool._free, pool._seen, pool._others = 1.0, free, seen or {}, others
        pool._begun = {pid: (kind, 0.0) for kind, row in kinds.items() for pid in row[3]}
        self.addCleanup(lambda: (setattr(pool, '_running', 0), pool._kinds.clear()))
        return pool

    def test_measured_memory_decides_when_the_next_job_starts(self):
        for free, fits in ((179, False), (180, True)):  # 2 jobs that have 60 and may take 100, and 1 more of 100
            self.assertIs(fits, self.pool(free, {1: 60, 2: 60}, job=(3, {1: 100, 2: 100}, 2, (1, 2)))._fits('job'), free)
        self.assertTrue(self.pool(0)._fits('job'))  # 1 always runs

    def test_unmeasured_jobs_that_wait_for_a_core_do_not_hold_small_ones_back(self):
        """Seen on 2027-01-02: 4 model jobs waited for a core with 16.9 of 17.0 GB promised on a guess, and 22 workers had no job."""
        gigabyte = 1024**3
        job_memory.history.add('small', 0, gigabyte // 14)
        seen = {pid: gigabyte // 15 for pid in range(1, 33)}
        pool = self.pool(17 * gigabyte, seen, model=(4, {}, 4, ()), small=(0, {}, 0, ()))
        started = 0
        while started < 28 and pool._fits('small'):
            started += 1
            pool._kinds['small'][2], pool._running = started, 4 + started
            pool._begun[started] = 'small', 0.0
        self.assertEqual(28, started)
        self.assertFalse(pool._fits('model'))  # a 5th of the unknown kind waits until 1 of them was seen
        self.assertTrue(pool._fits('other'))  # another unknown kind shows what it needs
        pool._begun |= {pid: ('model', 0.0) for pid in range(29, 33)}  # now they run, not read yet
        self.assertTrue(pool._fits('small'))
        job_memory.history.add('large', 0, 4 * gigabyte)
        self.assertFalse(pool._fits('large'))

    def test_a_guess_ends_when_a_job_stops_growing_and_a_job_that_grows_holds_others_back(self):
        pool = self.pool(1000, {1: 10, 2: 10}, new=(4, {}, 4, (1, 2, 3, 4)))
        self.assertFalse(pool._fits('new'))
        # free shrinks by what the 4 take. 1 look says nothing yet, the 2nd of the same size ends the guess.
        for size, fits in ((12, False), (12, True), (100, True), (400, False)):
            look = {pid: size for pid in (1, 2, 3, 4)} | {5: 10}
            pool._processes = dict.fromkeys(look)
            with (
                mock.patch.object(concurrency, 'tree_memory', lambda pid, children: look[pid]),
                mock.patch.object(concurrency, 'free_memory', lambda children=None: 2000 - 4 * size),
            ):
                pool._read({})
            time.sleep(concurrency.Meter.PAUSE)
            pool._processes = {}
            self.assertIs(fits, pool._fits('new'), size)

    def test_giving_a_job_reads_no_process(self):
        readers, pools = set(), [concurrency.MeasuredPool(4), concurrency.MeasuredPool(4)]
        read, looks = concurrency.child_processes, concurrency.meter.looks

        def children():
            readers.add(threading.current_thread().name)
            return read()

        with mock.patch.object(concurrency, 'child_processes', children), pools[0], pools[1]:
            began = time.monotonic()
            jobs = [pool.submit(nothing, n) for n in range(200) for pool in pools]
            self.assertEqual(400, len([job.result() for job in jobs]))
            took = time.monotonic() - began
        self.assertEqual({'memory-meter'}, readers)
        # A reading each 0.2 s for all pools together, and 1 more when a pool gets its first job.
        self.assertLessEqual(concurrency.meter.looks - looks, took / concurrency.Meter.PAUSE + 4 + 2 * 400 // 10)

    def test_a_short_job_tells_what_it_needed(self):
        with concurrency.MeasuredPool(1) as pool:
            pool.submit(nothing, 0).result()
            pool.submit(take, 150).result()
        self.assertGreater(job_memory.history.need(f'{__name__}.take')[1], 150 * concurrency.MIB)
        self.assertLess(job_memory.history.need(f'{__name__}.nothing')[1], 120 * concurrency.MIB)

    def test_short_memory_still_finishes_every_job(self):
        pool = concurrency.MeasuredPool(4)
        with pool, mock.patch.object(concurrency, '_available_memory', lambda: 1):
            self.assertEqual(12, len([f.result() for f in [pool.submit(nothing, n) for n in range(12)]]))
        self.assertEqual(0, pool._running)


    def test_1_job_may_become_the_largest_and_the_others_stay_usual(self):
        # 10 jobs of a kind that usually takes 2 and once took 12 do not wait for 120.
        self.assertEqual(18 + 12, sum(concurrency.still_to_come([(2, 12)] * 10, [0] * 10)))
        self.assertEqual([0, 0, 12], concurrency.still_to_come([(2, 12)] * 3, [12, 5, 0]))
        self.assertEqual(0, sum(concurrency.still_to_come([(2, 12)], [13])))

    def test_workers_load_their_modules_while_they_have_no_job(self):
        """An earlier step had made the pool, so the modules were not loaded: each of 32 workers took 1.2 s of its first job for it."""
        names = ('sunau_is_not_there', 'mailbox', 'turtledemo')  # a missing one leaves the others
        with concurrency.model_batch():
            concurrency._BATCH.get()['pool'] = pool = concurrency.LastingPool(4)
            early = pool.submit(nothing, 0).result()
            concurrency.start_workers(4, names)
            ends = time.monotonic() + 60
            while len(pool._pool._processes) < 4 and time.monotonic() < ends:
                time.sleep(0.1)
            time.sleep(3)
            found = {worker: loaded for loaded, worker in pool.map(has_loaded, [names] * 4)}
        self.assertEqual(4, len(found))
        self.assertEqual([['mailbox', 'turtledemo']] * 3, [loaded for worker, loaded in found.items() if worker != early])

    def test_a_job_has_its_worker_for_itself(self):
        modules = ['mailbox', *(name for name in ('turtledemo', 'imaplib', 'poplib', 'xmlrpc.server'))]
        with concurrency.model_batch():
            concurrency.start_workers(1, modules)
            pool = concurrency._BATCH.get()['pool']
            before, after = pool.submit(loads_in_the_middle, modules[-1]).result()
        self.assertEqual(before, after)

    def test_workers_without_a_job_give_their_memory_back(self):
        with mock.patch.object(concurrency, 'pool_idle_seconds', lambda: 1), concurrency.LastingPool(2) as pool:
            first = pool.submit(nothing, 0).result()
            ends = time.monotonic() + 30
            while pool._pool and time.monotonic() < ends:
                time.sleep(0.1)
            self.assertIsNone(pool._pool)
            self.assertNotEqual(first, pool.submit(nothing, 0).result())
        self.assertRaises(RuntimeError, pool.submit, nothing, 0)


class Programs(unittest.TestCase):
    def setUp(self):
        only_what_the_system_has(self)
        fresh_measurements(self)

    def run_jobs(self, pool_size, total, need, jobs=12, known=None, size=None, name='job'):
        """Jobs whose programs use need bytes of total. Returns (most side by side, the order, the lines of the log)."""
        os.environ.pop('RESOURCE_UNIVERSAL_RAM_LIMIT_MIB', None)
        lock, now, most, order, lines = threading.Lock(), [], [], [], []

        class Usage(job_memory.Usage):
            def read(self):
                return self._ended or ((100, 100, 0.0) if self in now else (0, 0, 0.0))

        def job(index):
            usage = job_memory._current.usage
            with lock:
                now.append(usage)
                order.append(index)
                most.append(len(now))
            time.sleep(0.05)
            usage._ended = 0, need, 0.0
            with lock:
                now.remove(usage)
            if index == 1:
                raise RuntimeError('a job that fails gives its place back')
            return index

        if known:
            job_memory.history.add(name, 0, known)
        with (
            mock.patch.dict(os.environ, {'RESOURCE_UNIVERSAL_RAM_RESERVE_MIB': '0'}),
            mock.patch.object(concurrency, 'Usage', Usage),
            mock.patch.object(concurrency, '_available_memory', lambda: total - 100 * len(now)),
            mock.patch.object(concurrency.account, 'start', lambda *_, **__: ''),  # how busy the PC is does not matter here
            mock.patch.object(concurrency.account, 'end', lambda: None),
            mock.patch.object(rut_job_log, 'write', lambda mark, text, *a, **k: lines.append((mark, text))),
            concurrency.ProgramPool(pool_size, name, size) as pool,
        ):
            given = [pool.submit(job, index) for index in range(jobs)]
            self.assertIsInstance(given[1].exception(), RuntimeError)
            self.assertEqual([0, *range(2, jobs)], [j.result() for j in given if j is not given[1]])
        self.assertEqual((0, []), (pool._open, pool._jobs))
        return max(most), order, lines

    def test_jobs_start_as_far_as_their_measured_need_fits(self):
        # Each program uses 100. With 250 in total 2 fit, with 50 only the 1 that always runs.
        for total, fit in ((250, 2), (50, 1), (10**6, 4)):
            self.assertEqual(fit, self.run_jobs(4, total, 100, known=100)[0], total)

    def test_a_pool_that_waits_says_why(self):
        lines = self.run_jobs(4, 250, 100, known=100)[2]
        self.assertTrue([text for mark, text in lines if 'waits for memory' in text and 'needs' in text and 'free' in text])
        use = [text for mark, text in lines if mark == 'use']
        self.assertEqual(1, len(use))
        self.assertIn('12 jobs', use[0])
        self.assertIn('most 2 of 4', use[0])
        self.assertIn('waited for memory', use[0])

    def test_a_pool_that_waits_gives_the_numbers_to_the_report(self):
        seen, real = [], rut_job_log.Waiting.look
        with mock.patch.object(rut_job_log.Waiting, 'look', lambda self, why='', **facts: (seen.append((self.what, facts)), real(self, why, **facts))[1]):
            self.run_jobs(4, 250, 100, known=100)
        memory = [facts for what, facts in seen if what == 'memory']
        self.assertTrue(memory)
        for facts in memory:
            self.assertEqual({'need', 'promised', 'used', 'jobs'}, set(facts))
            self.assertEqual(100, facts['need'])
            self.assertGreaterEqual(100 * facts['jobs'], facts['used'])  # one may not have started its program yet
            self.assertGreaterEqual(facts['promised'], facts['used'])

    def test_jobs_of_an_unknown_kind_start_a_few_at_a_time(self):
        self.assertIn(self.run_jobs(12, 10**6, 100)[0], range(2, 13))

    def test_a_job_that_waits_starts_when_others_give_memory_back(self):
        free, begun, start = [0], threading.Event(), threading.Event()
        job_memory.history.add('job', 0, 100)

        def work():
            begun.set()
            start.wait(30)

        reserve = mock.patch.dict(os.environ, {'RESOURCE_UNIVERSAL_RAM_RESERVE_MIB': '0'})
        with reserve, mock.patch.object(concurrency, '_available_memory', lambda: free[0]), concurrency.ProgramPool(2, 'job') as pool:
            try:
                first = pool.submit(work)
                self.assertTrue(begun.wait(30))
                second = pool.submit(int)
                time.sleep(0.1)
                self.assertFalse(second.done())
                self.assertFalse(pool.fits())
                free[0] = 1000
                self.assertEqual(0, second.result(timeout=30))
                self.assertFalse(first.done())
            finally:
                start.set()

    def test_the_need_follows_the_size_of_the_input(self):
        need, history = job_memory.history.need, job_memory.history
        self.assertIsNone(need('porter', 5))
        history.add('porter', 1000, 1000)
        history.add('porter', 10, 50)
        self.assertEqual([(50, 50), (1000, 1000), (4000, 4000), (1000, 1000)], [need('porter', 9), need('porter', 100), need('porter', 4000), need('porter')])
        history.add('porter', 10, 20)  # a lighter job does not hide at once what the others need
        self.assertEqual((44, 44), need('porter', 10))
        history.save()
        self.assertEqual((44, 44), job_memory.History(history.path).need('porter', 10))

    def test_other_processes_see_what_jobs_may_still_take(self):
        mine, other = job_memory.Claims(), job_memory.Claims()
        other.tell([(os.getpid(), 70), (1, 30)])
        mine.tell([(os.getpid(), 5)])
        self.assertEqual((100, 5), (mine.others(), other.others()))
        other.tell(())
        self.assertEqual(0, mine.others())

    @unittest.skipUnless(os.name == 'nt', 'Windows keeps a file that is open')
    def test_the_last_claim_takes_its_folder_away(self):
        """Programs that claim and release at the same time lose no claim, are alone 1 at a time and leave no folder."""
        with tempfile.TemporaryDirectory() as top:
            folder, count = Path(top) / 'claims', Path(top) / 'count'
            count.write_text('0', encoding='ascii')
            code = (
                'import sys\nfrom pathlib import Path\nsys.path[:0] = sys.argv[3:]\nfrom resource_model import job_memory\n'
                'job_memory.Claims.folder, count = Path(sys.argv[1]), Path(sys.argv[2])\nclaim = job_memory.Claims()\n'
                'for turn in range(60):\n'
                '    with claim.alone():\n        count.write_text(str(int(count.read_text()) + 1))\n'
                '    claim.tell([(1, turn + 1)])\n    assert claim.path.is_file(), "the claim is lost"\n    claim.tell(())\n'
            )
            runs = [subprocess.Popen([sys.executable, '-c', code, str(folder), str(count), *sys.path], stderr=subprocess.PIPE, text=True) for _ in range(6)]
            self.assertEqual([''] * 6, [run.communicate()[1] for run in runs])
            self.assertEqual('360', count.read_text(encoding='ascii'))
            self.assertFalse(folder.exists())

    def test_small_jobs_start_side_by_side_beside_large_promises(self):
        """Seen on 2027-01-02: 25 GB free, 269 GB promised to the jobs of others, and 21 exports of 50 MB ran 1 by 1."""
        other, gigabyte = job_memory.Claims(), 1024**3
        other.tell([(1, 269 * gigabyte)])
        self.addCleanup(other.tell, ())
        for kind, need, at_once in (('small', gigabyte // 20, 12), ('large', 3 * gigabyte, 1)):
            job_memory.history.add(kind, 0, need)
            running, most, lock, go = 0, 0, threading.Lock(), threading.Event()

            def work(_):
                nonlocal running, most
                with lock:
                    running += 1
                    most = max(most, running)
                    if running == at_once:
                        go.set()
                go.wait(5)
                time.sleep(0.05)
                with lock:
                    running -= 1

            with (
                self.subTest(kind),
                mock.patch.object(concurrency, '_available_memory', lambda: 25 * gigabyte + concurrency.memory_reserve()),
                mock.patch.object(concurrency.account, 'start', lambda *_, **__: ''),
                mock.patch.object(concurrency.account, 'end', lambda: None),
                concurrency.ProgramPool(12, kind) as pool,
            ):
                list(pool.map(work, range(12 if at_once > 1 else 3)))
                self.assertEqual(at_once, most)

    def test_each_kind_of_job_has_its_own_line_without_the_pause(self):
        for make in (lambda: concurrency.LastingPool(2), lambda: concurrency.ProgramPool(2)):
            lines = []
            with (
                self.subTest(make().__class__.__name__),
                mock.patch.object(rut_job_log, 'write', lambda mark, text, *a, **k: lines.append(text) if mark == 'use' else None),
                make() as pool,
            ):
                list(pool.map(rest, [0.2] * 4))
                time.sleep(2)
                list(pool.map(work_hard, [0.3] * 6))
            rows = {line.split(':')[0].split('.')[-1]: line for line in lines}
            self.assertEqual(3, len(lines), lines)
            self.assertRegex(rows['rest'], r'4 jobs in (0|1)\.\d+ s .*most [12] of 2\), 0\.[01] cores')
            self.assertRegex(rows['work_hard'], r'6 jobs in (0|1|2)\.\d+ s .*most [12] of 2\)')
            self.assertRegex(rows['pool of 2 workers'], r'10 jobs of 2 kinds, .* and (2|3)[. ].* without a job')
            if make().__class__ is concurrency.LastingPool:
                self.assertRegex(rows['work_hard'], r', (0\.[5-9]|[12]\.\d) cores used')

    def test_overlapping_jobs_count_once(self):
        worked, total, most = job_memory.together([(0, 2), (1, 3), (10, 11), (11, 12)])
        self.assertEqual((5, 6, 2), (worked, total, most))

    def test_small_work_of_many_pools_never_takes_all(self):
        free = 1000.0
        for _ in range(200):  # each pool takes as much as it may, beside promises of more than there is
            most = next(size for size in range(1000, -1, -1) if concurrency.has_room(free, 5000, size))
            self.assertLessEqual(most, free / 10)
            free -= most
        self.assertGreater(free, 0)
        self.assertFalse(concurrency.has_room(-1, 0, 0.5))

    def test_a_program_is_measured_with_its_helpers(self):
        code = 'import subprocess, sys; b = bytearray({0} << 20); {1}'
        code = code.format(150, f"subprocess.run([sys.executable, '-c', 'b = bytearray(100 << 20)'])")
        with concurrency.ProgramPool(2, 'measured') as pool:
            pool.submit(subprocess.run, [sys.executable, '-c', code], check=True).result()
        self.assertGreater(job_memory.history.need('measured')[1], 250 * concurrency.MIB)
        self.assertLess(job_memory.history.need('measured')[1], 400 * concurrency.MIB)

    def test_a_limit_is_for_the_whole_tree_and_not_for_each_pool(self):
        limit = {'RESOURCE_UNIVERSAL_RAM_LIMIT_MIB': '1000', 'RESOURCE_UNIVERSAL_RAM_ROOT': '10'}
        # 10 is the build, 20 a porter with this pool, 30 its program, 40 another porter.
        tree = {10: [20, 40], 20: [30]}
        used = {10: 100, 20: 200, 30: 50, 40: 300, 50: 9999}
        with (
            mock.patch.dict(os.environ, limit),
            mock.patch.object(concurrency, 'child_processes', lambda: tree),
            mock.patch.object(concurrency, 'process_memory', lambda pid: (used[pid] * concurrency.MIB, 0)),
            mock.patch.object(concurrency, '_available_memory', lambda: 10**12),
        ):
            self.assertEqual(350 * concurrency.MIB, concurrency.free_memory())
            self.assertEqual([50 * concurrency.MIB], concurrency.program_memory(20))

    def test_the_first_pool_names_the_tree_for_the_programs_it_starts(self):
        clean = {k: v for k, v in os.environ.items() if not k.startswith('RESOURCE_UNIVERSAL_')}
        with mock.patch.dict(os.environ, clean, clear=True):
            with concurrency.ProgramPool(1):
                self.assertEqual(str(os.getpid()), os.environ['RESOURCE_UNIVERSAL_RAM_ROOT'])

    def test_without_a_named_limit_all_but_the_reserve_is_used(self):
        clean = {k: v for k, v in os.environ.items() if not k.startswith('RESOURCE_UNIVERSAL_')}
        with mock.patch.dict(os.environ, clean, clear=True), mock.patch.object(concurrency, 'tree_memory', lambda pid, children=None: 20):
            share = resources.pool_share('resourcePoolRamReserveShare')
            for installed, free in ((1000, 600), (1000, 50), (None, 60)):
                with mock.patch.object(concurrency, '_memory_status', lambda: (installed, free)):
                    self.assertEqual(free - int((installed or 0) * share), concurrency.free_memory())
            with mock.patch.object(concurrency, '_memory_status', lambda: None):
                self.assertIsNone(concurrency.free_memory())
            with mock.patch.object(concurrency, '_memory_status', lambda: (10**12, 10**12)):
                os.environ['RESOURCE_UNIVERSAL_RAM_RESERVE_MIB'] = '1000'
                self.assertEqual(10**12 - 1000 * concurrency.MIB, concurrency.free_memory())
                os.environ['RESOURCE_UNIVERSAL_RAM_LIMIT_MIB'] = '1000'  # a limit that somebody named counts alone
                self.assertEqual(1000 * concurrency.MIB - 20, concurrency.free_memory())

    def test_programs_leave_the_reserve_free(self):
        clean = {k: v for k, v in os.environ.items() if not k.startswith('RESOURCE_UNIVERSAL_')}
        code = 'import time; block = bytearray(150 << 20); time.sleep(0.6)'
        with mock.patch.dict(os.environ, {**clean, 'RESOURCE_UNIVERSAL_RAM_RESERVE_MIB': '400'}, clear=True):
            machine = concurrency.tree_memory(os.getpid()) + 1000 * concurrency.MIB
            least, done = [machine], threading.Event()

            def status():
                return machine, machine - concurrency.tree_memory(os.getpid())

            def watch():
                while not done.wait(0.02):
                    least[0] = min(least[0], status()[1])

            with mock.patch.object(concurrency, '_memory_status', status):
                watcher = threading.Thread(target=watch)
                watcher.start()
                try:
                    with concurrency.ProgramPool(12) as pool:
                        list(pool.map(lambda _: subprocess.run([sys.executable, '-c', code], check=True), range(12)))
                finally:
                    done.set()
                    watcher.join()
        self.assertLess(least[0], 700 * concurrency.MIB)  # side by side
        self.assertGreaterEqual(least[0], 400 * concurrency.MIB)

    def setUp(self):
        fresh_measurements(self)

    def test_a_job_that_ends_during_the_look_does_not_count_twice(self):
        # 3 jobs of 100 use the 320 there are. 1 ends while the use of each is read.
        used = [100, 100, 100]

        def look():
            seen = list(used)
            used.pop()
            return seen

        with mock.patch.object(concurrency, 'free_memory', lambda: 320 - sum(used)):
            seen, free = concurrency.memory_reading(look)
        self.assertLess(free, sum(concurrency.still_to_come([(100, 100)] * 4, [*seen, 0])))

    def test_a_command_names_the_tree_before_its_first_pool(self):
        only_what_the_system_has(self)
        del os.environ['RESOURCE_UNIVERSAL_RAM_LIMIT_MIB']
        with resources.dispatch('conversion-batch', []):
            self.assertEqual(str(os.getpid()), os.environ['RESOURCE_UNIVERSAL_RAM_ROOT'])
        self.assertNotIn('RESOURCE_UNIVERSAL_RAM_ROOT', os.environ)

    def test_the_helpers_of_a_program_count_as_part_of_it(self):
        code = 'import subprocess, sys; subprocess.run([sys.executable, "-c", "print(1, flush=True); input()"])'
        with subprocess.Popen([sys.executable, '-c', code], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as program:
            program.stdout.readline()
            alone, used = concurrency.process_memory(program.pid)[0], concurrency.program_memory(os.getpid())
            program.communicate(b'\n')
        self.assertGreater(max(used), alone)


class LostSignals(unittest.TestCase):
    """A job that ends while another one looks at the memory has given its signal before that one waits for it."""

    def setUp(self):
        fresh_measurements(self)

    def test_a_job_that_ends_during_the_look_is_not_waited_for(self):
        with concurrency.ProgramPool(4, 'signal') as pool:
            ends, refused, begun = [], [], threading.Event()

            def look(job, take=False):
                if not pool._jobs:
                    return True, '', {}
                refused.append(job)
                begun.wait(5)
                begun.clear()
                ends[-1].set()  # it did not fit, and the job that was in the way ends before the wait begins
                time.sleep(0.005)
                return False, 'needs more', {'need': 1, 'promised': 0, 'used': 0, 'jobs': 1}

            def work(at):
                ends.append(end := threading.Event())
                begun.set()
                end.wait(5)
                return at

            began = time.monotonic()
            # Nobody looks again by the clock, so only the end of a job can begin the next one.
            with mock.patch.object(pool, '_look', look), mock.patch.object(ready_jobs, 'LOOK', 100), mock.patch.object(ready_jobs, 'AGAIN', 100):
                self.assertEqual(list(pool.map(work, range(12))), list(range(12)))
            self.assertLess(time.monotonic() - began, 20)
        self.assertTrue(refused)


class HangingHolder(unittest.TestCase):
    """1 program that hangs with the lock of the claims must not stop the others."""

    def hold(self, folder):
        code = (f'import sys, time; sys.path[:0] = {[p for p in sys.path if p]!r}\nfrom resource_model import job_memory\n'
                f'with job_memory._alone(job_memory.Path(sys.argv[1]) / "lock"): print("has it", flush=True); time.sleep(100)')
        program = subprocess.Popen([sys.executable, '-c', code, str(folder)], stdout=subprocess.PIPE)
        self.addCleanup(program.stdout.close)
        self.addCleanup(program.wait)
        self.addCleanup(program.kill)
        self.assertEqual(b'has it', program.stdout.readline().strip())
        return program

    def test_the_waiting_one_names_it_and_goes_on(self):
        fresh_measurements(self)
        told, holder = [], self.hold(job_memory.Claims.folder)
        with (
            mock.patch.object(rut_job_log, 'warn', told.append),
            mock.patch.object(job_memory, 'TELL', 0.2),
            mock.patch.object(job_memory, 'HOLD', 0.6),
            concurrency.ProgramPool(4, 'beside') as pool,
        ):
            self.assertEqual(list(range(8)), list(pool.map(lambda at: at, range(8), timeout=30)))
        self.assertEqual(2, len(told), told)  # that it waits, and that it goes on without the lock: each 1 time
        self.assertTrue(all(str(holder.pid) in line for line in told), told)

    def test_the_lock_is_free_again_when_it_is_stopped(self):
        fresh_measurements(self)
        holder = self.hold(job_memory.Claims.folder)
        holder.kill()
        holder.wait()
        with job_memory._alone(job_memory.Claims.folder / 'lock'):
            pass

    def test_nothing_is_measured_while_the_lock_is_held(self):
        fresh_measurements(self)
        held, inside, real = [], [], job_memory._alone

        @contextlib.contextmanager
        def alone(path):
            with real(path):
                held.append(threading.get_ident())
                try:
                    yield
                finally:
                    held.remove(threading.get_ident())

        def look(function):
            def seen(*args, **kwargs):
                inside.append(held.count(threading.get_ident()))
                return function(*args, **kwargs)
            return seen

        with (
            mock.patch.object(job_memory, '_alone', alone),
            mock.patch.object(concurrency, 'free_memory', look(concurrency.free_memory)),
            mock.patch.object(job_memory.Usage, 'read', look(job_memory.Usage.read)),
            concurrency.ProgramPool(4, 'measured') as pool,
        ):
            list(pool.map(lambda at: time.sleep(0.02), range(12)))
        self.assertTrue(inside)
        self.assertEqual(0, max(inside))

    def test_tests_have_accounts_of_their_own(self):
        code = (f'import sys; sys.path[:0] = {[p for p in sys.path if p]!r}\nfrom resource_model import core_account, job_memory\n'
                'print(job_memory.Claims.folder.name, core_account.NAME)')
        names = subprocess.run([sys.executable, '-c', code], capture_output=True, text=True, check=True).stdout.split()
        self.assertEqual(2, len(names))
        self.assertTrue(all('-test-' in name for name in names), names)


if __name__ == '__main__':
    unittest.main()

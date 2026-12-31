"""Every job may use every core. Only memory that is really short holds work back."""
import os
import subprocess
import sys
import threading
import time
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'app/scripts'), str(ROOT / 'modules/RePort/porting'), str(ROOT / 'modules/RePort/porting/shader_tool/converter-prototype')]

import port_jobs
import universal_resources as resources
from resource_model import concurrency


def nothing(_):
    return os.getpid()


def only_what_the_system_has(test):
    """A limit that nothing reaches, so that only the free memory a test gives decides."""
    clean = {k: v for k, v in os.environ.items() if not k.startswith('RESOURCE_UNIVERSAL_')}
    change = mock.patch.dict(os.environ, {**clean, 'RESOURCE_UNIVERSAL_RAM_LIMIT_MIB': str(10**9)}, clear=True)
    change.start()
    test.addCleanup(change.stop)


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

    def test_measured_memory_decides_when_the_next_job_starts(self):
        pool = concurrency.MeasuredPool(4)
        self.addCleanup(pool.shutdown)
        pool._processes, pool._measured = {1: None, 2: None}, True
        self.addCleanup(setattr, pool, '_processes', {})
        with mock.patch.object(concurrency, 'process_memory', lambda pid: (60, 100)):
            for running, free, fits in ((0, 0, True), (2, 179, False), (2, 180, True)):
                pool._running = running
                with mock.patch.object(concurrency, '_available_memory', lambda: free):
                    self.assertIs(fits, pool._fits(), (running, free))
        pool._running, pool._processes = 0, {}

    def test_short_memory_still_finishes_every_job(self):
        pool = concurrency.MeasuredPool(4)
        with pool, mock.patch.object(concurrency, '_available_memory', lambda: 1):
            self.assertEqual(12, len([f.result() for f in [pool.submit(nothing, n) for n in range(12)]]))
        self.assertEqual(0, pool._running)


class Programs(unittest.TestCase):
    def setUp(self):
        only_what_the_system_has(self)
        # The workers of other tests are programs of this process too.
        change = mock.patch.object(concurrency, 'program_peak', lambda pid: 0)
        change.start()
        self.addCleanup(change.stop)

    def test_the_first_program_shows_what_the_others_need(self):
        start = threading.Event()
        with mock.patch.object(concurrency, 'program_memory', lambda pid: [60]), concurrency.ProgramPool(3) as pool:
            self.addCleanup(start.set)
            self.assertTrue(pool.fits())
            first = pool.submit(start.wait)
            self.assertFalse(pool.fits())
            start.set()
            first.result()
            while pool._running:
                time.sleep(0.001)
            start.clear()
            pool._most = 100
            waiting = [pool.submit(start.wait)]
            for free, fits in ((139, False), (140, True)):
                with mock.patch.object(concurrency, '_available_memory', lambda: free):
                    self.assertIs(fits, pool.fits(), free)
            waiting += [pool.submit(start.wait) for _ in range(2)]
            with mock.patch.object(concurrency, '_available_memory', lambda: 10**6):
                self.assertFalse(pool.fits())
            start.set()

    def test_jobs_given_all_at_once_start_only_when_they_fit(self):
        lock, now, most, order = threading.Lock(), [], [], []

        def job(index):
            with lock:
                now.append(index)
                order.append(index)
                most.append(len(now))
            time.sleep(0.02)
            with lock:
                now.remove(index)
            if index == 1:
                raise RuntimeError('a job that fails gives its place back')
            return index

        # Each program uses 100. With 250 in total 2 fit, with 50 only the 1 that always runs.
        for total, fit in ((250, 2), (50, 1), (10**6, 4)):
            for seen in (now, most, order):
                seen.clear()
            with (
                mock.patch.object(concurrency, 'program_memory', lambda pid: [100] * len(now)),
                mock.patch.object(concurrency, '_available_memory', lambda: total - 100 * len(now)),
                concurrency.ProgramPool(4) as pool,
            ):
                jobs = [pool.submit(job, index) for index in range(12)]
                self.assertIsInstance(jobs[1].exception(), RuntimeError)
                self.assertEqual([0, *range(2, 12)], [j.result() for j in jobs if j is not jobs[1]])
            self.assertEqual([1, fit], [most[0], max(most)], total)
            self.assertEqual((0, 0), (pool._running, pool._started))

    def test_a_program_that_waits_for_memory_starts_when_others_give_it_back(self):
        free, start = [0], threading.Event()
        with (
            mock.patch.object(concurrency, 'program_memory', lambda pid: [100]),
            mock.patch.object(concurrency, '_available_memory', lambda: free[0]),
            concurrency.ProgramPool(2) as pool,
        ):
            self.addCleanup(start.set)
            pool.submit(int).result()
            first, second = pool.submit(start.wait), pool.submit(int)
            time.sleep(0.1)
            self.assertFalse(second.done())
            free[0] = 1000
            self.assertEqual(0, second.result(timeout=10))
            self.assertFalse(first.done())
            start.set()

    def test_jobs_without_a_program_do_not_let_all_the_others_start(self):
        lock, now, most = threading.Lock(), [], []

        def job(index):
            if index < 3:
                return  # it found its answer without a program
            with lock:
                now.append(index)
                most.append(len(now))
            time.sleep(0.05)
            with lock:
                now.remove(index)

        with (
            mock.patch.object(concurrency, 'program_memory', lambda pid: [100] * len(now)),
            mock.patch.object(concurrency, '_available_memory', lambda: 250 - 100 * len(now)),
            concurrency.ProgramPool(8) as pool,
        ):
            list(pool.map(job, range(12)))
        self.assertEqual(2, max(most))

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

    def test_workers_within_a_limit_wait_until_the_first_job_shows_its_need(self):
        with mock.patch.dict(os.environ, {'RESOURCE_UNIVERSAL_RAM_LIMIT_MIB': str(10**6), 'RESOURCE_UNIVERSAL_RAM_ROOT': str(os.getpid())}):
            with concurrency.MeasuredPool(2) as pool:
                pool.submit(concurrency._nothing).result()
                first = pool.submit(time.sleep, 0.3)
                self.assertFalse(pool._fits())
                pool.submit(int).result()
                self.assertTrue(first.done())
                pool.submit(time.sleep, 0.2)
                self.assertTrue(pool._fits())

    def test_the_first_pool_names_the_tree_for_the_programs_it_starts(self):
        clean = {k: v for k, v in os.environ.items() if not k.startswith('RESOURCE_UNIVERSAL_')}
        with mock.patch.dict(os.environ, clean, clear=True):
            with concurrency.ProgramPool(1):
                self.assertEqual(str(os.getpid()), os.environ['RESOURCE_UNIVERSAL_RAM_ROOT'])

    def test_without_a_named_limit_a_tree_gets_half_of_the_memory_it_could_have(self):
        clean = {k: v for k, v in os.environ.items() if not k.startswith('RESOURCE_UNIVERSAL_')}
        own = mock.patch.object(concurrency, 'tree_memory', lambda pid: 20)
        with mock.patch.dict(os.environ, clean, clear=True), own:
            for installed, free, left in ((100, 60, 20), (100, 20, 0), (100, 10, -5), (70, 60, 15), (None, 60, 20)):
                with mock.patch.object(concurrency, '_memory_status', lambda: (installed, free)):
                    self.assertEqual(left, concurrency.free_memory())
            with mock.patch.object(concurrency, '_memory_status', lambda: None):
                self.assertIsNone(concurrency.free_memory())
            os.environ['RESOURCE_UNIVERSAL_RAM_LIMIT_MIB'] = '1000'  # the variable takes the place of the half
            with mock.patch.object(concurrency, '_memory_status', lambda: (10**12, 10**12)):
                self.assertEqual(1000 * concurrency.MIB - 20, concurrency.free_memory())

    def test_programs_without_a_named_limit_stay_below_half_of_the_machine(self):
        clean = {k: v for k, v in os.environ.items() if not k.startswith('RESOURCE_UNIVERSAL_')}
        code = 'import time; block = bytearray(150 << 20); time.sleep(0.6)'
        with mock.patch.dict(os.environ, clean, clear=True):
            machine = 2 * concurrency.tree_memory(os.getpid()) + 1000 * concurrency.MIB  # the half has room for 3 programs
            most, done = [0], threading.Event()

            def status():
                return machine, machine - concurrency.tree_memory(os.getpid())

            def watch():
                while not done.wait(0.02):
                    most[0] = max(most[0], concurrency.tree_memory(os.getpid()))

            with mock.patch.object(concurrency, '_memory_status', status):
                watcher = threading.Thread(target=watch)
                watcher.start()
                try:
                    with concurrency.ProgramPool(12) as pool:
                        list(pool.map(lambda _: subprocess.run([sys.executable, '-c', code], check=True), range(12)))
                finally:
                    done.set()
                    watcher.join()
        self.assertGreater(most[0], 300 * concurrency.MIB)  # side by side
        self.assertLessEqual(most[0], machine // 2)

    def test_a_job_that_ends_during_the_look_does_not_count_twice(self):
        # 3 jobs of 100 use the 320 there are. 1 ends while the use of each is read.
        used = [100, 100, 100]

        def look():
            seen = list(used)
            used.pop()
            return seen

        with mock.patch.object(concurrency, 'free_memory', lambda: 320 - sum(used)):
            seen, free = concurrency.memory_reading(look)
        self.assertFalse(concurrency.room_for_another(3, seen, 100, free))

    def test_a_command_names_the_tree_before_its_first_pool(self):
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


if __name__ == '__main__':
    unittest.main()

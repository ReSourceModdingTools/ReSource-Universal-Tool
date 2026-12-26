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

    def test_known_memory_still_waits_for_its_turn(self):
        most = resources.memory()[0] // resources.MIB
        with resources.lease(memory_mib=most, timeout=1):
            with self.assertRaises(TimeoutError):
                with resources.lease(memory_mib=most, timeout=1):
                    pass


class Pool(unittest.TestCase):
    def test_input_size_does_not_lower_the_worker_count(self):
        tasks = [(n, 1 << 30) for n in range(500)]
        groups = list(port_jobs.material_groups(tasks))
        self.assertEqual([(concurrency.resolve_execution(None, 'process', 500)['workers'], tasks)], groups)
        self.assertEqual([], list(port_jobs.material_groups([])))

    def test_measured_memory_decides_when_the_next_job_starts(self):
        pool = concurrency.MeasuredPool(4)
        self.addCleanup(pool.shutdown)
        pool._processes = {1: None, 2: None}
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

    def test_the_helpers_of_a_program_count_as_part_of_it(self):
        code = 'import subprocess, sys; subprocess.run([sys.executable, "-c", "print(1, flush=True); input()"])'
        with subprocess.Popen([sys.executable, '-c', code], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as program:
            program.stdout.readline()
            alone, used = concurrency.process_memory(program.pid)[0], concurrency.program_memory(os.getpid())
            program.communicate(b'\n')
        self.assertGreater(max(used), alone)


if __name__ == '__main__':
    unittest.main()

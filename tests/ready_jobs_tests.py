"""The list of ready jobs: a core and its memory together or neither, and no free core while any job of any pool may begin."""

import json
import os
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
CODE = [str(ROOT / 'app/scripts'), str(ROOT / 'foundation/scripts'), str(ROOT / 'modules/RePort/porting')]
sys.path[:0] = CODE
import universal_resources  # noqa: E402,F401
from resource_model import concurrency, job_memory, ready_jobs  # noqa: E402

GB = 1 << 30


def process_of(_):
    return os.getpid()


def end_worker(_):
    os._exit(3)


class Cores:
    """An account with so many cores for this test. It counts what was asked."""

    def __init__(self, cores):
        self.cores, self.taken, self.asked, self.most = cores, 0, 0, 0
        self.lock, self._jobs = threading.Lock(), 0

    def start(self, group=None, always=False):
        with self.lock:
            self.asked += 1
            if self.taken >= self.cores and not always:
                return 'all cores have a job'
            self.taken += 1
            self.most = max(self.most, self.taken)
            return ''

    def end(self):
        with self.lock:
            self.taken -= 1


def until(what, seconds=20):
    end = time.monotonic() + seconds
    while not what():
        if time.monotonic() > end:
            raise AssertionError('it did not happen')
        time.sleep(0.01)


class ReadyJobs(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.free = 100 * GB
        for change in (
            mock.patch.dict(os.environ, {'RESOURCE_UNIVERSAL_RAM_RESERVE_MIB': '0'}),
            mock.patch.object(concurrency, '_available_memory', lambda: self.free),
            mock.patch.object(job_memory.history, 'path', Path(folder.name) / 'needs.json'),
            mock.patch.object(job_memory.history, '_kinds', {}),
        ):
            change.start()
            self.addCleanup(change.stop)

    def cores(self, count):
        account = Cores(count)
        change = mock.patch.object(ready_jobs, 'account', account)
        change.start()
        self.addCleanup(change.stop)
        self.addCleanup(lambda: until(lambda: account.taken == 0))
        return account

    def test_a_job_without_a_core_holds_no_memory(self):
        """Seen on 2027-01-02: 51 to 54 jobs were started, 5 to 7 worked, and the others held 5.6 GB while they waited for a core."""
        account, go, pool = self.cores(3), threading.Event(), concurrency.ProgramPool(50, 'kind')
        self.addCleanup(pool.shutdown)
        job_memory.history.add('kind', 0, GB)
        jobs = [pool.submit(go.wait, 20) for _ in range(50)]
        until(lambda: account.taken == 3)
        time.sleep(0.3)
        self.assertEqual((3, 3, 47), (account.taken, len(pool._jobs), ready_jobs.ready.waits(pool)))
        other = job_memory.Claims()
        self.assertLessEqual(other.others(), 3 * GB)
        go.set()
        self.assertEqual([True] * 50, [job.result(20) for job in jobs])
        self.assertEqual(3, account.most)

    def test_work_without_memory_lets_any_other_work_have_the_core(self):
        account, go, first = self.cores(4), threading.Event(), threading.Event()
        job_memory.history.add('large', 0, 60 * GB)
        with concurrency.ProgramPool(8, 'large') as large, ready_jobs.threads() as small:
            jobs = [large.submit(lambda: (first.set(), go.wait(20))) for _ in range(4)]
            self.assertTrue(first.wait(20))
            began = time.monotonic()
            self.assertEqual(list(range(500)), list(small.map(int, range(500))))
            self.assertLess(time.monotonic() - began, 10)
            self.assertEqual(1, len(large._jobs))
            self.assertEqual(1, account.taken)  # the 3 without memory have no core either
            go.set()
            [job.result(20) for job in jobs]

    def test_small_jobs_of_a_kind_run_while_a_large_one_of_it_waits(self):
        """Every job of a kind waited behind the first one without memory, although smaller ones fitted."""
        self.cores(8)
        go, first, began = threading.Event(), threading.Event(), []
        for size, need in ((1000, 60 * GB), (1, GB // 100)):
            job_memory.history.add('mixed', size, need)
        with concurrency.ProgramPool(8, 'mixed', size=lambda work, size: size) as pool:
            jobs = [pool.submit(self._large, (first, go), 1000)]
            self.assertTrue(first.wait(20))
            waiting = pool.submit(self._large, (threading.Event(), go), 1000)
            small = [pool.submit(lambda work, size: began.append(work), n, 1) for n in range(10)]
            [job.result(20) for job in small]
            self.assertEqual((10, False), (len(began), waiting.running()))
            go.set()
            [job.result(20) for job in [*jobs, waiting]]

    @staticmethod
    def _large(events, size):
        events[0].set()
        events[1].wait(20)

    def test_small_work_does_not_hold_large_work_back_for_ever(self):
        ready, pool = ready_jobs.Ready(), mock.Mock()
        pool.need = lambda entry: entry.data
        large, small = (ready_jobs.Entry(pool, kind, (), need) for kind, need in (('large', 60), ('small', 30)))
        large.need, large.total = 60, 100
        ready._first, ready._since, ready._began = large, time.monotonic() - 50, time.monotonic() - 100  # it waited half of the run
        self.assertTrue(ready._passes(small))
        ready._passed[ready_jobs.Entry(pool, 'small', (), 30)] = 30
        self.assertFalse(ready._passes(small))  # 60 of 100 stay free for the large one
        ready._since = time.monotonic() - 1  # at first all that fits may pass
        self.assertTrue(ready._passes(small))
        ready._since = time.monotonic() - 50
        large.total = 50  # others hold the memory, so no small job of this program is in its way
        self.assertTrue(ready._passes(small))

    def test_a_thread_keeps_its_core_for_the_next_job(self):
        account = self.cores(2)
        with ready_jobs.threads() as pool:
            jobs = [pool.submit(int, n) for n in range(3000)]
            self.assertEqual(list(range(3000)), [job.result(20) for job in jobs])
        self.assertLessEqual(account.most, 2)

    def test_jobs_that_give_jobs_and_wait_for_them_always_end(self):
        self.cores(2)

        def give(depth):
            if not depth:
                return 1
            with ready_jobs.threads() as pool:
                return sum(pool.map(give, [depth - 1] * 3))

        with ready_jobs.threads() as pool:
            self.assertEqual(3**4, sum(pool.map(give, [3] * 3)))

    def test_it_is_an_executor(self):
        self.cores(2)
        pool, go = ready_jobs.threads(1), threading.Event()
        failing, waiting, later = pool.submit(lambda: (go.wait(20), 1 / 0)), pool.submit(int), pool.submit(int)
        self.assertTrue(waiting.cancel())
        pool.shutdown(wait=False, cancel_futures=True)
        self.assertTrue(later.cancelled())
        self.assertRaises(RuntimeError, pool.submit, int)
        go.set()
        self.assertIsInstance(failing.exception(20), ZeroDivisionError)
        pool.shutdown()
        self.assertEqual(0, pool._open)

    def test_workers_that_are_gone_give_their_cores_back(self):
        account = self.cores(4)
        pool = concurrency.MeasuredPool(2)
        jobs = [pool.submit(end_worker, 0) for _ in range(6)]
        self.assertTrue(all(job.exception(60) for job in jobs))
        until(lambda: account.taken == 0)
        pool.shutdown()
        with concurrency.MeasuredPool(2) as pool:
            self.assertNotIn(os.getpid(), set(pool.map(process_of, range(20))))

    def test_a_job_whose_need_cannot_be_read_fails_alone(self):
        account = self.cores(2)
        with concurrency.ProgramPool(2, 'broken') as pool, ready_jobs.threads() as other:
            with mock.patch.object(pool, '_look', side_effect=OSError('no reading')):
                self.assertIsInstance(pool.submit(int).exception(20), OSError)
            self.assertEqual([0, 0], [pool.submit(int).result(20), other.submit(int).result(20)])
        until(lambda: account.taken == 0)

    def test_the_job_log_counts_each_job_once(self):
        import rut_job_log

        rut_job_log._hook_pools()
        self.cores(2)
        given, real = [], rut_job_log._about
        with mock.patch.object(rut_job_log, '_about', lambda *row: given.append(row[0]) or real(*row)):
            with ready_jobs.threads() as pool:
                list(pool.map(int, range(30)))
            with concurrency.MeasuredPool(2) as pool:
                list(pool.map(process_of, range(10)))
        self.assertEqual(40, len(given))

    def test_the_report_says_for_each_second_why_a_core_was_free(self):
        code = '\n'.join((
            'import os, sys, time', f'sys.path[:0] = {CODE!r}', 'import universal_resources, rut_job_log as log', 'from resource_model import concurrency, job_memory',
            "concurrency._available_memory = lambda: 100 << 30", "job_memory.history.add('large', 0, 60 << 30)",
            "with log.job('planted', [], listed=True):", '    time.sleep(2.5)', "    with concurrency.ProgramPool(8, 'large') as pool:", '        list(pool.map(time.sleep, [1.5] * 3))'))
        with tempfile.TemporaryDirectory() as home:
            env = {**os.environ, 'RUT_WORKSPACE': home, 'RESOURCE_UNIVERSAL_RAM_RESERVE_MIB': '0'}
            env.pop('RUT_JOB_LOG', None)
            subprocess.run([sys.executable, '-c', code], env=env, check=True, stdout=subprocess.DEVNULL, timeout=120)
            folder = next((Path(home) / 'logs').iterdir())
            rows = json.loads((folder / 'report.json').read_text(encoding='utf-8'))['each_second']
            text = (folder / 'report.txt').read_text(encoding='utf-8')
        # In which second a program starts depends on what else the PC does; the order of the causes does not.
        causes = [row['cause'] for row in rows]
        self.assertEqual(['nothing ready', 'nothing ready'], causes[:2], rows)
        self.assertEqual(['nothing ready', 'memory'], list(dict.fromkeys(causes)), rows)
        self.assertGreaterEqual(max(row['ready'] for row in rows if row['cause'] == 'memory'), 1, rows)
        self.assertIn('WHY A FREE CORE HAD NO JOB', text)


if __name__ == '__main__':
    unittest.main()

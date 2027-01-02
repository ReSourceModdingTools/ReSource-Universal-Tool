"""The cores of the PC are shared by the jobs of all RUT programs."""
import os
import subprocess
import sys
import threading
import time
import unittest
import uuid
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
PATHS = [str(ROOT / part) for part in ('app/scripts', 'foundation/scripts', 'modules/RePort/porting')]
sys.path[:0] = PATHS

from resource_model import core_account
from resource_model.core_account import RING, WINDOW, WORDS, allowed, busy_cores


class Rule(unittest.TestCase):
    def test_every_group_may_use_every_core(self):
        self.assertTrue(allowed(31, 32, 32))
        self.assertFalse(allowed(32, 32, 32))
        self.assertFalse(allowed(32, 32, None))

    def test_idle_cores_are_used(self):
        self.assertTrue(allowed(40, 32, 30.9))
        self.assertFalse(allowed(40, 32, 31.1))

    def test_the_limit_of_the_user_holds_also_when_cores_are_idle(self):
        self.assertTrue(allowed(7, 32, 32, 8))
        self.assertFalse(allowed(8, 32, 0, 8))

    def test_only_a_number_below_the_cores_is_a_limit(self):
        for text, most in (('1', 1), ('auto', None), ('', None), ('0', None), (str(os.cpu_count()), None)):
            with mock.patch.dict(os.environ, {'RESOURCE_UNIVERSAL_CPU_LIMIT': text}):
                self.assertEqual(most, core_account.ceiling(), text)

    def test_a_start_that_was_not_measured_yet_counts(self):
        words = [0] * WORDS
        now = 1000 + 2 * WINDOW
        words[1:4], words[7:10] = (1000, 0, 0), (now, 1600, 3200)
        self.assertAlmostEqual(16, busy_cores(words, 32))
        for started, busy in ((now + 5, 17), (1000 + WINDOW, 16.5), (1000, 16)):  # not seen, seen for half of the time, seen wholly
            words[core_account.STARTS] = started
            self.assertAlmostEqual(busy, busy_cores(words, 32))


@unittest.skipUnless(os.name == 'nt', 'The account is shared memory of Windows')
class Shared(unittest.TestCase):
    def setUp(self):
        self.name = f'Local\\rut-cores-test-{uuid.uuid4().hex}'
        self.account = core_account.Account(self.name)
        self.addCleanup(self._end)
        self.programs = []

    def _end(self):
        for program in self.programs:
            program.kill()
            program.communicate()

    def other(self, jobs):
        """Another program with this many jobs at work that use no core."""
        code = (f'import sys, time; sys.path[:0] = {PATHS!r}\nfrom resource_model.core_account import Account\na = Account({self.name!r})\n'
                f'for _ in range({jobs}): a.start(always=True)\nprint("ready", flush=True); time.sleep(60)')
        program = subprocess.Popen([sys.executable, '-c', code], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.programs.append(program)
        self.assertEqual('ready', program.stdout.readline().strip())
        return program

    def rows(self):
        with self.account._hold() as words:
            return {words[at]: list(words[at + 1 : at + core_account.ROW]) for at in self.account._rows(words) if words[at + 4]}

    def fill(self, busy):
        """Start jobs until no more may start, with this many cores measured as busy."""
        self.account._measure = lambda words: busy
        count = 0
        while count < 1000 and not self.account.start():
            count += 1
        return count

    def test_it_gets_all_cores_alone_and_beside_another(self):
        cores = os.cpu_count()
        self.assertEqual(cores, self.fill(cores))
        for _ in range(cores):
            self.account.end()
        self.assertEqual({}, self.rows())
        self.other(cores)
        self.assertEqual(cores, self.fill(cores))

    def test_a_program_that_was_killed_leaves_the_account(self):
        program = self.other(3)
        self.assertEqual(3, self.rows()[program.pid][-1])
        program.kill()
        program.wait()
        for _ in range(os.cpu_count()):
            self.account.start(always=True)  # all cores are taken, so the next ones measure
        end = time.monotonic() + 20
        while program.pid in self.rows() and time.monotonic() < end:
            time.sleep(WINDOW / 1000)
            self.account.start(always=True)
        self.assertNotIn(program.pid, self.rows())

    def test_many_threads_keep_the_count(self):
        def work():
            for _ in range(50):
                self.account.start(always=True)
                self.account.end()

        threads = [threading.Thread(target=work) for _ in range(8)]
        [t.start() for t in threads]
        [t.join() for t in threads]
        self.assertEqual({}, self.rows())

    def test_jobs_go_on_when_the_account_is_stuck(self):
        self.account.start(always=True)
        code = (f'import sys, time; sys.path[:0] = {PATHS!r}\nfrom resource_model.core_account import Account\n'
                f'with Account({self.name!r})._hold(): print("ready", flush=True); time.sleep(60)')
        program = subprocess.Popen([sys.executable, '-c', code], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.programs.append(program)
        self.assertEqual('ready', program.stdout.readline().strip())
        with mock.patch.object(core_account, 'HOLD', 100), mock.patch('rut_job_log.warn') as warn:
            self.assertEqual('', self.account.start())
            self.account.end()
        warn.assert_called_once()
        program.kill()  # it held the mutex
        program.wait()
        self.account.start(always=True)
        self.assertEqual(1, self.rows()[os.getpid()][-1])

    def test_a_reused_process_number_does_not_inherit_jobs(self):
        with self.account._hold() as words:
            words[core_account.FIRST : core_account.FIRST + 5] = os.getpid(), 1, 77, 0, 9
        self.account.start()
        self.assertEqual(1, self.rows()[os.getpid()][-1])

    def test_short_jobs_that_have_ended_use_no_core(self):
        """On a PC with idle cores, jobs that start and end one after another may not fill it by their number."""
        self.other(1)
        cores, now = os.cpu_count(), 1_000_000

        def measure(words):
            words[1:10] = now, 0, 0, now + WINDOW, 0, 0, now + WINDOW, 1, 1  # all idle
            return busy_cores(words, cores)

        self.account.start(always=True)
        self.account.end()
        self.account._kernel = mock.Mock(wraps=self.account._kernel, GetTickCount64=lambda: now + WINDOW)
        self.account._measure = measure
        for _ in range(cores):
            self.assertEqual('', self.account.start())
        for number in range(3 * RING):
            self.assertEqual('', self.account.start(), number)
            self.account.end()
        more = 0
        while more < 1000 and not self.account.start():
            more += 1
        self.assertEqual(cores, more)  # those at work still count

    def test_idle_cores_are_measured(self):
        for _ in range(2):
            with self.account._hold() as words:
                busy = self.account._measure(words)
            time.sleep(1.2 * WINDOW / 1000)
        with self.account._hold() as words:
            busy = self.account._measure(words)
        self.assertIsNotNone(busy)
        self.assertTrue(0 <= busy <= os.cpu_count() + 2, busy)


if __name__ == '__main__':
    unittest.main()

"""The .NET tools (RePackage, ReMDL) share the account of cores: they leave other programs their part, and take cores that
come free while they run. Needs a built RePackage.exe."""

import os
import random
import struct
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/RePort/porting'))
sys.path.insert(0, str(ROOT / 'foundation/scripts'))
from resource_model import core_account  # noqa: E402

PACKER = Path(os.environ.get('REPACKAGE', ROOT / 'modules/RePackage/repackage/bin/RePackage.exe'))


def package(path, megabytes):
    part = random.Random(1).randbytes(700_000)
    data = (part + bytes(b & 15 for b in part[:348_576])) * megabytes
    head = bytearray(128)
    struct.pack_into('<IH', head, 0, 0x6B615052, 8)
    for at in (24, 48):
        struct.pack_into('<Q', head, at, len(head) + len(data))
    path.write_bytes(head + data)


@unittest.skipUnless(PACKER.is_file(), 'RePackage.exe is not built')
@unittest.skipUnless((os.cpu_count() or 1) >= 4, 'needs 4 cores')
class SharedCores(unittest.TestCase):
    def test_cores_that_come_free_are_taken_while_it_runs(self):
        cores, name = os.cpu_count(), f'-test-{os.getpid()}'
        account = core_account.Account('Local\\rut-cores-1' + name)
        with tempfile.TemporaryDirectory() as folder:
            file = Path(folder) / 'a.rpak'
            package(file, 384)
            whole = file.read_bytes()
            # Another program, which did not start RePackage, uses the whole PC.
            other = subprocess.Popen([sys.executable, '-c', 'import sys; sys.stdin.read()'], stdin=subprocess.PIPE)
            self.addCleanup(other.wait)
            self.addCleanup(other.communicate)
            with account._hold() as words:
                own = account._own(words, other.pid, other.pid)
                words[own + 4] = cores
            run = subprocess.Popen([PACKER, '-compress', file, '15'], env=os.environ | {'RUT_ACCOUNT': name},
                                   stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
            began, held, later, given = time.monotonic(), [], [], None
            while run.poll() is None:
                self.assertLess(time.monotonic() - began, 120, 'RePackage does not end')
                with account._hold() as words:
                    row = next((at for at in account._rows(words) if words[at] == run.pid), None)
                    jobs = words[row + 4] if row else 0
                    if jobs:
                        (held if given is None else later).append(jobs)
                    if given is None and len(held) >= 20:
                        words[own + 4] = 0
                        given = time.monotonic()
                time.sleep(0.01)
            self.assertEqual(run.returncode, 0, run.stderr.read())
            run.stderr.close()
            self.assertIsNotNone(given, 'the run was too short to see its cores')
            self.assertLessEqual(max(held), cores // 2, 'it took cores that another program had')
            self.assertGreater(max(later), cores // 2, f'it did not take the cores that came free: {later}')
            with account._hold() as words:
                self.assertFalse([at for at in account._rows(words) if words[at] == run.pid], 'its cores stay taken')
            self.assertLess(file.stat().st_size, len(whole))
            subprocess.run([PACKER, '-decompress', file], check=True, env=os.environ | {'RUT_ACCOUNT': name}, stdout=subprocess.DEVNULL)
            self.assertEqual(file.read_bytes(), whole)
        print(f'cores beside a program that has all {cores}: {max(held)}; after it ended: {max(later)}')

    def test_no_more_than_the_user_allows(self):
        name = f'-test-limit-{os.getpid()}'
        account = core_account.Account('Local\\rut-cores-1' + name)
        with tempfile.TemporaryDirectory() as folder:
            file = Path(folder) / 'a.rpak'
            package(file, 192)
            run = subprocess.Popen([PACKER, '-compress', file, '15'], stdout=subprocess.DEVNULL,
                                   env=os.environ | {'RUT_ACCOUNT': name, 'RESOURCE_UNIVERSAL_CPU_LIMIT': '3'})
            began, most = time.monotonic(), 0
            while run.poll() is None:
                self.assertLess(time.monotonic() - began, 120, 'RePackage does not end')
                with account._hold() as words:
                    most = max([most, *(words[at + 4] for at in account._rows(words) if words[at] == run.pid)])
                time.sleep(0.01)
        self.assertEqual((0, 3), (run.returncode, most))


if __name__ == '__main__':
    unittest.main()

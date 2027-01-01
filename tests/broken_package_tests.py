"""1 damaged package does not stop the listing or the check of the others, and is named in the result."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / 'foundation/scripts')]
from formats.resource_kv import vpk_reader  # noqa: E402

HOST, SOURCE = vpk_reader.host_executable(), ROOT / 'engine/main_cli_run.cpp'


def vpk(name):
    data = b'1'
    tree = b'txt\0scripts\0' + name.encode() + b'\0'
    tree += struct.pack('<IHHIIH', zlib.crc32(data), len(data), 0x7FFF, 0, 0, 0xFFFF) + data + b'\0\0\0'
    return struct.pack('<III', 0x55AA1234, 1, len(tree)) + tree


@unittest.skipUnless(HOST.is_file() and HOST.stat().st_mtime > SOURCE.stat().st_mtime, 'needs a RUT host built from this source')
class BrokenPackage(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        for name in ('a', 'b'):
            (self.root / f'{name}_dir.vpk').write_bytes(vpk(name))
        (self.root / 'bad_dir.vpk').write_bytes(vpk('bad')[:20])
        (self.root / 'bad.rpak').write_bytes(b'RPak' + b'\xff' * 60)

    def run_host(self, command, *names, form=()):
        done = subprocess.run([HOST, command, *(self.root / n for n in names), *form], capture_output=True, text=True, encoding='utf-8')
        return done.returncode, done.stdout, done.stderr

    def test_list(self):
        code, out, err = self.run_host('list', 'a_dir.vpk', 'bad_dir.vpk', 'bad.rpak', 'b_dir.vpk', form=('--format', 'json'))
        data = json.loads(out)
        self.assertEqual((code, data['passed'], data['count']), (2, False, 2))
        self.assertEqual([Path(r['package']).name for r in data['unread']], ['bad_dir.vpk', 'bad.rpak'])
        self.assertTrue(all(r['error'] for r in data['unread']))
        self.assertIn('bad.rpak', err)

    def test_nothing_read_is_a_failure(self):
        code, out, err = self.run_host('list', 'bad_dir.vpk', 'bad.rpak', form=('--format', 'json'))
        self.assertEqual((code, out), (2, ''))
        self.assertIn('bad.rpak', err)

    def test_good_packages_are_as_before(self):
        code, out, _ = self.run_host('list', 'a_dir.vpk', 'b_dir.vpk', form=('--format', 'json'))
        self.assertEqual((code, json.loads(out).keys()), (0, {'schema', 'assets', 'count'}))

    def test_validate(self):
        code, out, _ = self.run_host('validate', 'a_dir.vpk', 'bad.rpak')
        data = json.loads(out)
        self.assertEqual((code, data['packages'], data['assets']), (2, 1, 1))
        self.assertIn('bad.rpak', data['errors'][0])


if __name__ == '__main__':
    unittest.main()

"""The packer works while its inputs are checked, and the finished package is checked while it is hashed."""

import sys
import tempfile
import threading
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'foundation/scripts'))
import rut_paths  # noqa: E402,F401
sys.path.insert(0, str(ROOT / 'modules/RePort/porting'))
import port_packages as packages  # noqa: E402

WAIT = 20  # seconds until a test that hangs is a failed one


class Beside(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        (self.root / 'assets').mkdir()
        self.exe = self.root / 'RePackage.exe'
        self.exe.write_bytes(b'')
        self.output = self.root / 'out'
        self.manifest = {
            'version': 8,
            'name': 'made',
            'assetsDir': str(self.root / 'assets'),
            'outputDir': str(self.output),
            'files': [],
        }
        self.packing = threading.Event()
        self.reads_only = True

    def run_pack(self, check, packer=None, validate=None, sha=None, also=()):
        def sources(*_, _later=None, **__):
            check() if _later is None else _later.append(check)
            return []

        def run(args, cwd, log, emit, cancel):
            self.packing.set()
            if packer:
                packer(cancel)
            (Path(cwd) / 'o/made.rpak').write_bytes(b'package')

        with (
            mock.patch.object(packages, '_reads_only', lambda exe: self.reads_only),
            mock.patch.object(packages, '_packing_sources', sources),
            mock.patch.object(packages, '_pad_static_vertex_groups', lambda *_: None),
            mock.patch.object(packages, 'run_external', run),
            mock.patch.object(packages, 'inspect_rpak', lambda *_, **__: None),
            mock.patch.object(packages.rut_streams, 'deduplicate', lambda *_: []),
            mock.patch.object(packages, 'validate_package', validate or (lambda *_, **__: {'checked': True})),
            mock.patch.object(packages, '_sha256', sha or (lambda path: 'hash')),
        ):
            return packages.pack_and_check(
                self.manifest, self.exe, self.root / 'run/build.json', 'rsx', self.root / 'validation', *also
            )

    def test_the_packer_starts_before_the_inputs_are_checked(self):
        seen = []
        package, (checked,) = self.run_pack(lambda: seen.append(self.packing.wait(WAIT)))
        self.assertEqual([True], seen)
        self.assertEqual(b'package', package.read_bytes())
        self.assertEqual({'checked': True}, checked.result())

    def test_a_packer_that_changes_its_inputs_waits_for_the_check(self):
        self.reads_only, seen = False, []
        self.run_pack(lambda: seen.append(self.packing.is_set()))
        self.assertEqual([False], seen)

    def test_a_failed_check_stops_the_packer_counts_first_and_publishes_nothing(self):
        def check():
            self.packing.wait(WAIT)
            raise ValueError('wrong material')

        def packer(cancel):
            stopped = threading.Event()
            for _ in range(WAIT * 100):
                if cancel.is_set():
                    raise RuntimeError('Port cancelled.')
                stopped.wait(0.01)

        with self.assertRaisesRegex(ValueError, 'wrong material'):
            self.run_pack(check, packer)
        self.assertEqual([], list(self.output.iterdir()))

    def test_a_check_that_fails_after_the_packer_publishes_nothing(self):
        late = threading.Event()

        def check():
            late.wait(0.3)
            raise ValueError('wrong model')

        with self.assertRaisesRegex(ValueError, 'wrong model'):
            self.run_pack(check)
        self.assertEqual([], list(self.output.iterdir()))

    def test_hash_validation_and_comparison_of_the_package_overlap(self):
        together = threading.Barrier(3, timeout=WAIT)

        def meet(value):
            together.wait()
            return value

        _, (checked, compared) = self.run_pack(
            lambda: None,
            validate=lambda *_, **__: meet('valid'),
            sha=lambda path: meet('hash'),
            also=[lambda package: meet(package.name)],
        )
        self.assertEqual(('valid', 'made.rpak'), (checked.result(), compared.result()))

    def test_a_wrong_hash_removes_the_package_after_its_readers_have_closed_it(self):
        opened = threading.Event()

        def validate(package, *_, **__):
            with open(package, 'rb'):
                opened.set()
                threading.Event().wait(0.3)

        def sha(path):
            opened.wait(WAIT)
            raise RuntimeError('wrong hash')

        with self.assertRaisesRegex(RuntimeError, 'wrong hash'):
            self.run_pack(lambda: None, validate=validate, sha=sha)
        self.assertEqual([], list(self.output.iterdir()))


if __name__ == '__main__':
    unittest.main()

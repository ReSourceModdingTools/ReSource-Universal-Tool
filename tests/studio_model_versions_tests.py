"""A model ReMDL has no tables for is refused with the version and layout it has. Needs a built remdl.exe."""

from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from studio_break_tests import REMDL  # noqa: E402


def run(*args):
    return subprocess.run([str(REMDL), *map(str, args)], capture_output=True, encoding='utf-8', timeout=300)


def header(version, fields=()):
    data = bytearray(1024)
    struct.pack_into('<4si', data, 0, b'IDST', version)
    struct.pack_into('<i', data, 80, len(data))
    for at, value in fields:
        struct.pack_into('<i', data, at, value)
    return bytes(data)


@unittest.skipUnless(REMDL.is_file(), 'remdl.exe is not built')
class ModelVersions(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)

    def test_the_version_is_named(self):
        for name, data, shown in (
            ('a.mdl', header(52), 'Titanfall 1 model (v52)'),
            ('b.mdl', header(49), 'Source model (v49)'),
            ('c.mdl', header(54), '.rmdl extension'),
            ('d.rmdl', header(53), '.mdl extension'),
            ('e.rmdl', header(54, [(404, 520)]), 'layout 12.1,'),
            ('f.rmdl', header(54, [(408, 524)]), 'layout 12.2 or 12.3,'),
            ('g.rmdl', header(54, [(416, 544)]), 'layout 14 or 15,'),
            ('h.mdl', b'nothing of a model', 'does not start as a Source model'),
        ):
            for command in ('decompile', 'sequence-metadata'):
                with self.subTest(file=name, command=command):
                    path = self.folder / name
                    path.write_bytes(data)
                    options = ['--out', self.folder / 'out'] if command == 'decompile' else []
                    result = run(command, *options, path)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(shown, result.stderr)
                    if 'layout' in shown:
                        self.assertIn('not damaged', result.stderr)


if __name__ == '__main__':
    unittest.main()

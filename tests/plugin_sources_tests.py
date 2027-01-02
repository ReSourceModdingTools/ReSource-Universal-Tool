"""The source mark of a plugin DLL changes with everything that goes into the DLL, and only with that."""
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'plugins'))
import plugin_sources  # noqa: E402


class SourceMark(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name).resolve()
        self.write('plugins/demo/build-profile.json', json.dumps(
            {'sources': ['plugin.cpp'], 'includes': ['../..'], 'defines': ['OTHER=<shared/other.hpp>'], 'tests': 1}))
        self.write('plugins/demo/plugin.cpp', '#include "../../shared/host.cpp"\n#include <vector>\n')
        self.write('plugins/demo/features.hpp', 'int features;\n')
        self.write('shared/host.cpp', '#define FEATURES "features.hpp"\n#include FEATURES\n')
        self.write('shared/other.hpp', 'int other;\n')
        self.write('shared/unused.hpp', 'int unused;\n')

    def tearDown(self):
        self.folder.cleanup()

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode())

    def mark(self):
        return plugin_sources.mark('demo', self.root)

    def test_every_file_that_goes_in_changes_it(self):
        for name in ('plugins/demo/plugin.cpp', 'plugins/demo/features.hpp', 'shared/host.cpp', 'shared/other.hpp'):
            before, path = self.mark(), self.root / name
            path.write_bytes(path.read_bytes() + b'// changed\n')
            self.assertNotEqual(before, self.mark(), name)

    def test_nothing_else_changes_it(self):
        before = self.mark()
        self.write('shared/unused.hpp', 'int changed;\n')
        profile = json.loads((self.root / 'plugins/demo/build-profile.json').read_text())
        self.write('plugins/demo/build-profile.json', json.dumps({**profile, 'tests': 2}))
        self.write('plugins/demo/features.hpp', 'int features;\r\n')
        self.assertEqual(before, self.mark())

    def test_a_dll_is_named_when_it_does_not_fit(self):
        dll = self.root / 'demo.dll'
        dll.write_bytes(b'MZ no mark')
        self.assertTrue(plugin_sources.problem('demo', dll, self.root))
        dll.write_bytes(b'MZ RUT-PLUGIN-SOURCES:' + self.mark().encode() + b'\0')
        self.assertEqual('', plugin_sources.problem('demo', dll, self.root))
        self.write('shared/other.hpp', 'int newer;\n')
        self.assertIn('demo', plugin_sources.problem('demo', dll, self.root))

    def test_without_sources_there_is_nothing_to_compare(self):
        (self.root / 'plugins/demo/plugin.cpp').unlink()
        self.assertIsNone(self.mark())
        dll = self.root / 'demo.dll'
        dll.write_bytes(b'MZ no mark')
        self.assertEqual('', plugin_sources.problem('demo', dll, self.root))


if __name__ == '__main__':
    unittest.main()

"""Every native plugin tells the game's console what it does, through foundation/plugin_output. No game needed.

The shared code itself is tested by plugins/plugin_loader/tests/TestOutput.cpp:
plugins/build_plugin.ps1 -Plugin plugin_loader -Tests
"""

import json
import re
import struct
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PLUGINS = ROOT / 'plugins'
SHARED = ROOT / 'foundation/plugin_output.hpp'
EXPORT = 'ResourcePluginControl'  # what plugin_state and plugin_verbose ask
SOURCES = {'.c', '.cc', '.cpp', '.cxx', '.h', '.hpp', '.inl'}
# Ways to print where the follower of the game does not look.
OWN_OUTPUT = re.compile(r'\b(OutputDebugString[AW]?|AllocConsole)\s*\(')


def plugins():
    """Folder and DLL names of each plugin that has a DLL."""
    for info in sorted(PLUGINS.glob('*/plugin.json')):
        if names := json.loads(info.read_text('utf-8')).get('files'):
            yield info.parent, names


def exports(path):
    """The names a 64-bit DLL exports."""
    data = path.read_bytes()
    pe = struct.unpack_from('<I', data, 60)[0]
    count, optional = struct.unpack_from('<H', data, pe + 6)[0], struct.unpack_from('<H', data, pe + 20)[0]
    sections = [struct.unpack_from('<4I', data, pe + 24 + optional + 40 * i + 8) for i in range(count)]

    def at(rva):
        for size, start, raw_size, raw in sections:
            if start <= rva < start + max(size, raw_size):
                return raw + rva - start
        raise ValueError(f'{path.name} is damaged.')

    directory = struct.unpack_from('<I', data, pe + 24 + 112)[0]
    if not directory:
        return set()
    total, names = struct.unpack_from('<I', data, at(directory) + 24)[0], struct.unpack_from('<I', data, at(directory) + 32)[0]
    found = (at(struct.unpack_from('<I', data, at(names) + 4 * i)[0]) for i in range(total))
    return {data[start : data.index(0, start)].decode('ascii') for start in found}


def source_files(folder):
    """Source of a plugin: the folder, and what its build profile takes from elsewhere. Tests are not part of it."""
    files = {p for p in folder.rglob('*') if p.suffix.lower() in SOURCES and 'tests' not in p.relative_to(folder).parts}
    parts = json.loads((folder / 'plugin.json').read_text('utf-8')).get('parts', []) if (folder / 'plugin.json').exists() else []
    for part in parts:
        files |= source_files(folder.parent / part['plugin'])
    profile = folder / 'build-profile.json'
    if profile.exists():
        files |= {(folder / name).resolve() for name in json.loads(profile.read_text('utf-8')).get('sources', [])}
    return {p for p in files if p.is_file()}


def reaches_shared(files):
    """Whether these files include the shared header, directly or through another."""
    todo, seen = list(files), set()
    while todo:
        path = todo.pop().resolve()
        if path == SHARED:
            return True
        if path in seen or not path.is_file():
            continue
        seen.add(path)
        todo += [path.parent / name for name in re.findall(r'^\s*#\s*include\s*"([^"]+)"', path.read_text('utf-8', 'replace'), re.M)]
    return False


class PluginOutputTests(unittest.TestCase):
    def test_every_plugin_is_built_from_the_shared_output(self):
        found = list(plugins())
        self.assertTrue(found)
        for folder, _ in found:
            with self.subTest(plugin=folder.name):
                self.assertTrue(
                    reaches_shared(source_files(folder)), f'{folder.name} does not use foundation/plugin_output.hpp, so nobody sees what it does.'
                )

    def test_every_built_plugin_answers_plugin_state(self):
        built = {}
        for place in (PLUGINS, ROOT / 'foundation'):
            for path in place.rglob('*.dll'):
                built.setdefault(path.name.lower(), []).append(path)
        for folder, names in plugins():
            for path in (path for name in names for path in built.get(name.lower(), [])):
                with self.subTest(plugin=folder.name, dll=path.name):
                    self.assertIn(EXPORT, exports(path), f'{path.name} is older than its source: build it again with plugins/build_plugin.ps1.')

    def test_no_plugin_prints_past_the_shared_output(self):
        for folder in sorted(p for p in PLUGINS.iterdir() if p.is_dir()):
            for path in sorted(source_files(folder)):
                if path.parent == SHARED.parent:
                    continue
                for number, line in enumerate(path.read_text('utf-8', 'replace').splitlines(), 1):
                    with self.subTest(plugin=folder.name):
                        self.assertIsNone(OWN_OUTPUT.search(line.split('//')[0]), f'{path.relative_to(ROOT)}:{number}: {line.strip()}')

    def test_a_plugin_without_it_is_found(self):
        self.assertFalse(reaches_shared([ROOT / 'plugins/rui_motion_driver/rui_motion_driver.cpp']))


if __name__ == '__main__':
    unittest.main()

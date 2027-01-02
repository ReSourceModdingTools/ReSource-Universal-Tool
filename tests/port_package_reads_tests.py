"""The porter lists a source package once: what asks for it next reads the kept listing."""

import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [
    str(ROOT / part)
    for part in ('foundation/scripts', 'app/scripts', 'modules/RePort/porting', 'modules/RePackage/packing')
]
import port_packages  # noqa: E402
import port_resolution  # noqa: E402
import research_adapter  # noqa: E402
import rut_paths  # noqa: E402
import universal_resources  # noqa: E402

INVENTORY = research_adapter._inventory


class PackageReads(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        self.host = self.file('reader.exe')
        self.read = []
        for change in (
            mock.patch.object(rut_paths, 'WORKSPACE', self.root / 'workspace'),
            mock.patch.object(research_adapter, '_inventory', self.inventory),
        ):
            change.start()
            self.addCleanup(change.stop)

    def file(self, name, data=b'1'):
        path = self.root / name
        path.write_bytes(data)
        return path

    def inventory(self, host, inputs, work, emit, cancel):
        self.read += [Path(path).name for path in inputs]
        return [{'type': 'matl', 'guid': '0x1', 'name': Path(path).stem, 'package': str(path), 'dependencies': []} for path in inputs]

    def listed(self, *packages):
        return [row['name'] for row in research_adapter._source_inventory(self.host, list(packages), self.root, None, None)]

    def test_each_package_is_listed_once_for_every_asset_that_asks(self):
        first, second = self.file('first.rpak'), self.file('second.rpak')
        self.assertEqual(self.listed(first), ['first'])
        self.assertEqual(self.listed(first, second), ['first', 'second'])
        self.assertEqual(self.listed(second, first), ['second', 'first'])
        self.assertEqual(self.read, ['first.rpak', 'second.rpak'])

    def test_a_changed_package_is_listed_again(self):
        package = self.file('first.rpak')
        self.listed(package)
        self.file('first.rpak', b'changed')
        self.listed(package)
        self.assertEqual(self.read, ['first.rpak', 'first.rpak'])


class SideBySide(PackageReads):
    """The listing of several packages is shared by several starts of the program. None may meet the files of another."""

    def write(self, target, inputs):
        if Path(target).exists():
            raise RuntimeError(f'Refusing to replace existing output: {target}')
        rows = [{'type': 'matl', 'guid': '0x1', 'name': Path(p).stem, 'package': str(p), 'dependencies': []} for p in inputs]
        Path(target).write_text(json.dumps({'schema': 'resource-explorer-inventory-v1', 'assets': rows}), encoding='utf-8')
        self.started.append(len(inputs))

    def setUp(self):
        super().setUp()
        self.started = []
        self.packages = [self.file(f'{number}.rpak', b'1' * 4096) for number in range(4)]
        workers = mock.patch.object(universal_resources, 'pool_workers', lambda workers, jobs, **_: jobs)
        workers.start()
        self.addCleanup(workers.stop)

    def test_a_selection_lists_its_packages_in_several_starts(self):
        run = lambda command, *_, **__: self.write(command[command.index('--list') + 1], command[2:command.index('--list')])  # noqa: E731
        with mock.patch.object(research_adapter, '_inventory', INVENTORY), mock.patch.object(research_adapter, '_run', run):
            self.assertEqual(self.listed(*self.packages), list('0123'))
        self.assertEqual(self.started, [1] * 4)

    def test_the_source_cache_lists_its_packages_in_several_starts(self):
        cache = port_resolution.ResolutionCache(self.root / 'sources')
        run = lambda command, *_, **__: self.write(command[command.index('--list') + 1], command[2:command.index('--list')])  # noqa: E731
        with mock.patch.object(port_packages, 'run_external', run), mock.patch.object(port_packages, '_inventory', lambda path: json.loads(path.read_bytes())['assets']):
            self.assertEqual([row['name'] for row in cache.inventory(self.host, self.packages)[0]], list('0123'))
        self.assertEqual(self.started, [1] * 4)


if __name__ == '__main__':
    unittest.main()

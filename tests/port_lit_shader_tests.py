"""The lit shaders of the source game are read from its package once for all workers of a port."""

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
PORTING = ROOT / 'modules/RePort/porting'
sys.path[:0] = [str(p) for p in (ROOT / 'app/scripts', ROOT / 'foundation/scripts', PORTING, PORTING / 'shader_tool/converter-prototype')]

import batch_work_cache  # noqa: E402
import port_vmt_surface_model as lit  # noqa: E402
import porting_core  # noqa: E402
import universal_tf2port  # noqa: E402


class LitShaders(unittest.TestCase):
    def test_a_2nd_worker_does_not_read_the_package_again(self):
        started = []

        def export(command, **_):
            started.append(command)
            folder = Path(command[command.index('--out') + 1])
            for name in (command[i + 1] for i, word in enumerate(command) if word == '--name-exact'):
                path = (folder / name).with_suffix('.msw')
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(name.encode())
            return subprocess.CompletedProcess(command, 0, b'', b'')

        with tempfile.TemporaryDirectory() as folder:
            package = Path(folder) / 'game' / lit.table()['shader_package']
            package.parent.mkdir(parents=True)
            package.write_bytes(b'package')
            with (
                mock.patch.object(porting_core, 'host_executable', lambda: Path(sys.executable)),
                mock.patch.object(universal_tf2port, 'find_source', lambda *_: Path(folder) / 'game'),
                mock.patch.object(lit.subprocess, 'run', export),
                batch_work_cache.worker_scope(Path(folder) / 'cache'),
            ):
                for _ in range(2):
                    lit._source_shaders.cache_clear()  # as in a new process
                    found = lit._source_shaders()
                lit._source_shaders.cache_clear()
        self.assertEqual(len(started), 1)
        wanted = {guid for pair in lit.table()['shaders'].values() for guid in pair if guid}
        self.assertEqual(found, {guid: f'shaderset/{guid}.rpak'.encode() for guid in wanted})


if __name__ == '__main__':
    unittest.main()

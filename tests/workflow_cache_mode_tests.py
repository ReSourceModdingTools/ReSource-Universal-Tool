"""The cache mode of a workflow reaches the worker of each job, which looks for an earlier result too."""

from pathlib import Path
import contextlib
import os
import sys
import tempfile
import types
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'app/scripts'))
import universal_worker  # noqa: E402

universal_worker.configure_paths()
import universal_pipeline  # noqa: E402


class Started(Exception):
    pass


class CacheMode(unittest.TestCase):
    def environment(self, **options):
        seen = {}

        def start(command, env=None, **_):
            seen.update(env)
            raise Started

        with tempfile.TemporaryDirectory() as folder:
            source, made = Path(folder).resolve() / 'a.qc', Path(folder).resolve() / 'made'
            source.write_text('')
            job = dict(tool='studio', args=['compile', '--out', str(made), str(source)], inputs=[str(source)], output=str(made), suffix='')
            row = dict(status='ready', sha256='')
            view = types.SimpleNamespace(
                by_paths=lambda paths: {universal_pipeline.graph.store.path_key(path): row for path in paths}
            )
            with (
                mock.patch.dict(os.environ),
                mock.patch.object(universal_pipeline.graph, 'query', lambda project: contextlib.nullcontext(view)),
                mock.patch.object(universal_pipeline.subprocess, 'Popen', start),
            ):
                os.environ.pop('RESOURCE_STAGE_CACHE', None)
                with self.assertRaises(Started):
                    universal_pipeline.execute(job, 'host', 'project', None, **options)
        return seen

    def test_refresh_and_off_reach_the_worker(self):
        for mode in ('refresh', 'off'):
            with self.subTest(mode=mode):
                self.assertEqual(self.environment(cache_mode=mode).get('RESOURCE_STAGE_CACHE'), mode)

    def test_auto_adds_nothing(self):
        self.assertNotIn('RESOURCE_STAGE_CACHE', self.environment())


if __name__ == '__main__':
    unittest.main()

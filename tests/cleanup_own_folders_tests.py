"""The cleanup deletes only folders that RUT made in the cache of a project, never one that the user named."""

import json
import os
import sys
import tempfile
import time
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'foundation/scripts'))
import rut_paths  # noqa: E402,F401

sys.path.insert(0, str(ROOT / 'app/scripts'))
import universal_cleanup as cleanup  # noqa: E402
import universal_map_delivery_run as delivery  # noqa: E402
import universal_pipeline as pipeline  # noqa: E402
import universal_project as graph  # noqa: E402

RUNS = 5


class OwnFolders(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name).resolve()
        env = mock.patch.dict(os.environ, RESOURCE_CLEANUP_HOME=str(self.folder / 'store'))
        env.start()
        self.addCleanup(env.stop)
        self.project = self.folder / 'p.resource-project'
        graph.initialize(self.project)
        self.source = self.folder / 'in.txt'
        self.source.write_text('x')

    def plan(self, root):
        return {'schema': pipeline.SCHEMA, 'outputRoot': str(root), 'stages': []}

    def workflow(self, root, **options):
        with mock.patch.object(pipeline, 'validate', lambda plan: Path(plan['outputRoot'])):
            return pipeline.run(self.plan(root), self.project, 'host', workers=1, **options)

    def test_workflow_folders_of_the_user_stay(self):
        folders = [self.folder / f'mine{n}' for n in range(RUNS)]
        for folder in folders:
            self.workflow(folder)
            (folder / 'foreign.txt').write_text('mine')
        cleanup.prune(force=True)
        for folder in folders:
            self.assertEqual((folder / 'foreign.txt').read_text(), 'mine')
            self.assertFalse((folder / cleanup.MARKER).exists())

    def deliver(self, out):
        options = SimpleNamespace(profile='p', out=out and str(out), resume=False)
        with graph.project_context(self.project):
            return delivery.Delivery(options, 'host').root

    def test_delivery_folders_of_the_user_stay(self):
        folders = [self.folder / f'mine{n}' for n in range(RUNS)]
        for folder in folders:
            self.deliver(folder)
            (folder / 'foreign.txt').write_text('mine')
            cleanup.prune(force=True)
        self.assertTrue(all((folder / 'foreign.txt').is_file() for folder in folders))
        self.assertFalse(any((folder / cleanup.MARKER).exists() for folder in folders))

    def test_own_folders_are_still_cleaned(self):
        root = cleanup.cache_root(self.project) / 'map-deliveries'
        for n in range(RUNS):
            cleanup.finish(cleanup.make_output(root / str(n), 'f', project=self.project), True)
        cleanup.prune(force=True)
        kept = cleanup.config()['keep_builds']
        self.assertLessEqual(len(list(root.iterdir())), kept)
        self.assertGreaterEqual(len(list(root.iterdir())), 1)
        self.assertTrue((self.deliver(None) / cleanup.MARKER).is_file())

    def test_only_a_new_folder_in_the_cache_is_claimed(self):
        there = cleanup.cache_root(self.project) / 'there'
        there.mkdir(parents=True)
        for path in (there, self.folder / 'outside', cleanup.cache_root(self.project)):
            with self.assertRaises((OSError, ValueError)):
                cleanup.begin(path, 'f', project=self.project)
            self.assertIsNone(cleanup.make_output(path, 'f', project=self.project))
            self.assertTrue(path.is_dir())
            self.assertFalse((path / cleanup.MARKER).exists())

    def test_folders_registered_by_an_older_version_are_let_go(self):
        """The rows and markers RUT 1.6.0 left behind, for a folder of the user and for one named inside the cache."""
        folders = [self.folder / f'old{n}' for n in range(RUNS)]
        folders += [cleanup.cache_root(self.project) / f'old{n}' for n in range(RUNS)]
        for n, folder in enumerate(folders):
            folder.mkdir(parents=True)
            (folder / 'foreign.txt').write_text('mine')
            mark = {'schema': cleanup.OLD_MARKER_SCHEMA, 'path': str(folder), 'token': str(n), 'kind': 'build'}
            (folder / cleanup.MARKER).write_text(json.dumps(mark))
            c = cleanup.db()
            with c:
                row = (str(folder), str(n), 'f', 'build', str(self.project), '', 0, '', 'passed', time.time(), time.time())
                c.execute('INSERT INTO outputs VALUES(?,?,?,?,?,?,?,?,?,?,?)', row)
            c.close()
        self.assertEqual(cleanup.prune(force=True)['removed_outputs'], 0)
        self.assertTrue(all((folder / 'foreign.txt').is_file() for folder in folders))
        c = cleanup.db()
        self.assertEqual(c.execute('SELECT COUNT(*) FROM outputs').fetchone()[0], 0)
        c.close()


if __name__ == '__main__':
    unittest.main()

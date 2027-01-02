"""1 asset that cannot be ported does not stop the others: they are ported, and it is listed with its reason."""

import json
import sys
import tempfile
import threading
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [
    str(ROOT / part)
    for part in (
        'tests',
        'foundation/scripts',
        'app/scripts',
        'modules/RePort/porting',
        'modules/RePackage/packing',
        'modules/RePort/porting/shader_tool',
        'modules/RePort/porting/shader_tool/converter-prototype',
    )
]
import porting_core  # noqa: E402
from port_refusals import Refusals  # noqa: E402
from vtf_images_tests import vtf  # noqa: E402

PICTURE = vtf(13, 16, 16, 5)[0]


class Port(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name).resolve()

    def rows(self, **files):
        for name, data in files.items():
            path = self.folder / 'in/materials' / f'{name}.vtf'
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        return porting_core.scan([self.folder / 'in'], 'apex-s3', {}, options={})

    def port(self, rows, cancel=None):
        self.events = []
        return porting_core.run_port(
            rows, {'output': str(self.folder / 'out'), 'package_name': 'few', 'sounds': False}, self.events.append, cancel
        )

    def test_the_others_are_ported_and_the_bad_ones_are_listed(self):
        rows = self.rows(good=PICTURE, fails=PICTURE, cut=PICTURE[:-8])
        real = porting_core.convert_vtf

        def convert(source, *arguments):
            if Path(source).stem == 'fails':
                raise ValueError('the picture is odd')
            return real(source, *arguments)

        with mock.patch.object(porting_core, 'convert_vtf', convert):
            report = self.port(rows)
        self.assertEqual(report['status'], 'partial')
        self.assertEqual({Path(item['path']).stem for item in report['failed']}, {'fails', 'cut'})
        reasons = {Path(item['path']).stem: item['reason'] for item in report['failed']}
        self.assertEqual(reasons['fails'], 'the picture is odd')
        self.assertIn('truncated', reasons['cut'])
        made = json.loads(Path(report['manifest']).read_bytes())['files']
        self.assertEqual([Path(entry['_path']).stem for entry in made], ['good'])
        states = {event['id']: event['status'] for event in self.events if event['kind'] == 'asset'}
        self.assertEqual(sorted(states.values()), ['Converted', 'Failed', 'Failed'])

    def test_a_port_without_a_bad_asset_is_complete(self):
        report = self.port(self.rows(good=PICTURE))
        self.assertEqual((report['status'], report['failed']), ('complete', []))

    def test_nothing_left_ends_with_the_reason(self):
        with self.assertRaisesRegex(ValueError, 'truncated'):
            self.port(self.rows(cut=PICTURE[:-8]))

    def test_a_cancel_is_no_refusal(self):
        cancel = threading.Event()
        rows = self.rows(good=PICTURE, other=PICTURE)
        cancel.set()
        with self.assertRaises(InterruptedError):
            self.port(rows, cancel)


class Shares(unittest.TestCase):
    def test_a_material_stops_the_models_that_wear_it_and_no_other(self):
        rows = [{'id': name, 'path': f'{name}.mdl'} for name in ('a', 'b', 'c')]
        refusals = Refusals(rows, None)
        refusals.refuse({'id': 'm', 'path': 'skin.vmt', '_origin_ids': ['a', 'b']}, ValueError('no shader'))
        self.assertEqual([row['id'] for row in refusals.wanted(rows)], ['c'])
        self.assertEqual(refusals.failed['a']['reason'], 'skin.vmt: no shader')
        shared = {'id': 'n', 'path': 'other.vmt', '_origin_ids': ['b', 'c']}
        self.assertTrue(refusals.wants(shared))
        self.assertEqual(refusals.left(), 1)

    def test_1_failed_task_of_a_batch_leaves_the_others(self):
        class Keys:
            cache = None

        refused = {}

        def worker(index, row, job, policy, cache):
            if index == 1:
                raise ValueError('bad')
            return index

        with mock.patch('port_jobs.project', lambda cache, key, job, produce, pool=None, before=(): (produce(), False)), \
                mock.patch('port_jobs.material_groups', lambda tasks, worker_limit=None: [(1, tasks)]):
            made = porting_core._project_batch(
                [(index, {'path': str(index)}, None, None, 1) for index in range(4)], {}, Keys, None, None, worker, 'models',
                refuse=lambda index, error: refused.update({index: str(error)}),
            )
        self.assertEqual({index: result for index, (result, _) in made.items()}, {0: 0, 2: 2, 3: 3})
        self.assertEqual(refused, {1: 'bad'})


if __name__ == '__main__':
    unittest.main()

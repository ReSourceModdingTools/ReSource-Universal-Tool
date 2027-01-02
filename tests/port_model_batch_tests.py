"""The models of a port share their work: each animation library is converted once, and a model waits only for what it reads."""

import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [
    str(ROOT / part)
    for part in (
        'foundation/scripts',
        'app/scripts',
        'modules/RePort/porting',
        'modules/RePackage/packing',
        'modules/RePort/porting/shader_tool',
        'modules/RePort/porting/shader_tool/converter-prototype',
    )
]
import porting_core  # noqa: E402


class Keys:
    cache = None
    finished = ()

    def key(self, row, index, **more):
        return f'key{index}'

    def library_key(self, libraries, profile):
        return 'libraries'

    def kept(self, key):
        return key in self.finished


class Commands(unittest.TestCase):
    def test_every_command_can_use_worker_processes(self):
        """A merge or a pack of its own checked its models on 1 core: spread() had no workers outside a port run."""
        import porting_cli
        from resource_model import concurrency

        found = []
        with mock.patch.object(porting_cli, '_execute', lambda *a: found.append(concurrency._BATCH.get())), \
                mock.patch.object(concurrency, 'worker_pool', lambda *a, **k: mock.Mock(map=lambda work, items, **k: map(work, items))):
            porting_cli.execute(None, None, None)
            with concurrency.model_batch():
                run = concurrency._BATCH.get()
                porting_cli.execute(None, None, None)
        self.assertIsNotNone(found[0])
        self.assertIs(run, found[1], 'inside a run a command uses the workers of the run')
        self.assertIsNone(concurrency._BATCH.get())


class ModelBatch(unittest.TestCase):
    def batch(self, libraries, broken=(), profiles={}, kept=()):
        """Run the batch with a runner that starts all it may start at once. libraries: for each model, those it needs.

        Returns (rounds of models that were at work together, {model: what it reads from}, {model: libraries it converts}). Shared libraries are work of their own: -1, -2 and so on.
        """
        folder = self.enterContext(tempfile.TemporaryDirectory())
        root = Path(folder)
        active = []
        for index in range(len(libraries)):
            path = root / f'{index}.mdl'
            path.write_bytes(struct.pack('<4sI', b'IDST', 53) + bytes(64))
            active.append({'path': str(path), 'action': 'Convert model'})
        for name in {name for names in libraries for name in names}:
            (root / name).write_bytes(bytes(1024))
        rounds, reads, converts, refused = [], {}, {}, {}

        def run(tasks, policy, keys, emit, cancel, worker, label, *, worker_limit, finished, refuse, ready):
            converted = {}
            waiting = list(tasks)
            while waiting:
                now = [(task, ready(task)) for task in waiting]
                now = [(task, given) for task, given in now if given]
                self.assertTrue(now, 'models wait for each other')
                rounds.append([task[0] for task, _ in now])
                for task, (index, row, *_) in now:
                    if 'shared' in row:
                        reads[index], converts[index] = [], sorted(row['shared'])
                        continue
                    reads[index] = [int(name[4:]) if (name := Path(other).name).startswith('job_') else -int(name[10:]) for other in row['converted_before']]
                    here = {name for other in reads[index] for name in converted[other]}
                    converts[index] = [name for name in libraries[index] if name not in here]
                for task, _ in now:
                    waiting.remove(task)
                    if task[0] in broken:
                        refuse(task[0], ValueError('bad'))
                    else:
                        converted[task[0]] = converts[task[0]] if task[0] < 0 else libraries[task[0]]
                        finished(task[0])
            return {task[0]: 'made' for task in tasks}

        keys = Keys()
        keys.finished = [f'key{index}' for index in kept]
        with (
            mock.patch('port_native_converter.shared_profile', lambda path, *_: profiles.get(int(Path(path).stem), '')),
            mock.patch.object(porting_core, '_project_batch', run),
            mock.patch('resource_model.source_project.resolve_libraries',
                       lambda path, absent=None: {name: root / name for name in libraries[int(Path(path).stem)]}),
        ):
            results = porting_core._model_batch(
                active, root, {'model_workers': 8}, keys, None, None, refuse=lambda index, error: refused.update({index: str(error)}))
        self.assertEqual({index for index in broken if index >= 0}, set(refused))
        self.assertEqual(set(range(len(libraries))), set(results))
        return rounds, reads, converts

    def test_a_shared_library_is_converted_once(self):
        rounds, reads, converts = self.batch([['a'], ['a'], ['a', 'b'], ['b', 'c'], []])
        made = [name for names in converts.values() for name in names]
        self.assertEqual(['a', 'b', 'c'], sorted(made))
        self.assertEqual({-1: [], 0: [-1], 1: [-1], 2: [-1], 3: [-1], 4: []}, reads)

    def test_no_model_waits_for_another_model(self):
        """3 models in a row waited for each other: the 2nd for the library of the 1st, the 3rd for that of the 2nd."""
        rounds, _, _ = self.batch([['a'], ['a', 'b'], ['a', 'b'], ['c'], ['d'], ['d']])
        self.assertEqual([[3, -1, -2], [0, 1, 2, 4, 5]], [sorted(r, key=lambda i: (i < 0, abs(i))) for r in rounds])

    def test_models_with_a_library_of_their_own_work_side_by_side(self):
        rounds, _, _ = self.batch([['a'], ['b'], ['c'], ['d'], []])
        self.assertEqual([[0, 1, 2, 3, 4]], rounds)

    def test_models_that_ask_other_things_of_a_library_do_not_share_it(self):
        rounds, _, converts = self.batch([['a'], ['a'], ['a'], ['a']], profiles={2: 'slide', 3: 'slide'})
        self.assertEqual([[-1, -2], [0, 1, 2, 3]], [sorted(r, key=abs) for r in rounds])
        self.assertEqual((['a'], ['a']), (converts[-1], converts[-2]))

    def test_models_that_are_all_kept_need_no_library(self):
        rounds, _, _ = self.batch([['a'], ['a'], ['b'], ['b']], kept=(0, 1, 2))
        self.assertEqual([-1], [index for r in rounds for index in r if index < 0])

    def test_a_model_converts_the_library_when_the_shared_work_failed(self):
        rounds, reads, converts = self.batch([['a'], ['a'], ['a']], broken=(-1, 0))
        self.assertEqual([[-1], [0], [1], [2]], rounds)
        self.assertEqual({-1: [], 0: [], 1: [], 2: [1]}, reads)
        self.assertEqual((['a'], []), (converts[1], converts[2]))


class EarlyModels(unittest.TestCase):
    def test_importing_the_port_is_enough_for_a_worker(self):
        """A worker that began with other work did not find the cache of the conversions: run_port() had put its folder in place only for itself."""
        import subprocess

        code = f'import sys; sys.path.insert(0, {str(ROOT / "modules/RePort/porting")!r}); import porting_core, batch_work_cache, convert_shader'
        subprocess.run([sys.executable, '-c', code], check=True, capture_output=True)

    def test_a_model_converts_before_its_materials_are_known_and_only_once(self):
        """Every model waited for the last material to be found, although its conversion reads none of them."""
        import contextlib
        import port_preflight

        folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        scope = self.enterContext(contextlib.ExitStack())
        keys = Keys()
        keys.cache = folder
        keys.key = lambda row, index, **more: row['asks']
        rows = [{'id': name, 'path': str(folder / f'{name}.mdl'), 'action': 'Convert model', 'asks': name} for name in 'abcd']
        made, told, refused = [], [], {}

        def batch(active, run, options, keys, emit, stop, finished, refuse, *, name, asked):
            asked.update((index, row['asks']) for index, row in enumerate(active))
            for index, row in enumerate(active):
                made.append(row['id'])
                refuse(index, ValueError('bad')) if row['id'] == 'd' else finished(index)
            return {index: (row['id'], False) for index, row in enumerate(active) if row['id'] != 'd'}

        with (
            mock.patch.object(porting_core, '_model_batch', batch),
            mock.patch.object(port_preflight, 'deduplicate_conversion_rows', lambda rows, options, cancel=None: (rows, {})),
        ):
            early = porting_core._EarlyModels(scope, None, folder, {}, lambda: keys, None, rows)
            early.start(rows)
            early.wait()
            self.assertEqual(['a', 'b', 'c', 'd'], made, 'converted before the plan is known')
            # The plan has the materials in front, leaves out a, and asks something else of c.
            active = [{'path': 'skin.json', 'action': 'Convert material'}, {**rows[3]}, {**rows[2], 'asks': 'other'}, {**rows[1]}]
            self.assertEqual([], [row for row in early.surfaces(active) if row['action'] == 'Convert model'])
            results = early.take(active, told.append, lambda index, error: refused.update({index: str(error)}))
        self.assertEqual({3: ('b', False)}, results)
        self.assertEqual(([3], {1: 'bad'}, {1}), (told, refused, early.failed))


if __name__ == '__main__':
    unittest.main()

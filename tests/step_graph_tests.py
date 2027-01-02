"""Steps as a graph: what runs at the same time, what waits, what a failure stops. Counts, no seconds of this PC."""

import sys
import tempfile
import threading
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('foundation/scripts', 'app/scripts', 'modules/RePort/porting')]
import rut_paths  # noqa: E402
import step_graph  # noqa: E402
from step_graph import Failed, Graph, Skipped, Step, results, run  # noqa: E402

LONG = 30  # a wait that only ends by itself when steps that belong together do not run together


class StepGraphTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        patch = mock.patch.object(rut_paths, 'WORKSPACE', Path(folder.name))
        patch.start()
        self.addCleanup(patch.stop)

    def test_all_steps_that_can_start_run_at_the_same_time(self):
        together = threading.Barrier(40)
        steps = [Step(f's{n}', lambda: together.wait(LONG)) for n in range(40)]
        self.assertEqual(len(run(steps, 'test')), 40)

    def test_a_step_never_starts_before_its_inputs(self):
        over, lock, early = set(), threading.Lock(), []
        needs = {n: [m for m in range(n) if (n * 7 + m * 3) % 5 == 0] for n in range(60)}

        def work(n):
            def do(*values):
                with lock:
                    early.extend((n, m) for m in needs[n] if m not in over)
                self.assertEqual(list(values), needs[n])
                with lock:
                    over.add(n)
                return n
            return do

        run([Step(str(n), work(n), reads=[str(m) for m in needs[n]]) for n in reversed(range(60))], 'test')
        self.assertEqual((early, len(over)), ([], 60))

    def test_a_ready_step_does_not_wait_for_a_slower_one_beside_it(self):
        behind = threading.Event()
        steps = [Step('slow', lambda: behind.wait(LONG)), Step('fast', lambda: 1), Step('next', lambda v: behind.set(), reads='fast')]
        self.assertTrue(run(steps, 'test')['slow'])

    def test_a_failure_stops_only_what_needs_it_and_the_end_names_it(self):
        ran = []

        def fail():
            raise ValueError('no such file')

        steps = [Step('a', fail), Step('b', lambda v: ran.append('b'), reads='a'), Step('c', lambda v: ran.append('c'), reads='b'),
                 Step('d', lambda: ran.append('d')), Step('e', lambda v: ran.append('e'), reads='d')]
        with self.assertRaises(Failed) as found:
            run(steps, 'test')
        self.assertEqual(ran, ['d', 'e'])
        self.assertIn('a: no such file', str(found.exception))
        self.assertIn('Not done because of that: b, c', str(found.exception))
        rows = {step.name: error for step, _, error in results(steps, 'test')}
        self.assertIsInstance(rows['c'], Skipped)
        self.assertIsNone(rows['e'])

    def test_a_single_fault_and_a_fault_of_rut_come_as_they_are(self):
        def fail(error):
            raise error

        with self.assertRaisesRegex(ValueError, '^alone$'):
            run([Step('a', lambda: fail(ValueError('alone')))], 'test')
        with self.assertRaises(KeyError):
            run([Step('a', lambda: fail(KeyError('x'))), Step('b', print, reads='a')], 'test')

    def test_wrong_graphs_are_refused_before_anything_runs(self):
        ran = []
        for steps, text in (([Step('a', ran.append, reads='b'), Step('b', ran.append, reads='a')], 'wait for each other'),
                            ([Step('a', ran.append, reads='x')], 'No step makes x'),
                            ([Step('a', ran.append), Step('a', ran.append)], '2 steps have the name'),
                            ([Step('a', ran.append, makes='v'), Step('b', ran.append, makes='v')], 'more than once')):
            with self.assertRaisesRegex(ValueError, text):
                run(steps, 'test')
        self.assertEqual(ran, [])

    def test_longest_chain_first(self):
        steps = [Step('short', print, seconds=5), Step('head', print, seconds=1), Step('tail', print, after='head', seconds=9)]
        graph = Graph(steps)
        seconds = step_graph.expected(graph, 'test')
        self.assertEqual(graph.behind(seconds), {'short': 5, 'head': 10, 'tail': 9})
        self.assertEqual(graph.chain(seconds), ['head', 'tail'])

    def test_measured_times_order_the_next_run(self):
        step_graph._remember('test', {'a': 7})
        self.assertEqual(step_graph.expected(Graph([Step('a', print, seconds=1), Step('b', print, seconds=2)]), 'test'), {'a': 7, 'b': 2})

    def test_items_are_split_and_keep_their_order(self):
        together = threading.Barrier(2)

        def one(item, more):
            if item < 2:
                together.wait(LONG)
            return item + more

        steps = [Step('more', lambda: 100), Step('split', one, reads='more', items=lambda more: range(5), size=lambda item: item)]
        with mock.patch('resource_model.concurrency.has_room', lambda *_: True):  # the room of this PC is not what is tested
            self.assertEqual(run(steps, 'test')['split'], [100, 101, 102, 103, 104])

    def test_more_than_1_result(self):
        steps = [Step('a', lambda g: (g, 2), reads='g', makes=('x', 'y')), Step('b', lambda y, x: y - x, reads=('y', 'x'))]
        self.assertEqual(run(steps, 'test', {'g': 1})['b'], 1)
        with self.assertRaises(TypeError):
            run([Step('a', lambda: 1, makes=('x', 'y'))], 'test')


if __name__ == '__main__':
    unittest.main()

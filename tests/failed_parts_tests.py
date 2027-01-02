"""A part of a weapon mod that fails, and answers that are kept while other answers are worked out: nothing waits without an end."""

from contextlib import nullcontext
from pathlib import Path
import sys
import tempfile
import threading
import time
import types
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / part) for part in ('app/scripts', 'foundation/scripts', 'modules/ReDeploy/scripts', 'modules/RePort/porting')]
import universal_tf2port as tf2port  # noqa: E402

tf2port._porter_modules()
from porting_core import shader_module  # noqa: E402
import step_graph  # noqa: E402
from weapons import build  # noqa: E402


class Mod(build.Mod):
    """A mod whose parts only note that they ran. broken: {part: its exception}."""

    def __init__(self, name, ran, broken=()):
        self.folder, self.kind, self.guns, self.packages, self.sounds = Path(name), 'pilot', {}, {}, set()
        self.spec, self.names = {'name': name}, types.SimpleNamespace(models={'a': 'models/a.mdl'}, effects={'e': 'e'})
        self.games, self.ran, self.broken, self.effect_models = mock.Mock(), ran, dict(broken), ['models/b.mdl']
        for part in ('name_effects', 'convert_widgets', 'convert_images', 'convert_effect_materials', 'convert_effects', 'make', 'check_attachments'):
            setattr(self, part, lambda *_, part=part: self.note(part))

    def note(self, part):
        if part in self.broken:
            raise self.broken[part]
        self.ran.append((self.folder.name, part))
        return []

    def models(self, models, name, *_):
        if name.endswith('_effect_models'):
            return self.note('effect models')
        self.named.result()
        return self.note('models')


class FailedParts(unittest.TestCase):
    def make(self, *mods):
        games = mock.Mock(left_out=lambda _: [])
        with tempfile.TemporaryDirectory() as folder, mock.patch.multiple(
                build, sounds_ahead=mock.DEFAULT, add_sounds=mock.DEFAULT, bank_owner=lambda *_: (None, 'x'), material_identity=mock.DEFAULT, lacking=mock.DEFAULT,
        ) as parts, mock.patch.object(step_graph, '_remember'):
            games.work = Path(folder)
            began = time.monotonic()
            try:
                build.make_all(games, mods, Path(folder), 'x')
            finally:
                self.assertLess(time.monotonic() - began, 10)
        return parts

    def test_all_parts_are_made(self):
        ran = []
        parts = self.make(Mod('one', ran), Mod('two', ran))
        self.assertEqual(len(set(ran)), 16)  # check_attachments only runs for a mod with guns
        parts['add_sounds'].assert_called_once()
        parts['lacking'].check.assert_called_once()

    def test_a_failed_model_stops_only_what_needs_it(self):
        ran = []
        with self.assertRaises(step_graph.Failed) as caught:
            self.make(Mod('one', ran, {'models': ValueError('planted')}), Mod('two', ran))
        said = str(caught.exception)
        self.assertEqual(said, 'models of one: planted. Not done because of that: ' + said.split('of that: ')[1])
        self.assertEqual(set(said.split('of that: ')[1].split(', ')), {'effects of one', 'content of one', 'scripts', 'sounds', 'check'})
        self.assertIn(('two', 'make'), ran)
        self.assertIn(('one', 'convert_images'), ran)

    def test_models_that_wait_for_names_that_failed(self):
        ran = []
        with self.assertRaises(step_graph.Failed) as caught:
            self.make(Mod('one', ran, {'name_effects': ValueError('planted')}), Mod('two', ran))
        rows = caught.exception.rows
        self.assertEqual([name for name, error in rows.items() if not isinstance(error, step_graph.Skipped)], ['effect names of one'])
        self.assertIn('models of one', rows)
        self.assertIn(('two', 'make'), ran)

    def test_2_faults_are_both_named(self):
        with self.assertRaises(step_graph.Failed) as caught:
            self.make(Mod('one', [], {'convert_widgets': ValueError('first')}), Mod('two', [], {'models': OSError('second')}))
        self.assertIn('first', str(caught.exception))
        self.assertIn('second', str(caught.exception))

    def test_a_stopped_job_ends_as_stopped(self):
        with self.assertRaises(InterruptedError):
            self.make(Mod('one', [], {'name_effects': InterruptedError()}))


class KeptInKept(unittest.TestCase):
    def test_work_under_1_lock_can_take_every_other_one(self):
        """The comparison of all sounds is kept, and so is each pair that other threads compare for it."""
        store, ended = shader_module('batch_work_cache'), threading.Event()
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(store, 'file_lock', lambda path: nullcontext()):
            def pairs():
                for number in range(20000):
                    with store._lock(Path(folder, f'{number}.lock')):
                        pass
                ended.set()

            with store._lock(Path(folder, 'all.lock')):
                threading.Thread(target=pairs, daemon=True).start()
                self.assertTrue(ended.wait(30), 'a pair waited for the lock of the comparison that waits for it')

    def test_1_path_is_1_lock(self):
        store, at_work, most = shader_module('batch_work_cache'), [], []
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(store, 'file_lock', lambda path: nullcontext()):
            def work():
                with store._lock(Path(folder, 'a.lock')):
                    at_work.append(1)
                    most.append(len(at_work))
                    time.sleep(0.01)
                    at_work.pop()

            threads = [threading.Thread(target=work) for _ in range(8)]
            [t.start() for t in threads]
            [t.join() for t in threads]
        self.assertEqual(max(most), 1)


class StoppedProgram(unittest.TestCase):
    def test_every_process_pool_is_the_shared_one(self):
        """A pool of its own has no watch over its parent: its workers stay for ever when the program is stopped, with its pipes open."""
        import re

        own = [p.relative_to(ROOT).as_posix() for part in ('app', 'foundation', 'formats', 'mods', 'modules', 'plugins')
               for p in (ROOT / part).rglob('*.py') if re.search(r'\bProcessPoolExecutor\((?!\))', p.read_text(encoding='utf-8-sig', errors='replace'))]
        self.assertEqual(own, [])

    def test_the_script_check_leaves_nobody_waiting(self):
        import subprocess

        code = ("import os, sys; sys.path[:0] = sys.argv[1:]; import script_faults\n"
                "if __name__ == '__main__':\n    print(script_faults.pool().submit(abs, -7).result(), flush=True); os._exit(3)")
        parts = [str(ROOT / part) for part in ('app/scripts', 'foundation/scripts', 'modules/ReWire/scripts')]
        done = subprocess.run([sys.executable, '-c', code, *parts], capture_output=True, text=True, timeout=60)  # ends when the last worker is gone
        self.assertEqual((done.returncode, done.stdout.strip()), (3, '7'), done.stderr)


if __name__ == '__main__':
    unittest.main()

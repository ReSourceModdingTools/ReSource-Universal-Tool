"""Results that stay between runs: the same content is worked on once, other content again, and nothing a plan reads is missing in its key."""

import contextlib
import io
import os
from pathlib import Path
import sys
import tempfile
import time
import unittest
import zlib
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / place) for place in ('foundation/scripts', 'app/scripts', 'modules/ReDeploy/scripts')]
import rut_paths  # noqa: E402,F401
import kept_results as kept  # noqa: E402
import script_faults  # noqa: E402
import universal_mod_rebase as rebase  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402

STOCK = 'global function Base\nvoid function Base()\n{\n}\n'


class KeptResults(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        patch = mock.patch.object(kept, 'folder', lambda: self.root / 'kept')
        patch.start()
        self.addCleanup(patch.stop)
        self.game = self.make('game')

    def make(self, name):
        game = self.root / name
        base = game / redeploy.OVERRIDES['merge']['base_roots'][0]
        self.write(base / 'scripts/vscripts/scripts.rson', 'When: "SERVER || CLIENT"\nScripts:\n[\n\ta.nut\n]\n')
        self.write(base / 'scripts/vscripts/a.nut', STOCK)
        self.write(game / redeploy.MODS_DIR / 'Mine/mod.vdf', '"mod"\n{\n\t"id"\t"Mine"\n}\n')
        self.write(game / redeploy.MODS_DIR / 'Mine' / redeploy.OVERRIDES['dir'] / 'scripts/vscripts/a.nut', STOCK + '// mine\n')
        return game

    def write(self, path, text):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8', newline='\n')

    def jobs(self, game, again=False):
        """How many scripts checks a look at the scripts of a game has started, by a new program or `again` by the same one."""
        started = []
        if not again:
            script_faults._running.clear()

        def submit(call, *args):
            started.append(call.__name__)
            return lambda: call(*args)
        rules = {**redeploy.OVERRIDES, 'mods_dir': redeploy.MODS_DIR}
        with mock.patch.object(script_faults, '_submit', submit):
            found = script_faults.script_set(game, rules)
            self.last = script_faults.functions_made(found), script_faults.faults(found)
        return len(started)

    def test_scripts_are_checked_once_by_content(self):
        self.assertGreater(self.jobs(self.game), 0)
        first = self.last
        self.assertEqual(self.jobs(self.game), 0)
        self.assertEqual(self.last, first)
        self.assertEqual(self.jobs(self.make('copy')), 0)  # another copy of the game

    def test_the_same_program_does_not_read_its_own_result_back(self):
        """The waste this is against: 2.7 s to read back what the same merge had just made."""
        self.assertGreater(self.jobs(self.game), 0)
        first = self.last
        self.assertTrue(list(kept.folder().glob(f'side*{kept.ENDING}')))  # and it is there for the next program
        with mock.patch.object(kept, 'get', side_effect=AssertionError('read back')):
            self.assertEqual(self.jobs(self.game, again=True), 0)
        self.assertEqual(self.last, first)

    def test_a_check_that_failed_is_tried_again_by_the_same_program(self):
        rules = {**redeploy.OVERRIDES, 'mods_dir': redeploy.MODS_DIR}
        script_faults._running.clear()
        real, broken = script_faults._submit, [mock.Mock(side_effect=MemoryError('full'))]
        with mock.patch.object(script_faults, '_submit', lambda *args: broken.pop() if broken else real(*args)), self.assertRaises(MemoryError):
            script_faults.faults(script_faults.script_set(self.game, rules))
        self.assertGreater(self.jobs(self.game, again=True), 0)

    def test_other_content_is_checked_again(self):
        self.jobs(self.game)
        script = self.game / redeploy.OVERRIDES['merge']['base_roots'][0] / 'scripts/vscripts/a.nut'
        self.write(script, STOCK + 'void function More()\n{\n}\n')
        self.assertGreater(self.jobs(self.game), 0)
        self.assertIn('More', str(self.last[0]))

    def test_a_name_at_many_places_is_kept_once(self):
        """The waste this is against: 15 GB of results after 1 scan, nearly all of it the same names at 100,000 places."""
        script = self.game / redeploy.OVERRIDES['merge']['base_roots'][0] / 'scripts/vscripts/a.nut'
        self.write(script, 'void function Many()\n{\n' + '\tNobodyHasThis()\n\tNorThis()\n' * 5000 + '}\n')
        self.jobs(self.game)
        made = self.last
        self.assertEqual(self.jobs(self.game), 0)
        self.assertEqual(self.last, made)
        rows = self.last[1]['SERVER', 'undefined', 'NobodyHasThis']
        self.assertEqual([line for _, line in rows], list(range(3, 10003, 2)))
        rows = sum(map(len, made[1].values()))
        self.assertGreaterEqual(rows, 10000)
        self.assertLess(sum(path.stat().st_size for path in kept.folder().glob(f'side*{kept.ENDING}')), rows * 10)

    def test_a_damaged_entry_is_made_again(self):
        self.jobs(self.game)
        first = self.last
        for path in kept.folder().glob(f'side*{kept.ENDING}'):
            path.write_bytes(zlib.compress(zlib.decompress(path.read_bytes()).replace(b'"value":', b'"value": [1],"old":')))
        with contextlib.redirect_stderr(io.StringIO()) as said:
            self.assertGreater(self.jobs(self.game), 0)
        self.assertEqual(self.last, first)
        self.assertIn('is made again', said.getvalue())

    def test_a_merge_with_nothing_changed_reads_no_mod(self):
        """The waste this is against: minutes of work for the same answer. Also after a batch, whose packs are made after its merge."""
        mine = self.game / redeploy.MODS_DIR / 'Mine' / redeploy.OVERRIDES['dir'] / 'scripts/vscripts/a.nut'
        stock = self.game / redeploy.OVERRIDES['merge']['base_roots'][0] / 'scripts/vscripts/a.nut'
        with mock.patch.object(rebase, 'plan', wraps=rebase.plan) as made, contextlib.redirect_stderr(io.StringIO()), \
                mock.patch.object(redeploy, '_game_closed'):
            with redeploy.batch(self.game) as batch:
                batch.note('Mine')
            self.assertEqual(made.call_count, 1)
            self.assertFalse(redeploy.merge(self.game)['changed'])
            self.assertEqual(made.call_count, 1)
            for changed in (mine, stock):
                self.write(changed, STOCK + f'// another {changed.parent}\n')
                before = made.call_count
                first = redeploy.merge(self.game)
                self.assertGreater(made.call_count, before, changed)
                before = made.call_count
                self.assertEqual(redeploy.merge(self.game)['warnings'], first['warnings'])
                self.assertEqual(made.call_count, before, changed)

    def test_a_file_changed_while_a_merge_runs_is_read_by_the_next_one(self):
        mine = self.game / redeploy.MODS_DIR / 'Mine' / redeploy.OVERRIDES['dir'] / 'scripts/vscripts/a.nut'
        real = rebase.plan

        def plan(*args):
            value = real(*args)
            self.write(mine, STOCK + '// while it ran\n')
            return value
        with contextlib.redirect_stderr(io.StringIO()), mock.patch.object(redeploy, '_game_closed'):
            with mock.patch.object(rebase, 'plan', plan):
                redeploy.merge(self.game)
            with mock.patch.object(rebase, 'plan', wraps=real) as made:
                redeploy.merge(self.game)
            self.assertEqual(made.call_count, 1)

    def test_every_file_a_plan_reads_is_in_its_key(self):
        """A file that is read and not in the key would leave an old result in use."""
        read, on = set(), [False]
        game = str(self.game).casefold()

        def hook(event, args):
            if on[0] and event == 'open' and str(args[0]).casefold().startswith(game):
                read.add(Path(args[0]))
        sys.addaudithook(hook)
        on[0] = True
        with contextlib.redirect_stderr(io.StringIO()):
            rebase.plan(self.game, ['Mine'], {**redeploy.OVERRIDES, 'mods_dir': redeploy.MODS_DIR})
        on[0] = False
        self.assertTrue(read)
        for path in sorted(read):
            before, stat = redeploy.merged_state(self.game), path.stat()
            os.utime(path, ns=(stat.st_atime_ns, stat.st_mtime_ns + 10**9))
            self.assertNotEqual(redeploy.merged_state(self.game), before, path)
            os.utime(path, ns=(stat.st_atime_ns, stat.st_mtime_ns))

    def test_what_no_game_uses_goes(self):
        other = self.make('other')
        self.jobs(self.game)
        kept.drop_unused(self.game, 0)
        kept._used.clear()
        kept.put('old-1', 1)
        kept._used.clear()
        kept.drop_unused(other, time.time() + 5)
        names = {path.name.removesuffix(kept.ENDING) for path in kept.folder().glob(f'*{kept.ENDING}')}
        self.assertNotIn('old-1', names)
        self.assertTrue(names)  # those of the first game stay
        os.rename(self.game, self.root / 'gone')
        kept.drop_unused(other, time.time() + 5)
        self.assertEqual(list(kept.folder().glob(f'*{kept.ENDING}')), [])


if __name__ == '__main__':
    unittest.main()

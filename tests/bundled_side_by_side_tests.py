"""Several mods of 1 install: how many are made at the same time, what waits for what, what a failure stops."""

import sys
import threading
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('tests', 'foundation/scripts', 'app/scripts', 'modules/ReDeploy/scripts')]
import bundled_mods_tests as fixture  # noqa: E402

bundled = fixture.bundled
START = 'def build(job):\n    import sys\n    folder = job.output / "mods" / job.mod["mods"][0]\n    folder.mkdir(parents=True, exist_ok=True)\n'


class SideBySide(unittest.TestCase):
    setUp, patch, write, add, made_here = (fixture.Catalog.__dict__[name] for name in ('setUp', 'patch', 'write', 'add', 'made_here'))

    def recipe(self, name, text, **extra):
        self.add(name, recipe='recipe.py', **extra)
        self.write(self.mods / name.lower() / 'recipe.py', START + ''.join(f'    {line}\n' for line in text.splitlines()))

    def install(self, *names):
        said = []
        return bundled.install(self.game, [n.lower() for n in names], report=said.append), said

    def test_all_that_can_be_made_are_made_at_the_same_time(self):
        sys.rut_together = threading.Barrier(3)  # passes only when all 3 are at work
        self.addCleanup(delattr, sys, 'rut_together')
        for name in ('ModA', 'ModB', 'ModC'):
            self.recipe(name, 'sys.rut_together.wait(30)')
        value, said = self.install('ModA', 'ModB', 'ModC')
        self.assertEqual(([r['id'] for r in value['installed']], value['ok']), (['moda', 'modb', 'modc'], True))
        self.assertEqual(sum('side by side' in line for line in said), 1)

    def test_a_mod_is_made_when_those_it_needs_are_in_the_game(self):
        self.add('Plain')
        seen = 'if not (job.game / "mods/{0}/mod.vdf").is_file(): raise ValueError("{0} is not there")'
        self.recipe('Base', seen.format('Plain'), needs=['plain'])
        self.recipe('Other', 'pass')
        self.recipe('Above', seen.format('Base'), needs=['base'])
        self.recipe('AboveToo', seen.format('Base'), needs=['base'])
        value, said = self.install('Above', 'AboveToo', 'Other')
        self.assertTrue(value['ok'], value)
        self.assertEqual({r['id'] for r in value['installed']}, {'plain', 'base', 'other', 'above', 'abovetoo'})

    def test_a_failure_stops_only_what_needs_it(self):
        self.recipe('Broken', 'raise ValueError("planted")')
        self.recipe('Good', 'pass')
        self.recipe('OnBad', 'pass', needs=['broken'])
        self.recipe('OnGood', 'pass', needs=['good'])
        value, said = self.install('OnBad', 'OnGood', 'Good')
        self.assertEqual(([r['id'] for r in value['installed']], list(value['not_installed'])), (['good', 'ongood'], ['broken', 'onbad']))
        self.assertIn('planted', value['not_installed']['broken'])


if __name__ == '__main__':
    unittest.main()

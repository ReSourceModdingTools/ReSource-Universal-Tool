"""The Titans that come with RUT: the list made from the settings of the source game, and how each model is ported.

Usage: python tests/bundled_titans_tests.py
"""

from pathlib import Path
from types import SimpleNamespace
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('modules/RePort/porting', 'modules/ReInterface/rui', 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import titans  # noqa: E402
from pilots import character_models  # noqa: E402

PLAYERS, NPCS = 'scripts/players/mp/', 'scripts/aisettings/'
FILES = {
    PLAYERS + 'big_base.set': '"big_base"\n{\n\t"global"\n\t{\n\t\tclass "titan"\n\t\tprecache_gibModel0 "models/gibs/g.mdl"\n\t}\n}\n',
    PLAYERS + 'big_one.set': '#base "Big_Base.set"\n"big_one"\n{\n\t"global"\n\t{\n\t\tbodymodel "models/t/One.mdl" [$mp]\n'
                             '\t\tbodymodel "models\\t\\sp_one.mdl" [$sp]\n\t}\n}\n',
    PLAYERS + 'pilot.set': '"pilot"\n{\n\t"global"\n\t{\n\t\tclass "human"\n\t\tbodymodel "models/h/p.mdl"\n\t}\n}\n',
    NPCS + 'npc_big.txt': 'npc_big\n{\n\tAIClass titan_buddy\n\tDefaultModelName "models/t/npc.mdl"\n}\n',
    NPCS + 'npc_soldier.txt': 'npc_soldier\n{\n\tAIClass human\n\tDefaultModelName "models/h/s.mdl"\n}\n',
    'scripts/weapons/titan_gun.txt': 'class titan',
}


class Roster(unittest.TestCase):
    def test_titans_come_from_the_class_in_the_settings_and_their_bases(self):
        found = titans.roster(FILES, FILES.__getitem__)
        self.assertEqual([(t['id'], t['kind']) for t in found], [('npc_big', 'npc'), ('big_base', 'player'), ('big_one', 'player')])
        models = titans.models(found)
        self.assertEqual(list(models), ['models/gibs/g.mdl', 'models/t/npc.mdl', 'models/t/one.mdl', 'models/t/sp_one.mdl'])
        self.assertEqual([titans.is_character(u) for u in models.values()], [False, True, True, True])

    def test_a_circle_of_bases_ends(self):
        files = {PLAYERS + 'a.set': '#base "b.set"\na\n{\n\tx 1\n}\n', PLAYERS + 'b.set': '#base "a.set"\nb\n{\n\ty 2\n}\n'}
        self.assertEqual(titans.lines(PLAYERS + 'a.set', files.__getitem__), [('y', '2'), ('x', '1')])


class Collision(unittest.TestCase):
    def test_characters_go_without_and_their_props_keep_it(self):
        seen = []

        class Stop(Exception):
            pass

        def port(self, units, name):
            seen.extend(units)
            raise Stop

        source = SimpleNamespace(data={'label': 'Game'}, rel=str, named_models=lambda names: [('a.vpk', n, '0' * 64) for n in names])
        profile = {'port': {'collision': ['map', 'omit']}}
        with mock.patch.object(character_models.Characters, 'port', port), mock.patch.object(character_models.Characters, '__init__', lambda *a, **k: None), \
                mock.patch.object(character_models.tf2port, 'templates', lambda *a: []), \
                mock.patch.object(character_models.tf2port, 'surface_manifest', lambda *a: None), self.assertRaises(Stop):
            character_models.port(['body'], 'p', props=['gib'], tools=None, source=source, profile=profile, game=None, work=ROOT)
        self.assertEqual([(u['name'], u['collision']) for u in seen], [('body', 'omit'), ('gib', 'map')])
        other = character_models.Characters.other_modes
        self.assertEqual(other(SimpleNamespace(profile=profile), seen[0], 'omit'), [])
        self.assertEqual(other(SimpleNamespace(profile=profile), seen[1], 'map'), ['omit'])


if __name__ == '__main__':
    unittest.main()

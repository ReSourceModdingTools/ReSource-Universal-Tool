"""Collision of a port: every model gets the surface list of its own game and that of Season 3."""
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / name) for name in ('foundation/scripts', 'app/scripts', 'modules/RePort/porting', '.')]

import port_sounds
import porting_core
import tfc_route


class CollisionSurfaces(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name)
        self.listed, self.bare = self.root / 'listed', self.root / 'bare'
        self.ship = self.root / 'season3' / 'audio' / 'ship'
        self.install = self.root / 'titanfall2'
        for name in (self.listed, self.bare):
            name.mkdir()
        patches = (
            mock.patch.object(port_sounds, 'target_ship', lambda *_: self.ship),
            mock.patch.object(port_sounds, 'source_install', lambda *_: (self.install, None)),
            mock.patch.object(
                tfc_route, 'surface_manifest', lambda root, _: root / 'list.txt' if Path(root) == self.listed else None
            ),
            mock.patch.object(tfc_route, 'model_target_surfaces', lambda recipe, _: recipe['target_install']),
            mock.patch.object(tfc_route, 'model_source_surfaces', lambda recipe, *_: next(iter(recipe.values()))),
        )
        for patch in patches:
            patch.start()
            self.addCleanup(patch.stop)
        self.addCleanup(self.folder.cleanup)

    def row(self, name, root, version, **more):
        return {'id': name, 'path': str(root / f'{name}.mdl'), '_root': str(root), 'action': 'Convert model',
                'source_version': version, 'physics_bytes': 100, **more}

    def lists(self, rows, selected=(), **options):
        porting_core._collision_surfaces(rows, {'physics_mode': 'preserve', **options}, self.root / 'out', selected)
        return [row.get('_surfaces') for row in rows]

    def test_each_model_uses_the_list_of_its_own_game(self):
        season3 = str(self.ship.parents[1])
        found = self.lists([self.row('a', self.listed, '52'), self.row('b', self.bare, '53'), self.row('c', self.bare, '52')])
        self.assertEqual(found[0], {'surface_cache': season3, 'source_surface_cache': str(self.listed / 'list.txt')})
        self.assertEqual(found[1], {'surface_cache': season3, 'source_surface_cache': str(self.install)})
        self.assertEqual(found[2], {'surface_cache': season3})  # no list of its game: never that of another game

    def test_a_staged_copy_uses_the_folder_it_was_chosen_from(self):
        chosen = self.row('a', self.listed, '52')
        staged = self.row('copy', self.bare, '52', _origin_ids=['a'])
        self.assertEqual(self.lists([staged], [chosen])[0]['source_surface_cache'], str(self.listed / 'list.txt'))

    def test_nothing_is_read_without_collision_or_with_a_chosen_list(self):
        self.assertEqual(self.lists([self.row('a', self.bare, '53')], physics_mode='omit'), [None])
        self.assertEqual(self.lists([self.row('a', self.bare, '53')], model_surface_cache='mine.json'), [None])
        self.assertEqual(self.lists([self.row('a', self.bare, '53', physics_bytes=0)]), [None])

    def test_a_missing_season_3_install_is_named(self):
        with mock.patch.object(port_sounds, 'target_ship', lambda *_: None):
            with self.assertRaisesRegex(ValueError, 'no Season 3 install was found'):
                self.lists([self.row('a', self.bare, '53')])


if __name__ == '__main__':
    unittest.main()

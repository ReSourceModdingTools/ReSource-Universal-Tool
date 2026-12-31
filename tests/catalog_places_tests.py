"""Every task of the command line catalog has a place in a module, or a reason to be command line only.
Usage: python tests/catalog_places_tests.py"""

from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'app/scripts'), str(ROOT / 'foundation/scripts')]
import universal_worker  # noqa: E402


class CatalogPlaces(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        catalog = universal_worker.catalog()
        cls.groups = catalog['tools'] + catalog['auxiliaryTools']
        cls.tasks = {f"{g['id']}/{a['id']}": a for g in cls.groups for a in g['actions']}
        cls.places = universal_worker.catalog_places()

    def test_every_group_could_be_read(self):
        self.assertEqual([], [(g['id'], g.get('error')) for g in self.groups if not g['actions']])
        self.assertEqual(len(self.tasks), sum(len(g['actions']) for g in self.groups))

    def test_every_task_has_a_place_or_a_reason(self):
        missing = [task for task, action in self.tasks.items() if not (action.get('place') or action.get('commandLineOnly'))]
        self.assertEqual([], missing, 'Name the module and place, or a reason, in app/scripts/catalog_places.json')

    def test_no_entry_is_left_of_a_removed_task(self):
        self.assertEqual([], sorted(set(self.places) - set(self.tasks)))

    def test_places_name_a_module_and_read_well(self):
        modules = {p.name for p in (ROOT / 'modules').iterdir() if p.is_dir()}
        for task, row in self.places.items():
            with self.subTest(task=task):
                if 'module' in row:
                    self.assertIn(row['module'], modules)
                text = row.get('place') or row.get('commandLineOnly')
                self.assertTrue(text.strip())
                self.assertNotRegex(text, r'[\u00b7\u2022\u2014]| \| |TF2')


if __name__ == '__main__':
    unittest.main()

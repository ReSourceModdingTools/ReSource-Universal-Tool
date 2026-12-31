"""A picked Source engine file keeps the name that the game gives it, wherever it lies below materials or models."""

from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('foundation/scripts', 'app/scripts', 'modules/RePort/porting')]
from porting_core import infer_root  # noqa: E402


class Roots(unittest.TestCase):
    def test_the_folder_of_the_type_counts(self):
        game = Path('C:/unpacked/game')
        for name in ('materials/cable/cable.vtf', 'materials/models/hud/arrow.vtf', 'materials/models/hud/arrow.vmt',
                     'Materials/Models/a.VTF', 'models/materials/a.mdl', 'models/weapons/a.mdl'):
            with self.subTest(name):
                self.assertEqual(game, infer_root(game / name))


if __name__ == '__main__':
    unittest.main()

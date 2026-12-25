import json
import sys
import unittest

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/RePort/porting'))
import texture_recolor as tool  # noqa: E402


class Recolor(unittest.TestCase):
    def test_lab_goes_there_and_back(self):
        for color in ((0, 0, 0), (255, 255, 255), (120, 90, 40), (20, 200, 90)):
            back = tool.to_rgb(tool.to_lab(color))
            self.assertTrue(all(abs(a - b) <= 1 for a, b in zip(color, back)), (color, back))

    def test_hue_key_takes_only_its_color(self):
        key = {'hue': [70, 140], 'chroma': [10, 90]}
        self.assertGreater(tool.key_weight(key, tool.to_lab((90, 110, 40))), 0.9)
        self.assertEqual(tool.key_weight(key, tool.to_lab((170, 30, 30))), 0)
        self.assertEqual(tool.key_weight(key, tool.to_lab((128, 128, 128))), 0)

    def test_every_rule_names_things_that_exist(self):
        for path in (rut_paths.ROOT / 'modules/RePort/porting/recolor_rules').glob('*.json'):
            rules = json.loads(path.read_text(encoding='utf-8'))
            self.assertEqual(rules['schema'], 'texture-recolor-v1')
            for name, variant in rules['variants'].items():
                for item in variant['palette'].values():
                    self.assertIn(item['swatch'] if isinstance(item, dict) else item, rules['swatches'], name)
                for material in {**rules['materials'], **variant.get('materials', {})}.values():
                    for part in material.get('parts', ()):
                        self.assertIn(part['part'], variant['palette'], (path.name, name))
                    for mark in material.get('marks', ()):
                        self.assertIn(mark['mark'], rules['marks'], (path.name, name))


if __name__ == '__main__':
    unittest.main()

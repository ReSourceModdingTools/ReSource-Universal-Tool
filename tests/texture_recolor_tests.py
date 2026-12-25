from array import array
import json
from pathlib import Path
import sys
import tempfile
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

    def test_saturation_tells_a_dark_fold_from_a_grey_strap(self):
        key = {'saturation': [0, 0.3]}
        self.assertLess(tool.key_weight(key, (10.0, 0.0, 7.0)), 0.1)
        self.assertGreater(tool.key_weight(key, (18.0, 2.0, 1.0)), 0.9)

    def test_ink_comes_out_and_wear_stays(self):
        width = height = 32
        ground, scratch, ink = (170, 165, 145), (90, 86, 74), (150, 60, 55)
        pixels = array('I', [tool._pack(ground, 255)] * (width * height))
        for y in range(10, 20):
            for x in range(10, 20):
                pixels[y * width + x] = tool._pack(ink, 255)
        pixels[2 * width + 2] = tool._pack(scratch, 255)
        tool.clean([pixels], width, height, [{'box': [0, 0, 32, 32], 'ink': {'hue': [0, 60], 'chroma': [20, 90]}}])
        for at in (15 * width + 15, 10 * width + 10):
            color = tool._split(pixels[at] & 0xFFFFFF)
            self.assertTrue(all(abs(a - b) <= 3 for a, b in zip(color, ground)), color)
        self.assertEqual(tool._split(pixels[2 * width + 2] & 0xFFFFFF), scratch)

    def test_looks_keep_equal_files_once(self):
        with tempfile.TemporaryDirectory() as folder:
            skins = []
            for look, body in (('a', b'1'), ('b', b'1'), ('c', b'2')):
                name = 'models/x/cloth_' + look
                path = tool.texture_path(folder, name + '_col')
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(body)
                text = '"$basetexture" "' + (name + '_col').replace('/', '\\') + '"\n'
                (Path(folder) / 'materials' / (name + '.vmt')).write_text(text, encoding='utf-8', newline='\n')
                skins.append({'rows': [{'result': name, 'written': True, 'files': [{'texture': name + '_col'}]}]})
            kept = tool.share(folder, skins)
            self.assertEqual([s['rows'][0]['result'][-1] for s in skins], ['a', 'a', 'c'])
            self.assertEqual(len(kept), 2)
            self.assertEqual(len([p for p in Path(folder).rglob('*') if p.is_file()]), 4)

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

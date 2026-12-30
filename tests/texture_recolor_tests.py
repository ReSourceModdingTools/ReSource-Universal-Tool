from array import array
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'foundation/scripts'))
import rut_paths  # noqa: E402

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
                skins.append({'rows': [{'result': name, 'written': True, 'files': [{'texture': name + '_col', 'file': f'materials/{name}_col.vtf'}]}]})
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
                    if item is None:
                        continue  # this look leaves the part as it is
                    colors = [item[k] for k in ('color', 'shine') if k in item] if isinstance(item, dict) else []
                    for color in colors:
                        self.assertTrue(len(color) == 3 and all(0 <= v <= 255 for v in color), name)
                    if colors and 'swatch' not in item:
                        continue
                    self.assertIn(item['swatch'] if isinstance(item, dict) else item, rules['swatches'], name)
                for material in {**rules['materials'], **variant.get('materials', {})}.values():
                    for part in tool.all_parts(rules, material):
                        self.assertIn(part['part'], variant['palette'], (path.name, name))
                    for mark in material.get('marks', ()):
                        self.assertIn(mark['mark'], rules['marks'], (path.name, name))

    def test_picture_goes_there_and_back(self):
        pixels = array('I', (0xFF000000 | x * 40 | y * 60 << 8 for y in range(3) for x in range(5)))
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'a.png'
            shape = type('Shape', (), {'width': 5, 'height': 3})
            self.assertEqual(tool.write_picture(shape, pixels, pixels, path), 0)
            back = tool.Picture(path)
            self.assertEqual((back.width, back.height), (5, 3))
            self.assertEqual(back.pixels(), pixels)

    def test_coordinates_follow_the_size_of_the_texture(self):
        rule = {'at': [[100, 40]], 'boxes': [[10, 20, 30, 40]], 'not': {'box': [8, 8, 8, 8]}}
        half = tool.scaled(rule, 0.5, 0.5)
        self.assertEqual((half['at'], half['boxes'], half['not']['box']), ([[50, 20]], [[5, 10, 15, 20]], [4, 4, 4, 4]))
        self.assertIs(tool.scaled(rule, 1, 1), rule)

    def test_paint_has_its_color_in_the_middle_and_keeps_order(self):
        source = type('Source', (), {'levels': [20 + 2 * i for i in range(len(tool.QUANTILES))]})
        paint = tool.Paint([120, 60, 40], source, {})
        light, a, b = tool.to_lab((120, 60, 40))
        self.assertAlmostEqual(paint.levels[len(paint.levels) // 2], light)
        self.assertEqual(paint.levels, sorted(paint.levels))
        self.assertEqual(paint.tone(light), (a, b))


if __name__ == '__main__':
    unittest.main()

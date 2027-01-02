from array import array
import json
import os
from pathlib import Path
import random
import struct
import sys
import tempfile
import tracemalloc
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'foundation/scripts'))
import rut_paths  # noqa: E402

sys.path.insert(0, str(rut_paths.ROOT / 'modules/RePort/porting'))
import recolor_native as native  # noqa: E402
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

    def test_areas_name_every_part_that_covers_a_texel(self):
        width, height = 80, 4
        parts = [{'boxes': [[n, n % 3, 80 - n, 2]]} for n in range(70)]  # more parts than a machine number has bits
        label = array('I', bytes(4 * width * height))
        combined, sets = tool._areas(parts, label, width, height)
        masks = [tool.area_mask(p, label, width, height) for p in parts]
        self.assertEqual([sets[v] for v in combined], [sum(1 << b for b, m in enumerate(masks) if m[i]) for i in range(width * height)])
        self.assertEqual(sets[0], 0)

    def test_blur_is_the_mean_of_the_box(self):
        width, height = 9, 7
        pixels = array('I', ((x * 37 + y * 91) * 7919 & 0xFFFFFF for y in range(height) for x in range(width)))
        got = tool.blurred(pixels, width, height, 1)
        for y in range(height):
            for x in range(width):
                box = [pixels[v * width + u] for v in range(max(0, y - 1), min(height, y + 2)) for u in range(max(0, x - 1), min(width, x + 2))]
                for a, b in zip(tool._split(got[y * width + x]), [sum(tool._split(p)[c] for p in box) / len(box) for c in range(3)]):
                    self.assertLessEqual(abs(a - b), 1)

    def test_a_recolor_holds_numbers_and_not_objects_for_its_texels(self):
        size = 256
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder) / 'in'
            (root / 'materials').mkdir(parents=True)
            (root / 'materials/coat.vmt').write_text('"a"\n{\n"$basetexture" "coat_col"\n"$reflectiontint" "coat_spc"\n}\n', encoding='utf-8', newline='\n')
            shape = type('Shape', (), {'width': size, 'height': size})
            for name, tint in (('coat_col', 90), ('coat_spc', 30)):
                pixels = array('I', (tool._pack((tint + x % 16, 60 + y % 16, 40), 255) for y in range(size) for x in range(size)))
                tool.write_picture(shape, pixels, pixels, root / 'texture' / (name + '.png'))
            rules = {
                'materials': {'coat': {'parts': [{'part': 'cloth', 'boxes': [[0, 0, size, size // 2]]}]}},
                'swatches': {},
                'variants': {'blue': {'palette': {'cloth': {'color': [30, 50, 120], 'shine': [40, 40, 60]}}}},
            }
            tool.recolor_material(root, rules, 'blue', 'coat', [], Path(folder) / 'warm', '_blue')
            tracemalloc.start()
            try:
                row = tool.recolor_material(root, rules, 'blue', 'coat', [], Path(folder) / 'out', '_blue')
                most = tracemalloc.get_traced_memory()[1]
            finally:
                tracemalloc.stop()
            self.assertEqual([f['slot'] for f in row['files']], ['0', '3'])
            back = tool.Picture(Path(folder) / 'out' / row['files'][0]['file']).pixels()
            before = tool.Picture(root / 'texture/coat_col.png').pixels()
            self.assertNotEqual(back[0], before[0])
            self.assertEqual(back[size * size // 2 :], before[size * size // 2 :])
        self.assertLess(most / size**2, 60)  # bytes for each texel; 1 list of numbers alone takes 32


class Sources(unittest.TestCase):
    def test_every_material_and_texture_the_rules_name_is_listed(self):
        rules = {'materials': {'a': {}, 'b': {'base': 'c'}}, 'variants': {'x': {'materials': {'a': {'base': 'd'}}}, 'y': {}},
                 'swatches': {'one': {'material': 'e'}, 'pooled': [{'material': 'f'}, {'material': 'a'}]}, 'marks': {'m': {'texture': 't_col'}}}
        self.assertEqual(tool.sources(rules), (['a', 'b', 'c', 'd', 'e', 'f'], ['t_col']))

    def test_the_rules_that_come_with_rut_can_be_listed(self):
        for path in (Path(tool.__file__).with_name('recolor_rules')).glob('*.json'):
            with self.subTest(path.name):
                materials, textures = tool.sources(json.loads(path.read_text(encoding='utf-8')))
                self.assertTrue(materials and all(isinstance(name, str) for name in [*materials, *textures]))


class Native(unittest.TestCase):
    """The host makes the same as the Python code, bit for bit."""

    @classmethod
    def setUpClass(cls):
        if native.blur(array('I', [0]), 1, 1, 1) is None:
            raise unittest.SkipTest('This host has no recolor-kernels command.')

    def both(self, work):
        done = work()
        os.environ[native.OFF] = '1'
        try:
            reference = work()
        finally:
            del os.environ[native.OFF]
        return done, reference

    def setUp(self):
        self.random = random.Random(self.id())

    def picture(self, width, height):
        """Soft areas, noise and plain blocks, with some alpha."""
        r, out = self.random, array('I')
        base = [[r.randrange(256) for _ in range(4)] for _ in range(6)]
        for y in range(height):
            for x in range(width):
                color = base[(x // 9 + y // 7) % 6]
                noise = 0 if (x // 16 + y // 16) % 3 == 0 else r.randrange(-9, 10)
                out.append(tool._pack([max(0, min(255, c + noise + x % 5)) for c in color[:3]], max(0, min(255, color[3] + noise))))
        return out

    def test_blocks(self):
        for width, height in ((64, 48), (37, 21), (4, 1)):
            blocks = b''.join(
                (bits | 1 << n % 8).to_bytes(16, 'little') if n % 9 else bytes([0]) + bits.to_bytes(16, 'little')[1:]
                for n in range((width + 3) // 4 * ((height + 3) // 4))
                for bits in [self.random.getrandbits(128) >> n % 8 << n % 8]
            )
            self.assertEqual(*self.both(lambda: tool._bc7_pixels(blocks, width, height)))

    def test_blur(self):
        for width, height in ((61, 40), (3, 9), (1, 5)):
            pixels = self.picture(width, height)
            for radius in (1, 2, 3, 7):
                self.assertEqual(*self.both(lambda: tool.blurred(pixels, width, height, radius)))

    def triangles(self, count):
        r, out = self.random, []
        for _ in range(count):
            u, v = r.uniform(-0.3, 1.2), r.uniform(-0.3, 1.2)
            corners = [(u + r.uniform(-0.1, 0.1), v + r.uniform(-0.1, 0.1)) for _ in range(3)]
            out += [tuple(corners), (corners[1], corners[2], (u + 0.1, v))]
        return out + [((0.5, 0.5),) * 3]

    def test_pieces(self):
        for width, height in ((64, 64), (90, 33)):
            triangles = self.triangles(12)
            self.assertEqual(*self.both(lambda: tool.pieces(triangles, width, height)))

    def test_a_count_table_is_made_once_for_all_requests(self):
        pixels, taken = self.picture(32, 32), None
        mixes, members = [((0, 1.0),)], [{0}]
        taken = array('I', [0]) * len(pixels)
        with tempfile.TemporaryDirectory() as folder:
            log = Path(folder) / 'trace.txt'
            native.close()
            os.environ['RUT_LOADTIME_LOG'] = str(log)
            try:
                for _ in range(3):
                    self.assertTrue(tool._measured(pixels, taken, mixes, members)[0])
            finally:
                del os.environ['RUT_LOADTIME_LOG']
                native.close()
            self.assertEqual(log.read_text().count('count table made'), 1)

    def test_mixes_spreads_and_colors(self):
        width, height = 72, 50
        pixels, smooth = self.picture(width, height), self.picture(width, height)
        label = tool.pieces(self.triangles(5), width, height)
        shape = [[3, 4], [60, 9], [44, 45], [20, 30]]
        parts = [
            {'part': 'a', 'all': True},
            {'part': 'b', 'at': [[30, 20], [5, 40]], 'key': {'light': [20, 70], 'chroma': [5, 60], 'light_soft': 9}},
            {'part': 'c', 'boxes': [[-4, 5, 40, 20], [50, 40, 90, 90]], 'key': {'hue': [-40, 80], 'except': True}},
            {'part': 'b', 'shapes': [shape], 'not': {'boxes': [[20, 20, 9, 9]]}, 'key': {'saturation': [0.1, 1.5]}},
            {'part': 'd', 'all': True, 'gloss': [0.2, 0.6], 'key': {'hue': [90, 300], 'hue_soft': 70}},
            {'part': 'e', 'all': True, 'shine_key': {'light': [10, 60]}, 'gloss': [0.4, 1], 'gloss_soft': 0.3},
        ]
        dull, soft = (self.picture(36, 25), 36, 25), (self.picture(144, 20), 144, 20)

        def shares():
            taken, mixes = tool._shares(parts, label, smooth, dull, soft, width, height)
            return taken, [mix for mix in mixes]

        (taken, mixes), reference = self.both(shares)
        self.assertEqual((taken, mixes), reference)
        self.assertGreater(len(mixes), 256)
        members = [{0}, {1, 3}, {2}, {4, 5}]

        def spreads():
            rows = tool._measured(pixels, taken, mixes, members)
            return [(s.levels, s.tones) for s in (tool.Spread(row) for row in rows if row)]

        made, reference = self.both(spreads)
        self.assertEqual(made, reference)
        self.assertGreater(len(made), 1)
        own, other = [tool.Spread(row) for row in tool._measured(pixels, taken, mixes, members) if row][:2]
        moves = [
            tool.Transfer(own, other, {}), None, tool.Transfer(other, tool.Paint((90, 20, 30), other, {}), {'detail': 0.4}),
            tool.Transfer(other, own, {'tone_only': True, 'dirt': 0.0}), None, tool.Transfer(own, other, {'light': 9}),
        ]
        made = native.apply(pixels, taken, mixes, moves)
        for at in range(0, len(pixels), 7):
            old = tool.to_lab(tool._split(pixels[at] & 0xFFFFFF))
            left, total = 1.0, [0.0] * 3
            for bit, w in mixes[taken[at]]:
                if moves[bit]:
                    left -= w
                    total = [t + w * n for t, n in zip(total, moves[bit](old))]
            color = tool._pack(tool.to_rgb([t + left * o for t, o in zip(total, old)]), pixels[at] >> 24)
            self.assertEqual(made[at], color if taken[at] else pixels[at])

    def test_swatches_of_several_places(self):
        places = [
            ({'boxes': [[0, 0, 30, 30]], 'key': {'light': [10, 90]}}, self.picture(40, 32), self.picture(40, 32), 40, 32),
            ({'all': True, 'at': [[1, 1]]}, self.picture(16, 24), None, 16, 24),
        ]
        color, shine = native.swatch(places, tool.QUANTILES)
        counts = tool.Counter()
        for (rule, pixels, _, width, height) in places:
            mask = tool.area_mask(rule, array('H', bytes(2 * width * height)), width, height)
            counts += tool._count(pixels, [
                on and tool.key_weight(rule.get('key'), tool.to_lab(tool._split(v & 0xFFFFFF))) for on, v in zip(mask, pixels)
            ])
        reference = tool.Spread(counts)
        self.assertEqual((color.levels, color.tones), (reference.levels, reference.tones))
        self.assertIsNotNone(shine)

    def test_files(self):
        for code, stride in ((b'DXT1', 8), (b'DXT5', 16), (98, 16)):
            for width, height in ((64, 32), (36, 20), (13, 7)):
                kind = code if isinstance(code, bytes) else b'DX10'
                mips = max(width, height).bit_length()
                head = bytearray(128)
                head[:4] = b'DDS '
                struct.pack_into('<II', head, 12, height, width)
                struct.pack_into('<I', head, 28, mips)
                head[84:88] = kind
                if kind == b'DX10':
                    head += struct.pack('<5I', code, 3, 0, 1, 0)
                size = sum((max(1, width >> m) + 3) // 4 * ((max(1, height >> m) + 3) // 4) * stride for m in range(mips))
                with tempfile.TemporaryDirectory() as folder:
                    source = Path(folder) / 'a.dds'
                    source.write_bytes(head + self.random.randbytes(size))
                    texture, before = tool.Dds(source), self.picture(width, height)
                    after = array('I', before)
                    fresh = self.picture(width, height)
                    for i in range(len(after)):
                        if i % width > width // 3:
                            after[i] = fresh[i]
                    made = self.both(lambda: (tool.write_texture(texture, before, after, Path(folder) / 'b.dds'),
                                              (Path(folder) / 'b.dds').read_bytes()))
                    self.assertEqual(*made, (code, width, height))
                    self.assertEqual(*self.both(texture.pixels))

    def test_a_request_the_host_refuses_is_done_by_python(self):
        with self.assertRaises(IndexError):
            tool._shares([{'at': [[99, 99]]}], array('H', bytes(32)), array('I', bytes(64)), None, None, 4, 4)
        self.assertIsNotNone(native.blur(array('I', [0]), 1, 1, 1))


if __name__ == '__main__':
    unittest.main()

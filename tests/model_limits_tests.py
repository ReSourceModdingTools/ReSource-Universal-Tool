"""Model porting takes only the limits the format or the engine has, on made up data."""

import ast
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'foundation/scripts')]
import port_models  # noqa: E402
from port_materials import parse_vmt  # noqa: E402
from port_vmt_visual_math import ALL_SINKS, shader_defines  # noqa: E402
from resource_model.animations import AnimationError, _compressed_ik_sample_count  # noqa: E402
from resource_model.collision import CollisionError, parse_source53_collision  # noqa: E402


def model(includes=(), *, bones=2, bone_name=b'root', declared_includes=None):
    """A Titanfall 2 model with bones in 1 chain, and the models it includes."""
    out = bytearray(408)
    struct.pack_into('<4si', out, 0, b'IDST', 53)
    struct.pack_into('<2i', out, 160, bones, len(out))
    table = len(out)
    out += bytes(244 * bones)
    for i in range(bones):
        at = table + 244 * i
        struct.pack_into('<2i', out, at, len(out) - at, i - 1)
        out += bone_name + (str(i).encode() if i else b'') + b'\0'
    rows = len(out)
    struct.pack_into('<2i', out, 340, len(includes) if declared_includes is None else declared_includes, rows)
    out += bytes(8 * len(includes))
    for i, route in enumerate(includes):
        at = rows + 8 * i
        struct.pack_into('<i', out, at + 4, len(out) - at)
        out += route.encode() + b'\0'
    struct.pack_into('<2i', out, 184, 0, 408)
    struct.pack_into('<2i', out, 192, 0, 408)
    struct.pack_into('<i', out, 80, len(out))
    return bytes(out)


class Includes(unittest.TestCase):
    def graph(self, files):
        with tempfile.TemporaryDirectory() as folder:
            models = Path(folder) / 'models'
            models.mkdir()
            for name, data in files.items():
                (models / name).write_bytes(data)
            return [Path(row['path']).name for row in port_models.included_model_graph(models / 'a0.mdl')]

    def test_a_long_chain(self):
        files = {f'a{i}.mdl': model([f'models/a{i + 1}.mdl']) for i in range(1500)}
        files['a1500.mdl'] = model()
        self.assertEqual(self.graph(files), [f'a{i}.mdl' for i in range(1, 1501)])

    def test_many_in_1_model(self):
        files = {f'a{i}.mdl': model() for i in range(1, 301)}
        files['a0.mdl'] = model([f'models/a{i}.mdl' for i in range(1, 301)])
        self.assertEqual(len(self.graph(files)), 300)

    def test_a_circle_is_still_refused(self):
        with self.assertRaisesRegex(ValueError, 'Cyclic'):
            self.graph({'a0.mdl': model(['models/a1.mdl']), 'a1.mdl': model(['models/a0.mdl'])})

    def test_a_damaged_count_is_measured_against_the_file(self):
        with self.assertRaisesRegex(ValueError, 'exceeds the asset bounds'):
            port_models._source_metadata(model(declared_includes=100))


class Bones(unittest.TestCase):
    def test_the_engine_holds_256(self):
        self.assertEqual(len(port_models._bone_names(model(bones=256), 244)), 256)
        with self.assertRaisesRegex(ValueError, 'bone count'):
            port_models._bone_names(model(bones=257), 244)

    def test_the_collision_of_a_titanfall_2_model_is_read_up_to_256(self):
        self.assertEqual(parse_source53_collision(model(bones=256)).sections, ())
        with self.assertRaisesRegex(CollisionError, '257 bones and the format holds 256'):
            parse_source53_collision(model(bones=257))

    def test_a_long_name(self):
        name = b'n' * 5000
        self.assertEqual(port_models._bone_names(model(bone_name=name), 244)[0], (name.decode(), -1))


class Samples(unittest.TestCase):
    def test_a_long_foot_lock(self):
        self.assertEqual(_compressed_ik_sample_count(2**24 + 1, 0, 0.0, 1.0), 2**24 + 1)

    def test_numbers_past_int32(self):
        with self.assertRaises(AnimationError):
            _compressed_ik_sample_count(2**24 + 1, 0, 0.0, 1024.0)


class Materials(unittest.TestCase):
    def test_deep_blocks(self):
        text = '"X" { ' + 'a { ' * 2000 + 'b 1 ' + '} ' * 2000 + 'c 2 }'
        self.assertEqual(parse_vmt(text)['values'], {'c': '2'})
        with self.assertRaisesRegex(ValueError, 'Unterminated'):
            parse_vmt('"X" { ' + 'a { ' * 2000)

    def test_a_long_proxy_program(self):
        steps = [('add', (float(i), 1.0)) for i in range(1000)]
        self.assertIn('proxyValue999', shader_defines({'instructions': steps, 'outputs': {next(iter(ALL_SINKS)): 999}}))

    def test_the_limit_reader_is_not_hidden_by_a_local(self):
        # A local of the same name makes every earlier call in the function fail, in branches few models reach.
        for file in (ROOT / 'modules/RePort/porting').rglob('*.py'):
            tree = ast.parse(file.read_text(encoding='utf-8'))
            if not any(isinstance(n, ast.ImportFrom) and any(a.name == 'limit' for a in n.names) for n in tree.body):
                continue
            for function in ast.walk(tree):
                if not isinstance(function, ast.FunctionDef):
                    continue
                inside = list(ast.walk(function))
                called = any(isinstance(n, ast.Call) and getattr(n.func, 'id', '') == 'limit' for n in inside)
                stored = any(isinstance(n, ast.Name) and n.id == 'limit' and isinstance(n.ctx, ast.Store) for n in inside)
                self.assertFalse(called and stored, f'{file.name}: {function.name}')


if __name__ == '__main__':
    unittest.main()

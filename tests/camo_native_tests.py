"""Camos the way of the game: a port with camos has the materials and skins of the source, whatever number of camos.

Usage: python tests/camo_native_tests.py
"""

import copy
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('foundation/scripts', 'modules/RePort/porting')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import port_packages  # noqa: E402,F401
import port_camos  # noqa: E402
import port_dedup  # noqa: E402
import porting_core  # noqa: E402
import studio_skins  # noqa: E402
from resource_model.identity import asset_guid  # noqa: E402

shader_slots = porting_core.shader_module('shader_slots')
container = sys.modules[shader_slots.chunks.__module__]
SOURCE = ('gun', 'gun_camo', 'grip', 'grip_camo', 'gun_paint', 'grip_paint')


def program(slot, dimension=4):
    """A pixel program that shows the texture of 1 slot, with its reflection."""
    code = [
        *(0x04001858 if dimension == 4 else 0x04004058, 0x00107000, slot, 0x5555),
        *(0x0300005A, 0x00106000, 0),
        *(0x02000068, 1),
        *(0x8B000045, 0x800000C2, 0x00155543, 0x001000F2, 0, 0x00004002, 0, 0, 0, 0, 0x00107E46, slot),
        *(0x0100003E,),
    ]
    code[9] = (code[9] & ~(127 << 24)) | 14 << 24
    code[-1:-1] = [0x00106000, 0]
    code = struct.pack(f'<{len(code) + 2}I', 0x50, len(code) + 2, *code)
    name = b'detailMap\0\0\0'
    reflection = struct.pack('<7I', 0, 0, 1, 28, 0xFFFF0500, 0, 0) + struct.pack('<8I', 60, 2, 5, dimension, 0xFFFFFFFF, slot, 1, 0) + name
    out = bytearray(b'DXBC' + bytes(16) + struct.pack('<5I', 1, 0, 2, 0, 0))
    for i, (tag, payload) in enumerate(((b'RDEF', reflection), (b'SHEX', code))):
        struct.pack_into('<I', out, 32 + 4 * i, len(out))
        out += tag + struct.pack('<I', len(payload)) + payload
    struct.pack_into('<I', out, 24, len(out))
    out[4:20] = container.retail_checksum(out)
    return bytes(out)


def shader_set(slot, dimension=4):
    stage = porting_core.shader_module('sknp_instancing').build_stage
    pixel, vertex = stage(0, [(program(slot, dimension), 0, 0), (0, 0, 0)]), stage(0, [(None, 0, 0)])
    start = 5 + 32
    header = struct.pack('<QQHHHBBII', 1, 2, 16, 0, 3, 60, 0, start, start + len(pixel))
    header += bytes(start - 5 - len(header))
    return b'MSW\x03\x01' + header + pixel + vertex


def studio():
    """2 parts, each with a plain, a camo and a painted material. Skins: none, camo, paint."""
    data = bytearray(0x100)
    data[:8] = b'IDST\x36\0\0\0'
    table = len(data)
    data += bytes(12)
    struct.pack_into(studio_skins.TEXTURE, data, table, 12, asset_guid('material/gun_sknp.rpak'))
    data += b'gun\0'
    types = len(data)
    data += b'\1\0\0\0'
    struct.pack_into('<III', data, studio_skins.TYPES, types, 1, table)
    struct.pack_into('<III', data, studio_skins.SKINS, 2, 0, len(data))
    struct.pack_into('<I', data, studio_skins.LENGTH, len(data))
    added = [(name, asset_guid(f'material/{name}_sknp.rpak'), 0) for name in SOURCE[1:]]
    data = bytearray(studio_skins.set_skins(data, added, [(0, 2), (1, 3), (4, 5)], ['camo', 'paint']))
    part = len(data)
    data += struct.pack('<4i', 0, 1, 1, studio_skins.PART) + bytes(studio_skins.MODEL + 2 * studio_skins.MESH)
    struct.pack_into('<2i', data, part + studio_skins.PART + 76, 2, studio_skins.MODEL)
    struct.pack_into('<i', data, part + studio_skins.PART + studio_skins.MODEL + studio_skins.MESH, 1)
    struct.pack_into('<2i', data, studio_skins.PARTS, 1, part)
    struct.pack_into('<I', data, studio_skins.LENGTH, len(data))
    return bytes(data)


class Port(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.top = Path(temp.name).resolve()

    def project(self, name, count, dimension=4):
        """The converted parts of 1 model, and the list of the source with this many camos."""
        root = self.top / name / 'assets'
        files, entries = {'mdl/gun.rmdl': studio(), 'texture/none.dds': b'grey'}, [('mdl_', 'mdl/gun.rmdl'), ('txtr', 'texture/none.rpak')]
        for slot in (8, 14):
            files[f'shaderset/{slot}.msw'] = shader_set(slot, dimension)
            entries.append(('shds', f'shaderset/{slot}.rpak'))
        for i, base in enumerate(SOURCE):
            slot = 14 if base.startswith('grip') else 8  # the detail slot depends on the kind of shader
            for end, flag in (('', '0x56040020' if 'camo' in base else '0x56000020'), ('_colpass', '0x56040020' if 'camo' in base else '0x0')):
                route = f'material/{base}{end}_sknp.rpak'
                files[route.replace('.rpak', '.json')] = json.dumps({
                    'name': base + end, 'shaderType': 'sknp', 'glueFlags': flag, 'textureSlotCount': 16,
                    'shaderSet': f'0x{asset_guid(f"shaderset/{slot}.rpak"):016x}',
                    '$textures': {'0': f'0x{i + 1:x}', str(slot): f'0x{asset_guid("texture/none.rpak"):016x}'},
                    '$textureTypes': {'0': 'albedoTexture', str(slot): 'detailTexture'},
                    '$colpassMaterial': '0x0' if end else f'0x{asset_guid(route.replace("_sknp", "_colpass_sknp")):016x}',
                }).encode()
                entries.append(('matl', route))
        for place, data in files.items():
            (root / place).parent.mkdir(parents=True, exist_ok=True)
            (root / place).write_bytes(data)
        patterns = [f'models/camo_skins/pattern_{chr(110 - i)}' for i in range(count)]  # not in alphabetical order
        exports = self.top / (name + '_source')
        for i, pattern in enumerate(patterns):
            target = exports / f'texture/{pattern}.dds'
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(b'same pixels' if i < 2 else pattern.encode())
        (exports / 'camo_skins.json').write_text(json.dumps({'textures': patterns}))
        path = root.parent / 'build.json'
        path.write_text(json.dumps({'version': 8, 'assetsDir': str(root), 'files': [{'_type': t, '_path': p} for t, p in entries]}))
        return path, exports, patterns

    def port(self, name, count):
        project, exports, patterns = self.project(name, count)
        out = self.top / (name + '_out')
        out.mkdir()
        manifest, data = porting_core.merge_projects([project], out, name, link=True)
        self.report = port_camos.convert_graph(manifest, data, roots=[exports])
        self.assertEqual(self.report['status'], 'converted')
        return out, json.loads(manifest.read_text()), patterns

    @staticmethod
    def routes(data, kind):
        return sorted(e['_path'] for e in data['files'] if e['_type'] == kind)

    def test_the_number_of_camos_changes_no_material_shader_or_skin(self):
        one, five = self.port('one', 1), self.port('five', 5)
        for kind in ('matl', 'shds', 'mdl_'):
            self.assertEqual(self.routes(one[1], kind), self.routes(five[1], kind))
        self.assertEqual(self.routes(five[1], 'matl'), sorted(f'material/{n}{e}_sknp.rpak' for n in SOURCE for e in ('', '_colpass')))
        self.assertEqual((five[0] / 'assets/mdl/gun.rmdl').read_bytes(), studio())
        self.assertEqual(self.report['models'], [{'model': 'mdl/gun.rmdl', 'camoRows': [1]}])

    def test_every_camo_material_takes_its_camo_in_the_slot_of_the_game(self):
        out, data, _ = self.port('five', 5)
        for route in self.routes(data, 'matl'):
            made = json.loads((out / 'assets' / route.replace('.rpak', '.json')).read_text())
            source = json.loads((self.top / 'five/assets' / route.replace('.rpak', '.json')).read_text())
            self.assertEqual(made['glueFlags'], source['glueFlags'])
            slot = port_camos.camo_slot(source)
            if 'camo' in route:
                self.assertEqual(port_camos.camo_slot(made), 8)
                self.assertEqual(made['$textures'], {'0': source['$textures']['0'], '8': source['$textures'][str(slot)]})
                shader = next(e for e in data['files'] if e['_type'] == 'shds' and int(e.get('$guid') or hex(asset_guid(e['_path'])), 0) == int(made['shaderSet'], 0))
                textures = shader_slots.pixel_textures(out / 'assets' / shader['_path'].replace('.rpak', '.msw'))
                self.assertEqual(textures, {8: ('detailMap', True)})
            else:
                self.assertEqual(made, source)
        port_camos.check(data['files'], data['assetsDir'])

    def test_the_list_has_every_pattern_in_the_order_of_the_source(self):
        out, data, patterns = self.port('five', 5)
        self.assertEqual(self.routes(data, 'txls'), ['texture_list/camo_skins/five.rpak'])
        rows = json.loads((out / 'assets/texture_list/camo_skins/five.json').read_text())['textures']
        self.assertEqual([row['name'] for row in rows], patterns)
        self.assertEqual([int(row['guid'], 0) for row in rows], [asset_guid(f'texture/{name}.rpak') for name in patterns])
        self.assertEqual(json.loads((out / 'camo-conversion.json').read_text())['patterns'], patterns)
        # Not even 2 patterns with the same pixels become 1.
        kept, _ = port_dedup.deduplicate_assets([{k: v for k, v in e.items() if k != '$guid' or e['_type'] != 'txtr'} for e in data['files']], out / 'assets')
        self.assertEqual(self.routes({'files': kept}, 'txtr'), sorted(['texture/none.rpak', *(f'texture/{n}.rpak' for n in patterns)]))

    def test_a_script_names_every_camo_the_way_the_list_does(self):
        """Whatever a game's camo table writes, the numbers of its scripts lead to the names in the list of the package."""
        out, _, patterns = self.port('five', 5)
        listed = [name for name, _ in port_camos.list_patterns(out / 'assets/texture_list/camo_skins/five.json')]
        table = self.top / 'camo_skins.csv'
        for write in (lambda name: name, lambda name: name.rsplit('/', 1)[1], lambda name: f'texture/{name}.rpak'):
            table.write_text('texture,category\n' + ''.join(f'{write(name)},0\n' for name in patterns) + 'asset,int\n')
            self.assertEqual(port_camos.menu_patterns(table), listed)

    def test_a_merge_has_1_list_under_its_own_name(self):
        outs = [self.port(name, count)[0] for name, count in (('one', 1), ('five', 5))]
        done = self.top / 'done'
        done.mkdir()
        _, data = porting_core.merge_projects([out / 'build.json' for out in outs], done, 'Package', link=True)
        self.assertEqual(self.routes(data, 'txls'), ['texture_list/camo_skins/package.rpak'])
        self.assertEqual([p.name for p in (done / 'assets/texture_list/camo_skins').iterdir()], ['package.json'])
        report = json.loads((done / 'camo-conversion.json').read_text())
        self.assertEqual((len(report['patterns']), report['models']), (5, [{'model': 'mdl/gun.rmdl', 'camoRows': [1]}]))
        port_camos.check(data['files'], data['assetsDir'])

    def test_a_texture_is_named_by_its_route_or_its_number(self):
        for value, there in (('texture/resource_shared/26.rpak', True), ('0x26', True), (38, True), ('0x0', False), (0, False), (None, False)):
            self.assertEqual(port_camos.has_texture({'$textures': {'8': value}}, 8), there, value)
        self.assertFalse(port_camos.has_texture({}, 8))

    def test_a_package_with_a_wrong_camo_is_refused(self):
        out, data, _ = self.port('five', 5)
        with self.assertRaisesRegex(ValueError, 'is not in the package'):
            port_camos.check([e for e in data['files'] if 'pattern_n' not in e['_path']], data['assetsDir'])
        (out / 'assets/shaderset/8.msw').unlink()
        (out / 'assets/shaderset/8.msw').write_bytes(shader_set(8, 5))  # a texture array
        with self.assertRaisesRegex(ValueError, 'not a plain texture'):
            port_camos.check(data['files'], data['assetsDir'])

    def test_a_source_without_a_list_still_ports(self):
        project, _, _ = self.project('one', 1)
        out = self.top / 'out'
        out.mkdir()
        manifest, data = porting_core.merge_projects([project], out, 'one', link=True)
        before = copy.deepcopy(data)
        report = port_camos.convert_graph(manifest, data)
        self.assertIn('not included', report['warning'])
        self.assertEqual(data, before)


if __name__ == '__main__':
    unittest.main()

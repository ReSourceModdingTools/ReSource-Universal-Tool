"""A mod from a camo design: 1 list and 1 texture per own pattern, 1 skin more for a masked model, and no material per camo.

Usage: python tests/camo_mod_tests.py
"""

import json
from pathlib import Path
import struct
import subprocess
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import camo_native_tests as native  # noqa: E402  finds the porter and has a model with materials and shaders

import camo_mod  # noqa: E402
import port_camos  # noqa: E402
import studio_skins  # noqa: E402
from resource_model.identity import asset_guid  # noqa: E402

GUN, GRIP = 'material/gun_sknp.rpak', 'material/grip_sknp.rpak'


def picture(colour):
    """4 x 4 pixels as an RGBA8 DDS."""
    head = struct.pack('<7I44x', 124, 0x100F, 4, 4, 16, 0, 0) + struct.pack('<8I', 32, 0x41, 0, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000)
    return b'DDS ' + head + struct.pack('<5I', 0x1000, 0, 0, 0, 0) + bytes([colour, 0, 0, 255]) * 16


class Loose:
    """ReSearch over a folder of exported files."""

    def __init__(self, entries, assets):
        self.entries, self.assets = entries, Path(assets)

    def listed(self, packages):
        return [{'type': kind, 'name': route, 'guid': f'0x{asset_guid(route):016x}'} for kind, route in self.entries]

    def _json(self, args):
        out = Path(args[args.index('--out') + 1])
        wanted = {int(args[i + 1], 16) for i, arg in enumerate(args) if arg == '--guid'}
        for _, route in self.entries:
            if asset_guid(route) in wanted:
                for file in (self.assets / route).parent.glob(Path(route).stem + '.*'):
                    place = out / Path(route).with_suffix(file.suffix)
                    place.parent.mkdir(parents=True, exist_ok=True)
                    place.write_bytes(file.read_bytes())


class CamoMod(native.Port):
    def setUp(self):
        super().setUp()
        path, _, _ = self.project('game', 1)
        data = json.loads(path.read_text())
        self.tools = Loose([(e['_type'], e['_path']) for e in data['files']], data['assetsDir'])
        for i in range(3):
            (self.top / f'{i}.dds').write_bytes(picture(i))

    def design(self, count=0, worn=()):
        path = self.top / 'design.json'
        path.write_text(json.dumps({'schema': camo_mod.SCHEMA, 'id': 'test.camos', 'name': 'Camos', 'worn': list(worn),
                                    'patterns': [{'name': f'Camo {i}', 'file': f'{i}.dds'} for i in range(count)]}))
        return path

    def make(self, *args):
        work = self.top / f'work{len(list(self.top.iterdir()))}'
        path = self.design(*args)
        manifest, worn, report = camo_mod.project(camo_mod.read_design(path), self.top, work, camo_mod.Library(['pak'], work / 'source', self.tools))
        return work / 'assets', json.loads(manifest.read_text())['files'] if manifest else [], worn, report

    def test_own_patterns_become_1_list_in_their_order(self):
        assets, files, _, report = self.make(3)
        self.assertEqual([e['_type'] for e in files if e['_type'] != 'txtr'], ['txls'])
        rows = port_camos.list_patterns(assets / 'texture_list/camo_skins/test_camos.json')
        self.assertEqual([name for name, _ in rows], [f'camos/test_camos/camo_{i}' for i in range(3)])
        self.assertEqual({e['$guid'] for e in files if e['_type'] == 'txtr'}, {guid for _, guid in rows})
        self.assertEqual(report['patterns'], [name for name, _ in rows])

    def test_the_command_finds_its_modules_by_itself(self):
        """In this process the porter has opened all folders already; the command starts without them."""
        path = self.design(1)
        top = Path(__file__).resolve().parents[1]
        code = ('import sys; sys.path[:0] = [%r, %r]; import rut_paths, camo_mod, json; from pathlib import Path; camo_mod._porting(); '
                'print(len(camo_mod.own_patterns(json.loads(Path(%r).read_text()), %r)))'
                % (str(top / 'foundation/scripts'), str(top / 'modules/ReDesign/scripts'), str(path), str(self.top)))
        done = subprocess.run([sys.executable, '-c', code], capture_output=True, text=True)
        self.assertEqual('1', done.stdout.strip(), done.stderr)

    def test_a_model_with_a_camo_skin_is_worn_as_it_is(self):
        _, files, worn, _ = self.make(0, [{'model': 'mdl/gun.rmdl', 'camo': 'texture/models/camo_skins/Red.rpak'}])
        self.assertEqual(files, [])
        self.assertEqual(worn, {'mdl/gun.rmdl': (1, 'models/camo_skins/red')})

    def test_a_mask_gives_the_model_1_skin_whatever_the_number_of_camos(self):
        mask = [f'0x{asset_guid(route):016x}' for route in (GUN, GRIP)]
        made = [self.make(count, [{'model': 'mdl/gun.rmdl', 'camo': 'Camo 0', 'mask': mask}]) for count in (1, 3)]
        for assets, files, worn, _ in made:
            self.assertEqual(sorted(e['_path'] for e in files if e['_type'] == 'matl'),
                             sorted(f'material/{base}{end}_camo_sknp.rpak' for base in ('gun', 'grip') for end in ('', '_colpass')))
            self.assertEqual(worn, {'mdl/gun.rmdl': (3, 'camos/test_camos/camo_0')})
            studio = (assets / 'mdl/gun.rmdl').read_bytes()
            before = native.studio()
            self.assertEqual(studio_skins.skins(studio)[:3], studio_skins.skins(before))
            self.assertEqual(studio_skins.skin_names(studio), ['', 'camo', 'paint', 'camo_2'])
            listed = studio_skins.textures(studio)
            self.assertEqual([listed[i][1] for i in studio_skins.skins(studio)[3]],
                             [asset_guid('material/gun_camo_sknp.rpak'), asset_guid('material/grip_camo_sknp.rpak')])
            for base in ('gun', 'grip'):  # the grip's shader has its detail texture in slot 14
                data = json.loads((assets / f'material/{base}_camo_sknp.json').read_text())
                self.assertEqual(port_camos.camo_slot(data), port_camos.SLOT)
                self.assertTrue(int(data['glueFlags'], 16) & port_camos.FLAG)
                self.assertEqual(int(data['$colpassMaterial'], 16), asset_guid(f'material/{base}_colpass_camo_sknp.rpak'))
            self.assertEqual(sum(e['_type'] == 'shds' for e in files), 1)  # only the one that was made

    def test_a_shader_without_a_detail_texture_is_refused_by_name(self):
        mask = [f'0x{asset_guid(GUN):016x}']
        (self.tools.assets / 'shaderset/8.msw').write_bytes(native.shader_set(8, 5))
        with self.assertRaisesRegex(ValueError, 'gun_sknp: the shader has no detail texture'):
            self.make(1, [{'model': 'mdl/gun.rmdl', 'camo': 'Camo 0', 'mask': mask}])

    def test_names_that_make_the_same_file_and_wrong_pictures_are_refused(self):
        path = self.design(2)
        data = json.loads(path.read_text())
        data['patterns'][1]['name'] = 'camo-0'
        with self.assertRaisesRegex(ValueError, 'differ more'):
            camo_mod.own_patterns(data, self.top)
        (self.top / '0.dds').write_bytes(b'png')
        with self.assertRaisesRegex(ValueError, 'not a DDS'):
            camo_mod.own_patterns(json.loads(path.read_text()), self.top)

    def test_the_script_asks_for_every_number_by_name(self):
        text = camo_mod.worn_script('test.camos', {'mdl/gun.rmdl': (3, 'camos/a'), 'mdl/man.rmdl': (1, 'camos/b')}, ['npc_soldier'])
        self.assertIn('global function CodeCallback_test_camos_ModInit', text)
        self.assertIn('file.skins[ "mdl/man.rmdl" ] <- 1', text)
        self.assertEqual(text.count('RePaintCompanion_GetCamoIndex( camo )'), 2)
        self.assertIn('AddSpawnCallback( "npc_soldier", test_camos_Body )', text)
        self.assertNotIn('local ', text)
        self.assertEqual(text.count('{'), text.count('}'))

    def test_another_folder_is_never_replaced(self):
        out = self.top / 'mod'
        out.mkdir()
        (out / 'mine.txt').write_text('mine')
        with self.assertRaisesRegex(ValueError, 'other files'):
            camo_mod.build_mod(self.design(1), out)
        self.assertEqual((out / 'mine.txt').read_text(), 'mine')

    def older(self, **fields):
        out = self.top / 'mod'
        out.mkdir()
        (out / camo_mod.REPORT).write_text('{}')
        (out / 'mod.vdf').write_text(camo_mod.mod_files.mod_vdf(
            {'name': 'Camos', 'id': 'test.camos', 'description': 'Camos', 'version': '1.0.0', 'author': 'Unknown', **fields}))
        (out / 'old.txt').write_text('old')
        return out

    def build(self, out, project):
        with mock.patch.object(camo_mod, 'project', project), mock.patch.object(camo_mod, 'Library'):
            return camo_mod.build_mod(self.design(1), out)

    def test_the_mod_of_another_author_is_never_replaced(self):
        out = self.older(author='A "friend"')
        with self.assertRaisesRegex(ValueError, 'of A "friend"'):
            self.build(out, None)
        self.assertEqual((out / 'old.txt').read_text(), 'old')

    def test_the_same_mod_is_replaced_only_by_a_finished_one(self):
        out = self.older()

        def fails(*_):
            raise ValueError('no picture')

        with self.assertRaisesRegex(ValueError, 'no picture'):
            self.build(out, fails)
        self.assertEqual((out / 'old.txt').read_text(), 'old')
        self.build(out, lambda *_: (None, {}, {}))
        self.assertFalse((out / 'old.txt').exists())
        self.assertTrue((out / 'mod.vdf').is_file())
        self.assertEqual([p.name for p in self.top.iterdir() if p.name.startswith('mod')], ['mod'])


# The tests of the base class run in their own file.
for _name in [n for n in dir(native.Port) if n.startswith('test_')]:
    setattr(CamoMod, _name, None)
del _name

if __name__ == '__main__':
    unittest.main(defaultTest='CamoMod')

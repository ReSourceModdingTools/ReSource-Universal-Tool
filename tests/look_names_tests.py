"""The names of recoloured and renamed materials come from the files of the source game, not from what RUT writes."""
import json, sys, tempfile, unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('tests', 'foundation/scripts', 'modules/RePort/porting', 'app/scripts')]
import kept_work_tests as kept
import material_identity
import texture_recolor
from port_preflight import _Proof
from resource_model.source_identity import FILE, identities
from source_set import SourceSet


class LookNames(kept.Recolors):
    def setUp(self):
        super().setUp()
        self.rules = {'schema': texture_recolor.SCHEMA, 'models': [], **self.rules}

    def digest(self, change=None, color=0x8410):
        """The digest in the name of the red look, as a port sees it. change: what another RUT writes instead."""
        self.count += 1
        self.write(color)
        out, made = self.root / f'looks{self.count}', SourceSet(self.source, self.root / f'set{self.count}')
        real = texture_recolor.share

        def other(output, skins):
            for path in filter(Path.is_file, Path(output).rglob('*') if change else ()):
                path.write_bytes(change(path, path.read_bytes()))
            return real(output, skins)

        with mock.patch.object(texture_recolor, 'uv_triangles', return_value={'models/a': []}), \
                mock.patch.object(texture_recolor, 'share', side_effect=other):
            texture_recolor.recolor(self.source, self.rules, None, out)
        made.folder.mkdir(parents=True, exist_ok=True)
        made.lay_over(out, [], self.rules)
        path = next(made.folder.rglob('*a_red*.json'))
        self.assertTrue((made.folder / FILE).is_file())
        proof = _Proof({}, None)
        with mock.patch.object(_Proof, 'find', lambda _, root, ref, kind: next(made.folder.rglob(Path(ref).stem + '.dds'))):
            return proof.source_digest(path, made.folder)

    def test_other_bytes_of_a_later_rut_keep_the_name(self):
        named = self.digest()
        self.assertEqual(self.digest(lambda path, data: data + b'\n' if path.suffix == '.json' else data[:-1] + bytes([data[-1] ^ 1])), named)

    def test_another_source_or_look_is_another_name(self):
        named = self.digest()
        self.assertNotEqual(self.digest(color=0x1234), named)
        self.rules['variants']['red']['palette']['body']['color'] = [10, 200, 10]
        self.assertNotEqual(self.digest(), named)

    def test_a_file_changed_after_its_record_counts_as_it_is(self):
        path = self.root / 'materials/a.vmt'
        path.parent.mkdir()
        path.write_text('x')
        self.assertEqual(identities(self.root)(path, 'ab'), 'ab')


class Lookups(unittest.TestCase):
    """Converted materials are found by their route in the source game, whatever digest and shader family their name ends with."""

    def test_a_recolor_finds_a_converted_material(self):
        with tempfile.TemporaryDirectory() as home:
            folder = Path(home) / 'material/models/robots'
            folder.mkdir(parents=True)
            for name in ('body_12345678_sknp', 'body_12345678_rgdu', 'body_frame_float32_12345678_sknp', 'body_skn', 'body_corporate_12345678_sknp'):
                (folder / f'{name}.json').write_text('{}')
            found = [p.stem for p in texture_recolor.exported_materials(home, 'models/robots/body')]
            self.assertEqual(found, ['body_skn', 'body_12345678_rgdu', 'body_12345678_sknp', 'body_frame_float32_12345678_sknp'])

    def test_a_native_material_is_found_without_its_family(self):
        self.assertEqual(material_identity.source_name('material/decals/Scorch1_wld_68365827_rgdu.rpak'), 'material/decals/scorch1_wld')

    def test_a_look_is_named_by_what_it_changes(self):
        name = material_identity.look_name('robots/body_12345678', '_red', {'0': 'texture/a.rpak'})
        self.assertRegex(name, r'^robots/body_red_[0-9a-f]{8}$')
        self.assertEqual(material_identity.source_route(f'material/{name}_sknp.rpak'), 'material/robots/body_red_sknp.rpak')
        self.assertEqual(name, material_identity.look_name('robots/body_12345678', '_red', {'0': 'texture/a.rpak'}))
        self.assertNotEqual(name, material_identity.look_name('robots/body_12345678', '_red', {'0': 'texture/b.rpak'}))
        self.assertNotEqual(name, material_identity.look_name('robots/body_87654321', '_red', {'0': 'texture/a.rpak'}))
        self.assertRegex(material_identity.look_name('robots/body_12345678_colpass', '_red', {}), r'^robots/body_red_[0-9a-f]{8}_colpass$')


if __name__ == '__main__':
    unittest.main()

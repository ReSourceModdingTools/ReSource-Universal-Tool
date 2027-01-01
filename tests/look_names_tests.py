"""The names of recoloured and renamed materials come from the files of the source game, not from what RUT writes."""
import json, sys, tempfile, unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('tests', 'foundation/scripts', 'modules/RePort/porting', 'app/scripts')]
import kept_work_tests as kept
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


if __name__ == '__main__':
    unittest.main()

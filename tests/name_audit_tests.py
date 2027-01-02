import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / part) for part in ('foundation/scripts', 'modules/ReDeploy/scripts', 'modules/RePort/porting')]
import name_audit  # noqa: E402
import port_check  # noqa: E402


class NameAuditTests(unittest.TestCase):
    def test_every_name_in_plugin_data_has_its_source_model(self):
        """A name without a listed source model could never be made again."""
        lists = sorted((name_audit.rut_paths.ROOT / 'plugins').glob('*/profile/*.sources.json'))
        self.assertTrue(lists)
        for path in lists:
            row = json.loads(path.read_text(encoding='utf-8'))
            stems = {Path(model).stem for models in row['models'].values() for model in models}
            text = (path.parent / row['file']).read_text(encoding='utf-8')
            self.assertEqual(set(name_audit.re.findall(r'mdl/ports/([^/"]+)_[0-9a-f]{8}/', text)) - stems, set())

    def test_written_names_come_from_the_source_model(self):
        with tempfile.TemporaryDirectory() as folder:
            place = Path(folder, 'plugins/any/profile')
            place.mkdir(parents=True)
            (place / 'x.sources.json').write_text('{"file": "x.json", "models": {"game": ["models/a/b.mdl"]}}', encoding='utf-8')
            (place / 'x.json').write_text('// note\n{"model": "mdl/ports/b_00000000/b.rmdl"}', encoding='utf-8')
            names = mock.Mock(ported={('game', 'models/a/b.mdl'): 'mdl/ports/b_12345678/b.rmdl'}, problems=[])
            with mock.patch.object(name_audit, 'Names', return_value=names), mock.patch.object(name_audit, 'source_games', return_value=[]):
                self.assertEqual(len(name_audit.written_names(write=True, root=folder)[0]), 1)
                self.assertEqual(name_audit.written_names(root=folder)[0], [])
            self.assertEqual((place / 'x.json').read_text(encoding='utf-8'), '// note\n{"model": "mdl/ports/b_12345678/b.rmdl"}')

    def test_the_key_of_a_table_row_is_not_an_asset_that_is_needed(self):
        with mock.patch.object(name_audit.lacking, 'named', lambda route, text: text):
            self.assertEqual(name_audit.asked('a.nut', 't[ $"rui/a" ] <- $"rui/b"'), 't[] <- $"rui/b"')
            self.assertEqual(name_audit.asked('a.nut', 'x = t[ $"rui/a" ]'), 'x = t[ $"rui/a" ]')

    def test_a_name_is_missing_only_when_nothing_has_it(self):
        with tempfile.TemporaryDirectory() as folder:
            game, mod = Path(folder, 'game'), Path(folder, 'mod')
            (mod / 'scripts/vscripts').mkdir(parents=True)
            (game / 'platform/scripts/weapons').mkdir(parents=True)
            (game / 'platform/scripts/weapons/mp_weapon_x.txt').write_text('')
            (mod / 'scripts/vscripts/a.nut').write_text('case $"ui/old.rpak": return $"ui/new.rpak"\nf( $"ui/old.rpak", $"mp_weapon_x", $"mdl/a.rmdl", $"mdl/b.rmdl", $"mdl/c.rmdl" )')
            guid = name_audit.tf2port.name_guid
            stock = [{'type': 'mdl_', 'guid': guid('mdl/b.rmdl'), 'name': 'mdl/b.rmdl', 'package': str(game / 'paks/Win64/some_map.rpak')}]
            own = [{'type': t, 'guid': guid(n), 'name': n, 'package': str(mod / 'x.rpak')} for t, n in (('ui', 'ui/new.rpak'), ('mdl_', 'mdl/c.rmdl'))]
            installed = mock.Mock(game=game, stock=stock, assets=own, paks={str(mod / 'x.rpak'): 'm'}, mods=[{'id': 'm', 'path': str(mod)}], unread=[])
            found = name_audit.audit_references(None, installed, Path(folder), everywhere=True)
            self.assertEqual([(row['name'], row.get('only_in')) for row in found], [('mdl/a.rmdl', None), ('mdl/b.rmdl', ['some_map.rpak'])])
            self.assertEqual([row['name'] for row in name_audit.audit_references(None, installed, Path(folder))], ['mdl/a.rmdl'])

    def test_built_mods_are_found_below_a_folder(self):
        with tempfile.TemporaryDirectory() as folder:
            for home in ('a/output', 'b/c/output'):
                Path(folder, home, 'mods/One').mkdir(parents=True)
            self.assertEqual([p.relative_to(folder).as_posix() for p in port_check.mod_homes(Path(folder), 'mods')], ['a/output', 'b/c/output'])


if __name__ == '__main__':
    unittest.main()

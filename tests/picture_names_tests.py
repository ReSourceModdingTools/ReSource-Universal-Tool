"""Every picture that a mod uses is held by a mod or by the game, or the check names it with its file and line."""

from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
import unittest.mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/ReInterface/rui'), str(ROOT / 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import picture_names  # noqa: E402


class PictureNames(unittest.TestCase):
    def test_reads_names_of_a_script_and_of_a_settings_file(self):
        script = '// $"rui/a/off"\nfoo( $"rui/a/b" )\nbar( "rui/a/" + name )\nprint( "see rui/x" )\n'
        self.assertEqual(picture_names.names_in('x.nut', script), [('rui/a/b', 2, 'asset'), ('rui/a/', 3, 'parts'), ('see rui/x', 4, 'text')])
        self.assertEqual(picture_names.names_in('x.res', '{\n\timage "vgui/hud/a"\n}'), [('vgui/hud/a', 2, 'value')])

    def check(self, files, held=('rui/hud/there', 'my_mod/rui/hud/moved'), materials=('material/vgui/hud/there_rgdu.rpak',)):
        with tempfile.TemporaryDirectory() as folder:
            mod = Path(folder) / 'mods/A'
            for name, text in files.items():
                (mod / name).parent.mkdir(parents=True, exist_ok=True)
                (mod / name).write_text(text, encoding='utf-8', newline='\n')
            rows = [{'type': 'matl', 'name': name, 'package': 'common.rpak', 'guid': None} for name in materials]
            there = SimpleNamespace(mods=[{'id': 'A', 'path': mod}], stock=rows, assets=[], paks={}, unread=[], game=folder)
            pictures = SimpleNamespace(named=set(held), of=lambda name: ['common.rpak'] if name in held else [])
            with unittest.mock.patch.object(picture_names.port_check, 'Installed', return_value=there), \
                    unittest.mock.patch.object(picture_names.package_listings, 'opened', return_value=['common.rpak']), \
                    unittest.mock.patch.object(picture_names, 'Pictures', return_value=pictures):
                return picture_names.check(folder, tools=SimpleNamespace(host=None))

    def test_names_what_is_missing_with_its_line(self):
        report = self.check({'scripts/a.nut': 'foo( $"rui/hud/there" )\nfoo( $"rui/hud/gone" )\n', 'b.res': '{\n\timage "vgui/hud/there"\n\timage "vgui/hud/gone"\n}\n'})
        self.assertEqual([(row['name'], row['used']) for row in report['missing']], [('rui/hud/gone', ['scripts/a.nut:2']), ('vgui/hud/gone', ['b.res:3'])])
        self.assertFalse(report['ok'])

    def test_a_table_of_the_mod_is_no_fault_and_a_settings_line_without_it_is(self):
        table = self.check({'scripts/a.nut': 't[$"rui/hud/moved"] <- $"my_mod/rui/hud/moved"\n'})
        self.assertEqual((table['missing'], len(table['renamed'])), ([], 1))
        line = self.check({'a.txt': '"icon" "rui/hud/there"\n"icon" "rui/hud/moved"\n'})
        self.assertEqual([(row['name'], row['there_as']) for row in line['missing']], [('rui/hud/moved', 'my_mod/rui/hud/moved')])

    def test_other_texts_are_not_pictures(self):
        report = self.check({'scripts/a.nut': 'foo( $"mdl/a/b.rmdl" )\nprint( "vgui/" )\nprint( "50/50" )\n', 'b.txt': '"name" "G\u00fcter/x"\n'})
        self.assertEqual((report['missing'], report['ok']), ([], True))


if __name__ == '__main__':
    unittest.main()

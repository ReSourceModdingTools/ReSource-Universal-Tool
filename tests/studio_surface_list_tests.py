"""Collision surfaces go from game to game by name. Compile looks up the number. Needs a built remdl.exe."""

import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
from studio_break_tests import ROOT, box, only, remdl  # noqa: E402

sys.path.insert(0, str(ROOT / 'app/scripts'))
import universal_worker  # noqa: E402

universal_worker.configure_paths()
import universal_studio_source  # noqa: E402
import universal_studio_surfaces  # noqa: E402

SEASON_3 = '''// comment
default: { id: 0  density: 2000 }
"Metal" { id: 3, base: "default" /* a block { */ sound: { step: "a:b//c" } }
wood: { id: 14 }
'''
QC = ('$modelname "test/box.mdl"\n$staticprop\n$cdmaterials "test"\n$body "body" "box.smd"\n'
      '$sequence "idle" "box.smd"\n')
OPTION = '--surface-list'


def write_list(folder, text, name='surfaces.rson'):
    """A game folder with 1 surface file; returns its list."""
    scripts = folder / 'scripts'
    scripts.mkdir(parents=True)
    (scripts / name).write_text(text, encoding='utf-8')
    listed = scripts / 'surfaceproperties_manifest.txt'
    listed.write_text(f'surfaceproperties_manifest\n{{\n"file" "scripts/{name}"\n}}\n', encoding='utf-8')
    return listed


class SurfaceList(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)
        self.listed = write_list(self.folder / 'season3', SEASON_3)
        (self.folder / 'box.smd').write_text(box(), encoding='utf-8', newline='\n')

    def compile(self, collision, *options, target='apex-s3'):
        qc = self.folder / 'box.qc'
        qc.write_text(QC + collision, encoding='utf-8', newline='\n')
        out = Path(tempfile.mkdtemp(dir=self.folder))
        return remdl('compile', '--target', target, '--out', out, *options, qc), out

    def surfaces(self, out):
        result = remdl('bvh-inspect', only(out, '.rmdl'))
        self.assertEqual(result.returncode, 0, result.stderr)
        return [(row['name'], row['id']) for row in json.loads(result.stdout)['native']['surfaces']]

    def smd(self, number, name):
        return f'$apexbvh "box.smd" {{\n$surface {number}\n$surfacename "{name}"\n}}\n'

    def test_name_decides_the_number(self):
        for name, number, want in (('METAL', 0, 3), ('metal', 9, 3), ('wood', 14, 14), ('default', 0, 0)):
            with self.subTest(name=name, number=number):
                result, out = self.compile(self.smd(number, name), OPTION, self.listed)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(self.surfaces(out), [(name, want)])
                self.assertEqual('The file has' in result.stdout, number not in (0, want))

    def test_number_without_a_name_stays(self):
        for number, told in ((3, False), (77, True)):
            result, out = self.compile(self.smd(number, ''), OPTION, self.listed)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(self.surfaces(out), [('', number)])
            self.assertEqual('is not in the list of Season 3' in result.stdout, told)

    def test_without_a_list_it_compiles_and_says_so(self):
        result, out = self.compile(self.smd(9, 'wood'))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.surfaces(out), [('wood', 9)])
        self.assertIn('wood 9', result.stdout)
        self.assertIn(OPTION, result.stdout)

    def document(self, rows):
        """The collision of a box as a native document whose surfaces are these."""
        result, out = self.compile(self.smd(0, ''), OPTION, self.listed)
        self.assertEqual(result.returncode, 0, result.stderr)
        document = json.loads(remdl('bvh-inspect', only(out, '.rmdl')).stdout)
        document['native']['surfaces'] = [dict(flags=0, id=0, contents=0, name='') | row for row in rows]
        (self.folder / 'box.bvh.json').write_text(json.dumps(document), encoding='utf-8')
        return '$apexbvh "box.bvh.json"\n'

    def test_missing_name_uses_what_it_is_based_on(self):
        collision = self.document(
            [dict(name='foil', bases=['tin', 'metal']), dict(name='goo', id=5), dict(name='Wood', bases=['metal'])]
        )
        result, out = self.compile(collision, OPTION, self.listed)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.surfaces(out), [('Metal', 3), ('default', 0), ('Wood', 14)])
        self.assertIn('no surface foil. Metal, which it is based on', result.stdout)
        self.assertIn('no surface goo. default is used', result.stdout)
        self.assertNotIn('surface Wood', result.stdout)

    def test_list_that_is_none_is_an_error(self):
        source = write_list(self.folder / 'source', '"metal"\n{\n"density" "1"\n}\n', 'surfaces.txt')
        result, _ = self.compile(self.smd(0, 'metal'), OPTION, source)
        self.assertEqual(result.returncode, 1)
        self.assertIn('has no number', result.stderr)

    def test_decompiled_files_get_names_and_bases(self):
        model = self.folder / 'titanfall/models/box.mdl'
        write_list(self.folder / 'titanfall', '"tin"\n{\n"base" "Metal"\n}\n"Metal"\n{\n"density" "1"\n}\n'
                   '"foil"\n{\n"base" "tin"\n}\n"ring"\n{\n"base" "ring"\n}\n', 'surfaces.txt')
        numbers, bases = universal_studio_source._surfaces(model, 'titanfall2')
        self.assertEqual(numbers, {0: 'tin', 1: 'Metal', 2: 'foil', 3: 'ring'})
        self.assertEqual(bases, {'tin': ['metal'], 'foil': ['tin', 'metal'], 'ring': []})
        self.document([dict(id=2), dict(id=8), dict(name='Foil', id=4)])
        path = self.folder / 'box.bvh.json'
        path.write_text(path.read_text('utf-8').replace('"groups": [', '"groups":  ['), encoding='utf-8')
        self.assertEqual(universal_studio_source._named_surfaces(self.folder, set(), numbers, bases), [8])
        text = path.read_text('utf-8')
        self.assertIn('"groups":  [', text)
        rows = json.loads(text)['native']['surfaces']
        self.assertEqual([(row['name'], row['id'], row.get('bases')) for row in rows],
                         [('foil', 0, ['tin', 'metal']), ('', 8, None), ('Foil', 0, ['tin', 'metal'])])

    def test_compile_for_season_3_gets_the_list_of_the_game(self):
        with mock.patch.object(universal_studio_surfaces, 'target_list', return_value=str(self.listed)):
            added = [OPTION, str(self.listed)]
            args = ['append', '--target', 'both', 'a.qc', '--', 'b.smd']
            self.assertEqual(universal_studio_surfaces.with_list(args), [*args[:4], *added, *args[4:]])
            for args in (['compile', '--target', 'tf2', 'a.qc'], ['decompile', 'a.mdl'],
                         ['compile', '--target', 'both', OPTION, 'own.txt', 'a.qc']):
                self.assertEqual(universal_studio_surfaces.with_list(args), args)
            # The result is made again when the list or a file it names changes.
            files = universal_studio_surfaces.inputs(['compile', '--target', 'both', 'a.qc'])
            self.assertEqual({path.name for path in files}, {'surfaceproperties_manifest.txt', 'surfaces.rson'})


if __name__ == '__main__':
    unittest.main()

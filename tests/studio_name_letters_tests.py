"""Names of any letters go through compile and decompile; paths the game cannot open are refused by name.
Needs a built remdl.exe."""

from pathlib import Path
import json
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from studio_bone_order_tests import names_in_order  # noqa: E402
from studio_break_tests import box, only, REMDL  # noqa: E402

BONES = ['root', 'Кость', 'Écran', 'écran_b', '骨', 'zed']
LONG_BODY = 'тело' * 20
QC = """$modelname "{model}"
$cdmaterials "test"
$bodygroup "группа" {{ studio "box.smd" }}
$attachment "крепёж" "Кость" 0 0 1 rotate 0 0 0
$poseparameter "наклон" -45 45
$sequence "покой" {{ "box.smd" activity "ACT_ПОКОЙ" 1 {{ event "СОБЫТИЕ" 0 "текст é 骨" }} }}
"""


def run(*args):
    return subprocess.run([str(REMDL), *map(str, args)], capture_output=True, encoding='utf-8', timeout=300)


@unittest.skipUnless(REMDL.is_file(), 'remdl.exe is not built')
class NameLetters(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)

    def write(self, model='test/box.mdl', material=None):
        nodes = ''.join(f'{i} "{name}" {i - 1}\n' for i, name in enumerate(BONES))
        pose = ''.join(f'{i} 0 0 0 0 0 0\n' for i in range(len(BONES)))
        mesh = box().replace('0 "root" -1\n', nodes).replace('time 0\n0 0 0 0 0 0 0\n', 'time 0\n' + pose)
        if material:
            head, triangles = mesh.split('triangles\n')
            old = triangles.split('\n', 1)[0]
            mesh = head + 'triangles\n' + triangles.replace(old + '\n', material + '\n')
        (self.folder / 'box.smd').write_text(mesh, encoding='utf-8', newline='\n')
        text = QC.format(model=model) + ''.join(f'$bonemerge "{name}"\n' for name in BONES)
        (self.folder / 'box.qc').write_text(text, encoding='utf-8', newline='\n')

    def test_round_trip(self):
        self.write()
        for target, suffix, order, bone_bytes in (('tf2', '.mdl', 0x160, 244), ('apex-s3', '.rmdl', 0x164, 184)):
            with self.subTest(target=target):
                built, back = self.folder / target, self.folder / (target + '-back')
                result = run('compile', '--target', target, '--out', built, self.folder / 'box.qc')
                self.assertEqual(result.returncode, 0, result.stderr)
                model = only(built, suffix)
                names = names_in_order(model, order, bone_bytes)
                self.assertEqual(names, sorted((x.encode() for x in BONES), key=bytes.lower))
                result = run('decompile', '--out', back, model)
                self.assertEqual(result.returncode, 0, result.stderr)
                text = ''.join(p.read_text('utf-8') for p in back.rglob('*') if p.suffix in ('.qc', '.qci', '.smd'))
                rig = json.loads(next(back.rglob('*.native-rig.json')).read_text('utf-8'))
                self.assertEqual([x['Name'] for x in rig['Attachments']], ['крепёж'])
                for name in [*BONES, 'группа', 'покой', 'ACT_ПОКОЙ', 'СОБЫТИЕ', 'текст é 骨']:
                    self.assertIn(f'"{name}"', text)

    def test_path_letters_are_named(self):
        for values, shown in (({'model': 'test/коробка.mdl'}, 'U+043A'), ({'material': 'матовый'}, 'U+043C')):
            with self.subTest(**values):
                self.write(**values)
                result = run('compile', '--target', 'both', '--out', self.folder / 'out', self.folder / 'box.qc')
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(shown, result.stderr)
                self.assertIn(next(iter(values.values())), result.stderr)

    def test_fixed_field_ends_at_a_whole_letter(self):
        self.write()
        (self.folder / f'{LONG_BODY}.smd').write_bytes((self.folder / 'box.smd').read_bytes())
        source = self.folder / 'box.qc'
        source.write_text(source.read_text('utf-8').replace('studio "box.smd"', f'studio "{LONG_BODY}.smd"'), 'utf-8')
        for target, suffix in (('tf2', '.mdl'), ('apex-s3', '.rmdl')):
            with self.subTest(target=target):
                built = self.folder / ('long-' + target)
                result = run('compile', '--target', target, '--out', built, source)
                self.assertEqual(result.returncode, 0, result.stderr)
                result = run('decompile', '--out', self.folder / ('back-' + target), only(built, suffix))
                self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()

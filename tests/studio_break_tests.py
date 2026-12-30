"""Break blocks in PHY text: compile, decompile, recompile, package references. Needs a built remdl.exe."""

from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
REMDL = Path(os.environ.get('REMDL', ROOT / 'modules/ReMDL/studio/bin/remdl.exe'))
sys.path.insert(0, str(ROOT / 'formats/scripts'))
import model_break_pieces as pieces  # noqa: E402

CORNERS = [(x, y, z) for x in (-8, 8) for y in (-8, 8) for z in (-8, 8)]
FACES = [(0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)]
NORMALS = [(-1, 0, 0), (1, 0, 0), (0, -1, 0), (0, 1, 0), (0, 0, -1), (0, 0, 1)]


def box():
    lines = ['version 1', 'nodes', '0 "root" -1', 'end', 'skeleton', 'time 0', '0 0 0 0 0 0 0', 'end', 'triangles']
    for face, normal in zip(FACES, NORMALS):
        for corners in ((face[0], face[1], face[2]), (face[0], face[2], face[3])):
            lines.append('box')
            for uv, corner in zip(((0, 0), (1, 0), (1, 1)), corners):
                lines.append(' '.join(map(str, (0, *CORNERS[corner], *normal, *uv))))
    return '\n'.join(lines + ['end', ''])


def remdl(*args):
    return subprocess.run([str(REMDL), *map(str, args)], capture_output=True, text=True, timeout=300)


def block(name, *pairs):
    return name + ' {\n' + ''.join(f'"{key}" "{value}"\n' for key, value in pairs) + '}\n'


def write_qc(folder, text):
    folder.mkdir(parents=True, exist_ok=True)
    (folder / 'box.smd').write_text(box())
    qc = folder / 'box.qc'
    qc.write_text(
        '$modelname "test/box.mdl"\n$staticprop\n$cdmaterials "test"\n$body "body" "box.smd"\n'
        '$sequence "idle" "box.smd"\n$collisionmodel "box.smd" {\n$mass 10\n}\n'
        + ('$collisiontext {\n' + text + '}\n' if text else '')
    )
    return qc


def only(folder, *suffixes):
    found = [p for p in folder.rglob('*') if p.suffix in suffixes]
    if len(found) != 1:
        raise AssertionError(f'Expected 1 of {suffixes} in {folder}, found {found}')
    return found[0]


def collision(folder):
    """The model's PHY data: a file of its own, or the part of a TF|2 MDL that its header points at."""
    model = only(folder, '.mdl', '.rmdl')
    if model.suffix == '.rmdl':
        return only(folder, '.phy').read_bytes()
    data = model.read_bytes()
    offset, size = struct.unpack_from('<i', data, 0x1B8)[0], struct.unpack_from('<i', data, 0x1C8)[0]
    return data[offset : offset + size]


@unittest.skipUnless(REMDL.is_file(), 'remdl.exe is not built')
class BreakBlocks(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.dir = Path(temporary.name)

    def compile(self, text, target='apex-s3', name='a'):
        out = self.dir / name / 'out'
        return remdl('compile', '--target', target, '--out', out, write_qc(self.dir / name, text)), out

    def accepted(self, *args, **options):
        result, out = self.compile(*args, **options)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result, out

    def test_round_trip(self):
        for target, model in (('apex-s3', 'mdl/test/gib.rmdl'), ('tf2', 'models/test/gib.mdl')):
            with self.subTest(target):
                text = (
                    block('break', ('model', model), ('offset', '1 2 3'), ('health', '5'), ('mystery', 'kept'))
                    + block('unknownblock', ('b', '2'), ('a', '1'))
                    + block('break', ('ragdoll', model), ('fadetime', '4'))
                )
                _, first = self.accepted(text, target, target)
                phy = pieces.property_text(collision(first))
                self.assertLess(phy.index('mystery'), phy.index('unknownblock'))
                self.assertLess(phy.index('unknownblock'), phy.index('fadetime'))
                source = self.dir / target / 'source'
                done = remdl('decompile', '--out', source, only(first, '.mdl', '.rmdl'))
                self.assertEqual(done.returncode, 0, done.stderr)
                again = self.dir / target / 'again'
                done = remdl('compile', '--target', target, '--out', again, only(source, '.qc'))
                self.assertEqual(done.returncode, 0, done.stderr)
                self.assertEqual(pieces.property_text(collision(again)), phy)

    def test_without_blocks_nothing_is_added(self):
        _, out = self.accepted('')
        self.assertEqual(pieces.piece_models(only(out, '.phy').read_bytes()), [])

    def test_warnings(self):
        result, _ = self.accepted(
            block('break', ('model', 'mdl/a.rmdl'), ('placementbone', 'root'), ('placementattachment', 'muzzle'))
            + block('break', ('health', '1'))
        )
        self.assertIn('both placementbone and placementattachment', result.stderr)
        self.assertIn('names no model or ragdoll', result.stderr)

    def test_name_length(self):
        name = 'mdl/' + 'a' * (511 - len('mdl/.rmdl')) + '.rmdl'
        self.assertEqual(len(name), 511)
        self.accepted(block('break', ('model', name)), name='fits')
        result, _ = self.compile(block('break', ('model', name[:4] + 'a' + name[4:])), name='long')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('512 bytes', result.stderr)

    def test_generated_blocks_are_left_out(self):
        for name in ('solid', 'editparams'):
            with self.subTest(name):
                result, _ = self.compile(block(name, ('index', '0')), name=name)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn(f"the {name} block of $collisiontext is left out", result.stderr)

class PackageReferences(unittest.TestCase):
    def test_both_headers(self):
        text = (block('solid', ('index', '0')) + block('break', ('MODEL', 'mdl/a.rmdl')) + block('break', ('health', '1'))
                + block('break', ('model', 'mdl/a.rmdl'), ('ragdoll', 'mdl/b.rmdl'))).encode() + b'\0'
        solid = b'\1' * 12
        apex = struct.pack('<5i', 20, 1, 1, 0, 20 + 4 + len(solid)) + struct.pack('<i', len(solid)) + solid + text
        valve = struct.pack('<4i', 16, 0, 1, 0) + struct.pack('<i', len(solid)) + solid + text
        for data in (apex, valve):
            self.assertEqual(pieces.piece_models(data), ['mdl/a.rmdl', 'mdl/b.rmdl'])

    def test_damaged(self):
        for data in (b'', struct.pack('<5i', 20, 1, 0, 0, 999), struct.pack('<5i', 7, 7, 0, 0, 0)):
            with self.assertRaises(ValueError):
                pieces.property_text(data)
        for text in ('break {', 'break { "model" }', '{ }'):
            with self.assertRaises(ValueError):
                pieces.break_pieces(text)

    def test_piece_without_physics(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / 'a.rmdl').write_bytes(b'x')
            phy = root / 'prop.phy'
            phy.write_bytes(struct.pack('<5i', 20, 1, 0, 0, 20) + block('break', ('model', 'a.rmdl')).encode() + b'\0')
            references, warnings = pieces.package_references(phy, lambda name: root / name)
            self.assertEqual(references, ['a.rmdl'])
            self.assertEqual(len(warnings), 1)

    def test_new_paths_keep_other_bytes(self):
        solid = b'\1' * 12
        text = (block('solid', ('index', '0')) + block('break', ('model', 'models/a.mdl'), ('health', '1'))
                + 'break { ragdoll models/b.mdl }').encode() + b'\0\0tail'
        for head in (struct.pack('<5i', 20, 1, 1, 0, 36), struct.pack('<4i', 16, 0, 1, 0)):
            data = head + struct.pack('<i', len(solid)) + solid + text
            self.assertEqual(pieces.with_piece_models(data, lambda name: name), data.replace(
                b'ragdoll models/b.mdl', b'ragdoll "models/b.mdl"'))
            changed = pieces.with_piece_models(data, lambda name: 'mdl/longer/' + name)
            expected = data.replace(b'"models/a.mdl"', b'"mdl/longer/models/a.mdl"')
            self.assertEqual(changed, expected.replace(b' models/b.mdl', b' "mdl/longer/models/b.mdl"'))
            with self.assertRaises(ValueError):
                pieces.with_piece_models(data, lambda name: 'x' * pieces.VALUE_BYTES)

    def test_port_finds_pieces(self):
        sys.path.insert(0, str(ROOT / 'modules/RePort/porting'))
        from resource_model.break_pieces import source_pieces

        text = block('break', ('model', 'models/p/a.mdl')) + block('break', ('model', 'models/p/none.mdl'))
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder).resolve()
            (root / 'models/p').mkdir(parents=True)
            source = root / 'models/p/prop.mdl'
            header = struct.pack('<4si', b'IDST', 49)
            source.write_bytes(header)
            (root / 'models/p/a.mdl').write_bytes(header)
            physics = source.with_suffix('.phy')
            physics.write_bytes(struct.pack('<4i', 16, 0, 0, 0) + text.encode() + b'\0')
            found, problem = source_pieces(source)
            self.assertEqual(found, {'models/p/a.mdl': root / 'models/p/a.mdl', 'models/p/none.mdl': None})
            self.assertIsNone(problem)
            physics.write_bytes(struct.pack('<4i', 16, 0, 0, 0) + b'break {\0')
            self.assertEqual(source_pieces(source)[0], {})
            self.assertIn('Break pieces', source_pieces(source)[1])

    def test_port_packer_adds_pieces(self):
        sys.path.insert(0, str(ROOT / 'modules/RePort/porting/packing_tool'))
        import manifest_core

        text = block('break', ('model', 'mdl/p/a.rmdl')) + block('break', ('model', 'mdl/p/none.rmdl'))
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder).resolve()
            (root / 'mdl/p').mkdir(parents=True)
            for name in ('prop', 'a'):
                (root / f'mdl/p/{name}.rmdl').write_bytes(b'IDST' + struct.pack('<i', 54) + bytes(600))
            (root / 'mdl/p/prop.phy').write_bytes(struct.pack('<4i', 16, 0, 0, 0) + text.encode() + b'\0')
            state = {'name': 't', 'version': 8, 'assetsDir': str(root), 'outputDir': str(root), 'entries': []}
            manifest_core.add(state, [str(root / 'mdl/p/prop.rmdl')])
            state['entries'][0]['_type'] = 'mdl_'
            manifest_core.discover(state)
            links = {link['path']: link['state'] for link in state['entries'][0]['links']}
            self.assertEqual(links, {'mdl/p/a.rmdl': 'present', 'mdl/p/none.rmdl': 'missing'})
            self.assertIn(str(root / 'mdl/p/a.rmdl'), [entry['source'] for entry in state['entries']])


if __name__ == '__main__':
    unittest.main()

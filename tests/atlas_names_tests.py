"""An image name is in 1 atlas of the packages that load together, or the game hangs when it closes."""

import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import unittest.mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/ReInterface/rui'), str(ROOT / 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import atlas_names  # noqa: E402
import rui_universal_port as rui  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from rui_retail_converter import DOTNET, sprite_hash  # noqa: E402

PACKER = ROOT / 'modules/RePackage/repackage/bin'
CAN_PACK = (PACKER / 'RePackage.exe').is_file() or (PACKER / 'RePackage.Port.dll').is_file() and DOTNET.is_file()


def recipe(folder, name, images, shade=0, dxgi=98):
    """A UIMG recipe with an 8x8 BC7 sheet."""
    sheet = folder / name / 'texture' / (name + '.dds')
    sheet.parent.mkdir(parents=True)
    head = bytearray(148)
    head[:4] = b'DDS '
    struct.pack_into('<7I', head, 4, 124, 0x81007, 8, 8, 64, 0, 1)
    struct.pack_into('<2I4s', head, 76, 32, 4, b'DX10')
    struct.pack_into('<I', head, 108, 0x1000)
    struct.pack_into('<5I', head, 128, dxgi, 3, 0, 1, 0)
    sheet.write_bytes(bytes(head) + bytes([0x40, *[shade] * 15]) * 4)
    rows = [dict(path=i, width=8, height=8, flags=0, uvRect=[0, 0, 1, 1], cropInsets=[0, 0, 0, 0], extentRect=[0, 0, 1, 1]) for i in images]
    entry = dict(_type='uimg', _path=f'ui_image/{name}.rpak', atlas=f'texture/{name}.rpak', images=rows, sliceDescriptors=[], unkCount=0)
    manifest = folder / name / 'build.json'
    manifest.write_text(json.dumps(dict(name=name, version=8, keepDevOnly=True, assetsDir=str(folder / name), outputDir=str(folder), files=[entry])))
    return manifest


def hash_of(name):
    return int(sprite_hash(name).split(':')[-1], 16)


def atlas(package, guid, *names):
    return dict(package=package, guid=guid, names={hash_of(n): n for n in names})


class Names(unittest.TestCase):
    def test_shared_names_and_replaced_atlases_are_told_apart(self):
        found = [atlas('a', 1, 'x', 'y'), atlas('b', 2, 'y'), atlas('c', 1, 'x')]
        result = atlas_names.shared(found)
        self.assertEqual([(r['name'], r['paks']) for r in result['names']], [('y', ['a', 'b'])])
        self.assertEqual([r['paks'] for r in result['replaced']], [['a', 'c']])

    def test_check(self):
        def run(*found):
            with unittest.mock.patch.object(atlas_names, 'atlases', lambda package, decoder: [found[package]]):
                atlas_names.check(range(len(found)))

        run(atlas('a', 1, 'x'), atlas('b', 2, 'y'))
        with self.assertRaisesRegex(ValueError, 'hang when it closes: 1 images.* First: x in a and b'):
            run(atlas('a', 1, 'x'), atlas('b', 2, 'x', 'y'))
        with self.assertRaisesRegex(ValueError, 'a and b hold the same atlas'):
            run(atlas('a', 1, 'x'), atlas('b', 1, 'y'))

    def test_different_pictures_with_1_name_are_not_packed(self):
        for other in (98, 99):  # sheets that could share an atlas, and sheets that can not
            with self.subTest(dxgi=other), tempfile.TemporaryDirectory() as top:
                top = Path(top)
                rows = [recipe(top, 'a', ['x', 'y']), recipe(top, 'b', ['x'], shade=1, dxgi=other)]
                with unittest.mock.patch.object(subprocess, 'run', side_effect=AssertionError('packed')):
                    with self.assertRaisesRegex(ValueError, '2 different pictures are named x'):
                        rui.pack_atlases(rows, top / 'out', 'test')

    @unittest.skipUnless(CAN_PACK, 'needs the packer')
    def test_packed_paks_are_read_and_checked(self):
        with tempfile.TemporaryDirectory() as top:
            top = Path(top)
            (top / 'out/paks/Win64').mkdir(parents=True)
            first, = rui.pack_atlases([recipe(top, 'a', ['x', 'y']), recipe(top, 'b', ['z'], shade=1)], top / 'out', 'first')
            (top / 'two/paks/Win64').mkdir(parents=True)
            second, = rui.pack_atlases([recipe(top, 'c', ['z'], shade=2)], top / 'two', 'second')
            paks = [top / 'out/paks/Win64' / first, top / 'two/paks/Win64' / second]
            self.assertEqual(atlas_names.atlases(paks[0])[0]['names'], {hash_of(n): n for n in 'xyz'})
            kinds = unittest.mock.patch.object(tf2port.Tools, 'list', lambda self, paks: [{'type': 'uimg'}])
            with kinds, self.assertRaisesRegex(ValueError, 'First: z in first_images_0.rpak and second_images_0.rpak'):
                tf2port.stage_paks(paks, top / 'mod', 'Win64')
            self.assertFalse((top / 'mod').exists())

    def test_the_command_reads_only(self):
        self.assertIn('images', redeploy.READ_ONLY)
        self.assertEqual(redeploy.parser().parse_args(['images']).action, 'images')


if __name__ == '__main__':
    unittest.main()

"""A port is made again when a file it read has changed, and its result is used again when nothing has.
A result that is used again is in the folder that was asked for.
Usage: python tests/port_reuse_tests.py"""

import json
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'app/scripts'))
import universal_pipeline as pipeline  # noqa: E402


def vtf(shade, size=16):
    """A VTF 7.2 of 1 colour (BGRA8888, 1 mip)."""
    head = struct.pack('<4sIIIHHIHH4x3f4xfIBIBBH', b'VTF\0', 7, 2, 80, size, size, 0, 1, 0, 0, 0, 0, 1, 12, 1, 0xFFFFFFFF, 0, 0, 1)
    return head.ljust(80, b'\0') + bytes((shade, shade, shade, 255)) * size * size


class Reuse(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.space = Path(temp.name).resolve()
        self.count = 0
        self.env = {**os.environ, 'RUT_WORKSPACE': str(self.space / 'space')}
        for name in ('RESOURCE_STAGE_CACHE', 'RUT_JOB_LOG', 'RESOURCE_UNIVERSAL_PROJECT'):
            self.env.pop(name, None)
        self.materials = self.space / 'in/materials/unit'
        self.materials.mkdir(parents=True)
        self.texture = self.materials / 'wall.vtf'
        self.texture.write_bytes(vtf(40))
        self.material = self.materials / 'wall.vmt'
        self.material.write_text('"SpriteCard"\n{\n\t"$basetexture" "unit/wall"\n}\n', encoding='utf-8')

    def worker(self, *args):
        done = subprocess.run(
            [sys.executable, str(ROOT / 'app/scripts/universal_worker.py'), '--project', str(self.space / 'p.rsproject'), 'porting', *map(str, args)],
            env=self.env, capture_output=True, text=True, encoding='utf-8',
        )
        self.assertEqual(done.returncode, 0, done.stdout[-3000:] + done.stderr[-3000:])
        return json.loads(done.stdout)

    def request(self, *files):
        path = self.space / 'request.json'
        path.write_text(json.dumps({'schema': 'resource-port-selection-v1', 'files': [str(f) for f in files]}), encoding='utf-8')
        return '--request', path

    def port(self, *source, out=None):
        """(was it used again, the textures in the folder it was asked for)"""
        self.count += 1
        out = out or self.space / f'out{self.count}'
        result = self.worker('port', *source, '--output', out, '--json')
        run = Path(result['manifest']).parent
        self.assertTrue(run.is_relative_to(out), run)
        self.assertEqual(json.loads((run / 'build.json').read_text())['assetsDir'], str(run / 'assets'))
        for path in result.get('outputs', ()):
            self.assertTrue(Path(path).is_file() and Path(path).is_relative_to(out), path)
        made = sorted(run.rglob('*.dds'))
        self.assertTrue(made)
        return result.get('cache') == 'hit', [p.read_bytes() for p in made]

    def changed(self, *source, change):
        first = self.port(*source)
        self.assertFalse(first[0])
        self.assertEqual(self.port(*source), (True, first[1]))
        change()
        second = self.port(*source)
        self.assertFalse(second[0])
        self.assertNotEqual(first[1], second[1])
        self.assertEqual(self.port(*source), (True, second[1]))

    def test_first_folder_changed_or_deleted(self):
        first = self.port(self.texture)
        self.assertEqual(self.port(self.texture), (True, first[1]))
        (self.space / 'out1').rename(self.space / 'gone out1')
        self.assertEqual(self.port(self.texture), (True, first[1]))  # from the 2nd folder
        (self.space / 'out3').rename(self.space / 'gone out3')
        next((self.space / 'out2').rglob('wall.dds')).write_bytes(b'edited')
        self.assertEqual(self.port(self.texture), (False, first[1]))
        self.assertEqual(self.port(self.texture, out=self.space / 'out1'), (True, first[1]))

    def test_folder_with_files(self):
        first = self.port(self.texture)
        own = self.space / 'full/own.txt'
        own.parent.mkdir()
        own.write_text('mine')
        self.assertEqual(self.port(self.texture, out=own.parent), (False, first[1]))
        self.assertEqual(self.port(self.texture, out=own.parent), (True, first[1]))
        self.assertEqual(own.read_text(), 'mine')

    def test_texture_named_by_a_request(self):
        self.changed(*self.request(self.texture), change=lambda: self.texture.write_bytes(vtf(200)))

    def test_texture_named_by_a_material_of_a_request(self):
        self.changed(*self.request(self.material), change=lambda: self.texture.write_bytes(vtf(200)))

    def test_texture_in_a_folder(self):
        self.changed(self.space / 'in', change=lambda: self.texture.write_bytes(vtf(200)))

    def test_new_texture_in_a_folder(self):
        self.changed(self.space / 'in', change=lambda: (self.materials / 'floor.vtf').write_bytes(vtf(90)))

    def test_new_texture_in_a_folder_of_a_request(self):
        folder = self.request(self.space / 'in')
        self.changed(*folder, change=lambda: (self.materials / 'floor.vtf').write_bytes(vtf(90)))

    def test_inspection(self):
        source = self.request(self.texture)
        size = lambda result: result['rows'][0]['fingerprint']['size']
        self.assertEqual(size(self.worker('inspect', *source, '--json')), len(vtf(0)))
        self.texture.write_bytes(vtf(200, 32))
        self.assertEqual(size(self.worker('inspect', *source, '--json')), len(vtf(0, 32)))

    def test_files_a_control_file_names(self):
        """Packing takes a manifest, whose assets folder it reads, or another control file with whole paths."""
        manifest = self.space / 'build.json'
        manifest.write_text(json.dumps({'assetsDir': 'in', 'files': []}), encoding='utf-8')
        plan = self.space / 'plan.json'
        plan.write_text(json.dumps({'steps': [{'manifest': str(manifest)}]}), encoding='utf-8')
        named = self.request(self.texture)[1]
        for control in (manifest, plan, named):
            args = ['pack', '--manifest', str(control)]
            before = pipeline.source_contents('porting', args)
            self.assertEqual(before, pipeline.source_contents('porting', args))
            self.texture.write_bytes(self.texture.read_bytes() + b'1')
            self.assertNotEqual(before, pipeline.source_contents('porting', args), control)


if __name__ == '__main__':
    unittest.main()

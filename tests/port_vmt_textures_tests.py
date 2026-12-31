"""A VMT says at the inspection which of its textures are missing; those the source engine makes itself are supplied."""

import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PORTING = ROOT / 'modules/RePort/porting'
sys.path[:0] = [str(p) for p in (ROOT / 'app/scripts', ROOT / 'foundation/scripts', PORTING, PORTING / 'shader_tool/converter-prototype')]

import porting_core  # noqa: E402
from import_spline_vmt import vtf_to_dds  # noqa: E402
from port_resolution import resolve_vmt_textures  # noqa: E402
from vmt_recipe_registry import engine_texture  # noqa: E402


class Textures(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.materials = Path(folder.name).resolve() / 'materials'
        self.materials.mkdir()

    def vmt(self, texture):
        path = self.materials / 'sample.vmt'
        path.write_text(f'"SpriteCard"\n{{\n"$basetexture" "{texture}"\n"$additive" "1"\n}}\n', encoding='utf-8')
        return path

    def missing(self, *files):
        row, *_ = porting_core.scan(files, 'apex-s3', options={})
        return row.get('missing_dependencies', []), row['note']

    def test_a_missing_texture_is_named_before_the_port(self):
        missing, note = self.missing(self.vmt('fx/spark'))
        self.assertEqual(missing, ['sample.vmt: missing texture fx/spark'])
        self.assertIn('Missing references: sample.vmt: missing texture fx/spark', note)
        (self.materials / 'fx').mkdir()
        (self.materials / 'fx/spark.vtf').write_bytes(engine_texture('grey'))
        self.assertEqual(self.missing(self.vmt('fx/spark'))[0], [])

    def test_a_texture_of_the_source_engine_is_made(self):
        path = self.vmt('white')
        (self.materials / 'fx').mkdir()
        (self.materials / 'fx/white.vtf').write_bytes(engine_texture('black'))  # another texture
        self.assertEqual(self.missing(path)[0], [])
        resolve_vmt_textures(self.materials.parent, [], None)
        self.assertEqual(vtf_to_dds((self.materials / 'white.vtf').read_bytes())[-64:], b'\xff' * 64)


if __name__ == '__main__':
    unittest.main()

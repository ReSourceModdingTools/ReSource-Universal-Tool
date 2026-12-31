"""A material of the designer takes what it leaves open from its game material: shader set, parameters and textures.

Usage: python tests/material_reference_tests.py
"""

import json
from pathlib import Path
import sys
import tempfile
import types
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/ReShader/designer'), str(ROOT / 'modules/RePort/porting')]
import shader_design  # noqa: E402

MATERIAL, TEXTURE = 0x1234, 0x5678


class GameMaterial(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.work = Path(folder.name)
        self.calls = []

        def extract(host, packages, guids, out):
            self.calls.append((packages, guids))
            out.mkdir(parents=True)
            (out / 'wall.json').write_text(json.dumps({'$textures': {'0': 'texture/wall.rpak'}}), encoding='utf-8')
            for name in ('wall.uber', 'wall.msw', 'wall_col.dds'):
                (out / name).write_bytes(b'x')
            return out

        def evidence(root):
            named = {'wall.json': MATERIAL, 'wall_col.dds': TEXTURE}
            return {root / name: {'guid': f'0x{guid:016x}'} for name, guid in named.items()}

        fakes = {
            'research_adapter': types.SimpleNamespace(extract=extract),
            'port_packages': types.SimpleNamespace(load_source_evidence=evidence),
            'shader_contract': types.SimpleNamespace(source_path=lambda root, data: root / 'wall.msw'),
        }
        patch = mock.patch.dict(sys.modules, fakes)
        patch.start()
        self.addCleanup(patch.stop)
        # A shader stage of the material is in another package than the material.
        located = [
            {'query': query, 'candidates': [{'package': package}]}
            for query, package in ((f'{MATERIAL:x}', 'common.rpak'), ('9', 'startup.rpak'))
        ]
        answer = types.SimpleNamespace(returncode=0, stdout=json.dumps({'queries': located}), stderr='')
        patch = mock.patch.object(shader_design, '_run_host', lambda host, args: answer)
        patch.start()
        self.addCleanup(patch.stop)
        self.reference = {'packages': ['common.rpak'], 'guid': f'0x{MATERIAL:016x}'}

    def complete(self, **request):
        return shader_design.complete_material(request, self.work, None)

    def test_everything_from_the_game(self):
        rows = [{'slot': 0, 'role': 'albedo', 'dds': '', 'guid': f'0x{TEXTURE:016x}'}]
        made = self.complete(reference=self.reference, shader='', uber='', textures=rows)
        self.assertEqual(Path(made['shader']).name, 'wall.msw')
        self.assertEqual(Path(made['uber']).name, 'wall.uber')
        self.assertEqual(Path(made['textures'][0]['dds']).name, 'wall_col.dds')
        self.assertEqual(made['game_slots'], [0])
        self.assertEqual(self.calls, [([Path('common.rpak'), Path('startup.rpak')], [MATERIAL, TEXTURE])])

    def test_own_files_are_kept(self):
        own = [{'slot': 0, 'role': 'albedo', 'dds': 'mine.dds', 'guid': f'0x{TEXTURE:016x}'}]
        made = self.complete(reference=self.reference, shader='mine.msw', uber='', textures=own)
        self.assertEqual((made['shader'], made['textures']), ('mine.msw', own))
        self.assertEqual(Path(made['uber']).name, 'wall.uber')
        self.assertNotIn('game_slots', made)

    def test_nothing_missing_reads_no_game_file(self):
        request = {'shader': 'mine.msw', 'uber': 'mine.uber', 'textures': []}
        self.assertEqual(self.complete(**request), request)
        self.assertEqual(self.calls, [])

    def test_says_what_is_missing(self):
        with self.assertRaisesRegex(ValueError, 'or a game material'):
            self.complete(shader='', uber='', textures=[])
        rows = [{'slot': 3, 'role': 'gloss', 'dds': '', 'guid': '0x9999'}]
        with self.assertRaisesRegex(ValueError, 'slot 3'):
            self.complete(reference=self.reference, shader='a.msw', uber='a.uber', textures=rows)


if __name__ == '__main__':
    unittest.main()

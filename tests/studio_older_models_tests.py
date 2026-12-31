"""Decompile takes models older than TF|2 through RePort, and reads the physics format they share with Season 3.
Needs a built remdl.exe. RUT_SOURCE_MODELS names a folder with loose Source or Titanfall 1 models, RUT_APEX_MODELS 1 with
loose Apex models of later seasons, for the last 2 tests."""

import json
import os
from collections import Counter
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [
    str(Path(__file__).resolve().parent),
    str(ROOT / 'foundation/scripts'),
    str(ROOT / 'modules/ReMDL/scripts'),
    str(ROOT / 'modules/RePort/porting'),
]
import universal_studio_source as source_models  # noqa: E402
from resource_model.collision_bvh2 import decode_source_bvh2, parse_source_bvh2  # noqa: E402
from resource_model.physics import bind_s3_physics  # noqa: E402
from studio_break_tests import box, only, REMDL  # noqa: E402
from studio_model_versions_tests import header, run  # noqa: E402

QC = '$modelname "test/box.mdl"\n$cdmaterials "test"\n$body "body" "box.smd"\n$sequence "idle" "box.smd"\n' + (
    '$collisionmodel "box.smd" {\n$mass 10\n}\n'
)


def decompile(path, folder):
    """The worker's Decompile, without a project that would give the result of an earlier run."""
    return subprocess.run(
        [sys.executable, str(ROOT / 'app/scripts/universal_worker.py'), 'studio', '--universal-cli', str(REMDL),
         'decompile', '--out', str(folder), str(path)],
        capture_output=True, encoding='utf-8', timeout=300, env={**os.environ, 'RESOURCE_PROJECT_RECORD': 'off'},
    )  # fmt: skip


def turned(points):
    """A triangle from its lowest corner on, which keeps the side it faces."""
    points = [tuple(point) for point in points]
    start = points.index(min(points))
    return tuple(points[start:] + points[:start])


def bvh_triangles(document):
    """(corners, surface name) of every triangle in the collision file of a decompiled model."""
    rows, native = [], document['native']
    for group in native['groups']:
        values = group['floatVertices']
        values = struct.unpack(f'<{len(values)}f', struct.pack(f'<{len(values)}f', *values))
        for leaf in group['leaves']:
            at = leaf['batch']['vertexBlock'] * 1024
            for face in leaf['batch']['polygons']:
                at += face['aDelta']
                corners = at, at + 1 + face['bDelta'], at + 1 + face['cDelta']
                rows.append((turned(values[3 * i : 3 * i + 3] for i in corners),
                             native['surfaces'][leaf['batch']['surface']]['name']))
    return rows


@unittest.skipUnless(REMDL.is_file(), 'remdl.exe is not built')
class OlderModels(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.folder = Path(temporary.name)

    def test_only_models_of_another_reader_are_converted(self):
        path = self.folder / 'model.mdl'
        for data, taken in (
            (header(52), True),
            (header(48), True),
            (header(53), False),
            (header(54), False),
            (header(54, [(404, 520)]), True),
            (header(54, [(408, 524)]), True),
            (header(12), False),
            (b'IDST', False),
        ):
            path.write_bytes(data)
            self.assertEqual(bool(source_models.described(path)), taken, data[:8])

    def test_season_3_model_with_source_physics(self):
        (self.folder / 'box.smd').write_text(box(), encoding='utf-8', newline='\n')
        (self.folder / 'box.qc').write_text(QC, encoding='utf-8', newline='\n')
        result = run('compile', '--target', 'both', '--out', self.folder / 'out', self.folder / 'box.qc')
        self.assertEqual(result.returncode, 0, result.stderr)
        old, new = only(self.folder / 'out', '.mdl').read_bytes(), only(self.folder / 'out', '.rmdl')
        at, size = struct.unpack_from('<i', old, 0x1B8)[0], struct.unpack_from('<i', old, 0x1C8)[0]
        physics = bytearray(old[at : at + size])
        self.assertEqual(struct.unpack_from('<2i', physics), (16, 0))
        physics[12:16] = new.read_bytes()[8:12]
        model, payload, _ = bind_s3_physics(
            new.read_bytes(), physics, source_profile='apex-s3-compatible-valve-vphy256'
        )
        new.write_bytes(model)
        new.with_suffix('.phy').write_bytes(payload)
        result = run('decompile', '--out', self.folder / 'back', new)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('$collisionmodel', only(self.folder / 'back', '.qc').read_text('utf-8'))
        self.assertIn('triangles\n', next((self.folder / 'back').rglob('*.collision.smd')).read_text('utf-8'))

    @unittest.skipUnless(os.environ.get('RUT_SOURCE_MODELS'), 'RUT_SOURCE_MODELS is not set')
    def test_older_model_decompiles_and_compiles(self):
        found = {}  # 1 model with geometry and 1 with animations only
        for path in Path(os.environ['RUT_SOURCE_MODELS']).rglob('*.mdl'):
            data = path.read_bytes() if path.stat().st_size < 1 << 20 else b''
            # Some only name other models and have no bones.
            if data and source_models.described(path) and struct.unpack_from('<i', data, 156)[0]:
                found.setdefault(path.with_suffix('.vvd').is_file(), path)
            if len(found) == 2:
                break
        self.assertTrue(found, 'no older model in that folder')
        for number, path in enumerate(found.values()):
            with self.subTest(model=path.name):
                back = self.folder / f'back{number}'
                result = decompile(path, back)
                self.assertEqual(result.returncode, 0, result.stderr)
                qc = only(back, '.qc')
                self.assertFalse(re.search(r'autolayer "0x', qc.read_text('utf-8')))
                result = run('compile', '--target', 'apex-s3', '--out', self.folder / f'again{number}', qc)
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_surfaces_of_the_collision_get_their_name_from_the_list_of_the_game(self):
        model = self.folder / 'game/models/props/box.mdl'
        model.parent.mkdir(parents=True)
        model.write_bytes(header(52))
        tree = SimpleNamespace(
            present=True,
            default_surface=b'Metal',
            triangles=[SimpleNamespace(surface_result=number) for number in (0, 2, 9, 2)],
        )

        def mapping():
            with mock.patch('resource_model.collision_bvh2.parse_source_bvh2'), mock.patch(
                'resource_model.collision_bvh2.decode_source_bvh2', return_value=tree
            ):
                found, notes = source_models._collision_mapping(model)
            # No number of Titanfall gets into the files.
            self.assertEqual({row['surface_id'] for row in found['surfaces'].values()}, {0})
            return found['pertri_surface_names'], notes

        names, notes = mapping()
        self.assertEqual(names, {'0': 'Metal', '2': '2', '9': '9'})
        self.assertIn('not in a folder above the model: 2, 9.', notes[0])
        scripts = self.folder / 'game/scripts'
        scripts.mkdir()
        (scripts / 'surfaceproperties_manifest.txt').write_text(
            'surfaceproperties_manifest\n{\n"file" "scripts/surfaces.txt"\n}\n'
        )
        (scripts / 'surfaces.txt').write_text(
            ''.join(f'"{name}"\n{{\n"density" "1"\n}}\n' for name in ('default', 'metal', 'wood'))
        )
        names, notes = mapping()
        self.assertEqual(names, {'0': 'Metal', '2': 'wood', '9': '9'})
        self.assertIn('not in the list of the game: 9.', notes[0])

    @unittest.skipUnless(os.environ.get('RUT_SOURCE_MODELS'), 'RUT_SOURCE_MODELS is not set')
    def test_collision_inside_a_model_keeps_every_triangle(self):
        found = {}  # 1 model whose collision has 1 surface and 1 with more
        for path in sorted(Path(os.environ['RUT_SOURCE_MODELS']).rglob('*.mdl')):
            data = path.read_bytes()
            if data[:8] == struct.pack('<4si', b'IDST', 52):
                tree = decode_source_bvh2(parse_source_bvh2(data))
                if tree.present:
                    found.setdefault(len({row.surface_result for row in tree.triangles}) > 1, (path, tree))
            if len(found) == 2:
                break
        self.assertTrue(found, 'no Titanfall 1 model with collision in that folder')
        for number, (path, tree) in enumerate(found.values()):
            with self.subTest(model=path.name):
                names, _ = source_models._surfaces(path, 'titanfall2')
                back, built, again = (self.folder / f'{name}{number}' for name in ('back', 'built', 'again'))
                result = decompile(path, back)
                self.assertEqual(result.returncode, 0, result.stderr)
                result = run('compile', '--target', 'apex-s3', '--out', built, only(back, '.qc'))
                self.assertEqual(result.returncode, 0, result.stderr)
                result = run('decompile', '--out', again, only(built, '.rmdl'))
                self.assertEqual(result.returncode, 0, result.stderr)
                for folder in (back, again):
                    document = json.loads(next(folder.glob('*.bvh.json')).read_text('utf-8'))
                    if folder == back:
                        self.assertEqual({row['id'] for row in document['native']['surfaces']}, {0})
                    want = Counter(
                        (turned(tree.vertices[i] for i in row.indices),
                         names.get(row.surface_result, str(row.surface_result)) if row.surface_result
                         else tree.default_surface.decode())
                        for row in tree.triangles
                    )
                    self.assertEqual(Counter(bvh_triangles(document)), want)

    @unittest.skipUnless(os.environ.get('RUT_APEX_MODELS'), 'RUT_APEX_MODELS is not set')
    def test_later_apex_model_decompiles_and_compiles(self):
        found = {}  # 1 model of every kind of property that has a path of its own in the reader
        for path in sorted(Path(os.environ['RUT_APEX_MODELS']).rglob('*.rmdl')):
            if source_models.described(path):
                data = path.read_bytes()
                collision = struct.unpack_from('<i', data, 508)[0]
                static = bool(struct.unpack_from('<i', data, 156)[0] & 16)
                found.setdefault((static, bool(collision), path.with_suffix('.phy').is_file()), path)
        self.assertTrue(found, 'no later Apex model in that folder')
        for number, path in enumerate(found.values()):
            with self.subTest(model=path.name):
                back = self.folder / f'back{number}'
                result = decompile(path, back)
                self.assertEqual(result.returncode, 0, result.stderr)
                result = run('compile', '--target', 'apex-s3', '--out', self.folder / f'c{number}', only(back, '.qc'))
                self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()

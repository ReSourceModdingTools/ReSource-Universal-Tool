"""Reading the models of older Source compilers, on made up data."""

import struct
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'foundation/scripts')]
from resource_model.animations import AnimationError, _compressed_ik_sample_count  # noqa: E402
from resource_model.binary import FormatError, Reader  # noqa: E402
from resource_model.geometry import GeometryError, parse_vtx  # noqa: E402
from resource_model.material_search import model_material_names  # noqa: E402
from resource_model.rigs import RigError, _turned_box, check_metadata, parse_skeleton  # noqa: E402


def vtx(group_size, strip_size, *, used_flags=0, empty_flags=0):
    """1 mesh with 2 strip groups of 1 triangle, and 1 empty mesh."""
    head = struct.pack('<4iI4i', 7, 24, 0, 3, 5, 1, 0, 1, 36)
    out = bytearray(head + struct.pack('<2i', 1, 8) + struct.pack('<2i', 1, 8) + struct.pack('<2if', 2, 12, 0))
    out += struct.pack('<2iB', 2, 18, used_flags) + struct.pack('<2iB', 0, 0, empty_flags)
    groups = len(out)
    out += bytes(2 * group_size)
    for i in range(2):
        at = groups + i * group_size
        strip = len(out)
        out += struct.pack('<4ihB2i', 3, 0, 3, 0, 1, 1, 0, 0).ljust(strip_size, b'\0')
        vertices = len(out)
        for v in range(3):
            out += struct.pack('<4BH3B', 0, 0, 0, 1, 3 * i + v, 0, 0, 0)
        indices = len(out)
        out += struct.pack('<3H', 0, 1, 2)
        struct.pack_into('<6iB', out, at, 3, vertices - at, 3, indices - at, 1, strip - at, 0)
    return bytes(out)


class StripTables(unittest.TestCase):
    def test_both_record_sizes_in_version_49(self):
        for sizes in ((25, 27), (33, 35)):
            with self.subTest(sizes):
                used, empty = parse_vtx(vtx(*sizes), source_version=49).bodyparts[0][0][0].meshes
                self.assertEqual([group.vertex_ids for group in used], [(0, 1, 2), (3, 4, 5)])
                self.assertEqual(empty, [])

    def test_unset_flags_of_an_empty_mesh(self):
        parse_vtx(vtx(25, 27, used_flags=2, empty_flags=0x47), source_version=49)
        with self.assertRaises(GeometryError):
            parse_vtx(vtx(25, 27, used_flags=0x47), source_version=49)


class FootLocks(unittest.TestCase):
    def test_window_past_the_second_cycle(self):
        self.assertEqual(_compressed_ik_sample_count(23, 22, 1.0, 4.5), 78)
        for window in ((0.5, 0.25), (0.0, float('nan')), (0.0, 1e30)):
            with self.assertRaises(AnimationError):
                _compressed_ik_sample_count(23, 0, *window)


class Hitboxes(unittest.TestCase):
    @staticmethod
    def box(low, high, angles=(0, 0, 0), radius=0):
        return struct.pack('<2i3f3fi3ff4i', 0, 0, *low, *high, 0, *angles, radius, 0, 0, 0, 0)

    def test_plain_turned_and_capsule(self):
        self.assertIsNone(_turned_box(self.box((-1, -2, -3), (1, 2, 3))))
        low, high = _turned_box(self.box((-1, -2, -3), (1, 2, 3), (0, 90, 0)))
        for got, want in zip((*low, *high), (-2, -1, -3, 2, 1, 3)):
            self.assertAlmostEqual(got, want, places=5)
        self.assertEqual(_turned_box(self.box((0, 0, 0), (0, 0, 8), radius=2)), ((-2, -2, -2), (2, 2, 10)))


class ImpossibleCounts(unittest.TestCase):
    def test_a_table_larger_than_the_file_is_refused_by_the_inspection(self):
        for version, tables in {
            49: {'Bone controllers': 164, 'Hitbox sets': 172, 'Attachments': 240},
            53: {'Bone controllers': 168, 'Hitbox sets': 176, 'Attachments': 244},
        }.items():
            data = bytearray(1024)
            data[:8] = b'IDST' + struct.pack('<i', version)
            check_metadata(parse_skeleton(data))
            for name, field in tables.items():
                for count in (0x7FFFFFF0, -1):
                    broken = bytearray(data)
                    struct.pack_into('<ii', broken, field, count, 900)
                    with self.subTest(version=version, table=name, count=count):
                        with self.assertRaisesRegex(RigError, f'{name}: the file has no room for {count} records'):
                            check_metadata(parse_skeleton(broken))


class Materials(unittest.TestCase):
    def test_missing_material_keeps_its_first_folder(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / 'materials/b').mkdir(parents=True)
            (root / 'materials/b/skin.vmt').write_text('"VertexLitGeneric" {}')
            model = types.SimpleNamespace(version=49, material_dirs=['', 'a\\', 'b\\'], materials=['skin', 'gone'])
            absent = []
            names = model_material_names(model, root / 'models/x.mdl', absent=absent)
            self.assertEqual((names, absent), (['b/skin', 'a/gone'], ['gone']))


class AnimationFiles(unittest.TestCase):
    def test_file_that_only_names_other_animation_files(self):
        """Its own clips and those of the files it uses all arrive, 1 rig per file with clips."""
        import port_model_includes as includes
        import resource_model.animations
        import resource_model.rig_bundle
        import resource_model.rigs
        import resource_model.source_project

        clips = {b'list': [], b'walk': ['walk'], b'runs': ['run', 'stop']}

        def rig(source, *, asset_name, workers, backend):
            names = [f'animseq/{Path(source).stem}/{x}.rseq' for x in clips[Path(source).read_bytes()]]
            receipt = {
                'rig': asset_name,
                'sequences': [{'path': x} for x in names],
                'packaging_contract': {'rig': {'$sequences': names}},
            }
            return {asset_name: b'rig', **dict.fromkeys(names, b'clip'), 'conversion.json': b'{}'}, receipt

        with tempfile.TemporaryDirectory() as folder:
            files = [Path(folder, x + '.mdl') for x in ('list', 'walk', 'runs')]
            for file in files:
                file.write_bytes(file.stem.encode())
            found = {'a': files[1], 'b': files[2]}
            with (
                patch.object(resource_model.source_project, 'resolve_libraries', lambda source, absent: found),
                patch.object(resource_model.animations, 'model_sequence_names', clips.__getitem__),
                patch.object(resource_model.rig_bundle, 'convert_rig_bundle', rig),
                patch.object(resource_model.rigs, 'parse_skeleton', lambda data: types.SimpleNamespace(bones=[])),
            ):
                result = includes.convert_animation_library(files[0], Path(folder, 'out'), {}, 'ports/list_1')
                rigs = [x['$sequences'] for x in result['entries'] if x['_type'] == 'arig']
                self.assertEqual(rigs, [['animseq/walk/walk.rseq'], ['animseq/runs/run.rseq', 'animseq/runs/stop.rseq']])
                self.assertEqual(len(result['files']), 5)
                self.assertTrue(all(Path(x).is_file() for x in result['files']))
                found.clear()
                with self.assertRaisesRegex(ValueError, 'has no animations'):
                    includes.convert_animation_library(files[0], Path(folder, 'none'), {}, 'ports/list_1')


class PartFiles(unittest.TestCase):
    def test_a_part_of_a_model_names_its_own_format(self):
        """Shown in the conversion plan. It is counted as a file, not as 1 more model."""
        import porting_core

        data = {
            'a.vvd': (b'IDSV' + (4).to_bytes(4, 'little'), 'VVD v4'),
            'a.vvc': (b'IDCV' + (1).to_bytes(4, 'little'), 'VVC v1'),
            'a.dx11.vtx': ((7).to_bytes(4, 'little') + bytes(8), 'VTX v7'),
            'a.phy': (bytes(16), 'PHY'),
            'empty.vvd': (b'', 'VVD'),
        }
        with tempfile.TemporaryDirectory() as folder:
            for name, (content, version) in data.items():
                file = Path(folder, name)
                file.write_bytes(content)
                with self.subTest(name):
                    row = porting_core.inspect_one(file, 'apex-s3')
                    self.assertEqual((row['source_version'], row['part_file']), (version, True))
                    self.assertTrue(row['target_version'])


class TextureMetadata(unittest.TestCase):
    def test_a_damaged_json_beside_a_texture_is_not_ready(self):
        import porting_core

        with tempfile.TemporaryDirectory() as folder:
            file = Path(folder, 'a.json')
            file.with_suffix('.dds').write_bytes(b'')
            for text, status in (('{"note": 1}', 'Ready'), ('text', 'Unsupported')):
                file.write_text(text, encoding='utf-8')
                with self.subTest(text):
                    self.assertEqual(porting_core.inspect_one(file, 'apex-s3')['status'], status)


class Readers(unittest.TestCase):
    def test_a_reader_of_a_view_copies_it_only_for_text(self):
        data = bytes(range(1, 65)) + b'name\0' + bytes(64)
        for source, start in ((data, 0), (bytearray(data), 0), (memoryview(data)[32:], 32)):
            reader = Reader(source)
            self.assertNotIn('_bytes', vars(reader))
            self.assertEqual(reader.unpack('<H', 2), struct.unpack_from('<H', data, start + 2))
            self.assertEqual(reader.cstring(64 - start), 'name')
            with self.assertRaises(FormatError):
                reader.unpack('I', reader.size - 3)


if __name__ == '__main__':
    unittest.main()

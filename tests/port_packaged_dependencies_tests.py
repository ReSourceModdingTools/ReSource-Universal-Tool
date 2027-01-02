"""An inspection takes what the source packages hold off the missing list of a model.
Usage: python tests/port_packaged_dependencies_tests.py"""

import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(ROOT / 'app/scripts'), str(ROOT / 'modules/RePort/porting')]
import port_packages  # noqa: E402
import port_resolution  # noqa: E402
import research_adapter  # noqa: E402
from porting_core import vmt_texture_route  # noqa: E402

PAINT, WALL = 'model: missing material unit/paint', 'a.vmt: missing texture unit/wall'


class Packaged(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.space = Path(temp.name)
        for name in ('some.rpak', 'some.vpk', 'reader.exe'):
            (self.space / name).write_bytes(b'')

    def row(self):
        return {
            'path': 'unit.mdl',
            'note': f'Model. Missing references: {PAINT}, {WALL}',
            'missing_dependencies': [PAINT, WALL],
            '_packaged_routes': {
                PAINT: {'material': 'unit/paint_sknp', 'file': 'materials/unit/paint.vmt'},
                WALL: {'file': vmt_texture_route('Unit\\Wall')},
            },
        }

    def marked(self, *packages, rpak=(), vpk=()):
        row = self.row()

        def listed(rsx, some, **_):
            return [
                {'type': kind, 'asset_name': name, 'guid': guid, 'file_name': some[0].name}
                for kind, name, guid in (rpak if some[0].suffix == '.rpak' else vpk)
            ]

        with mock.patch.object(port_resolution, '_inventory', listed):
            port_resolution.mark_packaged_dependencies([row], [self.space / p for p in packages], self.space / 'reader.exe')
        return row

    def test_without_packages_nothing_changes(self):
        self.assertEqual(self.marked(), self.row())

    def test_a_material_of_an_rpak_is_not_missing(self):
        row = self.marked('some.rpak', rpak=[('matl', 'material/unit/paint_sknp.rpak', '0x12')])
        self.assertEqual(row['missing_dependencies'], [WALL])
        self.assertEqual(row['packaged_dependencies'], [{'name': 'materials/unit/paint.vmt', 'package': 'some.rpak'}])
        self.assertEqual(row['note'], f'Model. 1 file comes from some.rpak. Missing references: {WALL}')

    def test_files_of_a_vpk_are_not_missing(self):
        names = [('vmt', 'materials/unit/paint.vmt', ''), ('vtf', 'materials/unit/wall.vtf', '')]
        row = self.marked('some.vpk', vpk=names)
        self.assertEqual(row['missing_dependencies'], [])
        self.assertEqual(row['note'], 'Model. 2 files come from some.vpk.')

    def test_what_no_package_holds_stays_missing(self):
        row = self.marked('some.rpak', 'some.vpk', rpak=[('matl', 'material/unit/other_sknp.rpak', '0x12')])
        self.assertEqual(row, self.row())

    def test_a_patch_that_lists_its_base_again_is_no_second_material(self):
        again = [('matl', 'material/unit/paint_sknp.rpak', '0x12')] * 2
        self.assertEqual(self.marked('some.rpak', rpak=again)['missing_dependencies'], [WALL])
        self.assertEqual(
            port_resolution._packed_materials(
                [{'type': 'matl', 'asset_name': again[0][1], 'guid': '0x12', 'file_name': f} for f in ('a.rpak', 'a(01).rpak')],
                {'unit/paint_sknp'},
            ),
            {'unit/paint_sknp': {0x12: 'a(01).rpak'}},
        )

    def test_an_unclear_material_stays_missing(self):
        twice = [('matl', 'material/unit/paint_sknp.rpak', guid) for guid in ('0x12', '0x13')]
        self.assertEqual(self.marked('some.rpak', rpak=twice), self.row())


class Providers(unittest.TestCase):
    """An asset comes from the newest patch that has it, and of 2 other packages from the one with the newer time."""

    def test_the_package_that_the_game_would_use(self):
        with tempfile.TemporaryDirectory() as folder:
            inputs = [Path(folder) / n for n in ('a.rpak', 'a(02).rpak', 'a(11).rpak', 'b.rpak', 'c.rpak')]
            for path, made in zip(inputs, (90, 20, 30, 40, 10)):
                path.write_bytes(struct.pack('<4sIQ', b'RPak', 7, made))
            held = (('a.rpak', '0x1'), ('a.rpak', '0x2'), ('a(02).rpak', '0x1'), ('a(11).rpak', '0x3'),
                    ('b.rpak', '0x3'), ('b.rpak', '0x4'), ('c.rpak', '0x4'))
            rows = [{'guid': guid, 'file_name': name} for name, guid in held]
            found, places, shared = research_adapter._providers(rows, inputs)
        self.assertEqual({1: 'a(02).rpak', 2: 'a.rpak', 3: 'b.rpak', 4: 'b.rpak'},
                         {guid: row['file_name'] for guid, row in found.items()})
        self.assertEqual(({1: 1, 2: 0, 3: 3, 4: 3}, {1, 3, 4}), (places, shared))


class Reader(unittest.TestCase):
    """Packages are read the same way with and without the worker that starts a port."""

    def test_without_the_worker_the_given_program_reads(self):
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(research_adapter, '_HOST', None):
            program = Path(folder) / 'reader.exe'
            with self.assertRaisesRegex(ValueError, 'ReSearch is missing: .*reader.exe'):
                port_packages.extract_selection(program, ['a.rpak'], '0x1', folder)
            program.write_bytes(b'')
            with mock.patch.object(research_adapter, 'extract') as extract:
                port_packages.extract_selection(program, ['a.rpak'], '0x1', folder)
            self.assertEqual((program, ['a.rpak'], ['0x1'], folder), extract.call_args.args[:4])
            with mock.patch.object(research_adapter, 'validate') as validate:
                port_packages.validate_package('a.rpak', program, folder)
            self.assertEqual((program, 'a.rpak', folder), validate.call_args.args[:3])

    def test_the_running_program_counts_before_a_saved_path(self):
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(research_adapter, '_HOST', None):
            program = Path(folder).resolve() / 'running.exe'
            program.write_bytes(b'')
            research_adapter.install(program)
            self.assertEqual(program, research_adapter.host('C:/old/reader.exe'))

    def test_a_note_of_the_program_is_not_part_of_its_answer(self):
        code = "import sys; print('Game: x', file=sys.stderr, flush=True); print('{}'); sys.exit(int(sys.argv[1]))"
        with tempfile.TemporaryDirectory() as folder:
            log = Path(folder) / 'run.log'

            def run(code_back, **more):
                return port_packages.run_external([sys.executable, '-c', code, code_back], folder, log, **more)

            self.assertEqual('{}', run('0', answer=True))
            self.assertIn('Game: x', log.read_text(encoding='utf-8'))
            self.assertIn('Game: x', run('0'))
            with self.assertRaisesRegex(RuntimeError, 'Game: x'):
                run('3', answer=True)


if __name__ == '__main__':
    unittest.main()

"""A mod that is made again with nothing changed is the one of the last time, and any change makes it again."""

import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / part) for part in ('app/scripts', 'foundation/scripts', 'modules/ReDeploy/scripts')]
import bundled_kept  # noqa: E402
import bundled_made  # noqa: E402
import kept_results  # noqa: E402
import rut_paths  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402

tf2port._porter_modules()


class WholeMod(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.top, self.runs = Path(folder.name), 0
        for route in ('rut/app/a.py', 'rut/host.exe', 'mod/mod.json', 'game/paks/Win64/common.rpak', 'game/platform/scripts/a.nut', 'game/mods/Other/mod.vdf',
                      'game/r5apex.exe', 'source/vpk/a.vpk', 'mod/recipe.py', 'mod/payload/a.nut', 'rut/modules/RePort/porting/b.py', 'rut/foundation/c.py',
                      'rut/formats/profiles/formats/vpk.json', 'rut/plugins/p/profile/a.json', 'rut/mods/other/parts.json'):
            (path := self.top / route).parent.mkdir(parents=True, exist_ok=True)
            path.write_text(route)
        for patch in (mock.patch.multiple(rut_paths, ROOT=self.top / 'rut', WORKSPACE=self.top / 'ws', HOST=self.top / 'rut/host.exe'),
                      mock.patch.dict(os.environ, {bundled_made.CHILD: '', 'RUT_SETTINGS': str(self.top / 'settings.json')})):
            patch.start()
            self.addCleanup(patch.stop)

    def make(self, mod='a', addition=None, during=lambda folder: None):
        """(whether it was made, what was reported, its files)"""
        before, said = self.runs, []
        folder = self.top / f'out{len(list(self.top.glob("out*")))}' / 'output'

        def fill(report):
            self.runs += 1
            folder.mkdir(parents=True)
            (folder / 'a.rpak').write_bytes(b'made')
            during(folder)
            report('a warning')

        bundled_kept.whole({'id': mod, 'folder': self.top / 'mod', 'sources': ['s'], 'before': ['base']}, self.top / 'game', {'s': self.top / 'source'},
                           folder, said.append, addition, fill)
        return self.runs > before, said, {p.name: p.read_bytes() for p in folder.iterdir()}

    def test_nothing_changed(self):
        self.assertEqual(self.make(), (True, ['a warning'], {'a.rpak': b'made'}))
        made, said, files = self.make()
        self.assertEqual((made, said[0], files), (False, 'a warning', {'a.rpak': b'made'}))

    def test_each_input_makes_it_again(self):
        self.make()
        for route in ('rut/app/a.py', 'rut/host.exe', 'mod/mod.json', 'game/paks/Win64/common.rpak', 'game/platform/scripts/a.nut', 'game/mods/Other/mod.vdf',
                      'game/r5apex.exe', 'source/vpk/a.vpk', 'settings.json', 'game/mods/New/new.txt', 'mod/recipe.py', 'mod/payload/a.nut',
                      'rut/modules/RePort/porting/b.py', 'rut/foundation/c.py', 'rut/formats/profiles/formats/vpk.json', 'rut/plugins/p/profile/a.json',
                      'rut/mods/other/parts.json'):
            with self.subTest(route):
                (path := self.top / route).parent.mkdir(exist_ok=True)
                path.write_text(route + ' changed')
                self.assertTrue(self.make()[0])
                self.assertFalse(self.make()[0])
        (self.top / 'game/platform/scripts/a.nut').unlink()
        self.assertTrue(self.make()[0])
        self.assertTrue(self.make(addition='Other')[0])
        self.assertTrue(self.make('b')[0])

    def test_the_same_content_written_again_changes_nothing(self):
        self.make()
        for route in ('game/platform/scripts/a.nut', 'game/mods/Other/mod.vdf', 'rut/app/a.py', 'mod/mod.json'):
            os.utime(self.top / route, (1, 1))
        for route in ('game/platform/RUT-backups/1/receipt.json', 'game/platform/plugin.log', 'rut/app/__pycache__/a.pyc'):
            (self.top / route).parent.mkdir(parents=True, exist_ok=True)
            (self.top / route).write_text('x')
        self.assertFalse(self.make()[0])

    def test_only_changed_files_are_read(self):
        self.make()
        (self.top / 'game/platform/scripts/a.nut').write_text('other')
        with mock.patch.object(bundled_kept, 'sha256', side_effect=bundled_kept.sha256) as read:
            self.make()
        self.assertEqual([Path(call.args[0]).name for call in read.call_args_list], ['a.nut'])

    def test_a_needed_mod_that_is_still_being_made(self):
        import json

        place = self.top / 'base'
        with mock.patch.dict(os.environ, {bundled_made.CHILD: json.dumps({'base': str(place)})}):
            self.assertTrue(self.make()[0])
            self.assertTrue(self.make()[0])  # what it will hold is not known yet
            place.mkdir()
            self.assertTrue(self.make()[0])
            self.assertFalse(self.make()[0])

    def test_a_half_made_output_is_not_kept(self):
        def fail(folder):
            raise ValueError('planted after the first file')

        with self.assertRaises(ValueError):
            self.make(during=fail)
        self.assertEqual(self.make(), (True, ['a warning'], {'a.rpak': b'made'}))
        self.assertFalse(self.make()[0])

    def test_a_change_while_it_is_made(self):
        source, before = self.top / 'source/vpk/a.vpk', os.stat(self.top / 'source/vpk/a.vpk')
        self.make(during=lambda folder: source.write_text('another'))
        self.assertTrue(self.make()[0])
        source.write_text('source/vpk/a.vpk')
        os.utime(source, ns=(before.st_atime_ns, before.st_mtime_ns))
        self.assertTrue(self.make()[0])

    def test_a_file_in_use_does_not_stop_a_make(self):
        with mock.patch.object(bundled_kept, 'sha256', side_effect=PermissionError('in use')):
            (self.top / 'game/platform/scripts/a.nut').write_text('another')
            self.assertEqual(self.make(), (True, ['a warning'], {'a.rpak': b'made'}))
        self.assertTrue(self.make()[0])

    def test_a_failed_make_is_not_kept(self):
        def fail(_):
            raise ValueError('planted')

        with self.assertRaises(ValueError):
            bundled_kept.whole({'id': 'a', 'folder': self.top / 'mod', 'sources': []}, self.top / 'game', {}, self.top / 'failed', print, None, fail)
        self.assertTrue(self.make()[0])


if __name__ == '__main__':
    unittest.main()

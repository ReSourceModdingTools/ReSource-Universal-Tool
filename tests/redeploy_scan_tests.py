"""The list of installed mods while a running game adds and removes files."""

from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/ReDeploy/scripts'), str(ROOT / 'foundation/scripts')]
import universal_redeploy as redeploy  # noqa: E402


class Scan(unittest.TestCase):
    def test_a_file_that_goes_away_does_not_stop_the_list(self):
        with tempfile.TemporaryDirectory() as folder:
            game = Path(folder)
            (game / 'r5apex.exe').write_bytes(b'')
            mod = game / 'mods/Voices'
            mod.mkdir(parents=True)
            (mod / 'mod.vdf').write_text('"Mod"\n{\n\t"id"\t"Voices"\n\t"name"\t"Voices"\n}\n')
            stays, goes = mod / 'stays.txt', mod / 'goes.txt'
            stays.write_text('a')
            goes.write_text('b')
            walk = redeploy._walk

            def then_gone(*args):
                found = walk(*args)
                goes.unlink(missing_ok=True)
                return found

            with mock.patch.object(redeploy, '_walk', then_gone):
                mods = redeploy.scan(game, files=True)['mods']
        self.assertEqual([m['folder'] for m in mods], ['Voices'])
        self.assertEqual(mods[0]['ownership']['files'], 2)

    def test_the_mods_folder_is_walked_once(self):
        with tempfile.TemporaryDirectory() as folder:
            game = Path(folder)
            (game / 'r5apex.exe').write_bytes(b'')
            (game / 'mods/One/overrides').mkdir(parents=True)
            (game / 'mods/One/mod.vdf').write_text('"Mod"\n{\n\t"id"\t"One"\n\t"name"\t"One"\n}\n')
            with mock.patch.object(redeploy, '_walk', wraps=redeploy._walk) as walk:
                redeploy.scan(game)
        self.assertEqual(walk.call_count, 1)

    def test_the_list_is_read_again_only_after_a_change(self):
        with tempfile.TemporaryDirectory() as folder:
            game = Path(folder)
            (game / 'r5apex.exe').write_bytes(b'')
            mod = game / 'mods/One'
            mod.mkdir(parents=True)
            (mod / 'mod.vdf').write_text('"Mod"\n{\n\t"id"\t"One"\n\t"name"\t"One"\n}\n')
            order = game / 'mods/mods.vdf'
            order.write_text('"ModList"\n{\n\t"One"\t"1"\n}\n')
            with mock.patch.object(redeploy, '_scan', wraps=redeploy._scan) as read, redeploy.kept_list(game):
                first = redeploy.scan(game)
                first['mods'].clear()  # the list of 1 caller is its own
                for _ in range(5):
                    redeploy.scan(game)
                self.assertEqual(len(redeploy.scan(game)['mods']), 1)
                self.assertEqual(read.call_count, 1)
                order.write_text('"ModList"\n{\n\t"One"\t"0"\n}\n')  # as long as before
                self.assertFalse(redeploy.scan(game)['mods'][0]['enabled'])
                (mod / 'new.txt').write_text('x')
                self.assertEqual(redeploy.scan(game, files=True)['mods'][0]['ownership']['files'], 2)
                self.assertEqual(read.call_count, 3)
                kept = redeploy.scan(game)
            self.assertEqual(kept, redeploy.scan(game))  # the same as one that is read now
            self.assertFalse(redeploy._lists)

    def test_a_label_that_a_screen_in_the_world_shows_is_named(self):
        screen = '"VGUIScreens"\n{\n\tmine\n\t{\n\t\tpixelswide\t8\n\t\tpixelshigh\t8\n\t\tresfile\t"scripts/screens/mine.res"\n\t}\n}\n'
        layout = '"mine.res"\n{\n\tName\n\t{\n\t\tControlName\tLabel\n\t\tvisible\t%s\n\t}\n}\n'
        with tempfile.TemporaryDirectory() as folder:
            game = Path(folder)
            (game / 'r5apex.exe').write_bytes(b'')
            for name, visible in (('Shows', 1), ('Hides', 0)):
                top = game / 'mods' / name / 'overrides/scripts'
                (top / 'screens').mkdir(parents=True)
                (top.parents[1] / 'mod.vdf').write_text(f'"Mod"\n{{\n\t"id"\t"{name}"\n\t"name"\t"{name}"\n}}\n')
                (top / 'vgui_screens.txt').write_text(screen)
                (top / 'screens/mine.res').write_text(layout % visible)
            found = {m['id']: [i['message'] for i in m['issues'] if i['kind'] == 'visible_label'] for m in redeploy.scan(game)['mods']}
        self.assertEqual(found['Hides'], [])
        self.assertEqual(len(found['Shows']), 1)
        self.assertIn('shows 1 label in the 3D world', found['Shows'][0])


if __name__ == '__main__':
    unittest.main()

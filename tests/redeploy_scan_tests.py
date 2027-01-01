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
                goes.unlink()
                return found

            with mock.patch.object(redeploy, '_walk', then_gone):
                mods = redeploy.scan(game, files=True)['mods']
        self.assertEqual([m['folder'] for m in mods], ['Voices'])
        self.assertEqual(mods[0]['ownership']['files'], 2)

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

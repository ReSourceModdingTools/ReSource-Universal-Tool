"""ReConnect's preview draws the prompt's own values, never the defaults of the RUI. Needs a build and the game:

    set RUT_SEASON3 to the folder of the game that gets the mods.
    RUT_EXE names another build than build/resource_universal.exe.
"""

import os
from pathlib import Path
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
GAME = os.environ.get('RUT_SEASON3')
EXE = Path(os.environ.get('RUT_EXE') or ROOT / 'build/resource_universal.exe')


@unittest.skipUnless(GAME and EXE.is_file(), 'needs the game (RUT_SEASON3) and a build')
class PreviewValues(unittest.TestCase):
    def test_prompt_values_are_drawn(self):
        done = subprocess.run([EXE, 'rui-preview-values-self-test', Path(GAME) / 'paks/Win64', sys.executable],
                              stdin=subprocess.DEVNULL, capture_output=True, text=True, encoding='utf-8', errors='replace')
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)


if __name__ == '__main__':
    unittest.main()

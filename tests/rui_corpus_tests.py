"""Every RUI of Titanfall 2 converts. Needs both games:

    set RUT_TITANFALL2 to the folder of Titanfall 2 and RUT_SEASON3 to the folder of the game that gets the mods.
"""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE, GAME = os.environ.get('RUT_TITANFALL2'), os.environ.get('RUT_SEASON3')


@unittest.skipUnless(SOURCE and GAME, 'needs both games (RUT_TITANFALL2, RUT_SEASON3)')
class Corpus(unittest.TestCase):
    def test_every_widget_arrives_complete(self):
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder) / 'corpus'
            subprocess.run([sys.executable, ROOT / 'modules/ReInterface/rui/rui_corpus.py', '--source', SOURCE, '--game', GAME, '--out', out],
                           check=True, stdout=subprocess.DEVNULL)
            result = json.loads((out / 'corpus.json').read_text(encoding='utf-8'))
        self.assertGreater(result['total'], 0)
        self.assertEqual((result['widgets'], result['unread']), ({}, {}))


if __name__ == '__main__':
    unittest.main()

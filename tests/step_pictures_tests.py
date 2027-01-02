"""step-pictures: each step line in a growing log gets a picture, and a failed picture does not end the run.
Usage: python tests/step_pictures_tests.py"""
from pathlib import Path
from types import SimpleNamespace
from unittest import mock
import json
import sys
import tempfile
import threading
import time
import unittest

sys.path[:0] = [str(Path(__file__).resolve().parents[1] / p) for p in ('foundation/runtime_diagnostics', 'foundation/scripts')]
import runtime_diagnostics as live


class Steps(unittest.TestCase):
    def test_each_step(self):
        with tempfile.TemporaryDirectory() as folder:
            log, out, asked = Path(folder, 'log.txt'), Path(folder, 'out'), []
            log.write_text('[t] old OK\n')

            def picture(game, order):
                asked.append(order)
                if len(asked) == 2:
                    raise RuntimeError('no picture')
                Path(order['output']).mkdir()
                shot = Path(order['output'], '1.png')
                shot.write_bytes(b'p')
                return dict(pictures=[dict(file=str(shot))])

            def write():
                for text in ('[t] one OK\nother\n', '[t] two', ' MISS\n', '[t] three OK\n[t] four OK\n'):
                    time.sleep(0.2)
                    with log.open('a') as stream:
                        stream.write(text)

            args = SimpleNamespace(pattern=r'\[t\] \w+ (OK|MISS)', output=str(out), log=str(log), quiet=1, game='apex', game_root=folder)
            with (
                mock.patch.object(live, 'live_pictures', picture),
                mock.patch.object(live, 'game_layout', lambda *_: (folder, None)),
                mock.patch.object(live, 'emit', lambda value: value),
            ):
                threading.Thread(target=write).start()
                told = live.step_pictures(args)
            rows = [json.loads(line) for line in (out / 'steps.jsonl').read_text().splitlines()]
            self.assertEqual([r['steps'] for r in rows], [['[t] one OK'], ['[t] two MISS'], ['[t] three OK', '[t] four OK']])
            self.assertEqual([bool(r['file']) for r in rows], [True, False, True])
            self.assertEqual((told['pictures'], told['failed'], len(list(out.glob('*.png')))), (2, 1, 2))


if __name__ == '__main__':
    unittest.main()

"""The check of compiled effects with more packages and effects than fit on 1 command line."""

import json
from pathlib import Path
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(ROOT / 'modules/RePort/porting')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import efct_validate  # noqa: E402
import rut_scratch  # noqa: E402


class LongRequests(unittest.TestCase):
    def read(self, packages, guids, break_verb=None):
        """What the reader is asked, by verb, and the answer."""
        asked = {}

        def run(args, **_):
            self.assertLess(sum(map(len, args)), 32767)
            if args[1] == '--retriever-argv':
                args = [args[0], *json.loads(Path(args[2]).read_text(encoding='utf-8'))]
            asked[args[1]] = args[2:]
            if args[1] == break_verb:
                return mock.Mock(returncode=1, stdout='', stderr='bad package')
            if '--out' in args:
                Path(args[args.index('--out') + 1]).write_text('{"effects": []}', encoding='utf-8')
            return mock.Mock(returncode=0, stdout='{"total": 1}', stderr='')

        with rut_scratch.TemporaryDirectory() as work, mock.patch.object(efct_validate.subprocess, 'run', run):
            answer = efct_validate._run_native('host', packages, [{'guid': guid} for guid in guids], 0, Path(work))
        return asked, answer

    def test_every_package_and_effect_is_asked_for_in_1_run(self):
        packages = [f'C:/a folder with a long name/package {i}.rpak' for i in range(1000)]
        for guids in ([5], range(1, 3001)):
            with self.subTest(len(guids)):
                asked, answer = self.read(packages, guids)
                self.assertEqual(({'total': 1}, {'effects': []}), answer)
                for args in asked.values():
                    self.assertEqual(packages, args[:1000])
                    self.assertEqual([hex(guid) for guid in guids], [b for a, b in zip(args, args[1:]) if a == '--guid'])

    def test_the_cause_is_told(self):
        for verb in ('efct-report', 'efct-export'):
            with self.subTest(verb), self.assertRaisesRegex(ValueError, 'bad package'):
                self.read(['a.rpak'], [1], verb)


if __name__ == '__main__':
    unittest.main()

"""Preview values given by argument name reach the argument in both RUI versions."""

import sys
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(ROOT / 'modules/ReInterface/rui')]
from rui_argument_hash import argument_hash  # noqa: E402
from rui_preview_bindings import resolve_argument_keys  # noqa: E402


class NamedArguments(unittest.TestCase):
    def test_names_resolve_in_both_versions(self):
        for version in (30, 39):
            with self.subTest(version=version):
                cluster = {'first': 0, 'count': 2, 'multiplier': 247, 'addend': 4}
                rows = [
                    {'kind': 5, 'flags': 1, 'offset': offset,
                     'hash': f"{argument_hash(name, 1, 247, 4, version == 30) >> 4 & 0xFFFF:04x}"}
                    for name, offset in (('hackStartTime', 64), ('stageDuration', 72))
                ]
                manifest = {'native_version': version, 'argument_clusters': [cluster], 'argument_descriptors': rows}
                given = {'hackStartTime': 1.0, 'stageDuration': 2.0, '96': 3, 'notAnArgument': 4}
                self.assertEqual(resolve_argument_keys(manifest, given), {'64': 1.0, '72': 2.0, '96': 3})


if __name__ == '__main__':
    unittest.main()

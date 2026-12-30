"""The evaluator writes the binding schema that the preview reads: both take it from 1 file."""

import re
import sys
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
MODULE = ROOT / 'modules/ReInterface'
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(MODULE / 'rui')]
from rui_preview_bindings import preview_schemas  # noqa: E402


class PreviewSchema(unittest.TestCase):
    def test_current_schema_is_first_and_newest(self):
        schemas = preview_schemas()
        versions = [int(re.search(r'-v(\d+)$', schema)[1]) for schema in schemas]
        self.assertEqual(versions, sorted(set(versions), reverse=True))

    def test_no_code_names_a_schema_itself(self):
        named = [
            path.name
            for path in MODULE.rglob('*')
            if path.suffix in {'.py', '.inl', '.cpp', '.hpp'}
            and 'resource-rui-preview-bindings-v' in path.read_text(encoding='utf-8')
        ]
        self.assertEqual(named, [])


if __name__ == '__main__':
    unittest.main()

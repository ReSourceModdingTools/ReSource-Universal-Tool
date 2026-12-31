"""The generated pages of the manual say what the parsers and the bundled mods say.
Usage: python tests/manual_lists_tests.py"""

from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'app/tools'))
import manual_lists  # noqa: E402


class ManualLists(unittest.TestCase):
    def test_the_pages_are_current(self):
        for name, write in manual_lists.PAGES.items():
            with self.subTest(page=name):
                page = (manual_lists.LISTS / name).read_text(encoding='utf-8')
                self.assertTrue(page == write(), f'{name} is old. Run python app/tools/manual_lists.py')

    def test_every_forwarded_command_is_on_the_page(self):
        page = (manual_lists.LISTS / 'commands.md').read_text(encoding='utf-8')
        # catalog prints the same list as JSON.
        self.assertEqual([], [name for name in manual_lists.forwarded() if name != 'catalog' and f'`{name}' not in page])


if __name__ == '__main__':
    unittest.main()

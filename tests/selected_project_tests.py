"""A command without --project records in the project that is selected in the window.
Usage: python tests/selected_project_tests.py"""

import os
from pathlib import Path
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'app/scripts'), str(ROOT / 'foundation/scripts')]
import universal_worker  # noqa: E402
import universal_project_hooks  # noqa: E402


class SelectedProject(unittest.TestCase):
    def recorded_in(self, setting, environment=None):
        """The project file that a command reaches the project history with."""
        with (
            mock.patch.dict(os.environ, environment or {}),
            mock.patch.object(universal_worker, 'settings', return_value={**universal_worker.settings(), 'projectFile': setting}),
            mock.patch.object(universal_project_hooks, 'invoke', return_value=0) as invoke,
        ):
            for name in ('RESOURCE_UNIVERSAL_PROJECT', 'RESOURCE_PROJECT_RECORD'):
                if name not in (environment or {}):
                    os.environ.pop(name, None)
            universal_worker.main(['audio', 'nothing'])
        return Path(invoke.call_args.args[0])

    def test_the_selected_one(self):
        chosen = str(ROOT / 'mine.resource-project.json')
        self.assertEqual(Path(chosen), self.recorded_in(chosen))

    def test_the_environment_comes_first(self):
        chosen = str(ROOT / 'other.resource-project.json')
        self.assertEqual(Path(chosen), self.recorded_in('mine.json', {'RESOURCE_UNIVERSAL_PROJECT': chosen}))

    def test_the_default_without_a_choice(self):
        self.assertEqual('default.resource-project.json', self.recorded_in(None).name)


if __name__ == '__main__':
    unittest.main()

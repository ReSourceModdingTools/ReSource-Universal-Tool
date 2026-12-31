"""Which files a finished job adds to the project history, and how often the disk is asked, on made up data."""

import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / x) for x in ('app/scripts', 'foundation/scripts', 'formats/scripts', 'modules/Project/scripts')]
import universal_project as project  # noqa: E402
import universal_project_hooks as hooks  # noqa: E402


class Manifest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        self.clips = [f'animseq/{group}/clip_{n}.rseq' for group in ('walk', 'run') for n in range(40)]
        for route in self.clips:
            file = self.root / 'assets' / route
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(route.encode())
        self.manifest = self.root / 'build.json'
        self.write(self.clips)

    def write(self, routes):
        files = [{'_type': 'aseq', '_path': route} for route in routes]
        self.manifest.write_text(json.dumps({'name': 'x', 'version': 8, 'assetsDir': 'assets', 'files': files}))

    def test_each_folder_of_a_manifest_is_resolved_once(self):
        with patch.object(project, '_canonical', side_effect=project._canonical) as resolved:
            found = project.declared_companions(self.manifest)
        self.assertEqual([x.relative_to(self.root / 'assets').as_posix() for x in found], self.clips)
        self.assertLess(resolved.call_count, 6)

    def test_missing_file_and_route_out_of_the_folder(self):
        self.write(['animseq/walk/none.rseq'])
        with self.assertRaisesRegex(FileNotFoundError, 'Missing manifest asset'):
            project.declared_companions(self.manifest)
        for route in ('../x.rseq', '/x.rseq', 'a//x.rseq', 'c:/x.rseq', ''):
            self.write([route])
            with self.subTest(route), self.assertRaisesRegex(ValueError, 'Unsafe'):
                project.declared_companions(self.manifest)

    def test_files_of_a_finished_job(self):
        """All asset files below the folder, not those of tool folders or behind a link, and no plain metadata."""
        for route in ('.cache/a.rseq', '__pycache__/b.rseq', 'notes.txt'):
            file = self.root / route
            file.parent.mkdir(exist_ok=True)
            file.write_bytes(b'x')
        (self.root / 'numbers.json').write_text('{"a": 1}')
        if os.name == 'nt':
            import _winapi

            _winapi.CreateJunction(str(self.root / 'assets'), str(self.root / 'linked'))
        found = {x.relative_to(self.root).as_posix() for x in hooks._destination_files(project, [self.root])}
        self.assertEqual(found, {'build.json', *('assets/' + x for x in self.clips)})


if __name__ == '__main__':
    unittest.main()

"""A cleanup reads a project only when it can matter, and finds related paths as pathlib does."""

import itertools
import os
import stat
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
for part in ('app/scripts', 'foundation/scripts', 'modules/Project/scripts'):
    sys.path.insert(0, str(ROOT / part))
import universal_cleanup as cleanup  # noqa: E402
import universal_project_store as store  # noqa: E402


class CleanupPins(unittest.TestCase):
    def test_related_paths_are_those_pathlib_finds(self):
        paths = [Path('C:/', *parts) for n in range(4) for parts in itertools.product(('a', 'ab', 'A'), repeat=n)]
        for pins in itertools.combinations(paths[::3], 2):
            index = cleanup._Paths(pins)
            for path in paths:
                self.assertEqual(index.hold(path), any(path.is_relative_to(p) for p in pins), (pins, path))
                self.assertEqual(index.touch(path), any(p.is_relative_to(path) or path.is_relative_to(p) for p in pins), (pins, path))
        self.assertFalse(cleanup._Paths([]).touch('C:/a'))

    def test_store_knows_whether_a_path_matters_to_it(self):
        with tempfile.TemporaryDirectory() as folder:
            con = store.sqlite3.connect(Path(folder) / 'p')
            con.execute('CREATE TABLE artifacts(path_key TEXT)')
            con.execute('INSERT INTO artifacts VALUES(?)', (store.path_key(Path('C:/work/job/out.mdl')),))
            view = SimpleNamespace(con=con, _a={}, _a_new=[])
            asked = {'C:/work/job': True, 'C:/WORK/job/out.mdl': True, 'C:/work/job/out.mdl/x': True, 'C:/': True, 'C:/work/jo': False, 'C:/work/job2': False, 'D:/': False}
            for path, answer in asked.items():
                self.assertEqual(store.Session.touches(view, [Path(path)]), answer, path)
            con.close()

    def test_an_old_output_goes_whole_when_the_cache_shares_its_files(self):
        """A half removed output lost its report first and kept its files for good."""
        with tempfile.TemporaryDirectory() as folder:
            kept, output = Path(folder).resolve() / 'cache.dds', Path(folder).resolve() / 'output'
            (output / 'assets').mkdir(parents=True)
            kept.write_bytes(b'pixels')
            os.link(kept, output / 'assets/a.dds')
            kept.chmod(stat.S_IREAD)
            for name in ('report.json', cleanup.MARKER):
                (output / name).write_text('{}')
            cleanup._remove(output)
            self.assertFalse(output.exists())
            self.assertEqual(kept.read_bytes(), b'pixels')
            self.assertFalse(kept.stat().st_mode & stat.S_IWRITE)
            kept.chmod(stat.S_IWRITE)


if __name__ == '__main__':
    unittest.main()

"""The files of an earlier job, put into another folder: complete, unchanged and with the paths of that folder.
Usage: python tests/stage_files_tests.py"""

import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'app/scripts'))
import universal_stage_files as stage  # noqa: E402
import universal_cleanup as cleanup  # noqa: E402


class StageFiles(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.space = Path(temp.name).resolve()
        self.project = self.space / 'p.rsproject'
        self.old, self.new = self.space / 'old \u00e4 one', self.space / 'new \u00e4'

    def job(self, files, roots=None):
        """What a job that writes these files leaves in the project."""
        roots = roots or [self.old]
        earlier = stage.before(roots, self.project)
        for name, data in files.items():
            path = self.old / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        return stage.made(roots, earlier, self.project)

    def refused(self, files, why, roots=None, new=None):
        with self.assertRaisesRegex(stage.NotReusable, why):
            stage.place(roots or [self.old], new or [self.new], files)
        self.assertFalse(self.new.exists() and any(self.new.iterdir()))
        self.assertFalse([p for p in self.space.iterdir() if p.name.endswith('.tmp')])

    def test_every_file_and_every_spelling_of_the_folder(self):
        old, new = str(self.old), str(self.new)
        spelled = lambda p: '\n'.join((json.dumps(p + '\\a'), json.dumps(p, ensure_ascii=False), p, p.replace('\\', '/') + '/x'))
        beside = '\n' + old + 'r\\kept'
        files = self.job({'a/b.bin': bytes(range(256)), 'x.log': (spelled(old) + beside).encode(), 'c.json': b'{}'})
        self.assertTrue(files['whole'])
        names, renamer, placed = stage.place([self.old], [self.new], files)
        self.assertEqual((self.new / 'a/b.bin').read_bytes(), bytes(range(256)))
        self.assertEqual((self.new / 'x.log').read_bytes().decode(), spelled(new) + beside)
        self.assertEqual(renamer.value({'p': [old + '\\q', 1]}), {'p': [new + '\\q', 1]})
        self.assertTrue(stage.unchanged([self.new], placed))
        self.assertEqual({Path(p) for p in names.values()}, {p for p in self.new.rglob('*') if p.is_file()})

    def test_changed_and_deleted(self):
        files = self.job({'a.smd': b'1234', 'b.json': b'{}'})
        self.assertTrue(stage.unchanged([self.old], files))
        (self.old / 'a.smd').write_bytes(b'1235')
        self.assertFalse(stage.unchanged([self.old], files))
        self.refused(files, 'changed')
        (self.old / 'a.smd').unlink()
        self.assertFalse(stage.unchanged([self.old], files))
        self.refused(files, 'a.smd')

    def test_what_cannot_be_moved(self):
        name = str(self.old).encode()
        self.refused(self.job({'a.bin': b'\0' + name}), 'no text')
        text = b'at ' + name
        self.old = self.space / 'second'
        text = str(self.old).encode()
        digest = hashlib.sha256(text).hexdigest().encode()
        self.refused(self.job({'a.txt': text, 'b.txt': b'sha ' + digest}), 'digest')

    @unittest.skipUnless(sys.platform == 'win32', 'every name is allowed')
    def test_a_folder_name_windows_does_not_take(self):
        self.refused(self.job({'a.txt': b'1'}), 'a<b', new=[self.space / 'a<b'])

    def test_folder_with_files(self):
        files = self.job({'a.txt': b'1'})
        self.new.mkdir()
        stage.place([self.old], [self.new], files)
        with self.assertRaisesRegex(stage.NotReusable, 'files already'):
            stage.place([self.old], [self.new], files)
        self.old = self.space / 'shared'
        self.old.mkdir()
        (self.old / 'before.txt').write_bytes(b'0')
        files = self.job({'a.txt': b'1'})
        self.assertEqual([row[1] for row in files['rows']], ['a.txt'])
        self.assertFalse(files['whole'])

    def test_single_file(self):
        self.old.mkdir()
        target = self.old / 'm.rmdl'
        files = self.job({'m.rmdl': b'1'}, [target])
        self.assertTrue(files['whole'])
        stage.place([target], [self.new / 'n.rmdl'], files)
        self.assertEqual((self.new / 'n.rmdl').read_bytes(), b'1')
        target.unlink()
        self.assertFalse(self.job({'m.rmdl': b'1', 'm.vg': b'2'}, [target])['whole'])

    def test_report_inside_and_outside_of_the_folder(self):
        roots = [self.old, self.old / 'report.json']
        files = self.job({'a.txt': b'1', 'report.json': json.dumps(str(self.old)).encode()}, roots)
        self.assertTrue(files['whole'])
        stage.place(roots, [self.new, self.space / 'r.json'], files)
        self.assertEqual([p.name for p in self.new.iterdir()], ['a.txt'])
        self.assertEqual(json.loads((self.space / 'r.json').read_text()), str(self.new))
        third = self.space / 'third'
        stage.place(roots, [third, third / 'sub/r.json'], files)
        self.assertEqual(json.loads((third / 'sub/r.json').read_text()), str(third))

    def test_caches_and_project_files_are_no_result(self):
        self.project = self.old / 'p.rsproject'
        with cleanup.cache_session(self.old / 'cache'):
            pass
        files = self.job({'cache/jobs/a.bin': b'1', 'p.rsproject': b'2', cleanup.MARKER: b'3', 'a.txt': b'4'})
        self.assertEqual([row[1] for row in files['rows']], ['a.txt'])


if __name__ == '__main__':
    unittest.main()

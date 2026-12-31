"""compile --update replaces only what ReMDL itself wrote for the same input. Needs a built remdl.exe."""

from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from studio_break_tests import remdl, write_qc  # noqa: E402

RECORD = 'remdl-outputs.json'


def files(folder):
    return {p.relative_to(folder).as_posix(): p.read_bytes() for p in folder.rglob('*') if p.is_file()}


class Update(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.qc = write_qc(self.root / 'source', '')
        self.out = self.root / 'out'

    def compile(self, qc=None, *more, target='both'):
        return remdl('compile', '--target', target, '--out', self.out, '--update', *more, qc or self.qc)

    def passes(self, *args, **options):
        done = self.compile(*args, **options)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        return [Path(x) for x in done.stdout.splitlines() if x]

    def folders(self):
        return sorted(p.name for p in self.root.iterdir() if p.name != 'source')

    def test_own_output_is_brought_up_to_date(self):
        first = self.passes()
        before = files(self.out)
        self.qc.write_text(self.qc.read_text().replace('$mass 10', '$mass 90'))
        self.assertEqual(self.passes(), first)
        after = files(self.out)
        self.assertEqual(self.folders(), ['out'])
        self.assertEqual(set(after), set(before))
        self.assertNotEqual(after, before)
        self.assertNotIn(RECORD, {p.name for p in first})

    def test_failed_compile_keeps_the_result(self):
        self.passes()
        before = files(self.out)
        self.qc.write_text('$modelname "test/box.mdl"\n$body "body" "none.smd"\n')
        self.assertNotEqual(self.compile().returncode, 0)
        self.assertEqual(files(self.out), before)

    def test_file_in_use_keeps_the_result(self):
        written = self.passes()
        before = files(self.out)
        self.qc.write_text(self.qc.read_text().replace('$mass 10', '$mass 90'))
        with open(written[-1], 'rb'):  # Python's open lets nobody rename the file
            self.assertNotEqual(self.compile().returncode, 0)
        self.assertEqual(files(self.out), before)

    def test_other_files_stay_and_the_model_gets_a_number(self):
        self.assertEqual(remdl('compile', '--target', 'both', '--out', self.out, self.qc).returncode, 0)
        before = files(self.out)
        written = self.passes()
        self.assertTrue(all(p.is_relative_to(self.root / 'out_2') for p in written), written)
        self.assertEqual(self.passes(), written)
        self.assertEqual(files(self.out), before)
        self.assertEqual(self.folders(), ['out', 'out_2'])

    def test_changed_file_and_other_source_are_not_replaced(self):
        written = self.passes()
        other = write_qc(self.root / 'source/other', '')
        self.assertTrue(all(p.is_relative_to(self.root / 'out_2') for p in self.passes(other)))
        written[0].write_bytes(b'edited')
        self.assertTrue(all(p.is_relative_to(self.root / 'out_3') for p in self.passes()))
        self.assertEqual(written[0].read_bytes(), b'edited')

    def test_sequence_of_a_removed_clip_goes(self):
        text = self.qc.read_text().replace('$staticprop\n', '')
        self.qc.write_text(text + '$sequence "second" "box.smd"\n')
        self.passes(None, '--animation-assets', target='apex-s3')
        more = [x for x in files(self.out) if x.endswith('.rseq')]
        self.qc.write_text(text)
        kept = self.passes(None, '--animation-assets', target='apex-s3')
        self.assertLess(len([x for x in files(self.out) if x.endswith('.rseq')]), len(more))
        self.assertEqual({p for p in self.out.rglob('*') if p.is_file() and p.name != RECORD}, set(kept))

    def test_without_the_option_nothing_is_replaced(self):
        self.passes()
        before = files(self.out)
        done = remdl('compile', '--target', 'both', '--out', self.out, self.qc)
        self.assertIn('already exists', done.stderr)
        self.assertEqual(files(self.out), before)


if __name__ == '__main__':
    unittest.main()

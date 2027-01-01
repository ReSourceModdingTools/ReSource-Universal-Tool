"""The listing store: a package is listed once, until it, its patch chain or the reader changes."""
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'foundation/scripts'))
import package_listings


class PackageListings(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.host = self.file('reader.exe')
        self.packages = [self.file(n) for n in ('common.rpak', 'common(01).rpak', 'other.rpak')]
        self.asked = []

    def file(self, name, data=b'1'):
        path = self.root / name
        path.write_bytes(data)
        return path

    def rows(self, *packages):
        def read(paths):
            self.asked.append([Path(p).name for p in paths])
            return [
                {'type': 'matl', 'guid': '0x1', 'name': Path(p).name, 'package': p.replace('\\', '/'),
                 'dependencies': ['0x2'], 'blocker': 'depends on the other packages'}
                for p in paths
            ]

        return package_listings.listed(self.host, packages or self.packages, read, self.root / 'kept')

    def test_a_package_is_listed_once(self):
        first = self.rows()
        self.assertEqual(self.rows(*reversed(self.packages)), first[::-1])
        self.assertEqual(self.asked, [['common.rpak', 'common(01).rpak', 'other.rpak']])
        self.assertEqual(first[1], {'type': 'matl', 'guid': '0x1', 'name': 'common(01).rpak', 'dependencies': ['0x2'],
                                    'package': str(self.packages[1])})

    def test_a_change_of_the_chain_lists_the_whole_chain_again(self):
        self.rows()
        self.file('common.rpak', b'22')
        self.rows()
        self.assertEqual(self.asked[1:], [['common.rpak', 'common(01).rpak']])

    def test_another_reader_lists_everything_again(self):
        self.rows()
        self.file('reader.exe', b'22')
        self.rows()
        self.assertEqual(len(self.asked[1]), 3)

    def test_a_damaged_record_is_replaced(self):
        first = self.rows()
        for kept in (self.root / 'kept/listings').iterdir():
            kept.write_bytes(b'{"schema":')
        self.assertEqual(self.rows(), first)
        self.assertEqual(len(self.asked), 2)

    def test_a_package_that_changes_while_it_is_read_is_not_kept(self):
        def read(paths):
            self.file('other.rpak', b'333')
            return [{'type': 'matl', 'guid': '0x1', 'name': 'x', 'package': p, 'dependencies': []} for p in paths]

        package_listings.listed(self.host, [self.packages[2]], read, self.root / 'kept')
        self.rows(self.packages[2])
        self.assertEqual(self.asked, [['other.rpak']])

    def broken(self, *wanted, old=False, **kw):
        """The listing with other.rpak damaged. old: a reader that stops as a whole, as one that crashes does."""
        def read(paths):
            self.asked.append([Path(p).name for p in paths])
            rows = [{'type': 'matl', 'guid': '0x1', 'name': Path(p).name, 'package': p, 'dependencies': []}
                    for p in paths if 'other' not in p]
            if len(rows) == len(paths):
                return rows
            if old:
                raise RuntimeError('damaged')
            return package_listings.assets({'assets': rows, 'passed': False, 'unread': [
                {'package': p, 'error': 'damaged'} for p in paths if 'other' in p]})

        return package_listings.listed(self.host, wanted or self.packages, read, self.root / 'kept', **kw)

    def test_a_broken_package_is_named_and_the_others_are_listed(self):
        for old in (False, True):
            failed = {}
            rows = self.broken(old=old, failed=failed)
            self.assertEqual([r['name'] for r in rows], ['common.rpak', 'common(01).rpak'])
            self.assertEqual(failed, {self.packages[2]: 'damaged'})

    def test_a_broken_package_is_an_error_where_all_are_needed(self):
        with self.assertRaisesRegex(ValueError, r'other\.rpak: damaged') as caught:
            self.broken()
        self.assertEqual(len(caught.exception.rows), 2)
        with self.assertRaises(package_listings.Unread):
            self.broken()
        self.assertEqual(self.asked[1], ['other.rpak'])  # The good ones were kept, the broken one is read again.


if __name__ == '__main__':
    unittest.main()

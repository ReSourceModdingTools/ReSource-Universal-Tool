"""The listing store: a package is listed once, until it, its patch chain or the reader changes."""
from pathlib import Path
import sys
import os
import tempfile
import unittest
from unittest import mock
import unittest.mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'foundation/scripts'))
import package_listings

sys.path.append(str(Path(__file__).resolve().parents[1] / 'modules/ReDeploy/scripts'))
import universal_patch_lists  # noqa: E402,F401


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

    def names(self):
        """All packages the reader was asked for, each time it was."""
        return sorted(name for some in self.asked for name in some)

    def test_the_readers_share_a_list(self):
        """It reads one package after the other: all of them in 1 program use 1 core."""
        with mock.patch('universal_resources.pool_workers', lambda wanted, jobs, **_: min(jobs, 2)):
            self.rows()
        self.assertEqual(sorted(map(len, self.asked)), [1, 2])

    def test_an_empty_package_is_read_once(self):
        """A package without assets gives no rows, and was read again each time."""
        asked = []
        for _ in range(2):
            self.assertEqual(package_listings.listed(self.host, self.packages, lambda paths: asked.extend(paths) or [], self.root / 'kept'), [])
        self.assertEqual(len(asked), 3)

    def test_what_is_kept_is_read_and_the_folder_listed_once(self):
        first = self.rows()
        self.rows()
        with mock.patch.object(package_listings.json, 'loads', side_effect=AssertionError('read again')), \
                mock.patch.object(Path, 'glob', side_effect=AssertionError('listed again')):
            again = self.rows()
        again[0]['name'] = 'changed by a caller'
        self.assertEqual(self.rows(), first)

    def test_a_package_is_listed_once(self):
        first = self.rows()
        self.assertEqual(self.rows(*reversed(self.packages)), first[::-1])
        self.assertEqual(self.names(), ['common(01).rpak', 'common.rpak', 'other.rpak'])
        self.assertEqual(first[1], {'type': 'matl', 'guid': '0x1', 'name': 'common(01).rpak', 'dependencies': ['0x2'],
                                    'package': str(self.packages[1])})

    def test_a_copy_of_hard_links_is_not_listed_again(self):
        """The same files in another folder, as a test copy of a game has them."""
        first, copy = self.rows(), self.root / 'copy'
        copy.mkdir()
        for package in self.packages:
            os.link(package, copy / package.name)
        again = self.rows(*(copy / package.name for package in self.packages))
        self.assertEqual(len(self.names()), 3)
        self.assertEqual([row['name'] for row in again], [row['name'] for row in first])
        self.assertEqual({Path(row['package']).parent for row in again}, {copy})

    def test_an_installed_copy_is_not_listed_again(self):
        """An install copies the packages of a mod, and the copies have another time."""
        import shutil
        self.rows()
        copy = self.root / 'copy'
        copy.mkdir()
        pairs = [(package, Path(shutil.copyfile(package, copy / package.name))) for package in self.packages]
        for _, target in pairs:
            os.utime(target, ns=(10**18, 10**18))
        package_listings.copied(self.host, pairs[1:], folder=self.root / 'kept')  # the chain of the first two is not complete
        self.rows(pairs[2][1])
        self.assertEqual(len(self.names()), 3)
        self.rows(pairs[1][1])
        self.assertEqual(len(self.names()), 4)
        self.asked.clear()
        for _, target in pairs:
            os.utime(target, ns=(2 * 10**18, 2 * 10**18))
        package_listings.copied(self.host, pairs, folder=self.root / 'kept')
        self.rows(*(target for _, target in pairs))
        self.assertEqual(self.names(), [])

    def test_a_change_of_the_chain_lists_the_whole_chain_again(self):
        self.rows()
        self.asked.clear()
        self.file('common.rpak', b'22')
        self.rows()
        self.assertEqual(self.names(), ['common(01).rpak', 'common.rpak'])

    def test_another_reader_lists_everything_again(self):
        self.rows()
        self.file('reader.exe', b'22')
        self.rows()
        self.assertEqual(len(self.names()), 6)

    def test_a_new_program_with_the_same_reader_reads_nothing(self):
        """928 program runs of each install went into lists that the new program would make just the same."""
        told = {'list': 'a', 'decode': 'b'}

        def answer(command, **_):
            self.assertEqual(command[1:], ['part-versions'])
            return mock.Mock(returncode=0, stdout=package_listings.json.dumps(told))

        drawn = []

        def read(path):
            drawn.append(path.name)
            return ['picture']

        def all_of_it():
            self.rows()
            package_listings.remembered(self.host, self.packages[2], 'pictures', read, self.root / 'kept')
            return len(self.names()), len(drawn)

        with mock.patch.object(package_listings.subprocess, 'run', side_effect=answer) as run:
            self.assertEqual(all_of_it(), (3, 1))
            self.file('reader.exe', b'22')
            self.assertEqual(all_of_it(), (3, 1))
            package_listings._versions.clear()  # as in another process
            self.assertEqual(all_of_it(), (3, 1))
            self.assertEqual(run.call_count, 2)  # each program is asked once
            told['list'] = 'c'
            self.file('reader.exe', b'333')
            self.assertEqual(all_of_it(), (6, 1))
            told['decode'] = 'd'
            self.file('reader.exe', b'4444')
            self.assertEqual(all_of_it(), (6, 2))

    def test_a_package_that_cannot_be_read_is_looked_at_once(self):
        """Its cause is kept as the rows of the others are, but only one that the reader gives again."""
        bad, causes = self.packages[2], ['not for this reader', 'no memory']

        def read(paths):
            self.asked.append([Path(p).name for p in paths])
            if str(bad) in paths:
                raise package_listings.Unread([], {str(bad): causes.pop(0) if len(causes) > 1 else causes[0]})
            return [{'type': 'matl', 'guid': '0x1', 'name': 'a', 'package': p, 'dependencies': []} for p in paths]

        def listed():
            failed = {}
            package_listings.listed(self.host, [bad], read, self.root / 'kept', failed)
            return failed

        self.assertEqual(listed(), {bad: 'not for this reader'})  # the 2nd look says something else: not kept
        self.assertEqual(len(self.asked), 2)
        self.assertEqual(listed(), {bad: 'no memory'})
        self.assertEqual(len(self.asked), 4)
        self.assertEqual(listed(), {bad: 'no memory'})
        self.assertEqual(len(self.asked), 4)  # known now
        with self.assertRaisesRegex(package_listings.Unread, 'no memory'):
            package_listings.listed(self.host, [bad], read, self.root / 'kept')
        self.file('other.rpak', b'22')
        listed()
        self.assertEqual(len(self.asked), 6)

    def test_a_patch_the_game_never_opens_stops_nothing(self):
        def read(paths):
            raise package_listings.Unread([], {p: 'made for another base' for p in paths if '(01)' in p})

        def listed():
            return package_listings.listed(self.host, self.packages, read, self.root / 'kept')

        with self.assertRaises(package_listings.Unread):
            listed()
        self.file(package_listings.PATCH_LIST)
        for entries, used in (({}, False), ({'common.rpak': 1}, True), ({'common.rpak': 2}, True)):
            with self.subTest(entries), unittest.mock.patch('universal_patch_lists.read', lambda path: {'entries': entries}):
                # A list that names a file which is not there says nothing about the others.
                if used:
                    self.assertRaises(package_listings.Unread, listed)
                else:
                    self.assertEqual(listed(), [])

    def test_a_patch_with_only_its_table_counts_as_not_read(self):
        row = {'type': 'matl', 'guid': '0x1', 'name': 'a', 'dependencies': []}
        document = {'assets': [row | {'package': 'a.rpak'}, row | {'package': 'a(02).rpak'}],
                    'tables_only': [{'package': 'a(02).rpak', 'cause': 'for another a.rpak'}]}
        with self.assertRaises(package_listings.Unread) as caught:
            package_listings.assets(document)
        self.assertEqual([r['package'] for r in caught.exception.rows], ['a.rpak'])
        self.assertEqual(caught.exception.failed, {'a(02).rpak': 'for another a.rpak'})

    def test_a_damaged_record_is_replaced(self):
        first = self.rows()
        for kept in (self.root / 'kept/listings').iterdir():
            kept.write_bytes(b'{"schema":')
        self.assertEqual(self.rows(), first)
        self.assertEqual(len(self.names()), 6)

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

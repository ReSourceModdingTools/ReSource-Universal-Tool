"""What an inspection says about files that hold no single asset."""
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / name) for name in ('foundation/scripts', 'modules/RePackage/packing')]

import asset_inspection


class Inspection(unittest.TestCase):
    def said(self, name, data):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / name
            path.write_bytes(data)
            found = asset_inspection.inspect(path, 8)
        self.assertFalse(found['verified'])
        return found['error']

    def test_a_package_is_named_by_its_content(self):
        self.assertIn('This RPAK is a package of assets', self.said('a.rpak', b'RPak\x08\0' + bytes(90)))
        self.assertIn('This VPK is a package of assets', self.said('renamed.bin', bytes.fromhex('3412aa55') + bytes(20)))

    def test_other_files_say_which_kind_has_no_conversion(self):
        self.assertIn('.rpak files have no conversion', self.said('text.rpak', b'text'))
        self.assertIn('.xyz files have no conversion', self.said('a.xyz', b''))
        self.assertIn('without an extension', self.said('plain', b'data'))

    def test_damaged_json_names_its_file(self):
        for data in (b'', b'text', b'{"a": ', b'\xff\xfe'):
            with self.subTest(data):
                self.assertIn('a.json is not readable JSON', self.said('a.json', data))


if __name__ == '__main__':
    unittest.main()

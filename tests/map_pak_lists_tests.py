"""Pak lists of a mod and the memory of model packages, as ReDeploy reads them. Authored files only."""

import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'foundation/scripts'))
import rut_paths  # noqa: E402,F401
import universal_redeploy as redeploy  # noqa: E402
from universal_rpak_models import models_past_memory  # noqa: E402

LIST = '"LevelSet"\n{{\n\t"PakList"\n\t{{\n\t\t"{}" "1"\n\t}}\n}}\n'


def package(first, second):
    """2 static props whose data lies in 1 slab; each is copied with 4,096 bytes."""
    names = 2 * 0x60
    headers = bytearray(names + 16)
    headers[names : names + 5], headers[names + 8 : names + 14] = b'first', b'second'
    for i in range(2):
        struct.pack_into('<II', headers, i * 0x60 + 0x10, 0, names + 8 * i)
        struct.pack_into('<II', headers, i * 0x60 + 0x30, i + 1, 0)
        struct.pack_into('<I', headers, i * 0x60 + 0x48, 4096)
    body = struct.pack('<IIQIIQ', 0, 8, len(headers), 1, 4, first + second)
    body += struct.pack('<9I', 0, 8, len(headers), 1, 4, first, 1, 4, second)
    for i in range(2):
        body += bytes(16) + struct.pack('<II', 0, i * 0x60) + bytes(48) + struct.pack('<I4s', 10, b'mdl_')
    body += headers + bytes(first + second)
    head = bytearray(128)
    struct.pack_into('<4sH', head, 0, b'RPak', 8)
    struct.pack_into('<Q', head, 24, 128 + len(body))
    struct.pack_into('<Q', head, 48, 128 + len(body))
    struct.pack_into('<5H', head, 72, 0, 0, 2, 3, 0)
    struct.pack_into('<II', head, 84, 0, 2)
    return bytes(head) + body


class Lists(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.game = Path(folder.name)
        self.mod = self.game / redeploy.MODS_DIR / 'folder_name'
        self.write('mod.vdf', '"Mod" { "id" "another.id" }')

    def write(self, route, content):
        path = self.mod / route
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content if isinstance(content, bytes) else content.encode())

    def paks(self):
        platforms, _, issues = redeploy._paks(self.game, self.mod, {})
        return platforms['Win64'], issues

    def test_own_place_is_read_and_shared_place_hides_it(self):
        self.write('paks/Win64/a.rpak', package(4096, 4096))
        self.write('mods/folder_name/scripts/levels/settings/mp_fixture.kv', LIST.format('a.rpak'))
        row, issues = self.paks()
        self.assertEqual(row['levels'], {'mp_fixture': [{'pak': 'a.rpak', 'context': 'client'}]})
        self.assertEqual((row['unlisted'], issues), ([], []))
        self.write('scripts/levels/settings/mp_fixture.kv', LIST.format('b.rpak'))
        row, issues = self.paks()
        self.assertEqual([r['pak'] for r in row['levels']['mp_fixture']], ['b.rpak'])

    def test_install_under_another_name_keeps_the_own_place(self):
        self.write('mods/folder_name/scripts/levels/settings/mp_fixture.kv', LIST.format('a.rpak'))
        game = self.game / 'game'
        (game / redeploy.MODS_DIR).mkdir(parents=True)
        plan = redeploy.install_plan(game, self.mod, folder='other_name')
        self.assertEqual({route for _, route in plan['_writes']}, {
            f'{redeploy.MODS_DIR}/other_name/mod.vdf',
            f'{redeploy.MODS_DIR}/other_name/mods/other_name/scripts/levels/settings/mp_fixture.kv'})

    def test_model_data_past_the_end(self):
        self.write('paks/Win64/a.rpak', package(4096, 1000))
        self.write('paks/Win64/b.rpak', package(100, 4096))  # short, with room behind it
        self.assertEqual(models_past_memory(self.mod / 'paks/Win64/a.rpak'), [('second', 3096)])
        self.assertEqual(models_past_memory(self.mod / 'paks/Win64/b.rpak'), [])
        issues = self.paks()[1]
        self.assertEqual([(i['kind'], i['path']) for i in issues], [('model_data_past_end', 'paks/Win64/a.rpak')])


if __name__ == '__main__':
    unittest.main()

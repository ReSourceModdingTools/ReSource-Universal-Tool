"""The maps of installed mods in the game's own lists of map names."""
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
for folder in ('modules/ReBuild/scripts', 'modules/ReDeploy/scripts', 'foundation/scripts'):
    sys.path.insert(0, str(ROOT / folder))
import universal_map_names as map_names  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402

LIST = map_names.profile()['lists'][0]
RULES = {**redeploy.OVERRIDES, 'mods_dir': redeploy.MODS_DIR, 'settings_file': redeploy.SETTINGS_FILE}
TEXT = 'global enum eMaps\n{\n\tmp_box, //0 } _MAP_COUNT\n\tmp_lobby //1\n\n\t_MAP_COUNT //LAST\n}\nglobal enum eOther { _MAP_COUNT }\n'
MADE = f"mods/{map_names.profile()['folder']}"


class MapNames(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.game = Path(folder.name).resolve()
        (self.game / 'mods').mkdir()

    def put(self, route, text=''):
        path = self.game / route
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode())

    def plan(self, *folders):
        value = map_names.plan(self.game, folders, RULES)
        for route, data in value['writes'].items():
            self.put(route, data.decode()) if data is not None else (self.game / route).unlink()
        return value

    def test_every_way_a_mod_holds_a_map(self):
        self.put('platform/' + LIST['file'], TEXT)
        self.put('mods/A/maps/mp_loose.bsp')
        self.put('mods/B/vpk/englishclient_mp_packed.bsp.pak000_dir.vpk')
        self.put('mods/B/vpk/server_mp_packed.bsp.pak000_dir.vpk')
        self.put('mods/C/resource_requirements.json', '{"files": [{"pak": "a.rpak", "paths": ["maps/mp_rpak.bsp", "scripts/x.nut"]}]}')
        self.put('mods/D/maps/mp_lobby.bsp')
        value = self.plan('A', 'B', 'C', 'D')
        self.assertEqual(value['maps'], ['mp_loose', 'mp_packed', 'mp_rpak'])
        made = (self.game / MADE / 'overrides' / LIST['file']).read_text()
        self.assertEqual(made, TEXT.replace('\t_MAP_COUNT //LAST', '\tmp_loose,\n\tmp_packed,\n\tmp_rpak,\n\t_MAP_COUNT //LAST'))
        self.assertEqual(self.plan('A', 'B', 'C', 'D')['writes'], {})
        self.assertEqual(self.plan('D')['maps'], [])
        self.assertFalse(list((self.game / MADE).rglob('*.*')))

    def test_a_game_without_the_list_gets_nothing(self):
        self.put('mods/A/maps/mp_loose.bsp')
        self.assertEqual(self.plan('A')['writes'], {})
        self.put('platform/' + LIST['file'], 'global enum ePlaylists\n{\n\t_MAP_COUNT\n}\n')
        self.assertEqual(self.plan('A')['writes'], {})

    def test_names_and_layouts(self):
        self.put('platform/' + LIST['file'], 'enum eMaps { mp_box, _MAP_COUNT }\r\n')
        self.put('mods/A/maps/mp-new.bsp')
        self.put('mods/A/maps/mp_new.bsp')
        self.put('mods/Broken/resource_requirements.json', '{')
        value = self.plan('A', 'Broken')
        self.assertEqual((value['maps'], len(value['warnings'])), (['mp_new'], 2))
        self.assertEqual((self.game / MADE / 'overrides' / LIST['file']).read_bytes(), b'enum eMaps { mp_box, mp_new, _MAP_COUNT }\r\n')


if __name__ == '__main__':
    unittest.main()

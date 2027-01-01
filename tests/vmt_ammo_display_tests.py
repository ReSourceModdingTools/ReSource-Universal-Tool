import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'foundation/scripts'))
import rut_paths  # noqa: E402

sys.path.insert(0, str(rut_paths.ROOT / 'modules/RePort/porting'))
import port_materials  # noqa: E402
import port_vmt_live  # noqa: E402
from port_vmt_basic_model import inspect_basic  # noqa: E402
from port_vmt_declared import digit_frame  # noqa: E402

DIGIT = '''"Basic" { "$basetexture" "numbers" "$translucent" "1" "$decal" 1 "$ammo" "7" "$frames" "[16 1]" "$start" "[0 0]"
"Proxies" { "ClipAmmo" { "resultVar" "$ammo" } "ClipAmmoColor" { "resultVar" "$color" }
"NumericCounterAtlasFrame" { "value" "$ammo" "digitIndex" "1" "resultAtlasFrameIndexVar" "$start[0]" }
"TextureAtlas" { "frameSize" "$frames" "frameStart" "$start" "resultVar" "$basetexturetransform" } } }'''
CHARGE = '''"UnlitTwoTexture" {{ "$basetexture" "a" "$texture2" "b" "$translucent" 1 "$additive" 1
"Proxies" {{ "{proxy}" {{ "resultVar" "$alpha" }} }} }}'''


class AmmoDisplays(unittest.TestCase):
    def test_a_digit_has_its_cell_of_the_atlas(self):
        """Cell 0 is blank and 1 to 10 are the digits. Leading zeros stay blank, a single 0 does not."""
        self.assertEqual([digit_frame(*x) for x in ((0, 0), (7, 0), (7, 1), (70, 1), (70, 0), (105, 1))], [1, 8, 0, 8, 1, 1])

    def test_a_counter_is_left_to_the_material_that_follows_the_game(self):
        with self.assertRaisesRegex(ValueError, 'running game'):
            inspect_basic(port_materials.parse_vmt(DIGIT))

    def test_a_counter_brings_its_proxies_and_its_values(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'counter.vmt'
            path.write_text(DIGIT)
            found = port_materials.inspect_material(path, folder, draw_family='sknp')
        self.assertTrue(found['supported'], found.get('error'))
        self.assertFalse([n for n in found['notes'] if 'not connected' in n])
        live = found['parameters']['live']
        self.assertEqual(live['inputs'], ['clipammo', 'clipammocolor'])
        data = port_vmt_live.uber(live, found['parameters'])
        values, sinks, text = port_vmt_live.read(data)
        self.assertEqual(len(data) % 16, 0)
        self.assertEqual(len(values), port_vmt_live.VALUES)
        self.assertEqual(sinks, {'$basetexturetransform': (0, 'matrix'), '$color': (64, 'vector')})
        again = port_materials.parse_vmt(text)
        self.assertEqual([p['name'] for p in again['proxies']], [p['name'] for p in port_materials.parse_vmt(DIGIT)['proxies']])
        self.assertNotIn('$basetexture', again['values'])

    def test_a_material_without_such_proxies_has_no_live_values(self):
        plain = port_materials.parse_vmt('"Basic" { "$basetexture" "a" "Proxies" { "TextureScroll" '
                                         '{ "texturescrollvar" "$basetexturetransform" "texturescrollrate" "1" } } }')
        self.assertIsNone(port_vmt_live.plan(plain))
        self.assertIsNone(port_vmt_live.read(bytes(16)))


class ChargeContract(unittest.TestCase):
    def test_only_the_charge_is_bound(self):
        with tempfile.TemporaryDirectory() as folder:
            for proxy, bound in (('WeaponChargeFraction', 'sknp-charge-v1'), ('HoloSight', None)):
                path = Path(folder) / (proxy + '.vmt')
                path.write_text(CHARGE.format(proxy=proxy))
                found = port_materials.inspect_material(path, folder, runtime_proxy_contract='sknp-charge-v1')
                self.assertEqual((found['supported'], found.get('runtime_proxy_contract')), (True, bound), found.get('error'))


if __name__ == '__main__':
    unittest.main()

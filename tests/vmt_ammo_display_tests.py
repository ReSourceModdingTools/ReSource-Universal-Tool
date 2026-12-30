import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'foundation/scripts'))
import rut_paths  # noqa: E402

sys.path.insert(0, str(rut_paths.ROOT / 'modules/RePort/porting'))
import port_materials  # noqa: E402
from port_vmt_basic_model import inspect_basic  # noqa: E402

DIGIT = '''"Basic" {{ "$basetexture" "numbers" "$translucent" "1" "$decal" 1 "$ammo" "{count}" "$frames" "[16 1]" "$start" "[0 0]"
"Proxies" {{ "ClipAmmo" {{ "resultVar" "$ammo" }}
"NumericCounterAtlasFrame" {{ "value" "$ammo" "digitIndex" "1" "resultAtlasFrameIndexVar" "$start[0]" }}
"TextureAtlas" {{ "frameSize" "$frames" "frameStart" "$start" "resultVar" "$basetexturetransform" }} }} }}'''
CHARGE = '''"UnlitTwoTexture" {{ "$basetexture" "a" "$texture2" "b" "$translucent" 1 "$additive" 1
"Proxies" {{ "{proxy}" {{ "resultVar" "$alpha" }} }} }}'''


class AmmoDisplays(unittest.TestCase):
    def test_a_digit_shows_its_frame_of_the_atlas(self):
        found = inspect_basic(port_materials.parse_vmt(DIGIT.format(count=7)))
        self.assertEqual((found['scale'], found['scroll'], found['depth_bias']), ((1 / 16, 1.0), (0.0, 0.0), True))

    def test_another_first_frame_is_refused(self):
        with self.assertRaisesRegex(ValueError, 'another frame'):
            inspect_basic(port_materials.parse_vmt(DIGIT.format(count=70)))


class ChargeContract(unittest.TestCase):
    def test_only_the_charge_is_bound(self):
        import tempfile
        from pathlib import Path
        with tempfile.TemporaryDirectory() as folder:
            for proxy, bound in (('WeaponChargeFraction', 'sknp-charge-v1'), ('HoloSight', None)):
                path = Path(folder) / (proxy + '.vmt')
                path.write_text(CHARGE.format(proxy=proxy))
                found = port_materials.inspect_material(path, folder, runtime_proxy_contract='sknp-charge-v1')
                self.assertEqual((found['supported'], found.get('runtime_proxy_contract')), (True, bound), found.get('error'))


if __name__ == '__main__':
    unittest.main()

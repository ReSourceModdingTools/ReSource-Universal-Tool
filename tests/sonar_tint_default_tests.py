"""A material with EntitySonarColor converts without a draw binder and gets the tint of an entity without a team."""

from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest

ROOT = Path(__file__).resolve().parents[1]
PORT = ROOT / 'modules' / 'RePort' / 'porting'
sys.path[:0] = [str(PORT), str(PORT / 'shader_tool'), str(PORT / 'shader_tool' / 'converter-prototype')]

from port_vmt_opaque_model import SHADERS, _color_wrapper, inspect_opaque  # noqa: E402


def material(**extra):
    values = {
        '$nodecal': '1',
        '$allowoverbright': '1',
        '$no_fullbright': '1',
        '$allowdiffusemodulation': '0',
        '$basetexture': 'a',
        '$texture2': 'b',
        '$low': '0',
        '$high': '0',
        '$rate': '0',
        '$ours': '[0 0 1]',
        '$theirs': '[1 0 0]',
        **extra,
    }
    noise = {'mean': '2', 'halfwidth': '4', 'minval': '1', 'maxval': '2'}
    proxies = (
        ('entitysonarcolor', {'sameteamcolorvar': '$ours', 'otherteamcolorvar': '$theirs', 'resultvar': '$color2'}),
        (
            'animatedtexture',
            {
                'animatedtexturevar': '$basetexture',
                'animatedtextureframenumvar': '$frame',
                'animatedtextureframerate': '24',
            },
        ),
        ('texturescroll', {'texturescrollvar': '$basetexturetransform', 'texturescrollrate': '0.2'}),
        ('gaussiannoise', {**noise, 'resultvar': '$low'}),
        ('gaussiannoise', {**noise, 'resultvar': '$high'}),
        ('sine', {'sineperiod': '.15', 'sinemin': '$low', 'sinemax': '$high', 'resultvar': '$rate'}),
        ('texturescroll', {'texturescrollvar': '$texture2transform', 'texturescrollrate': '$rate'}),
    )
    return {
        'shader': 'unlittwotexture',
        'values': values,
        'other_blocks': [],
        'proxies': [{'name': name, 'values': fields} for name, fields in proxies],
    }


class SonarTint(unittest.TestCase):
    def test_unbound_material_has_the_tint_of_an_entity_without_a_team(self):
        self.assertEqual(inspect_opaque(material())['layer_tints'][1], [1, 0, 0])
        self.assertEqual(inspect_opaque(material(**{'$color2': '[3 2 1]'}))['layer_tints'][1], [1, 0, 0])
        neutral = material(**{'$nobody': '[0.5 0.25 0]'})
        neutral['proxies'][0]['values']['neutralteamcolorvar'] = '$nobody'
        self.assertEqual(inspect_opaque(neutral)['layer_tints'][1], [0.5, 0.25, 0])
        self.assertNotIn('bound_sonar_input', inspect_opaque(material()))

    def test_the_contract_still_asks_for_a_binder(self):
        profile = inspect_opaque(material(), runtime_proxy_contract='rgdp-sonar-tint-v1')
        self.assertIn('bound_sonar_input', profile)
        self.assertNotIn('layer_tints', profile)

    def test_both_shaders_compile(self):
        atlas = {'frame_count': 4, 'columns': 2, 'wrap_s': True, 'wrap_t': True}
        atlas.update(uv_origin=(0, 0), uv_scale=(0.5, 0.5), uv_cell_step=(0.5, 0.5))
        for contract in (None, 'rgdp-sonar-tint-v1'):
            profile = inspect_opaque(material(), runtime_proxy_contract=contract)
            with self.subTest(contract=contract), TemporaryDirectory() as folder:
                path = _color_wrapper(Path(folder), SHADERS, profile, atlas)
                self.assertGreater(path.stat().st_size, 0)


if __name__ == '__main__':
    unittest.main()

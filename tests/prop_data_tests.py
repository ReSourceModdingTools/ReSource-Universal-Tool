"""Prop settings of $keyvalues: reading, explaining and writing."""

from pathlib import Path
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/ReMDL/scripts'))
import model_prop_data as prop  # noqa: E402

QC = '''$modelname "props/barrel.mdl"
// $keyvalues { comment 1 }
$keyvalues
{
	prop_data
	{
		"base" "Metal.Small" // keep this
		"health" "5"
		"unknown_key" "7"
	}
	"other_tool" { "a" "b" }
}
$sequence idle "idle"
'''
CLASSES = {'Metal.Small': {'health': '40', 'dmg.bullets': '0.5', 'base': 'Metal'}, 'Metal': {'dmg.club': '2'}}


def read(text):
    return prop.settings(prop.qc_block(text).children)


class PropData(unittest.TestCase):
    def test_read(self):
        self.assertEqual(read(QC), {'prop_data': {'base': 'Metal.Small', 'health': '5', 'unknown_key': '7'}})

    def test_base_chain_loses_to_the_model(self):
        values = prop.effective(read(QC)['prop_data'], CLASSES)
        self.assertEqual((values['health'], values['dmg.bullets'], values['dmg.club']), ('5', '0.5', '2'))

    def test_write_keeps_everything_else(self):
        changes = prop.checked_changes(
            {'prop_data': {'health': 20, 'base': None, 'explosive_damage': 50}, 'fire_interactions': {'flammable': 'yes'}}
        )
        text = prop.with_settings(QC.replace(' // keep this', ''), changes)
        self.assertEqual(
            read(text),
            {
                'prop_data': {'health': '20', 'unknown_key': '7', 'explosive_damage': '50'},
                'fire_interactions': {'flammable': 'yes'},
            },
        )
        for kept in ('// $keyvalues { comment 1 }', '"other_tool" { "a" "b" }', '$sequence idle "idle"'):
            self.assertIn(kept, text)
        self.assertEqual(prop.with_settings(QC, {}), QC)
        self.assertIn('// keep this', prop.with_settings(QC, {'prop_data': {'base': None}}))

    def test_write_without_a_block(self):
        for text in ('$modelname "a.mdl"', '$modelname "a.mdl"\n$keyvalues "" ""\n', '$keyvalues {}\n', '$keyvalues { prop_data { } }'):
            self.assertEqual(read(prop.with_settings(text, {'prop_data': {'health': '1'}})), {'prop_data': {'health': '1'}}, text)

    def test_damage_gate(self):
        def takes(rows, pieces=None, **sections):
            return prop.explain({'prop_data': rows, **sections}, pieces=pieces)[2]['takes_damage']

        self.assertIs(takes({'health': '0'}), False)
        self.assertIsNone(takes({'health': '5'}))
        self.assertIs(takes({'health': '5'}, 0), False)
        self.assertIs(takes({'health': '5'}, 3), True)
        for row in prop.PROFILE['interactions']:
            result = takes({'health': '5'}, 0, **{row['section']: {row['key']: row['value']}})
            self.assertIs(result, bool(row.get('takesDamage')), row)

    def test_errors(self):
        self.assertTrue(prop.explain({'prop_data': {'base': 'None'}}, CLASSES, {})[0])
        for changes in ({'prop_data': {'health': 'x'}}, {'prop_data': {'nope': 1}}, {'nope': {}}, {'prop_data': {'physicsmode': 4}}):
            with self.assertRaises(ValueError):
                prop.checked_changes(changes)

    def test_model_text(self):
        rules = prop.PROFILE['model']
        text = b'mdlkeyvalue{prop_data{base ""}}\0'
        data = bytearray(b'IDST' + bytes(rules['textSize']))
        struct.pack_into('<i', data, 4, rules['version'])
        struct.pack_into('<i', data, rules['textOffset'], len(data))
        struct.pack_into('<i', data, rules['textSize'], len(text))
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'a.rmdl'
            path.write_bytes(bytes(data) + text)
            self.assertEqual(prop.settings(prop._source(path)[0]), {'prop_data': {'base': ''}})


if __name__ == '__main__':
    unittest.main()

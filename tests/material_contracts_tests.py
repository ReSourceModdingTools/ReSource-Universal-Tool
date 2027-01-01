"""The contract list of ReSource Material: every row fits what the plugin reads, and its GUID is that of its route."""
import json, pathlib, re, sys, unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT / 'formats/localization')]
from language_text import string_to_guid

PLUGIN = ROOT / 'plugins/material_runtime_plugin'


class MaterialContracts(unittest.TestCase):
    def setUp(self):
        self.rows = json.loads((PLUGIN / 'ResourceMaterial.contracts.json').read_text('utf-8'))['contracts']

    def test_rows_use_what_the_plugin_knows(self):
        values = (PLUGIN / 'script-material-bridge/script_material_values.h').read_text('utf-8')
        properties = set(re.findall(r'PropertyInfo\{Property::\w+, "(\w+)"', values))
        source = (PLUGIN / 'native-material-plugin/material_contracts.cpp').read_text('utf-8')
        packets = set(re.findall(r'\{"(\w+)", OrdinaryMaterial::Packet', source))
        for row in self.rows:
            with self.subTest(row['route']):
                self.assertTrue(row['properties'])
                self.assertLessEqual(set(row['properties']), properties)
                self.assertIn(row.get('packet', 'color'), packets)
                for key in ('model', 'material', 'shaderSet', 'pixel', 'checksum'):
                    self.assertGreater(int(row[key], 16), 0)

    def test_material_is_the_guid_of_its_route(self):
        for row in self.rows:
            with self.subTest(row['route']):
                self.assertEqual(string_to_guid(row['route']), int(row['material'], 16))

    def test_each_model_has_1_contract(self):
        models = [row['model'] for row in self.rows]
        self.assertEqual(len(models), len(set(models)))

    def test_the_list_is_installed_with_the_plugin(self):
        data = json.loads((PLUGIN / 'plugin.json').read_text('utf-8'))['data']
        self.assertIn('ResourceMaterial.contracts.json', [entry.get('beside') for entry in data])


if __name__ == '__main__':
    unittest.main()

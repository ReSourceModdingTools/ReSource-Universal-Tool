"""The script functions of live materials reach a mod under names of its own and are started by it."""

import json
import re
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(ROOT / 'modules/RePort/porting')]
import material_callbacks  # noqa: E402
import universal_mod_files as mod_files  # noqa: E402
from script_text import strip_comments  # noqa: E402

NEEDS = ('VMTCallback_DataKnifeDigit1', 'VMTCallback_NobodyHasThis')
START = 'ResourceMaterialCallbacks_titanfall_Some_Mod()'


class Callbacks(unittest.TestCase):
    def mod(self, folder, script=None):
        root = Path(folder) / 'Mod'
        (root / mod_files.SCRIPT_ROOT).mkdir(parents=True)
        (root / 'mod.vdf').write_text('"Mod"\n{\n "id" "Some.Mod"\n}\n')
        if script:
            (root / mod_files.SCRIPT_ROOT / 'a.gnut').write_text(script)
            (root / mod_files.SCRIPT_ROOT / 'scripts.rson').write_text(mod_files.scripts_rson([('SERVER || CLIENT', ['a.gnut'])]))
        material_callbacks.note(root, NEEDS)
        said = []
        made = material_callbacks.add(root, said.append)
        read = lambda name: (root / mod_files.SCRIPT_ROOT / name).read_text()  # noqa: E731
        return root, read, made, said

    def test_names_in_a_material_text(self):
        self.assertEqual(material_callbacks.named('"ScriptModify"\n{\n"scriptfuncname" "VMTCallback_A"\n}'), {'VMTCallback_A'})

    def test_every_function_is_registered_once(self):
        for text, names in material_callbacks.sources().values():
            self.assertEqual(len(names), len(set(names)))
            self.assertEqual(sorted(names), sorted(re.findall(r'function (VMTCallback_\w+)', text)))
            self.assertNotRegex(strip_comments(text), r'\blocal\b')
            self.assertNotRegex(text, r'expect \w+\s*<')  # the compiler casts no typed array or table

    def test_a_mod_without_scripts(self):
        with tempfile.TemporaryDirectory() as folder:
            _, read, made, said = self.mod(folder)
            self.assertEqual(len(made), 1)
            text = read(made[0])
            self.assertEqual(mod_files.listed_scripts(read('scripts.rson'), 'CLIENT'), made)
            self.assertEqual(mod_files.listed_scripts(read('scripts.rson'), 'SERVER'), [])
            self.assertIn('void function ClientCodeCallback_Some_Mod_ModInit()', text)
            self.assertLess(text.rindex('global function'), text.index('void function'))
            self.assertIn('getroottable().VMTCallback_DataKnifeDigit1 <- VMTCallback_DataKnifeDigit1', text)
            self.assertNotIn('@', text)
            self.assertIn('VMTCallback_NobodyHasThis', said[0])

    def test_the_start_function_of_the_mod_makes_the_call_once(self):
        script = ('#if SERVER\nvoid function CodeCallback_Some_Mod_ModInit()\n#else\nvoid function ClientCodeCallback_Some_Mod_ModInit()\n'
                  '#endif\n{\n\tprintt( "a" )\n}\n')
        with tempfile.TemporaryDirectory() as folder:
            root, read, made, _ = self.mod(folder, script)
            material_callbacks.add(root)
            self.assertEqual(read('a.gnut').count(START), 1)
            self.assertNotIn('ModInit', read(made[0]))
            self.assertEqual(mod_files.listed_scripts(read('scripts.rson'), 'CLIENT'), ['a.gnut', *made])
            self.assertEqual(json.loads((root / 'resource_requirements.json').read_text())['material_callbacks'], sorted(NEEDS))


if __name__ == '__main__':
    unittest.main()

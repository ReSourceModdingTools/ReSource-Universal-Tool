"""Every mod that RUT finishes has the start function that the game looks for on all 3 sides."""

from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'foundation/scripts'))
import universal_mod_files as files  # noqa: E402
from script_text import active_text  # noqa: E402


def defined(folder):
    """{side: how often its start function is defined in the scripts listed for that side}"""
    root, mod_id = folder / files.SCRIPT_ROOT, files.read_mod_id(folder / 'mod.vdf')
    rson = (root / 'scripts.rson').read_text(encoding='utf-8-sig')
    return {side: sum(active_text((root / name).read_text(encoding='utf-8-sig', errors='replace'), {side: True}).count(
        'void function ' + files.mod_init_callback(mod_id, side) + '(') for name in files.listed_scripts(rson, side))
        for side in files.CALLBACK_PREFIX}


class StartFunctions(unittest.TestCase):
    def mod(self, rson, **scripts):
        folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        tree = {'mod.vdf': files.mod_vdf(dict(name='A', author='A', id='Re.Test', description='A', version='1.0.0'))}
        if rson:
            tree[files.SCRIPT_ROOT + '/scripts.rson'] = rson
        files.write_tree(folder, tree | {f'{files.SCRIPT_ROOT}/{name}.gnut': text for name, text in scripts.items()})
        return folder

    def test_sides_without_one_get_an_empty_one(self):
        folder = self.mod('When: "SERVER || CLIENT || UI"\nScripts:\n[\n    a.gnut\n]\n',
                          a='#if SERVER\nvoid function CodeCallback_Re_Test_ModInit()\n{\n}\n#endif\n// void function UICodeCallback_Re_Test_ModInit()\n')
        self.assertEqual(files.add_start_functions(folder), ['ClientCodeCallback_Re_Test_ModInit', 'UICodeCallback_Re_Test_ModInit'])
        self.assertEqual(defined(folder), {'SERVER': 1, 'CLIENT': 1, 'UI': 1})
        self.assertEqual(files.add_start_functions(folder), [])

    def test_a_side_without_scripts_gets_one_too(self):
        folder = self.mod('When: "SERVER"\nScripts:\n[\n    a.gnut\n]\n', a='void function CodeCallback_Re_Test_ModInit()\n{\n}\n')
        files.add_start_functions(folder)
        self.assertEqual(defined(folder), {'SERVER': 1, 'CLIENT': 1, 'UI': 1})

    def test_one_for_developers_only_is_not_doubled(self):
        folder = self.mod('When: "UI"\nScripts:\n[\n    a.gnut\n]\n', a='#if DEV\nvoid function UICodeCallback_Re_Test_ModInit()\n{\n}\n#endif\n')
        self.assertNotIn('UICodeCallback_Re_Test_ModInit', files.add_start_functions(folder))

    def test_a_mod_without_scripts_stays_as_it_is(self):
        self.assertEqual(files.add_start_functions(self.mod(None)), [])


if __name__ == '__main__':
    unittest.main()

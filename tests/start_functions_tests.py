"""Every mod that RUT finishes has the start function that the game looks for on all 3 sides."""

import json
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
        for name, text in (tree | {f'{files.SCRIPT_ROOT}/{name}.gnut': text for name, text in scripts.items()}).items():
            (folder / name).parent.mkdir(parents=True, exist_ok=True)
            (folder / name).write_text(text, encoding='utf-8')
        return folder

    def test_sides_without_one_get_an_empty_one(self):
        folder = self.mod('When: "SERVER || CLIENT || UI"\nScripts:\n[\n    a.gnut\n]\n',
                          a='#if SERVER\nvoid function CodeCallback_Re_Test_ModInit()\n{\n}\n#endif\n// void function UICodeCallback_Re_Test_ModInit()\n')
        self.assertEqual([p.name for p in files.add_start_functions(folder)], ['resource_start_re_test.gnut', 'scripts.rson'])
        self.assertEqual(defined(folder), {'SERVER': 1, 'CLIENT': 1, 'UI': 1})
        self.assertEqual(files.add_start_functions(folder), [])

    def test_a_side_without_scripts_gets_one_too(self):
        folder = self.mod('When: "SERVER"\nScripts:\n[\n    a.gnut\n]\n', a='void function CodeCallback_Re_Test_ModInit()\n{\n}\n')
        files.add_start_functions(folder)
        self.assertEqual(defined(folder), {'SERVER': 1, 'CLIENT': 1, 'UI': 1})

    def test_one_for_developers_only_is_not_doubled(self):
        folder = self.mod('When: "UI"\nScripts:\n[\n    a.gnut\n]\n', a='#if DEV\nvoid function UICodeCallback_Re_Test_ModInit()\n{\n}\n#endif\n')
        files.add_start_functions(folder)
        self.assertEqual(defined(folder), {'SERVER': 1, 'CLIENT': 1, 'UI': 0})

    def test_functions_added_before_stay_when_a_side_loses_its_own(self):
        folder = self.mod('When: "SERVER"\nScripts:\n[\n    a.gnut\n]\n', a='void function CodeCallback_Re_Test_ModInit()\n{\n}\n')
        files.add_start_functions(folder)
        (folder / files.SCRIPT_ROOT / 'a.gnut').write_text('')
        files.add_start_functions(folder)
        self.assertEqual(defined(folder), {'SERVER': 1, 'CLIENT': 1, 'UI': 1})

    def test_the_shared_writer_adds_them(self):
        folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        root = files.SCRIPT_ROOT
        written = files.write_tree(folder, {
            'mod.vdf': files.mod_vdf(dict(name='A', author='A', id='Re.Test', description='A', version='1.0.0')),
            root + '/scripts.rson': files.scripts_rson([('CLIENT', ['a.gnut'])]), root + '/a.gnut': ''})
        self.assertEqual(defined(folder), {'SERVER': 1, 'CLIENT': 1, 'UI': 1})
        self.assertEqual({Path(p).name for p in written}, {'mod.vdf', 'scripts.rson', 'a.gnut', 'resource_start_re_test.gnut'})

    def test_every_script_mod_of_a_plugin_has_them_and_ships_all_its_scripts(self):
        for info in (ROOT / 'plugins').glob('*/plugin.json'):
            rows = [r for r in json.loads(info.read_text(encoding='utf-8')).get('data', []) if r.get('to', '').startswith('mods/')]
            for vdf in (r for r in rows if r['to'].endswith('/mod.vdf')):
                with self.subTest(plugin=info.parent.name):
                    folder = (ROOT / vdf['from']).parent
                    self.assertEqual(defined(folder), {'SERVER': 1, 'CLIENT': 1, 'UI': 1})
                    sent = {(ROOT / r['from']).resolve() for r in rows}
                    rson = (folder / files.SCRIPT_ROOT / 'scripts.rson').read_text(encoding='utf-8-sig')
                    for side in files.CALLBACK_PREFIX:
                        for name in files.listed_scripts(rson, side):
                            self.assertIn((folder / files.SCRIPT_ROOT / name).resolve(), sent)

    def test_a_mod_without_scripts_stays_as_it_is(self):
        self.assertEqual(files.add_start_functions(self.mod(None)), [])


if __name__ == '__main__':
    unittest.main()

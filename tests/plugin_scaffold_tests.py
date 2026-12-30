"""Plugin scaffold: every template alone and together, refusals, build and exports, RePlug install and undo.

Building needs Visual Studio, and the SDK source in RUT_SDK_ROOT for the templates that use it. Tests without what they
need are skipped and say so.
"""

from pathlib import Path
import ctypes
import json
import os
import shutil
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/ReDeploy/scripts'))
import plugin_scaffold as scaffold  # noqa: E402
import universal_replug as replug  # noqa: E402

SDK = os.environ.get('RUT_SDK_ROOT')
EXPORTS = ('PluginInstance_OnLoad', 'PluginInstance_OnUnload')


def choices():
    ids = list(scaffold.features())
    return [[one] for one in ids] + [ids]


def tree(folder):
    return {p.relative_to(folder).as_posix(): p.read_bytes() for p in Path(folder).rglob('*') if p.is_file()}


class Scaffold(unittest.TestCase):
    def setUp(self):
        self.work = Path(tempfile.mkdtemp(prefix='rut-scaffold-'))
        self.addCleanup(shutil.rmtree, self.work, True)

    def make(self, chosen, name='MyPlugin'):
        return Path(scaffold.new(name, self.work, chosen)['folder'])

    def test_every_choice_is_complete(self):
        for number, chosen in enumerate(choices()):
            with self.subTest(chosen=chosen):
                folder = self.make(chosen, f'Plugin{number}')
                profile = json.loads((folder / scaffold.PROFILE).read_text(encoding='utf-8'))
                self.assertEqual(sorted(profile['features']), sorted(chosen))
                for source in profile['sources'] + profile['forceIncludes']:
                    self.assertTrue((folder / source).is_file(), source)
                for name, data in tree(folder).items():
                    self.assertNotRegex(data.decode('utf-8'), r'@[A-Z_]+@', name)
                    self.assertNotIn(str(Path.home()), data.decode('utf-8'), name)
                    if SDK:
                        self.assertNotIn(SDK, data.decode('utf-8'), name)

    def test_natives_are_listed_for_rewire(self):
        folder = self.make(['script-native'])
        table = json.loads((folder / 'MyPlugin.script_api.json').read_text(encoding='utf-8'))
        self.assertEqual(table['format'], 'resource-script-api-v1')
        for entry in table['entries']:
            self.assertLessEqual(len(entry['params']), 0x20)
            self.assertIn(entry['name'], (folder / 'script_native.cpp').read_text(encoding='utf-8'))

    def test_refusals_write_nothing(self):
        self.make(['empty'], 'Taken')
        before = tree(self.work)
        for name in ('', '1st', 'has space', 'a-b', '../up', 'class', 'NUL', 'Taken'):
            with self.subTest(name=name), self.assertRaises(scaffold.Refused):
                self.make(['empty'], name)
        for chosen in ([], ['missing']):
            with self.subTest(chosen=chosen), self.assertRaises(scaffold.Refused):
                self.make(chosen, 'Other')
        self.assertEqual(tree(self.work), before)
        self.assertEqual([p.name for p in self.work.iterdir()], ['Taken'])

    def build(self, folder):
        needs_sdk = json.loads((folder / scaffold.PROFILE).read_text(encoding='utf-8'))['sdk']
        if needs_sdk and not SDK:
            self.skipTest('RUT_SDK_ROOT is not set')
        return Path(scaffold.build(folder, SDK)['dll'])

    def fixture(self):
        """An empty game folder of the first known game that has a plugin folder."""
        games = json.loads(replug.PROFILES.read_text(encoding='utf-8'))['games'].values()
        game = next(g for g in games if g.get('pluginDir') and g.get('pluginExports'))
        root = self.work / 'game'
        for name in (game['executable'], game['pluginDir'] + '/keep.txt'):
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).write_bytes(b'')
        return root

    @mock.patch.object(replug, '_running', lambda root: False)
    def test_builds_and_installs(self):
        game = self.fixture()
        layout = replug.Layout(game)
        for number, chosen in enumerate(choices()):
            with self.subTest(chosen=chosen):
                folder = self.make(chosen, f'Built{number}')
                dll = self.build(folder)
                replug._check_plugin(layout, dll)  # 64-bit, and exports what the game profile asks for
                before = {k: v for k, v in tree(game).items() if not k.startswith(replug.STATE)}
                self.assertTrue(replug.install(game, [str(dll)])['ok'])
                self.assertTrue(replug.remove(game, [dll.name])['ok'])
                self.assertTrue(replug.install(game, [str(dll)])['ok'])
                last = next(row for row in replug.history(game)['transactions']
                            if row['action'] == 'install' and row['can_rollback'])
                self.assertTrue(replug.rollback(game, last['id'])['ok'])
                after = {k: v for k, v in tree(game).items() if not k.startswith(replug.STATE)}
                self.assertEqual(after, before)

    def test_does_not_load_without_the_sdk(self):
        """The host here is Python: it has no GetFactorySystem, so nothing may start."""
        dll = ctypes.CDLL(str(self.build(self.make(['empty']))))
        load, unload = (getattr(dll, name) for name in EXPORTS)
        load.restype = unload.restype = ctypes.c_bool
        load.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
        self.assertFalse(load(b'MyPlugin.dll', b'kernel32.dll'))
        self.assertFalse(unload())
        ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(dll._handle))

    def test_hook_target_checks(self):
        """The real check, compiled into a DLL and run on functions of that DLL."""
        folder = self.make(['empty'], 'Checks')
        shutil.copy(scaffold.SCAFFOLD / 'features/hook/hook_target.hpp', folder)
        (folder / 'empty.cpp').write_text(CHECKS, encoding='utf-8')
        path = folder / scaffold.PROFILE
        profile = json.loads(path.read_text(encoding='utf-8'))
        profile['libraries'].append('bcrypt.lib')
        path.write_text(json.dumps(profile), encoding='utf-8')
        dll = ctypes.CDLL(str(self.build(folder)))
        dll.failed_check.restype = ctypes.c_int
        self.assertEqual(dll.failed_check(), 0, 'the number is the line of the failed check in CHECKS')
        ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(dll._handle))


CHECKS = r'''#include "hook_target.hpp"
#define CHECK(x) if (!(x)) return __LINE__
bool empty_load() { return true; }
void empty_unload() {}
#pragma section(".twice", execute, read)
__declspec(allocate(".twice")) extern const unsigned char g_once[] = {0xC3, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77};
__declspec(allocate(".twice")) extern const unsigned char g_pair[] = {
    0x5A, 0xA5, 0x10, 0x20, 0x30, 0x40, 0x50, 0x61, 0x5A, 0xA5, 0x10, 0x20, 0x30, 0x40, 0x50, 0x62};
__declspec(allocate(".twice")) extern const unsigned char g_jump[] = {0xE9, 0x77, 0x13, 0x57, 0x24, 0x68, 0xAC, 0xBD};
extern "C" __declspec(dllexport) int failed_check()
{
    using namespace hook_target;
    const wchar_t* const self = L"Checks.dll";
    const std::string hash = file_sha256(module_path(GetModuleHandleW(self)));
    CHECK(hash.size() == 64);
    Result r = find({self, "", 0, ""});
    CHECK(!r.address && !r.reason.empty());
    r = find({self, "C3 11 22 ?? 44 55 66 77", 0, ""});
    CHECK(r.address == g_once && r.reason.empty() && r.warning.empty());
    CHECK(find({self, "C3 11 22 ?? 44 55 66 77", 1, hash}).address == g_once + 1);
    r = find({self, "C3 11 22 33 44 55 66 78", 0, ""});
    CHECK(!r.address && !r.reason.empty());
    r = find({self, "5A A5 10 20 30 40 50 ??", 0, ""});
    CHECK(!r.address && r.reason.find("2 places") != std::string::npos);
    r = find({self, "C3 11 22 33 44 55 66 77", 0, std::string(64, '0')});
    CHECK(!r.address && r.reason.find(hash) != std::string::npos);
    CHECK(!find({self, "C3 1", 0, ""}).address && !find({self, "?? ??", 0, ""}).address);
    CHECK(!find({L"not_loaded_module.dll", "C3", 0, ""}).address);
    CHECK(!find({self, "", 0, hash}).address);
    CHECK(!find({self, "E9 77 13 57 24 68 AC BD", 0, ""}).warning.empty());
    return 0;
}
'''

if __name__ == '__main__':
    unittest.main()

"""Offline checks of the map soak test. Usage: python tests/map_soak_tests.py [--game <game folder>]

The game is replaced by a small process that writes the logs a run would. With --game, every function the generated
scripts call is also looked up in the installed game scripts and the native API evidence; without it that is skipped.
"""

import json
import re
import shutil
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / 'foundation/scripts')]
from foundation.runtime_diagnostics import live_game, live_process  # noqa: E402
from modules.ReBuild.map_soak import soak_cli, soak_game, soak_map, soak_report, soak_script  # noqa: E402
from tfc_container import COUNT, ENTRY, HEADER, START  # noqa: E402

GAME = None
MAP = 'mp_fixture'
MODELS = ['mdl/fixture/near.rmdl', 'mdl/fixture/hidden.rmdl']
SCRIPT = """
const string HUM = "Fixture_Hum"
const asset SPARK = $"P_fixture_spark"
// EmitSoundAtPosition( TEAM_ANY, <0,0,0>, "Commented_Out" )
void function Level()
{
	PrecacheParticleSystem( SPARK )
	PrecacheModel( $"mdl/fixture/script_only.rmdl" )
	EmitSoundAtPosition( TEAM_ANY, < 1, 2, 3 >, HUM )
	if ( a < b )
		EmitSoundOnEntity( Pick( a < b ), "Fixture_Bell" )
	EmitSoundOnEntity( player, PickSound( 1, 2 ) )
}
"""
ENTITIES = (
    '{\n"classname" "worldspawn"\n}\n'
    '{\n"classname" "prop_dynamic"\n"origin" "1000 0 0"\n"model" "mdl/fixture/entity.rmdl"\n"fadedist" "500"\n}\n'
    '{\n"classname" "info_particle_system"\n"origin" "0 1000 0"\n"effect_name" "P_fixture_smoke"\n}\n'
)
# Stands in for r5apex: writes the engine and script lines of a run, then waits to be closed.
FAKE_GAME = r"""
import datetime, pathlib, re, sys, time
game, name, mode = pathlib.Path(sys.argv[1]), sys.argv[2], sys.argv[3]
session = game / 'platform/logs' / 'fixture-session'
session.mkdir(parents=True)
def say(text, file='message.log'):
    stamp = datetime.datetime.now().isoformat(' ', 'milliseconds')
    with (session / file).open('a', encoding='utf-8', newline='\n') as out:
        out.write(f'[{stamp}] [1.0] {text}\n')
say('Native(E):Model "mdl/before/level.rmdl" not found; replacing with "mdl/error.rmdl".')
say(f"Native(E):loading level: '{name}'")
say(f'Native(F):mounted vpk file client_{name}.bsp')
if mode == 'drift':
    status = game / 'mods/mods.vdf'
    status.write_bytes(status.read_bytes() + b'// rewritten by the game\n')
for line in ('Native(E):Model "mdl/fixture/hidden.rmdl" not found; replacing with "mdl/error.rmdl".',) * 2:
    say(line)
    time.sleep(0.01)
scripts = game / 'mods/RUT.MapSoak/scripts/vscripts/rut'
server = (scripts / 'soak_server.gnut').read_text()
client = (scripts / 'soak_client.gnut').read_text()
stops = len(re.findall(r'file\.stops\.append', server))
say(f'Script(S):RUTSOAK|BEGIN|{stops}', 'script.log')
items = {int(n): (kind, asset) for kind, n, asset in
         re.findall(r'\tRUTSoak_(Model|Effect|Sound)\( (\d+), \$?"([^"]+)"', server + client)}
answers = {'P_fixture_smoke': 'not_precached', 'Fixture_Bell': 'missing'}
for step in range(stops):
    say(f'Script(S):RUTSOAK|STOP|{step}|1 2 3', 'script.log')
    if mode == 'crash' and step == 1:
        (session / 'apex_crash.txt').write_text('fixture')
        sys.exit(5)
    say(f'Script(C):RUTSOAK|FRAMES|{step}|' + ('5.00 ' * 99 + '80.00 ' if step else '10.00 ' * 100), 'script.log')
for number, (kind, asset) in items.items():
    say(f'Script(C):RUTSOAK|ITEM|{number}|{answers.get(asset, "ok")}', 'script.log')
if mode == 'hang':
    time.sleep(60)
say('Script(S):RUTSOAK|DONE', 'script.log')
time.sleep(60)
"""


def bsp_bytes():
    lumps = {}
    formats = soak_map.FORMAT['lumps']
    lumps[formats['entities']['id']] = ENTITIES.encode() + b'\0'
    lumps[formats['models']['id']] = struct.pack('<6f', -4096, -4096, -512, 4096, 4096, 512) + bytes(40)
    centers = [(x, y, 0) for x in range(-3500, 3501, 1000) for y in (-500, 500)]
    lumps[formats['mesh_bounds']['id']] = b''.join(struct.pack('<8f', *c, *[0] * 5) for c in centers)
    rows = b''
    for index, origin in ((0, (0, 0, 0)), (0, (900, 0, 0)), (1, (0, 4000, 0))):
        row = bytearray(64)
        struct.pack_into('<3f', row, 0, *origin)
        struct.pack_into('<f', row, 24, 1)
        struct.pack_into('<H', row, 28, index)
        struct.pack_into('<f', row, 36, 1000)
        rows += row
    props = struct.pack('<I', len(MODELS)) + b''.join(m.encode().ljust(128, b'\0') for m in MODELS)
    props += struct.pack('<3I', 3, 0, 0) + rows
    data, table = b'', [(0, 0, 0, 0)] * COUNT
    game = formats['game_lump']['id']
    lumps[game] = props
    for index, blob in lumps.items():
        offset = START + len(data)
        if index == game:
            ident = int.from_bytes(b'sprp', 'big')
            blob = struct.pack('<I', 1) + struct.pack('<I2H2I', ident, 0, 47, offset + 20, len(props)) + props
        table[index] = (offset, len(blob), 0, 0)
        data += blob
    return HEADER.pack(b'rBSP', 47, 0, COUNT - 1) + b''.join(ENTRY.pack(*row) for row in table) + data


class Soak(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.mod = self.root / 'source' / 'fixture_map'
        for relative, content in {
            'mod.vdf': b'"Mod"\n{\n"name" "Fixture"\n"id" "Fixture.Map"\n"description" "x"\n"version" "1"\n"author" "x"\n}\n',
            f'maps/{MAP}.bsp': bsp_bytes(),
            'scripts/vscripts/mp/levels/fixture.nut': SCRIPT.encode(),
        }.items():
            path = self.mod / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
        self.game = self.root / 'game'
        (self.game / 'mods').mkdir(parents=True)
        (self.game / 'mods/mods.vdf').write_bytes(b'"ModList"\n{\n\t"Other.Mod"\t\t"1"\n}\n')
        (self.game / 'platform/logs/old-session').mkdir(parents=True)
        (self.game / 'platform/scripts/vscripts').mkdir(parents=True)
        (self.game / 'platform/scripts/vscripts/a.gnut').write_text('void function DecideRespawnPlayer( entity player )\n')
        (self.game / 'fixture.exe').write_bytes(b'')
        self.fake = self.root / 'fake_game.py'
        self.fake.write_text(FAKE_GAME, encoding='utf-8')
        self.profile = soak_cli.load_profile()

    def plan(self):
        data = soak_map.read_map(self.mod / f'maps/{MAP}.bsp', soak_cli.mod_scripts(self.mod), self.profile['references'])
        return data, soak_map.plan_route(data)

    def play(self, mode, mod=None, **timeouts):
        profile = self.root / 'profile.json'
        profile.write_text(json.dumps({'monitor': {'poll_seconds': 0.05, 'close_timeout': 1, **timeouts}}))
        out = self.root / ('out-' + mode)
        args = ['run', '--mod', mod or str(self.mod), '--game', str(self.game), '--out', str(out),
                '--profile', str(profile), '--executable', 'fixture.exe']  # fmt: skip
        command = [sys.executable, str(self.fake), str(self.game), MAP, mode]
        with (
            mock.patch.object(soak_cli, 'work_root', lambda: self.root / 'work'),
            mock.patch.object(soak_cli.redeploy, '_game_closed', lambda game: None),
            mock.patch.object(live_game, 'command_line', lambda game, level, *a: (level, command)),
            mock.patch.object(live_game, 'processes', lambda: iter(())),
            mock.patch.object(live_game, '_settings_files', lambda: []),
            mock.patch.object(soak_cli, '_host', mock.Mock(side_effect=RuntimeError('no probe'))),
            mock.patch.object(soak_cli, '_narrate', lambda text: None),
        ):
            result = soak_cli.run(soak_cli.parser().parse_args(args))
        report = json.loads((out / 'report.json').read_text(encoding='utf-8'))
        return result, report, (out / 'report.txt').read_text(encoding='utf-8')

    def assert_clean(self, extra=b''):
        self.assertEqual([p.name for p in (self.game / 'mods').iterdir()], ['mods.vdf'])
        self.assertEqual((self.game / 'mods/mods.vdf').read_bytes(), b'"ModList"\n{\n\t"Other.Mod"\t\t"1"\n}\n' + extra)
        self.assertFalse((self.root / 'work/active.json').exists())

    def test_references(self):
        data, _ = self.plan()
        self.assertEqual(set(data['models']), {*MODELS, 'mdl/fixture/entity.rmdl'})
        self.assertEqual(set(data['script_models']), {'mdl/fixture/script_only.rmdl'})
        self.assertEqual(set(data['effects']), {'P_fixture_spark', 'P_fixture_smoke'})
        self.assertEqual(set(data['sounds']), {'Fixture_Hum', 'Fixture_Bell'})
        self.assertEqual([c['argument'] for c in data['computed']], ['PickSound( 1, 2 )'])

    def test_route_reaches_every_model(self):
        data, route = self.plan()
        for name, places in data['models'].items():
            nearest = min(soak_map.math.dist(o, s) - fade for o, fade in places for s in route['stops'])
            self.assertLessEqual(nearest, 0, name)
        self.assertGreater(len(route['stops']), 4)
        # A coarser grid visits fewer cells and must add stops for what it can no longer see.
        coarse = soak_map.plan_route(data, 8192)
        self.assertLess(len(coarse['stops']), len(route['stops']))
        self.assertGreater(coarse['added_for_models'], 0)

    def test_prop_that_never_fades(self):
        path = self.mod / f'maps/{MAP}.bsp'
        path.write_bytes(path.read_bytes().replace(struct.pack('<f', 1000), struct.pack('<f', soak_map.math.inf)))
        endless = soak_map.read_map(path, {}, self.profile['references'])
        self.assertTrue(all(soak_map.math.isfinite(f) for f in endless['fades']))
        self.assertGreater(len(soak_map.plan_route(endless)['stops']), 0)

    def test_external_lump_wins(self):
        index = soak_map.FORMAT['lumps']['mesh_bounds']['id']
        (self.mod / f'maps/{MAP}.bsp.{index:04x}.bsp_lump').write_bytes(struct.pack('<8f', 7, 8, 9, *[0] * 5))
        self.assertEqual(soak_map.Bsp(self.mod / f'maps/{MAP}.bsp').mesh_centers(), [(7, 8, 9)])

    def scripts(self):
        data, route = self.plan()
        items = [{'kind': k, 'name': n, 'sources': []} for k, n in
                 (('model', 'mdl/a.rmdl'), ('effect', 'P_a'), ('sound', 'S_a'), ('sound', 'S_b'))]  # fmt: skip
        files = soak_script.build_mod(self.profile, route['stops'], items, 'DecideRespawnPlayer( player )')
        return files, items, len(route['stops'])

    def test_scripts(self):
        files, items, stops = self.scripts()
        for name in ('server', 'client'):
            text = files[f'scripts/vscripts/rut/soak_{name}.gnut']
            self.assertEqual(len(re.findall(r'file\.checks\.append', text)), stops)
            self.assertNotIn('@@', text)
        self.assertTrue(all(0 <= item['stop'] < stops for item in items))

    def test_functions_exist_in_game(self):
        if not GAME:
            self.skipTest('needs --game')
        import universal_reconnect as reconnect

        natives = {
            json.loads(line)['name']
            for line in (Path.home() / '.claude/skills/resource/references/squirrel-registered-api/symbols.jsonl')
            .read_text(encoding='utf-8')
            .splitlines()
            if line.strip()
        }
        defined, called, _ = reconnect._game_functions(GAME)
        files, _, _ = self.scripts()
        text = '\n'.join(v for k, v in files.items() if k.endswith('.gnut'))
        text = re.sub(r'"[^"\n]*"|//[^\n]*', '""', text)
        used = set(re.findall(r'\b([A-Za-z_]\w*)\s*\(', text)) - set(re.findall(r'\bfunction\s+(\w+)', text))
        used -= {'if', 'while', 'for', 'foreach', 'functionref', 'bool', 'vector'}
        self.assertEqual(sorted(used - natives - defined - called), [])

    def test_start_options(self):
        words = live_process.words('-windowed +map {map}', MAP, ['+fps_max 0', '-dev +fps_max 60 -windowed'])
        self.assertEqual(words, ['+fps_max', '0', '-dev', '-windowed', '+map', MAP])

    def test_full_run(self):
        result, report, text = self.play('complete')
        self.assertTrue(result['ok'], result)
        self.assertFalse(report['passed'])
        self.assertEqual(report['game_run']['ended'], 'complete')
        self.assertIsNone(report['crash'])
        self.assertEqual(report['stops_visited'], report['stops_planned'])
        states = {i['name']: i['state'] for i in report['items']}
        self.assertEqual(states['P_fixture_smoke'], 'missing')
        self.assertEqual(states['Fixture_Bell'], 'missing')
        self.assertEqual(states['Fixture_Hum'], 'ok')
        placed = {m['name']: m['state'] for m in report['placed_models']}
        self.assertEqual(placed['mdl/fixture/hidden.rmdl'], 'missing')
        issues = {i['name']: i for i in report['issues']}
        self.assertEqual(issues['mdl/fixture/hidden.rmdl']['count'], 2)
        self.assertTrue(issues['mdl/fixture/hidden.rmdl']['map_reference'])
        self.assertEqual(issues['mdl/before/level.rmdl']['phase'], 'before level')
        self.assertEqual(report['frames']['max_ms'], 80)
        self.assertEqual(report['frames']['p50_ms'], 5)
        self.assertEqual(report['slow_stops'][0]['p99_ms'], 10)
        self.assertTrue(any('silent' in s for s in report['skipped']))
        self.assertIn('p99', text)
        self.assert_clean()

    def test_installed_mod_stays(self):
        folder = self.game / 'mods/fixture_map'
        shutil.copytree(self.mod, folder)
        before = {p: p.read_bytes() for p in folder.rglob('*') if p.is_file()}
        result, _, _ = self.play('complete', mod='Fixture.Map')
        self.assertTrue(result['ok'], result)
        self.assertEqual({p: p.read_bytes() for p in folder.rglob('*') if p.is_file()}, before)
        self.assertFalse((self.game / 'mods/RUT.MapSoak').exists())

    def test_crash(self):
        _, report, text = self.play('crash')
        self.assertEqual(report['crash']['when'], 'during the test')
        self.assertEqual(report['crash']['exit_code'], 5)
        self.assertEqual(len(report['crash']['files']), 1)
        self.assertEqual(report['last_stop'], 1)
        self.assertTrue(any('no crash explainer' in s for s in report['skipped']))
        self.assertIn('Crash: during the test', text)
        self.assert_clean()

    def test_hang(self):
        _, report, _ = self.play('hang', stall_timeout=1)
        self.assertEqual(report['crash']['when'], 'not responding')
        self.assert_clean()

    def test_game_rewrote_mod_list(self):
        result, _, _ = self.play('drift')
        self.assertTrue(result['ok'], result)
        self.assert_clean(b'// rewritten by the game\n')

    def test_crash_explainer_is_optional(self):
        script = self.root / 'explainer.py'
        script.write_text("import json, sys\nopen(sys.argv[4], 'w').write(json.dumps({'path': sys.argv[2]}))\n")
        skipped, crash = [], {'files': ['a.dmp']}
        soak_cli.explain_crash(crash, self.profile, str(script), self.root, skipped)
        self.assertEqual((crash['explained'], skipped), ({'path': 'a.dmp'}, []))
        soak_cli.explain_crash({'files': ['a.dmp']}, self.profile, None, self.root, skipped)
        self.assertEqual(len(skipped), 1)

    def test_silent_bank(self):
        report = {'items': [{'kind': 'sound', 'name': 'a', 'state': 'ok'}, {'kind': 'sound', 'name': 'b', 'state': 'ok'}]}
        soak_report.merge_audio(report, {'a': 'silent', 'b': 'audible'})
        self.assertEqual([i['state'] for i in report['items']], ['silent', 'ok'])


if __name__ == '__main__':
    if '--game' in sys.argv:
        at = sys.argv.index('--game')
        GAME = Path(sys.argv[at + 1])
        del sys.argv[at : at + 2]
    unittest.main()

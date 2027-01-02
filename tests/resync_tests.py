"""ReSync: definition checks, script reading and generated scripts. --game also reads the installed scripts."""

import copy
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/ReSync/scripts'))
import universal_resync as resync  # noqa: E402
import net_scripts  # noqa: E402

GAME = None

INIT = '''
void function Setup()
{
    Open()
    Shared()
    ModSystem_RunCallbacks()
    Close()
}
void function Open() { Remote_BeginRegisteringFunctions() }
void function Close() { Remote_EndRegisteringFunctions() }
void function Wrapped( ... ) { RegisterNetworkedVariable.acall( params ) }
void function Shared()
{
    RegisterNetworkedVariable( "always", SNDC_GLOBAL, SNVT_BOOL )
    Wrapped( [ "one_playlist" ], "listed", SNDC_GLOBAL, SNVT_BOOL )
    if ( Mode() )
        RegisterNetworkedVariable( "a", SNDC_GLOBAL, SNVT_TIME )
    else
    {
        RegisterNetworkedVariable( "b", SNDC_GLOBAL, SNVT_TIME )
        RegisterNetworkedVariable( "c", SNDC_GLOBAL, SNVT_FLOAT_RANGE_OVER_TIME, 0.0, 0.0, 1.0 )
    }
    switch ( Mode() )
    {
        case 1:
            RegisterNetworkedVariable( "d", SNDC_GLOBAL, SNVT_ENTITY )
            RegisterNetworkedVariable( "e", SNDC_GLOBAL, SNVT_ENTITY )
            break
        case 2:
        {
            RegisterNetworkedVariable( "f", SNDC_GLOBAL, SNVT_ENTITY )
            break
        }
    }
    #if SERVER
        RegisterNetworkedVariable( "serverOnly", SNDC_GLOBAL, SNVT_BIG_INT )
    #endif
    // RegisterNetworkedVariable( "comment", SNDC_GLOBAL, SNVT_BOOL )
    Remote_RegisterClientFunction( "Remote", "int", 0, 5, "bool" )
    if ( Mode() )
        return
    RegisterNetworkedVariable( "late", SNDC_GLOBAL, SNVT_BOOL )
}
'''


def game_scripts(folder, text=INIT):
    root = Path(folder) / 'platform/scripts/vscripts'
    root.mkdir(parents=True)
    (root / 'scripts.rson').write_text('When: "SERVER || CLIENT"\nScripts:\n[\n    init.gnut\n]\n', encoding='utf-8')
    (root / 'init.gnut').write_text(text, encoding='utf-8')
    return Path(folder) / 'platform'


LOOPS = """
enum eSide { L = 0, C, R = 2, _COUNT }
const int ROUNDS = 4
void function Setup()
{
    Remote_BeginRegisteringFunctions()
    for ( int i = eSide.L; i <= eSide.R; i++ )
        RegisterNetworkedVariable( format( "a%d", i ), SNDC_GLOBAL, SNVT_BIG_INT )
    for ( int i = ROUNDS; i > 0; i -= 2 )
        RegisterNetworkedVariable( format( "b%d", i ), SNDC_GLOBAL, SNVT_TIME )
    foreach ( string name in Names() )
        RegisterNetworkedVariable( name, SNDC_GLOBAL, SNVT_BOOL )
    foreach ( func in file.modes[ Mode() ].inits )
        func()
    Remote_EndRegisteringFunctions()
}
void function AddInit( string mode, void functionref() func )
{
    file.modes[mode].inits.append( func )
}
void function ModeOne() { string mode = "one"; AddInit( mode, First ); AddInit( mode, Second ) }
void function ModeTwo() { string mode = "two"; AddInit( mode, First ) }
void function First() { RegisterNetworkedVariable( "first", SNDC_GLOBAL, SNVT_ENTITY ) }
void function Second() { RegisterNetworkedVariable( "second", SNDC_GLOBAL, SNVT_ENTITY ) }
"""


class Reading(unittest.TestCase):
    def test_loops_and_lists_of_a_mode_count_every_run(self):
        with tempfile.TemporaryDirectory() as folder:
            found = net_scripts.scan([game_scripts(folder, LOOPS)])
            uncounted = resync._uncounted(found)
        row = found[0]
        self.assertEqual((row['least']['SNDC_GLOBAL', 'int32s'], row['most']['SNDC_GLOBAL', 'int32s']), (3, 3))
        self.assertEqual(row['least']['SNDC_GLOBAL', 'times'], 2)
        self.assertEqual((row['least']['SNDC_GLOBAL', 'bools'], row['most']['SNDC_GLOBAL', 'bools']), (0, 1))
        self.assertEqual((row['least']['SNDC_GLOBAL', 'entities'], row['most']['SNDC_GLOBAL', 'entities']), (0, 2))
        self.assertIn('init.gnut line 12', uncounted[0])
        # A pool that fits by what the scripts tell still names the rows only the running game counts.
        row = {'name': 'n', 'kind': 'variable', 'scope': 'SNDC_GLOBAL', 'type': 'kind', 'unknown': True, 'times': 1, 'file': 'a.nut', 'line': 5}
        self.assertEqual(resync._open_ended([row], ('SNDC_GLOBAL', 'ranges')), ['a.nut line 5'])
        self.assertEqual(resync._open_ended([row], ('SNDC_PLAYER_GLOBAL', 'ranges')), [])

    def test_counts_follow_branches(self):
        with tempfile.TemporaryDirectory() as folder:
            found = {row['side']: row for row in net_scripts.scan([game_scripts(folder)])}
        self.assertEqual(set(found), {'SERVER', 'CLIENT'})
        server = found['SERVER']
        self.assertEqual(server['window'], 'Setup')
        self.assertEqual((server['least']['SNDC_GLOBAL', 'bools'], server['most']['SNDC_GLOBAL', 'bools']), (1, 3))
        self.assertEqual((server['least']['SNDC_GLOBAL', 'times'], server['most']['SNDC_GLOBAL', 'times']), (1, 2))
        self.assertEqual((server['least']['SNDC_GLOBAL', 'ranges'], server['most']['SNDC_GLOBAL', 'ranges']), (0, 2))
        self.assertEqual((server['least']['SNDC_GLOBAL', 'entities'], server['most']['SNDC_GLOBAL', 'entities']), (0, 2))
        self.assertEqual((server['most']['functions'], server['most']['functionBytes']), (1, 10))
        self.assertEqual(found['CLIENT']['most']['SNDC_GLOBAL', 'int32s'], 0)
        self.assertNotIn('comment', [row['name'] for row in server['rows']])
        self.assertTrue(any('serverOnly' in text for text in resync._differences(list(found.values()))))

    def test_conditions(self):
        known = {'SERVER': True, 'CLIENT': False}
        for text, value in (('SERVER || X', True), ('CLIENT && X', False), ('SERVER && X', None), ('!CLIENT', True), ('(false)', False)):
            self.assertIs(net_scripts.condition(text, known), value, text)


class Definitions(unittest.TestCase):
    def setUp(self):
        self.definition = resync.example('Test.Network')

    def test_example_is_valid(self):
        self.assertEqual(resync.check(self.definition), ([], []))

    def test_errors(self):
        def broken(change):
            row = copy.deepcopy(self.definition)
            change(row)
            return resync.check(row)[0]

        self.assertTrue(broken(lambda d: d['variables'][0].update(scope='SNDC_NONE')))
        self.assertTrue(broken(lambda d: d['variables'].append(d['variables'][0])))
        self.assertTrue(broken(lambda d: d['variables'][1].update(default=100000)))
        self.assertTrue(broken(lambda d: d['functions'][0]['arguments'][0].update(max=-1)))
        self.assertTrue(broken(lambda d: d['commands'][0]['arguments'][0].update(type='entity')))
        self.assertTrue(broken(lambda d: next(v for v in d['variables'] if v['type'].endswith('OVER_TIME')).update(onChange=True)))

    def test_every_pool_overflows_past_its_capacity(self):
        for scope, data in resync.PROFILE['scopes'].items():
            for kind, rules in resync.PROFILE['types'].items():
                pool, slots = next(iter(rules['slots'].items()))
                rows = [
                    {'name': f'v{n}', 'scope': scope, 'type': kind} | ({'min': 0, 'max': 1} if rules.get('ranged') else {})
                    for n in range(data['capacity'][pool] // slots + 1)
                ]
                errors, _ = resync.check({'format': resync.FORMAT, 'prefix': 'p', 'variables': rows})
                self.assertTrue(any(pool in text for text in errors), (scope, kind))


    def test_plugin_lifts_the_room_of_variables_only(self):
        rows = [{'name': f'v{n}', 'scope': scope, 'type': 'SNVT_BOOL'} for n in range(2) for scope in resync.PROFILE['scopes']]
        rows = [row | {'name': f'{row["name"]}_{n}'} for n, row in enumerate(rows * 40)]
        definition = {'format': resync.FORMAT, 'prefix': 'p', 'variables': rows}
        self.assertTrue(resync.check(definition)[0])
        errors, warnings = resync.check(definition, 'Engine Room')
        self.assertEqual(errors, [])
        self.assertTrue(any('every client need the plugin Engine Room' in line for line in warnings))
        calls = [{'name': f'f{n}', 'window': 'x'} for n in range(resync.PROFILE['functions']['maxCount'] + 1)]
        errors, _ = resync.check(definition | {'functions': calls}, 'Engine Room')
        self.assertTrue(any(line.startswith('functions: ') for line in errors))


class Generation(unittest.TestCase):
    def test_generated_mod_reads_back(self):
        """The reader finds in the generated scripts exactly what the definition says, on both sides."""
        definition = resync.example('Test.Network')
        with tempfile.TemporaryDirectory() as folder:
            mod = Path(folder) / 'mod'
            result = resync.generate(definition, mod)
            for path in result['written']:
                self.assertNotIn(b'\r', Path(path).read_bytes())
            names = {side: resync.modfiles.mod_init_callback('Test.Network', side) for side in resync.PROFILE['sides']}
            found = net_scripts.scan([game_scripts(folder, INIT.replace('Shared()', ''))], [(mod, names, False)])
            self.assertEqual(len(found), 2)
            for row in found:
                self.assertEqual(row['least'], resync.usage(definition), row['side'])
                self.assertEqual([r['name'] for r in row['rows']], [r['name'] for p in ('variables', 'functions') for r in definition[p]])
            self.assertEqual(resync._differences(found), [])

    def test_handlers_are_kept(self):
        definition = resync.example('Test.Network')
        with tempfile.TemporaryDirectory() as folder:
            resync.generate(definition, folder)
            handler = next(Path(folder).rglob('sv_*.gnut'))
            handler.write_text('// mine', encoding='utf-8')
            result = resync.generate(definition, folder)
            self.assertEqual(handler.read_text(encoding='utf-8'), '// mine')
            self.assertTrue(result['missing_handlers'])

    def test_int_range_end_is_exclusive_in_the_engine(self):
        row = {'name': 'F', 'target': 'client', 'arguments': [{'name': 'a', 'type': 'int', 'min': 0, 'max': 9}]}
        self.assertEqual(resync._registration(row), 'Remote_RegisterClientFunction( "F", "int", 0, 10 )')


class Installed(unittest.TestCase):
    def test_game(self):
        if GAME is None:
            self.skipTest('no --game')
        result = resync.scan(GAME)
        self.assertTrue(result['windows'])
        json.dumps({k: v for k, v in result.items() if k != '_found'})


if __name__ == '__main__':
    if '--game' in sys.argv:
        at = sys.argv.index('--game')
        GAME = sys.argv[at + 1]
        del sys.argv[at : at + 2]
    unittest.main()

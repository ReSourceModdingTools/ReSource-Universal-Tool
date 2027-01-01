"""What happened in a test game: the plan for the recorder, its file, and the questions about it. Without a game."""

from datetime import datetime
import json
from pathlib import Path
import struct
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / folder) for folder in ('foundation', 'foundation/scripts', 'app/scripts', 'modules/ReDeploy/scripts')]

from runtime_diagnostics import live_cli, live_events, live_facts, live_fields, live_log

CODE = '48 89 5C 24 ?? 57'
iso = lambda ms: datetime.fromtimestamp(ms / 1000).isoformat(sep=' ', timespec='milliseconds')
TYPES = {
    'who': dict(fields=dict(index=dict(path='+0x58', type='int16'), **{'class': dict(path='+0x78 *', type='text')})),
    'whoHandle': {'path': '@people', 'as': 'who'},
    'call': {'when': [dict(type='uint32', anyBit='0x100')], 'path': '+8 *', 'as': 'text', 'names': {'0': 'server'}},
}


def program(folder, code, data=b''):
    """A Windows program with this code at 0x1000 of the running game and 0x400 of the file."""
    head = bytearray(0x400)
    head[:2] = b'MZ'
    struct.pack_into('<I', head, 0x3C, 0x80)
    head[0x80:0x84] = b'PE\0\0'
    struct.pack_into('<HHI8xH', head, 0x84, 0x8664, 1, 77, 0xF0)
    struct.pack_into('<I', head, 0x80 + 24 + 56, 0x5000)
    struct.pack_into('<8s4I12xI', head, 0x80 + 24 + 0xF0, b'.text', 0x1000, 0x1000, 0x1000, 0x400, 0x60000020)
    path = Path(folder) / 'game.exe'
    path.write_bytes(bytes(head) + code.ljust(0x1000, b'\xCC') + data)
    return path


def value(one):
    if one is None:
        return b'\0'
    if isinstance(one, bool):
        return b'\6' + bytes([one])
    if isinstance(one, int):
        return b'\1' + struct.pack('<q', one)
    if isinstance(one, float):
        return b'\2' + struct.pack('<d', one)
    if isinstance(one, list):
        return b'\5' + struct.pack('<3f', *one)
    return b'\3' + struct.pack('<H', len(one.encode())) + one.encode()


class Ring:
    """Writes the file as the plugin does."""

    def __init__(self, game, sources, capacity=4096):
        self.folder, self.capacity, self.data, self.written = Path(game) / live_log.FOLDER, capacity, bytearray(capacity), 0
        self.folder.mkdir(parents=True, exist_ok=True)
        self.sources, self.last = sources, 0
        plan = [dict(name=name, about='', owner='test', fields=[dict(name=field) for field in fields]) for name, fields in sources.items()]
        (self.folder / live_events.PLAN).write_text(json.dumps(dict(sources=plan)))
        self.save()

    def add(self, name, stamp, *values, tag=None):
        row, body = list(self.sources).index(name), b''.join(map(value, values))
        size = live_events.RECORD.size + len(body) + 7 & ~7
        record = live_events.RECORD.pack((self.written if tag is None else tag) + 1, size, row, len(values), stamp, 1.5, 2, 3, 4, 0) + body
        for i, one in enumerate(record.ljust(size, b'\0')):
            self.data[(self.written + i) % self.capacity] = one
        self.written, self.last = self.written + size, stamp
        return self

    def save(self):
        head = live_events.HEAD.pack(live_events.MAGIC, 1, 1, self.capacity, len(self.sources), 128, 4096, self.written, 0, 1000, 0.0, self.last)
        counts = live_events.COUNT.pack(5, 4, 10, 0, 1, 0) * len(self.sources)
        (self.folder / live_events.RING).write_bytes((head.ljust(128, b'\0') + counts).ljust(4096, b'\0') + self.data)


class Plan(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)

    def maker(self, code=bytes.fromhex('90 48895C2408 57'), **tables):
        return live_events.Maker(live_events.Program(program(self.folder.name, code)), dict(types=TYPES, tables=tables))

    def source(self, maker=None, **entry):
        return (maker or self.maker()).source('a.b', dict(owner='test', pattern=CODE) | entry)

    def test_a_function_is_found_by_its_bytes(self):
        self.assertEqual(self.source(fields={})['at'], 0x1001)

    def test_a_pattern_that_is_not_there_exactly_once_costs_only_this_source(self):
        self.assertIn('0 times', self.source(pattern='11 22 33')['problem'])
        self.assertIn('2 times', self.source(self.maker(bytes.fromhex('48895C2408 57') * 2), fields={})['problem'])

    def test_a_type_made_of_several_gives_a_field_for_each(self):
        fields = self.source(fields=dict(target={'from': 'rcx', 'type': 'who'}))['fields']
        self.assertEqual([one['name'] for one in fields], ['target.index', 'target.class'])
        self.assertEqual(fields[1]['steps'], [dict(do='add', add=0x78), dict(do='load')])

    def test_a_handle_goes_through_its_table(self):
        # 2 instructions name the same place, which is good: lea rdx, [rip + n]
        code = bytes.fromhex('48895C2408 57') + b'\x48\x8D\x15' + struct.pack('<i', 0x100) + b'\x48\x8D\x15' + struct.pack('<i', 0xF9)
        maker = self.maker(code, people=dict(pattern='48 8D 15', offset=3, end=7, apart=48, serial=8))
        step = self.source(maker, fields=dict(by={'from': 'rdx', 'path': '+4', 'type': 'whoHandle'}))['fields'][0]['steps'][1]
        self.assertEqual(step, dict(do='table', at=0x1006 + 7 + 0x100, apart=48, serial=8))
        broken = self.source(fields=dict(by={'from': 'rdx', 'type': 'whoHandle'}))
        self.assertIn('no table people', broken['problem'])

    def test_the_condition_of_a_type_is_about_the_place_it_is_used_at(self):
        one = self.source(fields=dict(what={'from': 'r8', 'path': '+16', 'type': 'call'}))['fields'][0]
        self.assertEqual(one['when'], [{'from': 'r8', 'steps': [dict(do='add', add=16)], 'type': 'uint32', 'is': 'anyBit', 'value': 0x100}])
        self.assertEqual((one['type'], one['names'], len(one['steps'])), ('text', {'0': 'server'}, 3))

    def test_an_index_out_of_a_register_or_the_memory(self):
        self.assertEqual(self.maker().steps('[r8 -1]*16 [rcx+0x78 0]*8'), [
            {'do': 'index', 'from': 'r8', 'add': -1, 'scale': 16}, {'do': 'index', 'from': 'rcx', 'add': 0, 'scale': 8, 'inside': 0x78}])  # fmt: skip

    def test_what_cannot_be_understood_is_named(self):
        for fields, said in (
            (dict(a={'from': 'rcx', 'path': '+8 ! 4', 'type': 'int32'}), '! 4'),
            (dict(a={'from': 'rcx', 'type': 'nothing'}), 'no type nothing'),
            (dict(a={'type': 'int32'}), 'from where'),
            (dict(a={'from': 'rcx'}), 'not complete'),
        ):
            self.assertIn(said, self.source(fields=fields)['problem'])

    def test_a_repeated_value_is_1_field_for_each_number(self):
        one = self.source(fields={'argument{n}': {'repeat': [1, 2], 'from': 'rcx', 'path': '+{n}', 'type': 'int32', 'when': [dict(type='int32', atLeast='{n+1}')]}})
        self.assertEqual([(f['name'], f['steps'][0]['add'], f['when'][0]['value']) for f in one['fields']], [('argument1', 1, 2), ('argument2', 2, 3)])

    def test_a_mod_brings_its_own_source(self):
        game = Path(self.folder.name)
        mod = game / 'mods/Someone.Mod'
        mod.mkdir(parents=True)
        added = dict(format=live_fields.FORMAT, events=dict(sources={'my.event': dict(pattern=CODE, fields={}), 'signal': dict(pattern=CODE)}))
        (mod / live_fields.NAME).write_text(json.dumps(added))
        (mod / 'mod.vdf').write_text('"mod"\n{\n"name" "m"\n"id" "Someone.Mod"\n"description" "d"\n"author" "a"\n"version" "1.0.0"\n}\n')
        known = live_fields.load(game)
        if not known['events']['sources'].get('my.event'):
            self.fail(known['problems'])
        self.assertEqual(known['events']['sources']['my.event']['owner'], 'Someone.Mod')
        self.assertEqual(known['events']['sources']['signal']['owner'], 'RUT')
        self.assertTrue(any('signal is already given by RUT' in one for one in known['problems']))


class Questions(unittest.TestCase):
    SOURCES = {'damage.dealt': ['entity.index', 'entity.class', 'amount'], 'thread.started': ['side', 'thread.function', 'thread.file'], 'pak.requested': ['pak']}

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.game, self.start = Path(folder.name), time.time() * 1000 - 5000
        self.ring = Ring(self.game, self.SOURCES)

    def fill(self, count=6):
        for i in range(count):
            self.ring.add('damage.dealt', self.start + i * 100, 10 + i % 2, 'npc_soldier' if i % 2 else 'player', 2.5)
        self.ring.add('thread.started', self.start + count * 100, 'server', 'SpawnWave', 'ai/waves.nut')
        self.ring.save()

    def find(self, *args, **more):
        return live_events.find(self.game, *args, log=False, **more)[0]

    def test_everything_in_its_order(self):
        self.fill()
        found = self.find()
        self.assertEqual([one['event'] for one in found], ['damage.dealt'] * 6 + ['thread.started'])
        self.assertEqual((found[-1]['side'], found[0]['values']), ('server', {'entity.index': 10, 'entity.class': 'player', 'amount': 2.5}))

    def test_narrowed_by_kind_entity_time_and_text(self):
        self.fill()
        self.assertEqual(len(self.find(kinds=['damage'])), 6)
        self.assertEqual(len(self.find(kinds=['*.started'])), 1)
        self.assertEqual(len(self.find(entity='npc_*')), 3)
        self.assertEqual(len(self.find(entity='10')), 3)
        self.assertEqual(len(self.find(self.start + 150, self.start + 450)), 3)
        self.assertEqual(len(self.find(texts=['wave', 'nut'])), 1)

    def test_the_oldest_are_overwritten_and_the_rest_is_whole(self):
        self.fill(200)
        found = self.find()
        self.assertGreater(len(found), 20)
        self.assertLess(len(found), 60)
        self.assertEqual(found[-1]['values']['thread.function'], 'SpawnWave')
        self.assertEqual(len(self.find(self.start + 19_850)), 2)

    def test_an_event_that_is_not_written_to_its_end_is_passed_over(self):
        self.ring.add('pak.requested', self.start, 'a.rpak').add('pak.requested', self.start, 'half.rpak', tag=1 << 40).add('pak.requested', self.start, 'b.rpak')
        self.ring.save()
        self.assertEqual([one['values']['pak'] for one in self.find()], ['a.rpak', 'b.rpak'])

    def test_a_source_the_plugin_did_not_take_says_why(self):
        self.fill(1)
        path = self.ring.folder / live_events.RING
        data = bytearray(path.read_bytes())
        live_events.COUNT.pack_into(data, 128, 0, 0, 0, 0, 0, 13)
        path.write_bytes(data)
        why = 'a floating point register is no index'

        def told(started):
            (self.ring.folder / 'events-refused.json').write_text(json.dumps(dict(started=started, sources={'damage.dealt': why})))
            with live_events.Ring(self.game) as ring:
                return [one.get('problem') for one in ring.sources()]

        self.assertEqual(told(1), [why] + [None] * (len(self.ring.sources) - 1))
        self.assertIn('left no reason, error 13', told(2)[0])  # of an earlier start

    def test_a_text_for_people(self):
        self.fill(1)
        texts = [live_events.event_text(one) for one in self.find()]
        self.assertIn('damage.dealt entity=player#10 amount=2.5', texts[0])
        self.assertIn('server thread.started thread=SpawnWave (ai/waves.nut)', texts[1])

    def test_the_same_event_in_a_row_is_counted(self):
        for i in range(3):
            self.ring.add('pak.requested', self.start + i, 'a.rpak')
        self.ring.save()
        self.assertEqual([one['times'] for one in live_events.together(self.find())], [3])

    def test_a_script_error_gets_the_events_of_its_call_stack(self):
        self.fill()
        error = dict(time=iso(self.start + 700), side='server', stack=[dict(function='SpawnWave', file='ai/waves.nut', line=3)])
        self.assertEqual([one['event'] for one in live_events.before(self.game, error)], ['thread.started'])
        self.assertEqual(live_events.before(self.game / 'nothing', error), [])

    def test_lines_of_plugins_are_events(self):
        line = dict(time=iso(self.start), side='engine', kind='info', text='[ResourceAssetLimit] limit_raised name=models from=1024 to="4 096" count=2')
        event = live_events.of_line(line)
        self.assertEqual(event['event'], 'ResourceAssetLimit.limit_raised')
        self.assertEqual(event['values'], {'name': 'models', 'from': '1024', 'to': '4 096', 'count': '2'})
        self.assertIsNone(live_events.of_line(line | dict(text='[Foo] Just a sentence')))

    def test_without_a_recording_it_says_so(self):
        found, bad = live_events.find(self.game / 'nothing', log=False)
        self.assertEqual((found, len(bad)), ([], 1))

    def test_what_came_and_went_between_2_moments(self):
        ends = {'entity.removed': ('entity.spawned', 'entity.index')}
        row = lambda name, index: dict(event=name, side='server', time=1, values={'entity.index': index})
        found = live_facts.difference([row('entity.spawned', 5), row('entity.spawned', 6), row('entity.removed', 5), row('entity.removed', 2)], ends)
        self.assertEqual([one['values']['entity.index'] for one in found['came']['entity.spawned']], [6])
        self.assertEqual([one['values']['entity.index'] for one in found['went']['entity.removed']], [2])
        self.assertEqual(found['counts'], {'entity.spawned': 2, 'entity.removed': 2})

    def test_state_is_compared_by_the_number_of_an_entity(self):
        before, after = ({'players': [dict(index=i, health=h) for i, h in rows]} for rows in ([(1, 100), (2, 50)], [(2, 50), (1, 40)]))
        self.assertEqual(live_facts.state_changes(before, after), [dict(name='players[1].health', before=100, after=40)])

    def test_a_number_gets_the_name_script_has_for_it_only_in_the_same_start(self):
        self.ring = Ring(self.game, {'damage.dealt': ['source']})
        self.ring.add('damage.dealt', self.start, 7).save()
        plan = json.loads((self.ring.folder / live_events.PLAN).read_text())
        plan['sources'][0]['fields'] = [dict(name='source', namesFrom='eDamage')]
        (self.ring.folder / live_events.PLAN).write_text(json.dumps(plan))
        for started, expected in ((1, 'melee'), (2, 7)):
            (self.ring.folder / live_facts.NAMES).write_text(json.dumps(dict(started=started, names=dict(eDamage={'7': 'melee'}))))
            self.assertEqual(self.find()[0]['values'], dict(source=expected))

    def test_where_a_name_comes_from(self):
        for path, text in (('platform/scripts/vscripts/a.nut', '// function Spawn( x )\nvoid function Spawn( int x )\n{\n\tPlay( "spawn_sound" )\n}\n'), ('platform/scripts/weapons/gun.txt', '"a" "spawn_sound"')):
            path = self.game / path
            path.parent.mkdir(parents=True)
            path.write_text(text)
        places = live_fields.load(self.game)['places']
        told = lambda name: [(one['what'], one['file'].rpartition('/')[2], one.get('line')) for one in live_facts.search(self.game, name, places)[0]]
        self.assertEqual(told('Spawn')[0], ('function in script', 'a.nut', 2))
        self.assertEqual(told('gun'), [('weapon file', 'gun.txt', None)])
        self.assertEqual(told('spawn_sound'), [('named in script', 'a.nut', 4), ('named in a weapon file', 'gun.txt', 1)])

    def test_a_trace_asks_every_source_of_calls_and_ends_them(self):
        plan = dict(sources=[dict(name='call.a', trace='function'), dict(name='b'), dict(name='call.c', trace='function', problem='x')])
        on, off = live_facts.trace_items(plan, ['Spawn*', 'Kill']), live_facts.trace_items(plan, [])
        self.assertEqual(on, [dict(do='events', source='call.a', on=True, field='function', wanted='Spawn*|Kill')])
        self.assertFalse(off[0]['on'])

    def test_a_time_as_the_answers_show_it(self):
        text = time.strftime('%H:%M:%S', time.localtime(self.start / 1000)) + f'.{int(self.start % 1000):03d}'
        self.assertAlmostEqual(live_cli.moment(text), self.start, delta=1.5)


if __name__ == '__main__':
    unittest.main()

"""What the live tool notices by itself: see foundation/runtime_diagnostics/live_watch.py and live_scenario.py."""

from pathlib import Path
import json
import re
import sys
import tempfile
import unittest

sys.path[:0] = [str(Path(__file__).resolve().parents[1]), str(Path(__file__).resolve().parents[1] / 'foundation/scripts')]

from foundation.runtime_diagnostics import live_fields, live_log, live_scenario, live_watch  # noqa: E402

FOLDER = Path(live_watch.__file__).parent
WATCH = {'about': 'x', 'each': 'GetNPCArray()', 'as': 'npc', 'every': 1.0, 'when': 'true', 'kind': ['npc.GetClassName()'], 'acts': {'place': 'npc.GetOrigin()'},
         'who': '{class} {index}', 'short': 'it did nothing', 'say': 'it does nothing', 'facts': {'class': 'npc.GetClassName()'}, 'threads': True, 'owner': 'RUT'}  # fmt: skip
SCENARIO = {'about': 'x', 'each': 'GetNPCArray()', 'as': 'npc', 'every': 0.1, 'starts': 'true', 'kind': ['npc.GetClassName()'], 'who': '{class} {index}',
            'steps': [{'name': 'lands', 'until': 'a'}, {'name': 'fires', 'when': 'b', 'until': 'c'}], 'facts': {'class': 'x'}, 'owner': 'RUT'}  # fmt: skip


class Console:
    """Answers as the game does: answers are the values of the looks, one after the other."""

    def __init__(self, *answers, facts=None):
        self.answers, self.facts, self.game, self.asked, self.mark = list(answers), facts or {'class': 'npc_titan'}, Path('game'), [], None

    def scripts(self, parts):
        self.asked += [code for code, _, _ in parts]
        return [dict(status='ok', value='') if value == 'body' else dict(status='no output') for _, _, value in parts], 0, 0

    def script(self, code, side='server', value=None):
        self.asked.append(code)
        return dict(status='ok', value=self.answers.pop(0) if self.answers else {})


class Looks(live_watch.Looks):
    def facts(self, one, index, more=()):
        return self.console.facts

    def threads(self, seconds):
        return ['TitanNPC_Think']


def looks(data, known, *answers, learn=False, facts=None):
    console = Console(*answers, facts=facts)
    made = Looks(console, {'watch': {}, 'scenarios': {}} | data, live_watch.Reference(known), learn)
    made.begin()
    console.answers = [{made.mark + name: dict(dict(rows=[], done=[], bad='', lasted={}), **row) for name, row in one.items()} for one in answers]
    return made


class Lasting(unittest.TestCase):
    def test_a_limit_grows_out_of_what_was_measured(self):
        known = live_watch.Reference({'a': {'npc|idle': [4, 8.0, 16.0, 2.0]}})
        self.assertEqual(known.about('a', 'npc|idle')['limit'], 2.5)  # all the same: only the 1 case more

    def test_a_kind_not_measured_takes_the_next_wider_one(self):
        known = live_watch.Reference({'a': {'npc|idle': [1, 2.0, 4.0, 2.0], 'titan|idle': [1, 9.0, 81.0, 9.0]}})
        self.assertEqual(known.about('a', 'npc|combat')['longest'], 2.0)
        self.assertEqual(known.about('a', 'npc|combat')['kind'], 'npc')
        self.assertEqual(known.about('a', 'drone|combat')['longest'], 9.0)

    def test_what_was_never_measured_has_no_limit(self):
        self.assertIsNone(live_watch.Reference().about('a', 'npc'))

    def test_what_has_no_end_where_it_works_has_no_limit(self):
        self.assertIsNone(live_watch.Reference({'a': {'npc': [3, 3.0, 3.0, 1.0, 1]}}).about('a', 'npc'))

    def test_what_is_learned_twice_is_joined(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'one.json'
            for seconds in (1.0, 3.0):
                learned = live_watch.Reference()
                learned.add('a', 'npc', [1, seconds, seconds * seconds, seconds])
                learned.save(path, {'game': 'x'})
            kept = json.loads(path.read_text(encoding='utf-8'))
            self.assertEqual(kept['lasts']['a']['npc'], [2, 4.0, 10.0, 3.0, 0])
            self.assertEqual(len(kept['learnedFrom']), 2)


class Acting(unittest.TestCase):
    known = {'w': {'npc_titan': [4, 8.0, 16.0, 2.0]}}

    def test_what_lasts_longer_than_it_may_is_told_once_with_facts(self):
        rows = lambda seconds: {'w': {'rows': [['7', 'npc_titan', seconds, 0.0]]}}
        made = looks({'watch': {'w': WATCH}}, self.known, rows(3.0), rows(4.0), rows(5.0))
        self.assertEqual(made.look(), [])  # 2.5 s and 1 look
        (value, text), = made.look()
        self.assertEqual(value['entities'], [7])
        self.assertIn('npc_titan 7', text)
        self.assertIn('TitanNPC_Think', text)
        self.assertEqual(made.look(), [])

    def test_going_on_is_told_and_raises_the_limit(self):
        rows = lambda seconds: {'w': {'rows': [['7', 'npc_titan', seconds, 0.0]]}}
        made = looks({'watch': {'w': WATCH}}, self.known, rows(6.0), rows(0.5), rows(6.5))
        self.assertEqual(len(made.look()), 1)
        self.assertIn('GOES ON', made.look()[0][1])
        self.assertEqual(made.look(), [])

    def test_many_at_once_are_1_notice(self):
        made = looks({'watch': {'w': WATCH}}, self.known, {'w': {'rows': [[str(i), 'npc_titan', 9.0, 0.0] for i in range(30)]}})
        (value, text), = made.look()
        self.assertEqual(len(value['entities']), 30)
        self.assertIn('the same for 29 more', text)

    def test_the_animation_itself_may_last(self):
        made = looks({'watch': {'w': WATCH}}, self.known, {'w': {'rows': [['7', 'npc_titan', 9.0, 20.0]]}})
        self.assertEqual(made.look(), [])

    def test_a_mistake_in_a_watch_is_told_once(self):
        made = looks({'watch': {'w': WATCH}}, self.known, {'w': {'bad': 'no such thing'}}, {'w': {'bad': 'no such thing'}})
        self.assertIn('no such thing', made.look()[0][1])
        self.assertEqual(made.look(), [])

    def test_learning_keeps_what_lasted_and_tells_nothing(self):
        made = looks({'watch': {'w': WATCH}}, {}, {'w': {'rows': [['7', 'npc_titan', 99.0, 0.0]], 'lasted': {'npc_titan': [2, 4.0, 8.0, 2.0]}}}, learn=True)
        self.assertEqual(made.look(), [])
        made._keep()
        self.assertEqual(made.learned.data['w']['npc_titan'], [2, 4.0, 8.0, 2.0, 1])  # entity 7 never ended


class Steps(unittest.TestCase):
    known = {'s/lands': {'npc_titan': [4, 8.0, 16.0, 2.0]}, 's/fires': {'npc_titan': [4, 8.0, 16.0, 2.0]}}

    def row(self, step, waits, times):
        return {'s': {'rows': [['7', 'npc_titan', step, waits, times, 10.0]]}}

    def test_the_first_step_that_does_not_come_is_told_once(self):
        made = looks({'scenarios': {'s': SCENARIO}}, self.known, self.row(1, 2.0, [1.5]), self.row(1, 3.0, [1.5]), self.row(1, 4.0, [1.5]))
        self.assertEqual(made.look(), [])
        (value, text), = made.look()
        self.assertEqual((value['step'], value['result'], value['times']), ('fires', 'failed', {'lands': 1.5}))
        self.assertIn('STEP FAILED', text)
        self.assertEqual(made.look(), [])

    def test_a_step_that_may_not_come_yet_has_no_clock(self):
        made = looks({'scenarios': {'s': SCENARIO}}, self.known, self.row(1, -1.0, [1.5]))
        self.assertEqual(made.look(), [])

    def test_every_step_is_1_notice_with_the_times(self):
        made = looks({'scenarios': {'s': SCENARIO}}, self.known, self.row(2, -1.0, [1.5, 1.0]), self.row(2, -1.0, [1.5, 1.0]))
        (value, text), = made.look()
        self.assertEqual(value['result'], 'passed')
        self.assertIn('fires', text)
        self.assertEqual(made.look(), [])


class Errors(unittest.TestCase):
    def test_another_error_at_the_same_place_is_told_with_its_own_text(self):
        one = dict(side='SERVER', stack=['a.nut 325'], code='x()', message='entity 12 is not valid')
        told = live_log.Repeats()
        self.assertEqual(told.add(one), 1)
        self.assertEqual(told.add(one | dict(message='entity 13 is not valid')), 2)
        self.assertEqual(told.add(one | dict(message='the index does not exist')), 1)


class Code(unittest.TestCase):
    def test_the_data_of_rut_makes_whole_code(self):
        data = json.loads((FOLDER / 'live-watch.json').read_text(encoding='utf-8'))
        for name, one in {**data['watch'], **data['scenarios']}.items():
            with self.subTest(name):
                code = live_watch.look_code(name, one)
                self.assertNotRegex(code, r'%\(\w+\)')
                plain = re.sub(r'"(\\.|[^"\\])*"', '', code)
                for begin, end in ('{}', '()', '[]'):
                    self.assertEqual(plain.count(begin), plain.count(end))

    def test_the_reference_of_rut_fits_its_data(self):
        data = json.loads((FOLDER / 'live-watch.json').read_text(encoding='utf-8'))
        known = json.loads((FOLDER / live_watch.NAME).read_text(encoding='utf-8'))['lasts']
        names = {*data['watch'], *(f"{name}/{step['name']}" for name, one in data['scenarios'].items() for step in one['steps'])}
        self.assertEqual(known.keys() - names, set())

    def test_an_option_a_scenario_does_not_have_is_refused(self):
        with self.assertRaises(ValueError):
            live_scenario.chosen({'options': {'class': {'default': ''}}}, {'clas': 'x'})


if __name__ == '__main__':
    unittest.main()

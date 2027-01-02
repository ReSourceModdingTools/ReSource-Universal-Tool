"""What a mod of ReConnect calls is checked against the chosen game's own scripts and program."""

import sys
import tempfile
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(ROOT / 'modules/ReInterface/scripts')]
import universal_reconnect as reconnect  # noqa: E402


class Report:
    def __init__(self):
        self.errors, self.warnings = [], []

    def error(self, _item, _field, text):
        self.errors.append(text)

    def warn(self, _item, _field, text):
        self.warnings.append(text)


class GameFunctions(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.game = Path(folder.name)
        self.scripts = self.game / 'platform/scripts/vscripts'
        self.scripts.mkdir(parents=True)
        (self.scripts / 'all.nut').write_text('globalize_all_functions\nvoid function Everyone()\n{\n}\n', encoding='utf-8')
        (self.scripts / 'doors.gnut').write_text(
            'global function Shared\nvoid function Shared()\n{\n\tKept()\n\tNative( "Quoted()" ) // Remark()\n}\n'
            'void function Kept()\n{\n}\n', encoding='utf-8')
        (self.game / 'r5apex.exe').write_bytes(b'x\0OnlyEngine\0Kept\0y')

    def check(self, apis, members=()):
        report, used = Report(), reconnect._used_apis
        reconnect._used_apis = lambda plan: (set(apis), {'Shared', 'Kept'})
        try:
            reconnect.verify_apis({}, report, game=self.game, members=set(members))
        finally:
            reconnect._used_apis = used
        return report.errors

    def test_functions_of_the_game(self):
        shared, callable_names, private = reconnect._game_functions(self.game)
        self.assertEqual(shared, {'Everyone', 'Shared'})
        self.assertEqual(private, {'Kept'})
        self.assertIn('Native', callable_names)
        self.assertFalse(callable_names & {'Kept', 'Quoted', 'Remark'})

    def test_what_is_reported(self):
        errors = self.check({'Everyone', 'Shared', 'Native', 'OnlyEngine', 'Kept', 'Nowhere'})
        self.assertEqual(len(errors), 3)
        self.assertIn('Kept', errors[0])
        self.assertIn('Nowhere', errors[1])
        self.assertIn('Run function', errors[2])

    def test_a_member_is_not_the_scripts_own_function(self):
        self.assertEqual(self.check({'Kept'} | {'Shared'}, members={'Kept'}), ['Run function: the game scripts share no function named Kept'])

    def test_a_door_is_locked_by_the_mods_own_function(self):
        item = reconnect.item_defaults()
        item.update(name='Panel', id='panel', target='panel')
        item['hold'].update(on=True, text='Hold', busy='Working', actions=[{'type': 'door', 'mode': 'lock', 'target': 'gate'}])
        result = reconnect.generate(dict(reconnect.new_doc(), items=[item]))
        self.assertEqual(result['errors'], [])
        text = '\n'.join(file['text'] for file in result['files'])
        self.assertRegex(text, r'void function \w+_LockDoor\( entity door, bool locked \)')
        self.assertNotRegex(text, r'(?<!\w)(Unl|L)ockDoor\(')

    def test_a_placed_prop_has_its_name_before_the_spawn(self):
        item = reconnect.item_defaults()
        item.update(name='Panel', id='panel', place='spawn', model='mdl/a.rmdl')
        item['tap'].update(on=True, text='Use', actions=[{'type': 'sound', 'value': 'Beep'}])
        result = reconnect.generate(dict(reconnect.new_doc(), items=[item]))
        self.assertEqual(result['errors'], [])
        text = '\n'.join(file['text'] for file in result['files'])
        self.assertNotIn('CreatePropDynamic(', text)
        self.assertLess(text.index('ent.SetScriptName('), text.index('DispatchSpawn( ent )'))


if __name__ == '__main__':
    unittest.main()

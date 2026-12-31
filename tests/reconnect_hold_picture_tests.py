"""A hold uses the game's own hold ring, or the progress bar with a picture when the document names one."""

import json
import sys
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(ROOT / 'modules/ReInterface/scripts')]
import universal_reconnect as reconnect  # noqa: E402

EXAMPLES = ROOT / 'app/tutorials/examples/reconnect'


def document(**hold):
    item = reconnect.item_defaults()
    item.update(name='Panel', id='panel', target='panel')
    item['hold'].update(on=True, text='Hold %use_long%', busy='Working', actions=[{'type': 'message', 'value': 'Done'}])
    item['hold'].update(hold)
    return dict(reconnect.new_doc(), items=[item])


class HoldPicture(unittest.TestCase):
    def script(self, doc):
        result = reconnect.generate(doc)
        self.assertEqual(result['errors'], [])
        return '\n'.join(file['text'] for file in result['files'])

    def check_ring(self, doc):
        text = self.script(doc)
        self.assertIn('settings.displayRui = $"ui/extended_use_hint.rpak"\n', text)
        self.assertIn('settings.displayRuiFunc = DefaultExtendedUseRui\n', text)
        self.assertIn('settings.hint = "#RUT_INTERACT_PANEL_BUSY"\n', text)
        for other in ('health_use_progress', 'settings.icon', '_HoldRui'):
            self.assertNotIn(other, text)

    def test_no_picture_by_default(self):
        doc = document()
        self.assertEqual(doc['items'][0]['hold']['icon'], '')
        self.check_ring(doc)
        del doc['items'][0]['hold']['icon']
        self.check_ring(doc)

    def test_chosen_picture_is_kept(self):
        text = self.script(document(icon='rui/example/picture'))
        self.assertIn('settings.icon = $"rui/example/picture"\n', text)
        self.assertIn('settings.displayRui = $"ui/health_use_progress.rpak"\n', text)
        self.assertRegex(text, r'settings\.displayRuiFunc = \w+_HoldRui\n')
        self.assertIn('RuiSetImage( rui, "icon", settings.icon )', text)
        self.assertNotIn('extended_use_hint', text)

    def test_wrong_picture_is_an_error(self):
        for icon in ('two words', 'a"b', None, 3):
            with self.subTest(icon=icon):
                fields = [row['field'] for row in reconnect.generate(document(icon=icon))['errors']]
                self.assertIn('hold.icon', fields)

    def test_imported_example_matches_the_importer(self):
        doc = reconnect.load_doc(EXAMPLES / 'example_interactables.rutinteract.json')
        self.assertGreater(reconnect.import_map(EXAMPLES / 'example_map.ent', doc), 0)
        shipped = json.loads((EXAMPLES / 'example_after_import.rutinteract.json').read_text(encoding='utf-8'))['items']
        pictures = lambda rows: {row['id']: row['hold'].get('icon', '') for row in rows}
        self.assertEqual(pictures(shipped), pictures(doc['items']))


if __name__ == '__main__':
    unittest.main()

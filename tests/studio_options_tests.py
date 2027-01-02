"""The options remdl.exe accepts, its --help, the reference and the window's fields agree. Needs a built remdl.exe."""

import json
from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from studio_break_tests import ROOT, remdl  # noqa: E402

sys.path.insert(0, str(ROOT / 'app/scripts'))
import universal_worker  # noqa: E402

universal_worker.configure_paths()
import universal_studio_physics  # noqa: E402

# RUT does these itself; remdl.exe and its reference do not know them.
OWN = {'normalize-animation', *universal_studio_physics.COMMANDS}
SOURCE = ROOT / 'modules/ReMDL/studio/source'


def reference():
    """{option: usage and text} as written in the reference."""
    text = (SOURCE / 'StudioGui/CliReference.cs').read_text(encoding='utf-8')
    return dict(re.findall(r'\["(--[\w-]+)"\] = new\((.*?)\)[,\n]', text, re.S))


class Options(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.reference = reference()
        cls.actions = {
            action['id']: {x['options'][0]: x for x in action['fields'] if x['options']}
            for action in universal_worker.studio_actions()
            if action['id'] not in OWN
        }

    def test_every_option_has_its_text(self):
        for command, fields in self.actions.items():
            for flag, field in fields.items():
                with self.subTest(command=command, flag=flag):
                    self.assertIn(flag, self.reference)
                    self.assertNotIn('See the ReMDL CLI reference', field['reference'])
                    text = ''.join(re.findall(r'"([^"]*)"', self.reference[flag].split('",', 1)[1]))
                    self.assertEqual(field['reference'], text)

    def test_every_option_and_value_has_its_words(self):
        words = json.loads((ROOT / 'modules/ReMDL/studio/option-words.json').read_text(encoding='utf-8'))
        flags = {flag for fields in self.actions.values() for flag in fields}
        for command, own in words['commands'].items():
            self.assertTrue(own['description'])
            if command not in OWN:
                self.assertLessEqual({'--' + x for x in own.get('fields', {})}, set(self.actions[command]))
        self.assertLessEqual(set(self.actions), set(words['commands']))
        for flag in flags:
            with self.subTest(flag=flag):
                self.assertTrue(words['fields'][flag[2:]]['label'])
                self.assertTrue(words['fields'][flag[2:]]['help'])
        for command, fields in self.actions.items():
            for flag, field in fields.items():
                with self.subTest(command=command, flag=flag):
                    if field['choices'] and flag != '--target':
                        self.assertEqual(set(field['choice_labels']), set(field['choices']))

    def test_named_values_become_a_list(self):
        for command, fields in self.actions.items():
            for flag, field in fields.items():
                usage = re.match(r'"--[\w-]+ ?([^"]*)"', self.reference[flag])[1]
                with self.subTest(command=command, flag=flag, usage=usage):
                    named = re.fullmatch(r'[a-z0-9-]+(\|[a-z0-9-]+)+', usage)
                    self.assertEqual(field['choices'], usage.split('|') if named else [])
                    # A path says whether it is a file, a folder or either; any other value is plain.
                    path = 'file' if field['file'] else {'DIR': 'folder', 'FOLDER': 'folder', 'PATH': 'path'}.get(usage, 'value')
                    self.assertEqual(field['kind'], 'choice' if named else path if usage else 'boolean')

    def test_files_have_a_browse_button(self):
        for command, fields in self.actions.items():
            for flag, field in fields.items():
                usage = re.match(r'"--[\w-]+ ?([^"]*)"', self.reference[flag])[1]
                with self.subTest(command=command, flag=flag, usage=usage):
                    named = usage == 'FILE' or re.search(r'\w\.[a-z]+(\||$)', usage) and not usage.startswith('PATH')
                    self.assertEqual(field['file'], bool(named))
        self.assertTrue(self.actions['compile']['--surface-list']['file'])

    def test_help_lists_every_accepted_option(self):
        usage = re.sub(r'\n +', ' ', remdl('--help').stdout)
        shown = {}
        for line in usage.splitlines():
            if match := re.match(r'remdl (\S+)', line.strip()):
                shown[match[1]] = set(re.findall(r'--[a-z][a-z-]*', line))
        for command, fields in self.actions.items():
            with self.subTest(command=command):
                self.assertEqual(shown[command], set(fields))


if __name__ == '__main__':
    unittest.main()

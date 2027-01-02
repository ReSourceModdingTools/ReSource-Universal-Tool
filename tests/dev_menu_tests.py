"""The developer menu: every action stands in 1 place, and mods add entries through the 1 registration. No game needed."""

import re
import unittest
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUNDLED = ROOT / 'mods'
MENU = BUNDLED / 'dev-menu/payload/mods/ResourceDevMenu/scripts/vscripts'
REGISTERED = re.compile(r'resourceDevMenu\s*\[\s*"([^"]+)"\s*\]\s*<-\s*"(\w+)"')
STRING = r'"((?:[^"\\]|\\.)*)"'


def code(path):
    """The script without its comments."""
    return re.sub(r'(?<!:)//[^\n]*', '', path.read_text(encoding='utf-8'))


def scripts():
    for folder in (BUNDLED, ROOT / 'plugins'):
        for path in sorted(folder.rglob('*')):
            if path.suffix in ('.gnut', '.nut'):
                yield path


TEXTS = {path: code(path) for path in scripts()}
MODS = {path: text for path, text in TEXTS.items() if REGISTERED.search(text)}
PAGES = {**MODS, **{p: t for p, t in TEXTS.items() if p.name == 'ui_resource_tf2_titan_npc_dev.gnut'}}


def constants(text):
    return dict(re.findall(rf'const string (\w+) = {STRING}', text))


def body(text, name):
    found = re.search(rf'function {name}\([^\n]*\)\n\{{\n(.*?)\n\}}', text, re.S)
    return found[1] if found else ''


def actions(text):
    """What the entries of a script do, as far as it is written out: the whole text of each command, action, page or test."""
    found = []
    for line in text.splitlines():
        if re.search(r'void function|global function|getroottable|printt|^const|Warn\(', line.strip()):
            continue
        call = re.search(r'\b(AddCommand|AddAction|AddRow|TitanLooks_AddRow|DevMenu_(?:AddPage|AddTest|Test|Ids|Choices|Idles|Page))\((.*)\)', line)
        if call:
            found.append(action_of(call[1], call[2]))
        else:
            found += [f'{kind} {value}' for kind, value in re.findall(rf'\b(command|action|page) = {STRING}', line)]
    return [a for a in found if a]


def action_of(call, rest):
    parts = [p.strip() for p in re.findall(r'(?:"(?:[^"\\]|\\.)*"|[^,"])+', rest)]
    if call in ('DevMenu_Page', 'DevMenu_AddPage'):
        return 'page ' + parts[-1].strip('"')
    if call in ('DevMenu_Ids', 'DevMenu_Choices', 'DevMenu_Idles'):
        return 'list ' + ' '.join(parts[1:])
    # A helper that passes on what its caller named is no entry.
    return None if re.match(r'[a-z]\w*(?: \+|$)', parts[-1]) and call.startswith('DevMenu_') else 'run ' + parts[-1]


class DevMenu(unittest.TestCase):
    def test_the_mods_with_entries_are_found(self):
        ids = {found[1] for text in MODS.values() for found in REGISTERED.finditer(text)}
        self.assertLessEqual({'ResourceDevMenu', 'ResourceTitanSystems', 'ResourceTitans', 'ResourcePilotAbilities',
                              'ResourceTitanfallPilotLoadouts', 'ResourceNpcDev'}, ids)

    def test_no_action_stands_in_2_places(self):
        seen = Counter()
        for text in PAGES.values():
            found = actions(text)
            self.assertTrue(found)
            seen.update(found)
        self.assertGreater(len(seen), 120)
        self.assertEqual([a for a, count in seen.items() if count > 1], [])

    def test_only_the_menu_draws_on_the_first_page(self):
        users = [p.name for p, text in TEXTS.items() if 'AddUICallback_OnDevMenuLoaded' in text]
        self.assertEqual(users, ['ui_resource_dev_menu.gnut'])

    def test_what_the_menu_calls_by_name_is_global(self):
        for path, text in PAGES.items():
            names = [m[2] for m in REGISTERED.finditer(text)]
            names += re.findall(r'AddAction\([^\n]*"(\w+)" \)', text) + re.findall(r'DevMenu_AddPage\( rows,[^\n]*"(\w+)" \)', text)
            names += re.findall(r'action = "(\w+)"', text)
            for name in names:
                with self.subTest(script=path.name, name=name):
                    self.assertRegex(text, rf'global function {name}\b')
                    self.assertRegex(text, rf'\n(?:array|void) function {name}\(\)')

    def test_sections_are_shared(self):
        known = set(re.findall(STRING, re.search(r'SECTIONS = \[(.*?)\]', TEXTS[MENU / 'ui_resource_dev_menu.gnut'])[1]))
        for path, text in PAGES.items():
            named = set(re.findall(rf'section = {STRING}', text)) | set(re.findall(rf'(?<!TitanLooks_AddRow)\( rows, {STRING}, ', text))
            named |= {v for k, v in constants(text).items() if k in ('SECTION', 'TACTICALS', 'BOOSTS')}
            if path.name == 'ui_resource_tf2_titan_dev.gnut':
                named.add(re.search(rf'string section = {STRING}', text)[1])
            self.assertTrue(named, path.name)
            self.assertLessEqual({name.split('/')[0] for name in named}, known, path.name)

    def test_scripts_follow_the_rules_of_the_compiler(self):
        both = '\n'.join(TEXTS[p] for p in MENU.glob('*.gnut'))
        for side in ('CodeCallback', 'ClientCodeCallback', 'UICodeCallback'):
            self.assertIn(f'global function {side}_ResourceDevMenu_ModInit', both)
        for path in [*PAGES, *MENU.glob('*.gnut')]:
            text = TEXTS[path]
            with self.subTest(script=path.name):
                self.assertRegex(text, r'(?m)^untyped$')
                self.assertNotRegex(text, r'(?m)^\s*local ')
                self.assertNotIn(b'\r', path.read_bytes())
                self.assertEqual(text.count('{'), text.count('}'))
                self.assertEqual(text.count('('), text.count(')'))

    def test_the_mods_with_entries_work_without_the_menu(self):
        """The list is made by whoever comes first, so that no mod needs the developer menu."""
        made = re.compile(r'if\s*\(\s*!\s*\(\s*"resourceDevMenu"\s+in\s+getroottable\(\)\s*\)\s*\)\s*getroottable\(\)\.resourceDevMenu\s*<-\s*\{\}')
        for path, text in MODS.items():
            if BUNDLED in path.parents and 'dev-menu' not in path.parts:
                first = made.search(text)
                self.assertTrue(first and first.start() < REGISTERED.search(text).start(), path.name)


if __name__ == '__main__':
    unittest.main()

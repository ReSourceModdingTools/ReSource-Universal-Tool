"""Closing RUT asks about unsaved work: every module in the shell's table either asks or has nothing to ask about.

The modules come from kShellModules in app/universal.cpp. A module's own sources are the files that report only its
tutorial targets ("<brand>.<name>") or carry its name, so a new module is checked as soon as it has a row.
"""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
SHELL = ROOT / 'app' / 'universal.cpp'
SOURCES = ('app', 'engine', 'foundation', 'modules')
QUESTION = re.compile(r'^bool (\w*confirm_close\w*)\(HWND \w+\)\s*\{', re.M)
KEEPS_EDITS = re.compile(r'\b(?:\w+\.|\w+->)?(?:\w*_)?(?:unsaved|dirty)\b|\w(?:Unsaved|Dirty)\b')


def code(text):
    """The text without comments; strings stay."""
    return re.sub(r'"(?:\\.|[^"\\\n])*"|//[^\n]*|/\*.*?\*/',
                  lambda m: m[0] if m[0][0] == '"' else ' ', text, flags=re.S)


def rows(text):
    """brand -> (question function, reason); 1 of the 2 is None."""
    table = re.search(r'kShellModules\[\] = \{(.*?)\n\};', text, re.S)
    found = {}
    for module, brand, unsaved in re.findall(
            r'\{ui::Module::(\w+),\s*\w+,\s*"[^"]*",\s*"(\w+)",\s*("[^"]*"|[\w:]+)', table[1]):
        found[brand] = (None, unsaved[1:-1]) if unsaved[0] == '"' else (unsaved, None)
    assert len(found) == table[1].count('{ui::Module::'), 'a row of kShellModules has no unsaved work entry'
    return found


def own(brand, table, path, text):
    """Whether the file draws the page of this module alone; engine/ holds what the modules share."""
    if path.startswith('engine/') or 'ImGui::' not in text:
        return False
    brands = set(re.findall(r'RSR_TUT_\w+\(\s*"(\w+)\.', text)) & table.keys()
    named = {b for b in table if re.search(rf'(?:^|[/_]){b}(?:[_.]|$)', path.rsplit('/', 1)[-1].lower())}
    return (brands or named or {b for b in table if f'/{b}/' in path.lower()}) == {brand}


def faults(table, sources):
    """What is wrong with the table, given the sources as {path: code}."""
    out = []
    asked = {ask.split('::')[-1] for ask, _ in table.values() if ask}
    for brand, (ask, reason) in table.items():
        if ask:
            continue
        checked = 0
        for path, text in sources.items():
            if f'"{brand}.unsaved"' in text:
                out.append(f'{brand}: "{reason}", but {path} reports its unsaved work')
            if not own(brand, table, path, text):
                continue
            checked += 1
            keeps = KEEPS_EDITS.search(re.sub(r'"(?:\\.|[^"\\\n])*"', '""', text))
            if keeps:
                out.append(f'{brand}: "{reason}", but {path} keeps unsaved work ({keeps[0]})')
        # A page drawn by shared code only (Settings) is still held to its "<brand>.unsaved" state.
        if not checked and not any(p.startswith('engine/') and re.search(rf'RSR_TUT_\w+\(\s*"{brand}\.', x)
                                   for p, x in sources.items()):
            out.append(f'{brand}: no source of this module was found')
    for path, text in sources.items():
        for name in QUESTION.findall(text):
            # ReBuild has a process of its own, which asks through a call instead of through the table.
            if name not in asked and not any(re.search(rf'\b{name}\((?!HWND)', x) for x in sources.values()):
                out.append(f'{path}: nothing calls {name}')
        for brand in re.findall(r'"(\w+)\.unsaved"', text):
            if brand not in table:
                out.append(f'{path}: "{brand}.unsaved" belongs to no module')
    return out


class UnsavedWork(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.table = rows(SHELL.read_text(encoding='utf-8'))
        cls.sources = {
            path.relative_to(ROOT).as_posix(): code(path.read_text(encoding='utf-8', errors='replace'))
            for folder in SOURCES for path in (ROOT / folder).rglob('*')
            if path.suffix in ('.cpp', '.inl', '.hpp') and 'vendor' not in path.parts}

    def test_every_module_answers(self):
        self.assertEqual([], faults(self.table, self.sources))

    def test_every_question_is_defined_once_per_module(self):
        asks = [ask for ask, _ in self.table.values() if ask]
        self.assertEqual(len(asks), len(set(asks)), 'modules share a question function')

    def test_a_module_that_says_nothing_is_found(self):
        for brand, (ask, _) in self.table.items():
            if ask and any(f'"{brand}.unsaved"' in text for text in self.sources.values()):
                with self.subTest(brand):
                    changed = {**self.table, brand: (None, 'nothing to save')}
                    self.assertTrue(any(f.startswith(brand + ':') for f in faults(changed, self.sources)))


if __name__ == '__main__':
    unittest.main()

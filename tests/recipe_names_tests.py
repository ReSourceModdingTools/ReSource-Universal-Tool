"""A recipe that names something else like its game source loses the source for all later steps."""

import ast
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCES = {'Source', 'SourceFiles'}


def lost_sources(tree):
    """(line, name) of every place that gives the name of a game source to another kind of value."""
    lost = []
    for function in ast.walk(tree):
        if not isinstance(function, (ast.FunctionDef, ast.AsyncFunctionDef)):
            continue
        inner = {id(node) for child in ast.walk(function) if child is not function
                 and isinstance(child, (ast.FunctionDef, ast.AsyncFunctionDef, ast.Lambda, ast.comprehension))
                 for node in ast.walk(child)}
        made, stored = set(), []
        for node in ast.walk(function):
            if id(node) in inner:
                continue
            if isinstance(node, ast.Assign) and isinstance(node.value, ast.Call):
                called = node.value.func
                if getattr(called, 'attr', getattr(called, 'id', None)) in SOURCES:
                    made |= {id(target) for target in node.targets}
            if isinstance(node, ast.Name) and isinstance(node.ctx, ast.Store):
                stored.append(node)
        names = {node.id for node in stored if id(node) in made}
        lost += [(node.lineno, node.id) for node in stored if node.id in names and id(node) not in made]
    return lost


class RecipeNames(unittest.TestCase):
    def test_finds_a_lost_source(self):
        text = 'def build(job):\n    source = port.Source(1)\n    for row in rows:\n        source, other = row\n    use(source)\n'
        self.assertEqual(lost_sources(ast.parse(text)), [(4, 'source')])

    def test_every_recipe_keeps_its_sources(self):
        files = [*(ROOT / 'modules/ReDeploy').rglob('*.py'), *(ROOT / 'modules/RePort').rglob('*.py')]
        self.assertTrue(files)
        lost = {str(path.relative_to(ROOT)): found for path in files
                if (found := lost_sources(ast.parse(path.read_text(encoding='utf-8'))))}
        self.assertEqual(lost, {})


if __name__ == '__main__':
    unittest.main()

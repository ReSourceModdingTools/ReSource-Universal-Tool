"""A ported effect brings its materials and models, or names what is lacking."""

import sys
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'foundation/scripts'))
import rut_paths  # noqa: E402

rut_paths.bootstrap()
sys.path.insert(0, str(ROOT / 'modules/RePort/porting'))
import effect_mod  # noqa: E402
from pilots import effects  # noqa: E402
from resource_model.identity import asset_guid  # noqa: E402

SPARK, MODEL = 'materials/particle/spark.vmt', 'models/fx/field.mdl'


def element(name, material='', model='', fallback=''):
    renderers = [{'name': 'render sprites', 'payloadHex': ''}] if material else []
    if model:
        renderers.append({'name': 'Render models', 'payloadHex': model.encode().ljust(808, b'\0').hex()})
    return {'name': name, 'material': material, 'fallback': fallback, 'children': [], 'renderers': renderers,
            **{kind: [] for kind in ('initializers', 'operators', 'emitters', 'forces', 'constraints')}}


def document(*elements):
    return {'schema': 'resource-efct-pack-v1', 'effects': [{'name': e['name'], 'elements': [e]} for e in elements]}


class Game:
    """A source game with these assets."""

    def __init__(self, name, *routes):
        self.label, self.routes, self.files = name, {r.casefold() for r in routes}, None
        self.source = mock.Mock(id=name.casefold(), paths=name)

    def has(self, routes):
        return [r for r in routes if r.casefold() in self.routes]


class Port(unittest.TestCase):
    def setUp(self):
        self.bad = set()

        def materials(forms, files, work, *, name, tools, source, profile, game):
            if bad := self.bad & set(forms):
                raise ValueError(f'cannot convert {sorted(bad)}')
            return {r: (f'{source.id}/{Path(r).stem}', [f'material/{source.id}/{Path(r).stem}_ptcu.rpak']) for r in forms}, [Path(work) / f'{name}.rpak']

        def models(routes, folder, pack, *, change, drawn, source, **_):
            made = {r: f'mdl/{source.id}/{Path(r).stem}.rmdl' for r in routes}
            drawn(made)
            return made

        sequences = mock.Mock(return_value=mock.Mock(link=None, paks=lambda routes: []))
        for target, name, value in ((effect_mod.assets, 'effect_materials', materials), (effect_mod.tf2port, 'port_models', models),
                                    (effect_mod, 'SequenceEffects', sequences), (effect_mod, 'in_target', lambda *_: {}),
                                    (effects, 'material_types', lambda element: {'ptcu'})):
            patch = mock.patch.object(target, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def drawn(self, doc, *games):
        return effect_mod.drawn(doc, list(games), 'x', None, 'work', tools=None, profile=None, game='game', report=lambda text: None)

    def test_everything_comes_along_from_the_game_that_has_it(self):
        doc = document(element('p/a', 'particle/spark.vmt'), element('p/b', model='fx/field.mdl'))
        found = self.drawn(doc, Game('One', SPARK), Game('Two', SPARK, MODEL))
        self.assertEqual(found.lacking, {})
        self.assertEqual(found.materials[SPARK][0], 'one/spark')
        self.assertEqual(found.models, {MODEL: 'mdl/two/field.rmdl'})
        bound = effects.bind(doc, found.materials, found.models)
        self.assertEqual(bound['effects'][0]['elements'][0]['material'], 'one/spark')
        self.assertEqual(bound['effects'][1]['dependencies'], [hex(asset_guid('mdl/two/field.rmdl'))])

    def test_what_no_game_has_is_named_and_is_no_dependency(self):
        doc = document(element('p/a', 'particle/spark.vmt'), element('p/b', model='fx/field.mdl'))
        found = self.drawn(doc, Game('One'))
        self.assertEqual(set(found.lacking), {SPARK, MODEL})
        self.assertIn('not in One', found.lacking[MODEL])
        self.assertEqual([e['dependencies'] for e in effects.bind(doc, found.materials, found.models)['effects']], [[], []])
        self.assertIn('Choose its folder', self.drawn(doc).lacking[SPARK])

    def test_one_bad_asset_does_not_cost_the_others(self):
        names = [f'particle/m{i}' for i in range(5)]
        doc = document(*(element(f'p/{i}', f'{n}.vmt') for i, n in enumerate(names)))
        self.bad = {'materials/particle/m3.vmt'}
        found = self.drawn(doc, Game('One', *(f'materials/{n}.vmt' for n in names)))
        self.assertEqual(set(found.lacking), self.bad)
        self.assertIn('One: cannot convert', found.lacking['materials/particle/m3.vmt'])
        self.assertEqual(len(found.materials), 4)

    def test_the_next_game_is_asked_for_what_the_first_cannot_give(self):
        self.bad = {SPARK}
        real = effect_mod.assets.effect_materials
        with mock.patch.object(effect_mod.assets, 'effect_materials', lambda forms, files, work, **k: real(forms, files, work, **k) if k['source'].id == 'one' else
                               ({SPARK: ('two/spark', [])}, [])):
            found = self.drawn(document(element('p/a', 'particle/spark.vmt')), Game('One', SPARK), Game('Two', SPARK))
        self.assertEqual((found.lacking, found.materials[SPARK][0]), ({}, 'two/spark'))

    def test_replacement_effects_come_along(self):
        first, other = element('p/a', fallback='p/cheap'), element('p/cheap')
        game = Game('One')
        with mock.patch.object(effect_mod.assets, 'effect_names', lambda files: ['Cheap']), \
                mock.patch.object(effects, 'compiled', lambda files, names, namespace: document(other)):
            made = effect_mod.with_replacements(document(first), [game], 'p', lambda text: None)
            self.assertEqual([e['name'] for e in made['effects']], ['p/a', 'p/cheap'])
        said = []
        with mock.patch.object(effect_mod.assets, 'effect_names', lambda files: []):
            made = effect_mod.with_replacements(document(first), [game], 'p', said.append)
        self.assertEqual(made['effects'][0]['elements'][0]['fallback'], '')
        self.assertIn('no source game has it', said[0])


if __name__ == '__main__':
    unittest.main()

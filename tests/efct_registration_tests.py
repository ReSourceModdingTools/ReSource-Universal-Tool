"""Effect packages that crash the game are refused: a child after its parent, or a material without the form a trail asks for."""

import json
from pathlib import Path
import sys
import tempfile
import unittest
import unittest.mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import efct_pack  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402

TEMPLATES = ROOT / 'modules/RePort/porting/efct_templates'
NO_ASSETS = b'RPak' + (8).to_bytes(2, 'little') + bytes(122)  # a pak header that lists nothing


def element(name, *children):
    return {'name': name, 'children': [{'index': i, 'time': 0, 'flags': 0} for i in children]}


def parent_first():
    """An effect as the PCF converter makes it, from a template: a parent, its child and the child of that."""
    import copy
    import json

    documents = (json.loads(p.read_text(encoding='utf-8')) for p in sorted(TEMPLATES.glob('*.json')) if not p.name.startswith('templates.'))
    source = next(d['effects'][0] for d in documents if d.get('effects'))
    elements = []
    for i, name in enumerate(('rut_test/parent', 'rut_test/child', 'rut_test/grandchild')):
        made = copy.deepcopy(source['elements'][0])
        made.update(name=name, id=f'00000000-0000-4000-8000-00000000000{i}', children=[{'index': i + 1, 'time': 0.5, 'flags': 0}] if i < 2 else [])
        elements.append(made)
    return {'schema': 'resource-efct-pack-v1', 'effects': [{**source, 'name': 'rut_test/parent', 'guid': '0x1234', 'elements': elements}]}


class Registration(unittest.TestCase):
    def test_a_child_after_its_parent_is_found(self):
        effects = [{'name': 'a', 'elements': [element('a', 1), element('b')]}]
        self.assertEqual(efct_pack.unregistered_children(effects, set()), [('a', 'a', 'b')])

    def test_a_child_before_its_parent_or_as_an_earlier_effect_is_right(self):
        self.assertEqual(efct_pack.unregistered_children([{'name': 'a', 'elements': [element('b'), element('a', 0)]}], set()), [])
        shipped = [{'name': 'b', 'elements': [element('b')]}, {'name': 'a', 'elements': [element('a', 1), element('b')]}]
        self.assertEqual(efct_pack.unregistered_children(shipped, set()), [])

    def test_a_package_that_loads_earlier_counts(self):
        effects = [{'name': 'a', 'elements': [element('a', 1), element('b')]}]
        self.assertEqual(efct_pack.unregistered_children(effects, {'b'}), [])

    def test_paks_that_crash_the_game_are_not_staged(self):
        bad = [{'name': 'a', 'elements': [element('a', 1), element('b')]}]
        with tempfile.TemporaryDirectory() as top, unittest.mock.patch.object(
                tf2port.Tools, 'list', lambda self, paks: [{'type': 'efct'}]), unittest.mock.patch.object(efct_pack, 'effects_of', lambda pak: bad):
            with self.assertRaisesRegex(ValueError, 'would crash the game'):
                tf2port.stage_paks([Path(top) / 'x.rpak'], Path(top) / 'mod', 'Win64')
            self.assertFalse((Path(top) / 'mod').exists())

    def test_a_renderer_decides_the_form_of_its_material(self):
        def forms(*renderers):
            return efct_pack.material_types({'renderers': [{'name': name} for name in renderers]})

        self.assertEqual([{'ptcs'}, {'ptcs'}, {'ptcu'}, {'ptcu'}, {'ptcu', 'ptcs'}], [
            forms('render_sprite_trail'), forms('render_rope'), forms('render_animated_sprites'), forms(),
            forms('render_animated_sprites', 'render_sprite_trail')])

    def test_a_trail_without_the_strip_form_of_its_material_is_not_staged(self):
        trail = {**element('a'), 'material': 'particle\\rut\\spark.vmt', 'renderers': [{'name': 'render_sprite_trail'}]}
        effects = [{'name': 'a', 'elements': [trail]}]
        card, strip = (efct_pack.material_asset(trail['material'], kind) for kind in ('ptcu', 'ptcs'))
        self.assertEqual('material/particle/rut/spark_ptcs.rpak', strip)

        def stage(top, *materials):
            rows = [{'type': 'efct'}] + [{'type': 'matl', 'guid': tf2port.name_guid(name)} for name in materials]
            pak = Path(top) / 'x.rpak'
            pak.write_bytes(NO_ASSETS)
            with unittest.mock.patch.object(tf2port.Tools, 'list', lambda self, paks: rows), unittest.mock.patch.object(
                    efct_pack, 'effects_of', lambda pak: effects), unittest.mock.patch.object(tf2port, 'live_materials', return_value={}):
                tf2port.stage_paks([pak], Path(top) / 'mod', 'Win64')

        with tempfile.TemporaryDirectory() as top:
            with self.assertRaisesRegex(ValueError, 'spark.vmt as ptcs'):
                stage(top, card)
            self.assertFalse((Path(top) / 'mod').exists())
            stage(top, card, strip)
            self.assertFalse((Path(top) / 'mod/resource_requirements.json').exists())
        self.assertEqual([(trail['material'], 'ptcs')], efct_pack.check_materials(effects, set()))

    @unittest.skipUnless(efct_pack.host_executable().is_file(), 'needs the RUT host')
    def test_the_packer_puts_children_before_their_parent(self):
        with tempfile.TemporaryDirectory() as top:
            pak = Path(top) / 'x.rpak'
            pak.write_bytes(efct_pack.pack(parent_first()))
            efct_pack.check_registration([pak])
            made = efct_pack.effects_of(pak)[0]['elements']
        self.assertEqual([e['name'] for e in made], ['rut_test/grandchild', 'rut_test/child', 'rut_test/parent'])
        self.assertEqual([[(c['index'], c['time']) for c in e['children']] for e in made], [[], [(0, 0.5)], [(1, 0.5)]])

    @unittest.skipUnless(efct_pack.host_executable().is_file(), 'needs the RUT host')
    def test_the_packer_keeps_the_effect_drawn_when_there_are_too_many(self):
        document = parent_first()
        document['effects'][0]['elements'][1]['fallback'] = 'rut_test/cheap'
        with tempfile.TemporaryDirectory() as top:
            pak = Path(top) / 'x.rpak'
            pak.write_bytes(efct_pack.pack(document))
            made = efct_pack.effects_of(pak)[0]['elements']
        self.assertEqual({e['name']: e.get('fallback', '') for e in made}, {'rut_test/grandchild': '', 'rut_test/child': 'rut_test/cheap', 'rut_test/parent': ''})

    def test_a_mod_with_a_camo_list_says_that_it_needs_the_plugin(self):
        with tempfile.TemporaryDirectory() as top, unittest.mock.patch.object(tf2port.Tools, 'list', lambda self, paks: [
                {'type': 'txls', 'guid': tf2port.name_guid('texture_list/camo_skins/x.rpak')}]):
            pak, needs = Path(top) / 'x.rpak', Path(top) / 'mod/resource_requirements.json'
            pak.write_bytes(NO_ASSETS)
            needs.parent.mkdir()
            needs.write_text('{"format": "resource-mod-requirements-v1", "files": [1]}')
            for platform in ('Win64', 'Win64_server'):
                tf2port.stage_paks([pak], needs.parent, platform)
            self.assertEqual({'format': 'resource-mod-requirements-v1', 'files': [1], 'plugins': [
                {'file': 'ResourceRePaintCompanion.dll', 'contract': 1}]}, json.loads(needs.read_text()))


if __name__ == '__main__':
    unittest.main()

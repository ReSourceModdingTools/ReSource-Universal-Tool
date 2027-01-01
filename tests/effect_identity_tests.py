"""The names of converted effects: the same effect has 1 name in every mod, and a mod registers only what the game does not."""

import copy
import sys
import tempfile
import types
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import effect_identity  # noqa: E402
import effect_registration  # noqa: E402
from weapons.source_files import SourceFiles  # noqa: E402

KINDS = ('initializers', 'operators', 'renderers', 'emitters', 'forces', 'constraints')
MATERIALS = {'materials/particle/spark.vmt': 'a' * 64, 'materials/particle/smoke.vmt': 'b' * 64}


def element(name, material='particle/spark.vmt', children=(), fallback='', payload='00', id_='1', pcf='f' * 64, variant=None):
    return {'name': name, 'id': id_, 'material': material, 'fallback': fallback,
            'source': {'file': pcf, 'id': id_, 'assets': [material], **({'variant': variant} if variant else {})},
            'children': [{'index': i, 'time': 0.0, 'flags': 0} for i in children],
            **{kind: [] for kind in KINDS}, 'operators': [{'name': 'Lifespan', 'payloadHex': payload}]}


def document(namespace, *effects):
    """effects: lists of (name, options), the first one is the effect."""
    made = []
    for rows in effects:
        elements = [element(f'{namespace}/{name}', **{**options, **({'fallback': f'{namespace}/{options["fallback"]}'} if 'fallback' in options else {})})
                    for name, options in rows]
        made.append({'name': elements[0]['name'], 'guid': '0x1', 'elements': elements})
    return {'effects': made}


def name_of(doc, name, materials=MATERIALS):
    return effect_identity.identified(doc, 'resource/tf2', materials)[1][name.casefold()]


class Names(unittest.TestCase):
    MUZZLE = [('P_Muzzle', {'children': [1]}), ('P_Muzzle_child', {'material': 'particle/smoke.vmt'})]

    def test_the_same_effect_has_1_name_in_every_mod(self):
        first = name_of(document('mod_a', self.MUZZLE), 'mod_a/P_Muzzle')
        other = document('other/mod', [('P_Trail', {'payload': '02'})], copy.deepcopy(self.MUZZLE))
        self.assertEqual(name_of(other, 'other/mod/P_Muzzle'), first)
        self.assertRegex(first, r'^resource/tf2/P_Muzzle_[0-9a-f]{8}$')

    def test_a_child_has_the_name_that_it_has_alone(self):
        doc = effect_identity.identified(document('m', self.MUZZLE), 'resource/tf2', MATERIALS)[0]
        self.assertEqual(doc['effects'][0]['elements'][1]['name'], name_of(document('n', [('P_Muzzle_child', {'material': 'particle/smoke.vmt'})]), 'n/P_Muzzle_child'))

    def test_only_what_the_source_and_the_mod_give_changes_a_name(self):
        first = name_of(document('m', self.MUZZLE), 'm/P_Muzzle')
        converted = document('m', [('P_Muzzle', {'children': [1], 'payload': '01'}), self.MUZZLE[1]])  # by another version of RUT
        self.assertEqual(name_of(converted, 'm/P_Muzzle'), first)
        pcf = document('m', [('P_Muzzle', {'children': [1], 'pcf': 'e' * 64}), self.MUZZLE[1]])
        same_name = document('m', [('P_Muzzle', {'children': [1], 'id_': '2'}), self.MUZZLE[1]])
        options = document('m', [('P_Muzzle', {'children': [1], 'variant': ['world', {'scale': 2}]}), self.MUZZLE[1]])
        child = document('m', [self.MUZZLE[0], ('P_Muzzle_child', {'material': 'particle/smoke.vmt', 'pcf': 'e' * 64})])
        fallback = document('m', [('P_Muzzle', {'children': [1], 'fallback': 'P_Cheap'}), self.MUZZLE[1]], [('P_Cheap', {})])
        names = [first, *(name_of(d, 'm/P_Muzzle') for d in (pcf, same_name, options, child, fallback)),
                 name_of(document('m', self.MUZZLE), 'm/P_Muzzle', {**MATERIALS, 'materials/particle/smoke.vmt': 'c' * 64})]
        self.assertEqual(len(set(names)), len(names))

    def test_effects_that_replace_each_other_get_names(self):
        doc = document('m', [('P_A', {'fallback': 'P_B'})], [('P_B', {'fallback': 'P_A', 'payload': '01'})])
        made, names = effect_identity.identified(doc, 'resource/tf2', MATERIALS)
        self.assertEqual(made['effects'][0]['elements'][0]['fallback'], names['m/p_b'])

    def test_texts_get_the_final_names_also_when_they_have_earlier_ones(self):
        names = effect_identity.identified(document('m', self.MUZZLE), 'resource/tf2', MATERIALS)[1]
        final = names['m/p_muzzle']
        old = '"m/P_Muzzle" $"resource/tf2/P_Muzzle_00000000" "m/other"'
        self.assertEqual(effect_identity.renamed(old, names), f'"{final}" $"{final}" "m/other"')
        self.assertEqual(effect_identity.harvested(old, 'm', 'resource/tf2'), {'P_Muzzle', 'other'})
        with tempfile.TemporaryDirectory() as folder:
            (path := Path(folder) / 'a.txt').write_bytes(b'"FX" "m/P_Muzzle" // \xe9\r\n')
            effect_identity.rename_folder(folder, names)
            self.assertEqual(path.read_bytes(), b'"FX" "' + final.encode() + b'" // \xe9\r\n')


class LooseFiles(SourceFiles):
    names = None


class Materials(unittest.TestCase):
    def files(self, folder, texts):
        files = LooseFiles.__new__(LooseFiles)
        files.source, files.names = types.SimpleNamespace(id='tf2'), {}
        for name, data in texts.items():
            path = Path(folder) / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
            files.names[name] = path
        files.unpack = lambda routes: {r: files.names[r] for r in routes}
        return files

    def test_a_changed_texture_gives_the_material_another_name(self):
        route, found = 'materials/particle/spark.vmt', []
        for at, pixels in enumerate((b'1', b'1', b'2')):
            with tempfile.TemporaryDirectory() as folder:
                files = self.files(folder, {route: b'"Sprite"\n{\n"$basetexture" "particle/spark.tga"\n}\n', 'materials/particle/spark.vtf': pixels})
                made = files.materials([route], Path(folder) / 'out')[route]
                self.assertIn('"resource/tf2/particle/spark"', made.read_text(encoding='utf-8'))
                self.assertTrue((Path(folder) / 'out/materials/resource/tf2/particle/spark.vtf').is_file())
                found.append(made.relative_to(folder).as_posix())
        self.assertEqual(found[0], found[1])
        self.assertNotEqual(found[0], found[2])


class Registration(unittest.TestCase):
    def test_only_what_the_game_does_not_register_is_listed(self):
        contents = {
            'overrides/scripts/weapons/a.txt': 'WeaponData\n{\n"fx_muzzle_flash_view" "e/muzzle"\n"trap_warning_friendly_fx" "e/warning"\n}\n',
            'overrides/scripts/impacts/a.txt': 'FX\n{\n"C" "e/impact"\n}\n',
            'scripts/vscripts/a.gnut': 'StartParticleEffectInWorld( $"E/Started" ) // $"e/comment"\n/* $"e/block" */ x( "http://a", $"e/after" )\n',
        }
        effects = ['e/muzzle', 'e/warning', 'e/impact', 'e/started', 'e/comment', 'e/block', 'e/after', 'e/child']
        self.assertEqual(effect_registration.by_mod(contents, effects), ['e/after', 'e/started', 'e/warning'])
        self.assertEqual(effect_registration.by_game('overrides/scripts/weapons/a.txt', contents['overrides/scripts/weapons/a.txt']), {'e/muzzle'})


if __name__ == '__main__':
    unittest.main()

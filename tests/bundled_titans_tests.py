"""The Titans that come with RUT: the list made from the settings of the source game, and how each model is ported.

Usage: python tests/bundled_titans_tests.py
"""

from pathlib import Path
from types import SimpleNamespace
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('modules/RePort/porting', 'modules/ReBuild/ai_authoring', 'modules/ReInterface/rui', 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import titan_classes  # noqa: E402
import titan_damage  # noqa: E402
import titan_mods  # noqa: E402
import titan_npcs  # noqa: E402
import titans  # noqa: E402
from pilots import character_models  # noqa: E402

PLAYERS, NPCS = 'scripts/players/mp/', 'scripts/aisettings/'
FILES = {
    PLAYERS + 'big_base.set': '"big_base"\n{\n\t"global"\n\t{\n\t\tclass "titan"\n\t\tprecache_gibModel0 "models/gibs/g.mdl"\n\t}\n}\n',
    PLAYERS + 'big_one.set': '#base "Big_Base.set"\n"big_one"\n{\n\t"global"\n\t{\n\t\tbodymodel "models/t/One.mdl" [$mp]\n'
                             '\t\tbodymodel "models\\t\\sp_one.mdl" [$sp]\n\t}\n}\n',
    PLAYERS + 'pilot.set': '"pilot"\n{\n\t"global"\n\t{\n\t\tclass "human"\n\t\tbodymodel "models/h/p.mdl"\n\t}\n}\n',
    NPCS + 'npc_big.txt': 'npc_big\n{\n\tAIClass titan_buddy\n\tDefaultModelName "models/t/npc.mdl"\n}\n',
    NPCS + 'npc_soldier.txt': 'npc_soldier\n{\n\tAIClass human\n\tDefaultModelName "models/h/s.mdl"\n}\n',
    'scripts/weapons/titan_gun.txt': 'class titan',
}


class Roster(unittest.TestCase):
    def test_titans_come_from_the_class_in_the_settings_and_their_bases(self):
        found = titans.roster(FILES, FILES.__getitem__)
        self.assertEqual([(t['id'], t['kind']) for t in found], [('npc_big', 'npc'), ('big_base', 'player'), ('big_one', 'player')])
        models = titans.models(found)
        self.assertEqual(list(models), ['models/gibs/g.mdl', 'models/t/npc.mdl', 'models/t/one.mdl', 'models/t/sp_one.mdl'])
        self.assertEqual([titans.is_character(u) for u in models.values()], [False, True, True, True])

    def test_a_circle_of_bases_ends(self):
        files = {PLAYERS + 'a.set': '#base "b.set"\na\n{\n\tx 1\n}\n', PLAYERS + 'b.set': '#base "a.set"\nb\n{\n\ty 2\n}\n'}
        self.assertEqual(titans.lines(PLAYERS + 'a.set', files.__getitem__), [('y', '2'), ('x', '1')])


class Collision(unittest.TestCase):
    def test_characters_go_without_and_their_props_keep_it(self):
        seen = []

        class Stop(Exception):
            pass

        def port(self, units, name):
            seen.extend(units)
            raise Stop

        source = SimpleNamespace(data={'label': 'Game'}, rel=str, named_models=lambda names: [('a.vpk', n, '0' * 64) for n in names])
        profile = {'port': {'collision': ['map', 'omit']}}
        with mock.patch.object(character_models.Characters, 'port', port), mock.patch.object(character_models.Characters, '__init__', lambda *a, **k: None), \
                mock.patch.object(character_models.tf2port, 'templates', lambda *a: []), \
                mock.patch.object(character_models.tf2port, 'surface_manifest', lambda *a: None), self.assertRaises(Stop):
            character_models.port(['body'], 'p', props=['gib'], tools=None, source=source, profile=profile, game=None, work=ROOT)
        self.assertEqual([(u['name'], u['collision']) for u in seen], [('body', 'omit'), ('gib', 'map')])
        other = character_models.Characters.other_modes
        self.assertEqual(other(SimpleNamespace(profile=profile), seen[0], 'omit'), [])
        self.assertEqual(other(SimpleNamespace(profile=profile), seen[1], 'map'), ['omit'])


class Functional(unittest.TestCase):
    NAME = 'scripts/vscripts/client/objects/cl_titan_atlas.nut'
    TEXT = """global function ClTitanAtlas_Init

void function ClTitanAtlas_Init( asset titan_model )
{
	InitModelFXGroup( titan_model )
	ModelFX_AddTagBreakFX( 1, "exp_L", $"xo_exp", "sound" )
	//ModelFX_AddTagBreakGib( 1, "exp_L", $"models/gibs/unused.mdl", GIBTYPE_DEATH, 400, 500 )
	ModelFX_AddTagBreakGib( 1, "exp_L", $"models/gibs/arm.mdl", GIBTYPE_DEATH, 400, 500 )
}
"""

    def test_damage_of_each_body_comes_from_the_script_its_class_names(self):
        texts = titan_damage.families([self.NAME, 'scripts/vscripts/client/cl_other.nut'], lambda name: self.TEXT)
        rows = [{'id': 'a', 'settings': {'top': {'autoprecache_script': 'atlas'}, 'global': {'bodymodel': 'models\\titans\\a.mdl'}}}]
        bodies = titan_damage.bodies(rows, texts)
        self.assertEqual(bodies, {'models/titans/a.mdl': 'atlas'})
        self.assertEqual(titan_damage.gibs(texts), ['models/gibs/arm.mdl'])
        made = titan_damage.script(texts, bodies, {'models/titans/a.mdl': 'mdl/a.rmdl', 'models/gibs/arm.mdl': 'mdl/arm.rmdl'})
        for line in ('PrecacheModel( $"mdl/arm.rmdl" )', 'PrecacheParticleSystem( $"xo_exp" )', 'ResourceTF2TitanDamage_Atlas( $"mdl/a.rmdl" )'):
            self.assertIn(line, made)
        self.assertNotIn('ClTitanAtlas_Init', made)
        self.assertNotIn('unused', made)
        with self.assertRaises(ValueError):
            titan_damage.bodies([{'id': 'b', 'settings': {'top': {}, 'global': {'autoprecache_script': 'none', 'bodymodel': 'models/b.mdl'}}}], texts)

    def test_only_assets_the_game_does_not_load_are_emptied(self):
        fields = [{'name': 'bodyModel', 'type': 'asset_path'}, {'name': 'screen', 'type': 'asset_path'}, {'name': 'icon', 'type': 'string'}]
        values, gone = titan_classes.without_absent({'bodyModel': 'a', 'screen': 'b', 'icon': 'b'}, fields, {'a'}.__contains__)
        self.assertEqual(values, {'bodyModel': 'a', 'screen': '', 'icon': 'b'})
        self.assertEqual(gone, ['screen (b)'])

    def test_a_pak_may_only_need_mods_that_load_before_it(self):
        import tempfile
        import universal_tf2port as tf2port

        class Tools:
            def list(self, paks):
                return {'bodies.rpak': [{'guid': '0x1', 'dependencies': []}],
                        'classes.rpak': [{'guid': '0x2', 'dependencies': ['0x1', '0x2', '0x9']}]}[Path(paks[0]).name]

        with tempfile.TemporaryDirectory() as folder:
            pak = Path(folder) / 'mods/Titans/paks/Win64/bodies.rpak'
            pak.parent.mkdir(parents=True)
            pak.touch()
            self.assertEqual(tf2port.loaded_too_late(Tools(), folder, 'mods/TitanGameplay', 'classes.rpak'), {'Titans': [tf2port.guid_key('0x1')]})
            self.assertEqual(tf2port.loaded_too_late(Tools(), folder, 'mods/TitansGameplay', 'classes.rpak'), {})

    def test_a_new_mod_gets_a_folder_name_that_loads_after_what_it_needs(self):
        import tempfile
        import universal_tf2port as tf2port

        class Tools:
            rows = {'bodies': ['0x1'], 'classes': ['0x2', '0x1'], 'user': ['0x3', '0x2'], 'stock': ['0x4', '0x1']}

            def list(self, paks):
                guid, *needs = self.rows[Path(paks[0]).stem]
                return [{'guid': guid, 'dependencies': needs}]

            def listed(self, paks):
                return [{'guid': '0x1'}] if paks else []

        def mod(root, name, pak):
            folder = Path(root) / 'mods' / name
            (folder / 'paks/Win64').mkdir(parents=True)
            (folder / 'paks/Win64' / f'{pak}.rpak').touch()
            (folder / 'mod.vdf').write_text(''.join(('"Mod"\n{\n', *(f'"{k}" "{v}"\n' for k, v in (
                ('id', pak), ('name', pak), ('author', 'a'), ('version', '1.0.0'), ('description', 'd'))), '}\n')), encoding='utf-8')

        def run(installed, staged, stock=False):
            with tempfile.TemporaryDirectory() as folder:
                game, output = Path(folder) / 'game', Path(folder) / 'output'
                (game / 'mods').mkdir(parents=True)
                for row in installed:
                    mod(game, *row)
                if stock:
                    (game / 'paks/Win64').mkdir(parents=True)
                    (game / 'paks/Win64/common.rpak').touch()
                for row in staged:
                    mod(output, *row)
                moved = tf2port.order_folders(Tools(), game, output)
                return moved, sorted(p.name for p in (output / 'mods').iterdir())

        self.assertEqual(run([('Bodies', 'bodies')], [('Classes', 'classes')]), ({}, ['Classes']))
        self.assertEqual(run([('Titans', 'bodies')], [('Classes', 'classes')]), ({'Classes': 'Titans_Classes'}, ['Titans_Classes']))
        self.assertEqual(run([], [('Titans', 'bodies'), ('Classes', 'classes'), ('A', 'user')])[1], ['Titans', 'Titans_Classes', 'Titans_Classes_A'])
        self.assertEqual(run([('Titans', 'bodies')], [('Classes', 'classes')], stock=True), ({}, ['Classes']))
        with self.assertRaisesRegex(ValueError, 'Classes needs assets of Titans'):
            run([('Classes', 'classes')], [('Titans', 'bodies')])

    def test_a_block_for_multiplayer_only_is_read_as_multiplayer(self):
        block = 'general [{}$mp]\n{{\n\tkey 1\n}}\n'
        self.assertIn('key 1', titan_npcs.flat(block.format('')))
        self.assertNotIn('key 1', titan_npcs.flat(block.format('!')))

    def test_a_campaign_class_names_its_own_type(self):
        files = {PLAYERS + 'base.set': 'base\n{\n\taiSettingsFile "npc_other"\n}\n',
                 PLAYERS + 'hero.set': '#base "base.set"\nhero\n{\n\tsp_aiSettingsFile "npc_hero"\n}\n',
                 PLAYERS + 'both.set': '#base "base.set"\nboth\n{\n\taiSettingsFile "npc_mp"\n\tsp_aiSettingsFile "npc_sp"\n}\n'}
        types = [titan_classes.settings_of(name, files.__getitem__)['top']['aisettingsfile'] for name in ('base.set', 'hero.set', 'both.set')]
        self.assertEqual(types, ['npc_other', 'npc_hero', 'npc_mp'])

    def test_a_type_names_the_body_of_its_class(self):
        """Season 3 cannot change the body of an NPC after it spawned."""
        files = {NPCS + 'npc_titan_a.txt': 'npc_titan_a\n{\n\tnpc_titan_player_settings "Big_One"\n\tDefaultModelName "models/t/npc.mdl"\n}\n',
                 NPCS + 'npc_titan_b.txt': '#base "npc_titan_a.txt"\nnpc_titan_b\n{\n\tnpc_titan_player_settings "big_two"\n}\n',
                 NPCS + 'npc_titan_c.txt': 'npc_titan_c\n{\n\tnpc_titan_player_settings "none"\n}\n'}
        found, missing = titan_npcs.types(files, files.__getitem__, {'big_one': 'models/t/one.mdl', 'big_two': 'models/t/two.mdl'})
        self.assertEqual({name: titan_npcs.MODEL.search(text)[2] for name, text in found.items()},
                         {'npc_titan_a': 'models/t/one.mdl', 'npc_titan_b': 'models/t/two.mdl'})
        self.assertEqual(missing, {'npc_titan_c': 'none'})


class OlderGame(unittest.TestCase):
    """The Titans of an older game on top of those of Titanfall 2."""

    def test_a_weapon_gets_only_the_values_that_differ(self):
        old = {'damage_near_value': '320', 'fire_rate': '1.30', 'ammo_clip_size': '5', 'rest_time_between_bursts_min': '1.5', 'spread_stand_hip': '9'}
        new = {'damage_near_value': '80', 'npc_damage_near_value': '60', 'fire_rate': '1.3', 'ammo_clip_size': '16', 'ammo_per_shot': '4',
               'npc_rest_time_between_bursts_min': '0.5', 'spread_stand_hip': '1'}
        self.assertEqual(titan_mods.weapon_values(old, new), {'npc_damage_near_value': '320', 'damage_near_value': '320', 'ammo_clip_size': '20',
                                                              'npc_rest_time_between_bursts_min': '1.5'})

    def test_a_burst_empties_ammo_that_comes_back_in_the_old_time(self):
        old = {'burst_fire_count': '12', 'burst_fire_delay': '14.0', 'ammo_clip_size': '12', 'rest_time_between_bursts_min': '0.2'}
        new = {'burst_fire_count': '6', 'burst_fire_delay': '0.7', 'ammo_clip_size': '120', 'ammo_per_shot': '20',
               'regen_ammo_refill_rate': '20.0', 'regen_ammo_refill_start_delay': '1.0'}
        self.assertEqual(titan_mods.weapon_values(old, new), {'burst_fire_count': '12', 'ammo_per_shot': '10', 'regen_ammo_refill_rate': '9.231',
                                                              'npc_rest_time_between_bursts_min': '14.2'})

    def test_a_mod_comes_after_the_others_and_the_rest_stays(self):
        text = 'WeaponData\n{\n\t"Mods"\n\t{\n\t\t"a" // }\n\t\t{\n\t\t\t"x"\t"1"\n\t\t}\n\t}\n\t"last"\t"1"\n}\n'
        made = titan_mods.with_mod(text, 'b', {'x': '2'})
        block = '\t\t"b"\n\t\t{\n\t\t\t"x"\t"2"\n\t\t}\n'
        self.assertEqual(made, text.replace('\t}\n\t"last"', block + '\t}\n\t"last"'))

    def test_a_type_takes_the_values_its_base_knows(self):
        found = titan_mods.type_values({'yawspeed': '15', 'Pain': '0.9', 'dodge': '3', 'gone': '1', 'same': '2.0'},
                                       {'YawSpeed': '10', 'pain': '500', 'dodge': '2', 'same': '2'}, {'dodge'}, {'pain': 'another unit'})
        self.assertEqual(found, {'YawSpeed': '15'})

    def test_the_data_script_has_the_skins_and_the_weapon_mods(self):
        settings = {'top': {}, 'global': {}, 'mods': {}}
        row = {**dict.fromkeys(titan_npcs.PARTS, 'w'), 'titanRef': 'old_one', 'setFile': 'titan_old', 'mp_npcUseAllowed': 'false', 'difficulty': '1',
               'primaryMods': ['old']}
        text = titan_npcs.more('Old_', [{'id': 'titan_old', 'settings': settings, 'skins': {'militiaSkin': 1}}], [row], ['mdl/a.rmdl'])
        for line in ('row.militiaSkin = 1', 'row.primaryMods.append( "old" )', '$"mdl/a.rmdl",', 'global function Old_Models'):
            self.assertIn(line, text)


if __name__ == '__main__':
    unittest.main()

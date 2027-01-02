"""The Titans that come with RUT: the list made from the settings of the source game, and how each model is ported.

Usage: python tests/bundled_titans_tests.py
"""

from pathlib import Path
from types import SimpleNamespace
import importlib.util
import json
import re
import runpy
import struct
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / p) for p in ('modules/RePort/porting', 'modules/ReBuild/ai_authoring', 'modules/ReInterface/rui', 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
import npc_mods  # noqa: E402
import titan_classes  # noqa: E402
import titan_damage  # noqa: E402
import titan_impacts  # noqa: E402
import titan_mods  # noqa: E402
import titan_npcs  # noqa: E402
import titan_voices  # noqa: E402
import titans  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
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


def bundled_recipe(name):
    spec = importlib.util.spec_from_file_location('recipe_' + name.replace('-', '_'), ROOT / 'mods' / name / 'recipe.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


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


class Cockpits(unittest.TestCase):
    """The engine reads which mips the frame needs before it draws the cockpit, so a cockpit cannot stream its textures."""

    def test_the_player_settings_name_them_packed_or_as_files(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for name, text in {'vpk/a_map_dir.vpk': '', 'vpk/b_common_dir.vpk': '', 'map.set': 'cockpitmodel "models/old.mdl"',
                               'common.set': '"x"\n{\n\t"CockpitModel"\t"models\\\\arms\\One.mdl"\n\tbodymodel "models/b.mdl"\n}',
                               'scripts/players/loose.set': 'cockpitmodel\t\t"models/two.mdl"'}.items():
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_text(text)
            data = {**tf2port.load_profile()['sources']['tf2'], 'model_archives': 'vpk/*_dir.vpk'}
            tools = SimpleNamespace(list=lambda archives, *_: [
                {'package': str(a), 'name': f'scripts/players/{"loose" if Path(a).is_dir() else "a"}.set'} for a in archives])
            source = tf2port.Source(tools, {'sources': {'s': data}}, 's', root)
            source.files = lambda rows: [
                (root / (name if 'loose' in name else 'common.set' if 'common' in package else 'map.set'), '') for package, name in rows]
            self.assertEqual(source.cockpits(), {'models/arms/one.mdl', 'models/two.mdl'})
            self.assertEqual(tf2port.Source(tools, {'sources': {'s': {**data, 'cockpits': None}}}, 's', root).cockpits(), set())

    def test_only_the_textures_of_a_cockpit_are_kept_whole_and_it_gets_a_run_of_its_own(self):
        source = SimpleNamespace(data={'patch_suffix': '$^'}, cockpits=lambda: {'models/arms/one.mdl'}, contents=lambda paths: {}, root=ROOT)
        port = tf2port.Port(None, source, {}, (), ROOT)
        units = [{'type': 'mdl_', 'source': s, 'collision': 'omit', 'packages': [], 'materials': []} for s in ('models/body.mdl', 'models\\arms\\One.mdl', 'models/gun.mdl')]
        groups = port.groups(units)
        self.assertEqual([[u['source'] for u in g['units']] for g in groups], [['models/body.mdl', 'models/gun.mdl'], ['models\\arms\\One.mdl']])
        with tempfile.TemporaryDirectory() as temp:
            for group, marked in zip(groups, (False, True)):
                run, path = port.new_run(group['units'], 'omit'), Path(temp) / 'build.json'
                path.write_text(json.dumps({'files': [{'_type': 'txtr', '_path': 't'}, {'_type': 'matl', '_path': 'm'}]}))
                run.result = {'manifest': str(path)}
                port.keep_whole(run)
                texture, material = json.loads(path.read_text())['files']
                self.assertEqual((texture.get('disableStreaming', False), 'disableStreaming' in material), (marked, False))


class Keys(unittest.TestCase):
    def test_only_the_use_button_lets_the_pilot_out(self):
        """The engine makes a Titan use itself with every use button; the second use key is the eject key."""
        edits = json.loads((ROOT / 'mods/titan-systems/edits/player.json').read_text(encoding='utf-8'))
        (edit,) = [e for e in every(edits['sh_codecallbacks.gnut']) if e.get('in') == 'CodeCallback_OnUseEntity']
        text = '\n'.join(edit['text'])
        self.assertRegex(text, r'if \(.*IsTitan\(\) && \( useInputFlags & \( USE_INPUT_DEFAULT \| USE_INPUT_LONG \) \) \)\s+ClientCommand_TitanDisembark')
        self.assertNotIn('USE_INPUT_ALT', text)

    def test_the_cockpit_hears_of_a_doomed_titan(self):
        """The engine tells the client; Season 3's answer is only a comment, and the health bar and the eject prompt wait for the signals."""
        edits = json.loads((ROOT / 'mods/titan-systems/edits/player.json').read_text(encoding='utf-8'))
        stock = 'void function ClientCodeCallback_DoomedStateChanged( entity soul )\n{/*\n\tOld()\n\t}*/\n}\n'
        made = npc_mods.edit_script(stock, edits['titan/cl_titan_soul.gnut'])
        code = re.sub(r'/\*.*?\*/|//[^\n]*', '', made, flags=re.S)
        for signal in ('titan.Signal( "Doomed" )', 'titan.Signal( "TitanUnDoomed" )', 'cockpit.Signal( "TitanUnDoomed" )'):
            self.assertIn(signal, code)
        self.assertEqual(code.count('{'), code.count('}'))
        self.assertEqual(npc_mods.edit_script(made, edits['titan/cl_titan_soul.gnut']), made)


def every(rows):
    """All edits, also those of each form for games whose scripts differ."""
    for row in rows:
        if 'or' in row:
            for form in row['or']:
                yield from every(form)
        else:
            yield row


class InAndOut(unittest.TestCase):
    """What a Pilot who gets into or out of a Titan, or dies in one, must have back."""

    MOD = ROOT / 'mods/titan-systems'
    SCRIPTS = MOD / 'payload/mods/ResourceTitansCore/scripts/vscripts'

    def edits(self, function):
        files = json.loads((self.MOD / 'edits/player.json').read_text('utf-8'))
        return ['\n'.join(e.get('text', ())) for rows in files.values() if isinstance(rows, list) for e in every(rows) if e.get('in') == function]

    def function(self, script, name):
        text = (self.SCRIPTS / script).read_text('utf-8')
        return text.split(f' function {name}(', 1)[1].split('\n}', 1)[0]

    def test_getting_out_starts_the_wait_before_a_rodeo(self):
        self.assertTrue(any('ResourceTF2Rodeo_SetCooldown( player )' in t for t in self.edits('TitanBecomesPilot')))
        self.assertIn('CanStart(', self.function('sv_resource_tf2_titan_rodeo.gnut', 'WatchPilotThread'))

    def test_weapons_are_put_away_in_the_way_a_respawn_undoes(self):
        for name in ('ForceScriptedEmbark', 'TitanEmbark_PlayerEmbarks', 'PlayerDisembarksTitanWithSequenceFuncs'):
            self.assertTrue(any('HolsterViewModelAndDisableWeapons( player, true )' in t for t in self.edits(name)), name)

    def test_a_pilot_with_0_1_or_2_guns_gets_every_weapon_back_in_its_slot(self):
        """Runs the edited statements: the melee weapon is a main weapon too, in the slot after the guns."""
        slot = re.search(r'sw\.inventoryIndex = (.+?)(?: //.*)?$', '\n'.join(self.edits('StoreWeapons')), re.M).group(1)
        given = '\n'.join(self.edits('GiveWeaponsFromStoredArray'))
        start = int(re.search(r'int activeWeaponSlot = (-?\d+)', given).group(1))
        when, then = re.search(r'if \( (.+) \)\s+activeWeaponSlot = (.+)', given).groups()
        when = when.replace('||', 'or')
        melee = 2
        for guns in ((), (0,), (1,), (0, 1)):
            for held in (*guns, melee, None):  # None: an ability is in the hand
                stored = [SimpleNamespace(inventoryIndex=eval(slot, {'i': i, 'weapon': SimpleNamespace(GetInventoryIndex=lambda s=s: s)}),
                                          activeWeapon=s == held) for i, s in enumerate((*guns, melee))]
                self.assertEqual([w.inventoryIndex for w in stored], [*guns, melee])
                active = start
                for i, weapon in enumerate(stored):
                    values = {'i': i, 'storedWeapon': weapon, 'activeWeaponSlot': active}
                    if eval(when, values):
                        active = eval(then, values)
                self.assertEqual(active, held if held is not None else (*guns, melee)[0], (guns, held))

    def test_a_ride_puts_weapons_away_once_and_gives_them_back_once(self):
        text = (self.SCRIPTS / 'sv_resource_tf2_titan_rodeo.gnut').read_text('utf-8')
        thread = self.function('sv_resource_tf2_titan_rodeo.gnut', 'HoldWeaponsBack')
        for call in ('HolsterAndDisableWeapons(', 'DeployAndEnableWeapons('):
            self.assertEqual((text.count(call), thread.count(call)), (1, 1), call)

    def test_every_move_between_the_spots_of_a_rodeo_has_its_clips(self):
        rodeo, spots = ((self.SCRIPTS / f'sv_resource_tf2_titan_rodeo{part}.gnut').read_text('utf-8') for part in ('', '_spots'))
        self.assertIn('sv_resource_tf2_titan_rodeo_spots.gnut', (self.SCRIPTS / 'scripts.rson').read_text('utf-8'))
        self.assertIn('ResourceTF2RodeoSpots_Init()', self.function('sv_resource_tf2_titan_rodeo.gnut', 'ResourceTF2Rodeo_Init'))
        names = set(re.findall(r'return "(rodeo_\w+)"', self.function('sv_resource_tf2_titan_rodeo.gnut', 'SpotName')))
        self.assertEqual(len(names), 3)
        poses = set(re.findall(r'AddPose\( "([^"]+)"', spots))
        for prefix in ('pt_', 'ptpov_'):
            for name in names:
                for other in names - {name}:
                    self.assertIn(f"{prefix}{name}_to_{other.removeprefix('rodeo_')}", poses)
                if name != 'rodeo_back_right':  # that spot has the aliases of the game
                    self.assertLessEqual({f'{prefix}{name}_entrance', f'{prefix}{name}_idle'}, poses)

    def test_a_rider_who_gets_into_a_titan_ends_his_ride_before_he_is_moved(self):
        """The Titan of the ride is the player himself after that, and a ride that goes on would move him onto himself."""
        self.assertTrue(any('ResourceTF2Rodeo_EndForEmbark( player )' in t for t in self.edits('PlayerEmbarksTitan')))
        end = self.function('sv_resource_tf2_titan_rodeo.gnut', 'EndRide')
        self.assertLess(end.index('player.Anim_Stop()'), end.index('ride.embarks )'))
        self.assertLess(end.index('ResourceTF2Titan_ReturnPilotBody( player )'), end.index('ride.embarks )'))
        self.assertLess(end.index('ride.embarks )'), end.index('player.SetVelocity('))  # no jump off the Titan he gets into

    def test_a_player_chooses_which_titans_need_a_held_key_for_a_ride(self):
        """The choice "HoldToRodeo" of Titanfall 2. Without it a touch of a Titan is enough."""
        watch = self.function('sv_resource_tf2_titan_rodeo.gnut', 'WatchPilotThread')
        self.assertRegex(watch, r'ResourceTF2Rodeo_NeedsHold\( player, titan \) && !player.IsInputCommandHeld\( IN_USE \)')
        self.assertLess(watch.index('ResourceTF2Rodeo_NeedsHold('), watch.index('RideTitan( player, titan )'))
        names = (self.SCRIPTS.parent.parent / 'mod.vdf').read_text('utf-8')
        self.assertIn('"resource_titan_rodeo_hold"', names)

    def test_only_the_use_key_gets_into_a_titan(self):
        """Season 3 sends its second use key to the same callback, which Titanfall 2 does not have."""
        rows = json.loads((self.MOD / 'edits/npc.json').read_text('utf-8'))['mp/_titan_npc.nut']
        text = '\n'.join('\n'.join(e.get('text', ())) for e in every(rows) if e.get('in') == 'bt_OnUse')
        self.assertIn('useInputFlags & ( USE_INPUT_DEFAULT | USE_INPUT_LONG )', text)

    def test_first_person_arms_with_a_looping_clip_do_not_hold_up_a_sequence(self):
        """A looping clip never tells its end, so a ride would stay in its way up for ever."""
        rows = json.loads((self.MOD / 'edits/npc.json').read_text('utf-8'))['_anim.gnut']
        text = '\n'.join('\n'.join(e.get('text', ())) for e in rows if e['in'] == 'FirstPersonSequence')
        self.assertIn('!firstPersonProxy.IsSequenceFinished()', text)
        self.assertNotIn('WaittillAnimDone( firstPersonProxy )', text)

    def test_a_rider_takes_a_new_spot_only_with_a_body_that_has_the_move(self):
        """Characters of Season 3 have none of these moves, so a Pilot body makes them."""
        change = self.function('sv_resource_tf2_titan_rodeo.gnut', 'ChangeSpot')
        self.assertLess(change.index('if ( !canMove )'), change.index('ResourceTF2RodeoSpots_Take('))
        ride = self.function('sv_resource_tf2_titan_rodeo.gnut', 'RideTitan')
        self.assertRegex(ride, r'ResourceTF2Titan_TakePilotBody\( player, [^\n]+, moves \)')
        self.assertIn('ResourceTF2RodeoSpots_Moves()', self.function('sv_resource_tf2_titan_rodeo.gnut', 'RideMoves'))
        self.assertIn('ResourceTF2Titan_CountMoves( player, wanted )',
                      self.function('sh_resource_tf2_titan_players.gnut', 'ResourceTF2Titan_TakePilotBody'))

    def test_only_one_rider_works_at_the_hatch(self):
        ride = self.function('sv_resource_tf2_titan_rodeo.gnut', 'RideTitan')
        self.assertIn('!HatchIsTaken( soul )', ride)
        self.assertRegex(ride, r'if \( ride.working && ride.enemy \)\s+waitthread Attack')
        self.assertIn('ResourceTF2RodeoSpots_Leave( ride.pilot )', self.function('sv_resource_tf2_titan_rodeo.gnut', 'EndRide'))

    def test_the_body_returns_after_the_animation_view_ends(self):
        self.assertTrue(any('ReturnPilotBody' in t for t in self.edits('PlayerEndsDisembarkThread')))
        self.assertFalse(any('ReturnPilotBody' in t for t in self.edits('PlayerDisembarksTitanWithSequenceFuncs')))

    def test_the_own_model_of_a_player_is_seen_in_every_move(self):
        script = 'sh_resource_tf2_titan_players.gnut'
        self.assertIn('StandIn( player, player, own.body, skin, camo )', self.function(script, 'ResourceTF2Titan_TakePilotBody'))
        for name in ('ResourceTF2Titan_StorePilotLook', 'ResourceTF2Titan_ReturnPilotBody'):
            self.assertIn('RemoveStandIns( player )', self.function(script, name))
        for name in ('TitanEmbark_PlayerEmbarks', 'PlayerDisembarksTitanWithSequenceFuncs'):
            self.assertTrue(any(re.search(r'(\w+)\.firstPersonAnim = ResourceTF2Titan_TakePilotBody\( player, \1\.thirdPersonAnim, ', t)
                                for t in self.edits(name)), name)

    def test_the_way_out_gives_the_settings_from_before_the_embark(self):
        script = 'sh_resource_tf2_titan_players.gnut'
        store, restore = (self.function(script, f'ResourceTF2Titan_{name}') for name in ('StorePilotLook', 'RestorePilot'))
        self.assertIn('file.pilotSettings[ player ] <- own', store)
        self.assertIn('SetPlayerSettingsWithMods( own.settings, own.mods )', restore)
        # Jump pads use these for a flight.
        self.assertNotRegex(store + restore, r'player\.p\.storedPlayerSettings')
        self.assertTrue(any('EndSignal( "player_embarks_titan" )' in t for t in self.edits('JumpPad_GiveDoubleJump')))

    def test_the_server_learns_the_choices_in_the_first_life(self):
        script = (self.SCRIPTS / 'sh_resource_tf2_titan_players.gnut').read_text('utf-8')
        self.assertIn('AddCallback_OnClientScriptInit( SendChoices )', script)

    def test_a_respawn_after_a_death_in_a_titan_gives_the_weapons_back(self):
        script = 'sh_resource_tf2_titan_players.gnut'
        self.assertIn('BecomePilotAgain( player )', self.function(script, 'PlayerRespawned'))
        self.assertIn('DeployWeapon()', self.function(script, 'BecomePilotAgain'))


class Loot(unittest.TestCase):
    def test_the_weapons_of_a_titan_are_no_loot(self):
        edits = json.loads((ROOT / 'mods/titan-systems/edits/player.json').read_text(encoding='utf-8'))
        script = 'array<entity> function GetPrimaryWeapons_( entity player )\n{\n\tarray<entity> results\n\tforeach ( w in weapons )\n\t\tresults.append( w )\n\treturn results\n}\n'
        new = npc_mods.edit_script(script, edits['sh_survival_loot.gnut'], ROOT)
        self.assertRegex(new, r'array<entity> results\n.*\n\tif \( player.IsTitan\(\) \)\n\t\treturn results\n\tforeach')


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
        made = titan_damage.script(texts, bodies, {'models/titans/a.mdl': 'mdl/a.rmdl', 'models/gibs/arm.mdl': 'mdl/arm.rmdl'}, {})
        for line in ('PrecacheModel( $"mdl/arm.rmdl" )', 'PrecacheParticleSystem( $"xo_exp" )', 'ResourceTF2TitanDamage_Atlas( $"mdl/a.rmdl" )'):
            self.assertIn(line, made)
        self.assertNotIn('ClTitanAtlas_Init', made)
        self.assertNotIn('unused', made)
        with self.assertRaises(ValueError):
            titan_damage.bodies([{'id': 'b', 'settings': {'top': {}, 'global': {'autoprecache_script': 'none', 'bodymodel': 'models/b.mdl'}}}], texts)

    def test_damage_scripts_bring_what_a_game_can_lack(self):
        texts = {'atlas': self.TEXT.replace('InitModelFXGroup', 'array<float> states = GetTitanDamageStateHealthValues()\n\tInitModelFXGroup')}
        helper = 'array<float> function GetTitanDamageStateHealthValues()\n{\n\treturn [ A, B ]\n}'
        helpers = titan_damage.helpers(texts, lambda path: 'void function Other()\n{\n}\n\n' + helper + '\n\nvoid function More()\n{\n}\n')
        self.assertEqual(helpers, {'GetTitanDamageStateHealthValues': helper})
        made = titan_damage.script(texts, {'models/titans/a.mdl': 'atlas'}, {'models/titans/a.mdl': 'mdl/a.rmdl', 'models/gibs/arm.mdl': 'mdl/arm.rmdl'}, helpers)
        self.assertEqual(made.count('ResourceTF2TitanDamage_GetTitanDamageStateHealthValues()'), 2)
        self.assertNotRegex(made, r'(?<!_)\bGetTitanDamageStateHealthValues')
        self.assertEqual(titan_damage.helpers({'atlas': self.TEXT}, None), {})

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
                rows = {'bodies.rpak': {'guid': '0x1', 'dependencies': []}, 'classes.rpak': {'guid': '0x2', 'dependencies': ['0x1', '0x2', '0x9']}}
                return [{**rows[Path(pak).name], 'package': str(pak)} for pak in paks]

            listed = list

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
            rows = {'bodies': ['0x1'], 'classes': ['0x2', '0x1'], 'user': ['0x3', '0x2'], 'stock': ['0x4', '0x1'], 'common': ['0x1']}

            def list(self, paks):
                rows = [(pak, *self.rows[Path(pak).stem]) for pak in paks]
                return [{'guid': guid, 'dependencies': needs, 'package': str(pak)} for pak, guid, *needs in rows]

            listed = list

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

    def test_default_passives(self):
        rows = titan_npcs.with_passives([{'setFile': 'Titan_A'}, {'setFile': 'titan_b'}],
                                        [{'setFile': 'titan_a', 'passive1': 'pas_one', 'passive2': '', 'passive3': 'pas_dome'}])
        self.assertEqual([row['passives'] for row in rows], [['pas_one', '', 'pas_dome'], []])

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

    def test_a_rebuilt_pak_is_newer_than_the_ones_it_replaces(self):
        def write(path, created):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(struct.pack('<4sHHq', b'RPak', 8, 0, created))
            return path

        with tempfile.TemporaryDirectory() as folder:
            mod = Path(folder) / 'mods/Mod'
            pak = write(Path(folder) / 'own.rpak', 5)
            tf2port.newer_than_installed(pak, mod)
            self.assertEqual(struct.unpack_from('<q', pak.read_bytes(), 8)[0], 5)
            write(mod / 'paks/Win64/own.rpak', 5), write(mod / 'paks/Win64_server/part.rpak', 9)
            tf2port.newer_than_installed(pak, mod)
            self.assertEqual(struct.unpack_from('<q', pak.read_bytes(), 8)[0], 10)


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
        self.assertIn('row.title = "#old_one"', text)

    def test_the_data_script_knows_names_the_nose_arts_of_a_model(self):
        text = titan_npcs.more('New_', [], [], [], [('mdl/a.rmdl', ['v00/a', 'v01/a'])])
        for line in ('global function New_NoseArts', 'row.model = $"mdl/a.rmdl"', 'row.mods.append( "v00/a" )', 'row.mods.append( "v01/a" )'):
            self.assertIn(line, text)

    def test_the_impact_tables_of_a_landing_are_loaded(self):
        text = titan_npcs.script('mdl/dome.rmdl', 'dome', {}, [], [], impacts=['resource/tf2/landing_a'])
        self.assertIn('"resource/tf2/landing_a"', text)
        server = ROOT / 'mods/titan-systems/payload/mods/ResourceTitansCore/scripts/vscripts/sv_resource_tf2_titan_npcs.gnut'
        self.assertIn('in ResourceTF2TitanData_Impacts() )\n\t\tPrecacheImpactEffectTable( impact )', server.read_text(encoding='utf-8'))

    def test_the_titans_of_titanfall_1_are_for_players_and_land_with_a_dome(self):
        folder = ROOT / 'mods/tf1-titan-gameplay'
        rules = json.loads((folder / 'titans.json').read_text(encoding='utf-8'))
        self.assertIn("'mp_npcUseAllowed': 'true'", (folder / 'recipe.py').read_text(encoding='utf-8'))
        # The kit for a Titanfall is the third passive of a loadout.
        self.assertEqual(rules['every_titan']['passives'][2], 'pas_bubbleshield')

    def test_a_new_chassis_of_titanfall_1_only_needs_its_scripts(self):
        recipe = bundled_recipe('tf1-titan-gameplay')
        started = titan_mods.starting_loadouts(
            'pilotLoadouts.append( clone loadout )\n\tloadout.clear()\n\tloadout.setFile <- "titan_wasp"\n\tloadout.primary <- "mp_titanweapon_40mm"\n'
            '\tloadout.primaryMod <- null\n\tloadout.special <- "s"\n\tloadout.ordnance <- "o"\n\ttitanLoadouts.append( clone loadout )\n')
        effects = titan_mods.core_effects(
            '\tswitch ( GetSoulTitanType( soul ) )\n\t{\n\t\tcase "wasp":\n\t\t\tpassive = PAS_WASP\n\t\t\tstartPlayerFunc = Sting\n\t\t\tstartSoulFunc = Fill\n\t\t\tbreak\n\t}\n'
            'function Sting( player )\n{\n\tplayer.SetPowerRegenRateScale( 4.0 )\n}\nfunction Fill( soul )\n{\n\tAddToTitanDamageScaling( soul, 1.25 )\n}\n')
        self.assertEqual(effects, {'wasp': {'passive': 'pas_wasp', 'dashPowerScale': 4.0, 'damageBonus': 0.25}})
        started[0].update(ordnance='mp_titanweapon_darts', special='mp_titanability_hum')
        have, told = {'mp_titanweapon_r1_40mm', 'mp_titanability_r1_hum', 'mp_titanability_r1_smoke'}, []
        loadout = recipe.loadout_of(started[0], have, told.append)
        self.assertEqual([loadout[key] for key in ('titanRef', 'primary', 'special', 'antirodeo')],
                         ['tf1_wasp', 'mp_titanweapon_r1_40mm', 'mp_titanability_r1_hum', 'mp_titanability_r1_smoke'])
        self.assertEqual([line.split()[0] for line in told], ['mp_titanweapon_darts'])  # named, and the rest goes on
        text = recipe.core_script([{'chassis': 'wasp', 'type': 'npc_titan_tf1_wasp'}], effects)
        for line in ('row.titanClass = "tf1_wasp"', 'row.damageBonus = 0.25', 'row.npcType = "npc_titan_tf1_wasp_dash_core"'):
            self.assertIn(line, text)

    def test_the_titans_of_titanfall_1_need_no_weapons_of_titanfall_2(self):
        folder = ROOT / 'mods/tf1-titan-gameplay'
        needs = json.loads((folder / 'mod.json').read_text(encoding='utf-8'))['needs']
        # The HUD parts are shared pictures and scripts, no weapons.
        self.assertEqual([n for n in needs if n.startswith('tf2-') and n != 'tf2-hud-parts'], [])
        recipe = bundled_recipe('tf1-titan-gameplay')
        for name, ours in recipe.RULES['became'].items():
            self.assertEqual(ours, recipe.stand_ins.own_name(name, recipe.TAG))
        known = {'TITAN_CORE_CHARGE_TIME': '1.5', 'TITAN_CORE_ACTIVE_TIME': '9', 'TITAN_CORE_BUILD_TIME': '77'}
        text = recipe.core(lambda route: 'WeaponData\n{\n\t"fire_mode"\t"offhand_instant"\n\t"core_duration"\t"3"\n\t"OnWeaponPrimaryAttack"\t"Old"\n}\n', known)
        values = recipe.values_of(text)
        self.assertEqual([values[k] for k in ('core_duration', 'core_build_time', 'weapon_type_flags', 'OnWeaponPrimaryAttack')],
                         ['9', '77', 'WPT_ULTIMATE', 'OnAbilityStart_Fusion_Core'])

    def test_a_core_that_does_something_unknown_is_named(self):
        with self.assertRaisesRegex(ValueError, 'wasp.*Explode'):
            titan_mods.core_effects('switch ( GetSoulTitanType( soul ) )\n\t{\n\t\tcase "wasp":\n\t\t\tstartSoulFunc = Boom\n\t\t\tbreak\n\t}\n'
                                    'function Boom( soul )\n{\n\tExplode( soul )\n}\n')

    def test_what_a_new_passive_does_is_a_row(self):
        rows = titan_npcs.passive_rows({'pas_new': {'coreTime': 3, 'fullClips': True}})
        self.assertEqual(rows, [['name = "pas_new"', 'coreTime = 3.0', 'fullClips = true']])
        with self.assertRaisesRegex(ValueError, 'pas_new.*sings'):
            titan_npcs.passive_rows({'pas_new': {'sings': True}})
        scripts = ROOT / 'mods/titan-systems/payload/mods/ResourceTitansCore/scripts/vscripts'
        used = ''.join(p.read_text(encoding='utf-8') for p in scripts.glob('s[hv]_*.gnut'))
        for field in titan_npcs.PASSIVE:
            self.assertIn(f'row.{field}', used)
        for name in json.loads((ROOT / 'mods/titan-systems/passives.json').read_text(encoding='utf-8')):
            self.assertNotIn(f'"{name}"', used)

    def test_the_attacks_that_make_a_titan_stumble_come_from_the_source_game(self):
        found = titan_npcs.stagger('bool function TitanStagger( entity titan, damageInfo )\n{\n\tif ( Time() - titan.s.lastStaggerTime < 2.5 )\n\t\treturn false\n'
                                   '\tif ( DamageInfo_GetDamage( damageInfo ) < 700 )\n\t\treturn false\n\t\t// case eDamageSourceId.mp_off:\n\t\tcase eDamageSourceId.mp_new:\n\t\tcase eDamageSourceId.mp_new:\n}\n')
        self.assertEqual(found, {'sources': ['mp_new'], 'damage': 700.0, 'wait': 2.5})
        self.assertIn('"mp_new"', titan_npcs.script('d', 'e', {}, [], [], staggers=found))

    def test_the_icons_of_titanfall_1_come_from_its_hud_script(self):
        recipe = runpy.run_path(str(ROOT / 'mods/tf1-titan-gameplay/recipe.py'))
        script = ('const HUD_DPAD_TITAN_FOLLOW_MATERIAL = "HUD/follow"\nconst HUD_DPAD_TITAN_GUARD_MATERIAL = "HUD/guard"\n'
                  'const HUD_OGRE_CORE_BUILDING_ICON_MATERIAL = "HUD/a"\nconst HUD_OGRE_CORE_ICON_MATERIAL = "HUD/b"\n')
        self.assertEqual(recipe['icons_of']('ogre', script), {
            'core_building_icon': 'HUD/a', 'core_ready_icon': 'HUD/b', 'hud_follow_icon': 'HUD/follow', 'hud_guard_icon': 'HUD/guard'})
        import universal_tf2port as tf2port

        header = bytearray(80)
        struct.pack_into('<4s3I2HI2H', header, 0, b'VTF\0', 7, 2, 80, 2, 1, 0, 1, 0)
        struct.pack_into('<IBI2BH', header, 52, 0, 1, 0xFFFFFFFF, 0, 0, 1)
        with tempfile.TemporaryDirectory() as folder:
            folder = Path(folder)
            (folder / 'materials/vgui/hud').mkdir(parents=True)
            (folder / 'materials/vgui/hud/a.vtf').write_bytes(bytes(header) + bytes([0, 0, 0, 255, 50, 100, 0, 255]))
            # The core meter draws premultiplied pictures: light that is only added keeps its colors and covers nothing.
            for extra, pixels in (('', [0, 0, 0, 255, 50, 100, 0, 255]), ('"$additive" "1"', [0, 0, 0, 0, 50, 100, 0, 0])):
                (folder / 'materials/vgui/hud/a.vmt').write_text('"Basic" { "$basetexture" "vgui\\HUD\\a" ' + extra + ' }')
                source = tf2port.Source(tf2port.Tools(), tf2port.load_profile(), 'tf1', folder)
                self.assertEqual(recipe['picture'](recipe['SourceFiles'](tf2port.Tools(), source, folder / f'work{len(extra)}'), 'hud/a'), (2, 1, bytes(pixels)))

    def test_a_panel_picture_follows_the_blend_of_the_widget_that_draws_it(self):
        import port_vmt_vgui

        half = bytes([255, 100, 0, 128])
        draw = port_vmt_vgui.widget_pixels
        self.assertEqual(draw(half, additive=False, premultiplied=False), half)
        self.assertEqual(draw(half, additive=False, premultiplied=True), bytes([188, 72, 0, 128]))  # half of the light, not of the value
        self.assertEqual(draw(half, additive=True, premultiplied=True), bytes([255, 100, 0, 0]))
        self.assertEqual(draw(bytes([0, 188, 0, 255]), additive=True, premultiplied=False), bytes([0, 255, 0, 128]))

    def test_the_effects_the_scripts_name_are_the_ones_that_get_converted(self):
        folder = ROOT / 'mods/titan-systems'
        recipe = runpy.run_path(str(folder / 'recipe.py'))
        found = recipe['script_effects'](folder / 'payload/mods/ResourceTitansCore')
        self.assertIn('P_titan_state_change', found)
        self.assertNotIn(recipe['DOME_EFFECT'], found)
        for path in (folder / 'payload').rglob('*.gnut'):  # Season 3's copy of the same name has no materials
            text = path.read_text(encoding='utf-8')
            for name in found:
                self.assertNotIn(f'$"{name}"', text, path.name)

    def test_a_landing_shows_what_the_source_game_shows_on_the_same_surface(self):
        def catalog(**surfaces):
            return {'material_definitions': {name: [{'key': k, 'value': {'type': 'string', 'text': v}} for k, v in rows.items()] for name, rows in surfaces.items()}}
        theirs = titan_impacts.letters(catalog(default={'gamematerial': 'C'}, dirt={'gamematerial': 'D'}, snow={'base': 'dirt'}, metalpanel={'gamematerial': 'R'}))
        ours = titan_impacts.letters(catalog(default={'gamematerial': 'C'}, dirt={'gamematerial': 'd'}, snow={'gamematerial': 'Q'}, ice={'gamematerial': 'R'}))
        same = titan_impacts.same_surfaces(ours, theirs)
        self.assertEqual(same, {'C': 'C', 'D': 'D', 'Q': 'D', 'R': 'C'})
        text = titan_impacts.table('ImpactTable { FX { "C" "a" "D" "b" "R" "c" "splash" "" } Sound { "C" "none" } }', same, lambda name: 'mod/' + name)
        self.assertEqual(re.findall(r'"(\w+)"\t"([^"]*)"', text), [('C', 'mod/a'), ('D', 'mod/b'), ('R', 'mod/a'), ('splash', ''), ('Q', 'mod/b'),
                                                                 ('C', 'none'), ('R', 'none')])

    def test_only_the_named_damage_definitions_get_another_table(self):
        text = 'DamageDefs { a { "impact_effect_table" "x" } b { "damage" "1" "impact_effect_table" "x" } }'
        self.assertEqual(titan_impacts.with_tables(text, {'b': 'mod_x'}), text[::-1].replace('"x"', '"x_dom"', 1)[::-1])
        with self.assertRaisesRegex(ValueError, 'no impact table for c'):
            titan_impacts.with_tables(text, {'c': 'mod_x'})

    def test_every_script_reads_the_titans_of_all_mods(self):
        scripts = ROOT / 'mods/titan-systems/payload/mods/ResourceTitansCore/scripts/vscripts'
        for path in scripts.rglob('*.gnut'):
            self.assertNotRegex(path.read_text(encoding='utf-8'), r'ResourceTF[12]Titan(Data|Roster|VoiceLines)_(Classes|Loadouts|Models|NoseArts|Voices|Of)\(', path.name)

    def test_a_type_of_titanfall_1_is_complete_without_the_titans_of_titanfall_2(self):
        recipe = bundled_recipe('tf1-titan-gameplay')
        made = {'npc_titan_wasp': '#base "npc_titan.txt"\nnpc_titan_wasp\n{\n\ttitle "Theirs"\n\tMeleeChargeRange 300\n\tDefaultModelName "models/t/two.mdl"\n}\n',
                'npc_titan': 'npc_titan\n{\n\tlandingImpactTable "mod/landing"\n\tYawSpeed 12\n}\n'}
        row = {'id': 'titan_tf1_wasp', 'chassis': 'wasp', 'type': 'npc_titan_tf1_wasp', 'settings': {'global': {'bodymodel': 'models/t/one.mdl'}}}
        text = recipe.npc_type(row, {'yawspeed': '15'}, made.__getitem__, {'YawSpeed': '10'}, {'models/t/one.mdl': 'mdl/one.rmdl'}, {'titan_tf1_wasp'})
        self.assertEqual(titan_npcs.BASE.findall(text), ['npc_titan.txt'])
        values = recipe.values_of(text)
        self.assertEqual([values[k] for k in ('title', 'MeleeChargeRange', 'DefaultModelName', 'landingImpactTable', 'YawSpeed')],
                         ['Wasp Titan', '300', 'mdl/one.rmdl', 'mod/landing', '15'])
        self.assertNotIn('two.mdl', text)


class Voices(unittest.TestCase):
    def test_each_class_speaks_with_the_sounds_its_voice_has(self):
        def row(**values):
            return {'settings': {'top': {}, 'global': values}}

        names = titan_voices.voices([row(titanCharacterName='Big'), row(titanCharacterName='big', isPrime='1'), row(), row(titanCharacterName='mute')])
        self.assertEqual(names, ['big', 'big_prime', 'ion', 'mute'])
        spoken = titan_voices.lines(names, ['embark', 'coreOn'], ['diag_gs_titanBig_embark', 'diag_gs_titanbig_prime_coreon', 'diag_gs_titanion_other'])
        self.assertEqual(spoken, {'big': {'embark': 'diag_gs_titanBig_embark'}, 'big_prime': {'coreOn': 'diag_gs_titanbig_prime_coreon'}})
        text = titan_voices.conversations_script([{'conversationname': 'coreOn', 'priority': '400', 'debounce': '3'}]) + titan_voices.lines_script('New_', spoken)
        for line in ('row.name = "coreOn"', 'row.priority = 400', 'row.debounce = 3.0', 'case "big_prime":', 'lines[ "coreon" ] <- "diag_gs_titanbig_prime_coreon"'):
            self.assertIn(line, text)


if __name__ == '__main__':
    unittest.main()

"""The adapter DLL of converted widgets and the Titanfall 2 HUD mod. Small fixtures, no game needed."""

import ctypes
import importlib.util
import json
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/ReInterface/rui'), str(ROOT / 'foundation/scripts')]
import rut_paths  # noqa: E402,F401
import rui_adapter  # noqa: E402
import rui_crosshair  # noqa: E402
import rui_lifetime  # noqa: E402
import rui_retail_bridge  # noqa: E402
import rui_universal_port  # noqa: E402


def program(path, exports, code):
    """A callback program: a DLL whose exports all run this machine code."""
    rva, names = 0x1000, sorted(exports)
    body = bytearray(code + bytes(-len(code) % 16))
    strings = []
    for name in names:
        strings.append(rva + len(body))
        body += name.encode() + b'\0'
    body += bytes(-len(body) % 4)
    tables = rva + len(body)
    body += struct.pack(f'<{len(names)}I', *[rva] * len(names)) + struct.pack(f'<{len(names)}I', *strings)
    body += struct.pack(f'<{len(names)}H', *range(len(names))) + bytes(-2 * len(names) % 4)
    directory = rva + len(body)
    body += struct.pack('<IIHHIIIIIII', 0, 0, 0, 0, strings[0], 1, len(names), len(names), tables, tables + 4 * len(names), tables + 8 * len(names))
    raw = len(body) + -len(body) % 512
    head = bytearray(512)
    struct.pack_into('<2s58xI', head, 0, b'MZ', 64)
    struct.pack_into('<4sHHIIIHH', head, 64, b'PE\0\0', 0x8664, 1, 0, 0, 0, 240, 0x2022)
    struct.pack_into('<HBBIIIIIQII', head, 88, 0x20B, 14, 0, raw, 0, 0, 0, rva, 0x180000000, 4096, 512)
    struct.pack_into('<6HIIIIHH4QII', head, 128, 6, 0, 0, 0, 6, 0, 0, 0x2000 + raw, 512, 0, 2, 0x100, 1 << 20, 4096, 1 << 20, 4096, 0, 16)
    struct.pack_into('<II', head, 200, directory, 40)
    struct.pack_into('<8s6I2HI', head, 328, b'.text', len(body), rva, raw, 512, 0, 0, 0, 0, 0x60000020)
    Path(path).write_bytes(head + body.ljust(raw, b'\0'))


# Calls the image, text, sine and bounds services of a Titanfall 2 program and keeps what they return in the instance.
CODE = bytes.fromhex(
    '535657 4883EC20 4889CB 4C89C6 4C89CF'
    '4889F1 488B17 FF5378 894708'  # +8 = image(instance, *data)
    '4889F1 8B5710 FF5320 F30F114720'  # +32 = text(instance, +16)
    'F30F104718 FF5358 F30F11471C'  # +28 = sine(+24)
    '4889F1 BA03000000 41B805000000 FF5328 F30F114724'  # +36 = bounds(instance, 3, 5)
    '4883C420 5F5E5B C3'
)


class AdapterTests(unittest.TestCase):
    def setUp(self):
        self.folder = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.folder, True)

    def unload(self, library):
        kernel = ctypes.WinDLL('kernel32')
        kernel.GetModuleHandleW.restype = ctypes.c_void_p
        kernel.FreeLibrary.argtypes = [ctypes.c_void_p]
        kernel.FreeLibrary(library._handle)
        while handle := kernel.GetModuleHandleW(str(self.folder / 'program.dll')):
            kernel.FreeLibrary(handle)

    def run_widget(self, function, image, job):
        asked = []
        pointer, number = ctypes.c_void_p, ctypes.c_uint32
        services = {
            18: ctypes.CFUNCTYPE(number, pointer, ctypes.c_char_p)(lambda i, name: asked.append(name) or 77),
            4: ctypes.CFUNCTYPE(ctypes.c_float, pointer, number)(lambda i, at: at + 0.5),
            5: ctypes.CFUNCTYPE(ctypes.c_float, pointer, *[ctypes.c_int] * 3)(lambda i, a, b, c: a * 100 + b * 10 + c),
        }
        api = (pointer * 24)(*[ctypes.cast(services[i], pointer) if i in services else None for i in range(24)])
        data = ctypes.create_string_buffer(64)
        name = ctypes.create_string_buffer(image) if image is not None else None
        struct.pack_into('<Q', data, 0, ctypes.addressof(name) if name else 16)
        struct.pack_into('<If', data, 16, job, 0)
        struct.pack_into('<f', data, 24, 0.25)
        function.restype = None
        function(api, None, None, data)
        return asked, struct.unpack_from('<I', data, 8)[0], *struct.unpack_from('<3f', data, 28), struct.unpack_from('<f', data, 48)[0]

    def test_one_dll_serves_every_widget(self):
        program(self.folder / 'program.dll', ['one', 'two', 'two__hidden'], CODE)
        aliases = {f'rui/{i}': f'mine/rui/{i}' for i in range(300)}
        long = 'rui/' + 'x' * 5000
        rows = [
            dict(name='z_one', source_name='one', job_offsets=[(8, 12)], image_aliases=aliases | {long: 'mine/long'}, scalar_overrides={48: 2.5}),
            dict(name='a_two', source_name='two', job_offsets=[(8, 40)], image_aliases={}),
        ]
        for row in rows:
            row.update(retail_module='program.dll', source_profile='classic-tf2-v30')
        rui_adapter.write_adapter(self.folder / 'mod_widgets.dll', rows)
        library = ctypes.WinDLL(str(self.folder / 'mod_widgets.dll'))
        self.addCleanup(self.unload, library)
        asked, image, sine, text, bounds, scalar = self.run_widget(library.z_one, b'RUI\\7', 8)
        self.assertEqual(asked, [b'mine/rui/7'])
        self.assertEqual((image, text, bounds, scalar), (77, 12.5, 353, 2.5))
        self.assertAlmostEqual(sine, 1, 5)
        self.assertEqual(self.run_widget(library.z_one, long.encode(), 8)[0], [b'mine/long'])
        self.assertEqual(self.run_widget(library.z_one, b'rui/other', 9)[::3], ([b'rui/other'], 0))
        asked, _, _, text, _, scalar = self.run_widget(library.a_two, b'rui/7', 8)
        self.assertEqual((asked, text, scalar), ([b'rui/7'], 40.5, 0))
        self.run_widget(library.a_two__hidden, b'rui/7', 8)
        self.assertEqual(self.run_widget(library.z_one__hidden, b'rui/7', 8)[1], 0)  # the program has no such export

    def test_a_colour_below_black_is_light_only_on_a_mesh_and_only_past_white(self):
        program(self.folder / 'program.dll', ['one'], CODE)
        row = dict(source_name='one', job_offsets=[(8, 12)], retail_module='program.dll', source_profile='classic-tf2-v30')
        bright, light = {48: -2.5}, (52, 56, 48)
        rows = [dict(row, name='flat', scalar_overrides=bright), dict(row, name='mesh', scalar_overrides=bright, lights=[light]),
                dict(row, name='dim', scalar_overrides={48: -0.5}, lights=[light])]
        rui_adapter.write_adapter(self.folder / 'mod_widgets.dll', rows)
        library = ctypes.WinDLL(str(self.folder / 'mod_widgets.dll'))
        self.addCleanup(self.unload, library)
        self.assertEqual([self.run_widget(f, b'rui/7', 8)[-1] for f in (library.flat, library.mesh, library.dim)], [-2.5, 2.5, -0.5])

    def test_the_colours_come_from_the_styles_and_the_meshes_from_the_weapon(self):
        words = [2, 20, 24, 28, 4, 0, 0, 0, 4, 32, 36, 40, 4, *[4] * 4, 4, 0, 0, 4, 0, 36, *[0] * 11]
        project = {'layout': {'style_words': [words]}, 'retail_conversion': {'zero_offset': 0, 'one_offset': 4}}
        self.assertEqual(rui_retail_bridge.scene_lights(project), [(20, 24, 28)])
        text = 'WeaponData\n{\n"ui" "ui/a"\nUiData1\n{\n"ui" "ui/b"\n"mesh" "m/x"\n"Args"\n{\n"vis" "one"\n}\n}\nRUI_Crosshair { "ui" "ui/c" } // "mesh" "m"\n}\n'
        self.assertEqual(rui_retail_bridge.mesh_widgets(text), {'b'})

    def test_rejects_names_that_cannot_work(self):
        row = dict(name='a', source_name='b', retail_module='p.dll', source_profile='classic-tf2-v30', job_offsets=[])
        with self.assertRaises(ValueError):
            rui_adapter.write_adapter(self.folder / 'x.dll', [row, row])
        with self.assertRaises(ValueError):
            rui_adapter.write_adapter(self.folder / 'x.dll', [dict(row, image_aliases={'A/b': 'x', 'a\\b': 'y'})])


BUNDLED = ROOT / 'mods/tf2-hud'


def recipe():
    spec = importlib.util.spec_from_file_location('hud_recipe', BUNDLED / 'recipe.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


# Only the places the operations look for, in our own words.
SCRIPTS = {
    'client/cl_minimap.gnut': """global function ClMinimap_Init
struct {
\tvar minimap_base
} file
void function ClMinimap_Init()
{
}
var function Make( asset ruiAsset, int sortKey )
{
\tvar rui = RuiCreate( ruiAsset, clGlobal.topoFullscreenHudPermanent, GetHudDrawGroup(), sortKey )
\tInitHUDRui( rui, true )
\tfloat mapScale = Minimap_GetFloatForKey( "scale" )
\tRuiSetFloat( rui, "mapScale", mapScale )
\tRuiTrackFloat( rui, "minimapZoomScale", player, RUI_TRACK_MINIMAP_ZOOM_SCALE )
}
void function UpdateImageAndScaleOnMinimapRUI( asset image, float scale )
{
}
void function Packages()
{
\tRegisterDefaultMinimapPackage( "npc_titan", MINIMAP_OBJECT_RUI, TitanInit )
\tRegisterDefaultMinimapPackage( "npc_drone", MINIMAP_OBJECT_RUI, DroneInit )
\tRegisterMinimapPackage( "prop_script", 3, MINIMAP_OBJECT_RUI, VaultInit )
}
void function TitanInit( entity ent, var rui )
{
\tRuiSetBool( rui, "a", false )
}
void function DroneInit( entity ent, var rui )
{
\tRuiSetFloat( rui, "smallIcon", 1.0 )
\tRuiSetBool( rui, "a", false )
}
var function CreateMinimapRuiForEnt( entity ent, entity viewPlayer, asset minimapAsset )
{
\treturn null
}
""",
    'client/cl_gamestate.gnut': 'global function ClGameState_GetRui\nvoid function A()\n{\n\tRuiSetInt( rui, "a", 1 )\n}\n',
    'client/cl_obituary.gnut': 'void function A()\n{\n\tRuiSetInt( rui, "a", 1 )\n}\n',
    'client/cl_damage_indicator.gnut': 'void function A()\n{\n\tRuiSetInt( rui, "a", 1 )\n}\n',
    'client/rui/cl_hud.gnut': 'void function A()\n{\n\tRuiSetInt( rui, "a", 1 )\n}\n',
    'client/cl_scoreboard_mp.nut': "".join(
        f'\t{panel} = HudElement( "X" )\n' for panel in (
            'file.header.gametypeAndMap', 'file.header.gametypeDesc', 'file.header.scoreHeader', 'file.footer', 'file.pingText',
            'rowElementTable.background',
        )
    ) + '\tfile.scoreboardElems.append( file.teamElems[team].logo )\n\tfile.scoreboardElems.append( file.teamElems[team].score )\n\tRuiSetInt( rui, "a", 1 )\n',
    'gamemodes/survival/cl_gamemode_survival.nut': 'global function HealthkitWheelToggleEnabled\n' + "".join(
        f'{kind} function {name}( entity player )\n{{\n}}\n' for kind, name in (
            ('void', 'TryCycleOrdnance'), ('void', 'HealthkitButton_Down'), ('void', 'OrdnanceMenu_Down'),
            ('bool', 'HealthkitWheelToggleEnabled'), ('bool', 'HealthkitWheelUseOnRelease'), ('bool', 'HealthkitUseOnHold'),
        )
    ),
    'client/rui/cl_weapon_status.gnut': """global function ClWeaponStatus_Init
void function A()
{
\t\tfile.ammo_status_hint = rui
\t\tRuiTrackFloat( rui, "lifetimeShots", weapon, RUI_TRACK_WEAPON_LIFETIME_SHOTS )
}
void function AmmoStatusHint_OnCommsMenu( bool menuOpened )
{
\tRuiSetVisible( file.ammo_status_hint, !menuOpened )
}
""",
    'client/cl_titan_cockpit.nut': """global function ClTitanCockpit_Init
void function ShowRUIHUD( entity cockpit )
{
\tint cameraAttachId = cockpit.LookupAttachment( "CAMERA" )
\tvector cameraOrigin = cockpit.GetAttachmentOrigin( cameraAttachId )
\tint lowerScreenAttachId = cockpit.LookupAttachment( "COCKPIT_HUD_BOTTOM" )
\tvector lowerScreenOrigin = cockpit.GetAttachmentOrigin( lowerScreenAttachId )
\tvector lowerScreenAngles = cockpit.GetAttachmentAngles( lowerScreenAttachId )
\tint instrument1AttachId = cockpit.LookupAttachment( "COCKPIT_OBJ_1" )
\tvector instrument1Origin = cockpit.GetAttachmentOrigin( instrument1AttachId )
\tvector instrument1Angles = cockpit.GetAttachmentAngles( instrument1AttachId )
\tRuiTopology_UpdatePos( clGlobal.topoTitanCockpitLowerHud, lowerScreenOrigin, a, b )
\tRuiTopology_UpdatePos( clGlobal.topoTitanCockpitInstrument1, instrument1Origin, a, b )
\tfile.cockpitLowerRui = CreateTitanCockpitLowerRui( $"ui/ajax_cockpit_lower.rpak" )
\tRuiTrackFloat( file.cockpitLowerRui, "dashFrac", player, RUI_TRACK_PLAYER_SUIT_POWER )
\tRuiTrackFloat3( file.cockpitLowerRui, "playerEyeAngles", player, RUI_TRACK_EYEANGLES_FOLLOW )

\tvar instrument1Rui = CreateTitanCockpitInstrument1Rui( $"ui/ajax_cockpit_insturment1.rpak" )
\tRuiTrackFloat3( instrument1Rui, "playerEyeAngles", player, RUI_TRACK_EYEANGLES_FOLLOW )

\tRuiSetInt( file.cockpitRui, "numDashSegments", numDashPips )
\tRuiSetInt( file.cockpitLowerRui, "numDashSegments", numDashPips )
\tstring titanName = "vanguard"//GetTitanCharacterName( player )
\t//RuiSetDrawGroup( file.cockpitAdditionalRui, RUI_DRAW_NONE )
\t//RuiSetDrawGroup( file.cockpitAdditionalRui, RUI_DRAW_COCKPIT )
\t//RuiSetDrawGroup( tcRUI.rui, isVisible ? tcRUI.drawGroup : RUI_DRAW_NONE )
\tstring titanClass = "bt"//titanLoadout.titanClass
\tfile.coreHintRui = CreateTitanCockpitRui( $"ui/core_hint.rpak" )
\tRuiSetInt( rui, "a", 1 )

\tthread CockpitDoomedThink( cockpit )
}
string function UpgradeLine( entity player, int index )
{
\t/*if ( index == 1 )
\t{
\t\treturn "one"
\t}*/
\tunreachable
}
var function Scorch_CreateHotstreakBar()
{
\tRuiTrackFloat( file.scorchHotstreakRui, "coreMeterMultiplier", GetLocalViewPlayer(), RUI_TRACK_SCRIPT_NETWORK_VAR, GetNetworkedVariableIndex( "coreMeterModifier" ) )

\treturn file.scorchHotstreakRui
}
entity function CreateCockpitBody( entity cockpit, entity cockpitParent )
{
\tentity cockpitBody = CreateClientSidePropDynamic( cockpitParent.GetOrigin(), Vector( 0, 0, 0 ), bodyModelName )
\treturn cockpitBody
}
function TitanCockpitAnimThink( cockpit, body )
{
\t//if ( body )
\t\t//body.Anim_NonScriptedPlay( "atpov_cockpit_hatch_close_idle" )
}
function Eject( cockpit )
{
\tcockpit.e.body.Anim_NonScriptedPlay( "atpov_cockpit_eject" )
\tcockpit.e.body.Anim_NonScriptedPlay( "atpov_cockpit_eject_nuclear" )
}
""",
    'titan/sh_ion_energy.gnut': 'void function FlashEnergyNeeded_Bar( int neededEnergy )\n{\n}\n',
    'titan/cl_tone_hud.gnut': 'void function A()\n{\n\tRuiSetInt( rui, "a", 1 )\n}\n',
    'client/cl_titan_cockpit_sounds.gnut': 'void function A( entity player )\n{\n\tstring titanName = "vanguard"//GetTitanCharacterName( player )\n}\n',
    'titan/_titan_hotdrop.gnut': 'void function A( entity titan, vector origin, entity player )\n{\n\torigin = ModifyOriginForDrop( origin, a, b, c, d )\n}\n',
    'weapons/cl_smart_ammo.gnut': """void function A( entity player )
{
\t//entity soul = GetSoulFromPlayer( player )
\tRuiSetBool( file.lockon_hud, "northLock", showArrows.forward )
\tif ( false )
\t{
\t}
\t//else if ( StatusEffect_Get( player, eStatusEffect.lockon_detected_titan ) )
\t//{
\t//\tRuiSetInt( rui, "a", 1 )
\t//}
\t//else if ( weapon.GetWeaponPrimaryAmmo() & WEAPONFLAG_AMPED )
\t//{
\t//\tRuiSetInt( rui, "a", 2 )
\t//}
\telse
\t{
\t\tRuiSetInt( rui, "a", 3 )
\t}
}
""",
    'ui/_embedded_text.nut': '\tInitEmbeddedKeyRui( $"ui/key_square_pc.rpak", "KEY_A", "A" )\n',
}
RETAIL_WEAPON = """WeaponData
{
    "hud_icon" "rui/hud/gun"
    "crosshair_scale" "2"
    RUI_CrosshairData
    {
        DefaultArgs { adjustedSpread "weapon_spread" }
        Crosshair_1 { ui "ui/crosshair_plus.rpak" base_spread "0.0" }
    }
}
"""


class HudTests(unittest.TestCase):
    def setUp(self):
        self.folder = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.folder, True)
        self.recipe = recipe()

    def write(self, name, text):
        path = self.folder / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.replace('\n', '\r\n').encode())
        return path

    def game(self):
        for name, text in SCRIPTS.items():
            self.write(f'game/platform/scripts/vscripts/{name}', text)
        for name in ('ui/hudscoreboard.res', 'hudscriptedscheme.res'):
            self.write(f'game/platform/resource/{name}', '"ui/scoreboard_ping.rpak" "ui/other.rpak"\n')
        self.write('game/platform/scripts/aisettings/npc_a.txt', '"ui" "ui/targetinfo_a"\n')
        self.write('game/platform/scripts/aisettings/npc_b.txt', '"ui" "ui/other"\n')
        for name in ('old', 'used'):
            self.write(f'game/platform/scripts/weapons/mp_weapon_{name}.txt', 'WeaponData\n{\n    "hud_icon" "rui/s3"\n    "damage" "7"\n}\n')
            self.write(f'retail/scripts/weapons/mp_weapon_{name}.txt', RETAIL_WEAPON)
        self.write('retail/scripts/weapons/mp_ability_boost.txt', 'WeaponData { "readymessage" "#BOOST_READY" "readyhint" "#NOT_THERE" }')
        self.write('retail/scripts/weapons/mp_titanweapon_base.txt', 'WeaponData { "hud_icon" "rui/hud/gun" "cooldown_type" "ammo" "ammo_clip_size" "4" "ammo_per_shot" "2" "ammo_min_to_fire" "2" }')
        self.write('retail/scripts/weapons/mp_titanweapon_gun.txt', '#base "mp_titanweapon_base.txt"\nWeaponData { "ammo_clip_size" "6" MP_BASE { "cooldown_type" "none" } }')
        self.write('retail/scripts/weapons/mp_titanability_smoke.txt', 'WeaponData { "hud_icon" "rui/hud/gun" }')
        self.write('retail/scripts/players/mp/titan_base.set', 'player { global { "health" "100" "healthPerSegment" "50" "dodgePowerDrain" "50" "hud_follow_icon" "rui/hud/gun" } }')
        self.write(
            'retail/scripts/players/mp/titan_one.set',
            '#base "titan_base.set"\nplayer\n{\n  global\n  {\n    "titanCharacterName" "one"\n    "health" "1" [$sp]\n    "health" "200" [$mp]\n  }\n  mods { a { "healthPerSegment" "9" } }\n}\n')
        self.write('game/platform/resource/localization/base_english.txt', '"lang" { "Language" "english" "Tokens" { "KNOWN" "Known" } }')
        self.write('retail/r2/paks/Win64/ui.rpak', '')
        for stem in ('ui(02)', 'ui(11)', 'common', 'common_mp', 'ui_mp'):
            self.write(f'retail/r2/paks/Win64/{stem}.rpak', '')
        return self.folder / 'game'

    def convert(self, source, output, *, assets, name, **_):
        self.assertEqual(source.name, 'ui(11).rpak')
        (output / 'paks/Win64').mkdir(parents=True)
        (output / 'paks/Win64/widgets.rpak').write_bytes(b'pak')
        for widget in assets:
            for kind, data in (('s3/%s/0', {'argument_descriptors': [{'name': 'a', 'type': 'Int'}]}), ('retail/%s', {'layout': {'width': 10, 'height': 5}})):
                folder = output / 'projects' / (kind % widget)
                folder.mkdir(parents=True)
                (folder / 'control.json').write_text(json.dumps(data))
        return dict(
            widgets=[dict(source_name=w, name=f'{name}_{w}_new', other_names=[]) for w in assets],
            image_aliases={'rui/hud/gun': f'{name}/rui/hud/gun'}, missing_images=[],
        )

    def build(self):
        game, module, output, parts = self.game(), self.recipe, self.folder / 'output', self.folder / 'parts'
        convert = module.rui_hud
        for folder, target in ((BUNDLED, output), (BUNDLED.with_name('tf2-hud-parts'), parts)):
            shutil.copytree(folder / 'payload', target)
        (self.folder / 'work/keys/paks/Win64').mkdir(parents=True)
        retail = self.folder / 'retail'
        folders = {
            name: {p.relative_to(retail).as_posix(): p for p in (retail / name).rglob('*') if p.is_file()}
            for name in ('scripts/weapons/', 'scripts/vscripts/', 'scripts/players/')
        }
        folders['resource/r1_'] = folders['resource/r1_english.txt'] = {'resource/r1_english.txt': self.write('retail/resource/r1_english.txt', '"BOOST_EARNED_DELTA_COMPACT" "%$rui/hud/gun%+%s1"\n"BOOST_READY" "BOOST A"\n')}
        folders['resource/r1_'] = {**folders['resource/r1_'], 'resource/r1_tchinese.txt': self.write('retail/resource/r1_tchinese.txt', '"BOOST_READY" "A"\n')}
        tables = {
            'earn_meter_mp': [
                dict(itemRef='titan', buildingImage='rui/hud/gun', readyImage='rui/hud/gun', nameText='#TITAN'),
                dict(itemRef='boost_a', buildingImage='rui/hud/gun', readyImage='rui/none', nameText='#A'),
            ],
            'burn_meter_rewards': [
                dict(itemRef='boost_a', name='#OTHER', image='rui/card', activationCost='0.7'),
                dict(itemRef='boost_b', name='#B', image='rui/hud/gun', activationCost='0.25'),
            ],
        }
        slots = dict.fromkeys(('primary', 'ordnance', 'special', 'antirodeo', 'coreAbility'), 'mp_titanweapon_gun')
        tables['titan_properties'] = [dict(setFile='titan_one', **slots)]
        # In another order, and with an upgrade of the core meter, which is not one of the numbered ones.
        tables['titan_passives'] = [dict(passive=f'pas_vanguard_{n}', name=f'#GEAR_{n.upper()}', image='rui/hud/gun') for n in ('coremeter', 'core2', 'core1')]
        widgets = ('ammo_counter', 'crosshair_plus', 'minimap_base', 'minimap_object', 'scoreboard_ping', 'targetinfo_a', 'not_the_hud')
        source = types.SimpleNamespace(data={'patch_suffix': r'\((\d+)\)$', 'label': 'Titanfall 2'}, root=retail, package=module.tf2port.Source(None, module.tf2port.load_profile(), 'tf2', retail).package)
        said = []
        with (
            mock.patch.object(module.tf2port, 'Tools'), mock.patch.object(module.tf2port, 'Source', return_value=source),
            mock.patch.object(convert, 'source_folder', lambda tools, source, name, work: folders[name]),
            mock.patch.object(convert, 'atlas_catalog', return_value={'rui/hud/gun': 'x.json'}),
            mock.patch.object(convert, 'face_slots', return_value={}),
            mock.patch.object(convert.rui, 'widget_names', lambda source, assets, name: {w: f'{name}_{w}_00000000' for w in assets}),
            mock.patch.object(convert.rui_text_images, 'installed', return_value=set()),
            mock.patch.object(convert, 'own_images', return_value=[]),
            mock.patch.object(convert, 'key_caps', return_value=([], [], {'key_square_pc': 'ui/mine.rpak'})),
            mock.patch.object(module, 'table', lambda tools, pak, name, work: tables[name]),
            mock.patch.object(module, 'overviews', return_value={'overviews/a': 4096}),
            mock.patch.object(module, 'used_classes', return_value={'mp_weapon_used'}),
            mock.patch.object(convert.rui, 'list_native_widgets', return_value=[{'name': w} for w in widgets]),
            mock.patch.object(convert.rui, 'convert_universal', self.convert),
            mock.patch.object(module.rui_lifetime, 'restarted_sources', return_value=[]),
            mock.patch.object(module.npc_mods, 'port') as port,  # the cockpit model
        ):
            job = types.SimpleNamespace(game=game, sources={'tf2': retail}, output=parts, work=self.folder / 'work', report=said.append)
            convert.convert(job)
            job.output = output
            with self.assertRaisesRegex(ValueError, 'install the TF|2 HUD parts first'):
                module.build(job)
            shutil.copytree(parts, game, dirs_exist_ok=True)
            module.build(job)
            shutil.rmtree(game / convert.FOLDER)
        self.assertFalse(port.call_args.kwargs['types'])  # the HUD loads no NPC types
        self.assertTrue(said)
        self.assertEqual([p.name for p in output.iterdir()], ['mods'])
        return output / 'mods/ResourceTitanfallHUD'

    def test_recipe(self):
        before = {p: p.read_bytes() for p in self.game().rglob('*') if p.is_file()}
        mod = self.build()
        self.assertEqual({p: p.read_bytes() for p in (self.folder / 'game').rglob('*') if p.is_file()}, before)
        # 1 line for all languages: with a line for each file the last language would win.
        self.assertEqual((mod / 'mod.vdf').read_text().count('resource/localization/'), 1)
        self.assertIn('"resource/localization/resource_titanfall_hud_%language%.txt" "1"', (mod / 'mod.vdf').read_text())
        self.assertEqual(len(list((mod / 'resource/localization').iterdir())), 2)
        overrides = mod / 'overrides'
        names = {p.relative_to(overrides).as_posix() for p in overrides.rglob('*') if p.is_file()}
        self.assertEqual(names, {
            *(f'scripts/vscripts/{name}' for name in SCRIPTS if not name.startswith('ui/')),
            'resource/ui/hudscoreboard.res', 'resource/hudscriptedscheme.res', 'scripts/aisettings/npc_a.txt',
            'scripts/weapons/mp_weapon_old.txt',
        })
        for name in names:
            data = (overrides / name).read_bytes()
            self.assertEqual(data.count(b'\n'), data.count(b'\r\n'), name)
        weapon = (overrides / 'scripts/weapons/mp_weapon_old.txt').read_text()
        for part in ('"damage" "7"', 'ui/resource_titanfall_hud_crosshair_plus_new', 'crosshair_scale'):
            self.assertIn(part, weapon)
        self.assertIn('ui/resource_titanfall_hud_targetinfo_a_new', (overrides / 'scripts/aisettings/npc_a.txt').read_text())
        self.assertIn('"ui/other.rpak"', (overrides / 'resource/hudscriptedscheme.res').read_text())
        minimap = (overrides / 'scripts/vscripts/client/cl_minimap.gnut').read_text()
        self.assertIn('case "overviews\\\\a": return nativeScale * 4096.0 / 1024.0', minimap)
        self.assertIn('ResourceTitanfallHUD_SetMinimapScale( rui, mapScale, file.resourceTF2MapImage )', minimap)
        # Only a set-up of this script that sets nothing the widget of Titanfall 2 lacks: not DroneInit, and VaultInit is elsewhere.
        self.assertEqual(re.findall(r'setup == (\w+)', minimap), ['TitanInit'])
        contracts = (mod / 'scripts/vscripts/cl_resource_titanfall_hud_contracts.gnut').read_text()
        self.assertNotIn('not_the_hud', contracts)
        self.assertNotIn('\r', contracts)

    def test_every_script_of_the_mod_is_listed(self):
        scripts = self.build() / 'scripts/vscripts'
        listed = (scripts / 'scripts.rson').read_text()
        for path in scripts.glob('*.gnut'):
            self.assertIn(path.name, listed)

    def test_images_in_program_texts(self):
        from rui_universal_port import text_images

        program = b'\0%i`1%%%%`0%%$rui/hud/marker%%\0' + b'100`1%%`0%$rui/hud/other%\0%s%.0f%%%%\0'
        self.assertEqual(text_images(program), {'rui/hud/marker', 'rui/hud/other'})

    def test_a_picture_picked_in_a_branch_is_named(self):
        """Every picture that any path through a callback asks for is part of the port, not only the one of the last path."""
        from rui_preview_bindings import _named_images

        texts = {0x100: 'bar', 0x200: 'bar_3', 0x300: 'bar_3_bg', 0x400: 'bar_bg', 0x500: 'other table'}
        binary = types.SimpleNamespace(cstring=texts.__getitem__, pe=types.SimpleNamespace(image_base=0))
        rows = [
            ('mov', 'rdi, rcx'), ('mov', 'rbx, r9'), ('cmp', 'eax, 3'), ('jne', '@9'),
            ('lea', 'rdx, $200'), ('jne', '@7'), ('lea', 'rdx, $100'), ('call', 'qword ptr [rdi + {slot}]'),
            ('jmp', '@11'),
            ('lea', 'rdx, $400'), ('jmp', '@12'),
            ('lea', 'rdx, $300'), ('call', 'qword ptr [rdi + {slot}]'), ('mov', 'dword ptr [rbx + 0x228], eax'),
            ('mov', 'rdx, qword ptr [rbx + 0x40]'), ('call', 'qword ptr [rdi + {slot}]'),
            ('lea', 'rdx, $500'), ('call', 'qword ptr [rax + {slot}]'), ('ret', ''),
        ]
        for retail, slot in (True, '0x78'), (False, '0x90'):
            lines = []
            for at, (operation, operands) in enumerate(rows):
                operands = re.sub('@([0-9]+)', lambda m: hex(int(m[1]) * 4), operands.format(slot=slot))
                operands = re.sub('[$]([0-9]+)', lambda m: f'[rip + {hex(int(m[1], 16) - at * 4 - 4)}]', operands)
                lines.append(f'{at * 4:016x}: 90909090  {operation} {operands}')
            named = _named_images('\n'.join(lines), binary, {0x40: 'from the defaults'}, retail)
            self.assertEqual(named, {'bar', 'bar_3', 'bar_3_bg', 'bar_bg', 'from the defaults'})

    def test_the_bar_of_every_titan_brings_its_pictures(self):
        """The Titan's bar has a picture set for 3 and 4 health segments and a doomed one, each picked in a branch."""
        import universal_tf2port as tf2port

        root = tf2port.find_source(tf2port.load_profile(), 'tf2')
        host = rui_universal_port.HOME / 'build/resource_universal.exe'
        if root is None or not host.is_file():
            self.skipTest('needs Titanfall 2 and a built RUT')
        folder = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, folder, True)
        ((_, project),) = rui_universal_port.retail_projects(root / 'r2/paks/Win64/ui.rpak', ['ajax_cockpit_base'], folder, host)
        named = {name.rpartition('rui_')[2] for name in project['preview_bindings']['image_dependencies']}
        wanted = {f'{kind}_bar{count}' for kind in ('health', 'shield', 'doomed') for count in ('', '_3', '_4')}
        self.assertLessEqual(wanted | {'health_bar_bg', 'health_bar_3_bg', 'health_bar_4_bg'}, named)

    def test_earn_data(self):
        text = (self.build() / 'scripts/vscripts/sh_resource_tf2_earn_data.gnut').read_text()
        gun = '$"resource_titanfall_hud/rui/hud/gun"'
        for part in (
            f'Object( "titan", "#TITAN", {gun}, {gun}, 1.0 )', f'Object( "boost_a", "#A", {gun}, $"", 0.7 )',
            f'Object( "boost_b", "#B", {gun}, {gun}, 0.25 )', 'return "%$resource_titanfall_hud/rui/hud/gun%+%s1"',
            'case "#BOOST_READY": return "BOOST A"',
        ):
            self.assertIn(part, text)
        self.assertNotIn('#NOT_THERE', text)

    def test_titan_data(self):
        mod = self.build()
        text = (mod / 'scripts/vscripts/cl_resource_titan_data.gnut').read_text()
        self.assertIn('"one"', text)
        # The slots of a weapon file come from its base file too, the blocks for one mode do not count.
        self.assertRegex(text, r'LoadWeapon\( "mp_titanweapon_gun", \$"[^"]*rui/hud/gun", eWeaponCooldownType\.ammo, 3, 0\.33\d*, 6 \)')
        self.assertIn('file.coreDisplays["mp_titancore_siege_mode"] <- "smart_core"', text)
        self.assertNotIn('COREMETER', text)
        self.assertEqual(
            self.recipe.player_settings({p.relative_to(self.folder / 'retail').as_posix(): p for p in (self.folder / 'retail/scripts/players').rglob('*.set')}, 'titan_one.set'),
            {'titancharactername': 'one', 'health': '200', 'healthpersegment': '50', 'dodgepowerdrain': '50', 'hud_follow_icon': 'rui/hud/gun'})

    def test_a_new_titan_mode_or_class_is_a_row(self):
        said = []
        titans = {'mine': {'core': 'mp_titancore_mine'}, 'plain': {}}
        rows = {'mine': {'coreHint': True, 'upgradePassives': 'pas_mine', 'upgrades': [
            {'step': 1, 'slot': 'OFFHAND_LEFT', 'mods': ['a']}, {'step': 1}, {'step': 2, 'weapon': 'mp_b'}]}, 'absent': {'coreHint': True}}
        passives = [{'passive': f'pas_mine{i}', 'name': f'#M{i}', 'image': ''} for i in (1, 2)]
        self.recipe.add_titan_rows(titans, passives, rows, said.append)
        self.assertEqual(len(said), 2)  # the Titan and the upgrade that are not there are named, the rest stays
        text = self.recipe.hud_scripts.titan_data(titans, {}, {'mp_titancore_mine': 'my_display'}, {})
        self.assertEqual(text.count('titan.coreHint = true'), 1)
        self.assertIn('Upgrade( 1, "#M1", $"", OFFHAND_LEFT, "", ["a"] )', text)
        self.assertIn('Upgrade( 1, "#M2", $"", -1, "", [] )', text)
        self.assertIn('file.coreDisplays["mp_titancore_mine"] <- "my_display"', text)
        titan = dict(itemRef='titan', nameText='', buildingImage='', readyImage='')
        text = self.recipe.hud_scripts.earn_data([titan], [], {}, {}, None, (1, 1), ['my_mode'], {'npc_mine': [0.5, 0.25]})
        self.assertIn('file.modes["my_mode"] <- false', text)
        self.assertIn('file.points["npc_mine"] <- <0.5, 0.25, 0.0>', text)

    def test_the_scripts_name_no_titan_weapon_or_mode(self):
        scripts = BUNDLED / 'payload/mods/ResourceTitanfallHUD/scripts/vscripts'
        data = self.recipe.DATA
        names = {*data['titans'], *data['core_displays'], *data['earn_modes_without_titan'], *data['earn_points']} - {'player', 'npc_titan'}
        names |= {u['weapon'] for row in data['titans'].values() for u in row.get('upgrades', ()) if 'weapon' in u}
        for path in scripts.glob('*.gnut'):
            code = re.sub(r'//.*', '', path.read_text(encoding='utf-8'))
            code = re.sub(r'ResourceTF2EarnData_GetPoints\( "\w+" \)', '', code)
            self.assertEqual(names & set(re.findall(r'"(\w+)"', code)), set(), path.name)

    def test_titan_scripts(self):
        scripts = self.build() / 'overrides/scripts/vscripts'
        cockpit = (scripts / 'client/cl_titan_cockpit.nut').read_text()
        self.assertIn('string titanName = ResourceTitanHUD_GetTitanName( player )', cockpit)
        self.assertIn('return ResourceTitanHUD_GetUpgradeLine( player, index )', cockpit)
        self.assertNotIn('//RuiSetDrawGroup', cockpit)
        self.assertIn('entity cockpitBody = ResourceTitanHUD_CreateCockpitBody( cockpitParent.GetOrigin(), bodyModelName )\n\tif ( !IsValid( cockpitBody ) )\n\t\treturn null\n', cockpit)
        # The model for the body is chosen by these moves, so the cockpit plays no other move on it.
        played = re.findall(r'^\s*(?:cockpit\.e\.)?body\.Anim_NonScriptedPlay\( "(\w+)" \)', cockpit, re.M)
        chooser = (scripts.parents[2] / 'scripts/vscripts/cl_resource_titan_hud.gnut').read_text(encoding='utf-8')
        self.assertEqual(sorted(played), sorted(re.findall(r'"(\w+)"', re.search(r'COCKPIT_BODY_MOVES = \[([^\]]*)\]', chooser)[1])))
        warnings = (scripts / 'weapons/cl_smart_ammo.gnut').read_text()
        self.assertRegex(warnings, r'\telse\n\t\{\n\t\tResourceTitanHUD_ShowOtherWarnings\( player, borderColor \)\n\t\}\n\}')
        for part in ('\telse if ( StatusEffect_Get( player, eStatusEffect.lockon_detected_titan ) )\n\t{\n', '"#THERMITE_WARNING"', '\telse if ( weapon'):
            self.assertIn(part, warnings)

    def elements(self):
        """(the recipe of the HUD elements, its parts, its edits of scripts)"""
        folder = BUNDLED.with_name('hud-elements')
        spec = importlib.util.spec_from_file_location('hud_elements_recipe', folder / 'recipe.py')
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        return (module, json.loads((folder / 'game-parts.json').read_text(encoding='utf-8'))['parts'],
                module.own_edits())

    def test_a_cockpit_without_an_attachment_misses_only_that_screen(self):
        module, _, more = self.elements()
        name = 'client/cl_titan_cockpit.nut'
        cockpit = module.npc_mods.edit_script(SCRIPTS[name], more[name])
        # An attachment that is not there is not read, and the model decides, not the name of the Titan.
        for line in re.findall(r'.*GetAttachment(?:Origin|Angles)\( \w+ \).*', cockpit):
            self.assertRegex(line, r'= (\w+) > 0 \? cockpit\.GetAttachment\w+\( \1 \) : ')
        end = cockpit[:cockpit.index('thread CockpitDoomedThink')]
        for ident, rui in (('lowerScreenAttachId', 'file.cockpitLowerRui'), ('instrument1AttachId', 'instrument1Rui')):
            block = re.search(rf'\tif \( {ident} <= 0 \)\n\t\{{\n(.*?)\n\t\}}', end, re.S)[1]
            self.assertIn(f'TitanCockpitDestroyRui( {rui} )', block)
            self.assertIn('printt(', block)
        self.assertEqual(module.npc_mods.edit_script(cockpit, more[name]), cockpit)

    def test_each_part_of_the_hud_of_the_game_can_be_replaced(self):
        module, parts, more = self.elements()
        changes = module.edits(parts, more)
        for script, rows in module.by_script(parts).items():
            text = module.npc_mods.edit_script('struct\n{\n} file\nvoid function A()\n{\n}\n', [e for e in changes[script] if 'in' not in e])
            first = text.index('\nvoid function ')
            self.assertNotIn('\nglobal ', text[first:], f'{script}: the compiler takes no declaration behind a function')
            self.assertEqual(text.count(f'global function {module.function_of(script)}\n'), 1)
            for name, row in rows.items():
                self.assertIn(f'case "{name}":', text)
                for rui in (*row.get('ruis', ()), *row.get('lists', ())):
                    self.assertIn(f'( {rui} )', text)
        self.assertEqual(module.part_list(parts).count('ResourceHud_AddGamePart('), len(parts))
        # Each part that a HUD asks for is there.
        sets = json.loads((BUNDLED.with_name('tf1-hud') / 'hud.json').read_text(encoding='utf-8'))['sets'].values()
        script = (BUNDLED / 'payload/mods/ResourceTitanfallHUD/scripts/vscripts/cl_resource_titanfall_hud.gnut').read_text(encoding='utf-8')
        asked = {part for row in sets for part in row['replaces']} | set(re.findall(r'"(\w+)"', re.search(r'GAME_PARTS = \[([^\]]*)\]', script)[1]))
        self.assertTrue(asked and asked <= set(parts), asked - set(parts))

    def test_both_mods_change_the_same_scripts_without_a_clash(self):
        import universal_mod_merge as mod_merge

        module, parts, more = self.elements()
        changes = module.edits(parts, more)
        made = self.build() / 'overrides/scripts/vscripts'
        for name in ('client/cl_titan_cockpit.nut', 'client/rui/cl_weapon_status.gnut'):
            ours = module.npc_mods.edit_script(SCRIPTS[name], more[name])
            text, clashes = mod_merge.merge_files(SCRIPTS[name].encode(), [('a', ours.encode()), ('b', (made / name).read_bytes())], False)
            self.assertEqual(clashes, [], name)
            for edit in (e for row in more[name] for e in (row['or'][0] if 'or' in row else [row])):
                for line in edit['text']:
                    self.assertIn(line.encode(), text)

    def test_the_number_of_the_hot_streak_is_asked_from_the_mod_that_registers_it(self):
        import hud_overrides

        module, _, more = self.elements()
        name = 'client/cl_titan_cockpit.nut'
        weapons = next((BUNDLED.with_name('tf2-titan-weapons') / 'payload').rglob('sh_resource_titan_weapons_init.gnut')).read_text(encoding='utf-8')
        number = re.search(r'Offer\( "hotStreakMeter", "(\w+)" \)', weapons)[1]
        basics = next((BUNDLED.with_name('titan-basics') / 'payload').rglob('sh_resource_titan_basics_init.gnut')).read_text(encoding='utf-8')
        self.assertIn(f'RegisterNetworkedVariable( "{number}"', basics)
        made = self.build() / 'overrides/scripts/vscripts'
        for text in (module.npc_mods.edit_script(SCRIPTS[name], more[name]), (made / name).read_text()):
            self.assertNotIn(f'"{number}"', text)  # a game or a selection without that mod has no such number
            self.assertIn('foreach ( var meter in expect array( offers[ "hotStreakMeter" ] ) )', text)
        # A script without this bar: the rest is made, and the part is told by its name.
        without = re.sub(r'var function Scorch_CreateHotstreakBar[\s\S]*?\n}\n', '', SCRIPTS[name])
        edit = hud_overrides.Edit(name, without)
        hud_overrides.titan_cockpit(edit)
        self.assertEqual([part.split(' of this game ')[1] for part in edit.left], ['has no place to ask for the hot streak'])
        self.assertIn('ResourceTitanHUD_OpenCockpit', edit.text)
        self.assertIn('lowerScreenAttachId <= 0', module.npc_mods.edit_script(without, more[name]))

    def test_what_runs_for_the_local_player_starts_again_for_the_next_one(self):
        # The game makes him again after his death, and a thread that ends with the old one does not come back by itself.
        scripts = sorted((BUNDLED / 'payload').rglob('cl_*.gnut'))
        text = '\n'.join(path.read_text(encoding='utf-8') for path in scripts)
        loops = re.findall(r'void function (\w+)\( entity clientPlayer \)\n\{\n    clientPlayer\.EndSignal\( "OnDestroy" \)', text)
        self.assertGreater(len(loops), 3)
        for loop in loops:
            self.assertRegex(text, rf'thread ResourceTitanfallHUD_KeepRunning\( "[^"]+", {loop} \)')
            self.assertNotRegex(text, rf'thread {loop}\(')

    def test_an_argument_can_set_more_than_one_field_of_a_style(self):
        import rui_hud

        options = rui_hud.layout_options({'w': {'iconBlend': {'type': 'Float', 'value': 0.0, 'styles': {'6': ['blend', 'premul']}}}})
        self.assertEqual(options['w']['target_style_arguments'], {6: {'blend': 'iconBlend', 'premul': 'iconBlend'}})
        rows = json.loads((BUNDLED.with_name('tf2-hud-parts') / 'parts.json').read_text(encoding='utf-8'))['script_arguments']
        for widget, arguments in rows.items():
            for name, row in arguments.items():
                if name.endswith('Blend'):
                    self.assertTrue(all(fields == ['blend', 'premul'] for fields in row['styles'].values()), f'{widget}.{name}')

    def test_a_titan_of_another_mod_brings_its_icons_in_its_settings(self):
        scripts = BUNDLED / 'payload/mods/ResourceTitanfallHUD/scripts/vscripts'
        text = (scripts / 'cl_resource_titan_hud.gnut').read_text(encoding='utf-8')
        for field in self.recipe.TITAN_ICONS.values():
            self.assertIn(f'"{field}"', text)

    def test_a_changed_game_file_names_the_operation(self):
        edit = self.recipe.hud_overrides.Edit('a.gnut', 'nothing here')
        with self.assertRaisesRegex(ValueError, 'a.gnut .*route the RUI calls'):
            edit.route_calls()

    def test_shared_icons(self):
        own = {'a': 's3/a', 'b': 's3/b', 'c': 's3/b', 'd': 's3/d'}
        source = {'a': 'tf/a', 'b': 'tf/a', 'c': 'tf/c', 'd': 'tf/none'}
        self.assertEqual(self.recipe.shared_icons(own, source, {'tf/a': 'A', 'tf/c': 'C'}), {'s3/a': 'A'})

    def test_widget_that_ends_itself(self):
        def lines(*code):
            return '\n'.join(f'{i:016x}: 90 {text}' for i, text in enumerate(code))

        self.assertTrue(rui_lifetime.ends_itself(lines('mov rbx, rcx', 'call 0x10', 'mov rax, qword ptr [rbx]', 'call rax')))
        self.assertFalse(rui_lifetime.ends_itself(lines('call 0x10', 'mov rax, qword ptr [rcx]')))
        self.assertFalse(rui_lifetime.ends_itself(lines('mov rax, qword ptr [rcx + 8]')))

    def test_crosshair_follows_base_files(self):
        source = '#base "b.txt"\nWeaponData\n{\n}\n'
        text = rui_crosshair.port_crosshair('WeaponData\n{\n    "damage" "7"\n}\n', source, {}, {'b.txt': RETAIL_WEAPON}.get)
        self.assertIn('RUI_CrosshairData', text)
        self.assertIn('"damage" "7"', text)
        self.assertIsNone(rui_crosshair.port_crosshair('WeaponData\n{\n}\n', 'WeaponData\n{\n}\n', {}))


class ConversionTests(unittest.TestCase):
    def test_a_name_comes_from_the_content(self):
        name = rui_universal_port.private_name('mine', 'ammo_counter', '0x01', 'ab' * 32)
        self.assertRegex(name, '^mine_ammo_counter_[0-9a-f]{8}$')
        self.assertNotEqual(name, rui_universal_port.private_name('mine', 'ammo_counter', '0x01', 'cd' * 32))

    def test_convert_retail_command(self):
        """The command the user runs, on 1 widget of an installed Titanfall 2."""
        import universal_tf2port as tf2port

        root = tf2port.find_source(tf2port.load_profile(), 'tf2')
        if root is None or not (rui_universal_port.HOME / 'build/resource_universal.exe').is_file():
            self.skipTest('needs Titanfall 2 and a built RUT')
        folder = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, folder, True)
        source = sorted((root / 'r2/paks/Win64').glob('ui(*).rpak'))[-1]
        done = subprocess.run(
            [sys.executable, str(ROOT / 'modules/ReInterface/rui/main.py'), 'convert-retail', str(source), '-o', str(folder / 'out'),
             '--asset', 'ammo_counter', '--name', 'mine'], capture_output=True, text=True, errors='replace',
        )
        self.assertEqual(done.returncode, 0, done.stdout[-2000:] + done.stderr[-2000:])
        paks = {p.name for p in (folder / 'out/paks/Win64').iterdir()}
        self.assertLessEqual({'mine_widgets.rpak', 'mine_widgets.dll', 'preload.rson'}, paks)


class DefaultImages(unittest.TestCase):
    def test_default_images_get_the_name_the_port_registers(self):
        """The game looks up the default of an image argument itself: an unknown name draws the picture for errors."""
        import universal_tf2port as tf2port
        from rui_unpack import extract_native, open_native_package

        root = tf2port.find_source(tf2port.load_profile(), 'tf2')
        host = rui_universal_port.HOME / 'build/resource_universal.exe'
        if root is None or not host.is_file():
            self.skipTest('needs Titanfall 2 and a built RUT')
        folder = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, folder, True)
        source = sorted((root / 'r2/paks/Win64').glob('ui(*).rpak'))[-1]
        report = rui_universal_port.convert_universal(source, folder / 'out', assets=['minimap_object', 'minimap_ping'], name='mine')
        self.assertTrue(report['image_aliases'])
        pak = folder / 'out/paks/Win64/mine_widgets.rpak'
        with open_native_package(pak, host) as (package, _):
            for row in report['widgets']:
                _, project = extract_native(package, row['name'])
                found = {a['name']: a['default'] for a in project['argument_descriptors'] if a['type'] == 'Image' and 'default' in a}
                self.assertTrue(found)
                self.assertLessEqual({image for image in found.values() if image}, set(report['image_aliases'].values()), row['source_name'])


if __name__ == '__main__':
    unittest.main()

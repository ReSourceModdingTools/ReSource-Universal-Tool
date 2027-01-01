"""What the HUD changes in the user's own Season 3 files, as named operations.

Each function takes the text of a stock file and returns it with only the HUD's changes, so ReDeploy can merge the
result with the overrides of other mods. An operation whose place is missing stops the build and names itself.
"""

import json
import re

import hud_scripts

VSCRIPTS = 'scripts/vscripts/'
CALL = r'\b(' + '|'.join(hud_scripts.CALLS) + r')\s*\('


class Edit:
    """The text of 1 file while operations change it."""

    def __init__(self, route, text):
        self.route, self.text = route, text

    def _found(self, name, count):
        if not count:
            raise ValueError(f'{self.route} of this game has no place to {name}')

    def replace(self, name, old, new, count=-1):
        self._found(name, self.text.count(old))
        self.text = self.text.replace(old, new, count)

    def sub(self, name, pattern, new):
        self.text, count = re.subn(pattern, new, self.text, flags=re.M)
        self._found(name, count)

    def append(self, text):
        self.text = self.text.rstrip('\n') + '\n\n' + text.strip('\n') + '\n'

    def declare(self, function, before):
        self.replace(f'declare {function}', f'global function {before}', f'global function {function}\nglobal function {before}', 1)

    def enter(self, function, lines):
        """Put lines at the start of a function."""
        body = ''.join(f'\n\t{line}' for line in lines)
        self.sub(f'change {function}', r'^(\w+ function ' + function + r'\s*\([^\n]*\)[^\S\n]*\n\{)', lambda m: m[1] + body)

    def uncomment(self, name, start):
        """Bring back the lines of a branch that Season 3 has as comments: from the line with start to its closing brace."""
        self.sub(
            name, r'^([^\S\n]*)//([^\n]*' + re.escape(start) + r'[^\n]*\n)((?:[^\S\n]*//[^\n]*\n)*?)([^\S\n]*)//\}',
            lambda m: m[1] + m[2] + re.sub(r'(?m)^([^\S\n]*)//', r'\1', m[3]) + m[4] + '}',
        )

    def route_calls(self):
        self.sub('route the RUI calls', CALL, lambda m: f'{hud_scripts.PREFIX}{m[1]}(')


def wrapped(edit):
    edit.route_calls()


# ---------------------------------------------------------------- scoreboard

PANELS = {
    'file.header.gametypeAndMap': 'scoreboard_title_mp', 'file.header.gametypeDesc': 'scoreboard_subtitle_mp',
    'file.header.scoreHeader': 'score_header', 'file.footer': 'scoreboard_footer', 'file.pingText': 'scoreboard_ping',
    'rowElementTable.background': 'scoreboard_row_mp',
}


def scoreboard(edit):
    register = hud_scripts.PREFIX + 'RegisterWidget( Hud_GetRui( %s ), $"ui/%s.rpak" )'
    for panel, widget in PANELS.items():
        edit.sub(
            f'register {panel}', r'^([^\S\n]*)(' + re.escape(panel) + r'\s*(?:=|<-)\s*HudElement\([^\n]*\))$',
            lambda m: f'{m[0]}\n{m[1]}{register % (panel, widget)}',
        )
    for part, widget in (('logo', 'scoreboard_logo'), ('score', 'scoreboard_team_score')):
        edit.sub(
            f'register the team {part}', r'^([^\S\n]*)file\.scoreboardElems\.append\( (file\.teamElems\[[^\n]+?\]\.' + part + r') \)',
            lambda m: f'{m[1]}{register % (m[2], widget)}\n{m[0]}',
        )
    edit.route_calls()


# ---------------------------------------------------------------- score and time


def gamestate(edit):
    edit.route_calls()
    edit.declare('ResourceTitanfallHUD_UpdateGameState', 'ClGameState_GetRui')
    edit.append('''
void function ResourceTitanfallHUD_UpdateGameState()
{
    if ( !ResourceTitanfallHUD_IsEnabled() )
        return
    entity player = GetLocalViewPlayer()
    var rui = ResourceTitanfallHUD_GetDisplayRui( ClGameState_GetRui() )
    if ( !IsValid( player ) || rui == null )
        return
    int friendlyTeam = player.GetTeam()
    int enemyTeam = friendlyTeam == TEAM_IMC ? TEAM_MILITIA : TEAM_IMC
    if ( IsFFAGame() )
        enemyTeam = GetTopCompetitorTeam( friendlyTeam )
    ResourceTitanfallHUD_RuiSetFloat( rui, "leftTeamScore", float( GameRules_GetTeamScore( friendlyTeam ) ) )
    ResourceTitanfallHUD_RuiSetFloat( rui, "rightTeamScore", float( GameRules_GetTeamScore( enemyTeam ) ) )
    ResourceTitanfallHUD_RuiSetInt( rui, "maxTeamScore", maxint( 1, GetScoreLimit_FromPlaylist() ) )
    ResourceTitanfallHUD_RuiSetInt( rui, "maxTeamPlayers", 0 )
    float endTime = GetGameStateRoundEndTime()
    ResourceTitanfallHUD_RuiSetGameTime( rui, "endTime", endTime > Time() ? endTime : RUI_BADGAMETIME )
}
''')


# ---------------------------------------------------------------- minimap


# RegisterMinimapPackage and RegisterDefaultMinimapPackage: the widget of an object and the function that sets it up.
PACKAGE = re.compile(r'^[^\S\n]*Register(?:Default)?MinimapPackage\([^\n]*?\bMINIMAP_OBJECT_RUI\s*,\s*(\w+)', re.M)
SET_CALL = re.compile(r'\b' + hud_scripts.PREFIX + r'Rui(?:Set|Track)\w*\(\s*rui\s*,\s*"(\w+)"')


def object_setups(text, arguments):
    """The set-up functions of map objects for which the widget of Titanfall 2 has every argument.

    Only functions of this file count: those of other scripts set the widget of Season 3 without the HUD.
    """
    found = []
    for name in dict.fromkeys(PACKAGE.findall(text)):
        body = re.search(r'^void function ' + name + r'\s*\([^\n]*\)[^\S\n]*\n\{\n(.*?)^\}', text, re.M | re.S)
        if body and set(SET_CALL.findall(re.sub(r'//[^\n]*', '', body[1]))) <= set(arguments):
            found.append(name)
    return found


def minimap(edit, overviews, widget, objects):
    """overviews {image: width of its texture}, widget and objects: the map-object widget of Titanfall 2 and its arguments."""
    edit.route_calls()
    setups = object_setups(edit.text, objects)
    if setups:
        edit.enter('CreateMinimapRuiForEnt', ['minimapAsset = ResourceTitanfallHUD_ObjectWidget( ent, minimapAsset )'])
        edit.append('''
// Without an image from a script a Titan shows the one of its widget, and Season 3 no longer has that picture.
asset function ResourceTitanfallHUD_ObjectWidget( entity ent, asset source )
{
    if ( source != MINIMAP_OBJECT_RUI || !ResourceTitanfallHUD_IsEnabled() )
        return source
    void functionref( entity, var ) setup = minimapAssetMap[ expect string( ent.GetNetworkedClassName() ) ][ ent.Minimap_GetCustomState() ].initFunction
''' + ''.join(f'    if ( setup == {name} )\n        return $"ui/{widget}.rpak"\n' for name in setups) + '''    return source
}
''')
    # The circular base of Titanfall 2 holds its own frame.
    edit.replace('show the minimap', 'InitHUDRui( rui, true )', 'InitHUDRui( rui, true )\n\tResourceTitanfallHUD_RuiSetVisible( rui, true )')
    edit.declare('ResourceTitanfallHUD_UpdateMinimap', 'ClMinimap_Init')
    edit.replace(
        'keep the overview of the map', 'var minimap_base',
        'var resourceTF2MinimapTopology\n\tasset resourceTF2MapImage = $""\n\tfloat resourceTF2MapScale = 0.0\n\tvar minimap_base', 1,
    )
    edit.enter('ClMinimap_Init', ['AddClientCallback_OnResolutionChanged( ResourceTitanfallHUD_UpdateMinimapTopology )'])
    edit.replace(
        'place the minimap', 'var rui = ResourceTitanfallHUD_RuiCreate( ruiAsset, clGlobal.topoFullscreenHudPermanent, GetHudDrawGroup(), sortKey )',
        '''var topology = clGlobal.topoFullscreenHudPermanent
    int drawGroup = GetHudDrawGroup()
    if ( ResourceTitanfallHUD_IsEnabled() && ResourceTitanfallHUD_MapWidget( ruiAsset ) != ruiAsset )
    {
        ResourceTitanfallHUD_UpdateMinimapTopology()
        topology = file.resourceTF2MinimapTopology
        drawGroup = RUI_DRAW_COCKPIT
    }
    var rui = ResourceTitanfallHUD_RuiCreate( ruiAsset, topology, drawGroup, sortKey )''', 1,
    )
    edit.replace(
        'read the overview', 'float mapScale = Minimap_GetFloatForKey( "scale" )',
        'float mapScale = Minimap_GetFloatForKey( "scale" )\n\tfile.resourceTF2MapImage = mapImage\n\tfile.resourceTF2MapScale = mapScale',
    )
    edit.enter('UpdateImageAndScaleOnMinimapRUI', ['file.resourceTF2MapImage = image', 'file.resourceTF2MapScale = scale'])
    edit.sub(
        'scale the overview', r'ResourceTitanfallHUD_RuiSetFloat\(\s*([^,\n]+),\s*"mapScale",\s*([^\n]+?)\s*\)',
        r'ResourceTitanfallHUD_SetMinimapScale( \1, \2, file.resourceTF2MapImage )',
    )
    edit.sub(
        'zoom the minimap',
        r'ResourceTitanfallHUD_RuiTrackFloat\(\s*([^,\n]+),\s*"minimapZoomScale",\s*([^,\n]+),\s*RUI_TRACK_MINIMAP_ZOOM_SCALE\s*\)',
        r'ResourceTitanfallHUD_TrackMinimapZoom( \1, \2 )',
    )
    # Overview files write their image with either slash.
    cases = [
        f'        case {json.dumps(spelling)}: return nativeScale * {width}.0 / 1024.0'
        for image, width in sorted(overviews.items())
        for spelling in dict.fromkeys([image.replace('\\', '/'), image.replace('/', '\\')])
    ]
    edit.append('''
void function ResourceTitanfallHUD_UpdateMinimapTopology()
{
    if ( ResourceTitanfallHUD_IsEnabled() )
        file.resourceTF2MinimapTopology = ResourceTitanfallHUD_GetRetailHudTopology()
}

void function ResourceTitanfallHUD_UpdateMinimap()
{
    if ( !ResourceTitanfallHUD_IsEnabled() )
        return
    entity player = GetLocalViewPlayer()
    if ( file.minimap_base != null )
    {
        var display = ResourceTitanfallHUD_GetDisplayRui( file.minimap_base )
        if ( display != file.minimap_base )
        {
            RuiSetImage( display, "mapImage", file.resourceTF2MapImage )
            RuiSetFloat3( display, "mapCorner", <Minimap_GetFloatForKey( "pos_x" ), Minimap_GetFloatForKey( "pos_y" ), 0> )
            RuiSetFloat( display, "mapScale", ResourceTitanfallHUD_OverviewScale( file.resourceTF2MapImage, file.resourceTF2MapScale ) )
            RuiSetFloat( display, "displayDist", file.threatMaxDist )
            RuiSetFloat( display, "minimapZoomScale", file.minimapZoomScale )
            RuiSetFloat( display, "minimapSizeScale", file.minimapSizeScale )
        }
    }
    bool hasOverview = file.resourceTF2MapImage != $"" && file.resourceTF2MapScale > 0.0 && !file.minimapDoBlankBackground
    bool visible = hasOverview && file.minimapEnabled && IsValid( player ) && IsAlive( player )
    if ( file.minimap_base != null )
        ResourceTitanfallHUD_RuiSetVisible( file.minimap_base, visible )
    if ( file.minimap_frame != null )
        ResourceTitanfallHUD_RuiSetVisible( file.minimap_frame, false )
    if ( file.minimap_you != null )
        ResourceTitanfallHUD_RuiSetVisible( file.minimap_you, visible )
    if ( file.minimap_coords != null )
        ResourceTitanfallHUD_RuiSetVisible( file.minimap_coords, visible )
    if ( file.minimap_jammed_layer != null )
        ResourceTitanfallHUD_RuiSetVisible( file.minimap_jammed_layer, visible )
    foreach ( rui in file.minimapOtherRuis )
        ResourceTitanfallHUD_RuiSetVisible( rui, visible )
}

// The minimap of Titanfall 2 takes its scale for a texture of 1024 pixels, an overview of Season 3 per pixel of its own texture.
float function ResourceTitanfallHUD_OverviewScale( asset image, float nativeScale )
{
    switch ( string( image ) )
    {
''' + '\n'.join(cases) + '''
    }
    return nativeScale
}

void function ResourceTitanfallHUD_SetMinimapScale( var rui, float nativeScale, asset image )
{
    var display = ResourceTitanfallHUD_GetDisplayRui( rui )
    if ( display != rui )
    {
        // The hidden widget of Season 3 keeps its own scale.
        RuiSetFloat( rui, "mapScale", nativeScale )
        ResourceTitanfallHUD_RuiSetFloat( display, "mapScale", ResourceTitanfallHUD_OverviewScale( image, nativeScale ) )
    }
    else
        ResourceTitanfallHUD_RuiSetFloat( rui, "mapScale", nativeScale )
}

void function ResourceTitanfallHUD_TrackMinimapZoom( var rui, entity player )
{
    var display = ResourceTitanfallHUD_GetDisplayRui( rui )
    if ( !ResourceTitanfallHUD_IsConverted( display ) )
    {
        ResourceTitanfallHUD_RuiTrackFloat( rui, "minimapZoomScale", player, RUI_TRACK_MINIMAP_ZOOM_SCALE )
        return
    }
    if ( display != rui )
        RuiTrackFloat( rui, "minimapZoomScale", player, RUI_TRACK_MINIMAP_ZOOM_SCALE )
    if ( ResourceTitanfallHUD_AllowArgument( display, "minimapZoomScale", "Float" ) )
        RuiSetFloat( display, "minimapZoomScale", file.minimapZoomScale )
}
''')


# ---------------------------------------------------------------- the Season 3 widgets the HUD stands in for


def survival(edit):
    off = ['if ( ResourceTitanfallHUD_IsEnabled() )', '\treturn']
    for function in ('TryCycleOrdnance', 'OrdnanceMenu_Down'):
        edit.enter(function, off)
    for function in ('HealthkitWheelToggleEnabled', 'HealthkitWheelUseOnRelease', 'HealthkitUseOnHold'):
        edit.enter(function, [off[0], '\treturn false'])
    edit.declare('ResourceTitanfallHudAux_HideSurvival', 'HealthkitWheelToggleEnabled')
    edit.append('''
void function ResourceTitanfallHudAux_HideSurvival()
{
    if ( !ResourceTitanfallHUD_IsEnabled() )
        return
    if ( file.pilotRui != null )
        RuiSetVisible( file.pilotRui, false )
    if ( file.dpadMenuRui != null )
        RuiSetVisible( file.dpadMenuRui, false )
    if ( file.compassRui != null )
        RuiSetVisible( file.compassRui, false )
    ResourceTitanfallHUD_HideStockAmmoHint()
    ResourceTitanfallHUD_UpdateGameState()
    ResourceTitanfallHUD_UpdateSpectator()
}
''')


def weapon_status(edit):
    edit.declare('ResourceTitanfallHUD_HideStockAmmoHint', 'ClWeaponStatus_Init')
    edit.replace(
        'hide the ammo hint', 'file.ammo_status_hint = rui',
        'file.ammo_status_hint = rui\n\t\tif ( ResourceTitanfallHUD_IsEnabled() )\n\t\t\tRuiSetVisible( rui, false )', 1,
    )
    edit.enter('AmmoStatusHint_OnCommsMenu', [
        'if ( ResourceTitanfallHUD_IsEnabled() )', '{', '\tResourceTitanfallHUD_HideStockAmmoHint()', '\treturn', '}',
    ])
    # The tracker reports an unlimited weapon (-1) as 65535 shots.
    edit.sub(
        'count the shots of a limited weapon', r'^([^\S\n]*)(RuiTrackFloat\( rui, "lifetimeShots", weapon, RUI_TRACK_WEAPON_LIFETIME_SHOTS \))$',
        r'\1if ( IsValid( weapon ) && weapon.GetWeaponSettingInt( eWeaponVar.lifetime_shots_default ) > 0 )' '\n'
        r'\1\t\2' '\n' r'\1else' '\n' r'\1\tRuiSetFloat( rui, "lifetimeShots", -1.0 )',
    )
    edit.append('''
void function ResourceTitanfallHUD_HideStockAmmoHint()
{
    if ( file.ammo_status_hint != null && ResourceTitanfallHUD_IsEnabled() )
        RuiSetVisible( file.ammo_status_hint, false )
}
''')


# ---------------------------------------------------------------- the cockpit of a Titan

# Season 3 still has the cockpit script of Titanfall 2, but with a fixed name for every Titan and without the parts that
# read a Titan loadout. These operations bring back what Titanfall 2 does.
TITAN_NAME = r'string titanName = "[^"\n]*"//GetTitanCharacterName\( player \)'


# The screens that sit at an attachment of the cockpit: the variable with the attachment, its place in the view and the widget.
COCKPIT_SCREENS = (
    ('lowerScreenAttachId', 'clGlobal.topoTitanCockpitLowerHud', 'file.cockpitLowerRui'),
    ('instrument1AttachId', 'clGlobal.topoTitanCockpitInstrument1', 'instrument1Rui'),
)


def cockpit_screens(edit):
    """A cockpit model without the attachment of a screen has all the others. LookupAttachment gives 0 for one that is not there."""
    for ident, place, widget in COCKPIT_SCREENS:
        there = f'if ( {ident} > 0 )'
        edit.sub(f'find {ident}', rf'^(\s*vector \w+ = )(cockpit\.GetAttachment(?:Origin|Angles)\( {ident} \))$', rf'\1{ident} > 0 ? \2 : <0, 0, 0>')
        edit.sub(f'place {widget}', rf'^([^\S\n]*)(RuiTopology_UpdatePos\( {re.escape(place)}, [^\n]*)$', rf'\1{there}\n\1\t\2')

        def create(found):
            return ''.join(f'{found[1]}{line}\n' for line in (there, '{', *(f'\t{line.strip()}' for line in found[0].splitlines()), '}'))

        name = re.escape(widget)
        edit.sub(f'create {widget}', rf'^([^\S\n]*)(?:var )?{name} = Create\w+\( [^\n]*\n(?:\1RuiTrack\w+\( {name}, [^\n]*\n)*', create)
    edit.sub('count the dashes of the lower screen', r'^([^\S\n]*)(RuiSetInt\( file\.cockpitLowerRui, "numDashSegments", [^\n]*)$',
             r'\1if ( lowerScreenAttachId > 0 )\n\1\t\2')


def titan_cockpit(edit):
    cockpit_screens(edit)
    edit.sub('name the Titan', TITAN_NAME, 'string titanName = ResourceTitanHUD_GetTitanName( player )')
    edit.replace(
        'hide the second screen', '//RuiSetDrawGroup( file.cockpitAdditionalRui, RUI_DRAW_NONE )', 'RuiSetVisible( file.cockpitAdditionalRui, false )')
    edit.replace(
        'show the second screen', '//RuiSetDrawGroup( file.cockpitAdditionalRui, RUI_DRAW_COCKPIT )', 'RuiSetVisible( file.cockpitAdditionalRui, ResourceTitanHUD_IsShown() )')
    edit.replace(
        'hide the cockpit', '//RuiSetDrawGroup( tcRUI.rui, isVisible ? tcRUI.drawGroup : RUI_DRAW_NONE )', 'RuiSetVisible( tcRUI.rui, isVisible && ResourceTitanHUD_IsShown() )')
    edit.sub('name the class of the Titan', r'string titanClass = "[^"\n]*"//titanLoadout\.titanClass', 'string titanClass = ResourceTitanHUD_GetTitanName( GetLocalClientPlayer() )')
    # The list of the Titans says who has a hint for the core.
    edit.sub(
        'create the core hint', r'^([^\S\n]*)(file\.coreHintRui = CreateTitanCockpitRui\( [^\n]* \))$',
        r'\1if ( ResourceTitanHUD_HasCoreHint( player ) )' '\n' r'\1{' '\n' r'\1\t\2' '\n' r'\1\tif ( IsValid( player.GetTitanSoul() ) )' '\n'
        r'\1\t\tLinkCoreHint( player.GetTitanSoul() )' '\n' r'\1}',
    )
    edit.sub(
        'name the upgrades', r'^([^\S\n]*)/\*if \( index == 1 \)$[\s\S]*?^[^\S\n]*\}\*/\s*unreachable$',
        r'\1return ResourceTitanHUD_GetUpgradeLine( player, index )',
    )
    # Season 3 has the arms of a Legend here, which have none of the moves that the cockpit plays on them.
    edit.sub(
        'give the cockpit the arms of a Pilot',
        r'^([^\S\n]*)entity cockpitBody = CreateClientSidePropDynamic\( (cockpitParent\.GetOrigin\(\)), [^\n]*, bodyModelName \)$',
        r'\1entity cockpitBody = ResourceTitanHUD_CreateCockpitBody( \2, bodyModelName )' '\n' r'\1if ( !IsValid( cockpitBody ) )' '\n' r'\1\treturn null',
    )
    edit.sub(
        'close the hatch with the arms', r'^([^\S\n]*)//if \( body \)\n[^\S\n]*//(body\.Anim_NonScriptedPlay\( [^\n]* \))$',
        r'\1if ( IsValid( body ) )' '\n' r'\1\t\2',
    )
    edit.declare('ResourceTitanHUD_OpenCockpit', 'ClTitanCockpit_Init')
    edit.declare('ResourceTitanHUD_GetCockpitScreens', 'ClTitanCockpit_Init')
    edit.declare('ResourceTitanHUD_SetCockpitState', 'ClTitanCockpit_Init')
    edit.append('''
// Shows the screens for a cockpit model, without a player in a Titan.
void function ResourceTitanHUD_OpenCockpit( entity cockpit )
{
	ShowRUIHUD( cockpit )
}

// Front, second, lower, core hint. One that is not there is null.
array<var> function ResourceTitanHUD_GetCockpitScreens()
{
	return [ file.cockpitRui, file.cockpitAdditionalRui, file.cockpitLowerRui, file.coreHintRui ]
}

void function ResourceTitanHUD_SetCockpitState( bool doomed, bool ejecting )
{
	SetCockpitUIDoomedState( doomed )
	SetCockpitUIEjectingState( ejecting )
}
''')
    edit.route_calls()


def titan_energy(edit):
    edit.enter('FlashEnergyNeeded_Bar', ['ResourceTitanHUD_FlashEnergyNeeded( neededEnergy )'])


def cockpit_sounds(edit):
    """The engine of the Titan the player is in. A Titan whose sound this game does not have keeps the one Season 3 plays for all."""
    edit.sub(
        'play the engine of the own Titan', r'^([^\S\n]*)string titanName = ("\w+")//GetTitanCharacterName\( player \)$',
        lambda m: f'{m[1]}string titanName = ResourceTitanHUD_GetTitanName( player )\n'
        f'{m[1]}if ( !DoesAliasExist( "titan_" + titanName + "_int_engine" ) )\n{m[1]}\ttitanName = {m[2]}',
    )


def titanfall(edit):
    """The server tells the owner of a falling Titan where and when it lands. A Titan that comes without a player has its owner itself."""
    edit.sub(
        'tell the owner of the landing', r'^([^\S\n]*)origin = ModifyOriginForDrop\( origin, [^\n]*$',
        lambda m: m[0] + ''.join(f'\n{m[1]}{line}' for line in (
            'entity landingOwner = IsValid( player ) ? player : titan.GetBossPlayer()',
            'if ( IsValid( landingOwner ) )',
            '\tRemote_CallFunction_NonReplay( landingOwner, "ServerCallback_ResourceTitanHUD_Titanfall", origin, int( ( Time() + impactTime ) * 1000.0 ) )',
        )),
    )


def warnings(edit):
    edit.replace('find the soul', '//entity soul = GetSoulFromPlayer( player )', 'entity soul = GetSoulFromPlayer( player )')
    edit.uncomment('warn of a lock on the Titan', 'eStatusEffect.lockon_detected_titan')
    edit.sub(
        'warn of fire', r'^([^\S\n]*)(//else if \( [^\n]*WEAPONFLAG_AMPED)',
        lambda m: ''.join(m[1] + line + '\n' for line in (
            'else if ( ResourceTitanHUD_HasStatusEffect( player, "thermite" ) )', '{',
            '\tRuiSetString( file.lockon_hud, "lockMessage", "#THERMITE_WARNING" )',
            '\tRuiSetGameTime( file.lockon_hud, "lockEndTime", RUI_BADGAMETIME )',
            '\tRuiSetBool( file.lockon_hud, "isVisible", true )',
            *(f'\tRuiSetBool( file.lockon_hud, "{side}Lock", false )' for side in ('north', 'south', 'west', 'east')), '}',
        )) + m[0],
    )
    edit.uncomment('tell of an amped weapon', 'WEAPONFLAG_AMPED')
    # The compiler of Season 3 takes 32 scopes in each other, and every else is one more. So the rest of the chain has its own function.
    rest = []
    edit.sub(
        'give the chain of warnings a second function', r'^([^\S\n]*)else (if \( ResourceTitanHUD_HasStatusEffect[\s\S]*?^\1else\n\1\{\n[\s\S]*?^\1\}\n)',
        lambda m: rest.append(m[2]) or f'{m[1]}else\n{m[1]}{{\n{m[1]}\tResourceTitanHUD_ShowOtherWarnings( player, borderColor )\n{m[1]}}}\n',
    )
    # A call of the game takes a value of a table as it is, a function of a script needs its type.
    edit.sub('give the arrows a type', r'(RuiSetBool\( file\.lockon_hud, "\w+Lock", )(showArrows\.\w+)( \))', r'\1expect bool( \2 )\3')
    edit.append('\nvoid function ResourceTitanHUD_ShowOtherWarnings( entity player, vector borderColor )\n{\n\t\t' + rest[0] + '}\n')
    edit.route_calls()


# ---------------------------------------------------------------- widgets named by layouts and NPC settings


def named_widgets(edit, routes):
    """routes {name: new name}. Names of the file that are not in routes stay."""
    names = '|'.join(map(re.escape, routes))
    edit.sub('name the widgets', f'"({names})"', lambda m: f'"{routes[m[1]]}"')


def scripts(overviews, widget, objects):
    """{route below platform: operation} of the scripts the HUD changes. overviews, widget and objects as in minimap()."""
    return {
        VSCRIPTS + 'client/cl_minimap.gnut': lambda edit: minimap(edit, overviews, widget, objects),
        VSCRIPTS + 'client/cl_gamestate.gnut': gamestate,
        VSCRIPTS + 'client/cl_obituary.gnut': wrapped,
        VSCRIPTS + 'client/cl_damage_indicator.gnut': wrapped,
        VSCRIPTS + 'client/rui/cl_hud.gnut': wrapped,
        VSCRIPTS + 'client/cl_scoreboard_mp.nut': scoreboard,
        VSCRIPTS + 'gamemodes/survival/cl_gamemode_survival.nut': survival,
        VSCRIPTS + 'client/rui/cl_weapon_status.gnut': weapon_status,
        VSCRIPTS + 'client/cl_titan_cockpit.nut': titan_cockpit,
        VSCRIPTS + 'titan/sh_ion_energy.gnut': titan_energy,
        VSCRIPTS + 'client/cl_titan_cockpit_sounds.gnut': cockpit_sounds,
        VSCRIPTS + 'titan/cl_tone_hud.gnut': wrapped,
        VSCRIPTS + 'titan/_titan_hotdrop.gnut': titanfall,
        VSCRIPTS + 'weapons/cl_smart_ammo.gnut': warnings,
    }


LAYOUTS = ('resource/ui/hudscoreboard.res', 'resource/hudscriptedscheme.res')

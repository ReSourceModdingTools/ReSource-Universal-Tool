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


def minimap(edit, overviews):
    """overviews {image: width of its texture}."""
    edit.route_calls()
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
    if ( display == rui )
    {
        ResourceTitanfallHUD_RuiTrackFloat( rui, "minimapZoomScale", player, RUI_TRACK_MINIMAP_ZOOM_SCALE )
        return
    }
    RuiTrackFloat( rui, "minimapZoomScale", player, RUI_TRACK_MINIMAP_ZOOM_SCALE )
    if ( ResourceTitanfallHUD_AllowArgument( display, "minimapZoomScale", "Float" ) )
        RuiSetFloat( display, "minimapZoomScale", file.minimapZoomScale )
}
''')


# ---------------------------------------------------------------- the Season 3 widgets the HUD stands in for


def survival(edit):
    off = ['if ( ResourceTitanfallHUD_IsEnabled() )', '\treturn']
    for function in ('TryCycleOrdnance', 'HealthkitButton_Down', 'OrdnanceMenu_Down'):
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


# ---------------------------------------------------------------- widgets named by layouts and NPC settings


def named_widgets(edit, routes):
    """routes {name: new name}. Names of the file that are not in routes stay."""
    names = '|'.join(map(re.escape, routes))
    edit.sub('name the widgets', f'"({names})"', lambda m: f'"{routes[m[1]]}"')


def scripts(overviews):
    """{route below platform: operation} of the scripts the HUD changes."""
    return {
        VSCRIPTS + 'client/cl_minimap.gnut': lambda edit: minimap(edit, overviews),
        VSCRIPTS + 'client/cl_gamestate.gnut': gamestate,
        VSCRIPTS + 'client/cl_obituary.gnut': wrapped,
        VSCRIPTS + 'client/cl_damage_indicator.gnut': wrapped,
        VSCRIPTS + 'client/rui/cl_hud.gnut': wrapped,
        VSCRIPTS + 'client/cl_scoreboard_mp.nut': scoreboard,
        VSCRIPTS + 'gamemodes/survival/cl_gamemode_survival.nut': survival,
        VSCRIPTS + 'client/rui/cl_weapon_status.gnut': weapon_status,
    }


LAYOUTS = ('resource/ui/hudscoreboard.res', 'resource/hudscriptedscheme.res')

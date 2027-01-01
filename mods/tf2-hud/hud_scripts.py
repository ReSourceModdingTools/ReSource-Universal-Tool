"""The client scripts of the HUD that depend on what was converted: routes, argument types, images and key caps."""

import json
import re

PREFIX = 'ResourceTitanfallHUD_'
# Season 3 widgets without a Titanfall 2 widget of the same name. Season 3 sets more on the icon of a map object
# than Titanfall 2 has: hud_overrides.minimap picks the objects that can have the widget of Titanfall 2.
ALIASES = {
    'gamestate_info_survival': 'gamestate_info',
    'gamestate_info_shadow_squad': 'gamestate_info',
    'gamestate_info_winter_express': 'gamestate_info',
    'minimap_square_base': 'minimap_base',
    'minimap_square_you': 'minimap_you',
    'minimap_square_player': 'minimap_player',
    'minimap_square_obj_area': 'minimap_obj_area',
    'minimap_square_jammer_layer': 'minimap_jammer_layer',
    'minimap_square_ring_pulse': 'minimap_ping',
    'player_hit_indicator': 'hit_indicator',
}
COCKPIT_HELPERS = ['CreateCockpitRui', 'CreateCockpitPostFXRui', 'CreatePermanentCockpitRui', 'CreatePermanentCockpitPostFXRui']
CREATE_HELPERS = COCKPIT_HELPERS[:2] + [
    'CreateFullscreenRui', 'CreateFullscreenPostFXRui', 'CreateTransientFullscreenRui', 'CreateTransientCockpitRui',
] + COCKPIT_HELPERS[2:]
# The cockpit of a Titan has screens of its own. {helper: the sort key it has without one}.
TITAN_HELPERS = {
    'CreateTitanCockpitRui': 0, 'CreateTitanCockpitLowerRui': -1, 'CreateTitanCockpitInstrument1Rui': -1, 'CreateFixedTitanCockpitRui': 0,
}
TITAN_SCREENS = ('topoTitanCockpitHud', 'topoTitanCockpitLowerHud', 'topoTitanCockpitInstrument1')
SET_TYPES = {
    'Bool': 'bool', 'Int': 'int', 'Float': 'float', 'Float2': 'vector', 'Float3': 'vector', 'GameTime': 'float',
    'Image': 'asset', 'Asset': 'asset', 'String': 'string',
}
TRACK_TYPES = ['Bool', 'Int', 'Float', 'Float2', 'Float3', 'String', 'GameTime', 'Image']
# Every RUI call of a script that has a wrapper in the contracts script.
CALLS = [
    'RuiCreate', 'RuiDestroy', 'RuiDestroyIfAlive', 'RuiSetVisible', 'RuiSetColorAlpha', *CREATE_HELPERS, *TITAN_HELPERS,
    *('RuiSet' + x for x in SET_TYPES), *('RuiTrack' + x for x in TRACK_TYPES),
]
quote = json.dumps


def pak(widget):
    return f'ui/{widget}.rpak'


def replacements(widgets):
    """{Season 3 route: converted Titanfall 2 widget}."""
    return {**{pak(own): new for own, new in ALIASES.items() if new in widgets}, **{pak(name): name for name in widgets}}


def contracts(widgets, arguments, sizes, restarted, own):
    """widgets {Titanfall 2 name: [converted name, other names]}, arguments {name: {argument: type}}, sizes {name: (width, height)},
    restarted: the routes of rui_lifetime.restarted_sources, own: the routes of the widgets that this Season 3 has."""
    routes = {name: pak(names[0]) for name, names in widgets.items()}
    names = [PREFIX + x for x in ('MapWidget', 'RegisterWidget', 'AllowArgument', 'IsConverted', 'ShowGameRui', *CALLS, 'GetDisplayRui', 'ApplyRetailResolution')]
    lines = ['global function ' + name for name in names]
    # A rebuild finds these names here and keeps them, so a mod made with one of them stays right.
    lines += ['', *(f'// also {pak(other)}' for each in sorted(widgets) for other in widgets[each][1:])]
    lines += [
        '', 'struct DisplayRestart', '{', '    asset source', '    var functionref() create', '    float startedAt', '}', '',
        'struct', '{', '    table<var, asset> widgets', '    table<var, var> mirrors', '    table<var, DisplayRestart> restarts', '    table<var, bool> replaced', '} file', '',
        'asset function ResourceTitanfallHUD_MapWidget( asset source )', '{',
        '    if ( !ResourceTitanfallHUD_IsEnabled() )', '        return source', '    switch ( source )', '    {',
    ]
    lines += [f'        case ${quote(source)}: return ${quote(routes[name])}' for source, name in sorted(replacements(widgets).items())]
    lines += [
        '    }', '    return source', '}', '',
        'void function ResourceTitanfallHUD_RegisterWidget( var rui, asset source )', '{',
        '    asset route = ResourceTitanfallHUD_MapWidget( source )', '    switch ( route )', '    {',
    ]
    lines += [f'        case ${quote(route)}: file.widgets[rui] <- ${quote(pak(name))}; return' for name, route in sorted(routes.items())]
    lines += [
        '    }', '    if ( source == $"ui/minimap_square_frame.rpak" && ResourceTitanfallHUD_IsEnabled() )',
        '        file.widgets[rui] <- source', '}', '',
        'bool function ResourceTitanfallHUD_IsConverted( var rui )', '{',
        '    return rui in file.widgets && file.widgets[rui] != $"ui/minimap_square_frame.rpak"', '}', '',
        'bool function ResourceTitanfallHUD_AllowArgument( var rui, string name, string expectedType )', '{',
        '    if ( !(rui in file.widgets) )', '        return true', '    switch ( file.widgets[rui] )', '    {',
    ]
    for name in sorted(widgets):
        groups = {}
        for argument, kind in arguments[name].items():
            groups.setdefault(kind, []).append(argument)
        conditions = []
        for kind, members in sorted(groups.items()):
            kinds = ('Image', 'Asset') if kind in ('Image', 'Asset') else (kind,)
            types = ' || '.join('expectedType == ' + quote(k) for k in kinds)
            conditions.append(f'( ({types}) && ({" || ".join("name == " + quote(m) for m in sorted(members))}) )')
        lines += [f'        case ${quote(pak(name))}:', '            return ' + (' || '.join(conditions) or 'false')]
    lines += ['    }', '    return true', '}', '']
    lines += _resolutions(routes, sizes)
    lines += _originals(sorted(replacements(widgets).keys() - own))
    lines += _wrappers(restarted)
    return '\n'.join(lines)


def _resolutions(routes, sizes):
    groups = {}
    for name, size in sizes.items():
        groups.setdefault(tuple(map(float, size)), []).append(routes[name])
    lines = ['void function ResourceTitanfallHUD_ApplyRetailResolution( var rui, asset route )', '{', '    switch ( route )', '    {']
    for (width, height), assets in sorted(groups.items()):
        lines += [f'        case ${quote(route)}:' for route in sorted(assets)]
        lines += [f'            RuiSetResolution( rui, {width!r}, {height!r} )', '            return']
    return lines + ['    }', '}', '']


def _originals(missing):
    # Season 3 scripts still name widgets that the game no longer has. Those only have a display.
    lines = ['bool function HasOriginal( asset source )', '{']
    if missing:
        lines += ['    switch ( source )', '    {', *(f'        case ${quote(source)}:' for source in missing), '            return false', '    }']
    return [*lines, '    return true', '}', '']


def _wrappers(restarted):
    # A restarted source is held and updated for good by its script, but the
    # widget shown for it ends itself after its animation. Its display is
    # therefore good only for the update that started it.
    lines = ['bool function RestartsDisplay( asset source )', '{', '    switch ( source )', '    {']
    lines += ['        case $"' + source + '":' for source in restarted]
    if restarted:
        lines += ['            return true']
    lines += [
        '    }', '    return false', '}', '',
        'var function LiveDisplay( var rui )', '{',
        '    if ( !( rui in file.restarts ) )', '        return file.mirrors[rui]',
        '    DisplayRestart restart = file.restarts[rui]',
        '    if ( restart.startedAt == Time() )', '        return file.mirrors[rui]',
        '    var ended = file.mirrors[rui]',
        '    if ( ended in file.widgets )', '        delete file.widgets[ended]',
        '    RuiDestroyIfAlive( ended )',
        '    var display = restart.create()',
        '    ResourceTitanfallHUD_ApplyRetailResolution( display, ResourceTitanfallHUD_MapWidget( restart.source ) )',
        '    ResourceTitanfallHUD_RegisterWidget( display, restart.source )',
        '    file.mirrors[rui] = display', '    restart.startedAt = Time()',
        '    return display', '}', '',
        'var function ResourceTitanfallHUD_GetDisplayRui( var rui )', '{',
        '    if ( rui in file.mirrors )', '        return LiveDisplay( rui )',
        '    return rui', '}', '',
    ]
    lines += [
        'bool function IsTitanScreen( var topology )', '{',
        '    return ' + ' || '.join(f'topology == clGlobal.{name}' for name in TITAN_SCREENS), '}', '',
        # Season 3 draws nothing of its own for these, so there is no hidden widget to keep.
        'var function ShowInTitan( var display, asset source )', '{',
        '    asset route = ResourceTitanfallHUD_MapWidget( source )',
        '    if ( route != source )',
        '        ResourceTitanfallHUD_ApplyRetailResolution( display, route )',
        '    ResourceTitanfallHUD_RegisterWidget( display, source )',
        '    return display', '}', '',
    ]
    for helper, sort_key in TITAN_HELPERS.items():
        lines += [
            f'var function {PREFIX}{helper}( asset source, int sortKey = {sort_key} )', '{',
            f'    return ShowInTitan( {helper}( ResourceTitanfallHUD_MapWidget( source ), sortKey ), source )', '}', '',
        ]
    factories = [('RuiCreate', 'asset source, var topology, int group, int sortKey', 'source, topology, group, sortKey', 'route, topology, group, sortKey')]
    factories += [(helper, 'asset source, int sortKey = 0', 'source, sortKey', 'route, sortKey') for helper in CREATE_HELPERS]
    for helper, parameters, original_args, display_args in factories:
        lines += [
            'var function ResourceTitanfallHUD_' + helper + '( ' + parameters + ', bool legacyCompatible = true )', '{',
            '    asset route = ResourceTitanfallHUD_MapWidget( source )',
            '    var display',
        ]
        if helper == 'RuiCreate':
            lines += ['    if ( IsTitanScreen( topology ) )', '        return ShowInTitan( RuiCreate( ' + display_args + ' ), source )']
        if helper in COCKPIT_HELPERS:
            lines += [
                '    if ( route != source )',
                '        display = ResourceTitanfallHUD_CreateRetailCockpitRui( route, sortKey )',
                '    else',
                '        display = ' + helper + '( ' + display_args + ' )',
            ]
        elif helper == 'RuiCreate':
            lines += [
                '    if ( route != source && group == RUI_DRAW_COCKPIT )',
                '        display = ResourceTitanfallHUD_CreateRetailCockpitRui( route, sortKey )',
                '    else',
                '        display = ' + helper + '( ' + display_args + ' )',
            ]
        else:
            lines += ['    display = ' + helper + '( ' + display_args + ' )']
        lines += [
            '    if ( route != source )',
            '        ResourceTitanfallHUD_ApplyRetailResolution( display, route )',
            '    ResourceTitanfallHUD_RegisterWidget( display, source )',
            '    if ( !legacyCompatible || route == source || !HasOriginal( source ) )', '        return display',
            '    var nativeRui = ' + helper + '( ' + original_args + ' )',
            '    RuiSetVisible( nativeRui, false )',
            '    file.mirrors[nativeRui] <- display',
            '    if ( RestartsDisplay( source ) )', '    {',
            '        DisplayRestart restart',
            '        restart.source = source',
            '        restart.startedAt = Time()',
            '        restart.create = var function() : ( ' + ', '.join(['route'] + [p.split()[1] for p in parameters.split(', ')[1:]]) + ' )', '        {',
        ]
        retail_cockpit = '            return ResourceTitanfallHUD_CreateRetailCockpitRui( route, sortKey )'
        if helper == 'RuiCreate':
            lines += ['            if ( group == RUI_DRAW_COCKPIT )', '    ' + retail_cockpit, '            return RuiCreate( ' + display_args + ' )']
        elif helper in COCKPIT_HELPERS:
            lines += [retail_cockpit]
        else:
            lines += ['            return ' + helper + '( ' + display_args + ' )']
        lines += [
            '        }',
            '        file.restarts[nativeRui] <- restart', '    }',
            '    return nativeRui', '}', '',
        ]
    for destroy in ('RuiDestroy', 'RuiDestroyIfAlive'):
        lines += [
            f'void function {PREFIX}{destroy}( var rui )', '{',
            '    if ( rui in file.mirrors )', '    {',
            '        var display = file.mirrors[rui]', '        delete file.mirrors[rui]',
            '        if ( display in file.widgets )', '            delete file.widgets[display]',
            '        if ( rui in file.restarts )', '            delete file.restarts[rui]',
            '        if ( rui in file.replaced )', '            delete file.replaced[rui]',
            '        RuiDestroyIfAlive( display )', '    }',
            '    if ( rui in file.widgets )', '        delete file.widgets[rui]',
            f'    {destroy}( rui )', '}', '',
        ]
    lines += [
        'void function ResourceTitanfallHUD_RuiSetVisible( var rui, bool visible )', '{',
        '    if ( rui in file.mirrors )', '    {',
        '        RuiSetVisible( rui, false )', '        visible = visible && !( rui in file.replaced )', '        rui = LiveDisplay( rui )', '    }',
        '    if ( rui in file.widgets && file.widgets[rui] == $"ui/minimap_square_frame.rpak" )',
        '        visible = false', '    RuiSetVisible( rui, visible )', '}', '',
        '// A set of another HUD takes the place of this RUI of the game or gives it back.',
        'void function ResourceTitanfallHUD_ShowGameRui( var rui, bool seen )', '{',
        '    if ( rui in file.mirrors && !seen )', '        file.replaced[rui] <- true',
        '    else if ( rui in file.replaced )', '        delete file.replaced[rui]',
        '    ResourceTitanfallHUD_RuiSetVisible( rui, seen )', '}', '',
    ]
    for suffix, kind in SET_TYPES.items():
        lines += [
            'void function ResourceTitanfallHUD_RuiSet' + suffix + '( var rui, string name, ' + kind + ' value )', '{',
            '    if ( rui in file.mirrors )', '    {',
            '        RuiSet' + suffix + '( rui, name, value )',
            '        RuiSetVisible( rui, false )', '        rui = LiveDisplay( rui )', '    }',
            '    if ( !ResourceTitanfallHUD_AllowArgument( rui, name, "' + suffix + '" ) )', '        return',
        ]
        if suffix in ('Image', 'Asset'):
            lines += ['    if ( rui in file.widgets )', '        value = ResourceTitanfallHUD_ResolveIcon( value )']
        lines += ['    RuiSet' + suffix + '( rui, name, value )', '}', '']
    for suffix in TRACK_TYPES:
        lines += [
            'void function ResourceTitanfallHUD_RuiTrack' + suffix + '( var rui, string name, entity target, int track, int index = -1 )', '{',
            '    if ( rui in file.mirrors )', '    {',
            '        if ( index == -1 )', '            RuiTrack' + suffix + '( rui, name, target, track )',
            '        else', '            RuiTrack' + suffix + '( rui, name, target, track, index )',
            '        rui = LiveDisplay( rui )', '    }',
            '    if ( !ResourceTitanfallHUD_AllowArgument( rui, name, "' + suffix + '" ) )', '        return',
            '    if ( index == -1 )', '        RuiTrack' + suffix + '( rui, name, target, track )',
            '    else', '        RuiTrack' + suffix + '( rui, name, target, track, index )', '}', '',
        ]
    lines += [
        'void function ResourceTitanfallHUD_RuiSetColorAlpha( var rui, string name, vector color, float alpha )', '{',
        '    if ( rui in file.mirrors )', '    {',
        '        RuiSetColorAlpha( rui, name, color, alpha )',
        '        rui = LiveDisplay( rui )', '    }',
        '    if ( ResourceTitanfallHUD_AllowArgument( rui, name, "Float4" ) )',
        '        RuiSetColorAlpha( rui, name, color, alpha )', '}', '',
    ]
    return lines


def images(aliases, icons):
    """aliases {image: converted image}, icons {weapon class: image}."""
    lines = [
        'global function ResourceTitanfallHUD_ResolveIcon',
        'global function ResourceTitanfallHUD_ResolveWeaponIcon',
        'global function ResourceTitanfallHUD_IconBlend',
        'global function ResourceTitanfallHUD_SetIcon',
        '', 'struct', '{',
        '    table<asset, asset> images',
        '    table<string, asset> weapons',
        '    table<asset, bool> rgbaImages',
        '    bool initialized = false',
        '} file', '',
    ]
    inserts = []
    for source, target in sorted(aliases.items()):
        inserts.append('    file.images[$' + quote(source) + '] <- $' + quote(target))
    inserts += [f'    file.rgbaImages[${quote(target)}] <- true' for target in sorted(set(aliases.values()))]
    for weapon, image in sorted(icons.items()):
        if image in aliases:
            inserts.append('    file.weapons[' + quote(weapon) + '] <- $' + quote(aliases[image]))
    batches = [inserts[i:i + 64] for i in range(0, len(inserts), 64)]
    for index, batch in enumerate(batches):
        lines += ['void function ResourceTitanfallHUD_InitImages' + str(index) + '()', '{', *batch, '}', '']
    lines += ['void function ResourceTitanfallHUD_InitImages()', '{',
              '    if ( file.initialized )', '        return']
    for index in range(len(batches)):
        lines.append('    ResourceTitanfallHUD_InitImages' + str(index) + '()')
    lines += [
        '    file.initialized = true', '}', '',
        'asset function ResourceTitanfallHUD_ResolveIcon( asset image )', '{',
        '    ResourceTitanfallHUD_InitImages()',
        '    if ( image in file.images )', '        return file.images[image]',
        '    return image', '}', '',
        'asset function ResourceTitanfallHUD_ResolveWeaponIcon( string weaponClass, asset fallback )', '{',
        '    ResourceTitanfallHUD_InitImages()',
        '    if ( weaponClass in file.weapons )', '        return file.weapons[weaponClass]',
        '    return ResourceTitanfallHUD_ResolveIcon( fallback )', '}', '',
    ]
    lines += [
        'float function ResourceTitanfallHUD_IconBlend( asset image )', '{',
        '    ResourceTitanfallHUD_InitImages()',
        '    return ( image in file.rgbaImages ) ? 1.0 : 0.0', '}', '',
        '// The widget has an argument for the blend beside each image that an icon of Season 3 can be in.',
        'void function ResourceTitanfallHUD_SetIcon( var rui, string name, asset image )', '{',
        '    RuiSetImage( rui, name, image )',
        '    RuiSetFloat( rui, name + "Blend", ResourceTitanfallHUD_IconBlend( image ) )', '}', '',
    ]
    return '\n'.join(lines)


def earn_data(objects, rewards, texts, aliases, popup, size, no_titan=(), points=None):
    """The earn meter: rows of the 2 data tables, texts {name: text}, popup (route or None) with its size, no_titan the modes without
    an earned Titan, points {class or event: (earned, owned)}."""
    named = {row['itemRef']: row for row in objects}

    def fields(ref, name, building, ready, cost):
        icons = [f'${quote(aliases.get(image, ""))}' for image in (building, ready)]
        return f'{quote(ref)}, {quote(name)}, {", ".join(icons)}, {float(cost)!r}'

    # A text can have an image in it: %$rui/image%.
    texts = {name: re.sub(r'%\$([^%]+)%', lambda m: f'%${aliases.get(m[1], m[1])}%', text) for name, text in texts.items()}
    titan = named['titan']
    lines = [
        *(f'global function ResourceTF2EarnData_{name}' for name in (
            'GetTitan', 'GetReward', 'FindReward', 'GetText', 'GetPopup', 'GetPopupSize', 'HasTitan', 'SetTitan', 'GetPoints', 'SetPoints')),
        '', 'global struct ResourceTF2EarnObject', '{', '    string ref', '    string name', '    asset buildingIcon', '    asset readyIcon',
        '    float cost', '}', '',
        'struct', '{', '    array<ResourceTF2EarnObject> rewards', '    table<string, bool> modes', '    table<string, vector> points', '    bool loaded', '} file', '',
        'ResourceTF2EarnObject function Object( string ref, string name, asset building, asset ready, float cost )', '{',
        '    ResourceTF2EarnObject object', '    object.ref = ref', '    object.name = name', '    object.buildingIcon = building',
        '    object.readyIcon = ready', '    object.cost = cost', '    return object', '}', '',
        'ResourceTF2EarnObject function ResourceTF2EarnData_GetTitan()', '{',
        f'    return Object( {fields("titan", titan["nameText"], titan["buildingImage"], titan["readyImage"], 1)} )', '}', '',
        'array<ResourceTF2EarnObject> function Rewards()', '{', '    if ( file.rewards.len() > 0 )', '        return file.rewards',
    ]
    for row in rewards:
        # A few boosts have no row in the earn table. Their own card has the picture.
        shown = named.get(row['itemRef'], dict(buildingImage=row['image'], readyImage=row['image'], nameText=row['name']))
        values = fields(row['itemRef'], shown['nameText'], shown['buildingImage'], shown['readyImage'], row['activationCost'])
        lines.append(f'    file.rewards.append( Object( {values} ) )')
    lines += [
        '    return file.rewards', '}', '',
        'ResourceTF2EarnObject function ResourceTF2EarnData_GetReward( int index )', '{', '    return Rewards()[index]', '}', '',
        'int function ResourceTF2EarnData_FindReward( string ref )', '{',
        '    foreach ( int index, ResourceTF2EarnObject reward in Rewards() )', '        if ( reward.ref == ref )', '            return index',
        '    return -1', '}', '',
        'string function ResourceTF2EarnData_GetText( string name )', '{', '    switch ( name )', '    {',
        *(f'        case {quote(name)}: return {quote(text)}' for name, text in sorted(texts.items())),
        '    }', '    return ""', '}', '',
        'asset function ResourceTF2EarnData_GetPopup()', '{', f'    return ${quote(popup or "")}', '}', '',
        'vector function ResourceTF2EarnData_GetPopupSize()', '{', f'    return <{float(size[0])!r}, {float(size[1])!r}, 0.0>', '}', '',
        'void function Load()', '{', '    if ( file.loaded )', '        return', '    file.loaded = true',
        *(f'    file.modes[{quote(mode)}] <- false' for mode in no_titan),
        *(f'    file.points[{quote(name)}] <- <{float(earned)!r}, {float(owned)!r}, 0.0>' for name, (earned, owned) in (points or {}).items()),
        '}', '',
        '// Whether a player earns a Titan in a mode. A mode without a row has one.',
        'bool function ResourceTF2EarnData_HasTitan( string mode )', '{', '    Load()', '    return mode in file.modes ? file.modes[mode] : true', '}', '',
        'void function ResourceTF2EarnData_SetTitan( string mode, bool hasTitan )', '{', '    Load()', '    file.modes[mode] <- hasTitan', '}', '',
        '// What a kill of a class or an event gives: x is earned, y is owned.',
        'vector function ResourceTF2EarnData_GetPoints( string name )', '{', '    Load()', '    return name in file.points ? file.points[name] : <0.0, 0.0, 0.0>', '}', '',
        'void function ResourceTF2EarnData_SetPoints( string name, float earned, float owned )', '{', '    Load()',
        '    file.points[name] <- <earned, owned, 0.0>', '}', '',
    ]
    return '\n'.join(lines)


TITAN_FIELDS = {
    'asset': ('coreBuildingIcon', 'coreReadyIcon', 'followIcon', 'guardIcon'), 'int': ('health', 'healthPerSegment', 'dashes'),
    'string': ('primary', 'ordnance', 'special', 'antirodeo', 'core', 'inventory'), 'bool': ('coreHint',),
}


def titan_data(titans, weapons, core_displays, aliases):
    """titans {titanCharacterName: fields of the Titan}, weapons {class: fields of the weapon}, core_displays {core weapon: its
    display}. Another mod adds its own Titan, weapon or display with the Add functions."""
    def icon(image):
        return f'${quote(aliases.get(image, image))}'

    write = {'asset': icon, 'int': str, 'string': quote, 'bool': lambda value: str(value).lower()}
    lines = [
        *(f'global function ResourceTitanData_{name}' for name in (
            'Has', 'Get', 'Add', 'GetNames', 'GetWeapon', 'AddWeapon', 'GetCoreDisplay', 'AddCoreDisplay')), '',
        '// An upgrade is there when the weapon in its slot has one of the mods, or is the weapon named here. One that names neither',
        '// changes no weapon: it is there when no other upgrade of its step is.',
        'global struct ResourceTitanUpgrade', '{', '    int step', '    string name', '    asset icon', '    int slot = -1 // an OFFHAND_ slot, -1 is the main weapon',
        '    string weapon', '    array<string> mods', '}', '',
        'global struct ResourceTitan', '{', '    string name', *(f'    {kind} {field}' for kind, fields in TITAN_FIELDS.items() for field in fields),
        '    array<ResourceTitanUpgrade> upgrades', '}', '',
        'global struct ResourceTitanWeapon', '{', '    asset icon', '    int cooldown = -1', '    int segments = 1',
        '    float minFireFrac = 1.0', '    int clip', '}', '',
        'struct', '{', '    bool loaded', '    array<string> names', '    table<string, ResourceTitan> titans',
        '    table<string, ResourceTitanWeapon> weapons', '    table<string, string> coreDisplays', '} file', '',
        'void function Load()', '{', '    if ( file.loaded )', '        return', '    file.loaded = true',
    ]
    lines += [f'    Load_{name}()' for name in (*sorted(titans), 'Weapons')]
    lines += [f'    file.coreDisplays[{quote(core)}] <- {quote(display)}' for core, display in sorted(core_displays.items())]
    lines += ['}', '']
    for name, row in sorted(titans.items()):
        lines += [f'void function Load_{name}()', '{', '    ResourceTitan titan', f'    titan.name = {quote(name)}']
        lines += [f'    titan.{field} = {write[kind](row[field])}' for kind, fields in TITAN_FIELDS.items() for field in fields if field in row]
        for upgrade in row.get('upgrades', ()):
            slot = upgrade.get('slot', 'primary')
            lines.append(
                f'    titan.upgrades.append( Upgrade( {upgrade["step"]}, {quote(upgrade["name"])}, {icon(upgrade["image"])}, '
                f'{-1 if slot == "primary" else slot}, {quote(upgrade.get("weapon", ""))}, [{", ".join(map(quote, upgrade.get("mods", ())))}] ) )')
        lines += ['    AddTitan( titan )', '}', '']
    lines += [
        'ResourceTitanUpgrade function Upgrade( int step, string name, asset icon, int slot, string weapon, array<string> mods )', '{',
        '    ResourceTitanUpgrade upgrade', *(f'    upgrade.{field} = {field}' for field in ('step', 'name', 'icon', 'slot', 'weapon', 'mods')),
        '    return upgrade', '}', '',
        'void function AddTitan( ResourceTitan titan )', '{', '    if ( !( titan.name in file.titans ) )', '        file.names.append( titan.name )',
        '    file.titans[titan.name] <- titan', '}', '',
        'void function ResourceTitanData_Add( ResourceTitan titan )', '{', '    Load()', '    AddTitan( titan )', '}', '',
        'bool function ResourceTitanData_Has( string name )', '{', '    Load()', '    return name in file.titans', '}', '',
        'ResourceTitan function ResourceTitanData_Get( string name )', '{', '    Load()', '    return file.titans[name]', '}', '',
        'void function LoadWeapon( string name, asset icon, int cooldown, int segments, float minFireFrac, int clip )', '{',
        '    ResourceTitanWeapon weapon', '    weapon.icon = icon', '    weapon.cooldown = cooldown', '    weapon.segments = segments',
        '    weapon.minFireFrac = minFireFrac', '    weapon.clip = clip', '    file.weapons[name] <- weapon', '}', '',
        'void function Load_Weapons()', '{',
        *(
            f'    LoadWeapon( {quote(name)}, {icon(row["icon"])}, {"eWeaponCooldownType." + row["cooldown"] if row["cooldown"] else -1}, '
            f'{row["segments"]}, {float(row["minFireFrac"])}, {row["clip"]} )' for name, row in sorted(weapons.items())
        ), '}', '',
        'ResourceTitanWeapon function ResourceTitanData_GetWeapon( string name )', '{', '    Load()', '    return file.weapons[name]', '}', '',
        'void function ResourceTitanData_AddWeapon( string name, ResourceTitanWeapon weapon )', '{', '    Load()', '    file.weapons[name] <- weapon', '}', '',
        'array<string> function ResourceTitanData_GetNames()', '{', '    Load()', '    return file.names', '}', '',
        '// The display that a core brings with it, "" for none.',
        'string function ResourceTitanData_GetCoreDisplay( string core )', '{', '    Load()',
        '    return core in file.coreDisplays ? file.coreDisplays[core] : ""', '}', '',
        'void function ResourceTitanData_AddCoreDisplay( string core, string display )', '{', '    Load()', '    file.coreDisplays[core] <- display', '}', '',
    ]
    return '\n'.join(lines)


# A text key in a script. One that ends in _ and a joined value stands for every key that starts so.
TEXT_KEY = re.compile(r'"#([A-Za-z0-9_]+)"(\s*\+)?')


def used_texts(scripts, known, words):
    """{key: text} the scripts name, the source game has and this Season 3 has not. known: keys, words: {key: text}, all in lower case."""
    found = {}
    for script in scripts:
        for key, joined in TEXT_KEY.findall(script):
            key = key.casefold()
            for name in ([k for k in words if k.startswith(key)] if joined else [key]):
                if name in words and name not in known:
                    found[name] = words[name]
    return found


def keycaps(source, routes):
    """(UI script, client script). source is the key list of Season 3 (ui/_embedded_text.nut), routes {key cap widget: route}."""
    rows = re.findall(r'^\s*InitEmbeddedKeyRui\( \$"ui/([^"\n]+)\.rpak", "([^"\n]+)", ("(?:\\.|[^"\\])*") \)', source, re.M)
    profiles = []
    for layout, key, label in rows:
        key = re.match(r'[A-Z0-9_]+', key)[0]
        if layout in routes and key.startswith('KEY_'):
            profiles.append((layout, key, label))

    ui = ['global function ResourceTitanfallHUD_RegisterKeycaps',
          'global function ResourceTitanfallHUD_UpdateKeycap',
          'global function UICodeCallback_ResourceTitanfallHUD_ModInit', '',
          'struct', '{', '    bool initialized = false',
          '    table<string, var> handles', '    table<string, asset> variants = {']
    for layout, route in routes.items():
        ui.append('        [' + quote(layout) + '] = $' + quote(route) + ',')
    ui += ['    }', '} file', '',
           'void function UICodeCallback_ResourceTitanfallHUD_ModInit()', '{', '}', '',
           'void function ResourceTitanfallHUD_RegisterKeycaps()', '{',
           '    if ( !file.initialized )', '    {',
           '        array<string> actions = [ "TACTICAL", "ORDNANCE", "TITAN", "BOOST", "SPECIAL" ]',
           '        foreach ( string action in actions )', '        {',
           '            foreach ( string layout, asset route in file.variants )', '            {',
           '                string macro = "RESOURCE_TF2_" + action + "_" + layout',
           '                var handle = RuiCreateEmbedded( route, macro )',
           '                RuiSetEmbeddedRuiString( handle, "displayText", "" )',
           '                file.handles[macro] <- handle', '            }', '        }',
           '        file.initialized = true', '    }',
           '    thread ResourceTitanfallHUD_NotifyKeycapsReady()', '}', '',
           'void function ResourceTitanfallHUD_UpdateKeycap( string action, string layout, string label )', '{',
           '    if ( !file.initialized )', '        ResourceTitanfallHUD_RegisterKeycaps()',
           '    string macro = "RESOURCE_TF2_" + action + "_" + layout',
           '    if ( macro in file.handles )',
           '        RuiSetEmbeddedRuiString( file.handles[macro], "displayText", label )', '}', '',
           'void function ResourceTitanfallHUD_NotifyKeycapsReady()', '{', '    WaitFrame()',
           '    RunClientScript( "ResourceTitanfallHUD_KeycapsReady" )', '}', '']

    client = ['global function ResourceTitanfallHUD_KeycapsInit',
              'global function ResourceTitanfallHUD_KeycapsReady',
              'global function ResourceTitanfallHUD_BindingHint', '',
              '// GetKeyCodeForBinding returns native ButtonCode_t (KEY_NONE=0, KEY_0=1).',
              '// VScript KEY_* constants start at KEY_0=0: keycap lookup keys use the native domain.',
              'struct', '{',
              '    bool ready = false', '    table<string, int> lastKeys',
              '    table<int, string> layouts = {']
    for layout, key, _ in profiles:
        client.append('        [' + key + ' + 1] = ' + quote(layout) + ',')
    client += ['    }', '    table<int, string> labels = {']
    for _, key, label in profiles:
        client.append('        [' + key + ' + 1] = ' + label + ',')
    client += ['    }', '} file', '',
               'void function ResourceTitanfallHUD_KeycapsInit()', '{',
               '    RunUIScript( "ResourceTitanfallHUD_RegisterKeycaps" )', '}', '',
               'void function ResourceTitanfallHUD_KeycapsReady()', '{', '    file.ready = true', '}', '',
               'string function ResourceTitanfallHUD_BindingHint( string command, string action )', '{',
               '    string nativeHint = "%" + command + "%"',
               '    if ( !file.ready || IsControllerModeActive() )', '        return nativeHint',
               '    int key = GetKeyCodeForBinding( command )',
               '    if ( key == -1 )', '        key = GetKeyCodeForBinding( "+" + command )',
               '    if ( !(key in file.layouts) )', '        return nativeHint',
               '    string layout = file.layouts[key]',
               '    if ( !(action in file.lastKeys) || file.lastKeys[action] != key )', '    {',
               '        RunUIScript( "ResourceTitanfallHUD_UpdateKeycap", action, layout, file.labels[key] )',
               '        file.lastKeys[action] <- key', '    }',
               '    return "%@RESOURCE_TF2_" + action + "_" + layout + "%"', '}', '']
    return '\n'.join(ui), '\n'.join(client)

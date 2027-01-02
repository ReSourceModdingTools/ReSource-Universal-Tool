untyped

// What the menu scripts of an older Source game need and Season 3 does not have, or has with types.
// vgui_scripts.py copies this file into a mod, with a prefix of the mod in place of "SourceUI", so that no mod needs another one.
// It writes the other SourceUI_ functions itself: from the table of engine functions, and from the values in the data of the mod.
//
// ~DATA: functions that are made with the mod
//   SourceUI_Data()          fills pictures, layouts, weapons, lists, values
//   SourceUI_Load()          runs the files of the source in their order. true when the menus can be used
//   SourceUI_Call( name )    runs a function that the source's engine or server would call

function SourceUI_Prepare()
{
	if ( "sourceUI" in level )
		return
	level.sourceUI <- {}
	local own = level.sourceUI
	own.ready <- false
	own.working <- false        // the scripts of the source ran without an error that stops them
	own.failed <- {}            // place : count
	own.missing <- {}           // function that Season 3 lacks : count
	own.asked <- {}             // stored value that had none : count
	own.noPicture <- {}
	own.elements <- {}          // element : its notes (name, type, menu above it, panel)
	own.handlers <- []
	own.pressed <- []
	own.opened <- []            // menus that are open in the engine
	own.stored <- {}            // the values of the player that the source kept on its servers
	own.levels <- {}
	own.signals <- {}
	own.pictures <- {}
	own.layouts <- {}
	own.weapons <- {}
	own.lists <- {}
	own.storedRules <- []       // { end, value }: what a stored value starts with, by the end of its name
	own.testFirst <- []         // what the source does before the menus that show a match, for the test that opens each one
	own.counts <- {}            // stored list : its length
	own.settings <- {}          // settings of the source that Season 3 uses for something else
	own.commands <- {}          // command : the function that the source's server had for it
	own.loaded <- {}
	own.timers <- {}            // element : a text that counts down
	own.emptyLayout <- $""
	own.player <- SourceUI_MakePlayer()
	SourceUI_Data()
}

// ---- what went wrong

function SourceUI_Count( list, name )
{
	if ( name in list )
	{
		list[ name ] = list[ name ] + 1
		return false
	}
	list[ name ] <- 1
	return true
}

function SourceUI_Failed( place, error )
{
	if ( SourceUI_Count( level.sourceUI.failed, place ) )
		printt( "[Menus] " + place + " failed: " + error )
}

function SourceUI_Missing( name )
{
	if ( SourceUI_Count( level.sourceUI.missing, name ) )
		printt( "[Menus] The menus call " + name + ", which Season 3 does not have. Its starting value is used" )
}

function SourceUI_Assert( good, text = null )
{
	if ( good )
		return
	if ( SourceUI_Count( level.sourceUI.failed, "check: " + text ) )
		printt( "[Menus] A check of the source failed: " + text )
}

function SourceUI_assert( good, text = null )
{
	SourceUI_Assert( good, text )
}

function SourceUI_CodeWarning( text )
{
	printt( "[Menus] " + text )
}

// Runs a function and keeps an error inside. true when it ran.
function SourceUI_Try( place, run, values )
{
	try
	{
		switch ( values.len() )
		{
			case 0:
				run()
				break
			case 1:
				run( values[ 0 ] )
				break
			case 2:
				run( values[ 0 ], values[ 1 ] )
				break
			default:
				run( values[ 0 ], values[ 1 ], values[ 2 ] )
		}
		return true
	}
	catch ( error )
	{
		SourceUI_Failed( place, error )
	}
	return false
}

// ---- types

int function SourceUI_Int( x )
{
	if ( x == null )
		return 0
	if ( type( x ) == "bool" )
		return x ? 1 : 0
	return expect int( x.tointeger() )
}

float function SourceUI_Float( x )
{
	if ( x == null )
		return 0.0
	if ( type( x ) == "bool" )
		return x ? 1.0 : 0.0
	return expect float( x.tofloat() )
}

bool function SourceUI_Bool( x )
{
	if ( x )
		return true
	return false
}

string function SourceUI_String( x )
{
	if ( x == null )
		return ""
	if ( type( x ) == "string" )
		return expect string( x )
	return expect string( x.tostring() )
}

// A text key of the source has a name of its own in the texts of the mod.
string function SourceUI_Text( x )
{
	string text = SourceUI_String( x )
	if ( text.len() > 1 && text.slice( 0, 1 ) == "#" )
		return "#~KEYS_" + text.slice( 1 ).toupper()
	return text
}

asset function SourceUI_Picture( x )
{
	if ( x == null || x == "" )
		return $""
	local name = SourceUI_String( x ).tolower()
	if ( name in level.sourceUI.pictures )
		return expect asset( level.sourceUI.pictures[ name ] )
	if ( SourceUI_Count( level.sourceUI.noPicture, name ) )
		printt( "[Menus] No picture was converted for " + name )
	return $""
}

asset function SourceUI_Layout( x )
{
	local name = SourceUI_String( x ).tolower()
	if ( name in level.sourceUI.layouts )
		return expect asset( level.sourceUI.layouts[ name ] )
	printt( "[Menus] No layout was converted for " + name )
	return expect asset( level.sourceUI.emptyLayout )
}

// ---- language

function SourceUI_Vector( x, y, z )
{
	return < SourceUI_Float( x ), SourceUI_Float( y ), SourceUI_Float( z ) >
}

function SourceUI_abs( x )
{
	return x < 0 ? -x : x
}

function SourceUI_fabs( x )
{
	return SourceUI_Float( x < 0 ? -x : x )
}

function SourceUI_floor( x )
{
	return floor( SourceUI_Float( x ) )
}

function SourceUI_ceil( x )
{
	return ceil( SourceUI_Float( x ) )
}

function SourceUI_sin( x )
{
	return sin( SourceUI_Float( x ) )
}

function SourceUI_cos( x )
{
	return cos( SourceUI_Float( x ) )
}

function SourceUI_atan( x )
{
	return atan( SourceUI_Float( x ) )
}

function SourceUI_sqrt( x )
{
	return sqrt( SourceUI_Float( x ) )
}

function SourceUI_IsArray( x )
{
	return type( x ) == "array"
}

function SourceUI_IsValid( x )
{
	return x != null
}

function SourceUI_strip( x )
{
	return strip( SourceUI_String( x ) )
}

// Only what the menus do with it: find a plain text.
function SourceUI_regexp( pattern )
{
	local found = {}
	found.search <- function( text ) : ( pattern )
	{
		local at = text.find( pattern )
		if ( at == null || at < 0 )
			return null
		return { begin = at, end = at + pattern.len() }
	}
	return found
}

function SourceUI_getstackinfos( depth )
{
	return { func = "", src = "", line = 0, locals = {} }
}

function SourceUI_developer()
{
	return 0
}

function SourceUI_RegisterSignal( name )
{
	if ( name in level.sourceUI.signals )
		return
	level.sourceUI.signals[ name ] <- true
	try
	{
		RegisterSignal( SourceUI_String( name ) )
	}
	catch ( error )
	{
		// Season 3 uses the same name for a signal of its own
	}
}

// ---- elements and menus

function SourceUI_Notes( elem )
{
	local all = level.sourceUI.elements
	if ( !( elem in all ) )
		all[ elem ] <- { name = null, title = null, kind = "default", above = null, panel = null }
	return all[ elem ]
}

// The bindings and the video options are panels in Season 3 and were menus before: what is in the menu is in the panel then.
function SourceUI_Inside( elem )
{
	local all = level.sourceUI.elements
	if ( elem in all && all[ elem ].panel != null )
		return all[ elem ].panel
	return elem
}

// The engine gives the block "menu" of a layout to the panel whose name begins with "menu" (The Book, F13-2.6).
function SourceUI_CreateMenu( name, layout )
{
	local menu = CreateMenu( "menu_~KEYS_" + SourceUI_String( name ), SourceUI_Layout( layout ) )
	SourceUI_Notes( menu ).name = name
	return menu
}

function SourceUI_CreateKeyBindingMenu( name, layout )
{
	local menu = CreateMenu( "menu_~KEYS_" + SourceUI_String( name ), expect asset( level.sourceUI.emptyLayout ) )
	SourceUI_Notes( menu ).name = name
	SourceUI_Notes( menu ).panel = CreateKeyBindingPanel( Hud_GetChild( menu, "Page" ), "menu_ContentPanel", SourceUI_Layout( layout ) )
	return menu
}

function SourceUI_CreateVideoOptionsMenu( name, layout )
{
	local menu = CreateMenu( "menu_~KEYS_" + SourceUI_String( name ), expect asset( level.sourceUI.emptyLayout ) )
	SourceUI_Notes( menu ).name = name
	SourceUI_Notes( menu ).panel = CreateVideoOptionsPanel( Hud_GetChild( menu, "Page" ), "menu_ContentPanel", SourceUI_Layout( layout ) )
	return menu
}

function SourceUI_OpenMenu( menu )
{
	OpenMenu( menu )
	if ( level.sourceUI.opened.find( menu ) == -1 )
		level.sourceUI.opened.append( menu )
	printt( "[Menus] " + SourceUI_Hud_GetName( menu ) + " is open" )
}

function SourceUI_CloseMenu( menu )
{
	CloseMenu( menu )
	local at = level.sourceUI.opened.find( menu )
	if ( at != -1 )
		level.sourceUI.opened.remove( at )
	printt( "[Menus] " + SourceUI_Hud_GetName( menu ) + " is closed" )
}

// Where the engine has a menu: what is on the screen, not what the scripts believe.
function SourceUI_PrintPlace( menu )
{
	printt( "[Menus] " + SourceUI_Hud_GetName( menu ) + ": visible " + Hud_IsVisible( menu ) + ", size " + Hud_GetWidth( menu ) + " x " + Hud_GetHeight( menu )
		+ ", at " + Hud_GetAbsX( menu ) + " " + Hud_GetAbsY( menu ) + ", host visible " + Hud_IsVisible( GetActiveMenu() ) )
}

// The way back that does not need the scripts of the source.
function SourceUI_CloseAll()
{
	foreach ( menu in clone level.sourceUI.opened )
		SourceUI_Try( "closing a menu", SourceUI_CloseMenu, [ menu ] )
	level.sourceUI.opened = []
}

function SourceUI_Hud_GetName( elem )
{
	local all = level.sourceUI.elements
	if ( elem in all && all[ elem ].name != null )
		return all[ elem ].name
	return Hud_GetHudName( elem )
}

function SourceUI_Hud_SetName( elem, name )
{
	SourceUI_Notes( elem ).name = name
}

function SourceUI_Hud_GetDisplayName( elem )
{
	return SourceUI_Notes( elem ).title
}

function SourceUI_Hud_SetDisplayName( elem, title )
{
	SourceUI_Notes( elem ).title = title
}

function SourceUI_Hud_GetType( elem )
{
	return SourceUI_Notes( elem ).kind
}

function SourceUI_Hud_SetType( elem, kind )
{
	SourceUI_Notes( elem ).kind = kind
}

function SourceUI_Hud_SetParentMenu( elem, menu )
{
	SourceUI_Notes( elem ).above = menu
}

function SourceUI_Hud_GetParentMenu( elem )
{
	local above = SourceUI_Notes( elem ).above
	return above != null ? above : Hud_GetParent( elem )
}

// A value that the source keeps in a field of its elements and Season 3's elements do not have.
function SourceUI_Held( elem, name )
{
	return name in elem.s ? elem.s[ name ] : null
}

function SourceUI_Hud_GetPanel( elem )
{
	return elem
}

function SourceUI_Hud_GetChild( elem, name )
{
	return Hud_GetChild( SourceUI_Inside( elem ), SourceUI_String( name ) )
}

function SourceUI_Hud_HasChild( elem, name )
{
	return Hud_HasChild( SourceUI_Inside( elem ), SourceUI_String( name ) )
}

function SourceUI_Hud_GetTextEntryUTF8Text( elem )
{
	return Hud_GetUTF8Text( elem )
}

// Season 3 draws the text of a button only with its tools: the label of each of its states draws it (see "button_texts" in menus.json).
function SourceUI_Hud_SetText( elem, text, a = null, b = null, c = null, d = null, e = null )
{
	local values = []
	foreach ( value in [ a, b, c, d, e ] )
	{
		if ( value == null )
			break
		values.append( type( value ) == "string" ? SourceUI_Text( value ) : value )
	}
	SourceUI_WriteText( elem, SourceUI_Text( text ), values )
	foreach ( name in [ ~BUTTON_TEXTS ] )
	{
		if ( Hud_HasChild( elem, name ) )
			SourceUI_WriteText( Hud_GetChild( elem, name ), SourceUI_Text( text ), values )
	}
}

function SourceUI_WriteText( elem, text, values )
{
	switch ( values.len() )
	{
		case 0:
			Hud_SetText( elem, text )
			break
		case 1:
			Hud_SetText( elem, text, values[ 0 ] )
			break
		case 2:
			Hud_SetText( elem, text, values[ 0 ], values[ 1 ] )
			break
		case 3:
			Hud_SetText( elem, text, values[ 0 ], values[ 1 ], values[ 2 ] )
			break
		case 4:
			Hud_SetText( elem, text, values[ 0 ], values[ 1 ], values[ 2 ], values[ 3 ] )
			break
		default:
			Hud_SetText( elem, text, values[ 0 ], values[ 1 ], values[ 2 ], values[ 3 ], values[ 4 ] )
	}
}

// Texts that count down. The engine of the source did it; Season 3 does not have these kinds.
// kind: "" (stops), "time" (1:05), "seconds", "days" (the largest 2 of days, hours, minutes and seconds)
function SourceUI_Hud_SetAutoText( elem, text, kind, ends )
{
	SourceUI_Hud_SetAutoTextWithAlternates( elem, text, text, text, kind, ends )
}

function SourceUI_Hud_SetAutoTextWithAlternates( elem, days, hours, minutes, kind, ends )
{
	local timers = level.sourceUI.timers
	if ( elem in timers )
		delete timers[ elem ]
	if ( type( kind ) != "string" )
	{
		Hud_SetAutoTextWithAlternates( elem, SourceUI_Text( days ), SourceUI_Text( hours ), SourceUI_Text( minutes ), SourceUI_Int( kind ), SourceUI_Float( ends ) )
		return
	}
	if ( kind == "" )
		return
	timers[ elem ] <- { texts = [ days, hours, minutes ], kind = kind, ends = ends, shown = null }
	if ( timers.len() == 1 )
		thread SourceUI_RunTimers()
}

function SourceUI_Hud_DisableAutoText( elem )
{
	if ( elem in level.sourceUI.timers )
		delete level.sourceUI.timers[ elem ]
	else
		Hud_DisableAutoText( elem )
}

function SourceUI_Hud_IsAutoText( elem )
{
	return elem in level.sourceUI.timers || Hud_IsAutoText( elem )
}

function SourceUI_RunTimers()
{
	local own = level.sourceUI
	while ( own.timers.len() > 0 )
	{
		local gone = []
		foreach ( elem, timer in own.timers )
		{
			if ( !SourceUI_Try( "a text that counts down", SourceUI_ShowTimer, [ elem, timer ] ) )
				gone.append( elem )
		}
		foreach ( elem in gone )
			delete own.timers[ elem ]
		wait 0.1
	}
}

function SourceUI_ShowTimer( elem, timer )
{
	local left = ceil( SourceUI_Float( timer.ends ) - Time() ).tointeger()
	if ( left < 0 )
		left = 0
	if ( left == timer.shown )
		return
	timer.shown = left
	if ( timer.kind == "seconds" )
		SourceUI_Hud_SetText( elem, timer.texts[ 0 ], left )
	else if ( timer.kind == "days" && left >= 86400 )
		SourceUI_Hud_SetText( elem, timer.texts[ 0 ], left / 86400, ( left % 86400 ) / 3600 )
	else if ( timer.kind == "days" && left >= 3600 )
		SourceUI_Hud_SetText( elem, timer.texts[ 1 ], left / 3600, ( left % 3600 ) / 60 )
	else if ( timer.kind == "days" )
		SourceUI_Hud_SetText( elem, timer.texts[ 2 ], left / 60, left % 60 )
	else
		SourceUI_Hud_SetText( elem, format( "%d:%02d", left / 60, left % 60 ) )
}

// r, g, b with or without a; or all of them in 1 list
function SourceUI_Color( r, g, b, a )
{
	if ( type( r ) == "array" )
		return [ r[ 0 ], r[ 1 ], r[ 2 ], r.len() > 3 ? r[ 3 ] : 255 ]
	return [ r, g, b, a ]
}

function SourceUI_Hud_SetColor( elem, r, g = 255, b = 255, a = 255 )
{
	local color = SourceUI_Color( r, g, b, a )
	Hud_SetColor( elem, color[ 0 ], color[ 1 ], color[ 2 ], color[ 3 ] )
}

function SourceUI_Hud_SetColorBG( elem, r, g = 255, b = 255, a = 255 )
{
	local color = SourceUI_Color( r, g, b, a )
	Hud_SetColorBG( elem, color[ 0 ], color[ 1 ], color[ 2 ], color[ 3 ] )
}

function SourceUI_GetElementsByClassname( menu, name )
{
	local found = []
	foreach ( elem in GetElementsByClassname( menu, SourceUI_String( name ) ) )
		found.append( elem )
	return found
}

// ---- what the player does. A function that fails is named once, and the menu goes on.

function SourceUI_Hud_AddEventHandler( elem, event, run )
{
	local place = "a button of " + SourceUI_Hud_GetName( elem )
	local safe = function( button ) : ( run, place )
	{
		SourceUI_Try( place, run, [ button ] )
	}
	level.sourceUI.handlers.append( { elem = elem, event = event, run = run, safe = safe } )
	Hud_AddEventHandler( elem, SourceUI_Int( event ), safe )
}

function SourceUI_Hud_RemoveEventHandler( elem, event, run )
{
	foreach ( at, row in level.sourceUI.handlers )
	{
		if ( row.elem == elem && row.event == event && row.run == run )
		{
			Hud_RemoveEventHandler( elem, SourceUI_Int( event ), row.safe )
			level.sourceUI.handlers.remove( at )
			return
		}
	}
}

function SourceUI_Listen( kind, button, run )
{
	foreach ( row in level.sourceUI.pressed )
	{
		if ( row.kind == kind && row.button == button && row.run == run )
			return null
	}
	local safe = function( a = null, b = null ) : ( kind, run )
	{
		if ( kind == "stick" )
			SourceUI_Try( "a stick", run, [ a, b ] )
		else
			SourceUI_Try( "a key", run, [ a ] )
	}
	level.sourceUI.pressed.append( { kind = kind, button = button, run = run, safe = safe } )
	return safe
}

function SourceUI_Unlisten( kind, button, run )
{
	foreach ( at, row in level.sourceUI.pressed )
	{
		if ( row.kind == kind && row.button == button && row.run == run )
		{
			level.sourceUI.pressed.remove( at )
			return row.safe
		}
	}
	return null
}

function SourceUI_RegisterButtonPressedCallback( button, run )
{
	local safe = SourceUI_Listen( "pressed", button, run )
	if ( safe != null )
		RegisterButtonPressedCallback( button, safe )
}

function SourceUI_DeregisterButtonPressedCallback( button, run )
{
	local safe = SourceUI_Unlisten( "pressed", button, run )
	if ( safe != null )
		DeregisterButtonPressedCallback( button, safe )
}

function SourceUI_RegisterButtonReleasedCallback( button, run )
{
	local safe = SourceUI_Listen( "released", button, run )
	if ( safe != null )
		RegisterButtonReleasedCallback( button, safe )
}

function SourceUI_DeregisterButtonReleasedCallback( button, run )
{
	local safe = SourceUI_Unlisten( "released", button, run )
	if ( safe != null )
		DeregisterButtonReleasedCallback( button, safe )
}

function SourceUI_RegisterStickMovedCallback( stick, run )
{
	local safe = SourceUI_Listen( "stick", stick, run )
	if ( safe != null )
		RegisterStickMovedCallback( stick, safe )
}

function SourceUI_DeregisterStickMovedCallback( stick, run )
{
	local safe = SourceUI_Unlisten( "stick", stick, run )
	if ( safe != null )
		DeregisterStickMovedCallback( stick, safe )
}

// Every key that the menus still listen to is let go, so that none of them acts in the game.
function SourceUI_LetGo()
{
	foreach ( row in clone level.sourceUI.pressed )
	{
		if ( row.kind == "pressed" )
			SourceUI_DeregisterButtonPressedCallback( row.button, row.run )
		else if ( row.kind == "released" )
			SourceUI_DeregisterButtonReleasedCallback( row.button, row.run )
		else
			SourceUI_DeregisterStickMovedCallback( row.button, row.run )
	}
}

// ---- values

function SourceUI_Setting( name, read )
{
	if ( name in level.sourceUI.settings )
		return level.sourceUI.settings[ name ]
	try
	{
		return read( SourceUI_String( name ) )
	}
	catch ( error )
	{
		SourceUI_Missing( "the setting " + name )
	}
	return null
}

function SourceUI_GetConVarInt( name )
{
	local value = SourceUI_Setting( name, function( x ) { return GetConVarInt( expect string( x ) ) } )
	return value == null ? 0 : value
}

function SourceUI_GetConVarFloat( name )
{
	local value = SourceUI_Setting( name, function( x ) { return GetConVarFloat( expect string( x ) ) } )
	return value == null ? 0.0 : value
}

function SourceUI_GetConVarString( name )
{
	local value = SourceUI_Setting( name, function( x ) { return GetConVarString( expect string( x ) ) } )
	return value == null ? "" : value
}

function SourceUI_GetWeaponInfoFileKeyField_Global( weapon, key )
{
	local all = level.sourceUI.weapons
	local name = SourceUI_String( weapon ).tolower()
	if ( name in all && key in all[ name ] )
		return all[ name ][ key ]
	return null
}

// The player's values, which the source kept on its servers. They start with what its own scripts give a new player.
function SourceUI_GetPersistentVar( name )
{
	local key = SourceUI_String( name ).tolower()
	if ( key in level.sourceUI.stored )
		return level.sourceUI.stored[ key ]
	SourceUI_Count( level.sourceUI.asked, key )
	local open = key.find( "[" )
	while ( key.len() > 0 && key[ key.len() - 1 ] == ']' && open != -1 )  // 1 of a list goes by the name of the list
	{
		local next = key.find( "[", open + 1 )
		if ( next == -1 )
		{
			key = key.slice( 0, open )
			break
		}
		open = next
	}
	foreach ( rule in level.sourceUI.storedRules )
	{
		if ( key.len() >= rule.end.len() && key.slice( key.len() - rule.end.len() ) == rule.end )
			return rule.value
	}
	return 0
}

function SourceUI_SetPersistentVar( name, value )
{
	level.sourceUI.stored[ SourceUI_String( name ).tolower() ] <- value
}

// A list of the source's stored values: its names from the data of the mod, or the keys of a table of its scripts.
function SourceUI_List( name )
{
	local lists = level.sourceUI.lists
	if ( !( name in lists ) )
	{
		SourceUI_Missing( "the list " + name )
		lists[ name ] <- { names = [], grows = false, numbered = false, read = -1, [ "from" ] = null }
	}
	local list = lists[ name ]
	if ( list[ "from" ] != null )
	{
		local table_ = list[ "from" ]()
		if ( table_ != null && table_.len() != list.read )
		{
			list.names = []
			foreach ( key, value in table_ )
				list.names.append( key )
			list.names.sort()
			if ( list.numbered ) // an enum: its own order, without the names that stand for nothing
			{
				local sorted = []
				for ( local i = 0; i < table_.len(); i++ )
				{
					foreach ( entry in list.names )
					{
						if ( table_[ entry ] == i )
							sorted.append( entry )
					}
				}
				list.names = sorted
			}
			list.read = table_.len()
		}
	}
	return list
}

function SourceUI_PersistenceGetEnumCount( name )
{
	return SourceUI_List( name ).names.len()
}

function SourceUI_PersistenceGetEnumItemNameForIndex( name, at )
{
	local names = SourceUI_List( name ).names
	if ( type( at ) != "int" )  // a stored value that was never set
		return ""
	return at >= 0 && at < names.len() ? names[ at ] : ""
}

function SourceUI_PersistenceGetEnumIndexForItemName( name, item )
{
	return SourceUI_List( name ).names.find( item )
}

function SourceUI_PersistenceEnumValueIsValid( name, item )
{
	local list = SourceUI_List( name )
	if ( list.names.find( item ) != -1 )
		return true
	if ( list.grows )
		list.names.append( item )
	return list.grows
}

function SourceUI_PersistenceGetArrayCount( name )
{
	if ( name in level.sourceUI.counts )
	{
		local count = level.sourceUI.counts[ name ]
		return type( count ) == "function" ? count() : count
	}
	SourceUI_Missing( "the length of the list " + name )
	return 0
}

// The server of the source told the menus something this way. Its functions run here too, so the menus get it at once.
function SourceUI_Remote()
{
	local remote = {}
	remote.CallFunction_UI <- function( player, name, a = null, b = null, c = null )
	{
		local given = []
		foreach ( value in [ a, b, c ] )
		{
			if ( value != null )
				given.append( value )
		}
		SourceUI_Call( name, given )
	}
	remote.CallFunction_NonReplay <- function( player, name, a = null, b = null, c = null )
	{
		printt( "[Menus] client script: " + name )
	}
	return remote
}

// The first key of a command, as the source's engine names it.
function SourceUI_GetKeyBinding( command )
{
	SourceUI_Count( level.sourceUI.missing, "GetKeyBinding" )
	return ""
}

function SourceUI_TranslateTokenToUTF8( text )
{
	return Localize( SourceUI_Text( text ) )
}

function SourceUI_StopVideo()
{
	StopVideoOnAllChannels()
}

function SourceUI_GetCurrentPlaylistVarOrUseValue( name, value )
{
	return value
}

function SourceUI_GetPlaylistVarOrUseValue( playlist, name, value )
{
	return value
}

function SourceUI_KeyBindings_Apply( menu )
{
	// Season 3 stores a key when it is pressed
}

function SourceUI_KeyBindings_FillInCurrent( menu )
{
	KeyBindings_FillInCurrent( SourceUI_Inside( menu ) )
}

function SourceUI_KeyBindings_ResetToDefault( menu )
{
	KeyBindings_ResetToDefault( SourceUI_Inside( menu ) )
}

function SourceUI_VideoOptions_FillInCurrent( menu )
{
	VideoOptions_FillInCurrent( SourceUI_Inside( menu ) )
}

function SourceUI_VideoOptions_Apply( menu )
{
	VideoOptions_Apply( SourceUI_Inside( menu ) )
}

function SourceUI_VideoOptions_RejectNewSettings( menu )
{
	VideoOptions_RejectNewSettings( SourceUI_Inside( menu ) )
}

function SourceUI_VideoOptions_ResetResolutionList( menu )
{
	VideoOptions_ResetResolutionList( SourceUI_Inside( menu ) )
}

function SourceUI_VideoOptions_ResetToRecommended( menu )
{
	VideoOptions_ResetToRecommended( SourceUI_Inside( menu ) )
}

function SourceUI_GameRules()
{
	return { GetGameMode = function() { return SourceUI_GetConVarString( "mp_gamemode" ) } }
}

function SourceUI_RandomInt( least, most )
{
	return RandomIntRange( SourceUI_Int( least ), SourceUI_Int( most ) + 1 )
}

// Titanfall 1 gives the length of the sound in seconds, Season 3 a handle of it.
function SourceUI_EmitUISound( name )
{
	EmitUISound( SourceUI_String( name ) )
	return GetSoundDuration( SourceUI_String( name ) )
}

function SourceUI_SetXPForLevel( at, xp )
{
	level.sourceUI.levels[ at ] <- xp
}

function SourceUI_GetLevelForXP( xp )
{
	local reached = 1
	foreach ( at, needed in level.sourceUI.levels )
	{
		if ( xp >= needed && at > reached )
			reached = at
	}
	return reached
}

function SourceUI_MakePlayer()
{
	local player = {}
	player.s <- {}
	player.GetPersistentVar <- function( name ) { return SourceUI_GetPersistentVar( name ) }
	player.SetPersistentVar <- function( name, value ) { SourceUI_SetPersistentVar( name, value ) }
	player.GetGen <- function() { return SourceUI_GetPersistentVar( "gen" ) }
	player.GetRank <- function() { return SourceUI_GetPersistentVar( "ranked.currentRank" ) }
	player.GetLevel <- function() { return SourceUI_GetLevelForXP( SourceUI_GetPersistentVar( "xp" ) ) }
	player.Signal <- function( name ) : ( player ) { Signal( player, SourceUI_String( name ) ) }
	player.EndSignal <- function( name ) : ( player ) { EndSignal( player, SourceUI_String( name ) ) }
	player.WaitSignal <- function( name ) : ( player ) { WaitSignal( player, SourceUI_String( name ) ) }
	player.GetTeam <- function() { return SourceUI_GetTeam() }
	player.IsPlayer <- function() { return true }
	player.IsBot <- function() { return false }
	player.XPChanged <- function() {}
	player.GenChanged <- function() {}
	player.ClientCommand <- function( text ) { SourceUI_ClientCommand( text ) }
	player.GetPlayerName <- function() { return GetPlayerName() }
	return player
}

function SourceUI_GetLocalClientPlayer()
{
	return level.sourceUI.player
}

function SourceUI_GetPlayerArray()
{
	return [ level.sourceUI.player ]
}

function SourceUI_IsLocalClientPlayer( player )
{
	return player == level.sourceUI.player
}

// ---- what leaves the menus: the same call as in the source, and a line that says so

// A command that the source's server answered for the menus (a loadout is changed) is answered here by the same function.
function SourceUI_AddClientCommandCallback( name, run )
{
	level.sourceUI.commands[ name ] <- run
}

function SourceUI_ClientCommand( text )
{
	local words = split( SourceUI_String( text ), " " )
	if ( words.len() > 0 && words[ 0 ] in level.sourceUI.commands )
	{
		local run = level.sourceUI.commands[ words[ 0 ] ]
		local player = level.sourceUI.player
		local given = []
		for ( local i = 1; i < words.len(); i++ )
			given.append( words[ i ] )
		try
		{
			switch ( given.len() )
			{
				case 0:
					run( player )
					break
				case 1:
					run( player, given[ 0 ] )
					break
				case 2:
					run( player, given[ 0 ], given[ 1 ] )
					break
				case 3:
					run( player, given[ 0 ], given[ 1 ], given[ 2 ] )
					break
				case 4:
					run( player, given[ 0 ], given[ 1 ], given[ 2 ], given[ 3 ] )
					break
				default:
					run( player, given[ 0 ], given[ 1 ], given[ 2 ], given[ 3 ], given[ 4 ] )
			}
		}
		catch ( error )
		{
			SourceUI_Failed( "command " + words[ 0 ], error )
		}
		return
	}
	printt( "[Menus] command: " + text )
	ClientCommand( SourceUI_String( text ) )
}

function SourceUI_RunClientScript0( name, now )
{
	printt( "[Menus] client script: " + name )
}

function SourceUI_RunClientScript1( name, now, value )
{
	printt( "[Menus] client script: " + name + " " + value )
}

// ---- state

function SourceUI_PrintState()
{
	if ( !( "sourceUI" in level ) )
	{
		printt( "[Menus] not started" )
		return
	}
	local own = level.sourceUI
	printt( "[Menus] ready " + own.ready + ", working " + own.working + ", open " + own.opened.len() + ", elements with a function " + own.handlers.len()
		+ ", keys " + own.pressed.len() + ", stored values " + own.stored.len() )
	foreach ( menu in own.opened )
		printt( "[Menus]   open: " + SourceUI_Hud_GetName( menu ) )
	foreach ( place, count in own.failed )
		printt( "[Menus]   failed " + count + " times: " + place )
	foreach ( name, count in own.missing )
		printt( "[Menus]   not in Season 3, asked " + count + " times: " + name )
	foreach ( name, count in own.noPicture )
		printt( "[Menus]   no picture, asked " + count + " times: " + name )
	printt( "[Menus]   stored values that had none yet: " + own.asked.len() )
}

// Season 3 gives -1 for "not found", the source gave null.
function SourceUI_Find( list, what, start = null )
{
	local at = start == null ? list.find( what ) : list.find( what, start )
	return at == null || at < 0 ? null : at
}

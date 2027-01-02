untyped

// Shows the menus of the source game in place of Season 3's, and goes back to those at any time.
// The setting ~SETTING is empty (Season 3's menus), "all", or names of menus with a space between them. It can be changed while the game runs.
//
// The menus of the source keep their own list of open menus. For Season 3 all of them are 1 menu, the host: its Back is given to the source,
// and when the source has closed its last menu the host closes too. So the game never waits for a menu that is not there.
//
// The menus that stand in for one of Season 3 have buttons of their own that lead back to Season 3's menus (SourceUI_AddWaysOut).
//
// script_ui SourceUI_Open( "name" )   opens 1 menu of the source
// script_ui SourceUI_OpenEach()       opens every menu for a moment and says which ones fail
// script_ui SourceUI_Leave()          back to Season 3's menus
// script_ui SourceUI_PrintState()     what is open, what failed, what is missing

struct
{
	var    host
	bool   inside
	bool   off           // Season 3's menus stay until the setting changes
	string offSetting
	string levelName
	var    entry         // the one of SourceUI_Entries() that is shown, null for a menu opened by name
	int    backs
	float  lastBack
	array<float> entered
} file

// The game's own player list asks this for the rank picture of each row. No script of Season 3 answers it.
void function UICodeCallback_SetupPlayerListGenElements( table params, int gen, int rank, bool isPlayingRanked, int pilotClassIndex )
{
	if ( file.inside )
		SourceUI_Call( "UICodeCallback_SetupPlayerListGenElements", [ params, gen, rank, isPlayingRanked ] )
}

void function UICodeCallback_~MOD_ModInit()
{
	SourceUI_Begin()
}

void function SourceUI_Begin()
{
	thread SourceUI_MakeHost()
	AddUICallback_LevelShutdown( SourceUI_OnLevelShutdown )
	AddUICallback_OnDevMenuLoaded( SourceUI_OnDevMenu )
	printt( "[Menus] ~MOD is there. Setting ~SETTING: \"" + GetConVarString( "~SETTING" ) + "\"" )
}

void function SourceUI_MakeHost()
{
	// Some games start the mods before they make their own menus, some after. By the next frame the menus are there in each.
	WaitFrame()
	file.host = AddMenu( "~KEYS_Host", $"~HOST" )
	SourceUI_InitHost( file.host )
	thread SourceUI_Watch()
}

void function SourceUI_InitHost( var menu )
{
	AddMenuEventHandler( menu, eUIEvent.MENU_NAVIGATE_BACK, SourceUI_OnBack )
	AddMenuEventHandler( menu, eUIEvent.MENU_CLOSE, SourceUI_OnHostClosed )
}

void function SourceUI_OnDevMenu()
{
	SetupDevFunc( "~TITLE: on", void function( var unused ) { SetConVarString( "~SETTING", "all" ) } )
	SetupDevFunc( "~TITLE: off", void function( var unused ) { SetConVarString( "~SETTING", "" ) } )
	SetupDevFunc( "~TITLE: open each one", void function( var unused ) { SourceUI_OpenEach() } )
	SetupDevFunc( "~TITLE: state", void function( var unused ) { SourceUI_PrintState() } )
}

bool function SourceUI_IsWanted( string name )
{
	string setting = GetConVarString( "~SETTING" )
	if ( file.off && setting == file.offSetting )
		return false
	file.off = false
	if ( setting == "all" )
		return true
	return split( setting, " ," ).contains( name )
}

// Waits for Season 3 to open 1 of the menus that have one of the source for them.
void function SourceUI_Watch()
{
	while ( true )
	{
		WaitSignal( uiGlobal.signalDummy, "ActiveMenuChanged" )
		WaitEndFrame()
		SourceUI_Look()
	}
}

void function SourceUI_Look()
{
	var active = GetActiveMenu()
	if ( active == null || active == file.host || file.inside )
		return
	local entry = SourceUI_EntryFor( active )
	if ( entry == null || !SourceUI_IsWanted( expect string( entry.menu ) ) )
		return

	// Two menus that take turns without an end would lock the player out.
	while ( file.entered.len() > 0 && Time() - file.entered[ 0 ] > 1.0 )
		file.entered.remove( 0 )
	file.entered.append( Time() )
	if ( file.entered.len() > 3 )
	{
		SourceUI_GiveUp( "the menus changed " + file.entered.len() + " times in 1 second" )
		return
	}
	SourceUI_Enter( entry )
}

// stock: the menu of Season 3. menu: the one of the source for it
function SourceUI_EntryFor( active )
{
	foreach ( entry in SourceUI_Entries() )
	{
		if ( entry.stock in uiGlobal.menus && uiGlobal.menus[ entry.stock ] == active )
			return entry
	}
	return null
}

void function SourceUI_GiveUp( string why )
{
	file.off = true
	file.offSetting = GetConVarString( "~SETTING" )
	printt( "[Menus] Back to Season 3's menus: " + why )
	SourceUI_Leave()
}

bool function SourceUI_IsReady()
{
	SourceUI_Prepare()
	if ( !level.sourceUI.ready )
	{
		level.sourceUI.ready = true
		level.sourceUI.working = SourceUI_Load()
		printt( "[Menus] The scripts of the source are loaded, working: " + level.sourceUI.working )
	}
	if ( !level.sourceUI.working )
		SourceUI_GiveUp( "the scripts of the source did not start" )
	return SourceUI_Bool( level.sourceUI.working )
}

// entry: menu (name in the source), call (function of the source that opens it, or ""), close (Season 3's menu is closed first),
// fresh (menus that the source opens by itself when a level starts are closed first)
void function SourceUI_Enter( entry )
{
	if ( file.host == null || !SourceUI_IsReady() )
		return
	if ( entry.close )
		CloseActiveMenu()
	file.inside = true
	file.entry = "stock" in entry ? entry : null
	if ( GetActiveMenu() != file.host )
		AdvanceMenu( file.host )

	SourceUI_TellLevel()
	if ( entry.fresh )
		SourceUI_Forget()
	if ( entry.call != "" && level.sourceUI.opened.len() == 0 )
		SourceUI_Call( entry.call, [] )
	if ( level.sourceUI.opened.len() == 0 )
		SourceUI_Show( entry.menu )
	if ( level.sourceUI.opened.len() == 0 )
	{
		SourceUI_GiveUp( entry.menu + " did not open" )
		return
	}
	thread SourceUI_CloseWithTheLast()
}

// The source gets its data for a level from what the engine tells it at the start of 1.
void function SourceUI_TellLevel()
{
	string now = IsConnected() ? uiGlobal.loadedLevel : ""
	if ( now == file.levelName )
		return
	file.levelName = now
	if ( now != "" )
		SourceUI_OnLevel( now )
}

// The source has closed its last menu, or the setting no longer asks for this one: the host goes too.
void function SourceUI_CloseWithTheLast()
{
	int empty = 0
	while ( file.inside )
	{
		WaitFrame()
		if ( file.inside && file.entry != null && !SourceUI_IsWanted( expect string( file.entry.menu ) ) )
		{
			SourceUI_LeaveTo( SourceUI_StockToShow() )
			return
		}
		empty = level.sourceUI.opened.len() == 0 ? empty + 1 : 0
		if ( empty > 2 )
		{
			SourceUI_Leave()
			return
		}
	}
}

void function SourceUI_OnBack()
{
	int before = SourceUI_Int( level.sourceUI.opened.len() )
	var top = before > 0 ? level.sourceUI.opened[ before - 1 ] : null
	SourceUI_Call( "UICodeCallback_NavigateBack", [] )
	int after = SourceUI_Int( level.sourceUI.opened.len() )
	if ( after != before || ( after > 0 && level.sourceUI.opened[ after - 1 ] != top ) )
	{
		file.backs = 0
		return
	}
	// A menu that does not answer: 4 times Back within 2 seconds always leads out.
	file.backs = Time() - file.lastBack > 2.0 ? 1 : file.backs + 1
	file.lastBack = Time()
	if ( file.backs >= 4 )
	{
		file.backs = 0
		SourceUI_GiveUp( "Back was pressed 4 times and the menu stayed" )
	}
}

// The menu of Season 3 that was closed for the one of the source, "" when it is still open below the host.
string function SourceUI_StockToShow()
{
	return file.entry != null && file.entry.close ? expect string( file.entry.stock ) : ""
}

void function SourceUI_LeaveTo( string stock )
{
	SourceUI_Leave()
	if ( stock in uiGlobal.menus )
		AdvanceMenu( uiGlobal.menus[ stock ] )
}

// The source is about to show these buttons at the bottom of its menu: lists "pc" and "gamepad" of { label, func }.
function SourceUI_AddWaysOut( footer )
{
	if ( !file.inside || file.entry == null || level.sourceUI.opened.len() == 0 )
		return
	if ( SourceUI_Hud_GetName( level.sourceUI.opened[ level.sourceUI.opened.len() - 1 ] ) != file.entry.menu )
		return
	foreach ( way in SourceUI_WaysOut() )
	{
		string stock = expect string( way.stock )
		if ( stock != "" && !( stock in uiGlobal.menus ) || way.inLevel && ( !IsConnected() || IsLobby() ) )
			continue
		bool off = expect bool( way.off )
		footer.pc.append( { label = way.label, func = function( button ) : ( stock, off ) { thread SourceUI_TakeWayOut( stock, off ) } } )
	}
	// The source looks into the list for the gamepad at the place of each button for the mouse.
	while ( footer.gamepad.len() < footer.pc.len() )
		footer.gamepad.append( { label = "" } )
}

void function SourceUI_TakeWayOut( string stock, bool off )
{
	WaitFrame()  // the button is done first
	if ( !file.inside )
		return
	string next = stock != "" ? stock : SourceUI_StockToShow()
	if ( off )
		SetConVarString( "~SETTING", "" )
	SourceUI_LeaveTo( next )
}

void function SourceUI_Leave()
{
	if ( !file.inside )
		return
	SourceUI_Forget()
	SourceUI_CloseAll()
	SourceUI_LetGo()
	file.inside = false
	if ( GetActiveMenu() == file.host )
		CloseActiveMenu()
	printt( "[Menus] Season 3's menus have the screen again" )
}

// Season 3 closes every menu by itself, as when a level ends.
void function SourceUI_OnHostClosed()
{
	if ( !file.inside )
		return
	SourceUI_Forget()
	SourceUI_CloseAll()
	SourceUI_LetGo()
	file.inside = false
}

void function SourceUI_OnLevelShutdown()
{
	if ( file.levelName != "" && "sourceUI" in level && level.sourceUI.working )
		SourceUI_Call( "UICodeCallback_LevelShutdown", [] )
	file.levelName = ""
}

void function SourceUI_Open( string name )
{
	file.off = false
	local entry = { menu = name, call = "", close = false, fresh = true }
	if ( file.inside )
		SourceUI_Show( name )
	else
		SourceUI_Enter( entry )
}

// For tests: every menu of the source, 1 after the other.
void function SourceUI_OpenEach()
{
	thread SourceUI_OpenEach_Thread()
}

void function SourceUI_OpenEach_Thread()
{
	int good = 0
	int all = 0
	if ( !SourceUI_IsReady() )
	{
		printt( "[Menus] test done: the scripts of the source do not work, no menu was opened" )
		return
	}
	SourceUI_TellLevel()
	foreach ( name in level.sourceUI.testFirst )
		SourceUI_Call( name, [] )
	foreach ( name in SourceUI_MenuNames() )
	{
		if ( !SourceUI_HasMenu( name ) )
		{
			printt( "[Menus] test: the source makes no menu " + name + " here" )
			continue
		}
		SourceUI_Leave()
		WaitFrame()
		SourceUI_Prepare()
		if ( !SourceUI_TestState( name ) )
		{
			printt( "[Menus] test: the source does not open " + name + " with the data of this player" )
			continue
		}
		all++
		int failed = SourceUI_Int( level.sourceUI.failed.len() )
		SourceUI_Open( SourceUI_String( name ) )
		wait 0.5
		bool isOpen = level.sourceUI.opened.len() > 0
		if ( isOpen )
			SourceUI_PrintPlace( level.sourceUI.opened[ level.sourceUI.opened.len() - 1 ] )
		if ( isOpen && level.sourceUI.failed.len() == failed )
			good++
		printt( "[Menus] test " + name + ": " + ( isOpen ? "open" : "NOT open" ) + ", new failures " + ( level.sourceUI.failed.len() - failed ) )
	}
	SourceUI_Leave()
	printt( "[Menus] test done: " + good + " of " + all + " menus open without a failure that was caught. A SCRIPT ERROR between 2 of these lines belongs to the menu in the 2nd" )
}

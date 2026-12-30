# Script basics

[Back to the contents](README.md)

How scripts work in Season 3, what differs from other languages, and the mistakes that cost the most time. The functions are in [Script functions](script-functions.md).

## The 3 places a script runs

| Name | Where it runs | Use it for |
|---|---|---|
| SERVER | On the server | Rules, damage, spawning, NPCs, moving objects |
| CLIENT | On each player's computer | HUD, effects only that player sees, local sounds |
| UI | On each player's computer | Menus |

The 3 do not share variables. A function that exists in 1 may be missing in another. To send something from one to the other, see [Sending a message to a player](script-functions.md#sending-a-message-to-a-player).

1 file can hold code for several of them:

```
#if SERVER
	printt( "only on the server" )
#endif

#if CLIENT
	printt( "only on the player's computer" )
#endif
```

A listen server (a match you host yourself) runs all 3 on your computer. They are still separate.

## Loading a script: scripts.rson

A script file is only loaded when it is listed in `scripts/vscripts/scripts.rson`:

```
When: "SERVER || CLIENT"
Scripts:
[
	my_mod/sh_my_mod.gnut
]

When: "SERVER"
Scripts:
[
	my_mod/_my_mod.gnut
]
```

- The order in the file is the order of loading. A script can use what stands above it, so put yours after everything it uses.
- `When` can use: `SERVER`, `CLIENT`, `UI`, `SP`, `MP`, `DEV`, `LOBBY`, `MAP_` and the name of a map, `GAMEMODE_` and the name of a mode. Combine them with `&&`, `||` and `!`.
- `init.nut` always loads first. Do not list it.
- At most 1024 script files.

## Types

| Type | Example |
|---|---|
| `int` | `42` |
| `float` | `42.0` |
| `bool` | `true` |
| `string` | `"text"` |
| `vector` | `< 0, 0, 64 >` |
| `asset` | `$"mdl/dev/empty_model.rmdl"` |
| `entity` | a player, a door, a trigger |
| `array<int>` | `[ 1, 2, 3 ]` |
| `table<string, int>` | `{ red = 1, blue = 2 }` |
| `var` | anything. The type is only known when it runs |
| `entity ornull` | an entity or nothing |

Rules that surprise people:

- `1` is an `int` and `1.0` is a `float`. A function that wants a `float` in a list of options fails with `1`.
- `expect int( value )` says "I know this is an int". It does not convert. It stops with an error when it is something else.
- `int( value )` converts. Using it on something that is already an `int` is an error when the script is loaded.
- A struct is passed by reference: change it in a function, and the original changes too. `clone` copies only the first level.
- `array.find( x )` gives -1 when nothing is found. `string.find( x )` gives `null`.
- `array.remove( index )` keeps the order. `array.fastremove( index )` is faster and does not.
- There is no `local`. Write the type: `int count = 0`.
- You cannot call something stored in a `var` as a function. Give the variable a function type, such as `void functionref( entity )`.

## Functions

```
void function HealPlayer( entity player, int amount = 25 )
{
	if ( !IsAlive( player ) )
		return

	int health = player.GetHealth() + amount
	player.SetHealth( minint( health, player.GetMaxHealth() ) )
}
```

A function is only known in its own file. To use it in others, write this at the top of the file:

```
global function HealPlayer
```

2 global functions with the same name are an error. Start your names with the name of your mod.

## Waiting and threads

A function that waits must run in a thread:

```
void function OpenLater( entity door )
{
	door.EndSignal( "OnDestroy" )

	wait 5.0
	door.Signal( "OpenNow" )
}

thread OpenLater( door )
```

| Line | What it does |
|---|---|
| `wait 2.5` | Waits 2.5 seconds |
| `WaitFrame()` | Waits until the next step of the game |
| `ent.WaitSignal( "Name" )` | Waits until somebody sends this signal to the entity |
| `ent.Signal( "Name" )` | Sends the signal |
| `ent.EndSignal( "Name" )` | Ends this thread when the signal comes |
| `RegisterSignal( "Name" )` | Must be called once before the signal is used |

Rules:

- Always write `ent.EndSignal( "OnDestroy" )` in a thread that uses an entity. If the entity is removed while you wait, the next line that touches it is an error.
- After a `wait`, check again: `IsValid( ent )` for any entity, `IsAlive( player )` for players and NPCs.
- A loop that never waits freezes the game. Put a `wait` or `WaitFrame()` in every `while ( true )`.
- To clean up however a thread ends, use `OnThreadEnd`. Never wait inside it.

```
OnThreadEnd(
	function() : ( effect )
	{
		if ( IsValid( effect ) )
			effect.Destroy()
	}
)
```

The names after the colon are copied at that moment. A later change of the variable is not seen inside.

## Flags

A flag is a named switch for the whole match, on the server.

```
FlagInit( "BridgeIsDown" )
FlagSet( "BridgeIsDown" )
FlagWait( "BridgeIsDown" )
if ( Flag( "BridgeIsDown" ) )
	printt( "down" )
```

`FlagInit` must come first, once. `FlagClear` turns it off, `FlagToggle` switches it, `FlagWaitClear` waits until it is off.

Entities in a map can use flags too:

| Key | What it does |
|---|---|
| `script_flag` | The flag that this trigger or object works with |
| `scr_flagTrueAny` | Works when at least 1 of these flags is on |
| `scr_flagTrueAll` | Works when all of these flags are on |
| `scr_flagFalseAny` | Works when at least 1 of these flags is off |
| `scr_flagFalseAll` | Works when all of these flags are off |

## The order when a map loads

1. The scripts are loaded, and your start function runs.
2. The entities of the map are created. Spawn callbacks run for each one.
3. Everything is there. `AddCallback_EntitiesDidLoad` runs.
4. Players connect.

So look for entities of the map in `AddCallback_EntitiesDidLoad`, not earlier:

```
global function MyMod_Init

void function MyMod_Init()
{
	AddCallback_EntitiesDidLoad( OnMapReady )
}

void function OnMapReady()
{
	foreach ( entity door in GetEntArrayByScriptName( "my_door" ) )
		printt( door.GetOrigin() )
}
```

### Who calls your start function

For a mod, the game looks for a global function with a fixed name and calls it: a prefix, the id of the mod and `_ModInit`. A period in the id becomes an underscore.

| Place | Name for a mod with the id `My.Mod` |
|---|---|
| SERVER | `CodeCallback_My_Mod_ModInit` |
| CLIENT | `ClientCodeCallback_My_Mod_ModInit` |
| UI | `UICodeCallback_My_Mod_ModInit` |

```
global function CodeCallback_My_Mod_ModInit

void function CodeCallback_My_Mod_ModInit()
{
	MyMod_Init()
}
```

For a map, the script of the map calls it.

## Match states

`GetGameState()` gives 1 of these. Use the name, such as `eGameState.Playing`.

| Number | Name | Meaning |
|---|---|---|
| 0 | `WaitingForCustomStart` | Waits for a script to start the match |
| 1 | `WaitingForPlayers` | Waits for players |
| 2 | `PickLoadout` | Players choose |
| 3 | `Prematch` | Countdown |
| 4 | `Playing` | The match runs |
| 5 | `SuddenDeath` | Extra time |
| 6 | `SwitchingSides` | Half time |
| 7 | `WinnerDetermined` | Somebody won |
| 8 | `Epilogue` | After the win |
| 9 | `Postmatch` | The end screen |
| 10 | `MapVoting` | Vote for the next map |

To run something when a state begins: `AddCallback_GameStateEnter( eGameState.Playing, OnMatchStart )`.

## Playlists

A playlist is a set of settings for a match: the mode, the maps, the number of players and hundreds of options.

```
int teams = GetCurrentPlaylistVarInt( "max_teams", 20 )
bool ticks = GetCurrentPlaylistVarBool( "loot_ticks_enabled", false )
```

- The second value is used when the playlist does not have the setting.
- The game looks in this order: a temporary override, the playlist, the mode, the default.
- A yes or no setting must be `1` or `0`. `true` does not work.
- A number that cannot be read gives a warning and the default.
- `max_players` adds 5 reserved places on top.

All names: [Playlist settings](lists/playlist-settings.md).

## Datatables

A datatable is a table that a script can read. As a text file it is a CSV. The last row holds the types: `bool`, `int`, `float`, `vector`, `string`, `asset` or `asset_noprecache`.

```
var table = GetDataTable( $"datatable/my_table.rpak" )
int row = GetDataTableRowMatchingStringValue( table, GetDataTableColumnByName( table, "name" ), "crate" )
int count = GetDataTableInt( table, row, GetDataTableColumnByName( table, "count" ) )
```

`GetDataTableColumnByName` and the row search give -1 when nothing is found. Check for it.

## Common errors

| Message or problem | Usual cause |
|---|---|
| A name is not known when loading | The script that has it loads later, or runs in another place (SERVER, CLIENT, UI) |
| An entity is not valid | It was removed while the thread waited |
| The match ends when a lift moves | The times to speed up and slow down are longer than the move. See [Speed and time of a mover](units-and-formulas.md#speed-and-time-of-a-mover) |
| The client loses the connection after a message | The message was not registered in the same way on both sides |
| An error about an option of `TakeDamage` | `1` where a `float` such as `1.0` is needed |
| Damage information is not valid | It was used after the damage callback had ended |

To see all errors in 1 run, start the game with `+fatal_script_errors 0`. See [Launch options](launch-and-console.md#launch-options).

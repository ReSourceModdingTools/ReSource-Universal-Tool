# Launch options, console and mod files

[Back to the contents](README.md)

How to start the game for testing, the console commands that help, and how the files of a mod are laid out.

## Launch options

| Option | What it does |
|---|---|
| `-dev -devsdk -developer` | Developer mode. Needed for most of this page |
| `+map mp_my_map` | Starts this map |
| `+launchplaylist survival_dev` | Starts this playlist |
| `+fatal_script_errors 0` | A script error does not stop the game. All errors are in the log. Needs developer mode |
| `-modsystem_disable` | Starts without mods |
| `-modsystem_debug` | Writes to the log why a mod is on or off |

Any console setting can be set at the start with a `+` before it, such as `+sv_cheats 1`.

`+fatal_script_errors 0` is for finding errors. The errors must still be fixed.

## Commands

| Command | What it does |
|---|---|
| `map <name>` | Loads a map |
| `launchplaylist <name>` | Starts a playlist. The name has at most 31 characters |
| `reload` | Loads the current map again |
| `give <item>` | Gives a weapon |
| `status` | The server and its players |
| `picker` | Shows the name of what you look at. Use it again to turn it off |
| `ent_fire <target> <action> <value> <delay>` | Sends an input to an entity |
| `ent_create <class>` | Makes an entity |
| `ent_remove` | Removes what you look at |
| `ent_text`, `ent_bbox`, `ent_messages` | Shows facts, the box, or the inputs and outputs of an entity |
| `weapon_reparse` | Reads the weapon files again |
| `aisettings_reparse` | Reads the NPC settings again |
| `playerSettings_reparse` | Reads the player settings again |
| `modsystem_list` | Lists the mods |
| `script <code>` | Runs script code on the server |
| `script_client <code>` | Runs script code on your computer |
| `exec <file>` | Runs a list of commands |
| `bind <key> <command>`, `unbind <key>` | Puts a command on a key |

`give`, `picker` and the commands that start with `ent_` need `sv_cheats 1`. `map`, `launchplaylist`, `reload` and `status` need the launch option `-devsdk`.

Example: `ent_fire my_door open "" 2` opens the door with the `targetname` `my_door` after 2 seconds.

Example: `script printt( GetPlayerArray()[0].GetOrigin() )` writes the place of the first player to the console.

`script_client` cannot change things that belong to the server. That is an error (seen in the game).

## Settings for testing

| Setting | What it does |
|---|---|
| `sv_cheats 1` | Allows the settings below that count as cheats |
| `host_timescale 0.3` | Slow motion. 1 is normal (seen in the game) |
| `mp_enablematchending 0` | The match does not end |
| `sv_gravity` | Gravity of the world |
| `cl_showpos 1` | Shows your place |
| `cl_showfps` | 1 frames per second, 2 smooth, 3 server, 4 shows it and writes it to a log. From the help text of the game, not checked |
| `cl_drawhud 0` | Hides the HUD |
| `fps_max` | Most frames per second. -1 is that of your screen. 0 gives 300, although the help text of the game says it is no limit |
| `thirdperson_override` | -1 off, 0 first person, 1 third person |
| `ai_ainRebuildOnMapStart 1` | Builds the AI graph again when the map loads, loads the map once more and goes back to 0. 2 builds it at every load |

Do not use `Test_RandomizeInPVS` and `sv_writeSendTableStreamFile`. Both end the game with an error.

## See what you cannot see

First: `sv_cheats 1`. The drawings also need `enable_debug_overlays 1`, which is the default.

| Setting | What it shows |
|---|---|
| `enable_debug_text_overlays 1` | Names |
| `navmesh_draw_enable 1` | Where NPCs can walk |
| `ai_debug_tasks 1` | What NPCs are doing |
| `mat_fullbright 1` | The map without light and shadow |
| `r_drawworld` | 0 nothing, 1 only solid, 2 only see-through, 3 both. From the help text of the game, not checked |
| `r_drawparticles 0` | Hides effects |
| `fog_enable 0` | Hides fog. Needs `map_settings_override 1` |

## The log

Each start makes a new folder in `platform/logs`. `message.log` in the newest one has all messages. Look for the first error, not the last: the others often follow from it.

## The files of a mod

```
mods/
	my_mod/
		mod.vdf
		paks/Win64/preload.rson
		paks/Win64/my_mod.rpak
		scripts/vscripts/scripts.rson
		scripts/vscripts/my_mod/_my_mod.gnut
		scripts/audio/banks.rson
		maps/
```

`mods` is in the folder of the game, next to `platform`.

### mod.vdf

```
"Mod"
{
	"name"         "My mod"
	"id"           "My.Mod"
	"author"       "Me"
	"version"      "1.0.0"
	"description"  "What it does"
}
```

- All 5 are needed, and none may be empty.
- The id has at least 4 characters: letters, periods and underscores. A mod with a digit in its id is skipped.
- 2 mods must not have the same id. The first one found is used. A period and an underscore count as the same.
- `ConVars` can add console settings. `LocalizationFiles` adds texts. `PakLoadOnPlaylists` limits the RPAKs to some playlists. Without it, they load in every playlist.

### preload.rson

```
Paks:
[
	my_mod.rpak
]
```

### Turning mods on and off

`mods/mods.vdf` lists the ids: 1 is on, 0 is off.

```
"ModList"
{
	"My.Mod" "1"
}
```

A mod that is not in the list is on. The game writes this file again at each start, so comments in it are lost.

### Rules

- Never keep a backup of a mod inside `mods`. It has the same id, and the game may load the old one.
- When 2 mods have the same file, the mod that is found first wins.
- A loose file of a mod does not replace a file of the game with the same path. The file of the game wins.
- Never change the files of the game itself. Put your work in a mod.

## When a map does not start

| What you see | Cause |
|---|---|
| "Failed to load the vpk" | The mod of the map is off in `mods.vdf` (seen in the game) |
| You fall through the floor | The map has no collision for your body size (seen in the game) |
| A surface shows only from below | It faces the wrong way (seen in the game) |
| The game crashes while loading | More than 8192 combinations of material and light page (seen in the game). See [Limits](limits.md#maps) |
| Everything is pink in the distance | The `cloudmask` texture is missing (seen in the game) |
| It stops and names an `.ent` file | A file that the map names is missing |

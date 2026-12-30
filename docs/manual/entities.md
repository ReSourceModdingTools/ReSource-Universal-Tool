# Entities

[Back to the contents](README.md)

An entity is anything in a map that does something: a door, a light, a spawn point, a trigger. This page explains the keys they share, how to connect them, and what the common ones need.

- Every class with 1 line each: [Entity classes](lists/entity-classes.md).
- Areas that react to players: [Triggers](triggers.md).
- Names that must be spelled exactly: [Names the game looks for](hardcoded-names.md).

## Keys that every entity has

| Key | What it does |
|---|---|
| `classname` | What the entity is. The game creates it from this name |
| `origin` | Where it stands, as X Y Z |
| `angles` | How it is turned, as pitch, yaw, roll |
| `angle` | Only the turn left or right. The short form of `angles` |
| `targetname` | A name that other entities use to point at it |
| `script_name` | A name that scripts use to find it |
| `instance_name` | The name of the group it was placed with |
| `parentname` | The `targetname` of the entity it moves with |
| `spawnflags` | Yes or no options, added up in 1 number |
| `mins`, `maxs` | The size of its box: the lowest and the highest corner |
| `rendercolor32`, `renderamt` | Its tint and how solid it looks |
| `disableshadows` | 1 stops it from casting shadows |
| `link_guid` | Its own number, used by links |
| `link_to_guid_0`, `link_to_guid_1` and so on | A link to the entity with that number |
| `PassDamageToParent` | 1 gives the damage it takes to its parent |

Rules:

- A key name must be spelled exactly.
- There can be only 1 `worldspawn`.
- `editorclass` is a second class name. The game itself does not use it. Scripts do, to tell apart entities that share a `classname`.

## The 3 names and when to use each

| You want | Use | How a script reads it |
|---|---|---|
| Another entity points at this one | `targetname` | `ent.GetTargetName()` |
| A script finds this one | `script_name` | `GetEntByScriptName( "my_name" )` |
| A script treats a whole kind of thing the same way | `editorclass` | `AddSpawnCallbackEditorClass( ... )` |

`GetEntByScriptName` stops with an error when it finds 0 entities, or more than 1. When there can be several or none, use `GetEntArrayByScriptName`, which gives a list.

## Connecting entities

There are 5 ways to connect 2 entities. Which one works depends on the entity.

### By target

Entity A has the key `target`. Entity B has the same text as its `targetname`.

Example: a path. Point 1 has `targetname` `path_1` and `target` `path_2`. Point 2 has `targetname` `path_2`.

### By link

Entity A has `link_to_guid_0` with the number that B has in `link_guid`. A second link is `link_to_guid_1`, and so on. ReBuild writes these numbers for you when you connect 2 entities.

A script follows a link with `ent.GetLinkEnt()` for the first one and `ent.GetLinkEntArray()` for all.

### By parent

Entity A has `parentname` with the `targetname` of B. A then moves and turns with B.

In a script: `child.SetParent( parent )`, or `child.SetParent( parent, "ATTACHMENT_NAME" )` for a point on a model. `child.ClearParent()` ends it.

### By output

An output fires when something happens to an entity. A script can listen to it:

```
trigger.ConnectOutput( "OnStartTouch", OnTouched )

void function OnTouched( entity self, entity activator, entity caller, var value )
{
	printt( "touched by", activator )
}
```

The field of an output in a map holds at most 255 bytes of text. ReBuild does not let an output of a map call the input `CallScriptFunction`.

### By script

A script finds both and does what you want. This is the way to go for everything the other 4 cannot do. See [Script functions](script-functions.md).

## Models: prop_static, prop_dynamic and the others

| Class | Use it for |
|---|---|
| `prop_static` | Scenery that never changes. It is built into the map and scripts cannot find it |
| `prop_dynamic` | A model that is animated, moved, used or found by a script |
| `prop_physics` | A model that falls and can be pushed |
| `prop_script` | A model that a script controls, such as a deployed object |
| `prop_door` | A hinged door |

`prop_dynamic` needs:

- `model`: the path of the model, starting with `mdl/` and ending with `.rmdl`.
- `solid`: 6 uses the collision of the model. 0 lets everything pass.
- `DefaultAnim`: the animation it starts with. `DefaultCycle` sets the start point from 0 to 1, and is only read when `DefaultAnim` is not empty.

`prop_static` with `solid` 6 also uses the collision of the model. A model without collision never blocks a player, whatever `solid` says.

## Doors

| Kind | What you place |
|---|---|
| Hinged door | `prop_door` at the hinge, not at the middle |
| Double door | 2 `prop_door`, each hinge 60 units from the middle, turned 180 degrees from each other |
| Plain door that a script opens | `prop_dynamic` with `script_name` `survival_door_plain` |
| Sliding door | `prop_dynamic` with `script_name` `survival_door_sliding` |
| Door chosen by the model and the game mode | `prop_dynamic` with `script_name` `survival_door_model` |

A `prop_door` can have only 1 partner. A door has 30 health when the playlist does not set another number.

### Vault

A loot vault needs 3 things: `LootVaultDoor`, `LootVaultDoorRight` (both `prop_door`) and `LootVaultPanel` (`prop_dynamic`), as `script_name`. The panel must be within about 122 units of the door. ReBuild has a preset that places all 3.

A player needs a vault key to open it. The ReBuild preset "vault key" makes one appear.

### Lab door

`prop_door` with `script_name` `CausticLabDoor`, and a panel (`prop_dynamic`) with `script_name` `CausticLabAccess`. Only Caustic and Wattson can use the panel. It opens every lab door of the map, once.

## Loot

| Thing | What it needs |
|---|---|
| Loot bin | `prop_dynamic`, `script_name` `survival_lootbin`, model `mdl/props/loot_bin/loot_bin_01_animated.rmdl` |
| Loot tick | `info_target`, `script_name` `static_loot_tick_spawn`. The game picks up to 12 of them at random and puts each tick 50 units above. The playlist must have `loot_ticks_enabled` |
| Vault key | The ReBuild preset |

What a bin holds is decided by the loot tables of the game mode, not by the map.

## Movement helpers

### Zipline

A zipline is a `zipline` and a `zipline_end` that are linked.

| Key | What it does |
|---|---|
| `ZiplineSpeedScale` | Speed. 1 is normal |
| `ZiplineAutoDetachDistance` | A distance in units from the end where the player lets go. The game also refuses a grab too close to that end. How the 2 distances are worked out is [not confirmed](gaps.md#not-known) |
| `ZiplineVertical` | 1 for a zipline that goes straight up |
| `ZiplinePreserveVelocity` | 1 lets the player keep the speed after letting go |
| `ZiplineBreakable` | 1 makes it breakable |
| `ZiplineFadeDistance` | How far away it can be seen |
| `ZiplineDropToBottom` | 1 lets the rope hang to the ground |
| `Material`, `Width` | How the rope looks |

In Season 3 the ends also need rest points: keys that start with `_zipline_rest_point_`, each with a position along the rope. ReBuild writes them when it exports.

### Hanging rope

2 points (`move_rope` and `keyframe_rope`) that are linked. `Slack` sets how much it hangs. `ZiplineAutoDetachDistance` is 150 in the ReBuild preset.

### Jump pad

`prop_dynamic` with `editorclass` `script_survival_jumppad` and the jump pad model. It works only when the playlist turns jump pads on.

### Geyser

`info_target` with `script_name` `geyser_jump`, and above it a `trigger_multiple` with `editorclass` `trigger_skydive`.

### Jump tower

A vertical zipline with `script_name` `skydive_tower` or `jump_tower`, and at the top a `trigger_multiple` with `editorclass` `trigger_skydive`.

## Moving things

| You want | Use |
|---|---|
| Something that turns all the time, or to an angle | `script_mover_lightweight` with `editorclass` `script_rotator` |
| A platform that tips when a player stands on it | `editorclass` `script_seesaw`, limit `script_pitch_limit` (50) |
| A platform that follows points | `script_mover` and points: `info_target` with `editorclass` `script_mover_path` |
| A train | `script_mover` with `script_mover_train_node` points |

### Keys of a rotator

| Key | What it does |
|---|---|
| `rotation_axis` | `yaw`, `pitch` or `roll` |
| `rotate_forever_speed` | Degrees per second, without end |
| `rotate_to_degrees` | Turn to this angle instead |
| `rotate_to_time`, `rotate_to_ease` | How long that takes, and how soft it starts and stops |
| `rotate_to_return_delay` | Seconds until it turns back. -1 is never |
| `rotate_to_loop_time` | Seconds until it does it again. -1 is never |

An angle above 180 goes the short way round. To turn 270 degrees, use 2 steps.

### Keys of a path point

| Key | What it does |
|---|---|
| `path_speed` | Speed in units per second. 100 for a mover and 300 for a train when it is not set |
| `path_wait` | Seconds to wait at this point |
| `ease_to_node`, `ease_from_node` | 1 slows down before the point, or speeds up after it |
| `teleport_to_node` | 1 jumps to this point |
| `perfect_circular_rotation` | 1 goes round in a real circle between the points |
| `scr_flag_set`, `scr_flag_clear` | Turns a flag on or off when it arrives |
| `scr_flag_wait`, `scr_flag_wait_clear` | Waits until a flag is on or off |
| `switchtrack_flag` | Takes the other track when this flag is on |

A train needs room to brake: see [Brake distance](units-and-formulas.md#brake-distance).

## Things a player can use

An entity becomes usable in a script:

```
void function MakeButton( entity button )
{
	button.SetUsable()
	button.SetUsableByGroup( "everyone" )
	button.SetUsePrompts( "Hold %use% to open", "Press %use% to open" )
	AddCallback_OnUseEntity( button, OnButtonUsed )
}

void function OnButtonUsed( entity button, entity player, int useInputFlags )
{
	printt( player, "used the button" )
}
```

- Groups for `SetUsableByGroup`: `pilot`, `titan`, `owner`, `friendlies`, `enemies`, `everyone`.
- The first text of `SetUsePrompts` is for players who hold the key, the second for players who press it.
- `button.UnsetUsable()` ends it.
- `useInputFlags` says how it was used: `USE_INPUT_DEFAULT` 1, `USE_INPUT_LONG` 2, `USE_INPUT_ALT` 4.
- On a keyboard, 1 short tap of the use key also sends the long use. The game itself has no timer for holding. A real hold is made by script with `ExtendedUse`.
- While the key is held, the use repeats every 0.7 s.

ReConnect does all of this without a script. See [Interactions and scenes](steps/interactions-and-scenes.md).

### Holding a key for some time

`ExtendedUse` waits 1 second when its settings do not say otherwise. It stops when the player lets go, moves more than 64 units, looks at another target or enters the void.

Times that the game uses: 0.3 s swap an item, 4.5 s revive, 5 s respawn beacon, 6 s supply ship, 7 s mobile respawn beacon, 9 s revive yourself. A player can revive another one from up to 112 units.

## Spawn points

| Class | What it does |
|---|---|
| `info_player_start` | The first place the game tries |
| `info_spawnpoint_human_start` | Start points of a team. One is picked at random when there is no `info_player_start` |
| `info_spawnpoint_human` | Points to come back at during the match |

Put them a little above the floor, with room for a player who is 80 units high.

## Arrivals

ReBuild has 2 arrivals. The dropship comes when a player presses a button and takes 21 seconds. The flyer comes by itself and takes 5 seconds. Both can repeat.

## Effects and decals in a map

- `info_particle_system` shows an effect. `effect_name` must match the name of the effect exactly, with the same capital letters.
- `infodecal` does nothing in Season 3. Use the decal tool of ReBuild.
- `func_brush` is not supported by ReBuild. Use a brush that you turn into a moving object, or a `prop_dynamic`.

## Limits of entities

See [Limits: maps](limits.md#maps).

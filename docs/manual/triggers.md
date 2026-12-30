# Triggers

[Back to the contents](README.md)

A trigger is an area that you cannot see. It reacts when something enters it. This page lists every kind, its keys and what it needs.

What a trigger does was read from the game's code and scripts. Most of the settings on this page were not tested one by one in the game. Test yours.

## The 4 ways a trigger does something

1. The class does it by itself, such as `trigger_push`.
2. A script of the game looks for the class or the `editorclass`, such as `trigger_flag_set`.
3. Its outputs start something else.
4. Your own script listens to it.

If none of the 4 is true, the trigger does nothing. A class name alone is no proof that something reacts to it.

## Triggers in a script

```
entity trigger = CreateTriggerCylinder( < 0, 0, 0 >, 200, 128, 16 )
trigger.SetEnterCallback( OnEnter )
trigger.SetLeaveCallback( OnLeave )

void function OnEnter( entity trigger, entity ent )
{
	if ( ent.IsPlayer() )
		printt( ent, "came in" )
}

void function OnLeave( entity trigger, entity ent )
{
	printt( ent, "left" )
}
```

The numbers of `CreateTriggerCylinder` are the centre, the radius, the height above and the height below. For a trigger of the map, find it with `GetEntByScriptName` and set the same 2 callbacks.

## Plain triggers

These 15 classes are the same thing with different names. The game treats all of them as `trigger_multiple`. Only a script gives them a meaning.

`trigger_multiple`, `trigger_startpoint`, `trigger_spawn`, `trigger_flag_set`, `trigger_flag_clear`, `trigger_capture_point`, `trigger_player_flashlight_zone`, `trigger_player_flashlight_on`, `trigger_player_flashlight_off`, `trigger_weaponless`, `trigger_door`, `trigger_hardpoint`, `trigger_indoor_area`, `trigger_out_of_bounds`, `trigger_mp_spawn_zone`

The scripts of the game react to these classes: `trigger_multiple`, `trigger_once`, `trigger_hurt`, `trigger_out_of_bounds`.

## Kinds chosen with editorclass

Place a `trigger_multiple` and set `editorclass` to 1 of these 12. The scripts of the game do the rest.

| `editorclass` | What it does | Important keys |
|---|---|---|
| `trigger_spawn` | Spawns the spawners linked to it | |
| `trigger_flag_set` | Turns a flag on | `script_flag` |
| `trigger_flag_clear` | Turns a flag off | `script_flag` |
| `trigger_flag_touching` | The flag is on while something is inside | `script_flag` |
| `trigger_force_slide` | Makes players slide | |
| `trigger_teleporter` | Sends to another place | |
| `trigger_death_fall` | Kills who falls in | |
| `trigger_pve_zone` | An area for NPC fights. Its name is shown on screen | `zone_name` |
| `trigger_skydive` | Starts a skydive | `initial_vert_velocity`, `initial_fwd_velocity` |
| `info_hover_tank_nav_volume` | Area of a hover tank | |
| `trigger_deadly_fog` | Fog that hurts | |
| `trigger_warp_gate` | Phase runner tunnel between 2 places | `use_fixed_travel_time`, `fixed_travel_time`, `instant_travel`, `warp_travel_speed`, `start_active`, `active_time`, `activate_flag`, `should_teleport_to_first_node` |

## Special triggers

| Class | What it does | Its own keys |
|---|---|---|
| `trigger_hurt` | Damages what is inside | `damage`, `damageSourceName`, `damagetype`, `damagemodel`, `scriptDamageType`, `damageSourceId` |
| `trigger_push` | Pushes what is inside | `pushdir`, `pushspeed`, `alternateticksfix` |
| `trigger_teleport` | Moves to the `target` | `landmark`, `UseLandmarkAngles` |
| `trigger_look` | Fires when a player looks at a target | `FieldOfView`, `LookTime`, `timeout` |
| `trigger_proximity` | Measures the distance to a point | `measuretarget`, `radius` |
| `trigger_slip` | A slippery area. -1 is the default speed or acceleration | `slipSpeed`, `slipAcceleration` |
| `trigger_gravity` | Other gravity inside | `gravity` |
| `trigger_wind` | Wind | `Speed`, `SpeedNoise`, `DirectionNoise`, `HoldTime`, `HoldNoise` |
| `trigger_impact` | 1 hard push | `Magnitude`, `Noise`, `Viewkick` |
| `trigger_remove` | Removes what enters | |
| `trigger_no_grapple` | Area for no grapple | |
| `trigger_no_zipline` | Area for no zipline | |
| `trigger_auto_crouch` | Nothing in Season 3. Use `trigger_playermovement` | |
| `trigger_playermovement` | Changes how players move. See [Spawn flags](#spawn-flags) | `spawnflags` |
| `trigger_location` | Nothing. It only stores its keys. For a name on screen, use `trigger_pve_zone` | `location`, `precise` |
| `trigger_soundscape` | The sound of an area | See [Sound in a map](light-sky-sound.md#sound-in-a-map) |
| `trigger_brush` | A brush that lets through only what you choose | `InputFilter`, `DontMessageParent` |
| `trigger_cylinder`, `trigger_cylinder_heavy` | Round areas, made by scripts | |
| `trigger_point_gravity` | Pulls to a point, set by a script | |
| `trigger_multiple_clientside` | Only exists on the player's computer | |

- In `trigger_wind` the key is `Speed` with a capital S.
- `trigger_brush` and `trigger_multiple_clientside` do not have the shared keys below. `trigger_wind` has the filters and the spawn flags, but not `wait`.
- `trigger_indoor_area` needs navigation and an AI graph in the map. Its result was not checked in the game.

## Keys that triggers share

| Key | What it does |
|---|---|
| `target` | The entity it works on |
| `wait` | Seconds before it can fire again |
| `script_delay` | Seconds a script waits before it acts |
| `teamnumber` | The team it belongs to |
| `script_name`, `targetname`, `parentname` | See [Keys that every entity has](entities.md#keys-that-every-entity-has) |

### Who counts

These keys work only when `triggerFilterUseNew` is 1. Otherwise the spawn flags decide. A trigger with no filters and no spawn flags lets nobody in.

| Key | Values |
|---|---|
| `triggerFilterPlayer` | `all`, `none`, `pilot`, `titan` |
| `triggerFilterNpc` | `all`, `none`, or a kind such as `soldier` or `titan` |
| `triggerFilterPhaseShift` | `any`, `nonphaseshift`, `phaseshift` |
| `triggerFilterNpcOwnedByPlayer` | `any`, `owned`, `notowned` |
| `triggerFilterLifeState` | `any`, `alive`, `dead` |
| `triggerFilterTeamMilitia`, `triggerFilterTeamIMC`, `triggerFilterTeamNeutral`, `triggerFilterTeamBeast`, `triggerFilterTeamOther` | 1 or 0 |
| `triggerFilterPlayerDecoys`, `triggerFilterPlayerVehicles` | 1 or 0 |
| `triggerFilterNpcFlip` | 1 turns the NPC filter around: everything except that kind |
| `damagePilots`, `damageTitans` | 1 or 0, for triggers that hurt |

If a trigger does nothing, look at these first. A filter set to `none` is easy to miss.

### Spawn flags

| Bit | Value | What it does |
|---|---|---|
| 0 | 1 | Players count |
| 1 | 2 | NPCs count. Script pressure plates need both, so 3 |
| 2 | 4 | Things that can be pushed also count |
| 3 | 8 | Physics movers also count |
| 6 | 64 | Skips the filters for who counts. Later checks, such as alive or team, still apply |
| 7 | 128 | `trigger_push`: push once, then remove. `trigger_look`: remove after it fires or times out. `trigger_playermovement`: no automatic movement |
| 8 | 256 | `trigger_look`: the direction of movement counts as the look direction |
| 11 | 2048 | `trigger_playermovement`: players must crouch |
| 12 | 4096 | `trigger_push`: keep pushing physics objects. `trigger_playermovement`: players must walk |

## Outputs

| Output | Fires when |
|---|---|
| `OnStartTouch` | Something enters |
| `OnStartTouchAll` | The first one enters |
| `OnEndTouch` | Something leaves |
| `OnEndTouchAll` | The last one leaves |
| `OnTouching`, `OnNotTouching` | Answers to a question whether something is inside |
| `OnTrigger` | It fires |
| `OnHurt`, `OnHurtPlayer` | `trigger_hurt` hurts something, or a player |
| `OnTimeout` | `trigger_look` waited too long |
| `OnRemove` | `trigger_remove` removes something |
| `NearestEntityDistance` | `trigger_proximity` has a new distance |
| `ImpactForce` | `trigger_impact` pushes |

## The shape of a trigger

A trigger in a map is made from brushes. Up to 64 groups of brushes and 128 sides in each group were checked. Larger ones were not. 1 convex part has at most 255 corners and 255 faces.

Keep the shape simple. 1 box is better than a detailed shape.

# NPCs and navigation

[Back to the contents](README.md)

What an NPC needs to exist, to move and to fight. These facts were read from the game's code, scripts and maps. Most were not tested 1 by 1 in the game.

The NPC Intellect plugin adds a lot of behaviour. It is described in [NPC Intellect features](../npc_intellect_features.md) and [NPC Intellect scripting](../npc_intellect_scripting.md), and not repeated here.

## What an NPC needs

1. A class, such as `npc_soldier`.
2. A settings file: health, speed, model, weapon. The game finds it by the key `leveled_aisettings`, and by the class name when that key is empty. A script can choose another with `SetSpawnOption_AISettings`.
3. A model. It comes from the settings file. It must be in a loaded RPAK. A map does not carry NPC models by itself.
4. Navigation for its body size. Without it, the NPC stands still.

Settings files are in `scripts/aisettings/`. `classes.txt` lists all of them. A file can start from another one with `#base`. The key `BaseClass` says which NPC class it is.

## Navigation sizes

Navigation is made once per body size. Make only the sizes that your NPCs need.

| Size | Radius | Height | Highest step | Who |
|---|---|---|---|---|
| Small | 16 | 72 | 18 | Grunts, Spectres, Stalkers, ticks, pilots |
| Medium short | 40 | 72 | 18 | Prowlers |
| Medium | 48 | 150 | 32 | Reapers |
| Large | 60 | 235 | 80 | Titans |
| Extra large | 80 | 235 | 80 | Goliaths |

- The steepest slope is about 45.6 degrees.
- A door must be wider than 2 x the radius. Example: a Reaper needs more than 96 units, and 150 units of height.
- Build the navigation again after every change of floors, walls or doors.

## Links: how NPCs jump and climb

A link connects 2 places that are not joined by floor. The table shows the heights and distances of most links that Respawn made for the small size in King's Canyon. They were measured there and are not hard limits. ReBuild takes the first kind that fits, or else the closest.

| Kind | Height | Distance |
|---|---|---|
| 1 Small gap | 0 to 48 | 30 to 100 |
| 2 Low climb | 36 to 102 | 120 to 160 |
| 3 Medium gap | 0 to 112 | 160 to 220 |
| 7 Large gap | 0 to 89 | 830 to 1190 |
| 8 Wall climb | 50 to 176 | 80 to 200 |
| 9 Tall wall climb | 163 to 320 | 220 to 390 |
| 10 Building climb | 632 to 896 | 680 to 920 |
| 11 Short jump | 0 to 58 | 430 to 780 |
| 12 Medium jump | 353 to 592 | 660 to 900 |
| 13 Long jump | 260 to 596 | 850 to 1200 |
| 16 Long gap | 0 to 66 | 230 to 400 |
| 17 Long climb | 104 to 346 | 230 to 560 |
| 20 Steep climb | 208 to 367 | 230 to 390 |
| 21 High climb | 404 to 616 | 460 to 680 |

In ReBuild the radius of a link can be 1 to 512.

Example: a wall of 128 units with 100 units between the 2 points fits kind 8, a wall climb.

An NPC also needs the animation for it. A kind without a matching animation is not used.

## Guard duty and patrols

Needs the NPC Intellect plugin. Without it, the soldiers stay where they spawn.

| Class | What it is |
|---|---|
| `info_guard_post` | A place to stand guard. It looks where the point looks |
| `path_patrol_point` | A point of a patrol. `target` names the next point |

`rb_duty_for` says who may take it: the `targetname` or `script_name` of a soldier, or the name of a squad. Empty means anyone.

To make a round, let the last point name the first one.

NPCs can also be linked to a path without the plugin. Then the AI Patrols plugin must be on, or they can wander off.

## Squads

NPCs with the same `squadname` are 1 squad. What a squad shares was [not confirmed](gaps.md#not-known). In a script: `SetSpawnOption_SquadName( npc, "alpha" )` before the spawn.

## Distance to players

The game sorts the threats around a player into 3 rings: 1000, 2000 and 3000 units. They are not spawn distances. A script that spawns NPCs sets its own.

## When an NPC does nothing

1. Is its team hostile? 2 NPCs of the same team do not fight.
2. Does the map have navigation for its size?
3. Does it stand on the floor, not in a wall?
4. Is its model there? A missing model looks like an error or nothing at all.
5. Turn on the [help drawings](launch-and-console.md#see-what-you-cannot-see).

## Limits

See [Limits: NPCs](limits.md#npcs).

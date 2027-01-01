# NPC Intellect

1 native plugin for all NPC behavior of the Season 3 listen server. It is built from modules. A module that
cannot work in the running game switches itself off and says why in the log; the others keep working.

## Modules

Each module is 1 folder. They run in the order of `profile/hooks.json`.

- `debug`: the debug view. Lines in the world, topic texts per soldier and squad, counters, measures (reaction
  time, seconds in the open, share of shots from cover, the plugin's own time per tick), a recorder whose log a
  seeded run repeats line for line, and run checks. A check that no running module feeds is reported as SKIP, never
  as PASS. Off until `debug.json` switches it on.
- `member`: the behavior watchdog. It notices when an NPC keeps getting a bad outcome (idle in a fight, flipping
  between 2 schedules, repeated path failures, stuck on a route, weapon blocked, enemy out of reach) and makes it
  choose again. Each detector has a ladder of steps, so a second firing in a row does more than the first.
- `patrol`: keeps NPCs on linked patrol routes when 2 patrol points lie on the same navmesh polygon. Same behavior
  as `plugins/LinkedPatrolNavigation`. When that plugin is loaded too, this module stands down.
- `senses`: what a soldier notices and how fast: sight, hearing with error and delay, and which knowledge he may
  share.
- `knowledge`: what a soldier and his squad believe: threats with age and error, spoken reports, search, the alert
  ladder, habits of the player.
- `actuation`: what a soldier's body does: bursts and fire discipline, aim, weapon lowering, legs of a route,
  clips, grenades, melee, salute and guard post.
- `planner`: what 1 soldier decides to do next, from danger down to his own initiative, and the ready plan he
  falls back on.
- `script_bridge`: the plugin in the Squirrel VMs. See `docs/npc_intellect_scripting.md`.
- `comms`: orders and reports as spoken messages with a human delay, voices, hand signals, and the comms tap.
- `world`: places. Cover, exposure, routes, flanks, doorways and rooms, throws, dangers, influence. It reads
  `maps/ai/<map>.spatial` when the map has one and works the same data out at run time otherwise.
- `squad`: the squad as a whole. Rank and succession, plan choice and repair, roles, targets, covering fire,
  morale.
  Squads use an opponent's weak moments (a reload, a stun), cover each other's reloads and rides, and call for
  backup by radio. The call takes time, and stopping the caller stops it.
- `team`: more than 1 squad. Backup, link-up, merge and split, turned machines, the director.
- `remains`: the dead of a level: who died where, who found them, and the bodies the plugin can still pose. A soldier
  can also be left lying wounded instead of dying (`actuation.downable`).
- `part_pushes`: a push on 1 part of a dead body, from an explosion for one, moves that part, as in Titanfall 2.
  This game puts all of them on the hip.
- `hit_part`: a body is pushed at the part that was hit. The game tells the client the part 1 server frame after the
  push, too late for the ragdoll. Titanfall 2 has the same delay, so this goes beyond it.
- `ordnance`: soldiers pick a grenade for a purpose (kill, flush, deny, screen, stun, anti_armor, scan) from what the
  level has loaded. Throws are worked out ahead, friends are kept clear, and smoke hides what is behind it from the
  soldiers' route planning.
- `outfit`: each soldier gets a role, a weapon, a seniority and traits of his own by chance. Roles can have abilities
  and give things to those near them: a medic heals, a comms man keeps radios and machines safe.
  The weapons are the ported Titanfall 2 ones when the level has them, and those of this game otherwise.
  Specialists set things up through the `deploys` of `npc-tactics.json`: a drone that heals around its medic, amped
  walls, gas barrels at passages and corners which their owner shoots himself, and hacks of machines and Titans.
- `medic`: acts with the wounded and the dead, in stages, each with the clips of everybody who takes part.
- `repertoire`: which clip a soldier plays for a use, which face he makes, and which clips are never asked for.
- `idle`: what soldiers do while nothing happens. It lives in the folder `patrol`.
- `duty`: guard posts and patrol paths placed in the map, and who has them. Also in the folder `patrol`.
- `stealth`: executions of a soldier from behind.
- `security`: reports over the radio, alarms, and the props of a map that watch, make noise or can be hacked: cameras,
  laser gates, metal detectors, motion and sound sensors, consoles, panels, doors and loudspeakers. Soldiers mend what
  was hacked. A squad breaches a locked door as a team, looks into every corner behind a doorway and shares the sides
  by how many they are, and throws a few grenades off a wall into a dangerous room first.
- `ropes`: ropes down from heights soldiers cannot jump from, and ziplines they shoot. As shipped nobody uses them.

A module names what it needs in `hooks.json`. When a module cannot load, it and those that need it stand down and
the log says why. Modules reach each other through services (`Host::provide`, `service_of`) and through events
on the kernel's bus, never through each other's files.

## Folders

- `core`: game build identity, bindings reader, the hook table and the interface every module uses.
- `kernel`: seeded random streams, the event bus, the work queue with its time budget, the workers for game-free
  work, and the registry of everything script can reach. Jobs are ordered by due deadline, then by priority plus the
  relevance of the soldier they serve plus the time they waited. Entity traces and script calls never run on a
  worker.
- `data`: JSON reading shared by the modules, and the store of settings changed by script.
- 1 folder per module, named as the module. The planner lives in `member`.
- `profile`: the data files the plugin ships. They are installed to `platform/npc_intellect` in the game folder.
- `script`: a small script mod, installed to `mods/ResourceNpcIntellect`. It holds the functions the modules call for
  what the game only does in script: help that arrives, bodies, wounds, grenade weapons, outfits and executions.
- `../../foundation/ai_spatial`: the game-free spatial cores `world` is built on. Shared source, no run-time
  dependency.

## Script

Everything a module knows or does is registered once in the registry: properties with a getter and a setter (or
the reason why it cannot be set), queries, commands and events. `script_bridge` offers the whole registry to
script with 11 natives, so a new entry needs no script glue. The command `core.write_reference` writes the full
list to `platform/npc_intellect/script-reference.md`. Engine fields are opened by the `access` rows of
`bindings.json`. A setting of any data file can be read and changed by file and JSON pointer; changes last until
the game closes and the files on disk are never written.

    NpcIntellect_SetSetting( "security.json", "/alarm/radius", 9000 )
    NpcIntellect_SetSetting( "ropes.json", "/rappel/everyone", true )
    NpcIntellect_Set( "knowledge.suspicion", soldier, 60 )

A map marks its props by script name, listed as `names` in `security.json`, or its script calls
`NpcIntellect_AddSecurityProp`, `NpcIntellect_MarkArea`, `NpcIntellect_StartNoise` and `NpcIntellect_Intercom`. Doors of
a map's own scripts take part in breaches after `NpcIntellect_AddDoorKind`.

## Data files

Every address, offset, enum value, threshold and reaction is in these files. Nothing of it is in code.

- `bindings.json`: 1 entry per game image, found by time stamp and image size. It holds the functions the plugin
  calls or detours with the bytes that have to be there, global addresses, field offsets, enum values, the game's
  condition and schedule names in registration order and the writes that drop a schedule. A game image without an
  entry leaves the plugin inactive. A function whose bytes differ is never called or detoured.
- `hooks.json`: which modules run, in which order, and which functions each may use.
- `kernel.json`: seed, the share of the engine's think time the plugin may use, the weights that order jobs and the
  share of the machine's hardware threads its workers take (0 keeps all work on the game's thread).
- `debug.json`: the debug view, what is recorded and the run checks on counters and measures.
- `watchdog.json`: mode (`act` or `observe`), exemptions, detectors and their ladders. Thresholds count the NPC's
  own decisions or game seconds, never frames. It is read again at each level start.
- `patrol.json`: the 3 tolerances of the patrol repair.
- `senses.json`, `knowledge.json`, `alert.json`: noticing, memory, reports, search and the alert ladder.
  `senses.json` also holds the ranges, quiet weapons and what each wall material lets through; `alert.json` the memory
  that makes a soldier warier each time something happens near the same place.
- `actuation.json`, `fire.json`, `member.json`, `patrol-animation.json`: the body, fire control, the planner and
  the patrol clips.
- `captain.json`: the Shield Captain record, with the TF|2 source of each value.
- `world.json`: the spatial service.
- `npc-tactics.json`, `team.json`: squads, plans, morale, backup and the director.
- `comms.json`, `voice-rules.json`: messages, voices and which line fits which event.
- `ordnance.json`: the kinds of grenade and the purposes they serve.
- `outfit.json`: roles, weapons, seniority, traits and abilities.
  The Titanfall 2 weapons in `script/scripts/weapons` come first in every role. They only name a ported model over the
  weapon of this game, so they are used where those models are installed; elsewhere the weapon of this game is.
- `medic.json`: 1 row per act: who it is about, when, who else takes part, the stages with their clips.
- `repertoire.json`, `idle.json`, `stealth.json`: clips by use, idle life, executions.
- `duty.json`: guard posts and patrol paths: which classes and keys of the map are read, and how soldiers stand and
  walk there.
- `security.json`: reports, alarms, repairs, sensors, devices, loudspeakers, what the intercom and the soldiers say,
  noises, areas with their own suspicion, and things to throw that only make noise.
- `breach.json`: how a squad gets through a door, the methods, the grenades before it, and the corner checks.
- `ropes.json`: who may use ropes and ziplines, when it is worth it, and how they are made.
- `jolt.json`: the first sign of a hit on the screen of the player who hosts, before the server's clip arrives.
- `remains.json`: how long the dead are remembered and the script functions that keep and pose bodies.
- `ragdoll-log.json`: only when the game was started with `-dev`: a file in `platform/logs/ragdolls` with every body that
  falls. 1 JSON object per line: `start` (bones, limits in degrees, the `push` it
  began with), `sample` (angles, degrees over a limit, `apart` in
  game units, speeds) and 1 `summary` per body (worst joint at rest, `fall_*` for the whole fall, seconds until rest). `every_step`, off by default,
  adds a `step` row for each step of the physics at the start of a fall: bodies, forces, limits and contacts.
- `script-bridge.json`: which VM may do what, tasks handed to script, map keys.

Unknown keys are reported in the log with file and key. A file with a mistake is not used and the log names the
mistake; a running plugin keeps its previous settings.

## How the watchdog acts

1. A detector fires and asks the other modules for a plan (`request`). The planner answers `replan`,
   `change_position` and `safe_plan`. When it is not running or cannot answer, the fallback of the step runs.
2. `reselect` drops the running schedule the way the game does it itself, so the NPC chooses again in the same
   decision. `mask` also leaves the selector that led here out of that choice. `prefer` makes the next choice the
   schedule the step names.
3. The game's own reactions are never masked. They are read at run time from the block of the game's behavior
   files that runs before every state. If the masked choice leaves the NPC with nothing to do, the masks are
   lifted and the next decision is free.
4. 1 selector that takes turns between 2 schedules while the NPC attacks is an attack in its steps (a burst and the
   wait for the next one), not a flip.

An NPC type that has one of the yes or no settings in `own_behavior_without` of `actuation.json` off fights by the
behavior file of its type alone. The plugin does not take it over: no squad, no plan, no clip, no watchdog. The shipped
setting is `allow_use_cover`, the game's own `allowUseCover`: soldiers, Spectres and pilots have it, Titans, Reapers,
Stalkers, Prowlers and drones do not, as in Titanfall 2.

Set `"mode": "observe"` to log and count firings without changing anything.

## Build

`build.ps1` builds the DLL and needs `RUT_SDK_ROOT` for Detours. `build.ps1 -Tests` builds
`npc_intellect_tests.exe` without the SDK. Run it from the repo root; every line is PASS or FAIL. Tests are 1
file per subject, `tests/npc_intellect_<subject>_tests.cpp`. `-Jobs` sets how many compiler processes run and
`-CompileOnly` stops before linking.

`dev/npc_squad_test.gnut` holds console commands that try the features in game. It is not installed with the
plugin: put it in a mod of your own, list it in its `scripts.rson` for the SERVER, and type
`script DEV_NpcHelp()` in the console. `dev/dev_menu.gnut` (UI) puts it on the developer menu: Spawn NPCs spawns any NPC of
the level where you look, Looks has the skins, Tests has the tests. It reads its lists from the plugin. The bundled
mod Developer Menu (`modules/ReDeploy/bundled/dev-menu`) shows the entries and gives the weapons.
`dev/dev_level.gnut` (SERVER and CLIENT) tells the menu whether the level has doors and Spectre racks. Install the 3
files together, and call `DevLevel_Init()` in the ModInit of the SERVER and CLIENT and `DevMenu_Register()` in that of the UI.

## Adding a module

1. Add a folder with a class derived from `npci::Module` (`core/module.hpp`) and a factory function.
2. Add the factory to the table in `core/hook_table.cpp` and the sources to `build-profile.json`.
3. Add the module, what it needs and the functions it uses to `profile/hooks.json`, and what it reads of the
   game to `profile/bindings.json`.
4. Register its state, settings, commands and events in `Host::registry()` during `load`, and add
   `tests/npc_intellect_<module>_tests.cpp`.

A module never installs a detour itself. It asks the core with `Host::subscribe` during `load`.

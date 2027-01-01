# Script functions

[Back to the contents](README.md)

The functions you need most, by job. Each table says where the function may run: S is SERVER, C is CLIENT, U is UI.

- All native functions: [Native functions](lists/native-functions.md).
- All functions that tell you when something happens: [Callback functions](lists/callback-functions.md).
- Fixed values: [Constants](lists/constants.md).
- NPC Intellect has its own page: [NPC Intellect scripting](../npc_intellect_scripting.md).

"any" as a type means that the script does not check it.

## Players

| Function | Runs | What it does |
|---|---|---|
| `GetPlayerArray()` | S C | All players |
| `GetPlayerArray_Alive()` | S C | All living players |
| `GetPlayerArrayOfTeam( int team )` | S C | The players of a team |
| `GetPlayerByIndex( int index )` | S | 1 player by number |
| `GetLocalViewPlayer()` | C | The player whose view is shown |
| `GetLocalClientPlayer()` | C | The player at this computer |
| `IsAlive( entity ent )` | S C | True when it is valid and alive |
| `ent.IsPlayer()` | S C | True for a player |
| `DecideRespawnPlayer( entity player, bool giveLoadoutWeapons = true )` | S | Brings a player back |
| `player.SetMoveSpeedScale( float scale )` | S | Speed. 1.0 is normal |

`GetLocalViewPlayer` and `GetLocalClientPlayer` differ while you watch somebody else.

## Health and damage

| Function | Runs | What it does |
|---|---|---|
| `ent.GetHealth()`, `ent.GetMaxHealth()` | S C | Health now and at most |
| `ent.SetHealth( int health )` | S | Sets the health |
| `ent.SetMaxHealth( int health )` | S | Sets the most it can have. Do this before `SetHealth` |
| `ent.SetShieldHealth( int shield )` | S | Sets the shield |
| `ent.TakeDamage( int damage, entity attacker, entity inflictor, table options )` | S | Hurts it |
| `ent.SetInvulnerable()`, `ent.ClearInvulnerable()` | S | No damage, and damage again. They are counted: call the second as often as the first |
| `RadiusDamage( ... )`, `Explosion( ... )` | S | Damage around a point |

```
target.TakeDamage( 25, player, player, { damageSourceId = eDamageSourceId.damagedef_unknown, scriptType = DF_BYPASS_SHIELD } )
```

To react to damage or change it:

```
AddDamageCallback( "player", OnPlayerHurt )

void function OnPlayerHurt( entity victim, var damageInfo )
{
	entity attacker = DamageInfo_GetAttacker( damageInfo )
	float damage = DamageInfo_GetDamage( damageInfo )

	if ( attacker == victim )
		DamageInfo_SetDamage( damageInfo, damage * 0.5 )
}
```

| Function | What it gives |
|---|---|
| `DamageInfo_GetDamage( damageInfo )` | The damage |
| `DamageInfo_SetDamage( damageInfo, float damage )` | Changes it |
| `DamageInfo_GetAttacker( damageInfo )` | Who did it |
| `DamageInfo_GetInflictor( damageInfo )` | What did it, such as a grenade |
| `DamageInfo_GetHitGroup( damageInfo )` | The part of the body: [hit groups](hardcoded-lists.md#hit-groups) |
| `DamageInfo_GetDamageSourceIdentifier( damageInfo )` | The kind of weapon or cause |

`damageInfo` is only good inside the callback. After a `wait` it is not valid any more. Copy what you need first.

## Weapons

| Function | Runs | What it does |
|---|---|---|
| `player.GiveWeapon( string name, int slot, array<string> mods = null, bool deploy = true )` | S | Gives a weapon |
| `player.GiveOffhandWeapon( string name, int slot, array<string> mods = null )` | S | Gives an ability or grenade |
| `player.TakeWeapon( string name )`, `player.TakeWeaponNow( string name )` | S | Takes a weapon |
| `player.TakeOffhandWeapon( int slot )` | S | Takes an ability |
| `TakeAllWeapons( entity ent )` | S | Takes everything |
| `player.GetActiveWeapon( int slot )` | S C | The weapon in the hand. Use `eActiveInventorySlot.mainHand` |
| `player.GetOffhandWeapon( int slot )` | S C | The ability in a slot |
| `player.GetMainWeapons()` | S C | A list of the guns |
| `weapon.GetWeaponClassName()` | S C | The file name of the weapon |
| `weapon.HasMod( string mod )`, `weapon.GetMods()` | S C | Asks for mods |
| `weapon.AddMod( string mod )`, `weapon.RemoveMod( string mod )` | S C | Changes 1 mod |
| `weapon.SetMods( array<string> mods )` | S C | Replaces all mods |
| `weapon.SetWeaponPrimaryClipCount( int rounds )` | S C | Rounds in the magazine |

```
player.TakeWeaponNow( "mp_weapon_wingman" )
player.GiveWeapon( "mp_weapon_rspn101", WEAPON_INVENTORY_SLOT_ANY, [ "optic_cq_hcog_classic" ] )
```

`GetActiveWeapon` needs the slot. Without it the call is an error. The offhand slots are in [Offhand slots](hardcoded-lists.md#offhand-slots).

What a weapon script can do is in [Weapon callbacks](weapons.md#weapon-callbacks).

## Finding entities

| Function | Runs | What it does |
|---|---|---|
| `GetEntByScriptName( string name )` | S | The 1 entity with this name. An error when there are none or several |
| `GetEntArrayByScriptName( string name )` | S | All entities with this name |
| `GetEntArrayByClass_Expensive( string classname )` | S | All of a class. Slow: do not call it all the time |
| `GetNPCArray()` | S C | All NPCs |
| `GetNPCArrayByClass( string classname )` | S C | All NPCs of a class |
| `GetNPCArrayEx( string classname, int sameTeam, int enemiesOfTeam, vector origin, float maxDistance )` | S C | NPCs near a place. Use `TEAM_ANY` for any team |
| `GetClosest( array<entity> ents, vector origin, float maxDistance = -1.0 )` | S C | The closest of a list |
| `ArrayClosest( array<entity> ents, vector origin )` | S C | The list, sorted by distance |

## Creating things

| Function | Runs | What it does |
|---|---|---|
| `CreateEntity( string classname )` | S | Makes any entity. It is not in the world yet |
| `DispatchSpawn( entity ent )` | S | Puts it in the world |
| `CreatePropDynamic( asset model, vector origin, vector angles, int solid, float fadeDistance )` | S C | A model. On C only the first 3 |
| `CreateScriptMover( vector origin, vector angles )` | S | An invisible thing that can move. Attach others to it |
| `CreateTriggerCylinder( vector origin, int radius, int above, int below )` | S | A round trigger |
| `CreateZipLine( vector start, vector end )` | S | A zipline |
| `CreateLootBin( vector origin, vector angles )` | S | A loot bin |
| `SpawnGenericLoot( string item, vector origin, vector angles = < -1, -1, -1 >, int clipCount = 1 )` | S | An item on the ground. `clipCount` is the rounds in the gun or the size of the pile |
| `CreateShake( vector origin, float strength = 16, float frequency = 150, float time = 1.5, float radius = 2048 )` | S | Shakes the view of players near it |
| `ent.Destroy()` | S C | Removes it |

```
entity light = CreateEntity( "info_target" )
light.SetOrigin( < 0, 0, 128 > )
light.SetScriptName( "my_point" )
DispatchSpawn( light )
```

A model must be loaded before it is used. Write `PrecacheModel( $"mdl/my_model.rmdl" )` in the start function of your script. The same goes for `PrecacheWeapon` and `PrecacheParticleSystem`.

## Moving things

| Function | Runs | What it does |
|---|---|---|
| `ent.GetOrigin()`, `ent.SetOrigin( vector origin )` | S C | The place |
| `ent.GetAngles()`, `ent.SetAngles( vector angles )` | S C | The direction |
| `ent.GetForwardVector()` | S C | Where it looks, as a direction |
| `ent.GetVelocity()`, `ent.SetVelocity( vector velocity )` | S C | The speed and direction |
| `ent.SetParent( entity parent, string attachment = "" )` | S C | Moves along with another entity |
| `ent.ClearParent()` | S C | Lets go |
| `mover.NonPhysicsMoveTo( vector origin, float time, float speedUp, float slowDown )` | S C | Moves a script mover |
| `mover.NonPhysicsRotateTo( vector angles, float time, float speedUp, float slowDown )` | S C | Turns a script mover |

```
void function RaiseLift( entity lift )
{
	entity mover = CreateScriptMover( lift.GetOrigin(), lift.GetAngles() )
	lift.SetParent( mover )

	mover.NonPhysicsMoveTo( mover.GetOrigin() + < 0, 0, 480 >, 4.0, 0.5, 0.5 )
	wait 4.0
}
```

`speedUp` plus `slowDown` must not be more than `time`.

## Animation

| Function | Runs | What it does |
|---|---|---|
| `ent.Anim_Play( string animation )` | S C | Plays an animation |
| `ent.Anim_PlayOnly( string animation )` | S C | Plays it without moving the entity |
| `ent.Anim_Stop()` | S C | Stops it |
| `PlayAnim( entity ent, string animation, reference = null, tag = null )` | S C | Plays it and waits until it is over. Must run in a thread |
| `ent.LookupAttachment( string name )` | S C | The number of a point on the model |
| `ent.GetAttachmentOrigin( int attachment )`, `ent.GetAttachmentAngles( int attachment )` | S C | Where that point is |
| `ent.SetBodygroupModelByIndex( int group, int model )` | S C | Shows another part of the model |

## Effects

| Function | Runs | What it does |
|---|---|---|
| `PrecacheParticleSystem( asset effect )` | S C | Loads an effect. Do this at the start |
| `PlayFX( asset effect, vector origin )` | S | Plays an effect at a place |
| `PlayFXOnEntity( asset effect, entity ent, string attachment = "" )` | S | Plays it on an entity |
| `StartParticleEffectInWorld( int index, vector origin, vector angles )` | S C | Plays it by number |
| `StartParticleEffectOnEntity( entity ent, int index, int attachType, int attachment )` | S C | Plays it on an entity. On C it gives back a handle |
| `GetParticleSystemIndex( asset effect )` | S C | The number of a loaded effect |
| `EffectStop( entity effect )` | S | Stops an effect |
| `EffectStop( int handle, bool removeNow, bool playEnd )` | C | Stops an effect |
| `EffectSetControlPointVector( int handle, int point, vector value )` | C | Changes an effect while it plays |

The attach types are in [Effect attach types](hardcoded-lists.md#effect-attach-types).

## Sound

| Function | Runs | What it does |
|---|---|---|
| `EmitSoundOnEntity( entity ent, string sound )` | S C | Plays on an entity. On S it gives back the length in seconds |
| `EmitSoundOnEntityOnlyToPlayer( entity ent, entity player, string sound )` | S | Only 1 player hears it |
| `EmitSoundAtPosition( int team, vector origin, string sound )` | S C | Plays at a place. Use `TEAM_ANY` for everyone |
| `StopSoundOnEntity( entity ent, string sound )` | S C | Stops it |
| `FadeOutSoundOnEntity( entity ent, string sound, float time )` | S C | Fades it out |
| `EmitUISound( string sound )` | C U | Plays in menus or the HUD, without a place |

## HUD

| Function | Runs | What it does |
|---|---|---|
| `CreateCockpitRui( asset rui, int sortKey = 0 )` | C | Shows a widget on the HUD |
| `CreatePermanentCockpitRui( asset rui, int sortKey = 0 )` | C | The same, on the layer for things that always show |
| `CreateFullscreenRui( asset rui, int sortKey = 0 )` | C | A widget over the whole screen |
| `RuiSetString( rui, string argument, string value )` | C U | Changes a text. The same exists for `Int`, `Float`, `Bool`, `Float3`, `Image` and `GameTime` |
| `RuiTrackFloat( rui, string argument, entity ent, int kind )` | C | Keeps a number up to date by itself |
| `RuiDestroyIfAlive( rui )` | C | Removes it if it still exists |
| `RuiDestroy( rui )` | C | Removes it. An error when it is already gone |
| `AnnouncementMessageRight( entity player, string text, string subText = "" )` | C | A message on the right |
| `Dev_PrintMessage( entity player, string text, string subText = "", float time = 7.0 )` | S | A message for testing |
| `ScreenFade( entity player, int r, int g, int b, int a, float fadeTime, float holdTime, int flags )` | S | Fades the screen |

- The base screen of a widget is 1920 x 1080.
- `RuiSetFloat` does not take a number that is not real, such as the result of 0 / 0.
- `IsValid( rui )` does not tell you whether a widget still exists.

## NPCs

| Function | Runs | What it does |
|---|---|---|
| `CreateNPC( string class, int team, vector origin, vector angles )` | S | Any NPC. Call `DispatchSpawn` after it |
| `CreateSoldier( int team, vector origin, vector angles )` | S | A Grunt. The same exists for `Spectre`, `Stalker`, `SuperSpectre`, `Prowler` and `FragDrone` |
| `CreateNPCTitan( string settings, int team, vector origin, vector angles )` | S | A Titan |
| `SetSpawnOption_AISettings( entity npc, setting )` | S | Which settings it uses |
| `SetSpawnOption_Weapon( entity npc, string weapon, array<string> mods = [] )` | S | Its weapon |
| `SetSpawnOption_SquadName( entity npc, name )` | S | Its squad |
| `SetTeam( entity ent, int team )` | S | Its team |
| `npc.AssaultPoint( vector origin )` | S | Sends it to a place |
| `AssaultMoveTarget( entity npc, entity target )` | S | Sends it along linked points |
| `NPCFollowsPlayer( entity npc, entity player )` | S | It follows a player |
| `npc.SetEnemy( entity enemy )` | S | Its target |
| `npc.EnableNPCFlag( int flag )`, `npc.DisableNPCFlag( int flag )` | S | See [NPC flags](hardcoded-lists.md#npc-flags) |

```
entity guard = CreateSoldier( TEAM_IMC, origin, angles )
SetSpawnOption_Weapon( guard, "mp_weapon_rspn101" )
DispatchSpawn( guard )
```

The spawn options must be set before `DispatchSpawn`.

To spawn NPCs from spawners that you placed in the map, see [Spawn groups of NPCs from a script](npcs-and-navigation.md#spawn-groups-of-npcs-from-a-script).

## Looking along a line

```
TraceResults result = TraceLine( player.EyePosition(), player.EyePosition() + player.GetViewVector() * 2000, player, TRACE_MASK_SHOT )
if ( IsValid( result.hitEnt ) )
	printt( "looks at", result.hitEnt, "at", result.endPos )
```

| Function | Runs | What it does |
|---|---|---|
| `TraceLine( vector start, vector end, ignore = null, int mask = 0, int group = 0 )` | S C | Finds the first thing on a line |
| `TraceHull( vector start, vector end, vector mins, vector maxs, ignore = null, int mask = 0, int group = 0 )` | S C | The same with a box |
| `OriginToGround( vector origin )` | S C | The ground below a place |
| `PlayerCanSee( entity player, entity ent, bool trace, float degrees )` | S C | True when the player can see it |

The masks are in [Trace masks](hardcoded-lists.md#trace-masks).

## Reacting to events

Call these once, in the start function of your script.

| Function | Runs | Your function gets |
|---|---|---|
| `AddCallback_EntitiesDidLoad( func )` | S C | nothing |
| `AddCallback_OnClientConnected( func )` | S | `entity player` |
| `AddCallback_OnPlayerRespawned( func )` | S | `entity player` |
| `AddCallback_OnPlayerKilled( func )` | S | `entity victim, entity attacker, var damageInfo` |
| `AddCallback_GameStateEnter( int state, func )` | S C | nothing |
| `AddCallback_OnUseEntity( entity ent, func )` | S C | `entity ent, entity player, int useInputFlags` |
| `AddCallback_OnWeaponAttack( func )` | S | `entity player, entity weapon, string name, int ammoUsed, vector origin, vector direction` |
| `AddSpawnCallback( string classname, func )` | S | `entity ent` |
| `AddSpawnCallback_ScriptName( string name, func )` | S | `entity ent` |
| `AddSpawnCallbackEditorClass( string classname, string editorClass, func )` | S | `entity ent` |
| `AddCreateCallback( string classname, func )` | C | `entity ent` |
| `AddDamageCallback( string classname, func )` | S | `entity victim, var damageInfo` |
| `AddDamageCallbackSourceID( int source, func )` | S | `entity victim, var damageInfo` |
| `AddEntityCallback_OnDamaged( entity ent, func )` | S | `entity ent, var damageInfo` |
| `AddDeathCallback( string classname, func )` | S | `entity victim, var damageInfo` |
| `AddClientCommandCallback( string command, func )` | S | `entity player, array<string> args`, gives back `bool` |
| `AddCallback_OnClientScriptInit( func )` | C | `entity player` |

Do not write your own version of a `CodeCallback_` function that the game already has. Use the functions above. The only one you add yourself is the [start function of your mod](script-basics.md#who-calls-your-start-function).

## Sending a message to a player

### From the server to a player's computer

1. Register the function in the same way on the server and on the client, in the part of the script that registers network functions:

```
Remote_RegisterClientFunction( "ServerCallback_MyMod_Score", "int", 0, 999 )
```

2. On the client, the function must be global:

```
global function ServerCallback_MyMod_Score

void function ServerCallback_MyMod_Score( int score )
{
	printt( "score is", score )
}
```

3. On the server:

```
Remote_CallFunction_NonReplay( player, "ServerCallback_MyMod_Score", 12 )
```

- Registration works only while the game registers network functions, between `RemoteFunctions_Init_Begin` and `RemoteFunctions_Init_Finish`. Later is an error.
- The order must be the same on both sides.
- `Remote_CallFunction_NonReplay` skips players who watch a replay. `Remote_CallFunction_Replay` is also shown in the replay. `Remote_CallFunction_UI` goes to the menus.
- You can send whole numbers, decimals, bools, vectors and entities. You cannot send a text.

### From a player to the server

On the client: `player.ClientCommand( "mymod_ready 1" )`. On the server:

```
AddClientCommandCallback( "mymod_ready", OnReady )

bool function OnReady( entity player, array<string> args )
{
	if ( args.len() != 1 )
		return true

	printt( player, args[0] )
	return true
}
```

A player can send any text, at any time and as often as they like. Check everything: is the player alive, is the number in range, is it allowed now.

### Between the HUD and the menus

- From the client to the menus: `RunUIScript( "FunctionName", value )`.
- From the menus to the client: `RunClientScript( "FunctionName", value )`.

The function that is called must be global.

### Values that everyone always knows

A network variable is set on the server and can be read on the client at any time.

| Function | Runs | What it does |
|---|---|---|
| `RegisterNetworkedVariable( name, category, type, default = 0, min = 0, max = 0 )` | S C | Makes it. The same on both sides |
| `player.SetPlayerNetInt( string name, int value )` | S | Sets it for 1 player |
| `player.GetPlayerNetInt( string name )` | S C | Reads it |
| `SetGlobalNetInt( string name, int value )` | S | Sets it for everyone |
| `GetGlobalNetInt( string name )` | S C | Reads it |

There are only a few places for these, and all mods share them. See [Limits: scripts and network](limits.md#scripts-and-network).

## Status effects

| Function | Runs | What it does |
|---|---|---|
| `StatusEffect_AddTimed( entity ent, int effect, float strength, float time, float easeOut )` | S | For some time |
| `StatusEffect_AddEndless( entity ent, int effect, float strength )` | S | Until you stop it. It gives back a number |
| `StatusEffect_Stop( entity ent, int number )` | S | Stops it |
| `StatusEffect_GetSeverity( entity ent, int effect )` | S C | How strong it is now |

Strength goes from 0 to 1. When several of the same kind run, the strongest one counts. Example: `StatusEffect_AddTimed( player, eStatusEffect.move_slow, 0.5, 3.0, 1.0 )` slows for 3 seconds and ends softly in the last one.

## Time, chance and settings

| Function | Runs | What it does |
|---|---|---|
| `Time()` | S C U | Seconds of game time |
| `RandomInt( int max )` | S C U | From 0 to max - 1 |
| `RandomIntRange( int min, int max )` | S C U | From min to max - 1 |
| `RandomFloat( float max )`, `RandomFloatRange( float min, float max )` | S C U | With decimals |
| `GetMapName()` | S C U | The name of the map |
| `GetConVarInt( string name )` | S C U | A console setting. Also `Float`, `Bool` and `String` |
| `SetConVarInt( string name, int value )` | S C U | Changes it |
| `ServerCommand( string text )` | S | Runs a console command |

Example: a dice is `RandomIntRange( 1, 7 )`.

## Drawing help lines

`DebugDrawLine( start, end, r, g, b, throughWalls, time )` and `DebugDrawText( origin, text, depthTest, time )`. They are only seen when the [help drawings](launch-and-console.md#see-what-you-cannot-see) are on.

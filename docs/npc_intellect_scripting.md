# NPC Intellect in scripts

Install the plugin with ReDeploy. Voice lines come from your own Titanfall 2 installation: without it the Soldiers stay
silent, and `plugins voices --game <game folder> ResourceNpcIntellect.dll --source <Titanfall 2 folder>` (or Add voices
in ReDeploy) adds them later.

Everything the plugin's soldiers know, decide, do and say can be read, changed and listened to from Squirrel. The same
11 functions exist in the server, client and UI script VMs.

The list of everything there is (properties, queries, commands, events, with their parameters) is written by the game
itself, so it always matches the plugin that runs:

```squirrel
NpcIntellect_Call( "core.write_reference", null )
```

It writes `platform/npc_intellect/script-reference.md` in the game folder. `NpcIntellect_Describe()` returns the same as
a table. Run the call again after an update of the plugin: the names in the file are the ones to use below.

## The functions

| Function | What it does |
|---|---|
| `var NpcIntellect_Get( string name, var who )` | reads a property |
| `void NpcIntellect_Set( string name, var who, var value )` | sets a property |
| `var NpcIntellect_Call( string name, var args )` | runs a query or a command |
| `var NpcIntellect_Snapshot( string scope, var who )` | every property of `"soldier"`, `"squad"` or `"global"` |
| `var NpcIntellect_Describe()` | everything this VM can reach |
| `var NpcIntellect_GetSetting( string file, string pointer )` | reads 1 value of a data file |
| `void NpcIntellect_SetSetting( string file, string pointer, var value )` | changes it until the game closes |
| `var NpcIntellect_Settings()` | every data file with every value |
| `void NpcIntellect_Publish( var event )` | sends an event to the plugin |
| `int NpcIntellect_Listen( string pattern, var callback )` | calls a function for events, returns an id |
| `bool NpcIntellect_Unlisten( int id )` | ends that |

- `who` is the soldier for a soldier's property, the squad id for a squad's, and `null` for a global one.
- `args` is a table with the parameters by name, or `null` when there are none.
- A name that does not exist, a value of the wrong kind or a refused change is a script error that says why.
- Whole numbers come back as `int` and others as `float`. Use `.tofloat()` where a float is needed.
- Vectors, strings, bools, arrays, tables and entities pass both ways. Functions, structs and classes do not.

## Scripts need the plugin

A script that calls a function of the plugin does not compile without the plugin. The game's compiler does not let a
script call a function it takes from `getroottable()` (a `var`), so call the functions by name. Put such scripts in a
mod that is only enabled together with the plugin.

The mod `ResourceNpcIntellect` that ships with the plugin calls none of these functions, so it can stay on without it.
What its scripts have to tell they leave with `NpcIntellect_Tell` (`sv_npc_intellect_events.gnut`), and the plugin
fetches it in every server tick.

## Server

1 of each, in a server script:

```squirrel
void function Example( entity npc )
{
    // getter
    var alert = NpcIntellect_Get( "knowledge.alert", npc )

    // setter
    NpcIntellect_Set( "comms.radio", npc, true )

    // command
    NpcIntellect_Call( "comms.say", { kind = "order.hold", source = npc } )

    // event callback
    NpcIntellect_Listen( "comm.voiced", OnSoldierSpoke )
}

void function OnSoldierSpoke( var event )
{
    table data = expect table( event )
    table texts = expect table( data.texts )
    printt( data.source, texts.of )
}
```

Read and change:

```squirrel
var alert = NpcIntellect_Get( "knowledge.alert", npc )
NpcIntellect_Set( "comms.radio", npc, true )
var everything = NpcIntellect_Snapshot( "soldier", npc )
foreach ( name, value in expect table( everything ) )
    printt( name, value )
```

Ask and act:

```squirrel
var id = NpcIntellect_Call( "comms.say", { kind = "order.hold", source = captain } )
bool speaks = expect bool( NpcIntellect_Call( "comms.speaking", { soldier = captain } ) )
```

Listen. The callback gets 1 table: `kind`, `time`, `numbers`, `texts` and, when the event has them, `source`,
`subject`, `squad`, `position` and `priority`. The game compiler cannot index a `var`, so type each table with
`expect table` first, as the examples do.

```squirrel
void function OnVoiced( var event )
{
    table data = expect table( event )
    table texts = expect table( data.texts )
    printt( data.source, texts.of, texts.result )
}

int id = NpcIntellect_Listen( "comm.voiced", OnVoiced )   // 1 kind
NpcIntellect_Listen( "tap.", OnTap )                      // every kind that starts with tap.
NpcIntellect_Listen( "*", OnAnything )                    // everything
NpcIntellect_Unlisten( id )
```

- A callback must not `wait`. Start a thread for work that takes time.
- A callback that stops with an error is taken off the list, unless `keep_failing_callbacks` in `script-bridge.json`
  is true.
- Callbacks end with the level. Add them again when the next one starts.

Publish an event of your own or one the plugin knows:

```squirrel
NpcIntellect_Publish( { kind = "script.event", source = player, texts = { name = "alarm" }, numbers = { floor = 2 } } )
```

### Map keys and use

`script.key` reads a key a script set, or else the key the map gave the entity. `script.set_key` sets one.

```squirrel
var post = NpcIntellect_Call( "script.key", { entity = ent, name = "post" } )
NpcIntellect_Call( "script.set_key", { entity = ent, name = "post", value = "gate" } )
```

A comms object lets a player listen to a squad. Its key `comms_squad` holds the squad id; without it the nearest squad
is used. The map script reports the use:

```squirrel
void function OnUseTerminal( entity terminal, entity player, int flags )
{
    NpcIntellect_Publish( { kind = "script.tap", source = player, subject = terminal } )
}
```

Use `script.use` in the same way, with `texts = { name = "..." }`, for any other entity.

### Delivery and other jobs

The plugin gives jobs to functions the game's scripts already have. `tasks` in `script-bridge.json` lists them, the best
first, and the first one that is loaded is used. When none is, `script.wanted` is sent and your script can do it. This
is also the way for a dropship or a spawn rack, because those functions wait:

```squirrel
void function OnWanted( var event )
{
    table data = expect table( event )
    table texts = expect table( data.texts )
    if ( texts.task == "deliver.dropship" )
        thread DeliverByDropship( expect vector( data.position ) )
}

NpcIntellect_Listen( "script.wanted", OnWanted )
NpcIntellect_Call( "script.run_task", { task = "deliver.pod", facts = { position = origin } } )
```

`script.run_task` stops with a script error when no loaded function does the task, after `script.wanted` was sent.
Ask `script.can_run` first when that can happen.

An argument in `script-bridge.json` is a fixed `value`, comes `from` the facts, or is the answer of a `query` of the
plugin. `then` names a function to call right after, with `result` for what the first one gave. So a script that only
does jobs for the plugin never calls it, and compiles without it.

`deliver.soldier` only creates the soldier. Call `DispatchSpawn` on the entity it returns.

### Bringing help

A squad that calls for help gets a free squad of its side, or a drop pod. The script mod `ResourceNpcIntellect` comes
with the plugin and has the server functions the plugin calls, 2 for each way:

```squirrel
entity function NpcIntellect_OwnShape( entity caller, vector place )
entity function NpcIntellect_MachineShape( entity caller, vector place, string kinds )
float function NpcIntellect_BringPod( entity caller, entity shape, int team, vector place, int count, float nearest,
    float farthest, int tries, float podSeconds, string exitA, string exitB, string exitC, string exitD )
```

- The first step makes the shape of the crew, a hidden model that is gone after 1 frame. The plugin looks up the names of
  their clips on it, never on the caller, who may have another model. null when that kind cannot come.
- The second returns the seconds until help lands, or 0 when nobody comes. The squad is told that help comes only when
  it does.
- `NpcIntellect_OwnShape` is the caller's own kind. `NpcIntellect_MachineShape` takes the first of `kinds` the level has
  loaded the model of. Name only AI settings the game has: the query `actuation.known_ai_settings` leaves out the others.
- The pod needs open sky and ground soldiers can walk on, between `nearest` and `farthest` units from `place`.
- The numbers after `place` are in `script-bridge.json`, tasks `backup.reinforcements` and `backup.mechanized`.

To bring help your own way, name your own function in those tasks, before the shipped one. The first function the
loaded scripts have is used. It must not `wait`. It returns the seconds until help comes, or the entity that is on its
way: that one counts as arrived near `place`, and as failed when it is late.

For full control, take the tasks out of the file. Listen for the call and promise help yourself, within
`answer_window_s` of `team.json`:

```squirrel
void function OnBackupRequest( var event )
{
    table data = expect table( event )
    table numbers = expect table( data.numbers )
    thread BringHelp( expect int( numbers.request ), expect vector( data.position ) )
}

void function BringHelp( int request, vector where )
{
    NpcIntellect_Call( "team.commit_backup", { request = request, eta = 20.0 } )
    wait 20.0   // your delivery
    NpcIntellect_Call( "team.backup_arrived", { request = request } )
}

NpcIntellect_Listen( "backup.request", OnBackupRequest )
```

`team.backup_failed` takes a promise back. A promise that is not kept in time fails by itself.

## Entries by module

The entries most scripts need beyond the examples above. `script-reference.md` has the full list. Parameters stand in
brackets, optional ones after `or`. Properties are read with `NpcIntellect_Get`, queries and commands are run with
`NpcIntellect_Call`.

### What soldiers know

`squad` is the squad id and `who` the opponent.

| Query | Answer |
|---|---|
| `knowledge.watched` (who, soldiers) | how much an opponent knows of each soldier in the list, the least first |
| `knowledge.blind_arc` (who, soldiers) | `yaw` and `half`: the widest arc around him without a soldier he knows of |
| `knowledge.reveal_point` (squad, who, soldier) | `position` and `share`: where a lost opponent would come into view |
| `knowledge.best_area` (squad, who, radius) | `position` and `share`: the circle that most likely holds him |
| `knowledge.weapon_of` (squad, who) | the weapon the squad saw or heard him use last |
| `knowledge.predictions_of` (player, or squad) | what he probably does next: a list of `what`, `chance` and `confidence` |
| `knowledge.tactic_weight` (squad, plan) | a draw of how well a plan should work, 1 is usual |
| `knowledge.challenge_of` (squad) | how much harder, above 0, or easier the squad should press |
| `knowledge.balance_of` (player, or squad) | how he does in his fights, -1 only loses, 1 only wins |
| `knowledge.relevance_of` (about) | how much the thinking of a soldier or squad matters now, 0 to 1 |

The first 5 return null when nothing is known, except `knowledge.watched`, which returns a list.

| Command | What it does |
|---|---|
| `knowledge.set_weapon` (squad, who, name, or weapon_class, magazine, reload_time) | the squad believes he holds it |
| `knowledge.set_shield` (squad, who, share) | the squad believes this share of his shield is left |
| `knowledge.teach_move` (player, move, or squad) | counts a move for the predictions |
| `knowledge.teach_tactic` (player, plan, reward, or squad) | tells how well a plan did, 0 to 1 |

What was learned of a player belongs to the soldiers who noticed it or were told by a squad mate at the time. It goes
with them when they die and is never kept for the next level. Without a squad the queries answer with what the soldier
who is alive and noticed most knows, and the commands teach every soldier who is alive.

- What a squad believes of a place also has `lost` and `since`.
- What it believes of an opponent's resources also has `reload_left`, `healing`, `heal_left`, `shield`, `shield_known`
  and `shield_broken`.
- Awareness also has `unaware` and `pre_aimed_since`.

| Event | When |
|---|---|
| `knowledge.reloading`, `knowledge.healing`, `knowledge.shield_broken` | a soldier noticed it, with `seconds` |
| `knowledge.pre_aimed` | the subject aims at the source before it could see him |
| `knowledge.plan_learned` | it was learned how well a `plan` does against the subject, with `reward` |

| Query or command | What it does |
|---|---|
| `knowledge.vulnerabilities` (squad, who) | what makes an opponent easy to hurt now, a list |
| `knowledge.vulnerable` (squad, who) | the strongest of them, 0 for none |
| `knowledge.disoriented` (soldier) | how much a blast or a stun troubles him, 0 to 1 |
| `knowledge.disorient` (soldier, seconds, strength) | does that to him |

`opponent.vulnerable` and `opponent.recovered` tell when a weak moment begins and ends, `soldier.disoriented` and
`soldier.recovered` the same for a soldier, and `soldier.hurt_by` who hurt him. Publish `opponent.vulnerable` with a
`kind` of your own and the squads act on it.

`perception.noise` also has `distance`, the way the sound took. When the sound came around a corner it has `from_x`,
`from_y` and `from_z` too.

### Squads and help

| Property of a squad, read only | Value |
|---|---|
| `squad.moment` | `opening`, `waits` and `shooters`: what the squad waits for or can use |
| `squad.challenge` | -1 to 1, how hard the players it knows have to be pressed |

- An order has the text `intent`. `stealth` means the soldier goes unheard, and empty means as he likes.
- `team.requests` gives `entry`, the place help comes in, when 1 was found.
- `squad.flank` tells that the source finished his way around the enemy (`success` 1) or failed (0).
- `squad.waits` tells that the squad holds its next step back, with `seconds` and `plan`.

- `squad.exploits`, `squad.assist` and `squad.gap_covered` tell that the squad uses a weak moment, helps a mate or
  covers his reload or ride. `squad.scene` tells of what it does together, `casualty.out` of a lost man.
- `backup.call_started` and `backup.call_cut` tell that a soldier calls for help and that he was stopped.

### What a soldier does

| Property of a soldier | Value | Set |
|---|---|---|
| `member.bursts` | bursts he fired from this spot | yes |
| `member.ready` | the plan he keeps ready for cover that fails | a table with `id`, `position` and `event`, or null |
| `member.ready_plans` | every plan he keeps ready, by event | no, use `member.ready` |
| `member.timers` | the game times he acts on, now also `pause` | a table with the ones to change |
| `actuation.look` | the place his head is turned to | a table with `place`, `seconds` and `turn`, or null |
| `actuation.aim_place` | where he shoots instead of at his enemy | `place`, `radius` and `until`, or null |
| `actuation.skill` | what difficulty, morale and awareness make of his fire | yes, until his next decision |
| `actuation.target` | the enemy he fights | yes |
| `actuation.visible_part` | the part of his enemy that can be hit | no |
| `actuation.captain_state` | whether he got the values of `captain.json` | only true, which gives them |

| Query | Answer |
|---|---|
| `actuation.weapon_named` (name) | the fire data of a weapon this level has loaded |
| `actuation.weapon_effect` (npc, distance) | chance to hit and damage per second with his present aim |
| `actuation.enemy_effect` (npc, enemy, distance) | the same for the enemy's weapon against him in the open |
| `actuation.plan_throw` (npc, at) | the arc of his grenade: `found`, `reason`, `seconds`, `burst_seconds`, `burst` |
| `actuation.sequence` (who, name) | the game's name of an animation on the model of anything animated, from its short name; empty when it has none |
| `actuation.captain` | the Shield Captain's values and where each was read |

Wounds and clips. A clip is named as in his model, and nothing is played that his model lacks.

| Property of a soldier | Value | Set |
|---|---|---|
| `actuation.downable` | a deadly hit leaves him lying instead | yes. False for a downed man: he dies |
| `actuation.downed` | he lies there, out of the fight | no |
| `actuation.dying` | the clip he dies with, empty for none | yes |

| Query or command | What it does |
|---|---|
| `actuation.clip_facts` (npc, clip) | what his model says about 1 of its clips |
| `actuation.play_sequence` (npc, clip, or yaw) | plays a clip with the whole body |
| `actuation.play_pair` (npc, clip, partner, partner_clip, at, yaw) | 2 play 1 act from the same place, or nobody does |
| `actuation.play_layer` (npc, clip, or weight, seconds, fade) | plays a clip on top of what his body does |
| `actuation.stop_layer` (npc, clip, or fade) | ends that |
| `actuation.heal` (npc, health) | health back, never above his top health |
| `actuation.hackable` (npc, on) | an enemy player can hack him, if the game has a hack for his kind |
| `member.give_order` (npc, kind, or goal, target, priority, expires) | an order, acted on after a human delay |
| `member.take_body` (npc, until) | the planner leaves his body to you until then, 0 gives it back |

| Event | When |
|---|---|
| `soldier.downed`, `soldier.bled_out`, `soldier.healed` | a wound, how it ended, and help |
| `soldier.died` | he is dead, with `team` and `yaw`. The subject hit him last, if it is known |
| `soldier.killed_unarmed` | he was killed after he had surrendered |
| `soldier.tripped` | he fell on his way |
| `member.acts`, `member.exploits`, `member.synced_melee` | he does a row of acts, uses a weak moment, or melees |
| `member.rolled`, `member.dodged`, `member.cowers` | how he got out of danger, or that he did not dare to |

The command `squad.deploy` (npc, what, at) has a soldier send out a machine now, as his squad does in a fight. `what` is a
row of `/glue/deploys`, such as `drone_recon`, `drone_attack` or `tick`. Only a man whose role has the ability the row
`needs` does it. Without `at` it goes to his enemy, and 1 he throws needs an enemy. A refusal says why, and so does
`reason` of the event `squad.deploy_refused`.
A hand signal he gives ends for it; the clip of another script does not, then the command is refused. What he throws is on
its way only when it has left his hand: `squad.deployed` comes then, or `squad.deploy_refused` when it never does. Any
other throw tells the same with `actuation.thrown` and `actuation.throw_failed`.

The event `aim.ray` tells how far a line of fire is free: `npc`, `free_length` and `target_distance`. It is only built
while somebody listens.

### The ground

| Global property | Value |
|---|---|
| `world.feeds` | what the plugin lays on the ground by itself |
| `world.claim_costs` | what a way across a teammate's way, line of fire or doorway costs |
| `world.doors`, `world.shields` | how doorways and carried shields are looked at |
| `world.work_shares` | the part of a query's time each of its steps may use |
| `world.ground_weight`, `world.openness_weight` | weights of a cover spot |
| `world.retry_growth` | times more time for a query that ran out of it |
| `world.layer_uses` | what each layer counts for in cover, ways and flight |
| `world.danger_kinds` | what the weapons on the game's danger list are |
| `world.survey` | how the level is worked out in spare time |
| `world.surveyed` | whether that is finished. Only false can be set, which starts it again |
| `world.closed_passages` | doorways something stands in, read only |

`world.noted_claims` is a property of a soldier: what he holds against his teammates' ways.

| Query or command | What it does |
|---|---|
| `world.sound_path` (from, to) | `length`, `heard_from` and `direct`. An error when no open way leads there |
| `world.visible_part` (eye, feet, or crouched) | `found`, `share` and `position`: the part of a body that can be hit |
| `world.thrown_by` (who) | the projectile his grenade weapon throws, empty when not known |
| `world.note_claim` (who, claim, or seconds) | teammates go around what he holds |
| `world.drop_claims` (who) | ends that |

| Query | Answer |
|---|---|
| `world.clip_places` (kind, around, within, or who, from, taken, wanted) | where a clip that needs a wall fits |
| `world.clip_fits` (kind, feet, yaw) | whether it fits at 1 place |
| `world.ziplines` | the lines a person on foot can take now |
| `world.drop_places` (around, farthest, or nearest, sky, room, wanted) | ground under open air for what comes down |

`rides` in a question about ways is what a second on a zipline costs. Without it no way takes a zipline.

| Event | When |
|---|---|
| `world.corridor_repaired` | the ground under a soldier's way changed and he got another, `polygons`, `seconds` |
| `world.corridor_lost` | it changed and nothing near leads around it |
| `world.passage_closed`, `world.passage_opened` | something stands in a doorway, or no longer: `passage`, `width` |
| `world.survey_done` | cover and doorways of the whole level are known, `spots` |
| `world.sidecar_written`, `world.sidecar_failed` | the file of the level was kept or not: `file`, `bytes` or `reason` |

### Radio

`comms.radio_cut` is a property of a soldier. While it is true he hears and reaches only those near him. Setting it to
false is refused while a tap cuts his radio.

A map script lets a player jam a squad's radio in the same way as `script.tap`:

```squirrel
NpcIntellect_Publish( { kind = "script.jam", source = player, subject = jammer } )
```

`comms.radio_works` (squad) tells whether anybody of a squad has a radio that works. `comms.jam` (position, radius,
seconds, or by) cuts off every radio inside a circle. `comms.jammed`, `comms.restored`, `comms.call_denied`,
`comms.banter` and `tap.landing` tell of radios cut and back, of a call for help that did not get through, of idle talk
and of a landing a tap heard about. The list `jams` in `comms.json` names the events that cut radios off by themselves,
such as an electric grenade; `radius_from` and `seconds_from` name the numbers of the event that say how far and how long.

### Grenades, outfits, the wounded and the dead

| Query or command | What it does |
|---|---|
| `ordnance.kinds` (soldier) | what he can throw or set off in this level |
| `ordnance.can` (soldier, purpose, at, or target) | the kind he would use, empty when he cannot. Ask again next tick |
| `ordnance.use` (soldier, purpose, at, or target) | lets him do it |
| `outfit.of` (soldier) | his role, weapon, seniority and own traits |
| `outfit.trait` (soldier, name, or fallback) | a trait as it is now |
| `outfit.can`, `outfit.ability` (soldier, ability) | whether his role has an ability, and its number |
| `outfit.assign` (soldier, role) | gives him a role of `outfit.json` |
| `outfit.keep_body` (soldier) | he keeps the body he spawned with, also where another body of his role replaces it. Call it right after he spawned |
| `medic.coverage` | which rows of `medic.json` the models of this level can play |
| `repertoire.uses`, `repertoire.pick`, `repertoire.face` | the uses, the clip a use gives him now, his face |
| `repertoire.play`, `repertoire.coverage` | plays a clip of a use, and tells which clips no use asks for |
| `remains.all` | everybody who died in this level and is still remembered |
| `remains.remove` (id) | forgets a dead soldier and takes his body away |

| Event | When |
|---|---|
| `ordnance.thrown`, `ordnance.held_back`, `ordnance.burst` | he throws, was stopped before, or it goes off |
| `ordnance.smoke`, `ordnance.scan` | smoke hides what is behind it, or a scan runs |
| `outfit.assigned`, `soldier.stimmed` | he got his outfit, or a role's stim |
| `medic.act` | with `act`, `stage` and `phase`: begin, stage, end or broken |
| `remains.added`, `remains.found` | a soldier died, or one of his side found him |

The read-only property `medic.act` of a soldier names the row of `medic.json` he takes part in now, empty for none.
A row of `medic.json` may publish events of its own, such as `medic.tended`, `captive.taken` and `body.checked`.

### Kernel, debug and watchdog

| Entry | Kind | Value or effect |
|---|---|---|
| `kernel.jobs` | property, read only | jobs waiting for a step |
| `kernel.background` | property, read only | background work waiting, running or not yet handed back |
| `kernel.tick` | property, read only | seconds of game time between the last 2 ticks |
| `kernel.cost` (layer) | query | real seconds 1 step of a layer takes, smoothed |
| `debug.measures` | property, read only | every measure: readings, mean, min, max, p50 and p99 |
| `debug.measure` (measure, value) | command | adds 1 reading. A share is 1 or 0 |
| `debug.statistic` (measure, statistic) | query | mean, min, max, or p and a percentage such as p99 |
| `debug.run_report` | query | the checks of `debug.json`, 1 line each |

A line of the report starts with 1 of these:

- PASS or FAIL: the check was judged.
- SKIP: nobody feeds the counter, or the measure has no reading.
- INFO: a check of a measure without a bound.

The plugin feeds these measures: `plugin.tick_seconds`, `plugin.tick_share`, `flank_success`, `reaction_s`, `exposed_s`
and `shot_from_cover`.

```squirrel
NpcIntellect_Call( "debug.measure", { measure = "my_mode.round_seconds", value = 95.0 } )
var slowest = NpcIntellect_Call( "debug.statistic", { measure = "reaction_s", statistic = "p99" } )
```

## Client

The client reads every property and setting, changes settings and the debug view, and hears `tap.`, `comm.`, `debug.`
and `settings.changed`. This works on the machine that runs the server.

```squirrel
void function OnTapHeard( var event )
{
    table data = expect table( event )
    table texts = expect table( data.texts )
    if ( data.subject == GetLocalClientPlayer() )
        printt( texts.line )
}

NpcIntellect_Listen( "tap.heard", OnTapHeard )
```

## UI

The UI VM has no entities. A soldier or player is his entity number there, in both directions, and -1 is nobody.

```squirrel
var voice = NpcIntellect_Get( "comms.voice", entityNumber )
NpcIntellect_SetSetting( "comms.json", "/world/earshot", 2000 )
```

Properties set and commands called from the client and the UI happen at the next server tick, and their events arrive at
the next frame of that VM. A mistake that only shows then is written to the log.

## Settings

A setting is a file of the plugin and the place of a value in it, as a JSON pointer: the names on the way to the value,
each after a `/`. Places in a list count from 0. A `/` inside a name is written `~1` and a `~` is written `~0`.

| Pointer in `comms.json` | Value |
|---|---|
| `/world/earshot` | how near a player must be to hear soldiers |
| `/types/order.hold/priority` | how urgent the order to hold is |
| `/types/order/reaction/0` | the shortest time until an order is understood |

`NpcIntellect_Settings()` returns every file with every pointer and its value.

```squirrel
var earshot = NpcIntellect_GetSetting( "comms.json", "/world/earshot" )
NpcIntellect_SetSetting( "comms.json", "/world/earshot", 2000 )
NpcIntellect_SetSetting( "comms.json", "/world/earshot", null )   // back to the file's value
```

The change is in effect when the function returns. Inside a callback it takes effect once the plugin has finished what
it was doing when it called you. Files on disk are never changed.

### Settings by file

Each row names places in 1 file. The comments in the file say what each number means. Except where a comment names the
game as the source, the values are chosen and not tuned in the game.

| File | Places | What they decide |
|---|---|---|
| `kernel.json` | `/relevance_weight`, `/age_weight` | which waiting job goes first |
| `kernel.json` | `/worker_share` | share of the processor's threads for background work |
| `debug.json` | `/checks` | a check names a `counter`, or a `measure` with `statistic`, `at_most` and `at_least` |
| `watchdog.json` | `aim_free_below`, `aim_reading_seconds` of a detector | when a soldier aims into the level |
| `comms.json` | `/timing/gap`, `/timing/begin_gap`, `/timing/speaker_gap` | chatter pacing of a squad and of 1 soldier, higher is quieter |
| `comms.json` | `/timing/death_cuts` | whoever dies stops talking at once |
| `comms.json` | `/legibility/aware_shortens` | how much a player's awareness shortens the pause after a signal |
| `comms.json` | `answers` of a type | the kinds it is a reply to: it waits until they are heard, then its `expires` begins |
| `comms.json` | `cuts`, `cuts_who`, `cut_seconds` of a tap | when, whose and how long a radio is cut |
| `comms.json` | `talks_over` of a type, `/timing/begin_gap` | who may speak while a mate speaks, and how soon after him |
| `comms.json` | `/scene`, `/facts`, `/opponent_facts` | which newcomers a squad notices, and what is true of everybody |
| `comms.json` | `/world/roof`, `/world/people` | what counts as a building and as a person |
| `script-bridge.json` | `/tasks/backup.reinforcements`, `/tasks/backup.mechanized` | how help is dropped |
| `script-bridge.json` | `/tasks/deploy.drone`, `/tasks/deploy.tick` | animations of a drone, weapon of a tick |
| `npc-tactics.json` | `/glue/deploys` | the machines soldiers send out: `task`, `rate`, `thrown`, `live`, `near`, `far`, |
| | | `again_s` |
| `npc-tactics.json` | `drone_rate`, `tick_rate`, `first_deploy_delay_s` of an aggression | how many in a minute and how soon |
| `npc-tactics.json` | `deploy_scale` of a difficulty | changes all those rates, 0 turns them off |
| `knowledge.json` | `/search` | `reach_time`, `look_interval`, `look_angle`, `look_chance`, `reveal_step` |
| `knowledge.json` | `/prediction`, `/tactics`, `/relevance`, `/dangers` | what is learned of players and what matters |
| `knowledge.json` | `/challenge` | fair pressure, off |
| `alert.json` | `/raise_game_state` | the game's own idle and alert follow the soldier's alert level |
| `npc-tactics.json` | `/features` | `threat_weight`, `hurt_weight`, `blind_share`, `rally_edge`, `kill_zone`, |
| | | `challenge_weight` |
| `npc-tactics.json` | `/targets/any`, `/lookahead/luck` | choice of targets and luck in thinking ahead |
| `npc-tactics.json` | `/planning/risk_aggression`, `/planning/swap_margin` | how plans are chosen and changed |
| `npc-tactics.json` | `/glue/partial_sight`, `/glue/rate_samples` | how lines of fire are judged |
| `team.json` | `entries` of a backup type | which ways in of `world.json` it uses |
| `member.json` | `/think_spread`, `/open_react_share`, `/relocate_spread` | timing of decisions and moves |
| `member.json` | `/danger_says`, `/ready` | what is called out for a danger, and the answers kept ready |
| `member.json` | `/move_says`, `/burst_says` | what he calls out when he moves or shoots |
| `member.json` | `/game/condition_says`, `/game/schedule_says` | what he calls out when the game's part of him does it |
| `member.json` | `/game` | `hold_steps`, `watch_s`, `suppress_radius`, `lane_half_width`, `reload_wait_s`, |
| | | `reload_schedule` |
| `actuation.json` | `/turn_schedule`, `/turn_degrees`, `/turn_retry_s` | turning to the place he watches |
| `actuation.json` | `/look_importance`, `/look_ramp_s` | turning his head |
| `actuation.json` | `/part_every_s`, `/ray_step` | how often and how finely lines of fire are looked at |
| `world.json` | `/cover_weights/ground`, `/cover_weights/openness` | weights of a cover spot |
| `world.json` | `/work/retry_growth`, `/shares` | time for queries |
| `world.json` | `/feeds`, `/claims`, `/doors`, `/shields` | what is laid on the ground, and what is looked at |
| `world.json` | `/survey`, `/layers`, `/dangers` | working out a level, use of the layers, kinds of danger |

## What each VM may do

`vms` in `script-bridge.json` decides it. `read`, `write`, `query`, `command`, `events`, `publish`, `settings` and
`change_settings` each hold a list of names. `*` is everything, `debug.` is every name that starts with it, and an empty
list allows nothing. `NpcIntellect_Describe()` shows a VM only what it may use.

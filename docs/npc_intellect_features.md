# NPC Intellect: every feature

199 features, from the source of the plugin, its scripts and the map tools of ReBuild. Script functions are explained in
`npc_intellect_scripting.md`. "Settings" names the file in `platform/npc_intellect` or the map key that changes a feature.
Only lines marked "In game" were seen in the game.

## Ranks and command

- **Four ranks.** A soldier is a private, a senior, a captain or a machine. The rank decides who leads, how fast he reacts to orders and what he may ask for. Settings: `npc-tactics.json` `/traits`, `/rank_table`; map key `npc_intellect_rank` or `rb_npc_rank`.
- **Succession.** When the leader dies or falls silent, the best remaining soldier takes command after a few seconds. Until then nobody gives orders. Settings: `npc-tactics.json` `/command`.
- **Orders can be slow or refused.** A soldier needs a moment to act on an order. Under heavy stress he may delay it or not follow it. Settings: `npc-tactics.json` `/command`.
- **Shield Captain.** A captain carries an LMG, more health and a shield that he deploys, and the squad can advance behind it. Only he wears the body of TF|2's Shield Captain, also when he becomes captain later. Settings: `captain.json`; body `tf2_shield_captain` in `outfit.json`; property `actuation.captain_state`. In game: seen, he deploys his shield.
- **Seniority.** Every soldier has an experience from recruit to veteran. It changes his aim, reactions, composure, panic resistance and how well he leads. Settings: `outfit.json` `/seniority`, `/experience`, `/traits`.

## Personality and difficulty

- **Aggression profiles.** A squad is passive, careful, balanced, aggressive or relentless. This shifts which plans it picks and how much risk it takes. Settings: map key `npc_intellect_aggression` or `rb_npc_aggression`.
- **Difficulty levels.** Easy, normal, hard and master change how many soldiers shoot at once, how often first shots miss, reaction times and how fast they can bring a player down. Settings: map key `npc_intellect_difficulty` or `rb_npc_difficulty`.

## Squad tactics

- **Fire and movement.** One part of the squad shoots while the other moves, then they swap. Settings: `npc-tactics.json` `/plans`; force a plan with `ordered_plans`.
- **Base of fire and flank.** Some soldiers pin the enemy while others go around the side and finish him. Settings: `npc-tactics.json` `/plans`.
- **Pincer.** The squad comes from 2 sides at once and closes in. Settings: `npc-tactics.json` `/plans`.
- **Suppress and flush.** The squad keeps the enemy in cover, throws a grenade at him and shoots him when he comes out. Settings: `npc-tactics.json` `/plans`.
- **Pin and converge.** The squad holds the enemy down with fire and closes in on him together. Settings: `npc-tactics.json` `/plans`.
- **Ambush.** The squad takes up hidden places, waits and opens fire together. Settings: `npc-tactics.json` `/plans`.
- **Hold a chokepoint.** The squad finds a narrow place that everybody has to pass and guards it. Settings: `npc-tactics.json` `/plans`.
- **High ground.** The squad climbs to high ground and holds it, or keeps an enemy up there under fire while it moves through ground he cannot see. Settings: `npc-tactics.json` `/plans`.
- **Overwatch.** Soldiers with long weapons shoot from far off or high up and leave when the enemy comes close. Settings: `npc-tactics.json` `/plans`, `/places`.
- **Pursuit.** When the enemy runs, part of the squad goes after him and the rest follows. Settings: `npc-tactics.json` `/plans`.
- **Break contact.** A squad that is losing falls back in parts, each covering the other, and meets again elsewhere. Settings: `npc-tactics.json` `/plans`.
- **React to contact.** When shot at by surprise, soldiers take cover and return fire before they do anything else. Settings: `npc-tactics.json` `/plans`.
- **Regroup and wait for help.** A scattered squad comes together again. A squad that called for backup holds until it arrives. Settings: `npc-tactics.json` `/plans`.
- **Fighting alone.** A soldier without a squad uses his own plans: he shoots, moves and clears places by himself. Settings: `npc-tactics.json` `/plans`.
- **Adapting a plan.** When a plan goes wrong the squad repairs it: it takes another way, replaces a man, swaps roles or drops the plan. Settings: `npc-tactics.json` `/planning/repairs`.
- **Looking ahead.** The leader compares how plans would probably play out before he picks one. Settings: `npc-tactics.json` `/lookahead`.
- **Ready answers.** Squads prepare for what may come next: the enemy pushes, appears, retreats, or a mate falls. Settings: `npc-tactics.json` `/ready`.
- **Weapon-suited roles.** The man with the machine gun lays down fire and fast men with short weapons flank. Settings: `suits` of each role in `npc-tactics.json` `/plans`.
- **Sharing targets.** Soldiers split several enemies between them instead of all shooting the same one. Settings: `npc-tactics.json` `/targets`.
- **Covering fire and staggered reloads.** Somebody keeps shooting while a mate moves or reloads, and they do not all reload at once. Settings: `npc-tactics.json` `/fire`.
- **Helping a mate unasked.** A soldier covers a mate who is pinned, wounded, out of ammunition or on a zipline, or goes to him. Settings: `npc-tactics.json` `/assist`.
- **Using weak moments.** The squad acts when the enemy reloads, heals, is hurt, loses his shield, is alone, in the open or dazed. It rushes, flanks, closes in or throws a grenade. Settings: `knowledge.json` `/vulnerabilities`; `member.json` `/exploits`; event `opponent.vulnerable`.
- **Stages set by a map.** A script can put a squad into a stage such as patrol, attack, defend or regroup. Settings: `npc-tactics.json` `/stages`.

## Room clearing and doors

- **Room clearing.** A squad stacks up at a doorway, looks in slice by slice, enters, and each man takes his part of the room while the rest guard. Settings: `npc-tactics.json` `/plans`.
- **Sectors.** Soldiers in a room divide the directions to watch, so that nobody covers the same corner twice. Settings: `npc-tactics.json` `/plans`.
- **Clearing an area.** After a room, the squad goes on to the next place that has not been looked at. Settings: `npc-tactics.json` `/plans`.
- **Trying the handle.** Nobody knows that a door is locked. One man tries it, says so, and then the squad plans. Settings: `breach.json` `/try`.
- **Door breaching.** The squad opens a locked door with a kick or, when a demolitionist is there, a satchel charge. If one way fails it tries another. Settings: `breach.json` `/methods`, `/locked`, `/closed`; script `NpcIntellect_AddDoorKind`.
- **Countdown and signals.** Before the breach they count down and use hand signals. Settings: `breach.json` `/countdown`; `security.json` `/callouts`.
- **Grenades first.** Before entering a dangerous room they may bounce up to 3 grenades off a wall, wait for the effect and then go in. Settings: `breach.json`; purpose `clear` in `ordnance.json`.
- **Corners shared behind the door.** Those who go in split the corners by how many they are. Some stay at the door and watch the way they came. Settings: `breach.json`.
- **Looking into corners while passing.** Every soldier who walks through a doorway looks into the corners behind it. The last man of a squad can look back. Settings: `breach.json`.
- **Kick the door in.** The breacher kicks the door open. Settings: `breach.json` methods.
- **Blow the door with a charge.** A soldier with the breach ability plants a charge. The blast hurts whoever is near and shakes the view. Settings: `breach.json` methods.
- **Locked and jammed doors.** Soldiers try the door first, find it locked and break it. Double doors are handled as one. Settings: `NpcIntellect_AddDoorKind` adds other door types.
- **Grenade in first.** They can bounce a grenade into the room before they enter. Settings: `breach.json`.
- **Door and lock panels.** A panel opens, closes or locks the doors it belongs to. Settings: `npc_intellect_door_panel`, `npc_intellect_lock_panel`.

## Single soldier in a fight

- **Cover use.** Soldiers pick cover by how well it protects them from every known enemy, and leave it when it no longer does. Settings: `world.json`, `member.json`.
- **No standing in the open.** A soldier in the open moves on after less than a second. Settings: `member.json` `/open_dwell_s`.
- **Relocating.** After some bursts, or when somebody aims at his spot, a soldier changes his place or the side he shoots from. Settings: `member.json`.
- **Safe routes.** Soldiers walk from cover to cover and weigh time against being seen. Settings: `world.json`.
- **Reaction times.** Soldiers do not react at once. Stress, rank and difficulty change the delay. Settings: `member.json`; difficulty.
- **Backup plan of his own.** Each soldier keeps a ready plan for sudden danger and uses it without thinking again. Settings: `member.json`.
- **Getting away from danger.** Soldiers run from grenades, fire, gas and blast zones, or wait until a zone ends. Settings: `world.json` `/dangers`.
- **Bursts and fire discipline.** They fire opening, sustained, aimed or holding bursts, depending on distance and weapon. Settings: `fire.json`.
- **Human aim.** The aim settles on a target, sways and leads. First shots at a player who does not know of them miss on purpose. Settings: `actuation.json`, `fire.json`.
- **No shooting through friends.** A soldier holds fire and lowers his weapon when a mate is in the line. Settings: `actuation.json`.
- **Suppressing fire.** Soldiers shoot at the place where an enemy is believed to be to keep him down. Settings: `npc-tactics.json` `/verbs`.
- **Facing the enemy on the move.** Soldiers who fall back can keep facing the enemy and shoot. Those in panic turn and run. Settings: `member.json` `/leg_face`; `actuation.json`.
- **Dodges, rolls and dashes.** Soldiers dodge grenades and aimed fire, roll into cover, dash between covers and fire blindly while turning away. Settings: `member.json` `/dodges`, `/strides`.
- **Melee.** They hit a player who is too close, or break away from him. Settings: `member.json`, `actuation.json`.
- **Synced melee.** When the game allows it, a soldier may grab a player for a melee that plays out for both. Settings: `member.json` `/synced_melee_schedules`.
- **Not getting stuck.** A watchdog notices soldiers who idle in a fight, flip between actions, fail to find a way, get stuck, aim at a wall or cannot reach the enemy. It makes them choose again. Settings: `watchdog.json` `/mode` (`act` or `observe`).

## Ropes and ziplines

- **Riding ziplines.** Soldiers ride ziplines that are in the map, mostly when they are not watched or when they flee. They can shoot while they ride, and mates cover them. Settings: `member.json` `/rides`; `world.json` `/ziplines`; query `world.ziplines`.
- **Rappelling (off as shipped).** A soldier hangs a rope at an edge and comes down 180 to 3000 units, and up to 5 mates follow. Settings: `ropes.json` `/rappel/everyone`, ability `rappel`, or property `ropes.may_rappel`.
- **Zipline guns (off as shipped).** A soldier shoots a zipline to a place he cannot walk to, and the squad rides it. Settings: `ropes.json` `/zipline/everyone`, ability `zipline_gun`, or property `ropes.may_zipline`.

## Morale and surrender

- **Morale states.** A soldier is steady, emboldened, shaken, pinned, broken or rallied. Losses, fire, hits and a dead leader push him down. Settings: `npc-tactics.json` `/morale`; events `morale.*`.
- **Panic spreads.** When one man breaks, those near him can break too, and a squad with too many losses falls apart. Settings: `npc-tactics.json` `/morale`.
- **Fear of machines.** Soldiers are shaken when a friendly machine changes sides near them. Settings: `npc-tactics.json` `/morale`.
- **Rallying.** A leader brings frightened men back. They also recover at a rally point, in another squad, or when backup arrives. Settings: `npc-tactics.json` `/morale`.
- **Last survivor.** The last man of a squad runs, hides or fights to the end, and calls for anybody who can help. Settings: `npc-tactics.json` `/plans`. In game: heard, with the call for backup.
- **Surrender.** A last survivor who is hurt, cornered and looked at may put his weapon down. He may pick it up again when friends come or when he is left alone, or flee. Settings: `member.json` `/surrender`; `npc-tactics.json` trait `surrender`.
- **Witnesses.** Seeing a mate surrender or an unarmed man killed lowers the morale of those who watch. Settings: `npc-tactics.json` `/witness`.
- **Cowering.** A broken soldier who is trapped near an enemy cowers. Settings: `member.json` `/cower`.

## What soldiers see and hear

- **Gradual noticing.** A soldier needs time to make a player out. Distance, darkness, cover, movement, a crouch and the edge of his view make it longer. Settings: `senses.json` `/sight`.
- **Sight ranges.** Close players are seen at once, far ones after seconds, and nobody is made out beyond the view cone. Suspicious and fighting soldiers see farther and faster. Settings: `senses.json` `ranges`, `cone_length`, `alert_reach`, `combat_reach`.
- **Smoke blocks sight.** Nobody sees through smoke, but bullets still pass. Settings: `world.json` `/dangers`.
- **Hearing.** Soldiers hear steps, shots, bullet hits, blasts and death cries, with a wrong guess of the place and a delay, also around corners. Settings: `senses.json` `/hearing`. In game: confirmed.
- **Silent crouch, quiet walk.** Crouched steps make no sound and walking carries only 200 units. Settings: `senses.json` `/hearing/walk_range`.
- **Walls muffle sound.** Each wall in between takes away sound by its thickness and material. Settings: `senses.json` `/hearing/walls/materials`.
- **Loud noise hides quiet noise.** A siren, a ship or gunfire near a soldier drowns quieter sounds. Settings: `senses.json` `/hearing/mask_ratio`; `security.json` `/noises`; script `NpcIntellect_StartNoise`.
- **Suppressed weapons.** Shots with a barrel stabilizer or silencer carry a fifth to a third as far. Settings: `senses.json` `quiet_weapons`.
- **Blinded and dazed.** Blasts, stuns and shocks disorient a soldier for seconds. He notices less and cannot use his radio. Settings: `knowledge.json` `/disorientation`; event `soldier.disoriented`.

## Alert, search and memory

- **Alert levels.** A soldier is relaxed, suspicious, searching or in combat, and calms down slowly afterwards. Settings: `alert.json`.
- **Suspicion as a number.** Every soldier has a suspicion from 0 to 100. Signs raise it, it fades with time, and at 100 he knows of an enemy. Settings: `alert.json`; property `knowledge.suspicion`.
- **Reacting to signs.** Glimpses, steps, shots, blasts, near misses, a body and a missing squadmate all have their own weight. Settings: `alert.json` `/stimuli`.
- **Lasting suspicion.** A soldier remembers where he was disturbed for 10 minutes. The next sign there counts more, he stays wary longer and searches longer. Settings: `alert.json` `/memory`.
- **Investigating.** A squad sends somebody to look at the cause of a noise while others watch. A wary squad also looks around the place. Settings: `npc-tactics.json` `/plans`.
- **Searching for a lost enemy.** The squad works out where he could have gone, looks at the likely places first and passes on which ones are clear. Settings: `knowledge.json`.
- **Looking into hiding places.** During a search soldiers look into containers and gaps and over railings. Settings: `npc-tactics.json` `/places/hiding_place`; `member.json` `/acts`.
- **Memory of enemies.** Each soldier remembers where he last saw an enemy, with an age and an error that grow, for up to 3 minutes. Settings: `knowledge.json`.
- **Knowledge has to be told.** What one soldier saw the others know only after he said it or showed it. Newcomers get a briefing. Settings: `knowledge.json`; `npc-tactics.json`.
- **Reading the player.** Soldiers notice reloads, healing, broken shields, cloaks, abilities and weapon switches, and estimate his ammunition and health. Settings: `knowledge.json`; events `knowledge.reloading` and others.
- **Knowing what the player knows.** Squads estimate which of them the player is aware of. They flank from his blind side. Settings: query `knowledge.blind_arc`, `knowledge.watched`.
- **Predicting the next move.** Within a level the squad learns how a player tends to move and guesses what he does next. Settings: `knowledge.json` `/prediction`; command `knowledge.teach_move`.
- **Learning which plans work.** Plans that did badly against a player are picked less often, good ones more often. Settings: query `knowledge.tactic_weight`; command `knowledge.teach_tactic`.
- **Memory between levels (off as shipped).** What was learned about a player can be kept in a file for the next level. Settings: `knowledge.json` `/persistence/enabled`.
- **Pressure that follows skill (off as shipped).** The squad can press harder or softer by how the player does in his fights. Settings: `knowledge.json` `/challenge/enabled`.

## Stealth and distractions

- **Executions from behind.** A player behind a relaxed soldier gets a prompt and can execute him with 1 of 5 paired animations. If the player lets go, the soldier is alarmed. Settings: `stealth.json`.
- **Throwable noisemaker.** A thrown device makes noise where it bounces and draws soldiers to that place. Settings: `security.json` `/throwables`. In game: confirmed.
- **Noise from hacked devices.** A player hacks a device in the map and its noise draws soldiers. Settings: script name `npc_intellect_distraction_device`; `security.json` `/devices`.
- **Sensitive, restricted and unimportant areas.** In marked areas soldiers get suspicious faster and search longer, or care less. Settings: `security.json` `/areas`; names `npc_intellect_sensitive`, `npc_intellect_restricted`, `npc_intellect_unimportant`; script `NpcIntellect_MarkArea`.

## Security and alarms

- **Radio reports to other squads.** A squad in a fight passes on roughly where the enemy is, and the nearest 2 squads come and look. Settings: `security.json` `/report`.
- **Raising the alarm.** A soldier calls an alarm over the radio. Stopping him or jamming his radio stops it. Otherwise sirens sound and soldiers within reach are told. Settings: `security.json` `/alarm`.
- **Cameras.** Turning cameras follow a player and raise an alarm after 1.5 seconds. Cloak shortens their range. Settings: script name `npc_intellect_camera`; `security.json` `/sensors`.
- **Laser gates, metal, motion and sound sensors.** Laser gates hurt and raise an alarm, metal detectors find weapons, motion sensors find fast movement and sound sensors find noise. Settings: names `npc_intellect_laser`, `npc_intellect_metal_detector`, `npc_intellect_motion`; `NpcIntellect_AddSecurityProp`.
- **Consoles and panels.** Players hack consoles and panels to stop alarms, switch off sensors, or open and lock doors. Settings: names such as `npc_intellect_alarm_console`, `npc_intellect_door_panel`, `npc_intellect_sensor_panel`; `security.json` `/devices`.
- **Soldiers repair hacked equipment.** A soldier who finds hacked equipment gets suspicious, and the squad sends somebody to repair it. The comms man goes first. Settings: `security.json` `/repair`.
- **Loudspeakers and intercom.** Speakers play the siren and announcements when somebody is spotted, an alarm begins or ends, or a door is breached. Settings: name `npc_intellect_speaker`; script `NpcIntellect_Intercom`.
- **Noise device in the map.** A fixed prop a player can set off to draw soldiers. Settings: `npc_intellect_distraction_device`.

## Backup and several squads

- **Calling for backup.** A squad that is losing asks for help. A free squad nearby comes, or reinforcements land in a drop pod, come down from a dropship or walk in. Settings: `team.json`; event `backup.request`; commands `team.commit_backup`, `team.backup_arrived`.
- **Stopping the call.** The call takes several seconds and goes over the radio. It fails when the caller is killed, downed, dazed, tripped or jammed. Settings: `team.json` `/call`.
- **Mechanized backup.** A captain can also call for spectres, when their model is loaded. Settings: `team.json`; task `backup.mechanized`.
- **Joining and splitting squads.** Broken squads link up and merge, and a large squad can split. Settings: `team.json`.
- **Machines that change sides.** When a spectre is taken over, its old squad notices and treats it as an enemy. Settings: `team.json`.
- **Pacing director.** The mod watches how hard the fight is for the players and gives them lulls between pushes. Settings: `team.json` `/director`.
- **Drop pod.** 4 soldiers of the caller's kind land in a pod and step out. Settings: `team.json` types; `backup.reinforcements` in `script-bridge.json`.
- **Dropship fly-in.** When no pod fits, a dropship flies in, 4 soldiers slide down its zipline ropes, and it flies out again. It needs the Titanfall 2 Grunts mod, or a level with the game's own dropship flight data. Settings: `team.json` types; `backup.dropship` in `script-bridge.json`. In game: not yet seen.
- **Spectres by pod.** 2 Spectres land, only if the level has their model. Settings: `backup.mechanized`.
- **Reinforcements on foot.** When neither fits, soldiers start out of sight and walk in. Settings: `backup.walk_in`.

## Roles, weapons and gadgets

- **Squad roles.** Rifleman, marksman, sniper, machine gunner, SMG, shotgun, anti-Titan, demolitionist, comms, medic, crowd control, amped wall and captain. Each has weapons, a fighting distance and habits. Settings: `outfit.json` `/roles`; event `outfit.assigned`.
- **Ported TF|2 weapons.** Soldiers use ported TF|2 weapons when those are installed and Season 3 weapons otherwise. Settings: `weapons` rows of `outfit.json`.
- **Varied looks.** Heads, helmets and models vary, and some roles have their own model. Settings: `outfit.json` `/looks`, `/bodies`. In game: seen. Every soldier wears a helmet; `empty` of a row says how many of its roles do not (0 as shipped). A model is only given when it fits who gets it: the bones and groups of his hit boxes and the actions a body stays in, such as standing and running. One that does not is named in the log and passed over (not seen in game).
- **Grenades for a purpose.** Soldiers choose a grenade to kill, flush out, block a way, make smoke, stun, hurt armor or clear a room, and keep mates out of the blast. Settings: `ordnance.json`.
- **Smoke grenades.** They throw Bangalore smoke and electric smoke to hide a move. Settings: `ordnance.json` `/kinds`. In game: seen with Bangalore smoke and electric smoke, with matching voice lines.
- **Satchels, fire, gravity, arc and gas.** Roles with explosives throw satchels, thermite and gravity grenades. Others use frag, arc and gas grenades. Settings: `ordnance.json` `/kinds`.
- **Scan pulse.** The comms man can send 1 pulse that shows enemies in front of him. Settings: `ordnance.json` `/kinds`.
- **Drones.** A soldier sends out a drone to scout or attack. Settings: `npc-tactics.json` `deploys`; command `squad.deploy`. In game: confirmed.
- **Ticks.** A soldier throws a tick that hatches and attacks. Settings: `npc-tactics.json` `deploys`; command `squad.deploy`. In game: confirmed.
- **Amped wall.** A specialist sets up an amped wall that lets friendly shots through stronger. Settings: `wall_rate` in `npc-tactics.json`.
- **Gas barrels as traps.** The crowd control man puts gas barrels at passages and corners and shoots his own barrel when an enemy is near. Settings: `security.json` `/gas_barrel`; `barrel_rate`.
- **Hacking spectres and stunning Titans.** The comms man hacks a hostile spectre, opens a spectre rack when the rack mod is installed, and stuns Titans. Settings: `hack_rate`, `rack_rate`, `stun_rate`.
- **Protecting radios and machines.** While the comms man stands near, radios are harder to jam and friendly machines cannot be hacked. Settings: `auras` in `outfit.json`.
- **Rifleman.** The common soldier, with rifles and frag grenades. He wears any of the TF|2 Grunt bodies of his side, and from the experience `seasoned` on that of the Titanfall 1 Rifleman. Settings: `outfit.assign`; `outfit.json` `/bodies`, `experience`.
- **Marksman and sniper.** Fight from far with marksman and sniper rifles. Settings: `outfit.json` roles.
- **Machine gunner.** Carries a light machine gun and has his own model. Settings: `outfit.json` roles.
- **Close fighters.** SMG men and shotgunners fight close. Settings: `outfit.json` roles.
- **Anti-Titan soldier.** Carries a rocket launcher, Arc Launcher, Charge Rifle or grenade launcher and arc grenades. Settings: `outfit.json` roles.
- **Demolitionist.** Carries explosive weapons, satchels and thermite, and breaches. Settings: `outfit.json` roles.
- **Comms specialist.** Carries the radio, sends drones, scans and hacks machines. Settings: `outfit.json` roles.
- **Medic.** Treats the wounded, uses stim, sends a heal drone, and heals mates near him slowly. Settings: `outfit.json` roles.
- **Crowd control.** Uses gas grenades and gas barrels and is immune to gas. Settings: `outfit.json` roles.
- **Amped wall man.** Puts up an amped wall. Settings: `outfit.json` roles.
- **Heal drone.** A drone heals the worst hurt mates for 20 s. Settings: `script-bridge.json` deploy tasks.
- **Open a Spectre rack.** A soldier opens a rack near him. Needs the mod ReSourceSpectreRacks. Settings: `script-bridge.json`.

## Wounded, medics and the dead

- **Downed soldiers.** A soldier with mates near may go down instead of dying and bleeds out in 25 to 45 seconds unless somebody helps. Settings: `medic.json` `/downable`; events `soldier.downed`, `soldier.bled_out`.
- **Dragged to cover and treated.** Mates catch a falling man, drag him behind cover and guard him while the medic gets him up again. Settings: `medic.json` `/acts`.
- **Medic.** A medic heals those near him, raises their health, gives a stimulant and has a drone that heals. Settings: role `medic` and `/effects` in `outfit.json`.
- **Breaking off when hurt.** A hurt soldier leaves the fight, and a mate can treat him. Settings: `medic.json` `/acts`.
- **Leg wounds and tripping.** Hits in the leg make a soldier stumble or fall. Some lose the use of their legs and crawl to cover. Settings: `member.json` `/wounds`; `medic.json` `/disabled`. In game: the stumble was seen, but it is broken now: a wounded soldier spasms on the floor, and a shot can end the match with a script error.
- **Arm hits and dropped weapons.** A hit in the arm can make a soldier drop his weapon. He then goes to pick it up. Settings: `member.json` `/disarms`. In game: broken now, no arm animation and no weapon drop.
- **Flinching.** Soldiers flinch by the part that was hit, from near misses, behind cover and while burning. Settings: `member.json` `/flinches`, `/cover_flinches`. In game: broken now, soldiers do not flinch.
- **Bodies stay and matter.** Dead soldiers stay as bodies that others find, check, search or loot. A find makes them suspicious. Settings: `remains.json`; `medic.json`; event `soldier.died`.
- **Spectres and bodies.** Spectres make sure that a body is dead, dump bodies and can grab a soldier. Settings: `medic.json` `/acts`.
- **Prisoners.** A man who surrendered to the other side can be taken, led off or executed. Settings: `medic.json` `/acts`.
- **Marvins, prowlers and flyers.** A Marvin tries to save or drags away a man, prowlers eat or drag off bodies, and flyers carry them away. Settings: `medic.json` `/acts`.
- **Damage by weapon.** Some hits do more: heads burst, bodies are torn apart or burn, by weapon and distance. Settings: `actuation.json`.
- **Burning, gibs and burst heads.** Fire weapons leave him burning; a Titan step or some blasts tear him apart; sniper shots can burst the head. Settings: `actuation.json` hit_rules.
- **Paired melee.** Close fights use clips made for 2 bodies. Settings: `repertoire.json`.
- **Machines that can be hacked.** Spectres, drones and gunships can be marked as hackable. Settings: `script-bridge.json`.

## Talk, signals and radio

- **Spoken orders and reports.** Orders and reports are real messages. The others act only after they heard them, and a man who dies mid-sentence is not heard. Settings: `comms.json` `/types`. In game: heard.
- **Voices that fit.** Each soldier keeps 1 voice, lines fit the situation and are not repeated soon. Settings: `comms.json` `/catalog`; `voice-rules.json`.
- **Hand signals.** When a player watches, soldiers point or signal just before they act. They also signal when they have no spoken line. Settings: `comms.json` `/legibility`.
- **Calm talk.** Soldiers who suspect nothing talk to each other, also over the radio. It stops when somebody gets suspicious. Settings: `comms.json` `/banter`.
- **Listening in.** A player can tap the radio of a living or dead soldier and hear orders and calls. The squad may notice and stop using the radio. Settings: `comms.json` `/taps`.
- **Denying backup by radio.** A player who listens in can deny the call for backup, and learns where help will land. Settings: `comms.json` `/taps`.
- **Taken spectre as a tap.** A player who took over a spectre hears its old squad. Settings: `comms.json` `/taps/kinds/leech_spectre`.
- **Radio jamming.** Without a radio, soldiers share knowledge and orders only within earshot. An arc grenade cuts radios in its reach. Settings: `comms.json` `/radio`; property `comms.radio_cut`; event `script.jam`.
- **Faces.** Soldiers show about 25 kinds of expression, such as calm, angry, afraid, dazed, grieving and relieved. Settings: `repertoire.json` `/faces`. In game: confirmed.

## Routines outside a fight

- **At ease until something happens.** Soldiers who suspect nothing stand and walk relaxed instead of searching all the time. Settings: `alert.json`; `patrol-animation.json`. In game: confirmed.
- **Daily routines.** They sit, lean on walls, work at consoles, guard corners and railings, walk rounds, visit and talk to each other, and play with a weapon or knife. Settings: `idle.json` `/rows`.
- **Unarmed men.** People without a weapon stroll and sit longer, and do not stand guard. Settings: `arms` in `idle.json`.
- **Alarm breaks the routine.** A sign of danger ends what they do, with a matching get-up animation. Settings: `alarm` in `idle.json`.
- **Patrols.** Squads walk patrols together, stop and look around, and walk crouched or relaxed by alert level. Settings: map key `npc_intellect_patrol` or `rb_npc_wander`.
- **Patrol routes that work.** Linked patrol points on the same piece of ground no longer stop a patrol. Settings: `patrol.json`.
- **Guard posts.** A squad or soldier can guard a post and return to it. Settings: plan `guard_post`; `actuation.guard_post`.
- **Salute.** Soldiers salute a friendly player who comes near. Settings: `actuation.json`.
- **Sit, lean and guard.** They sit, also unarmed for long rests, lean, guard left and right corners and stand at railings. Settings: `idle.json`.
- **Work at a console.** They work at consoles they find in the map. Settings: `idle.json`.
- **Talk and visit.** They visit a mate, stand around together and talk. Settings: `idle.json`.
- **Gun and knife tricks.** They spin a pistol and play with a knife. Settings: `idle.json`.

## For mappers and scripters

- **Works on any map.** Cover, flanks, chokepoints, rooms, doorways and landing places are worked out from the map itself. No hints have to be placed. Settings: `world.json` `/survey`.
- **Saved map survey.** What was worked out about a map is saved and used again. A missing file only costs time. Settings: `maps/ai/<map>.spatial`.
- **Shared use of ground.** Soldiers reserve places, ways and doorways, so they do not crowd the same spot. Danger, losses and fire mark the ground for a while. Settings: `world.json`.
- **Script access.** Map scripts can read, set, call, publish and listen to nearly everything with 11 functions. Settings: `NpcIntellect_Get`, `_Set`, `_Call`, `_Listen`, `_Publish`; command `core.write_reference` lists it all.
- **Live settings.** A script can change nearly every value while the game runs. The files on disk stay as they are. Settings: `NpcIntellect_SetSetting`.
- **Debug view (off as shipped).** Lines, texts, counters, a recorder and run checks show what soldiers think. Settings: `debug.json` `/enabled`. Start the game with `-npcdebug` to record everything soldiers decide and play to `platform/npc_intellect/debugger`.
- **Limited cost per frame.** Thinking has a time budget, uses other processor threads and serves soldiers near players first. Settings: `kernel.json`.
- **Patrol route.** An NPC walks a closed loop of linked move targets. Settings: key `rb_npc_loop` (first move target).
- **NPC area.** A box an NPC stays in; it is put back when it is pushed out. Settings: `rb_npc_area` box, and key `rb_npc_area` on the NPC.
- **Wander.** It walks to random places in its area and never fights. Settings: `rb_npc_wander`.
- **Friendly NPC.** It never attacks players and its hits do no harm. Settings: `rb_npc_friendly`.
- **Random weapon.** Each spawn picks 1 weapon from a list. Settings: `rb_npc_weapons`.
- **AI off, never dies, spawn at start, MRVN jobs.** Switches for test NPCs and props. Settings: `rb_npc_ai_off`, `script_buddha`, `rb_spawn_now`, `rb_npc_jobs`.
- **Squad behavior cycle.** A squad runs stages in turn: patrol, cover, spread, regroup, attack, defend, alert, relax. This is map script of ReBuild and does not go through NPC Intellect. Settings: entity `rb_npc_squad_cycle`, keys squadname, area, stages, stage_time, route, attack_target, show_stage.
- **Cover, patrol and search points.** Points for cover, vantage, patrol, search, assault, jumps and spawns can be placed. The ones that need the game's own level logic do nothing alone. Settings: the entity classes in that file.
- **NPC settings editor.** NPC settings, behavior selectors and schedules can be read, changed, copied to a new type and sent to a running local game. Settings: `resource_universal ai-data`.
- **Missing model is left out.** An NPC whose model the player lacks is removed instead of shown broken.
- **Ready scenes.** Drop pod, dropship, brawl, 2 grunts talking, MRVN CPR, repair crew and a barrel relay can be placed. Settings: anchor script name, such as `rut_dropship`.
- **Replace any job.** Own functions can bring help, pods or gadgets instead of the shipped ones. Settings: `script.run_task`, `script.can_run`, event `script.wanted`.
- **Map keys for own entities.** Scripts read and set keys on any entity. Settings: `script.key`, `script.set_key`.
- **Console test commands.** 96 DEV_ commands stage 1 feature each. Not installed with the plugin. Settings: `DEV_NpcHelp()`.
## Off, or not finished

- Rappelling and zipline guns work only for a soldier who has that ability, because `everyone` is false in `ropes.json`.
- Memory of a player between levels, and pressure that follows a player's skill, are off (`persistence` and `challenge` in
  `knowledge.json`).
- 348 clips for scripted scenes wait for approval in `repertoire.json`, so soldiers do not play them.
- The orders `search_place` and `place_device` have clips, but no plan gives them.
- Radio jammers and objects that tap a radio need a map script that publishes `script.jam` and `script.tap`.
- `rb_npc_wander` means "never fights" to ReBuild and "this squad patrols" to the plugin.
- ReBuild has no field yet for rank, aggression, difficulty and the security devices. Type the keys in by hand.
- Voices, looks and weapons of Titanfall 2 are made from your own Titanfall 2 when the mod is installed.

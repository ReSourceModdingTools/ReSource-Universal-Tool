# Fixed lists

[Back to the contents](README.md)

Settings that only take a value from a fixed list. In a script use the name, not the number. More lists: [Constants](lists/constants.md).

## Teams

| Name | Number |
|---|---|
| `TEAM_ANY`, `TEAM_INVALID` | -1 |
| `TEAM_UNASSIGNED` | 0 |
| `TEAM_SPECTATOR` | 1 |
| `TEAM_IMC`, `TEAM_MULTITEAM_FIRST` | 2 |
| `TEAM_MILITIA` | 3 |
| `TEAM_NPC_FRIENDLY_TO_PLAYERS` | 101 |
| `TEAM_NPC_HOSTILE_TO_ALL` | 102 |
| `TEAM_MULTITEAM_LAST` | 127 |

In a mode with many squads, the first squad is team 2, the next is 3 and so on.

## Hit groups

| Name | Number |
|---|---|
| `HITGROUP_GENERIC` | 0 |
| `HITGROUP_HEAD` | 1 |
| `HITGROUP_CHEST` | 2 |
| `HITGROUP_STOMACH` | 3 |
| `HITGROUP_LEFTARM` | 4 |
| `HITGROUP_RIGHTARM` | 5 |
| `HITGROUP_LEFTLEG` | 6 |
| `HITGROUP_RIGHTLEG` | 7 |
| `HITGROUP_GEAR` | 8 |

## Damage types

These are flags. Add them up.

| Name | Number |
|---|---|
| `DMG_CRUSH` | 1 |
| `DMG_BULLET` | 2 |
| `DMG_BURN` | 8 |
| `DMG_FALL` | 16 |
| `DMG_BLAST` | 32 |
| `DMG_NO_NPC_SOUND_EVENT` | 64 |
| `DMG_SKEW_FORCE_UPWARD` | 128 |
| `DMG_PREVENT_PHYSICS_FORCE` | 1024 |
| `DMG_REMOVENORAGDOLL` | 2097152 |
| `DMG_MELEE_ATTACK` | 536870912 |
| `DMG_MELEE_EXECUTION` | 1073741824 |

A projectile that a player shoots at an NPC has damage type 0. Do not test for `DMG_BULLET` to find out whether something was shot.

## Offhand slots

| Name | Number | Holds |
|---|---|---|
| `OFFHAND_RIGHT` | 0 | Grenade |
| `OFFHAND_LEFT`, `OFFHAND_TACTICAL` | 1 | Tactical ability |
| `OFFHAND_ANTIRODEO`, `OFFHAND_SLOT_FOR_CONSUMABLES` | 2 | Healing items |
| `OFFHAND_EQUIPMENT` | 3 | Equipment |
| `OFFHAND_INVENTORY`, `OFFHAND_ULTIMATE` | 4 | Ultimate ability |
| `OFFHAND_MELEE` | 5 | Melee |

## Kinds of weapon

For `weapon_type_flags` in a weapon file.

| Name | Number |
|---|---|
| `WPT_PRIMARY` | 1 |
| `WPT_MELEE` | 2 |
| `WPT_TACTICAL` | 4 |
| `WPT_ULTIMATE` | 8 |
| `WPT_CONSUMABLE` | 16 |
| `WPT_INCAP_SHIELD` | 32 |
| `WPT_GRENADE` | 64 |
| `WPT_OTHER` | 128 |

## Effect attach types

| Name | Number | The effect is |
|---|---|---|
| `FX_PATTACH_ABSORIGIN` | 0 | At the place of the entity, and stays there |
| `FX_PATTACH_ABSORIGIN_FOLLOW` | 1 | At the entity, and moves with it |
| `FX_PATTACH_ABSORIGIN_FOLLOW_NOROTATE` | 2 | The same, without turning |
| `FX_PATTACH_CUSTOMORIGIN` | 3 | At a place you set |
| `FX_PATTACH_CUSTOMORIGIN_FOLLOW` | 4 | At a place you set, and moves with the entity |
| `FX_PATTACH_CUSTOMORIGIN_FOLLOW_NOROTATE` | 5 | The same, without turning |
| `FX_PATTACH_POINT` | 6 | At a point of the model, and stays there |
| `FX_PATTACH_POINT_FOLLOW` | 7 | At a point of the model, and moves with it |
| `FX_PATTACH_POINT_FOLLOW_NOROTATE` | 8 | The same, without turning |
| `FX_PATTACH_EYES_FOLLOW` | 9 | At the eyes |
| `FX_PATTACH_OVERHEAD_FOLLOW` | 10 | Above the head |
| `FX_PATTACH_WORLDORIGIN` | 11 | At a place in the world |
| `FX_PATTACH_ROOTBONE_FOLLOW` | 12 | At the first bone |
| `FX_PATTACH_EYEANGLES_FOLLOW` | 13 | At the eyes, and turns with the view |
| `FX_PATTACH_CAMANGLES_FOLLOW` | 14 | Turns with the camera |

## Where a widget is drawn

| Name | Number |
|---|---|
| `RUI_DRAW_WORLD` | 2 |
| `RUI_DRAW_VIEW_MODEL` | 3 |
| `RUI_DRAW_COCKPIT` | 5 |
| `RUI_DRAW_HUD` | 6 |
| `RUI_DRAW_POSTEFFECTS` | 7 |

## Trace masks

What a line or box stops at.

| Name | Stops at |
|---|---|
| `TRACE_MASK_SOLID` | Everything solid |
| `TRACE_MASK_PLAYERSOLID` | What stops a player |
| `TRACE_MASK_NPCSOLID` | What stops an NPC |
| `TRACE_MASK_SHOT` | What stops a bullet, with the exact body |
| `TRACE_MASK_SHOT_HULL` | The same, with simple shapes |
| `TRACE_MASK_VISIBLE` | What blocks the view |
| `TRACE_MASK_OPAQUE` | What light does not pass |
| `TRACE_MASK_WATER` | Water |

Names that end in `_BRUSHONLY` see only the walls and floors of the map, not models. Names that end in `_AND_NPCS` see NPCs too.

## Body sizes of NPCs

| Name | Number | Navigation size | Who |
|---|---|---|---|
| `HULL_HUMAN` | 0 | small | Grunts, Spectres, Stalkers, ticks |
| `HULL_MEDIUM` | 1 | medium | Reapers |
| `HULL_FLYING_VEHICLE` | 2 | | Flying vehicles |
| `HULL_SMALL` | 3 | | Drones. They fly |
| `HULL_TITAN` | 4 | large | Titans |
| `HULL_GOLIATH` | 5 | extra large | Goliaths |
| `HULL_PROWLER` | 6 | medium short | Prowlers |

The sizes in units are in [Navigation sizes](npcs-and-navigation.md#navigation-sizes).

## NPC flags

| Name | Number | What it allows |
|---|---|---|
| `NPC_ALLOW_PATROL` | 1 | Walk around |
| `NPC_ALLOW_INVESTIGATE` | 2 | Look into noises |
| `NPC_ALLOW_FLEE` | 4 | Run away |
| `NPC_ALLOW_HAND_SIGNALS` | 8 | Hand signs |
| `NPC_STAY_CLOSE_TO_SQUAD` | 16 | Stay with the squad |

## Types and places of network variables

Type: `SNVT_BOOL`, `SNVT_INT`, `SNVT_UNSIGNED_INT`, `SNVT_BIG_INT`, `SNVT_FLOAT_RANGE`, `SNVT_FLOAT_RANGE_OVER_TIME`, `SNVT_TIME`, `SNVT_ENTITY`. Use the names. Their numbers are not confirmed.

Place: `SNDC_GLOBAL`, `SNDC_PLAYER_GLOBAL`, `SNDC_PLAYER_EXCLUSIVE`, `SNDC_TITAN_SOUL`, `SNDC_DEATH_BOX`. How many fit is in [Limits](limits.md#scripts-and-network).

## Loot tiers

| Name | Number | Colour |
|---|---|---|
| `eLootTier.NONE` | 0 | |
| `eLootTier.COMMON` | 1 | Grey |
| `eLootTier.RARE` | 2 | Blue |
| `eLootTier.EPIC` | 3 | Purple |
| `eLootTier.LEGENDARY` | 4 | Gold |
| `eLootTier.HEIRLOOM` | 5 | Red |

## Modes

`eGamemodes`: `MENUFALL` 0, `TEAM_DEATHMATCH` 1, `SURVIVAL` 2, `FREELANCE` 3, `CUSTOM_CTF` 4. Modes added by the server's scripts follow after these. A mode that a mod registers gets a number from 1000.

## Internal names of weapons

The name of a gun in the files starts with `mp_weapon_`.

| In the game | File name after `mp_weapon_` |
|---|---|
| Alternator | `alternator_smg` |
| Charge Rifle | `defender` |
| Devotion | `esaw` |
| EVA-8 | `shotgun` |
| Flatline | `vinson` |
| G7 Scout | `g2` |
| Havoc | `energy_ar` |
| Hemlok | `hemlok` |
| Kraber | `sniper` |
| L-STAR | `lstar` |
| Longbow | `dmr` |
| Mastiff | `mastiff` |
| Mozambique | `shotgun_pistol` |
| P2020 | `semipistol` |
| Peacekeeper | `energy_shotgun` |
| Prowler | `pdw` |
| R-301 | `rspn101` |
| R-99 | `r97` |
| RE-45 | `autopistol` |
| Triple Take | `doubletake` |
| Volt | `volt_smg` |
| Wingman | `wingman` |

## Internal names of Legends

| In the game | Name in the files |
|---|---|
| Bangalore | `firesupport` |
| Bloodhound | `tracker` |
| Caustic | `gas` |
| Gibraltar | `gunner` |
| Lifeline | `medic` |
| Mirage | `holopilot` |
| Octane | `stim` |
| Pathfinder | `grapple` |
| Wattson | `barricade` |
| Wraith | `pilot_phase` |

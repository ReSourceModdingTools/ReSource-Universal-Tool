# Weapons

[Back to the contents](README.md)

How a weapon file works and what the important settings do.

- Every setting name: [Weapon settings](lists/weapon-settings.md).
- The sums for damage, fire rate and field of view: [Units and formulas](units-and-formulas.md#damage).
- How to do it in ReArmory: [Scripts and weapons](steps/scripts-and-weapons.md).

## The file

Each weapon is a text file in `scripts/weapons/`. The name of the file is the name of the weapon.

```
#base "_base_assault_rifle.txt"

WeaponData
{
	"printname"            "#WPN_MY_RIFLE"
	"fire_rate"            "12.0"
	"damage_near_value"    "18"
	"ammo_clip_size"       "25"

	Mods
	{
		"my_fast_mod"
		{
			"fire_rate"    "*1.2"
		}
	}
}
```

- `#base` takes over everything from another file. What you write yourself wins.
- A setting name that the game does not know stops the game with an error.
- A weapon file can have the blocks `MP_BASE`, `SP_BASE` and `PVE_BASE`. `SP_BASE` counts in single player, `MP_BASE` in every other match, and `PVE_BASE` on top of that in PVE.
- `UiData1`, `UiData2` and so on set up the screens on the gun. `RUI_CrosshairData` sets up the crosshair.

"Clip" in a setting name means the magazine.

## Important settings

### Shooting

| Setting | What it does | When not set |
|---|---|---|
| `fire_rate` | Shots per second | 1.0 |
| `fire_mode` | The slot the weapon is used from: `automatic`, `offhand`, `offhandHybrid`, `offhandInstant`, `offhandMelee` | |
| `is_semi_auto` | 1 fires 1 shot per press | |
| `burst_fire_count` | Shots in a burst. 0 is no burst | 0 |
| `projectiles_per_shot` | Pellets per shot. More than 12 stops the game | 1 |
| `ammo_per_shot` | Ammo per shot | 1 |
| `ammo_clip_size` | Size of the magazine | -1 |

### Damage

| Setting | What it does | When not set |
|---|---|---|
| `damage_near_value`, `damage_near_distance` | Damage up to this distance | not used |
| `damage_far_value`, `damage_far_distance` | Damage from this distance on | not used |
| `damage_very_far_value`, `damage_very_far_distance` | A third step | not used |
| `damage_falloff_type` | `linear` straight line, `inverse` fast at first. It is a word, not a number | `linear` |
| `damage_inverse_distance` | How fast it drops with `inverse`. Must be set then | -1 |
| `damage_headshot_scale` | Headshot | 1.5 |
| `damage_shield_scale` | Against shields | 1 |
| `damage_unshielded_scale` | Against a target without a shield | 1 |

- Names that end in `_titanarmor` are for Titans. Without them, the normal value is used.
- Names that start with `npc_` are for shots that an NPC fires. Without them, the normal value is used.
- Do not use `npc_damage_very_far_value` and `npc_damage_very_far_distance`. The game mixes them up and deals the distance as damage. A distance of 5000 would deal 5000 damage. No weapon of the game uses them.

### Spread

| Setting | What it does | When not set |
|---|---|---|
| `spread_stand_hip` | Spread while standing, not aiming, in degrees | 5 |
| `spread_decay_rate` | How fast it gets smaller again, degrees per second | 5 |
| `spread_decay_delay` | Seconds before that starts | 0.1 |

When the others are not set:

- For another stance, such as `spread_stand_ads`, and those that start with `spread_crouch_` or `spread_air_`: -1.
- `spread_moving_increase_rate` and `spread_moving_decay_rate`: 75.
- `spread_time_to_max`, and those that start with `spread_kick_on_fire_` or `spread_max_kick_`: 0.

### Aiming

| Setting | What it does | When not set |
|---|---|---|
| `zoom_time_in`, `zoom_time_out` | Seconds to aim, and to stop aiming | 0.1 |
| `zoom_fov` | Field of view while aiming. Smaller is more zoom | 40 |
| `ads_move_speed_scale` | Walking speed while aiming | 0.5 |

Aiming times in the game, in and out:

| Kind | Close optics |
|---|---|
| Pistol | 0.22, 0.20 |
| Shotgun, SMG | 0.24, 0.22 |
| Assault rifle, marksman rifle | 0.29, 0.25 |
| LMG | 0.36, 0.32 |
| Sniper rifle | 0.37, 0.33 |

A tactical stock multiplies them by 0.85, 0.80 or 0.75. A sniper stock by 0.90, 0.85 or 0.80.

## Weapon mods

A mod changes settings while it is on the weapon: an optic, a stock, a hop-up.

| Written as | What it does | 20 becomes |
|---|---|---|
| `"25"` | Sets | 25 |
| `"++5"` | Adds | 25 |
| `"--5"` | Takes away | 15 |
| `"*1.5"` | Multiplies | 30 |
| `"/2"` | Divides | 10 |
| `"5++"`, `"5--"` | Adds or takes away at the very end | 25, 15 |
| `"<KEEP_DEFAULT>"` | Leaves it alone | 20 |

- The order is always: set, add, multiply, add at the end.
- Whole numbers are rounded at the end, and .5 goes up.
- If 2 mods that are on the weapon both set the same value to something different, no mod is applied and the weapon works as if it had none.
- 1 weapon file can have 31 mods, and 512 changes in total.

Example with 2 mods, `++5` and `*1.5`, on 20: 20 + 5 = 25, x 1.5 = 37.5, rounded to 38.

## Weapon callbacks

A weapon file can name script functions that run when something happens. The setting name is the event. The value is the name of your function.

| Setting | Your function | When |
|---|---|---|
| `OnWeaponActivate`, `OnWeaponDeactivate` | `void ( entity weapon )` | Taken out, put away |
| `OnWeaponPrimaryAttack` | `var ( entity weapon, WeaponPrimaryAttackParams params )` | It fires |
| `OnWeaponNpcPrimaryAttack` | the same | An NPC fires it |
| `OnWeaponToss`, `OnWeaponTossReleaseAnimEvent` | the same | A throw starts, and the item leaves the hand |
| `OnWeaponBulletHit` | `void ( entity weapon, WeaponBulletHitParams params )` | A bullet hits |
| `OnWeaponReload` | `void ( entity weapon, int milestone )` | Reloading, at each step |
| `OnWeaponOwnerChanged` | `void ( entity weapon, WeaponOwnerChangedParams params )` | Somebody else has it |
| `OnWeaponStartZoomIn`, `OnWeaponStartZoomOut` | `void ( entity weapon )` | Aiming starts, ends |
| `OnWeaponReadyToFire` | `void ( entity weapon )` | It can fire again |
| `OnWeaponChargeBegin` | `bool ( entity weapon )` | Charging starts. `false` stops it |
| `OnWeaponChargeEnd` | `void ( entity weapon )` | Charging ends |
| `OnProjectileCollision` | `void ( entity projectile, vector pos, vector normal, entity hitEnt, int hitbox, bool isCritical )` | A projectile hits |
| `OnProjectileIgnite` | `void ( entity projectile )` | A projectile starts to burn |

- `OnWeaponPrimaryAttack` gives back the ammo it used, as a whole number.
- The fields of `params` for an attack: `pos`, `dir`, `firstTimePredicted`, `burstIndex`, `barrelIndex`. For a hit: `hitEnt`, `startPos`, `hitPos`, `hitNormal`, `dir`.
- There is no `OnWeaponFire`. Use `OnWeaponPrimaryAttack`.
- These functions run on the server and on the player's computer. Both must do the same thing, or shots look wrong to the player.

## Adding a new weapon

1. Put the weapon file in `scripts/weapons/` of your mod.
2. Put its models and materials in an RPAK of the mod, and list that in `paks/Win64/preload.rson`.
3. In a script, call `PrecacheWeapon` with its name on the server and on the client. Without it the weapon cannot be given.
4. Give it with `player.GiveWeapon`, or `player.GiveOffhandWeapon` for an ability.

- The RPAK must be loaded before `PrecacheWeapon` runs.
- `RegisterWeaponForUse( name )` precaches it and also looks its name up in `eDamageSourceId`, the scripts' list of causes of damage. A new name that is not in the list is a script error, so use `PrecacheWeapon` for it. There is room for only 2 more damage causes from mods before the message that shows a hit fails.
- The game can hold 255 weapon types in total. See [Limits: weapons](limits.md#weapons).

To test a change without a restart, use `weapon_reparse` in the console.

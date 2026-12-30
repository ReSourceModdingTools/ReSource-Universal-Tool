# Names the game looks for

[Back to the contents](README.md)

The game and its scripts look for these names, keys and sizes. They were chosen by Respawn and cannot be changed in a map. Spell them exactly, with the same capital letters.

The last column says what happens without them.

## Files of a map

| Name | What it is | Without it |
|---|---|---|
| `maps/<map>.bsp` | The map | It does not load |
| `maps/<map>_script.ent`, `_snd.ent`, `_fx.ent`, `_env.ent`, `_spawn.ent` | The entities, sorted by kind | A file that the map names but that is missing stops the game |
| `maps/navmesh/<map>_<size>.nm` | Where NPCs can walk, 1 file per body size | NPCs of that size stand still |
| `maps/graphs/<map>.ain` | Points for NPCs | NPCs have no points to choose from. What they do then was not checked |
| `scripts/levels/<map>.rson` | Settings of the map | Defaults are used |
| `scripts/levels/settings/<map>.kv` | Extra RPAKs, key `PakList` | Models and materials in them are missing |

### Rules for the name of a map

- It starts with `mp_`. With another start, the game does not load everything a multiplayer map needs, and it can pick the playlist `solo`.
- Only small letters, digits and underscores.
- At most 54 characters.
- Keep `_pve` out of the name if your map is not for PVE. In a PVE match the game loads `common_pve.rpak` instead of `common_mp.rpak`. Whether it looks for `_pve` in the name of the map or of the playlist is [not clear](gaps.md#not-known).

## Files of a mod

| Name | What it is | Without it |
|---|---|---|
| `mods/<folder>/mod.vdf` | Name and id of the mod | The folder is not a mod |
| `mods/mods.vdf` | Which mods are on: 1 or 0 | |
| `scripts/vscripts/scripts.rson` | The scripts to load | No script of the mod runs |
| `paks/Win64/preload.rson` | The RPAKs to load | The files are there but are not loaded |
| `scripts/audio/banks.rson` | The sound banks | Sounds are silent |

`mod.vdf` needs all 5 of these, and none may be empty: `author`, `name`, `id`, `description`, `version`. The id has at least 4 characters, only letters, periods and underscores. No digits.

## Script names (script_name)

| Name | On | What it makes |
|---|---|---|
| `survival_lootbin` | `prop_dynamic` | Loot bin |
| `survival_door_plain` | `prop_dynamic` | Plain door |
| `survival_door_model` | `prop_dynamic` | Door chosen by the model |
| `survival_door_sliding` | `prop_dynamic` | Sliding door |
| `LootVaultDoor`, `LootVaultDoorRight` | `prop_door` | The 2 doors of a vault |
| `LootVaultPanel` | `prop_dynamic` | The panel of a vault |
| `CausticLabDoor` | `prop_door` | Lab door |
| `CausticLabAccess` | `prop_dynamic` | Lab panel |
| `static_loot_tick_spawn` | `info_target` | Place for a loot tick |
| `geyser_jump` | `info_target` | Geyser. Only the scripts of the World's Edge maps look for it. For another map, ReBuild adds that script when it builds the map |
| `skydive_tower` | `zipline` | The zipline of a jump tower. The name alone does nothing |
| `jump_tower` | `prop_dynamic` | The base of a jump tower. Used for the name in a ping. See [Jump tower](entities.md#jump-tower) |
| `_hover_tank_mover` | `script_mover` | Hover tank |

Without the name, the other things in this table are only a model or a point that does nothing.

## Editor classes (editorclass)

| Name | On | What it makes |
|---|---|---|
| `script_survival_jumppad` | `prop_dynamic` | Jump pad |
| `script_survival_survey_beacon` | `prop_dynamic` or `prop_script` | Survey beacon |
| `script_survival_revival_chamber` | `prop_dynamic` | Respawn chamber. Only in Survival. Works unless the playlist sets `survival_respawn_style` to something other than `respawn_chambers` |
| `script_rotator` | `script_mover_lightweight` | Something that turns |
| `script_seesaw` | `script_mover_lightweight` | Platform that tips |
| `script_mover_path` | `info_target` | Point of a path |

The 12 for triggers are in [Kinds chosen with editorclass](triggers.md#kinds-chosen-with-editorclass).

## Models the scripts expect

The scripts play animations by name, so another model needs animations with the same names.

| Thing | Model |
|---|---|
| Jump pad | `mdl/props/octane_jump_pad/octane_jump_pad.rmdl` |
| Loot bin | `mdl/props/loot_bin/loot_bin_01_animated.rmdl` |
| Survey beacon | `mdl/props/pathfinder_beacon_radar/pathfinder_beacon_radar_animated.rmdl` |

## Materials with a special meaning

| Material | What it does |
|---|---|
| `tools/toolsclip` | Invisible wall for players, NPCs and Titans. By the settings of the material, bullets and grenades pass. That was not tested |
| `tools/toolsplayerclip` | Invisible wall for players only. They cannot climb it. NPCs pass |
| `tools/toolsskybox` | Shows the sky. A closed map needs it all around |

Without a wall or sky surface around the map, players can leave it, and the light in the map is wrong.

## Sky and environment

| Name | Without it |
|---|---|
| `light_environment` | No sun and no light from the sky |
| `sky_camera` with `targetname` `skybox_cam_level` | No 3D sky |
| `env_fog_controller` | No fog |
| The texture named in `cloudmask` | Pink fog and light (seen in the game) |

## Text codes in prompts

The game replaces these with the key of the player:

| Code | Key |
|---|---|
| `%use%` | Use, tapped |
| `%use_long%` | Use, held |
| `%use_alt%` | The other use key |

A text that starts with `#` is a name in the language files. The game shows the translated text. If the name is missing, the player sees the name itself.

## Names in other places

- Weapon files: `scripts/weapons/<name>.txt`. The name of the file is the name of the weapon. The outer block must be `WeaponData`.
- NPC settings: `scripts/aisettings/classes.txt` lists them. A file that is not listed there does not exist for the game.
- Sound events: found by name. A wrong name is silent.

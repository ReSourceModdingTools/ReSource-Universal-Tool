# Entity classes

[Back to the contents](../README.md)

All 276 classes that ReBuild knows, with 1 line each. Some do nothing in Season 3 or only exist while a map is being compiled; the line says so. How to use the important ones is in [Entities](../entities.md) and [Triggers](../triggers.md).

## Classes that start with ai

| Class | What it is |
|---|---|
| `ai_changetarget` | Changes the target entity of an NPC or entity |
| `ai_hint` | Hint node that guides NPC behaviour at a spot |
| `ai_network` | Holds the compiled AI navigation node graph |
| `ai_skit_node` | Point where NPCs play a scripted skit |

## Classes that start with env

| Class | What it is |
|---|---|
| `env_beam` | Beam effect between two entities |
| `env_cascade_light` | Sun shadow cascades for the map |
| `env_cubemap` | Capture point for reflections on shiny surfaces nearby. Place it near them. Builds with baked lighting capture every env_cubemap and pack them into the map. Turn on _resource_projection_fit, or set mins and maxs, to line reflections up with the room. In-game reflections are not verified yet |
| `env_dropzone` | Area used for drops and deliveries |
| `env_entity_dissolver` | Dissolves entities with an effect |
| `env_explosion` | Explosion with damage on input |
| `env_fog_controller` | World fog for the map. Set fogenable to 1, then the fog keys. vl_color is 3 numbers from 0 to 1, not 0 to 255. Light shafts are seen in the game only |
| `env_laser` | Laser beam toward a target |
| `env_physexplosion` | Physics push explosion without damage |
| `env_physimpact` | Physics impulse along a direction |
| `env_shake` | Screen shake around a point |
| `env_soundscape` | Ambient soundscape for nearby players |
| `env_soundscape_proxy` | Uses another soundscape's settings here |
| `env_soundscape_triggerable` | Soundscape enabled by a trigger |
| `env_sprite` | Camera-facing sprite or glow |
| `env_sprite_oriented` | Sprite with a fixed orientation |
| `env_sun` | Does nothing in Season 3. For the sun use light_environment. Kept so that maps that have one can still be opened and edited |
| `env_wind` | Wind that moves trees, particles and cloth |

## Classes that start with func

| Class | What it is |
|---|---|
| `func_breakable` | Brush that breaks when damaged |
| `func_breakable_surf` | Breakable glass or surface brush |
| `func_brush` | Brush that can be toggled, hidden or moved |
| `func_brush_lightweight` | Cheap static toggleable brush |
| `func_movelinear` | Brush that slides along a direction |
| `func_physbox` | Brush simulated with physics |
| `func_pushable` | Brush players can push |
| `func_wallrun_curve` | Curve that shapes wall-running |
| `func_window_hint` | Marks a window for AI and gameplay |

## Classes that start with game

| Class | What it is |
|---|---|
| `game_gib_manager` | Limits the number of gibs |
| `game_operator` | Scripted game logic operator |
| `game_player_equip` | Gives players items |
| `game_player_team` | Changes a player's team |
| `game_text` | Shows text on screen |
| `game_ui` | Captures player input for scripted controls |

## Classes that start with info

| Class | What it is |
|---|---|
| `info_camera_link` | Links a camera to a target |
| `info_frontline` | Frontline marker for spawn logic |
| `info_guard_post` | Place where a soldier stands guard |
| `info_hardpoint` | Hardpoint objective location |
| `info_hardpoint_frontier` | Frontier hardpoint objective location |
| `info_hint` | Gameplay hint point |
| `info_intermission` | Camera position for intermission |
| `info_landmark` | Reference point for level transitions |
| `info_lightprobe` | Extra point where a build with Baked lighting samples light for the models nearest to it. The build also places probes by itself on every surface and static prop. Build again after moving it |
| `info_node` | Ground navigation node for NPCs |
| `info_node_air` | Air navigation node for flying NPCs |
| `info_node_air_hint` | Air node with a behaviour hint |
| `info_node_climb` | Climb navigation node |
| `info_node_cover_crouch` | Crouching cover position for NPCs |
| `info_node_cover_left` | Cover position, peek left |
| `info_node_cover_right` | Cover position, peek right |
| `info_node_cover_stand` | Standing cover position for NPCs |
| `info_node_cover_vantage` | Vantage cover position for NPCs |
| `info_node_hint` | Navigation node with a behaviour hint |
| `info_node_link` | Forces or blocks a link between nodes |
| `info_node_link_controller` | Toggles node links in an area |
| `info_node_safe_hint` | Safe spot hint for NPCs |
| `info_node_sniper` | Sniper position for NPCs |
| `info_null` | Reference point removed at spawn |
| `info_particle_system` | Plays a particle effect at this point. Set effect_name and load that EFCT before building |
| `info_particle_system_clientside` | Client side particle effect at this point. Set effect_name and load that EFCT before building |
| `info_placement_helper` | Snaps a placed object to this point |
| `info_player_deathmatch` | Free-for-all spawn point |
| `info_player_start` | Where a joining player appears by default, any team. Use this first. Map scripts can override it. Human starts and human spawns are only used if it is missing |
| `info_player_teamspawn` | No installed script reads it, so placing it alone does nothing. For join points use info_player_start |
| `info_radial_link_controller` | Links nodes radially around a point |
| `info_replacement_titan_spawn` | Marker named for a called in titan. Its script hookup is. commented out, so it does nothing by itself |
| `info_spawnpoint_control_panel` | Spawn point for a control panel |
| `info_spawnpoint_droppod` | Drop pod sized marker. The installed script code that asks for. drop pod points is switched off, so expect no effect |
| `info_spawnpoint_droppod_start` | Drop pod marker named for match start. No installed script reads it, so expect no effect |
| `info_spawnpoint_dropship` | Listed by the zipline script for dropship ziplines. No installed script uses that list, so expect no effect |
| `info_spawnpoint_dropship_start` | Dropship marker named for match start. No installed script reads it, so expect no effect |
| `info_spawnpoint_flag` | Flag spawn point |
| `info_spawnpoint_human` | Firing Range modes move players to a random one. Also the last join fallback after player start and human start. Some map scripts delete these |
| `info_spawnpoint_human_start` | Backup join point: a random one is used only if the map. has no info_player_start. Installed scripts ignore its team keys there |
| `info_spawnpoint_marvin` | Marvin spawn point |
| `info_spawnpoint_marvin_barrel` | Marvin barrel spawn point |
| `info_spawnpoint_mega_turret` | Mega turret spawn point |
| `info_spawnpoint_prowler` | Prowler spawn point |
| `info_spawnpoint_spectre` | Spectre spawn point |
| `info_spawnpoint_titan` | Titan sized marker. Its replacement titan hookup is commented out. in the installed scripts, so it does nothing by itself |
| `info_spawnpoint_titan_start` | Titan sized marker named for match start. Its titan hookup is. commented out in the installed scripts, so it does nothing by itself |
| `info_spawnpoint_turret` | Turret spawn point |
| `info_target` | Named point used by scripts and other entities |
| `info_teleport_destination` | Destination for teleport triggers |
| `info_vehicle_groundspawn` | Marker named for ground vehicles. No installed script reads it, so expect no effect |

## Classes that start with item

| Class | What it is |
|---|---|
| `item_blackbox` | Pickup item |
| `item_bomb` | Bomb objective item |
| `item_flag` | Capture the flag item |
| `item_healthcore` | Health pickup |
| `item_powerup` | Power-up pickup |
| `item_titan_battery` | Titan battery pickup |

## Classes that start with light

| Class | What it is |
|---|---|
| `light` | Shines in all directions from one point. Use light_spot for a cone, light_environment for the sun. Set color, intensity and distance. Baked into the map when the Build panel has Lighting on Baked |
| `light_dynamic` | Light that can change at runtime. Set distance and _light, otherwise it stays dark |
| `light_environment` | The sun and sky light of the map. Place 1 anywhere. Only its direction counts, not where it stands: turn it to move the sun across the sky. Pitch is the height of the sun, yaw is the side it shines from. Set color, brightness and ambient (the sky light) in Properties. If there are more, the preview uses the first one. Shadows are baked when the Build panel has Lighting on Baked |
| `light_probe_volume` | Volume on a moving func_brush, such as a train car, that keeps models inside lit as they were at the start. Set parentname to the name of the func_brush. Needs a build with Baked lighting |
| `light_spot` | Shines a cone in one direction. Turn it to aim, set the cone angles,. color, intensity and distance. Baked into the map when the Build panel has Lighting on Baked |

## Classes that start with npc

| Class | What it is |
|---|---|
| `npc_anchor` | Anchor point for NPC logic |
| `npc_bish` | Scripted character NPC |
| `npc_bullseye` | Invisible target for NPCs to shoot |
| `npc_drone` | Drone NPC |
| `npc_drone_cloak` | Cloaking drone NPC |
| `npc_drone_worker` | Worker drone NPC |
| `npc_dropship` | Dropship NPC |
| `npc_dummie` | Training dummy NPC |
| `npc_flyer` | Flyer creature NPC |
| `npc_frag_drone` | Explosive tick NPC |
| `npc_goliath` | Goliath NPC |
| `npc_gunship` | Gunship NPC |
| `npc_gunship_scripted` | Scripted gunship NPC |
| `npc_marvin` | Marvin robot NPC |
| `npc_operator` | Operator NPC |
| `npc_pilot` | Pilot NPC |
| `npc_pilot_elite` | Elite pilot NPC |
| `npc_prowler` | Prowler creature NPC |
| `npc_saito` | Scripted character NPC |
| `npc_sarah` | Scripted character NPC |
| `npc_soldier` | Soldier NPC |
| `npc_spectre` | Spectre robot NPC |
| `npc_spider` | Spider creature NPC |
| `npc_stalker` | Stalker robot NPC |
| `npc_super_spectre` | Reaper robot NPC |
| `npc_support` | Support NPC |
| `npc_titan` | Titan NPC |
| `npc_turret_mega` | Heavy turret NPC |
| `npc_turret_sentry` | Sentry turret NPC |

## Classes that start with path

| Class | What it is |
|---|---|
| `path_corner` | Waypoint on a path |
| `path_corner_crash` | Crash waypoint for flying NPCs |
| `path_patrol_point` | Patrol waypoint for NPCs |
| `path_search_point` | Search waypoint for NPCs |
| `path_track` | Track node for moving entities |

## Classes that start with player

| Class | What it is |
|---|---|
| `player` | Runtime player entity |
| `player_decoy` | Runtime holo decoy |
| `player_loadsaved` | Loads a saved game |
| `player_manager` | Runtime player manager |
| `player_speedmod` | Changes player speed on input |
| `player_tasklist` | Player objective list |
| `player_vehicle` | Runtime player vehicle |
| `player_waypoint` | Waypoint marker shown to players |

## Classes that start with point

| Class | What it is |
|---|---|
| `point_broadcastclientcommand` | Sends a console command to all clients |
| `point_camera` | Camera that renders to a screen |
| `point_clientcommand` | Sends a console command to a client |
| `point_droppoint` | Drop point marker |
| `point_enable_motion_fixup` | Fixes motion for physics props |
| `point_message` | Shows a world-space message |
| `point_playermoveconstraint` | Keeps players within a radius |
| `point_push` | Pushes entities around a point |
| `point_servercommand` | Runs a server console command |
| `point_spotlight` | Spotlight beam with a glow |
| `point_template` | Template that spawns copies of entities |
| `point_template_droppod` | Drop pod spawn template |
| `point_viewcontrol` | Takes over the player view |
| `point_viewproxy` | View proxy for scripted cameras |

## Classes that start with prop

| Class | What it is |
|---|---|
| `prop_control_panel` | Hackable control panel |
| `prop_death_box` | Death box with loot |
| `prop_door` | Animated door |
| `prop_droppod` | Drop pod model |
| `prop_dynamic` | Model that can animate, move or toggle |
| `prop_dynamic_lightweight` | Like prop_dynamic but costs players less. For decoration and simple loops. Why it is cheaper: the game can skip smoothing its animation, changes to its animation and its ragdoll. Drawbacks: its animation can look less smooth or not follow what a script plays. Use prop_dynamic for props that scripts animate |
| `prop_dynamic_override` | Dynamic model allowing any model |
| `prop_exfil_panel` | Apex's own exfiltration panel. The game's scripts remove it at level start. It only stays in a map when a script of your own mode keeps and uses it |
| `prop_physics` | Model simulated with physics |
| `prop_physics_override` | Physics model allowing any model |
| `prop_refuel_pump` | Refuel pump prop |
| `prop_script` | Model driven by scripts |
| `prop_shield` | Shield prop |
| `prop_static` | Static model baked into the map. Pick an opaque model. No collision, parenting or brushes in the current build |
| `prop_survival` | Survival loot item |
| `prop_weapon_rack` | Weapon rack prop |

## Classes that start with script

| Class | What it is |
|---|---|
| `script_marvin_job` | Job spot for Marvin robots |
| `script_mover` | Model moved by scripts |
| `script_mover_train_node` | Train node for script movers |
| `script_net_data_global` | Networked global script data |
| `script_ref` | Named point or reference for scripts |
| `script_ref_minimap` | Minimap marker for scripts |
| `script_startpoint` | Start point for scripts |

## Classes that start with trigger

| Class | What it is |
|---|---|
| `trigger` | Generic trigger volume |
| `trigger_auto_crouch` | Forces players to crouch inside |
| `trigger_brush` | Trigger driven by brush inputs |
| `trigger_capture_point` | Capture point zone |
| `trigger_cylinder` | Cylinder-shaped trigger |
| `trigger_cylinder_heavy` | Heavy cylinder trigger |
| `trigger_door` | Trigger that opens doors |
| `trigger_flag_clear` | Clears a script flag on touch |
| `trigger_flag_set` | Sets a script flag on touch |
| `trigger_gravity` | Changes gravity inside |
| `trigger_hardpoint` | Hardpoint capture zone |
| `trigger_hurt` | Damages entities inside |
| `trigger_impact` | Applies an impact force |
| `trigger_indoor_area` | Marks an indoor area |
| `trigger_location` | Named location shown to players |
| `trigger_location_sp` | Single-player location trigger |
| `trigger_look` | Fires when a player looks at a target |
| `trigger_mp_spawn_zone` | Spawn zone for multiplayer spawning |
| `trigger_multiple` | Trigger volume that fires every time something touches it. Jump towers use it with editorclass trigger_skydive |
| `trigger_no_grapple` | Blocks grappling inside |
| `trigger_no_zipline` | Blocks ziplines inside |
| `trigger_once` | Fires outputs once, then removes itself |
| `trigger_out_of_bounds` | Out of bounds zone that kills after a delay |
| `trigger_player_flashlight_off` | Turns the flashlight off |
| `trigger_player_flashlight_on` | Turns the flashlight on |
| `trigger_player_flashlight_zone` | Flashlight zone |
| `trigger_playermovement` | Changes player movement inside |
| `trigger_point_gravity` | Pulls entities toward a point |
| `trigger_proximity` | Fires based on distance to a point |
| `trigger_push` | Pushes entities in a direction |
| `trigger_remove` | Removes entities that touch it |
| `trigger_slip` | Makes surfaces slippery inside |
| `trigger_soundscape` | Activates a soundscape |
| `trigger_spawn` | Spawn trigger |
| `trigger_startpoint` | Start point trigger |
| `trigger_teleport` | Teleports entities to a destination |
| `trigger_weaponless` | Disables weapons inside |
| `trigger_wind` | Applies wind inside |

## Other classes

| Class | What it is |
|---|---|
| `aitesthull` | Hull used to test AI node reachability |
| `ambient_generic` | Plays a sound, looping or on input |
| `assault_assaultpoint` | Destination point for an NPC assault |
| `base_animating` | Generic animated model entity |
| `base_entity` | Generic engine base entity |
| `base_npc` | Generic NPC base class |
| `beam` | Draws a beam effect between two points |
| `color_correction` | Color grading inside a radius. Click Edit colors to change it. Set both falloffs to -1 to cover the map and preview it. Scripted fades are not supported |
| `crossbow_bolt` | Runtime projectile entity |
| `dynamic_prop` | Animated model that can change at runtime |
| `entity_blocker` | Invisible solid that blocks entities |
| `entity_link_page` | Link page connecting scripted entities |
| `envmap_volume` | Volume where everything reflects 1 chosen env_cubemap instead of the nearest one. Set target to the name of that env_cubemap. Needs a build with Baked lighting |
| `first_person_proxy` | First-person model proxy |
| `gamerules` | Game rules proxy entity |
| `gib` | Runtime debris piece |
| `global_non_rewinding` | Global entity excluded from lag compensation |
| `grapple_hook` | Runtime grapple hook |
| `grenade` | Runtime grenade projectile |
| `important_on_ent_sound` | Sound tied to an entity that must not drop |
| `infodecal` | Season 3 has no such entity, so it does nothing in the game. Place decals with the decal tool |
| `keyframe_rope` | Rope segment end point |
| `logic_proximity` | Fires outputs when entities come near |
| `move_rope` | Rope start point |
| `patrol_path` | Patrol route for NPCs |
| `phys_bone_follower` | Runtime physics bone follower |
| `physics_entity_solver` | Runtime physics penetration solver |
| `physics_npc_solver` | Runtime NPC physics solver |
| `physics_prop` | Runtime physics prop |
| `postprocess_controller` | Post-process settings for the map |
| `predicted_first_person_proxy` | Predicted first-person proxy |
| `rpg_missile` | Runtime missile |
| `search_path` | Search path for NPCs |
| `simple_physics_brush` | Brush with simple physics |
| `simple_physics_prop` | Prop with simple physics |
| `sky_camera` | Viewpoint of the 3D skybox and its scale |
| `skybox_swapper` | Switches to another 3D skybox |
| `soundent` | Runtime sound event manager |
| `spawner` | Spawns an NPC or entity on demand |
| `spotlight_end` | End point of a spotlight beam |
| `status_effect_plugin` | Runtime status effect |
| `stream_hint_point` | Marks a place whose textures should load early. The build does not write a texture streaming file yet, so it has no effect in the game for now |
| `te_tester` | Temporary entity test helper |
| `team_manager` | Runtime team manager |
| `titan_soul` | Runtime titan state |
| `trace_volume` | Volume tested by traces |
| `traverse` | Traversal path for NPCs |
| `turret` | Turret entity |
| `vgui_movie_display` | Plays a video on a surface |
| `vgui_screen` | In-world UI screen |
| `vgui_screen_team` | Team in-world UI screen |
| `viewmodel` | Runtime first-person weapon model |
| `vortex_sphere` | Runtime vortex shield |
| `water_lod_control` | Water detail distance settings |
| `weaponx` | Weapon entity |
| `window_pane` | Window pane |
| `world_items` | Runtime world item manager |
| `worldspawn` | The map's world geometry and global settings |
| `zipline` | Cable start. Place a zipline_end for the other side. The build regenerates the rest path, test the ride in game |
| `zipline_end` | Far end of a zipline cable. Needs a zipline start |

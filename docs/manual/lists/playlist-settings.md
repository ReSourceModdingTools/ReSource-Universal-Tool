# Playlist settings

[Back to the contents](../README.md)

The 901 playlist settings that the game's scripts read. How they are looked up is in [Playlists](../script-basics.md#playlists).

- Read as: the type the script asks for. A Bool must be written as `1` or `0`.
- Default: the value in the script when the playlist does not set it. "worked out" means that the script calculates it. Several values mean that different scripts use different defaults.

| Setting | Read as | Default |
|---|---|---|
| `4d_enable` | Bool | `false` |
| `about_text` | String | empty |
| `account_progression_version` | Int | `2` |
| `activate_passive_abilities` | Bool | `true` |
| `aegis_upgrades` | Int | `0` |
| `ai_execution_enabled` | Bool | `true` |
| `ai_force_junglespider_skin` | Int | `-1` |
| `ai_force_prowler_skin` | Int | `-1` |
| `aimassist_adspull_disabled` | Bool | `false` |
| `airdrop_data_round_" + i` | String | empty |
| `allow_no_fill_teams` | Bool | `false` |
| `allowSpectatingEnemySquad` | Bool | `true` |
| `always_enable_autotitans` | Int | `1` |
| `anim_fx_window_sound` | Bool | `true` |
| `area_sonar_scan_faster_scan_logic` | Bool | `true` |
| `area_sonar_scan_radius_override` | Float | worked out |
| `armory_health_spectre` | Int | `150` |
| `arrows_can_be_picked_up` | Bool | worked out |
| `arrows_stick_chance` | Float | worked out |
| `arrows_stick_disable` | Bool | `false` |
| `arrows_stick_into_player_dist` | Float | worked out |
| `arrows_stick_lifetime_player` | Float | worked out |
| `arrows_stick_lifetime_world` | Float | worked out |
| `arrows_stick_max_per_zone` | Int | worked out |
| `arrows_stick_max_player` | Int | worked out |
| `arrows_stick_max_unknown_zone` | Int | worked out |
| `arrows_stick_max_world` | Int | worked out |
| `ash_phase_breach_allow_end_on_movers` | Bool | worked out |
| `ash_phase_breach_allow_start_on_movers` | Bool | worked out |
| `ash_phase_breach_do_announce_ping` | Bool | `true` |
| `ash_phase_breach_max_2d_dist` | Float | worked out |
| `ash_phase_breach_max_angle_for_full_dist` | Float | worked out |
| `ash_phase_breach_max_mover_speed` | Float | worked out |
| `ash_tether_do_hit_ping` | Bool | `true` |
| `ash_tether_duration` | Float | worked out |
| `ash_tether_duration_upgraded` | Float | worked out |
| `ash_tether_health_drain_per_sec` | Float | worked out |
| `ash_tether_pull_maxvel` | Float | worked out |
| `ash_tether_radius` | Float | worked out |
| `ash_tether_refund_amount` | Float | worked out |
| `ash_tether_shield_dmg_scale` | Float | worked out |
| `ash_tether_stretch_dmg_scale` | Float | worked out |
| `ash_tether_velocity_dmg_scale` | Float | worked out |
| `ash_ult_persists_past_ash_death` | Bool | `true` |
| `ash_upgraded_max_phase_travel_time` | Float | worked out |
| `ash_void_vision_enabled` | Bool | `true` |
| `at_turrets_enabled` | Int | `0` |
| `attach_swaps_old_item_to_stowed_if_better` | Bool | `true` |
| `auto_heal_option` | Bool | `false` |
| `auto_pickup_ordnance` | Bool | `false` |
| `auto_refill_ammo_on_hit` | Bool | `false` |
| `bangalore_smoke_highlight` | Bool | `true` |
| `banner_event_show_success` | Bool | `false` |
| `battlechatter_enabled` | Bool | `true` |
| `beta_watermark` | Bool | `false` |
| `blackhole_activation_time` | Float | worked out |
| `blackhole_pull_time` | Float | worked out |
| `blackhole_stable_time` | Float | worked out |
| `blackhole_trophy_health_amount` | Float | worked out |
| `bleedout_can_force_bleedout_timeout` | Bool | `false` |
| `bleedout_death_prevention_allow_finishers` | Bool | `false` |
| `bleedout_death_prevention_enabled` | Bool | `false` |
| `bleedout_downedplayers_invulnerable` | Bool | `false` |
| `bleedout_enabled` | Bool | `false` |
| `bleedout_force_bleedout_time` | Float | `0.5` |
| `bleedout_has_infinite_self_res` | Bool | `false` |
| `bleedout_infinite_self_res_default_delay` | Float | `0.0` |
| `bleedout_infinite_self_res_delay_rise_on_bleedout` | Float | `0.0` |
| `bleedout_infinite_self_res_eliminate_with_self_res` | Bool | `true` |
| `bleedout_infinite_self_res_max_delay` | Float | worked out |
| `bleedout_infinite_self_res_only_with_living_squad` | Bool | `true` |
| `bleedout_limited_to_squadmates` | Bool | `false` |
| `bleedout_ping_los_block_enabled` | Bool | `true` |
| `block_ammo_spawning` | Bool | `false` |
| `blockable_door_can_be_hurt_by_melee` | Bool | `false` |
| `blockable_door_can_be_hurt_by_normal_weapons` | Bool | `false` |
| `blockable_door_can_be_hurt_by_special_kick` | Bool | `true` |
| `blockable_door_explosive_damage_mutiplier` | Float | `1.0` |
| `blockable_door_guaranteed_kick_kill_count` | Int | `2` |
| `blockable_door_health` | Int | `30` |
| `blockable_door_operation_duration` | Float | `0.61` |
| `blockable_door_regen_duration` | Float | `4.2` |
| `blockable_door_regen_enabled` | Bool | `false` |
| `blockable_door_regen_start_delay` | Float | `1.8` |
| `blockable_door_show_damage_numbers` | Bool | `false` |
| `blood_tt_drops_smart_loot` | Bool | worked out |
| `blood_tt_loot_override_hack` | Bool | worked out |
| `bloodhound_bird_cluster_max_count_owner` | Int | `3` |
| `bloodhound_bird_cluster_max_count_total` | Int | `12` |
| `bloodhound_scan_cone_fov` | Float | worked out |
| `bloodhound_scan_duration` | Float | `3.0` |
| `bloodhound_scan_version` | Int | `0` |
| `bloodhound_tt_enabled` | Bool | `true` |
| `bloodhound_tt_smartloot_enabled` | Bool | `false` |
| `bloodhound_tt_smartloot_gear_drop_rate` | Int | `70` |
| `bloodhound_ult_extension_end_time` | Float | `2.0` |
| `bloodhound_ult_extension_max_multiplier` | Float | `3.0` |
| `bloodhound_ult_extension_start_time` | Float | `10.0` |
| `bloodhound_ult_sonar_range` | Float | `0.0` |
| `bloodhound_ult_upgraded_duration` | Float | `40` |
| `bow_inspect_dof` | Bool | `true` |
| `caged_flyer_health` | Int | worked out |
| `caged_flyer_stay_in_aggro_time` | Float | worked out |
| `canyonlands_dynamic_hovertank_locations` | Int | `1` |
| `canyonlands_hovertank_flyin` | Int | `1` |
| `canyonlands_hovertanks_circle_index` | Int | worked out |
| `caustic_gas_causes_DOF_blur` | Bool | `false` |
| `caustic_teammate_forgiveness` | Bool | `false` |
| `caustic_teammate_protection` | Bool | `false` |
| `caustic_tt_enabled` | Bool | `true` |
| `character_reselect_enabled` | Bool | `false` |
| `character_select_time_max` | Float | `8.0` |
| `character_select_time_min` | Float | `6.0` |
| `charge_pylons_enabled` | Bool | `true` |
| `charge_pylons_raise_time_override` | Float | worked out |
| `charge_pylons_use_time_override` | Float | `5.0` |
| `charselect_enabled` | Bool | `true` |
| `charselect_intro_countdown_duration` | Float | `0.0` |
| `charselect_intro_music_start_time` | Float | `-0.8` |
| `charselect_intro_transition_duration` | Float | `3.0` |
| `charselect_outro_champion_present_duration` | Float | `8.0` |
| `charselect_outro_scene_change_duration` | Float | `4.0` |
| `charselect_outro_squad_present_duration` | Float | `6.0` |
| `charselect_outro_transition_duration` | Float | `3.0` |
| `charselect_picking_delay_after_all` | Float | `1.5` |
| `charselect_picking_delay_after_each_lock` | Float | `0.5` |
| `charselect_picking_delay_before_all` | Float | `0.0` |
| `charselect_picking_delay_on_first` | Float | `1.5` |
| `circular_reference_cleanup_enabled` | Bool | `true` |
| `comms_actions_flavor_debounce_time` | Float | `150.0` |
| `comms_actions_flavor_global_debounce_time` | Float | `90.0` |
| `cover_wall_switch_from_ult_delay` | Float | worked out |
| `crafting_pickup_grace_period` | Float | worked out |
| `credits_url` | String | empty |
| `crypto_drone_health` | Int | worked out |
| `crypto_drone_safe_spot_fix` | Bool | `true` |
| `crypto_drone_scan_linger` | Float | `0.0` |
| `crypto_drone_spawn_at_origin_defensive_fix` | Bool | `true` |
| `crypto_drone_upgraded_health` | Int | `100` |
| `crypto_emp_damage` | Int | `50` |
| `crypto_emp_hits_alter_tac` | Bool | `true` |
| `crypto_map_scan_cooldown_override` | Float | worked out |
| `crypto_map_scan_enabled` | Bool | `true` |
| `crypto_map_scan_enemy_time_on_map` | Float | worked out |
| `crypto_neurolink_range` | Float | worked out |
| `crypto_tactical_auto_reload_weapons` | Bool | `true` |
| `custom_consumable_list` | String | empty |
| `custom_grenade_list` | String | empty |
| `custom_hopup_list` | String | empty |
| `custom_loot` | Bool | `true` |
| `custom_onboarding` | Bool | `false` |
| `custom_weapon_list` | String | empty |
| `cycle_halo_playlists` | Bool | `false` |
| `damage_scale_" + characterRef.tolower()` | Float | `1.0` |
| `death_box_dist_check` | Bool | `true` |
| `death_screen_default_tab` | Int | worked out |
| `deathbox_diff_enabled` | Bool | `true` |
| `deathbox_flyer_health` | Int | worked out |
| `deathbox_items_per_server_frame` | Int | `8` |
| `deathbox_ondeath_enabled` | Bool | `true` |
| `deathcam_enabled` | Bool | `false` |
| `deathfield_attempts_until_min_pick_radius` | Int | `8` |
| `deathfield_circleDeviation_" + index` | Float | `1.0` |
| `deathfield_control_radius_inner` | Float | worked out |
| `deathfield_control_radius_outer` | Float | worked out |
| `deathfield_damagePercent_" + index` | Float | worked out |
| `deathfield_default_shrinkSpeed` | Float | `140.0` |
| `deathfield_end_on_script_locations` | Int | `0` |
| `deathfield_finalpos_maxlootdist` | Float | `3000.0` |
| `deathfield_finalpos_maxlootdist_tight` | Float | `1000.0` |
| `deathfield_play_sound_in_prematch` | Bool | `true` |
| `deathfield_preShrinkDuration_" + index` | Float | worked out |
| `deathfield_radius_" + i` | Float | `-1.0` |
| `deathfield_radius_" + index` | Float | worked out |
| `deathfield_shrinkSpeed_" + index` | Float | `-1.0` |
| `deathfield_starts_after_ship_flyout` | Bool | `true` |
| `deathfield_starts_in_prematch` | Bool | `false` |
| `default_shield_hp` | Float | `100` |
| `delay_between_random_playback` | Float | `0.2` |
| `description` | String | worked out |
| `desertlands_script_train_car_count` | Int | worked out |
| `desertlands_script_train_enable` | Bool | `true` |
| `desertlands_script_train_stoppanel_enabled` | Bool | `true` |
| `dev_force_everything_unlocked` | Bool | `false` |
| `dev_loadout_changeable_at_any_time` | Bool | `false` |
| `difficulty_damage_scaling_0` | Float | `1.0` |
| `difficulty_damage_scaling_1` | Float | `1.0` |
| `difficulty_damage_scaling_2` | Float | `1.0` |
| `difficulty_damage_scaling_3` | Float | `1.0` |
| `disable_core_stats` | Bool | `false` |
| `disable_default_music` | Bool | `false` |
| `disable_flavor_lines` | Int | `0` |
| `disable_minimap` | Bool | `false` |
| `disable_r5rdev_clientstats` | Bool | `false` |
| `disable_slide` | Bool | `false` |
| `disable_sonar_assist` | String | `" "` |
| `disable_targetinfo` | Bool | `false` |
| `dissolve_drops_time` | Float | `7` |
| `djumpnwrun_dash_enabled` | Bool | `false` |
| `dodge_dash_enabled` | Bool | `false` |
| `drop_loot_on_death` | Bool | `true` |
| `drop_optic_for_kitted_weapons` | Bool | `true` |
| `dropship_bounds_clamp_to_ring` | Bool | `false` |
| `dummie_kaleidoscope_ulti_decoy_count` | Int | `5` |
| `dummie_kaleidoscope_ulti_decoy_duration` | Float | `15.0` |
| `dummie_ult_danceparty_enable` | Bool | `true` |
| `dummie_ult_healing_enable` | Bool | `true` |
| `dummie_ult_lootfountain_enable` | Bool | `true` |
| `dummie_ult_range` | Float | `1500.0` |
| `dummie_ult_skydive_enable` | Bool | `false` |
| `dummies_agressivedummies` | Bool | `true` |
| `dummies_have_random_shields` | Bool | `true` |
| `dummies_horde_enabled` | Bool | `false` |
| `earn_meter_titan_multiplier` | Float | `1.0` |
| `elite_dev_playtest` | Bool | `false` |
| `elite_enabled` | Bool | `false` |
| `emblem` | String | empty |
| `emblem_color` | String | `"128 128 128 255"` |
| `enable_ads_hover` | Bool | `false` |
| `enable_afk_thread` | Bool | `true` |
| `enable_apex_screens` | Bool | `true` |
| `enable_battlepass` | Bool | `true` |
| `enable_bullet_slow` | Bool | `false` |
| `enable_emp_trap_friendly_fire` | Bool | `true` |
| `enable_gladiator_cards` | Bool | `true` |
| `enable_global_chat` | Bool | `true` |
| `enable_grapple_recovers_banner` | Bool | `false` |
| `enable_grx` | Bool | `true` |
| `enable_heals` | Bool | `false` |
| `enable_mirage_revive_cloak_upgrade` | Bool | `false` |
| `enable_motd` | Bool | worked out |
| `enable_nessies` | Bool | `false` |
| `enable_obituary` | Bool | `true` |
| `enable_one_class_per_team` | Bool | `true` |
| `enable_pickup_check_fix` | Bool | `true` |
| `enable_radar_on_respawn_beacons` | Bool | `true` |
| `enable_report` | Int | `2` |
| `enable_reporting` | Bool | `false` |
| `enable_spectre_hacking` | Int | `0` |
| `enable_squad_friend_invite` | Bool | `true` |
| `enable_squad_invite` | Bool | `true` |
| `enable_stats` | Bool | `true` |
| `enable_sun_flare_" + GetMapName()` | Int | `1` |
| `enable_supply_ship_v2` | Bool | `false` |
| `enable_teamNoFill` | Bool | `false` |
| `enable_weapon_inspect` | Bool | `true` |
| `enable_wraith_alert_effect` | Bool | `false` |
| `enable_zero_g` | Bool | `false` |
| `enabled_killstreak_obituary` | Bool | `false` |
| `enableFlyers` | Int | `1` |
| `evil_flyers` | Bool | `false` |
| `evil_leviathans` | Bool | `false` |
| `explosive_hold_culled_rack_weapon_classes` | String | `"pistol"` |
| `explosive_hold_floor_loot_group` | String | worked out |
| `explosive_hold_rack_loot_group` | String | worked out |
| `explosivehold_breachtriggers_enabled` | Bool | `false` |
| `explosivehold_noplacevols_enabled` | Bool | `false` |
| `explosivehold_start_open_and_empty` | Bool | `false` |
| `faq_community_count` | Int | `0` |
| `faq_community_version` | Int | `-1` |
| `faq_patchnotes_count` | Int | `0` |
| `faq_patchnotes_version` | Int | `-1` |
| `fast_revive_time_scaler` | Float | `.8` |
| `featured_mode_all_grapple` | Int | `0` |
| `featured_mode_amped_tacticals` | Int | `0` |
| `featured_mode_tactikill` | Int | `0` |
| `ffa` | Bool | `false` |
| `ffa_mode` | Bool | `false` |
| `filter_uncraftable_items` | Bool | `true` |
| `firingrange_aimtrainerbycolombia` | Bool | `false` |
| `firingrange_has_friendlyfire` | Bool | `true` |
| `flowstate_1v1mode` | Bool | `false` |
| `flowstate_afk_kick_enable` | Bool | `true` |
| `Flowstate_antiafk_grace` | Float | worked out |
| `Flowstate_antiafk_interval` | Float | `10.0` |
| `Flowstate_antiafk_warn` | Float | `15.0` |
| `flowstate_armed_and_dangerous_ltm` | Bool | `false` |
| `flowstate_change_ring_close_speeds_dynamically` | Bool | `false` |
| `flowstate_disable_all_map_triggers` | Bool | `false` |
| `flowstate_disable_doublejump_jumppad` | Bool | `false` |
| `flowstate_Enable_BRIGHWATER_By_Zero` | Bool | `false` |
| `flowstate_Enable_CAVE_By_BlessedSeal` | Bool | `false` |
| `flowstate_Enable_CUSTOMMAP_By_Biscutz` | Bool | `false` |
| `flowstate_Enable_Dustment_By_DEAFPS` | Bool | `false` |
| `flowstate_enable_editor_hud` | Bool | `false` |
| `flowstate_Enable_Encore` | Bool | `false` |
| `flowstate_Enable_Encore_Nuketown_By_AyeZee` | Bool | `false` |
| `flowstate_enable_health_bars` | Bool | `false` |
| `flowstate_Enable_Killhouse_By_AyeZee` | Bool | `false` |
| `flowstate_Enable_Killyard_By_DEAFPS` | Bool | `false` |
| `flowstate_Enable_MovementGym` | Bool | `false` |
| `flowstate_Enable_MovementGym_Logs` | Bool | `false` |
| `flowstate_Enable_NCanals_By_DEAFPS` | Bool | `false` |
| `flowstate_Enable_Nuketown_By_AyeZee` | Bool | `false` |
| `flowstate_enable_punch_boosting` | Bool | `false` |
| `flowstate_Enable_Rust_By_DEAFPS` | Bool | `false` |
| `flowstate_Enable_Shipment_By_AyeZee` | Bool | `false` |
| `flowstate_Enable_Shoothouse_By_DEAFPS` | Bool | `false` |
| `flowstate_Enable_SKILLTRAINER_By_Colombia` | Bool | `true` |
| `flowstate_enable_weapons_locked_sets` | Bool | `false` |
| `flowstate_Enable_WHITEFOREST_By_Zero` | Bool | `true` |
| `flowstate_evo_shields` | Bool | `false` |
| `flowstate_force_softened_locale` | Bool | `false` |
| `flowstate_give_random_custom_models_toall` | Bool | `false` |
| `flowstate_hackersVsPros` | Bool | `false` |
| `flowstate_headshots_only_gamemode` | Bool | `false` |
| `flowstate_limit_playback_per_slot_amount` | Int | `-1` |
| `flowstate_modified_movement` | Int | `0` |
| `flowstate_MovementGym_ClassicMovement` | Bool | `false` |
| `flowstate_MovementGym_ClassicMovement_AutoBHOP` | Bool | `false` |
| `flowstate_MovementGym_ClassicMovement_Type` | Int | `0` |
| `flowstate_rat_wipe_notification` | Bool | `false` |
| `flowstate_seconds_to_wait_without_players_before_restarting` | Int | `3600` |
| `flowstate_see_enemies_in_minimap` | Bool | `false` |
| `flowstateAdmin1` | String | `"ColombiaFPS"` |
| `flowstateAdmin2` | String | `"ColombiaFPS"` |
| `flowstateAdmin3` | String | `"ColombiaFPS"` |
| `flowstateAdmin4` | String | `"ColombiaFPS"` |
| `flowstateAdminTgive` | Bool | `true` |
| `flowstateAutoChangeLevelEnable` | Bool | `false` |
| `flowstateAutoreloadPrimary` | Bool | `true` |
| `flowstateAutoreloadSecondary` | Bool | `true` |
| `flowstateBubble` | String | `"255, 120, 32"` |
| `flowstateChosenAdminCharacter` | Int | `8` |
| `flowstateChosenCharacter` | Int | `8` |
| `flowstateDoorsEnabled` | Bool | `true` |
| `flowstateDoorsRegen` | Bool | `false` |
| `flowstateDroppodsOnPlayerConnected` | Bool | `false` |
| `flowstateDummyOverride` | Bool | `false` |
| `flowstateEndlessFFAorTDM` | Bool | `false` |
| `flowstateExtrashieldsEnabled` | Bool | `true` |
| `flowstateExtrashieldsSpawntime` | Float | `240` |
| `flowstateExtrashieldValue` | Float | `150` |
| `flowstateFiesta` | Bool | `false` |
| `flowstateFiestaDeathboxes` | Bool | `true` |
| `flowstateFiestaShieldsUpgrade` | Bool | `true` |
| `flowstateForceAdminCharacter` | Bool | `true` |
| `flowstateForceCharacter` | Bool | `true` |
| `flowstateGungame` | Bool | `false` |
| `flowstateGUNGAMERandomAbilities` | Bool | `false` |
| `flowstateHoster` | String | `"ColombiaFPS"` |
| `flowstateKickHighPingPlayer` | Bool | `true` |
| `flowstateKillshotEnabled` | Bool | `true` |
| `flowstateLockeedPOI` | Int | `0` |
| `flowstateLockPOI` | Bool | `false` |
| `flowstateMaxPingAllowed` | Int | `200` |
| `flowstateRandomGuns` | Bool | `false` |
| `flowstateRandomGunsMetagame` | Bool | `false` |
| `flowstateRandomTactical` | Bool | `false` |
| `flowstateRandomUltimate` | Bool | `false` |
| `flowstateResetKills` | Bool | `true` |
| `flowstateRoundsBeforeChangeLevel` | Int | `1` |
| `flowstateRoundtime` | Int | `1800` |
| `flowstateSurf` | Bool | `false` |
| `flowstateSURFLockeedPOI` | Int | `0` |
| `flowstateSURFLockPOI` | Bool | `false` |
| `flowstateSURFRoundtime` | Int | `800` |
| `flowstateTgiveDelay` | Float | `1.0` |
| `flowstateTimer` | Bool | `true` |
| `flyer_deathbox_friendlist_rui` | Int | worked out |
| `flyer_loot_epic_or_higher_cap` | Int | worked out |
| `flyers_to_spawn` | Int | `8` |
| `force_level_loadscreen` | Bool | `false` |
| `force_plane_to_spawn_without_players` | Bool | `false` |
| `forceUseCodeTriggers` | Bool | `true` |
| `fp_sprint_fx` | Bool | `false` |
| `freefall_show_musicpack` | Bool | `true` |
| `freelance_menus` | Bool | `false` |
| `freelance_npcs_drop_loot_on_death` | Bool | `false` |
| `fs_scenarios_playersPerTeam` | Int | `3` |
| `fs_stamina_mod` | Bool | `false` |
| `full_training_required` | Bool | `true` |
| `fullmap_pos_x` | Float | `-0.5` |
| `fullmap_pos_y` | Float | `-0.5` |
| `fullmap_size_scale` | Float | `0.94` |
| `gamemode_select_v2_enable` | Bool | `true` |
| `gameModeString` | String | empty |
| `gibraltar_fast_revive` | Int | `1` |
| `give_legend_tactical` | Bool | `false` |
| `give_weapon_stack_count_amount` | Int | `0` |
| `gm_hardcore_settings` | Int | `0` |
| `gravity_lift_keep_alive_time` | Float | worked out |
| `gravity_lift_lifetime` | Float | worked out |
| `ground_loot_enable` | Bool | `true` |
| `grx_" + ItemFlavor_GetHumanReadableRef( flav ) + "_count` | Int | `-1` |
| `grx_autoopen_currency_bundles` | Bool | `true` |
| `halo_radar_max_scan_distance` | Float | worked out |
| `halo_radar_update_time` | Float | `0.5` |
| `has_auto_banners` | Bool | `false` |
| `has_squad_based_ui` | Bool | `false` |
| `has_variable_speed_targets` | Bool | `true` |
| `health_jungle_spider` | Int | `42` |
| `health_overlay_enabled` | Int | `1` |
| `health_prowler` | Int | `114` |
| `health_shadow_prowler` | Int | `20` |
| `heatshield_allow_fast_revive` | Bool | worked out |
| `heatshield_dmgTickPercent_ring0` | Float | worked out |
| `heatshield_dmgTickPercent_ring1` | Float | worked out |
| `heatshield_dmgTickPercent_ring2` | Float | worked out |
| `heatshield_dmgTickPercent_ring3` | Float | worked out |
| `heatshield_dmgTickPercent_ring4` | Float | worked out |
| `heatshield_dmgTickPercent_ring5` | Float | worked out |
| `heatshield_dmgTickPercent_ring6` | Float | worked out |
| `heatshield_dmgTickPercent_ring7` | Float | worked out |
| `heatshield_dmgTickPercent_ring8` | Float | worked out |
| `heatshield_duration` | Float | worked out |
| `heatshield_fastHeal` | Bool | worked out |
| `heatshield_revive_time` | Float | worked out |
| `heatshield_self_revive_time` | Float | worked out |
| `heatshield_warning_pulse_count` | Int | worked out |
| `heatshield_warning_pulse_count_final` | Int | worked out |
| `helmet_lv1` | Float | worked out |
| `helmet_lv2` | Float | `0.5` |
| `helmet_lv3` | Float | worked out |
| `helmet_lv4` | Float | worked out |
| `hide_inventory_counter_in_prematch` | Bool | `false` |
| `horizon_lift_upgraded_combine_dist` | Float | `100` |
| `horizon_lift_upgraded_height` | Int | `600` |
| `horizon_lift_upgraded_lifetime` | Float | `5` |
| `horizon_upgraded_blackhole_activation_time` | Float | worked out |
| `horizon_upgraded_blackhole_destroy_refund` | Float | worked out |
| `horizon_upgraded_blackhole_health` | Float | worked out |
| `hot_zone_enable` | Bool | `true` |
| `hover_vehicles_enabled` | Bool | `true` |
| `hovertanks_chance_intro` | Float | `1.0` |
| `hovertanks_chance_mid` | Float | `0.33` |
| `hovertanks_count_intro` | Int | worked out |
| `hovertanks_count_mid` | Int | worked out |
| `hub_only` | Bool | `false` |
| `hud_projectile_hit_dots_disabled` | Bool | `false` |
| `hud_score_enabled` | Int | `1` |
| `hud_ultimate_ready_video` | Bool | `false` |
| `ignore_skydive_boundries` | Bool | `false` |
| `ignore_station_loot_bins` | Bool | `false` |
| `image` | String | empty |
| `infinite_dash_enabled` | Bool | `false` |
| `infinite_doomed_state` | Int | `1` |
| `infinite_heal_items` | Bool | `true` |
| `inventory_ammo_scale_stacksize` | Float | `1.0` |
| `inventory_counter_enabled` | Bool | `true` |
| `iron_rules` | Int | `0` |
| `is_elite_game` | Bool | `false` |
| `is_limited_time` | Bool | `false` |
| `is_practice_map` | Bool | `false` |
| `is_ranked_game` | Bool | `false` |
| `jump_from_plane_enabled` | Bool | `true` |
| `jump_pad_debounce_time` | Float | `1.0` |
| `jumpjet_fall_assistance` | Bool | `false` |
| `ketchup_1` | Bool | `false` |
| `ketchup_mod2` | Bool | `false` |
| `ketchup_mod6` | Bool | `false` |
| `ketchup_mod7` | Bool | `false` |
| `ketchup_mod8` | Bool | `false` |
| `kill_confirmed_sound` | Int | worked out |
| `kill_players_under_map` | Bool | `true` |
| `killreplay_after_time` | Float | `1.0` |
| `killreplay_after_time_short` | Float | `1.0` |
| `killreplay_before_time` | Float | `3.5` |
| `killreplay_before_time_short` | Float | `3.5` |
| `killreplay_deathcam_wait` | Float | `1.85` |
| `killreplay_thirdperson` | Bool | `false` |
| `killself_cooldown` | Float | `5` |
| `killself_enabled` | Bool | `true` |
| `leg_hitbox_override_" + characterRef.tolower()` | String | empty |
| `leviathan_increase_roar_frequency` | Bool | `false` |
| `leviathan_ult_adjustment_radius` | Int | worked out |
| `lifeline_res_slow_disabled` | Bool | `true` |
| `lifeline_shield_revive_enabled` | Bool | `false` |
| `loba_pas_eye_for_quality_range` | Float | `4500.0` |
| `loba_ult_melee_hits_to_kill` | Float | `2.85714285714` |
| `loba_ultimate_health` | Int | `150` |
| `loba_ultimate_max_concurrent` | Int | `1` |
| `loba_ultimate_nearby_loot_radius` | Float | `4500.0` |
| `loba_ultimate_open_duration` | Float | `0.3` |
| `loba_ultimate_refill_weapon_clip` | Bool | `true` |
| `loba_ultimate_respects_oob` | Bool | `true` |
| `loba_ultimate_upgraded_range_multiplier` | Float | `1.25` |
| `loba_ultimate_use_limit` | Int | `2` |
| `log_damage_to_obituary` | Bool | `false` |
| `log_pickup_to_obituary` | Bool | `false` |
| `loot_ammo_scale_per_drop` | Float | `1.0` |
| `loot_ceremony_currency_spins` | Bool | `true` |
| `loot_marvin_cooldown_duration` | Float | worked out |
| `loot_marvin_wait_nearby_players_duration` | Float | worked out |
| `loot_marvins_enabled` | Bool | `true` |
| `loot_rollers_vault_key_fx_hints` | Int | `1` |
| `loot_standard_survival_enabled` | Bool | `true` |
| `loot_tick_purchase_max` | Int | `10` |
| `loot_ticks_enabled` | Bool | `true` |
| `loot_vaults_enabled` | Bool | `true` |
| `lootbin_infected_chance` | Float | `0` |
| `lootbin_loot_enable` | Bool | `true` |
| `lootbin_spiders_chance` | Float | `0` |
| `lootbins_infinite` | Bool | `false` |
| `low_profile_no_leg_damage` | Bool | `true` |
| `lsm_mod1` | Bool | `false` |
| `lsm_mod10` | Bool | `false` |
| `lsm_mod11` | Bool | `false` |
| `lsm_mod12` | Bool | `false` |
| `lsm_mod4` | Bool | `false` |
| `lsm_mod6` | Bool | `false` |
| `lsm_mod7` | Bool | `false` |
| `lsm_mod8` | Bool | `false` |
| `lsm_mod9` | Bool | `false` |
| `mapping_distance_check_modifier` | Float | `0.5` |
| `mapping_distance_check_modifier_enabled` | Bool | `true` |
| `mapping_distance_check_range` | Float | `2000.0` |
| `mapping_snatoground_enabled` | Bool | `true` |
| `marvin_slot_cycle_length` | Float | worked out |
| `marvins_distance_buffer` | Float | worked out |
| `marvins_max_num` | Int | worked out |
| `marvins_max_num_armed` | Int | worked out |
| `match_ending_enabled` | Bool | `true` |
| `matchLossProtectionThreshold` | Int | `10` |
| `max_alliances` | Int | `0` |
| `max_assist_time_gap` | Float | worked out |
| `max_damage_history_time` | Float | worked out |
| `max_players` | Int | worked out |
| `max_rounds` | Int | `-1` |
| `max_score` | Int | `5` |
| `max_team_size` | Int | `1` |
| `max_teams` | Int | worked out |
| `menu_fall_ltm` | Int | `0` |
| `midgame_join_spectate` | Bool | `false` |
| `min_players` | Int | worked out |
| `minified_unitframes_enabled` | Bool | `false` |
| `minimap_sonar_pulse_on_respawn` | Int | `0` |
| `mirage_cloak_fx` | Bool | `true` |
| `mirage_rework_enabled` | Bool | `true` |
| `mobile_hmg_max_refund_percentage` | Float | worked out |
| `mobilerespawnbeacon_fastmrb_enabled` | Bool | `false` |
| `mode_fall_ltm` | Int | `0` |
| `mortar_ring_center_damage_per_tick` | Float | `5.0` |
| `mortar_ring_center_damage_wait_time` | Float | `2.0` |
| `mortar_ring_scan_extend_time_max` | Float | worked out |
| `motd_category_twitch_bangalore_skin1` | String | `"twitch_promo_03"` |
| `motd_category_twitch_caustic_skin1` | String | `"twitch_promo_06"` |
| `motd_category_twitch_launch_promo` | String | `"apex"` |
| `motd_category_twitch_mirage_skin1` | String | `"twitch_promo_05"` |
| `motd_category_twitch_octane_skin1` | String | `"twitch_promo_04"` |
| `motd_category_twitch_wattson_skin1` | String | `"twitch_promo_02"` |
| `mu_preview_phase` | Int | worked out |
| `name` | String | worked out |
| `nessies_required` | Int | worked out |
| `neutral_jump_pads_enabled` | Bool | `true` |
| `NotAllowSpectatingBots` | Bool | `false` |
| `npc_damage_scale_on_bleedout_players` | Float | `1.0` |
| `npc_damageflag_weakness_global_scalar` | Float | `1.0` |
| `npc_drop_loot` | Bool | `true` |
| `npc_short_titles` | Int | `0` |
| `num_flyer_spawns` | Int | worked out |
| `obituary_only_teammates` | Bool | `false` |
| `octane_health_cost` | Int | worked out |
| `octane_jump_pad_give_double_jump` | Bool | `true` |
| `olympus_rift_enabled` | Bool | `true` |
| `oob_damage_percent` | Float | worked out |
| `opt_in_only` | Bool | `false` |
| `parties_allowed` | Bool | `true` |
| `passive_self_chatter` | Int | `1` |
| `passive_upgrade_core_overrides` | String | empty |
| `passive_upgrade_core_reknock_grants_evo` | Bool | `false` |
| `passive_upgrade_core_reknock_messaging_enabled` | Bool | `true` |
| `passive_upgrade_core_use_new_model_harvester` | Bool | `true` |
| `passive_upgrade_core_xp_overmatch_bonuses` | String | worked out |
| `passive_upgrade_core_xp_thresholds` | String | worked out |
| `passive_upgrade_gibraltar_bombardment_radius_scaler` | Float | `1.2` |
| `path_tt_loot_rollers_enabled` | Bool | `true` |
| `pathfinder_grapple_drain_base_cost` | Int | `100` |
| `pathfinder_grapple_drain_max_dist` | Float | `4500` |
| `pathfinder_grapple_drain_min_dist` | Float | `300` |
| `pathfinder_grapple_drain_z_scalar` | Float | `0.5` |
| `pc_force_pushtotalk` | Bool | `false` |
| `persistentdamagelayer_enabled` | Bool | `false` |
| `persistentdamagelayer_round" + quota + "threshold` | Int | `-1` |
| `persistentdamagelayer_round" + SURVIVAL_GetCurrentDeathFieldStage() + "threshold` | Int | `-1` |
| `pick_loadout_time` | Float | `5.0` |
| `pilot_health_multiplier` | Float | worked out |
| `pilot_loadout_selection_enabled` | Int | `0` |
| `pin_match_type` | String | `"survival"` |
| `ping_center_offset` | String | worked out |
| `ping_second_page_enabled` | Bool | `false` |
| `player_embark_in_solid_checks` | Int | `1` |
| `player_extra_weapon_mods` | String | empty |
| `prematch_letterbox_enabled` | Int | `0` |
| `proto_ground_slam_type` | Bool | `false` |
| `prowlercombat_damagescale_deathprotection_minhp_duos` | Int | `5` |
| `prowlercombat_damagescale_deathprotection_minhp_solos` | Int | `5` |
| `prowlercombat_damagescale_deathprotection_minhp_trios` | Int | `5` |
| `prowlercombat_damagescale_enabled` | Bool | `true` |
| `prowlercombat_damagescale_lowhealth_scalar_duos` | Float | `0.5` |
| `prowlercombat_damagescale_lowhealth_scalar_solos` | Float | `0.5` |
| `prowlercombat_damagescale_lowhealth_scalar_trios` | Float | `0.5` |
| `prowlercombat_damagescale_lowhealth_threshold_duos` | Int | `60` |
| `prowlercombat_damagescale_lowhealth_threshold_solos` | Int | `60` |
| `prowlercombat_damagescale_lowhealth_threshold_trios` | Int | `60` |
| `prowlercombat_immunity_window_time_duos` | Float | `0.75` |
| `prowlercombat_immunity_window_time_solos` | Float | `0.75` |
| `prowlercombat_immunity_window_time_trios` | Float | `0.75` |
| `prowlercombat_player_counting_style` | Int | `0` |
| `quad_mode` | Bool | `false` |
| `quick_melee_enabled` | Bool | `true` |
| `r5reloaded_AnimatedCharacterSelect` | Bool | `false` |
| `rampart_amped_shield_health` | Float | `175.0` |
| `rampart_higher_health` | Bool | `true` |
| `rampart_improved_deployment` | Bool | `true` |
| `rampart_max_turrets_deployed` | Int | worked out |
| `rampart_max_walls_deployed` | Int | worked out |
| `rampart_tt_blue_vend_time` | Float | `8.0` |
| `rampart_tt_enabled` | Bool | `true` |
| `rampart_tt_purp_vend_time` | Float | `12.0` |
| `rampart_tt_should_play_broadcast` | Bool | `true` |
| `rampart_tt_single_use_vend` | Bool | `true` |
| `rampart_tt_stocked` | Bool | `true` |
| `rampart_wall_build_time` | Float | worked out |
| `rampart_wall_thickness` | Int | `1` |
| `random_loadscreen` | Bool | `false` |
| `ranked_dev_playtest` | Bool | `false` |
| `ranked_match_abandon_penalty` | Bool | `true` |
| `ranked_num_abandon_forgiveness_games` | Int | worked out |
| `ranked_num_players_on_ladder` | Int | worked out |
| `ranked_respawn_banner_pickedup_timeout` | Float | `150.0` |
| `ranked_reward_override_" + tierName + "_" + idx` | String | worked out |
| `ranked_reward_show_button` | Bool | `true` |
| `ranked_reward_show_text` | Bool | `false` |
| `ranked_show_ladder_position` | Bool | `true` |
| `recruit_max_team_size` | Int | `3` |
| `recruit_mode` | Int | `0` |
| `redish_highlight_los` | Bool | `true` |
| `redish_highlight_los_color` | String | `"190 20 20"` |
| `redish_highlight_los_npcs` | Bool | `false` |
| `redish_highlight_los_range` | Float | `30` |
| `register_damage_to_ai` | Bool | `false` |
| `register_dummie_kill_as_actual_kill` | Bool | `false` |
| `relay_rock_fix_enabled` | Int | `0` |
| `replay_delay` | Float | `5` |
| `replay_disabled` | Int | `1` |
| `replay_enabled` | Bool | `true` |
| `requeue_identical_vo` | Bool | `false` |
| `require_training` | Bool | `true` |
| `respawn_beacon_fp_gladiator_card` | Bool | `true` |
| `respawn_beacons_enabled` | Bool | `true` |
| `respawn_delay` | Float | `3.5` |
| `respawn_kit_enabled` | Bool | `false` |
| `respawn_timer` | Int | `10` |
| `rest_msg` | Bool | `false` |
| `revenant_totem_recall_slow_amount` | Float | `0.9` |
| `revenant_totem_recall_slow_duration` | Float | `1.5` |
| `revenant_totem_recall_slow_easeOut` | Float | `0.5` |
| `revenge_enabled` | Bool | `false` |
| `revive_time_override` | Float | worked out |
| `riff_wave_spawn` | Int | `0` |
| `ring_radius_padding` | Float | `800` |
| `risable_walls_enabled` | Bool | `true` |
| `round_time` | Int | worked out |
| `roundscorelimit` | Int | worked out |
| `roundtimelimit` | Float | worked out |
| `scorebar_hide_squads_remaining` | Bool | `false` |
| `scorebar_hide_waiting_for_players` | Bool | `false` |
| `scoreboard_enabled` | Int | `0` |
| `scorelimit` | Int | worked out |
| `second_scorebar_enabled` | Bool | `false` |
| `seer_passive_range` | Float | worked out |
| `seer_tac_damage` | Int | worked out |
| `seer_tac_does_damage` | Bool | `false` |
| `seer_tac_does_sonar_scan` | Bool | `true` |
| `seer_tac_interrupts` | Bool | `true` |
| `seer_tac_radius` | Float | worked out |
| `seer_tac_silence_duration` | Float | worked out |
| `seer_tac_sonar_duration` | Float | worked out |
| `self_revive_time_override` | Float | worked out |
| `sentinel_enable_charging` | Bool | `true` |
| `shadow_damage_dealt_on_damage_from_deployable` | Int | `10` |
| `shadow_health` | Float | `30` |
| `shadow_health_regen` | Bool | `true` |
| `shadow_health_regen_delay` | Float | `6.0` |
| `shadow_health_regen_rate_multiplier` | Float | `2.0` |
| `shadow_pounce_charge_ui` | Int | worked out |
| `shadow_pounce_ground_check_start_angle` | Int | worked out |
| `shadow_pounce_ground_trace_dist` | Float | worked out |
| `shadow_pounce_max_charge_time` | Float | worked out |
| `shadow_pounce_max_down_angle` | Int | worked out |
| `shadow_pounce_max_eye_angle_increase` | Int | worked out |
| `shadow_pounce_max_fov_offset` | Float | worked out |
| `shadow_pounce_max_high_angle_velocity_divisor` | Float | worked out |
| `shadow_pounce_max_ideal_pitch_angle` | Int | worked out |
| `shadow_pounce_max_velocity_mod` | Int | worked out |
| `shadow_pounce_max_vertical_pitch_angle` | Int | worked out |
| `shadow_pounce_min_velocity_mod` | Int | worked out |
| `shadow_pounce_target_indicator` | Int | worked out |
| `shadow_pounce_wall_climb_disable_duration` | Float | worked out |
| `shadow_pounce_wall_climb_from_wall` | Int | worked out |
| `shadow_squad_respawn_cooldown` | Float | `0` |
| `shotguns_and_snipers_mode` | Bool | `false` |
| `should_spawn_placed_vehicles` | Bool | `true` |
| `show_death_recap` | Bool | `false` |
| `show_ltm_about_button` | Bool | `false` |
| `show_ranked_rewards_link` | String | worked out |
| `skydive_emote_hold_for_wheel` | Bool | `true` |
| `skydive_launcher_launch_scale_override` | Float | worked out |
| `skydive_launcher_speed_threshold_to_begin_skydive` | Float | worked out |
| `skydive_launcher_speed_threshold_type_override` | Int | worked out |
| `skydive_launcher_velocity_type_override` | Int | worked out |
| `skydive_launchers_enabled` | Int | `1` |
| `skydive_launchers_holster_weapons` | Bool | `true` |
| `skydive_launchers_waypoints_enabled` | Bool | `false` |
| `skyshow_enabled` | Int | `0` |
| `social_menu_enabled` | Bool | `true` |
| `solo_mode` | Bool | `false` |
| `solo_mode_ingame_presentation` | Int | `0` |
| `solo_mode_intro_presentation` | Int | `0` |
| `solo_mode_postgame_presentation` | Int | `0` |
| `sonicblast_scan_duration_upgraded_extension` | Float | `1.5` |
| `sonicblast_silence_duration_upgraded_extension` | Float | `2.0` |
| `spawn_with_number_batteries` | Int | `0` |
| `spawn_with_number_cells` | Int | `0` |
| `spawn_with_number_healthkit` | Int | `0` |
| `spawn_with_number_medkit` | Int | `0` |
| `spectre_kill_credit` | Float | `0.5` |
| `squad_mute_intro_enable` | Bool | `true` |
| `squad_mute_legend_select_enable` | Bool | `true` |
| `squadsummary_tab_enabled` | Bool | `true` |
| `standard_rack_loot_group_override` | String | empty |
| `story_marvins_enabled` | Bool | `false` |
| `super_dash_enabled` | Bool | `false` |
| `sur_circle_start_paused` | Bool | `false` |
| `sur_dev_disable_executions` | Int | `0` |
| `sur_dev_disable_hibernation` | Int | `0` |
| `sur_dev_unrestricted_character_changes` | Bool | `false` |
| `survey_" + surveyRef + "_a_kbm` | String | `"#YES"` |
| `survey_" + surveyRef + "_b_kbm` | String | `"#NO"` |
| `survey_" + surveyRef + "_header` | String | `"#SURVEY_MATCH_QUALITY_HEADER"` |
| `survey_" + surveyRef + "_message` | String | `"#SURVEY_MATCH_QUALITY_MESSAGE"` |
| `survey_list_" + typeString` | String | empty |
| `survey_sample_rate` | Float | `0.0` |
| `survey_sample_rate_" + typeString` | Float | worked out |
| `survial_loadouts_enabled` | Int | `1` |
| `survival_ammo_spawn_scale_" + ammoType` | Float | `2.0` |
| `survival_bleedout_shield_health_tier1` | Int | `200` |
| `survival_bleedout_shield_health_tier2` | Int | `450` |
| `survival_bleedout_shield_health_tier3` | Int | `750` |
| `survival_bleedout_time_1` | Float | worked out |
| `survival_bleedout_time_2` | Float | worked out |
| `survival_bleedout_time_3` | Float | worked out |
| `survival_bleedout_time_4` | Float | worked out |
| `survival_commentary_champion_enabled` | Bool | `true` |
| `survival_commentary_first_blood_enabled` | Bool | `true` |
| `survival_commentary_kill_leader_enabled` | Bool | `true` |
| `survival_commentary_kill_leader_min_kills` | Int | `0` |
| `survival_death_field_start_radius` | Float | `65000` |
| `survival_death_field_start_stage` | Int | `0` |
| `survival_deathfield_enabled` | Bool | `true` |
| `survival_deathfield_final_pos_use_distributed_center` | Bool | `true` |
| `survival_deathfield_finalpos_filter_edges` | Bool | `true` |
| `survival_deathfield_finalpos_snap_to_loot` | Bool | `true` |
| `survival_deathfield_finalpos_use_all_loot` | Bool | `true` |
| `survival_deathfield_finalpos_use_closest_airdrop` | Bool | `false` |
| `survival_disabled_loot` | String | `" "` |
| `survival_drop_equipment` | Bool | `true` |
| `survival_drop_item` | Bool | `true` |
| `survival_enable_doors` | Bool | `true` |
| `survival_enable_gladiator_intros` | Bool \| Int | worked out |
| `survival_enable_squad_intro` | Bool \| Int | worked out |
| `survival_enable_squad_intro_music` | Bool | `true` |
| `survival_end_match_on_no_enemies` | Bool | `true` |
| `survival_equip_attachment` | Bool | `true` |
| `survival_force_blockable_doors` | Bool | worked out |
| `survival_force_code_doors` | Bool | worked out |
| `survival_force_sliding_doors` | Bool | `false` |
| `survival_give_tactical_on_first_land` | Bool | `true` |
| `survival_healthkits_limit_movement` | Bool | `true` |
| `survival_infinite_ammo` | Bool | `false` |
| `survival_menu_enabled` | Int | `1` |
| `survival_menus_use_commands` | Bool | `true` |
| `survival_pickup_item` | Bool | `true` |
| `survival_plane_angle_deviation` | Float | `0.0` |
| `survival_plane_center_deviation_max` | Float | `12500` |
| `survival_plane_center_tightness` | Float | `0.4` |
| `survival_plane_jump_delay` | Float | `9.0` |
| `survival_plane_leave_map_duration_multiplier` | Float | `3.0` |
| `survival_plane_move_speed` | Float | `2000.0` |
| `survival_plane_start_angle_max` | Float | `40.0` |
| `survival_plane_start_angle_tightness` | Float | `1.5` |
| `survival_quick_chat_enabled` | Bool | `true` |
| `survival_reset_ultimate_on_first_land` | Bool | `true` |
| `survival_respawn_style` | String | `"respawn_chambers"` |
| `survival_revive_enabled` | Bool | `true` |
| `survival_server_restart_after_end` | Bool | `false` |
| `survival_server_restart_after_end_time` | Float | `30` |
| `survival_shields` | Int | `1` |
| `survival_squad_spawn_near_loot` | Int | `0` |
| `survival_staging_area_enabled` | Bool | `false` |
| `survival_staging_high_point_enabled` | Bool | `true` |
| `survival_staging_high_point_time` | Float | `3` |
| `survival_swap_item` | Bool | `true` |
| `survival_training` | Bool | `false` |
| `survival_transfer_attachment` | Bool | `true` |
| `survival_unequip_attachment` | Bool | `true` |
| `survival_viewkick_patterns` | Bool | `false` |
| `survival_weapon_spawn_with_ammo` | Int | `1` |
| `teammate_huds_enabled` | Bool | `true` |
| `tesla_trap_damage_override` | Float | worked out |
| `tesla_trap_range_override` | Float | worked out |
| `tesla_trap_self_repair_override` | Bool | `false` |
| `tgive_enabled` | Bool | `true` |
| `thank_for_loot_ping_enabled` | Bool | `true` |
| `thanks_welcome_reply_enabled` | Bool | `true` |
| `thirdperson_match` | Bool | `false` |
| `timelimit` | Int | worked out |
| `titan_core_from_titan_damage` | Int | `0` |
| `titan_doomstate_variation` | String | `"default"` |
| `titan_health_chicklet_fx` | Int | `0` |
| `titan_health_decay_amount` | Int | `0` |
| `titan_loadout_selection_enabled` | Int | `0` |
| `titan_mode_change_allowed` | Int | `0` |
| `titan_move_command_enabled` | Int | `0` |
| `titan_shield_decay` | Int | `0` |
| `titan_shield_regen` | Int | `1` |
| `titan_spawn_deploy_enabled` | Int | `0` |
| `tropics_grav_cannons_enabled` | Bool | `true` |
| `ui_slot` | String | empty |
| `unlock_all_badges` | Bool | `false` |
| `upgrade_core_explosive_damage_multiplier` | Float | `.5` |
| `upgrade_core_shield_health_multiplier` | Float | `1.25` |
| `upgrade_mirage_extra_cloak_duration` | Float | `1.0` |
| `use_alliance_check_for_assist` | Bool | `true` |
| `use_fall_banners` | Int | `0` |
| `use_legend_abilitys` | Bool | `false` |
| `use_new_ping` | Bool | `true` |
| `use_r2_deathcam` | Bool | `false` |
| `valentines_event` | Int | `0` |
| `valk_tac_dmg` | Float | worked out |
| `valk_tac_followup_dmg_mult` | Float | worked out |
| `valk_ult_cancel_refund_amount` | Float | worked out |
| `valk_ult_launch_time` | Float | worked out |
| `valk_ult_slow_up_time` | Float | worked out |
| `valk_ult_up_distance` | Float | worked out |
| `valkpas_enemy_reveal` | Bool | `true` |
| `valkpas_enemy_reveal_distance` | Float | `69000000` |
| `variable_regen_delay` | Int | `1` |
| `VaultPanels_pingfrommap_enabled` | Bool | `true` |
| `video` | String | empty |
| `visible` | Bool | `false` |
| `vo_fallback_to_temp` | Int | `0` |
| `void_ring_radius_overide` | Int | worked out |
| `voting_time` | Float | `5` |
| `wait_for_players_forever` | Bool | `false` |
| `waiting_for_players_countdown_seconds` | Float | `8.0` |
| `waiting_for_players_has_black_screen` | Bool | `false` |
| `waiting_for_players_min_wait` | Float | `0.0` |
| `waiting_for_players_spawning_enabled` | Bool | `false` |
| `waiting_for_players_timeout_seconds` | Float | `20.0` |
| `wattson_ult_accel_extra` | Int | `1` |
| `weapon_driven_consumables` | Int | `1` |
| `wildlife_ai_ammo_lootdrop_enabled` | Bool | `true` |
| `wildlife_ai_consumable_lootdrop_percent` | Float | `1.0` |
| `wildlife_ai_disable_prowler_dens_with_multiple_teams` | Bool | `true` |
| `wildlife_ai_enabled` | Bool | `true` |
| `wildlife_ai_flyer_count` | Int | `21` |
| `wildlife_ai_goliathpit_camp_initial_spawn_limit` | Int | worked out |
| `wildlife_ai_goliathpit_camp_max_alive` | Int | worked out |
| `wildlife_ai_helmet_lootdrop_percent` | Float | `0.10` |
| `wildlife_ai_max_allowed_alive` | Int | `100` |
| `wildlife_ai_ordnance_lootdrop_percent` | Float | `0.20` |
| `wildlife_ai_prowler_camp_initial_spawn_limit` | Int | `2` |
| `wildlife_ai_prowler_camp_max_alive` | Int | worked out |
| `wildlife_ai_prowler_den_crafting_reward` | Int | `50` |
| `wildlife_ai_prowler_epic_consumable_lootdrop_percent` | Float | `0.1` |
| `wildlife_ai_prowler_lootdrop_ammoratio` | Float | `0.25` |
| `wildlife_ai_prowler_lootdrop_percent` | Float | `0.75` |
| `wildlife_ai_spider_camp_crafting_reward` | Int | `90` |
| `wildlife_ai_spider_camp_initial_spawn_limit` | Int | worked out |
| `wildlife_ai_spider_camp_max_alive` | Int | worked out |
| `wildlife_ai_spider_epic_consumable_lootdrop_percent` | Float | `0.05` |
| `wildlife_ai_spider_lootdrop_ammoratio` | Float | `0.75` |
| `wildlife_ai_spider_lootdrop_percent` | Float | `0.50` |
| `wildlife_ai_treasure_chest_enabled` | Bool | `true` |
| `wildlife_pingfrommap_enabled` | Bool | `true` |
| `winter_express_cap_time` | Float | worked out |
| `winter_express_cap_unlock_delay` | Float | `7.0` |
| `winter_express_disable_custom_score_ui` | Bool | `true` |
| `winter_express_hovertank_spawn` | Bool | `true` |
| `winter_express_leave_match_fix` | Bool | `true` |
| `winter_express_open_weapons_buy_menu` | Bool | `true` |
| `winter_express_overtime_limit` | Float | worked out |
| `winter_express_respawn_skydive_height` | Float | `11000.0` |
| `winter_express_round_based_respawn` | Bool | worked out |
| `winter_express_round_limit` | Int | `30` |
| `winter_express_round_time` | Float | `180.0` |
| `winter_express_score_limit` | Int | worked out |
| `winter_express_show_player_cards` | Bool | `true` |
| `winter_express_skydive_spawn` | Bool | `false` |
| `winter_express_sonar_interval` | Float | `5.0` |
| `winter_express_store_ultimate_charge` | Bool | `true` |
| `winter_express_wave_respawn` | Bool | `false` |
| `winter_express_wave_respawn_interval` | Float | worked out |
| `workaround_r5dev_68883_2019_02_04` | Bool | `true` |
| `wraith_phase_walk_slow_amount` | Float | `0.2` |
| `wraith_portal_max_distance` | Float | worked out |
| `wraith_portal_max_travel_speed` | Float | `1024.0` |
| `wtt_side_room_active` | Int | `0` |
| `zombie_dropship` | Bool | `false` |

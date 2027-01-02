param([switch]$Release, [string]$CompilerEnvironment = '', [switch]$SelfTest, [switch]$CompileOnly, [switch]$BuildModules, [switch]$Incremental, [switch]$ReuseBundledPacker, [switch]$Clean, [ValidatePattern('^[A-Za-z0-9][A-Za-z0-9_.-]*[.]exe$')][string]$OutputName = 'resource_universal.exe')
$ErrorActionPreference = 'Stop'
if ($CompileOnly -and $SelfTest) { throw '-CompileOnly cannot run executable self-tests.' }
$projectDirectory = $PSScriptRoot
$buildDirectory = Join-Path $projectDirectory 'build'
New-Item -ItemType Directory -Force -Path $buildDirectory | Out-Null
# Build lock: every build of this build directory shares compile.rsp, link.rsp and the object folders, so a second build
# waits here until the first finishes. The mutex is named after the build directory (other checkouts do not block) and is
# released when this PowerShell process exits, including on a throw; an abandoned mutex (crashed build) counts as acquired.
$buildLockName = 'Local\RUT-build-' + ([BitConverter]::ToString([Security.Cryptography.SHA1]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes($buildDirectory.ToLowerInvariant())))).Replace('-', '')
$buildLock = New-Object Threading.Mutex($false, $buildLockName)
try { if (-not $buildLock.WaitOne(0)) { Write-Host 'Build lock: another build of this tree is running; waiting.'; [void]$buildLock.WaitOne() } } catch [Threading.AbandonedMutexException] { }
# Brand fonts (OFL, licences included) next to the exe: build/fonts/Saira, build/fonts/SairaStencilOne.
$fontsSource = Join-Path $projectDirectory 'fonts'; if (Test-Path -LiteralPath $fontsSource) { foreach ($fontDir in Get-ChildItem -LiteralPath $fontsSource -Directory) { $fontTarget = Join-Path (Join-Path $buildDirectory 'fonts') $fontDir.Name; New-Item -ItemType Directory -Force -Path $fontTarget | Out-Null; Copy-Item -Path (Join-Path $fontDir.FullName '*') -Destination $fontTarget -Force }; Copy-Item -LiteralPath (Join-Path $fontsSource 'SOURCES.txt') -Destination (Join-Path $buildDirectory 'fonts') -Force -ErrorAction SilentlyContinue }
$objectFolder = 'product-obj'
if ($Release) {
    if ($SelfTest -or $ReuseBundledPacker) { throw 'Release builds omit tests and rebuild the managed tools.' }
    $objectFolder = 'release-obj'
    $BuildModules = -not $CompileOnly
}
$productObjects = Join-Path $buildDirectory $objectFolder
New-Item -ItemType Directory -Force -Path $productObjects | Out-Null
# Compilers and the linker inherit this priority: every core is still used, but the desktop stays responsive.
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
$sourceFiles = @('app/universal.cpp','app/source_games.cpp','tests/scene_view_tests.cpp','formats/core.cpp','formats/rpak.cpp','formats/vpk.cpp','formats/lzham.cpp','formats/lzham_tokens.cpp','engine/texture.cpp','modules/ReDesign/material.cpp','formats/rpak_texture.cpp','modules/ReShader/shader.cpp','modules/Converter/model.cpp','modules/Settings/settings.cpp','formats/staging.cpp','engine/texture_view.cpp','engine/imgui_gui.cpp','app/main.cpp','tests/rpak_tests.cpp','tests/vpk_tests.cpp','tests/texture_tests.cpp','tests/material_tests.cpp','tests/rpak_texture_tests.cpp','tests/shader_tests.cpp','tests/model_tests.cpp','tests/staging_tests.cpp')
$sourceFiles += @('tests/audio_tests.cpp','formats/sequence.cpp','formats/sequence_root_repair.cpp','tests/sequence_tests.cpp')
$sourceFiles += @('engine/resource_pool.cpp','engine/alloc_trace.cpp')
# ReBuild map editor, merged from the former resource_map_editor.exe build.
$sourceFiles += @('modules/ReBuild/map_tf2_s3_lighting.cpp','tests/map_tf2_s3_lighting_tests.cpp')
$sourceFiles += @('formats/rb_entity_schema_s3.cpp','formats/rb_entity_exe_s3.cpp')
$sourceFiles += @('formats/map_script_links.cpp','modules/ReBuild/map_script_outliner.cpp','tests/map_script_links_tests.cpp')
$sourceFiles += @('modules/ReBuild/map_cheat_sheet.cpp','tests/map_cheat_sheet_tests.cpp')
$sourceFiles += @('modules/ReBuild/map_property_sheet.cpp','tests/map_property_sheet_tests.cpp')
$sourceFiles += @('formats/color_lut.cpp')
$sourceFiles += @('modules/ReBuild/map_editor_quick_presets.cpp')
$sourceFiles += @('modules/ReAudition/rb_audio_zones_scripts.cpp','modules/ReAudition/rb_audio_zones_ui.cpp','modules/ReAudition/rb_audio_zones_mix.cpp','tests/rb_audio_zones_tests.cpp')
$sourceFiles += @('modules/ReBuild/map_ai_graph.cpp','modules/ReBuild/map_ai_graph_bake.cpp','modules/ReBuild/map_ai_graph_cli.cpp','modules/ReBuild/map_ai_graph_entities.cpp','modules/ReBuild/map_ai_graph_inspect.cpp','modules/ReBuild/map_ai_graph_inspect_ui.cpp','modules/ReBuild/map_ai_graph_validate.cpp','modules/ReBuild/map_asset_browser.cpp','modules/ReBuild/map_asset_isolation.cpp','modules/ReBuild/map_asset_isolation_cli.cpp','modules/ReBuild/map_asset_isolation_pipeline.cpp','modules/ReBuild/map_asset_preview.cpp','modules/ReBuild/map_asset_preview_probe.cpp','modules/ReAudition/map_audio_entities.cpp','modules/ReAudition/map_audio_entities_ui.cpp','modules/ReBuild/map_authoring_tools.cpp','modules/ReBuild/map_baked_lighting.cpp','modules/ReBuild/map_baked_bounce.cpp','modules/ReBuild/map_surface_colors.cpp','modules/ReBuild/map_baked_preview.cpp','modules/ReBuild/map_baked_preview_ui.cpp','modules/ReBuild/map_baked_scene.cpp','modules/ReBuild/map_baked_scene_gpu.cpp','modules/ReBuild/map_baked_scene_ui.cpp','modules/ReBuild/map_blender_bridge.cpp','modules/ReBuild/map_brush_clip.cpp','modules/ReBuild/map_brush_groups.cpp','modules/ReBuild/map_brush_primitives.cpp','modules/ReBuild/map_brush_primitives_ui.cpp','modules/ReBuild/map_bsp_container.cpp','modules/ReBuild/map_bsp_geometry.cpp','modules/ReBuild/map_bsp_hierarchy.cpp','modules/ReBuild/map_bsp_import.cpp','modules/ReBuild/map_bsp_import_apex.cpp','modules/ReBuild/map_bsp_import_props.cpp','modules/ReBuild/map_bsp_import_apex_props.cpp','modules/ReBuild/map_bsp_import_render.cpp','modules/ReBuild/map_bsp_job.cpp','modules/ReBuild/map_bsp_recover_cli.cpp','modules/ReBuild/map_bsp_source_categories.cpp','modules/ReBuild/map_bsp_source_lighting.cpp','modules/ReBuild/map_bsp_source_render_bindings.cpp','modules/ReBuild/map_bsp_source_sky_transfer.cpp','modules/ReBuild/map_bsp_source_world_native32.cpp','modules/ReBuild/map_bsp_source_world_render.cpp','modules/ReBuild/map_bsp_spatial.cpp','modules/ReBuild/map_bsp_validate.cpp','modules/ReBuild/map_cell_box_classifier.cpp','modules/ReBuild/map_compile.cpp','modules/ReBuild/map_compile_panel.cpp','modules/ReBuild/map_compute_backend.cpp','modules/ReBuild/map_cover_candidates.cpp','modules/ReBuild/map_cover_candidates_cli.cpp','modules/ReBuild/map_cover_candidates_ui.cpp','modules/ReBuild/map_cubemap.cpp','modules/ReBuild/map_cubemap_vtf.cpp','modules/ReBuild/map_cubemap_projection.cpp','modules/ReBuild/map_lighting_volumes.cpp','modules/ReBuild/map_decal_compile.cpp','formats/shader_vertex_alpha.cpp','modules/ReBuild/map_decal_tool.cpp','modules/ReBuild/map_annotations.cpp','modules/ReBuild/map_document.cpp','modules/ReBuild/map_editor.cpp','modules/ReBuild/map_water_preview.cpp','modules/ReBuild/map_native_vs.cpp','modules/ReShader/shader_compile_cache.cpp','modules/ReBuild/map_native_engine.cpp','modules/ReBuild/map_apex_lightprobes.cpp','modules/ReBuild/map_import_lighting.cpp','modules/ReBuild/map_vpk_source.cpp','modules/ReBuild/map_editor_preview.cpp','modules/ReBuild/map_editor_layout.cpp','modules/ReBuild/map_entity_inspection_cli.cpp','modules/ReBuild/map_face_edit.cpp','modules/ReBuild/map_face_smoothing.cpp','modules/ReBuild/map_face_surface.cpp','modules/ReBuild/map_face_surface_ui.cpp','modules/ReBuild/map_flat_collision.cpp','modules/ReBuild/map_gameplay_surface.cpp','modules/ReBuild/map_gameplay_surface_ui.cpp','modules/ReBuild/map_geometry_transform.cpp','modules/ReBuild/map_geometry_transform_ui.cpp','modules/ReBuild/map_gizmo_ui.cpp','modules/ReBuild/map_gpu_compute.cpp','modules/ReBuild/map_gpu_surface.cpp','modules/ReBuild/map_light_mask.cpp','modules/ReBuild/map_graphics_device.cpp','modules/ReBuild/map_keybindings.cpp','engine/keybindings.cpp','modules/ReBuild/map_marquee.cpp','modules/ReDesign/map_material_audit.cpp','modules/ReDesign/map_material_audit_ui.cpp','modules/ReDesign/map_material_binding.cpp','modules/ReDesign/map_material_roles.cpp','modules/ReBuild/map_mod_package.cpp','modules/ReBuild/map_mod_rpak_only.cpp','modules/ReBuild/map_mod_vpk_convert.cpp','modules/ReBuild/map_ai_settings.cpp','modules/ReBuild/map_mod_package_panel.cpp','modules/Converter/map_model_thumbnails.cpp','modules/ReBuild/map_move_collide.cpp','modules/ReBuild/map_move_snap.cpp','modules/ReBuild/map_move_targets.cpp','modules/ReBuild/map_navmesh.cpp','modules/ReBuild/map_streamdb.cpp','modules/ReBuild/map_navmesh_candidate.cpp','modules/ReBuild/map_navmesh_cli.cpp','modules/ReBuild/map_navmesh_gpu.cpp','modules/ReBuild/map_npc_authoring.cpp','modules/ReBuild/map_guard_duty.cpp','modules/ReBuild/map_npc_authoring_ui.cpp','modules/ReBuild/map_parallel.cpp','modules/ReBuild/map_particle_precache.cpp','modules/ReBuild/map_particle_precache_cli.cpp','modules/ReBuild/map_particle_preview.cpp','modules/Project/map_project_io.cpp','modules/ReBuild/map_prop_scatter.cpp','modules/ReBuild/map_prop_seating.cpp','modules/ReBuild/map_sign_placement.cpp','modules/ReBuild/map_recent_projects.cpp','modules/ReBuild/map_recovery.cpp','modules/ReBuild/map_skybox.cpp','modules/ReBuild/map_sky_presets.cpp','modules/ReBuild/map_skybox_compile.cpp','modules/ReBuild/map_skybox_spatial.cpp','modules/ReBuild/map_source_audio_assembly.cpp','modules/ReBuild/map_source_color_correction.cpp','modules/ReBuild/map_source_cubemap_runtime.cpp','modules/ReBuild/map_source_environment_assembly.cpp','modules/ReBuild/map_source_environment_volume.cpp','modules/ReBuild/map_source_prop_lighting.cpp','modules/ReBuild/map_source_scene_assembly.cpp','modules/ReBuild/map_source_sky_routing.cpp','modules/ReBuild/map_static_prop_serialization_cli.cpp','modules/ReBuild/map_static_prop_visibility.cpp','modules/ReBuild/map_static_props.cpp','modules/ReBuild/map_static_props_validate.cpp','modules/ReBuild/map_terrain.cpp','modules/ReBuild/map_terrain_brush.cpp','modules/ReBuild/map_terrain_hydraulic.cpp','modules/ReBuild/map_terrain_material_paint.cpp','modules/ReBuild/map_terrain_paint.cpp','modules/ReBuild/map_terrain_cover.cpp','modules/ReBuild/map_terrain_preview_lod.cpp','modules/ReBuild/map_terrain_refine.cpp','modules/ReBuild/map_terrain_stitch.cpp','modules/ReBuild/map_terrain_thicken.cpp','modules/ReBuild/map_terrain_blend.cpp','modules/ReBuild/map_trigger_compile.cpp','modules/ReBuild/map_trigger_compile_validate.cpp','modules/ReBuild/map_trigger_designer.cpp','modules/ReBuild/map_trigger_designer_ui.cpp','modules/ReBuild/map_trigger_files.cpp','modules/ReBuild/map_trigger_placement.cpp','modules/ReBuild/map_vegetation_scatter.cpp','modules/ReBuild/map_viewport_occlusion.cpp','modules/ReBuild/map_viewport_shadow.cpp','modules/ReBuild/map_water_atlas.cpp','modules/ReBuild/map_water_bsp_collision.cpp','modules/ReBuild/map_water_bsp_render.cpp','modules/ReBuild/map_water_candidate_validate.cpp','modules/ReBuild/map_water_compile.cpp','modules/ReBuild/map_water_compiler.cpp','modules/ReBuild/map_water_document.cpp','modules/ReBuild/map_water_material_report.cpp','modules/ReBuild/map_water_partition.cpp','modules/ReBuild/map_water_pipeline.cpp','modules/ReBuild/map_water_profile.cpp','modules/ReBuild/map_water_records.cpp','modules/ReBuild/map_water_render.cpp','modules/ReBuild/map_water_spatial.cpp','modules/ReBuild/map_water_vertex.cpp','modules/ReBuild/map_world_collision_packet.cpp','modules/ReBuild/map_zipline.cpp','modules/ReBuild/map_zipline_ui.cpp','formats/native_package_revision_cli.cpp','tests/map_ai_graph_bake_tests.cpp','tests/map_ai_graph_candidate_tests.cpp','tests/map_ai_graph_entities_tests.cpp','tests/map_ai_graph_inspect_tests.cpp','tests/map_ai_graph_tests.cpp','tests/map_asset_isolation_tests.cpp','tests/map_cubemap_projection_tests.cpp','tests/map_lighting_volumes_tests.cpp','tests/map_audio_entities_tests.cpp','tests/map_baked_lighting_tests.cpp','tests/map_baked_preview_tests.cpp','tests/map_baked_scene_tests.cpp','tests/map_brush_clip_tests.cpp','tests/map_bsp_hierarchy_tests.cpp','tests/map_bsp_import_props_tests.cpp','tests/map_bsp_import_render_tests.cpp','tests/map_bsp_import_tests.cpp','tests/map_bsp_source_render_bindings_tests.cpp','tests/map_bsp_source_world_native32_tests.cpp','tests/map_bsp_source_world_render_tests.cpp','tests/map_bsp_spatial_tests.cpp','tests/map_cell_box_classifier_tests.cpp','tests/map_cover_candidates_tests.cpp','tests/map_decal_compile_tests.cpp','tests/map_decal_tool_tests.cpp','tests/map_entity_inspection_tests.cpp','tests/map_face_edit_tests.cpp','tests/map_flat_collision_tests.cpp','tests/map_gameplay_collision_tests.cpp','tests/map_gameplay_surface_tests.cpp','tests/map_gameplay_surface_ui_tests.cpp','tests/map_geometry_transform_tests.cpp','tests/map_geometry_transform_ui_tests.cpp','tests/map_gpu_compute_tests.cpp','tests/map_gpu_surface_tests.cpp','tests/map_marquee_tests.cpp','tests/map_material_audit_tests.cpp','tests/map_mod_package_tests.cpp','tests/map_mod_vpk_convert_tests.cpp','tests/map_move_collide_tests.cpp','tests/map_move_snap_tests.cpp','tests/map_move_targets_tests.cpp','tests/map_navmesh_gpu_tests.cpp','tests/map_navmesh_tests.cpp','tests/map_streamdb_tests.cpp','tests/map_npc_authoring_tests.cpp','tests/map_guard_duty_tests.cpp','tests/map_particle_precache_tests.cpp','tests/map_recovery_tests.cpp','tests/map_skybox_compile_tests.cpp','tests/map_skybox_spatial_tests.cpp','tests/map_skybox_tests.cpp','tests/map_source_scene_assembly_tests.cpp','tests/map_static_props_tests.cpp','tests/map_terrain_brush_tests.cpp','tests/map_terrain_hydraulic_tests.cpp','tests/map_terrain_paint_tests.cpp','tests/map_terrain_preview_lod_tests.cpp','tests/map_terrain_refine_tests.cpp','tests/map_terrain_layers_tests.cpp','tests/map_terrain_stitch_tests.cpp','tests/map_trigger_compile_tests.cpp','tests/map_trigger_designer_tests.cpp','tests/map_trigger_placement_tests.cpp','tests/map_vegetation_scatter_tests.cpp','tests/map_vertex_color_tests.cpp','tests/map_water_atlas_tests.cpp','tests/map_water_bsp_collision_tests.cpp','tests/map_water_bsp_render_tests.cpp','tests/map_water_candidate_validate_tests.cpp','tests/map_water_compile_tests.cpp','tests/map_water_compiler_tests.cpp','tests/map_water_document_tests.cpp','tests/map_water_partition_tests.cpp','tests/map_water_pipeline_tests.cpp','tests/map_water_profile_tests.cpp','tests/map_water_records_tests.cpp','tests/map_water_render_tests.cpp','tests/map_water_spatial_tests.cpp','tests/map_water_vertex_tests.cpp','tests/map_world_collision_packet_tests.cpp','tests/map_zipline_tests.cpp','modules/ReAudition/map_audio_library.cpp','formats/miles_event_playback.cpp','modules/ReBuild/map_audio_ranges.cpp','tests/map_audio_library_tests.cpp')
$sourceFiles += @('modules/ReBuild/map_zipline_gameplay.cpp','tests/map_zipline_gameplay_tests.cpp')
$sourceFiles += Get-Content -LiteralPath (Join-Path $projectDirectory 'modules/ReBuild/map_navmesh/sources.json') -Raw | ConvertFrom-Json
$sourceFiles += @('formats/datatable.cpp','tests/datatable_tests.cpp','formats/text.cpp','tests/text_tests.cpp')
$sourceFiles += @('modules/ReBuild/map_rebuild_collision.cpp','modules/ReBuild/map_requirements.cpp','modules/ReBuild/map_scene_models.cpp')
$sourceFiles += @('modules/ReBuild/map_brush_shape_edit.cpp')
$sourceFiles += @('modules/ReBuild/map_multi_select.cpp','modules/ReBuild/map_view_memory.cpp')
$sourceFiles += @('modules/ReBuild/map_brush_models.cpp','modules/ReBuild/map_reference_brush_models.cpp','tests/map_brush_models_tests.cpp')
$sourceFiles += @('modules/ReBuild/map_ai_senses.cpp','modules/ReBuild/map_path_eval.cpp','modules/ReBuild/map_reference_paths.cpp')
$sourceFiles += @('modules/ReBuild/map_tool_contents.cpp','modules/ReBuild/map_stair_ramp.cpp','modules/ReBuild/map_empty_map.cpp','modules/ReBuild/map_starting_map.cpp','modules/ReBuild/map_reference_map.cpp','modules/ReBuild/map_reference_world.cpp','modules/ReBuild/map_reference_water.cpp','modules/ReBuild/map_reference_lighting.cpp','modules/ReBuild/map_reference_doors.cpp','modules/ReBuild/map_reference_self_test.cpp','modules/ReBuild/map_reference_npc.cpp','modules/ReBuild/map_reference_sequences.cpp','modules/ReBuild/map_navmesh_props.cpp','modules/ReBuild/map_collision_check.cpp','modules/ReBuild/map_reference_exhibits.cpp','modules/ReBuild/map_animated_props.cpp','modules/ReBuild/map_script_model_names.cpp','modules/ReBuild/map_static_prop_rui.cpp','modules/ReBuild/map_places.cpp','modules/ReBuild/map_reference_rui.cpp','modules/ReBuild/map_particle_viewport.cpp','modules/ReBuild/map_entity_previews.cpp','tests/map_entity_previews_tests.cpp','modules/ReBuild/map_reference_animated.cpp','modules/ReBuild/map_reference_sky.cpp','modules/ReBuild/map_reference_textures.cpp','engine/scene_effect_models.cpp','modules/ReBuild/map_reference_particles.cpp','modules/ReBuild/map_reference_props.cpp','modules/Converter/map_model_parts.cpp','modules/ReBuild/map_reference_terrarium.cpp','modules/ReDesign/map_material_tiling.cpp')
$sourceFiles += @('formats/rpak_codec.cpp','formats/rpak_zstd.cpp')
$sourceFiles += @('formats/scratch.cpp','formats/stream_dedup.cpp','tests/stream_dedup_tests.cpp')
$sourceFiles += Get-ChildItem -Path (Join-Path $projectDirectory 'vendor/zstd/common'),(Join-Path $projectDirectory 'vendor/zstd/decompress') -Filter '*.c' | ForEach-Object { 'vendor/zstd/' + $_.Directory.Name + '/' + $_.Name }
$sourceFiles += @('tests/settings_tests.cpp','tests/game_material_packages_tests.cpp','tests/material_references_tests.cpp','modules/ReDesign/material_references.cpp','tests/asset_locator_tests.cpp','tests/text_file_kinds_tests.cpp','tests/script_api_tests.cpp','tests/convar_catalog_tests.cpp','modules/ReDesign/material_census.cpp','modules/ReDesign/game_material_packages.cpp','modules/ReDesign/sheets/atlas.cpp', 'modules/ReDesign/camo/camo_design.cpp', 'modules/ReDesign/camo/camo_library.cpp','tests/atlas_tests.cpp', 'tests/camo_design_tests.cpp')
$sourceFiles += @('modules/ReIgnite/efct_edit.cpp','tests/efct_edit_tests.cpp','modules/ReIgnite/efct_rpak_patch.cpp')
# Shader and material designers. Their data (engine/res/designer, modules/ReShader/designer) is read in place from the RUT root.
$sourceFiles += @('modules/ReShader/shader_composer.cpp')
$sourceFiles += @('modules/ReIgnite/efct.cpp','modules/RePort/efct_report.cpp','tests/efct_tests.cpp','formats/guid.cpp','tests/guid_tests.cpp','tests/job_queue_tests.cpp','tests/prepared_record_tests.cpp','tests/port_selection_tests.cpp','tests/wrap_tests.cpp','tests/rpak_resident_models_tests.cpp','tests/rpak_codec_tests.cpp')
$sourceFiles += @('modules/ReMDL/studio_model.cpp','tests/studio_model_tests.cpp')
$sourceFiles += @('modules/ReBuild/map_world_view.cpp','formats/patch_document.cpp','formats/rpak_chain.cpp','tests/rpak_chain_tests.cpp','tests/process_lock_tests.cpp','tests/close_questions_tests.cpp','tests/steady_space_tests.cpp','engine/scene_view.cpp','engine/texture_gpu.cpp','engine/texture_streaming.cpp','modules/ReDesign/efct_material.cpp','modules/ReIgnite/efct_render_bridge.cpp','engine/effect_thumbnails.cpp','engine/effect_pictures.cpp','tests/effect_pictures_tests.cpp','formats/package_edit.cpp','engine/package_saving.cpp')
$sourceFiles += @('formats/structured.cpp','formats/auxiliary.cpp','formats/native_blocks.cpp','tests/native_blocks_tests.cpp','modules/Converter/model_preview.cpp','modules/ReAudition/audio.cpp')
$sourceFiles += @('engine/scene_snapshot.cpp','formats/blender_bridge.cpp','formats/cast_export.cpp','formats/preview_defaults.cpp','modules/Settings/preview_settings.cpp','engine/vtf_preview.cpp','formats/loose_preview.cpp','formats/asset_locator.cpp','formats/rmax_export.cpp','modules/Converter/model_script_export.cpp','formats/collision.cpp','formats/animation_composition.cpp','engine/imgui_blender.cpp','formats/blender_connection.cpp','engine/ui_image_profiles.cpp','engine/texture_export_options.cpp','modules/ReIgnite/efct_pipeline.cpp','formats/asset_profiles.cpp','formats/alpha_cli_formats.cpp','formats/rpak_other_codecs.cpp','formats/export_dedup.cpp','modules/ReAudition/imgui_audio.cpp','modules/Converter/model_metadata.cpp','formats/sequence_context.cpp','engine/imgui_appearance.cpp','formats/datapoint_animation.cpp','tests/datapoint_runtime_tests.cpp','tests/later_animation_profile_tests.cpp','tests/model_preview_tests.cpp','tests/tf2_model_preview_tests.cpp','tests/animation_preview_tests.cpp','tests/rig_profile_tests.cpp','tests/intermediate_model_metadata_tests.cpp','tests/structured_tests.cpp','tests/patch_document_tests.cpp')
$sourceFiles += @('modules/Converter/tf2_model_preview.cpp','formats/script_search.cpp','engine/code_editor.cpp','modules/ReWire/rewire.cpp','modules/ReWire/script_check.cpp','modules/ReWire/text_file_kinds.cpp','modules/ReWire/script_api.cpp','modules/ReWire/convar_catalog.cpp','formats/squirrel_compile.cpp','engine/imgui_script_search.cpp','formats/workflow_bridge.cpp','formats/rpak_legacy.cpp','formats/companion.cpp','formats/wrap.cpp','formats/rpak_resident_models.cpp','formats/ui_preview.cpp','engine/ui_kit.cpp','engine/ui_brand.cpp','engine/ui_thumbnails.cpp','engine/ui_texture_inspector.cpp','modules/ReDesign/material_preview.cpp','engine/studio_render.cpp','engine/native_draw.cpp','engine/ui_command_palette.cpp','engine/ui_tutorial.cpp','engine/dialogs.cpp','engine/ui_drive.cpp','engine/ui_drive_run.cpp','engine/ui_drive_seam.cpp','modules/ReAudition/audio_mix.cpp','formats/rada_codec.cpp','formats/miles_codec.cpp','modules/ReAudition/animation_audio.cpp','formats/animation_preview.cpp','engine/gpu_canvas.cpp','modules/ReDesign/model_material.cpp','modules/ReDesign/model_material_displacement.cpp','modules/ReDesign/model_material_indexed.cpp','vendor/imgui/imgui.cpp','vendor/imgui/imgui_draw.cpp','vendor/imgui/imgui_tables.cpp','vendor/imgui/imgui_widgets.cpp','vendor/imgui/backends/imgui_impl_win32.cpp','vendor/imgui/backends/imgui_impl_dx11.cpp','vendor/imgui/misc/cpp/imgui_stdlib.cpp')
# Interactive tutorials: the engine's GPU blur and one content file per module (every .cpp in app/tutorials).
$sourceFiles += @('engine/ui_tutorial_blur.cpp','engine/ui_job_log.cpp','foundation/job_log.cpp','foundation/job_log_trace.cpp','foundation/replace_file.cpp','foundation/background.cpp','foundation/demand_image.cpp','foundation/target_game.cpp','app/universal_target_games.cpp','tests/target_game_tests.cpp','tests/job_log_native_tests.cpp')
$sourceFiles += Get-ChildItem -LiteralPath (Join-Path $projectDirectory 'app/tutorials') -File | Where-Object { $_.Extension -eq '.cpp' } | Sort-Object Name | ForEach-Object { 'app/tutorials/' + $_.Name }
# Split translation units (no behaviour change): one TU per area so /MP compiles them in parallel.
$sourceFiles += @('modules/ReBuild/map_data_profile.cpp','engine/imgui_gui_load.cpp','engine/imgui_gui_assets.cpp','engine/imgui_gui_preview.cpp','engine/imgui_gui_research.cpp','engine/imgui_gui_info.cpp','engine/imgui_gui_shell.cpp','engine/scene_view_state.cpp','engine/scene_view_window.cpp','engine/scene_view_ui.cpp','modules/ReIgnite/universal_efct_editor_ui.cpp','modules/ReDirect/universal_redirect_ui.cpp')
$sourceFiles += @('modules/RePort/universal_porting.cpp','modules/RePort/recolor_kernels.cpp','modules/ReMDL/universal_studio.cpp','modules/ReShader/universal_shader.cpp','modules/ReInterface/universal_rui.cpp','formats/game_session.cpp','modules/ReWire/universal_rewire.cpp','modules/ReDeploy/universal_redeploy.cpp','modules/ModBrowser/universal_mod_browser.cpp','modules/ReArmory/universal_rearmory.cpp','modules/ReLocalize/universal_relocalize.cpp','modules/ReDesign/sheets/universal_atlas.cpp', 'modules/ReDesign/camo/universal_camo.cpp','modules/ReAudition/universal_reaudition.cpp','modules/ReEngineer/universal_reengineer.cpp','modules/Project/universal_project.cpp','engine/main_cli_run.cpp')
$sourceFiles += @('modules/ReBuild/map_editor_canvas.cpp','modules/ReBuild/map_editor_document.cpp','modules/ReBuild/map_editor_panels.cpp','modules/ReBuild/map_editor_place_ui.cpp','modules/ReBuild/map_editor_right_column.cpp','modules/ReBuild/map_editor_viewport.cpp')
# Kept lighting bakes: a build whose bake inputs did not change takes the lumps of the last bake back.
$sourceFiles += @('modules/ReBuild/map_baked_cache.cpp')
$sourceFiles = $sourceFiles | Select-Object -Unique
if ($Release) { $sourceFiles = $sourceFiles | Where-Object { $_ -notlike 'tests/*' } }
foreach ($relative in $sourceFiles) {
    if (-not (Test-Path -LiteralPath (Join-Path $projectDirectory $relative))) { throw "Missing source: $relative" }
}
$cxxSources = @($sourceFiles | Where-Object { [IO.Path]::GetExtension($_) -ne '.c' })
$cSources = @($sourceFiles | Where-Object { [IO.Path]::GetExtension($_) -eq '.c' })
# /Z7 keeps debug info inside each object, so /MP workers never queue on one shared compiler PDB (mspdbsrv); the linker still writes the full PDB.
$options = @('/nologo','/std:c++20','/EHsc','/O2','/MT','/W4','/we4715','/we4716','/utf-8','/guard:cf','/Z7','/bigobj','/DUNICODE','/D_UNICODE','/DIMGUI_USE_WCHAR32','/DIMGUI_ENABLE_TEST_ENGINE')
foreach ($directory in '.','vendor/imgui','vendor/zstd') { $options += '/I"' + (Join-Path $projectDirectory $directory) + '"' }
$options += '/DZSTD_DISABLE_ASM'
foreach ($directory in 'vendor','modules/ReBuild/map_navmesh/vendor') { $options += '/I"' + (Join-Path $projectDirectory $directory) + '"' }
# Dev builds only. /Zc:inline keeps unreferenced inline functions out of every object and /Zo- drops the optimised-locals
# tracking records: objects shrink by about two thirds and the back end has less to write. Function names and line numbers
# (all that crash_trace and load_sampler read) are unchanged, and so is the generated code.
if ($Release) { $options = @($options | Where-Object { $_ -ne '/Z7' }) } else { $options += @('/Zc:inline','/Zo-') }
# Standard-library precompiled header, force-included into every C++ translation unit (C sources compile without it).
$pchHeader = Join-Path $projectDirectory 'foundation/rut_pch.hpp'
$pchSource = Join-Path $productObjects 'rut_pch.cpp'
$pchFile = Join-Path $productObjects 'rut_pch.pch'
$pchObject = Join-Path $productObjects 'rut_pch.obj'
$pchSourceText = "// Generated by build.ps1: compiles the force-included foundation/rut_pch.hpp into rut_pch.pch.`r`n"
if (-not [IO.File]::Exists($pchSource) -or [IO.File]::ReadAllText($pchSource) -ne $pchSourceText) { [IO.File]::WriteAllText($pchSource, $pchSourceText) }
$pchOptions = @(('/FI"' + $pchHeader + '"'),('/Fp"' + $pchFile + '"'))
# Exact dependency tracking: cl writes <source>.json (/sourceDependencies) with every file the translation unit really included.
$dependencyDirectory = Join-Path $productObjects 'deps'
New-Item -ItemType Directory -Force -Path $dependencyDirectory | Out-Null
$stepOptions = @('/c','/MP',('/Fo"' + $productObjects.Replace('\','/') + '/"'),('/sourceDependencies "' + $dependencyDirectory + '"'))
$releasePrefix = @()
if ($Release) { $releasePrefix = @('/DRUT_RELEASE','/GL','/Gw',('/d1trimfile:"' + $projectDirectory + '"')) }
function ConvertTo-CompilerArguments([string[]]$arguments) {
    # cl runs in build/. Release builds use relative paths, which also keep __FILE__ out of the user profile.
    if ($Release) { $releasePrefix + @($arguments | ForEach-Object { $_.Replace($projectDirectory, '..') }) } else { $arguments }
}

# The MSVC environment is loaded once into this process, so compile and link are timed separately; it is restored afterwards.
$savedEnvironment = @{}; foreach ($entry in [Environment]::GetEnvironmentVariables('Process').GetEnumerator()) { $savedEnvironment[$entry.Key] = $entry.Value }
# The toolset is chosen by a compile-and-run check with these exact options (app/tools/select_msvc_toolset.ps1): a compiler
# that miscompiles it is skipped, and the build stops if no installed toolset passes.
$checkOptions = @($options | Where-Object { $_ -notlike '/I*' })
if ($Release) { $checkOptions += @('/GL','/Gw') }
$toolset = & (Join-Path $projectDirectory 'app/tools/select_msvc_toolset.ps1') -Options $checkOptions -WorkDirectory (Join-Path $buildDirectory 'compiler-check') -CompilerEnvironment $CompilerEnvironment
$CompilerEnvironment = $toolset.Environment
if ($CompilerEnvironment) {
    $environmentScript = Join-Path $buildDirectory 'compiler-environment.cmd'
    [IO.File]::WriteAllLines($environmentScript, @('@echo off',('call "' + $CompilerEnvironment + '" ' + $toolset.Arguments + ' >nul 2>nul'),'if errorlevel 1 exit /b 1','set'), [Text.UTF8Encoding]::new($false))
    $environmentLines = & cmd.exe /d /c $environmentScript
    if ($LASTEXITCODE -ne 0) { throw 'Compiler environment setup failed.' }
    foreach ($line in $environmentLines) { $split = $line.IndexOf('='); if ($split -gt 0) { [Environment]::SetEnvironmentVariable($line.Substring(0, $split), $line.Substring($split + 1), 'Process') } }
}
$compilerPath = (Get-Command cl.exe -ErrorAction SilentlyContinue).Source
if (-not $compilerPath) { throw 'cl.exe is not available after loading the compiler environment.' }

# Any change to compile options or the compiler itself invalidates every object.
$optionsText = (@($compilerPath) + (ConvertTo-CompilerArguments ($options + $pchOptions + $stepOptions))) -join "`n"
$optionsHash = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes($optionsText))).Replace('-', '')
$statePath = Join-Path $productObjects 'build-state.json'
$compiledAt = @{}
$keptAt = @{} # the state of each object that the shared place has
$stampsBefore = @{} # the files as the last build read them
$previousOptions = ''
if (Test-Path -LiteralPath $statePath) {
    try {
        $loaded = [IO.File]::ReadAllText($statePath) | ConvertFrom-Json
        $previousOptions = [string]$loaded.options
        foreach ($property in $loaded.compiled.PSObject.Properties) { $compiledAt[$property.Name] = [long]$property.Value }
        if ($loaded.stamps) { foreach ($property in $loaded.stamps.PSObject.Properties) { $stampsBefore[$property.Name] = [string]$property.Value } }
        if ($loaded.kept) { foreach ($property in $loaded.kept.PSObject.Properties) { $keptAt[$property.Name] = [long]$property.Value } }
    } catch { $compiledAt = @{} }
}
# Release builds compile everything unless -Incremental is passed; -Clean forces a full rebuild in any mode.
if ($Clean -or ($Release -and -not $Incremental) -or $previousOptions -ne $optionsHash) { $compiledAt = @{} }
function Save-BuildState {
    $record = [ordered]@{ options = $optionsHash; compiled = [ordered]@{}; kept = [ordered]@{}; stamps = @{} }
    foreach ($key in $fileStamps.Keys) { $record.stamps[$key] = '{0} {1}' -f $fileStamps[$key][2], $fileStamps[$key][1] }
    foreach ($key in ($compiledAt.Keys | Sort-Object)) { $record.compiled[$key] = $compiledAt[$key] }
    foreach ($key in ($keptAt.Keys | Sort-Object)) { $record.kept[$key] = $keptAt[$key] }
    [IO.File]::WriteAllText($statePath, ($record | ConvertTo-Json -Depth 3), [Text.UTF8Encoding]::new($false))
}
$fileStamps = @{}
function Get-FileStamp([string]$path) {
    # One FileInfo per distinct file per run: write time (missing = newest possible, so it always counts as changed), size and
    # the write time itself. A file copied here with an older time than the last compile has changed too: its stamp is another.
    $stamp = $fileStamps[$path]
    if (-not $stamp) {
        $info = [IO.FileInfo]::new($path)
        $stamp = if ($info.Exists) { @($info.LastWriteTimeUtc.Ticks, $info.Length, $info.LastWriteTimeUtc.Ticks) } else { @([long]::MaxValue, 0, [long]::MaxValue) }
        $before = $stampsBefore[$path]
        if ($before -and $before -ne ('{0} {1}' -f $stamp[2], $stamp[1])) { $stamp[0] = [long]::MaxValue }
        $fileStamps[$path] = $stamp
    }
    $stamp
}
$compileCost = @{}
$quotedInclude = [regex]::new('^[ \t]*#[ \t]*include[ \t]*[<"]([^">]+)[">]', [Text.RegularExpressions.RegexOptions]'Multiline, Compiled')
$includeDirectories = @('.','vendor/imgui','vendor/zstd','vendor','modules/ReBuild/map_navmesh/vendor' | ForEach-Object { [IO.Path]::GetFullPath((Join-Path $projectDirectory $_)) })
$projectIncludes = @{}
function Get-ProjectIncludes([string]$file) {
    # Project files one file names in its #include lines, looked up the way cl does: beside the file, then the /I folders.
    $found = $projectIncludes[$file]
    if ($null -eq $found) {
        $found = [Collections.Generic.List[string]]::new()
        foreach ($match in $quotedInclude.Matches([IO.File]::ReadAllText($file))) {
            foreach ($directory in @([IO.Path]::GetDirectoryName($file)) + $includeDirectories) {
                $path = [IO.Path]::GetFullPath([IO.Path]::Combine($directory, $match.Groups[1].Value))
                if ([IO.File]::Exists($path)) { $found.Add($path); break }
            }
        }
        $projectIncludes[$file] = $found
    }
    , $found
}
function Get-EstimatedCost([string]$source) {
    # The same measure as a dependency record (size of every project file included, once each), read from the sources.
    $seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    $open = [Collections.Generic.Stack[string]]::new(); $open.Push([IO.Path]::GetFullPath($source))
    $cost = [long]0
    while ($open.Count) {
        $file = $open.Pop()
        if (-not $seen.Add($file)) { continue }
        $cost += (Get-FileStamp $file)[1]
        foreach ($next in (Get-ProjectIncludes $file)) { $open.Push($next) }
    }
    $cost
}
$quotedString = [regex]'"((?:[^"\\]|\\.)*)"'
function Test-ObjectCurrent([string]$source, [long]$extraTicks) {
    # Current only when the object, its dependency record and its build-state entry exist, and neither the source,
    # any file it included (missing counts as changed) nor $extraTicks (the PCH) is newer than the compile that made it.
    $objectName = [IO.Path]::GetFileNameWithoutExtension($source) + '.obj'
    $dependencyFile = Join-Path $dependencyDirectory ([IO.Path]::GetFileName($source) + '.json')
    $recordedSource = $null; $includes = @()
    if ([IO.File]::Exists($dependencyFile)) {
        # cl's fixed /sourceDependencies layout: "Source": "<path>", "Includes": [ "<path>", ... ].
        $text = [IO.File]::ReadAllText($dependencyFile)
        $sourceAt = $text.IndexOf('"Source"'); $includesAt = $text.IndexOf('"Includes"')
        if ($sourceAt -ge 0 -and $includesAt -gt $sourceAt) {
            $recordedSource = [regex]::Unescape($quotedString.Match($text, $sourceAt + 8).Groups[1].Value)
            $listEnd = $text.IndexOf(']', $includesAt)
            if ($listEnd -gt $includesAt) { $includes = @($quotedString.Matches($text.Substring($includesAt + 10, $listEnd - $includesAt - 10)) | ForEach-Object { [regex]::Unescape($_.Groups[1].Value) }) } else { $recordedSource = $null }
        }
    }
    $files = @($source) + $includes
    $cost = 0; foreach ($file in $files) { if ($file.StartsWith($projectDirectory, [StringComparison]::OrdinalIgnoreCase)) { $cost += (Get-FileStamp $file)[1] } }
    # Without a dependency record yet, the cost is worked out from the #include lines, so a first build is ordered too.
    $compileCost[$source] = if ($recordedSource) { $cost } elseif ([IO.File]::Exists($source)) { Get-EstimatedCost $source } else { [long]0 }
    if (-not $recordedSource -or -not $compiledAt.ContainsKey($objectName)) { return $false }
    $compiledTicks = $compiledAt[$objectName]
    if (-not [IO.File]::Exists((Join-Path $productObjects $objectName)) -or $extraTicks -ge $compiledTicks) { return $false }
    if ([IO.Path]::GetFullPath($recordedSource) -ne [IO.Path]::GetFullPath($source)) { return $false }
    foreach ($file in $files) { if ((Get-FileStamp $file)[0] -ge $compiledTicks) { return $false } }
    $true
}
function Write-CompileResponse([string]$name, [string[]]$sources, [string[]]$arguments) {
    # Heaviest translation units first (by the size of everything they included last time), so /MP never ends on one long compile.
    $ordered = @($sources | Sort-Object -Descending { $compileCost[$_] })
    foreach ($source in $ordered) {
        $objectName = [IO.Path]::GetFileNameWithoutExtension($source) + '.obj'
        $compiledAt.Remove($objectName); $keptAt.Remove($objectName)
        # An object can be a link to the shared one (build_objects.py): cl writes a file of its own, not into that.
        [IO.File]::Delete((Join-Path $productObjects $objectName))
    }
    if ($name -eq 'pch') { [IO.File]::Delete($pchFile) }
    $responseFile = Join-Path $buildDirectory ($name + '.rsp')
    [IO.File]::WriteAllLines($responseFile, (ConvertTo-CompilerArguments ($arguments + @($ordered | ForEach-Object { '"' + $_ + '"' }))), [Text.UTF8Encoding]::new($false))
}
function Complete-CompileStep([string[]]$sources, [long]$startTicks) {
    # Only objects and dependency records written by this step count as compiled.
    foreach ($source in $sources) {
        $objectName = [IO.Path]::GetFileNameWithoutExtension($source) + '.obj'
        $object = Join-Path $productObjects $objectName
        $dependencyFile = Join-Path $dependencyDirectory ([IO.Path]::GetFileName($source) + '.json')
        if ([IO.File]::Exists($object) -and [IO.File]::GetLastWriteTimeUtc($object).Ticks -ge $startTicks -and [IO.File]::Exists($dependencyFile) -and [IO.File]::GetLastWriteTimeUtc($dependencyFile).Ticks -ge $startTicks) { $compiledAt[$objectName] = $startTicks }
    }
    Save-BuildState
}
function Invoke-CompileStep([string]$name, [string[]]$sources, [string[]]$arguments) {
    Write-CompileResponse $name $sources $arguments
    $startTicks = [DateTime]::UtcNow.Ticks
    & cmd.exe /d /c ('cl @' + $name + '.rsp 2>&1')
    $exitCode = $LASTEXITCODE
    Complete-CompileStep $sources $startTicks
    if ($exitCode -ne 0) { throw "Compilation failed with exit $exitCode" }
}

function Invoke-SharedObjects([string]$action, [string[]]$sources) {
    # The objects that every copy of the source shares (app/tools/build_objects.py). Without them everything is compiled here.
    try {
        $ticksOf = { param($source) $name = [IO.Path]::GetFileNameWithoutExtension($source) + '.obj'; if ($compiledAt.ContainsKey($name)) { $compiledAt[$name] } else { [long]0 } }
        $job = [ordered]@{ project = $projectDirectory; objects = $productObjects; compiler = $compilerPath
            options = @(ConvertTo-CompilerArguments ($options + $stepOptions)); pch = @{ source = $pchSource; ticks = (& $ticksOf $pchSource) }
            sources = @($sources | ForEach-Object { @{ source = $_; kind = $(if ([IO.Path]::GetExtension($_) -eq '.c') { 'c' } else { 'cxx' }); ticks = (& $ticksOf $_) } }) }
        $jobFile = Join-Path $buildDirectory 'shared_objects.json'
        [IO.File]::WriteAllText($jobFile, ($job | ConvertTo-Json -Depth 4), [Text.UTF8Encoding]::new($false))
        $answer = & python -I -B (Join-Path $projectDirectory 'app/tools/build_objects.py') $action $jobFile
        if ($LASTEXITCODE -ne 0) { throw "exit $LASTEXITCODE" }
        $answer | ConvertFrom-Json
    } catch { Write-Warning "Shared objects ($action): $_" }
}

$resourceObject = Join-Path $productObjects 'rut.res'; $resourceScript = Join-Path $projectDirectory 'foundation/res/rut.rc'
$compileClock = [Diagnostics.Stopwatch]::StartNew()
$compiledCount = 0
Push-Location $buildDirectory
try {
    $allSources = @($sourceFiles | ForEach-Object { Join-Path $projectDirectory $_ })
    $takenCount = 0
    $shares = $Incremental -and -not $Clean
    $startTicks = [DateTime]::UtcNow.Ticks
    # What does not fit leaves the state now, so that every object left in it fits the files as they are.
    $pchCurrent = [IO.File]::Exists($pchFile) -and (Test-ObjectCurrent $pchSource 0)
    if (-not $pchCurrent) { $compiledAt.Remove('rut_pch.obj') }
    $pchTicks = if ($pchCurrent) { [IO.File]::GetLastWriteTimeUtc($pchFile).Ticks } else { [long]::MaxValue }
    $stale = @($allSources | Where-Object { -not (Test-ObjectCurrent $_ $(if ([IO.Path]::GetExtension($_) -eq '.c') { 0 } else { $pchTicks })) })
    foreach ($source in $stale) { $compiledAt.Remove([IO.Path]::GetFileNameWithoutExtension($source) + '.obj') }
    foreach ($stamp in $fileStamps.Values) { $stamp[0] = $stamp[2] }
    if ($shares -and $stale.Count) {
        $shared = Invoke-SharedObjects 'take' $allSources
        if ($shared) {
            # Another precompiled header: what was compiled with the one before does not fit it.
            if ($shared.pch) { foreach ($source in $allSources) { if ([IO.Path]::GetExtension($source) -ne '.c') { $compiledAt.Remove([IO.Path]::GetFileNameWithoutExtension($source) + '.obj') } } }
            foreach ($source in @($shared.taken) + $(if ($shared.pch) { $pchSource })) {
                if (-not $source) { continue }
                $objectName = [IO.Path]::GetFileNameWithoutExtension($source) + '.obj'
                $compiledAt[$objectName] = $startTicks; $keptAt[$objectName] = $startTicks; $takenCount++
            }
            Save-BuildState
        }
    }
    $pchRebuilt = -not [IO.File]::Exists($pchFile) -or -not (Test-ObjectCurrent $pchSource 0)
    if ($pchRebuilt) { Invoke-CompileStep 'pch' @($pchSource) ($options + $stepOptions + @(('/Yc"' + $pchHeader + '"')) + $pchOptions); $compiledCount++ }
    $pchTicks = [IO.File]::GetLastWriteTimeUtc($pchFile).Ticks
    $staleCxx = @($cxxSources | ForEach-Object { Join-Path $projectDirectory $_ } | Where-Object { -not (Test-ObjectCurrent $_ $pchTicks) -or $pchRebuilt })
    if ($staleCxx.Count) { Invoke-CompileStep 'compile' $staleCxx ($options + $stepOptions + @(('/Yu"' + $pchHeader + '"')) + $pchOptions) }
    $staleC = @($cSources | ForEach-Object { Join-Path $projectDirectory $_ } | Where-Object { -not (Test-ObjectCurrent $_ 0) })
    if ($staleC.Count) { Invoke-CompileStep 'compile_c' $staleC ($options + $stepOptions) }
    $compiledCount += $staleCxx.Count + $staleC.Count
    if ($shares) {
        $unkept = @($allSources | Where-Object { $name = [IO.Path]::GetFileNameWithoutExtension($_) + '.obj'; $compiledAt.ContainsKey($name) -and $keptAt[$name] -ne $compiledAt[$name] })
        if ($unkept.Count) {
            $shared = Invoke-SharedObjects 'keep' $unkept
            if ($shared) { foreach ($source in $shared.kept) { $name = [IO.Path]::GetFileNameWithoutExtension($source) + '.obj'; $keptAt[$name] = $compiledAt[$name] }; Save-BuildState }
        }
    }
    Save-BuildState
    $compileClock.Stop()
    Write-Host ('Compile: {0} of {1} sources in {2:N1} s, {3} objects taken over' -f ($staleCxx.Count + $staleC.Count), $sourceFiles.Count, $compileClock.Elapsed.TotalSeconds, $takenCount)
    if (-not $CompileOnly) {
        if (-not (Test-Path -LiteralPath $resourceObject) -or ((Get-Item -LiteralPath $resourceScript),(Get-Item -LiteralPath (Join-Path $projectDirectory 'foundation/res/rut.ico')) | Where-Object { $_.LastWriteTimeUtc -gt (Get-Item -LiteralPath $resourceObject).LastWriteTimeUtc })) {
            & cmd.exe /d /c ('rc /nologo /fo "' + $resourceObject + '" "' + $resourceScript + '" 2>&1')
            if ($LASTEXITCODE -ne 0) { throw "Resource compilation failed with exit $LASTEXITCODE" }
            $compiledCount++
        }
        # What is kept between runs goes by the version of the code that made it, taken from the finished objects.
        $partList = Join-Path $productObjects 'part_versions.txt'; $partSource = Join-Path $productObjects 'part_versions.cpp'; $partObject = Join-Path $productObjects 'part_versions.obj'
        [IO.File]::WriteAllLines($partList, [string[]]@($sourceFiles | ForEach-Object { Join-Path $productObjects ([IO.Path]::GetFileNameWithoutExtension($_) + '.obj') }), [Text.UTF8Encoding]::new($false))
        & python -I -B (Join-Path $projectDirectory 'app/tools/reader_version.py') $partList $partSource | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "Part versions failed with exit $LASTEXITCODE" }
        if (-not [IO.File]::Exists($partObject) -or [IO.File]::GetLastWriteTimeUtc($partObject) -lt [IO.File]::GetLastWriteTimeUtc($partSource)) {
            $partOptions = @($options | Where-Object { $_ -notmatch '^/(MP|FI|Yu|Yc|Fp)' }) + @('/c',('/Fo"' + $partObject.Replace('\','/') + '"'),('"' + $partSource + '"'))
            $partResponse = Join-Path $productObjects 'part_versions.rsp'
            [IO.File]::WriteAllText($partResponse, ($partOptions -join "`r`n") + "`r`n", [Text.UTF8Encoding]::new($false))
            & cmd.exe /d /c ('cl @"' + $partResponse + '" 2>&1') | Out-Host
            if ($LASTEXITCODE -ne 0) { throw "Part versions did not compile, exit $LASTEXITCODE" }
            $compiledCount++
        }
        $output = Join-Path $buildDirectory $OutputName
        $objects = @($sourceFiles | ForEach-Object { Join-Path $productObjects ([IO.Path]::GetFileNameWithoutExtension($_) + '.obj') }) + @($pchObject, $resourceObject, $partObject)
        $link = @('/nologo',('/OUT:"' + $output + '"')) + @($objects | ForEach-Object { '"' + $_ + '"' })
        $link += @('/MANIFEST:EMBED',('/MANIFESTINPUT:"' + (Join-Path $projectDirectory 'foundation/res/rut.manifest') + '"'),'bcrypt.lib','user32.lib','gdi32.lib','comctl32.lib','comdlg32.lib','shell32.lib','ole32.lib','dwmapi.lib','d3d11.lib','d3dcompiler.lib','dxgi.lib','winmm.lib','advapi32.lib','/DYNAMICBASE','/NXCOMPAT','/GUARD:CF','/SUBSYSTEM:WINDOWS','/ENTRY:wmainCRTStartup','/INCREMENTAL:NO')
        # Release keeps identical folding (/OPT:ICF + /LTCG). Dev builds skip identical-COMDAT folding, the slowest optimisation
        # pass of the link; it only merges byte-identical functions, so behaviour is unchanged. No /INCREMENTAL (its jump thunks
        # cost runtime) and no /DEBUG:FASTLINK (crash_trace symbolises from the PDB, which must not depend on reusable objects).
        # The map file names the functions of a released executable, so that a crash record of it can be read. It is not shipped.
        if ($Release) { $link += @('/DEBUG:NONE','/OPT:REF','/OPT:ICF','/LTCG',('/MAP:"' + [IO.Path]::ChangeExtension($output, '.map') + '"')) } else { $link += @('/DEBUG:FULL','/OPT:REF','/OPT:NOICF') }
        $linkResponse = Join-Path $buildDirectory ([IO.Path]::GetFileNameWithoutExtension($OutputName) + '.link.rsp')
        $linkText = ($link -join "`r`n") + "`r`n"
        # Relink only when something was rebuilt, the link command changed, or an input is newer than the executable.
        $relink = $compiledCount -gt 0 -or $takenCount -gt 0 -or -not [IO.File]::Exists($output) -or -not [IO.File]::Exists($linkResponse) -or [IO.File]::ReadAllText($linkResponse) -ne $linkText
        if (-not $relink) { $outputTicks = [IO.File]::GetLastWriteTimeUtc($output).Ticks; $relink = @(@($objects) + (Join-Path $projectDirectory 'foundation/res/rut.manifest') | Where-Object { -not [IO.File]::Exists($_) -or [IO.File]::GetLastWriteTimeUtc($_).Ticks -ge $outputTicks }).Count -gt 0 -or @($compiledAt.Values | Where-Object { $_ -ge $outputTicks }).Count -gt 0 }
        if ($relink) {
            [IO.File]::WriteAllText($linkResponse, $linkText, [Text.UTF8Encoding]::new($false))
            $linkClock = [Diagnostics.Stopwatch]::StartNew()
            & cmd.exe /d /c ('link @"' + $linkResponse + '" 2>&1')
            if ($LASTEXITCODE -ne 0) { [IO.File]::Delete($linkResponse); throw "Link failed with exit $LASTEXITCODE" }
            Write-Host ('Link: {0:N1} s' -f $linkClock.Elapsed.TotalSeconds)
        } else { Write-Host ('Link: ' + $OutputName + ' is up to date') }
    }
} finally {
    Pop-Location
    foreach ($name in @([Environment]::GetEnvironmentVariables('Process').Keys)) { if (-not $savedEnvironment.ContainsKey($name)) { [Environment]::SetEnvironmentVariable($name, $null, 'Process') } }
    foreach ($name in $savedEnvironment.Keys) { [Environment]::SetEnvironmentVariable($name, $savedEnvironment[$name], 'Process') }
}

if ($BuildModules) {
    # Every plugin with a DLL of its own, packs included, that does not fit its sources (plugins/plugin_sources.py).
    $pluginBuild = Join-Path $projectDirectory 'plugins/build_plugin.ps1'
    $pluginSources = Join-Path $projectDirectory 'plugins/plugin_sources.py'
    if ($env:RUT_SDK_ROOT) {
        foreach ($plugin in @(& python -B $pluginSources --old)) {
            Write-Host "Plugin $plugin"
            try { & $pluginBuild -Plugin $plugin -SdkRoot $env:RUT_SDK_ROOT | Out-Host }
            catch { Write-Warning "$plugin was not built: $_" }
        }
        # A failed test stops the build.
        & $pluginBuild -Plugin npc_intellect -Tests
    } else { Write-Warning 'RUT_SDK_ROOT is not set, no plugin is built.' }
    & python -B $pluginSources | ForEach-Object { if ($_ -match 'again\.$|not built\.$') { Write-Warning $_ } else { Write-Host $_ } }
    $global:LASTEXITCODE = 0
    $env:DOTNET_CLI_HOME = Join-Path $projectDirectory "build/dotnet-home"
    $env:DOTNET_SKIP_FIRST_TIME_EXPERIENCE = "1"
    $env:DOTNET_CLI_TELEMETRY_OPTOUT = "1"
    [Environment]::SetEnvironmentVariable(('APP' + 'DATA'), (Join-Path $projectDirectory 'build/dotnet-settings'))
    $nuget = Join-Path $projectDirectory 'build/NuGet.Config'
    [IO.File]::WriteAllText($nuget, '<configuration><packageSources><clear /></packageSources></configuration>')
    $env:DOTNET_CLI_WORKLOAD_UPDATE_NOTIFY_DISABLE = 'true'
    # remdl.exe, and the window that "remdl gui" opens beside it
    foreach ($program in 'ReMDL.csproj', 'StudioGui/StudioGui.csproj') {
        $program = Join-Path $projectDirectory "modules/ReMDL/studio/source/$program"
        & dotnet restore $program --configfile $nuget
        if ($LASTEXITCODE -ne 0) { throw "ReMDL restore failed: $program" }
        & dotnet publish $program -c Release -o (Join-Path $projectDirectory 'modules/ReMDL/studio/bin') --self-contained false --no-restore -p:DebugType=None -p:Deterministic=true "-p:PathMap=$projectDirectory=/_/RUT"
        if ($LASTEXITCODE -ne 0) { throw "ReMDL build failed: $program" }
    }
    $packer = Join-Path $projectDirectory 'modules/RePackage/repackage'
    $packerExecutable = Join-Path $packer 'bin/RePackage.exe'
    if (-not $ReuseBundledPacker) {
        & (Join-Path $packer 'source/build.ps1') -Output (Join-Path $packer 'bin')
        & (Join-Path $packer 'Build-AtlasPortPacker.ps1')
    }
    if (-not (Test-Path -LiteralPath $packerExecutable)) { throw 'RePackage build did not produce the bundled packer.' }
    # The runtime these programs need is part of RUT: the newest installed one of the version they are built for.
    $framework = (Get-Content -LiteralPath (Join-Path $packer 'bin/RePackage.Port.runtimeconfig.json') -Raw | ConvertFrom-Json).runtimeOptions.framework
    $dotnetHome = Split-Path (Get-Command dotnet.exe).Source
    $major = ([version]$framework.version).Major
    $newest = { param($folder) Get-ChildItem -LiteralPath (Join-Path $dotnetHome $folder) -Directory | Where-Object { $_.Name -match '^\d+\.\d+\.\d+$' -and ([version]$_.Name).Major -eq $major } | Sort-Object { [version]$_.Name } | Select-Object -Last 1 }
    $shared = & $newest ('shared/' + $framework.name)
    $resolver = & $newest 'host/fxr'
    if (-not $shared -or -not $resolver) { throw "The .NET $major runtime is not installed." }
    $bundle = Join-Path $projectDirectory 'build/dotnet'
    foreach ($part in @($shared, $resolver)) {
        $target = Join-Path $bundle $part.FullName.Substring($dotnetHome.Length + 1)
        $null = New-Item -ItemType Directory -Path $target -Force
        Copy-Item -Path (Join-Path $part.FullName '*') -Destination $target -Recurse -Force
    }
    foreach ($file in 'dotnet.exe', 'LICENSE.txt', 'ThirdPartyNotices.txt') { Copy-Item -LiteralPath (Join-Path $dotnetHome $file) -Destination $bundle -Force }
}
& python -B -c "import pathlib,sys,json;sys.path.insert(0,str(next(pathlib.Path(sys.argv[1]).glob('*/scripts/rut_paths.py')).parent));import rut_paths,universal_worker;(rut_paths.ROOT/'build/catalog.json').write_text(json.dumps(universal_worker.catalog()),encoding='utf-8')" $projectDirectory
if ($LASTEXITCODE -ne 0) { throw 'Command catalog generation failed.' }
& python -B (Join-Path $PSScriptRoot 'tests/side_by_side_names_tests.py')
if ($LASTEXITCODE -ne 0) { throw 'Several starts or programs write the same file (tests/side_by_side_names_tests.py).' }
if ($SelfTest) {
    & python -B (Join-Path $PSScriptRoot 'tests/build_objects_tests.py')
    if ($LASTEXITCODE -ne 0) { throw 'A fresh copy of the source compiles more than what differs (app/tools/build_objects.py).' }
    & python -B (Join-Path $PSScriptRoot 'tests/reader_version_tests.py')
    if ($LASTEXITCODE -ne 0) { throw 'The version of a part of the program is not that of its code (app/tools/reader_version.py).' }
    & python -B (Join-Path $PSScriptRoot 'tests/dialog_calls_tests.py')
    if ($LASTEXITCODE -ne 0) { throw 'A Windows dialog is opened outside foundation/dialogs.hpp.' }
    & python -B (Join-Path $PSScriptRoot 'tests/catalog_places_tests.py')
    if ($LASTEXITCODE -ne 0) { throw 'A command of the catalog has no place in a module (app/scripts/catalog_places.json).' }
    & python -B (Join-Path $PSScriptRoot 'tests/reignite_operator_layout_tests.py')
    if ($LASTEXITCODE -ne 0) { throw 'A ReIgnite operator has no group or friendly name data that fits the format.' }
    & python -B (Join-Path $PSScriptRoot 'tests/package_edit_tests.py') (Join-Path $projectDirectory 'modules/RePackage/repackage/bin/RePackage.exe')
    if ($LASTEXITCODE -ne 0) { throw 'Changing a finished package failed its test.' }
    & python -B (Join-Path $PSScriptRoot 'tests/cpp_pool_tests.py')
    if ($LASTEXITCODE -ne 0) { throw 'Code has workers of its own beside the shared pool (foundation/map_parallel.hpp, foundation/SharedCores.cs).' }
    & python -B (Join-Path $PSScriptRoot 'tests/shared_cores_tests.py')
    if ($LASTEXITCODE -ne 0) { throw 'RePackage does not work on all cores, or on more than the user allows (foundation/SharedCores.cs).' }
    & python -B (Join-Path $PSScriptRoot 'tests/package_save_tests.py') (Join-Path $buildDirectory $OutputName) (Join-Path $projectDirectory 'modules/RePackage/repackage/bin/RePackage.exe')
    if ($LASTEXITCODE -ne 0) { throw 'Saving a changed package failed its test.' }
    $studioReceipt = Join-Path $buildDirectory 'remdl-gui-self-test.txt'
    $studio = Start-Process (Join-Path $projectDirectory 'modules/ReMDL/studio/bin/remdl-gui.exe') -ArgumentList '--self-test', "`"$studioReceipt`"" -Wait -PassThru
    if (Test-Path -LiteralPath $studioReceipt) { Get-Content -LiteralPath $studioReceipt; Remove-Item -LiteralPath $studioReceipt }
    if ($studio.ExitCode -ne 0) { throw 'ReMDL window self-test failed.' }
    # The suites are separate processes with their own temporary folders, so they run side by side. The longest one prints
    # live; the output of the others follows it. Each must exit with 0.
    $suites = @(@('map-reference-self-test','Reference map self-test failed.'),@('self-test','Self-tests failed.'),@('tutorial-self-test','Tutorial self-test failed.'),@('ui-drive-self-test','GUI driver self-test failed.'),@('starting-map-self-test','Starting map self-test failed.'),@('map-compute-self-test','Parallel loop and compute self-test failed.'))
    $running = @(foreach ($suite in $suites) {
        $start = [Diagnostics.ProcessStartInfo]::new((Join-Path $buildDirectory $OutputName), $suite[0])
        $start.WorkingDirectory = $buildDirectory; $start.UseShellExecute = $false; $start.CreateNoWindow = $true
        $start.RedirectStandardOutput = $true; $start.RedirectStandardError = $true
        $start.StandardOutputEncoding = $start.StandardErrorEncoding = [Text.UTF8Encoding]::new($false)
        $process = [Diagnostics.Process]::Start($start)
        @{ Name = $suite[0]; Failure = $suite[1]; Process = $process; Errors = $process.StandardError.ReadToEndAsync(); Output = if ($suite[0] -ne $suites[0][0]) { $process.StandardOutput.ReadToEndAsync() } }
    })
    try {
        while ($null -ne ($line = $running[0].Process.StandardOutput.ReadLine())) { Write-Host $line }
        foreach ($run in $running) {
            if ($run.Output) { Write-Host $run.Output.Result.TrimEnd() }
            if ($run.Errors.Result) { Write-Host $run.Errors.Result.TrimEnd() }
            $run.Process.WaitForExit()
            Write-Host ('{0}: {1:N1} s' -f $run.Name, ($run.Process.ExitTime - $run.Process.StartTime).TotalSeconds)
        }
        $failed = @($running | Where-Object { $_.Process.ExitCode -ne 0 } | ForEach-Object { $_.Failure })
        if ($failed.Count) { throw ($failed -join ' ') }
    } finally {
        foreach ($run in $running) { if (-not $run.Process.HasExited) { $run.Process.Kill() }; $run.Process.Dispose() }
    }
}

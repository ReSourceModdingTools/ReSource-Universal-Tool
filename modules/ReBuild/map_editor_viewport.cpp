#include "map_editor_internal.hpp"
#include "formats/map_scripts.hpp"
#include "formats/map_world_rui.hpp"
#include "map_ai_senses.hpp"
#include <cctype>
#include <cstdlib>

namespace rsr
{

namespace map_editor_detail
{

#include "map_rotate_gizmo.inl"

#include "map_editor_authoring.inl"

#include "map_editor_loading.inl"

#include "map_editor_edit_ops.inl"

#include "map_editor_tools.inl"

#include "map_editor_tool_guides.inl"

#include "map_editor_terrain_tiles.inl"

#include "map_editor_asset_status.inl"

#include "map_editor_viewport_hud.inl"

#include "map_editor_context_menu.inl"

#include "map_editor_annotations.inl"

#include "map_editor_multi_select.inl"

#include "map_editor_world_rui.inl"

// Screen-space classname/targetname labels of the point markers the last build drew, nearest first;
// a label is skipped where it would overlap a nearer one (occupancy grid in text-line cells).
void draw_marker_labels(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    if (!s.show_marker_labels || s.hide_point_markers || !s.geometry_owner)
        return;
    const auto &labels = s.geometry_owner->marker_labels;
    if (labels.empty())
        return;
    const auto &t = ui::tok();
    const float line = ImGui::GetTextLineHeight(), pad = line * .2f;
    const double limit = s.effects.marker_distance;
    struct Shown
    {
        float depth;
        ImVec2 at;
        std::uint32_t index;
    };
    // Placed labels are cached: an idle or hovering frame (same camera, viewport, label set, limit and text size)
    // redraws the cached rectangles instead of reprojecting, sorting and overlap-testing every label.
    struct Placed
    {
        ImVec2 low, high;
        const std::string *text;
        ImU32 edge; // color of the entity type, 0 without one
    };
    struct LayoutKey
    {
        double eye[3], yaw, pitch, basis[9];
        float projection, origin[2], size[2], line;
        const void *labels, *owner;
        std::size_t count;
        std::uint64_t generation;
        double limit;
        bool custom;
        bool operator==(const LayoutKey &) const = default;
    };
    static std::vector<Placed> placed;
    static std::optional<LayoutKey> placed_key;
    const auto &c = s.camera;
    const LayoutKey key{{c.eye.x, c.eye.y, c.eye.z},
                        c.yaw,
                        c.pitch,
                        {c.custom_forward.x, c.custom_forward.y, c.custom_forward.z, c.custom_right.x, c.custom_right.y,
                         c.custom_right.z, c.custom_up.x, c.custom_up.y, c.custom_up.z},
                        c.projection_scale,
                        {origin.x, origin.y},
                        {size.x, size.y},
                        line,
                        labels.data(),
                        s.geometry_owner.get(),
                        labels.size(),
                        s.geometry_generation,
                        limit,
                        c.custom};
    const auto paint = [&] {
        for (const auto &p : placed)
        {
            draw->AddRectFilled(p.low, p.high, ui::with_alpha(t.bg, .7f), pad);
            if (p.edge)
                draw->AddRect(p.low, p.high, p.edge, pad, 0, ui::met().scale);
            draw->AddText({p.low.x + pad, p.low.y + pad}, t.text, p.text->c_str());
        }
    };
    if (placed_key && *placed_key == key)
    {
        paint();
        return;
    }
    placed_key = key;
    placed.clear();
    // Text extents depend only on the label set and font size: measured once, not per label per moving frame.
    static std::vector<ImVec2> extents;
    static std::tuple<const void *, std::size_t, std::uint64_t, float> extents_key{};
    if (const auto ek = std::tuple{(const void *)labels.data(), labels.size(), s.geometry_generation, line};
        ek != extents_key)
    {
        extents_key = ek;
        extents.resize(labels.size());
        for (std::size_t i = 0; i < labels.size(); ++i)
            extents[i] = ImGui::CalcTextSize(labels[i].text.c_str());
    }
    // Per-frame scratch reused across frames (UI thread only): no allocation once warmed up.
    static std::vector<Shown> shown;
    shown.clear();
    float reach_x = 0, reach_y = 0;
    for (std::uint32_t i = 0; i < labels.size(); ++i)
    {
        const auto &label = labels[i];
        const auto delta = label.position - s.camera.eye;
        if (limit > 0 && length(delta) > limit)
            continue;
        ImVec2 at;
        if (!project(s.camera, label.position, origin, size, at))
            continue;
        if (at.x < origin.x || at.y < origin.y || at.x > origin.x + size.x || at.y > origin.y + size.y)
            continue;
        shown.push_back({float(dot(delta, s.camera.forward())), at, i});
        reach_x = std::max(reach_x, extents[i].x * .5f + pad);
        reach_y = std::max(reach_y, extents[i].y + pad * 3);
    }
    std::sort(shown.begin(), shown.end(), [](const Shown &a, const Shown &b) { return a.depth < b.depth; });
    auto cell = [&](float v) {
        return std::int64_t(std::floor(v / line));
    };
    // Occupancy is a flat cell grid spanning every rectangle the shown labels can cover (anchors lie inside the
    // viewport; rectangles reach at most reach_x/reach_y beyond it), replacing a per-cell hash set.
    static std::vector<std::uint8_t> occupied;
    const auto grid_x0 = cell(origin.x - reach_x), grid_y0 = cell(origin.y - reach_y);
    const auto grid_w = cell(origin.x + size.x + reach_x) - grid_x0 + 1,
               grid_h = cell(origin.y + size.y) - grid_y0 + 1;
    occupied.assign(std::size_t(std::max<std::int64_t>(grid_w * grid_h, 0)), 0);
    for (const auto &label : shown)
    {
        const auto extent = extents[label.index];
        const ImVec2 low{label.at.x - extent.x * .5f - pad, label.at.y - extent.y - pad * 3},
            high{label.at.x + extent.x * .5f + pad, label.at.y - pad};
        const auto x0 = cell(low.x) - grid_x0, x1 = cell(high.x) - grid_x0, y0 = cell(low.y) - grid_y0,
                   y1 = cell(high.y) - grid_y0;
        bool free = true;
        for (auto y = y0; free && y <= y1; ++y)
            for (auto x = x0; x <= x1; ++x)
                if (occupied[std::size_t(y * grid_w + x)])
                {
                    free = false;
                    break;
                }
        if (!free)
            continue;
        for (auto y = y0; y <= y1; ++y)
            std::fill_n(occupied.begin() + std::ptrdiff_t(y * grid_w + x0), x1 - x0 + 1, std::uint8_t(1));
        const auto &color = labels[label.index].color;
        placed.push_back({low, high, &labels[label.index].text,
                          color ? ImGui::GetColorU32(ImVec4(float(color->x), float(color->y), float(color->z), 1)) : 0u});
    }
    paint();
}
void viewport(State &s, ID3D11Device *device)
{
    StallTimer stall_timer{"viewport"};
    // Escape clears the selection only when no gesture/pick that Escape itself cancels was live at frame start.
    const bool escape_idle = !gameplay_tools::escape_busy() && !path_tools::escape_busy() && !guard_tools::escape_busy() && !modal_active(s) && s.edit_ops.armed.op == ModalOp::None && !s.gizmo_transform_drag &&
                             s.drag_axis < 0 && s.trigger_drag_axis < 0 && !placing(s) && !s.terrain_pick_height &&
                             !s.terrain_stroke && !s.authoring_drag;
    const bool escape_mode_active =
        s.authoring != AuthoringMode::None || s.paint_mode || s.sculpt_mode || s.material_paint_mode || s.face_mode ||
        s.edit_ops.mode != ElementMode::Object ||
        s.edit_ops.clip; /* snapshot: authoring_viewport's own Escape clears the mode before the deselect check below */
    if (auto &g = rsr::map_profile::profiler(); g.enabled && device)
    {
        ComPtr<ID3D11DeviceContext> c;
        device->GetImmediateContext(&c);
        g.frame(c.Get());
    }
    ImVec2 size = ImGui::GetContentRegionAvail();
    size.x = std::max(1.f, size.x);
    size.y = std::max(1.f, size.y);
    ImVec2 origin = ImGui::GetCursorScreenPos();
    s.viewport_origin = origin;
    s.viewport_size = size;
    if (draw_map_baked_scene_viewport(device, s.baked_scene, size.x, size.y))
    {
        s.flying = false;
        return;
    }
    // The picker drawer takes the bottom of the area: the view and its overlays end above it.
    size.y = std::max(1.f, size.y - blend_paint::reserve_drawer(s, size.y));
    s.viewport_size = size;
    s.geometry().props_hidden = s.effects.hide_props;
    // Point markers are built once for every entity; marker_distance is applied per frame against the live eye (GPU
    // chunk cull, pick, labels), so moving or stopping the camera never rebuilds the scene.
    if (s.terrain_preview_lod && !s.flying && s.drag_axis < 0)
        for (auto &[id, entry] : s.terrain_lod_cache)
        {
            if (entry.attempted && entry.plan.triangles.empty())
                continue;
            const double margin = std::max(64., double(s.terrain_lod_distance) * .1);
            const double distance = length(s.camera.eye - entry.center) - entry.radius;
            const bool distant =
                entry.distant ? distance > s.terrain_lod_distance - margin : distance > s.terrain_lod_distance + margin;
            if (distant != entry.distant)
            {
                entry.distant = distant;
                ++s.terrain_lod_view_generation;
                s.rebuild = true;
            }
        }
    s.effects.grid_spacing = s.grid;
    if (s.rendered_revision != s.editor.revision() && !build_in_flight(s))
        s.rebuild = true;
    bool upload = false, partial_upload = false;
    ID3D11ShaderResourceView *image = nullptr;
    try
    {
        // Synchronous rebuilds force a full upload as before; a background build uploads when poll_build installs it.
        {
            const bool requested = s.rebuild;
            {
                StallTimer t{"vp:update-build"};
                update_build(s);
            }
            const bool forced = requested && !s.build_job && !s.incremental_installed;
            upload = forced || !s.canvas || s.uploaded_geometry_generation != s.geometry_generation;
            partial_upload = upload && !forced && s.canvas && s.partial_generation == s.geometry_generation;
        }
        if (!s.canvas)
            s.canvas = std::make_unique<Canvas>(device);
        s.canvas->bind_document(s.geometry_history_load); // releases the previous map on the next map's first geometry
        s.canvas->set_gizmo_transform(s.gizmo_preview);
        if (!s.cubemap)
        {
            s.cubemap = std::make_unique<MapCubemapService>(device);
            // Build-time env_cubemap capture with this viewport's renderer and scene. Runs on the
            // main thread inside start_map_build; refuses if this editor state was replaced.
            set_map_compile_cubemap_capture(
                [owner = &s, held = ComPtr<ID3D11Device>(device)](std::span<const map::Vec3> points,
                                                                  std::vector<std::uint8_t> &dds, std::string &error) {
                    if (state.get() != owner || !owner->canvas)
                    {
                        error = "open the map in ReBuild first, the reflections are captured there";
                        return false;
                    }
                    auto &e = *owner;
                    MapCubemapService service(held.Get());
                    return capture_map_cubemap_array(
                        service, points, e.cubemap_options.resolution, e.geometry_generation,
                        [&](const MapCubemapFace &face) {
                            Camera camera;
                            camera.eye = face.position;
                            camera.custom = true;
                            camera.custom_forward = face.forward;
                            camera.custom_right = face.right;
                            camera.custom_up = face.up;
                            camera.projection_scale = 1;
                            e.canvas->render(face.resolution, face.resolution, camera, e.geometry(), {}, false,
                                             e.effects, nullptr, 1, &face);
                        },
                        dds, error);
                });
        }
        std::optional<StallTimer> vp_cube;
        vp_cube.emplace(StallTimer{"vp:cubemap-begin"});
        if (s.effects.live_reflections && s.effects.reflections && !s.cubemap->status().busy && s.drag_axis < 0 &&
            ImGui::GetTime() - s.last_reflection_time >= 1. / std::max(.1f, s.effects.live_reflection_hz) &&
            (length(s.camera.eye - s.last_reflection_eye) > 32 || s.last_reflection_geometry != s.geometry_generation ||
             s.last_reflection_material != map_assets_revision() || !s.cubemap->status().ready))
        {
            auto options = s.cubemap_options;
            options.position = s.camera.eye;
            options.resolution = s.effects.live_reflection_resolution;
            std::string error;
            if (s.cubemap->begin(options, s.geometry_generation, error))
            {
                s.last_reflection_time = ImGui::GetTime();
                s.last_reflection_eye = s.camera.eye;
                s.last_reflection_geometry = s.geometry_generation;
                s.last_reflection_material = map_assets_revision();
            }
            else
            {
                s.status = error;
                s.last_reflection_time = ImGui::GetTime();
            }
        }
        vp_cube.reset();
        if (s.effects.live_reflections && s.drag_axis >= 0 && s.cubemap->status().busy)
            s.cubemap->cancel();
        if (s.demo_capture)
        {
            s.cubemap_options.position = s.camera.eye;
            s.cubemap_options.resolution = 128;
            std::string error;
            if (!s.cubemap->begin(s.cubemap_options, s.geometry_generation, error))
                s.status = error;
            s.demo_capture = false;
        }
        ID3D11ShaderResourceView *sky_background = nullptr;
        std::string sky_error;
        auto previous_sky_generation = s.sky_geometry_generation;
        auto previous_sky_serial = s.sky_preview_serial;
        bool sky_upload = false;
        std::optional<StallTimer> vp_sky;
        vp_sky.emplace(StallTimer{"vp:projected-sky"});
        const bool manual_sky = prepare_projected_sky(s, sky_upload, sky_error);
        vp_sky.reset();
        if (sky_upload)
        {
            upload = true;
            partial_upload = false;
        }
        const bool auto_sky = !manual_sky && sky_error.empty() && prepare_auto_sky(s);
        if (manual_sky && !s.geometry().sky_props.empty())
        {
            s.geometry().sky_props.clear();
            s.geometry().sky_prop_indices.clear();
            ++s.geometry().sky_props_serial;
            s.auto_sky_generation = ~std::uint64_t{0};
        }
        if (manual_sky || auto_sky)
        {
            const auto &sky_draft = manual_sky ? s.skybox_panel.preview.camera : s.auto_sky_camera;
            Camera sky_camera = s.camera;
            if (environment_sky_view(sky_draft, s.camera, sky_camera, sky_error))
            {
                sky_camera.near_plane = 1.f / sky_draft.sky_scale;
                if (!s.sky_canvas)
                {
                    s.sky_canvas = std::make_unique<Canvas>(device);
                    s.sky_canvas->profile_tag = "sky:";
                    s.sky_canvas->linear_output_only = true;
                }
                s.sky_canvas->bind_document(s.geometry_history_load);
                ViewEffects sky_effects = s.effects;
                sky_effects.studio_shadows = false;
                sky_effects.reflections = false;
                sky_effects.surface_grid = false;
                sky_effects.bloom = false;
                const int sky_source = manual_sky ? 1 : 2;
                const bool sky_upload = s.sky_canvas_source != sky_source ||
                                        (manual_sky ? previous_sky_generation != s.sky_geometry_generation ||
                                                          previous_sky_serial != s.sky_preview_serial
                                                    : s.auto_sky_upload);
                s.sky_canvas_source = sky_source;
                if (!manual_sky)
                    s.auto_sky_upload = false;
                StallTimer vp_skyr{"vp:sky-render"};
                s.sky_canvas->render(unsigned(size.x), unsigned(size.y), sky_camera,
                                     manual_sky ? s.sky_geometry : s.auto_sky_geometry, {}, sky_upload, sky_effects);
                sky_background = s.sky_canvas->linear_image();
            }
        }
        if (!sky_error.empty())
        {
            s.status = sky_error;
            if (!sky_background && !s.geometry().hidden_solid.empty())
            {
                s.geometry().hidden_solid.clear();
                s.sky_preview_active = false;
                upload = true;
                partial_upload = false;
            }
        }
        s.canvas->set_partial_upload(partial_upload ? &s.selection_dirty : nullptr);
        s.canvas->set_props_unchanged(upload && s.props_same_generation == s.geometry_generation &&
                                      s.uploaded_geometry_generation + 1 == s.geometry_generation);
        auto effects = s.effects;
        effects.selection_tint = !s.material_paint_mode;
        image = s.canvas->render(unsigned(size.x * s.effects.render_scale), unsigned(size.y * s.effects.render_scale),
                                 s.camera, s.geometry(), s.drag, upload, effects, s.cubemap->texture(),
                                 s.cubemap->status().published_mip_levels, nullptr, sky_background);
        if (const auto *problems = s.canvas->effect_problems(); problems && *problems != viewport_effect_problems)
            viewport_effect_problems = *problems;
        s.uploaded_geometry_generation = s.geometry_generation;
        s.selection_dirty.clear();
        s.canvas->set_partial_upload(nullptr);
        {
            StallTimer t{"vp:tex-tick"};
            ::rsr::tex_stream::frame_tick();
        }
        if (auto &g = rsr::map_profile::profiler(); g.enabled && device)
        {
            ComPtr<ID3D11DeviceContext> c;
            device->GetImmediateContext(&c);
            g.mark(c.Get(), "", "vp-ui");
        } /* gpuprof: splits tex tick (after) from the remaining viewport/UI work */
        if (s.cubemap->status().busy)
        {
            std::string error;
            s.cubemap->capture_next(
                s.geometry_generation,
                [&](const MapCubemapFace &face) {
                    Camera camera;
                    camera.eye = face.position;
                    camera.custom = true;
                    camera.custom_forward = face.forward;
                    camera.custom_right = face.right;
                    camera.custom_up = face.up;
                    camera.projection_scale = 1;
                    s.canvas->render(face.resolution, face.resolution, camera, s.geometry(), {}, false, s.effects,
                                     nullptr, 1, &face);
                },
                error);
            if (!error.empty())
                s.status = error;
        }
    }
    catch (const std::exception &e)
    {
        s.status = e.what();
        ImGui::TextWrapped("The 3D view cannot be shown: %s", e.what());
        return;
    }
    StallTimer vp_tail{"vp:tail"};
    ImGui::Image((ImTextureID)(intptr_t)image, size);
    place_drag_update(s, ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                             !loading_screen.blocks_input());
    bool hovered =
        ImGui::IsItemHovered(place_drag_hover(s) ? ImGuiHoveredFlags_AllowWhenBlockedByActiveItem : 0) &&
        !loading_screen.blocks_input();
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        const auto &g = *ImGui::GetCurrentContext();
        s.viewport_click_route = ((g.LastItemData.StatusFlags & ImGuiItemStatusFlags_HoveredRect) ? 1u : 0u) |
                                 (g.HoveredWindow == g.CurrentWindow ? 2u : 0u) | (ImGui::IsItemHovered() ? 4u : 0u) |
                                 (loading_screen.blocks_input() ? 8u : 0u) |
                                 ((g.LastItemData.ItemFlags & ImGuiItemFlags_Disabled) ? 16u : 0u) |
                                 (ImGui::IsWindowContentHoverable(g.CurrentWindow, 0) ? 32u : 0u);
    }
    auto &io = ImGui::GetIO();
    map_shortcuts_set_context((hovered || s.flying) && !modal_owns_pointer(s), s.flying);
    if (hovered && !s.flying && !shortcut_down("fly.activate"))
    {
        const float up = shortcut_wheel("grid.increase"), down = shortcut_wheel("grid.decrease");
        if (up || down)
            grid_wheel(s, ImGui::GetTime(), up - down);
    }
    // Flying starts from the pointer over the viewport even when a hologram owns the clicks; while the fly button is
    // held, keys belong to the camera (WASD, Q, E) and no viewport shortcut fires.
    const bool pointer_in_viewport = hovered, fly_held = shortcut_down("fly.activate");
    if (!s.flying)
        placement_input(s, hovered, origin, size);
    else
        hovered = false;
    if (hovered)
        terrain_radius_shortcut(s);
    {
        auto right = s.camera.right(), up = s.camera.up(), back = s.camera.forward() * -1;
        MapOrientationBasis basis{{float(right.x), float(right.y), float(right.z)},
                                  {float(up.x), float(up.y), float(up.z)},
                                  {float(back.x), float(back.y), float(back.z)}};
        const bool floating = map_layout::floating() && !layout_rt.hide_all;
        const float side = studio_px(90);
        auto orientation = draw_map_orientation_widget(
            "##map-orientation",
            {origin.x + size.x - side - studio_px(floating ? 372 : 10),
             origin.y + (floating ? studio_px(212) : studio_header_height(size.x) + studio_px(62))},
            side, basis);
        if (orientation.hovered || orientation.active)
            hovered = false;
        Vec3 target = s.geometry().selected ? (s.geometry().low + s.geometry().high) * .5 : Vec3{};
        const double distance = std::clamp(length(s.camera.eye - target), 64., double(s.effects.render_distance) * .9);
        if (orientation.view_axis >= 0)
        {
            Vec3 outward{};
            if (orientation.view_axis == 0)
                outward.x = orientation.view_sign;
            else if (orientation.view_axis == 1)
                outward.y = orientation.view_sign;
            else
                outward.z = orientation.view_sign;
            s.camera.eye = target + outward * distance;
            s.camera.custom = true;
            s.camera.custom_forward = outward * -1;
            s.camera.custom_right =
                orientation.view_axis == 2 ? Vec3{1, 0, 0} : normalized(cross(s.camera.custom_forward, {0, 0, 1}));
            s.camera.custom_up = cross(s.camera.custom_right, s.camera.custom_forward);
        }
        if (orientation.orbit_delta.x || orientation.orbit_delta.y)
        {
            if (s.camera.custom)
            {
                auto forward = s.camera.forward();
                s.camera.yaw = std::atan2(forward.y, forward.x);
                s.camera.pitch = std::asin(std::clamp(forward.z, -1., 1.));
                s.camera.custom = false;
            }
            s.camera.yaw -= orientation.orbit_delta.x * .008;
            s.camera.pitch = std::clamp(s.camera.pitch - orientation.orbit_delta.y * .008, -1.55, 1.55);
            s.camera.eye = target - s.camera.forward() * distance;
        }
    }
    std::optional<StallTimer> vp_part{std::in_place, "vp:overlays"};
    studio_marks(s, hovered, origin, size);
    annotation_input(s, hovered, origin, size);
    const bool quick = hovered && shortcut_pressed("view.quick_tools");
    // Whole entities rotate and scale like brushes (transform_selected_geometry turns and scales their origin,
    // angles, brushes and model scale; what the format cannot size is reported when the scale is applied).
    if (auto mode = draw_map_quick_tools(s.gizmo_mode, quick, true, true))
    {
        activate_authoring(s, AuthoringMode::None);
        s.gizmo_mode = *mode;
        s.move_tool = *mode == MapGizmoMode::Move;
    }
    if (!owns_turn_keys(s))
        typed_transform_takeover(s, hovered, origin, size);
    if (hovered && !s.flying && !fly_held && !io.WantTextInput && !owns_turn_keys(s) && !modal_active(s))
    {
        if (shortcut_pressed("view.snapping") && s.drag_axis < 0)
            s.move_grid = !s.move_grid;
        if (!s.terrain_stroke && !s.authoring_drag && !s.live_paint_transaction && s.drag_axis < 0)
            tool_shortcuts(s);
        if (shortcut_pressed("view.grid"))
        {
            s.show_grid = !s.show_grid;
            refresh_background_grid(s);
        }
        if (shortcut_pressed("view.wireframe"))
        {
            s.wire = !s.wire;
            changed(s);
        }
        if (shortcut_pressed("view.culling"))
            s.effects.culling = !s.effects.culling;
        if (shortcut_pressed("view.reflections"))
            s.effects.live_reflections = !s.effects.live_reflections;
    }
    edit_ops_input(s, hovered, origin, size);
    const bool was_flying = s.flying;
    if (pointer_in_viewport && fly_held && s.drag_axis < 0)
        s.flying = true;
    if (s.flying && s.camera.custom)
    {
        auto f = s.camera.forward();
        s.camera.yaw = std::atan2(f.y, f.x);
        s.camera.pitch = std::asin(std::clamp(f.z, -1., 1.));
        s.camera.custom = false;
    }
    if (!shortcut_down("fly.activate"))
        s.flying = false;
    const bool context_tap = context_menu_tap(s, was_flying);
    map_shortcuts_set_context((hovered || s.flying) && !modal_owns_pointer(s), s.flying);
    if (s.flying)
    {
        if (auto wheel = shortcut_wheel("fly.faster") - shortcut_wheel("fly.slower"); wheel != 0)
            s.speed = std::clamp(s.speed * std::pow(1.25f, wheel), 16.f, 32768.f);
        ImGui::SetMouseCursor(ImGuiMouseCursor_None);
        const ImVec2 look = ::rsr::free_roam_look_delta();
        s.camera.yaw -= look.x * .004;
        s.camera.pitch = std::clamp(s.camera.pitch - look.y * .004, -1.55, 1.55);
        double move = s.speed * std::min(io.DeltaTime, .1f) * (shortcut_down("fly.boost") ? s.effects.fly_boost : 1.f);
        auto pressed = [](const char *a) {
            return shortcut_down(a) ? 1. : 0.;
        };
        s.camera.eye = s.camera.eye + s.camera.forward() * ((pressed("fly.forward") - pressed("fly.backward")) * move) +
                       s.camera.right() * ((pressed("fly.right") - pressed("fly.left")) * move) +
                       Vec3{0, 0, (pressed("fly.up") - pressed("fly.down")) * move};
    }
    auto *draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(origin, {origin.x + size.x, origin.y + size.y}, true);
    if (!s.edit_ops.overlays_hidden)
    {
        draw_lighting_guides(s, draw, origin, size);
        draw_ai_graph_overlay(s, draw, origin, size);
        draw_ai_senses_overlay(s, draw, origin, size);
        draw_cover_candidate_guides(s, draw, origin, size);
        build_tools::navmesh_overlay(s, draw, origin, size);
        draw_world_ruis(s, draw, origin, size);
        draw_annotations(s, draw, origin, size);
    }
    draw_marker_labels(s, draw, origin, size);
    draw_viewport_hud(s, ImRect{origin, {origin.x + size.x, origin.y + size.y}});
    redo_box::draw(s, origin, size); // its own window: the viewport image is not hovered under it
    draw_trigger_draft_preview(s, draw, origin, size);
    draw_authoring_previews(s, draw, origin, size);
    draw_edit_ops(s, draw, origin, size);
    auto cursor_ray = [&]() {
        double x = (io.MousePos.x - origin.x - size.x * .5) / (size.y * .8660254),
               y = -(io.MousePos.y - origin.y - size.y * .5) / (size.y * .8660254);
        return normalized(s.camera.forward() + s.camera.right() * x + s.camera.up() * y);
    };
    // Hover picks (face/paint/sculpt/material tools) repeat while the mouse rests: the result is reused until the ray,
    // the geometry (identity, generation, prop serial, document revision) or the drawn interval changes.
    auto pick = [&]() {
        struct PickKey
        {
            double eye[3], ray[3], forward[3], near_depth, far_depth, marker_distance;
            const void *geometry;
            std::uint64_t generation, props, transforms, prop_count, revision;
            bool triggers;
            bool operator==(const PickKey &) const = default;
        };
        static std::optional<std::pair<PickKey, PickResult>> last;
        const auto ray = cursor_ray(), forward = s.camera.forward();
        const auto &g = s.geometry();
        const PickKey key{{s.camera.eye.x, s.camera.eye.y, s.camera.eye.z},
                          {ray.x, ray.y, ray.z},
                          {forward.x, forward.y, forward.z},
                          viewport_clip.near_depth,
                          viewport_clip.far_depth,
                          viewport_clip.marker_distance,
                          &g,
                          s.geometry_generation,
                          std::uint64_t(g.prop_serial),
                          std::uint64_t(g.prop_transform_serial),
                          std::uint64_t(g.props.size()),
                          std::uint64_t(s.editor.revision()),
                          s.paint_mode || s.sculpt_mode || s.authoring != AuthoringMode::None ||
                              ImGui::GetDragDropPayload() != nullptr};
        // Live strokes reshape the geometry in place without a new generation: never reuse during one.
        const bool live = s.terrain_stroke || s.live_paint_transaction || g.props_hidden;
        if (!live && last && last->first == key)
            return last->second;
        auto hit = pick_surface(g, s.camera.eye, ray, forward, nullptr, key.triggers);
        last.emplace(key, hit);
        return hit;
    };
    // Every hit under the cursor, for repeat clicks (never cached: only runs on a click).
    auto pick_every = [&]() {
        std::vector<PickResult> hits;
        pick_surface(s.geometry(), s.camera.eye, cursor_ray(), s.camera.forward(), nullptr, false, nullptr, &hits);
        return hits;
    };
    // A cursor that left the spot ends the cycle, even if it returns before the next click.
    if (s.click_cycle.armed && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !click_repeats(s, io.MousePos))
        s.click_cycle.armed = false;
    // The whole viewport rect is the drop target (overlays drawn after the image are the last item, not the image).
    if (ImGui::BeginDragDropTargetCustom(ImRect(origin, {origin.x + size.x, origin.y + size.y}),
                                         ImGui::GetID("##viewport-drop")))
    {
        if (ImGui::AcceptDragDropPayload(place_payload_type))
            place_drag_drop(s, origin, size);
        else if (const auto *payload = ImGui::AcceptDragDropPayload(map_asset_payload_type);
                 payload && !place_drag_drop(s, origin, size))
        {
            MapAssetSelection asset;
            std::string error;
            if (decode_map_asset_drop(payload->Data, std::size_t(payload->DataSize), asset, error))
            {
                auto target = pick();
                if (!target.id)
                    target.position = s.camera.eye + cursor_ray() * 256;
                if (dot(target.normal, cursor_ray()) > 0)
                    target.normal = target.normal * -1;
                use_browser_asset(s, asset, &target);
            }
            else
                s.status = error;
        }
        ImGui::EndDragDropTarget();
    }

    vp_part.emplace("vp:authoring");
    {
        StallTimer t{"vp:authoring-tools"};
        authoring_viewport(s, hovered, cursor_ray(), draw, origin, size);
    }
    if (s.face_mode && !s.flying)
    {
        auto target = hovered ? pick() : PickResult{};
        const bool plain_click =
            hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !select_additive();
        // A repeat click on a still selected face takes the next face behind it.
        const auto &last = s.click_cycle;
        const bool still_selected =
            std::any_of(s.edit_ops.faces.begin(), s.edit_ops.faces.end(),
                        [&](const FaceRef &f) { return f.brush_id == last.id && f.face_index == last.face_index; }) ||
            std::any_of(s.edit_ops.mesh_faces.begin(), s.edit_ops.mesh_faces.end(), [&](const auto &f) {
                return f.mesh == last.id && std::find(f.triangles.begin(), f.triangles.end(),
                                                      std::uint32_t(last.face_index)) != f.triangles.end();
            });
        if (plain_click && still_selected && click_repeats(s, io.MousePos))
        {
            auto hits = pick_every();
            std::erase_if(hits, [](const PickResult &h) { return !h.brush_face() && !h.mesh_face(); });
            distinct_picks(hits, true);
            if (const auto at = find_pick(hits, last, true); at < hits.size())
                target = hits[(at + 1) % hits.size()];
        }
        face_tool_frame(s, target, hovered, draw, origin, size);
        if (plain_click && target.id)
            remember_click(s, io.MousePos, target);
    }
    if (s.paint_mode && !s.flying)
        paint_tool_frame(s, hovered ? pick() : PickResult{}, hovered, draw, origin, size);

    const auto sculpt_target = hovered && s.sculpt_mode && !s.flying ? pick() : PickResult{};
    const bool brush_knob =
        s.sculpt_mode && sculpt_brush_overlay(s, hovered, sculpt_target, cursor_ray(), draw, origin, size);
    update_sculpt_stroke(s, hovered && !brush_knob, sculpt_target);

#include "map_zipline_gameplay_guide.inl"
    std::optional<StallTimer> auth_part{std::in_place, "vp:authoring-outline"};
    // Painting marks the terrain with the brush itself; a selection box would cover the paint.
    if (!s.edit_ops.overlays_hidden && s.edit_ops.mode == ElementMode::Object && !s.material_paint_mode)
        draw_selection_outline(s, draw, origin, size);
    auth_part.emplace("vp:authoring-handles");
    bool draft_handles = s.active_right_tab == 8 && s.trigger_preview;
    bool handle_hit = trigger_draft_handles(s, draw, origin, size, hovered) || gameplay_tools::owns_click() ||
                      zipline_tool().consumed || place_ui::owns_click();
    handle_hit |= decal_edit::handles(s, hovered, cursor_ray(), draw, origin, size);
    auth_part.emplace("vp:authoring-resize");
    bool resize_hot = false;
    // Face handles on the selection: drag any face (top and bottom set height) from every camera angle.
    if (!draft_handles && !s.face_mode && s.edit_ops.mode == ElementMode::Object && s.edit_ops.modal == ModalOp::None &&
        !s.edit_ops.clip && !s.edit_ops.overlays_hidden && !s.flying && !s.sculpt_mode && !s.paint_mode &&
        !s.material_paint_mode && s.authoring == AuthoringMode::None && !placing(s) && s.drag_axis < 0 &&
        s.gizmo_mode != MapGizmoMode::Rotate)
        resize_hot = brush_resize::viewport(s, cursor_ray(), hovered && !handle_hit, draw, origin, size);
    handle_hit |= resize_hot;
    auth_part.reset();
    if (s.transformable_selection != s.editor.selection_revision() || s.transformable_revision != s.editor.revision())
    {
        s.transformable_selection = s.editor.selection_revision();
        s.transformable_revision = s.editor.revision();
        // Brushes, meshes, groups and whole entities all scale (transform_selected_geometry reports what the
        // format cannot size); only an empty selection has nothing to transform.
        s.transformable_cache = !s.editor.selection().empty();
    }
    bool transformable = s.transformable_cache;
    if (s.drag_axis < 0)
    {
        s.gizmo_scale_all = false;
        s.gizmo_scale_lock = -1;
    }
    if (s.drag_axis >= 0 && s.drag_axis < 3 && !s.gizmo_transform_drag &&
        (io.AppFocusLost || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || s.move_revision != s.editor.revision() ||
         s.move_selection != s.editor.selection()))
    {
        clear_direct_move(s);
        s.status = "Move canceled.";
    }
    if (s.gizmo_transform_drag && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        s.gizmo_transform_drag = false;
        s.gizmo_preview = {};
        s.drag_axis = -1;
        s.status = "Transform canceled.";
    }
    vp_part.emplace("vp:gizmo");
    if (!draft_handles && !s.face_mode && s.edit_ops.mode == ElementMode::Object && !s.edit_ops.clip &&
        !s.edit_ops.overlays_hidden && s.geometry().selected && !s.flying && !s.sculpt_mode && !s.paint_mode &&
        s.authoring == AuthoringMode::None && s.gizmo_mode != MapGizmoMode::Select)
    {
        const bool numerical = s.gizmo_mode == MapGizmoMode::Rotate || s.gizmo_mode == MapGizmoMode::Scale;
        Vec3 center = (s.geometry().low + s.geometry().high) * .5 + s.drag;
        ImVec2 base;
        const bool rotate = s.gizmo_mode == MapGizmoMode::Rotate;
        if ((rotate || !numerical || transformable) && project(s.camera, center, origin, size, base))
        {
            const Vec3 axes[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
            const auto sphere = rotate ? rotate_sphere_gizmo(s.camera, center, origin, size, draw, io.MousePos,
                                                             hovered && s.drag_axis < 0,
                                                             s.gizmo_transform_drag ? s.drag_axis : -1)
                                       : RotateSphereGizmo{};
            const auto arrows =
                rotate ? GizmoMove{}
                       : draw_move_handles(rebuild_gizmo_view(s.camera, origin, size), center, draw, io.MousePos, hovered && !resize_hot,
                                           s.gizmo_scale_all ? 6 : s.drag_axis,
                                           {.square_tips = s.gizmo_mode == MapGizmoMode::Scale,
                                            .uniform_handle = s.gizmo_mode == MapGizmoMode::Scale});
            // Centre handle (Scale): the default drag scales every axis about the pivot, keeping proportions;
            // the modal axis keys lock it to one axis while it runs, pressing the same key again unlocks it.
            if (s.gizmo_mode == MapGizmoMode::Scale)
            {
                const bool hit = arrows.hot == 6;
                handle_hit |= hit;
                if (hit && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && s.drag_axis < 0)
                {
                    float arm = 0;
                    for (int a = 0; a < 3; ++a)
                        if (arrows.shown[a])
                            arm = std::max(arm, std::hypot(arrows.ends[a].x - base.x, arrows.ends[a].y - base.y));
                    s.drag_axis = 0;
                    s.gizmo_scale_all = true;
                    s.gizmo_scale_lock = -1;
                    s.drag_start = io.MousePos;
                    s.drag_pixels = std::max(arm, 1.f);
                    s.gizmo_transform_drag = true;
                    s.gizmo_preview = {};
                    s.gizmo_preview.pivot = center;
                    s.gizmo_preview.active = true;
                }
                if (s.gizmo_scale_all && s.drag_axis == 0 && ImGui::IsMouseDown(ImGuiMouseButton_Left))
                {
                    map_shortcuts_set_modal(true);
                    for (int a = 0; a < 3; ++a)
                        if (shortcut_pressed(a == 0 ? "modal.axis_x" : a == 1 ? "modal.axis_y" : "modal.axis_z"))
                            s.gizmo_scale_lock = s.gizmo_scale_lock == a ? -1 : a;
                    map_shortcuts_set_modal(false);
                    // Right or up grows, left or down shrinks: one gizmo arm on screen doubles the size.
                    double factor = std::clamp(
                        1 + double((io.MousePos.x - s.drag_start.x) - (io.MousePos.y - s.drag_start.y)) / s.drag_pixels,
                        .001, 1000.);
                    if (shortcut_held("gizmo.snap"))
                        factor = std::max(.001, std::round(factor * 10) / 10);
                    s.gizmo_preview.scale = s.gizmo_scale_lock < 0
                                                ? Vec3{factor, factor, factor}
                                                : Vec3{1, 1, 1} + axes[s.gizmo_scale_lock] * (factor - 1);
                }
            }
            for (int a = 0; a < 3; ++a)
            {
                bool hit = false;
                ImVec2 end{};
                if (rotate)
                {
                    hit = sphere.hot == a;
                    end = {base.x + sphere.tangent.x, base.y + sphere.tangent.y};
                }
                else if (arrows.shown[a])
                {
                    end = arrows.ends[a];
                    hit = arrows.hot == a;
                }
                handle_hit |= hit;
                if (hit && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && s.drag_axis < 0)
                {
                    s.drag_axis = a;
                    s.drag_start = io.MousePos;
                    s.drag_direction = {end.x - base.x, end.y - base.y};
                    s.drag_pixels = rotate ? sphere.radius_px : float(arrows.extent);
                    if (!numerical)
                        prepare_move_snap(s);
                    if (numerical)
                    {
                        s.gizmo_transform_drag = true;
                        s.gizmo_preview = {};
                        s.gizmo_preview.pivot = center;
                        s.gizmo_preview.active = true;
                        s.gizmo_total_angle = 0;
                        s.gizmo_last_angle = std::atan2(io.MousePos.y - base.y, io.MousePos.x - base.x);
                    }
                }
                if (s.drag_axis == a && !s.gizmo_scale_all && ImGui::IsMouseDown(ImGuiMouseButton_Left))
                {
                    if (rotate)
                    {
                        // Drag along the ring tangent grabbed on the sphere: one sphere radius on screen = one radian.
                        double degrees = ((io.MousePos.x - s.drag_start.x) * s.drag_direction.x +
                                          (io.MousePos.y - s.drag_start.y) * s.drag_direction.y) /
                                         std::max(1.f, s.drag_pixels) * 57.29577951308232;
                        if (const double step = s.effects.rotate_snap_degrees; step > 0 && shortcut_held("gizmo.snap"))
                            degrees = std::round(degrees / step) * step;
                        s.gizmo_preview.rotation = axes[a] * degrees;
                    }
                    else
                    {
                        float dx = s.drag_direction.x, dy = s.drag_direction.y, den = dx * dx + dy * dy;
                        if (den > 4)
                        {
                            double units =
                                ((io.MousePos.x - s.drag_start.x) * dx + (io.MousePos.y - s.drag_start.y) * dy) / den *
                                s.drag_pixels;
                            if (s.gizmo_mode == MapGizmoMode::Scale)
                            {
                                double factor = std::clamp(1 + units / s.drag_pixels, .001, 1000.);
                                if (shortcut_held("gizmo.snap"))
                                    factor = std::max(.001, std::round(factor * 10) / 10);
                                s.gizmo_preview.scale = shortcut_held("gizmo.uniform")
                                                            ? Vec3{factor, factor, factor}
                                                            : Vec3{1, 1, 1} + axes[a] * (factor - 1);
                            }
                            else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 4.f))
                            {
                                auto options = drag_snap_options(s);
                                options.axes = {false, false, false};
                                options.axes[a] = true;
                                std::string error;
                                Vec3 snapped;
                                if (!snap_drag(s, axes[a] * units, options, snapped, error))
                                    s.status = error;
                                else
                                {
                                    const Vec3 line[] = {normalized(axes[a])};
                                    s.drag = solid_drag(s, snapped, line);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    vp_part.emplace("vp:click");
    if (s.drag_axis >= 0 && s.drag_axis < 3 && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
    {
        if (!ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left))
        {
            // Clicked, not dragged: the handle waits for a typed value.
            const auto op = gizmo_op(s.gizmo_mode);
            const int axis = s.gizmo_scale_all ? s.gizmo_scale_lock : s.drag_axis;
            s.gizmo_preview = {};
            s.gizmo_transform_drag = false;
            arm_handle(s, op, axis);
        }
        else if (s.gizmo_transform_drag)
        {
            GeometryTransformOptions options;
            options.pivot = s.gizmo_preview.pivot;
            options.rotation_degrees = s.gizmo_preview.rotation;
            options.scale = s.gizmo_preview.scale;
            GeometryTransformStats stats;
            std::string error;
            if (redo_box::transform(s, options, stats, error))
            {
                changed(s);
                s.status = transform_summary(stats);
            }
            else if (!error.empty())
                s.status = error;
            s.gizmo_preview = {};
            s.gizmo_transform_drag = false;
        }
        else if (length(s.drag) > 1e-10 && redo_box::move(s, s.drag))
            changed(s);
        clear_direct_move(s);
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        s.viewport_click_route |= (hovered ? 64u : 0u) | (handle_hit ? 128u : 0u);
    if (hovered && annotation_ui.hovered && !handle_hit && s.drag_axis < 0 &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        click_note(s, annotation_ui.hovered);
        focus_prop_tab(s, PropTab::Notes);
    }
    else if (hovered && !s.face_mode && !s.sculpt_mode && !s.paint_mode && !s.material_paint_mode &&
             s.authoring == AuthoringMode::None && !s.flying && s.drag_axis < 0 && !handle_hit &&
             s.trigger_drag_axis < 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        s.viewport_click_route |= 256u;
        auto picked = pick();
        const bool range = shortcut_held("select.range"), toggle = select_additive();
        if (!picked.id && !toggle)
            clear_selected_notes(s);
        const auto to_group = [&](PickResult &p) { pick_group(s, p); };
        to_group(picked);
        // A repeat click on the selected object steps to the one behind it: at once, or on release when the press
        // could still become a drag of the current one.
        ObjectId next{};
        if (!toggle && picked.id && click_repeats(s, io.MousePos) && move_selected(s, s.click_cycle.id))
        {
            auto hits = pick_every();
            for (auto &h : hits)
                to_group(h);
            distinct_picks(hits, false);
            if (const auto at = find_pick(hits, s.click_cycle, false); hits.size() > 1 && at < hits.size())
            {
                picked = hits[at];
                next = hits[(at + 1) % hits.size()].id;
            }
        }
        auto hit = picked.id;
        const auto notes = toggle ? selected_notes(s) : std::vector<std::uint64_t>{};
        if (hit && range)
            select_line(s, hit, shortcut_held("select.toggle"));
        else if (next)
        {
            if ((s.gizmo_mode == MapGizmoMode::Select || s.gizmo_mode == MapGizmoMode::Move) &&
                begin_direct_move(s, picked, io.MousePos, origin, size))
            {
                s.move_toggle_on_click = false;
                s.move_cycle_next = next;
            }
            else
            {
                s.editor.select(next, false);
                selection_changed(s);
                picked.id = next;
            }
            remember_click(s, io.MousePos, picked);
        }
        else if (hit)
        {
            bool was_selected = move_selected(s, hit);
            if (was_selected && select_additive())
            {
                toggle_move_selection(s, hit);
            }
            else
            {
                if (!was_selected)
                    s.editor.select(hit, select_additive());
                selection_changed(s);
                if ((s.gizmo_mode == MapGizmoMode::Select || s.gizmo_mode == MapGizmoMode::Move) &&
                    !select_additive())
                {
                    s.move_toggle_on_click = was_selected;
                    if (!begin_direct_move(s, picked, io.MousePos, origin, size) && was_selected)
                    {
                        auto why = s.status;
                        toggle_move_selection(s, hit);
                        s.status += " " + why;
                    }
                }
            }
            if (!toggle)
                remember_click(s, io.MousePos, picked);
            else
                select_notes(s, notes); // objects added or removed next to selected notes keep them
        }
        else if (s.authoring == AuthoringMode::None)
        {
            begin_marquee(s, io.MousePos, origin, size, select_additive(), false);
        }
        else if (!select_additive())
        {
            s.editor.clear_selection();
            selection_changed(s);
        }
    }
    if (s.material_paint_mode)
        material_paint_viewport(s, hovered, pick(), cursor_ray(), draw, origin, size);
    vp_part.emplace("vp:tools");
    direct_move_viewport(s, cursor_ray(), draw, origin, size);
    marquee_viewport(s, draw, origin, size);
    if (hovered && !io.WantTextInput && !s.flying && !fly_held && !owns_turn_keys(s))
    {
        if (shortcut_pressed("edit.group"))
            group_selection(s);
        if (shortcut_pressed("edit.ungroup"))
            ungroup_selection(s);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            const bool mode_active = escape_mode_active;
            activate_authoring(s, AuthoringMode::None);
            if (!mode_active && escape_idle && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
                (!s.editor.selection().empty() || s.selected_face || !selected_notes(s).empty()))
            {
                clear_selected_notes(s);
                s.editor.clear_selection();
                s.selected_face.reset();
                selection_changed(s);
                s.status = "Selection cleared.";
            }
        }
        if (s.drag_axis < 0 && shortcut_pressed("view.focus"))
        {
            focus(s);
            RSR_TUT_EVENT("rebuild.editor.framed");
        }
        if (s.drag_axis < 0 && shortcut_pressed("view.frame_all"))
        {
            frame_all(s);
            RSR_TUT_EVENT("rebuild.editor.framed_all");
        }
        if (s.drag_axis < 0 && shortcut_pressed("edit.delete"))
        {
            delete_selection(s);
        }
        if (s.drag_axis < 0 && shortcut_pressed("edit.undo"))
        {
            finish_material_stroke(s);
            s.editor.undo();
            changed(s);
        }
        if (s.drag_axis < 0 && shortcut_pressed("edit.redo"))
        {
            finish_material_stroke(s);
            s.editor.redo();
            changed(s);
        }
    }
    context_menu(s, context_tap && !annotation_context_open(s) ? std::optional<PickResult>(pick()) : std::nullopt);
    annotation_context_menu(s);
    // Last, after every tool frame chose its cursor: the active tool's pointer over the bare viewport.
    tool_pointer(s, hovered && !fly_held && !s.flying && !handle_hit && s.drag_axis < 0);
    draw_viewport_hints(s, ImRect{origin, {origin.x + size.x, origin.y + size.y}});
    draw->PopClipRect();
}
#include "map_editor_dock.inl"

} // namespace map_editor_detail

} // namespace rsr

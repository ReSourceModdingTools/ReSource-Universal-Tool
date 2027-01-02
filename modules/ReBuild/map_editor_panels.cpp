#include "foundation/dialogs.hpp"
#include "foundation/map_parallel.hpp"
#include "map_editor_internal.hpp"
#include "map_cheat_sheet.hpp"
#include "map_script_outliner.hpp"
#include <future>
#include <set>

namespace rsr
{

namespace map_editor_detail
{
 // map_editor_placement.inl
#include "map_editor_studio_controls.inl"

#include "map_editor_toolbar.inl"


bool contains_text(const std::string &text, const std::string &filter)
{
    if (filter.empty())
        return true;
    auto lower = [](unsigned char c) {
        return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : char(c);
    };
    return std::search(text.begin(), text.end(), filter.begin(), filter.end(),
                       [&](unsigned char a, unsigned char b) { return lower(a) == lower(b); }) != text.end();
}
void pane_header(const char *label)
{
    ui::push_font_title();
    ImGui::TextWrapped("%s", label);
    ui::pop_font();
}
#include "map_editor_outliner.inl"

#include "map_editor_inspector_notes.inl"

#include "rb_entity_editor_s3.inl"
#include "map_editor_cheat_sheet.inl"

#include "map_entity_io_panel.inl"

#include "map_editor_inspector.inl"

#include "map_color_grade_ui.inl"
#include "map_environment_entities.inl"

#include "map_editor_prop_placement.inl"

#include "map_spawn_markers.inl"

#include "map_editor_game_presets.inl"

// Cursor placement: the surface (or floor grid) point under the mouse, grid-snapped like moves.
bool cursor_point(const State &s, ImVec2 origin, ImVec2 size, Vec3 &at, Vec3 *surface)
{
    const auto mouse = ImGui::GetIO().MousePos;
    const auto ray =
        normalized(s.camera.forward() + s.camera.right() * ((mouse.x - origin.x - size.x * .5) / (size.y * .8660254)) -
                   s.camera.up() * ((mouse.y - origin.y - size.y * .5) / (size.y * .8660254)));
    const auto hit = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward());
    if (hit.id)
        at = hit.position;
    else if (std::abs(ray.z) > 1e-8 && -s.camera.eye.z / ray.z > 0)
        at = s.camera.eye + ray * (-s.camera.eye.z / ray.z);
    else
        return false;
    if (surface)
        *surface = at;
    if (s.move_grid && s.grid > 0)
    {
        at.x = std::round(at.x / s.grid) * s.grid;
        at.y = std::round(at.y / s.grid) * s.grid;
    }
    return true;
}
#include "map_editor_redo_box.inl" // adjust last operation box: redo_box::offer, move, transform

float segment_distance(ImVec2 p, ImVec2 a, ImVec2 b)
{
    float x = b.x - a.x, y = b.y - a.y, den = x * x + y * y,
          t = den > 0 ? std::clamp(((p.x - a.x) * x + (p.y - a.y) * y) / den, 0.f, 1.f) : 0;
    float dx = p.x - a.x - t * x, dy = p.y - a.y - t * y;
    return std::sqrt(dx * dx + dy * dy);
}
void authoring_ring(const Camera &camera, Vec3 center, Vec3 normal, double radius, ImDrawList *draw, ImVec2 origin,
                    ImVec2 size, ImU32 color)
{
    normal = normalized(normal);
    Vec3 u = normalized(cross(std::abs(normal.z) < .9 ? Vec3{0, 0, 1} : Vec3{0, 1, 0}, normal)), v = cross(normal, u);
    ImVec2 previous{};
    bool had = false;
    for (int sample = 0; sample <= 64; ++sample)
    {
        double angle = sample * 6.283185307179586 / 64;
        ImVec2 point;
        bool valid = project(camera, center + (u * cos(angle) + v * sin(angle)) * radius, origin, size, point);
        if (valid && had)
            draw->AddLine(previous, point, color, 2);
        previous = point;
        had = valid;
    }
}
void authoring_ring(const Camera &camera, Vec3 center, Vec3 normal, double radius, ImDrawList *draw, ImVec2 origin,
                    ImVec2 size, ImU32 color, TerrainBrushShape shape)
{
    if (shape != TerrainBrushShape::Square)
    {
        authoring_ring(camera, center, normal, radius, draw, origin, size, color);
        return;
    }
    normal = normalized(normal);
    TerrainPoint t, b;
    terrain_brush_axes({normal.x, normal.y, normal.z}, t, b);
    const Vec3 u{t.x, t.y, t.z}, v{b.x, b.y, b.z};
    const Vec3 corners[] = {center + (u + v) * radius, center + (v - u) * radius, center - (u + v) * radius,
                            center + (u - v) * radius};
    for (int i = 0; i < 4; ++i)
    {
        ImVec2 p, q;
        if (project(camera, corners[i], origin, size, p) && project(camera, corners[(i + 1) % 4], origin, size, q))
            draw->AddLine(p, q, color, 2);
    }
}
#include "map_environment_guides.inl"

std::vector<ScatterSurfaceTriangle> scatter_brush_surfaces(const Geometry &geometry,
                                                           std::span<const TerrainPoint> stroke, double radius)
{
    if (stroke.empty())
        throw std::runtime_error("Scatter stroke has no surface samples");
    Vec3 low{1e300, 1e300, 1e300}, high{-1e300, -1e300, -1e300};
    for (auto sample : stroke)
    {
        low = {std::min(low.x, sample.x - radius), std::min(low.y, sample.y - radius),
               std::min(low.z, sample.z - radius)};
        high = {std::max(high.x, sample.x + radius), std::max(high.y, sample.y + radius),
                std::max(high.z, sample.z + radius)};
    }
    std::vector<ScatterSurfaceTriangle> result;
    auto take = [&](const Triangle &triangle) {
        if (!geometry.surface_ids.contains(triangle.id))
            return;
        result.push_back({triangle.a, triangle.b, triangle.c});
    };
    // Triangles of per-object splices follow the BVH's (tested linearly).
    for (auto i = std::min(geometry.pick_indices.size(), geometry.triangles.size()); i < geometry.triangles.size(); ++i)
    {
        const auto &t = geometry.triangles[i];
        if (std::max({t.a.x, t.b.x, t.c.x}) >= low.x && std::min({t.a.x, t.b.x, t.c.x}) <= high.x &&
            std::max({t.a.y, t.b.y, t.c.y}) >= low.y && std::min({t.a.y, t.b.y, t.c.y}) <= high.y &&
            std::max({t.a.z, t.b.z, t.c.z}) >= low.z && std::min({t.a.z, t.b.z, t.c.z}) <= high.z)
            take(t);
    }
    if (geometry.pick_nodes.empty())
        return result;
    std::vector<std::uint32_t> pending{0};
    while (!pending.empty())
    {
        auto index = pending.back();
        pending.pop_back();
        const auto &node = geometry.pick_nodes[index];
        if (node.high.x < low.x || node.low.x > high.x || node.high.y < low.y || node.low.y > high.y ||
            node.high.z < low.z || node.low.z > high.z)
            continue;
        if (!node.count)
        {
            pending.push_back(node.left);
            pending.push_back(node.right);
            continue;
        }
        for (auto offset = node.begin; offset < node.begin + node.count; ++offset)
            take(geometry.triangles[geometry.pick_indices[offset]]);
    }
    return result;
}
// Publish only new stroke segments, at most 30 times/second. The first stamp
// and final remainder are immediate; the document and GPU cache see each edit.
bool update_live_terrain_paint(State &s, bool force)
{
    if (!s.live_paint_transaction || s.live_paint_processed >= s.authoring_stroke.size())
        return true;
    const double now = ImGui::GetTime();
    if (!force && now - s.live_paint_time < 1. / 30)
        return true;
    std::string error;
    TerrainPaintStats stats;
    ObjectId layer = s.paint_layer;
    auto options = s.live_paint_options;
    if (s.live_paint_stats.stamps >= options.max_stamps || s.live_paint_stats.tested_cells >= options.max_tested_cells)
        error = "Terrain stroke work limit reached; release and start a new stroke.";
    else
    {
        options.max_stamps -= s.live_paint_stats.stamps;
        options.max_tested_cells -= s.live_paint_stats.tested_cells;
        const auto begin = s.live_paint_processed ? s.live_paint_processed - 1 : 0;
        options.continues_stroke = s.live_paint_processed > 0;
        try
        {
            const auto points = std::span<const TerrainPoint>(s.authoring_stroke).subspan(begin);
            std::string refused;
            const bool edited = commit_terrain_paint(s.editor, points, options, s.paint_layer, layer, stats, error,
                                                     &s.material_brush, &refused);
            if (edited || error.empty())
            {
                s.paint_layer = layer;
                s.live_paint_processed = s.authoring_stroke.size();
                s.live_paint_time = now;
                s.live_paint_stats.stamps += stats.stamps;
                s.live_paint_stats.tested_cells += stats.tested_cells;
                s.live_paint_stats.added_cells += stats.added_cells;
                s.live_paint_stats.blocked_cells += stats.blocked_cells;
                s.live_paint_stats.total_cells = stats.total_cells;
                s.stroke_revision = s.editor.revision();
                if (edited)
                    changed(s);
                s.status = "Painting terrain";
                if (!refused.empty())
                    s.status += ". Not painted: " + refused;
                return true;
            }
        }
        catch (const std::exception &e)
        {
            error = e.what();
        }
    }
    s.editor.end_transaction();
    s.live_paint_transaction = false;
    s.authoring_drag = false;
    s.authoring_stroke.clear();
    s.status = "Terrain painting stopped: " + error;
    return false;
}
bool lay_terrain_on_face(State &s, FaceRef face, double cell_size, std::string &error)
{
    FaceSurfaceOptions options;
    options.cell_size = cell_size;
    for (const auto &entity : s.editor.document().entities)
        for (const auto &brush : entity.brushes)
            if (brush.id == face.brush_id && face.face_index < brush.faces.size())
            {
                if (const auto type = entity.property("classname"); type != "worldspawn" && type != "func_group")
                {
                    error = "the brush belongs to a " + type + ", and terrain can't move or switch with it";
                    return false;
                }
                const auto d = material_dimensions(brush.faces[face.face_index].material);
                options.material_width = unsigned(d[0]);
                options.material_height = unsigned(d[1]);
            }
    FaceSurfaceGeometry geometry;
    // add_terrain, not apply_face_surface: it stays inside the open stroke, so 1 undo takes both back.
    return make_face_surface(s.editor.document(), face, options, geometry, error) &&
           s.editor.add_terrain(std::move(geometry.mesh), error);
}
void finish_authoring_stroke(State &s)
{
    if (!s.authoring_drag)
        return;
    if (s.live_paint_transaction)
    {
        if (s.stroke_revision != s.editor.revision())
        {
            s.editor.end_transaction();
            s.live_paint_transaction = false;
            s.authoring_drag = false;
            s.authoring_stroke.clear();
            s.status = "Painting stopped because the map changed";
            return;
        }
        if (!update_live_terrain_paint(s, true))
            return;
        s.editor.end_transaction();
        s.live_paint_transaction = false;
        s.authoring_drag = false;
        redo_box::paint_stroke_end(s, s.authoring_stroke, s.live_paint_options, s.live_paint_faces);
        if (s.authoring_stroke.empty())
            return; // nothing took paint: the status says why
        s.authoring_stroke.clear();
        s.status = "Terrain painted. Undo takes back the whole stroke.";
        return;
    }
    s.authoring_drag = false;
    if (s.authoring_stroke.empty())
        return;
    if (s.stroke_revision != s.editor.revision())
    {
        s.authoring_stroke.clear();
        s.status = "Stroke cancelled because the map changed; paint again on the current document.";
        return;
    }
    std::string error;
    bool committed = false;
    ObjectId id{};
    auto last = s.authoring_stroke.back();
    Vec3 position{last.x, last.y, last.z};
    try
    {
        if (s.authoring == AuthoringMode::TerrainPaint)
        {
            TerrainPaintStats stats;
            redo_box::stroke_begin(s);
            committed =
                commit_terrain_paint(s.editor, s.authoring_stroke, s.terrain_paint, s.paint_layer, id, stats, error,
                                     &s.material_brush);
            if (committed)
            {
                redo_box::paint_stroke_end(s, s.authoring_stroke, s.terrain_paint);
                s.paint_layer = id;
                s.status = "Terrain painted. Undo takes back the whole stroke.";
            }
        }
        else if (s.authoring == AuthoringMode::Decal)
        {
            committed = commit_viewport_decal(s, position, id, error);
            if (committed)
                s.status = "Projected noncollision decal placed.";
        }
        else if (s.authoring == AuthoringMode::Vegetation)
        {
            VegetationScatterResult result;
            committed = redo_box::vegetation(s, s.authoring_stroke, result, error);
            if (committed)
            {
                s.status = "Vegetation stroke placed " + std::to_string(result.placements.size()) +
                           " models. 1 undo removes them all.";
                if (!result.warnings.empty())
                    s.status += " " + result.warnings.front();
            }
        }
        else if (s.authoring == AuthoringMode::Particles)
        {
            committed = redo_box::particle(s, position + s.authoring_normal * .25, id, error);
            if (committed)
                s.status =
                    "Particle emitter placed with the exact chosen effect name; runtime package/appearance remains to "
                    "be validated.";
        }
    }
    catch (const std::exception &exception)
    {
        error = exception.what();
    }
    s.authoring_stroke.clear();
    if (committed)
        changed(s);
    else if (!error.empty())
        s.status = error;
}
void authoring_viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    if (audio_viewport(s, hovered, ray, draw, origin, size))
        return;
    if (zipline_viewport(s, hovered, ray, draw, origin, size))
        return;
    if (path_tools::viewport(s, hovered, ray, draw, origin, size))
        return;
    if (guard_tools::viewport(s, hovered, ray, draw, origin, size))
        return;
    if (gameplay_tools::viewport(s, hovered, ray, draw, origin, size))
        return;
    if (place_ui::light_viewport(s, hovered, ray, draw, origin, size))
        return;
    if (s.authoring == AuthoringMode::None)
        return;
    auto &io = ImGui::GetIO();
    if (s.flying)
    {
        if (s.live_paint_transaction)
            finish_authoring_stroke(s);
        else
        {
            s.authoring_drag = false;
            s.authoring_stroke.clear();
        }
        return;
    }
    if (!io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape))
    {
        activate_authoring(s, AuthoringMode::None);
        return;
    }
    if (s.authoring == AuthoringMode::Water)
    {
        water_viewport(s, hovered, ray, draw, origin, size);
        return;
    }
    if (s.authoring == AuthoringMode::Particles)
    {
        particle_placement(s);
        return;
    }
    if (s.authoring == AuthoringMode::Decal)
    {
        if (const double turn = turn_keys(nullptr, s.surface_typed, hovered); turn != 0)
            s.decal.rotation_degrees = std::remainder(s.decal.rotation_degrees + turn, 360.);
        turn_hint(draw, origin, size, nullptr, s.surface_typed);
        decal_edit::place_viewport(s, hovered, ray, draw, origin, size);
        return;
    }
    if (s.authoring_drag && s.stroke_revision != s.editor.revision())
    {
        if (s.live_paint_transaction)
        {
            s.editor.end_transaction();
            s.live_paint_transaction = false;
        }
        s.authoring_drag = false;
        s.authoring_stroke.clear();
        s.status = "Stroke cancelled because the map changed.";
    }
    const auto &paint = s.live_paint_transaction ? s.live_paint_options : s.terrain_paint;
    PickResult hit;
    bool available = false, on_surface = false;
    std::optional<FaceRef> brush_face; // under the terrain brush: painting turns it into terrain first
    if (s.authoring == AuthoringMode::TerrainPaint)
    {
        // Over existing terrain and brushes the stroke follows that surface, so the blend reaches it at any height
        // (sculpted, raised or refined). Elsewhere it lies on the new-ground plane at the paint height.
        auto surface = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward());
        const auto &terrains = s.editor.document().terrains;
        if (surface.brush_face())
            brush_face = FaceRef{surface.id, surface.face_index};
        if (brush_face || (surface.id && std::any_of(terrains.begin(), terrains.end(), [&](const auto &t) {
                return t.id == surface.id && t.kind == TerrainMeshKind::Surface;
            })))
        {
            hit = surface;
            on_surface = true;
            if (dot(hit.normal, ray) > 0)
                hit.normal = hit.normal * -1;
            available = true;
        }
        else if (std::abs(ray.z) > 1e-8)
        {
            double distance = (paint.height - s.camera.eye.z) / ray.z;
            if (distance > viewport_clip.near_depth && distance < viewport_clip.far_depth)
            {
                hit.position = s.camera.eye + ray * distance;
                hit.normal = {0, 0, 1};
                available = true;
            }
        }
    }
    else if (s.authoring != AuthoringMode::Water)
    {
        hit = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward());
        available = hit.id && s.geometry().surface_ids.contains(hit.id);
        if (dot(hit.normal, ray) > 0)
            hit.normal = hit.normal * -1;
    }
    if (hovered && available)
    {
        auto normal = hit.normal;
        auto center = hit.position + normal * .25;
        ImU32 color = IM_COL32(105, 225, 172, 255);
        double radius = s.authoring == AuthoringMode::TerrainPaint ? paint.radius
                        : s.authoring == AuthoringMode::Vegetation ? s.vegetation.radius
                                                                   : 12;
        if (s.authoring == AuthoringMode::Decal)
        {
            auto axes = decal_axes(normal, s.decal);
            auto right = axes[0], up = axes[1] * -1.;
            std::array<ImVec2, 4> corners;
            bool valid = true;
            for (int index = 0; index < 4; ++index)
            {
                double x = (index == 0 || index == 3) ? -1 : 1, y = index < 2 ? -1 : 1;
                valid &= project(s.camera,
                                 hit.position + normal * s.decal.surface_offset + right * (x * s.decal.width * .5) +
                                     up * (y * s.decal.height * .5),
                                 origin, size, corners[index]);
            }
            if (valid)
            {
                if (auto *image = tool_kit::material_preview(s.decal.material))
                    draw->AddImageQuad(ImTextureRef(reinterpret_cast<ImTextureID>(image)), corners[0], corners[1],
                                       corners[2], corners[3], {0, 1}, {1, 1}, {1, 0}, {0, 0},
                                       IM_COL32(255, 255, 255, 200));
                else
                    draw->AddConvexPolyFilled(corners.data(), 4, IM_COL32(100, 190, 255, 36));
                draw->AddPolyline(corners.data(), 4, IM_COL32(113, 200, 255, 255), ImDrawFlags_Closed, 2);
            }
        }
        else if (s.authoring == AuthoringMode::TerrainPaint)
            // Terrain paint measures on world axes (XY cells, world-axis blend footprint): a square is drawn on them.
            authoring_ring(s.camera, center,
                           s.terrain_brush_shape == TerrainBrushShape::Square ? Vec3{0, 0, 1} : normal, radius, draw,
                           origin, size, color, s.terrain_brush_shape);
        else
            authoring_ring(s.camera, center, normal, radius, draw, origin, size, color);
        if (s.authoring == AuthoringMode::Particles && !s.particle.effect_name.empty())
        {
            ImVec2 at;
            if (project(s.camera, center, origin, size, at))
            {
                const float edge = tool_kit::tile_edge() * 1.5f;
                auto tile = map_particle_tile(tool_kit::panel_device(), s.particle.effect_name, unsigned(edge),
                                              unsigned(edge), true);
                ImTextureRef ghost(reinterpret_cast<ImTextureID>(tile.image));
                bool visible = tile.image != nullptr;
                if (!visible) // its packages are being loaded
                {
                    const auto picture = tool_kit::effect_picture(s.particle.effect_name, edge);
                    visible = picture.thumb.ready;
                    ghost = picture.thumb.texture;
                }
                if (visible)
                    draw->AddImage(ghost,
                                   {at.x - edge * .5f, at.y - edge}, {at.x + edge * .5f, at.y}, {0, 0}, {1, 1},
                                   IM_COL32(255, 255, 255, 190));
            }
        }
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && s.authoring == AuthoringMode::TerrainPaint &&
            s.terrain_paint.material.empty())
            s.status = "Choose the material to paint with in the Terrain paint settings first.";
        else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            s.authoring_drag = true;
            s.authoring_stroke.clear();
            s.stroke_revision = s.editor.revision();
            if (s.authoring == AuthoringMode::TerrainPaint)
            {
                s.terrain_paint.shape = s.terrain_brush_shape;
                redo_box::stroke_begin(s);
                s.editor.begin_transaction();
                s.live_paint_transaction = true;
                s.live_paint_options = s.terrain_paint;
                // A stroke that starts on a brush, or out of reach of the new-ground height, paints what it runs over.
                s.live_paint_options.surfaces_only =
                    brush_face || (on_surface && std::abs(hit.position.z - s.terrain_paint.height) >=
                                                     s.terrain_paint.radius);
                s.live_paint_faces.clear();
                if (s.rendered_revision == s.editor.revision())
                    s.fresh_terrain_faces.clear();
                s.live_paint_stats = {};
                s.live_paint_processed = 0;
                s.live_paint_time = -1e30;
            }
        }
        if (s.authoring_drag &&
            (ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseReleased(ImGuiMouseButton_Left)))
        {
            s.authoring_normal = normal;
            TerrainPoint point{hit.position.x, hit.position.y, hit.position.z};
            if (s.authoring == AuthoringMode::Decal || s.authoring == AuthoringMode::Particles)
            {
                s.authoring_stroke.assign(1, point);
            }
            else
            {
                double step = s.authoring == AuthoringMode::TerrainPaint
                                  ? std::max(paint.cell_size * .5, paint.radius * .15)
                                  : std::max(.25, s.vegetation.radius * .5);
                bool add = s.authoring_stroke.empty();
                if (!add)
                {
                    const auto &previous = s.authoring_stroke.back();
                    add = length(hit.position - Vec3{previous.x, previous.y, previous.z}) >= step;
                    // Held still, terrain paint keeps blending at the live publish rate (one dab per
                    // 1/30 s), like the sculpt and material brushes; a click alone is one dab.
                    add = add || (s.live_paint_transaction && ImGui::GetTime() - s.live_paint_time >= 1. / 30);
                }
                // The picture under the cursor may still show the brush right after its face became terrain.
                if (add && brush_face && s.live_paint_transaction &&
                    std::none_of(s.fresh_terrain_faces.begin(), s.fresh_terrain_faces.end(), [&](const FaceRef &face) {
                        return face.brush_id == brush_face->brush_id && face.face_index == brush_face->face_index;
                    }))
                {
                    std::string error;
                    if (lay_terrain_on_face(s, *brush_face, paint.cell_size, error))
                    {
                        s.live_paint_faces.push_back(*brush_face);
                        s.fresh_terrain_faces.push_back(*brush_face);
                        s.stroke_revision = s.editor.revision();
                        changed(s);
                    }
                    else
                    {
                        s.status = "This face can't become terrain: " + error;
                        add = false;
                    }
                }
                if (add)
                    s.authoring_stroke.push_back(point);
            }
        }
    }
    if (s.live_paint_transaction && s.authoring_drag && !s.authoring_stroke.empty())
        update_live_terrain_paint(s, ImGui::IsMouseReleased(ImGuiMouseButton_Left));
    if (s.authoring_drag && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
        finish_authoring_stroke(s);
}
bool terrain_radius_shortcut(State &s)
{
    auto &io = ImGui::GetIO();
    if (io.WantTextInput || s.flying || s.terrain_stroke || s.live_paint_transaction)
        return false;
    const bool smaller = shortcut_pressed("terrain.smaller", true), larger = shortcut_pressed("terrain.larger", true);
    if (smaller == larger ||
        (!s.sculpt_mode && s.authoring != AuthoringMode::TerrainPaint && s.authoring != AuthoringMode::Vegetation))
        return false;
    const double factor = larger ? 1.25 : .8;
    if (s.authoring == AuthoringMode::Vegetation && !s.sculpt_mode)
    {
        s.vegetation.radius = std::clamp(s.vegetation.radius * factor, 1., tool_extent(s) * .5);
        s.status = "Brush radius: " + std::to_string(int(std::round(s.vegetation.radius))) + " units";
        return true;
    }
    if (s.sculpt_mode)
        s.sculpt_radius = static_cast<float>(std::clamp(s.sculpt_radius * factor, 1., tool_extent(s) * .5));
    else
        s.terrain_paint.radius = std::clamp(s.terrain_paint.radius * factor, 1., s.terrain_paint.cell_size * 32);
    s.status = "Terrain brush radius: " +
               std::to_string(int(std::round(s.sculpt_mode ? s.sculpt_radius : s.terrain_paint.radius))) + " units";
    return true;
}
void update_sculpt_stroke(State &s, bool hovered, const PickResult &target)
{
    auto &io = ImGui::GetIO();
    const double now = ImGui::GetTime();
    if (s.terrain_pick_height && !io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape))
    {
        s.terrain_pick_height = false;
        s.status = "Terrain height sampling cancelled.";
        return;
    }
    if (s.terrain_stroke && (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || s.flying || !s.sculpt_mode ||
                             (!io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape))))
    {
        finish_terrain_stroke(s);
        return;
    }
    if (s.terrain_stroke && s.terrain_stroke_revision != s.editor.revision())
    {
        finish_terrain_stroke(s);
        s.status = "Terrain stroke ended because the map changed.";
        return;
    }
    const bool terrain_hit =
        hovered && s.sculpt_mode && !s.flying && !io.WantTextInput &&
        std::any_of(s.editor.document().terrains.begin(), s.editor.document().terrains.end(),
                    [&](const auto &t) { return t.id == target.id && t.kind == TerrainMeshKind::Surface; });
    if (!terrain_hit || (s.terrain_stroke && target.id != s.terrain_stroke_id))
    {
        // Time outside the original surface never accumulates into a later stamp.
        s.terrain_brush_time = now;
        s.terrain_anchor_valid = false;
        return;
    }
    if (s.terrain_pick_height)
    {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            if (s.terrain_brush_mode == TerrainBrushMode::Terrace)
                s.terrain_terrace_offset = static_cast<float>(
                    s.terrain_surface_normal ? dot(target.position, normalized(target.normal)) : target.position.z);
            else
            {
                s.terrain_flatten_height = static_cast<float>(
                    s.terrain_surface_normal ? dot(target.position, normalized(target.normal)) : target.position.z);
                s.terrain_sample_height = false;
            }
            s.terrain_pick_height = false;
            s.status = "Terrain height sampled: " + std::to_string(target.position.z) + " units. No geometry changed.";
        }
        return;
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        s.editor.select(target.id);
        redo_box::stroke_begin(s);
        s.editor.begin_transaction();
        s.terrain_stroke = true;
        s.terrain_stroke_id = target.id;
        s.terrain_stroke_revision = s.editor.revision();
        s.terrain_brush_time = now - 1. / 30;
        TerrainBrushOptions options;
        options.mode = s.terrain_brush_mode;
        options.radius = s.sculpt_radius;
        options.strength = s.sculpt_strength;
        options.hardness = s.terrain_hardness;
        options.target_height = s.terrain_sample_height ? target.position.z : s.terrain_flatten_height;
        options.talus_degrees = s.terrain_talus;
        options.inverse = shortcut_held("brush.invert") || ImGui::GetIO().KeyCtrl;
        options.displacement_direction = s.terrain_surface_normal
                                             ? TerrainPoint{target.normal.x, target.normal.y, target.normal.z}
                                             : TerrainPoint{0, 0, 1};
        options.projected_direction_plane = s.terrain_surface_normal;
        if (s.terrain_surface_normal && s.terrain_sample_height)
            options.target_height = dot(target.position, normalized(target.normal));
        options.projected_xy = !s.terrain_surface_normal && s.terrain_projected_xy;
        options.preserve_boundary = s.terrain_preserve_boundary;
        options.falloff = s.terrain_falloff;
        options.shape = s.terrain_brush_shape;
        options.noise_scale = s.terrain_noise_scale;
        options.noise_octaves = static_cast<unsigned>(s.terrain_noise_octaves);
        options.noise_seed = s.terrain_noise_seed;
        options.terrace_step = s.terrain_terrace_step;
        options.terrace_offset = s.terrain_terrace_offset;
        s.live_sculpt_options = options;
        s.terrain_anchor_valid = false;
        s.terrain_stroke_stamps = 0;
    }
    if (!s.terrain_stroke)
        return;
    const double elapsed = now - s.terrain_brush_time;
    if (elapsed + 1e-9 < 1. / 30)
        return;
    // Spatial interpolation shares one bounded time slice; adding samples
    // never multiplies strength. Long jumps are discarded, not queued for catch-up.
    auto options = s.live_sculpt_options;
    const double seconds = std::clamp(elapsed, 0., .05);
    s.terrain_brush_time = now;
    Vec3 start = s.terrain_anchor_valid ? s.terrain_anchor : target.position;
    auto delta = target.position - start;
    if (options.projected_xy)
        delta.z = 0;
    else if (options.projected_direction_plane)
    {
        Vec3 normal{options.displacement_direction.x, options.displacement_direction.y,
                    options.displacement_direction.z};
        normal = normalized(normal);
        delta = delta - normal * dot(delta, normal);
    }
    const double distance = length(delta), spacing = std::max(.25, options.radius * .25);
    const double requested = std::max(1., std::ceil(distance / spacing));
    const bool long_jump = requested > 16;
    const auto samples = long_jump ? 1u : static_cast<unsigned>(requested);
    if (long_jump)
        start = target.position;
    bool edited = false;
    std::string error;
    for (unsigned sample = 0; sample < samples; ++sample)
    {
        const double fraction = samples == 1 ? 1. : (double(sample) + .5) / samples;
        const auto center = start + (target.position - start) * fraction;
        options.center = {center.x, center.y, center.z};
        options.seconds = seconds / samples;
        ++s.terrain_stroke_stamps;
        if (layout_rt.symmetry && std::abs(center.x) > .001)
        {
            auto reflected = options;
            reflected.center.x = -center.x;
            if (redo_box::sculpt_dab(s, target.id, reflected, error))
            {
                s.terrain_stroke_revision = s.editor.revision();
                edited = true;
            }
            else if (!error.empty())
            {
                finish_terrain_stroke(s);
                if (edited)
                    changed(s);
                s.status = error;
                return;
            }
        }
        if (redo_box::sculpt_dab(s, target.id, options, error))
        {
            s.terrain_stroke_revision = s.editor.revision();
            edited = true;
        }
        else if (!error.empty())
        {
            finish_terrain_stroke(s);
            if (edited)
                changed(s);
            s.status = "Terrain stroke stopped: " + error;
            return;
        }
    }
    s.terrain_anchor = target.position;
    s.terrain_anchor_valid = true;
    if (edited)
        changed(s);
    s.status = long_jump ? "Skipped a long cursor jump; slow down or increase brush radius. No catch-up is queued."
                         : "Terrain brush stroke in progress";
}
void draw_trigger_draft_preview(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    if (s.active_right_tab != 8 || !s.trigger_preview)
        return;
    std::string error;
    const auto &draft = s.trigger_designer.draft;
    if (!validate_trigger_draft(draft, error))
        return;
    std::array<ImVec2, 8> screen;
    std::array<bool, 8> visible{};
    for (unsigned index = 0; index < 8; ++index)
    {
        Vec3 p{index & 1 ? draft.maximum.x : draft.minimum.x, index & 2 ? draft.maximum.y : draft.minimum.y,
               index & 4 ? draft.maximum.z : draft.minimum.z};
        visible[index] = project(s.camera, p, origin, size, screen[index]);
    }
    const auto color = IM_COL32(255, 176, 77, 230);
    for (unsigned index = 0; index < 8; ++index)
        for (unsigned axis = 1; axis <= 4; axis <<= 1)
            if (!(index & axis) && visible[index] && visible[index | axis])
                draw->AddLine(screen[index], screen[index | axis], color, 2);
    ImVec2 label;
    if (project(s.camera, (draft.minimum + draft.maximum) * .5, origin, size, label))
        draw->AddText(label, color, "Trigger preview - click Add trigger to map");
}
bool trigger_draft_move(State &s, int axis, double units)
{
    if (axis < 0 || axis > 2 || !std::isfinite(units))
        return false;
    Vec3 delta{};
    if (axis == 0)
        delta.x = units;
    if (axis == 1)
        delta.y = units;
    if (axis == 2)
        delta.z = units;
    auto low = s.trigger_drag_min + delta, high = s.trigger_drag_max + delta;
    for (auto value : {low.x, low.y, low.z, high.x, high.y, high.z})
        if (!std::isfinite(value))
            return false;
    auto &draft = s.trigger_designer.draft;
    if (draft.minimum.x == low.x && draft.minimum.y == low.y && draft.minimum.z == low.z && draft.maximum.x == high.x &&
        draft.maximum.y == high.y && draft.maximum.z == high.z)
        return false;
    draft.minimum = low;
    draft.maximum = high;
    s.trigger_designer.dirty = true;
    return true;
}
bool trigger_draft_handles(State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size, bool hovered)
{
    auto &io = ImGui::GetIO();
    bool active = s.active_right_tab == 8 && s.trigger_preview && !s.flying && !s.paint_mode && !s.sculpt_mode &&
                  s.authoring == AuthoringMode::None;
    if (s.trigger_drag_axis >= 0 && (!active || ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
    {
        s.trigger_designer.draft.minimum = s.trigger_drag_min;
        s.trigger_designer.draft.maximum = s.trigger_drag_max;
        s.trigger_designer.dirty = s.trigger_drag_dirty;
        s.trigger_drag_axis = -1;
        return true;
    }
    if (!active)
        return false;
    if (s.trigger_drag_axis >= 0 && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        s.trigger_drag_axis = -1;
        s.status = "Trigger preview moved. Click Add trigger to map when ready.";
        return true;
    }
    for (auto p : {s.trigger_designer.draft.minimum, s.trigger_designer.draft.maximum})
        for (auto v : {p.x, p.y, p.z})
            if (!std::isfinite(v))
                return false;
    auto center = (s.trigger_designer.draft.minimum + s.trigger_designer.draft.maximum) * .5;
    ImVec2 base;
    if (!project(s.camera, center, origin, size, base))
        return false;
    const double extent = std::max(32., dot(center - s.camera.eye, s.camera.forward()) * gizmo_depth_share);
    const Vec3 axes[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const auto &colors = axis_colors;
    const char *labels[] = {"X", "Y", "Z"};
    bool hit_any = s.trigger_drag_axis >= 0;
    for (int axis = 0; axis < 3; ++axis)
    {
        ImVec2 end;
        if (!project(s.camera, center + axes[axis] * extent, origin, size, end))
            continue;
        float dx = end.x - base.x, dy = end.y - base.y, span = std::sqrt(dx * dx + dy * dy);
        if (span < 2)
            continue;
        draw->AddLine(base, end, colors[axis], s.trigger_drag_axis == axis ? 5.f : 3.f);
        float ux = dx / span, uy = dy / span;
        draw->AddTriangleFilled(end, {end.x - ux * 12 - uy * 5, end.y - uy * 12 + ux * 5},
                                {end.x - ux * 12 + uy * 5, end.y - uy * 12 - ux * 5}, colors[axis]);
        draw->AddText({end.x + 7, end.y - 8}, colors[axis], labels[axis]);
        bool hit =
            hovered && segment_distance(io.MousePos, base, end) < 9 && segment_distance(io.MousePos, base, base) > 12;
        hit_any |= hit;
        if (hit && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && s.trigger_drag_axis < 0)
        {
            s.trigger_drag_axis = axis;
            s.trigger_drag_mouse = io.MousePos;
            s.trigger_drag_direction = {dx, dy};
            s.trigger_drag_extent = extent;
            s.trigger_drag_min = s.trigger_designer.draft.minimum;
            s.trigger_drag_max = s.trigger_designer.draft.maximum;
            s.trigger_drag_dirty = s.trigger_designer.dirty;
        }
    }
    if (s.trigger_drag_axis >= 0)
    {
        float dx = s.trigger_drag_direction.x, dy = s.trigger_drag_direction.y, den = dx * dx + dy * dy;
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && den > 4)
        {
            double units =
                ((io.MousePos.x - s.trigger_drag_mouse.x) * dx + (io.MousePos.y - s.trigger_drag_mouse.y) * dy) / den *
                s.trigger_drag_extent;
            units = std::round(units / s.grid) * s.grid;
            if (trigger_draft_move(s, s.trigger_drag_axis, units))
                s.status = "Moving trigger draft. Release to finish; Esc cancels.";
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            s.trigger_drag_axis = -1;
            s.status = "Trigger preview moved. Click Add trigger to map when ready.";
        }
    }
    return hit_any;
}
// Box selection uses projected, clipped object bounds once at gesture start.
// It intentionally selects through depth, like an editor's x-ray marquee.
bool gesture_view_changed(const State &s, ImVec2 origin, ImVec2 size)
{
    return length(s.camera.eye - s.gesture_camera.eye) > 1e-8 ||
           length(s.camera.forward() - s.gesture_camera.forward()) > 1e-8 ||
           (s.gesture_size.x > 0 &&
            (std::abs(origin.x - s.gesture_origin.x) > .1f || std::abs(origin.y - s.gesture_origin.y) > .1f ||
             std::abs(size.x - s.gesture_size.x) > .1f || std::abs(size.y - s.gesture_size.y) > .1f));
}
bool begin_marquee(State &s, ImVec2 mouse, ImVec2 origin, ImVec2 size, bool add, bool)
{
    const auto &bounds = s.geometry().object_bounds;
    const auto &props = s.geometry().props;
    const std::size_t prop_first = bounds.size() >= props.size() ? bounds.size() - props.size() : bounds.size();
    std::vector<MarqueeCandidate> candidates;
    candidates.reserve(bounds.size());
    auto forward = s.camera.forward();
    const double near_depth = viewport_clip.near_depth, far_depth = viewport_clip.far_depth;
    const bool props_hidden = s.effects.hide_props;
    for (std::size_t bound_index = 0; bound_index < bounds.size(); ++bound_index)
    {
        const auto &b = bounds[bound_index];
        if (bound_index >= prop_first)
        {
            const auto &prop = props[bound_index - prop_first];
            if (props_hidden && !prop.selected)
                continue;
            const Vec3 relative{prop.sphere[0] - s.camera.eye.x, prop.sphere[1] - s.camera.eye.y,
                                prop.sphere[2] - s.camera.eye.z};
            const double depth = dot(relative, forward);
            if (depth < near_depth - prop.sphere[3] || depth > far_depth + prop.sphere[3])
                continue;
        }
        std::array<Vec3, 8> corners;
        MarqueeCandidate c;
        c.id = b.id;
        c.left = c.top = 1e30;
        c.right = c.bottom = -1e30;
        bool visible = false;
        auto include = [&](Vec3 p) {
            const auto depth = dot(p - s.camera.eye, forward);
            if (depth < near_depth - 1e-8 || depth > far_depth + 1e-8)
                return;
            ImVec2 screen;
            if (project(s.camera, p, origin, size, screen))
            {
                visible = true;
                c.left = std::min(c.left, double(screen.x));
                c.right = std::max(c.right, double(screen.x));
                c.top = std::min(c.top, double(screen.y));
                c.bottom = std::max(c.bottom, double(screen.y));
            }
        };
        for (unsigned j = 0; j < 8; ++j)
        {
            corners[j] = {j & 1 ? b.maximum.x : b.minimum.x, j & 2 ? b.maximum.y : b.minimum.y,
                          j & 4 ? b.maximum.z : b.minimum.z};
            include(corners[j]);
        }
        // Clip AABB edges against both camera-depth planes. This also handles a
        // huge box crossing the entire depth interval with no surviving corner.
        for (unsigned j = 0; j < 8; ++j)
            for (unsigned axis = 1; axis <= 4; axis <<= 1)
                if (!(j & axis))
                {
                    auto a = corners[j], other = corners[j | axis];
                    double za = dot(a - s.camera.eye, forward), zb = dot(other - s.camera.eye, forward);
                    for (double plane : {near_depth, far_depth})
                        if ((za < plane) != (zb < plane))
                            include(a + (other - a) * ((plane - za) / (zb - za)));
                }
        if (!visible || c.right < origin.x || c.left > origin.x + size.x || c.bottom < origin.y ||
            c.top > origin.y + size.y)
            continue;
        c.left = std::clamp(c.left, double(origin.x), double(origin.x + size.x));
        c.right = std::clamp(c.right, double(origin.x), double(origin.x + size.x));
        c.top = std::clamp(c.top, double(origin.y), double(origin.y + size.y));
        c.bottom = std::clamp(c.bottom, double(origin.y), double(origin.y + size.y));
        candidates.push_back(c);
    }
    s.gesture_camera = s.camera;
    s.gesture_origin = origin;
    s.gesture_size = size;
    s.marquee_candidates = std::move(candidates);
    s.marquee_selection = s.editor.selection();
    s.marquee_revision = s.editor.revision();
    s.marquee_start = mouse;
    s.marquee_add = add;
    s.marquee_started_at = ImGui::GetTime();
    s.marquee_started = false;
    s.marquee_active = true;
    s.drag_axis = 4;
    s.status =
        "Marquee: hold briefly and drag to toggle objects. Selected objects are removed; unselected objects are added. "
        "Esc cancels.";
    return true;
}
void marquee_viewport(State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    if (!s.marquee_active)
        return;
    auto &io = ImGui::GetIO();
    auto finish = [&]() {
        s.marquee_active = false;
        s.marquee_started = false;
        s.drag_axis = -1;
        s.marquee_candidates.clear();
        s.marquee_selection.clear();
    };
    if (io.AppFocusLost || gesture_view_changed(s, origin, size) || s.editor.revision() != s.marquee_revision ||
        s.editor.selection() != s.marquee_selection || s.flying || s.paint_mode || s.sculpt_mode ||
        s.authoring != AuthoringMode::None || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        finish();
        s.status = "Marquee selection canceled.";
        return;
    }
    ImVec2 end{std::clamp(io.MousePos.x, origin.x, origin.x + size.x),
               std::clamp(io.MousePos.y, origin.y, origin.y + size.y)};
    float dx = end.x - s.marquee_start.x, dy = end.y - s.marquee_start.y;
    if (!s.marquee_started && ImGui::GetTime() - s.marquee_started_at >= .12 && dx * dx + dy * dy >= 64)
        s.marquee_started = true;
    const bool dragged = s.marquee_started;
    ImVec2 lo{std::min(end.x, s.marquee_start.x), std::min(end.y, s.marquee_start.y)},
        hi{std::max(end.x, s.marquee_start.x), std::max(end.y, s.marquee_start.y)};
    if (dragged)
    {
        draw->AddRectFilled(lo, hi, IM_COL32(79, 180, 224, 35));
        draw->AddRect(lo, hi, IM_COL32(105, 210, 249, 255), 0, 0, 2);
    }
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        return;
    std::vector<ObjectId> hit;
    std::string error;
    if (dragged && !select_marquee({lo.x, lo.y, hi.x, hi.y}, s.marquee_candidates, hit, error))
    {
        finish();
        s.status = error;
        return;
    }
    std::vector<ObjectId> next;
    if (!dragged)
    {
        if (s.marquee_add)
            next = s.marquee_selection;
    }
    else
    {
        // Membership, expansion and toggling each visit the selected/hit IDs and
        // document hierarchy only a bounded number of times, never entity*selection.
        std::unordered_set<ObjectId> selected_ids(s.marquee_selection.begin(), s.marquee_selection.end()),
            hit_ids(hit.begin(), hit.end()), handled;
        for (const auto &e : s.editor.document().entities)
            if (!e.brushes.empty())
            {
                if (hit_ids.contains(e.id))
                {
                    bool effective_selected = selected_ids.contains(e.id) ||
                                              std::all_of(e.brushes.begin(), e.brushes.end(),
                                                          [&](const auto &b) { return selected_ids.contains(b.id); });
                    selected_ids.erase(e.id);
                    for (const auto &b : e.brushes)
                    {
                        selected_ids.erase(b.id);
                        handled.insert(b.id);
                    }
                    if (!effective_selected)
                        selected_ids.insert(e.id);
                    handled.insert(e.id);
                }
                else if (selected_ids.contains(e.id) &&
                         std::any_of(e.brushes.begin(), e.brushes.end(),
                                     [&](const auto &b) { return hit_ids.contains(b.id); }))
                {
                    // A hit child of a selected parent toggles off without deselecting siblings.
                    selected_ids.erase(e.id);
                    for (const auto &b : e.brushes)
                        selected_ids.insert(b.id);
                }
            }
        for (auto id : hit)
            if (!handled.contains(id))
            {
                if (!selected_ids.erase(id))
                    selected_ids.insert(id);
            }
        next.assign(selected_ids.begin(), selected_ids.end());
        std::sort(next.begin(), next.end());
    }
    finish();
    if (s.editor.select_many(next, error))
    {
        selection_changed(s);
        s.status = "Marquee selected " + std::to_string(next.size()) + " objects.";
    }
    else
        s.status = error;
}
// Drag previews change only a GPU translation. The document is committed once
// on release; stale revisions, changed selection and Escape discard the preview.
void toggle_move_selection(State &s, ObjectId id)
{
    std::unordered_set<ObjectId> next(s.editor.selection().begin(), s.editor.selection().end());
    next.erase(id);
    for (const auto &e : s.editor.document().entities)
    {
        if (e.id == id)
        {
            for (const auto &b : e.brushes)
                next.erase(b.id);
        }
        else if (next.contains(e.id) &&
                 std::any_of(e.brushes.begin(), e.brushes.end(), [&](const auto &b) { return b.id == id; }))
        {
            next.erase(e.id);
            for (const auto &b : e.brushes)
                if (b.id != id)
                    next.insert(b.id);
        }
    }
    std::vector<ObjectId> ids(next.begin(), next.end());
    std::sort(ids.begin(), ids.end());
    std::string error;
    if (s.editor.select_many(ids, error))
    {
        selection_changed(s);
        s.status = "Object deselected.";
    }
    else
        s.status = error;
}
bool move_selected(const State &s, ObjectId id)
{
    if (selected(s, id))
        return true;
    for (const auto &e : s.editor.document().entities)
    {
        if (selected(s, e.id))
            for (const auto &b : e.brushes)
                if (b.id == id)
                    return true;
        if (e.id == id)
            for (const auto &b : e.brushes)
                if (selected(s, b.id))
                    return true;
    }
    return false;
}
void clear_direct_move(State &s)
{
    s.drag = {};
    s.drag_axis = -1;
    s.move_started = false;
    s.move_cycle_next = {};
    s.move_contact_valid = false;
    s.move_targets.clear();
    s.move_excluded.clear();
    s.move_selection.clear();
    s.move_collider.clear();
    s.move_blocked = false;
}
// Where move collision gets its shapes. Editor only: compiled contents and solidity are not read or changed.
// Brush bounds come from the cached viewport geometry (objects not shown compute theirs); a brushless entity is its
// model's oriented bounds once loaded, else the marker box the viewport draws (authored, schema or default size).
MoveSources move_sources(const State &s, bool detached)
{
    // The id index is built on first use: a cached collider that only updates edited entities never needs it.
    struct Index
    {
        std::vector<MoveSnapBounds> own;
        const std::vector<MoveSnapBounds> *list{};
        std::once_flag once;
        std::unordered_map<ObjectId, const MoveSnapBounds *> by_id;
    };
    auto index = std::make_shared<Index>();
    if (detached)
    {
        index->own = s.geometry().object_bounds;
        index->list = &index->own;
    }
    else
        index->list = &s.geometry().object_bounds;
    MoveSources sources;
    sources.brush_bounds = [index](ObjectId id, MoveSnapBounds &out) {
        std::call_once(index->once, [&] {
            index->by_id.reserve(index->list->size());
            for (const auto &b : *index->list)
                index->by_id.emplace(b.id, &b);
        });
        const auto found = index->by_id.find(id);
        if (found == index->by_id.end())
            return false;
        out = *found->second;
        return true;
    };
    // One model lookup per distinct model name (each takes the shared asset lock), not one per entity: a collider
    // reset walks every entity of the map, on several threads at once. Each thread keeps its own lookups for this
    // source set (no lock on a hit); a name the thread has not seen goes through the shared table under its mutex,
    // which also serializes the class-model lookup a first resolve may make.
    struct Models
    {
        std::uint64_t serial;
        std::mutex mutex;
        std::unordered_map<std::string, std::shared_ptr<const ModelPreview>> by_name;
    };
    static std::atomic<std::uint64_t> model_sets{0};
    auto models = std::make_shared<Models>();
    models->serial = ++model_sets;
    sources.entity_shape = [size = s.effects.marker_size, models](const Entity &e, MoveConvex &out) {
        Vec3 o;
        if (!placement::read3(e.property("origin"), o))
            return false;
        std::array<Vec3, 8> corners;
        // Keyed by what names the model: the model key, else class and settings (no model name starts with '\n').
        const auto authored = e.property("model");
        std::string key = !authored.empty() && authored.front() != '*'
                              ? authored
                              : '\n' + e.property("classname") + '\n' + e.property("aisettings");
        thread_local struct
        {
            std::uint64_t serial{};
            std::unordered_map<std::string, const ModelPreview *> by_name;
        } local;
        if (local.serial != models->serial)
        {
            local.serial = models->serial;
            local.by_name.clear();
        }
        auto [seen, fresh] = local.by_name.try_emplace(std::move(key), nullptr);
        if (fresh)
        {
            std::lock_guard lock(models->mutex);
            auto [found, first] = models->by_name.try_emplace(seen->first);
            if (first)
                found->second = placement::entity_model(e);
            seen->second = found->second.get(); // owned by the shared table, which this function keeps alive
        }
        const ModelPreview *model = seen->second;
        if (model)
        {
            const auto frame = placement::model_frame(e);
            for (int i = 0; i < 8; ++i)
                corners[i] = frame({i & 1 ? model->bounds_max[0] : model->bounds_min[0],
                                    i & 2 ? model->bounds_max[1] : model->bounds_min[1],
                                    i & 4 ? model->bounds_max[2] : model->bounds_min[2]});
        }
        else
        {
            thread_local MarkerDefaultsCache cache;
            const auto style = marker_style(cache, e, e.property("classname"), size);
            for (int i = 0; i < 8; ++i)
                corners[i] = o + Vec3{i & 1 ? style.maxs.x : style.mins.x, i & 2 ? style.maxs.y : style.mins.y,
                                      i & 4 ? style.maxs.z : style.mins.z};
        }
        out = move_convex_box(corners);
        return true;
    };
    return sources;
}
std::uint64_t move_sources_key(const State &s)
{
    const auto k = scene_history_key(s);
    std::uint32_t marker = 0;
    std::memcpy(&marker, &s.effects.marker_size, sizeof marker);
    return (k.render_settings * 0x9e3779b97f4a7c15ull) ^ (k.asset_geometry_revision * 0xbf58476d1ce4e5b9ull) ^
           (std::uint64_t(marker) * 0x94d049bb133111ebull);
}
static void adopt_move_universe(State &s, bool wait)
{
    if (!s.move_universe_job.valid() ||
        (!wait && s.move_universe_job.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
        return;
    StallTimer timer{"move-universe:adopt"};
    auto universe = s.move_universe_job.get();
    if (s.move_universe_job_load == s.editor.load_generation() && s.move_universe_job_key == move_sources_key(s))
    {
        s.move_collider.adopt(std::move(universe), s.move_universe_job_load, s.move_universe_job_revision,
                              s.move_universe_job_key);
        // A move that began on the stale universe continues on this one (the document is unchanged until commit).
        if (!s.move_selection.empty() && s.move_solid)
            s.move_collider.reset(s.editor, s.move_selection, s.move_universe_job_key, [&] { return move_sources(s); });
    }
}
// Builds the universe for the current revision on a worker (one at a time, never while streamed models still change
// the sources).
static void start_move_universe(State &s)
{
    if (s.move_universe_job.valid() || map_assets_pending() != 0)
        return;
    const auto key = move_sources_key(s);
    if (s.move_collider.current(s.editor, key))
        return;
    // A running scene build holds the reader snapshot; asking for another would copy the whole document on this
    // thread. Share the build's when it is of the current revision, else wait for the build to finish.
    std::shared_ptr<const Document> document;
    if (s.build_job)
    {
        if (s.build_job->editor.revision() != s.editor.revision() ||
            s.build_job->editor.load_generation_ != s.editor.load_generation())
            return;
        document = s.build_job->editor.snapshot;
    }
    else
    {
        StallTimer t{"move-universe:snapshot"};
        document = s.editor.reader_snapshot();
    }
    rsr::load_trace("editor: move universe rebuild started (revision " + std::to_string(s.editor.revision()) + ")");
    StallTimer launch{"move-universe:launch"};
    s.move_universe_job_load = s.editor.load_generation();
    s.move_universe_job_revision = s.editor.revision();
    s.move_universe_job_key = key;
    // The worker drops its document and sources itself: the last reference to a replaced snapshot would otherwise be
    // released (a whole document freed) on the editing thread when the result is taken.
    s.move_universe_job = rsr::map::map_async([document = std::move(document),
                                                          sources = move_sources(s, true)]() mutable {
        auto universe = MoveCollider::build_universe(*document, sources);
        document.reset();
        sources = {};
        return universe;
    });
}
void refresh_move_universe(State &s)
{
    adopt_move_universe(s, false);
    if (s.move_collider.load_generation() && s.move_collider.load_generation() != s.editor.load_generation())
        s.move_collider.forget(); // another document: release the previous one's collision data now
    if (!s.move_solid)
    {
        if (s.move_selection.empty())
            s.move_collider.forget();
        return;
    }
    // During a move only a stale universe is rebuilt (the move began on it and adopts the new one when ready).
    if (s.move_selection.empty() || !s.move_collider.current(s.editor, move_sources_key(s)))
        start_move_universe(s);
}
// The move resolved against every other object: unchanged when Collide is off or nothing is in the way.
// allowed spans the directions this move may use; s.drag holds the last resolved (valid) offset.
Vec3 solid_drag(State &s, Vec3 candidate, std::span<const Vec3> allowed)
{
    s.move_blocked = false;
    if (!s.move_solid || !s.move_collider.active())
        return candidate;
    return s.move_collider.resolve(s.editor.document(), candidate, allowed, s.drag, &s.move_blocked);
}
std::array<Vec3, 2> move_tangent_frame(Vec3 normal)
{
    const Vec3 seed = std::abs(normal.z) < .9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
    const Vec3 u = normalized(cross(seed, normal));
    return {u, normalized(cross(normal, u))};
}
void prepare_move_snap(State &s)
{
    MoveSnapBounds bounds;
    std::vector<MoveSnapBounds> targets;
    std::unordered_set<ObjectId> moving(s.editor.selection().begin(), s.editor.selection().end()),
        pick_excluded = moving;
    // Selected entities are looked up; a selected brush excludes its owner entity from picking (found by id).
    const auto &entities = s.editor.document().entities;
    for (const auto id : s.editor.selection())
        if (const auto *entity = find_entity(s, id))
            for (const auto &brush : entity->brushes)
            {
                moving.insert(brush.id);
                pick_excluded.insert(brush.id);
            }
        else if (const auto at = s.editor.entity_holding(id); at < entities.size() && !moving.contains(entities[at].id))
            pick_excluded.insert(entities[at].id);
    StallTimer targets_timer{"drag-begin:targets"};
    targets.reserve(s.geometry().object_bounds.size());
    for (const auto &candidate : s.geometry().object_bounds)
        if (!moving.contains(candidate.id) && !pick_excluded.contains(candidate.id))
            targets.push_back(candidate);

    // Render bounds include transformed model extents rather than point markers.
    bounds.minimum = s.geometry().low;
    bounds.maximum = s.geometry().high;
    s.move_bounds = bounds;
    if (s.move_targets_tree.valid())
        s.move_targets_tree.wait(); // its worker reads the targets replaced here
    s.move_targets = std::move(targets);
    // Snap candidates are found through a tree once a worker built it (the first frames scan the list).
    s.move_targets_tree = rsr::map::map_async([targets = std::span<const MoveSnapBounds>(s.move_targets)] {
                              MoveBoundsTree tree;
                              tree.build(targets);
                              return tree;
                          }).share();
    s.move_excluded = std::move(pick_excluded);
    s.move_selection = s.editor.selection();
    s.move_revision = s.editor.revision();
    s.move_blocked = false;
    if (s.move_solid)
    {
        StallTimer collider_timer{"drag-begin:collider"};
        const auto key = move_sources_key(s);
        // A finished worker build is taken; a running one is not waited for: the move begins on the kept universe
        // (stale after inserts or removals) and adopts the worker's when it is ready. Only a map with no universe
        // yet waits (the worker is as fast as building here).
        adopt_move_universe(s, !s.move_collider.kept(s.editor) && s.move_universe_job.valid() &&
                                   s.move_universe_job_load == s.editor.load_generation() &&
                                   s.move_universe_job_key == key);
        s.move_collider.reset(s.editor, s.move_selection, key, [&] {
            StallTimer sources_timer{"drag-begin:sources"};
            return move_sources(s);
        });
        start_move_universe(s); // a stale universe is rebuilt while the move runs
    }
    else
        s.move_collider.clear();
}
MoveSnapOptions drag_snap_options(const State &s)
{
    MoveSnapOptions o;
    const bool bypass = shortcut_held("move.bypass_snap");
    o.grid = s.move_grid && !bypass;
    o.objects = s.move_objects && !bypass;
    o.grid_size = s.grid;
    o.tolerance = std::clamp(double(s.grid) * .5, 2., 16.);
    return o;
}
bool snap_drag(State &s, Vec3 desired, const MoveSnapOptions &o, Vec3 &result, std::string &error)
{
    // Grid-only drags and Alt bypass never need to validate the whole scene.
    std::span<const MoveSnapBounds> targets;
    if (o.objects)
        targets = s.move_targets;
    if (targets.empty())
        return solve_move_snap(s.move_bounds, desired, targets, o, result, error);
    // Only boxes within the grid half-step plus snap tolerance can attract this selection,
    // so the solver only ever sees those (any map size, no target-count cap).
    const double gap = o.tolerance + (o.grid ? o.grid_size * .5 : 0.);
    const Vec3 margin{gap, gap, gap};
    const auto lo = s.move_bounds.minimum + desired - margin, hi = s.move_bounds.maximum + desired + margin;
    std::vector<MoveSnapBounds> nearby;
    if (s.move_targets_tree.valid() &&
        s.move_targets_tree.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        std::vector<std::uint32_t> found;
        s.move_targets_tree.get().query(targets, {0, lo, hi}, found);
        std::sort(found.begin(), found.end()); // list order, as the scan gives it
        for (const auto i : found)
            nearby.push_back(targets[i]);
        return solve_move_snap(s.move_bounds, desired, nearby, o, result, error);
    }
    for (const auto &t : targets)
    {
        if (t.maximum.x < lo.x || t.minimum.x > hi.x || t.maximum.y < lo.y || t.minimum.y > hi.y ||
            t.maximum.z < lo.z || t.minimum.z > hi.z)
            continue;
        nearby.push_back(t);
    }
    return solve_move_snap(s.move_bounds, desired, nearby, o, result, error);
}
bool begin_direct_move(State &s, const PickResult &hit, ImVec2 mouse, ImVec2 origin /* = {} */, ImVec2 size /* = {} */)
{
    if (!hit.id || !s.geometry().selected || s.terrain_stroke || s.live_paint_transaction || s.authoring_drag)
        return false;
    for (const auto &e : s.editor.document().entities)
        if (e.brushes.size() > 1 && !selected(s, e.id) && rb_class_is_s3("non_solid_volume", e.property("classname")))
        {
            auto count =
                std::count_if(e.brushes.begin(), e.brushes.end(), [&](const auto &b) { return selected(s, b.id); });
            if (count && std::size_t(count) != e.brushes.size())
            {
                s.status = "Select the whole trigger or water volume before dragging its combined preview.";
                return false;
            }
        }
    s.gesture_camera = s.camera;
    s.gesture_origin = origin;
    s.gesture_size = size;
    s.move_clicked = hit.id;
    prepare_move_snap(s);
    s.move_anchor = hit.position;
    s.move_normal = (s.move_plane == 0 || s.move_plane == 5) ? Vec3{0, 0, 1}
                    : s.move_plane == 1                      ? Vec3{0, 1, 0}
                    : s.move_plane == 2                      ? Vec3{1, 0, 0}
                                                             : s.camera.forward();
    s.drag_start = mouse;
    s.drag_axis = 3;
    s.drag = {};
    s.move_started = false;
    s.move_contact_valid = false;
    s.status = "Drag to move. Release to apply; Esc cancels; Alt bypasses snapping.";
    return true;
}
bool move_ray_plane(Vec3 eye, Vec3 ray, Vec3 anchor, Vec3 normal, Vec3 &point)
{
    double den = dot(ray, normal);
    if (!std::isfinite(den) || std::abs(den) < 1e-5)
        return false;
    double distance = dot(anchor - eye, normal) / den;
    if (!std::isfinite(distance) || distance < viewport_clip.near_depth || distance > viewport_clip.far_depth)
        return false;
    auto p = eye + ray * distance;
    for (double v : {p.x, p.y, p.z})
        if (!std::isfinite(v))
            return false;
    point = p;
    return true;
}
void direct_move_viewport(State &s, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    if (s.drag_axis != 3)
        return;
    auto &io = ImGui::GetIO();
    bool stale = s.move_revision != s.editor.revision() || s.move_selection != s.editor.selection();
    if (stale || io.AppFocusLost || gesture_view_changed(s, origin, size) ||
        (s.gizmo_mode != MapGizmoMode::Select && s.gizmo_mode != MapGizmoMode::Move) || s.flying || s.paint_mode ||
        s.sculpt_mode || s.authoring != AuthoringMode::None || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        clear_direct_move(s);
        s.status = stale ? "Move canceled: the document or selection changed." : "Move canceled.";
        return;
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        auto delta = s.drag;
        bool apply = s.move_started && length(delta) > 1e-10;
        bool toggle = !s.move_started && s.move_toggle_on_click;
        auto clicked = s.move_clicked;
        const auto next = s.move_started ? ObjectId{} : s.move_cycle_next;
        clear_direct_move(s);
        if (next)
        {
            s.editor.select(next, false);
            selection_changed(s);
            s.click_cycle.id = next;
            s.click_cycle.selection = s.editor.selection_revision();
            return;
        }
        if (toggle)
        {
            toggle_move_selection(s, clicked);
            return;
        }
        if (apply)
        {
            try
            {
                if (redo_box::move(s, delta))
                {
                    changed(s);
                    s.status = "Moved selection. Ctrl+Z undoes the entire drag.";
                }
                else
                    s.status = "Move refused: the resulting geometry is invalid.";
            }
            catch (const std::exception &e)
            {
                s.status = std::string("Move failed: ") + e.what();
            }
        }
        return;
    }
    double dx = io.MousePos.x - s.drag_start.x, dy = io.MousePos.y - s.drag_start.y;
    if (!s.move_started && dx * dx + dy * dy < 16)
        return;
    s.move_started = true;
    auto options = drag_snap_options(s);
    Vec3 candidate{}, point{};
    std::string error;
    s.move_contact_valid = false;
    // Auto follows visible geometry. Over empty space keep the original elevation.
    const bool automatic = s.move_plane == 5;
    PickResult target{};
    if (s.move_plane == 4 || (automatic && options.objects))
        target = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward(), nullptr, true, &s.move_excluded);
    if (!target.id && s.move_plane == 4)
    {
        s.status = "Surface move: point at an unselected surface. Last valid position is retained.";
        return;
    }
    if (target.id)
    {
        if (dot(target.normal, ray) > 0)
            target.normal = target.normal * -1;
        const double distance = dot(target.normal, target.position);
        auto desired = target.position - s.move_anchor;
        if (automatic)
        {
            // Intersect at the height of the grabbed point, not at the floor behind it.
            // The closest support corner must land on the surface, even for an off-center pivot.
            const auto lo = s.move_bounds.minimum, hi = s.move_bounds.maximum, n = target.normal;
            const Vec3 support{n.x < 0 ? hi.x : lo.x, n.y < 0 ? hi.y : lo.y, n.z < 0 ? hi.z : lo.z};
            const auto anchor = s.move_anchor + n * (distance - dot(n, support));
            if (move_ray_plane(s.camera.eye, ray, anchor, n, point))
                desired = point - s.move_anchor;
        }
        if (!align_move_to_plane(s.move_bounds, desired, target.normal, distance, options, candidate, error))
        {
            s.status = error;
            return;
        }
        // On axis-aligned planes, nearby bounds can snap tangential axes without
        // breaking contact. Arbitrary planes retain their plane-local grid instead.
        const double n[] = {target.normal.x, target.normal.y, target.normal.z};
        int dominant = 0;
        for (int a = 1; a < 3; ++a)
            if (std::abs(n[a]) > std::abs(n[dominant]))
                dominant = a;
        if (std::abs(n[dominant]) > .999999)
        {
            auto objects = options;
            objects.grid = false;
            objects.axes[dominant] = false;
            if (!snap_drag(s, candidate, objects, candidate, error))
            {
                s.status = error;
                return;
            }
            auto contact = options;
            contact.grid = false;
            if (!align_move_to_plane(s.move_bounds, candidate, target.normal, dot(target.normal, target.position),
                                     contact, candidate, error))
            {
                s.status = error;
                return;
            }
        }
        s.move_contact = target.position;
        s.move_contact_valid = true;
    }
    else
    {
        if (!move_ray_plane(s.camera.eye, ray, s.move_anchor, s.move_normal, point))
        {
            s.status = "Move plane is edge-on or behind the camera. Choose another plane.";
            return;
        }
        auto desired = point - s.move_anchor;
        if (automatic || s.move_plane == 0)
            desired.z = 0;
        if (s.move_plane < 3 || automatic)
        {
            options.axes[(automatic || s.move_plane == 0) ? 2 : s.move_plane == 1 ? 1 : 0] = false;
            if (!snap_drag(s, desired, options, candidate, error))
            {
                s.status = error;
                return;
            }
        }
        else
        {
            // View movement uses a camera-local grid. Explicit object magnets may
            // override that plane by their bounded tolerance to reach exact anchors.
            double u = dot(desired, s.camera.right()), v = dot(desired, s.camera.up());
            if (options.grid)
            {
                u = std::round(u / s.grid) * s.grid;
                v = std::round(v / s.grid) * s.grid;
            }
            candidate = s.camera.right() * u + s.camera.up() * v;
            if (options.objects)
            {
                auto magnets = options;
                magnets.grid = false;
                if (!snap_drag(s, candidate, magnets, candidate, error))
                {
                    s.status = error;
                    return;
                }
            }
        }
    }
    for (double value : {candidate.x, candidate.y, candidate.z})
        if (!std::isfinite(value))
        {
            s.status = "Move produced non-finite coordinates.";
            return;
        }
    {
        // Resolve within the move's own plane: along the contact surface, the locked world plane or the view plane.
        std::array<Vec3, 2> plane;
        if (s.move_contact_valid)
            plane = move_tangent_frame(normalized(target.normal));
        else if (s.move_plane < 3 || automatic)
        {
            const int locked = (automatic || s.move_plane == 0) ? 2 : s.move_plane == 1 ? 1 : 0;
            const Vec3 world[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
            plane = {world[(locked + 1) % 3], world[(locked + 2) % 3]};
        }
        else
            plane = {normalized(s.camera.right()), normalized(s.camera.up())};
        candidate = solid_drag(s, candidate, plane);
    }
    s.drag = candidate;
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    if (s.move_contact_valid)
    {
        ImVec2 screen;
        if (project(s.camera, s.move_contact, origin, size, screen))
        {
            draw->AddCircle(screen, 8, IM_COL32(92, 230, 174, 255), 16, 2);
            draw->AddLine({screen.x - 12, screen.y}, {screen.x + 12, screen.y}, IM_COL32(92, 230, 174, 255), 1);
            draw->AddLine({screen.x, screen.y - 12}, {screen.x, screen.y + 12}, IM_COL32(92, 230, 174, 255), 1);
        }
    }
    char text[180];
    std::snprintf(text, sizeof(text), "MOVE  X %.2f  Y %.2f  Z %.2f    %s", candidate.x, candidate.y, candidate.z,
                  s.move_blocked                    ? "Stopped at contact / Esc to cancel"
                  : shortcut_held("move.bypass_snap") ? "Snapping bypassed"
                  : s.move_contact_valid            ? "Surface contact / Esc to cancel"
                                                    : "Release to apply / Esc to cancel");
    draw->AddText({origin.x + 12, origin.y + size.y - 48}, IM_COL32(103, 222, 247, 255), text);
}
void draw_selection_outline(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    if (!s.geometry().selected)
        return;
    const auto &g = s.geometry();
    auto forward = s.camera.forward();
    // One box per selected object (its own bounds); the combined box only when a selected id has none. Bounds are
    // found through the geometry id index the build and every splice keep current (no per-frame or per-edit map).
    auto find = [&](ObjectId id) { return geometry_object_bounds(g, id); };
    auto box = [&](Vec3 low, Vec3 high) {
        low = low + s.drag;
        high = high + s.drag;
        std::array<Vec3, 8> p;
        for (unsigned i = 0; i < 8; ++i)
            p[i] = {i & 1 ? high.x : low.x, i & 2 ? high.y : low.y, i & 4 ? high.z : low.z};
        for (unsigned i = 0; i < 8; ++i)
            for (unsigned axis = 1; axis <= 4; axis <<= 1)
                if (!(i & axis))
                {
                    auto a = p[i], b = p[i | axis];
                    double za = dot(a - s.camera.eye, forward), zb = dot(b - s.camera.eye, forward);
                    if (!clip_to_near(a, b, za, zb, s.camera.near_plane))
                        continue;
                    ImVec2 x, y;
                    if (project(s.camera, a, origin, size, x) && project(s.camera, b, origin, size, y))
                    {
                        draw->AddLine(x, y, IM_COL32(23, 26, 31, 255), 5);
                        draw->AddLine(x, y, IM_COL32(255, 190, 69, 255), 2.5f);
                    }
                }
    };
    bool whole = false;
    for (auto id : s.editor.selection())
    {
        if (auto b = find(id))
            box(b->minimum, b->maximum);
        else
            whole = true;
    }
    if (whole)
        box(g.low, g.high);
}
// Extract only explicitly captured sky solids. World geometry stays editable;
// source picking/wire guides are not projected. No document or compiler edits.
bool prepare_projected_sky(State &s, bool &upload, std::string &error)
{
    const auto &panel = s.skybox_panel;
    const bool wanted = panel.preview_enabled && !panel.preview.objects.empty() &&
                        panel.preview.revision == s.editor.revision() && !s.wire;
    if (!wanted)
    {
        if (!s.geometry().hidden_solid.empty())
        {
            s.geometry().hidden_solid.clear();
            upload = true;
        }
        s.sky_preview_active = false;
        return false;
    }
    if (s.sky_geometry_generation == s.geometry_generation && s.sky_preview_serial == panel.preview_serial)
    {
        s.sky_preview_active = !s.sky_geometry.solid.empty();
        return s.sky_preview_active;
    }
    s.geometry().hidden_solid.clear();
    s.sky_geometry = {};
    s.sky_preview_active = false;
    upload = true;
    s.sky_geometry_generation = s.geometry_generation;
    s.sky_preview_serial = panel.preview_serial;
    const std::set<ObjectId> wanted_ids(panel.preview.objects.begin(), panel.preview.objects.end());
    std::size_t total = 0;
    for (const auto &range : s.geometry().solid_objects)
        if (wanted_ids.contains(range.id))
        {
            if (range.first > s.geometry().solid.size() || range.count > s.geometry().solid.size() - range.first ||
                range.first % 3 || range.count % 3)
            {
                error = "Projected sky has invalid geometry ranges";
                return false;
            }
            total += range.count;
        }
    if (!total)
    {
        error =
            "Sky preview objects have no decoded solid geometry yet; load their models/materials or disable wireframe";
        return false;
    }
    Geometry sky;
    sky.solid.reserve(total);
    std::vector<SolidObjectRange> hidden;
    std::size_t material_index = 0;
    for (const auto &range : s.geometry().solid_objects)
    {
        if (!wanted_ids.contains(range.id))
            continue;
        hidden.push_back(range);
        auto cursor = range.first;
        const auto end = range.first + range.count;
        while (cursor < end)
        {
            while (material_index < s.geometry().material_ranges.size() &&
                   s.geometry().material_ranges[material_index].first +
                           s.geometry().material_ranges[material_index].count <=
                       cursor)
                ++material_index;
            MaterialKey key;
            std::size_t stop = end;
            if (material_index < s.geometry().material_ranges.size())
            {
                const auto &material = s.geometry().material_ranges[material_index];
                if (material.first > cursor)
                {
                    error = "Sky preview has an uncovered material range";
                    return false;
                }
                stop = std::min(end, material.first + material.count);
                key = material.material;
            }
            const auto first = sky.solid.size();
            sky.solid.insert(sky.solid.end(), s.geometry().solid.begin() + cursor, s.geometry().solid.begin() + stop);
            for (std::size_t i = first; i < sky.solid.size(); ++i)
                sky.solid[i].selected = 0;
            material_range(sky, first, std::move(key));
            cursor = stop;
        }
    }
    s.sky_geometry = std::move(sky);
    s.geometry().hidden_solid = std::move(hidden);
    s.sky_preview_active = true;
    return true;
}
// Default 3D skybox: props whose bounds contain the map's sky_camera origin (the vista models the
// game draws through the sky camera) render natively in the projected sky pass behind the world,
// with the camera's own fog, and are hidden from the world pass. The Skybox panel preview wins.
// Pure (reads only the document and geometry): runs on the build worker (BuildJob::sky) or the UI thread.
// Sky membership of one prop: its padded bounds contain the sky camera origin (prepare_auto_sky tests streamed appends
// with it).
bool auto_sky_member(const PropInstance &prop, Vec3 o)
{
    {
        const double dx = prop.sphere[0] - o.x, dy = prop.sphere[1] - o.y, dz = prop.sphere[2] - o.z,
                     r = 1.7320508075688772 * (double(prop.sphere[3]) + 64);
        if (dx * dx + dy * dy + dz * dz > r * r)
            return false;
    }
    const auto corners = prop_corners(prop);
    Vec3 low = corners[0], high = corners[0];
    for (auto p : corners)
    {
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    constexpr double pad = 64;
    return !(o.x < low.x - pad || o.y < low.y - pad || o.z < low.z - pad || o.x > high.x + pad || o.y > high.y + pad ||
             o.z > high.z + pad);
}
// Sky membership of the map: its assigned sky scene (the projected-sky region on this sky_camera, the set the compile
// puts in the sky cell; sky presets and Sky scene > Use selection write it) plus the props whose bounds contain the
// camera origin. Separate vista pieces (mountain cards around the camera) are members only through the region.
struct AutoSkyMembers
{
    Vec3 origin{};
    std::unordered_set<ObjectId> region;
    bool operator()(const PropInstance &prop) const
    {
        return (!region.empty() && region.contains(prop.id)) || auto_sky_member(prop, origin);
    }
};
AutoSkyMembers auto_sky_members(const Document &document, ObjectId camera, Vec3 origin)
{
    AutoSkyMembers m;
    m.origin = origin;
    if (camera && document.projected_sky.camera == camera)
        m.region.insert(document.projected_sky.objects.begin(), document.projected_sky.objects.end());
    return m;
}
// Snapshot of everything compute_auto_sky reads (sky camera entity, member props with their lighting records, model
// tables, probes, light): prepare_auto_sky takes it on the UI thread (membership scan only) and finishes on a worker.
struct AutoSkySnapshot
{
    bool valid{};
    Entity camera_entity;
    SkyCameraDraft camera{};
    std::vector<std::uint32_t> indices;
    std::vector<PropInstance> props;
    decltype(Geometry::prop_models) prop_models;
    decltype(Geometry::prop_model_names) prop_model_names;
    decltype(Geometry::prop_model_keys) prop_model_keys;
    decltype(Geometry::prop_lighting) prop_lighting;
    decltype(Geometry::probes) probes;
    decltype(Geometry::map_light) map_light;
};
AutoSkyResult finish_auto_sky(AutoSkySnapshot &&in);
AutoSkyResult compute_auto_sky_snapshot(const Document &document, const Geometry &g, bool parallel,
                                        AutoSkySnapshot &out, const std::vector<std::uint32_t> *prior = nullptr,
                                        std::size_t from = 0)
{
    AutoSkyResult result;
    result.computed = true;
    auto clear = [&] {
        return std::move(result);
    };
    // Lenient read of the sole sky_camera (the strict typed inspection refuses extra stock keys);
    // only origin and skyscale (preferred over its "scale" alias) are needed here.
    SkyCameraInspection camera;
    const Entity *camera_entity = nullptr;
    for (const auto &e : document.entities)
        if (rb_class_is_s3("sky_camera", entity_value(e, "classname")))
        {
            if (camera_entity)
                return clear();
            camera_entity = &e;
        }
    if (!camera_entity)
        return clear();
    {
        std::string text = camera_entity->property("skyscale");
        if (text.empty())
            text = camera_entity->property("scale");
        char *end = nullptr;
        const auto value = std::strtoul(text.c_str(), &end, 10);
        if (text.empty() || !end || *end || !value || value > std::numeric_limits<std::uint32_t>::max())
            return clear();
        camera.draft.sky_scale = std::uint32_t(value);
        camera.draft.origin = camera_entity->origin();
        auto &a = camera.draft.angles;
        if (!environment_lights::parse(camera_entity->property("angles"), {&a.x, &a.y, &a.z}))
            a = {};
        camera.entity_id = camera_entity->id;
    }
    {
        std::string error;
        Vec3 probe;
        if (!sky_camera_view_origin(camera.draft, {}, probe, error))
        {
            if (rsr::env_setting("RSR_SKY_DEBUG"))
                std::fprintf(stderr, "[auto-sky] camera refused: %s\n", error.c_str());
            return clear();
        }
    }
    const Vec3 o = camera.draft.origin;
    const auto member = auto_sky_members(document, camera.entity_id, o);
    result.camera_valid = true;
    result.origin = o;
    // Membership test of every prop (~400k on large maps): parallel over ranges on build workers, merged in prop order
    // (same result as serial); serial on the UI thread, whose parallel_ranges would wait behind a saturated decode
    // pool.
    {
        constexpr std::size_t grain = 16384;
        const std::size_t parts = (g.props.size() + grain - 1) / grain;
        std::vector<std::vector<std::uint32_t>> hits(parts);
        auto scan = [&](std::size_t p0, std::size_t p1) {
            for (auto part = p0; part < p1; ++part)
            {
                const auto end = std::min(g.props.size(), (part + 1) * grain);
                for (auto i = part * grain; i < end; ++i)
                    if (member(g.props[i]))
                        hits[part].push_back(std::uint32_t(i));
            }
        };
        // Append-only change since the last sky (prior = its member indices, props[0,from) untouched): only the
        // appended props are tested, the earlier members are kept in order, so the result equals a full scan.
        if (prior)
        {
            for (const auto i : *prior)
                if (i < from && i < g.props.size())
                {
                    out.indices.push_back(i);
                    out.props.push_back(g.props[i]);
                }
            for (auto i = from; i < g.props.size(); ++i)
                if (member(g.props[i]))
                {
                    out.indices.push_back(std::uint32_t(i));
                    out.props.push_back(g.props[i]);
                }
        }
        else if (parallel)
            parallel_ranges(parts, 1, scan);
        else
            scan(0, parts);
        if (!prior)
            for (const auto &part : hits)
                for (const auto i : part)
                {
                    out.indices.push_back(i);
                    out.props.push_back(g.props[i]);
                }
    }
    if (out.props.empty())
        return clear();
    // Canvas installs every model slot. Keep only the sky's slots, preserving distinct
    // variants and the original world indices used for incremental membership checks.
    std::unordered_map<std::uint32_t, std::uint32_t> sky_slots;
    for (auto &prop : out.props)
    {
        const auto source = prop.model;
        const auto [slot, added] = sky_slots.try_emplace(source, std::uint32_t(out.prop_models.size()));
        if (added)
        {
            out.prop_models.push_back(g.prop_models.at(source));
            out.prop_model_names.push_back(g.prop_model_names.at(source));
            out.prop_model_keys.push_back(g.prop_model_keys.at(source));
        }
        prop.model = slot->second;
    }
    // Only the sky props' probe records (record 0 = default), each its own lighting class: never a copy of the whole
    // table.
    if (!g.prop_lighting.empty())
    {
        out.prop_lighting.push_back(g.prop_lighting[0]);
        for (auto &prop : out.props)
        {
            if (!prop.lighting || prop.lighting >= g.prop_lighting.size())
            {
                prop.lighting = 0;
                continue;
            }
            out.prop_lighting.push_back(g.prop_lighting[prop.lighting]);
            prop.lighting = std::uint32_t(out.prop_lighting.size() - 1);
        }
    }
    out.probes = g.probes;
    out.map_light = g.map_light;
    out.camera_entity = *camera_entity;
    out.camera = camera.draft;
    out.valid = true;
    return result;
}
AutoSkyResult compute_auto_sky(const Document &document, const Geometry &g)
{
    AutoSkySnapshot in;
    auto r = compute_auto_sky_snapshot(document, g, true, in);
    if (!in.valid)
        return r;
    return finish_auto_sky(std::move(in));
}
AutoSkyResult finish_auto_sky(AutoSkySnapshot &&in)
{
    AutoSkyResult result;
    result.computed = true;
    result.camera_valid = true;
    result.origin = in.camera.origin;
    const Vec3 o = in.camera.origin;
    const Entity *camera_entity = &in.camera_entity;
    struct
    {
        SkyCameraDraft draft;
    } camera{in.camera};
    Geometry sky;
    std::unordered_set<ObjectId> ids;
    std::vector<std::uint32_t> indices = std::move(in.indices);
    for (auto &prop : in.props)
    {
        ids.insert(prop.id);
        sky.props.push_back(prop);
        sky.props.back().selected = false;
    }
    sky.prop_models = std::move(in.prop_models);
    sky.prop_model_names = std::move(in.prop_model_names);
    sky.prop_model_keys = std::move(in.prop_model_keys);
    sky.prop_serial = next_prop_serial();
    if (!in.prop_lighting.empty())
    {
        sky.prop_lighting = std::move(in.prop_lighting);
        sky.prop_lighting_group.resize(sky.prop_lighting.size());
        sky.prop_lighting_rep.resize(sky.prop_lighting.size());
        for (std::uint32_t i = 0; i < sky.prop_lighting_group.size(); ++i)
            sky.prop_lighting_group[i] = sky.prop_lighting_rep[i] = i;
    }
    sky.probes = std::move(in.probes);
    sky.map_light = std::move(in.map_light);
    sky.map_light.fog = environment_sky_fog(*camera_entity, sky.map_light.world_fog, camera.draft.sky_scale);
    // One degenerate triangle keeps the canvas on its geometry path (props draw inside it).
    const Vertex anchor{float(o.x), float(o.y), float(o.z), 0, 0, 0, 0, 0, 0, 1, 0, 0};
    sky.solid.assign(3, anchor);
    material_range(sky, 0, MaterialKey{});
    if (rsr::env_setting("RSR_SKY_DEBUG"))
    {
        std::fprintf(stderr, "[auto-sky] camera %.0f %.0f %.0f scale %u props %zu fog %d\n", o.x, o.y, o.z,
                     camera.draft.sky_scale, sky.props.size(), sky.map_light.fog.valid ? 1 : 0);
        for (const auto &p : sky.props)
            if (p.model < sky.prop_model_names.size())
                std::fprintf(stderr, "[auto-sky]  %s\n", sky.prop_model_names[p.model].c_str());
    }
    // Signature of everything the sky canvas draws: an unchanged sky (same camera, props, models, lighting, fog) after
    // a rebuild keeps its uploaded canvas instead of re-uploading. Padding bytes can only cause a spurious mismatch.
    std::uint64_t h = 0xcbf29ce484222325ull;
    auto mix = [&](const void *p, std::size_t n) {
        const auto *b = static_cast<const unsigned char *>(p);
        for (std::size_t i = 0; i < n; ++i)
            h = (h ^ b[i]) * 0x100000001b3ull;
    };
    auto pod = [&](const auto &v) {
        if constexpr (std::is_trivially_copyable_v<std::decay_t<decltype(v)>>)
            mix(&v, sizeof v);
    };
    pod(o.x);
    pod(o.y);
    pod(o.z);
    pod(camera.draft.sky_scale);
    pod(camera.draft.angles);
    pod(sky.map_light.fog);
    for (const auto &record : sky.prop_lighting)
        pod(record);
    for (const auto &p : sky.props)
    {
        pod(p.rows);
        pod(p.sphere);
        pod(p.local_low);
        pod(p.local_high);
        pod(p.scale_squared);
        pod(p.id);
        pod(p.lighting);
        if (p.model < sky.prop_model_names.size())
        {
            const auto &name = sky.prop_model_names[p.model];
            mix(name.data(), name.size());
        }
        if (p.model < sky.prop_models.size() && sky.prop_models[p.model])
        {
            const void *m = &*sky.prop_models[p.model];
            mix(&m, sizeof m);
        }
    }
    result.active = true;
    result.ids = std::move(ids);
    result.indices = std::move(indices);
    result.camera = camera.draft;
    result.geometry = std::move(sky);
    result.signature = h | 1;
    return result;
}
bool prepare_auto_sky(State &s)
{
    StallTimer stall_timer{"auto-sky"};
    bool incremental = false;
    auto &g = s.geometry();
    const bool want = s.effects.projected_sky && !s.wire && !g.props.empty();
    if (s.auto_sky_job.valid() && s.auto_sky_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        // A failed job ends here (get() rethrows): remember its prop set so it is not relaunched every frame, which
        // kept "skybox geometry" loading forever.
        try
        {
            auto done = s.auto_sky_job.get();
            if (s.auto_sky_job_serial == g.prop_serial &&
                !(s.auto_sky_pending.computed && s.auto_sky_pending_serial == g.prop_serial))
            {
                s.auto_sky_pending = std::move(done);
                s.auto_sky_pending_serial = g.prop_serial;
            }
        }
        catch (const std::exception &e)
        {
            s.auto_sky_failed_serial = s.auto_sky_job_serial;
            rsr::load_trace(std::string("editor: auto sky failed: ") + e.what());
        }
    }
    // Keyed on the prop set (a fresh prop_serial per build), not the geometry generation: selection changes bump the
    // generation but cannot change sky membership (sky props are copied unselected). ~0 forces a refresh.
    if (s.auto_sky_generation != ~std::uint64_t{0} && s.auto_sky_prop_serial == g.prop_serial &&
        s.auto_sky_wanted == want)
        return s.auto_sky_active;
    // Streamed appends only (append_arrived_props since the last sky): the sky is unchanged unless an appended prop
    // contains the sky camera origin, so test just the new props instead of recomputing (40-200 ms) every append.
    // An inactive sky whose camera was valid (no member props yet) takes the same path: only a member append can
    // activate it.
    if (want && s.auto_sky_wanted && (s.auto_sky_active || s.auto_sky_probe_valid) &&
        s.auto_sky_generation != ~std::uint64_t{0} && g.prop_append_base &&
        g.prop_append_base == s.auto_sky_prop_serial && g.prop_append_base_count <= g.props.size() &&
        !(s.auto_sky_pending.computed && s.auto_sky_pending_serial == g.prop_serial))
    {
        incremental = true;
        bool hit = false;
        // The assigned sky scene counts only while its camera is still the map's sky_camera (the full scan checks the
        // same identity).
        const auto &region = s.editor.document().projected_sky;
        const Entity *region_camera = region.camera ? find_entity(s, region.camera) : nullptr;
        const auto member = auto_sky_members(
            s.editor.document(),
            region_camera && rb_class_is_s3("sky_camera", entity_value(*region_camera, "classname")) ? region.camera
                                                                                                    : ObjectId{},
            s.auto_sky_active ? s.auto_sky_camera.origin : s.auto_sky_probe_origin);
        for (auto i = g.prop_append_base_count; i < g.props.size() && !hit; ++i)
            hit = member(g.props[i]);
        if (!hit)
        {
            s.auto_sky_prop_serial = g.prop_serial;
            g.prop_append_base = 0;
            return s.auto_sky_active;
        }
    }
    // A background build computes the sky of its prop set on the worker (poll_build parks it in auto_sky_pending).
    // Otherwise the sky is computed asynchronously: the UI thread only scans membership and snapshots the member props
    // (finish_auto_sky builds the sky geometry on a worker); the previous sky stays until the result for this prop set
    // lands.
    AutoSkyResult r;
    if (s.auto_sky_pending.computed && s.auto_sky_pending_serial == g.prop_serial)
        r = std::move(s.auto_sky_pending);
    else if (want)
    {
        if (s.auto_sky_job.valid() || (s.auto_sky_failed_serial && s.auto_sky_failed_serial == g.prop_serial))
            return s.auto_sky_active; /* a stale job is still running: relaunch once it finishes */
        AutoSkySnapshot in;
        {
            StallTimer compute_timer{"auto-sky:snapshot"};
            r = incremental ? compute_auto_sky_snapshot(s.editor.document(), g, false, in, &g.sky_prop_indices,
                                                        g.prop_append_base_count)
                            : compute_auto_sky_snapshot(s.editor.document(), g, false, in);
        }
        if (in.valid)
        {
            s.auto_sky_job_origin = in.camera.origin;
            s.auto_sky_job_serial = g.prop_serial;
            s.auto_sky_job = rsr::map::map_async([in = std::move(in)]() mutable {
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                return finish_auto_sky(std::move(in));
            });
            return s.auto_sky_active;
        }
    }
    {
        StallTimer clear_timer{"auto-sky:pending-free"};
        s.auto_sky_pending = {};
    }
    s.auto_sky_pending_serial = 0;
    s.auto_sky_probe_valid = want && r.camera_valid;
    s.auto_sky_probe_origin = r.origin;
    const bool reuse = want && r.active && s.auto_sky_active && r.signature == s.auto_sky_signature;
    s.auto_sky_generation = s.geometry_generation;
    s.auto_sky_prop_serial = g.prop_serial;
    s.auto_sky_wanted = want;
    g.prop_append_base = 0;
    if (!want || !r.active)
    {
        s.auto_sky_active = false;
        s.auto_sky_geometry = {};
        s.auto_sky_upload = true;
        s.auto_sky_signature = 0;
        if (!g.sky_props.empty())
        {
            g.sky_props.clear();
            g.sky_prop_indices.clear();
            ++g.sky_props_serial;
        }
        return false;
    }
    if (!(g.sky_props_serial && g.sky_prop_indices == r.indices && g.sky_props == r.ids))
    {
        g.sky_props = std::move(r.ids);
        g.sky_prop_indices = std::move(r.indices);
        ++g.sky_props_serial;
    }
    s.auto_sky_camera = r.camera;
    s.auto_sky_signature = r.signature;
    s.auto_sky_active = true;
    if (!reuse)
    {
        rsr::load_trace("editor: sky geometry ready props=" + std::to_string(r.geometry.props.size()));
        StallTimer swap_timer{"auto-sky:swap"};
        s.auto_sky_geometry = std::move(r.geometry);
        s.auto_sky_upload = true;
    }
    else
        s.auto_sky_geometry.map_light =
            std::move(r.geometry.map_light); // signature hashes only fog: keep sun/ambient/etc. current
    return true;
}
void draw_lighting_guides(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    if (s.light_guides)
        draw_environment_guides(s, draw, origin, size);
    if (s.reflection_capture_guide)
    {
        ImVec2 screen;
        if (project(s.camera, s.cubemap_options.position, origin, size, screen))
        {
            const auto color = IM_COL32(114, 210, 239, 255);
            const ImVec2 points[] = {{screen.x, screen.y - 10},
                                     {screen.x + 10, screen.y},
                                     {screen.x, screen.y + 10},
                                     {screen.x - 10, screen.y}};
            draw->AddPolyline(points, 4, color, ImDrawFlags_Closed, 2);
            draw->AddText({screen.x + 15, screen.y - 8}, color, "Preview reflection capture");
        }
    }
}
void draw_cover_candidate_guides(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    auto overlay = map_cover_candidate_overlay(s.cover_candidates);
    if (!overlay.result || overlay.revision != s.editor.revision())
        return;
    const auto &points = overlay.result->candidates;
    for (std::size_t i = 0; i < points.size() && i < 512; ++i)
    {
        if (i >= overlay.included.size() || !overlay.included[i])
            continue;
        const auto &candidate = points[i];
        const auto start = candidate.origin + Vec3{0, 0, 6};
        const double yaw = (candidate.yaw + (overlay.flip ? 180 : 0)) * .017453292519943295;
        const auto end = start + Vec3{cos(yaw) * 32, sin(yaw) * 32, 0};
        ImVec2 a, b;
        if (project(s.camera, start, origin, size, a) && project(s.camera, end, origin, size, b))
        {
            const auto color = candidate.crouching ? IM_COL32(255, 186, 96, 230) : IM_COL32(124, 239, 172, 230);
            draw->AddCircle(a, 5, color, 8, 2);
            draw->AddLine(a, b, color, 2);
            const float dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
            if (len > 4)
            {
                draw->AddLine(b, {b.x - dx / len * 7 - dy / len * 4, b.y - dy / len * 7 + dx / len * 4}, color, 2);
                draw->AddLine(b, {b.x - dx / len * 7 + dy / len * 4, b.y - dy / len * 7 - dx / len * 4}, color, 2);
            }
        }
    }
    draw->AddText({origin.x + 10, origin.y + size.y - 88}, IM_COL32(174, 235, 152, 255),
                  "Cover proposals: review in NPC / AI before adding to map");
}
void draw_ai_graph_overlay(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    auto overlay = map_ai_graph_inspection_overlay(s.npc_panel.graph_inspector);
    if (!overlay.graph)
        return;
    const auto &graph = *overlay.graph;
    const unsigned hull = std::min(overlay.hull, 4u);
    auto point = [](const auto &p) {
        return Vec3{p[0], p[1], p[2]};
    };
    auto path = [&](std::size_t index) {
        auto p = point(graph.path_nodes[index].position);
        p.z += graph.path_nodes[index].hull_offsets[hull];
        return p;
    };
    auto marker = [&](Vec3 p, ImU32 color, float radius) {
        ImVec2 at;
        if (project(s.camera, p, origin, size, at) && at.x >= origin.x - 8 && at.y >= origin.y - 8 &&
            at.x <= origin.x + size.x + 8 && at.y <= origin.y + size.y + 8)
            draw->AddCircleFilled(at, radius, color, 6);
    };
    if (overlay.path_links)
    {
        const auto step = std::max<std::size_t>(1, (graph.path_links.size() + 8191) / 8192);
        for (std::size_t i = 0; i < graph.path_links.size(); i += step)
        {
            const auto &link = graph.path_links[i];
            if (link.from >= graph.path_nodes.size() || link.to >= graph.path_nodes.size() ||
                (overlay.nonzero_link_byte && !link.raw_movement[hull]))
                continue;
            auto a = path(link.from), b = path(link.to);
            const double za = dot(a - s.camera.eye, s.camera.forward()), zb = dot(b - s.camera.eye, s.camera.forward());
            if (!clip_to_near(a, b, za, zb, s.camera.near_plane))
                continue;
            ImVec2 x, y;
            if (project(s.camera, a, origin, size, x) && project(s.camera, b, origin, size, y))
                draw->AddLine(x, y,
                              link.raw_movement[hull] ? IM_COL32(105, 220, 172, 140) : IM_COL32(142, 156, 166, 100), 1);
        }
    }
    if (overlay.path_nodes)
    {
        const auto step = std::max<std::size_t>(1, (graph.path_nodes.size() + 4095) / 4096);
        for (std::size_t i = 0; i < graph.path_nodes.size(); i += step)
            marker(path(i), IM_COL32(118, 237, 182, 220), 3);
    }
    if (overlay.script_nodes)
    {
        const auto step = std::max<std::size_t>(1, (graph.script_nodes.size() + 4095) / 4096);
        for (std::size_t i = 0; i < graph.script_nodes.size(); i += step)
        {
            const auto &node = graph.script_nodes[i];
            if (overlay.script_bit >= 0 && overlay.script_bit < 64 &&
                !(node.raw_bits & (1ull << unsigned(overlay.script_bit))))
                continue;
            marker(point(node.position), IM_COL32(118, 183, 255, 190), 2);
        }
    }
    if (overlay.clusters)
    {
        const auto step = std::max<std::size_t>(1, (graph.clusters.size() + 1023) / 1024);
        for (std::size_t i = 0; i < graph.clusters.size(); i += step)
            marker(point(graph.clusters[i].position), IM_COL32(255, 179, 93, 230), 5);
    }
    draw->AddText({origin.x + 10, origin.y + size.y - 65}, IM_COL32(122, 224, 193, 255),
                  "Read-only AI graph: source coordinates / X-ray / bounded sampling");
}
} // namespace map_editor_detail

} // namespace rsr

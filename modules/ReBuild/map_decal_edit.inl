// Included in map_editor.cpp after map_decal_receivers.inl. Decal sizing: drag-to-size placement, a ghost that maps
// the texture exactly like the projected mesh (repeats, orientation), and resize/turn handles plus numeric fields for
// a placed decal. Every edit re-projects through project_decal and replaces the mesh as 1 undo step, so the size is
// what the project saves and what the BSP decal compiler emits (mesh positions and vertex UVs).
namespace decal_edit
{
struct Ui
{
    bool placing{};
    Vec3 anchor{}, normal{}, s_axis{};
    ImVec2 press{};
    std::uint64_t revision{};
    int handle{-1}; // 0..3 corners, 4..7 edge middles, 8 turn
    ObjectId target{};
    TerrainDecalSource start{}, live{};
    Vec3 grab{};
    bool editing{};
    ObjectId edit_target{};
    TerrainDecalSource edit{};
};
inline Ui &ui_state()
{
    static Ui u;
    return u;
}
inline Vec3 vec(TerrainPoint p)
{
    return {p.x, p.y, p.z};
}
inline TerrainPoint tp(Vec3 p)
{
    return {p.x, p.y, p.z};
}
inline bool same_source(const TerrainDecalSource &a, const TerrainDecalSource &b)
{
    auto same = [](TerrainPoint x, TerrainPoint y) {
        return x.x == y.x && x.y == y.y && x.z == y.z;
    };
    return same(a.hit, b.hit) && same(a.normal, b.normal) && same(a.axis, b.axis) && a.width == b.width &&
           a.height == b.height && a.surface_offset == b.surface_offset && a.texture == b.texture && a.tile == b.tile;
}
inline std::string size_text(double w, double h)
{
    char text[96];
    std::snprintf(text, sizeof text, "%.1f x %.1f", w, h);
    return text;
}
// The decal as its mesh maps the texture: cells split at every texture repeat (the ImGui sampler clamps, the game's
// wraps) and further until each cell is small on screen, so the affine ImGui triangles follow the perspective instead
// of shearing across 1 diagonal as the cursor moves. Returns the 4 projected corners for handles.
bool ghost(State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size, Vec3 hit, Vec3 normal, const DecalOptions &o,
           std::array<ImVec2, 4> *corners_out = nullptr)
{
    const auto n = normalized(normal);
    const auto axes = decal_axes(n, o);
    const auto center = hit + n * o.surface_offset;
    auto at = [&](double x, double y) {
        return center + axes[0] * (x * o.width * .5) + axes[1] * (y * o.height * .5);
    };
    std::array<ImVec2, 4> corner{};
    const double cx[4] = {-1, 1, 1, -1}, cy[4] = {-1, -1, 1, 1};
    bool valid = true;
    for (int i = 0; i < 4; ++i)
        valid &= project(s.camera, at(cx[i], cy[i]), origin, size, corner[i]);
    if (corners_out)
        *corners_out = corner;
    ImTextureID image{};
    if (!o.material.empty())
    {
        std::lock_guard lock(map_assets_mutex());
        if (const auto *binding = map_assets_get_material(o.material))
        {
            // Overlay-only use still counts as demand, so the streamer keeps the full image resident.
            ::rsr::tex_stream::request_binding(*binding, UINT32_MAX);
            image = reinterpret_cast<ImTextureID>(binding->texture_view());
        }
        else
            map_assets_request_material(o.material);
    }
    auto distance = [](ImVec2 a, ImVec2 b) {
        return std::hypot(a.x - b.x, a.y - b.y);
    };
    const double span[2] = {valid ? std::max(distance(corner[0], corner[1]), distance(corner[3], corner[2])) : 0.,
                            valid ? std::max(distance(corner[0], corner[3]), distance(corner[1], corner[2])) : 0.};
    const bool whole = o.uv_origin == std::array<double, 2>{} && o.uv_extent == std::array<double, 2>{1, 1};
    const double sides[2] = {o.width, o.height};
    std::vector<double> cuts[2];
    for (int k = 0; k < 2; ++k)
    {
        const double repeat =
            o.tile && whole && std::isfinite(o.texture_size[k]) && o.texture_size[k] > 0 ? sides[k] / o.texture_size[k]
                                                                                          : 1.;
        // Pieces of about 3 UI rows on screen keep the perspective error below a pixel; behind-camera corners
        // fall back to the per-repeat split alone.
        const double pieces = std::max(1., std::ceil(span[k] / studio_px(24)));
        auto &c = cuts[k];
        c.push_back(-1);
        // Repeat boundaries (uv = .5 + .5 x repeat is an integer) while a repeat is still a few pixels wide.
        if (repeat > 1 && (!valid || span[k] / repeat >= studio_px(4)))
            for (double m = std::floor(.5 - .5 * repeat) + 1; m < .5 + .5 * repeat; ++m)
                c.push_back((2 * m - 1) / repeat);
        c.push_back(1);
        std::vector<double> fine;
        const double step = 2. / pieces;
        for (std::size_t i = 0; i + 1 < c.size(); ++i)
        {
            const int split = std::max(1, int(std::ceil((c[i + 1] - c[i]) / step - 1e-9)));
            for (int j = 0; j < split; ++j)
                fine.push_back(c[i] + (c[i + 1] - c[i]) * j / split);
        }
        fine.push_back(1);
        c = std::move(fine);
        for (auto &x : c)
            x = .5 + .5 * x * repeat; // stored as UV from here on
        c.insert(c.begin(), repeat); // c[0] = repeat, c[1..] = UV cuts
    }
    const ImU32 tint = IM_COL32(255, 255, 255, 200);
    for (std::size_t i = 1; i + 1 < cuts[0].size(); ++i)
        for (std::size_t j = 1; j + 1 < cuts[1].size(); ++j)
        {
            const double u0 = cuts[0][i], u1 = cuts[0][i + 1], v0 = cuts[1][j], v1 = cuts[1][j + 1];
            auto local = [&](double u, int k) {
                return (u - .5) * 2 / cuts[k][0];
            };
            ImVec2 p[4];
            if (!project(s.camera, at(local(u0, 0), local(v0, 1)), origin, size, p[0]) ||
                !project(s.camera, at(local(u1, 0), local(v0, 1)), origin, size, p[1]) ||
                !project(s.camera, at(local(u1, 0), local(v1, 1)), origin, size, p[2]) ||
                !project(s.camera, at(local(u0, 0), local(v1, 1)), origin, size, p[3]))
                continue;
            if (!image)
            {
                draw->AddQuadFilled(p[0], p[1], p[2], p[3], IM_COL32(100, 190, 255, 36));
                continue;
            }
            const double fu = std::floor((u0 + u1) * .5), fv = std::floor((v0 + v1) * .5);
            const float a = float(u0 - fu), b = float(u1 - fu), c = float(v0 - fv), d = float(v1 - fv);
            draw->AddImageQuad(ImTextureRef(image), p[0], p[1], p[2], p[3], {a, c}, {b, c}, {b, d}, {a, d}, tint);
        }
    if (valid)
        draw->AddPolyline(corner.data(), 4, IM_COL32(113, 200, 255, 255), ImDrawFlags_Closed, 2);
    return valid;
}
// Cursor ray on the plane through `point` with normal `n`.
bool on_plane(const State &s, Vec3 ray, Vec3 point, Vec3 n, Vec3 &out)
{
    const double denominator = dot(ray, n);
    if (std::abs(denominator) < 1e-9)
        return false;
    const double t = dot(point - s.camera.eye, n) / denominator;
    if (!(t > 0) || !std::isfinite(t))
        return false;
    out = s.camera.eye + ray * t;
    return true;
}
// Decal tool in the viewport. Press and release in place: 1 decal at the tool size. Press and drag: the drag spans
// opposite corners on the pressed surface's plane with a live ghost (Shift keeps the texture's aspect).
void place_viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    auto &u = ui_state();
    auto &io = ImGui::GetIO();
    if (u.placing && (u.revision != s.editor.revision() ||
                      (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseReleased(ImGuiMouseButton_Left))))
    {
        u.placing = false;
        s.status = "Decal placement canceled because the map changed.";
    }
    if (!u.placing)
    {
        if (!hovered)
            return;
        auto hit = pick_surface(s.geometry(), s.camera.eye, ray, s.camera.forward());
        if (!hit.id || !s.geometry().surface_ids.contains(hit.id))
            return;
        if (dot(hit.normal, ray) > 0)
            hit.normal = hit.normal * -1;
        auto o = placement_decal_options(s, s.decal.width, s.decal.height);
        o.s_axis = decal_screen_axis(s, hit.normal);
        ghost(s, draw, origin, size, hit.position, hit.normal, o);
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            u.placing = true;
            u.anchor = hit.position;
            u.normal = normalized(hit.normal);
            u.s_axis = o.s_axis;
            u.press = io.MousePos;
            u.revision = s.editor.revision();
        }
        return;
    }
    auto o = placement_decal_options(s, s.decal.width, s.decal.height);
    o.s_axis = u.s_axis;
    Vec3 center = u.anchor, cursor{};
    const bool dragged = std::hypot(io.MousePos.x - u.press.x, io.MousePos.y - u.press.y) >= io.MouseDragThreshold &&
                         on_plane(s, ray, u.anchor, u.normal, cursor);
    if (dragged)
    {
        const auto axes = decal_axes(u.normal, o);
        const auto d = cursor - u.anchor;
        const double du = dot(d, axes[0]), dv = dot(d, axes[1]);
        double w = std::abs(du), h = std::abs(dv);
        const double tw = o.texture_size[0] > 0 ? o.texture_size[0] : s.decal.width,
                     th = o.texture_size[1] > 0 ? o.texture_size[1] : s.decal.height;
        // Shift, or a drag along 1 axis only, keeps the texture's own aspect.
        if (io.KeyShift || std::min(w / tw, h / th) < 1e-3 * std::max(w / tw, h / th))
        {
            const double scale = std::max(w / tw, h / th);
            w = scale * tw;
            h = scale * th;
        }
        o.width = std::max(w, .001);
        o.height = std::max(h, .001);
        center = u.anchor + axes[0] * (std::copysign(o.width, du) * .5) + axes[1] * (std::copysign(o.height, dv) * .5);
        ImVec2 at;
        if (project(s.camera, cursor, origin, size, at))
            draw->AddText({at.x + studio_px(14), at.y + studio_px(6)}, IM_COL32(255, 255, 255, 235),
                          size_text(o.width, o.height).c_str());
    }
    ghost(s, draw, origin, size, center, u.normal, o);
    if (!ImGui::IsMouseReleased(ImGuiMouseButton_Left))
        return;
    u.placing = false;
    ObjectId id{};
    std::string error;
    if (commit_viewport_decal(s, center, u.normal, o, id, error))
    {
        changed(s);
        s.status = "Decal placed, " + size_text(o.width, o.height) +
                   " units. Select it to resize or turn it with its handles. One undo removes it.";
    }
    else if (!error.empty())
        s.status = error;
}
const TerrainMesh *selected_decal(State &s)
{
    if (s.editor.selection().size() != 1)
        return nullptr;
    const auto id = s.editor.selection().front();
    for (const auto &t : s.editor.document().terrains)
        if (t.id == id)
            return t.kind == TerrainMeshKind::Decal && t.decal_source.valid ? &t : nullptr;
    return nullptr;
}
// Re-projects a placed decal from an edited projector record onto the current world surfaces (1 undo step).
bool reproject(State &s, const TerrainMesh &mesh, const TerrainDecalSource &source, std::string &error)
{
    if (s.rendered_revision != s.editor.revision())
    {
        error = "Wait for current map geometry before re-projecting the decal.";
        return false;
    }
    const auto options = decal_options(source, mesh.materials.empty() ? std::string{} : mesh.materials.front());
    TerrainMesh next;
    if (!project_decal(vec(source.hit), vec(source.normal), options, viewport_decal_query(s), next, error))
        return false;
    next.id = mesh.id;
    next.receives_decals = mesh.receives_decals;
    next.material_layers = mesh.material_layers;
    next.decal_source = source;
    if (!s.editor.replace_terrain(std::move(next), error))
        return false;
    changed(s);
    return true;
}
// Resize and turn handles on the selected placed decal: corners size both sides (Shift keeps the aspect), edge
// middles size 1 side, the knob past the top edge turns it about its normal. Returns true while it owns the click.
bool handles(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    auto &u = ui_state();
    const TerrainMesh *mesh = nullptr;
    if (s.authoring == AuthoringMode::None && !s.flying && !s.face_mode && !s.paint_mode && !s.sculpt_mode &&
        s.edit_ops.mode == ElementMode::Object && !s.edit_ops.overlays_hidden)
        mesh = selected_decal(s);
    if (!mesh || (u.handle >= 0 && (u.target != mesh->id || ImGui::IsKeyPressed(ImGuiKey_Escape, false))))
    {
        if (u.handle >= 0 && mesh)
            s.status = "Decal edit canceled.";
        u.handle = -1;
        if (!mesh)
            return false;
    }
    auto &io = ImGui::GetIO();
    const auto &source = u.handle >= 0 ? u.live : mesh->decal_source;
    const auto material = mesh->materials.empty() ? std::string{} : mesh->materials.front();
    const auto n = normalized(vec(source.normal)), a = normalized(vec(source.axis));
    const auto v = cross(a, n); // decal_axes' second axis: toward the image bottom
    const auto c = vec(source.hit);
    std::array<ImVec2, 4> corner{};
    if (u.handle >= 0)
        ghost(s, draw, origin, size, c, n, decal_options(source, material), &corner);
    else
    {
        const auto lift = n * source.surface_offset;
        const double cx[4] = {-1, 1, 1, -1}, cy[4] = {-1, -1, 1, 1};
        for (int i = 0; i < 4; ++i)
            if (!project(s.camera, c + lift + a * (cx[i] * source.width * .5) + v * (cy[i] * source.height * .5), origin,
                         size, corner[i]))
                return false;
        draw->AddPolyline(corner.data(), 4, IM_COL32(113, 200, 255, 255), ImDrawFlags_Closed, 2);
    }
    ImVec2 knob[9];
    for (int i = 0; i < 4; ++i)
    {
        knob[i] = corner[i];
        const auto &p = corner[i], &q = corner[(i + 1) % 4];
        knob[4 + i] = {(p.x + q.x) * .5f, (p.y + q.y) * .5f};
    }
    {
        // Turn knob: past the top edge's middle, away from the centre, at a fixed screen distance.
        const ImVec2 mid{(corner[0].x + corner[2].x) * .5f, (corner[0].y + corner[2].y) * .5f};
        ImVec2 out{knob[4].x - mid.x, knob[4].y - mid.y};
        const float length2 = std::max(1e-6f, std::hypot(out.x, out.y));
        knob[8] = {knob[4].x + out.x / length2 * studio_px(26), knob[4].y + out.y / length2 * studio_px(26)};
        draw->AddLine(knob[4], knob[8], IM_COL32(113, 200, 255, 255), 1.5f);
    }
    int hot = u.handle;
    if (hot < 0 && hovered)
    {
        float best = studio_px(8);
        for (int i = 0; i < 9; ++i)
            if (const float d = std::hypot(io.MousePos.x - knob[i].x, io.MousePos.y - knob[i].y); d <= best)
            {
                best = d;
                hot = i;
            }
    }
    const float r = studio_px(5);
    for (int i = 0; i < 9; ++i)
    {
        const ImU32 fill = i == hot ? IM_COL32(255, 196, 104, 255) : IM_COL32(240, 244, 250, 255);
        if (i == 8)
            draw->AddCircleFilled(knob[i], r * 1.2f, fill);
        else
            draw->AddRectFilled({knob[i].x - r, knob[i].y - r}, {knob[i].x + r, knob[i].y + r}, fill);
        draw->AddRect({knob[i].x - r, knob[i].y - r}, {knob[i].x + r, knob[i].y + r},
                      i == 8 ? 0 : IM_COL32(20, 28, 36, 255));
    }
    if (hot >= 0 && u.handle < 0)
        ImGui::SetMouseCursor(hot == 8 ? ImGuiMouseCursor_Hand
                              : hot < 4 ? ((hot & 1) ? ImGuiMouseCursor_ResizeNESW : ImGuiMouseCursor_ResizeNWSE)
                                        : ImGuiMouseCursor_ResizeAll);
    if (u.handle < 0)
    {
        if (hot < 0 || !ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            return false;
        Vec3 grab;
        if (!on_plane(s, ray, c, n, grab))
            return true;
        u.handle = hot;
        u.target = mesh->id;
        u.start = u.live = mesh->decal_source;
        u.grab = grab;
        return true;
    }
    Vec3 p;
    if (on_plane(s, ray, vec(u.start.hit), normalized(vec(u.start.normal)), p))
    {
        const auto &b = u.start;
        const auto bn = normalized(vec(b.normal)), ba = normalized(vec(b.axis)), bv = cross(ba, bn);
        const auto bc = vec(b.hit);
        auto next = b;
        if (u.handle == 8)
        {
            const double from = std::atan2(dot(u.grab - bc, bv), dot(u.grab - bc, ba)),
                         to = std::atan2(dot(p - bc, bv), dot(p - bc, ba)), turn = to - from;
            next.axis = tp(normalized(ba * std::cos(turn) + bv * std::sin(turn)));
            s.status = "Turn " + std::to_string(int(std::lround(turn * 57.29577951308232))) + " degrees";
        }
        else
        {
            // Handle sides: corners move both, edges 4 (top) 5 (right) 6 (bottom) 7 (left) move one.
            static constexpr int sx[8] = {-1, 1, 1, -1, 0, 1, 0, -1}, sy[8] = {-1, -1, 1, 1, -1, 0, 1, 0};
            const int hx = sx[u.handle], hy = sy[u.handle];
            const auto fixed = bc - ba * (hx * b.width * .5) - bv * (hy * b.height * .5);
            double w = hx ? std::max(.001, dot(p - fixed, ba) * hx) : b.width,
                   h = hy ? std::max(.001, dot(p - fixed, bv) * hy) : b.height;
            if (io.KeyShift)
            {
                const double scale = std::max(hx ? w / b.width : 0., hy ? h / b.height : 0.);
                w = b.width * scale;
                h = b.height * scale;
            }
            next.width = w;
            next.height = h;
            next.hit = tp(fixed + ba * (hx * w * .5) + bv * (hy * h * .5));
            s.status = "Size " + size_text(w, h);
        }
        u.live = next;
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
    {
        u.handle = -1;
        std::string error;
        const auto live = u.live;
        if (!same_source(live, u.start) && !reproject(s, *mesh, live, error))
            s.status = error;
        else if (!same_source(live, u.start))
            s.status = "Decal " + size_text(live.width, live.height) + " units. One undo restores it.";
    }
    return true;
}
// Materials whose MATL names `material` as one of their passes (format data from the material role index).
// Non-empty means `material` is only a pass: the engine draws it with its owner, alone it shows nothing.
inline std::vector<std::string> depth_pass_owners(const std::string &material)
{
    static rsr::map::MapMaterialRoleView view;
    rsr::map::map_material_roles(rsr::map::MapMaterialRole::Decal, view);
    if (material.empty() || !view.depth_pass_owners)
        return {};
    const auto found = view.depth_pass_owners->find(material);
    return found == view.depth_pass_owners->end() ? std::vector<std::string>{} : found->second;
}
inline std::string decal_material(const TerrainMesh &t)
{
    return t.materials.empty() ? std::string{} : t.materials.front();
}
// Gives placed decals another material as 1 undo step. The projection (positions, UVs) is material independent.
bool retarget(State &s, const std::vector<std::pair<ObjectId, std::string>> &changes, std::string &error)
{
    std::vector<TerrainMesh> next;
    for (const auto &[id, material] : changes)
        for (const auto &t : s.editor.document().terrains)
            if (t.id == id && t.kind == TerrainMeshKind::Decal)
            {
                auto copy = t;
                if (copy.materials.empty())
                    copy.materials.push_back(material);
                else
                    copy.materials.front() = material;
                next.push_back(std::move(copy));
            }
    if (next.empty() || !s.editor.replace_objects({}, std::move(next), error))
        return false;
    changed(s);
    return true;
}
// Placed decals authored with a depth-only material whose visible material is determined by the asset data (exactly
// 1 owner), and the count of those that need a choice (several owners).
struct DepthPassDecals
{
    std::vector<std::pair<ObjectId, std::string>> fixable;
    std::size_t ambiguous{};
};
DepthPassDecals depth_pass_decals(State &s)
{
    DepthPassDecals out;
    for (const auto &t : s.editor.document().terrains)
        if (t.kind == TerrainMeshKind::Decal)
        {
            const auto owners = depth_pass_owners(decal_material(t));
            if (owners.size() == 1)
                out.fixable.push_back({t.id, owners.front()});
            else if (owners.size() > 1)
                ++out.ambiguous;
        }
    return out;
}
// Warning plus 1-click repair for every placed decal that uses a depth-only material. Draws nothing when none do.
void depth_pass_decal_notice(State &s)
{
    const auto found = depth_pass_decals(s);
    const auto total = found.fixable.size() + found.ambiguous;
    if (!total)
        return;
    const auto text = std::to_string(total) + (total == 1 ? " placed decal uses" : " placed decals use") +
                      " a material that is only a render pass of another one, so the decal is invisible in game.";
    rsr::ui::hint_box(text.c_str());
    if (!found.fixable.empty())
    {
        const auto label = "Use the visible material on " + std::to_string(found.fixable.size()) +
                           (found.fixable.size() == 1 ? " decal" : " decals");
        if (ImGui::Button(label.c_str(), {-1, 0}))
        {
            std::string error;
            s.status = retarget(s, found.fixable, error)
                           ? "Decals now use their visible material. One undo restores them."
                           : (error.empty() ? std::string("No decal changed.") : error);
        }
    }
    if (found.ambiguous)
        tool_kit::tip("Some depth pass materials belong to several materials. Select those decals to choose one.");
}
// Numeric size, rotation and texture repeat of the selected placed decal. Values apply when the field is released
// (1 undo step per edit, not 1 per dragged frame).
void details(State &s)
{
    const auto *mesh = selected_decal(s);
    if (!mesh)
        return;
    namespace tk = tool_kit;
    auto &u = ui_state();
    if (u.edit_target != mesh->id || !u.editing)
    {
        u.edit = mesh->decal_source;
        u.edit_target = mesh->id;
    }
    const auto material = decal_material(*mesh);
    {
        auto picked = material;
        if (tk::material_picker("decal-edit-material", "Choose decal", picked, tk::MaterialRole::Decal) &&
            picked != material)
        {
            std::string error;
            s.status = retarget(s, {{mesh->id, picked}}, error) ? "Decal material changed. One undo restores it."
                                                                 : error;
            return; // the mesh pointer is stale after the replacement
        }
        const auto owners = depth_pass_owners(material);
        if (!owners.empty())
        {
            rsr::ui::hint_box("This material is only a render pass of another one, so the decal is invisible in game.");
            for (const auto &owner : owners)
                if (ImGui::Button(("Use " + tool_kit::leaf(owner)).c_str(), {-1, 0}))
                {
                    std::string error;
                    s.status = retarget(s, {{mesh->id, owner}}, error)
                                   ? "Decal material changed. One undo restores it."
                                   : error;
                    return;
                }
        }
    }
    constexpr double most = std::numeric_limits<double>::max();
    bool edited = tk::values("Size (u)", "##decal-edit-size",
                             {{"W %.1f", &u.edit.width, 1, .001, most}, {"H %.1f", &u.edit.height, 1, .001, most}});
    auto options = decal_options(u.edit, material);
    double degrees = options.rotation_degrees;
    if (tk::value("Rotation (deg)", "##decal-edit-turn", degrees, 1, -360, 360, "%.1f"))
    {
        options.rotation_degrees = degrees;
        u.edit.axis = tp(decal_axes(vec(u.edit.normal), options)[0]);
        edited = true;
    }
    edited |= tk::toggle("Repeat texture", u.edit.tile,
                         "On: a decal larger than its texture repeats the image. Off: the image spans the decal once.");
    edited |= tk::values("Texture size (u)", "##decal-edit-texture",
                         {{"W %.1f", &u.edit.texture[0], 1, 0, most, "World size of 1 texture repeat (0: whole decal)"},
                          {"H %.1f", &u.edit.texture[1], 1, 0, most, "World size of 1 texture repeat (0: whole decal)"}});
    if (ImGui::Button("Size from material", {-1, 0}))
    {
        std::array<double, 2> natural{};
        if (decal_texture_size(s, material, natural))
        {
            u.edit.width = u.edit.texture[0] = natural[0];
            u.edit.height = u.edit.texture[1] = natural[1];
            edited = true;
        }
        else
            s.status = "Material size is not loaded yet. Try again in a moment.";
    }
    tk::tip("Texture scale in the Decal tool sets the world size per texture pixel");
    u.editing |= edited;
    if (u.editing && !ImGui::IsAnyItemActive())
    {
        u.editing = false;
        std::string error;
        if (!same_source(u.edit, mesh->decal_source))
        {
            if (reproject(s, *mesh, u.edit, error))
                s.status = "Decal " + size_text(u.edit.width, u.edit.height) + " units. One undo restores it.";
            else
                s.status = error;
        }
    }
}
}

// Blend painting UI (approved design: brand/module_layouts/blendpaint_mockup): the Paint materials panel, the viewport
// brush, eyedropper and amounts view, and the picker drawer that materials, models and light colours share.
// Included by map_editor_authoring.inl; declarations used elsewhere are in map_editor_internal.hpp.
float studio_header_height(float width); // map_editor_viewport_hud.inl
namespace blend_paint
{
namespace tk = tool_kit;
namespace kit = rsr::ui;
constexpr std::size_t capacity = std::tuple_size_v<decltype(TerrainVertex::material_weights)>;
// One colour per layer slot in the Amounts view (panel rows and viewport).
constexpr std::array<ImU32, capacity> layer_colours{IM_COL32(224, 178, 90, 255), IM_COL32(224, 101, 90, 255),
                                                    IM_COL32(107, 196, 109, 255), IM_COL32(90, 162, 232, 255)};
constexpr ImU32 ring_colour = IM_COL32(255, 255, 255, 235), erase_colour = IM_COL32(255, 154, 122, 255),
                star_colour = IM_COL32(255, 211, 92, 255);

// A list the drawer browses, with what the user keeps of it (saved with the editor settings).
struct Shelf
{
    std::set<std::string, std::less<>> favourites;
    std::vector<std::string> recent; // newest first
    std::string category = "All", find, focus;
    std::uint64_t serial = 0; // changes with favourites and recent
    // Filtered names, rebuilt only when one of their inputs changes.
    std::vector<std::string> shown;
    std::string key;
};
enum class Open
{
    None,
    Material,
    Model,
    Colour
};
enum class PickUp
{
    Material,
    Blend,
    Amount
};
struct Share
{
    std::string name;
    float amount = 0;
};
// A saved brush: what it paints and how.
struct Setup
{
    std::string name;
    std::vector<Share> materials; // more than 1: a blend
    int mode = 0, falloff = 0;
    double amount = 1, radius = 1, strength = 1, hardness = 0;
    bool square = false, projected = false;
};
// The latest call of a material, model or colour field: the drawer works for the field that opened it.
struct Field
{
    std::string owner, title, material, model, picked;
    tk::MaterialRole role = tk::MaterialRole::World;
    int frame = -1;
    ImGuiID window = 0; // panel the field is in
    ID3D11Device *device = nullptr;
    std::array<float, 3> rgb{}, before{}, edited{};
    bool has_edit = false, in_popup = false;
    std::function<std::vector<MapColour>()> colours;
};
struct Runtime
{
    std::string material;     // what the brush paints, by name: it follows the user from terrain to terrain
    std::vector<Share> blend; // more than 1 entry: a picked up blend, strongest first
    double amount = 1;        // Paint up to
    std::array<Shelf, rsr::map::kMapMaterialRoles> materials; // by MaterialRole: each role has its own lists
    Shelf models, colours;
    std::vector<Setup> setups;
    std::string setup_name;
    bool offer_close = false, close_asked = false; // Close in the panel's title row, for a host that can close it
    Open open = Open::None;
    std::string owner; // field the drawer is open for; empty: the brush's own material drawer
    float drawer = 0;  // height taken from the viewport this frame, where there are no docks
    bool raise = false; // the panel comes to the front of its dock once
    bool titled = true, closable = true, movable = false; // what the picker's own head shows: a tab may have it already
    ImRect panel{};     // inside of the docked panel, and when it was measured
    int panel_frame = -1;
    Field field;
    bool eyedropper = false; // switched on by a button; Alt turns it on while held
    int pick_up = int(PickUp::Material);
    int amounts = 0; // viewport view: 0 Materials, 1 Amounts
    std::string replacing; // new material waiting for a layer to replace, on terrain replace_on
    ObjectId replace_on{};
    ObjectId listed{}; // terrain the panel lists while none is selected: the one last under the brush
    std::optional<FaceRef> brush_face; // clicked brush face the "not terrain" card is about
    ImVec2 card{};
    bool press_used = false;
    bool field_eyedropper = false;
    // The viewport as field_drawer() last saw it: a field inside a popup draws its own drawer over it.
    State *stage = nullptr;
    ImVec2 stage_origin{}, stage_size{};
    int stage_frame = -1;
    std::vector<MapColour> map_colours;
    std::uint64_t map_colours_revision = ~0ull;
    float hue = 0, saturation = 0, value = 0;
};
Runtime &rt()
{
    static Runtime r;
    return r;
}

// The brush paints world materials.
Shelf &world_shelf()
{
    return rt().materials[std::size_t(tk::MaterialRole::World)];
}

// ------------------------------------------------------------------ saved favourites, recent and presets
// Every list the drawer keeps, by its settings section.
std::vector<std::pair<const char *, Shelf *>> shelves()
{
    auto &r = rt();
    constexpr const char *roles[] = {"Any materials", "Decals", "Water", "Materials"}; // MaterialRole order
    static_assert(std::size(roles) == rsr::map::kMapMaterialRoles);
    std::vector<std::pair<const char *, Shelf *>> out;
    for (std::size_t i = 0; i < std::size(roles); ++i)
        out.emplace_back(roles[i], &r.materials[i]);
    out.emplace_back("Models", &r.models);
    out.emplace_back("Colours", &r.colours);
    return out;
}
void touch(Shelf &shelf)
{
    ++shelf.serial;
    ImGui::MarkIniSettingsDirty();
}
void remember(Shelf &shelf, const std::string &name)
{
    if (name.empty() || (!shelf.recent.empty() && shelf.recent.front() == name))
        return;
    std::erase(shelf.recent, name);
    shelf.recent.insert(shelf.recent.begin(), name);
    touch(shelf);
}
void initialize_preferences()
{
    if (!ImGui::GetCurrentContext() || ImGui::FindSettingsHandler("ReSourcePaintPicker"))
        return;
    ImGuiSettingsHandler handler;
    handler.TypeName = "ReSourcePaintPicker";
    handler.TypeHash = ImHashStr(handler.TypeName);
    handler.ReadOpenFn = [](ImGuiContext *, ImGuiSettingsHandler *, const char *name) -> void * {
        const std::string_view section(name);
        if (section == "Presets")
        {
            rt().setups.clear();
            return &rt().setups;
        }
        for (const auto &[title, shelf] : shelves())
            if (section == title)
            {
                shelf->favourites.clear();
                shelf->recent.clear();
                ++shelf->serial;
                return shelf;
            }
        return nullptr;
    };
    handler.ReadLineFn = [](ImGuiContext *, ImGuiSettingsHandler *, void *entry, const char *line) {
        const std::string_view text(line);
        if (entry == &rt().setups)
        {
            auto &setups = rt().setups;
            constexpr std::string_view name = "Name=";
            if (text.starts_with(name) && text.size() > name.size())
                setups.emplace_back().name = text.substr(name.size());
            if (setups.empty())
                return;
            auto &setup = setups.back();
            int square = 0, projected = 0, at = 0;
            float amount = 0;
            if (std::sscanf(line, "Brush=%d %lf %lf %lf %lf %d %d %d", &setup.mode, &setup.amount, &setup.radius,
                            &setup.strength, &setup.hardness, &setup.falloff, &square, &projected) == 8)
            {
                setup.square = square != 0;
                setup.projected = projected != 0;
            }
            else if (std::sscanf(line, "Material=%f %n", &amount, &at) == 1 && at > 0 && line[at] &&
                     setup.materials.size() < capacity)
                setup.materials.push_back({line + at, amount});
            return;
        }
        auto &shelf = *static_cast<Shelf *>(entry);
        constexpr std::string_view favourite = "Favourite=", recent = "Recent=";
        if (text.starts_with(favourite) && text.size() > favourite.size())
            shelf.favourites.emplace(text.substr(favourite.size()));
        else if (text.starts_with(recent) && text.size() > recent.size())
            shelf.recent.emplace_back(text.substr(recent.size()));
    };
    handler.WriteAllFn = [](ImGuiContext *, ImGuiSettingsHandler *, ImGuiTextBuffer *out) {
        for (const auto &[section, shelf] : shelves())
        {
            if (shelf->favourites.empty() && shelf->recent.empty())
                continue;
            out->appendf("[ReSourcePaintPicker][%s]\n", section);
            for (const auto &name : shelf->favourites)
                out->appendf("Favourite=%s\n", name.c_str());
            for (const auto &name : shelf->recent)
                out->appendf("Recent=%s\n", name.c_str());
            out->append("\n");
        }
        if (rt().setups.empty())
            return;
        out->append("[ReSourcePaintPicker][Presets]\n");
        for (const auto &setup : rt().setups)
        {
            out->appendf("Name=%s\nBrush=%d %.9g %.9g %.9g %.9g %d %d %d\n", setup.name.c_str(), setup.mode, setup.amount,
                         setup.radius, setup.strength, setup.hardness, setup.falloff, int(setup.square),
                         int(setup.projected));
            for (const auto &share : setup.materials)
                out->appendf("Material=%.9g %s\n", double(share.amount), share.name.c_str());
        }
        out->append("\n");
    };
    ImGui::AddSettingsHandler(&handler);
}

// ------------------------------------------------------------------ terrain layers
const TerrainMesh *surface(const State &s, ObjectId id)
{
    if (id)
        for (const auto &terrain : s.editor.document().terrains)
            if (terrain.id == id && terrain.kind == TerrainMeshKind::Surface)
                return &terrain;
    return nullptr;
}
std::vector<std::string> layers_of(const TerrainMesh &mesh)
{
    auto layers = mesh.material_layers;
    if (layers.empty() && !mesh.materials.empty())
        layers.push_back(mesh.materials.front());
    return layers;
}
int layer_index(const std::vector<std::string> &layers, std::string_view name)
{
    const auto at = std::find(layers.begin(), layers.end(), name);
    return at == layers.end() ? -1 : int(at - layers.begin());
}
void stop_replacing()
{
    rt().replacing.clear();
    rt().replace_on = {};
}
// Paint with 1 material.
void hold(const std::string &name)
{
    auto &r = rt();
    r.material = name;
    r.blend.clear();
    stop_replacing();
    remember(world_shelf(), name);
}
bool apply_layers(State &s, ObjectId id, const std::vector<std::string> &layers)
{
    finish_material_stroke(s);
    std::string error;
    if (s.editor.set_terrain_material_layers(id, layers, error))
    {
        changed(s);
        return true;
    }
    if (!error.empty())
        s.status = error;
    return false;
}
// Gives layer index another material; the painted amounts stay.
bool replace_layer(State &s, const TerrainMesh &mesh, std::size_t index, const std::string &name)
{
    finish_material_stroke(s);
    auto next = mesh;
    next.material_layers = layers_of(mesh);
    if (index >= next.material_layers.size() || layer_index(next.material_layers, name) >= 0)
        return false;
    const auto old = std::exchange(next.material_layers[index], name);
    std::string error;
    if (!s.editor.replace_terrain(std::move(next), error))
    {
        s.status = error;
        return false;
    }
    changed(s);
    s.status = tk::leaf(name) + " took the place of " + tk::leaf(old);
    return true;
}
std::vector<std::string> brush_materials()
{
    const auto &r = rt();
    std::vector<std::string> names;
    if (r.blend.empty())
    {
        if (!r.material.empty())
            names.push_back(r.material);
    }
    else
        for (const auto &share : r.blend)
            names.push_back(share.name);
    return names;
}
// Makes the terrain hold every material the brush paints. False when the stroke has to wait: a layer was just added
// (its own undo step, the surface is rebuilt with it) or the user has to choose a layer to replace.
bool ready_layers(State &s, const TerrainMesh &mesh)
{
    auto &r = rt();
    auto layers = layers_of(mesh);
    std::string added;
    for (const auto &name : brush_materials())
    {
        if (layer_index(layers, name) >= 0)
            continue;
        if (layers.size() >= capacity)
        {
            r.replacing = name;
            r.replace_on = mesh.id;
            s.editor.select(mesh.id);
            selection_changed(s);
            s.status = "This terrain already has " + std::to_string(capacity) + " materials. Choose one to replace.";
            return false;
        }
        layers.push_back(name);
        added += (added.empty() ? "" : " and ") + tk::leaf(name);
    }
    if (layers == mesh.material_layers)
        return true;
    s.editor.select(mesh.id);
    if (apply_layers(s, mesh.id, layers) && !added.empty())
        s.status = "Added " + added + " to this terrain";
    return false;
}
// What a terrain's layers cover, measured once per edit and never during a stroke.
struct Measure
{
    ObjectId id{};
    std::uint64_t revision = ~0ull;
    std::array<double, 4> share{};
    std::size_t mixed = 0;
    std::vector<TerrainMaterialWeightChange> fix;
};
const Measure &measure(const State &s, const TerrainMesh &mesh)
{
    static Measure m;
    if (m.id != mesh.id || (m.revision != s.editor.revision() && !s.material_stroke))
    {
        m.id = mesh.id;
        m.revision = s.editor.revision();
        m.share = terrain_material_coverage(mesh);
        m.mixed = mesh.material_layers.size() > 2 ? terrain_mixed_triangles(mesh) : 0;
        m.fix.clear();
        if (m.mixed)
            m.fix = terrain_keep_top_two(mesh);
    }
    return m;
}
// Materials at a picked spot, strongest first. A brush face gives its own material.
std::vector<Share> spot(const State &s, const PickResult &hit)
{
    std::vector<Share> out;
    if (const auto *mesh = surface(s, hit.id))
    {
        const auto layers = layers_of(*mesh);
        std::array<float, 4> weights{};
        if (!terrain_material_weights_at(*mesh, hit.mesh ? hit.face_index : mesh->triangles.size(),
                                         {hit.position.x, hit.position.y, hit.position.z}, weights))
            return out;
        for (std::size_t i = 0; i < layers.size(); ++i)
            if (weights[i] > terrain_visible_weight)
                out.push_back({layers[i], weights[i]});
        std::stable_sort(out.begin(), out.end(), [](const Share &a, const Share &b) { return a.amount > b.amount; });
    }
    else if (hit.brush_face())
        for (const auto &entity : s.editor.document().entities)
            for (const auto &brush : entity.brushes)
                if (brush.id == hit.id && hit.face_index < brush.faces.size())
                    out.push_back({brush.faces[hit.face_index].material, 1.f});
    return out;
}
void pick_up(State &s, std::vector<Share> found)
{
    if (found.empty())
        return;
    auto &r = rt();
    hold(found.front().name);
    const auto name = tk::leaf(found.front().name);
    switch (PickUp(r.pick_up))
    {
    case PickUp::Material:
        s.status = "Painting with " + name;
        break;
    case PickUp::Amount:
        r.amount = std::clamp(double(found.front().amount), .01, 1.);
        s.status = "Painting " + name + " up to " + std::to_string(int(std::lround(r.amount * 100))) + "%";
        break;
    case PickUp::Blend:
        if (found.size() > 2)
            found.resize(2); // the game draws 2 materials in one spot
        if (found.size() == 2)
        {
            const float sum = found[0].amount + found[1].amount;
            for (auto &share : found)
                share.amount /= sum;
            r.blend = std::move(found);
            s.status = "Painting with this blend";
        }
        else
            s.status = "Painting with " + name;
        break;
    }
}

// ------------------------------------------------------------------ drawing helpers
ImTextureRef texture(void *view)
{
    return ImTextureRef(reinterpret_cast<ImTextureID>(view));
}
ImU32 mixed(ImU32 a, ImU32 b, float amount)
{
    return ImGui::ColorConvertFloat4ToU32(
        ImLerp(ImGui::ColorConvertU32ToFloat4(a), ImGui::ColorConvertU32ToFloat4(b), amount));
}
// Accent text: readable on the dark panel and on the soft accent fill.
ImU32 accent_text()
{
    return mixed(kit::tok().accent, IM_COL32_WHITE, .38f);
}
void thumb(ImDrawList *d, ImVec2 p, float side, const std::string &name, float rounding,
           const std::filesystem::path &provider = {})
{
    const auto &t = kit::tok();
    const auto tile = tk::material_thumbnail(name, side, provider);
    if (tile.image)
        d->AddImageRounded(texture(tile.image), p, {p.x + side, p.y + side}, {0, 0}, {1, 1}, IM_COL32_WHITE, rounding);
    else
    {
        d->AddRectFilled(p, {p.x + side, p.y + side}, t.raised, rounding);
        kit::draw_icon(d, kit::Icon::Material, {p.x + side / 2, p.y + side / 2}, side / 2, t.dim);
        if (tile.missing)
            d->AddLine({p.x + side / 4, p.y + side * 3 / 4}, {p.x + side * 3 / 4, p.y + side / 4}, t.err,
                       2 * kit::met().scale);
    }
}
void star(ImDrawList *d, ImVec2 centre, float radius, ImU32 fill)
{
    ImVec2 points[10];
    for (int i = 0; i < 10; ++i)
    {
        const float angle = float(i) * IM_PI / 5 - IM_PI / 2, reach = i % 2 ? radius * .45f : radius;
        points[i] = {centre.x + std::cos(angle) * reach, centre.y + std::sin(angle) * reach};
    }
    d->AddConcavePolyFilled(points, 10, fill);
}
// Selection: an accent ring with a gap in the panel colour between it and the tile.
void ring(ImDrawList *d, ImVec2 p, ImVec2 q, float rounding)
{
    const float gap = 3 * kit::met().scale, line = 2 * kit::met().scale;
    d->AddRect({p.x - gap, p.y - gap}, {q.x + gap, q.y + gap}, kit::tok().accent, rounding + gap, 0, line);
}
// Raised button with its content on the left; "##" labels show the icon alone. on: its drawer or mode is open.
bool action(const char *label, kit::Icon icon, bool on, float width, kit::Icon tail = kit::Icon::None)
{
    const auto &t = kit::tok();
    const float height = studio_px(36), pad = studio_px(12), glyph = ImGui::GetFontSize() * .85f;
    const auto p = ImGui::GetCursorScreenPos();
    const char *end = ImGui::FindRenderedTextEnd(label);
    const bool pressed = ImGui::InvisibleButton(label, {std::max(1.f, width), height});
    const bool over = ImGui::IsItemHovered();
    auto *d = ImGui::GetWindowDrawList();
    const ImVec2 q{p.x + width, p.y + height};
    d->AddRectFilled(p, q, on ? t.accent_soft : over ? t.hover : t.raised, studio_px(6));
    const ImU32 ink = ImGui::GetColorU32(on ? accent_text() : t.text);
    if (end == label)
    {
        kit::draw_icon(d, icon, {(p.x + q.x) / 2, (p.y + q.y) / 2}, glyph, ink);
        return pressed;
    }
    float x = p.x + pad;
    if (icon != kit::Icon::None)
    {
        kit::draw_icon(d, icon, {x + glyph / 2, (p.y + q.y) / 2}, glyph, ink);
        x += glyph + studio_px(8);
    }
    const float right = q.x - pad - (tail == kit::Icon::None ? 0 : glyph + studio_px(8));
    kit::text_fit(d, {x, p.y + (height - ImGui::GetTextLineHeight()) / 2}, right, ink, label, end);
    if (tail != kit::Icon::None)
        kit::draw_icon(d, tail, {q.x - pad - glyph / 2, (p.y + q.y) / 2}, glyph, t.dim);
    return pressed;
}
float action_width(const char *label, bool icon, bool tail = false)
{
    const float glyph = ImGui::GetFontSize() * .85f + studio_px(8);
    // 1 spare pixel: rounding on an exact fit must not cut the last letters.
    return std::ceil(ImGui::CalcTextSize(label, nullptr, true).x + studio_px(24) + (icon ? glyph : 0) + (tail ? glyph : 0)) + 1;
}
bool segments(const char *id, int &value, const char *const *labels, int count, const kit::Icon *icons = nullptr,
              const char *const *tips = nullptr)
{
    kit::MetricsScope tall;
    tall.values().control_h = studio_px(40);
    return kit::segmented(id, &value, labels, count, icons, tips, std::max(1.f, ImGui::GetContentRegionAvail().x));
}
// Slider drawn as a track, its filled part and a round knob. Dragging, keys and typing (Ctrl+click) are ImGui's own.
bool track(const char *id, double &value, double low, double high, const char *format, ImGuiSliderFlags flags,
           float width, float height)
{
    const auto &t = kit::tok();
    const float s = kit::met().scale, knob = studio_px(16), bar = studio_px(6);
    const bool typing = ImGui::TempInputIsActive(ImGui::GetCurrentWindow()->GetID(id));
    const auto p = ImGui::GetCursorScreenPos();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        {ImGui::GetStyle().FramePadding.x, std::max(0.f, (height - ImGui::GetFontSize()) / 2)});
    ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, knob);
    constexpr ImGuiCol hidden[] = {ImGuiCol_FrameBg,    ImGuiCol_FrameBgHovered,   ImGuiCol_FrameBgActive,
                                   ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive, ImGuiCol_Text,
                                   ImGuiCol_Border};
    if (!typing)
        for (const auto colour : hidden)
            ImGui::PushStyleColor(colour, IM_COL32_BLACK_TRANS);
    ImGui::SetNextItemWidth(width);
    const bool edited = ImGui::SliderScalar(id, ImGuiDataType_Double, &value, &low, &high, format,
                                            flags | ImGuiSliderFlags_AlwaysClamp);
    if (!typing)
        ImGui::PopStyleColor(int(std::size(hidden)));
    ImGui::PopStyleVar(2);
    if (typing || !(high > low))
        return edited;
    const double part = flags & ImGuiSliderFlags_Logarithmic ? std::log(value / low) / std::log(high / low)
                                                             : (value - low) / (high - low);
    // The knob is centred where ImGui puts its own grab.
    const float left = p.x + 2 + knob / 2, right = p.x + width - 2 - knob / 2, y = p.y + height / 2,
                x = left + (right - left) * float(std::clamp(part, 0., 1.));
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled({p.x, y - bar / 2}, {p.x + width, y + bar / 2}, ImGui::GetColorU32(t.bg), bar / 2);
    d->AddRect({p.x, y - bar / 2}, {p.x + width, y + bar / 2}, ImGui::GetColorU32(t.hover), bar / 2, 0, s);
    d->AddRectFilled({p.x, y - bar / 2}, {x, y + bar / 2}, ImGui::GetColorU32(t.accent), bar / 2);
    d->AddCircleFilled({x, y}, knob / 2, ImGui::GetColorU32(ImGui::IsItemActive() || ImGui::IsItemHovered()
                                                                 ? mixed(t.accent, IM_COL32_WHITE, .15f)
                                                                 : t.accent));
    return edited;
}
// Name, track and value on one line.
bool slider_row(const char *label, const char *id, double &value, double low, double high, const char *format,
                ImGuiSliderFlags flags, const char *tooltip)
{
    const float height = studio_px(32), gap = studio_px(10), names = studio_px(104), values = studio_px(66);
    const auto p = ImGui::GetCursorScreenPos();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x),
                room = std::max(studio_px(40), width - names - values - gap * 2),
                line = p.y + (height - ImGui::GetTextLineHeight()) / 2;
    ImGui::BeginGroup();
    ImGui::SetCursorScreenPos({p.x + names + gap, p.y});
    const bool edited = track(id, value, low, high, format, flags, room, height);
    tk::tip(tooltip);
    auto *d = ImGui::GetWindowDrawList();
    kit::text_fit(d, {p.x, line}, p.x + names, ImGui::GetColorU32(ImGuiCol_Text), label);
    char text[32];
    std::snprintf(text, sizeof text, format, value);
    d->AddText({p.x + names + room + gap * 2 + std::max(0.f, values - ImGui::CalcTextSize(text).x), line},
               ImGui::GetColorU32(ImGuiCol_Text), text);
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy({width, height});
    ImGui::EndGroup();
    return edited;
}
// Percent slider over a 0..1 value.
bool percent(const char *label, const char *id, double &value, double low, double high, const char *tooltip)
{
    double shown = value * 100;
    const bool edited = slider_row(label, id, shown, low * 100, high * 100, "%.0f%%", 0, tooltip);
    if (edited)
        value = shown / 100;
    return edited;
}
// Amber note, with an optional button on the right. True when the button was pressed.
bool note(const std::string &text, const char *button = nullptr)
{
    const auto &t = kit::tok();
    const float across = studio_px(11), down = studio_px(9);
    const auto p = ImGui::GetCursorScreenPos();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x), press = button ? action_width(button, false) : 0,
                wrap = std::max(1.f, width - across * 2 - (button ? press + across : 0));
    const auto extent = ImGui::CalcTextSize(text.c_str(), nullptr, false, wrap);
    const float height = std::max(extent.y, button ? studio_px(36) : 0) + down * 2;
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, {p.x + width, p.y + height}, kit::with_alpha(t.warn, .14f), studio_px(6));
    d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {p.x + across, p.y + (height - extent.y) / 2}, t.text, text.c_str(),
               nullptr, wrap);
    bool pressed = false;
    if (button)
    {
        ImGui::SetCursorScreenPos({p.x + width - across - press, p.y + (height - studio_px(36)) / 2});
        pressed = action(button, kit::Icon::None, false, press);
        ImGui::SetCursorScreenPos(p);
    }
    ImGui::Dummy({width, height});
    return pressed;
}
void heading_text(const char *text)
{
    kit::push_font_semibold();
    ImGui::TextUnformatted(text);
    kit::pop_font();
}
// A child window over the viewport image: the image is not hovered under it, so clicks there never paint.
class Overlay
{
    ImGuiWindow *host_;
    ImVec2 cursor_, extent_;
    ImGuiWindow *popup_;

  public:
    // The popup the current window belongs to, if any.
    static ImGuiWindow *popup()
    {
        const auto &stack = ImGui::GetCurrentContext()->CurrentWindowStack;
        for (int i = stack.Size; i-- > 0;)
            if (stack[i].Window->Flags & ImGuiWindowFlags_Popup)
                return stack[i].Window;
        return nullptr;
    }
    Overlay(const char *id, ImVec2 at, ImVec2 size, float padding, ImU32 background, float rounding)
        : host_(ImGui::GetCurrentWindow()), cursor_(host_->DC.CursorPos), extent_(host_->DC.CursorMaxPos), popup_(popup())
    {
        if (popup_)
        {
            // A child would be cut off at the popup's edge. A window begun inside the popup belongs to it, so using
            // it does not close the popup.
            ImGui::SetNextWindowPos(at);
            ImGui::SetNextWindowSize(size);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, padding));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, rounding);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
            ImGui::PushStyleColor(ImGuiCol_WindowBg, background);
            ImGui::Begin(id, nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse |
                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus |
                             (size.x <= 0 || size.y <= 0 ? ImGuiWindowFlags_AlwaysAutoResize : 0));
            ImGui::PopStyleColor();
            ImGui::PopStyleVar(4);
            if (ImGui::IsWindowAppearing())
                ImGui::BringWindowToDisplayBehind(ImGui::GetCurrentWindow(), popup_);
            return;
        }
        ImGui::SetCursorScreenPos(at);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, padding));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, rounding);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, background);
        ImGuiChildFlags flags = ImGuiChildFlags_AlwaysUseWindowPadding;
        if (size.x <= 0)
            flags |= ImGuiChildFlags_AutoResizeX;
        if (size.y <= 0)
            flags |= ImGuiChildFlags_AutoResizeY;
        ImGui::BeginChild(id, size, flags, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
    }
    ~Overlay()
    {
        if (popup_)
        {
            ImGui::End();
            return;
        }
        ImGui::EndChild();
        // The overlay takes no room in the viewport window's own layout.
        host_->DC.CursorPos = cursor_;
        host_->DC.CursorMaxPos = extent_;
        host_->DC.IsSetPos = false;
    }
    Overlay(const Overlay &) = delete;
    Overlay &operator=(const Overlay &) = delete;
};
// Nothing shows the field right now only because the picker shares its dock and is in front of it.
bool field_behind_picker()
{
    const auto *own = ImGui::FindWindowByID(rt().field.window);
    const auto *picker = ImGui::FindWindowByName(map_layout::panel_info(MapPanel::Picker).window);
    return own && picker && own->WasActive && own->DockNode && own->DockNode == picker->DockNode && !own->DockTabIsVisible;
}
bool field_live()
{
    const auto &r = rt();
    return r.field.owner == r.owner && (r.field.frame >= ImGui::GetFrameCount() - 1 || field_behind_picker());
}
// Whether anything uses the picker: the brush, or the field it was opened from.
bool picker_open(const State &s)
{
    const auto &r = rt();
    return r.open != Open::None && (r.owner.empty() ? s.material_paint_mode : field_live());
}
// The picker is a dock panel (MapPanel::Picker). Where there are no docks it takes the bottom of the viewport instead:
// size in viewport() and field_drawer() is what is left above it.
float reserve_drawer(const State &s, float available)
{
    auto &r = rt();
    const bool docks = ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_DockingEnable;
    r.drawer = !docks && picker_open(s) ? std::floor(std::min(studio_px(470), available * 3 / 5)) : 0;
    return r.drawer;
}
// A line of keys and what they do at the bottom of the viewport.
void key_hints(ImDrawList *d, ImVec2 origin, ImVec2 size, std::initializer_list<std::pair<std::string, const char *>> keys)
{
    const auto &t = kit::tok();
    const bool floating = map_layout::floating() && !layout_rt.hide_all;
    const float bottom = origin.y + size.y - studio_px(rt().open != Open::None ? 10 : floating ? 194 : 38), pad = studio_px(14),
                gap = studio_px(20), after = studio_px(7), height = ImGui::GetTextLineHeight() + studio_px(12);
    auto key_width = [](const std::string &key) {
        kit::push_font_semibold();
        const float width = ImGui::CalcTextSize(key.c_str()).x;
        kit::pop_font();
        return width;
    };
    float width = pad * 2 - gap;
    for (const auto &[key, verb] : keys)
        if (!key.empty())
            width += key_width(key) + after + ImGui::CalcTextSize(verb).x + gap;
    const float left = std::floor(origin.x + (size.x - width) / 2), top = bottom - height;
    d->AddRectFilled({left, top}, {left + width, bottom}, kit::with_alpha(t.bg, .88f), studio_px(7));
    float x = left + pad;
    const float y = top + (height - ImGui::GetTextLineHeight()) / 2;
    for (const auto &[key, verb] : keys)
    {
        if (key.empty())
            continue;
        kit::push_font_semibold();
        d->AddText({x, y}, t.text, key.c_str());
        kit::pop_font();
        x += key_width(key) + after;
        d->AddText({x, y}, mixed(t.dim, t.text, .5f), verb);
        x += ImGui::CalcTextSize(verb).x + gap;
    }
}
// Pickup cursor: the square of the map the click reads.
void pickup_cursor(ImDrawList *d)
{
    ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    const float half = studio_px(9), s = kit::met().scale;
    const auto at = ImGui::GetIO().MousePos;
    const ImVec2 p{at.x - half, at.y - half}, q{at.x + half, at.y + half};
    d->AddRect(p, q, IM_COL32(0, 0, 0, 150), 2 * s, 0, 5 * s);
    d->AddRect(p, q, IM_COL32_WHITE, 2 * s, 0, 2.5f * s);
}
// Where a card of this size goes beside the cursor: on its right, or on its left where the right has no room.
ImVec2 beside_cursor(ImVec2 card, ImVec2 origin, ImVec2 size)
{
    const float away = studio_px(34);
    const auto mouse = ImGui::GetIO().MousePos;
    ImVec2 p{mouse.x + away, mouse.y + away};
    if (p.x + card.x > origin.x + size.x)
        p.x = std::max(origin.x, mouse.x - away - card.x);
    p.y = std::max(origin.y, std::min(p.y, origin.y + size.y - card.y - studio_px(8)));
    return p;
}
// The brush footprint laid on the terrain under it, outer edge and the core that takes full strength.
struct Footprint
{
    static constexpr std::size_t segments = 64;
    ObjectId id{};
    std::uint64_t revision = ~0ull;
    Vec3 centre{}, normal{};
    double radius = 0, hardness = 0;
    bool square = false;
    std::array<Vec3, segments> edge{}, core{};
};
const Footprint &footprint(const State &s, const TerrainMesh &mesh, const PickResult &hit)
{
    static Footprint f;
    const auto normal = normalized(hit.normal);
    const auto &brush = s.material_brush;
    const bool square = s.terrain_brush_shape == TerrainBrushShape::Square;
    auto same = [](Vec3 a, Vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    if (f.id == mesh.id && f.revision == s.editor.revision() && same(f.centre, hit.position) && same(f.normal, normal) &&
        f.radius == brush.radius && f.hardness == brush.hardness && f.square == square)
        return f;
    f.id = mesh.id;
    f.revision = s.editor.revision();
    f.centre = hit.position;
    f.normal = normal;
    f.radius = brush.radius;
    f.hardness = brush.hardness;
    f.square = square;
    TerrainPoint t, b;
    terrain_brush_axes({normal.x, normal.y, normal.z}, t, b);
    // Points in the brush plane, each with the height of the terrain nearest that plane.
    struct Point
    {
        double x, y, height = 0;
        bool found = false;
    };
    std::array<Point, Footprint::segments * 2> points{};
    for (std::size_t i = 0; i < Footprint::segments; ++i)
    {
        const double angle = double(i) * 6.283185307179586 / double(Footprint::segments);
        double x = std::cos(angle), y = std::sin(angle);
        if (square)
        {
            const double reach = std::max(std::abs(x), std::abs(y));
            x /= reach;
            y /= reach;
        }
        points[i] = {x * f.radius, y * f.radius};
        points[i + Footprint::segments] = {x * f.radius * f.hardness, y * f.radius * f.hardness};
    }
    struct Flat
    {
        double x, y, height;
    };
    auto flat = [&](const TerrainPoint &p) {
        const double x = p.x - f.centre.x, y = p.y - f.centre.y, z = p.z - f.centre.z;
        return Flat{x * t.x + y * t.y + z * t.z, x * b.x + y * b.y + z * b.z,
                    x * normal.x + y * normal.y + z * normal.z};
    };
    for (const auto &triangle : mesh.triangles)
    {
        const auto &[i0, i1, i2] = triangle.indices;
        if (i0 >= mesh.vertices.size() || i1 >= mesh.vertices.size() || i2 >= mesh.vertices.size())
            continue;
        const auto p = flat(mesh.vertices[i0].position);
        const auto q = flat(mesh.vertices[i1].position), o = flat(mesh.vertices[i2].position);
        const double left = std::min({p.x, q.x, o.x}), right = std::max({p.x, q.x, o.x}), low = std::min({p.y, q.y, o.y}),
                     high = std::max({p.y, q.y, o.y});
        if (left > f.radius || right < -f.radius || low > f.radius || high < -f.radius)
            continue;
        const double area = (q.x - p.x) * (o.y - p.y) - (o.x - p.x) * (q.y - p.y);
        if (area == 0)
            continue;
        for (auto &at : points)
        {
            if (at.x < left || at.x > right || at.y < low || at.y > high)
                continue;
            const double v = ((at.x - p.x) * (o.y - p.y) - (o.x - p.x) * (at.y - p.y)) / area,
                         w = ((q.x - p.x) * (at.y - p.y) - (at.x - p.x) * (q.y - p.y)) / area;
            if (v < 0 || w < 0 || v + w > 1)
                continue;
            const double height = p.height + v * (q.height - p.height) + w * (o.height - p.height);
            if (!at.found || std::abs(height) < std::abs(at.height))
            {
                at.height = height;
                at.found = true;
            }
        }
    }
    const Vec3 u{t.x, t.y, t.z}, v{b.x, b.y, b.z};
    for (std::size_t i = 0; i < points.size(); ++i)
        (i < Footprint::segments ? f.edge[i] : f.core[i - Footprint::segments]) =
            f.centre + u * points[i].x + v * points[i].y + normal * points[i].height;
    return f;
}
// Outline through the points; dashed leaves every other segment out.
void outline(const State &s, const std::array<Vec3, Footprint::segments> &points, bool dashed, ImU32 colour,
             float thickness, ImDrawList *d, ImVec2 origin, ImVec2 size)
{
    ImVec2 last{};
    bool had = false;
    for (std::size_t i = 0; i <= points.size(); ++i)
    {
        ImVec2 at;
        const bool valid = project(s.camera, points[i % points.size()], origin, size, at);
        if (valid && had && !(dashed && i % 2))
            d->AddLine(last, at, colour, thickness);
        last = at;
        had = valid;
    }
}

// ------------------------------------------------------------------ picker drawer
struct Catalog
{
    std::vector<std::string> names; // sorted
    std::unordered_map<std::string, std::string> type;
    std::vector<std::string> types;
    std::uint64_t revision = 0; // changes with names or types
    bool holds(const std::string &name) const
    {
        return std::binary_search(names.begin(), names.end(), name);
    }
};
void collect_types(Catalog &c)
{
    std::set<std::string> types;
    for (const auto &[name, type] : c.type)
        if (!type.empty())
            types.insert(type);
    c.types.assign(types.begin(), types.end());
    ++c.revision;
}
// Water materials live in the map packages, which are not loaded: the installed-game library scan (parallel, cached on
// disk) finds them; a picked one loads its package.
const rsr::map::MapWaterScanView &water_library()
{
    static rsr::map::MapWaterScanView view;
    static int frame = -1; // the tiles of a frame share one look at the scan
    if (std::exchange(frame, ImGui::GetFrameCount()) != ImGui::GetFrameCount())
        rsr::map::map_water_scan(preset_pool::library_packages(), view);
    return view;
}
// Package that holds a material the loaded catalog does not.
std::filesystem::path provider_of(tk::MaterialRole role, const std::string &name)
{
    if (role != tk::MaterialRole::Water)
        return {};
    const auto &scan = tk::scan_materials(role);
    if (scan.names && std::binary_search(scan.names->begin(), scan.names->end(), name))
        return {};
    const auto &water = water_library().materials;
    const auto found = water.find(name);
    return found == water.end() ? std::filesystem::path() : found->second;
}
// Materials that fit the role, typed by the physics surface their own data names.
const Catalog &material_catalog(tk::MaterialRole role)
{
    struct Seen
    {
        Catalog catalog;
        std::uint64_t scan = ~0ull, water = ~0ull;
    };
    static Seen all[rsr::map::kMapMaterialRoles];
    auto &[c, seen, seen_water] = all[std::size_t(role)];
    const auto &scan = tk::scan_materials(role);
    const auto *water = role == tk::MaterialRole::Water ? &water_library() : nullptr;
    if (seen != scan.revision || (water && seen_water != water->revision))
    {
        seen = scan.revision;
        seen_water = water ? water->revision : seen_water;
        c.names.clear();
        c.type.clear();
        if (scan.names)
            for (const auto index : scan.fits)
            {
                const auto &name = (*scan.names)[index];
                c.names.push_back(name);
                if (scan.surfaces && index < scan.surfaces->size() && !(*scan.surfaces)[index].empty())
                    c.type.emplace(name, (*scan.surfaces)[index]);
            }
        if (water)
        {
            for (const auto &[name, package] : water->materials)
                c.names.push_back(name);
            std::sort(c.names.begin(), c.names.end());
            c.names.erase(std::unique(c.names.begin(), c.names.end()), c.names.end());
        }
        collect_types(c);
    }
    return c;
}
// Models, typed by the folder they are filed in.
const Catalog &model_catalog(State &s)
{
    static Catalog c;
    static std::uint64_t seen = ~0ull;
    static const State *owner = nullptr;
    refresh_authoring_catalog(s);
    if (seen != s.catalog_assets_revision || owner != &s || c.names.size() != s.model_catalog.size())
    {
        seen = s.catalog_assets_revision;
        owner = &s;
        c.names.assign(s.model_catalog.begin(), s.model_catalog.end());
        std::sort(c.names.begin(), c.names.end());
        c.type.clear();
        for (const auto &name : c.names)
        {
            // root/folder/.../file: the folder under the asset root.
            const auto root = name.find_first_of("/\\");
            const auto folder = root == std::string::npos ? root : name.find_first_of("/\\", root + 1);
            if (folder != std::string::npos)
                c.type.emplace(name, name.substr(root + 1, folder - root - 1));
        }
        collect_types(c);
    }
    return c;
}
// Names the open map uses, collected once per edit while the drawer needs them (never during a stroke).
struct Used
{
    std::uint64_t revision = ~0ull, catalog = ~0ull, serial = 0;
    const State *owner = nullptr;
    std::unordered_set<std::string> names;
};
const Used &on_map(const State &s, Open kind, tk::MaterialRole role, const Catalog &catalog)
{
    static Used materials[rsr::map::kMapMaterialRoles], models;
    auto &used = kind == Open::Material ? materials[std::size_t(role)] : models;
    // World lists every surface of the map. The other roles list what fits them, also where an entity names it.
    const bool fitted = kind == Open::Material && role != tk::MaterialRole::World;
    if (used.owner == &s && (s.material_stroke || used.revision == s.editor.revision()) &&
        (!fitted || used.catalog == catalog.revision))
        return used;
    used.owner = &s;
    used.revision = s.editor.revision();
    used.catalog = catalog.revision;
    ++used.serial;
    used.names.clear();
    auto add = [&](const std::string &name) {
        if (!name.empty() && (!fitted || catalog.holds(name)))
            used.names.insert(name);
    };
    const auto &document = s.editor.document();
    for (const auto &entity : document.entities)
        if (kind == Open::Model)
        {
            if (auto model = entity.property("model"); !model.empty() && model.front() != '*')
                used.names.insert(std::move(model));
        }
        else
        {
            for (const auto &brush : entity.brushes)
                for (const auto &face : brush.faces)
                    add(face.material);
            if (fitted)
                for (const auto &[key, value] : entity.properties)
                    add(value);
        }
    if (kind == Open::Material)
        for (const auto &terrain : document.terrains)
        {
            for (const auto &name : terrain.materials)
                add(name);
            for (const auto &name : terrain.material_layers)
                add(name);
        }
    return used;
}
constexpr const char *own_lists[] = {"All", "Favourites", "Recent", "On this map"};
void refresh_shown(Shelf &shelf, const Catalog &catalog, const Used &map)
{
    // A type remembered from another catalog: show everything instead of an empty grid.
    if (std::find(std::begin(own_lists), std::end(own_lists), shelf.category) == std::end(own_lists) &&
        !std::binary_search(catalog.types.begin(), catalog.types.end(), shelf.category))
        shelf.category = own_lists[0];
    const bool used = shelf.category == own_lists[3];
    const auto key = std::to_string(catalog.revision) + '\n' + std::to_string(shelf.serial) + '\n' +
                     std::to_string(used ? map.serial : 0) + '\n' + shelf.category + '\n' + shelf.find;
    if (shelf.key == key)
        return;
    shelf.key = key;
    shelf.shown.clear();
    auto keep = [&](const std::string &name) {
        if (tk::contains_ci(name, shelf.find))
            shelf.shown.push_back(name);
    };
    if (shelf.category == own_lists[0])
        for (const auto &name : catalog.names)
            keep(name);
    else if (shelf.category == own_lists[1])
        for (const auto &name : shelf.favourites)
            keep(name);
    else if (shelf.category == own_lists[2])
        for (const auto &name : shelf.recent)
            keep(name);
    else if (used)
    {
        for (const auto &name : map.names)
            keep(name);
        std::sort(shelf.shown.begin(), shelf.shown.end());
    }
    else
        for (const auto &name : catalog.names)
            if (const auto type = catalog.type.find(name); type != catalog.type.end() && type->second == shelf.category)
                keep(name);
}
void fact(const char *label, const std::string &value)
{
    ImGui::TextDisabled("%s", label);
    const float width = ImGui::CalcTextSize(value.c_str()).x;
    ImGui::SameLine(0, kit::met().space_s);
    const float room = std::max(1.f, ImGui::GetContentRegionAvail().x);
    if (width > room) // cut with an ellipsis; the tooltip has all of it
    {
        const auto at = ImGui::GetCursorScreenPos();
        kit::text_fit(ImGui::GetWindowDrawList(), at, at.x + room, kit::tok().text, value.c_str());
        ImGui::Dummy({room, ImGui::GetTextLineHeight()});
        tk::tip(value.c_str());
        return;
    }
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room - width);
    ImGui::TextUnformatted(value.c_str());
}
struct DrawerResult
{
    std::string picked;
    bool eyedropper = false, close = false;
};
// Title, search, Pick from map, tile size and Close, on as many rows as the width needs; then the cursor is at the body.
void drawer_head(const char *title, Shelf *shelf, const char *placeholder, float grid, bool picking, DrawerResult &out)
{
    auto &r = rt();
    const auto &t = kit::tok();
    const float field = studio_px(36), gap = studio_px(10), pad = studio_px(12), top = studio_px(9);
    const auto p = ImGui::GetWindowPos();
    const float width = std::max(1.f, ImGui::GetWindowWidth()), inside = std::max(1.f, width - pad * 2);
    auto *d = ImGui::GetWindowDrawList();
    d->AddLine(p, {p.x + width, p.y}, t.line, kit::met().scale);
    const char *pick = "Pick from map";
    kit::push_font_semibold();
    const float named = r.titled ? std::ceil(ImGui::CalcTextSize(title).x) : 0;
    kit::pop_font();
    const float picked = action_width(pick, true), slider = shelf ? studio_px(110) : 0, close = r.closable ? field : 0,
                find = shelf ? studio_px(150) : 0;
    auto joined = [&](std::initializer_list<float> parts) {
        float sum = 0;
        for (const float w : parts)
            sum += w > 0 ? w + (sum > 0 ? gap : 0) : 0;
        return sum;
    };
    // Title and Close share the first row. The other controls follow on it when all of them fit, else below in the same
    // order, each row filled before the next.
    const bool one = joined({named, find, picked, slider, close}) <= inside;
    if (r.titled)
    {
        const float right = one ? pad + named + 1 : pad + inside - (close > 0 ? close + gap : 0);
        kit::push_font_semibold();
        kit::text_fit(d, {p.x + pad, p.y + top + (field - ImGui::GetTextLineHeight()) / 2}, p.x + right, t.text, title);
        kit::pop_font();
        if (r.movable)
        {
            // The title moves the panel, like its tab where it has one.
            ImGui::SetCursorPos({0, 0});
            ImGui::InvisibleButton("##move", {std::max(1.f, right + gap / 2), top + field});
            if (ImGui::IsItemHovered() || ImGui::IsItemActive())
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
            if (ImGui::IsItemActive())
                if (auto *window = ImGui::GetCurrentWindow()->RootWindow; window->DockNode)
                    ImGui::StartMouseMovingWindowOrNode(window, window->DockNode, true);
            tk::tip("Drag to dock this panel somewhere else or let it float");
        }
    }
    if (r.closable)
    {
        ImGui::SetCursorPos({std::max(0.f, width - pad - field), top});
        if (action("##close", kit::Icon::Close, false, field))
            out.close = true;
        tk::tip("Close");
    }
    float x = pad, y = top, end = pad + inside;
    if (one)
    {
        x += named > 0 ? named + gap : 0;
        end -= close > 0 ? close + gap : 0;
    }
    else if (r.titled || r.closable)
        y += field + gap;
    float left = joined({find, picked, slider}); // still to place
    auto place = [&](float w, bool stretch) {
        if (x > pad && x + w > end + .5f)
        {
            x = pad;
            y += field + gap;
        }
        const float room = end - x, after = left - w; // what follows, with its gap
        if (stretch)
        {
            // Stretch over what the controls that stay on this row leave free.
            const bool all = after <= room - w, next = shelf && picked + gap <= room - w && w == find;
            w = all ? room - after : next ? room - picked - gap : room;
        }
        ImGui::SetCursorPos({x, y});
        const float used = std::max(1.f, std::min(w, room));
        x += used + gap;
        left = after - (after > 0 ? gap : 0);
        return used;
    };
    if (shelf)
    {
        const float w = place(find, true);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {gap, (field - ImGui::GetFontSize()) / 2});
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, studio_px(6));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, t.bg);
        ImGui::SetNextItemWidth(w);
        ImGui::InputTextWithHint("##find", placeholder, &shelf->find);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
    }
    else if (one)
        x = end - picked; // nothing to stretch: at the right, beside Close
    if (action(pick, kit::Icon::Eyedropper, picking, place(picked, false)))
        out.eyedropper = true;
    if (shelf)
    {
        // The preview size every picker shares: 2 control heights up to 1 tile per row.
        const double scale = std::max(.01f, kit::met().scale), low = std::max(1., ImGui::GetFrameHeight() * 2 / scale),
                     high = std::max(low + 1, double(grid) / scale);
        double edge = rsr::map::map_picker_tile_size();
        const float w = place(slider, false);
        if (track("##tile-size", edge, low, high, "%.0f", 0, w, field))
        {
            rsr::map::map_picker_tile_size() = int(std::lround(edge));
            ImGui::MarkIniSettingsDirty();
        }
        tk::tip(("Preview size, " + std::to_string(rsr::map::map_picker_tile_size()) + " px").c_str());
    }
    ImGui::SetCursorPos({0, y + field + top});
}
// label: what the row shows; name stays its identity.
bool category_row(const std::string &name, const std::string &label, bool on)
{
    const auto &t = kit::tok();
    const float height = studio_px(36);
    const auto p = ImGui::GetCursorScreenPos();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    const bool pressed = ImGui::InvisibleButton(name.c_str(), {width, height});
    auto *d = ImGui::GetWindowDrawList();
    if (on || ImGui::IsItemHovered())
        d->AddRectFilled(p, {p.x + width, p.y + height}, on ? t.accent_soft : t.hover, studio_px(5));
    kit::text_fit(d, {p.x + studio_px(10), p.y + (height - ImGui::GetTextLineHeight()) / 2}, p.x + width - studio_px(6),
                  t.text, label.c_str());
    return pressed;
}
bool body_child(const char *id, float width, float height, ImVec2 padding)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32_BLACK_TRANS); // the drawer's own fill shows
    const bool open = ImGui::BeginChild(id, {std::max(1.f, width), height}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    return open;
}
// What the catalog is still waiting for, above the tiles.
void catalog_progress(tk::MaterialRole role)
{
    const auto &scan = tk::scan_materials(role);
    if (!scan.names || scan.names->empty())
    {
        if (!preset_pool::loading_status("materials"))
            tk::hint("No installed game found");
        return;
    }
    if (!scan.done && scan.total)
        tk::loading_banner("Sorting materials", scan.classified, scan.total);
    if (role != tk::MaterialRole::Water)
        return;
    const auto &water = water_library();
    std::size_t indexed = 0, packages = 0;
    if (water.total ? !water.done : preset_pool::library_indexing(indexed, packages))
        tk::loading_banner(water.total ? "Searching maps for water" : "Finding game maps",
                           water.total ? water.scanned : indexed, water.total ? water.total : packages);
}
// Categories, tiles and a large preview for a material or model list.
DrawerResult browse(State &s, Open kind, tk::MaterialRole role, const char *title, const std::string &current,
                    ID3D11Device *device, bool picking)
{
    DrawerResult out;
    auto &r = rt();
    const bool models = kind == Open::Model;
    auto &shelf = models ? r.models : r.materials[std::size_t(role)];
    const auto &catalog = models ? model_catalog(s) : material_catalog(role);
    const auto &map = on_map(s, kind, role, catalog);
    const auto &m = kit::met();
    const auto &t = kit::tok();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    // The tiles keep the most room: in a narrow panel the lists become a menu above them, the preview a row below them.
    const float width = ImGui::GetWindowWidth(), least = studio_px(240);
    const bool lists_beside = width >= studio_px(190) + least, large_beside = width >= studio_px(190 + 262) + least;
    const float lists = lists_beside ? studio_px(190) : 0, large = large_beside ? std::min(studio_px(262), width / 3) : 0,
                grid = std::max(1.f, width - lists - large);
    drawer_head(title, &shelf, models ? "Search models" : "Search materials", grid, picking, out);
    refresh_shown(shelf, catalog, map);
    if (!lists_beside)
    {
        const float pad = studio_px(12);
        ImGui::SetCursorPosX(pad);
        ImGui::SetNextItemWidth(std::max(1.f, width - pad * 2));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {studio_px(10), (studio_px(36) - ImGui::GetFontSize()) / 2});
        const bool own = std::ranges::find(own_lists, shelf.category) != std::end(own_lists);
        if (ImGui::BeginCombo("##category", own ? shelf.category.c_str() : gameplay_tools::words(shelf.category).c_str()))
        {
            for (const char *name : own_lists)
                if (ImGui::Selectable(name, shelf.category == name))
                    shelf.category = name;
            if (!catalog.types.empty())
                ImGui::Separator();
            ImGui::PushID("type");
            for (const auto &type : catalog.types)
            {
                ImGui::PushID(type.c_str());
                if (ImGui::Selectable(gameplay_tools::words(type).c_str(), shelf.category == type))
                    shelf.category = type;
                ImGui::PopID();
            }
            ImGui::PopID();
            ImGui::EndCombo();
        }
        ImGui::PopStyleVar();
        ImGui::Dummy({1, studio_px(6)});
    }
    const float free = std::max(1.f, ImGui::GetContentRegionAvail().y), row = studio_px(112);
    const bool large_below = !large_beside && free >= row + least;
    const float body = std::max(1.f, large_below ? free - row : free);
    if (lists_beside && body_child("##categories", lists, body, {studio_px(8), 0}))
    {
        for (const char *name : own_lists)
            if (category_row(name, name, shelf.category == name))
                shelf.category = name;
        if (!catalog.types.empty())
        {
            const auto p = ImGui::GetCursorScreenPos();
            const float middle = p.y + studio_px(6);
            ImGui::GetWindowDrawList()->AddLine({p.x + studio_px(4), middle},
                                                {p.x + ImGui::GetContentRegionAvail().x - studio_px(4), middle}, t.line,
                                                m.scale);
            ImGui::Dummy({1, studio_px(13)});
        }
        ImGui::PushID("type");
        for (const auto &type : catalog.types)
            if (category_row(type, gameplay_tools::words(type), shelf.category == type))
                shelf.category = type;
        ImGui::PopID();
    }
    if (lists_beside)
    {
        ImGui::EndChild();
        ImGui::SameLine(0, 0);
    }
    std::string hovered;
    if (body_child("##tiles", grid, body, {studio_px(10), studio_px(5)}))
    {
        const float gap = studio_px(12);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, gap});
        if (!models)
            catalog_progress(role);
        if (shelf.shown.empty() && !catalog.names.empty())
            tk::hint(shelf.find.empty() ? "Nothing here yet. Choose All to see everything."
                                        : "Nothing matches. Clear the search or choose All.");
        else if (shelf.shown.empty() && models && !preset_pool::loading_status("models"))
            tk::hint("No models are loaded");
        const auto [columns, edge] = rsr::map::map_picker_tiles(ImGui::GetContentRegionAvail().x);
        const float height = edge + studio_px(5) + ImGui::GetTextLineHeight();
        std::string toggled;
        ImGuiListClipper clip;
        clip.Begin(int((shelf.shown.size() + std::size_t(columns) - 1) / std::size_t(columns)), height + gap);
        while (clip.Step())
            for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row)
                for (int column = 0; column < columns; ++column)
                {
                    const auto at = std::size_t(row) * std::size_t(columns) + std::size_t(column);
                    if (at >= shelf.shown.size())
                        break;
                    const auto &name = shelf.shown[at];
                    if (column)
                        ImGui::SameLine();
                    ImGui::PushID(int(at));
                    const auto p = ImGui::GetCursorScreenPos();
                    const ImVec2 q{p.x + edge, p.y + edge};
                    const bool clicked = ImGui::InvisibleButton("tile", {edge, height});
                    const bool over = ImGui::IsItemHovered(), kept = shelf.favourites.contains(name);
                    auto *d = ImGui::GetWindowDrawList();
                    const float round = studio_px(5);
                    std::string why;
                    if (models)
                    {
                        d->AddRectFilled(p, q, t.raised, round);
                        if (auto *image = tk::model_thumbnail(device, name, edge))
                            d->AddImageRounded(texture(image), p, q, {0, 0}, {1, 1}, IM_COL32_WHITE, round);
                        else
                            kit::draw_icon(d, kit::Icon::Cube, {(p.x + q.x) / 2, (p.y + q.y) / 2}, edge / 3, t.dim);
                    }
                    else
                    {
                        const auto provider = provider_of(role, name);
                        thumb(d, p, edge, name, round, provider);
                        if (over && tk::material_thumbnail(name, edge, provider).missing)
                            why = "\nNot in the loaded maps or the installed game";
                    }
                    if (name == current)
                        ring(d, p, q, round);
                    else if (over)
                        d->AddRect(p, q, t.dim, round, 0, m.scale);
                    kit::text_fit(d, {p.x, q.y + studio_px(5)}, q.x, t.text, tk::leaf(name).c_str());
                    // The star sits in the tile's top right corner: a click there keeps the item, not picks it.
                    const float radius = studio_px(10);
                    const ImVec2 centre{q.x - studio_px(6) - radius, p.y + studio_px(6) + radius},
                        mouse = ImGui::GetIO().MousePos;
                    const bool on_star = over && std::abs(mouse.x - centre.x) <= radius * 1.5f &&
                                         std::abs(mouse.y - centre.y) <= radius * 1.5f;
                    if (over)
                        hovered = name;
                    if (over || kept)
                    {
                        star(d, centre, radius + 1.5f * m.scale, IM_COL32(0, 0, 0, 170));
                        star(d, centre, radius, kept ? star_colour : on_star ? t.text : t.dim);
                    }
                    tk::tip(on_star ? (kept ? "Remove from Favourites" : "Add to Favourites") : (name + why).c_str());
                    if (clicked && on_star)
                        toggled = name;
                    else if (clicked)
                        out.picked = name;
                    ImGui::PopID();
                }
        if (!toggled.empty())
        {
            if (!shelf.favourites.erase(toggled))
                shelf.favourites.insert(toggled);
            touch(shelf);
        }
        ImGui::PopStyleVar();
    }
    ImGui::EndChild();
    if (!large_beside && !large_below)
    {
        ImGui::PopStyleVar();
        return out;
    }
    if (large_beside)
        ImGui::SameLine(0, 0);
    if (body_child("##large", large_beside ? large : width, large_beside ? body : row,
                   {studio_px(large_beside ? 10 : 12), studio_px(large_beside ? 5 : 8)}))
    {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, studio_px(large_beside ? 6 : 2)});
        const auto &name = !hovered.empty() ? hovered : current;
        if (!name.empty())
        {
            const float edge = large_beside ? std::min(ImGui::GetContentRegionAvail().x,
                                                       body - ImGui::GetTextLineHeightWithSpacing() * (models ? 5 : 4) -
                                                           studio_px(10))
                                            : ImGui::GetContentRegionAvail().y;
            if (edge > 0)
            {
                const auto at = ImGui::GetCursorScreenPos();
                const ImVec2 end{at.x + edge, at.y + edge};
                auto *d = ImGui::GetWindowDrawList();
                ImGui::Dummy({edge, edge});
                if (!models)
                    thumb(d, at, edge, name, studio_px(6), provider_of(role, name));
                else
                {
                    d->AddRectFilled(at, end, t.raised, studio_px(6));
                    if (auto *image = tk::model_thumbnail(device, name, edge))
                        d->AddImageRounded(texture(image), at, end, {0, 0}, {1, 1}, IM_COL32_WHITE, studio_px(6));
                }
            }
            if (!large_beside)
                ImGui::SameLine(0, studio_px(12));
            ImGui::BeginGroup();
            kit::push_font_semibold();
            if (large_beside)
                ImGui::TextWrapped("%s", tk::leaf(name).c_str());
            else
            {
                const auto at = ImGui::GetCursorScreenPos();
                const ImVec2 line{std::max(1.f, ImGui::GetContentRegionAvail().x), ImGui::GetTextLineHeight()};
                kit::text_fit(ImGui::GetWindowDrawList(), at, at.x + line.x, t.text, tk::leaf(name).c_str());
                ImGui::Dummy(line);
            }
            kit::pop_font();
            tk::tip(name.c_str());
            if (models)
            {
                std::shared_ptr<const ModelPreview> model;
                {
                    std::lock_guard lock(map_assets_mutex());
                    model = map_assets_get_model(name);
                }
                if (model)
                {
                    std::string extent;
                    for (int axis = 0; axis < 3; ++axis)
                        extent += (axis ? " x " : "") + std::to_string(std::lround(double(model->bounds_max[axis]) -
                                                                                   double(model->bounds_min[axis])));
                    fact("Size", extent + " u");
                    fact("Skins", std::to_string(std::max<std::size_t>(1, model->skin_families.size())));
                    if (const auto from = inspector_pickers::package_summary(name); !from.empty())
                        fact("RPAK", from);
                }
            }
            else if (const auto type = catalog.type.find(name); type != catalog.type.end())
                fact("Type", gameplay_tools::words(type->second));
            fact("On this map", map.names.contains(name) ? "Yes" : "No");
            ImGui::EndGroup();
        }
        ImGui::PopStyleVar();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    return out;
}

// ------------------------------------------------------------------ light colour drawer
std::string hex(const std::array<float, 3> &rgb)
{
    char text[8];
    std::snprintf(text, sizeof text, "#%02X%02X%02X", int(std::lround(rgb[0] * 255)), int(std::lround(rgb[1] * 255)),
                  int(std::lround(rgb[2] * 255)));
    return text;
}
bool from_hex(std::string_view text, std::array<float, 3> &rgb)
{
    if (text.starts_with('#'))
        text.remove_prefix(1);
    unsigned value = 0;
    const auto end = text.data() + text.size();
    if (text.size() != 6 || std::from_chars(text.data(), end, value, 16).ptr != end)
        return false;
    rgb = {float(value >> 16 & 255) / 255, float(value >> 8 & 255) / 255, float(value & 255) / 255};
    return true;
}
ImU32 colour_u32(const std::array<float, 3> &rgb)
{
    return ImGui::ColorConvertFloat4ToU32({rgb[0], rgb[1], rgb[2], 1});
}
// A horizontal gradient bar with a marker; at is 0..1.
template <class ColourAt> bool gradient_bar(const char *id, float &at, int steps, ColourAt &&colour)
{
    const float s = kit::met().scale;
    const auto p = ImGui::GetCursorScreenPos();
    const ImVec2 size{std::max(1.f, ImGui::GetContentRegionAvail().x), studio_px(22)};
    ImGui::InvisibleButton(id, size);
    auto *d = ImGui::GetWindowDrawList();
    // The gradient is a row of quads; its corners are rounded by the panel colour around them.
    for (int i = 0; i < steps; ++i)
    {
        const float a = float(i) / float(steps), b = float(i + 1) / float(steps);
        const ImU32 left = colour(a), right = colour(b);
        d->AddRectFilledMultiColor({p.x + size.x * a, p.y}, {p.x + size.x * b, p.y + size.y}, left, right, right, left);
    }
    d->AddRect({p.x - s, p.y - s}, {p.x + size.x + s, p.y + size.y + s}, kit::tok().panel, studio_px(5), 0, 2 * s);
    bool edited = false;
    if (ImGui::IsItemActive())
    {
        const float next = std::clamp((ImGui::GetIO().MousePos.x - p.x) / size.x, 0.f, 1.f);
        edited = next != at;
        at = next;
    }
    const float half = 2.5f * s, over = 3 * s, x = p.x + half + (size.x - half * 2) * std::clamp(at, 0.f, 1.f);
    d->AddRectFilled({x - half - s, p.y - over - s}, {x + half + s, p.y + size.y + over + s}, IM_COL32(0, 0, 0, 110),
                     half + s);
    d->AddRectFilled({x - half, p.y - over}, {x + half, p.y + size.y + over}, IM_COL32_WHITE, half);
    return edited;
}
bool swatches(const char *id, const std::vector<std::array<float, 3>> &colours, std::array<float, 3> &rgb)
{
    constexpr int columns = 8;
    const float gap = studio_px(7), side = std::max(1.f, (ImGui::GetContentRegionAvail().x - gap * (columns - 1)) / columns),
                height = std::min(side, studio_px(36));
    bool edited = false;
    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, gap});
    for (std::size_t i = 0; i < colours.size(); ++i)
    {
        if (i % std::size_t(columns))
            ImGui::SameLine();
        ImGui::PushID(int(i));
        const auto p = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("swatch", {side, height}))
        {
            rgb = colours[i];
            edited = true;
        }
        ImGui::GetWindowDrawList()->AddRectFilled(p, {p.x + side, p.y + height}, colour_u32(colours[i]), studio_px(5));
        if (ImGui::IsItemHovered())
            ImGui::GetWindowDrawList()->AddRect(p, {p.x + side, p.y + height}, kit::tok().text, studio_px(5));
        tk::tip(hex(colours[i]).c_str());
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
    return edited;
}
void refresh_map_colours(const State &s)
{
    auto &r = rt();
    if (r.map_colours_revision == s.editor.revision() || !r.field.colours || ImGui::IsAnyItemActive())
        return;
    r.map_colours_revision = s.editor.revision();
    r.map_colours = r.field.colours();
}
DrawerResult colour_drawer(State &s, std::array<float, 3> &rgb, bool &edited)
{
    DrawerResult out;
    auto &r = rt();
    const auto &m = kit::met();
    const auto &t = kit::tok();
    drawer_head(r.field.title.c_str(), nullptr, nullptr, 0, r.field_eyedropper, out);
    // The hue and saturation of a grey or black colour are not in its RGB: keep the ones being edited.
    std::array<float, 3> held{};
    ImGui::ColorConvertHSVtoRGB(r.hue, r.saturation, r.value, held[0], held[1], held[2]);
    if (hex(held) != hex(rgb))
        ImGui::ColorConvertRGBtoHSV(rgb[0], rgb[1], rgb[2], r.hue, r.saturation, r.value);
    // Side by side with room: shade, values and samples. Narrower: values over samples beside the shade, then everything
    // below each other in 1 scrolling column.
    const float side = studio_px(16), gap = studio_px(18), over = studio_px(4), top = ImGui::GetCursorPosY() + studio_px(6),
                width = ImGui::GetWindowWidth(), body = ImGui::GetWindowHeight() - top - side,
                large = std::min(studio_px(262), width / 3), least = studio_px(260), rest = width - side * 2 - large - gap * 2;
    const int columns = rest / 2.05f >= least ? 3 : width >= side * 2 + gap + least * 2 ? 2 : 1;
    const float square = std::max(1.f, columns == 3   ? rest * 1.05f / 2.05f
                                       : columns == 2 ? (width - side * 2 - gap) / 2
                                                      : width - side * 2);
    if (body < 1)
        return out;
    bool shaped = false;
    auto shade = [&](float tall) {
        auto *d = ImGui::GetWindowDrawList();
        const auto p = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##shade", {square, tall});
        std::array<float, 3> pure{};
        ImGui::ColorConvertHSVtoRGB(r.hue, 1, 1, pure[0], pure[1], pure[2]);
        const ImVec2 q{p.x + square, p.y + tall};
        const ImU32 clear = IM_COL32(0, 0, 0, 0), black = IM_COL32_BLACK, white = IM_COL32_WHITE, full = colour_u32(pure);
        d->AddRectFilledMultiColor(p, q, white, full, full, white);
        d->AddRectFilledMultiColor(p, q, clear, clear, black, black);
        d->AddRect({p.x - m.scale, p.y - m.scale}, {q.x + m.scale, q.y + m.scale}, t.panel, studio_px(6), 0, 2 * m.scale);
        if (ImGui::IsItemActive())
        {
            const auto mouse = ImGui::GetIO().MousePos;
            r.saturation = std::clamp((mouse.x - p.x) / square, 0.f, 1.f);
            r.value = 1 - std::clamp((mouse.y - p.y) / tall, 0.f, 1.f);
            shaped = true;
        }
        const ImVec2 dot{p.x + r.saturation * square, p.y + (1 - r.value) * tall};
        d->AddCircle(dot, studio_px(9), IM_COL32(0, 0, 0, 130), 0, 5 * m.scale);
        d->AddCircle(dot, studio_px(9), IM_COL32_WHITE, 0, 3 * m.scale);
    };
    auto values = [&] {
        shaped |= gradient_bar("##hue", r.hue, 6, [](float at) {
            std::array<float, 3> c{};
            ImGui::ColorConvertHSVtoRGB(at, 1, 1, c[0], c[1], c[2]);
            return colour_u32(c);
        });
        if (shaped)
        {
            ImGui::ColorConvertHSVtoRGB(r.hue, r.saturation, r.value, rgb[0], rgb[1], rgb[2]);
            edited = true;
        }
        const float apart = studio_px(8), wide = ImGui::GetContentRegionAvail().x;
        const bool own_row = wide < studio_px(56) * 3 + studio_px(90) + apart * 3; // the hex code goes above the channels
        const float channels = own_row ? std::max(1.f, (wide - apart * 2) / 3) : studio_px(56);
        auto text = hex(rgb);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, t.raised);
        ImGui::SetNextItemWidth(own_row ? wide : wide - (channels + apart) * 3);
        if (ImGui::InputText("##hex", &text, ImGuiInputTextFlags_EnterReturnsTrue) && from_hex(text, rgb))
            edited = true;
        for (int c = 0; c < 3; ++c)
        {
            ImGui::PushID(c);
            if (c || !own_row)
                ImGui::SameLine(0, apart);
            ImGui::SetNextItemWidth(channels);
            int channel = int(std::lround(rgb[std::size_t(c)] * 255));
            if (ImGui::DragInt("##channel", &channel, 1, 0, 255, "%d", ImGuiSliderFlags_AlwaysClamp))
            {
                rgb[std::size_t(c)] = float(channel) / 255;
                edited = true;
            }
            tk::tip(c == 0 ? "Red" : c == 1 ? "Green" : "Blue");
            ImGui::PopID();
        }
        ImGui::PopStyleColor();
        // Warmth covers the temperatures the light presets' own conversion resolves, coldest light at the right.
        namespace presets = rsr::map::quick_presets;
        static const double warm = presets::srgb_to_kelvin({1, 0, 0}), cold = presets::srgb_to_kelvin({0, 0, 1});
        const double low = std::min(warm, cold), high = std::max(warm, cold);
        if (low > 0 && high > low)
        {
            // Temperature runs in even ratios. The bar's colours do not change, so they are made once.
            auto kelvin = [&](float at) { return low * std::pow(high / low, double(at)); };
            static const auto shades = [&] {
                std::array<ImU32, 25> made{};
                for (std::size_t i = 0; i < made.size(); ++i)
                {
                    const auto c = presets::kelvin_to_srgb(kelvin(float(i) / float(made.size() - 1)));
                    made[i] = colour_u32({float(c[0]), float(c[1]), float(c[2])});
                }
                return made;
            }();
            static double held_kelvin = 0;
            static std::string held_for;
            if (const auto now = hex(rgb); now != held_for && !ImGui::IsAnyItemActive())
            {
                held_for = now;
                held_kelvin = presets::srgb_to_kelvin({rgb[0], rgb[1], rgb[2]});
            }
            held_kelvin = std::clamp(held_kelvin, low, high);
            fact("Warmth", std::to_string(std::lround(held_kelvin)) + " K");
            float at = float(std::log(held_kelvin / low) / std::log(high / low));
            const int steps = int(shades.size()) - 1;
            if (gradient_bar("##warmth", at, steps,
                             [&](float x) { return shades[std::size_t(std::lround(x * float(steps)))]; }))
            {
                held_kelvin = kelvin(at);
                const auto c = presets::kelvin_to_srgb(held_kelvin);
                rgb = {float(c[0]), float(c[1]), float(c[2])};
                held_for = hex(rgb);
                edited = true;
            }
        }
        std::vector<std::array<float, 3>> list;
        for (const auto &name : r.colours.recent)
            if (std::array<float, 3> c{}; from_hex(name, c))
                list.push_back(c);
        if (!list.empty())
        {
            ImGui::TextDisabled("Recent");
            edited |= swatches("recent", list, rgb);
        }
        refresh_map_colours(s);
        list.clear();
        std::set<std::string> seen;
        for (const auto &c : r.map_colours)
            if (seen.insert(hex(c.rgb)).second)
                list.push_back(c.rgb);
        if (!list.empty())
        {
            ImGui::TextDisabled("On this map");
            edited |= swatches("map", list, rgb);
        }
    };
    auto compare = [&](float tall) {
        auto sample = [&](const char *label, const std::array<float, 3> &c, float height) {
            const auto at = ImGui::GetCursorScreenPos();
            const float w = std::max(1.f, ImGui::GetContentRegionAvail().x);
            const bool clicked = ImGui::InvisibleButton(label, {w, height});
            ImGui::GetWindowDrawList()->AddRectFilled(at, {at.x + w, at.y + height}, colour_u32(c), studio_px(6));
            fact(label, hex(c));
            return clicked;
        };
        // Both samples and their names fit a low drawer too.
        const float room = std::max(3.f, tall - (ImGui::GetTextLineHeight() + studio_px(16)) * 2),
                    unit = std::min(studio_px(80), room / 3);
        sample("New", rgb, unit * 2);
        if (sample("Before", r.field.before, unit))
        {
            rgb = r.field.before;
            edited = true;
        }
        tk::tip("Go back to this colour");
    };
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {studio_px(8), studio_px(12)});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, studio_px(6));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {studio_px(10), (studio_px(36) - ImGui::GetFontSize()) / 2});
    const float low = studio_px(190); // samples below the values
    if (columns > 1)
    {
        ImGui::SetCursorPos({side, top});
        shade(body);
        ImGui::SetCursorPos({side + square + gap - over, top - over});
    }
    else
        ImGui::SetCursorPos({side - over, top - over});
    const float beside = columns == 3 ? rest - square : square;
    if (body_child("##values", beside + over * 2, body + over * 2, {over, over}))
    {
        if (columns == 1)
            shade(std::min(ImGui::GetContentRegionAvail().x, studio_px(220)));
        values();
        if (columns < 3)
            compare(low);
    }
    ImGui::EndChild();
    if (columns == 3)
    {
        ImGui::SetCursorPos({width - side - large, top});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {studio_px(8), studio_px(8)});
        if (body_child("##compare", large, body, {0, 0}))
            compare(body);
        ImGui::EndChild();
        ImGui::PopStyleVar();
    }
    ImGui::PopStyleVar(3);
    return out;
}

// ------------------------------------------------------------------ material, model and colour fields of other panels
void close_drawer()
{
    auto &r = rt();
    if (r.open == Open::Colour)
        remember(r.colours, hex(r.field.rgb));
    r.open = Open::None;
    r.owner.clear();
    r.field_eyedropper = false;
}
// Brings the panel forward in its dock, also after everything was hidden.
void raise_picker()
{
    layout_rt.hide_all = false;
    rt().raise = true;
}
// The drawer of the brush itself.
void open_paint_drawer()
{
    close_drawer();
    rt().open = Open::Material;
    raise_picker();
}
bool paint_drawer_open()
{
    return rt().open == Open::Material && rt().owner.empty();
}
struct ChooserResult
{
    bool change = false, pick = false;
};
// Large tile, name, Change and Pick from map: the brush material and every field that opens the drawer.
ChooserResult chooser(const std::string &title, const char *tooltip, bool open, bool picking,
                      const std::function<void(ImVec2, float)> &draw_tile)
{
    ChooserResult out;
    const char *pick_label = "Pick from map";
    // The tile gives way in a narrow panel, so the buttons beside it keep their whole text.
    const float room = ImGui::GetContentRegionAvail().x, gap = studio_px(12);
    const float side = std::clamp(room - gap - action_width(pick_label, true), std::min(studio_px(40), room * .4f),
                                  studio_px(128));
    ImGui::BeginGroup();
    const auto p = ImGui::GetCursorScreenPos();
    out.change = ImGui::InvisibleButton("tile", {std::max(1.f, side), std::max(1.f, side)});
    auto *d = ImGui::GetWindowDrawList();
    draw_tile(p, side);
    if (open)
    {
        // The ring sits outside the tile, which starts at the panel's clip edge.
        const auto &clip = ImGui::GetCurrentWindow()->ClipRect;
        d->PushClipRect({clip.Min.x - gap / 2, clip.Min.y}, clip.Max);
        ring(d, p, {p.x + side, p.y + side}, studio_px(6));
        d->PopClipRect();
    }
    tk::tip(tooltip);
    ImGui::SameLine(0, gap);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {studio_px(8), studio_px(8)});
    ImGui::BeginGroup();
    const auto at = ImGui::GetCursorScreenPos();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x), row = studio_px(40);
    kit::push_font_semibold();
    kit::text_fit(d, {at.x, at.y + (row - ImGui::GetTextLineHeight()) / 2}, at.x + width, ImGui::GetColorU32(ImGuiCol_Text),
                  title.c_str());
    kit::pop_font();
    ImGui::Dummy({width, row});
    tk::tip(tooltip);
    out.change |= action("Change", kit::Icon::None, open, width);
    out.pick = action(pick_label, kit::Icon::Eyedropper, picking, width);
    ImGui::EndGroup();
    ImGui::PopStyleVar();
    ImGui::EndGroup();
    return out;
}
void field_in_popup();
void picker_body(State &s);
void docked_below(State &s, ImVec2 origin, ImVec2 size);
const char *picker_title();
void field_controls(Open kind, const std::string &owner, const std::string &title, const char *full,
                    const std::function<void(ImVec2, float)> &draw_tile)
{
    auto &r = rt();
    const bool mine = r.open == kind && r.owner == owner, picking = mine && r.field_eyedropper;
    ImGui::PushID(owner.c_str());
    const auto [toggle, pick] = chooser(title, full, mine, picking, draw_tile);
    ImGui::PopID();
    if (!toggle && !pick)
        return;
    if (mine && toggle)
        close_drawer();
    else
    {
        if (!mine)
        {
            if (r.open != Open::None)
                close_drawer();
            r.open = kind;
            r.owner = owner;
            r.field.picked.clear();
            r.field.before = r.field.rgb;
            r.map_colours_revision = ~0ull;
        }
        raise_picker();
        r.field_eyedropper = pick && !picking;
    }
}
bool model_field(State &, const std::string &owner, const std::string &current, std::string &picked,
                 ID3D11Device *device)
{
    auto &r = rt();
    field_controls(Open::Model, owner, current.empty() ? "No model" : tk::leaf(current), current.c_str(),
                   [&](ImVec2 p, float side) {
                       auto *d = ImGui::GetWindowDrawList();
                       const float round = studio_px(6);
                       d->AddRectFilled(p, {p.x + side, p.y + side}, kit::tok().raised, round);
                       if (current.empty() || current.front() == '*')
                           return;
                       if (auto *image = tk::model_thumbnail(device, current, side))
                           d->AddImageRounded(texture(image), p, {p.x + side, p.y + side}, {0, 0}, {1, 1},
                                              IM_COL32_WHITE, round);
                   });
    if (r.open != Open::Model || r.owner != owner)
        return false;
    r.field.owner = owner;
    r.field.model = current;
    r.field.device = device;
    r.field.title = "Choose a model";
    r.field.frame = ImGui::GetFrameCount();
    r.field.window = ImGui::GetCurrentWindow()->RootWindow->ID;
    field_in_popup();
    if (r.field.picked.empty())
        return false;
    picked = std::exchange(r.field.picked, {});
    remember(r.models, picked);
    return picked != current;
}
// label names what the material is for: the drawer's title, and the field's text while it is empty.
bool material_field(const std::string &owner, const char *label, std::string &material, tk::MaterialRole role)
{
    auto &r = rt();
    const char *end = ImGui::FindRenderedTextEnd(label);
    const std::string title(label, end);
    field_controls(Open::Material, owner, !material.empty() ? tk::leaf(material) : title.empty() ? "No material" : title,
                   material.empty() ? "Choose a material" : material.c_str(), [&](ImVec2 p, float side) {
                       thumb(ImGui::GetWindowDrawList(), p, side, material, studio_px(6), provider_of(role, material));
                   });
    if (r.open != Open::Material || r.owner != owner)
        return false;
    r.field.owner = owner;
    r.field.material = material;
    r.field.role = role;
    r.field.title = title.empty() ? "Choose a material" : title;
    r.field.frame = ImGui::GetFrameCount();
    r.field.window = ImGui::GetCurrentWindow()->RootWindow->ID;
    field_in_popup();
    if (r.field.picked.empty())
        return false;
    auto picked = std::exchange(r.field.picked, {});
    remember(r.materials[std::size_t(role)], picked);
    if (picked == material)
        return false;
    // A material from an unloaded map package: load that package with it.
    if (const auto provider = provider_of(role, picked); !provider.empty())
        universal_add_map_providers({path_text(provider, false)});
    material = std::move(picked);
    return true;
}
bool colour_field(State &, const std::string &owner, std::array<float, 3> &rgb,
                  const std::function<std::vector<MapColour>()> &colours, const char *title)
{
    auto &r = rt();
    const bool was = r.open == Open::Colour && r.owner == owner;
    const auto shown = rgb;
    field_controls(Open::Colour, owner, hex(rgb), title, [&](ImVec2 p, float side) {
        ImGui::GetWindowDrawList()->AddRectFilled(p, {p.x + side, p.y + side}, colour_u32(shown), studio_px(6));
    });
    if (r.open != Open::Colour || r.owner != owner)
        return false;
    if (!was)
    {
        r.field.before = rgb;
        r.field.has_edit = false;
    }
    r.field.owner = owner;
    r.field.title = title;
    r.field.rgb = rgb;
    r.field.frame = ImGui::GetFrameCount();
    r.field.window = ImGui::GetCurrentWindow()->RootWindow->ID;
    r.field.colours = colours;
    field_in_popup();
    if (!std::exchange(r.field.has_edit, false))
        return false;
    rgb = r.field.edited;
    r.field.rgb = rgb;
    return true;
}
Vec3 cursor_ray(const State &s, ImVec2 origin, ImVec2 size)
{
    // Same projection as the viewport's own cursor ray.
    const auto mouse = ImGui::GetIO().MousePos;
    const double x = (mouse.x - origin.x - size.x * .5) / (size.y * .8660254),
                 y = -(mouse.y - origin.y - size.y * .5) / (size.y * .8660254);
    return normalized(s.camera.forward() + s.camera.right() * x + s.camera.up() * y);
}
bool take_escape(ImGuiID owner, bool in_popup = false)
{
    if (in_popup) // the popup's own Escape, which closes it, waits until the drawer is closed
        ImGui::SetKeyOwner(ImGuiKey_Escape, owner);
    if (ImGui::GetIO().WantTextInput || !ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
        (!in_popup && ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)))
        return false;
    // Later Escape handlers this frame (leaving the tool, clearing the selection) do not see this press.
    ImGui::SetKeyOwner(ImGuiKey_Escape, owner, ImGuiInputFlags_LockThisFrame);
    return true;
}
// What the map shows at the cursor that suits the open field: a surface's strongest material, or one an entity names.
std::string material_under(State &s, const PickResult &hit)
{
    const auto &catalog = material_catalog(rt().field.role);
    for (const auto &share : spot(s, hit))
        if (catalog.holds(share.name))
            return share.name;
    if (const auto *entity = find_entity(s, hit.id))
        for (const auto &[key, value] : entity->properties)
            if (catalog.holds(value))
                return value;
    return {};
}
// Picks a material, a model or a colour straight from the map: covers the viewport, so the click selects nothing.
void field_pick(State &s, ImVec2 origin, ImVec2 size)
{
    auto &r = rt();
    const auto &m = kit::met();
    const auto &t = kit::tok();
    if (size.x < 1 || size.y < 1)
        return;
    Overlay cover("##field-pick", origin, size, 0, 0, 0);
    ImGui::InvisibleButton("cover", size);
    const bool over = ImGui::IsItemHovered(), clicked = ImGui::IsItemClicked();
    if (!over)
        return;
    auto *d = ImGui::GetWindowDrawList();
    const auto mouse = ImGui::GetIO().MousePos;
    std::string line = r.open == Open::Model      ? "Point at a prop"
                       : r.open == Open::Material ? "Point at a surface that uses the material you want"
                                                  : "Point at a light";
    if (r.open != Open::Colour)
    {
        std::string name;
        if (const auto hit = pick_surface(s.geometry(), s.camera.eye, cursor_ray(s, origin, size), s.camera.forward());
            hit.id)
        {
            if (r.open == Open::Material)
                name = material_under(s, hit);
            else if (const auto *entity = find_entity(s, hit.id))
                if (name = entity->property("model"); !name.empty() && name.front() == '*')
                    name.clear();
        }
        if (!name.empty())
        {
            line = "Click to use " + tk::leaf(name);
            if (clicked)
            {
                r.field.picked = name;
                r.field_eyedropper = false;
            }
        }
        pickup_cursor(d);
    }
    else
    {
        refresh_map_colours(s);
        const MapColour *nearest = nullptr;
        float best = m.icon_button * m.icon_button;
        ImVec2 at_light{};
        for (const auto &c : r.map_colours)
            if (ImVec2 at; project(s.camera, c.at, origin, size, at))
            {
                d->AddCircleFilled(at, m.space_s, colour_u32(c.rgb));
                d->AddCircle(at, m.space_s, IM_COL32_BLACK, 0, 1.5f * m.scale);
                const float dx = at.x - mouse.x, dy = at.y - mouse.y;
                if (dx * dx + dy * dy < best)
                {
                    best = dx * dx + dy * dy;
                    nearest = &c;
                    at_light = at;
                }
            }
        if (nearest)
        {
            d->AddCircle(at_light, m.space_m, ring_colour, 0, 2 * m.scale);
            line = "Click to use " + hex(nearest->rgb);
            if (clicked)
            {
                r.field.edited = nearest->rgb;
                r.field.has_edit = true;
                r.field_eyedropper = false;
            }
        }
        pickup_cursor(d);
    }
    const auto extent = ImGui::CalcTextSize(line.c_str());
    const ImVec2 card{extent.x + m.space_m * 2, extent.y + m.space_s * 2}, p = beside_cursor(card, origin, size);
    d->AddRectFilled(p, {p.x + card.x, p.y + card.y}, t.popup, studio_px(8));
    d->AddText({p.x + m.space_m, p.y + m.space_s}, t.text, line.c_str());
}
void draw_field(State &s, ImVec2 origin, ImVec2 size, bool in_popup);
// The open picker, filling the current window whatever its size.
void picker_body(State &s)
{
    auto &r = rt();
    DrawerResult result;
    if (r.owner.empty())
    {
        result = browse(s, Open::Material, tk::MaterialRole::World, picker_title(), r.material, nullptr, r.eyedropper);
        if (!result.picked.empty())
            hold(result.picked); // on a full terrain the next stroke asks which material to replace
        if (result.eyedropper)
            r.eyedropper = !r.eyedropper;
    }
    else
    {
        if (r.open == Open::Colour)
        {
            auto rgb = r.field.rgb;
            bool edited = false;
            result = colour_drawer(s, rgb, edited);
            if (edited)
            {
                r.field.rgb = r.field.edited = rgb;
                r.field.has_edit = true;
            }
        }
        else
        {
            result = browse(s, r.open, r.field.role, picker_title(),
                            r.open == Open::Model ? r.field.model : r.field.material, r.field.device, r.field_eyedropper);
            if (!result.picked.empty())
                r.field.picked = result.picked;
        }
        if (result.eyedropper)
            r.field_eyedropper = !r.field_eyedropper;
    }
    if (result.close)
        close_drawer();
}
const char *picker_title()
{
    const auto &r = rt();
    return r.owner.empty() ? "Paint with" : r.field.title.c_str();
}
void picker_in(State &s, ImVec2 size)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kit::tok().panel);
    const bool open = ImGui::BeginChild("##picker", size, ImGuiChildFlags_AlwaysUseWindowPadding,
                                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (open)
        picker_body(s);
    ImGui::EndChild();
}
void docked_below(State &s, ImVec2 origin, ImVec2 size)
{
    auto &r = rt();
    r.titled = r.closable = true;
    r.movable = false;
    Overlay place("##picker-below", {origin.x, origin.y + size.y}, {size.x, r.drawer}, 0, kit::tok().panel, 0);
    picker_body(s);
}
// The picker as a dock panel: docked, tabbed or dragged out like every other panel.
void dock_panel(State &s, const char *window)
{
    auto &r = rt();
    const bool in_popup = !r.owner.empty() && r.field.in_popup;
    if (auto *w = ImGui::FindWindowByName(window); w && w->DockNode && r.raise)
    {
        // A popup would close with the tab it belongs to: the picker is drawn over its own place instead.
        if (in_popup || !w->DockNode->TabBar || (w->WasActive && w->DockTabIsVisible))
            r.raise = false;
        else
            w->DockNode->TabBar->NextSelectedTabId = w->TabId;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::SetNextWindowSize({studio_px(760), studio_px(470)}, ImGuiCond_FirstUseEver);
    bool keep = true;
    const bool open = ImGui::Begin((std::string(picker_title()) + "###" + (std::strstr(window, "###") + 3)).c_str(), &keep,
                                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
                                       ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::PopStyleVar();
    const auto *w = ImGui::GetCurrentWindow();
    r.panel = {{w->Pos.x, w->Pos.y + w->TitleBarHeight}, {w->Pos.x + w->Size.x, w->Pos.y + w->Size.y}};
    r.panel_frame = ImGui::GetFrameCount();
    r.titled = r.closable = w->Flags & ImGuiWindowFlags_NoTitleBar; // else its tab has both
    r.movable = r.titled && !in_popup;
    if (open && !in_popup)
        picker_in(s, ImGui::GetContentRegionAvail());
    ImGui::End();
    if (!keep)
        close_drawer();
    // A choice for a panel behind this one: that panel comes forward to take it.
    if (!r.owner.empty() && (r.field.has_edit || !r.field.picked.empty()) && !ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
        field_behind_picker())
        if (auto *own = ImGui::FindWindowByID(r.field.window); own->DockNode->TabBar)
            own->DockNode->TabBar->NextSelectedTabId = own->TabId;
}
// The picker as a floating card, for a user who chose that.
void card_panel(State &s)
{
    auto &r = rt();
    r.titled = r.movable = false; // the card has its title row and moves by its background
    r.closable = true;
    const auto at = ImGui::GetCursorScreenPos();
    const auto size = ImGui::GetContentRegionAvail();
    r.panel = {at, {at.x + size.x, at.y + size.y}};
    r.panel_frame = ImGui::GetFrameCount();
    r.raise = false;
    if (r.owner.empty() || !r.field.in_popup)
        picker_in(s, size);
}
// Called every frame with the viewport: picking for the field that has the picker open.
void field_drawer(State &s, ImVec2 origin, ImVec2 size)
{
    auto &r = rt();
    r.stage = &s;
    r.stage_origin = origin;
    r.stage_size = size;
    r.stage_frame = ImGui::GetFrameCount();
    if (r.open == Open::None)
        return;
    if (r.owner.empty()) // the brush's own drawer: viewport() draws it while painting
    {
        if (!s.material_paint_mode)
            close_drawer();
        return;
    }
    // The panel that asked is gone (another selection or tab).
    if (!field_live())
    {
        close_drawer();
        return;
    }
    draw_field(s, origin, size, false);
}
// A field in a popup: the popup has the mouse, so the drawer and the picking are drawn from there.
void field_in_popup()
{
    auto &r = rt();
    r.field.in_popup = Overlay::popup() != nullptr;
    if (r.field.in_popup && r.stage && r.stage_frame >= ImGui::GetFrameCount() - 1)
        draw_field(*r.stage, r.stage_origin, r.stage_size, true);
}
void draw_field(State &s, ImVec2 origin, ImVec2 size, bool in_popup)
{
    auto &r = rt();
    const auto &io = ImGui::GetIO();
    // A held button is a drag in the view, where Alt bypasses snapping.
    bool dragging = false;
    for (int button = 0; button < ImGuiMouseButton_COUNT; ++button)
        dragging |= io.MouseDown[button] && !io.MouseClicked[button];
    const bool picking = r.field_eyedropper ||
                         (io.KeyAlt && !dragging && !s.flying && !s.material_stroke &&
                          ImRect(origin, {origin.x + size.x, origin.y + size.y}).Contains(io.MousePos));
    if (picking && r.field.in_popup == in_popup)
        field_pick(s, origin, size);
    if (!in_popup && !layout_rt.hide_all && !s.flying)
    {
        auto *d = ImGui::GetWindowDrawList();
        if (picking)
            key_hints(d, origin, size, {{"Click", "pick up"}, {r.field_eyedropper ? "Esc" : "", "stop picking"}});
        else
            key_hints(d, origin, size, {{"Alt", "pick from map"}});
    }
    if (r.field.in_popup != in_popup)
        return;
    if (in_popup)
    {
        // The popup has the mouse: the picker is drawn from it, in the panel's own place.
        if (r.panel_frame >= ImGui::GetFrameCount() - 1 && r.panel.GetWidth() >= 1 && r.panel.GetHeight() >= 1)
        {
            Overlay place("##picker-over", r.panel.Min, r.panel.GetSize(), 0, kit::tok().panel, 0);
            picker_body(s);
        }
    }
    else if (r.drawer >= 1)
        docked_below(s, origin, size);
    const bool escape = take_escape(ImGui::GetID("##paint-escape"), in_popup);
    if (escape && r.field_eyedropper)
        r.field_eyedropper = false;
    else if (escape)
        close_drawer();
}

// ------------------------------------------------------------------ panel
constexpr const char *falloff_names[] = {"Smooth", "Linear", "Sharp", "Soft", "Constant"}; // TerrainFalloff order
Setup current_setup(const State &s)
{
    const auto &r = rt();
    const auto &b = s.material_brush;
    Setup out;
    if (r.blend.empty())
    {
        if (!r.material.empty())
            out.materials.push_back({r.material, 1.f});
    }
    else
        out.materials = r.blend;
    out.mode = int(b.mode);
    out.amount = r.amount;
    out.radius = b.radius;
    out.strength = b.strength;
    out.hardness = b.hardness;
    out.falloff = int(b.falloff);
    out.square = s.terrain_brush_shape == TerrainBrushShape::Square;
    out.projected = b.projected_plane;
    return out;
}
void use_setup(State &s, const Setup &setup)
{
    auto &r = rt();
    auto &b = s.material_brush;
    if (!setup.materials.empty())
        hold(setup.materials.front().name);
    if (setup.materials.size() > 1)
        r.blend = setup.materials;
    for (const auto &entry : terrain_material_paint_modes)
        if (int(entry.mode) == setup.mode)
            b.mode = entry.mode;
    r.amount = std::clamp(setup.amount, .01, 1.);
    b.radius = std::clamp(setup.radius, 1., std::max(1., tool_extent(s) * .5));
    if (setup.strength > 0)
        b.strength = setup.strength;
    b.hardness = std::clamp(setup.hardness, 0., std::nextafter(1., 0.));
    if (setup.falloff >= 0 && setup.falloff < int(std::size(falloff_names)))
        b.falloff = TerrainFalloff(setup.falloff);
    s.terrain_brush_shape = setup.square ? TerrainBrushShape::Square : TerrainBrushShape::Circle;
    b.projected_plane = setup.projected;
    s.status = "Painting with preset " + setup.name;
}
// Saved brushes: material or blend with every brush setting.
void setups_menu(State &s)
{
    auto &r = rt();
    if (!ImGui::BeginPopup("paint-presets"))
        return;
    const float width = studio_px(300), remove = kit::met().icon_button;
    if (r.setups.empty())
        ImGui::TextDisabled("No presets yet");
    std::size_t gone = r.setups.size();
    for (std::size_t i = 0; i < r.setups.size(); ++i)
    {
        const auto &setup = r.setups[i];
        ImGui::PushID(int(i));
        ImGui::AlignTextToFramePadding();
        if (ImGui::Selectable(setup.name.c_str(), false, ImGuiSelectableFlags_NoAutoClosePopups,
                              {width - remove - ImGui::GetStyle().ItemSpacing.x, 0}))
        {
            use_setup(s, setup);
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::BeginItemTooltip())
        {
            for (const auto &share : setup.materials)
                ImGui::Text("%s %d%%", tk::leaf(share.name).c_str(),
                            int(std::lround(share.amount * (setup.materials.size() > 1 ? 1. : setup.amount) * 100)));
            ImGui::Text("Size %.0f u", setup.radius);
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
        if (kit::icon_button("##remove", kit::Icon::Close, "Remove preset"))
            gone = i;
        ImGui::PopID();
    }
    if (gone < r.setups.size())
    {
        r.setups.erase(r.setups.begin() + std::ptrdiff_t(gone));
        ImGui::MarkIniSettingsDirty();
    }
    ImGui::Separator();
    ImGui::SetNextItemWidth(width);
    bool save = ImGui::InputTextWithHint("##name", "Name", &r.setup_name, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::BeginDisabled(r.setup_name.empty() || r.material.empty());
    save |= kit::primary_button("Save current", kit::Icon::None, {width, 0});
    ImGui::EndDisabled();
    if (save && !r.setup_name.empty() && !r.material.empty())
    {
        auto setup = current_setup(s);
        setup.name = std::exchange(r.setup_name, {});
        const auto same = std::find_if(r.setups.begin(), r.setups.end(), [&](const Setup &old) { return old.name == setup.name; });
        if (same == r.setups.end())
            r.setups.push_back(std::move(setup));
        else
            *same = std::move(setup);
        ImGui::MarkIniSettingsDirty();
    }
    ImGui::EndPopup();
}
void offer_close()
{
    rt().offer_close = true;
}
bool close_asked()
{
    return std::exchange(rt().close_asked, false);
}
void panel_header(State &s)
{
    auto &r = rt();
    const float width = action_width("Presets", false, true), height = studio_px(36);
    auto p = ImGui::GetCursorScreenPos();
    float right = p.x + ImGui::GetContentRegionAvail().x;
    if (std::exchange(r.offer_close, false))
    {
        right -= height;
        ImGui::SetCursorScreenPos({right, p.y});
        r.close_asked |= action("##close-tool", kit::Icon::Close, false, height);
        tk::tip("Close");
        right -= studio_px(8);
    }
    const char *title = "Paint materials";
    kit::push_font_semibold();
    const bool fits = p.x + ImGui::CalcTextSize(title).x + studio_px(8) <= right - width;
    kit::text_fit(ImGui::GetWindowDrawList(), {p.x, p.y + (height - ImGui::GetTextLineHeight()) / 2},
                  fits ? right - width : right, kit::tok().text, title);
    kit::pop_font();
    if (!fits) // a narrow panel gives Presets its own row
    {
        ImGui::SetCursorScreenPos(p);
        ImGui::Dummy({1, height});
        right = p.x + ImGui::GetContentRegionAvail().x;
        p.y = ImGui::GetCursorScreenPos().y;
    }
    ImGui::SetCursorScreenPos({fits ? std::max(p.x, right - width) : p.x, p.y});
    if (action("Presets", kit::Icon::None, ImGui::IsPopupOpen("paint-presets"), width, kit::Icon::ChevronDown))
        ImGui::OpenPopup("paint-presets");
    ImGui::SetNextWindowPos({right, p.y + height + studio_px(4)}, ImGuiCond_Appearing, {1, 0});
    setups_menu(s);
}
void current_material()
{
    auto &r = rt();
    std::string name = r.material.empty() ? "No material" : tk::leaf(r.material), full = r.material;
    if (r.blend.size() > 1)
    {
        name += " " + std::to_string(std::lround(r.blend.front().amount * 100)) + "%";
        full = tk::leaf(r.blend[0].name) + " with " + tk::leaf(r.blend[1].name);
    }
    ImGui::PushID("current");
    const auto [change, pick] =
        chooser(name, full.empty() ? "Choose a material" : full.c_str(), paint_drawer_open(), r.eyedropper,
                [&](ImVec2 p, float side) {
                    auto *d = ImGui::GetWindowDrawList();
                    thumb(d, p, side, r.material, studio_px(6));
                    if (r.blend.size() < 2)
                        return;
                    // The second material of a blend takes the lower right half.
                    if (const auto other = tk::material_thumbnail(r.blend[1].name, side); other.image)
                        d->AddImageQuad(texture(other.image), {p.x + side, p.y}, {p.x + side, p.y + side},
                                        {p.x, p.y + side}, {p.x, p.y + side}, {1, 0}, {1, 1}, {0, 1}, {0, 1});
                });
    ImGui::PopID();
    if (pick)
        r.eyedropper = !r.eyedropper;
    if (!change)
        return;
    if (paint_drawer_open())
        close_drawer();
    else
        open_paint_drawer();
}
void recent_row()
{
    const auto &recent = world_shelf().recent;
    if (recent.empty())
        return;
    constexpr int across = 6; // tiles in the row; the drawer's Recent list holds the rest
    ImGui::TextDisabled("Recent");
    const float gap = studio_px(7), side = std::max(1.f, (ImGui::GetContentRegionAvail().x - gap * (across - 1)) / across);
    std::string chosen;
    for (int i = 0; i < across && std::size_t(i) < recent.size(); ++i)
    {
        const auto &name = recent[std::size_t(i)];
        if (i)
            ImGui::SameLine(0, gap);
        ImGui::PushID(i);
        const auto p = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##recent", {side, side}))
            chosen = name;
        thumb(ImGui::GetWindowDrawList(), p, side, name, studio_px(5));
        if (ImGui::IsItemHovered())
            ImGui::GetWindowDrawList()->AddRect(p, {p.x + side, p.y + side}, kit::tok().text, studio_px(5));
        tk::tip(name.c_str());
        ImGui::PopID();
    }
    if (!chosen.empty())
        hold(chosen);
}
void layer_rows(State &s, const TerrainMesh &mesh)
{
    auto &r = rt();
    const auto &m = kit::met();
    const auto &t = kit::tok();
    const auto layers = layers_of(mesh);
    const bool replacing = !r.replacing.empty() && r.replace_on == mesh.id;
    heading_text(replacing ? "Replace which material?" : "On this terrain");
    if (replacing)
        note("This terrain already has " + std::to_string(capacity) + " materials. " + tk::leaf(r.replacing) +
             " will take the place of the one you choose.");
    else
    {
        const auto count = std::to_string(layers.size()) + " of " + std::to_string(capacity);
        ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(count.c_str()).x);
        ImGui::TextDisabled("%s", count.c_str());
    }
    const auto &measured = measure(s, mesh);
    const float height = studio_px(50), gap = studio_px(11), pad = studio_px(5);
    for (std::size_t i = 0; i < layers.size(); ++i)
    {
        ImGui::PushID(int(i));
        const auto p = ImGui::GetCursorScreenPos();
        const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
        const ImVec2 q{p.x + width, p.y + height};
        ImGui::SetNextItemAllowOverlap();
        const bool clicked = ImGui::InvisibleButton("##layer", {width, height});
        tk::tip(replacing ? "Replace this material. Its painted amounts stay."
                          : ("Paint with " + layers[i]).c_str());
        const bool orders = layers.size() > 1 && !replacing;
        if (orders)
            ImGui::OpenPopupOnItemClick("layer-menu", ImGuiPopupFlags_MouseButtonRight);
        const auto after = ImGui::GetCursorScreenPos();
        const bool over = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, q),
                   menu = orders && ImGui::IsPopupOpen("layer-menu"), held = !replacing && layers[i] == r.material;
        auto *d = ImGui::GetWindowDrawList();
        if (held || over || menu)
            d->AddRectFilled(p, q, held ? t.accent_soft : t.hover, studio_px(6));
        float x = p.x + pad;
        if (r.amounts)
        {
            const float tall = studio_px(28), wide = studio_px(14), at = p.y + (height - tall) / 2;
            d->AddRectFilled({x, at}, {x + wide, at + tall}, layer_colours[i], studio_px(3));
            x += wide + gap;
        }
        const float side = height - pad * 2;
        thumb(d, {x, p.y + pad}, side, layers[i], studio_px(5));
        x += side + gap;
        const float line = p.y + (height - ImGui::GetTextLineHeight()) / 2;
        const auto share = std::to_string(std::lround(measured.share[i] * 100)) + "%";
        const float right = q.x - gap - ImGui::CalcTextSize(share.c_str()).x;
        d->AddText({right, line}, t.dim, share.c_str());
        float end = right - m.space_s;
        if (orders && (over || menu))
        {
            end -= m.icon_button;
            ImGui::SetCursorScreenPos({end, p.y + (height - m.icon_button) / 2});
            if (kit::icon_button("##more", kit::Icon::More, "Order and remove"))
                ImGui::OpenPopup("layer-menu");
            ImGui::SetCursorScreenPos(after);
        }
        const auto name = tk::leaf(layers[i]);
        end -= i ? 0 : ImGui::CalcTextSize("base").x + m.space_s;
        kit::text_fit(d, {x, line}, end, t.text, name.c_str());
        if (!i)
            d->AddText({std::min(end, x + ImGui::CalcTextSize(name.c_str()).x) + m.space_s, line}, t.dim, "base");
        auto next = layers;
        if (ImGui::BeginPopup("layer-menu"))
        {
            if (ImGui::MenuItem("Move up", nullptr, false, i > 0))
                std::swap(next[i], next[i - 1]);
            if (ImGui::MenuItem("Move down", nullptr, false, i + 1 < layers.size()))
                std::swap(next[i], next[i + 1]);
            if (ImGui::MenuItem("Remove"))
                next.erase(next.begin() + std::ptrdiff_t(i));
            tk::tip("Where it was painted, the base shows instead");
            ImGui::EndPopup();
        }
        ImGui::PopID();
        if (next != layers)
        {
            apply_layers(s, mesh.id, next);
            return; // the terrain changed: its rows are drawn again next frame
        }
        if (!clicked)
            continue;
        if (!replacing)
        {
            hold(layers[i]);
            continue;
        }
        const auto name_in = r.replacing;
        if (replace_layer(s, mesh, i, name_in))
            stop_replacing();
        return;
    }
    if (r.amounts && measured.mixed &&
        note("Striped spots mix 3 or more materials. The game draws 2.", measured.fix.empty() ? nullptr : "Keep top 2"))
    {
        finish_material_stroke(s);
        auto next = mesh;
        for (const auto &change : measured.fix)
            next.vertices[change.index].material_weights = change.after;
        std::string error;
        if (s.editor.replace_terrain(std::move(next), error))
        {
            changed(s);
            s.status = "Kept the 2 strongest materials in each spot";
        }
        else
            s.status = error;
    }
}
// The brush edge: the material over the terrain's base, faded by the brush's own falloff.
void brush_strip(const State &s, const TerrainMesh *mesh)
{
    const auto &r = rt();
    const auto &m = kit::met();
    const auto p = ImGui::GetCursorScreenPos();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x), height = studio_px(62);
    ImGui::Dummy({width, height});
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, {p.x + width, p.y + height}, kit::tok().raised, studio_px(6));
    const auto layers = mesh ? layers_of(*mesh) : std::vector<std::string>{};
    auto options = s.material_brush;
    options.radius = 1;
    constexpr int cuts = 16; // columns per texture tile
    const float column = height / cuts;
    auto fill = [&](const std::string &name, auto &&alpha) {
        auto *view = tk::material_preview(name);
        if (!view)
            return;
        for (int i = 0; float(i) * column < width; ++i)
        {
            const float x = float(i) * column, end = std::min(width, x + column), u = float(i % cuts) / cuts;
            const float a = alpha((x + end) / width - 1);
            if (a > 0)
                d->AddImage(texture(view), {p.x + x, p.y}, {p.x + end, p.y + height}, {u, 0},
                            {u + (end - x) / height, 1}, IM_COL32(255, 255, 255, int(std::lround(a * 255))));
        }
    };
    if (!layers.empty())
        fill(layers.front(), [](float) { return 1.f; });
    fill(r.material, [&](float at) {
        return float(terrain_material_influence(std::abs(at), options) * (r.blend.empty() ? r.amount : 1.));
    });
    // The tiles are square; the panel colour around them rounds the corners.
    d->AddRect({p.x - m.scale, p.y - m.scale}, {p.x + width + m.scale, p.y + height + m.scale}, kit::tok().panel,
               studio_px(6), 0, 2 * m.scale);
}
void brush_settings(State &s)
{
    auto &r = rt();
    auto &b = s.material_brush;
    const double low = 1, high = std::max(1., tool_extent(s) * .5);
    const auto smaller = shortcut_label("terrain.smaller"), larger = shortcut_label("terrain.larger");
    slider_row("Size", "##blend-radius", b.radius, low, high, "%.0f u", ImGuiSliderFlags_Logarithmic,
               smaller.empty() || larger.empty()
                   ? "Brush radius"
                   : ("Brush radius. " + smaller + " and " + larger + " in the viewport change it.").c_str());
    // The brush works in steps of 1/30 s; strength is the share of the change 1 step makes. The core takes a rate,
    // whose own upper bound completes the change in 1 step.
    constexpr double step = 1. / 30, fastest = 1e4;
    double strength = 1 - std::exp(-b.strength * step);
    if (percent("Strength", "##blend-strength", strength, .01, 1, "How fast the material appears"))
        b.strength = strength >= 1 ? fastest : std::min(fastest, -std::log1p(-strength) / step);
    double soft = 1 - b.hardness;
    if (percent("Soft edge", "##blend-soft", soft, 0, 1, "How far the edge fades toward the centre"))
        b.hardness = std::clamp(1 - soft, 0., std::nextafter(1., 0.));
    ImGui::BeginDisabled(!r.blend.empty());
    percent("Paint up to", "##blend-amount", r.amount, .01, 1,
            r.blend.empty() ? "The most of this material a spot gets. Spots that hold more keep it."
                            : "A picked up blend keeps its own amounts");
    ImGui::EndDisabled();
    // Foldable, open at first: a quiet row with a chevron.
    bool *open = ImGui::GetStateStorage()->GetBoolRef(ImGui::GetID("##blend-shape-open"), true);
    const auto &t = kit::tok();
    const auto p = ImGui::GetCursorScreenPos();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x), height = studio_px(36), glyph = ImGui::GetFontSize() * .85f;
    if (ImGui::InvisibleButton("##blend-shape-row", {width, height}))
        *open = !*open;
    const ImU32 ink = ImGui::IsItemHovered() ? t.text : t.dim;
    const float text = p.x + studio_px(26);
    kit::draw_icon(ImGui::GetWindowDrawList(), *open ? kit::Icon::ChevronUp : kit::Icon::ChevronDown,
                   {p.x + studio_px(9), p.y + height / 2}, glyph, ink);
    kit::text_fit(ImGui::GetWindowDrawList(), {text, p.y + (height - ImGui::GetTextLineHeight()) / 2}, p.x + width, ink,
                  "Shape and falloff");
    if (!*open)
        return;
    int shape = s.terrain_brush_shape == TerrainBrushShape::Square ? 1 : 0;
    const char *shapes[] = {"Round", "Square"};
    if (segments("##blend-shape", shape, shapes, 2))
        s.terrain_brush_shape = shape ? TerrainBrushShape::Square : TerrainBrushShape::Circle;
    int falloff = int(b.falloff);
    if (segments("##blend-falloff", falloff, falloff_names, int(std::size(falloff_names))))
        b.falloff = TerrainFalloff(falloff);
    tk::tip("How strength fades toward the edge");
    tk::toggle("Flat projection", b.projected_plane, "Measure the brush on the surface plane");
}
// The terrain the panel lists: the selected one, else the one last under the brush, else the one nearest to the camera.
const TerrainMesh *listed_terrain(State &s)
{
    if (const auto *mesh = selected_terrain(s))
        return mesh;
    auto &r = rt();
    if (const auto *mesh = surface(s, r.listed))
        return mesh;
    const TerrainMesh *nearest = nullptr;
    double least = 0;
    for (const auto &terrain : s.editor.document().terrains)
    {
        if (terrain.kind != TerrainMeshKind::Surface)
            continue;
        for (const auto &v : terrain.vertices)
        {
            const double x = v.position.x - s.camera.eye.x, y = v.position.y - s.camera.eye.y,
                         z = v.position.z - s.camera.eye.z, away = x * x + y * y + z * z;
            if (!nearest || away < least)
            {
                nearest = &terrain;
                least = away;
            }
        }
    }
    r.listed = nearest ? nearest->id : ObjectId{};
    return nearest;
}
void panel(State &s)
{
    auto &r = rt();
    if (!s.material_paint_mode && !s.terrain_stroke && !s.live_paint_transaction)
    {
        s.material_paint_mode = true;
        s.sculpt_mode = false;
        s.paint_mode = false;
        changed(s);
    }
    const auto *mesh = listed_terrain(s);
    // Start with what the terrain already shows most: its last layer is the one painted over the others.
    if (r.material.empty() && mesh)
        if (const auto layers = layers_of(*mesh); !layers.empty())
            r.material = layers.back();
    if (!r.replacing.empty() && !surface(s, r.replace_on))
        stop_replacing();
    ImGui::PushID("blend-paint");
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {studio_px(8), studio_px(8)});
    panel_header(s);
    const char *modes[std::size(terrain_material_paint_modes)], *tips[std::size(terrain_material_paint_modes)];
    std::ranges::transform(terrain_material_paint_modes, modes, &TerrainMaterialPaintEntry::label);
    std::ranges::transform(terrain_material_paint_modes, tips, &TerrainMaterialPaintEntry::tip);
    const kit::Icon icons[] = {kit::Icon::Brush, kit::Icon::Eraser, kit::Icon::Wave};
    static_assert(std::size(icons) == std::size(modes));
    int mode = 0;
    for (std::size_t i = 0; i < std::size(modes); ++i)
        if (terrain_material_paint_modes[i].mode == s.material_brush.mode)
            mode = int(i);
    if (segments("##mode", mode, modes, int(std::size(modes)), icons, tips))
        s.material_brush.mode = terrain_material_paint_modes[mode].mode;
    tool_guide(s);
    current_material();
    if (r.eyedropper)
    {
        ImGui::TextDisabled("Pick up");
        const char *what[] = {"Material", "Blend pair", "Amount"};
        segments("##pick-up", r.pick_up, what, 3);
    }
    else
        recent_row();
    if (mesh)
        layer_rows(s, *mesh);
    else
        tk::hint("Drag on a terrain to paint. Its materials are listed here.");
    mesh = listed_terrain(s); // a row may have changed it
    heading_text("Brush");
    brush_strip(s, mesh);
    brush_settings(s);
    ImGui::PopStyleVar();
    ImGui::PopID();
}

// ------------------------------------------------------------------ viewport
// The brush material inside the ring and the Amounts colours are drawn by the canvas on the terrain itself.
void request_overlay(State &s, const TerrainMesh *mesh, const PickResult *brush)
{
    auto &r = rt();
    MapBlendOverlay o;
    if (s.rendered_revision != s.editor.revision())
        return;
    if (r.amounts)
    {
        o.amounts = true;
        for (std::size_t i = 0; i < capacity; ++i)
        {
            const auto c = ImGui::ColorConvertU32ToFloat4(layer_colours[i]);
            o.colours[i] = {c.x, c.y, c.z, 1};
        }
    }
    if (mesh && brush && !r.amounts)
    {
        const auto n = normalized(brush->normal);
        TerrainPoint t, b;
        terrain_brush_axes({n.x, n.y, n.z}, t, b);
        o.centre = {float(brush->position.x), float(brush->position.y), float(brush->position.z)};
        o.normal = {float(n.x), float(n.y), float(n.z)};
        o.tangent = {float(t.x), float(t.y), float(t.z)};
        o.bitangent = {float(b.x), float(b.y), float(b.z)};
        o.radius = float(s.material_brush.radius);
        o.hardness = float(s.material_brush.hardness);
        o.falloff = int(s.material_brush.falloff);
        o.square = s.terrain_brush_shape == TerrainBrushShape::Square;
        o.projected = s.material_brush.projected_plane;
        if (r.blend.empty())
            o.ghosts.push_back({r.material, float(r.amount), 0});
        else
            for (std::size_t i = 0; i < r.blend.size(); ++i)
            {
                float later = 0;
                for (std::size_t j = i + 1; j < r.blend.size(); ++j)
                    later += r.blend[j].amount;
                o.ghosts.push_back({r.blend[i].name, r.blend[i].amount, later});
            }
    }
    if (!o.amounts && o.ghosts.empty())
        return;
    // The surface terrains to colour: all of them for Amounts, else the one under the brush.
    std::unordered_map<ObjectId, const TerrainMesh *> wanted;
    for (const auto &terrain : s.editor.document().terrains)
        if (terrain.kind == TerrainMeshKind::Surface && (o.amounts || terrain.id == mesh->id))
            wanted.emplace(terrain.id, &terrain);
    for (const auto &range : s.geometry().solid_objects)
    {
        const auto found = wanted.find(range.id);
        if (found == wanted.end() || !range.count)
            continue;
        const auto *terrain = found->second;
        // One part per material run: the run's layers say which colour each vertex weight stands for.
        const auto &runs = s.geometry().material_ranges;
        const auto end = range.first + range.count;
        for (auto run = std::upper_bound(runs.begin(), runs.end(), range.first,
                                         [](std::size_t at, const MaterialRange &r) { return at < r.first + r.count; });
             run != runs.end() && run->first < end; ++run)
        {
            const auto first = std::max(run->first, range.first);
            MapBlendOverlay::Range part{first, std::min(run->first + run->count, end) - first,
                                        mesh && brush && range.id == mesh->id};
            const auto place = [&](std::size_t at, const std::string &name) {
                if (const int layer = layer_index(terrain->material_layers, name); layer >= 0)
                    part.layers[at] = std::size_t(layer);
            };
            place(0, run->material.name);
            for (std::size_t i = 0; i < run->material.layers.size(); ++i)
                if (!run->material.layers[i].empty())
                    place(i + 1, run->material.layers[i]);
            o.ranges.push_back(part);
        }
    }
    if (!o.ranges.empty())
        s.canvas->set_blend_overlay(std::move(o));
}
void eyedropper_card(const std::vector<Share> &found, ImDrawList *d, ImVec2 origin, ImVec2 size)
{
    const auto &r = rt();
    const auto &t = kit::tok();
    const auto what = PickUp(r.pick_up);
    std::string line = "Nothing to pick up here";
    if (!found.empty())
        line = what == PickUp::Amount ? "Click to paint up to " + std::to_string(std::lround(found.front().amount * 100)) + "%"
               : what == PickUp::Blend && found.size() > 1 ? "Click to use this blend elsewhere"
                                                           : "Click to paint with " + tk::leaf(found.front().name);
    const float pad = studio_px(12), bar = studio_px(12), row = studio_px(46), tile = studio_px(40), gap = studio_px(10),
                width = studio_px(336), inner = width - pad * 2,
                height = pad * 2 + ImGui::GetTextLineHeight() + (found.empty() ? 0 : bar + gap + row * float(found.size()) + gap);
    const auto p = beside_cursor({width, height}, origin, size);
    d->AddRectFilled(p, {p.x + width, p.y + height}, t.popup, studio_px(8));
    d->AddRect(p, {p.x + width, p.y + height}, t.line, studio_px(8));
    const float left = p.x + pad;
    float y = p.y + pad;
    if (!found.empty())
    {
        // How much of each material the spot holds.
        const float apart = studio_px(2), room = inner - apart * float(found.size() - 1);
        float total = 0, x = left;
        for (const auto &share : found)
            total += share.amount;
        for (const auto &share : found)
        {
            const float w = room * share.amount / total;
            if (auto *view = tk::material_preview(share.name))
                d->AddImageRounded(texture(view), {x, y}, {x + w, y + bar}, {0, 0}, {w / tile, bar / tile}, IM_COL32_WHITE,
                                   studio_px(3));
            else
                d->AddRectFilled({x, y}, {x + w, y + bar}, t.raised, studio_px(3));
            x += w + apart;
        }
        y += bar + gap;
        const std::size_t taken = what == PickUp::Blend ? 2 : 1; // the click takes these; the rest is shown faded
        for (std::size_t i = 0; i < found.size(); ++i)
        {
            const auto &share = found[i];
            const auto amount = std::to_string(std::lround(share.amount * 100)) + "%";
            const float text = y + (tile - ImGui::GetTextLineHeight()) / 2;
            thumb(d, {left, y}, tile, share.name, studio_px(5));
            kit::push_font_semibold();
            const float right = left + inner - ImGui::CalcTextSize(amount.c_str()).x;
            d->AddText({right, text}, t.text, amount.c_str());
            kit::pop_font();
            kit::text_fit(d, {left + tile + gap, text}, right - gap, t.text, tk::leaf(share.name).c_str());
            if (i >= taken)
                d->AddRectFilled({left, y}, {left + inner, y + tile}, kit::with_alpha(t.popup, .5f));
            y += row;
        }
        y += gap;
    }
    kit::text_fit(d, {left, y}, left + inner, found.empty() ? t.dim : accent_text(), line.c_str());
}
// Turns a brush face into a paintable surface with the face's own material and texture scale.
void make_paintable(State &s, FaceRef face)
{
    FaceSurfaceOptions options;
    for (const auto &entity : s.editor.document().entities)
        for (const auto &brush : entity.brushes)
            if (brush.id == face.brush_id && face.face_index < brush.faces.size())
            {
                const auto d = material_dimensions(brush.faces[face.face_index].material);
                options.material_width = unsigned(d[0]);
                options.material_height = unsigned(d[1]);
            }
    std::string error;
    FaceSurfaceGeometry geometry;
    ObjectId created{};
    if (!make_face_surface(s.editor.document(), face, options, geometry, error) ||
        !apply_face_surface(s.editor, face, options, created, error))
    {
        s.status = error;
        return;
    }
    s.selected_face.reset();
    s.editor.select(created);
    changed(s);
    s.status = "This face is terrain now. Drag to paint it.";
}
// at: beside the cursor while it hovers a brush face, or where the user clicked one.
void not_terrain_card(State &s, FaceRef face, ImVec2 at)
{
    auto &r = rt();
    Overlay card("##not-terrain", at, {studio_px(336), 0}, studio_px(12), kit::tok().popup, studio_px(8));
    heading_text("This is a brush, not terrain");
    ImGui::TextWrapped("Blends need terrain. Turn this face into a paintable surface to use it here.");
    if (kit::primary_button("Make paintable"))
    {
        r.brush_face.reset();
        make_paintable(s, face);
    }
    ImGui::SameLine();
    if (kit::secondary_button("Cancel"))
        r.brush_face.reset();
}
// Nothing here takes paint.
void blocked_cursor(ImDrawList *d)
{
    ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    const float radius = studio_px(13), line = 2.5f * kit::met().scale, slope = radius * .7071f;
    const auto at = ImGui::GetIO().MousePos;
    const ImU32 dark = IM_COL32(0, 0, 0, 150), amber = kit::tok().warn;
    for (const auto &[colour, thickness] : {std::pair{dark, line * 2}, std::pair{amber, line}})
    {
        d->AddCircle(at, radius, colour, 0, thickness);
        d->AddLine({at.x - slope, at.y - slope}, {at.x + slope, at.y + slope}, colour, thickness);
    }
}
void radius_keys(State &s)
{
    if (ImGui::GetIO().WantTextInput || s.flying)
        return;
    const bool smaller = shortcut_pressed("terrain.smaller", true), larger = shortcut_pressed("terrain.larger", true);
    if (smaller != larger)
        s.material_brush.radius =
            std::clamp(s.material_brush.radius * (larger ? 1.25 : .8), 1., std::max(1., tool_extent(s) * .5));
}
void paint(State &s, const TerrainMesh &mesh, const PickResult &hit, bool erase)
{
    auto &r = rt();
    if (!s.material_stroke)
    {
        const auto mode = erase ? TerrainMaterialPaintMode::Erase : s.material_brush.mode;
        if (mode == TerrainMaterialPaintMode::Paint)
        {
            if (r.material.empty())
            {
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    open_paint_drawer();
                    s.status = "Choose a material to paint with";
                }
                return;
            }
            // Waiting for the user: only a new click asks again.
            if (r.replace_on == mesh.id && !r.replacing.empty() && !ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                return;
            if (!ready_layers(s, mesh))
                return;
        }
        else if (mode == TerrainMaterialPaintMode::Erase && layer_index(mesh.material_layers, r.material) < 0)
        {
            s.status = r.material.empty() ? "Choose the material to erase"
                                          : tk::leaf(r.material) + " is not on this terrain";
            return;
        }
        else if (mesh.material_layers.empty())
            return;
        // Dabs patch the drawn surface in place, so it has to show the current map first.
        if (s.rebuild || build_in_flight(s) || s.rendered_revision != s.editor.revision())
            return;
        remember_live_geometry(s);
        s.editor.select(mesh.id);
        redo_box::stroke_begin(s);
        s.editor.begin_transaction();
        s.material_stroke = true;
        s.material_stroke_id = mesh.id;
        s.material_brush_time = ImGui::GetTime() - 1. / 30;
    }
    if (s.material_stroke_id != mesh.id)
        return;
    const double now = ImGui::GetTime();
    if (now - s.material_brush_time < 1. / 30)
        return;
    const auto normal = normalized(hit.normal);
    auto options = s.material_brush;
    options.center = {hit.position.x, hit.position.y, hit.position.z};
    options.direction = {normal.x, normal.y, normal.z};
    options.shape = s.terrain_brush_shape;
    options.seconds = std::min(.1, now - s.material_brush_time);
    options.layer = unsigned(std::max(0, layer_index(mesh.material_layers, r.material)));
    if (erase)
        options.mode = TerrainMaterialPaintMode::Erase;
    if (options.mode == TerrainMaterialPaintMode::Paint)
    {
        options.opacity = r.amount;
        options.blend = !r.blend.empty();
        for (const auto &share : r.blend)
            if (const int layer = layer_index(mesh.material_layers, share.name); layer >= 0)
                options.weights[std::size_t(layer)] = share.amount;
    }
    s.material_brush_time = now;
    std::string error;
    const auto id = mesh.id; // the dab may move the document's terrain list
    if (redo_box::material_dab(s, id, options, error))
    {
        if (!refresh_material_weights(s, id))
            changed(s);
    }
    else if (!error.empty())
        s.status = error;
}
void view_controls(ImVec2 origin, ImVec2 size, ImDrawList *d)
{
    auto &r = rt();
    const auto &m = kit::met();
    const auto &t = kit::tok();
    const bool floating = map_layout::floating() && !layout_rt.hide_all;
    const float top = origin.y + studio_header_height(size.x),
                left = origin.x + layout_rt.overlay_left + m.space_s, height = m.control_h;
    const char *title = "Paint materials";
    d->AddRectFilled({left, top}, {left + ImGui::CalcTextSize(title).x + m.space_m * 2, top + height},
                     kit::with_alpha(t.bg, .88f), studio_px(6));
    d->AddText({left + m.space_m, top + (height - ImGui::GetTextLineHeight()) / 2}, t.text, title);
    // Right edge, under the viewport's frame rate chip.
    static float width = 0;
    const float edge = origin.x + size.x - studio_px(floating && !layout_rt.slot_hidden[int(map_layout::Slot::Right)] ? 372 : 10);
    Overlay view("##blend-view", {edge - width, top + studio_px(26) + m.space_s}, {0, 0}, 0, 0, 0);
    const char *views[] = {"Materials", "Amounts"};
    const char *tips[] = {"Show the materials", "Colour the terrain by how much of each material it holds"};
    ImGui::BeginGroup(); // its size is both segments, not the last one
    kit::segmented("##view", &r.amounts, views, 2, nullptr, tips);
    ImGui::EndGroup();
    width = ImGui::GetItemRectSize().x;
}
void viewport(State &s, bool hovered, const PickResult &hit, ImDrawList *d, ImVec2 origin, ImVec2 size)
{
    auto &r = rt();
    auto &io = ImGui::GetIO();
    const bool escape = (s.material_stroke || r.brush_face || !r.replacing.empty() || r.eyedropper ||
                         paint_drawer_open()) &&
                        take_escape(ImGui::GetID("##paint-escape"));
    if (s.material_stroke && (io.AppFocusLost || s.flying || !io.MouseDown[0] || escape))
    {
        finish_material_stroke(s);
        r.press_used = true; // cancelled with the button still down: it does not start another stroke
    }
    else if (escape)
    {
        if (r.brush_face)
            r.brush_face.reset();
        else if (!r.replacing.empty())
            stop_replacing();
        else if (r.eyedropper)
            r.eyedropper = false;
        else
            close_drawer();
    }
    const auto *mesh = surface(s, hit.id);
    const bool over = hovered && !s.flying;
    if (over && mesh)
        r.listed = mesh->id;
    const bool picking = r.eyedropper || (over && io.KeyAlt && !s.material_stroke);
    const bool erase = shortcut_held("brush.invert") && s.material_brush.mode == TerrainMaterialPaintMode::Paint;
    const bool painting = over && !picking && mesh && (!s.material_stroke || s.material_stroke_id == mesh->id);
    // The press that closed a card or picked something up does not paint, however long it is held.
    if (!io.MouseDown[0])
        r.press_used = false;
    else if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        r.press_used = picking || r.brush_face.has_value();
    if (over)
        radius_keys(s);
    request_overlay(s, mesh,
                    painting && !io.MouseDown[0] && !erase && !r.material.empty() &&
                            s.material_brush.mode == TerrainMaterialPaintMode::Paint
                        ? &hit
                        : nullptr);
    if (painting)
    {
        const auto &shape = footprint(s, *mesh, hit);
        const bool erasing = erase || s.material_brush.mode == TerrainMaterialPaintMode::Erase;
        const auto colour = erasing ? erase_colour : ring_colour;
        const float scale = kit::met().scale;
        outline(s, shape.edge, false, IM_COL32(0, 0, 0, 150), 4.5f * scale, d, origin, size);
        outline(s, shape.edge, false, colour, 2.5f * scale, d, origin, size);
        if (s.material_brush.hardness > 0 && s.material_brush.falloff != TerrainFalloff::Constant)
            outline(s, shape.core, true, kit::with_alpha(colour, .75f), 1.3f * scale, d, origin, size);
        d->AddCircleFilled(io.MousePos, 3 * scale, colour);
    }
    if (!s.flying && !layout_rt.hide_all && r.owner.empty()) // an open field's drawer shows its own keys
    {
        const auto invert = shortcut_label("brush.invert"), smaller = shortcut_label("terrain.smaller"),
                   larger = shortcut_label("terrain.larger");
        if (picking)
            key_hints(d, origin, size, {{"Click", "pick up"}, {r.eyedropper ? "Esc" : "", "back to painting"}});
        else
            key_hints(d, origin, size,
                      {{"Drag", "paint"},
                       {invert, "erase"},
                       {smaller.empty() || larger.empty() ? std::string() : smaller + " " + larger, "size"},
                       {"Alt", "pick from map"}});
    }
    if (over && picking)
    {
        const auto found = spot(s, hit);
        pickup_cursor(d);
        eyedropper_card(found, d, origin, size);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !found.empty())
        {
            pick_up(s, found);
            r.eyedropper = false;
        }
    }
    view_controls(origin, size, d);
    // Overlays may edit the map; painting below reads the terrain again.
    auto card_place = [&] {
        return beside_cursor({studio_px(336), ImGui::GetTextLineHeightWithSpacing() * 4 + ImGui::GetFrameHeight() +
                                                  studio_px(24)},
                             origin, size);
    };
    if (r.brush_face)
        not_terrain_card(s, *r.brush_face, r.card);
    else if (over && !picking && !s.material_stroke && hit.brush_face())
    {
        r.card = card_place();
        blocked_cursor(d);
        not_terrain_card(s, FaceRef{hit.id, hit.face_index}, r.card);
    }
    if (paint_drawer_open() && r.drawer >= 1)
        docked_below(s, origin, size);
    if (!painting && !(over && !picking && !mesh))
        return;
    if (!mesh)
    {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hit.brush_face())
        {
            r.brush_face = FaceRef{hit.id, hit.face_index};
            r.card = card_place(); // stays here until it is answered
        }
        return;
    }
    if (r.press_used)
    {
        r.brush_face.reset();
        return;
    }
    if (!io.MouseDown[0])
        return;
    if (const auto *now = surface(s, hit.id))
        paint(s, *now, hit, erase);
}
} // namespace blend_paint

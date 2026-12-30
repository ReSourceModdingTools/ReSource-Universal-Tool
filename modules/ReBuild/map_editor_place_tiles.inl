// Included in map_editor_place_ui.cpp after map_editor_presets_browser.inl (editor anonymous namespace).
// The picture tiles of the Spawns, Entities, Lighting and Structure Templates panes, and the view of the object that
// is placed next, shown in Properties while it is on the cursor. What the 3 panes show first is data:
// foundation/profiles/rebuild/place-panes.json.
namespace place_ui
{
namespace qpu = quick_presets_ui;
namespace ql = quick_lighting;
using qpu::qp::iequal;

// ---------------------------------------------------------------- data
struct Tile
{
    std::string label, about, key, model;
    std::string category, card; // a card of another Place category instead of an entity
    std::string drawing;
    ImU32 box = 0;
    std::optional<Entity> entity;
    std::optional<GameplayKind> gameplay;
};
struct Section
{
    std::string title;
    int columns = 2;
    std::vector<Tile> tiles;
};
struct Count
{
    std::string label, kind, classname, except;
    std::size_t found = 0;
};
struct Pane
{
    std::string category, search, counts_title;
    bool showcase = false;
    std::vector<Section> sections;
    std::vector<Count> counts;
    std::vector<std::pair<std::string, std::string>> teams;
    std::vector<std::array<double, 3>> swatches;
    double slider_intensity = 1, slider_radius = 1;
};
struct Ui
{
    std::vector<Pane> panes;
    std::uint64_t generation = ~std::uint64_t{};
    // The tile or template on the cursor, known by the serial of its hologram.
    std::string picked;
    std::uint64_t picked_serial = 0;
    Tile picked_tile;
    qpu::qp::Preset preset; // the picked template; no name: none
    std::vector<Tile> recent;
    std::uint64_t recent_serial = 0;
    int segment = 0;
    int details_frame = -10;
    // Objects of this map for the rows of the next object, redone when the map changes.
    std::uint64_t rows_revision = ~std::uint64_t{};
    std::string rows_key;
    std::vector<ObjectId> rows;
    entity_io::Connection output;
    bool output_open = false;
    // Radius handle of the selected light.
    ObjectId dragged = 0;
    int owned_frame = -10;
};
Ui &ui_state()
{
    static Ui u;
    return u;
}
ImU32 rgb_of(double r, double g, double b)
{
    return ImGui::ColorConvertFloat4ToU32({float(r), float(g), float(b), 1.f});
}
const rsr::map::GameplayPreset *gameplay_named(std::string_view kind)
{
    // The profile names each kind; the loaded presets carry the same label.
    const auto *list = rb_profile::member(rsr::map::rb_profile_json("rebuild/gameplay-presets.json"), "presets");
    if (!list || !list->IsArray())
        return nullptr;
    for (const auto &row : list->GetArray())
        if (rb_profile::text(row, "kind") == kind)
            for (const auto &p : rsr::map::zipline_gameplay_presets())
                if (rb_profile::text(row, "label") == p.label)
                    return &p;
    return nullptr;
}
// The entity a class tile places: the shipped preset of the class, else a bare entity when the game has the class.
std::optional<Entity> entity_of_class(State &s, std::string_view cls)
{
    for (const auto &p : qpu::rt().lib.presets)
        if (p.kind == "entity" && p.source != "harvest" && p.entities.size() == 1 && iequal(qpu::classname_of(p), cls))
        {
            std::vector<Brush> brushes;
            std::vector<Entity> entities;
            if (qpu::entity_payload(s, p, brushes, entities) && entities.size() == 1)
                return std::move(entities.front());
        }
    if (!rb_find_entity_s3(cls))
        return {};
    Entity e;
    e.set_property("classname", std::string(cls));
    return e;
}
void load(State &s)
{
    auto &u = ui_state();
    if (!qpu::rt().loaded)
        qpu::reload();
    if (u.generation == qpu::rt().generation)
        return;
    u.generation = qpu::rt().generation;
    u.panes.clear();
    const auto *list = rb_profile::member(rsr::map::rb_profile_json("rebuild/place-panes.json"), "panes");
    if (!list || !list->IsArray())
        return;
    auto text = [](const rapidjson::Value &v, const char *key) { return std::string(rb_profile::text(v, key)); };
    auto rows = [](const rapidjson::Value &v, const char *key, auto &&each) {
        if (const auto *a = rb_profile::member(&v, key); a && a->IsArray())
            for (const auto &row : a->GetArray())
                each(row);
    };
    auto vec3 = [](const rapidjson::Value &v, std::array<double, 3> &out) {
        if (!v.IsArray() || v.Size() != 3)
            return false;
        for (rapidjson::SizeType i = 0; i < 3; ++i)
        {
            if (!v[i].IsNumber())
                return false;
            out[i] = v[i].GetDouble();
        }
        return true;
    };
    for (const auto &row : list->GetArray())
    {
        Pane pane;
        pane.category = text(row, "category");
        pane.search = text(row, "search");
        pane.counts_title = text(row, "counts_title");
        if (const auto *b = rb_profile::member(&row, "showcase"))
            pane.showcase = b->IsBool() && b->GetBool();
        pane.slider_intensity = rb_profile::real(row, "slider_intensity", 1);
        pane.slider_radius = rb_profile::real(row, "slider_radius", 1);
        rows(row, "counts", [&](const auto &c) {
            pane.counts.push_back({text(c, "label"), text(c, "kind"), text(c, "classname"), text(c, "except")});
        });
        rows(row, "teams", [&](const auto &c) { pane.teams.emplace_back(text(c, "label"), text(c, "value")); });
        rows(row, "swatches", [&](const auto &c) {
            if (std::array<double, 3> v{}; vec3(c, v))
                pane.swatches.push_back(v);
        });
        rows(row, "sections", [&](const auto &c) {
            Section section;
            section.title = text(c, "title");
            section.columns = std::max(1, int(rb_profile::real(c, "columns", 2)));
            ImU32 box = 0;
            if (const auto *b = rb_profile::member(&c, "box"))
                if (std::array<double, 3> v{}; vec3(*b, v))
                    box = rgb_of(v[0], v[1], v[2]);
            rows(c, "tiles", [&](const auto &v) {
                Tile t;
                t.label = text(v, "label");
                t.about = text(v, "about");
                t.key = pane.category + '\x1f' + section.title + '\x1f' + t.label;
                t.model = text(v, "model");
                t.drawing = text(v, "drawing");
                t.card = text(v, "card");
                t.category = text(v, "category");
                t.box = box;
                if (const auto kind = rb_profile::text(v, "gameplay"); !kind.empty())
                {
                    const auto *preset = gameplay_named(kind);
                    if (!preset)
                        return;
                    t.gameplay = preset->kind;
                    if (t.model.empty())
                        t.model = preset->model;
                }
                else if (t.card.empty())
                {
                    t.entity = entity_of_class(s, rb_profile::text(v, "classname"));
                    if (!t.entity)
                        return;
                    if (const auto *own = rb_profile::member(&v, "properties"); own && own->IsObject())
                        for (auto kv = own->MemberBegin(); kv != own->MemberEnd(); ++kv)
                            t.entity->set_property(kv->name.GetString(), std::string(rb_profile::text(kv->value)));
                }
                // Resolved while drawing: the character data loads in the background.
                if (const auto shows = rb_profile::text(v, "shows"); t.model.empty() && !shows.empty())
                    t.model = '=' + std::string(shows);
                section.tiles.push_back(std::move(t));
            });
            if (!section.tiles.empty())
                pane.sections.push_back(std::move(section));
        });
        u.panes.push_back(std::move(pane));
    }
}
Pane *pane_of(State &s, std::string_view category)
{
    load(s);
    for (auto &p : ui_state().panes)
        if (p.category == category)
            return &p;
    return nullptr;
}
const char *search_hint(State &s, std::string_view category)
{
    const auto *p = pane_of(s, category);
    return p && !p->search.empty() ? p->search.c_str() : "Search";
}

// ---------------------------------------------------------------- pictures
// An ellipse that runs from one colour in the middle to another at the edge.
void radial(ImDrawList *d, ImVec2 c, float rx, float ry, ImU32 inner, ImU32 outer)
{
    constexpr int n = 48; // corners of the drawn circle
    const auto uv = ImGui::GetFontTexUvWhitePixel();
    d->PrimReserve(n * 3, n + 1);
    const auto base = d->_VtxCurrentIdx;
    d->PrimWriteVtx(c, uv, inner);
    for (int i = 0; i < n; ++i)
    {
        const float a = float(i) * 6.2831853f / n;
        d->PrimWriteVtx({c.x + std::cos(a) * rx, c.y + std::sin(a) * ry}, uv, outer);
    }
    for (int i = 0; i < n; ++i)
    {
        d->PrimWriteIdx(ImDrawIdx(base));
        d->PrimWriteIdx(ImDrawIdx(base + 1 + i));
        d->PrimWriteIdx(ImDrawIdx(base + 1 + (i + 1) % n));
    }
}
// A strip that runs from the edge a b to the edge c e.
void beam(ImDrawList *d, ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 e, ImU32 start, ImU32 end)
{
    const auto uv = ImGui::GetFontTexUvWhitePixel();
    d->PrimReserve(6, 4);
    const auto base = d->_VtxCurrentIdx;
    d->PrimWriteVtx(a, uv, start);
    d->PrimWriteVtx(b, uv, start);
    d->PrimWriteVtx(c, uv, end);
    d->PrimWriteVtx(e, uv, end);
    for (int i : {0, 1, 2, 0, 2, 3})
        d->PrimWriteIdx(ImDrawIdx(base + i));
}
void light_drawing(ImDrawList *d, std::string_view kind, ImVec2 lo, ImVec2 hi, ImU32 colour)
{
    const float w = hi.x - lo.x, h = hi.y - lo.y, u = std::min(w, h);
    const ImVec2 c{(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f};
    const ImU32 clear = ui::with_alpha(colour, 0), soft = ui::with_alpha(colour, .45f),
                faint = ui::with_alpha(colour, .28f), white = IM_COL32(255, 255, 255, 255);
    d->PushClipRect(lo, hi, true);
    if (kind == "spot")
    {
        const ImVec2 top{c.x, lo.y + u * .16f};
        const float floor = hi.y - u * .2f, spread = u * .34f;
        beam(d, {top.x - u * .03f, top.y}, {top.x + u * .03f, top.y}, {c.x + spread, floor}, {c.x - spread, floor},
             ui::with_alpha(colour, .8f), ui::with_alpha(colour, .1f));
        radial(d, {c.x, floor}, spread, spread * .28f, soft, faint);
        d->AddCircleFilled(top, u * .05f, white);
    }
    else if (kind == "sun")
    {
        const ImVec2 sun{lo.x + w * .26f, lo.y + h * .28f};
        beam(d, {sun.x - u * .09f, sun.y + u * .09f}, {sun.x + u * .09f, sun.y - u * .09f}, {hi.x, hi.y - h * .28f},
             {lo.x + w * .52f, hi.y}, soft, clear);
        radial(d, sun, u * .3f, u * .3f, soft, clear);
        d->AddCircleFilled(sun, u * .13f, colour, 48);
    }
    else if (kind == "dynamic")
    {
        const float r = u * .1f, step = std::min(w * .26f, u * .42f);
        for (int i = 0; i < 3; ++i)
        {
            const ImVec2 p{c.x + float(i - 1) * step, c.y};
            const float on = 1 - float(i) * .42f;
            radial(d, p, r * 2.6f, r * 2.6f, ui::with_alpha(colour, .5f * on), clear);
            d->AddCircleFilled(p, r, ui::with_alpha(colour, on), 32);
        }
    }
    else if (kind == "probe" || kind == "cubemap")
    {
        const float r = u * .32f;
        const bool mirror = kind == "cubemap";
        d->AddCircleFilled(c, r, mirror ? IM_COL32(38, 52, 68, 255) : IM_COL32(60, 64, 70, 255), 64);
        if (mirror)
        {
            // Sky above a horizon, bent over the ball.
            d->PathArcTo(c, r, 3.1415927f, 6.2831853f, 32);
            d->PathFillConvex(IM_COL32(126, 170, 205, 255));
            radial(d, c, r, r * .22f, IM_COL32(196, 206, 210, 255), IM_COL32(126, 170, 205, 0));
        }
        else
            radial(d, {c.x - r * .2f, c.y - r * .24f}, r * .74f, r * .74f, IM_COL32(214, 218, 224, 255),
                   IM_COL32(214, 218, 224, 0));
        radial(d, {c.x - r * .4f, c.y - r * .46f}, r * .24f, r * .2f, white, IM_COL32(255, 255, 255, 0));
    }
    else
    {
        const bool lit_floor = kind == "point";
        if (lit_floor)
            radial(d, {c.x, hi.y - u * .16f}, u * .5f, u * .12f, faint, clear);
        const ImVec2 at{c.x, lit_floor ? c.y - u * .06f : c.y};
        radial(d, at, u * .42f, u * .42f, ui::with_alpha(colour, .75f), clear);
        d->AddCircleFilled(at, u * .07f, white, 32);
    }
    d->PopClipRect();
}
// A volume: a tinted isometric box with its edges.
void box_drawing(ImDrawList *d, ImVec2 lo, ImVec2 hi, ImU32 colour)
{
    const float u = std::min(hi.x - lo.x, hi.y - lo.y) * .34f, x = u * .8660254f, y = u * .5f;
    const ImVec2 c{(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f};
    const ImVec2 p[] = {{c.x, c.y - u}, {c.x + x, c.y - y}, {c.x + x, c.y + y},
                        {c.x, c.y + u}, {c.x - x, c.y + y}, {c.x - x, c.y - y}};
    d->AddConvexPolyFilled(p, 6, ui::with_alpha(colour, .16f));
    for (int i : {0, 2, 4})
        d->AddLine(c, p[i], ui::with_alpha(colour, .4f), studio_px(1));
    for (int i : {1, 3, 5})
        d->AddLine(c, p[i], colour, studio_px(1.5f));
    d->AddPolyline(p, 6, colour, ImDrawFlags_Closed, studio_px(1.5f));
}
// The model on the plain panel with its own bounds. facing also draws which way it looks.
bool model_picture(ID3D11Device *device, const std::string &name, ImVec2 lo, ImVec2 hi, ImU32 box, bool facing)
{
    const float w = hi.x - lo.x, h = hi.y - lo.y, side = std::min(w, h);
    if (!device || side <= 0)
        return false;
    const auto model = tool_kit::model_for_preview(name, rsr::map::npc_asset_package);
    if (!model)
        return false;
    using Pose = rsr::map::ModelThumbnailPose;
    const auto shot = map_model_thumbnail(device, model, map_assets_catalog_revision(),
                                          std::uint64_t(ImGui::GetFrameCount()),
                                          rsr::map::model_thumbnail_alone ? Pose::alone : Pose::reference, {}, {}, 0,
                                          tool_kit::thumbnail_pixels(side));
    if (!shot.image)
        return false;
    // Image space: -1..1 both ways, up is +y. 8 corners, then the line from the middle to the front.
    std::array<ImVec2, 10> at{};
    ImVec2 min{-1, -1}, max{1, 1};
    bool boxed = shot.camera && box;
    if (boxed)
    {
        const auto &a = model->bounds_min, &b = model->bounds_max;
        const float ahead = std::max(b[0] - a[0], b[1] - a[1]) * .5f;
        const std::size_t points = facing ? 10 : 8;
        for (std::size_t k = 0; k < points && boxed; ++k)
        {
            PreviewVec3 v{};
            if (k < 8)
                v = {k & 1 ? b[0] : a[0], k & 2 ? b[1] : a[1], k & 4 ? b[2] : a[2]};
            else
                v = {k == 8 ? (a[0] + b[0]) * .5f : b[0] + ahead, (a[1] + b[1]) * .5f, a[2]};
            const auto &m = *shot.camera;
            float q[4]{};
            for (std::size_t i = 0; i < 4; ++i)
                q[i] = v[0] * m[i] + v[1] * m[4 + i] + v[2] * m[8 + i] + m[12 + i];
            boxed = q[3] > 0;
            if (!boxed)
                break;
            at[k] = {q[0] / q[3], q[1] / q[3]};
            min = k ? ImVec2{std::min(min.x, at[k].x), std::min(min.y, at[k].y)} : at[k];
            max = k ? ImVec2{std::max(max.x, at[k].x), std::max(max.y, at[k].y)} : at[k];
        }
        if (!boxed)
            min = {-1, -1}, max = {1, 1};
    }
    const float margin = boxed ? studio_px(6) : 0;
    const float scale = std::min({side * .5f, (w - 2 * margin) / std::max(max.x - min.x, 1e-4f),
                                  (h - 2 * margin) / std::max(max.y - min.y, 1e-4f)});
    const ImVec2 mid{(min.x + max.x) * .5f, (min.y + max.y) * .5f}, c{(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f};
    auto on = [&](ImVec2 p) { return ImVec2{c.x + (p.x - mid.x) * scale, c.y - (p.y - mid.y) * scale}; };
    auto *d = ImGui::GetWindowDrawList();
    d->PushClipRect(lo, hi, true);
    d->AddImage(ImTextureRef(reinterpret_cast<ImTextureID>(shot.image)), on({-1, 1}), on({1, -1}));
    if (boxed)
    {
        for (std::size_t k = 0; k < 8; ++k)
            for (std::size_t bit : {1, 2, 4})
                if (!(k & bit))
                    d->AddLine(on(at[k]), on(at[k | bit]), box, studio_px(1.5f));
        if (facing)
            d->AddLine(on(at[8]), on(at[9]), box, studio_px(2));
    }
    d->PopClipRect();
    return true;
}
// A class without a model: its marker box, and a line the way it faces.
void marker_picture(State &s, const Entity &e, ImVec2 lo, ImVec2 hi, ImU32 box)
{
    static MarkerDefaultsCache cache;
    const auto style = marker_style(cache, e, e.property("classname"), s.effects.marker_size);
    qpu::Content c;
    auto corner = [&](int k) {
        return Vec3{k & 1 ? style.maxs.x : style.mins.x, k & 2 ? style.maxs.y : style.mins.y,
                    k & 4 ? style.maxs.z : style.mins.z};
    };
    for (int k = 0; k < 8; ++k)
        for (int bit : {1, 2, 4})
            if (!(k & bit))
                c.edges.push_back({corner(k), corner(k | bit)});
    if (style.oriented)
    {
        const Vec3 mid = (style.mins + style.maxs) * .5;
        c.edges.push_back({mid, mid + placement::angle_axes(style.angles)[0] * (style.maxs.x - style.mins.x)});
    }
    qpu::frame_outline(c);
    if (c.framed)
        qpu::draw_outline(c, lo, hi, box ? box : ui::tok().text);
}
ImU32 light_colour(const Entity &e)
{
    const auto c = ql::colour(e);
    return rgb_of(std::clamp(c[0] / 255, 0., 1.), std::clamp(c[1] / 255, 0., 1.), std::clamp(c[2] / 255, 0., 1.));
}
void tile_picture(State &s, ID3D11Device *device, const Tile &t, ImVec2 lo, ImVec2 hi)
{
    auto *d = ImGui::GetWindowDrawList();
    if (t.drawing == "volume")
        return box_drawing(d, lo, hi, t.box ? t.box : ui::tok().warn);
    if (!t.drawing.empty())
        return light_drawing(d, t.drawing, lo, hi, t.entity ? light_colour(*t.entity) : ui::tok().text);
    std::string name = t.model;
    if (name.starts_with('='))
        name = placement::class_model(std::string_view(name).substr(1));
    if (name.empty() && t.entity)
        name = placement::entity_model_name(*t.entity);
    const bool facing = t.entity && ql::declared(t.entity->property("classname"), "angles");
    if (!name.empty() && model_picture(device, name, lo, hi, t.box, facing))
        return;
    if (t.entity && name.empty())
        marker_picture(s, *t.entity, lo, hi, t.box);
    else // the model is still loading, or no installed package has it
        ui::draw_icon(d, ui::Icon::Cube, {(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f}, studio_px(28), ui::tok().faint);
}

// ---------------------------------------------------------------- tiles
float text_height(const char *text, float wrap)
{
    return *text ? ImGui::CalcTextSize(text, nullptr, false, wrap).y : 0;
}
void grid(const char *id, int columns, std::size_t count, const std::function<GridCell(std::size_t)> &cell,
          const std::function<bool(std::size_t)> &selected,
          const std::function<void(std::size_t, ImVec2, ImVec2)> &picture,
          const std::function<void(std::size_t, bool)> &item)
{
    const auto &t = ui::tok();
    const float gap = studio_px(10), avail = ImGui::GetContentRegionAvail().x;
    const bool dense = columns > 2;
    // A narrow pane drops columns rather than cut names.
    columns = std::clamp(int((avail + gap) / (studio_px(dense ? 104 : 150) + gap)), 1, columns);
    const float width = std::max(1.f, std::floor((avail - gap * float(columns - 1)) / float(columns)));
    const float pad = studio_px(dense ? 7 : 10), image = std::floor(std::min(width * (dense ? .76f : .66f), studio_px(160)));
    const float wrap = std::max(1.f, width - 2 * pad);
    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, gap});
    for (std::size_t first = 0; first < count; first += std::size_t(columns))
    {
        const std::size_t last = std::min(count, first + std::size_t(columns));
        float caption = 0;
        for (std::size_t i = first; i < last; ++i)
        {
            const auto c = cell(i);
            ImGui::PushFont(ui::role_font(ui::FontRole::Brand), 0);
            float h = text_height(c.label, wrap);
            ImGui::PopFont();
            ui::push_font_small();
            h += text_height(c.about, wrap);
            ui::pop_font();
            caption = std::max(caption, h);
        }
        const float height = image + caption + studio_px(14);
        for (std::size_t i = first; i < last; ++i)
        {
            if (i != first)
                ImGui::SameLine();
            ImGui::PushID(int(i));
            const auto c = cell(i);
            const bool clicked = ImGui::InvisibleButton("tile", {width, height}, ImGuiButtonFlags_EnableNav);
            if (ImGui::IsItemVisible())
            {
                const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
                const bool on = selected(i), hot = ImGui::IsItemHovered();
                auto *d = ImGui::GetWindowDrawList();
                const float round = studio_px(5), foot = lo.y + image;
                d->AddRectFilled(lo, hi, hot ? t.hover : t.raised, round);
                picture(i, {lo.x + studio_px(4), lo.y + studio_px(4)}, {hi.x - studio_px(4), foot - studio_px(2)});
                if (on)
                    d->AddRectFilled({lo.x, foot}, hi, t.accent, round, ImDrawFlags_RoundCornersBottom);
                float y = foot + studio_px(6);
                ImGui::PushFont(ui::role_font(ui::FontRole::Brand), 0);
                d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {lo.x + pad, y}, on ? t.on_accent : t.text, c.label,
                           nullptr, wrap);
                y += text_height(c.label, wrap);
                ImGui::PopFont();
                ui::push_font_small();
                d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {lo.x + pad, y}, on ? t.on_accent : t.dim, c.about,
                           nullptr, wrap);
                ui::pop_font();
                if (on)
                    d->AddRect(lo, hi, t.text, round, 0, studio_px(3));
            }
            item(i, clicked);
            ImGui::PopID();
        }
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
}

// ---------------------------------------------------------------- picking
void mark(State &s, const Tile &t)
{
    auto &u = ui_state();
    u.picked = t.key;
    u.picked_tile = t;
    u.preset = {};
    u.picked_serial = placing(s) ? s.place.armed_serial : 0;
    u.recent_serial = u.picked_serial;
    std::erase_if(u.recent, [&](const Tile &r) { return r.key == t.key; });
    u.recent.insert(u.recent.begin(), t);
}
void pick(State &s, const Tile t)
{
    if (!t.card.empty())
    {
        // The request keeps the pointers for 1 frame.
        static std::string category, card;
        category = t.category;
        card = t.card;
        layout_rt.place_request = {category.c_str(), card.c_str()};
        return;
    }
    if (t.gameplay)
    {
        auto &z = s.zipline_panel;
        auto &g = z.gameplay;
        if (g.kind != *t.gameplay)
        {
            g.kind = *t.gameplay;
            g.model.fill(0);
            g.dynamic_vault = g.custom_vault_model = false;
            g.guide = g.kind == GameplayKind::Lift;
        }
        g.status.clear();
        const auto draft = g; // built around the world origin; the hologram carries it to the cursor
        z.armed = begin_staged_placement(
            s, [&draft](Editor &scratch, std::string &error) { return place_zipline_gameplay(scratch, draft, error); },
            g.status, {});
        if (!z.armed)
        {
            s.status = g.status;
            return;
        }
    }
    else if (t.entity)
        arm_entity_placement(s, *t.entity);
    mark(s, t);
}
bool on_cursor(const State &s)
{
    return placing(s) && ui_state().picked_serial == s.place.armed_serial;
}
bool same_preset(const qpu::qp::Preset &a, const qpu::qp::Preset &b)
{
    return a.name == b.name && a.kind == b.kind && a.index == b.index && a.file == b.file;
}
void template_picked(State &s, const qpu::qp::Preset &p)
{
    auto &u = ui_state();
    u.preset = p;
    u.picked.clear();
    u.picked_serial = placing(s) ? s.place.armed_serial : 0;
}
bool template_selected(const State &s, const qpu::qp::Preset &p)
{
    const auto &u = ui_state();
    return !u.preset.name.empty() && same_preset(u.preset, p) && (on_cursor(s) || s.presets.editing);
}
// A class armed from a list or a search joins the recent tiles too.
void note_recent(State &s)
{
    auto &u = ui_state();
    if (!placing(s) || !s.place.entity_keys || s.place.entities.size() != 1 || s.place.armed_serial == u.recent_serial)
        return;
    u.recent_serial = s.place.armed_serial;
    Tile t;
    t.entity = s.place.entities.front();
    t.key = t.entity->property("classname");
    t.label = entity_class_words(t.key);
    t.drawing = ql::is_light(*t.entity) ? "glow" : "";
    t.box = ui::tok().text;
    std::erase_if(u.recent, [&](const Tile &r) { return r.key == t.key; });
    u.recent.insert(u.recent.begin(), std::move(t));
}
void tiles(State &s, const char *id, int columns, const std::vector<const Tile *> &list, ID3D11Device *device)
{
    std::optional<Tile> chosen;
    grid(
        id, columns, list.size(),
        [&](std::size_t i) { return GridCell{list[i]->label.c_str(), list[i]->about.c_str()}; },
        [&](std::size_t i) { return on_cursor(s) && ui_state().picked == list[i]->key; },
        [&](std::size_t i, ImVec2 lo, ImVec2 hi) { tile_picture(s, device, *list[i], lo, hi); },
        [&](std::size_t i, bool clicked) {
            const auto &t = *list[i];
            if (t.entity && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                if (const auto about = rb_entity_description_s3(t.entity->property("classname")); !about.empty())
                    ImGui::SetTooltip("%.*s", int(about.size()), about.data());
            RSR_TUT_CONTROL_N("rebuild.create.tile.", t.label.c_str());
            if (t.card.empty())
                place_drag_source(s, t.label.c_str(), [&] { pick(s, t); });
            if (clicked)
                chosen = t;
        });
    if (chosen)
        pick(s, std::move(*chosen));
}
bool pane(State &s, std::string_view category, const char *filter, bool tool_open, ID3D11Device *device, bool &drew)
{
    drew = false;
    note_recent(s);
    const auto *p = pane_of(s, category);
    if (!p)
        return true;
    auto &u = ui_state();
    // A tutorial names rows of the full lists.
    const bool all_lists = tool_open || rsr::ui::tutorial::g_live;
    bool lists = true;
    ImGui::PushID("place-pane");
    if (filter && *filter)
    {
        std::vector<const Tile *> found;
        auto has = [&](const std::string &t) { return ImStristr(t.c_str(), nullptr, filter, nullptr) != nullptr; };
        for (const auto &section : p->sections)
            for (const auto &t : section.tiles)
                if (has(t.label) || has(t.about) || (t.entity && has(t.entity->property("classname"))))
                    found.push_back(&t);
        drew = !found.empty();
        tiles(s, "found", 2, found, device);
    }
    else
    {
        if (p->showcase)
        {
            static const char *const labels[] = {"Common", "All", "Recent"};
            rsr::ui::segmented("##segment", &u.segment, labels, int(std::size(labels)));
            ImGui::Dummy({0, studio_px(4)});
        }
        const int segment = p->showcase ? u.segment : 0;
        if (segment == 2)
        {
            const auto held = u.recent; // a pick reorders the list while its tiles are drawn
            std::vector<const Tile *> recent;
            for (const auto &t : held)
                recent.push_back(&t);
            if (recent.empty())
                ImGui::TextDisabled("Nothing placed yet");
            drew = true;
            tiles(s, "recent", 2, recent, device);
        }
        else if (segment == 0)
            for (const auto &section : p->sections)
            {
                if (!section.title.empty())
                    rsr::ui::section_title(section.title.c_str());
                std::vector<const Tile *> list;
                for (const auto &t : section.tiles)
                    list.push_back(&t);
                drew = true;
                tiles(s, section.title.c_str(), section.columns, list, device);
                ImGui::Dummy({0, studio_px(4)});
            }
        if (p->showcase)
        {
            lists = segment == 1 || all_lists;
            if (studio_button("showcase", "Open entity showcase", SI::World, SS::Tool, false,
                              ImGui::GetContentRegionAvail().x, "Opens the map that holds 1 of everything",
                              studio_px(42)))
                choose_start(s, {StartMap::Reference, {}});
        }
        else
        {
            const auto title = "More " + std::string(category == "Lighting" ? "lights" : "spawns");
            lists = rsr::ui::section_header(title.c_str(), -1, false) || all_lists;
        }
    }
    ImGui::PopID();
    return lists;
}

// ---------------------------------------------------------------- the next object
bool details_shown(const State &s)
{
    return ImGui::GetFrameCount() - ui_state().details_frame <= 1 && (placing(s) || s.editor.selection().empty());
}
std::string *found_key(Entity &e, std::string_view key)
{
    for (auto &[k, v] : e.properties)
        if (iequal(k, key))
            return &v;
    return nullptr;
}
std::string got(Entity &e, std::string_view key)
{
    const auto *v = found_key(e, key);
    return v ? *v : std::string{};
}
void put(Entity &e, std::string_view key, const std::string &value)
{
    if (auto *v = found_key(e, key))
        *v = value;
    else
        e.set_property(std::string(key), value);
}
// Name, slider and a box for the exact number. The slider ends where its data says; the box takes any number.
bool slider_row(const char *label, double &value, double low, double high, const char *tip = nullptr)
{
    ImGui::PushID(label);
    const float line = ImGui::GetContentRegionAvail().x, name = studio_px(92), box = studio_px(76),
                gap = ui::met().space_s;
    ImGui::AlignTextToFramePadding();
    const float x = ImGui::GetCursorPosX();
    ImGui::TextUnformatted(label);
    if (tip && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", tip);
    ImGui::SameLine(x + name);
    float v = float(value);
    ImGui::SetNextItemWidth(std::max(studio_px(40), line - name - box - gap));
    bool edited = ImGui::SliderFloat("##slider", &v, float(low), std::max(float(high), v), "");
    ImGui::SameLine(0, gap);
    ImGui::SetNextItemWidth(box);
    edited |= ImGui::DragFloat("##value", &v, std::max(.05f, std::abs(v) * .01f), 0, 0, "%.0f");
    if (edited)
        value = v;
    ImGui::PopID();
    return edited;
}
Vec3 view_centre(State &s)
{
    const auto forward = s.camera.forward();
    const auto hit = pick_surface(s.geometry(), s.camera.eye, forward, forward);
    Vec3 at = hit.position;
    if (!hit.id && !work_plane_point(s, forward, 0, at))
        at = s.camera.eye + forward * 256; // looking at the sky: in front of the view
    return at;
}
// Ids of the map's objects that match, kept until the map or the question changes.
const std::vector<ObjectId> &objects_of(State &s, const std::string &key, const std::function<bool(const Entity &)> &wanted)
{
    auto &u = ui_state();
    if (u.rows_revision == s.editor.revision() && u.rows_key == key)
        return u.rows;
    u.rows_revision = s.editor.revision();
    u.rows_key = key;
    u.rows.clear();
    for (const auto &e : s.editor.document().entities)
        if (wanted(e))
            u.rows.push_back(e.id);
    return u.rows;
}
// 1 dark row: a name and a small fact at its end.
void row_text(ImVec2 lo, ImVec2 hi, bool hot, const std::string &name, const std::string &end, const ImU32 *dot)
{
    const auto &t = ui::tok();
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(lo, hi, hot ? t.hover : t.raised, studio_px(5));
    float x = lo.x + studio_px(12);
    if (dot)
    {
        d->AddCircleFilled({x + studio_px(5), (lo.y + hi.y) * .5f}, studio_px(6), *dot);
        x += studio_px(20);
    }
    const float right = ImGui::CalcTextSize(end.c_str()).x + studio_px(12), height = hi.y - lo.y;
    studio_text({x, lo.y}, std::max(1.f, hi.x - right - x - studio_px(8)), height, name.c_str(), t.text);
    studio_text({hi.x - right, lo.y}, right, height, end.c_str(), t.dim);
}
// The map's own objects, a click selects one.
void object_rows(State &s, const std::string &title, const std::string &key,
                 const std::function<bool(const Entity &)> &wanted, bool lights)
{
    const auto &rows = objects_of(s, key, wanted);
    if (!ui::section_header(title.c_str(), int(rows.size()), true))
        return;
    if (rows.empty())
        ImGui::TextDisabled("None yet");
    const float height = ImGui::GetFrameHeight() + studio_px(4), gap = studio_px(6);
    ObjectId chosen = 0;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, gap});
    ImGuiListClipper clip;
    clip.Begin(int(rows.size()), height + gap);
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            const auto *e = find_entity(s, rows[std::size_t(i)]);
            ImGui::PushID(i);
            const bool clicked =
                ImGui::InvisibleButton("row", {std::max(1.f, ImGui::GetContentRegionAvail().x), height});
            if (e)
            {
                if (clicked)
                    chosen = e->id;
                auto name = e->property("targetname");
                if (name.empty())
                    name = entity_class_words(e->property("classname"));
                const ImU32 dot = lights ? light_colour(*e) : 0;
                row_text(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::IsItemHovered(), name,
                         std::to_string(std::lround(length(e->origin() - s.camera.eye))) + " units",
                         lights ? &dot : nullptr);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Select it. The distance is from the camera");
            }
            ImGui::PopID();
        }
    ImGui::PopStyleVar();
    if (!chosen)
        return;
    end_placement(s);
    std::string error;
    const std::vector<ObjectId> ids{chosen};
    if (s.editor.select_many(ids, error))
        selection_changed(s);
    else
        s.status = error;
}
void spawn_rows(State &s, Pane &shown)
{
    auto counts = [](const Count &c, const std::string &cls) {
        return (c.kind.empty() || rb_class_is_s3(c.kind, cls)) && (c.classname.empty() || iequal(c.classname, cls)) &&
               (c.except.empty() || !iequal(c.except, cls));
    };
    const auto &rows = objects_of(s, shown.category, [&](const Entity &e) {
        if (&e == s.editor.document().entities.data())
            for (auto &c : shown.counts)
                c.found = 0;
        bool any = false;
        const auto cls = e.property("classname");
        for (auto &c : shown.counts)
            if (counts(c, cls))
            {
                ++c.found;
                any = true;
            }
        return any;
    });
    if (ui::section_header(shown.counts_title.c_str(), -1, true))
    {
        const float height = ImGui::GetFrameHeight() + studio_px(4);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, studio_px(6)});
        for (const auto &c : shown.counts)
        {
            ImGui::Dummy({ImGui::GetContentRegionAvail().x, height});
            row_text(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), false, c.label, std::to_string(c.found), nullptr);
        }
        ImGui::PopStyleVar();
    }
    bool all = s.hidden_objects.empty() || std::none_of(rows.begin(), rows.end(), [&](ObjectId id) {
                   return s.hidden_objects.contains(id);
               });
    if (ImGui::Checkbox("Show all spawns in viewport", &all))
        for (const auto id : rows)
            if (all)
                s.hidden_objects.erase(id);
            else
                s.hidden_objects.insert(id);
}
bool team_row(Entity &e, const Pane &pane)
{
    if (pane.teams.empty() || (!found_key(e, "TeamNum") && !ql::declared(e.property("classname"), "TeamNum")))
        return false;
    const auto now = got(e, "TeamNum");
    int at = now.empty() ? 0 : -1;
    std::vector<const char *> labels;
    for (std::size_t i = 0; i < pane.teams.size(); ++i)
    {
        labels.push_back(pane.teams[i].first.c_str());
        if (pane.teams[i].second == now)
            at = int(i);
    }
    rsr::ui::section_title("Team");
    if (!rsr::ui::segmented("##team", &at, labels.data(), int(labels.size())) || at < 0)
        return false;
    put(e, "TeamNum", pane.teams[std::size_t(at)].second);
    return true;
}
bool yaw_row(Entity &e)
{
    Vec3 a{};
    placement::read3(e.property("angles"), a);
    rsr::ui::section_title("Rotation");
    if (!slider_row("Yaw", a.y, -180, 180))
        return false;
    e.set_property("angles", placement::text3(a));
    return true;
}
bool swatches(std::span<const std::array<double, 3>> list, std::array<double, 4> &c)
{
    constexpr std::size_t columns = 8;
    const auto &t = ui::tok();
    const float gap = studio_px(6);
    const float side = std::floor((ImGui::GetContentRegionAvail().x - gap * float(columns - 1)) / float(columns));
    bool edited = false;
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        const auto &v = list[i];
        if (i % columns)
            ImGui::SameLine(0, gap);
        ImGui::PushID(int(i));
        if (ImGui::InvisibleButton("swatch", {std::max(1.f, side), studio_px(30)}))
        {
            std::copy(v.begin(), v.end(), c.begin());
            edited = true;
        }
        const auto lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        auto *d = ImGui::GetWindowDrawList();
        d->AddRectFilled(lo, hi, rgb_of(v[0] / 255, v[1] / 255, v[2] / 255), studio_px(4));
        if (v[0] == c[0] && v[1] == c[1] && v[2] == c[2])
            d->AddRect({lo.x - studio_px(2), lo.y - studio_px(2)}, {hi.x + studio_px(2), hi.y + studio_px(2)}, t.text,
                       studio_px(5), 0, studio_px(2));
        else if (ImGui::IsItemHovered())
            d->AddRect(lo, hi, t.dim, studio_px(4), 0, studio_px(1));
        ImGui::PopID();
    }
    return edited;
}
bool light_rows(State &s, Entity &e, const Pane &pane)
{
    bool edited = false;
    auto c = ql::colour(e);
    rsr::ui::section_title("Color");
    bool coloured = swatches(pane.swatches, c);
    std::array<float, 3> rgb{float(c[0] / 255), float(c[1] / 255), float(c[2] / 255)};
    if (blend_paint::colour_field(s, "next-light", rgb, [&s] {
            std::vector<MapColour> found;
            for (const auto &o : s.editor.document().entities)
                if (ql::is_light(o))
                {
                    const auto own = ql::colour(o);
                    found.push_back({o.origin(), {float(own[0] / 255), float(own[1] / 255), float(own[2] / 255)}});
                }
            return found;
        }))
    {
        for (std::size_t i = 0; i < 3; ++i)
            c[i] = std::round(rgb[i] * 255.);
        coloured = true;
    }
    if (slider_row("Intensity", c[3], 0, pane.slider_intensity))
    {
        c[3] = std::max(0., c[3]);
        coloured = true;
    }
    if (coloured)
    {
        // _light holds the brightness as its 4th number; the other colour key has a key of its own for it.
        const auto key = ql::colour_key(e);
        const bool own = iequal(key, "_light");
        put(e, key, ql::join(std::span<const double>(c.data(), own ? 4 : 3)));
        if (!own)
            put(e, "brightness", ql::join(std::span<const double>(c.data() + 3, 1)));
        edited = true;
    }
    const auto cls = e.property("classname");
    const bool sun = rb_class_is_s3("sun_light", cls);
    auto scalar_row = [&](const char *label, std::span<const std::string_view> keys, double fallback, double high,
                          const char *tip) {
        double v = ql::scalar(e, keys, fallback);
        if (!slider_row(label, v, 0, high, tip))
            return;
        v = std::max(0., v);
        for (const auto &k : ql::targets(e, keys))
            put(e, k, ql::join(std::span<const double>(&v, 1)));
        edited = true;
    };
    if (!sun)
        scalar_row("Radius", ql::range_keys, 0, pane.slider_radius,
                   "Units the light reaches\n0 sets no end, the light only fades with distance");
    if (rb_class_is_s3("spot_light", cls) || ql::declared(cls, "_cone"))
    {
        static constexpr std::string_view cone[] = {"_cone"};
        scalar_row("Cone angle", cone, 20, 90, "Degrees from the middle of the beam to its edge");
    }
    if (found_key(e, "shadow") || ql::declared(cls, "shadow"))
    {
        const auto v = ql::numbers(got(e, "shadow"));
        bool on = !v.empty() && v[0] > 0;
        if (ImGui::Checkbox("Cast shadows", &on))
        {
            put(e, "shadow", on ? "1" : "0");
            edited = true;
        }
    }
    if (!sun)
        ImGui::Checkbox("Show radius in viewport", &s.light_guides);
    return edited;
}
// What the next entity sends when something happens to it.
bool output_rows(Entity &e)
{
    const auto *cls = rb_find_entity_s3(e.property("classname"));
    if (!cls || std::none_of(cls->fields.begin(), cls->fields.end(), [](const auto &f) { return f.is_output(); }))
        return false;
    if (!ui::section_header("Outputs", -1, true))
        return false;
    auto &u = ui_state();
    bool edited = false;
    std::size_t remove = e.properties.size();
    for (std::size_t i = 0; i < e.properties.size(); ++i)
    {
        entity_io::Connection c;
        if (!audio_output_key(e.properties[i].first) || !entity_io::decode(e.properties[i].first, e.properties[i].second, c))
            continue;
        ImGui::PushID(int(i));
        const float end = ImGui::GetContentRegionMax().x - ui::met().icon_button;
        ImGui::PushTextWrapPos(end - ui::met().space_s);
        ImGui::TextUnformatted((c.output + " to " + c.target + ", " + c.input + " " + c.parameter).c_str());
        ImGui::PopTextWrapPos();
        ImGui::SameLine(end);
        if (ui::icon_button("##remove", ui::Icon::Close, "Remove this output"))
            remove = i;
        ImGui::PopID();
    }
    if (remove < e.properties.size())
    {
        e.properties.erase(e.properties.begin() + std::ptrdiff_t(remove));
        edited = true;
    }
    if (!u.output_open)
    {
        if (studio_button("add-output", "Add output", SI::None, SS::Tool, false, ImGui::GetContentRegionAvail().x,
                          "Tells another entity to do something when this happens"))
        {
            u.output = {};
            u.output_open = true;
        }
        return edited;
    }
    auto &c = u.output;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##output", c.output.empty() ? "Output" : c.output.c_str()))
    {
        std::set<std::string> once;
        for (const auto &f : cls->fields)
            if (f.is_output())
                once.emplace(f.name);
        for (const auto &name : once)
            if (ImGui::Selectable(name.c_str(), c.output == name))
                c.output = name;
        ImGui::EndCombo();
    }
    auto field = [](const char *id, const char *hint, std::string &value) {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint(id, hint, &value);
    };
    field("##target", "Targetname", c.target);
    field("##input", "Input", c.input);
    field("##parameter", "Parameter", c.parameter);
    field("##delay", "Delay in seconds", c.delay);
    std::string value, error;
    const bool ready = !c.output.empty() && !c.target.empty() && !c.input.empty() && entity_io::encode(c, value, error);
    const float half = (ImGui::GetContentRegionAvail().x - ui::met().space_xs) * .5f;
    ImGui::BeginDisabled(!ready);
    if (studio_button("add", "Add", SI::None, SS::Tool, false, half))
    {
        e.properties.emplace_back(c.output, value);
        u.output_open = false;
        edited = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0, ui::met().space_xs);
    if (studio_button("cancel", "Cancel", SI::None, SS::Tool, false, half))
        u.output_open = false;
    if (!error.empty())
        ImGui::TextWrapped("%s", error.c_str());
    return edited;
}
void heading(const std::string &title, const std::string &below)
{
    ImGui::PushTextWrapPos(0);
    ImGui::PushFont(ui::role_font(ui::FontRole::Brand), 0);
    ImGui::TextUnformatted(title.c_str());
    ImGui::PopFont();
    if (!below.empty())
    {
        ui::push_font_small();
        ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().dim);
        ImGui::TextUnformatted(below.c_str());
        ImGui::PopStyleColor();
        ui::pop_font();
    }
    ImGui::PopTextWrapPos();
}
void picture_box(const std::function<void(ImVec2, ImVec2)> &draw)
{
    const auto lo = ImGui::GetCursorScreenPos();
    const ImVec2 size{std::max(1.f, ImGui::GetContentRegionAvail().x), studio_px(210)};
    ImGui::Dummy(size);
    if (!ImGui::IsItemVisible())
        return;
    const ImVec2 hi{lo.x + size.x, lo.y + size.y};
    ImGui::GetWindowDrawList()->AddRectFilled(lo, hi, ui::tok().raised, studio_px(5));
    draw({lo.x + studio_px(6), lo.y + studio_px(6)}, {hi.x - studio_px(6), hi.y - studio_px(6)});
}
void place_button(State &s)
{
    ImGui::Dummy({0, studio_px(4)});
    if (rsr::ui::primary_button("Place in the map", ui::Icon::None,
                                {ImGui::GetContentRegionAvail().x, studio_px(50)}))
    {
        s.place.at = view_centre(s);
        s.place.ready = true;
        place_once(s);
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Places it at the middle of the view\nA click in the viewport places it there instead");
}
// The template on the cursor or open in its settings.
bool next_template(State &s, ID3D11Device *device)
{
    auto &u = ui_state();
    const bool settings = brush_presets::active(s) && s.presets.editing;
    const bool held = !u.preset.name.empty() && on_cursor(s);
    if (!settings && !held)
        return false;
    ImGui::PushID("next-template");
    if (!u.preset.name.empty())
    {
        const auto preset = u.preset; // the settings can pick another one
        const auto &c = qpu::content_of(s, preset);
        heading(preset.name, qpu::content_words(c));
        picture_box([&](ImVec2 lo, ImVec2 hi) { qpu::content_picture(device, c, lo, hi); });
    }
    if (settings)
        brush_presets::settings(s, device, true);
    if (placing(s))
        place_button(s);
    ImGui::PopID();
    return true;
}
bool next_object(State &s, ID3D11Device *device)
{
    auto &u = ui_state();
    u.details_frame = ImGui::GetFrameCount();
    if (!details_shown(s))
        return false;
    load(s);
    // Every new hologram of a template generator keeps its template.
    if (!u.preset.name.empty() && placing(s) && s.place.source == PlaceHologram::BrushPreset && s.presets.editing)
        u.picked_serial = s.place.armed_serial;
    if (next_template(s, device))
        return true;
    if (!placing(s))
        return false;
    const bool mine = on_cursor(s) && !u.picked.empty();
    const bool single = s.place.entity_keys && s.place.entities.size() == 1;
    if (!mine && !single)
        return false;
    note_recent(s);
    const auto serial = s.place.armed_serial;
    ImGui::PushID("next-object");
    ImGui::PushID(int(serial));
    Tile shown = mine ? u.picked_tile : Tile{};
    if (single)
        shown.entity = s.place.entities.front();
    const auto cls = shown.entity ? shown.entity->property("classname") : std::string{};
    const bool light = shown.entity && ql::is_light(*shown.entity);
    if (!mine)
    {
        shown.label = entity_class_words(cls);
        shown.drawing = light ? "glow" : "";
        shown.box = ui::tok().text;
    }
    heading(shown.label, cls);
    picture_box([&](ImVec2 lo, ImVec2 hi) { tile_picture(s, device, shown, lo, hi); });
    auto *lights = pane_of(s, "Lighting"), *spawns = pane_of(s, "Spawns"), *entities = pane_of(s, "Entities");
    const bool spawn = !light && (rb_class_is_s3("spawn_point", cls) || rb_class_is_s3("player_spawn", cls) ||
                                  rb_class_is_s3("npc", cls));
    if (single)
    {
        Entity e = *shown.entity;
        bool edited = false;
        if (light && lights)
            edited |= light_rows(s, e, *lights);
        else if (spawn && spawns)
        {
            edited |= team_row(e, *spawns);
            edited |= yaw_row(e);
        }
        if (ui::section_header("Properties", -1, !light && !spawn))
            edited |= next_entity_rows(s, e, device, true);
        edited |= output_rows(e);
        if (edited && placing(s) && s.place.armed_serial == serial)
            update_placement(s, {}, {std::move(e)});
    }
    else if (shown.gameplay && studio_button("all-settings", "All settings", SI::None, SS::Tool, false,
                                             ImGui::GetContentRegionAvail().x,
                                             "Model, links and the other settings of this preset"))
    {
        const auto kind = *shown.gameplay;
        place_traversal(s);
        s.zipline_panel.gameplay.kind = kind;
    }
    if (spawn && spawns)
        spawn_rows(s, *spawns);
    else if (light && lights)
        object_rows(s, lights->counts_title, "lights", [](const Entity &e) { return ql::is_light(e); }, true);
    else if (entities && placing(s))
    {
        std::set<std::string> classes;
        for (const auto &e : s.place.entities)
            classes.insert(e.property("classname"));
        std::string key;
        for (const auto &c : classes)
            key += c + '\x1f';
        object_rows(s, entities->counts_title, key,
                    [&](const Entity &e) { return classes.contains(e.property("classname")); }, false);
    }
    if (!light && !spawn &&
        studio_button("reference", "Entity reference", SI::None, SS::Tool, false, ImGui::GetContentRegionAvail().x,
                      "What every entity class does"))
        open_cheat_sheet(s, "lists.classes");
    if (placing(s) && s.place.armed_serial == serial)
        place_button(s);
    ImGui::PopID();
    ImGui::PopID();
    return true;
}

// ---------------------------------------------------------------- viewport
bool owns_click()
{
    return ImGui::GetFrameCount() - ui_state().owned_frame <= 1;
}
bool light_viewport(State &s, bool hovered, Vec3 ray, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    auto &u = ui_state();
    auto stop = [&] {
        if (u.dragged)
            s.editor.end_transaction();
        u.dragged = 0;
        return false;
    };
    auto ring = [&](Vec3 at, double radius, ImU32 colour) {
        if (radius > 0)
            authoring_ring(s.camera, at, {0, 0, 1}, radius, draw, origin, size, colour);
    };
    if (!s.light_guides || s.flying || s.edit_ops.overlays_hidden)
        return stop();
    if (placing(s))
    {
        if (s.place.ready && s.place.shown_entities.size() == 1 && ql::is_light(s.place.shown_entities.front()))
        {
            const auto &e = s.place.shown_entities.front();
            ring(s.place.at + e.origin(), ql::scalar(e, ql::range_keys, 0), light_colour(e));
        }
        return stop();
    }
    if (s.authoring != AuthoringMode::None || s.editor.selection().size() != 1)
        return stop();
    const auto *e = find_entity(s, s.editor.selection().front());
    if (!e || (u.dragged && u.dragged != e->id) || !ql::is_light(*e) ||
        rb_class_is_s3("sun_light", e->property("classname")))
        return stop();
    const double radius = ql::scalar(*e, ql::range_keys, 0);
    if (radius <= 0)
        return stop(); // the light has no end to draw a ring at
    const Vec3 at = e->origin() + s.drag;
    ring(at, radius, light_colour(*e));
    if (u.dragged && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        stop();
    // On the ring, toward the right of the view.
    Vec3 side = s.camera.right();
    side.z = 0;
    side = length(side) > 1e-6 ? normalized(side) : Vec3{1, 0, 0};
    ImVec2 knob;
    const bool visible = project(s.camera, at + side * radius, origin, size, knob);
    if (!visible && !u.dragged)
        return false;
    const auto mouse = ImGui::GetIO().MousePos;
    const float reach = studio_px(9);
    const bool hot = visible && hovered && std::hypot(mouse.x - knob.x, mouse.y - knob.y) <= reach * 1.4f;
    const bool live = hot || u.dragged;
    if (visible)
    {
        draw->AddCircleFilled(knob, live ? reach : reach * .8f, IM_COL32(255, 255, 255, 255));
        draw->AddCircle(knob, live ? reach : reach * .8f, IM_COL32(0, 0, 0, 160), 0, studio_px(1));
    }
    if (!live)
        return false;
    u.owned_frame = ImGui::GetFrameCount();
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    ImGui::SetTooltip("Radius %.0f\nDrag to change it", radius);
    if (!u.dragged && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        s.editor.begin_transaction();
        u.dragged = e->id;
    }
    if (!u.dragged)
        return true;
    // Where the mouse is on the light's own level, or on the plane that faces the view when that is seen edge on.
    const Vec3 forward = s.camera.forward();
    const Vec3 normal = std::abs(ray.z) > .1 ? Vec3{0, 0, 1} : forward;
    if (const double slope = dot(ray, normal); std::abs(slope) > 1e-6)
        if (const double along = dot(at - s.camera.eye, normal) / slope; along > 0)
        {
            const double next = std::round(length(s.camera.eye + ray * along - at));
            if (next > 0 && next != std::round(radius))
            {
                const Entity copy = *e;
                ql::set_scalar(s, copy, ql::range_keys, next);
                changed(s);
            }
        }
    return true;
}
} // namespace place_ui

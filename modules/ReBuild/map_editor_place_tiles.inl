// Included in map_editor_place_ui.cpp after map_editor_presets_browser.inl (editor anonymous namespace).
// The picture tiles of the Place panes, of every entity class and of the kinds of sound, and the view of the object that
// is placed next, shown in Properties while it is on the cursor. What they show is data in foundation/profiles/rebuild:
// place-panes.json (what a pane shows first), entity-purposes.json (groups and pictures of the classes),
// entity-descriptions.json (what a class is) and audio-entities.json (the kinds of sound).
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
    std::string preset;         // the shipped preset this tile places, so no list shows it again
    std::string drawing;
    ImU32 box = 0;
    std::optional<Entity> entity;
    std::optional<GameplayKind> gameplay;
    // A shape of the brush code: a brush_presets::Kind or a BrushPrimitiveKind.
    int solid = -1, primitive = -1;
    std::vector<std::pair<std::string, double>> sizes; // times the size a new shape has at this zoom
    bool menu = false;                                 // also in the viewport menu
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
    std::map<int, std::vector<Section>> classes; // every class of a Place category, once per game
    const S3EntityClass *classes_of = nullptr;
    bool bind = false; // the next class takes the selected brushes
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
    std::map<std::string, qpu::Content> shapes; // pictures of the shape tiles by tile key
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
std::string preset_key(const qpu::qp::Preset &p)
{
    return p.name + '\x1f' + p.file.string() + '\x1f' + std::to_string(p.index);
}
// The entity a class tile places: the shipped preset of the class, else a bare entity when the game has the class.
std::optional<Entity> entity_of_class(State &s, std::string_view cls, std::string *preset = nullptr)
{
    for (const auto &p : qpu::rt().lib.presets)
        if (p.kind == "entity" && p.source != "harvest" && p.entities.size() == 1 && iequal(qpu::classname_of(p), cls))
        {
            std::vector<Brush> brushes;
            std::vector<Entity> entities;
            if (qpu::entity_payload(s, p, brushes, entities) && entities.size() == 1)
            {
                if (preset)
                    *preset = preset_key(p);
                return std::move(entities.front());
            }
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
    u.shapes.clear();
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
                else if (const auto shape = rb_profile::text(v, "shape"); !shape.empty())
                {
                    for (int k = 0; k < int(brush_presets::Custom); ++k)
                        if (shape == brush_presets::names[k])
                            t.solid = k;
                    for (int k = 0; k < int(std::size(rsr::map::brush_primitive_names)); ++k)
                        if (shape == rsr::map::brush_primitive_names[k])
                            t.primitive = k;
                    if (t.solid < 0 && t.primitive < 0)
                        return;
                    if (const auto *own = rb_profile::member(&v, "sizes"); own && own->IsObject())
                        for (auto kv = own->MemberBegin(); kv != own->MemberEnd(); ++kv)
                            if (kv->value.IsNumber())
                                t.sizes.emplace_back(kv->name.GetString(), kv->value.GetDouble());
                    if (const auto *b = rb_profile::member(&v, "menu"))
                        t.menu = b->IsBool() && b->GetBool();
                }
                else if (t.card.empty())
                {
                    t.entity = entity_of_class(s, rb_profile::text(v, "classname"), &t.preset);
                    if (!t.entity)
                        return;
                    if (const auto *own = rb_profile::member(&v, "properties"); own && own->IsObject())
                    {
                        t.preset.clear(); // the tile places something else than its preset
                        for (auto kv = own->MemberBegin(); kv != own->MemberEnd(); ++kv)
                            t.entity->set_property(kv->name.GetString(), std::string(rb_profile::text(kv->value)));
                    }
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
// Every model a tile places, standing as in the map. Null while 1 still loads or when it places fewer than 2.
std::shared_ptr<const ModelPreview> placed_models(const Tile &t)
{
    struct Made
    {
        std::vector<Entity> entities;
        std::vector<std::shared_ptr<const ModelPreview>> from;
        std::shared_ptr<const ModelPreview> joined;
    };
    static std::map<GameplayKind, Made> made;
    if (!t.gameplay)
        return {};
    auto [at, added] = made.try_emplace(*t.gameplay);
    auto &m = at->second;
    if (added)
    {
        Editor scratch;
        rsr::map::ZiplineGameplayState draft;
        draft.kind = *t.gameplay;
        std::string error;
        if (place_zipline_gameplay(scratch, draft, error))
            for (const auto &e : scratch.document().entities)
                if (!placement::entity_model_name(e).empty())
                    m.entities.push_back(e);
    }
    if (m.entities.size() < 2)
        return {};
    std::vector<std::shared_ptr<const ModelPreview>> from;
    for (const auto &e : m.entities)
        if (auto model = placement::entity_model(e))
            from.push_back(std::move(model));
    if (from.size() != m.entities.size())
        return {};
    if (m.joined && m.from == from)
        return m.joined;
    auto out = std::make_shared<ModelPreview>();
    for (std::size_t i = 0; i < from.size(); ++i)
    {
        const auto &model = *from[i];
        const auto &e = m.entities[i];
        Vec3 turned{};
        placement::read3(e.property("angles"), turned);
        const auto axes = placement::angle_axes(turned);
        const auto origin = e.origin();
        const double scale = placement::model_scale(e);
        const auto first_vertex = std::uint32_t(out->vertices.size());
        const auto first_slot = std::uint32_t(out->materials.size());
        for (auto v : model.vertices)
        {
            const Vec3 p = axes[0] * double(v.position[0]) + axes[1] * double(v.position[1]) +
                           axes[2] * double(v.position[2]),
                       n = axes[0] * double(v.normal[0]) + axes[1] * double(v.normal[1]) +
                           axes[2] * double(v.normal[2]);
            v.position = {float(origin.x + p.x * scale), float(origin.y + p.y * scale), float(origin.z + p.z * scale)};
            v.normal = {float(n.x), float(n.y), float(n.z)};
            v.influences.clear();
            v.native_float_frame = false;
            out->vertices.push_back(std::move(v));
        }
        auto parts = model.submeshes;
        if (parts.empty())
        {
            parts.emplace_back();
            parts.back().vertex_count = std::uint32_t(model.vertices.size());
            parts.back().index_count = std::uint32_t(model.indices.size());
        }
        for (auto part : parts)
        {
            if (part.lod || part.bodymodel)
                continue;
            if (!model.skin_families.empty() && part.material_slot < model.skin_families[0].size())
                part.material_slot = model.skin_families[0][part.material_slot];
            part.material_slot += first_slot;
            part.first_vertex += first_vertex;
            part.first_index += std::uint32_t(out->indices.size());
            out->submeshes.push_back(part);
        }
        for (const auto index : model.indices)
            out->indices.push_back(first_vertex + index);
        out->materials.insert(out->materials.end(), model.materials.begin(), model.materials.end());
        out->material_search_paths.insert(out->material_search_paths.end(), model.material_search_paths.begin(),
                                          model.material_search_paths.end());
        out->name += (i ? "+" : "") + model.name;
    }
    bool any = false;
    each_shown_vertex(*out, [&](const PreviewVertex &v) {
        for (std::size_t k = 0; k < 3; ++k)
        {
            out->bounds_min[k] = any ? std::min(out->bounds_min[k], v.position[k]) : v.position[k];
            out->bounds_max[k] = any ? std::max(out->bounds_max[k], v.position[k]) : v.position[k];
        }
        any = true;
    });
    m.from = std::move(from);
    m.joined = std::move(out);
    return m.joined;
}
// The model on the plain panel with its own bounds. facing also draws which way it looks.
bool model_picture(ID3D11Device *device, const std::shared_ptr<const ModelPreview> &model, ImVec2 lo, ImVec2 hi,
                   ImU32 box, bool facing)
{
    const float w = hi.x - lo.x, h = hi.y - lo.y, side = std::min(w, h);
    if (!device || side <= 0)
        return false;
    if (!model)
        return false;
    const auto shot = map_model_thumbnail(device, model, map_assets_catalog_revision(),
                                          std::uint64_t(ImGui::GetFrameCount()), rsr::map::ModelThumbnailPose::reference,
                                          {}, {}, 0, tool_kit::thumbnail_pixels(side));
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
bool model_picture(ID3D11Device *device, const std::string &name, ImVec2 lo, ImVec2 hi, ImU32 box, bool facing)
{
    return model_picture(device, tool_kit::model_for_preview(name, rsr::map::npc_asset_package), lo, hi, box, facing);
}
// A class without a model: what it does as an icon, inside a box when it fills an area.
void class_icon_picture(std::string_view classname, ImVec2 lo, ImVec2 hi, ImU32 colour)
{
    auto *d = ImGui::GetWindowDrawList();
    const auto shown = entity_class_icon(classname);
    const float u = std::min(hi.x - lo.x, hi.y - lo.y);
    const ImVec2 c{(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f};
    if (shown.volume)
        box_drawing(d, lo, hi, ui::with_alpha(colour, .6f));
    const float size = u * (shown.volume ? .3f : .44f);
    ui::draw_icon(d, shown.icon, c, size, colour);
    if (shown.slash)
        d->AddLine({c.x - size * .6f, c.y + size * .6f}, {c.x + size * .6f, c.y - size * .6f}, ui::tok().err,
                   studio_px(3));
}
void class_picture(ID3D11Device *device, std::string_view classname, ImVec2 lo, ImVec2 hi)
{
    if (const std::string &model = placement::class_model(classname);
        model.empty() || !model_picture(device, model, lo, hi, 0, false))
        class_icon_picture(classname, lo, hi, ui::tok().text);
}
std::string class_line(std::string_view classname)
{
    const auto about = rb_entity_description_s3(classname);
    return std::string(about.substr(0, about.find('\n')));
}
ImU32 light_colour(const Entity &e)
{
    const auto c = ql::colour(e);
    return rgb_of(std::clamp(c[0] / 255, 0., 1.), std::clamp(c[1] / 255, 0., 1.), std::clamp(c[2] / 255, 0., 1.));
}
// The generator options of a shape tile. A size the tile does not name keeps the one of its template.
brush_presets::Options solid_options(const Tile &t, double unit)
{
    auto o = brush_presets::defaults(brush_presets::Kind(t.solid));
    const std::pair<const char *, int *> fields[] = {
        {"width", &o.width}, {"depth", &o.depth}, {"height", &o.height}, {"thickness", &o.thickness}};
    for (const auto &[name, times] : t.sizes)
        for (const auto &[key, value] : fields)
            if (name == key)
                *value = std::max(1, int(std::lround(times * unit)));
    return o;
}
rsr::map::BrushPrimitiveOptions primitive_options(const Tile &t, double unit)
{
    auto o = new_primitive(BrushPrimitiveKind(t.primitive), unit);
    const std::pair<const char *, double *> fields[] = {
        {"radius", &o.radius}, {"top_radius", &o.top_radius}, {"height", &o.height}, {"thickness", &o.thickness}};
    for (const auto &[name, times] : t.sizes)
        for (const auto &[key, value] : fields)
            if (name == key)
                *value = times * unit;
    return o;
}
// A shape tile shows the brushes it places, made by the same code.
const qpu::Content &shape_content(const Tile &t)
{
    const auto [at, fresh] = ui_state().shapes.try_emplace(t.key);
    auto &c = at->second;
    if (!fresh)
        return c;
    const double unit = brush_presets::Options{}.width; // only the proportions show
    std::string error;
    if (t.solid == int(brush_presets::Building))
    {
        qpu::qp::Preset p;
        p.kind = brush_presets::shape_kind;
        p.name = brush_presets::names[t.solid];
        p.index = std::size_t(t.solid);
        p.raw = brush_presets::raw_text("shape", p.name);
        qpu::generator_content(p, c);
    }
    else if (t.solid >= 0)
    {
        brush_presets::Panel panel;
        panel.options = solid_options(t, unit);
        if (brush_presets::generate(panel, "picture"))
            c.payload_brushes = std::move(panel.preview.brushes);
    }
    else
    {
        auto o = primitive_options(t, unit);
        o.material = "picture";
        primitive_payload(std::move(o), c.payload_brushes, c.payload_entities, error);
    }
    c.brushes = c.payload_brushes.size();
    c.models = 0;
    qpu::outline(c);
    return c;
}
void tile_picture(ID3D11Device *device, const Tile &t, ImVec2 lo, ImVec2 hi)
{
    if (t.solid >= 0 || t.primitive >= 0)
        return qpu::content_picture(device, shape_content(t), lo, hi);
    auto *d = ImGui::GetWindowDrawList();
    if (t.drawing == "volume")
        return box_drawing(d, lo, hi, t.box ? t.box : ui::tok().warn);
    if (!t.drawing.empty())
        return light_drawing(d, t.drawing, lo, hi, t.entity ? light_colour(*t.entity) : ui::tok().text);
    if (model_picture(device, placed_models(t), lo, hi, t.box, false))
        return;
    std::string name = t.model;
    if (name.starts_with('='))
        name = placement::class_model(std::string_view(name).substr(1));
    if (name.empty() && t.entity)
        name = placement::entity_model_name(*t.entity);
    const bool facing = t.entity && ql::declared(t.entity->property("classname"), "angles");
    if (!name.empty() && model_picture(device, name, lo, hi, t.box, facing))
        return;
    if (t.entity) // no model, one that still loads, or one no installed package has
        class_icon_picture(t.entity->property("classname"), lo, hi, t.box ? t.box : ui::tok().text);
    else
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
    if (t.solid == int(brush_presets::Building))
    {
        // Needs models or materials first, so it opens with its settings.
        brush_presets::open(s, t.solid);
        return;
    }
    if (t.solid >= 0)
        brush_presets::place(s, solid_options(t, place_default_size(s)));
    else if (t.primitive >= 0)
        place_primitive(s, primitive_options(t, place_default_size(s)));
    else if (t.gameplay)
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
// A shape has sizes instead of keys. Its settings redo the hologram, which keeps its serial.
bool shape_held(const State &s)
{
    const auto &t = ui_state().picked_tile;
    return on_cursor(s) && !ui_state().picked.empty() && (t.solid >= 0 || t.primitive >= 0);
}
bool shape_settings(State &s)
{
    if (!shape_held(s))
        return false;
    ImGui::PushID("shape-settings");
    if (ui_state().picked_tile.solid >= 0)
        brush_presets::placed_settings(s);
    else
        primitive_settings(s);
    ImGui::PopID();
    return true;
}
std::vector<const Tile *> menu_shapes(State &s)
{
    std::vector<const Tile *> list;
    if (const auto *p = pane_of(s, "Geometry"))
        for (const auto &section : p->sections)
            for (const auto &t : section.tiles)
                if (t.menu)
                    list.push_back(&t);
    return list;
}
std::size_t menu_shape_count(State &s)
{
    return menu_shapes(s).size();
}
const char *menu_shape_label(State &s, std::size_t i)
{
    return menu_shapes(s)[i]->label.c_str();
}
void menu_shape_picture(State &s, std::size_t i, ImVec2 lo, ImVec2 hi)
{
    qpu::content_picture(nullptr, shape_content(*menu_shapes(s)[i]), lo, hi);
}
void menu_shape_pick(State &s, std::size_t i)
{
    pick(s, *menu_shapes(s)[i]);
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
// Draws the tiles and returns the clicked one. dropped runs for one that is dragged into the view.
std::optional<Tile> tile_list(State &s, const char *id, int columns, const std::vector<const Tile *> &list,
                              ID3D11Device *device, bool by_class, const std::function<void(const Tile &)> &dropped)
{
    std::optional<Tile> chosen;
    grid(
        id, columns, list.size(),
        [&](std::size_t i) { return GridCell{list[i]->label.c_str(), list[i]->about.c_str()}; },
        [&](std::size_t i) { return on_cursor(s) && ui_state().picked == list[i]->key; },
        [&](std::size_t i, ImVec2 lo, ImVec2 hi) { tile_picture(device, *list[i], lo, hi); },
        [&](std::size_t i, bool clicked) {
            const auto &t = *list[i];
            if (t.entity && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                if (const auto about = rb_entity_description_s3(t.entity->property("classname"));
                    studio_tip_adds(about, t.label + " " + t.about))
                    ImGui::SetTooltip("%.*s", int(about.size()), about.data());
            if (by_class)
            {
                RSR_TUT_CONTROL_N("rebuild.create.entity.", t.key.c_str());
            }
            else
            {
                RSR_TUT_CONTROL_N("rebuild.create.tile.", t.label.c_str());
            }
            if (t.card.empty())
                place_drag_source(s, t.label.c_str(), [&] { dropped(t); });
            if (clicked)
                chosen = t;
        });
    return chosen;
}
void tiles(State &s, const char *id, int columns, const std::vector<const Tile *> &list, ID3D11Device *device)
{
    if (auto chosen = tile_list(s, id, columns, list, device, false, [&](const Tile &t) { pick(s, t); }))
        pick(s, std::move(*chosen));
}
bool tile_places(State &s, std::string_view category, const qpu::qp::Preset &preset)
{
    const auto *p = pane_of(s, category);
    if (!p || p->showcase) // its tiles are only under Common
        return false;
    const auto key = preset_key(preset);
    for (const auto &section : p->sections)
        for (const auto &t : section.tiles)
            if (t.preset == key)
                return true;
    return false;
}
// Which classes a Place category lists; the others list none.
bool category_lists(int category, std::string_view name)
{
    return category == 1                       ? true
           : category == scripts_category      ? entity_io::script_class(name)
           : category == script_props_category ? rb_class_is_s3("script_prop", name)
           : category == movers_category       ? rb_class_is_s3("mover", name)
                                               : false;
}
bool class_tiles(State &s, int category, const char *filter, ID3D11Device *device)
{
    if (category != 1 && category != scripts_category && category != script_props_category &&
        category != movers_category)
        return false;
    const auto classes = rb_entity_schema_s3();
    if (classes.empty())
    {
        const auto why = rb_entity_schema_error_s3();
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(why.data(), why.data() + why.size());
        ImGui::PopTextWrapPos();
        return true;
    }
    auto &u = ui_state();
    // Built again only when another game is chosen.
    if (u.classes_of != classes.data())
        u.classes.clear();
    u.classes_of = classes.data();
    const auto [list, fresh] = u.classes.try_emplace(category);
    if (fresh)
    {
        std::vector<std::string_view> names;
        for (const auto &cls : classes)
            if (category_lists(category, cls.classname))
                names.push_back(cls.classname);
        for (const auto &group : group_entity_classes(names))
        {
            Section section{group.title, 2, {}};
            for (const auto &row : group.rows)
            {
                Tile t;
                t.key = row.classname;
                t.label = row.label;
                t.about = class_line(row.classname);
                t.entity.emplace();
                t.entity->set_property("classname", t.key);
                section.tiles.push_back(std::move(t));
            }
            list->second.push_back(std::move(section));
        }
    }
    auto visible = [&](const Tile &t) {
        if (!filter || !*filter || s3_editor::matches(t.label, filter) || s3_editor::matches(t.key, filter) ||
            s3_editor::matches(rb_entity_description_s3(t.key), filter))
            return true;
        // A key, input or output finds the classes that have it.
        const auto *cls = rb_find_entity_s3(t.key);
        return cls && std::any_of(cls->fields.begin(), cls->fields.end(),
                                  [&](const auto &field) { return s3_editor::matches(field.name, filter); });
    };
    bool any = false;
    std::optional<Tile> chosen;
    ImGui::PushID("classes");
    ImGui::BeginDisabled(s3_editor::busy(s));
    for (const auto &section : list->second)
    {
        std::vector<const Tile *> shown;
        for (const auto &t : section.tiles)
            if (visible(t))
                shown.push_back(&t);
        if (shown.empty())
            continue;
        if (!any && !s.editor.selection().empty())
        {
            ImGui::Checkbox("Use selected brushes", &u.bind);
            ImGui::PushTextWrapPos(0);
            ImGui::TextDisabled("Turns the selected brushes into the entity you pick, instead of placing a point");
            ImGui::PopTextWrapPos();
        }
        any = true;
        // Search folds keep their own state, so searching never changes what is open while browsing.
        const auto header = section.title + (filter && *filter ? "##found" : "");
        if (ui::section_header(header.c_str(), int(shown.size()), true))
            if (auto hit = tile_list(s, section.title.c_str(), section.columns, shown, device, true,
                                     [&](const Tile &t) { s3_editor::place(s, t.key, false); }))
                chosen = std::move(hit);
    }
    ImGui::EndDisabled();
    ImGui::PopID();
    if (chosen)
    {
        s3_editor::place(s, chosen->key, std::exchange(u.bind, false) && !s.editor.selection().empty());
        if (placing(s))
            mark(s, *chosen);
    }
    return any;
}
bool pane(State &s, std::string_view category, const char *filter, ID3D11Device *device, bool &drew)
{
    drew = false;
    note_recent(s);
    const auto *p = pane_of(s, category);
    if (!p)
        return true;
    auto &u = ui_state();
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
            // A tutorial names rows of the full lists.
            lists = segment == 1 || rsr::ui::tutorial::g_live;
            if (studio_button("showcase", "Open entity showcase", SI::World, SS::Tool, false,
                              ImGui::GetContentRegionAvail().x, "Opens the map that holds 1 of everything",
                              studio_px(42)))
                choose_start(s, {StartMap::Reference, {}});
        }
    }
    ImGui::PopID();
    return lists;
}

// ---------------------------------------------------------------- the kinds of sound
struct SoundKind
{
    std::string classname, label, about, picture;
};
struct SoundGroup
{
    std::string title, about;
    std::vector<SoundKind> kinds;
};
const std::vector<SoundGroup> &sound_groups()
{
    static const auto groups = [] {
        std::vector<SoundGroup> out;
        const auto *list = rb_profile::member(rsr::map::rb_profile_json("rebuild/audio-entities.json"), "groups");
        if (!list || !list->IsArray())
            return out;
        for (const auto &row : list->GetArray())
        {
            SoundGroup g{std::string(rb_profile::text(row, "title")), std::string(rb_profile::text(row, "about")), {}};
            if (const auto *kinds = rb_profile::member(&row, "kinds"); kinds && kinds->IsArray())
                for (const auto &v : kinds->GetArray())
                {
                    const auto cls = rb_profile::text(v, "classname");
                    const auto *spec = find_audio_entity(cls);
                    g.kinds.push_back({std::string(cls), std::string(spec ? spec->label : cls),
                                       std::string(rb_profile::text(v, "about")),
                                       std::string(rb_profile::text(v, "picture"))});
                }
            out.push_back(std::move(g));
        }
        return out;
    }();
    return groups;
}
// What a kind of sound is, drawn. False for a picture it does not know.
bool sound_drawing(ImDrawList *d, std::string_view kind, ImVec2 lo, ImVec2 hi, ImU32 colour)
{
    const float u = std::min(hi.x - lo.x, hi.y - lo.y), thin = studio_px(1.5f);
    const ImVec2 c{(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f};
    const ImU32 soft = ui::with_alpha(colour, .45f), faint = ui::with_alpha(colour, .14f);
    auto at = [&](float x, float y) { return ImVec2{c.x + u * x, c.y + u * y}; };
    // A sound point: what is heard around it gets weaker to its range.
    auto point = [&](ImVec2 p, float range) {
        radial(d, p, range, range, ui::with_alpha(colour, .4f), ui::with_alpha(colour, .04f));
        d->AddCircle(p, range, soft, 48, thin);
        d->AddCircle(p, range * .55f, soft, 48, thin);
        d->AddCircleFilled(p, u * .04f, colour, 24);
    };
    auto arrow = [&](ImVec2 a, ImVec2 b) {
        const float length = std::max(1.f, std::hypot(b.x - a.x, b.y - a.y)), h = u * .06f;
        const ImVec2 v{(b.x - a.x) / length * h, (b.y - a.y) / length * h};
        d->AddLine(a, b, colour, thin);
        d->AddTriangleFilled(b, {b.x - v.x * 1.6f - v.y, b.y - v.y * 1.6f + v.x},
                             {b.x - v.x * 1.6f + v.y, b.y - v.y * 1.6f - v.x}, colour);
    };
    // Waves that leave p to the right.
    auto waves = [&](ImVec2 p, float first) {
        for (int i = 0; i < 3; ++i)
        {
            d->PathArcTo(p, u * (first + .09f * float(i)), -.7f, .7f, 16);
            d->PathStroke(i ? soft : colour, 0, thin);
        }
    };
    d->PushClipRect(lo, hi, true);
    bool known = true;
    if (kind == "point")
        point(c, u * .4f);
    else if (kind == "room")
    {
        box_drawing(d, lo, hi, colour);
        ui::draw_icon(d, ui::Icon::Wave, c, u * .34f, colour);
    }
    else if (kind == "floors")
    {
        // The storeys of a volume, the lowest one marked.
        const float x = u * .3f, y = x * .5f;
        for (int i = 0; i < 3; ++i)
        {
            const ImVec2 m = at(0, .22f - .2f * float(i));
            const ImVec2 q[] = {{m.x, m.y - y}, {m.x + x, m.y}, {m.x, m.y + y}, {m.x - x, m.y}};
            d->AddConvexPolyFilled(q, 4, i ? faint : soft);
            d->AddPolyline(q, 4, i ? soft : colour, ImDrawFlags_Closed, thin);
        }
        arrow(at(.42f, -.18f), at(.42f, .22f));
    }
    else if (kind == "ambience")
    {
        // Several sounds that play together around 1 point.
        d->AddCircle(c, u * .4f, soft, 48, thin);
        ui::draw_icon(d, ui::Icon::Wave, at(-.15f, -.12f), u * .2f, colour);
        ui::draw_icon(d, ui::Icon::Wind, at(.16f, -.06f), u * .2f, colour);
        ui::draw_icon(d, ui::Icon::Water, at(-.02f, .18f), u * .2f, colour);
    }
    else if (kind == "link")
    {
        d->AddCircle(at(-.3f, .2f), u * .1f, colour, 32, thin);
        arrow(at(-.2f, .14f), at(.02f, .0f));
        point(at(.22f, -.12f), u * .2f);
    }
    else if (kind == "switch")
    {
        box_drawing(d, at(-.48f, -.2f), at(.0f, .28f), colour);
        ui::draw_icon(d, ui::Icon::Person, at(-.24f, .04f), u * .14f, colour);
        arrow(at(-.02f, .04f), at(.12f, .04f));
        point(at(.3f, .04f), u * .16f);
    }
    else if (kind == "hearing")
    {
        ui::draw_icon(d, ui::Icon::Bolt, at(-.3f, .0f), u * .2f, colour);
        waves(at(-.3f, .0f), .16f);
        ui::draw_icon(d, ui::Icon::Person, at(.24f, .0f), u * .36f, colour);
    }
    else if (kind == "attached")
    {
        ui::draw_icon(d, ui::Icon::Cube, at(-.14f, .02f), u * .38f, colour);
        waves(at(-.06f, .02f), .24f);
    }
    else
        known = false;
    d->PopClipRect();
    return known;
}
std::string sound_kinds(std::string_view active)
{
    std::string chosen;
    ImGui::PushID("sound-kinds");
    for (const auto &g : sound_groups())
    {
        rsr::ui::section_title(g.title.c_str());
        if (!g.about.empty())
        {
            ImGui::PushTextWrapPos(0);
            ImGui::TextDisabled("%s", g.about.c_str());
            ImGui::PopTextWrapPos();
        }
        grid(
            g.title.c_str(), 2, g.kinds.size(),
            [&](std::size_t i) { return GridCell{g.kinds[i].label.c_str(), g.kinds[i].about.c_str()}; },
            [&](std::size_t i) { return active == g.kinds[i].classname; },
            [&](std::size_t i, ImVec2 lo, ImVec2 hi) {
                sound_drawing(ImGui::GetWindowDrawList(), g.kinds[i].picture, lo, hi, ui::tok().text);
            },
            [&](std::size_t i, bool clicked) {
                if (clicked)
                    chosen = g.kinds[i].classname;
                RSR_TUT_CONTROL_N("rebuild.create.sound.", g.kinds[i].classname.c_str());
            });
    }
    ImGui::PopID();
    return chosen;
}

// ---------------------------------------------------------------- the check
void test_panes()
{
    auto need = [](bool ok, const std::string &what) {
        if (!ok)
            throw std::runtime_error("Place pane: " + what);
    };
    State s;
    load(s);
    const auto &panes = ui_state().panes;
    need(!panes.empty(), "place-panes.json has no panes");
    std::set<int> solids, primitives;
    std::set<std::string> looks;
    for (const auto &p : panes)
        for (const auto &section : p.sections)
            for (const auto &t : section.tiles)
            {
                const auto name = p.category + " > " + t.label;
                need(!t.label.empty() && !t.about.empty(), name + " has no line that explains it");
                if (t.solid < 0 && t.primitive < 0)
                {
                    need(!t.drawing.empty() || !t.model.empty() ||
                             (t.entity && entity_purposes().at.contains(
                                              entity_class_lower(t.entity->property("classname")))),
                         name + " has no picture");
                    continue;
                }
                (t.solid >= 0 ? solids : primitives).insert(t.solid >= 0 ? t.solid : t.primitive);
                const auto &c = shape_content(t);
                need(!c.faces.empty(), name + " has no picture of its form");
                std::string look;
                for (const auto &face : c.faces)
                    for (const auto &at : face.at)
                        look += std::to_string(std::lround(at.x * 100)) + ',' +
                                std::to_string(std::lround(at.y * 100)) + ' ';
                need(looks.insert(look).second, name + " looks the same as another shape");
            }
    for (int k = 0; k < int(brush_presets::Custom); ++k)
        need(solids.contains(k), std::string("no tile makes the shape ") + brush_presets::names[k]);
    for (int k = 0; k < int(std::size(rsr::map::brush_primitive_names)); ++k)
        need(primitives.contains(k), std::string("no tile makes the shape ") + rsr::map::brush_primitive_names[k]);
    // Every class that has a description is in 1 group with a picture no neighbour has, and the other way round.
    const auto &purposes = entity_purposes();
    need(!purposes.groups.empty() && !purposes.rest.empty(), "entity-purposes.json has no groups");
    std::size_t listed = 0;
    for (const auto &g : purposes.groups)
    {
        std::set<std::pair<ui::Icon, bool>> icons;
        need(!g.title.empty() && !g.classes.empty(), "a group of entity-purposes.json has no title or no classes");
        for (const auto &[cls, icon] : g.classes)
        {
            ++listed;
            need(icon.icon != ui::Icon::None, cls + " has no picture in entity-purposes.json");
            need(icons.emplace(icon.icon, icon.slash).second, cls + " has the picture of another class in " + g.title);
            need(!class_line(cls).empty(), cls + " has no line in entity-descriptions.json");
        }
    }
    need(listed == purposes.at.size(), "entity-purposes.json names a class twice");
    if (const auto *rows = rb_profile::member(rsr::map::rb_profile_json("rebuild/entity-descriptions.json"),
                                              "descriptions");
        rows && rows->IsArray())
        for (const auto &row : rows->GetArray())
        {
            const auto cls = rb_profile::text(row[0]);
            need(purposes.at.contains(entity_class_lower(cls)),
                 std::string(cls) + " is in no group of entity-purposes.json");
        }
    std::set<std::string> sounds, sound_pictures;
    for (const auto &g : sound_groups())
        for (const auto &k : g.kinds)
        {
            ImDrawList scratch(ImGui::GetDrawListSharedData());
            scratch.PushTexture(ImGui::GetIO().Fonts->TexRef);
            scratch.PushClipRectFullScreen();
            need(!g.title.empty() && !k.about.empty(), k.classname + " has no line in audio-entities.json");
            need(sound_drawing(&scratch, k.picture, {0, 0}, {100, 100}, IM_COL32_WHITE) &&
                     sound_pictures.insert(k.picture).second,
                 k.classname + " has no picture of its own in audio-entities.json");
            need(find_audio_entity(k.classname) != nullptr, k.classname + " is no kind of sound");
            need(sounds.insert(k.classname).second, k.classname + " is in 2 groups of audio-entities.json");
        }
    for (const auto &item : audio_entity_catalog())
        need(sounds.contains(std::string(item.classname)),
             std::string(item.classname) + " is in no group of audio-entities.json");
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
    if (shape_held(s))
    {
        ImGui::PushID("next-shape");
        const auto shown = u.picked_tile;
        heading(shown.label, shown.about);
        picture_box([&](ImVec2 lo, ImVec2 hi) { tile_picture(device, shown, lo, hi); });
        shape_settings(s);
        if (placing(s))
            place_button(s);
        ImGui::PopID();
        return true;
    }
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
    picture_box([&](ImVec2 lo, ImVec2 hi) { tile_picture(device, shown, lo, hi); });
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

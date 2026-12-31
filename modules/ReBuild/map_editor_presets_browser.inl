// Included in map_editor.cpp after map_editor_quick_presets_kinds.inl (editor anonymous namespace).
// The shared Presets browser: every preset whose content has brushes, models or both (saved selections, entity
// presets that place models, building parameter sets and the generator shapes) in one tile grid with a content
// filter. It heads the Presets page (brush_presets::panel), reached from the Place panel's Geometry and Props
// categories and everywhere brush_presets::open is offered. Picking a tile arms the placement hologram at once; a
// shape or building also opens its settings below the grid and keeps the hologram in step with them.
namespace place_ui // map_editor_place_tiles.inl
{
void template_picked(State &s, const quick_presets_ui::qp::Preset &p);
bool template_selected(const State &s, const quick_presets_ui::qp::Preset &p);
} // namespace place_ui
namespace quick_presets_ui
{
constexpr const char *browser_rail = "Presets"; // rail of the content kinds below: listed only by this browser

// ---------------------------------------------------------------- kinds
bool generator_kind(const qp::Preset &p)
{
    return p.kind == bp::shape_kind || p.kind == bp::building_kind;
}
bool generator_options(const qp::Preset &p, bp::Options &o, std::string &error)
{
    if (p.kind == bp::building_kind)
        return bp::parse_building(bp::raw_member_text(p.raw, "building"), o, error);
    const auto name = bp::raw_member_text(p.raw, "shape");
    for (int k = 0; k < int(bp::Custom); ++k)
        if (name == bp::names[k])
        {
            o = bp::defaults(bp::Kind(k));
            std::string ignored;
            if (k == bp::Building && !bp::remembered_building.empty())
                bp::parse_building(bp::remembered_building, o, ignored);
            return true;
        }
    error = "Unknown shape " + name;
    return false;
}
// Shapes and buildings generate into the panel and arm once generated (brush_presets::panel).
void arm_generator(State &s, const qp::Preset &p)
{
    bp::Options o;
    std::string error;
    if (!generator_options(p, o, error))
    {
        s.status = error;
        return;
    }
    bp::open(s);
    auto &panel = s.presets;
    panel.options = std::move(o);
    panel.editing = panel.arm = panel.dirty = panel.visible = true;
}
bool generator_payload(State &s, const qp::Preset &p, std::vector<Brush> &brushes, std::vector<Entity> &entities)
{
    bp::Panel t;
    std::string error;
    if (!generator_options(p, t.options, error))
        return false;
    const auto assets = bp::editor_assets();
    if (!bp::generate(t, s.material, &assets) || t.pending || !t.error.empty())
        return false;
    bp::payload(t, model_place_class(s), brushes, entities);
    return true;
}
bool group_payload_of(State &, const qp::Preset &p, std::vector<Brush> &brushes, std::vector<Entity> &entities)
{
    std::string error;
    return bp::group_payload(p.raw, brushes, entities, error);
}
void place_group(State &s, const qp::Preset &p)
{
    std::vector<Brush> brushes;
    std::vector<Entity> entities;
    std::string error;
    if (!bp::group_payload(p.raw, brushes, entities, error))
    {
        s.status = p.name + ": " + error;
        return;
    }
    begin_placement(s, std::move(brushes), std::move(entities));
}
// The generator templates, listed by the browser itself (Custom comes from a selection or a loaded file).
void provide_shapes(std::vector<qp::Preset> &list)
{
    for (int k = 0; k < int(bp::Custom); ++k)
    {
        qp::Preset p;
        p.name = bp::names[k];
        p.category = "Shapes";
        p.kind = bp::shape_kind;
        p.raw = bp::raw_text("shape", bp::names[k]);
        p.index = std::size_t(k);
        p.provided = true;
        list.push_back(std::move(p));
    }
}
const bool group_kind_registered =
    register_kind(bp::group_kind, {browser_rail, "Objects", place_group, {}, {}, {}, group_payload_of});
const bool building_kind_registered =
    register_kind(bp::building_kind, {browser_rail, "World", arm_generator, {}, {}, {}, generator_payload});
const bool shape_kind_registered =
    register_kind(bp::shape_kind, {browser_rail, "Geometry", arm_generator, provide_shapes, {}, {}, generator_payload});

// ---------------------------------------------------------------- saving
// Point entities only: the entity format (R5 SDK entity_presets.json). Anything with brushes (world brushes or brush
// entities, with or without other entities): a group preset.
bool preset_from_selection(State &s, qp::Preset &preset, std::string &error)
{
    const auto &doc = s.editor.document();
    const auto &ids = s.editor.selection();
    std::unordered_set<ObjectId> wanted(ids.begin(), ids.end());
    std::vector<Brush> brushes;
    std::vector<Entity> entities;
    bool geometry = false;
    for (const auto &e : doc.entities)
    {
        if (e.property("classname") == "worldspawn")
        {
            for (const auto &b : e.brushes)
                if (wanted.contains(b.id))
                    brushes.push_back(b);
            continue;
        }
        const bool picked = wanted.contains(e.id) || std::any_of(e.brushes.begin(), e.brushes.end(), [&](const Brush &b) {
                                return wanted.contains(b.id);
                            });
        if (!picked || e.property("classname").empty() || rb_is_world_class_s3(e.property("classname")))
            continue;
        geometry |= !e.brushes.empty();
        Entity copy = e;
        std::erase_if(copy.properties, [](const auto &kv) { return kv.first.starts_with("_resource_import"); });
        entities.push_back(std::move(copy));
    }
    geometry |= !brushes.empty();
    if (!geometry)
    {
        preset = qp::from_entities(doc, ids, {}, {});
        if (preset.entities.empty())
        {
            error = "Select objects to save";
            return false;
        }
        return true;
    }
    preset = {};
    preset.kind = bp::group_kind;
    preset.source = "user";
    return bp::group_raw(std::move(brushes), std::move(entities), preset.raw, error);
}
// The open shape or building into the browser: buildings keep their parameters, other shapes their geometry.
void save_generator(State &s)
{
    auto &r = rt();
    r.save_source = [](State &st, qp::Preset &preset, std::string &error) {
        auto &p = st.presets;
        preset = {};
        preset.source = "user";
        if (p.options.kind == bp::Building)
        {
            preset.kind = bp::building_kind;
            preset.raw = bp::raw_text("building", bp::serialize_building(p.options));
            return true;
        }
        if (!p.error.empty() || p.preview.brushes.empty())
        {
            error = p.error.empty() ? std::string("Nothing to save") : p.error;
            return false;
        }
        auto brushes = p.preview.brushes;
        if (p.preview.fits.size() == brushes.size())
            for (std::size_t i = 0; i < brushes.size(); ++i)
                bp::fit_uv(brushes[i], p.preview.fits[i]);
        std::vector<Brush> generated;
        std::vector<Entity> entities;
        bp::payload(p, model_place_class(st), generated, entities);
        preset.kind = bp::group_kind;
        return bp::group_raw(std::move(brushes), std::move(entities), preset.raw, error);
    };
    snprintf(r.save_name, sizeof r.save_name, "%s", bp::names[s.presets.options.kind]);
    r.open_save = true;
}
// Library files, plus the legacy .rbrush (project document) and .rbuilding (parameter text) preset files.
void import_preset_file(State &s, const std::filesystem::path &path)
{
    auto &r = rt();
    std::string error;
    const auto ext = path.extension().wstring();
    const bool brush = !_wcsicmp(ext.c_str(), L".rbrush"), building = !_wcsicmp(ext.c_str(), L".rbuilding");
    if (!brush && !building)
    {
        std::size_t count = 0;
        if (qp::import_file(path, qp::directory(), count, error))
        {
            invalidate();
            s.status = "Imported " + std::to_string(count) + " presets";
        }
        else
            s.status = error;
        return;
    }
    std::ifstream in(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    qp::Preset p;
    p.name = path_text(path.stem());
    p.category = *r.save_category ? r.save_category : "My presets";
    p.source = "user";
    bool ok = !bytes.empty();
    if (!ok)
        error = "Cannot read " + path_text(path.filename());
    else if (building)
    {
        bp::Options o;
        ok = bp::parse_building(bytes, o, error);
        p.kind = bp::building_kind;
        p.raw = bp::raw_text("building", bytes);
    }
    else
    {
        Document doc;
        ok = parse_project(bytes, doc, error) && bp::group_from_project(bytes, p.raw, error);
        p.kind = bp::group_kind;
    }
    if (ok && qp::add(std::move(p), qp::directory(), error))
    {
        invalidate();
        s.status = "Imported " + path_text(path.filename());
    }
    else
        s.status = error;
}

// ---------------------------------------------------------------- content and thumbnails
// What a preset places, cached per preset until the library reloads; outlines are redone as models finish loading.
struct Content
{
    std::uint64_t generation = ~std::uint64_t{}, revision = ~std::uint64_t{};
    bool known = false, boxes_missing = false, framed = false;
    std::size_t brushes = 0, models = 0;
    std::string model; // first model, the thumbnail of a models-only preset
    std::vector<Brush> payload_brushes;
    std::vector<Entity> payload_entities;
    std::vector<std::array<Vec3, 2>> edges; // rested outline: brush edges and model bounds
    // Brush faces seen from the camera, farthest first, on a 1 by 1 picture; light is the brightness of the side.
    struct Face
    {
        std::vector<ImVec2> at;
        float light = 1;
    };
    std::vector<Face> faces;
    Camera camera;
};
std::map<std::string, Content> &contents()
{
    static std::map<std::string, Content> c;
    return c;
}
void outline(Content &c);
// Shapes and buildings that cannot generate yet (assets loading or unpicked) still say what they hold.
void generator_content(const qp::Preset &p, Content &c)
{
    bp::Options o;
    std::string error;
    if (!generator_kind(p) || !generator_options(p, o, error))
        return;
    bool brushes = o.kind != bp::Building || o.building.band > 0 || o.building.roof > 0, models = false;
    for (const auto &t : o.building.tiers)
        (t.model ? models : brushes) = true;
    c.brushes = brushes;
    c.models = models;
    if (o.kind != bp::Building)
        return;
    // Its picture stands in for the models and materials that are not picked yet: the same tiers as plain floors.
    bp::Panel t;
    t.options = std::move(o);
    auto &b = t.options.building;
    for (auto &tier : b.tiers)
        tier.model = false;
    b.facade = b.band_material = b.roof_material = "picture";
    const auto any = [](const std::string &) {
        return bp::Resolved{bp::Resolved::Ready, {}, {}, {double(bp::Tier{}.height), double(bp::Tier{}.height), 0}};
    };
    const bp::Assets assets{any, any};
    if (bp::generate(t, b.facade, &assets))
    {
        c.payload_brushes = std::move(t.preview.brushes);
        outline(c);
    }
}
// Thumbnail camera: the shared three-quarter view and framing fit (rsr/thumbnail_view.hpp) over the outline.
void frame_outline(Content &c)
{
    namespace tv = rsr::thumbnail_view;
    c.framed = false;
    if (c.edges.empty())
        return;
    Vec3 lo = c.edges.front()[0], hi = lo;
    for (const auto &e : c.edges)
        for (const auto &v : e)
        {
            lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
            hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
        }
    const Vec3 centre = (lo + hi) * .5;
    tv::Footprint footprint;
    for (const auto &e : c.edges)
        for (const auto &v : e)
            footprint.add(v.x - centre.x, v.y - centre.y);
    const auto b = tv::basis(footprint);
    // project(): screen offset = size.y * .866 * x / z, so the focal length is 1.732 half frames; .85 = scene_view fill.
    const double focal = 2 * .8660254;
    const auto fit = tv::fit_centred(b, focal, focal, .85, [&](auto visit) {
        for (const auto &e : c.edges)
            for (const auto &v : e)
                visit(v.x - centre.x, v.y - centre.y, v.z - centre.z);
    });
    if (!fit.valid)
        return;
    Camera cam;
    cam.custom = true;
    cam.custom_forward = {b.forward[0], b.forward[1], b.forward[2]};
    cam.custom_right = {b.right[0], b.right[1], b.right[2]};
    cam.custom_up = {b.up[0], b.up[1], b.up[2]};
    cam.eye = centre + Vec3{fit.shift[0], fit.shift[1], fit.shift[2]} - cam.custom_forward * fit.distance;
    c.camera = cam;
    c.framed = true;
}
// Top, right and left sides at 3 brightnesses, so a template reads as a solid object.
void shade_faces(Content &c, const std::vector<const Brush *> &brushes)
{
    c.faces.clear();
    if (!c.framed)
        return;
    std::vector<std::pair<double, Content::Face>> sorted;
    std::vector<rsr::map::FacePolygon> sides;
    std::string error;
    for (const auto *b : brushes)
    {
        sides.clear();
        if (!polygons(*b, sides, error))
            continue;
        for (const auto &side : sides)
        {
            const auto &v = side.vertices;
            if (v.size() < 3)
                continue;
            Vec3 normal{}, middle{};
            for (std::size_t i = 0; i < v.size(); ++i)
            {
                const auto &p = v[i], &q = v[(i + 1) % v.size()];
                normal = normal + Vec3{(p.y - q.y) * (p.z + q.z), (p.z - q.z) * (p.x + q.x), (p.x - q.x) * (p.y + q.y)};
                middle = middle + p;
            }
            if (length(normal) < 1e-9)
                continue;
            normal = normalized(normal);
            middle = middle * (1. / double(v.size()));
            Vec3 inside{};
            for (const auto &other : sides)
                for (const auto &p : other.vertices)
                    inside = inside + p * (1. / double(other.vertices.size() * sides.size()));
            if (dot(normal, middle - inside) < 0)
                normal = normal * -1.;
            if (dot(normal, middle - c.camera.eye) >= 0)
                continue; // turned away
            Content::Face face;
            const double right = dot(normal, c.camera.custom_right);
            face.light = float(std::abs(normal.z) > .7 ? 1. : right > 0 ? .5 : .72);
            for (const auto &p : v)
            {
                ImVec2 at;
                if (!project(c.camera, p, {0, 0}, {1, 1}, at))
                    break;
                face.at.push_back(at);
            }
            if (face.at.size() == v.size())
                sorted.emplace_back(length(middle - c.camera.eye), std::move(face));
        }
    }
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    for (auto &[distance, face] : sorted)
        c.faces.push_back(std::move(face));
}
void outline(Content &c)
{
    const std::array<Vec3, 3> identity{Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}};
    std::vector<Brush> shown;
    std::vector<Entity> shown_entities;
    placement::transform(c.payload_brushes, c.payload_entities, identity, shown, shown_entities, &c.edges);
    c.boxes_missing = false;
    const auto whole_brushes = [&] {
        // The invisible ramp over a flight of stairs would hide its steps.
        const auto &unseen = stair_rules().ramp_material;
        std::vector<const Brush *> all;
        const auto add = [&](const Brush &b) {
            if (unseen.empty() || !std::all_of(b.faces.begin(), b.faces.end(),
                                               [&](const Face &f) { return f.material == unseen; }))
                all.push_back(&b);
        };
        for (const auto &b : shown)
            add(b);
        for (const auto &e : shown_entities)
            for (const auto &b : e.brushes)
                add(b);
        return all;
    }();
    for (const auto &e : shown_entities)
    {
        if (e.property("model").empty())
            continue;
        const auto model = placement::entity_model(e);
        if (!model)
        {
            c.boxes_missing = true;
            continue;
        }
        const auto frame = placement::model_frame(e);
        const auto lo = model->bounds_min, hi = model->bounds_max;
        auto corner = [&](int k) {
            return frame(PreviewVec3{k & 1 ? hi[0] : lo[0], k & 2 ? hi[1] : lo[1], k & 4 ? hi[2] : lo[2]});
        };
        for (int k = 0; k < 8; ++k)
            for (int bit : {1, 2, 4})
                if (!(k & bit))
                    c.edges.push_back({corner(k), corner(k | bit)});
    }
    frame_outline(c);
    shade_faces(c, whole_brushes);
}
const Content &content_of(State &s, const qp::Preset &p)
{
    auto &c = contents()[p.kind + '\x1f' + path_text(p.file) + '\x1f' + std::to_string(p.index) + '\x1f' + p.name];
    const auto generation = rt().generation, revision = map_assets_catalog_revision();
    if (c.generation != generation)
    {
        c = {};
        c.generation = generation;
    }
    if (c.revision == revision)
        return c;
    c.revision = revision;
    if (!c.known)
    {
        auto *k = kind_of(p);
        if (!k || !k->payload)
            return c;
        c.payload_brushes.clear();
        c.payload_entities.clear();
        c.known = k->payload(s, p, c.payload_brushes, c.payload_entities);
        if (!c.known)
        {
            generator_content(p, c);
            return c;
        }
        c.brushes = c.payload_brushes.size();
        c.models = 0;
        for (const auto &e : c.payload_entities)
        {
            c.brushes += e.brushes.size();
            if (const auto m = e.property("model"); !m.empty())
            {
                if (!c.models++)
                    c.model = m;
            }
        }
        outline(c);
    }
    else if (c.boxes_missing)
        outline(c);
    return c;
}
void draw_outline(const Content &c, ImVec2 min, ImVec2 max, ImU32 colour)
{
    const float side = std::min(max.x - min.x, max.y - min.y);
    if (side <= 0)
        return;
    const ImVec2 origin{(min.x + max.x - side) * .5f, (min.y + max.y - side) * .5f}, size{side, side};
    auto *d = ImGui::GetWindowDrawList();
    d->PushClipRect(min, max, true);
    const float width = studio_px(1);
    for (const auto &e : c.edges)
    {
        ImVec2 a, b;
        if (project(c.camera, e[0], origin, size, a) && project(c.camera, e[1], origin, size, b))
            d->AddLine(a, b, colour, width);
    }
    d->PopClipRect();
}

std::string content_words(const Content &c)
{
    std::string what;
    if (c.brushes)
        what = std::to_string(c.brushes) + (c.brushes == 1 ? " brush" : " brushes");
    if (c.models)
        what += (what.empty() ? "" : ", ") + std::to_string(c.models) + (c.models == 1 ? " model" : " models");
    return what;
}
// Models only: the model with its game materials and its bounds. Brushes: their shaded sides, with the bounds of the
// models that stand among them.
void content_picture(ID3D11Device *device, const Content &c, ImVec2 min, ImVec2 max)
{
    if (!c.brushes && !c.model.empty() && place_ui::model_picture(device, c.model, min, max, ui::tok().text, false))
        return;
    auto *d = ImGui::GetWindowDrawList();
    const float side = std::min(max.x - min.x, max.y - min.y);
    if (c.faces.empty() || c.models)
    {
        if (c.framed)
            draw_outline(c, min, max, ui::tok().dim);
        else
            ui::draw_icon(d, c.brushes ? ui::Icon::Cube : ui::Icon::Layers,
                          {(min.x + max.x) * .5f, (min.y + max.y) * .5f}, studio_px(28), ui::tok().faint);
    }
    if (side <= 0)
        return;
    const ImVec2 origin{(min.x + max.x - side) * .5f, (min.y + max.y - side) * .5f};
    d->PushClipRect(min, max, true);
    std::vector<ImVec2> at;
    for (const auto &face : c.faces)
    {
        at.clear();
        for (const auto &p : face.at)
            at.push_back({origin.x + p.x * side, origin.y + p.y * side});
        const auto tone = [&](int v) { return int(float(v) * face.light); };
        d->AddConvexPolyFilled(at.data(), int(at.size()), IM_COL32(tone(185), tone(180), tone(166), 255));
    }
    d->PopClipRect();
}

// ---------------------------------------------------------------- browser
void browser_pick(State &s, const qp::Preset &p)
{
    if (!generator_kind(p))
        s.presets.editing = s.presets.arm = false;
    apply(s, p);
    place_ui::template_picked(s, p);
}
void browser_tiles(State &s, const std::vector<const qp::Preset *> &list, ID3D11Device *device)
{
    if (list.empty())
        return;
    const auto names = display_names(list);
    const qp::Preset *chosen = nullptr;
    place_ui::grid(
        "templates", 3, list.size(), [&](std::size_t i) { return place_ui::GridCell{names[i].c_str(), ""}; },
        [&](std::size_t i) { return place_ui::template_selected(s, *list[i]); },
        [&](std::size_t i, ImVec2 lo, ImVec2 hi) { content_picture(device, content_of(s, *list[i]), lo, hi); },
        [&](std::size_t i, bool clicked) {
            const auto &p = *list[i];
            if (clicked)
                chosen = &p;
            if (ImGui::IsItemHovered())
            {
                const auto what = content_words(content_of(s, p)), about = tooltip(p, names[i]);
                ImGui::SetTooltip("%s%s%s", what.c_str(), about.empty() || what.empty() ? "" : "\n", about.c_str());
            }
            place_drag_source(s, names[i].c_str(), [&] { browser_pick(s, p); });
            tile_menu(s, p);
        });
    if (chosen)
        browser_pick(s, *chosen);
}
void browser(State &s, ID3D11Device *device)
{
    auto &r = rt();
    if (!r.loaded)
        reload();
    const auto &m = ui::met();
    save_popup(s, {});
    static const char *const labels[] = {"All", "Brushes", "Models", "Mixed"};
    rsr::ui::segmented("##pb-content", &r.content, labels, int(std::size(labels)));
    ui::search_field("##pb-search", r.browser_filter, int(sizeof r.browser_filter), "Search templates");
    const bool searching = *r.browser_filter != 0;
    std::vector<const qp::Preset *> shown;
    for (const auto &p : r.lib.presets)
    {
        const auto *k = kind_of(p);
        if (p.name.empty() || !k || !k->payload || !matches(p, r.browser_filter))
            continue;
        const auto &c = content_of(s, p);
        const bool brushes = c.brushes > 0, models = c.models > 0;
        const bool keep = r.content == 1   ? brushes && !models
                          : r.content == 2 ? models && !brushes
                          : r.content == 3 ? brushes && models
                                           : brushes || models;
        if (keep)
            shown.push_back(&p);
    }
    for (const auto &e : r.lib.errors)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().err);
        ImGui::TextWrapped("%s", e.c_str());
        ImGui::PopStyleColor();
    }
    std::vector<std::string> categories;
    for (const auto *p : shown)
        if (std::find(categories.begin(), categories.end(), p->category) == categories.end())
            categories.push_back(p->category);
    for (const auto &category : categories)
    {
        std::vector<const qp::Preset *> own, harvested;
        for (const auto *p : shown)
            if (p->category == category)
                (p->source == "harvest" && !searching ? harvested : own).push_back(p);
        if (own.empty())
            own.swap(harvested);
        ImGui::PushID(category.c_str());
        if (searching)
            ImGui::SetNextItemOpen(true);
        if (ui::section_header(category.c_str(), int(own.size() + harvested.size()), true))
        {
            browser_tiles(s, own, device);
            if (!harvested.empty() && ui::section_header("From maps", int(harvested.size()), false))
                browser_tiles(s, harvested, device);
        }
        ImGui::PopID();
    }
    if (shown.empty())
        ImGui::TextDisabled("No templates match");
    // An empty place for the next template, drawn as an outline.
    const bool none = s.editor.selection().empty();
    const float height = studio_px(56), width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    ImGui::BeginDisabled(none);
    if (ImGui::InvisibleButton("pb-save", {width, height}, ImGuiButtonFlags_EnableNav))
    {
        r.save_source = {};
        snprintf(r.save_name, sizeof r.save_name, "%s", "New template");
        r.open_save = true;
    }
    RSR_TUT_TARGET("rebuild.create.presets.save");
    ImGui::EndDisabled();
    {
        const auto lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        const auto &t = ui::tok();
        const bool hot = !none && ImGui::IsItemHovered();
        auto *d = ImGui::GetWindowDrawList();
        const float dash = studio_px(7), line = studio_px(1.5f);
        const ImU32 edge = hot ? t.accent : t.faint;
        for (float x = lo.x; x < hi.x; x += dash * 2)
            for (float y : {lo.y, hi.y})
                d->AddLine({x, y}, {std::min(x + dash, hi.x), y}, edge, line);
        for (float y = lo.y; y < hi.y; y += dash * 2)
            for (float x : {lo.x, hi.x})
                d->AddLine({x, y}, {x, std::min(y + dash, hi.y)}, edge, line);
        const char *label = "Save selection as template";
        const float text = std::min(ImGui::CalcTextSize(label).x, width - 2 * m.space_s);
        studio_text({lo.x + (width - text) * .5f, lo.y}, text + 1, height, label, none ? t.faint : t.text);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(none ? "Select brushes, models or entities first"
                                   : "Keeps the selected brushes, models and entities for later");
    }
    if (studio_button("pb-import", "Import template", SI::Open, SS::Tool, false, width,
                      "Add a preset file: library .json, .rbrush or .rbuilding", studio_px(42)))
        if (auto path = map_layout::pick_file(false, ""); !path.empty())
            import_preset_file(s, path);
}
}

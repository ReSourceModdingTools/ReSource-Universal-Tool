// Included in map_editor.cpp before map_editor_place.inl (editor anonymous namespace).
// Quick presets in the Place panel and light editing in the lighting panel.
namespace quick_presets_ui
{
Runtime &rt()
{
    static Runtime r;
    return r;
}
// Preset kinds: each kind's workflow applies its presets; files without rail or icon take the kind's.
// provide (optional) adds presets the kind's workflow lists itself (for example one sky per installed map); revision
// changes when that list does, note says what the workflow is still reading.
struct Kind
{
    std::string rail, icon;
    std::function<void(State &, const qp::Preset &)> apply;
    std::function<void(std::vector<qp::Preset> &)> provide;
    std::function<std::uint64_t()> revision;
    std::function<std::string()> note;
    // Optional: the preset as placement content, local to its base centre. Kinds with a payload whose content has
    // brushes or models are listed in the shared Presets browser.
    std::function<bool(State &, const qp::Preset &, std::vector<Brush> &, std::vector<Entity> &)> payload;
};
std::map<std::string, Kind, std::less<>> &kinds()
{
    static std::map<std::string, Kind, std::less<>> k;
    return k;
}
bool register_kind(std::string name, Kind kind)
{
    kinds().insert_or_assign(std::move(name), std::move(kind));
    return true;
}
const Kind *kind_of(const qp::Preset &p)
{
    auto it = kinds().find(p.kind);
    return it == kinds().end() ? nullptr : &it->second;
}
void reload()
{
    auto &r = rt();
    r.lib = qp::load(qp::directory());
    r.loaded = true;
    ++r.generation;
    for (auto &[name, k] : kinds())
        if (k.provide)
            k.provide(r.lib.presets);
    for (auto &p : r.lib.presets)
        if (auto *k = kind_of(p))
        {
            // A content kind with a rail of its own is listed there whatever file it was saved in.
            if (p.rail.empty() || (k->payload && !k->rail.empty()))
                p.rail = k->rail;
            if (p.icon.empty())
                p.icon = k->icon;
        }
}
// Edits reload on the next frame so preset references stay valid while drawing.
void invalidate()
{
    rt().loaded = false;
}

SI icon_of(std::string_view name)
{
    static constexpr std::pair<std::string_view, SI> names[] = {
        {"Geometry", SI::Geometry}, {"Entity", SI::Entity},   {"Prop", SI::Prop},   {"Light", SI::Light},
        {"Gameplay", SI::Gameplay}, {"Nav", SI::Nav},         {"Sky", SI::Sky},     {"Decal", SI::Decal},
        {"Box", SI::Box},           {"Zipline", SI::Zipline}, {"World", SI::World}, {"Objects", SI::Objects}};
    for (auto [n, i] : names)
        if (iequal(n, name))
            return i;
    return SI::Entity;
}
// Entity presets place through the standard hologram: members keep their offsets around the group centre.
bool entity_payload(State &, const qp::Preset &preset, std::vector<Brush> &brushes, std::vector<Entity> &out)
{
    brushes.clear();
    Vec3 low{}, high{};
    bool any = false;
    for (auto &m : preset.entities)
    {
        if (qp::value(m.keyvalues, "origin").empty())
            continue;
        const auto o = qp::origin_of(m.keyvalues);
        low = any ? Vec3{std::min(low.x, o.x), std::min(low.y, o.y), std::min(low.z, o.z)} : o;
        high = any ? Vec3{std::max(high.x, o.x), std::max(high.y, o.y), std::max(high.z, o.z)} : o;
        any = true;
    }
    const Vec3 anchor = (low + high) * .5;
    std::vector<Entity> entities;
    for (auto &m : preset.entities)
    {
        const auto cls = qp::value(m.keyvalues, "classname");
        if (cls.empty() || rb_is_world_class_s3(cls))
            continue;
        Entity e;
        e.set_property("classname", cls);
        const Vec3 offset = preset.entities.size() > 1 && !qp::value(m.keyvalues, "origin").empty()
                                ? qp::origin_of(m.keyvalues) - anchor
                                : Vec3{};
        e.set_property("origin", qp::vec_text(offset));
        for (auto &[k, v] : m.keyvalues)
            if (!iequal(k, "classname") && !iequal(k, "origin"))
                e.properties.emplace_back(k, v);
        // Copied keys hold the preset's source world points; carry them to where the origin went.
        if (!qp::value(m.keyvalues, "origin").empty())
        {
            const Vec3 by = offset - qp::origin_of(m.keyvalues);
            e.set_property("origin", qp::vec_text(qp::origin_of(m.keyvalues)));
            e.move([&](Vec3 q) { return q + by; });
        }
        entities.push_back(std::move(e));
    }
    out = std::move(entities);
    return !out.empty();
}
void place(State &s, const qp::Preset &preset)
{
    std::vector<Brush> brushes;
    std::vector<Entity> entities;
    if (!entity_payload(s, preset, brushes, entities))
    {
        s.status = "Nothing to place in " + preset.name;
        return;
    }
    begin_placement(s, {}, std::move(entities));
}
const bool entity_kind = register_kind("entity", {{}, {}, place, {}, {}, {}, entity_payload});
void apply(State &s, const qp::Preset &p)
{
    if (auto *k = kind_of(p))
        k->apply(s, p);
    else
        s.status = "No workflow for " + p.kind + " presets";
}
std::string open_map_name(const State &s)
{
    auto p = !s.path.empty() ? s.path : s.import_source;
    return p.empty() ? std::string("open map") : path_text(p.stem());
}
void harvest_open_map(State &s)
{
    qp::Harvest h;
    std::string error;
    if (rt().harvest.valid())
        return; // one harvest at a time; harvest_poll finishes it
    if (!h.begin(qp::directory(), error))
    {
        s.status = error;
        return;
    }
    const auto name = open_map_name(s);
    h.add(name, s.editor.document());
    rt().harvest = rsr::map::map_async([h = std::move(h)]() mutable {
        Runtime::HarvestDone done;
        done.ok = h.write(done.report, done.error);
        return done;
    });
    s.status = "Harvesting presets from " + name;
}
// Finishes a harvest the worker has written: reloads the presets and reports, on the UI thread.
void harvest_poll(State &s)
{
    auto &job = rt().harvest;
    if (!job.valid() || job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    const auto done = job.get();
    if (!done.ok)
    {
        s.status = done.error;
        return;
    }
    invalidate();
    s.status = "Harvested " + std::to_string(done.report.presets) + " presets from " +
               std::to_string(done.report.entities) + " entities";
}
bool matches(const qp::Preset &p, const char *filter)
{
    if (!filter || !*filter)
        return true;
    auto has = [&](const std::string &t) {
        return ImStristr(t.c_str(), nullptr, filter, nullptr) != nullptr;
    };
    return has(p.name) || has(p.category) || has(p.description) ||
           (!p.entities.empty() && has(qp::value(p.entities.front().keyvalues, "classname")));
}
std::string classname_of(const qp::Preset &p)
{
    return p.entities.empty() ? std::string() : qp::value(p.entities.front().keyvalues, "classname");
}
// An NPC that neither the chosen game nor one of its mods has would be placed and never appear.
bool offered(const qp::Preset &p)
{
    return p.entities.empty() ||
           rsr::map::npc_in_game(classname_of(p), qp::value(p.entities.front().keyvalues, "aisettings"));
}
// What the preset places: what its entity class does, plus its own description. Harvest descriptions only
// count uses, so they are left out. Empty when nothing says more than the name.
std::string tooltip(const qp::Preset &p, const std::string &shown)
{
    const auto classname = classname_of(p);
    std::string about(rb_entity_description_s3(classname));
    if (!p.description.empty() && p.source != "harvest" && p.description != about)
        about += (about.empty() ? "" : "\n") + p.description;
    return studio_tip_adds(about, shown + " " + classname) ? about : std::string();
}
// Names shown on tiles: a raw classname becomes words, and the first word most of a category shares
// ("Spawnpoint titan", "Spawnpoint human") is dropped because the category header already says it.
std::vector<std::string> display_names(const std::vector<const qp::Preset *> &list)
{
    std::vector<std::string> out;
    for (auto *p : list)
    {
        std::string n = p->name;
        if (iequal(n, classname_of(*p)) || n.find('_') != std::string::npos)
        {
            for (auto &c : n)
                if (c == '_')
                    c = ' ';
            if (!n.empty())
                n[0] = char(std::toupper(static_cast<unsigned char>(n[0])));
        }
        out.push_back(std::move(n));
    }
    std::map<std::string, std::size_t> heads;
    for (auto &n : out)
        if (const auto sp = n.find(' '); sp != std::string::npos)
        {
            auto h = n.substr(0, sp + 1);
            for (auto &c : h)
                c = char(std::tolower(static_cast<unsigned char>(c)));
            ++heads[h];
        }
    std::string head;
    std::size_t best = 0;
    for (auto &[h, c] : heads)
        if (c * 2 > out.size() && c > best)
        {
            head = h;
            best = c;
        }
    if (!head.empty())
        for (auto &n : out)
            if (n.size() > head.size() && iequal(n.substr(0, head.size()), head))
            {
                n = n.substr(head.size());
                n[0] = char(std::toupper(static_cast<unsigned char>(n[0])));
            }
    return out;
}
void tile_menu(State &s, const qp::Preset &p);
// Tiles sized to the longest name so no name is cut off.
void tile_grid(State &s, const std::vector<const qp::Preset *> &list, ID3D11Device *device = nullptr)
{
    if (list.empty())
        return;
    const auto names = display_names(list);
    // Presets with a model to show are drawn as thumbnail tiles (the model rendered with its game materials).
    if (device && std::any_of(list.begin(), list.end(), [](const qp::Preset *p) { return !p->thumbnail.empty(); }))
    {
        const float edge = tool_kit::tile_edge();
        const int columns = tool_kit::tile_columns(edge);
        // One caption band for the whole grid: every tile keeps the same image size whatever its name.
        const int caption_lines = tool_kit::grid_caption_lines(names, edge);
        for (std::size_t i = 0; i < list.size(); ++i)
        {
            auto &p = *list[i];
            if (i % columns)
                ImGui::SameLine();
            ImGui::PushID(&p);
            // Skies show the whole sky from their sky_camera; other presets their model. Only tiles on screen ask
            // for theirs, so visible tiles load first and scrolled-away ones decode nothing.
            std::string problem;
            const bool visible = ImGui::IsRectVisible({edge, tool_kit::tile_height(edge, caption_lines)});
            auto *thumb = !visible || p.thumbnail.empty() ? nullptr
                          : p.kind == "skybox"
                              ? sky_preset_thumbnail_json(device, p.raw, std::uint64_t(ImGui::GetFrameCount()),
                                                          &problem)
                              : tool_kit::model_thumbnail(device, p.thumbnail, tool_kit::tile_image_edge(edge));
            // Model presets hover a preview rendered at its own size; skies keep their sky_camera image.
            const std::function<ImTextureRef(float)> large =
                p.thumbnail.empty() || p.kind == "skybox" ? std::function<ImTextureRef(float)>{}
                                                          : [&](float big) {
                                                                return ImTextureRef(reinterpret_cast<ImTextureID>(
                                                                    tool_kit::model_thumbnail(device, p.thumbnail, big)));
                                                            };
            if (tool_kit::image_tile("qp-thumb", ImTextureRef(reinterpret_cast<ImTextureID>(thumb)), thumb != nullptr,
                                     names[i].c_str(), false, edge, rsr::ui::Icon::Image, false, caption_lines,
                                     !problem.empty(), large))
                apply(s, p);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s%s%s", tooltip(p, names[i]).c_str(), problem.empty() ? "" : "\nNo preview: ",
                                  problem.c_str());
            place_drag_source(s, names[i].c_str(), [&] { apply(s, p); });
            tile_menu(s, p);
            ImGui::PopID();
        }
        return;
    }
    // The others show their class, and say what it does.
    std::vector<std::string> lines;
    for (const auto *p : list)
    {
        auto line = p->source == "harvest" ? std::string() : p->description.substr(0, p->description.find('\n'));
        lines.push_back(line.empty() ? place_ui::class_line(classname_of(*p)) : std::move(line));
    }
    const qp::Preset *chosen = nullptr;
    place_ui::grid(
        "presets", 2, list.size(),
        [&](std::size_t i) { return place_ui::GridCell{names[i].c_str(), lines[i].c_str()}; },
        [](std::size_t) { return false; },
        [&](std::size_t i, ImVec2 lo, ImVec2 hi) {
            if (const auto cls = classname_of(*list[i]); !cls.empty())
                place_ui::class_picture(device, cls, lo, hi);
            else
                studio_icon(icon_of(list[i]->icon), {(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f},
                            std::min(hi.x - lo.x, hi.y - lo.y) * .5f, ui::tok().text);
        },
        [&](std::size_t i, bool clicked) {
            const auto &p = *list[i];
            if (clicked)
                chosen = &p;
            place_drag_source(s, names[i].c_str(), [&] { apply(s, p); });
            tile_menu(s, p);
        });
    if (chosen)
        apply(s, *chosen);
}
// map_editor_presets_browser.inl: a preset of any selection (point entities keep the entity format; anything with
// brushes becomes a group preset).
bool preset_from_selection(State &s, qp::Preset &preset, std::string &error);
void save_popup(State &s, std::string_view rail)
{
    auto &r = rt();
    if (r.open_save)
    {
        r.open_save = false; // the caller named the preset
        ImGui::OpenPopup("qp-save");
    }
    if (!ImGui::BeginPopup("qp-save"))
        return;
    ImGui::TextUnformatted("Name");
    ImGui::SetNextItemWidth(studio_px(220));
    ImGui::InputText("##qp-name", r.save_name, sizeof r.save_name);
    ImGui::TextUnformatted("Category");
    ImGui::SetNextItemWidth(studio_px(220));
    ImGui::InputText("##qp-cat", r.save_category, sizeof r.save_category);
    for (auto &c : r.lib.categories())
    {
        ImGui::SameLine();
        if (ImGui::SmallButton(c.c_str()))
            snprintf(r.save_category, sizeof r.save_category, "%s", c.c_str());
        if (ImGui::GetContentRegionAvail().x < studio_px(80))
            ImGui::NewLine();
    }
    const bool ready = *r.save_name && *r.save_category && (r.save_source || !s.editor.selection().empty());
    ImGui::BeginDisabled(!ready);
    if (ImGui::Button("Save"))
    {
        qp::Preset preset;
        std::string error;
        const bool made = r.save_source ? r.save_source(s, preset, error) : preset_from_selection(s, preset, error);
        preset.name = r.save_name;
        preset.category = r.save_category;
        for (auto &p : r.lib.presets)
            if (p.category == preset.category)
            {
                preset.rail = p.rail;
                preset.icon = p.icon;
                break;
            }
        if (preset.rail.empty())
            preset.rail = std::string(rail);
        if (preset.kind != "entity")
            preset.rail.clear(); // listed by its kind's rail; the category file keeps its own
        if (!made)
            s.status = error;
        else if (qp::add(std::move(preset), qp::directory(), error))
        {
            invalidate();
            s.status = std::string("Saved preset ") + r.save_name;
            r.save_source = {};
            ImGui::CloseCurrentPopup();
        }
        else
            s.status = error;
    }
    ImGui::EndDisabled();
    ImGui::EndPopup();
}
void tile_menu(State &s, const qp::Preset &p)
{
    auto &r = rt();
    if (!ImGui::BeginPopupContextItem("qp-menu"))
        return;
    if (ImGui::IsWindowAppearing())
        snprintf(r.rename, sizeof r.rename, "%s", p.name.c_str());
    if (ImGui::MenuItem("Place"))
        apply(s, p);
    // Presets a workflow lists itself are not stored in a preset file, so they are not renamed or deleted here.
    ImGui::BeginDisabled(p.provided);
    ImGui::SetNextItemWidth(studio_px(220));
    if (ImGui::InputText("Rename", r.rename, sizeof r.rename, ImGuiInputTextFlags_EnterReturnsTrue))
    {
        std::string error;
        if (qp::rename(p, r.rename, error))
        {
            invalidate();
            ImGui::CloseCurrentPopup();
        }
        else
            s.status = error;
    }
    ImGui::EndDisabled();
    if (ImGui::MenuItem("Export"))
    {
        auto path = map_layout::pick_file(true, p.name);
        std::string error;
        if (!path.empty())
            s.status = qp::export_file(std::span(&p, 1), path, error) ? "Exported " + p.name : error;
    }
    if (!p.provided && ImGui::BeginMenu("Delete"))
    {
        if (ImGui::MenuItem(("Delete " + p.name).c_str()))
        {
            std::string error;
            if (qp::remove(p, error))
                invalidate();
            else
                s.status = error;
        }
        ImGui::EndMenu();
    }
    ImGui::EndPopup();
}
// rail: name of the open Place category; search stays inside it.
bool draw(State &s, std::string_view rail, const char *filter, ID3D11Device *device = nullptr)
{
    auto &r = rt();
    // Kinds of this rail that list presets themselves are asked only when their rail is open.
    std::vector<std::string> notes;
    for (auto &[name, k] : kinds())
        if (k.revision && iequal(k.rail, rail))
        {
            const auto revision = k.revision();
            if (auto it = r.provided.find(name); it == r.provided.end() || it->second != revision)
            {
                r.provided.insert_or_assign(name, revision);
                r.loaded = false;
            }
            if (k.note)
                if (auto n = k.note(); !n.empty())
                    notes.push_back(std::move(n));
        }
    if (!r.loaded)
        reload();
    const bool searching = filter && *filter;
    std::vector<const qp::Preset *> shown;
    for (auto &p : r.lib.presets)
        // Presets are entities, so one with no rail of its own is listed under Entities.
        if (!p.name.empty() && iequal(p.rail.empty() ? "Entities" : p.rail, rail) && matches(p, filter) &&
            (searching || !place_ui::tile_places(s, rail, p)) && offered(p))
            shown.push_back(&p);
    const auto &m = ui::met();
    save_popup(s, rail);
    for (auto &e : r.lib.errors)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().err);
        ImGui::TextWrapped("%s", e.c_str());
        ImGui::PopStyleColor();
    }
    if (!shown.empty())
    {
        ui::push_font_title();
        ImGui::TextUnformatted("Presets");
        ui::pop_font();
    }
    std::vector<std::string> categories;
    for (auto *p : shown)
        if (std::find(categories.begin(), categories.end(), p->category) == categories.end())
            categories.push_back(p->category);
    for (auto &category : categories)
    {
        std::size_t count = 0;
        for (auto *p : shown)
            count += p->category == category;
        ImGui::PushID(category.c_str());
        if (searching)
            ImGui::SetNextItemOpen(true);
        if (ui::section_header(category.c_str(), int(count), !rail.empty()))
        {
            // Map-harvested variants sit in a collapsed fold so the category shows its real types first.
            std::vector<const qp::Preset *> own, harvested;
            for (auto *p : shown)
                if (p->category == category)
                    (p->source == "harvest" && !searching ? harvested : own).push_back(p);
            if (own.empty())
            {
                own.swap(harvested);
            }
            tile_grid(s, own, device);
            if (!harvested.empty() && ui::section_header("From maps", int(harvested.size()), false))
                tile_grid(s, harvested, device);
        }
        ImGui::PopID();
    }
    for (auto &n : notes)
        ImGui::TextDisabled("%s", n.c_str());
    // Saving, harvesting and files stay out of the way until asked for.
    if (!searching && (!shown.empty() || !s.editor.selection().empty()) &&
        ui::section_header("Manage presets", -1, false))
    {
        const float half = (ImGui::GetContentRegionAvail().x - m.space_xs) * .5f;
        ImGui::BeginDisabled(s.editor.selection().empty());
        if (studio_button("qp-save-btn", "Save selection", SI::Save, SS::Tool, false, half,
                          "Save the selected objects as a preset"))
        {
            r.save_source = {};
            snprintf(r.save_name, sizeof r.save_name, "%s", s.editor.selection().empty() ? "" : "New preset");
            ImGui::OpenPopup("qp-save");
        }
        ImGui::EndDisabled();
        ImGui::SameLine(0, m.space_xs);
        harvest_poll(s);
        ImGui::BeginDisabled(rt().harvest.valid());
        if (studio_button("qp-harvest", "Harvest open map", SI::Light, SS::Tool, false, half,
                          "Add the most common light, spawn and NPC setups of the open map"))
            harvest_open_map(s);
        ImGui::EndDisabled();
        const float third = (ImGui::GetContentRegionAvail().x - 2 * m.space_xs) / 3;
        if (studio_button("qp-import", "Import", SI::Open, SS::Tool, false, third))
        {
            auto path = map_layout::pick_file(false, "");
            std::size_t count = 0;
            std::string error;
            if (!path.empty())
            {
                if (qp::import_file(path, qp::directory(), count, error))
                {
                    invalidate();
                    s.status = "Imported " + std::to_string(count) + " presets";
                }
                else
                    s.status = error;
            }
        }
        ImGui::SameLine(0, m.space_xs);
        if (studio_button("qp-export", "Export", SI::Save, SS::Tool, false, third, "Export the presets shown here"))
        {
            std::vector<qp::Preset> list;
            for (auto *p : shown)
                list.push_back(*p);
            auto path = map_layout::pick_file(true, "entity_presets");
            std::string error;
            if (!path.empty())
                s.status =
                    qp::export_file(list, path, error) ? "Exported " + std::to_string(list.size()) + " presets" : error;
        }
        ImGui::SameLine(0, m.space_xs);
        if (studio_button("qp-reload", "Reload", SI::Redo, SS::Tool, false, third))
            invalidate();
    }
    return !shown.empty();
}
}

namespace quick_lighting
{
bool has(const Entity &e, std::string_view k)
{
    for (auto &[a, b] : e.properties)
        if (iequal(a, k))
            return true;
    return false;
}
bool declared(std::string_view cls, std::string_view key)
{
    if (auto *c = rb_find_entity_s3(cls))
        for (auto &f : c->fields)
            if (f.is_key() && iequal(f.name, key))
                return true;
    return false;
}
// Keys per role in the order the light readers consult them (environment_lights::read,
// CDynamicLight datamap). Writes go to every present key, else the first the class declares, else the first.
constexpr std::string_view range_keys[] = {"_zero_percent_distance", "_distance", "distance"};
constexpr std::string_view colour_keys[] = {"_light", "rendercolor"};
bool is_light(const Entity &e)
{
    const auto cls = e.property("classname");
    if (rb_class_is_s3("local_light", cls) || rb_class_is_s3("sun_light", cls))
        return true; // also before any key is set
    for (auto k : colour_keys)
        if (k == "_light" && (has(e, k) || has(e, "_lightHDR")))
            return true;
    for (auto k : range_keys)
        if (declared(cls, k))
            return true;
    return declared(cls, "_cone");
}
std::vector<std::string> targets(const Entity &e, std::span<const std::string_view> keys)
{
    std::vector<std::string> out;
    for (auto k : keys)
        if (has(e, k))
            out.emplace_back(k);
    if (out.empty())
        for (auto k : keys)
            if (declared(e.property("classname"), k))
            {
                out.emplace_back(k);
                break;
            }
    if (out.empty())
        out.emplace_back(keys.front());
    return out;
}
std::vector<double> numbers(const std::string &text)
{
    std::vector<double> v;
    std::istringstream s(text);
    s.imbue(std::locale::classic());
    double d;
    while (s >> d)
        v.push_back(d);
    return v;
}
std::string join(std::span<const double> v)
{
    std::string out;
    for (double d : v)
    {
        if (!out.empty())
            out += ' ';
        char b[32];
        auto r = std::to_chars(b, b + sizeof b, std::abs(d - std::round(d)) < 1e-6 ? std::round(d) : d);
        out.append(b, r.ptr);
    }
    return out;
}
std::string colour_key(const Entity &e)
{
    return targets(e, colour_keys).front();
}
// Colour + brightness: _light "R G B brightness"; rendercolor "R G B" with a separate brightness key.
std::array<double, 4> colour(const Entity &e)
{
    auto v = numbers(e.property(colour_key(e)));
    std::array<double, 4> c{255, 255, 255, 0};
    for (std::size_t i = 0; i < std::min<std::size_t>(v.size(), 4); ++i)
        c[i] = v[i];
    if (v.size() < 4)
    {
        auto b = numbers(e.property("brightness"));
        if (!b.empty())
            c[3] = b[0];
    }
    return c;
}
void set_colour(State &s, const Entity &e, std::array<double, 4> c)
{
    const auto key = colour_key(e);
    if (key == "_light")
        s.editor.set_entity_property(e.id, key, join(c));
    else
    {
        s.editor.set_entity_property(e.id, key, join(std::span(c.data(), 3)));
        s.editor.set_entity_property(e.id, "brightness", join(std::span(c.data() + 3, 1)));
    }
}
double scalar(const Entity &e, std::span<const std::string_view> keys, double fallback)
{
    for (auto &k : targets(e, keys))
    {
        auto v = numbers(e.property(k));
        if (!v.empty())
            return v[0];
    }
    return fallback;
}
void set_scalar(State &s, const Entity &e, std::span<const std::string_view> keys, double v)
{
    for (auto &k : targets(e, keys))
        s.editor.set_entity_property(e.id, k, join(std::span(&v, 1)));
}
// One undo step per drag: open on activation, close on release.
void track(State &s, bool edited)
{
    auto &r = rt();
    if (edited && !r.transaction)
    {
        s.editor.begin_transaction();
        r.transaction = true;
    }
    if (r.transaction && ImGui::IsItemDeactivated())
    {
        s.editor.end_transaction();
        r.transaction = false;
    }
    if (edited)
        changed(s);
}
void selected_lights(State &s)
{
    if (rt().transaction && !ImGui::IsAnyItemActive())
    {
        s.editor.end_transaction();
        rt().transaction = false;
    }
    std::vector<const Entity *> lights;
    for (auto id : s.editor.selection()) // indexed lookup: no document scan per selected object each frame
        if (const auto *e = find_entity(s, id); e && is_light(*e))
            lights.push_back(e);
    if (lights.empty())
    {
        ImGui::TextDisabled("Select a light to edit it.");
        return;
    }
    const auto &first = *lights.front();
    if (lights.size() > 1)
        ImGui::Text("%zu lights selected", lights.size());
    auto c = colour(first);
    std::array<float, 3> rgb{float(c[0] / 255), float(c[1] / 255), float(c[2] / 255)};
    panel_ui::label("Colour");
    bool edited = blend_paint::colour_field(s, "light-" + std::to_string(first.id), rgb, [&s] {
        std::vector<MapColour> found;
        for (const auto &e : s.editor.document().entities)
            if (is_light(e))
            {
                const auto own = colour(e);
                found.push_back({e.origin(), {float(own[0] / 255), float(own[1] / 255), float(own[2] / 255)}});
            }
        return found;
    });
    if (edited)
        for (auto *e : lights)
        {
            auto own = colour(*e);
            own[0] = std::round(rgb[0] * 255);
            own[1] = std::round(rgb[1] * 255);
            own[2] = std::round(rgb[2] * 255);
            set_colour(s, *e, own);
        }
    track(s, edited);
    auto &r = rt();
    const std::array<int, 3> now{int(c[0]), int(c[1]), int(c[2])};
    if (now != r.kelvin_rgb && !ImGui::IsAnyItemActive())
    {
        r.kelvin_rgb = now;
        r.kelvin = float(qp::srgb_to_kelvin({c[0] / 255, c[1] / 255, c[2] / 255}));
    }
    panel_ui::label("Temperature (K)");
    edited = ImGui::SliderFloat("##ql-kelvin", &r.kelvin, 1000, 40000, "%.0f K", ImGuiSliderFlags_Logarithmic);
    if (edited)
    {
        auto k = qp::kelvin_to_srgb(r.kelvin);
        for (auto *e : lights)
        {
            auto own = colour(*e);
            for (int i = 0; i < 3; ++i)
                own[i] = std::round(std::clamp(k[i], 0., 1.) * 255);
            set_colour(s, *e, own);
        }
        r.kelvin_rgb = {-1, -1, -1};
    }
    track(s, edited);
    float brightness = float(c[3]);
    panel_ui::label("Brightness");
    edited = ImGui::DragFloat("##ql-bright", &brightness, std::max(.05f, brightness * .01f), 0, 1e6f, "%.2f");
    if (edited)
        for (auto *e : lights)
        {
            auto own = colour(*e);
            own[3] = std::max(0.f, brightness);
            set_colour(s, *e, own);
        }
    track(s, edited);
    if (rb_class_is_s3("sun_light", first.property("classname")) || has(first, "_ambient"))
    {
        auto a = numbers(first.property("_ambient"));
        a.resize(4, a.size() >= 3 ? 0 : 255);
        std::array<float, 3> amb{float(a[0] / 255), float(a[1] / 255), float(a[2] / 255)};
        float amount = float(a[3]);
        panel_ui::label("Ambient colour");
        edited = blend_paint::colour_field(
            s, "ambient-" + std::to_string(first.id), amb,
            [&s] {
                std::vector<MapColour> found;
                for (const auto &e : s.editor.document().entities)
                    if (const auto own = numbers(e.property("_ambient")); own.size() >= 3)
                        found.push_back({e.origin(), {float(own[0] / 255), float(own[1] / 255), float(own[2] / 255)}});
                return found;
            },
            "Ambient colour");
        panel_ui::label("Ambient brightness");
        edited |= ImGui::DragFloat("##ql-amb-b", &amount, 1, 0, 1e6f, "%.1f");
        if (edited)
        {
            std::array<double, 4> out{std::round(amb[0] * 255), std::round(amb[1] * 255), std::round(amb[2] * 255),
                                      std::max(0.f, amount)};
            for (auto *e : lights)
                s.editor.set_entity_property(e->id, "_ambient", join(out));
        }
        track(s, edited);
        auto ang = numbers(first.property("angles"));
        ang.resize(3, 0);
        float sun[2] = {float(ang[0]), float(ang[1])};
        panel_ui::label("Sun pitch and yaw");
        edited = ImGui::DragFloat2("##ql-sun", sun, .25f, -360, 360, "%.1f");
        if (edited)
            for (auto *e : lights)
            {
                auto own = numbers(e->property("angles"));
                own.resize(3, 0);
                own[0] = sun[0];
                own[1] = sun[1];
                s.editor.set_entity_property(e->id, "angles", join(own));
            }
        track(s, edited);
        return;
    }
    float range = float(scalar(first, range_keys, 0));
    panel_ui::label("Range");
    edited = ImGui::DragFloat("##ql-range", &range, std::max(1.f, range * .01f), 0, 1e6f, "%.0f");
    if (edited)
        for (auto *e : lights)
            set_scalar(s, *e, range_keys, std::max(0.f, range));
    track(s, edited);
    if (has(first, "_fifty_percent_distance") || has(first, "_half_bright_fraction") ||
        declared(first.property("classname"), "_fifty_percent_distance"))
    {
        constexpr std::string_view half_keys[] = {"_fifty_percent_distance"};
        float half = float(scalar(first, half_keys,
                                  scalar(first, std::array<std::string_view, 1>{"_half_bright_fraction"}, .5) * range));
        panel_ui::label("Half brightness distance");
        edited = ImGui::DragFloat("##ql-half", &half, std::max(1.f, half * .01f), 0, std::max(range, 1.f), "%.0f");
        if (edited)
            for (auto *e : lights)
                set_scalar(s, *e, half_keys, std::clamp(half, 0.f, std::max(range, 0.f)));
        track(s, edited);
    }
    auto toggle = [&](const char *label, std::string_view key) {
        bool on =
            !numbers(first.property(std::string(key))).empty() && numbers(first.property(std::string(key)))[0] > 0;
        const bool hit = ImGui::Checkbox(label, &on);
        if (hit)
        {
            s.editor.begin_transaction();
            for (auto *e : lights)
                s.editor.set_entity_property(e->id, std::string(key), on ? "1" : "0");
            s.editor.end_transaction();
            changed(s);
        }
    };
    if (has(first, "_pbr_falloff"))
        toggle("Physical falloff", "_pbr_falloff");
    if (has(first, "_cone") || declared(first.property("classname"), "_cone") ||
        rb_class_is_s3("spot_light", first.property("classname")))
    {
        constexpr std::string_view outer_keys[] = {"_cone"}, inner_keys[] = {"_inner_cone"};
        float cone[2] = {float(scalar(first, inner_keys, 15)), float(scalar(first, outer_keys, 20))};
        panel_ui::label("Inner and outer cone");
        edited = ImGui::DragFloat2("##ql-cone", cone, .25f, 0, 90, "%.1f deg");
        if (edited)
        {
            cone[1] = std::clamp(cone[1], .1f, 90.f);
            cone[0] = std::clamp(cone[0], 0.f, cone[1]);
            for (auto *e : lights)
            {
                set_scalar(s, *e, inner_keys, cone[0]);
                set_scalar(s, *e, outer_keys, cone[1]);
            }
        }
        track(s, edited);
    }
    toggle("Cast shadows", "shadow");
    if (has(first, "realtime"))
        toggle("Realtime", "realtime");
    if (has(first, "realtime_shadows"))
        toggle("Realtime shadows", "realtime_shadows");
}
void scene_lights(State &s)
{
    auto &r = rt();
    const auto &doc = s.editor.document();
    if (r.lights_revision != s.editor.revision())
    {
        r.lights_revision = s.editor.revision();
        r.lights.clear();
        for (auto &e : doc.entities)
            if (is_light(e))
                r.lights.push_back(e.id);
    }
    ui::search_field("##ql-filter", r.light_filter, sizeof r.light_filter, "Filter lights");
    std::vector<const Entity *> shown;
    {
        // The shared revision-keyed entity index; no per-frame map of every document entity.
        for (auto id : r.lights)
            if (const auto *e = find_entity(s, id))
            {
                if (*r.light_filter)
                {
                    auto hit = [&](const char *key) {
                        auto v = e->property(key);
                        return ImStristr(v.c_str(), nullptr, r.light_filter, nullptr) != nullptr;
                    };
                    if (!hit("classname") && !hit("targetname") && !hit("script_name"))
                        continue;
                }
                shown.push_back(e);
            }
    }
    std::size_t hidden = 0;
    for (auto id : r.lights)
        hidden += s.hidden_objects.contains(id);
    ImGui::Text("%zu lights, %zu hidden", shown.size(), hidden);
    if (hidden)
    {
        ImGui::SameLine();
        if (ImGui::SmallButton("Show all"))
        {
            for (auto id : r.lights)
                s.hidden_objects.erase(id);
            changed(s);
        }
    }
    const float row = ImGui::GetFrameHeightWithSpacing();
    // Rows draw in the pane's own window (no scrolling child): the pane keeps 1 scrollbar and the clipper skips rows
    // outside its visible rect.
    ImGuiListClipper clip;
    clip.Begin(int(shown.size()));
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            auto &e = *shown[i];
            ImGui::PushID(int(e.id));
            bool visible = !s.hidden_objects.contains(e.id);
            if (ImGui::Checkbox("##vis", &visible))
            {
                if (visible)
                    s.hidden_objects.erase(e.id);
                else
                    s.hidden_objects.insert(e.id);
                changed(s);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Show or hide");
            ImGui::SameLine();
            if (ImGui::SmallButton("Solo"))
            {
                for (auto id : r.lights)
                    if (id != e.id)
                        s.hidden_objects.insert(id);
                s.hidden_objects.erase(e.id);
                changed(s);
            }
            ImGui::SameLine();
            auto c = colour(e);
            ImGui::ColorButton("##sw", {float(c[0] / 255), float(c[1] / 255), float(c[2] / 255), 1},
                               ImGuiColorEditFlags_NoTooltip, {row * .7f, row * .7f});
            ImGui::SameLine();
            auto name = e.property("targetname");
            if (name.empty())
                name = e.property("script_name");
            const auto label = e.property("classname") + (name.empty() ? "" : "  " + name) + "##row";
            const bool chosen =
                std::find(s.editor.selection().begin(), s.editor.selection().end(), e.id) != s.editor.selection().end();
            if (ImGui::Selectable(label.c_str(), chosen))
            {
                if (shortcut_held("select.range"))
                {
                    std::vector<ObjectId> rows;
                    for (const auto *light : shown)
                        rows.push_back(light->id);
                    select_list_range(s, rows, e.id, shortcut_held("select.toggle"));
                }
                else
                    s.editor.select(e.id, shortcut_held("select.toggle"));
                const double reach = std::max(64., scalar(e, range_keys, 256) * .5);
                const Vec3 o = e.origin(), span{reach, reach, reach};
                frame_bounds(s, o - span, o + span);
            }
            ImGui::PopID();
        }
}
void draw(State &s)
{
    if (panel_ui::section("Selected lights", panel_ui::view))
        selected_lights(s);
    if (panel_ui::section("Scene lights", panel_ui::view, false))
        scene_lights(s);
}
}

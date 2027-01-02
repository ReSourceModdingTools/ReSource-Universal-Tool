// ReBuild Build tools on the shared tool kit: NavMesh (generate, viewport preview) and
// Build (map or game mod). Hull sizes, ranges and defaults come from the navigation,
// compiler and lighting option types; the jobs live in map_compile_panel.cpp.
// map_editor_tool_kit.inl: included once, earlier // map_editor_right.inl
namespace build_tools
{
std::string readable(std::string_view name)
{
    std::string out(name);
    for (auto &c : out)
        if (c == '_')
            c = ' ';
    if (!out.empty())
        out[0] = char(std::toupper(static_cast<unsigned char>(out[0])));
    return out;
}
// Viewport preview choice, kept with the panel.
struct NavView
{
    bool show = true;
    bool cells = false;
    int hull = 0;
};
NavView &nav_view()
{
    static NavView v;
    return v;
}
// Big full-width action button.
bool big_button(const char *label, kit::Icon icon, bool enabled = true)
{
    return kit::primary_button(label, icon, {-FLT_MIN, ImGui::GetFrameHeight() * 1.6f}, enabled);
}
// Progress bar; below 0 shows a moving bar while the length is unknown.
void progress(float fraction)
{
    if (fraction >= 0)
        kit::progress_bar(fraction);
    else
        ImGui::ProgressBar(-float(ImGui::GetTime()), {-FLT_MIN, ImGui::GetTextLineHeight() * .4f}, "");
}
// Running job: step and what it does, the bar of that step, and the stage the job reported.
void job_progress(int step, int steps, const std::string &message, float fraction, const std::string &stage)
{
    if (steps > 1)
        ImGui::TextWrapped("Step %d of %d  %s", step, steps, message.c_str());
    else
        ImGui::TextWrapped("%s", message.c_str());
    progress(fraction);
    if (!stage.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", stage.c_str());
        ImGui::PopStyleColor();
    }
}
// Result line: coloured dot plus 1 line.
void result_line(bool ok, const std::string &text)
{
    kit::status_dot(ok ? kit::Tone::Ok : kit::Tone::Err);
    ImGui::SameLine();
    ImGui::TextWrapped("%s", text.c_str());
}

// NPC size cards. Which NPCs walk on a hull's NavMesh comes from the installed game: each NPC's HullType in its AI
// settings and the NavMesh that hull uses in the engine hull table (rsr::map::npc_game_data). A card shows the hull
// outline and the model of the NPC most of its settings use, every card at 1 common scale, the hull's width and
// height in units and the NPCs using it. Clicking toggles the hull.
struct HullNpcs
{
    std::vector<std::string> names;  // readable, game order
    std::vector<std::string> models; // most used first
};
// Models, best representative first: the NPCs whose own engine hull (HullType in the game's hull table) is closest in
// size to this NavMesh hull (a NavMesh is shared by NPCs of other hulls, e.g. a flying vehicle walks the titan mesh),
// then the most used; models an installed package holds before ones the install does not ship.
HullNpcs hull_npcs(const map::NpcGameData &data, const map::NavHullSpec &spec)
{
    HullNpcs out;
    struct Use
    {
        std::string model;
        int count = 0;
        double misfit = INFINITY;
    };
    std::vector<Use> uses;
    for (const auto &s : data.settings)
    {
        if (s.nav_hull != int(spec.hull))
            continue;
        auto name = readable(map::npc_class_word(data, s.classname.empty() ? s.name : s.classname));
        if (std::find(out.names.begin(), out.names.end(), name) == out.names.end())
            out.names.push_back(std::move(name));
        if (s.model.empty())
            continue;
        double misfit = INFINITY;
        for (const auto &h : data.hulls)
            if (h.name == s.hull)
                misfit = std::abs(double(h.radius) - spec.radius) + std::abs(double(h.height) - spec.height);
        const auto it = std::find_if(uses.begin(), uses.end(), [&](const Use &u) { return u.model == s.model; });
        if (it == uses.end())
            uses.push_back({s.model, 1, misfit});
        else
            ++it->count, it->misfit = std::min(it->misfit, misfit);
    }
    const auto index = rsr::installed_asset_index();
    auto held = [&](const Use &u) { return !index || !index->find_name(u.model).candidates.empty(); };
    std::stable_sort(uses.begin(), uses.end(), [&](const Use &a, const Use &b) {
        if (held(a) != held(b))
            return held(a);
        if (a.misfit != b.misfit)
            return a.misfit < b.misfit;
        return a.count > b.count;
    });
    for (auto &u : uses)
        out.models.push_back(std::move(u.model));
    return out;
}
// Runs a file or folder picker. Why it could not open is kept here and shown under the Build tabs.
std::string picker_problem;
template <class Pick> void run_picker(Pick pick)
{
    picker_problem.clear();
    try
    {
        pick();
    }
    catch (const std::exception &e)
    {
        picker_problem = std::string("The file window could not be used: ") + e.what();
    }
}
void hull_tiles(MapBuildSettings &set, ID3D11Device *device)
{
    const auto specs = map::map_navmesh_hull_specs();
    const auto data = map::npc_game_data();
    const auto index = rsr::installed_asset_index();
    static std::shared_ptr<const map::NpcGameData> seen;
    static std::shared_ptr<const rsr::AssetLocator> seen_index;
    static std::vector<HullNpcs> npcs;
    if (data != seen || index != seen_index || npcs.size() != specs.size())
    {
        seen = data;
        seen_index = index;
        npcs.assign(specs.size(), {});
        if (data)
            for (std::size_t i = 0; i < specs.size(); ++i)
                npcs[i] = hull_npcs(*data, specs[i]);
    }
    // Each card's model: the first of its models the shared preview path provides (the loaded catalog, else the
    // installed package that holds it; tk::model_for_preview), else the first still loading.
    std::vector<std::string> models(specs.size());
    std::vector<std::shared_ptr<const ModelPreview>> previews(specs.size());
    if (map_assets_catalog_ready())
        for (std::size_t i = 0; i < specs.size(); ++i)
            for (const auto &m : npcs[i].models)
            {
                if (models[i].empty())
                    models[i] = m;
                if ((previews[i] = tk::model_for_preview(m, map::npc_asset_package)))
                {
                    models[i] = m;
                    break;
                }
                if (tk::model_for_preview_problem(m, map::npc_asset_package).empty())
                    break; // still loading: wait for it rather than showing a lesser candidate
            }
    // 1 front elevation for every card at 1 common scale: a square of `extent` units covering the largest hull and every
    // drawn model's own size (true scale, nothing clipped), shown on the tile's inner square; the hull boxes use the
    // same units per pixel.
    float tallest = 1, widest = 1;
    for (const auto &h : specs)
    {
        tallest = std::max(tallest, h.height);
        widest = std::max(widest, h.radius * 2);
    }
    for (const auto &p : previews)
        if (p)
        {
            // The elevation stands the model's lowest point on the floor and centres its bounds, seen along +X.
            tallest = std::max(tallest, p->bounds_max[2] - p->bounds_min[2]);
            widest = std::max(widest, p->bounds_max[1] - p->bounds_min[1]);
        }
    const auto &style = ImGui::GetStyle();
    const float edge = tk::tile_edge(), pad = style.FramePadding.x, inner = edge - 2 * pad;
    const double extent = std::max(tallest, widest);
    const float scale = inner / float(extent);
    const auto &ground = map::model_thumbnail_background;
    const ImU32 tile_fill = ImGui::ColorConvertFloat4ToU32({ground[0], ground[1], ground[2], 1});
    const std::uint32_t large = 1u << unsigned(map::NavHull::Large);
    const ImU32 accent = kit::tone_color(kit::Tone::Accent), ink = ImGui::GetColorU32(ImGuiCol_Text);
    auto *draw = ImGui::GetWindowDrawList();
    for (std::size_t i = 0; i < specs.size(); ++i)
    {
        const auto &h = specs[i];
        const auto &who = npcs[i];
        const std::uint32_t bit = 1u << unsigned(h.hull);
        const bool on = (set.nav_hulls & bit) != 0;
        const bool locked = set.ai_graph && bit == large;
        ImGui::PushID(int(i));
        const std::string &model = models[i];
        const auto &preview = previews[i];
        ID3D11ShaderResourceView *thumb =
            device && preview ? map::map_model_thumbnail(device, preview, map_assets_catalog_revision(),
                                                         std::uint64_t(ImGui::GetFrameCount()),
                                                         map::ModelThumbnailPose::reference, {}, {}, extent,
                                                         tk::thumbnail_pixels(inner))
                                    .image
                              : nullptr;
        std::string why;
        if (!data)
            why = "Reading the game's NPC settings";
        else if (who.names.empty())
            why = data->error.empty() ? "No NPC in the game's settings uses this size" : data->error;
        else if (who.models.empty())
            why = "The game's settings name no model for these NPCs";
        else if (!preview)
        {
            why = tk::model_for_preview_problem(model, map::npc_asset_package);
        }
        std::string names;
        for (const auto &n : who.names)
            names += (names.empty() ? "" : ", ") + n;

        // Text first (wrapped to the panel), then the card behind it sized to fit.
        const ImVec2 lo = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        draw->ChannelsSplit(2);
        draw->ChannelsSetCurrent(1);
        ImGui::BeginGroup();
        ImGui::Dummy({edge, edge});
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextUnformatted(readable(h.name).c_str());
        ImGui::TextDisabled("Width %.0f, height %.0f", h.radius * 2, h.height);
        ImGui::PushTextWrapPos(0);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetColorU32(ImGuiCol_TextDisabled));
        if (!names.empty())
            ImGui::TextWrapped("%s", names.c_str());
        if (locked)
            ImGui::TextWrapped("Needed by the AI node graph");
        if (!thumb && !why.empty())
            ImGui::TextWrapped("%s", why.c_str());
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
        ImGui::EndGroup();
        const ImVec2 hi = {lo.x + width, std::max(ImGui::GetItemRectMax().y + pad, lo.y + edge)};
        draw->ChannelsSetCurrent(0);
        ImGui::SetCursorScreenPos(lo);
        if (ImGui::InvisibleButton("hull", {hi.x - lo.x, hi.y - lo.y}) && !locked)
            set.nav_hulls ^= bit;
        const bool hovered = ImGui::IsItemHovered();
        draw->AddRectFilled(lo, hi, on ? kit::with_alpha(accent, .14f) : ImGui::GetColorU32(ImGuiCol_FrameBg),
                            style.FrameRounding);
        // Model and hull box in the same front elevation and scale, standing on 1 floor line, inside the tile only.
        const ImVec2 box_hi = {lo.x + edge, lo.y + edge};
        const float cx = lo.x + edge * .5f, base = box_hi.y - pad;
        const float w = h.radius * 2 * scale, ht = h.height * scale;
        draw->AddRectFilled(lo, {box_hi.x, hi.y}, tile_fill, style.FrameRounding, ImDrawFlags_RoundCornersLeft);
        draw->AddRect(lo, hi, on ? accent : kit::with_alpha(ink, hovered ? .45f : .2f), style.FrameRounding, 0,
                      on ? 2.f : 1.f);
        draw->PushClipRect({lo.x + pad, lo.y + pad}, {box_hi.x - pad, base + 1}, true);
        if (thumb)
            draw->AddImage(ImTextureRef(reinterpret_cast<ImTextureID>(thumb)), {cx - inner * .5f, base - inner},
                           {cx + inner * .5f, base}, {0, 0}, {1, 1},
                           on ? IM_COL32_WHITE : kit::with_alpha(IM_COL32_WHITE, .45f));
        // A size no NPC of the game uses shows its hull as a faint outline only: deliberately empty, not a missing model.
        const bool unused = data && who.names.empty();
        // No model of this size can be shown from the installed game (not merely still loading): a drawn figure filling
        // the hull stands in, needing no game files.
        if (!thumb && !unused && !why.empty())
        {
            const ImU32 figure = kit::with_alpha(ink, on ? .45f : .25f);
            const float head = std::min(w * .22f, ht * .11f), top = base - ht;
            draw->AddCircleFilled({cx, top + head * 1.3f}, head, figure);
            draw->AddRectFilled({cx - w * .3f, top + head * 2.6f}, {cx + w * .3f, base - ht * .4f}, figure, head * .5f);
            for (const float side : {-1.f, 1.f})
                draw->AddRectFilled({cx + side * w * .07f, base - ht * .4f}, {cx + side * w * .27f, base}, figure);
        }
        draw->AddRect({cx - w * .5f, base - ht}, {cx + w * .5f, base},
                      unused ? kit::with_alpha(ink, .2f) : on ? accent : kit::with_alpha(ink, .35f), 0, 0,
                      on && !unused ? 1.5f : 1.f);
        draw->AddLine({lo.x + pad, base}, {box_hi.x - pad, base}, kit::with_alpha(ink, on ? .4f : .2f));
        draw->PopClipRect();
        draw->ChannelsMerge();
        ImGui::PopID();
    }
}

void navmesh_panel(State &s, ID3D11Device *device = nullptr)
{
    auto &set = map_build_settings();
    const auto preview = map_navmesh_preview();
    auto &view = nav_view();
    tk::hint("Pick the NPC sizes, then generate to see where they can walk.");
    kit::section_title("NPC sizes");
    hull_tiles(set, device);
    ImGui::Spacing();
    if (preview.busy)
    {
        progress(preview.progress);
        if (kit::secondary_button("Cancel", kit::Icon::Stop, {-FLT_MIN, 0}))
            cancel_map_navmesh_preview();
    }
    else if (big_button("Generate", kit::Icon::Play, set.nav_hulls != 0))
    {
        start_map_navmesh_preview();
        set.navmesh = true;
    }
    tk::tip(set.nav_hulls ? "Work out the walkable area of the open map" : "Pick at least 1 NPC size");
    if (!preview.busy && preview.has_result)
    {
        if (!preview.succeeded)
            result_line(false, preview.message);
        else if (preview.hulls)
        {
            std::size_t areas = 0;
            for (const auto &h : *preview.hulls)
                areas = std::max(areas, h.islands);
            const bool current = preview.source_revision == s.editor.revision();
            result_line(current, current ? (areas > 1 ? std::to_string(areas) + " separate walkable areas"
                                                      : "1 connected walkable area")
                                         : std::string("Map changed, generate again"));
            tk::tip("NPCs cannot walk between separate areas without a jump or ladder");
        }
    }
    if (preview.succeeded && preview.hulls && !preview.hulls->empty())
    {
        kit::section_title("In the viewport");
        tk::toggle("Show in viewport", view.show, "Draw the walkable area over the map");
        tk::toggle("Battle locations", view.cells, "Draw the points NPCs with location scoring can fight from");
        view.hull = std::clamp(view.hull, 0, int(preview.hulls->size()) - 1);
        if (preview.hulls->size() > 1)
        {
            kit::prop_label("Size shown");
            const auto current = readable((*preview.hulls)[std::size_t(view.hull)].spec.name);
            if (ImGui::BeginCombo("##shown", current.c_str()))
            {
                for (std::size_t i = 0; i < preview.hulls->size(); ++i)
                {
                    const auto name = readable((*preview.hulls)[i].spec.name);
                    if (ImGui::Selectable(name.c_str(), int(i) == view.hull))
                        view.hull = int(i);
                }
                ImGui::EndCombo();
            }
            tk::tip("Which NPC size the viewport shows");
        }
    }
    kit::section_title("In the map");
    ImGui::BeginDisabled(set.ai_graph);
    tk::toggle("Include in build", set.navmesh,
               set.ai_graph ? "The AI node graph needs it" : "Build the NavMesh with the map");
    ImGui::EndDisabled();
    ImGui::PushID("navmesh");
    const bool more = kit::section_header("More settings", -1, false);
    ImGui::PopID();
    if (more)
    {
        double slope = set.nav_slope;
        if (tk::value("Max slope", "##slope", slope, .5, 0, 89.9, "%.1f deg", "Steepest ground NPCs can walk on"))
            set.nav_slope = float(slope);
        std::uint32_t memory = std::uint32_t(set.nav_memory_mib);
        if (tk::count("Memory", "##memory", memory, 4, std::uint32_t(map::navmesh_min_memory >> 20),
                      std::uint32_t(map::navmesh_max_memory >> 20), "Most memory generating may use, in MiB"))
            set.nav_memory_mib = int(memory);
        tk::toggle("Use GPU", set.nav_gpu, "Work out slopes on the graphics card; without one the CPU does it");
        const std::uint32_t smallest = 1u << unsigned(map::NavHull::Small);
        ImGui::BeginDisabled(!(set.nav_hulls & smallest));
        tk::toggle("Find jumps", set.discover_jumps, "Find jumps, climbs and drops for the smallest NPC size");
        ImGui::EndDisabled();
        if (set.discover_jumps)
        {
            std::uint32_t jump = set.jump_type, drop = set.drop_type;
            char tip[64];
            std::snprintf(tip, sizeof tip, "0 picks it by size; %u is reserved", map::nav_reserved_traverse);
            if (tk::count("Jump type", "##jump", jump, .1f, 0, map::nav_traverse_types - 1, tip) &&
                jump != map::nav_reserved_traverse)
                set.jump_type = jump;
            if (tk::count("Drop type", "##drop", drop, .1f, 0, map::nav_traverse_types - 1, tip) &&
                drop != map::nav_reserved_traverse)
                set.drop_type = drop;
        }
    }
}

// Walkable-area overlay of the generated preview in the 3D viewport.
void navmesh_overlay(const State &s, ImDrawList *draw, ImVec2 origin, ImVec2 size)
{
    if (!nav_view().show)
        return;
    const auto preview = map_navmesh_preview();
    if (!preview.succeeded || !preview.hulls || preview.hulls->empty())
        return;
    const auto &hull = (*preview.hulls)[std::size_t(std::clamp(nav_view().hull, 0, int(preview.hulls->size()) - 1))];
    const auto &shape = hull.shape;
    const ImU32 base = kit::tone_color(kit::Tone::Ok), fill = kit::with_alpha(base, .22f),
                line = kit::with_alpha(base, .6f);
    std::vector<ImVec2> points;
    for (std::size_t p = 0; p + 1 < shape.offsets.size(); ++p)
    {
        points.clear();
        bool visible = true;
        for (auto v = shape.offsets[p]; v < shape.offsets[p + 1] && visible; ++v)
        {
            ImVec2 at;
            visible = project(s.camera, shape.vertices[v] + Vec3{0, 0, 2}, origin, size, at);
            points.push_back(at);
        }
        if (!visible || points.size() < 3)
            continue;
        draw->AddConvexPolyFilled(points.data(), int(points.size()), fill);
        draw->AddPolyline(points.data(), int(points.size()), line, ImDrawFlags_Closed, 1);
    }
    if (nav_view().cells)
        for (const auto &cell : hull.cells)
            if (ImVec2 at; project(s.camera, cell + Vec3{0, 0, 2}, origin, size, at))
                draw->AddRectFilled({at.x - 1, at.y - 1}, {at.x + 1, at.y + 1}, base);
}

// What the mod says about itself and carries; shown wherever a build makes a mod.
void mod_settings(const State &s, bool busy)
{
    if (!tk::advanced("modsettings", "Mod"))
        return;
    ImGui::BeginDisabled(busy);
    auto &mod = map_mod_package_settings();
    for (auto [label, id, value] : {std::tuple{"Name", "##modname", &mod.name},
                                    std::tuple{"Author", "##modauthor", &mod.author},
                                    std::tuple{"Description", "##moddescription", &mod.description}})
    {
        kit::prop_label(label);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputText(id, value);
    }
    kit::prop_label("Version");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##version", &mod.version);
    tk::tip("Version of the mod");
    kit::prop_label("Map files");
    {
        // Installing the plugin happens in another module or program, so the files are read again only on return.
        static std::string problem;
        static std::array<std::filesystem::path, 4> checked;
        static int drawn = -2;
        static bool away = false;
        const auto &live = map_live_test_settings();
        const bool same = checked[0] == s.path && checked[1] == map_build_settings().output &&
                          checked[2] == watched_game_folder() && checked[3] == live.mods_folder;
        const bool lost = ImGui::GetIO().AppFocusLost;
        if (drawn + 1 < ImGui::GetFrameCount() || lost != away || !same)
        {
            checked = {s.path, map_build_settings().output, watched_game_folder(), live.mods_folder};
            problem = map_mod_rpak_problem(map_build_parent(s.path));
        }
        drawn = ImGui::GetFrameCount(), away = lost;
        const char *labels[] = {"VPK", map::RpakOnlyMapsPlugin::label};
        const bool enabled[] = {true, problem.empty()};
        int store = mod.file_store == map::MapFileStore::rpak ? 1 : 0;
        if (kit::segmented("mapfiles", &store, labels, 2, nullptr, nullptr, 0, enabled))
            mod.file_store = store == 1 ? map::MapFileStore::rpak : map::MapFileStore::vpk;
        tk::tip("How the mod stores the files the game reads by name. VPK works in every game; RPAK-Only "
                "Maps needs the plugin of that name in the game");
        if (!problem.empty())
            tk::hint(problem.c_str());
    }
    tk::toggle("Pack map files", mod.archive_map,
               mod.file_store == map::MapFileStore::rpak ? "Put the map and its entities into the mod's RPAKs"
                                                         : "Put the map and its entities into the mod's VPKs");
    kit::prop_label("Extra packages");
    const auto count = std::to_string(mod.packages.size()) + "##packages";
    if (kit::secondary_button(count.c_str(), kit::Icon::Plus, {-FLT_MIN, 0}))
        run_picker([&] {
            auto picked = map_choose_paths(false, true, L"Choose extra game packages", L"Game packages",
                                           L"*.rpak;*.starpak");
            if (!picked.empty())
                mod.packages = std::move(picked);
        });
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
        mod.packages.clear();
    tk::tip("RPAK and STARPAK files to add to the mod. Right click to remove them");
    kit::prop_label("Particles in game");
    if (kit::secondary_button(mod.contract.empty()
                                  ? "None##contract"
                                  : (path_text(mod.contract.filename(), false) + "##contract").c_str(),
                              kit::Icon::File, {-FLT_MIN, 0}))
        run_picker([&] {
            auto picked =
                map_choose_paths(false, false, L"Choose a list of particle effects the game already loads", L"Particle list", L"*.json");
            if (!picked.empty())
                mod.contract = picked.front();
        });
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
        mod.contract.clear();
    tk::tip("A list (JSON) of particle effects the game already loads, so that the mod does not pack them again. "
            "Right click to remove it");
    ImGui::EndDisabled();
}
// Document surfaces (brush faces, water volumes, terrain layers) whose material the compiler's world lookup cannot
// resolve, by the same planner the build runs; shown before building so a saved document says what to change.
void draw_world_material_problems(State &s)
{
    update_material_names(s);
    static std::vector<std::string> checked, problems;
    if (checked != s.material_names)
    {
        checked = s.material_names;
        problems.clear();
        for (const auto &name : s.material_names)
        {
            WorldMaterialBindingPlan plan;
            std::string why;
            // Unassigned placeholders are drawn with the game's missing-material look, so they are named here.
            if (!name.empty() && world_material_placeholder(name))
                problems.push_back("Some surfaces have no material chosen yet (\"" + name +
                                   "\"). These surfaces still build and show the game's missing-material checkerboard.");
            // Tool surfaces need no game material and are not drawn in game (collision only).
            else if (!name.empty() && !world_material_editor_only(name) &&
                !plan_world_material_bindings(std::vector<std::string>{name}, plan, why))
                problems.push_back(why + ". These surfaces still build and show the game's missing-texture look.");
        }
    }
    if (problems.empty())
        return;
    // Advisory: these materials do not stop a build (only real format and memory limits do).
    ImGui::TextColored(ImVec4{1, .77f, .3f, 1}, "%s", "Check before building");
    for (const auto &problem : problems)
        ImGui::TextWrapped("%s", problem.c_str());
    ImGui::Separator();
}
// What a build bakes. The Build and Test tabs share these, and both build with the same settings.
void bake_options(MapBuildSettings &set)
{
    kit::prop_label("Lighting");
    {
        const char *labels[] = {"Unlit", "Baked"};
        int lit = set.bake_lighting ? 1 : 0;
        if (kit::segmented("lighting", &lit, labels, 2))
            set.bake_lighting = lit == 1;
        tk::tip("Baked: lightmaps, shadows, light probes and cubemaps, as in game maps. Unlit: faster test "
                "build; water, metal and glass get no reflections or sun highlights");
    }
    if (set.bake_lighting)
        tk::value("Light detail", "##luxel", set.luxel_size, .5, 4, 128, "%.0f units",
                  "Size of 1 lightmap pixel; smaller is sharper and slower");
    tk::toggle("Include NavMesh", set.navmesh, "Build where NPCs can walk; sizes are in the NavMesh tool");
    if (tk::toggle("AI node graph", set.ai_graph, "Bake the graph NPCs use to find cover") && set.ai_graph)
    {
        set.navmesh = true;
        set.nav_hulls |= 1u << unsigned(map::NavHull::Large);
    }
}
void bake_extras(MapBuildSettings &set)
{
    if (set.bake_lighting)
    {
        tk::value("Ambient", "##ambient", set.ambient, .005, 0, 1, "%.3f", "Light added everywhere, so that shadows are not black");
        kit::prop_label("Cubemaps");
        if (kit::secondary_button(set.cube_samples.empty()
                                      ? "None##cube"
                                      : (path_text(set.cube_samples.filename(), false) + "##cube").c_str(),
                                  kit::Icon::File, {-FLT_MIN, 0}))
            run_picker([&] {
                // The samples index the frames of their own cubemap texture; the game reads both or neither.
                const auto samples = map_choose_paths(false, false, L"Choose cubemap samples");
                if (samples.empty())
                    return;
                const auto texture = map_choose_paths(false, false, L"Choose the matching cubemaps.hdr.vtf");
                if (texture.empty())
                    return;
                set.cube_samples = samples.front();
                set.cube_vtf = texture.front();
            });
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
        {
            set.cube_samples.clear();
            set.cube_vtf.clear();
        }
        tk::tip("None captures every env_cubemap marker into the map. A chosen Season 3 samples file and its "
                "cubemaps.hdr.vtf replace the capture. Right click to go back to None");
    }
    tk::toggle("Pack used assets", set.isolate_assets,
               "Put the models and materials the map uses into its own package");
}
// Testing: build, install and start the game, with the game folder, program and launch options.
void test_tab(State &s)
{
    auto &live = map_live_test_settings();
    const auto test = map_live_test_status();
    const bool busy = test.busy || map_build_status().busy;
    ImGui::BeginDisabled(busy);
    // Full paths, so it is always visible where the game is and where the mod goes.
    auto folder_row = [](const char *label, const char *id, auto &&choose, const std::filesystem::path &used,
                         const wchar_t *title, const char *help) {
        kit::prop_label(label);
        const auto shown = used.empty() ? std::string("Choose") : path_text(used, false);
        if (kit::secondary_button((shown + id).c_str(), kit::Icon::Folder, {-FLT_MIN, 0}))
            run_picker([&] {
                auto picked = map_choose_paths(true, false, title);
                if (!picked.empty())
                    choose(picked.front());
            });
        tk::tip(used.empty() ? help : (path_text(used, false) + "\n" + help).c_str());
    };
    folder_row("Game", "##gameroot", [](const auto &folder) { universal_save_game_install(path_text(normalize_game_install(folder), false)); },
               map_live_game_folder(live), L"Choose the game folder",
               "The game chosen in RUT. Another folder counts for all of RUT");
    folder_row("Mods", "##modsfolder", [&](const auto &folder) { live.mods_folder = folder; }, map_live_mods_folder(live), L"Choose the mods folder",
               "The folder the mod is installed into");
    const auto mods = map_live_mods_folder(live);
    const auto &set = map_build_settings();
    const auto name = set.name.empty() ? map_build_default_name(s.path) : set.name;
    if (!mods.empty())
        ImGui::TextWrapped("Mod goes to %s", path_text(mods / (name + "_mod"), false).c_str());
    kit::prop_label("Program");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##executable", &live.executable);
    tk::tip("Game program started from the game folder");
    kit::prop_label("Launch options");
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##arguments", &live.launch_arguments);
    tk::tip("{map} is replaced by the map name");
    bake_options(map_build_settings());
    ImGui::EndDisabled();
    if (tk::advanced("testbake", "More build options"))
    {
        ImGui::BeginDisabled(busy);
        bake_extras(map_build_settings());
        ImGui::EndDisabled();
    }
    mod_settings(s, busy);
    ImGui::Spacing();
    draw_world_material_problems(s);
    if (test.busy)
        job_progress(test.step, test.steps, test.message, test.progress, test.stage);
    else
    {
        if (big_button("Test in game", kit::Icon::Play, !busy))
            start_map_live_test(s.path);
        tk::tip("Build the mod, install it into the game folder, then start the game on this map");
        if (test.has_result)
            result_line(test.succeeded, test.message);
    }
    draw_map_build_issues();
    if (tk::advanced("testdetails", "Details"))
        draw_map_build_log();
}

// Build: name, output folder, target and lighting, 1 Build button, result and a log.
void build_tab(State &s)
{
    auto &set = map_build_settings();
    const auto status = map_build_status();
    ImGui::BeginDisabled(status.busy);
    kit::prop_label("Map name");
    const auto fallback = map_build_default_name(s.path);
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##name", fallback.c_str(), &set.name);
    RSR_TUT_TARGET("rebuild.build.name");
    tk::tip("Name the game loads the map by; starts with mp_");
    kit::prop_label("Output");
    const auto folder = set.output.empty() ? s.path.parent_path() : set.output;
    const auto shown = folder.empty() ? std::string("Choose folder")
                                      : path_text(folder.filename().empty() ? folder : folder.filename(), false);
    if (kit::secondary_button((shown + "##output").c_str(), kit::Icon::Folder, {-FLT_MIN, 0}))
        run_picker([&] {
            auto picked = map_choose_paths(true, false, L"Choose where the map is saved");
            if (!picked.empty())
                set.output = picked.front();
        });
    RSR_TUT_TARGET("rebuild.build.output");
    tk::tip(folder.empty() ? "Choose where the map is saved" : path_text(folder, false).c_str());
    kit::prop_label("Target");
    {
        const char *labels[] = {"Map", "Game mod"};
        int target = set.make_mod ? 1 : 0;
        if (kit::segmented("target", &target, labels, 2))
            set.make_mod = target == 1;
        tk::tip("Map: the map files only. Game mod: also a mod ready to install.");
    }
    bake_options(set);
    ImGui::EndDisabled();
    ImGui::Spacing();
    draw_world_material_problems(s);
    if (status.busy)
    {
        job_progress(status.step, status.steps, status.message, status.progress, status.stage);
        ImGui::BeginDisabled(status.cancelling);
        if (kit::secondary_button(status.cancelling ? "Cancelling" : "Cancel", kit::Icon::Stop, {-FLT_MIN, 0}))
            cancel_map_compile();
        ImGui::EndDisabled();
        tk::tip(status.message.c_str());
    }
    else if (big_button(set.make_mod ? "Build mod" : "Build map", kit::Icon::Play))
        start_map_build(s.path);
    if (!status.busy && status.has_result)
    {
        result_line(status.succeeded, status.message);
        if (status.succeeded && !status.output.empty() && kit::link_button("Open folder", kit::Icon::Folder))
            open_map_build_output();
    }
    draw_map_build_issues();
    if (set.make_mod)
        mod_settings(s, map_build_status().busy);
    if (tk::advanced("builddetails", "Details"))
        draw_map_build_log();
    if (tk::advanced("build"))
    {
        ImGui::BeginDisabled(status.busy);
        const auto limit = std::min(map::map_worker_hard_limit, map::map_available_cpus());
        tk::count("CPU threads", "##workers", set.workers, .1f, 0, limit, "0 lets RUT pick for this computer");
        std::uint32_t scratch = std::uint32_t(set.scratch_mib);
        if (tk::count("Memory", "##scratch", scratch, 1, std::uint32_t(map::map_parallel_min_memory >> 20),
                      std::uint32_t(map::map_parallel_max_memory >> 20), "Most memory each build step may use, in MiB"))
            set.scratch_mib = int(scratch);
        bake_extras(set);
        if (map_build_preview_available())
            tk::toggle("GPU preview", set.gpu_preview, "Also make a quick GPU lighting preview");
        ImGui::EndDisabled();
    }
}

// The Build panel: building the map and testing it in game.
void build_panel(State &s)
{
    RSR_TUT_TARGET_WINDOW("rebuild.build.panel");
    static const char *const tabs[] = {"Build", "Test"};
    kit::segmented("buildpane", &pane_tab, tabs, 2);
    ImGui::Spacing();
    if (!picker_problem.empty())
        result_line(false, picker_problem);
    if (pane_tab == 1)
        test_tab(s);
    else
        build_tab(s);
}
}

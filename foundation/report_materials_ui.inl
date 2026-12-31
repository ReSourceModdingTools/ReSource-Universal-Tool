// RePort Materials lane: TF|2 material convert and batch (moved out of ReDesign).
// Merge 2026-12-19 split (research/merge-20261219/SPEC.md). Owner: P4 RePort materials. Included by universal_shader_ui.inl in a fixed order.
/* Everything the lane runs comes from the catalog group `materials` (actions `convert` and `batch`, located by id) and
   the shader worker (`shader-native describe|routes`). Convert options are drawn from the catalog fields, so every flag
   the backend exposes (normal-tangent profile, target, policy, fog, clip, albedo and any later replacement) appears
   without a list kept here. Staged sources live in s.prepared[ReportMaterialsPage]; jobs run on this page, so reports,
   prepared row states and the log stay with the lane. */
void material_designer_open_material(State &s, const std::string &materialJson); // P8 handoff (material JSON path)

struct ReportMaterialsLane
{
    struct Slot
    {
        int slot = 0;
        std::string role, dds;
    };
    int tab = 0, page = 0, bench = 0, shape = 0; // tab: 0 material, 1 batch, 2 the bench's conversions, 3 reports
    stage::Camera camera;
    bool pack = false;
    char filter[64]{};
    /* jobs of this lane: kinds in enqueue order, the one that left the queue last and whether it still runs */
    std::deque<std::string> pending;
    std::string runningKind;
    size_t queuedSeen = 0;
    bool mine = false;
    std::uint64_t reportSeen = 0;
    std::string lastError, lastKind;
    std::map<std::string, std::string> outputs;   // normalized output folder -> source
    std::map<std::string, std::string> manifests; // normalized source -> build.json
    /* Inspect source and supported conversions */
    std::string describeSource, describeRoute, describeMaterial;
    std::vector<std::string> describeTextures;
    J routes;
    /* batch request (resource-material-batch-v1) and its results (resource-material-batch-result-v1) */
    J batch, results;
    std::string requestPath, batchOutput, resultsFor;
    /* converted result shown in the preview */
    std::string manifest, loadedManifest, materialJson, resultError;
    std::uint64_t loadedStamp = 0;
    std::vector<Slot> slots;
    ReportMaterialsLane()
    {
        routes.SetArray();
        results.SetObject();
        batch.Parse(R"({"schema":"resource-material-batch-v1","materials":[]})");
    }
};
ReportMaterialsLane &report_materials_state()
{
    static ReportMaterialsLane l;
    return l;
}
std::string rml_key(const std::string &path)
{
    if (path.empty())
        return {};
    std::error_code ec;
    auto p = fs::absolute(path_utf8(path), ec);
    return lower(path_text((ec ? path_utf8(path) : p).lexically_normal(), false));
}
int rml_action(State &s, int tool, std::string_view id)
{
    const auto &actions = s.catalog["tools"][tool]["actions"];
    for (unsigned i = 0; i < actions.Size(); ++i)
        if (str(actions[i], "id") == id)
            return int(i);
    return -1;
}
/* Draw or read another action's catalog values without select_action's value carry-over. */
struct RmlActionScope
{
    State &s;
    int previous;
    RmlActionScope(State &state, int action) : s(state), previous(state.action)
    {
        s.action = action;
    }
    ~RmlActionScope()
    {
        s.action = previous;
    }
};
/* Asset names follow the material tools' rule: lower case [a-z][a-z0-9_]*; derived from the file stem. */
std::string rml_asset_name(const std::string &path)
{
    auto stem = lower(path_text(path_utf8(path).stem(), false));
    for (auto &c : stem)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            c = '_';
    if (!stem.empty() && (stem[0] < 'a' || stem[0] > 'z'))
        stem = "m_" + stem;
    return stem;
}
bool rml_valid_name(const std::string &n)
{
    if (n.empty() || n[0] < 'a' || n[0] > 'z')
        return false;
    return std::all_of(n.begin(), n.end(),
                       [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
}
/* Texture files (anything the texture decoders read) are replacements, not material sources. */
bool rml_texture_file(const std::string &path)
{
    return ui::thumbnail_file_supported(path_utf8(path));
}
std::string rml_tail(const std::string &text)
{
    size_t start = text.size() > 1600 ? text.find('\n', text.size() - 1600) : 0;
    auto out = text.substr(start == std::string::npos ? 0 : start);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' '))
        out.pop_back();
    return out;
}
std::string rml_missing_required(State &s)
{
    std::string missing;
    for (auto &f : s.catalog["tools"][s.tool]["actions"][s.action]["fields"].GetArray())
        if (flag(f, "required") && value(s, f).empty())
            missing += (missing.empty() ? "" : ", ") + str(f, "label");
    return missing;
}
void rml_enqueue(State &s, ReportMaterialsLane &l, const char *kind, std::vector<std::string> args)
{
    enqueue(s, std::move(args));
    l.pending.push_back(kind);
    ++l.queuedSeen;
}
/* Follows this lane's jobs through the shared queue: a job of this page leaving the queue is the one that runs. */
void rml_track(State &s, ReportMaterialsLane &l)
{
    const size_t queued = size_t(std::count_if(s.queue.begin(), s.queue.end(),
                                               [](const auto &j) { return j.page == ReportMaterialsPage && !j.cancelled; }));
    if (queued < l.queuedSeen)
    {
        for (size_t n = l.queuedSeen - queued; n-- && !l.pending.empty();)
        {
            l.runningKind = l.pending.front();
            l.pending.pop_front();
        }
        l.mine = s.running && s.current.page == ReportMaterialsPage;
    }
    l.queuedSeen = queued;
    if (!s.running)
    {
        l.mine = false;
        l.runningKind.clear();
    }
    if (!queued && !l.mine)
        l.pending.clear();
}
void rml_cancel(State &s, ReportMaterialsLane &l)
{
    cancel_jobs(s, ReportMaterialsPage);
    l.pending.clear();
    l.queuedSeen = 0;
}
void rml_load_results(State &s, ReportMaterialsLane &l, const std::string &output)
{
    l.resultsFor = output;
    l.results.SetObject();
    if (output.empty())
        return;
    const auto file = path_utf8(output) / "batch.json";
    std::error_code ec;
    if (!fs::is_regular_file(file, ec))
        return;
    l.results.Parse(read(file).c_str());
    if (l.results.HasParseError() || !l.results.IsObject() ||
        str(l.results, "schema") != "resource-material-batch-result-v1")
    {
        l.results.SetObject();
        return;
    }
    if (!l.results.HasMember("materials") || !l.results["materials"].IsArray())
        return;
    for (auto &r : l.results["materials"].GetArray())
    {
        const auto key = rml_key(str(r, "source"));
        const bool ok = str(r, "status") == "converted";
        if (ok && !str(r, "manifest").empty())
            l.manifests[key] = str(r, "manifest");
        for (auto &row : s.prepared[ReportMaterialsPage])
            if (rml_key(row.path) == key)
            {
                row.state = ok ? 3 : 4;
                if (ok)
                    row.output = str(r, "manifest");
            }
    }
}
/* Reports of this page: routes, describe, batch summary, or the build.json path printed by a convert. */
void rml_poll(State &s, ReportMaterialsLane &l)
{
    const auto stamp = shader_report_stamp(s);
    if (!stamp || stamp == l.reportSeen)
        return;
    l.reportSeen = stamp;
    std::string text;
    int code = 0;
    {
        std::scoped_lock lock(s.mutex);
        text = s.reports[ReportMaterialsPage];
        if (auto it = s.reportCodes.find(ReportMaterialsPage); it != s.reportCodes.end())
            code = it->second;
    }
    l.lastError = code ? rml_tail(text) : std::string{};
    J d;
    if (report(s, d))
    {
        if (d.HasMember("routes") && d["routes"].IsArray())
        {
            l.routes.CopyFrom(d["routes"], l.routes.GetAllocator());
            l.lastKind = "routes";
            return;
        }
        if (d.HasMember("route") && d.HasMember("textures"))
        {
            l.describeRoute = d["route"].IsString() ? d["route"].GetString() : json(d["route"]);
            l.describeMaterial = d.HasMember("material") && d["material"].IsString() ? d["material"].GetString() : "";
            l.describeTextures.clear();
            if (d["textures"].IsArray())
                for (auto &t : d["textures"].GetArray())
                    l.describeTextures.push_back(t.IsString() ? t.GetString() : json(t));
            l.lastKind = "describe";
            return;
        }
        if (d.HasMember("converted") && d.HasMember("blocked"))
        {
            rml_load_results(s, l, l.batchOutput);
            l.lastKind = "batch";
            return;
        }
    }
    for (size_t at = 0; at < text.size();)
    {
        auto nl = text.find('\n', at);
        auto line = text.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
        at = nl == std::string::npos ? text.size() : nl + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();
        std::error_code ec;
        if (line.size() < 10 || lower(line.substr(line.size() - 10)) != "build.json" ||
            !fs::is_regular_file(path_utf8(line), ec))
            continue;
        const auto source = l.outputs[rml_key(path_text(path_utf8(line).parent_path(), false))];
        if (!source.empty())
        {
            l.manifests[rml_key(source)] = line;
            for (auto &row : s.prepared[ReportMaterialsPage])
                if (rml_key(row.path) == rml_key(source))
                    row.output = line;
        }
        l.manifest = line;
        l.lastKind = "convert";
    }
}
/* Converted project: build.json -> assetsDir, the matl asset JSON, its $textures routes and $textureTypes roles. */
void rml_load_result(ReportMaterialsLane &l)
{
    const auto stamp = shader_file_stamp(l.manifest);
    if (l.manifest == l.loadedManifest && stamp == l.loadedStamp)
        return;
    l.loadedManifest = l.manifest;
    l.loadedStamp = stamp;
    l.slots.clear();
    l.materialJson.clear();
    l.resultError.clear();
    if (l.manifest.empty())
        return;
    try
    {
        const auto manifest = path_utf8(l.manifest);
        J build;
        build.Parse(read(manifest).c_str());
        if (build.HasParseError() || !build.IsObject() || !build.HasMember("files") || !build["files"].IsArray())
            throw Error("Not a RePak build manifest");
        auto assets = path_utf8(str(build, "assetsDir"));
        if (assets.is_relative())
            assets = manifest.parent_path() / assets;
        for (auto &f : build["files"].GetArray())
            if (str(f, "_type") == "matl")
            {
                l.materialJson = path_text(fs::path(assets / path_utf8(str(f, "_path"))).replace_extension(".json"), false);
                break;
            }
        if (l.materialJson.empty())
            throw Error("The manifest lists no material");
        J m;
        m.Parse(read(path_utf8(l.materialJson)).c_str());
        if (m.HasParseError() || !m.IsObject())
            throw Error("Unreadable material JSON");
        if (m.HasMember("$textures") && m["$textures"].IsObject())
            for (auto it = m["$textures"].MemberBegin(); it != m["$textures"].MemberEnd(); ++it)
            {
                if (!it->value.IsString())
                    continue;
                ReportMaterialsLane::Slot slot;
                slot.slot = std::atoi(it->name.GetString());
                slot.dds = path_text(fs::path(assets / path_utf8(it->value.GetString())).replace_extension(".dds"), false);
                if (m.HasMember("$textureTypes") && m["$textureTypes"].IsObject() &&
                    m["$textureTypes"].HasMember(it->name.GetString()) &&
                    m["$textureTypes"][it->name.GetString()].IsString())
                {
                    std::string r = m["$textureTypes"][it->name.GetString()].GetString();
                    if (r.size() > 7 && lower(r.substr(r.size() - 7)) == "texture")
                        r.resize(r.size() - 7);
                    slot.role = lower(r);
                }
                l.slots.push_back(std::move(slot));
            }
        std::sort(l.slots.begin(), l.slots.end(), [](const auto &a, const auto &b) { return a.slot < b.slot; });
    }
    catch (const std::exception &e)
    {
        l.resultError = e.what();
    }
}
void rml_select_source(State &s, ReportMaterialsLane &l, int convert, const std::string &path)
{
    RmlActionScope scope(s, convert);
    /* A name RUT took from the last file follows the selection; a name that was typed in stays. */
    const auto before = shader_field(s, "source") ? shader_value(s, "source") : std::string{};
    if (shader_field(s, "source"))
        shader_value(s, "source") = path;
    if (shader_field(s, "material") && (shader_value(s, "material").empty() ||
                                        (!before.empty() && shader_value(s, "material") == rml_asset_name(before))))
        shader_value(s, "material") = rml_asset_name(path);
    auto &rows = s.prepared[ReportMaterialsPage];
    for (size_t i = 0; i < rows.size(); ++i)
        if (!_stricmp(rows[i].path.c_str(), path.c_str()))
            s.preparedSelection[ReportMaterialsPage] = int(i);
    if (auto it = l.manifests.find(rml_key(path)); it != l.manifests.end())
        l.manifest = it->second;
}
void rml_pick_source(State &s, ReportMaterialsLane &l, int convert)
{
    if (auto p = pick(); !p.empty())
    {
        stage_asset(s, p, false);
        rml_select_source(s, l, convert, path_text(fs::absolute(path_utf8(p)).lexically_normal(), false));
    }
}
/* Dropped or staged texture files become the albedo replacement of the convert action, as in ReDesign before. */
void rml_consume_textures(State &s, int convert)
{
    auto &rows = s.prepared[ReportMaterialsPage];
    for (size_t i = 0; i < rows.size();)
    {
        if (rows[i].state == 1 || rows[i].state == 2 || !rml_texture_file(rows[i].path))
        {
            ++i;
            continue;
        }
        RmlActionScope scope(s, convert);
        if (shader_field(s, "albedo"))
            shader_value(s, "albedo") = rows[i].path;
        if (shader_field(s, "source") && !_stricmp(shader_value(s, "source").c_str(), rows[i].path.c_str()))
            shader_value(s, "source").clear();
        rows.erase(rows.begin() + std::ptrdiff_t(i));
    }
    auto &sel = s.preparedSelection[ReportMaterialsPage];
    sel = std::clamp(sel, 0, std::max(0, int(rows.size()) - 1));
}
void rml_add_to_batch(ReportMaterialsLane &l, const std::string &path)
{
    auto &rows = l.batch["materials"];
    auto &a = l.batch.GetAllocator();
    for (auto &r : rows.GetArray())
        if (rml_key(str(r, "source")) == rml_key(path))
            return;
    const auto base = rml_asset_name(path);
    auto id = base;
    for (int n = 2;; ++n)
    {
        bool taken = false;
        for (auto &r : rows.GetArray())
            taken |= str(r, "id") == id;
        if (!taken)
            break;
        id = base + "_" + std::to_string(n);
    }
    V row(rapidjson::kObjectType);
    shader_string(row, a, "id", id);
    shader_string(row, a, "source", path);
    shader_string(row, a, "material", base);
    rows.PushBack(row, a);
}
void rml_describe(State &s, ReportMaterialsLane &l, int convert)
{
    RmlActionScope scope(s, convert);
    const auto source = shader_field(s, "source") ? shader_value(s, "source") : std::string{};
    if (source.empty())
    {
        s.error = "Select a material in the list first";
        return;
    }
    J req;
    req.SetObject();
    auto &a = req.GetAllocator();
    shader_string(req, a, "source", source);
    if (shader_field(s, "target"))
        shader_string(req, a, "target", shader_value(s, "target"));
    if (shader_field(s, "material_policy") && !shader_value(s, "material_policy").empty())
        shader_string(req, a, "material_policy", shader_value(s, "material_policy"));
    l.describeSource = source;
    auto path = rsr::workspace_root() / "projects" / ("shader-describe-" + std::to_string(GetTickCount64()) + ".json");
    write(path, json(req));
    rml_enqueue(s, l, "describe", {"shader-native", "describe", path_text(path, false)});
}
void rml_routes(State &s, ReportMaterialsLane &l)
{
    auto path = rsr::workspace_root() / "projects" / ("shader-routes-" + std::to_string(GetTickCount64()) + ".json");
    write(path, "{}");
    rml_enqueue(s, l, "routes", {"shader-native", "routes", path_text(path, false)});
}
fs::path rml_output_root()
{
    return rsr::workspace_root() / "projects" / "materials";
}
/* A new folder of its own below RUT's materials folder, for a run without a chosen output. */
std::string rml_new_output(const std::string &name)
{
    std::error_code ec;
    auto folder = rml_output_root() / path_utf8(name);
    for (int n = 2; fs::exists(folder, ec); ++n)
        folder = rml_output_root() / path_utf8(name + "_" + std::to_string(n));
    return path_text(folder, false);
}
void rml_convert(State &s, ReportMaterialsLane &l, int convert)
{
    RmlActionScope scope(s, convert);
    /* Empty fields are filled for this run only, so the next material gets its own name and folder. */
    std::vector<std::string *> filled;
    const auto fill = [&](const char *key, const auto &make) {
        if (!shader_field(s, key))
            return;
        auto &v = shader_value(s, key);
        if (v.empty())
            v = make(), filled.push_back(&v);
    };
    const auto named = [&] { return shader_field(s, "material") ? shader_value(s, "material") : std::string{}; };
    if (shader_field(s, "source") && !shader_value(s, "source").empty())
    {
        fill("material", [&] { return rml_asset_name(shader_value(s, "source")); });
        fill("package", [&] { return named(); });
        fill("output", [&] { return rml_new_output(named()); });
    }
    struct Restore
    {
        std::vector<std::string *> &fields;
        ~Restore()
        {
            for (auto *field : fields)
                field->clear();
        }
    } restore{filled};
    const bool canPack = shader_field(s, "pack") && shader_field(s, "repak");
    const auto tool = l.pack ? effective_pack_tool(s) : std::string{};
    if (l.pack && tool.empty())
    {
        s.error = "RePackage was not found, so there is no RPAK. Set its path below the pack option, or turn the option off";
        return;
    }
    if (canPack)
    {
        shader_value(s, "pack") = l.pack ? "true" : "false";
        shader_value(s, "repak") = tool;
    }
    if (const auto missing = rml_missing_required(s); !missing.empty())
    {
        s.error = "Fill in " + missing + " on the right first";
        return;
    }
    const auto material = shader_field(s, "material") ? shader_value(s, "material") : std::string{};
    if (!material.empty() && !rml_valid_name(material))
    {
        s.error = "The material name can only have small letters, digits and underscores, and must start with a letter";
        return;
    }
    l.outputs[rml_key(shader_value(s, "output"))] = shader_value(s, "source");
    rml_enqueue(s, l, "convert", arguments(s));
}
std::string rml_batch_problem(ReportMaterialsLane &l)
{
    auto &rows = l.batch["materials"];
    if (!rows.IsArray() || rows.Empty())
        return "Add materials to the batch";
    std::set<std::string> ids;
    for (auto &r : rows.GetArray())
    {
        const auto id = str(r, "id"), material = str(r, "material"), source = str(r, "source");
        if (!rml_valid_name(id) || !ids.insert(id).second)
            return "The output name \"" + id + "\" is used twice or not allowed. Use small letters, digits and underscores, and start with a letter";
        if (!rml_valid_name(material))
            return "The material name \"" + material + "\" is not allowed. Use small letters, digits and underscores, and start with a letter";
        std::error_code ec;
        if (!fs::is_regular_file(path_utf8(source), ec))
            return "This file is no longer there: " + source + ". Remove its row or put the file back";
    }
    return {};
}
void rml_run_batch(State &s, ReportMaterialsLane &l, int batch)
{
    if (const auto problem = rml_batch_problem(l); !problem.empty())
    {
        s.error = problem;
        return;
    }
    RmlActionScope scope(s, batch);
    /* The run gets its own request copy; an opened request file changes only on Save. */
    auto run = rsr::workspace_root() / "projects" / ("material-batch-" + std::to_string(GetTickCount64()) + ".json");
    write(run, json(l.batch));
    if (shader_field(s, "request"))
        shader_value(s, "request") = path_text(run, false);
    if (shader_field(s, "output") && shader_value(s, "output").empty())
        shader_value(s, "output") = rml_new_output("batch");
    if (const auto missing = rml_missing_required(s); !missing.empty())
    {
        s.error = "Fill in " + missing + " on the right first";
        return;
    }
    l.batchOutput = shader_field(s, "output") ? shader_value(s, "output") : std::string{};
    rml_enqueue(s, l, "batch", arguments(s));
}
/* ---------------------------------------------------------------- drawing */
const char *rml_state_label(int state)
{
    return state == 1 ? "Queued" : state == 2 ? "Running" : state == 3 ? "Converted" : state == 4 ? "Failed" : state == 5 ? "Cancelled" : nullptr;
}
void rml_texture_card(ShaderWorkspace &w, const char *id, const std::string &path, const char *caption, float side)
{
    std::error_code ec;
    const bool exists = !path.empty() && fs::is_regular_file(path_utf8(path), ec);
    ui::ThumbCard card;
    card.icon = ui::Icon::Texture;
    card.caption = caption;
    if (exists)
    {
        const auto r = ui::thumbnail(shader_thumb_key(w, path), [&] {
            ui::ThumbSource src;
            src.file = path_utf8(path);
            src.label = path;
            return src;
        });
        ui::apply_thumb(card, r);
        if (r.failed)
            card.tone = ui::Tone::Err;
    }
    else
        card.slash = true;
    if (ui::thumb_card(id, card, {side, side + ui::met().type_small + ui::met().space_s}) && exists)
        shader_open(path, false);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s%s", path.c_str(), exists ? "" : "\nNot on disk");
}
void rml_source_tab(State &s, ReportMaterialsLane &l, int convert);
void rml_column(State &s, ReportMaterialsLane &l, int convert, ImVec2 size)
{
    auto &rows = s.prepared[ReportMaterialsPage];
    std::string current;
    {
        RmlActionScope scope(s, convert);
        if (shader_field(s, "source"))
            current = shader_value(s, "source");
    }
    stage::Column c;
    c.id = "materials-queue";
    c.title = "Materials";
    c.count = std::to_string(rows.size());
    c.filter = l.filter;
    c.filter_size = int(sizeof l.filter);
    c.drop = "Drop VMT, JSON or folders";
    c.empty = "No materials yet.";
    c.can_add = true;
    c.add_tip = "Add a TF|2 material (VMT, or JSON saved by ReSearch)";
    c.more_tip = "More for this list";
    c.groups = {{"Needs attention"}, {"Working"}, {"Not converted yet"}, {"Converted"}};
    int converted = 0, failed = 0;
    for (int i = 0; i < int(rows.size()); ++i)
    {
        const int state = rows[i].state;
        converted += state == 3;
        failed += state == 4;
        if (contains_nocase(rows[i].path.c_str(), l.filter))
            c.groups[state == 4 ? 0 : state == 1 || state == 2 ? 1 : state == 3 ? 3 : 2].rows.push_back(i);
    }
    if (!rows.empty())
    {
        c.foot = std::to_string(converted) + " of " + std::to_string(rows.size()) + " converted";
        if (failed)
            c.foot_lines.push_back(std::to_string(failed) + " failed");
        c.button = "Add all to batch";
        c.button_tip = "Put every material of this list into the batch";
    }
    c.row = [&](int i) {
        const auto &row = rows[i];
        stage::ColumnRow r;
        r.title = path_text(path_utf8(row.path).filename(), false);
        r.detail = path_text(path_utf8(row.path).parent_path().filename(), false);
        if (const char *state = rml_state_label(row.state))
            r.detail += (r.detail.empty() ? "" : ", ") + lower(state);
        r.tip = row.path;
        r.state = row.state == 4   ? stage::RowState::Blocked
                  : row.state == 3 ? stage::RowState::Done
                  : row.state == 2 ? stage::RowState::Working
                                   : stage::RowState::Waiting;
        r.selected = !_stricmp(row.path.c_str(), current.c_str());
        r.icon = ui::Icon::Material;
        return r;
    };
    c.picked = [&](int i) { rml_select_source(s, l, convert, rows[i].path); };
    int remove = -1;
    c.menu = [&](int i) {
        auto &row = rows[i];
        if (ImGui::MenuItem("Inspect source"))
            try
            {
                rml_select_source(s, l, convert, row.path);
                rml_describe(s, l, convert);
                l.tab = 2;
            }
            catch (const std::exception &e)
            {
                s.error = e.what();
            }
        if (ImGui::MenuItem("Add to batch"))
            rml_add_to_batch(l, row.path);
        if (ImGui::MenuItem("Open folder"))
            shader_open(row.path, true);
        if (ImGui::MenuItem("Remove", nullptr, false, row.state != 1 && row.state != 2))
            remove = i;
    };
    c.mark = [](stage::ColumnPart part) {
        if (part == stage::ColumnPart::More)
            RSR_TUT_TARGET("report.materials.list_menu");
    };
    [[maybe_unused]] const ImVec2 at = ImGui::GetCursorScreenPos();
    const auto used = stage::column(c, size.x, size.y);
    RSR_TUT_TARGET_RECT("report.materials.queue", at, ImVec2(at.x + size.x, at.y + size.y));
    if (used.more)
        ImGui::OpenPopup("materials-menu");
    if (ImGui::BeginPopup("materials-menu"))
    {
        const bool finished = std::any_of(rows.begin(), rows.end(), [](const auto &r) { return r.state >= 3; });
        if (ImGui::MenuItem("Clear finished", nullptr, false, finished))
            std::erase_if(rows, [](const auto &r) { return r.state >= 3; });
        ImGui::EndPopup();
    }
    if (used.add)
        rml_pick_source(s, l, convert);
    if (used.button)
    {
        for (auto &row : rows)
            rml_add_to_batch(l, row.path);
        l.tab = 1;
    }
    if (remove >= 0 && remove < int(rows.size()))
        rows.erase(rows.begin() + remove);
}
/* The converted textures as preview slots; an albedo replacement shows before the first conversion. Slots the result
   does not name stay empty. */
ShaderMaterialPreview rml_preview(const ReportMaterialsLane &l, const std::string &albedo)
{
    ShaderMaterialPreview mp;
    mp.shape = l.shape;
    mp.closeup = true;
    for (const auto &slot : l.slots)
    {
        if (slot.role == "albedo" && mp.albedo.empty())
            mp.albedo = slot.dds;
        else if (slot.role == "normal")
            mp.normal = slot.dds;
        else if (slot.role == "gloss")
            mp.gloss = slot.dds;
        else if (slot.role == "specular" || slot.role == "spec")
            mp.spec = slot.dds;
        else if (slot.role == "ao")
            mp.ao = slot.dds;
    }
    if (l.slots.empty())
        mp.albedo = albedo;
    return mp;
}
/* The texture files of the inspected source, resolved beside it when the material names them relatively. */
std::vector<fs::path> rml_source_textures(const ReportMaterialsLane &l)
{
    std::vector<fs::path> out;
    const auto dir = path_utf8(l.describeSource).parent_path();
    for (const auto &name : l.describeTextures)
    {
        auto p = path_utf8(name);
        std::error_code ec;
        if (p.is_relative() && fs::is_regular_file(dir / p, ec))
            p = dir / p;
        out.push_back(std::move(p));
    }
    return out;
}
void rml_texture_strip(ReportMaterialsLane &l, float side)
{
    const auto &m = ui::met();
    auto &w = shader_workspace();
    const auto group = [&](const char *title, size_t count, const std::function<void(size_t)> &card) {
        ImGui::BeginGroup();
        ImGui::TextDisabled("%s", title);
        for (size_t i = 0; i < count; ++i)
        {
            if (i)
                ImGui::SameLine(0, m.space_s);
            ImGui::PushID(int(i));
            card(i);
            ImGui::PopID();
        }
        ImGui::EndGroup();
    };
    stage::ink_begin("strip", {}, ImGuiWindowFlags_HorizontalScrollbar);
    if (!l.slots.empty())
        group("Converted textures", l.slots.size(), [&](size_t i) {
            const auto &slot = l.slots[i];
            const auto caption = slot.role.empty() ? "Slot " + std::to_string(slot.slot)
                                                   : std::to_string(slot.slot) + " " + slot.role;
            rml_texture_card(w, "result", slot.dds, caption.c_str(), side);
        });
    if (const auto files = rml_source_textures(l); !files.empty())
    {
        if (!l.slots.empty())
            ImGui::SameLine(0, m.space_l);
        ImGui::PushID("source");
        group("Source textures", files.size(), [&](size_t i) {
            rml_texture_card(w, "source", path_text(files[i], false), path_text(files[i].filename(), false).c_str(), side);
        });
        ImGui::PopID();
    }
    RSR_TUT_TARGET_WINDOW("report.materials.textures");
    stage::ink_end();
}
/* What the next conversion does, from the fields, the inspected source and the reports of the tools. */
std::vector<stage::PlanRow> rml_plan(State &s, ReportMaterialsLane &l, int convert)
{
    std::vector<stage::PlanRow> plan;
    std::string source, package, missing;
    {
        RmlActionScope scope(s, convert);
        const auto get = [&](const char *key) { return shader_field(s, key) ? shader_value(s, key) : std::string{}; };
        source = get("source");
        package = get("package");
        missing = rml_missing_required(s);
    }
    if (!missing.empty())
        plan.push_back({"Settings", missing, "", "Required", "Fill it in on the Material page", {}, true});
    const auto kind = [](const fs::path &p) {
        auto ext = path_text(p.extension(), false);
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::toupper(c)); });
        return ext.empty() ? ext : ext.substr(1);
    };
    const bool described = !source.empty() && !l.describeRoute.empty() && rml_key(l.describeSource) == rml_key(source);
    if (!source.empty())
        plan.push_back({"Material", path_text(path_utf8(source).filename(), false), kind(path_utf8(source)), "Season 3",
                        described ? l.describeRoute : "Click Inspect source to see what it becomes", source});
    if (described)
        for (const auto &p : rml_source_textures(l))
            plan.push_back({"Texture", path_text(p.filename(), false), kind(p), "Season 3", "Used by this material",
                            path_text(p, false)});
    for (const auto &slot : l.slots)
        plan.push_back({"Result", slot.role.empty() ? "Texture" : slot.role, "", "Slot " + std::to_string(slot.slot),
                        path_text(path_utf8(slot.dds).filename(), false), slot.dds});
    if (!l.resultError.empty())
        plan.push_back({"Result", "Not readable", "", "", l.resultError, l.manifest, true});
    if (!source.empty())
        plan.push_back({"Package", package.empty() ? "No name set" : package, "", l.pack ? "RPAK" : "Not packed",
                        l.pack ? "Packed after converting" : "Turn on packing on the Material page"});
    if (l.results.HasMember("materials") && l.results["materials"].IsArray())
        for (const auto &r : l.results["materials"].GetArray())
        {
            const bool ok = str(r, "status") == "converted";
            plan.push_back({"Batch", str(r, "id"), "", ok ? "Converted" : "Not converted",
                            ok ? path_text(path_utf8(str(r, "manifest")).filename(), false) : str(r, "error"),
                            str(r, "source"), !ok});
        }
    return plan;
}
void rml_centre(State &s, ReportMaterialsLane &l, int convert, const stage::LaneSize &size)
{
    const auto &m = ui::met();
    std::string source, albedo;
    {
        RmlActionScope scope(s, convert);
        if (shader_field(s, "source"))
            source = shader_value(s, "source");
        if (shader_field(s, "albedo"))
            albedo = shader_value(s, "albedo");
    }
    rml_load_result(l);
    ImGui::BeginChild("materials-centre", {size.centre, size.height}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    const bool textures = !l.slots.empty() || !l.describeTextures.empty();
    const float side = m.thumb * 1.5f, stageH = size.height - size.bench;
    const float strip = textures ? std::min(stageH * .45f, side + m.type_small + m.space_s + ImGui::GetTextLineHeight() +
                                                               20 * m.scale + ImGui::GetStyle().ScrollbarSize)
                                 : 0;
    ImGui::BeginChild("materials-stage", {0, stageH - strip}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    {
        const ImVec2 a = ImGui::GetWindowPos(), all = ImGui::GetWindowSize(), b{a.x + all.x, a.y + all.y};
        const auto mp = rml_preview(l, albedo);
        const bool result = !l.slots.empty();
        stage::SurfaceCrossing crossing;
        crossing.pair = true;
        crossing.position = report_view::number("stage", "surface_position");
        crossing.wide = report_view::number("stage", "surface_width");
        crossing.blocked = !l.resultError.empty();
        if (!mp.albedo.empty() || !mp.normal.empty())
            crossing.target = shader_gpu_request(mp, 0);
        crossing.empty = !l.resultError.empty() ? l.resultError
                         : result               ? "The converted material uses no color or normal texture, so there is nothing to show"
                         : source.empty()       ? "Drop materials here to convert them"
                                                : "Convert a material to preview the Season 3 result";
        const auto shown = stage::crossing("material", crossing, l.camera, a, b);
        reportSettling |= shown.pending;
        const float edge = 16 * m.scale;
        const std::vector<std::string> shapes{"Sphere", "Cube"};
        const ImVec2 tools{a.x + edge, a.y + edge};
        stage::choice("shape", &l.shape, shapes, tools);
        [[maybe_unused]] const float shapesW = stage::choice_width(shapes);
        RSR_TUT_TARGET_RECT("report.materials.shape", tools, ImVec2(tools.x + shapesW, tools.y + 40 * m.scale));
        const float frameW = stage::small_button_width("Frame");
        if (stage::small_button("frame", "Frame", {b.x - edge - frameW, tools.y}, {b.x - edge, tools.y + 40 * m.scale}))
            l.camera.view = {};
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Reset the view. Drag to turn, scroll to zoom");
        const float y = b.y - 58 * m.scale - edge;
        if (!source.empty())
            stage::sign({a.x + edge, y}, "TF|2", path_text(path_utf8(source).filename(), false), stage::kOrange);
        if (crossing.target)
        {
            const std::string title = "Apex Season 3", detail = result ? "Converted result" : "Albedo replacement";
            stage::sign({b.x - edge - stage::sign_size(title, detail).x, y}, title, detail, stage::kMint);
        }
    }
    ImGui::EndChild();
    if (strip > 0)
    {
        ImGui::BeginChild("materials-textures", {0, strip}, 0, ImGuiWindowFlags_NoScrollbar);
        rml_texture_strip(l, side);
        ImGui::EndChild();
    }
    auto bench = stage::bench_begin("materials-bench", &l.bench, {"Conversion plan", "Supported conversions"});
    const bool busy = l.mine || !l.pending.empty();
    try
    {
        if (busy && bench.button("cancel", "Cancel", true, "Cancel this lane's jobs"))
            rml_cancel(s, l);
        if (bench.button("designer", "Open in ReDesign", !l.materialJson.empty(), "Edit the converted material in ReDesign"))
            material_designer_open_material(s, l.materialJson);
        const bool inspect = bench.button("inspect", "Inspect source", !source.empty(),
                                          "Read the material and show its route and textures. Nothing is converted");
        RSR_TUT_TARGET("report.materials.inspect");
        if (inspect)
        {
            rml_describe(s, l, convert);
            l.bench = 1;
        }
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
    bench.body();
    [[maybe_unused]] const ImVec2 benchAt = ImGui::GetCursorScreenPos(), benchRoom = ImGui::GetContentRegionAvail();
    RSR_TUT_TARGET_RECT("report.materials.bench", benchAt, ImVec2(benchAt.x + benchRoom.x, benchAt.y + benchRoom.y));
    if (l.bench == 0)
    {
        const auto plan = rml_plan(s, l, convert);
        if (plan.empty())
        {
            stage::ink_begin("plan-empty");
            ImGui::TextWrapped("Drop TF|2 materials (JSON or VMT) or folders on this page. Dropped textures become the "
                               "albedo replacement.");
            stage::ink_end();
        }
        else
            stage::plan("plan", plan);
    }
    else
    {
        stage::ink_begin("conversions");
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {m.space_s, m.space_s});
        try
        {
            rml_source_tab(s, l, convert);
        }
        catch (const std::exception &e)
        {
            s.error = e.what();
        }
        ImGui::PopStyleVar();
        stage::ink_end();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::EndChild();
}
void rml_conversion_tab(State &s, ReportMaterialsLane &l, int convert)
{
    const auto &m = ui::met();
    auto &w = shader_workspace();
    RmlActionScope scope(s, convert);
    ui::section_title("Convert");
    ui::chip("TF|2 to Apex Season 3", ui::Tone::Neutral, false,
             "Reads TF|2 materials (VMT or JSON) and makes Season 3 materials.");
    ImGui::Dummy({0, m.space_xs});
    for (auto &f : s.catalog["tools"][s.tool]["actions"][s.action]["fields"].GetArray())
    {
        const auto key = str(f, "key");
        if (key == "pack" || key == "repak")
            continue;
        [[maybe_unused]] const ImVec2 fieldAt = ImGui::GetCursorScreenPos();
        command_field(s, f);
        RSR_TUT_TARGET_RECT_N("report.materials.field.", key, fieldAt, ImVec2(fieldAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
    }
    ui::hint(("Name, package and output can stay empty: RUT names them after the file and writes to " +
              path_text(rml_output_root(), false) + ".").c_str());
    ImGui::Dummy({0, m.space_m});
    ui::section_title("Packing");
    ImGui::Checkbox("Pack into an RPAK after converting", &l.pack);
    RSR_TUT_TARGET("report.materials.pack");
    if (l.pack && pack_tool_seen(s).empty())
    {
        ui::hint_box("RePackage builds the RPAK, and RUT did not find it. Choose repak.exe here.");
        shader_input("RePackage", s.deps["repackage"], true);
    }
}
/* Loads a resource-material-batch-v1 request into the Batch tab; false when the file is not one. */
bool rml_open_batch(State &s, ReportMaterialsLane &l, const std::string &path)
{
    J doc;
    doc.Parse(read(path_utf8(path)).c_str());
    if (doc.HasParseError() || !doc.IsObject() || str(doc, "schema") != "resource-material-batch-v1" ||
        !doc.HasMember("materials") || !doc["materials"].IsArray())
    {
        s.error = "This file is not a saved material batch. Choose a file that was made with Save on the Batch page";
        return false;
    }
    l.batch.CopyFrom(doc, l.batch.GetAllocator());
    l.requestPath = path;
    return true;
}
void rml_batch_tab(State &s, ReportMaterialsLane &l, int batch)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    auto &a = l.batch.GetAllocator();
    const bool openClicked =
        ui::section_title("Batch file", -1, ui::Icon::Folder, "Open a saved batch");
    const float third = (ImGui::GetContentRegionAvail().x - 2 * m.space_s) / 3;
    if (ui::secondary_button("Open", ui::Icon::Folder, {third, 0}) || openClicked)
        if (auto p = pick(); !p.empty())
            rml_open_batch(s, l, p);
    ImGui::SameLine(0, m.space_s);
    if (ui::secondary_button("Save", ui::Icon::Download, {third, 0}))
    {
        auto p = l.requestPath.empty() ? pick(false, true) : l.requestPath;
        if (!p.empty())
        {
            write(path_utf8(p), json(l.batch));
            l.requestPath = p;
        }
    }
    ImGui::SameLine(0, m.space_s);
    if (ui::secondary_button("New", ui::Icon::Plus, {third, 0}))
    {
        l.batch.Parse(R"({"schema":"resource-material-batch-v1","materials":[]})");
        l.requestPath.clear();
        /* The next batch gets its own folder when RUT chose this one. */
        RmlActionScope scope(s, batch);
        if (shader_field(s, "output") && path_utf8(shader_value(s, "output")).parent_path() == rml_output_root())
            shader_value(s, "output").clear();
    }
    if (!l.requestPath.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextWrapped("%s", l.requestPath.c_str());
        ImGui::PopStyleColor();
    }
    /* package and policy are request keys; empty keeps the tool's own default */
    std::string package = str(l.batch, "package");
    ui::prop_label("Package");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextWithHint("##package", "Named by RUT", &package))
    {
        if (package.empty())
            l.batch.RemoveMember("package");
        else
            shader_string(l.batch, a, "package", package);
    }
    RSR_TUT_TARGET("report.materials.batch_package");
    const auto policy = str(l.batch, "policy");
    ui::prop_label("Material policy");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##policy", policy.empty() ? "Default" : policy.c_str()))
    {
        if (ImGui::Selectable("Default", policy.empty()))
            l.batch.RemoveMember("policy");
        /* choices come from the convert action's material_policy field */
        const int tool = s.tool, convert = rml_action(s, tool, "convert");
        if (convert >= 0)
            for (auto &f : s.catalog["tools"][tool]["actions"][convert]["fields"].GetArray())
                if (str(f, "key") == "material_policy" && f.HasMember("choices") && f["choices"].IsArray())
                    for (auto &c : f["choices"].GetArray())
                        if (c.IsString() && ImGui::Selectable(c.GetString(), policy == c.GetString()))
                            shader_string(l.batch, a, "policy", c.GetString());
        ImGui::EndCombo();
    }
    RSR_TUT_TARGET("report.materials.batch_policy");
    {
        RmlActionScope scope(s, batch);
        for (auto &f : s.catalog["tools"][s.tool]["actions"][s.action]["fields"].GetArray())
            if (str(f, "key") != "request")
                command_field(s, f);
        if (shader_field(s, "output") && shader_value(s, "output") != l.resultsFor)
            rml_load_results(s, l, shader_value(s, "output"));
    }
    ImGui::Dummy({0, m.space_m});
    auto &rows = l.batch["materials"];
    const bool addClicked =
        ui::section_title("Materials", int(rows.Size()), ui::Icon::Plus, "Add a TF|2 material (VMT, or JSON saved by ReSearch)");
    if (ui::secondary_button("Add all from the list", ui::Icon::Layers, {-FLT_MIN, 0},
                             !s.prepared[ReportMaterialsPage].empty()))
        for (auto &row : s.prepared[ReportMaterialsPage])
            rml_add_to_batch(l, row.path);
    if (ui::secondary_button("Add file", ui::Icon::Plus, {-FLT_MIN, 0}) || addClicked)
        if (auto p = pick(); !p.empty())
            rml_add_to_batch(l, path_text(fs::absolute(path_utf8(p)).lexically_normal(), false));
    std::map<std::string, const V *> status;
    if (l.results.HasMember("materials") && l.results["materials"].IsArray())
        for (auto &r : l.results["materials"].GetArray())
            status[str(r, "id")] = &r;
    int remove = -1;
    [[maybe_unused]] const ImVec2 rowsAt = ImGui::GetCursorScreenPos();
    if (rows.Size() && ImGui::BeginTable("batch-rows", 4,
                                         ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable))
    {
        ImGui::TableSetupColumn("Output name");
        ImGui::TableSetupColumn("Material");
        ImGui::TableSetupColumn("Status");
        ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
        ImGui::TableHeadersRow();
        for (unsigned i = 0; i < rows.Size(); ++i)
        {
            auto &r = rows[i];
            ImGui::PushID(int(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            for (auto key : {"id", "material"})
            {
                std::string v = str(r, key);
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::InputText(key, &v))
                    shader_string(r, a, key, v);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", str(r, "source").c_str());
                ImGui::TableNextColumn();
            }
            if (auto it = status.find(str(r, "id")); it != status.end())
            {
                const bool ok = str(*it->second, "status") == "converted";
                if (ui::chip(ok ? "Converted" : "Not converted", ok ? ui::Tone::Ok : ui::Tone::Err, true,
                             ok ? str(*it->second, "manifest").c_str() : str(*it->second, "error").c_str()) &&
                    ok)
                    l.manifest = str(*it->second, "manifest");
            }
            ImGui::TableNextColumn();
            if (ui::icon_button("remove", ui::Icon::Trash, "Remove from batch"))
                remove = int(i);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    RSR_TUT_TARGET_RECT("report.materials.batch_rows", rowsAt, ImVec2(rowsAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
    if (remove >= 0)
        rows.Erase(rows.Begin() + remove);
    if (const auto problem = rml_batch_problem(l); !problem.empty() && rows.Size())
        ui::hint_box(problem.c_str());
    if (l.results.HasMember("materials"))
    {
        ImGui::Dummy({0, m.space_s});
        char line[96];
        std::snprintf(line, sizeof(line), "%d converted, %d not converted",
                      l.results.HasMember("converted") && l.results["converted"].IsInt() ? l.results["converted"].GetInt() : 0,
                      l.results.HasMember("blocked") && l.results["blocked"].IsInt() ? l.results["blocked"].GetInt() : 0);
        ui::section_title("Last results");
        ImGui::TextUnformatted(line);
        for (auto &r : l.results["materials"].GetArray())
            if (str(r, "status") != "converted")
            {
                ImGui::PushStyleColor(ImGuiCol_Text, t.err);
                ImGui::TextWrapped("%s: %s", str(r, "id").c_str(), str(r, "error").c_str());
                ImGui::PopStyleColor();
            }
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextWrapped("Fix the cause and run it again. Converted materials are kept, and only the rest runs.");
        ImGui::PopStyleColor();
    }
}
void rml_source_tab(State &s, ReportMaterialsLane &l, int convert)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    ui::section_title("What it becomes");
    if (ui::secondary_button("Inspect source again", ui::Icon::Info, {-FLT_MIN, 0}))
        rml_describe(s, l, convert);
    if (!l.describeSource.empty() && (l.lastKind == "describe" || !l.describeRoute.empty()))
    {
        ui::prop_label("Source");
        ImGui::TextWrapped("%s", path_text(path_utf8(l.describeSource).filename(), false).c_str());
        ui::prop_label("Becomes");
        ImGui::TextWrapped("%s", l.describeRoute.c_str());
        ui::prop_label("Material");
        ImGui::TextWrapped("%s", l.describeMaterial.c_str());
        ui::prop_label("Textures");
        ImGui::Text("%d", int(l.describeTextures.size()));
    }
    ImGui::Dummy({0, m.space_m});
    ui::section_title("Supported conversions", l.routes.Size() ? int(l.routes.Size()) : -1);
    if (ui::secondary_button("Show supported conversions", ui::Icon::List, {-FLT_MIN, 0}))
        rml_routes(s, l);
    [[maybe_unused]] const ImVec2 routesAt = ImGui::GetCursorScreenPos();
    if (l.routes.IsArray() && !l.routes.Empty() &&
        ImGui::BeginTable("supported-conversions", 3,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                          {0, std::max(200.f, ImGui::GetContentRegionAvail().y - m.space_s)}))
    {
        for (auto c : {"Source", "Destination", "Description"})
            ImGui::TableSetupColumn(c);
        ImGui::TableHeadersRow();
        ImGuiListClipper clip;
        clip.Begin(int(l.routes.Size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                auto &route = l.routes[unsigned(i)];
                ImGui::TableNextRow();
                if (route.IsArray())
                    for (auto &cell : route.GetArray())
                    {
                        ImGui::TableNextColumn();
                        if (cell.IsString())
                            ImGui::TextWrapped("%s", cell.GetString());
                    }
            }
        ImGui::EndTable();
    }
    RSR_TUT_TARGET_RECT("report.materials.routes_table", routesAt, ImVec2(routesAt.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y));
    (void)t;
}
void rml_log_tab(State &s, ReportMaterialsLane &l, int convert, int batch)
{
    const auto &m = ui::met();
    auto &w = shader_workspace();
    (void)convert;
    std::string batchOutput;
    {
        RmlActionScope scope(s, batch);
        if (shader_field(s, "output"))
            batchOutput = shader_value(s, "output");
    }
    ui::section_title("Reports");
    if (!l.lastError.empty())
        ui::hint_box(l.lastError.c_str(), ui::Tone::Err, ui::Icon::Error);
    const float half = (ImGui::GetContentRegionAvail().x - m.space_s) * .5f;
    if (ui::secondary_button("Open the converted files", ui::Icon::Folder, {half, 0}, !l.manifest.empty()))
        shader_open(l.manifest, true);
    ImGui::SameLine(0, m.space_s);
    if (ui::secondary_button("List of what was made", ui::Icon::File, {half, 0}, !l.manifest.empty()))
        shader_open(l.manifest, false);
    std::error_code ec;
    const auto batchReport = batchOutput.empty() ? fs::path{} : path_utf8(batchOutput) / "batch.json";
    const bool hasReport = !batchReport.empty() && fs::is_regular_file(batchReport, ec);
    if (ui::secondary_button("Open the batch folder", ui::Icon::Folder, {half, 0}, hasReport))
        shader_open(path_text(batchReport, false), true);
    ImGui::SameLine(0, m.space_s);
    if (ui::secondary_button("Batch report", ui::Icon::File, {half, 0}, hasReport))
        shader_open(path_text(batchReport, false), false);
    ImGui::Dummy({0, m.space_m});
    ui::section_title("Log", int(w.logLines.size()));
    shader_log_view(w, std::max(140.f, ImGui::GetContentRegionAvail().y - m.space_s));
}
std::function<void()> shader_lanes_tutorial_snapshot()
{
    const auto &l = report_materials_state();
    const auto &w = shader_workspace();
    return [tab = l.tab, bench = l.bench, shape = l.shape, pack = l.pack, props = w.props, propsTab = w.propsTab,
            shaderBench = w.bench, shelf = w.shelf,
            maximized = w.maximized, previewMode = w.previewMode, mesh = w.mesh, flat = w.flat] {
        auto &l = report_materials_state();
        auto &w = shader_workspace();
        l.tab = tab;
        l.bench = bench;
        l.shape = shape;
        l.pack = pack;
        w.props = props;
        w.propsTab = propsTab;
        w.bench = shaderBench;
        w.shelf = shelf;
        w.maximized = maximized;
        w.previewMode = previewMode;
        w.mesh = mesh;
        w.flat = flat;
        g_shaderTutorialAdvanced = false;
    };
}
void materials_tutorial_show(std::string_view name)
{
    auto &l = report_materials_state();
    l.tab = name == "batch" ? 1 : name == "source" ? 2 : name == "log" ? 3 : 0;
    if (name != "source")
        l.bench = 0;
    if (name == "sphere" || name == "cube")
        l.shape = name == "cube";
}
void shaders_tutorial_show(std::string_view name)
{
    auto &w = shader_workspace();
    w.props = w.shelf = true;
    w.maximized = false;
    if (name != "log")
        w.bench = 0;
    if (name == "jobs" || name == "job" || name == "advanced")
        w.propsTab = 0;
    else if (name == "packing" || name == "single" || name == "log")
        w.propsTab = name == "packing" ? 1 : name == "single" ? 2 : 3;
    else if (name == "before" || name == "both")
        w.previewMode = name == "both" ? 1 : 0;
    else if (name == "sphere" || name == "cube")
        w.mesh = name == "cube";
    g_shaderTutorialAdvanced = name == "advanced";
}
/* Entry point routed by report_ui (P1): command row below the lane strip, then queue, preview and properties. */
void report_materials_lane(State &s)
{
    auto &l = report_materials_state();
    auto &w = shader_workspace();
    const int tool = catalog_tool_index(s, "materials");
    const int convert = tool < 0 ? -1 : rml_action(s, tool, "convert");
    const int batch = tool < 0 ? -1 : rml_action(s, tool, "batch");
    if (convert < 0 || batch < 0)
    {
        int used = 0;
        if (report_header(s, [] {}, {}, &used))
            ui::hint_box("Material conversion could not start: part of RUT is missing. Install RUT again.", ui::Tone::Err, ui::Icon::Error);
        return;
    }
    if (s.tool != tool)
    {
        s.tool = tool;
        s.action = convert;
    }
    else if (s.action != convert && s.action != batch)
        select_action(s, unsigned(convert));
    shader_sync_log(s, w);
    try
    {
        /* palette commands re-tagged to this lane by the workspace core */
        if (w.cmd == ShaderCmd::InspectSource)
        {
            w.cmd = ShaderCmd::None;
            rml_describe(s, l, convert);
        }
        else if (w.cmd == ShaderCmd::Routes)
        {
            w.cmd = ShaderCmd::None;
            rml_routes(s, l);
        }
        rml_consume_textures(s, convert);
        rml_track(s, l);
        rml_poll(s, l);
        auto convertValue = [&](const char *key) {
            RmlActionScope scope(s, convert);
            return shader_field(s, key) ? shader_value(s, key) : std::string{};
        };
        if (const char *arg = RSR_TUT_REQUEST("report.materials"))
        {
            auto batchCopy = std::make_shared<J>(), results = std::make_shared<J>(), routes = std::make_shared<J>();
            batchCopy->CopyFrom(l.batch, batchCopy->GetAllocator());
            results->CopyFrom(l.results, results->GetAllocator());
            routes->CopyFrom(l.routes, routes->GetAllocator());
            std::map<std::string, std::string> fields;
            for (const int action : {convert, batch})
            {
                RmlActionScope scope(s, action);
                for (auto &f : s.catalog["tools"][s.tool]["actions"][s.action]["fields"].GetArray())
                    fields[key(s, f)] = value(s, f);
            }
            ui::tutorial::on_exit([batchCopy, results, routes, fields, rows = s.prepared[ReportMaterialsPage],
                                   selection = s.preparedSelection[ReportMaterialsPage], requestPath = l.requestPath,
                                   batchOutput = l.batchOutput, resultsFor = l.resultsFor, manifest = l.manifest,
                                   describeSource = l.describeSource, describeRoute = l.describeRoute,
                                   describeMaterial = l.describeMaterial, describeTextures = l.describeTextures,
                                   lastError = l.lastError, lastKind = l.lastKind, pack = l.pack,
                                   filter = std::string(l.filter)] {
                auto &s = state();
                auto &l = report_materials_state();
                l.batch.CopyFrom(*batchCopy, l.batch.GetAllocator());
                l.results.CopyFrom(*results, l.results.GetAllocator());
                l.routes.CopyFrom(*routes, l.routes.GetAllocator());
                for (const auto &[key, text] : fields)
                    s.values[key] = text;
                s.prepared[ReportMaterialsPage] = rows;
                s.preparedSelection[ReportMaterialsPage] = selection;
                l.requestPath = requestPath;
                l.batchOutput = batchOutput;
                l.resultsFor = resultsFor;
                l.manifest = manifest;
                l.describeSource = describeSource;
                l.describeRoute = describeRoute;
                l.describeMaterial = describeMaterial;
                l.describeTextures = describeTextures;
                l.lastError = lastError;
                l.lastKind = lastKind;
                l.pack = pack;
                std::snprintf(l.filter, sizeof l.filter, "%s", filter.c_str());
            });
            const std::string_view request(arg);
            const auto folder = ui::tutorial::workspace() / "report" / "output" / "materials";
            auto set = [&](const char *key, const std::string &text) {
                RmlActionScope scope(s, convert);
                if (shader_field(s, key))
                    shader_value(s, key) = text;
            };
            if (request == "empty")
            {
                s.prepared[ReportMaterialsPage].clear();
                s.preparedSelection[ReportMaterialsPage] = -1;
                set("source", {});
                l.manifest.clear();
                l.describeSource.clear();
                l.describeRoute.clear();
                l.describeMaterial.clear();
                l.describeTextures.clear();
                l.filter[0] = 0;
            }
            if (request == "stage")
            {
                const auto source = path_text(ui::tutorial::example("report/queue/materials/tutorial/tutorial_tile.vmt"), false);
                stage_asset(s, source, false);
                rml_select_source(s, l, convert, source);
            }
            if (request == "inspect")
            {
                rml_describe(s, l, convert);
                l.tab = 2;
            }
            if (request == "routes")
            {
                rml_routes(s, l);
                l.tab = 2;
            }
            if (request == "names" || request == "practice")
            {
                set("material", "tutorial_tile");
                set("package", "tutorial_materials");
            }
            if (request == "output" || request == "practice")
                set("output", path_text(folder, false));
            if (request == "practice")
                l.pack = false;
            if (request == "batch")
            {
                const auto path = ui::tutorial::example("report/lists/material_batch.json");
                if (rml_open_batch(s, l, path_text(path, false)))
                {
                    l.pack = false;
                    RmlActionScope scope(s, batch); // Run batch, if the user presses it, writes to the practice folder
                    if (shader_field(s, "output"))
                        shader_value(s, "output") = path_text(folder.parent_path() / "material_batch", false);
                }
            }
        }
        auto &rows = s.prepared[ReportMaterialsPage];
        auto practicePath = [&](const char *key) {
            const auto path = convertValue(key);
            return !path.empty() && ui::tutorial::in_workspace(path_utf8(path));
        };
        RSR_TUT_STATE("report.materials.idle", (!s.running && s.queue.empty()) || l.mine || !l.pending.empty());
        RSR_TUT_STATE("report.materials.staged", practicePath("source"));
        RSR_TUT_STATE("report.materials.inspected", practicePath("source") && !l.describeRoute.empty() && !l.mine && l.pending.empty() && ui::tutorial::in_workspace(path_utf8(l.describeSource)));
        RSR_TUT_STATE("report.materials.named", convertValue("material") == "tutorial_tile" && convertValue("package") == "tutorial_materials");
        RSR_TUT_STATE("report.materials.output_set", practicePath("output"));
        RSR_TUT_STATE("report.materials.practice_ready", practicePath("source") && practicePath("output") && !l.pack && !convertValue("material").empty() && !convertValue("package").empty());
        RSR_TUT_STATE("report.materials.finished", practicePath("source") && std::any_of(rows.begin(), rows.end(), [](const auto &r) { return r.state >= 3 && ui::tutorial::in_workspace(path_utf8(r.path)); }));
        RSR_TUT_STATE("report.materials.cube", l.shape == 1);
        RSR_TUT_STATE("report.materials.routes", l.lastKind == "routes" && l.routes.IsArray() && !l.routes.Empty());
        RSR_TUT_STATE("report.materials.tab_batch", l.tab == 1);
        RSR_TUT_STATE("report.materials.tab_log", l.tab == 3);
        RSR_TUT_STATE("report.materials.batch_loaded", !l.requestPath.empty() && ui::tutorial::in_workspace(path_utf8(l.requestPath)) && !l.batch["materials"].Empty());
        RSR_TUT_STATE("report.materials.batch_done", !l.resultsFor.empty() && ui::tutorial::in_workspace(path_utf8(l.resultsFor)) && l.results.IsObject() && l.results.HasMember("materials"));
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
    ImGui::PushID("report-materials");
    std::string source;
    {
        RmlActionScope scope(s, convert);
        if (shader_field(s, "source"))
            source = shader_value(s, "source");
    }
    const bool busy = l.mine || !l.pending.empty();
    const bool batchReady = l.batch["materials"].IsArray() && !l.batch["materials"].Empty();
    const auto guarded = [&](auto &&action) {
        try
        {
            action();
        }
        catch (const std::exception &e)
        {
            s.error = e.what();
        }
    };
    const auto menus = [&] {
        if (ui::header_menu_begin("Add"))
        {
            if (ImGui::MenuItem("Material..."))
                guarded([&] { rml_pick_source(s, l, convert); });
            ui::header_menu_end();
        }
        if (ui::header_menu_begin("Batch"))
        {
            if (ImGui::MenuItem("Open batch..."))
                guarded([&] {
                    if (auto p = pick(); !p.empty() && rml_open_batch(s, l, p))
                        l.tab = 1;
                });
            if (ImGui::MenuItem("Run batch", nullptr, false, batchReady))
                guarded([&] { rml_run_batch(s, l, batch); });
            if (ImGui::MenuItem("Batch settings"))
                l.tab = 1;
            ui::header_menu_end();
        }
        if (ui::header_menu_begin("Tools"))
        {
            if (ImGui::MenuItem("Convert this material", nullptr, false, !source.empty()))
                guarded([&] { rml_convert(s, l, convert); });
            if (ImGui::MenuItem("Inspect source", nullptr, false, !source.empty()))
                guarded([&] {
                    rml_describe(s, l, convert);
                    l.tab = 2;
                });
            if (ImGui::MenuItem("Supported conversions"))
                guarded([&] {
                    rml_routes(s, l);
                    l.tab = 2;
                });
            if (ImGui::MenuItem("Open in ReDesign", nullptr, false, !l.materialJson.empty()))
                guarded([&] { material_designer_open_material(s, l.materialJson); });
            ImGui::MenuItem("Pack into an RPAK", nullptr, &l.pack);
            ImGui::Separator();
            if (ImGui::MenuItem("Cancel jobs", nullptr, false, busy))
                rml_cancel(s, l);
            if (ImGui::MenuItem("Reports and log"))
                l.tab = 3;
            ui::header_menu_end();
        }
    };
    ui::HeaderTail tail;
    const std::string log = l.mine                 ? std::string("Working")
                            : !l.pending.empty()   ? std::string("Waiting")
                            : !l.lastError.empty() ? "Last job failed"
                                                   : "Log";
    tail.log_label = log.c_str();
    tail.log_tone = busy ? ui::Tone::Accent : !l.lastError.empty() ? ui::Tone::Err : ui::Tone::Dim;
    tail.secondary_label = l.results.HasMember("materials") ? "Resume batch" : "Run batch";
    tail.secondary_enabled = batchReady;
    tail.secondary_tooltip = batchReady ? "Convert every material of the batch" : "Click Add all to batch under the list first";
    tail.primary_label = "Convert this material";
    tail.primary_icon = ui::Icon::RePort;
    tail.primary_enabled = !source.empty();
    tail.primary_tooltip = source.empty() ? "Add a material first" : "Convert only the selected material. Run batch converts many at once";
    int used = 0;
    if (!report_header(s, menus, tail, &used))
    {
        ImGui::PopID();
        return;
    }
    if (used & ui::HeaderLogClicked)
        l.tab = 3;
    if (used & ui::HeaderSecondaryClicked)
        guarded([&] { rml_run_batch(s, l, batch); });
    if (used & ui::HeaderPrimaryClicked)
        guarded([&] { rml_convert(s, l, convert); });
    /* Inspecting and the supported conversions live under the picture; the page on the right stays as it was. */
    if (l.tab == 2)
    {
        l.bench = 1;
        l.tab = l.page;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 4 * ui::met().scale});
    const auto size = stage::lane_size("report.materials.queue", "report.materials.props");
    /* Panels catch their own errors inside their child windows so the ImGui stack always balances. */
    guarded([&] { rml_column(s, l, convert, {size.queue, size.height}); });
    ImGui::SameLine(0, 0);
    rml_centre(s, l, convert, size);
    ImGui::SameLine(0, 0);
    int page = l.tab == 3 ? 2 : l.tab == 1 ? 1 : 0;
    const int before = l.tab;
    [[maybe_unused]] const ImVec2 propsAt = ImGui::GetCursorScreenPos();
    stage::pages_begin("rml-props", &page, {"Material", "Batch", "Reports"}, size.props, size.height);
    try
    {
        if (page == 0)
            rml_conversion_tab(s, l, convert);
        else if (page == 1)
            rml_batch_tab(s, l, batch);
        else
            rml_log_tab(s, l, convert, batch);
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
    stage::pages_end();
    RSR_TUT_TARGET_RECT("report.materials.props", propsAt, ImVec2(propsAt.x + size.props, propsAt.y + size.height));
    if (l.tab == before || l.tab == 2)
        l.page = page == 2 ? 3 : page;
    if (l.tab == before)
        l.tab = l.page;
    ImGui::PopStyleVar();
    ImGui::PopID();
}

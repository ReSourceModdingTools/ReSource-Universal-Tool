// Material operations (legacy ReDesign: reference material, material request, texture roles, save).
// Merge 2026-12-19 split (research/merge-20261219/SPEC.md). Owner: P8 material designer UI. Included by universal_shader_ui.inl in a fixed order.
// Render-state members every Season 3 material JSON carries; a JSON with all of them is a material reference.
constexpr const char *shader_reference_state_keys[] = {"glueFlags",         "glueFlags2",      "blendStates",
                                                       "blendStateMask",    "depthStencilFlags", "rasterizerFlags",
                                                       "uberBufferFlags",   "features",        "samplers",
                                                       "surfaceProp",       "surfaceProp2"};
bool shader_is_reference(const V &doc)
{
    if (!doc.IsObject())
        return false;
    for (auto key : shader_reference_state_keys)
        if (!doc.HasMember(key))
            return false;
    return true;
}
void shader_apply_reference(ShaderWorkspace &w, const std::string &text, const std::string &family,
                            const std::string &name)
{
    J sample;
    sample.Parse(text.c_str());
    if (sample.HasParseError() || !sample.IsObject())
        throw Error("This is not a material file. Choose the JSON file of a material.");
    if (sample.HasMember("shaderType") && str(sample, "shaderType") != family)
        throw Error("This material has another type. Choose its type first, then open it again.");
    J state;
    state.SetObject();
    auto &a = state.GetAllocator();
    for (auto key : shader_reference_state_keys)
    {
        if (!sample.HasMember(key))
            throw Error(std::string("This file is not a full material. It has no ") + key);
        V v;
        v.CopyFrom(sample[key], a);
        state.AddMember(V(key, a), v, a);
    }
    w.renderState = w.reference = json(state);
    w.referenceName = name;
}
/* A loaded reference also becomes the material being edited: its asset name, shader type and texture slot layout
   (slot indices and roles from $textures/$textureTypes) come from the reference's own data. Slot files stay empty, so
   the preview keeps drawing the game material until the user assigns textures; already assigned files are kept per
   slot. */
void shader_adopt_reference(State &s, ShaderWorkspace &w, const std::string &text)
{
    J ref;
    ref.Parse(text.c_str());
    if (ref.HasParseError() || !ref.IsObject())
        return;
    if (const auto name = str(ref, "name"); !name.empty())
    {
        if (shader_field(s, "material"))
            shader_value(s, "material") = name;
        w.fields["material"] = name;
    }
    if (const auto type = str(ref, "shaderType"); !type.empty() && shader_field(s, "type"))
        shader_value(s, "type") = type;
    std::map<int, std::string> roles;
    std::map<int, std::uint64_t> guids;
    for (const char *key : {"$textures", "$textureTypes"})
        if (ref.HasMember(key) && ref[key].IsObject())
            for (auto it = ref[key].MemberBegin(); it != ref[key].MemberEnd(); ++it)
            {
                char *end = nullptr;
                const long slot = std::strtol(it->name.GetString(), &end, 10);
                if (!end || *end || slot < 0)
                    continue;
                auto &role = roles[int(slot)];
                if (!std::strcmp(key, "$textures") && it->value.IsString())
                {
                    char *g = nullptr;
                    const auto guid = std::strtoull(it->value.GetString(), &g, 0);
                    if (g && !*g && guid)
                        guids[int(slot)] = guid;
                }
                if (!std::strcmp(key, "$textureTypes") && it->value.IsString())
                {
                    std::string r = it->value.GetString();
                    if (r.size() > 7 && lower(r.substr(r.size() - 7)) == "texture")
                        r.resize(r.size() - 7);
                    if (!r.empty())
                        role = r;
                }
            }
    auto old = w.textures;
    w.textures.clear();
    for (const auto &[slot, role] : roles)
    {
        ShaderWorkspace::Texture t;
        t.slot = slot;
        t.role = role.empty() ? std::string("texture") : role;
        if (const auto g = guids.find(slot); g != guids.end())
            t.guid = g->second;
        for (const auto &prev : old)
            if (prev.slot == slot && !prev.dds.empty())
            {
                t.dds = prev.dds;
                t.enabled = prev.enabled;
            }
        w.textures.push_back(std::move(t));
    }
    w.slot = 0;
}
void shader_render_reference(ShaderWorkspace &w, const fs::path &path, const std::string &family)
{
    shader_apply_reference(w, read(path), family, path_text(path.filename(), false));
}
void shader_load_library(State &s, ShaderWorkspace &w, int index, bool adopt = true);
J shader_material_request(State &s, ShaderWorkspace &w, bool pack)
{
    J req;
    req.SetObject();
    auto &a = req.GetAllocator();
    auto get = [&](const char *name) {
        return shader_field(s, name) ? shader_value(s, name) : std::string{};
    };
    for (auto p :
         {std::pair{"output", get("output")}, std::pair{"package", get("package")},
          std::pair{"material", get("material")}, std::pair{"type", get("type")}, std::pair{"shader", get("shaderset")},
          std::pair{"uber", get("uber")}, std::pair{"repak", effective_pack_tool(s)},
          std::pair{"source", w.fields["particle-source"]},
          std::pair{"fog", w.fields["particle-fog"].empty() ? std::string("height") : w.fields["particle-fog"]}})
        shader_string(req, a, p.first, p.second);
    req.AddMember("pack", pack, a);
    req.AddMember("clip", w.fields["particle-clip"] == "true", a);
    V textures(rapidjson::kArrayType);
    for (auto &t : w.textures)
        if (t.enabled && !t.dds.empty())
        {
            V row(rapidjson::kObjectType);
            row.AddMember("slot", t.slot, a);
            shader_string(row, a, "role", t.role);
            shader_string(row, a, "dds", t.dds);
            textures.PushBack(row, a);
        }
    req.AddMember("textures", textures, a);
    J state;
    state.Parse(w.renderState.c_str());
    if (state.HasParseError() || !state.IsObject())
        throw Error("The text of the render states has a mistake. Correct it, or use Reset to the game material.");
    V stateCopy;
    stateCopy.CopyFrom(state, a);
    req.AddMember("state", stateCopy, a);
    V tint(rapidjson::kArrayType);
    for (int i = 0; i < 4; ++i)
    {
        auto text = w.fields["tint" + std::to_string(i)];
        J n;
        n.Parse(text.empty() ? "1" : text.c_str());
        if (n.HasParseError() || !n.IsNumber())
            throw Error("The tint needs 4 numbers.");
        tint.PushBack(n.GetDouble(), a);
    }
    req.AddMember("tint", tint, a);
    V passes(rapidjson::kArrayType);
    for (int i = 0; i < 5; ++i)
        passes.PushBack(V(w.fields["pass" + std::to_string(i)].c_str(), a), a);
    req.AddMember("passes", passes, a);
    return req;
}
/* ---------------------------------------------------------------- commands (header, palette, cards) */
std::string shader_guess_role(const std::string &path)
{
    const auto stem = lower(path_text(path_utf8(path).stem()));
    for (auto [k, r] : {std::pair{"_nml", "normal"}, std::pair{"_normal", "normal"}, std::pair{"_gls", "gloss"},
                        std::pair{"_gloss", "gloss"}, std::pair{"_spc", "specular"}, std::pair{"_spec", "specular"},
                        std::pair{"_ao", "ao"}, std::pair{"_cav", "cavity"}, std::pair{"_ems", "emissive"},
                        std::pair{"_emis", "emissive"}, std::pair{"_detail", "detail"}, std::pair{"_col", "albedo"},
                        std::pair{"_albedo", "albedo"}, std::pair{"_diffuse", "albedo"}})
        if (stem.find(k) != std::string::npos)
            return r;
    return "albedo";
}
std::string *shader_special_slot(State &s, ShaderWorkspace &w)
{
    if (w.materialTab == 1)
        return &w.fields["particle-source"];
    // Tab 3 is the TF|2 conversion state the RePort Materials lane may still drive; the designer never selects it.
    if (w.materialTab == 3 && shader_field(s, "albedo"))
        return &shader_value(s, "albedo");
    return nullptr;
}
void shader_assign_texture(State &s, ShaderWorkspace &w, const std::string &path)
{
    if (auto *special = shader_special_slot(s, w))
    {
        *special = path;
        w.slot = 0;
        return;
    }
    const auto role = shader_guess_role(path);
    for (size_t i = 0; i < w.textures.size(); ++i)
        if (w.textures[i].dds.empty() && w.textures[i].role == role)
        {
            w.textures[i].dds = path;
            w.slot = int(i);
            return;
        }
    if (w.slot >= 0 && w.slot < int(w.textures.size()) && w.textures[w.slot].dds.empty())
    {
        w.textures[w.slot].dds = path;
        return;
    }
    for (size_t i = 0; i < w.textures.size(); ++i)
        if (w.textures[i].dds.empty())
        {
            w.textures[i].dds = path;
            w.slot = int(i);
            return;
        }
    if (w.materialTab == 0)
    {
        ShaderWorkspace::Texture t;
        t.slot = w.textures.empty() ? 0 : w.textures.back().slot + 1;
        t.role = role;
        t.dds = path;
        w.textures.push_back(t);
        w.slot = int(w.textures.size()) - 1;
    }
}
// A folder that is not there yet: `folder` itself, else the same name with the next free number.
std::string md_free_folder(const fs::path &folder)
{
    std::error_code ec;
    auto free = folder;
    for (int n = 2; fs::exists(free, ec); ++n)
    {
        free = folder;
        free += "_" + std::to_string(n);
    }
    return path_text(free, false);
}
/* Fills in for 1 save what the person left empty: the package takes the name of the material, the folder is a new one
   in RUT's projects. A folder that has a project already is never written again, so the next save goes beside it. */
struct MdSaveTarget
{
    std::vector<std::pair<std::string *, std::string>> before;
    explicit MdSaveTarget(State &s)
    {
        if (!shader_field(s, "material") || !shader_field(s, "package") || !shader_field(s, "output"))
            return;
        const auto &material = shader_value(s, "material");
        const auto name = material.substr(material.find_last_of("/\\") + 1);
        if (name.empty())
            throw Error("Give the material a name first.");
        auto &package = shader_value(s, "package"), &output = shader_value(s, "output");
        before = {{&package, package}, {&output, output}};
        if (package.empty())
            package = name;
        output = md_free_folder(output.empty() ? rsr::workspace_root() / "projects" / "materials" / path_utf8(name)
                                               : path_utf8(output));
    }
    ~MdSaveTarget()
    {
        for (auto &[field, text] : before)
            *field = text;
    }
};
// Save and Pack into RPAKs run the create/particle/opaque paths with the slot files as they are.
void shader_save_material(State &s, ShaderWorkspace &w, bool pack)
{
    const int tab = w.materialTab;
    if (tab != 1)
        for (const char *name : {"shaderset", "uber"})
            if (shader_field(s, name) && shader_value(s, name).empty())
                throw Error(std::string("Saving needs the ") +
                            (name[0] == 's' ? "shader set (.msw)" : "parameter file (.uber)") +
                            " of the material. Export the material in ReSearch, then choose File under Shader and "
                            "pick the exported files.");
    const MdSaveTarget target(s);
    if (tab == 0)
    {
        auto state = rsr::workspace_root() / "projects" / ("material-state-" + std::to_string(GetTickCount64()) + ".json");
        J parsed;
        parsed.Parse(w.renderState.c_str());
        if (parsed.HasParseError() || !parsed.IsObject())
            throw Error("The text of the render states has a mistake. Correct it, or use Reset to the game material.");
        write(state, w.renderState);
        shader_value(s, "state") = path_text(state, false);
        std::string textures;
        for (auto &t : w.textures)
            if (t.enabled && !t.dds.empty())
            {
                if (!textures.empty())
                    textures += ' ';
                textures += std::to_string(t.slot) + " \"" + t.role + "\" \"" + t.dds + "\"";
            }
        shader_value(s, "texture") = textures;
    }
    if (tab == 0 || tab == 3)
    {
        shader_value(s, "pack") = pack ? "true" : "false";
        shader_value(s, "repak") = pack ? effective_pack_tool(s) : "";
        enqueue(s, arguments(s));
    }
    else
    {
        auto req = shader_material_request(s, w, pack);
        shader_request(s, tab == 1 ? "particle" : "opaque", req);
    }
}
/* ---------------------------------------------------------------- material designer (P8): documents */
struct MaterialDesigner
{
    std::string shaderBuild, shaderDesign, pendingUber; // last designed-shader build report, its design, uber edits
    std::string savedWork; // design text as last saved or opened, to tell unsaved work apart
};
MaterialDesigner &material_designer()
{
    static MaterialDesigner d;
    return d;
}
/* ---------------------------------------------------------------- material design document (resource-material-design-v1) */
ShaderLibraryItem *shader_current_reference(ShaderWorkspace &w); // material_designer_ui.inl
std::string shader_guid_text(std::uint64_t guid);                 // material_designer_ui.inl
const char *const md_flow_ids[] = {"material", "particle", "opaque"};
std::string md_shader_kind(State &s, ShaderWorkspace &w)
{
    auto &k = w.fields["shader-kind"];
    if (k.empty())
        k = shader_field(s, "shaderset") && !shader_value(s, "shaderset").empty() ? "file" : "game";
    return k;
}
std::string md_design_json(State &s, ShaderWorkspace &w)
{
    auto &d = material_designer();
    J doc;
    doc.SetObject();
    auto &a = doc.GetAllocator();
    auto get = [&](const char *name) {
        return shader_field(s, name) ? shader_value(s, name) : std::string{};
    };
    shader_string(doc, a, "schema", "resource-material-design-v1");
    shader_string(doc, a, "flow", md_flow_ids[std::clamp(w.materialTab, 0, 2)]);
    shader_string(doc, a, "package", get("package"));
    shader_string(doc, a, "material", get("material"));
    shader_string(doc, a, "type", get("type"));
    V shader(rapidjson::kObjectType);
    const auto kind = md_shader_kind(s, w);
    shader_string(shader, a, "kind", kind);
    if (kind == "game")
    {
        if (auto *ref = shader_current_reference(w))
        {
            shader_string(shader, a, "guid", shader_guid_text(ref->guid));
            shader_string(shader, a, "path", ref->label);
        }
    }
    else
        shader_string(shader, a, "path", get("shaderset"));
    if (kind == "design" && !d.shaderDesign.empty())
    {
        J design;
        design.Parse(d.shaderDesign.c_str());
        if (!design.HasParseError())
        {
            V copy;
            copy.CopyFrom(design, a);
            shader.AddMember("design", copy, a);
        }
    }
    doc.AddMember("shader", shader, a);
    V uber(rapidjson::kObjectType);
    if (shader_has_fields(w))
        for (auto &f : w.uberDoc["fields"].GetArray())
            if (!str(f, "name").empty() && f.HasMember("value"))
            {
                V v;
                v.CopyFrom(f["value"], a);
                uber.AddMember(V(str(f, "name").c_str(), a), v, a);
            }
    doc.AddMember("uber_edits", uber, a);
    J state;
    state.Parse(w.renderState.c_str());
    V stateCopy(rapidjson::kObjectType);
    if (!state.HasParseError() && state.IsObject())
        stateCopy.CopyFrom(state, a);
    doc.AddMember("state", stateCopy, a);
    V slots(rapidjson::kArrayType);
    auto slot = [&](int key, const std::string &role, const std::string &dds, std::uint64_t guid, bool enabled) {
        V row(rapidjson::kObjectType);
        row.AddMember("slot", key, a);
        shader_string(row, a, "role", role);
        row.AddMember("enabled", enabled, a);
        V source(rapidjson::kObjectType);
        if (!dds.empty())
        {
            shader_string(source, a, "kind", "dds");
            shader_string(source, a, "path", dds);
        }
        else if (guid)
        {
            shader_string(source, a, "kind", "game");
            shader_string(source, a, "guid", shader_guid_text(guid));
        }
        row.AddMember("source", source, a);
        slots.PushBack(row, a);
    };
    if (auto *special = shader_special_slot(s, w))
        slot(-1, "albedo", *special, 0, true);
    else
        for (const auto &t : w.textures)
            slot(t.slot, t.role, t.dds, t.guid, t.enabled);
    doc.AddMember("slots", slots, a);
    return json(doc);
}
void md_apply_uber(ShaderWorkspace &w)
{
    auto &d = material_designer();
    if (d.pendingUber.empty() || !shader_has_fields(w))
        return;
    J edits;
    edits.Parse(d.pendingUber.c_str());
    d.pendingUber.clear();
    if (edits.HasParseError() || !edits.IsObject())
        return;
    auto &a = w.uberDoc.GetAllocator();
    for (auto &f : w.uberDoc["fields"].GetArray())
        if (const auto name = str(f, "name"); !name.empty() && edits.HasMember(name.c_str()))
        {
            V v;
            v.CopyFrom(edits[name.c_str()], a);
            if (f.HasMember("value"))
                f["value"] = v;
            else
                f.AddMember("value", v, a);
        }
}
/* Switches the designer flow (0 material, 1 particle, 2 opaque). Material and opaque keep their own slot lists, so the
   list in w.textures is parked in the flow it belongs to and the target flow's list is restored; every caller that
   changes the flow, the workflow control as well as opened designs and shaders, goes through here. */
void md_set_flow(ShaderWorkspace &w, int tab)
{
    tab = std::clamp(tab, 0, int(std::size(md_flow_ids)) - 1);
    w.materialTab = tab;
    if (tab == w.lastTab)
        return;
    if (w.lastTab >= 0)
    {
        if (w.lastTab == 0 || w.lastTab == 2)
            w.textures.swap(w.lastTab == 0 ? w.materialTextures : w.opaqueTextures);
        if (tab == 0 || tab == 2)
            w.textures.swap(tab == 0 ? w.materialTextures : w.opaqueTextures);
        w.fields["slot-report"].clear();
    }
    w.lastTab = tab;
    w.slot = 0;
}
// The designer authors through the catalog "materials" tool's create action; both are found by id.
int md_bind_catalog(State &s)
{
    const int tool = catalog_tool_index(s, "materials");
    if (tool < 0)
        return -1;
    const auto &actions = s.catalog["tools"][tool]["actions"];
    int create = -1;
    for (unsigned i = 0; i < actions.Size(); ++i)
        if (str(actions[i], "id") == "create")
            create = int(i);
    if (create < 0)
        return -1;
    if (s.tool != tool || s.action != create)
    {
        s.tool = tool;
        select_action(s, unsigned(create));
    }
    return create;
}
void md_load_design(State &s, ShaderWorkspace &w, const V &doc)
{
    auto &d = material_designer();
    const auto flow = str(doc, "flow");
    int tab = w.materialTab;
    for (int i = 0; i < int(std::size(md_flow_ids)); ++i)
        if (flow == md_flow_ids[i])
            tab = i;
    md_set_flow(w, tab);
    auto set = [&](const char *name) {
        if (doc.HasMember(name) && doc[name].IsString() && shader_field(s, name))
            shader_value(s, name) = doc[name].GetString();
    };
    set("package");
    set("material");
    set("type");
    if (doc.HasMember("state") && doc["state"].IsObject())
        w.renderState = json(doc["state"]);
    if (doc.HasMember("shader") && doc["shader"].IsObject())
    {
        const auto &sh = doc["shader"];
        w.fields["shader-kind"] = str(sh, "kind");
        if (shader_field(s, "shaderset"))
            shader_value(s, "shaderset") = w.fields["shader-kind"] == "game" ? std::string{} : str(sh, "path");
        d.shaderDesign = sh.HasMember("design") ? json(sh["design"]) : std::string{};
    }
    if (doc.HasMember("uber_edits") && doc["uber_edits"].IsObject())
        d.pendingUber = json(doc["uber_edits"]);
    std::vector<ShaderWorkspace::Texture> textures;
    if (doc.HasMember("slots") && doc["slots"].IsArray())
        for (auto &row : doc["slots"].GetArray())
        {
            if (!row.HasMember("slot") || !row["slot"].IsInt())
                continue;
            ShaderWorkspace::Texture t;
            t.slot = row["slot"].GetInt();
            t.role = str(row, "role").empty() ? std::string("texture") : str(row, "role");
            t.enabled = !row.HasMember("enabled") || !row["enabled"].IsBool() || row["enabled"].GetBool();
            if (row.HasMember("source") && row["source"].IsObject())
            {
                const auto &src = row["source"];
                const auto kind = str(src, "kind");
                if (kind == "dds")
                    t.dds = str(src, "path");
                else if (kind == "game")
                    t.guid = std::strtoull(str(src, "guid").c_str(), nullptr, 0);
            }
            if (t.slot == -1)
                w.fields["particle-source"] = t.dds;
            else
                textures.push_back(std::move(t));
        }
    if (w.materialTab != 1)
        w.textures = std::move(textures);
    w.slot = 0;
    md_apply_uber(w);
    d.savedWork = md_design_json(s, w);
}
// False when no file was chosen.
bool md_save_design(State &s, ShaderWorkspace &w)
{
    const auto picked = pick(false, true);
    if (picked.empty())
        return false;
    const auto text = md_design_json(s, w);
    write(path_utf8(picked), text);
    material_designer().savedWork = text;
    return true;
}
bool md_unsaved(State &s, ShaderWorkspace &w);
// Asked before the open material is replaced or RUT closes. False keeps it.
bool md_confirm_leave(State &s, ShaderWorkspace &w, HWND owner)
{
    if (!md_unsaved(s, w))
        return true;
    const int answer = rsr::dialogs::message(owner, L"The material has unsaved changes. Save them first?", L"ReDesign",
                                             MB_YESNOCANCEL | MB_ICONQUESTION);
    return answer == IDYES ? md_save_design(s, w) : answer == IDNO;
}
// The same question from another page: the design is read from its own tool, whatever page is open.
bool md_confirm_leave_elsewhere(State &s, ShaderWorkspace &w, HWND owner)
{
    const int tool = s.tool, action = s.action;
    bool leave = false;
    try
    {
        leave = md_bind_catalog(s) < 0 || md_confirm_leave(s, w, owner);
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
    s.tool = tool;
    s.action = action;
    return leave;
}
bool material_designer_confirm_close(HWND owner)
{
    auto &s = state();
    if (md_confirm_leave_elsewhere(s, shader_workspace(), owner))
        return true;
    s.page = MaterialsPage;
    s.workspace = true;
    return false;
}
// Header menu commands that need a file dialog, run inside the page's error scope.
void md_run_command(State &s, ShaderWorkspace &w)
{
    auto it = w.fields.find("md-command");
    if (it == w.fields.end() || it->second.empty())
        return;
    const auto command = std::move(it->second);
    it->second.clear();
    if (command == "open-design")
    {
        if (auto picked = pick(); !picked.empty())
        {
            J doc;
            doc.Parse(read(path_utf8(picked)).c_str());
            if (doc.HasParseError() || !doc.IsObject() || str(doc, "schema") != "resource-material-design-v1")
                throw Error("This is not a design. Choose a file that was saved with Save design.");
            if (md_confirm_leave(s, w, GetActiveWindow()))
                md_load_design(s, w, doc);
        }
    }
    else if (command == "save-design")
        md_save_design(s, w);
}

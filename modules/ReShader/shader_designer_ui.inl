// Shader designer (ReShader): author new shaders from the data-driven feature library (rsr/shader_composer.hpp),
// preview the composed surface live, compile, check the ABI against a reflected reference, export and pack.
// Merge 2026-12-19 (research/merge-20261219/SPEC.md). Owner: P6 shader designer UI. Included by
// universal_shader_ui.inl after material_designer_ui.inl. Features, params, ports, families and blend choices come
// only from the library files; nothing here names a feature, family or preset.

/* P8 handoff (material_designer_ui.inl, included earlier); exact SPEC signature. */
void material_designer_open_shader(State &s, const std::string &designBuildJson);

namespace sd = ::rsr::shader_design;

struct ShaderDesignLayer
{
    std::string id, feature, blend;
    std::vector<float> blendOpacity{1.0f}; // layer blend {"mode","opacity"}; live uber param <layer>_blend_opacity
    bool enabled = true;
    std::map<std::string, std::vector<float>> values;    // numeric params (ParamInfo)
    std::map<std::string, std::string> files;            // texture params and other string params
    std::map<std::string, std::string> links;            // input port -> "layer.port"
    std::map<std::string, std::vector<float>> constants; // input port -> constant value
};
enum class ShaderDesignCmd : int
{
    None,
    New,
    Open,
    Save,
    SaveAs,
    OpenReference,
    Compile,
    CheckAbi,
    Export,
    Pack,
    SendToReDesign,
    OpenWork,
    ReloadLibrary
};
struct ShaderDesigner
{
    std::string name = "new_shader", family, designPath, vertex = "reference", package, material;
    std::string referenceJson, referenceLabel; // reference: JSON value (shaderset path string or {rpak, guid})
    std::vector<ShaderDesignLayer> layers;
    std::map<std::string, std::string> outputs; // RutSurface member -> "layer.port"
    int selected = -1, bottomTab = 0, hlslView = 0, mesh = 0;
    bool bottom = false, sync = false; // bottom: the Code panel
    unsigned rev = 1, composedRev = 0, pendingRev = 0;
    std::shared_ptr<const sd::Composed> composed;
    std::future<std::shared_ptr<const sd::Composed>> pending;
    std::shared_ptr<const MaterialPreviewProgram> program;
    std::string abiJson, abiError, reflectFor;
    /* Worker job in flight (shader-native design-reflect or design-build). */
    std::string jobKind, jobOutput;
    bool jobActive = false, buildAfterReflect = false;
    bool pickMaterial = false; // show the list of game materials to start from
    bool useWhenBuilt = false; // Use on a material was pressed before the shader was compiled
    unsigned builtRev = 0;     // the revision that was compiled last
    std::string autoOutput;    // report of the last automatic compile that nothing else uses
    double jobIdle = 0;
    std::string buildReport, buildError, buildOutput;
    ShaderDesignCmd cmd = ShaderDesignCmd::None;
    char filter[64]{};
    std::string hlslCache;
    const void *hlslFor = nullptr;
    int hlslForView = -1;
};
ShaderDesigner &shader_designer()
{
    static ShaderDesigner d;
    return d;
}

/* ---------------------------------------------------------------- library lookups */
const sd::FeatureInfo *shader_design_feature(const std::string &id)
{
    for (const auto &f : sd::library().features)
        if (f.id == id)
            return &f;
    return nullptr;
}
const sd::FamilyInfo *shader_design_family(const std::string &id)
{
    for (const auto &f : sd::library().families)
        if (f.id == id)
            return &f;
    return nullptr;
}
int shader_design_components(const std::string &type)
{
    if (type == "float2")
        return 2;
    if (type == "float3" || type == "color3")
        return 3;
    if (type == "float4" || type == "color4")
        return 4;
    return type == "texture" ? 0 : 1;
}
/* Layer blend choices: enum options of library params named "blend" (data, never a list in code). */
const std::vector<std::string> &shader_design_blend_options()
{
    static std::vector<std::string> options;
    static const sd::Library *built = nullptr;
    if (built != &sd::library() || options.empty())
    {
        built = &sd::library();
        options.clear();
        for (const auto &f : sd::library().features)
            for (const auto &p : f.params)
                if (p.name == "blend" && p.ui == "enum")
                    for (const auto &o : p.options)
                        if (std::find(options.begin(), options.end(), o) == options.end())
                            options.push_back(o);
    }
    return options;
}
fs::path shader_design_work(const ShaderDesigner &d)
{
    /* The tutorial's practice designs build inside its own folder. */
    if (!d.designPath.empty() && rsr::ui::tutorial::in_workspace(path_utf8(d.designPath)))
        return rsr::ui::tutorial::workspace() / "reshader" / "work" /
               (d.name.empty() ? std::string("unnamed") : d.name);
    return rsr::workspace_root() / "projects" / "shader-design" / (d.name.empty() ? std::string("unnamed") : d.name);
}
bool shader_design_name_valid(const std::string &name)
{
    if (name.empty() || name[0] < 'a' || name[0] > 'z')
        return false;
    for (char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            return false;
    return true;
}
int shader_design_name_filter(ImGuiInputTextCallbackData *data)
{
    auto c = data->EventChar;
    if (c >= 'A' && c <= 'Z')
        data->EventChar = c - 'A' + 'a';
    c = data->EventChar;
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ? 0 : 1;
}

/* ---------------------------------------------------------------- design document (resource-shader-design-v1) */
V shader_design_number(const std::vector<float> &v, const std::string &type, J::AllocatorType &a)
{
    if (v.size() == 1)
    {
        if (type == "bool")
            return V(v[0] != 0);
        if (type == "int")
            return V(int(std::lround(v[0])));
        return V(double(v[0]));
    }
    V arr(rapidjson::kArrayType);
    for (float f : v)
        arr.PushBack(V(double(f)), a);
    return arr;
}
std::string shader_design_json(const ShaderDesigner &d)
{
    J doc;
    doc.SetObject();
    auto &a = doc.GetAllocator();
    doc.AddMember("schema", "resource-shader-design-v1", a);
    doc.AddMember("name", V(d.name.c_str(), a), a);
    doc.AddMember("family", V(d.family.c_str(), a), a);
    if (!d.referenceJson.empty())
    {
        J r;
        r.Parse(d.referenceJson.c_str());
        if (!r.HasParseError())
            doc.AddMember("reference", V(r, a), a);
    }
    V layers(rapidjson::kArrayType);
    for (const auto &l : d.layers)
    {
        const auto *f = shader_design_feature(l.feature);
        V o(rapidjson::kObjectType), params(rapidjson::kObjectType), inputs(rapidjson::kObjectType);
        o.AddMember("id", V(l.id.c_str(), a), a);
        o.AddMember("feature", V(l.feature.c_str(), a), a);
        o.AddMember("enabled", l.enabled, a);
        if (!l.blend.empty())
        {
            V blend(rapidjson::kObjectType);
            blend.AddMember("mode", V(l.blend.c_str(), a), a);
            blend.AddMember("opacity", l.blendOpacity.empty() ? 1.0f : l.blendOpacity.front(), a);
            o.AddMember("blend", blend, a);
        }
        for (const auto &[k, v] : l.values)
        {
            std::string type = "float";
            if (f)
                for (const auto &p : f->params)
                    if (p.name == k)
                        type = p.type;
            params.AddMember(V(k.c_str(), a), shader_design_number(v, type, a), a);
        }
        for (const auto &[k, v] : l.files)
            params.AddMember(V(k.c_str(), a), V(v.c_str(), a), a);
        for (const auto &[k, v] : l.links)
            inputs.AddMember(V(k.c_str(), a), V(v.c_str(), a), a);
        for (const auto &[k, v] : l.constants)
            inputs.AddMember(V(k.c_str(), a), shader_design_number(v, "float", a), a);
        o.AddMember("params", params, a);
        o.AddMember("inputs", inputs, a);
        layers.PushBack(o, a);
    }
    doc.AddMember("layers", layers, a);
    V outputs(rapidjson::kObjectType);
    for (const auto &[k, v] : d.outputs)
        if (!v.empty())
            outputs.AddMember(V(k.c_str(), a), V(v.c_str(), a), a);
    doc.AddMember("outputs", outputs, a);
    return json(doc);
}
bool shader_design_floats(const V &v, std::vector<float> &out)
{
    out.clear();
    if (v.IsNumber())
        out.push_back(float(v.GetDouble()));
    else if (v.IsBool())
        out.push_back(v.GetBool() ? 1.f : 0.f);
    else if (v.IsArray())
        for (const auto &e : v.GetArray())
        {
            if (!e.IsNumber())
                return false;
            out.push_back(float(e.GetDouble()));
        }
    else
        return false;
    return true;
}
std::string shader_design_reference_label(const V &r)
{
    if (r.IsString())
        return shader_file_name(r.GetString());
    if (r.IsObject())
    {
        for (const char *key : {"label", "material", "name"})
            if (!str(r, key).empty())
                return str(r, key);
        return str(r, "rpak") + " " + str(r, "guid");
    }
    return {};
}
/* Loads a design document; returns an error text (empty on success). Unknown features stay as error layers. */
std::string shader_design_load(ShaderDesigner &d, const std::string &text)
{
    J doc;
    doc.Parse(text.c_str());
    if (doc.HasParseError() || !doc.IsObject())
        return "This is not a ReShader file, or it is damaged. Choose a file saved with File, Save.";
    if (str(doc, "schema") != "resource-shader-design-v1")
        return "This file was not made by ReShader. Choose a file saved with File, Save.";
    ShaderDesigner next;
    next.bottom = d.bottom;
    next.mesh = d.mesh;
    next.name = str(doc, "name");
    next.family = str(doc, "family");
    if (doc.HasMember("reference") && !doc["reference"].IsNull())
    {
        next.referenceJson = json(doc["reference"]);
        next.referenceLabel = shader_design_reference_label(doc["reference"]);
    }
    if (doc.HasMember("layers") && doc["layers"].IsArray())
        for (const auto &e : doc["layers"].GetArray())
        {
            if (!e.IsObject())
                continue;
            ShaderDesignLayer l;
            l.id = str(e, "id");
            l.feature = str(e, "feature");
            if (e.HasMember("blend") && e["blend"].IsString())
                l.blend = e["blend"].GetString();
            else if (e.HasMember("blend") && e["blend"].IsObject())
            {
                l.blend = str(e["blend"], "mode");
                if (e["blend"].HasMember("opacity") && e["blend"]["opacity"].IsNumber())
                    l.blendOpacity = {float(e["blend"]["opacity"].GetDouble())};
            }
            l.enabled = !e.HasMember("enabled") || !e["enabled"].IsBool() || e["enabled"].GetBool();
            if (e.HasMember("params") && e["params"].IsObject())
                for (auto m = e["params"].MemberBegin(); m != e["params"].MemberEnd(); ++m)
                {
                    std::vector<float> v;
                    if (m->value.IsString())
                        l.files[m->name.GetString()] = m->value.GetString();
                    else if (shader_design_floats(m->value, v))
                        l.values[m->name.GetString()] = std::move(v);
                }
            if (e.HasMember("inputs") && e["inputs"].IsObject())
                for (auto m = e["inputs"].MemberBegin(); m != e["inputs"].MemberEnd(); ++m)
                {
                    std::vector<float> v;
                    if (m->value.IsString())
                        l.links[m->name.GetString()] = m->value.GetString();
                    else if (shader_design_floats(m->value, v))
                        l.constants[m->name.GetString()] = std::move(v);
                }
            next.layers.push_back(std::move(l));
        }
    if (doc.HasMember("outputs") && doc["outputs"].IsObject())
        for (auto m = doc["outputs"].MemberBegin(); m != doc["outputs"].MemberEnd(); ++m)
            if (m->value.IsString())
                next.outputs[m->name.GetString()] = m->value.GetString();
    next.selected = next.layers.empty() ? -1 : 0;
    next.rev = d.rev + 1;
    if (d.pending.valid())
        d.pending.wait();
    d = std::move(next);
    return {};
}
bool shader_design_tutorial_edit = false; // an edit that the tutorial has not been told about yet
void shader_design_changed(ShaderDesigner &d)
{
    ++d.rev;
    shader_design_tutorial_edit = true;
    d.buildReport.clear();
    d.buildError.clear();
}
void shader_design_set_reference(ShaderDesigner &d, const std::string &referenceJson, const std::string &label)
{
    if (d.referenceJson == referenceJson)
        return;
    d.referenceJson = referenceJson;
    d.referenceLabel = label;
    d.abiJson.clear();
    d.abiError.clear();
    d.reflectFor.clear();
    shader_design_changed(d);
}

/* ---------------------------------------------------------------- layers */
bool shader_design_layer_exists(const ShaderDesigner &d, const std::string &id)
{
    for (const auto &l : d.layers)
        if (l.id == id)
            return true;
    return false;
}
std::string shader_design_port_type(const ShaderDesigner &d, const std::string &link)
{
    const auto dot = link.find('.');
    if (dot == std::string::npos)
        return {};
    for (const auto &l : d.layers)
        if (l.id == link.substr(0, dot))
            if (const auto *f = shader_design_feature(l.feature))
                for (const auto &p : f->outputs)
                    if (p.name == link.substr(dot + 1))
                        return p.type;
    return {};
}
void shader_design_add(ShaderDesigner &d, const sd::FeatureInfo &f)
{
    ShaderDesignLayer l;
    l.feature = f.id;
    std::string base;
    for (char c : f.id)
        base += (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : (std::isalnum((unsigned char)c) ? c : '_');
    if (base.empty() || base[0] < 'a' || base[0] > 'z')
        base = "layer_" + base;
    l.id = base;
    for (int k = 2; shader_design_layer_exists(d, l.id); ++k)
        l.id = base + std::to_string(k);
    for (const auto &p : f.params)
        l.values[p.name] = p.def;
    for (const auto &t : f.textures)
        l.files[t];
    const int at = d.selected >= 0 && d.selected < int(d.layers.size()) ? d.selected + 1 : int(d.layers.size());
    /* Inputs bind to the nearest earlier output of the same type; constants otherwise stay unbound. */
    for (const auto &in : f.inputs)
        for (int i = at - 1; i >= 0 && !l.links.count(in.name); --i)
            if (const auto *pf = shader_design_feature(d.layers[i].feature))
                for (const auto &out : pf->outputs)
                    if (out.type == in.type)
                    {
                        l.links[in.name] = d.layers[i].id + "." + out.name;
                        break;
                    }
    /* Outputs named like a surface member the family consumes bind when that member is still free. */
    if (const auto *fam = shader_design_family(d.family))
        for (const auto &out : f.outputs)
            if (std::find(fam->surface_outputs.begin(), fam->surface_outputs.end(), out.name) !=
                    fam->surface_outputs.end() &&
                d.outputs[out.name].empty())
                d.outputs[out.name] = l.id + "." + out.name;
    d.layers.insert(d.layers.begin() + at, std::move(l));
    d.selected = at;
    shader_design_changed(d);
}
void shader_design_remove(ShaderDesigner &d, int index)
{
    if (index < 0 || index >= int(d.layers.size()))
        return;
    const std::string prefix = d.layers[index].id + ".";
    d.layers.erase(d.layers.begin() + index);
    for (auto &l : d.layers)
        for (auto it = l.links.begin(); it != l.links.end();)
            it = it->second.starts_with(prefix) ? l.links.erase(it) : std::next(it);
    for (auto &[k, v] : d.outputs)
        if (v.starts_with(prefix))
            v.clear();
    d.selected = std::min(index, int(d.layers.size()) - 1);
    shader_design_changed(d);
}
/* Texture file for a composed binding: "<layer>_<param>" or "<layer>.<param>", else a unique param name. */
std::string shader_design_texture_file(const ShaderDesigner &d, const std::string &binding)
{
    for (const auto &l : d.layers)
        for (const auto &[name, path] : l.files)
            if (binding == l.id + "_" + name || binding == l.id + "." + name)
                return path;
    for (const auto &l : d.layers)
        for (const auto &[name, path] : l.files)
            if (binding == name)
                return path;
    return {};
}

/* ---------------------------------------------------------------- compose (async; live preview program) */
void shader_design_program(ShaderDesigner &d)
{
    d.program.reset();
    if (!d.composed || d.composed->preview_hlsl.empty())
        return;
    const auto &c = *d.composed;
    auto p = std::make_shared<MaterialPreviewProgram>();
    p->hlsl = c.preview_hlsl;
    p->topology_hash = c.topology_hash;
    p->value_hash = c.value_hash;
    p->constants = c.uber_defaults;
    for (const auto &t : c.textures)
    {
        const auto file = shader_design_texture_file(d, t.name);
        if (!file.empty())
            p->texture_files.emplace_back(t.slot, path_utf8(file));
    }
    d.program = std::move(p);
}
void shader_design_compose(ShaderDesigner &d)
{
    if (d.pending.valid())
    {
        if (!d.sync && d.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        d.composed = d.pending.get();
        d.composedRev = d.pendingRev;
        d.hlslFor = nullptr;
        shader_design_program(d);
    }
    if (d.composedRev == d.rev || d.family.empty())
        return;
    d.pendingRev = d.rev;
    d.pending = std::async(std::launch::async, [design = shader_design_json(d), abi = d.abiJson] {
        try
        {
            return std::make_shared<const sd::Composed>(sd::compose(design, abi));
        }
        catch (const std::exception &e)
        {
            auto c = std::make_shared<sd::Composed>();
            c->errors.push_back(e.what());
            return std::shared_ptr<const sd::Composed>(std::move(c));
        }
    });
    if (d.sync)
        shader_design_compose(d);
}
bool shader_design_composed_ok(const ShaderDesigner &d)
{
    return d.composed && d.composedRev == d.rev && d.composed->errors.empty() && !d.composed->game_pixel_hlsl.empty();
}
bool shader_design_exportable(const ShaderDesigner &d)
{
    return shader_design_composed_ok(d) && !d.abiJson.empty() && shader_design_name_valid(d.name) && !d.jobActive;
}

/* Why the shader cannot be exported yet, or an empty text. */
const char *shader_design_blocked(const ShaderDesigner &d)
{
    return !shader_design_name_valid(d.name)      ? "Give the shader a valid name first"
           : d.referenceJson.empty()              ? "Start from a game material first"
           : d.jobActive                          ? "Working. Wait for it to finish"
           : d.layers.empty()                     ? "Add an effect first"
           : d.composed && !d.composed->errors.empty() ? "Fix the error shown in Code first"
           : !d.abiError.empty()                  ? "The game shader could not be read. See Code, Shader details"
           : !shader_design_exportable(d)         ? "The code is being made. Wait a moment"
                                                  : "";
}

/* ---------------------------------------------------------------- worker jobs (shader-native design-reflect/build) */
void shader_design_start(State &s, ShaderDesigner &d, const char *kind, const char *action, const V &request,
                         const std::string &output)
{
    shader_request(s, action, request);
    d.jobKind = kind;
    d.jobOutput = output;
    d.jobActive = true;
    d.jobIdle = 0;
}
void shader_design_reflect(State &s, ShaderDesigner &d)
{
    if (d.referenceJson.empty() || d.jobActive || d.reflectFor == d.referenceJson)
        return;
    d.reflectFor = d.referenceJson;
    char hash[24];
    std::snprintf(hash, sizeof(hash), "%016llx",
                  (unsigned long long)std::hash<std::string>{}(d.referenceJson));
    const auto out = shader_design_work(d) / (std::string("reference-abi-") + hash + ".json");
    std::error_code ec;
    if (fs::exists(out, ec))
    {
        d.abiJson = read(out);
        ++d.rev;
        return;
    }
    fs::create_directories(out.parent_path(), ec);
    J req;
    req.SetObject();
    auto &a = req.GetAllocator();
    J r;
    r.Parse(d.referenceJson.c_str());
    req.AddMember("reference", V(r, a), a);
    req.AddMember("output", V(path_text(out, false).c_str(), a), a);
    shader_design_start(s, d, "reflect", "design-reflect", req, path_text(out, false));
}
/* mode 0 compile and ABI plan into the work folder, 1 export to a chosen folder, 2 pack. */
void shader_design_build(State &s, ShaderDesigner &d, int mode, const std::string &folder = {})
{
    if (!shader_design_exportable(d))
        return;
    const auto work = shader_design_work(d);
    std::error_code ec;
    fs::create_directories(work, ec);
    const auto designFile = work / (d.name + ".shader-design.json");
    write(designFile, shader_design_json(d));
    /* design-build contract: "output" is the report file (rewritten on every run, errors[] on failure); its artifacts go
       to the NEW folder <stem>-build next to it, so every run takes the first unused stem. */
    const auto dir = folder.empty() ? work : path_utf8(folder);
    fs::create_directories(dir, ec);
    const std::string base = d.name + (mode == 2 ? "-pack" : "-build");
    fs::path output;
    for (unsigned n = 0;; ++n)
    {
        const auto stem = n ? base + "-" + std::to_string(n) : base;
        output = dir / (stem + ".json");
        if (!fs::exists(output, ec) && !fs::exists(dir / (stem + "-build"), ec))
            break;
    }
    J req;
    req.SetObject();
    auto &a = req.GetAllocator();
    J r;
    r.Parse(d.referenceJson.c_str());
    req.AddMember("design", V(path_text(designFile, false).c_str(), a), a);
    req.AddMember("family", V(d.family.c_str(), a), a);
    /* No pixel_hlsl: the build composes the saved design itself, so its report carries the composer's textures and
       uber layout (compose.json) and export stays gated by compose export_allowed. */
    req.AddMember("vertex", V(d.vertex.c_str(), a), a);
    req.AddMember("reference", V(r, a), a);
    req.AddMember("output", V(path_text(output, false).c_str(), a), a);
    req.AddMember("package", V((d.package.empty() ? d.name : d.package).c_str(), a), a);
    if (!d.material.empty())
        req.AddMember("material", V(d.material.c_str(), a), a);
    req.AddMember("pack", mode == 2, a);
    req.AddMember("repak", mode == 2, a);
    d.buildReport.clear();
    d.buildError.clear();
    d.buildOutput = path_text(output, false);
    d.builtRev = d.rev;
    shader_design_start(s, d, "build", "design-build", req, d.buildOutput);
}
/* The design-build report written at the request "output" path, or empty while it does not exist yet. */
std::string shader_design_find_report(const std::string &report)
{
    std::error_code ec;
    const auto path = path_utf8(report);
    if (!fs::is_regular_file(path, ec))
        return {};
    try
    {
        const auto text = read(path);
        J doc;
        doc.Parse(text.c_str());
        if (!doc.HasParseError() && doc.IsObject() && str(doc, "schema") == "resource-shader-design-build-v1")
            return text;
    }
    catch (const std::exception &)
    {
    }
    return {};
}
void shader_design_poll(State &s, ShaderDesigner &d)
{
    if (!d.jobActive)
        return;
    if (s.running || !s.queue.empty())
    {
        d.jobIdle = 0;
        return;
    }
    const double now = ImGui::GetTime();
    if (!d.jobIdle)
        d.jobIdle = now;
    std::error_code ec;
    const bool reflect = d.jobKind == "reflect";
    const bool found = reflect ? fs::exists(path_utf8(d.jobOutput), ec) : !shader_design_find_report(d.jobOutput).empty();
    if (!found && now - d.jobIdle < .5) // worker hand-off gap between queue and running
        return;
    d.jobActive = false;
    if (reflect)
    {
        if (found)
        {
            d.abiJson = read(path_utf8(d.jobOutput));
            d.abiError.clear();
            ++d.rev;
        }
        else
        {
            d.abiError = "The game shader could not be read. The log in Code, Shader details says why. Choose the game material again to retry.";
            d.buildAfterReflect = false;
        }
        return;
    }
    d.buildReport = shader_design_find_report(d.jobOutput);
    if (d.buildReport.empty())
    {
        d.buildError = "Compiling stopped before it finished. The log in Code, Shader details says why.";
        return;
    }
    J doc;
    doc.Parse(d.buildReport.c_str());
    if (doc.HasMember("errors") && doc["errors"].IsArray())
        for (const auto &e : doc["errors"].GetArray())
            if (e.IsString())
                d.buildError += std::string(d.buildError.empty() ? "" : "\n") + e.GetString();
}
bool shader_design_build_ok(const ShaderDesigner &d)
{
    return !d.buildReport.empty() && d.buildError.empty() && !d.jobActive && d.builtRev == d.rev;
}
/* Compiles after a change, once no control is held. Each run replaces the files of the automatic run before it. */
void shader_design_auto(State &s, ShaderDesigner &d)
{
    if (d.builtRev == d.rev || d.sync || d.buildAfterReflect || s.running || !s.queue.empty() || ImGui::IsAnyItemActive() ||
        !shader_design_exportable(d))
        return;
    if (!d.autoOutput.empty())
    {
        const auto report = path_utf8(d.autoOutput);
        std::error_code ec;
        fs::remove(report, ec);
        fs::remove_all(report.parent_path() / (report.stem().wstring() + L"-build"), ec);
        d.autoOutput.clear();
    }
    shader_design_build(s, d, 0);
    d.autoOutput = d.buildOutput;
}

/* ---------------------------------------------------------------- reference library (formats/material_references.hpp) */
struct ShaderDesignReference
{
    std::string label, json;
};
/* The shader sets the installed game uses for a material type, each named by a material that uses it. */
const std::vector<ShaderDesignReference> &shader_design_references(const std::string &materialType)
{
    static std::map<std::string, std::vector<ShaderDesignReference>> cache;
    static std::uint64_t version = 0;
    const auto now = material_references_status().version; // first: a read that ends meanwhile is taken next time
    const auto references = material_references();
    if (now != version)
    {
        version = now;
        cache.clear();
        if (references)
            for (const auto &one : *references)
            {
                if (one.shader_package.empty())
                    continue;
                J r;
                r.SetObject();
                auto &a = r.GetAllocator();
                r.AddMember("rpak", V(path_text(one.shader_package).c_str(), a), a);
                r.AddMember("guid", V(shader_guid_text(one.group.shader_set).c_str(), a), a);
                r.AddMember("material", V(one.group.material.c_str(), a), a);
                cache[one.group.family].push_back({one.group.material, json(r)});
            }
    }
    static const std::vector<ShaderDesignReference> none;
    const auto it = cache.find(materialType);
    return it == cache.end() ? none : it->second;
}

/* ---------------------------------------------------------------- handoffs, drops, capture */
/* Opens a design in ReShader: an empty string is File, New, JSON text loads in place, anything else is the
   path of a design file. */
bool shader_design_confirm_clear(State &s, ShaderDesigner &d);
void shader_designer_open(State &s, const std::string &designJson)
{
    auto &d = shader_designer();
    const auto start = designJson.find_first_not_of(" \t\r\n");
    if (start == std::string::npos)
        d.cmd = ShaderDesignCmd::New;
    else if (!shader_design_confirm_clear(s, d))
        return;
    else
        try
        {
            const bool text = designJson[start] == '{';
            const auto error = shader_design_load(d, text ? designJson : read(path_utf8(designJson)));
            if (!error.empty())
                s.error = "Shader: " + error;
            else if (!text)
                d.designPath = designJson;
        }
        catch (const std::exception &e)
        {
            s.error = std::string("Shader: ") + e.what();
        }
    shader_workspace().start = shader_workspace().convert = false;
    switch_module(s, ui::Module::ReShader);
    shader_set_uber_tab(s, false);
}
void shader_designer_drop(State &s, const std::vector<std::string> &paths)
{
    auto &d = shader_designer();
    auto &w = shader_workspace();
    if (w.convert && s.page == ShadersPage)
    {
        for (const auto &path : paths)
            shader_add_job(w, path);
        return;
    }
    w.start = false;
    for (const auto &path : paths)
    {
        const auto ext = lower(path_text(path_utf8(path).extension()));
        if (ext == ".json")
        {
            if (!shader_design_confirm_clear(s, d))
                continue;
            const auto error = shader_design_load(d, read(path_utf8(path)));
            if (error.empty())
                d.designPath = path;
            else
                s.error = std::string(shader_file_name(path)) + ": " + error;
        }
        else if (ext == ".msw")
        {
            J r;
            r.SetString(path.c_str(), r.GetAllocator());
            shader_design_set_reference(d, json(r), shader_file_name(path));
        }
        else if (ext == ".hlsl" || ext == ".hlsli")
        {
            d.vertex = path;
            shader_design_changed(d);
        }
        else if (d.selected >= 0 && d.selected < int(d.layers.size()) && !d.layers[d.selected].files.empty())
        {
            /* Images bind to the selected layer's first free texture parameter, else its first one. */
            auto &files = d.layers[d.selected].files;
            auto it = std::find_if(files.begin(), files.end(), [](const auto &f) { return f.second.empty(); });
            (it == files.end() ? files.begin() : it)->second = path;
            shader_design_changed(d);
        }
        else
            s.error = std::string(shader_file_name(path)) +
                      ": drop a shader (.json), a shader set (.msw), a vertex shader (.hlsl), or a texture while an "
                      "effect with a texture is selected";
    }
}
bool &shader_designer_capture_wait()
{
    static bool wait = false;
    return wait;
}
/* --ui-capture fixtures: variant 0 builds a design from the library itself (first family, features added in
   library order while they bind a still free surface output); variant 1 is the empty designer. */
void shader_designer_capture(int variant)
{
    auto &d = shader_designer();
    if (d.pending.valid())
        d.pending.wait();
    d = ShaderDesigner{};
    d.sync = true;
    auto &w = shader_workspace();
    w.library = w.props = true;
    w.maximized = false;
    if (variant != 0 || sd::library().families.empty())
        return;
    const auto &fam = sd::library().families.front();
    d.family = fam.id;
    d.name = "capture_design";
    for (const auto &f : sd::library().features)
    {
        bool binds = false;
        for (const auto &out : f.outputs)
            binds |= std::find(fam.surface_outputs.begin(), fam.surface_outputs.end(), out.name) !=
                         fam.surface_outputs.end() &&
                     d.outputs[out.name].empty();
        if (binds)
            shader_design_add(d, f);
    }
    (void)wait_material_references();
    const auto &refs = shader_design_references(fam.material_type);
    if (!refs.empty())
        shader_design_set_reference(d, refs.front().json, refs.front().label);
    d.selected = d.layers.empty() ? -1 : 0;
    /* RUT_CAPTURE_OPEN: real files enter through the designer's drop path (design .json, reference shaderset .msw,
       vertex .hlsl, textures onto the selected layer); RUT_CAPTURE_SELECT picks that layer by id or feature.
       Real input reflects its reference through the normal worker job; the library sample alone starts none. */
    if (auto paths = capture_open_paths(); !paths.empty())
    {
        if (const auto wanted = capture_select_env(); !wanted.empty())
            for (size_t i = 0; i < d.layers.size(); ++i)
                if (queue_icontains(d.layers[i].id, wanted.c_str()) ||
                    queue_icontains(d.layers[i].feature, wanted.c_str()))
                {
                    d.selected = int(i);
                    break;
                }
        shader_designer_drop(state(), paths);
        shader_designer_capture_wait() = true;
    }
    else
        d.reflectFor = d.referenceJson; // capture never starts worker jobs
    shader_design_compose(d);
}
/* True while capture input still composes or reflects its reference (cleared when both settle or on error). */
bool shader_designer_capture_loading()
{
    auto &wait = shader_designer_capture_wait();
    const auto &d = shader_designer();
    if (wait && (!state().error.empty() ||
                 (!d.pending.valid() && !d.jobActive && !shader_workspace().previewPending &&
                  (d.referenceJson.empty() || d.reflectFor == d.referenceJson) &&
                  (d.referenceJson.empty() || !d.abiJson.empty() || !d.abiError.empty()))))
        wait = false;
    return wait;
}

/* ---------------------------------------------------------------- commands and palette */
/* False when nothing was saved: no file chosen, or the file could not be written. */
bool shader_design_save(State &s, ShaderDesigner &d, bool as)
{
    std::string path = d.designPath;
    if (as || path.empty())
        path = pick(false, true);
    if (path.empty())
        return false;
    if (lower(path_text(path_utf8(path).extension())) != ".json")
        path += ".json";
    try
    {
        write(path_utf8(path), shader_design_json(d));
        d.designPath = path;
        RSR_TUT_EVENT("reshader.saved");
        return true;
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
    return false;
}
bool shader_design_unsaved(const ShaderDesigner &d);
/* Asked before the open shader is cleared. False keeps it open. */
bool shader_design_confirm_clear(State &s, ShaderDesigner &d)
{
    if (!shader_design_unsaved(d))
        return true;
    const int answer = rsr::dialogs::message(GetActiveWindow(), L"The shader has unsaved changes. Save them first?", L"ReShader",
                                             MB_YESNOCANCEL | MB_ICONQUESTION);
    if (answer == IDYES)
        return shader_design_save(s, d, false);
    return answer == IDNO;
}
/* Closing RUT with an unsaved shader. */
bool shader_design_confirm_close(HWND)
{
    auto &s = state();
    try
    {
        if (shader_design_confirm_clear(s, shader_designer()))
            return true;
    }
    catch (const std::exception &e)
    {
        s.error = std::string("Shader: ") + e.what();
    }
    s.page = ShadersPage;
    s.workspace = true;
    return false;
}
/* Back to no shader and no game material. */
void shader_design_clear(ShaderDesigner &d)
{
    ShaderDesigner next;
    next.rev = d.rev + 1;
    next.autoOutput = d.autoOutput; // still deleted once the next compile replaces it
    if (d.pending.valid())
        d.pending.wait();
    d = std::move(next);
}
void shader_design_run(State &s, ShaderDesigner &d, ShaderWorkspace &w)
{
    const auto cmd = d.cmd;
    d.cmd = ShaderDesignCmd::None;
    switch (cmd)
    {
    case ShaderDesignCmd::New:
        if (shader_design_confirm_clear(s, d))
        {
            shader_design_clear(d);
            w.start = true;
        }
        break;
    case ShaderDesignCmd::Open: {
        const auto p = pick();
        if (!p.empty())
            shader_designer_drop(s, {p});
        break;
    }
    case ShaderDesignCmd::Save:
    case ShaderDesignCmd::SaveAs:
        shader_design_save(s, d, cmd == ShaderDesignCmd::SaveAs);
        break;
    case ShaderDesignCmd::OpenReference: {
        const auto p = pick();
        if (!p.empty())
            shader_designer_drop(s, {p});
        break;
    }
    case ShaderDesignCmd::Compile:
    case ShaderDesignCmd::CheckAbi:
        d.bottom = true;
        d.bottomTab = cmd == ShaderDesignCmd::Compile ? 1 : 2;
        if (d.abiJson.empty())
        {
            d.reflectFor.clear();
            d.buildAfterReflect = true;
            shader_design_reflect(s, d);
        }
        else
            shader_design_build(s, d, 0);
        break;
    case ShaderDesignCmd::Export: {
        const auto folder = shader_design_exportable(d) ? pick(true) : std::string();
        if (!folder.empty())
        {
            d.bottom = true;
            d.bottomTab = 1;
            shader_design_build(s, d, 1, folder);
        }
        break;
    }
    case ShaderDesignCmd::Pack:
        d.bottom = true;
        d.bottomTab = 1;
        shader_design_build(s, d, 2);
        break;
    case ShaderDesignCmd::SendToReDesign:
        if (shader_design_build_ok(d))
        {
            d.autoOutput.clear(); // the material uses these files from now on
            material_designer_open_shader(s, d.buildReport);
        }
        break;
    case ShaderDesignCmd::OpenWork: {
        std::error_code ec;
        fs::create_directories(shader_design_work(d), ec);
        shader_open(path_text(shader_design_work(d) / "x", false), true);
        break;
    }
    case ShaderDesignCmd::ReloadLibrary:
        if (d.pending.valid())
            d.pending.wait();
        sd::reload_library();
        ++d.rev;
        break;
    case ShaderDesignCmd::None:
        break;
    }
    (void)w;
}
void shader_designer_register_palette()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    namespace pal = ui::palette;
    struct Item
    {
        const char *id, *label;
        ShaderDesignCmd cmd;
        ui::Icon icon;
        const char *keywords;
    };
    static const Item items[] = {
        {"reshader.design.new", "New shader", ShaderDesignCmd::New, ui::Icon::Plus, "create design"},
        {"reshader.design.open", "Open shader", ShaderDesignCmd::Open, ui::Icon::Folder, "load json design"},
        {"reshader.design.save", "Save shader", ShaderDesignCmd::Save, ui::Icon::Download, "json"},
        {"reshader.design.save-as", "Save shader as", ShaderDesignCmd::SaveAs, ui::Icon::Download, "json"},
        {"reshader.design.reference", "Start from a shader set file", ShaderDesignCmd::OpenReference, ui::Icon::File,
         "msw reference shaderset"},
        {"reshader.design.compile", "Compile shader", ShaderDesignCmd::Compile, ui::Icon::Play, "build hlsl"},
        {"reshader.design.check-abi", "Check against the game shader", ShaderDesignCmd::CheckAbi, ui::Icon::Check,
         "abi plan verify"},
        {"reshader.design.export", "Export shader files", ShaderDesignCmd::Export, ui::Icon::Download, "msw shaderset"},
        {"reshader.design.pack", "Pack shader into RPAKs", ShaderDesignCmd::Pack, ui::Icon::RePackage, "rpak"},
        {"reshader.design.send", "Use on a material", ShaderDesignCmd::SendToReDesign, ui::Icon::ReDesign,
         "send redesign"},
        {"reshader.design.work", "Open work folder", ShaderDesignCmd::OpenWork, ui::Icon::Folder, ""},
        {"reshader.design.reload", "Reload effects", ShaderDesignCmd::ReloadLibrary, ui::Icon::Refresh,
         "feature library families"}};
    for (const auto &it : items)
    {
        pal::Entry e;
        e.id = it.id;
        e.label = it.label;
        e.group = ui::module_info(ui::Module::ReShader).name;
        e.keywords = it.keywords;
        e.context = "reshader-design";
        e.kind = pal::Kind::Command;
        e.icon = it.icon;
        const auto cmd = it.cmd;
        e.run = [cmd] {
            auto &s = state();
            switch_module(s, ui::Module::ReShader);
            shader_set_uber_tab(s, false);
            shader_workspace().start = shader_workspace().convert = false;
            shader_designer().cmd = cmd;
        };
        if (cmd == ShaderDesignCmd::Export || cmd == ShaderDesignCmd::Pack)
            e.enabled = [] { return shader_design_exportable(shader_designer()); };
        else if (cmd == ShaderDesignCmd::SendToReDesign)
            e.enabled = [] { return shader_design_build_ok(shader_designer()); };
        pal::add(std::move(e));
    }
}

/* ---------------------------------------------------------------- tutorial */
/* Tutorial support (research/tutorials/API.md). Requests that change the design act on practice designs only. */
bool shader_design_unsaved(const ShaderDesigner &d)
{
    if (d.designPath.empty())
        return !d.layers.empty();
    const auto path = path_utf8(d.designPath);
    if (rsr::ui::tutorial::in_workspace(path))
        return false;
    static unsigned rev = 0;
    static std::string checked;
    static fs::file_time_type stamp;
    static bool dirty = false;
    std::error_code ec;
    const auto now = fs::last_write_time(path, ec);
    if (rev == d.rev && checked == d.designPath && stamp == now)
        return dirty;
    rev = d.rev;
    checked = d.designPath;
    stamp = now;
    dirty = true; // a missing or unreadable file means that the open design exists only here
    try
    {
        ShaderDesigner saved;
        if (shader_design_load(saved, read(path)).empty())
            dirty = shader_design_json(saved) != shader_design_json(d);
    }
    catch (const std::exception &)
    {
    }
    return dirty;
}
void shader_design_tutorial(State &s, ShaderDesigner &d, ShaderWorkspace &w)
{
    namespace tut = rsr::ui::tutorial;
    if (!tut::g_live)
    {
        shader_design_tutorial_edit = false;
        shader_view_tutorial(w);
        return;
    }
    const auto keep_view = [&d, &w] {
        tut::on_exit([&d, &w, library = w.library, props = w.props, maximized = w.maximized, bottom = d.bottom,
                      tab = d.bottomTab, mesh = d.mesh, flat = w.flat, grid = w.grid, start = w.start,
                      convert = w.convert] {
            w.library = library;
            w.props = props;
            w.maximized = maximized;
            d.bottom = bottom;
            d.bottomTab = tab;
            d.mesh = mesh;
            w.flat = flat;
            w.grid = grid;
            w.start = start;
            w.convert = convert;
        });
    };
    shader_view_tutorial(w);
    const auto show = [&](const std::string &part, bool on) {
        const bool all = part == "all";
        w.start = part == "start" && on;
        w.convert = part == "convert" && on;
        if (all || part == "library")
            w.library = on;
        if (all || part == "properties")
            w.props = on;
        /* The Code panel takes the place of the effects and of the settings. */
        if (part == "code" || on)
            d.bottom = part == "code" && on;
        if (on)
            w.maximized = false;
    };
    if (const char *arg = RSR_TUT_REQUEST("reshader.show"))
    {
        keep_view();
        show(arg, true);
    }
    if (const char *arg = RSR_TUT_REQUEST("reshader.hide"))
    {
        keep_view();
        show(arg, false);
    }
    if (const char *arg = RSR_TUT_REQUEST("reshader.tab"))
    {
        keep_view();
        const std::string tab = arg;
        d.bottomTab = tab == "compile" ? 1 : tab == "abi" ? 2 : tab == "uber" ? 3 : 0;
        show("code", true);
    }
    if (RSR_TUT_DO("reshader.clear_filter"))
        d.filter[0] = 0;
    if (!d.jobActive && !shader_design_unsaved(d)) // a running worker job still belongs to the open design
        if (const char *arg = RSR_TUT_REQUEST("reshader.load_example"))
        {
            tut::on_exit([&d, design = shader_design_json(d), path = d.designPath, vertex = d.vertex,
                          package = d.package, material = d.material, selected = d.selected] {
                shader_design_load(d, design);
                d.designPath = path;
                d.vertex = vertex;
                d.package = package;
                d.material = material;
                d.selected = std::min(selected, int(d.layers.size()) - 1);
            });
            shader_designer_drop(s, {path_text(tut::example(arg), false)});
        }
    const bool practice = !d.designPath.empty() && tut::in_workspace(path_utf8(d.designPath));
    auto *layer = d.selected >= 0 && d.selected < int(d.layers.size()) ? &d.layers[d.selected] : nullptr;
    if (const char *arg = RSR_TUT_REQUEST("reshader.select_layer"))
    {
        for (int i = 0; i < int(d.layers.size()); ++i)
            if (d.layers[i].id == arg)
                d.selected = i;
        keep_view();
        show("properties", true);
    }
    if (const char *arg = RSR_TUT_REQUEST("reshader.set_name"); arg && practice)
    {
        d.name = arg;
        shader_design_changed(d);
    }
    if (const char *arg = RSR_TUT_REQUEST("reshader.load_reference"); arg && practice)
        shader_designer_drop(s, {path_text(tut::example(arg), false)});
    if (const char *arg = RSR_TUT_REQUEST("reshader.set_texture"); arg && practice && layer && !layer->files.empty())
        shader_designer_drop(s, {path_text(tut::example(arg), false)});
    /* "name=1,2": the values of a parameter of the selected layer; the name alone is its default. */
    const auto split = [](const char *text) {
        const std::string all = text;
        const auto at = all.find('=');
        std::vector<float> v;
        if (at != std::string::npos)
        {
            float parsed[4]{};
            const int n = shader_parse_floats(all.c_str() + at + 1, parsed, 4);
            v.assign(parsed, parsed + n);
        }
        return std::pair{all.substr(0, at), v};
    };
    if (const char *arg = RSR_TUT_REQUEST("reshader.set_param"); arg && practice && layer)
    {
        auto [name, v] = split(arg);
        if (name == "blend_opacity" && !v.empty())
        {
            layer->blendOpacity = v;
            shader_design_changed(d);
        }
        else if (const auto *f = shader_design_feature(layer->feature))
            for (const auto &p : f->params)
                if (p.name == name)
                {
                    layer->values[name] = v.empty() ? p.def : v;
                    shader_design_changed(d);
                }
    }
    if (const char *arg = RSR_TUT_REQUEST("reshader.set_constant"); arg && practice && layer)
    {
        auto [name, v] = split(arg);
        if (auto it = layer->constants.find(name); it != layer->constants.end() && !v.empty())
        {
            it->second = v;
            shader_design_changed(d);
        }
    }
    /* 1 event per finished edit: a drag or a typed value counts when the widget is released. */
    if (shader_design_tutorial_edit && !ImGui::IsAnyItemActive())
    {
        shader_design_tutorial_edit = false;
        RSR_TUT_EVENT("reshader.changed");
    }
    const auto open = [&d](const char *file) {
        return !d.designPath.empty() && path_utf8(d.designPath) == tut::example(file);
    };
    const auto any_layer = [&d](auto test) { return std::any_of(d.layers.begin(), d.layers.end(), test); };
    RSR_TUT_STATE("reshader.idle", !d.jobActive);
    RSR_TUT_STATE("reshader.unsaved", shader_design_unsaved(d));
    RSR_TUT_STATE("reshader.example.start", open("reshader/start.json"));
    RSR_TUT_STATE("reshader.example.layers", open("reshader/layers.json"));
    RSR_TUT_STATE("reshader.example.links", open("reshader/links.json"));
    RSR_TUT_STATE("reshader.example.texture", open("reshader/texture.json"));
    RSR_TUT_STATE("reshader.example.motion", open("reshader/motion.json"));
    RSR_TUT_STATE("reshader.example.finished", open("reshader/finished.json"));
    RSR_TUT_STATE("reshader.has_family", !d.family.empty());
    RSR_TUT_STATE("reshader.has_layers", !d.layers.empty());
    RSR_TUT_STATE("reshader.output_bound", std::any_of(d.outputs.begin(), d.outputs.end(),
                                                       [](const auto &o) { return !o.second.empty(); }));
    RSR_TUT_STATE("reshader.layer_off", any_layer([](const auto &l) { return !l.enabled; }));
    RSR_TUT_STATE("reshader.layers_all_on", !any_layer([](const auto &l) { return !l.enabled; }));
    RSR_TUT_STATE("reshader.has_blend", any_layer([](const auto &l) { return !l.blend.empty(); }));
    RSR_TUT_STATE("reshader.has_constant", any_layer([](const auto &l) { return !l.constants.empty(); }));
    RSR_TUT_STATE("reshader.has_texture", any_layer([](const auto &l) {
        return std::any_of(l.files.begin(), l.files.end(), [](const auto &f) { return !f.second.empty(); });
    }));
    RSR_TUT_STATE("reshader.filter_empty", !d.filter[0]);
    RSR_TUT_STATE("reshader.cube", d.mesh == 1);
    RSR_TUT_STATE("reshader.maximized", w.maximized);
    RSR_TUT_STATE("reshader.not_maximized", !w.maximized);
    RSR_TUT_STATE("reshader.library_hidden", !w.library);
    RSR_TUT_STATE("reshader.library_shown", w.library);
    RSR_TUT_STATE("reshader.code_hidden", !d.bottom);
    RSR_TUT_STATE("reshader.code_shown", d.bottom);
    RSR_TUT_STATE("reshader.name_bad", !shader_design_name_valid(d.name));
    RSR_TUT_STATE("reshader.name_ok", shader_design_name_valid(d.name));
    RSR_TUT_STATE("reshader.code_surface", d.hlslView == 0);
    RSR_TUT_STATE("reshader.code_game", d.hlslView == 1);
    RSR_TUT_STATE("reshader.code_preview", d.hlslView == 2);
    RSR_TUT_STATE("reshader.tab_compile", d.bottom && d.bottomTab == 1);
    RSR_TUT_STATE("reshader.tab_abi", d.bottom && d.bottomTab == 2);
    RSR_TUT_STATE("reshader.tab_uber", d.bottom && d.bottomTab == 3);
    RSR_TUT_STATE("reshader.reference_loaded", !d.abiJson.empty() && !d.jobActive);
    const bool built = !d.jobActive && (!d.buildReport.empty() || !d.buildError.empty());
    RSR_TUT_STATE("reshader.build_done", built);
    RSR_TUT_STATE("reshader.exported", built && !d.buildReport.empty() &&
                                           path_utf8(d.buildOutput).parent_path() != shader_design_work(d));
}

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
    bool bottom = true, sync = false;
    unsigned rev = 1, composedRev = 0, pendingRev = 0;
    std::shared_ptr<const sd::Composed> composed;
    std::future<std::shared_ptr<const sd::Composed>> pending;
    std::shared_ptr<const MaterialPreviewProgram> program;
    std::string abiJson, abiError, reflectFor;
    /* Worker job in flight (shader-native design-reflect or design-build). */
    std::string jobKind, jobOutput;
    bool jobActive = false, buildAfterReflect = false;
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
        return "Not a JSON object";
    if (str(doc, "schema") != "resource-shader-design-v1")
        return "Not a shader design (schema " + str(doc, "schema") + ")";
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
            d.abiError = "Reference reflection failed. See Compile output.";
            d.buildAfterReflect = false;
        }
        return;
    }
    d.buildReport = shader_design_find_report(d.jobOutput);
    if (d.buildReport.empty())
    {
        d.buildError = "The build wrote no report. See Compile output.";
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
    return !d.buildReport.empty() && d.buildError.empty() && !d.jobActive;
}

/* ---------------------------------------------------------------- reference library (s3-material-references) */
struct ShaderDesignReference
{
    std::string label, json;
};
const std::vector<ShaderDesignReference> &shader_design_references(const std::string &materialType)
{
    static std::map<std::string, std::vector<ShaderDesignReference>> cache;
    static bool loaded = false;
    if (!loaded)
    {
        loaded = true;
        const auto index = shader_home() / "s3-material-references/index.json";
        std::error_code ec;
        if (fs::exists(index, ec))
        {
            J lib;
            lib.Parse(read(index).c_str());
            if (!lib.HasParseError() && lib.IsObject() && lib.HasMember("layouts") && lib["layouts"].IsObject())
                for (auto layout = lib["layouts"].MemberBegin(); layout != lib["layouts"].MemberEnd(); ++layout)
                {
                    if (!layout->value.IsArray())
                        continue;
                    auto &list = cache[layout->name.GetString()];
                    for (const auto &e : layout->value.GetArray())
                    {
                        if (str(e, "sourceRpak").empty() || str(e, "materialGuid").empty())
                            continue;
                        J r;
                        r.SetObject();
                        auto &a = r.GetAllocator();
                        r.AddMember("rpak", V(str(e, "sourceRpak").c_str(), a), a);
                        r.AddMember("guid", V(str(e, "materialGuid").c_str(), a), a);
                        const auto label = str(e, "label").empty() ? str(e, "material") : str(e, "label");
                        r.AddMember("material", V(label.c_str(), a), a);
                        list.push_back({label, json(r)});
                    }
                }
        }
    }
    static const std::vector<ShaderDesignReference> none;
    const auto it = cache.find(materialType);
    return it == cache.end() ? none : it->second;
}

/* ---------------------------------------------------------------- handoffs, drops, capture */
/* Opens a design in ReShader: an empty string starts a new design, JSON text loads in place, anything else is the
   path of a design file. */
void shader_designer_open(State &s, const std::string &designJson)
{
    auto &d = shader_designer();
    const auto start = designJson.find_first_not_of(" \t\r\n");
    if (start == std::string::npos)
        d.cmd = ShaderDesignCmd::New;
    else
        try
        {
            const bool text = designJson[start] == '{';
            const auto error = shader_design_load(d, text ? designJson : read(path_utf8(designJson)));
            if (!error.empty())
                s.error = "Shader design: " + error;
            else if (!text)
                d.designPath = designJson;
        }
        catch (const std::exception &e)
        {
            s.error = std::string("Shader design: ") + e.what();
        }
    switch_module(s, ui::Module::ReShader);
    shader_set_uber_tab(s, false);
}
void shader_designer_drop(State &s, const std::vector<std::string> &paths)
{
    auto &d = shader_designer();
    for (const auto &path : paths)
    {
        const auto ext = lower(path_text(path_utf8(path).extension()));
        if (ext == ".json")
        {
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
                      ": drop a shader design (.json), a reference shaderset (.msw), a vertex shader (.hlsl) or a "
                      "texture on a layer with texture inputs";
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
void shader_design_save(State &s, ShaderDesigner &d, bool as)
{
    std::string path = d.designPath;
    if (as || path.empty())
        path = pick(false, true);
    if (path.empty())
        return;
    if (lower(path_text(path_utf8(path).extension())) != ".json")
        path += ".json";
    try
    {
        write(path_utf8(path), shader_design_json(d));
        d.designPath = path;
        RSR_TUT_EVENT("reshader.saved");
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
}
void shader_design_run(State &s, ShaderDesigner &d, ShaderWorkspace &w)
{
    const auto cmd = d.cmd;
    d.cmd = ShaderDesignCmd::None;
    switch (cmd)
    {
    case ShaderDesignCmd::New: {
        ShaderDesigner next;
        next.family = d.family;
        next.referenceJson = d.referenceJson;
        next.referenceLabel = d.referenceLabel;
        next.abiJson = d.abiJson;
        next.reflectFor = d.reflectFor;
        next.rev = d.rev + 1;
        if (d.pending.valid())
            d.pending.wait();
        d = std::move(next);
        break;
    }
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
            material_designer_open_shader(s, d.buildReport);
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
        {"reshader.design.new", "New shader design", ShaderDesignCmd::New, ui::Icon::Plus, "create"},
        {"reshader.design.open", "Open shader design", ShaderDesignCmd::Open, ui::Icon::Folder, "load json"},
        {"reshader.design.save", "Save shader design", ShaderDesignCmd::Save, ui::Icon::Download, "json"},
        {"reshader.design.save-as", "Save shader design as", ShaderDesignCmd::SaveAs, ui::Icon::Download, "json"},
        {"reshader.design.reference", "Open reference shaderset", ShaderDesignCmd::OpenReference, ui::Icon::File,
         "msw reference"},
        {"reshader.design.compile", "Compile shader", ShaderDesignCmd::Compile, ui::Icon::Play, "build hlsl"},
        {"reshader.design.check-abi", "Check ABI against reference", ShaderDesignCmd::CheckAbi, ui::Icon::Check,
         "abi plan verify"},
        {"reshader.design.export", "Export shaderset", ShaderDesignCmd::Export, ui::Icon::Download, "msw"},
        {"reshader.design.pack", "Pack shader into RPAK", ShaderDesignCmd::Pack, ui::Icon::RePackage, "rpak"},
        {"reshader.design.send", "Send to ReDesign", ShaderDesignCmd::SendToReDesign, ui::Icon::ReDesign,
         "material"},
        {"reshader.design.work", "Open design work folder", ShaderDesignCmd::OpenWork, ui::Icon::Folder, ""},
        {"reshader.design.reload", "Reload feature library", ShaderDesignCmd::ReloadLibrary, ui::Icon::Refresh,
         "features families"}};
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
            shader_designer().cmd = cmd;
        };
        if (cmd == ShaderDesignCmd::Export || cmd == ShaderDesignCmd::Pack)
            e.enabled = [] { return shader_design_exportable(shader_designer()); };
        else if (cmd == ShaderDesignCmd::SendToReDesign)
            e.enabled = [] { return shader_design_build_ok(shader_designer()); };
        pal::add(std::move(e));
    }
}

/* ---------------------------------------------------------------- header */
void shader_design_header(State &, ShaderDesigner &d, ShaderWorkspace &w)
{
    const auto &m = ui::met();
    ui::Module next = ui::Module::ReShader;
    ui::area_header_begin("reshader-design-header", ui::Module::ReShader, &next);
    if (ui::header_menu_begin("File"))
    {
        if (ImGui::MenuItem("New design"))
            d.cmd = ShaderDesignCmd::New;
        RSR_TUT_TARGET("reshader.menu.new");
        if (ImGui::MenuItem("Open design...", "Ctrl O"))
            d.cmd = ShaderDesignCmd::Open;
        RSR_TUT_TARGET("reshader.menu.open");
        if (ImGui::MenuItem("Save design", "Ctrl S", false, !d.family.empty()))
            d.cmd = ShaderDesignCmd::Save;
        RSR_TUT_TARGET("reshader.menu.save");
        if (ImGui::MenuItem("Save design as...", nullptr, false, !d.family.empty()))
            d.cmd = ShaderDesignCmd::SaveAs;
        RSR_TUT_TARGET("reshader.menu.save_as");
        ImGui::Separator();
        if (ImGui::MenuItem("Open reference shaderset..."))
            d.cmd = ShaderDesignCmd::OpenReference;
        RSR_TUT_TARGET("reshader.menu.open_reference");
        if (ImGui::MenuItem("Open work folder"))
            d.cmd = ShaderDesignCmd::OpenWork;
        RSR_TUT_TARGET("reshader.menu.work");
        if (ImGui::MenuItem("Reload feature library", nullptr, false, !d.jobActive))
            d.cmd = ShaderDesignCmd::ReloadLibrary;
        ui::header_menu_end();
    }
    if (ui::header_menu_begin("Build"))
    {
        const bool ok = shader_design_composed_ok(d) && !d.jobActive;
        if (ImGui::MenuItem("Compile", "Ctrl Enter", false, ok && !d.referenceJson.empty()))
            d.cmd = ShaderDesignCmd::Compile;
        RSR_TUT_TARGET("reshader.menu.compile");
        if (ImGui::MenuItem("Check ABI", nullptr, false, ok && !d.referenceJson.empty()))
            d.cmd = ShaderDesignCmd::CheckAbi;
        RSR_TUT_TARGET("reshader.menu.check_abi");
        ImGui::Separator();
        if (ImGui::MenuItem("Export shaderset...", nullptr, false, shader_design_exportable(d)))
            d.cmd = ShaderDesignCmd::Export;
        if (ImGui::MenuItem("Pack into RPAK", nullptr, false, shader_design_exportable(d)))
            d.cmd = ShaderDesignCmd::Pack;
        RSR_TUT_TARGET("reshader.menu.pack");
        if (ImGui::MenuItem("Send to ReDesign", nullptr, false, shader_design_build_ok(d)))
            d.cmd = ShaderDesignCmd::SendToReDesign;
        RSR_TUT_TARGET("reshader.menu.send");
        ui::header_menu_end();
    }
    if (ui::header_menu_begin("View"))
    {
        ImGui::MenuItem("Application menus and ribbon", nullptr, &w.showShell);
        RSR_TUT_TARGET("reshader.menu.shell");
        if (ImGui::MenuItem("Feature library", "T", w.library))
            w.library = !w.library;
        RSR_TUT_CONTROL("reshader.menu.library");
        if (ImGui::MenuItem("Layers and properties", "N", w.props))
            w.props = !w.props;
        ImGui::MenuItem("Code and reports", nullptr, &d.bottom);
        RSR_TUT_TARGET("reshader.menu.code");
        if (ImGui::MenuItem("Cube preview", nullptr, d.mesh == 1))
            d.mesh = d.mesh == 1 ? 0 : 1;
        RSR_TUT_CONTROL("reshader.menu.cube");
        if (ImGui::MenuItem("Maximize preview", "Ctrl Space", w.maximized))
            w.maximized = !w.maximized;
        RSR_TUT_CONTROL("reshader.menu.maximize");
        ui::header_menu_end();
    }
    if (ui::header_menu_begin("Help"))
    {
        ImGui::TextUnformatted("Click a feature to add it as a layer");
        ImGui::TextUnformatted("Drag to orbit, right drag to turn the sun, wheel to zoom");
        ImGui::TextUnformatted("O to orbit, L to rotate light, Home to reset");
        ImGui::TextUnformatted("T for library, N for layers and properties");
        if (ImGui::MenuItem("Search commands and settings", "F3"))
            ui::palette::open();
        RSR_TUT_CONTROL("reshader.menu.search");
        ui::header_menu_end();
    }
    ui::HeaderTail tail{};
    tail.primary_label = "Export shaderset";
    tail.primary_icon = ui::Icon::Download;
    tail.primary_enabled = shader_design_exportable(d);
    tail.primary_tooltip = d.referenceJson.empty() ? "Pick a reference shader first; export needs a verified ABI"
                                                   : "Compile, plan the ABI against the reference and write the "
                                                     "shaderset";
    if (ui::area_header_end(tail) & ui::HeaderPrimaryClicked)
        d.cmd = ShaderDesignCmd::Export;
    if (next != ui::Module::ReShader)
        w.pendingModule = int(next);

    /* Row 2: workspace segments, family, reference, name, ABI state. */
    ui::area_header_row2_begin("reshader-design-commands");
    static const char *const spaces[] = {"Shader", "Uber buffer"};
    static const ui::Icon icons[] = {ui::Icon::ReShader, ui::Icon::Buffers};
    int space = 0;
    if (ui::segmented("workspace", &space, spaces, 2, icons))
        w.pendingSpace = space;
    ImGui::SameLine(0, m.space_l);
    const auto &lib = sd::library();
    const auto *fam = shader_design_family(d.family);
    ImGui::SetNextItemWidth(m.label_w * 1.5f);
    if (ImGui::BeginCombo("##family", fam ? fam->label.c_str() : "Shader family"))
    {
        for (const auto &f : lib.families)
        {
            if (ImGui::Selectable(f.label.c_str(), f.id == d.family) && f.id != d.family)
            {
                d.family = f.id;
                shader_design_set_reference(d, {}, {});
                shader_design_changed(d);
            }
            RSR_TUT_CONTROL_N("reshader.family_option.", f.id.c_str());
        }
        if (lib.families.empty())
            ImGui::TextDisabled("No families in engine/res/designer/shader_families");
        ImGui::EndCombo();
    }
    RSR_TUT_CONTROL("reshader.family");
    if (ImGui::IsItemHovered() && fam)
        ImGui::SetTooltip("Material type %s", fam->material_type.c_str());
    ImGui::SameLine(0, m.space_s);
    ImGui::SetNextItemWidth(m.label_w * 2);
    ImGui::BeginDisabled(!fam);
    if (ImGui::BeginCombo("##reference", d.referenceLabel.empty() ? "Reference shader" : d.referenceLabel.c_str(),
                          ImGuiComboFlags_HeightLarge))
    {
        if (ImGui::Selectable("Shaderset file..."))
            d.cmd = ShaderDesignCmd::OpenReference;
        if (fam)
        {
            const auto &refs = shader_design_references(fam->material_type);
            if (!refs.empty())
                ImGui::Separator();
            for (size_t i = 0; i < refs.size(); ++i)
            {
                ImGui::PushID(int(i));
                if (ImGui::Selectable(refs[i].label.c_str(), refs[i].json == d.referenceJson))
                    shader_design_set_reference(d, refs[i].json, refs[i].label);
                ImGui::PopID();
            }
        }
        ImGui::EndCombo();
    }
    RSR_TUT_CONTROL("reshader.reference");
    ImGui::EndDisabled();
    ImGui::SameLine(0, m.space_s);
    ImGui::SetNextItemWidth(m.label_w * 1.5f);
    if (ImGui::InputTextWithHint("##name", "shader_name", &d.name, ImGuiInputTextFlags_CallbackCharFilter,
                                 shader_design_name_filter))
        shader_design_changed(d);
    RSR_TUT_TARGET("reshader.name");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Shader name: lower case letters, digits and _; starts with a letter");
    ImGui::SameLine(0, m.space_m);
    if (!shader_design_name_valid(d.name))
        ui::chip("Name must start with a letter", ui::Tone::Err, true);
    else if (d.referenceJson.empty())
        ui::chip("Preview only", ui::Tone::Dim, true, "Pick a reference shader to compile, check the ABI and export");
    else if (d.jobActive && d.jobKind == "reflect")
        ui::chip("Reflecting reference", ui::Tone::Accent, true);
    else if (!d.abiError.empty())
        ui::chip("Reference failed", ui::Tone::Err, true, d.abiError.c_str());
    else if (!d.abiJson.empty())
        ui::chip("Reference ABI loaded", ui::Tone::Ok, true);
    RSR_TUT_TARGET("reshader.state");
    ui::area_header_row2_end();
}

/* ---------------------------------------------------------------- feature library (left) */
void shader_design_library(ShaderDesigner &d, ImVec2 size)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::BeginChild("library", size, ImGuiChildFlags_AlwaysUseWindowPadding);
    const auto &lib = sd::library();
    ui::section_title("Features", int(lib.features.size()));
    ui::search_field("##feature-filter", d.filter, int(sizeof d.filter), "Filter", nullptr,
                     ImGui::GetContentRegionAvail().x);
    ImGui::Dummy({0, m.space_xs});
    ImGui::BeginChild("features");
    const std::string q = lower(d.filter);
    auto matches = [&](const sd::FeatureInfo &f) {
        return q.empty() || lower(f.label).find(q) != std::string::npos || lower(f.id).find(q) != std::string::npos ||
               lower(f.category).find(q) != std::string::npos ||
               lower(f.description).find(q) != std::string::npos;
    };
    std::vector<std::string> categories;
    for (const auto &f : lib.features)
        if (std::find(categories.begin(), categories.end(), f.category) == categories.end())
            categories.push_back(f.category);
    const bool canAdd = !d.family.empty();
    for (const auto &cat : categories)
    {
        int count = 0;
        for (const auto &f : lib.features)
            count += f.category == cat && matches(f);
        if (!count)
            continue;
        ImGui::PushID(cat.c_str());
        if (ui::section_header(cat.empty() ? "General" : cat.c_str(), count))
            for (const auto &f : lib.features)
            {
                if (f.category != cat || !matches(f))
                    continue;
                ImGui::PushID(f.id.c_str());
                ImGui::BeginDisabled(!canAdd);
                if (ImGui::Selectable(f.label.empty() ? f.id.c_str() : f.label.c_str()))
                    shader_design_add(d, f);
                RSR_TUT_CONTROL_N("reshader.feature.", f.id.c_str());
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s%s", canAdd ? "" : "Pick a shader family first\n", f.description.c_str());
                ImGui::PopID();
            }
        ImGui::PopID();
    }
    if (lib.features.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextWrapped("No features found in engine/res/designer/shader_features.");
        ImGui::PopStyleColor();
    }
    for (const auto &e : lib.errors)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.err);
        ImGui::TextWrapped("%s", e.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    RSR_TUT_TARGET_WINDOW("reshader.library");
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

/* ---------------------------------------------------------------- properties (right): layers, outputs, params */
bool shader_design_value(const char *label, const std::string &type, const sd::ParamInfo *p, std::vector<float> &v)
{
    const auto &m = ui::met();
    const int n = std::max(1, shader_design_components(type));
    if (int(v.size()) != n)
    {
        std::vector<float> def = p ? p->def : std::vector<float>{};
        def.resize(n, def.empty() ? 0.f : def.back());
        v = def;
    }
    const std::string hint = p ? p->ui : std::string();
    ui::prop_label(label);
    ImGui::SetNextItemWidth(-FLT_MIN);
    bool changed = false;
    if (type == "bool" || hint == "toggle")
    {
        bool b = v[0] != 0;
        if (ImGui::Checkbox("##v", &b))
        {
            v[0] = b ? 1.f : 0.f;
            changed = true;
        }
    }
    else if (hint == "enum" && p && !p->options.empty())
    {
        const int i = std::clamp(int(std::lround(v[0])), 0, int(p->options.size()) - 1);
        if (ImGui::BeginCombo("##v", p->options[i].c_str()))
        {
            for (int k = 0; k < int(p->options.size()); ++k)
                if (ImGui::Selectable(p->options[k].c_str(), k == i))
                {
                    v[0] = float(k);
                    changed = true;
                }
            ImGui::EndCombo();
        }
    }
    else if ((type.starts_with("color") || hint == "color") && n >= 3)
        changed = n == 3 ? ImGui::ColorEdit3("##v", v.data(), ImGuiColorEditFlags_Float)
                         : ImGui::ColorEdit4("##v", v.data(), ImGuiColorEditFlags_Float);
    else
    {
        const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
        const float each = (ImGui::GetContentRegionAvail().x - spacing * (n - 1)) / n;
        for (int k = 0; k < n; ++k)
        {
            ImGui::PushID(k);
            if (k)
                ImGui::SameLine(0, spacing);
            ImGui::SetNextItemWidth(each);
            const bool bounded = p && int(p->min.size()) > 0 && int(p->max.size()) > 0;
            const float lo = bounded ? p->min[std::min(k, int(p->min.size()) - 1)] : 0.f;
            const float hi = bounded ? p->max[std::min(k, int(p->max.size()) - 1)] : 0.f;
            if (type == "int")
            {
                int i = int(std::lround(v[k]));
                const bool c = bounded && hint == "slider" ? ImGui::SliderInt("##c", &i, int(lo), int(hi))
                                                           : ImGui::DragInt("##c", &i, .1f, int(lo), int(hi));
                if (c)
                {
                    v[k] = float(i);
                    changed = true;
                }
            }
            else if (bounded && hint == "slider")
                changed |= ImGui::SliderFloat("##c", &v[k], lo, hi, "%.3f");
            else
                changed |= ImGui::DragFloat("##c", &v[k], bounded ? (hi - lo) / 200.f : .01f, lo, hi, "%.3f");
            ImGui::PopID();
        }
    }
    if (p && ImGui::BeginPopupContextItem("reset"))
    {
        if (ImGui::MenuItem("Reset to default"))
        {
            v = p->def;
            changed = true;
        }
        ImGui::EndPopup();
    }
    (void)m;
    return changed;
}
void shader_design_layers(ShaderDesigner &d)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    ui::section_title("Layers", int(d.layers.size()));
    if (d.layers.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextWrapped(d.family.empty() ? "Pick a shader family, then add features from the library."
                                            : "Add features from the library.");
        ImGui::PopStyleColor();
        return;
    }
    const auto &blends = shader_design_blend_options();
    int move = -1, moveTo = -1, remove = -1;
    for (int i = 0; i < int(d.layers.size()); ++i)
    {
        auto &l = d.layers[i];
        const auto *f = shader_design_feature(l.feature);
        ImGui::PushID(i);
        if (ImGui::Checkbox("##on", &l.enabled))
            shader_design_changed(d);
        RSR_TUT_CONTROL_N("reshader.layer_on.", l.id.c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(l.enabled ? "Disable layer" : "Enable layer");
        ImGui::SameLine(0, m.space_s);
        const float buttons = m.icon_button * 3 + m.space_xs * 2;
        const float blendW = blends.empty() ? 0 : m.label_w * .75f + m.space_s;
        const float textW = std::max(m.label_w * .5f, ImGui::GetContentRegionAvail().x - buttons - blendW - m.space_s);
        std::string text = f ? (f->label.empty() ? f->id : f->label) : "Unknown feature " + l.feature;
        ImGui::PushStyleColor(ImGuiCol_Text, f ? (l.enabled ? t.text : t.dim) : t.err);
        if (ImGui::Selectable((text + "##sel").c_str(), d.selected == i, 0, {textW, 0}))
            d.selected = i;
        RSR_TUT_CONTROL_N("reshader.layer.", l.id.c_str());
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", l.id.c_str());
        if (!blends.empty())
        {
            ImGui::SameLine(0, m.space_s);
            ImGui::SetNextItemWidth(m.label_w * .75f);
            if (ImGui::BeginCombo("##blend", l.blend.empty() ? blends.front().c_str() : l.blend.c_str()))
            {
                for (const auto &b : blends)
                {
                    if (ImGui::Selectable(b.c_str(), b == l.blend))
                    {
                        l.blend = b;
                        shader_design_changed(d);
                    }
                    RSR_TUT_CONTROL_N("reshader.blend_option.", b.c_str());
                }
                ImGui::EndCombo();
            }
            RSR_TUT_CONTROL_N("reshader.layer_blend.", l.id.c_str());
        }
        ImGui::SameLine(0, m.space_s);
        ImGui::BeginDisabled(i == 0);
        if (ui::icon_button("up", ui::Icon::ChevronUp, "Move up"))
            move = i, moveTo = i - 1;
        RSR_TUT_CONTROL_N("reshader.layer_up.", l.id.c_str());
        ImGui::EndDisabled();
        ImGui::SameLine(0, m.space_xs);
        ImGui::BeginDisabled(i + 1 == int(d.layers.size()));
        if (ui::icon_button("down", ui::Icon::ChevronDown, "Move down"))
            move = i, moveTo = i + 1;
        ImGui::EndDisabled();
        ImGui::SameLine(0, m.space_xs);
        if (ui::icon_button("remove", ui::Icon::Trash, "Remove layer"))
            remove = i;
        RSR_TUT_TARGET_N("reshader.layer_remove.", l.id.c_str());
        ImGui::PopID();
    }
    if (move >= 0)
    {
        std::swap(d.layers[move], d.layers[moveTo]);
        if (d.selected == move)
            d.selected = moveTo;
        else if (d.selected == moveTo)
            d.selected = move;
        shader_design_changed(d);
    }
    if (remove >= 0)
        shader_design_remove(d, remove);
}
/* Combo of every layer output ("layer.port"); before < 0 lists all layers, else only earlier ones. */
bool shader_design_link_combo(const char *id, ShaderDesigner &d, std::string &link, int before, const std::string &type,
                              bool allowConstant, bool &constant)
{
    bool changed = false;
    std::string preview = constant ? "Constant" : link.empty() ? "Not bound" : link;
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo(id, preview.c_str(), ImGuiComboFlags_HeightLarge))
    {
        if (ImGui::Selectable("Not bound", link.empty() && !constant))
        {
            link.clear();
            constant = false;
            changed = true;
        }
        RSR_TUT_CONTROL_N("reshader.link_option.", "not_bound");
        if (allowConstant && ImGui::Selectable("Constant", constant))
        {
            link.clear();
            constant = true;
            changed = true;
        }
        if (allowConstant)
            RSR_TUT_CONTROL_N("reshader.link_option.", "constant");
        const auto &t = ui::tok();
        for (int i = 0; i < (before < 0 ? int(d.layers.size()) : before); ++i)
            if (const auto *f = shader_design_feature(d.layers[i].feature))
                for (const auto &out : f->outputs)
                {
                    const std::string v = d.layers[i].id + "." + out.name;
                    const bool match = type.empty() || out.type == type;
                    ImGui::PushStyleColor(ImGuiCol_Text, match ? t.text : t.dim);
                    if (ImGui::Selectable((v + "  " + out.type).c_str(), v == link && !constant))
                    {
                        link = v;
                        constant = false;
                        changed = true;
                    }
                    RSR_TUT_CONTROL_N("reshader.link_option.", v.c_str());
                    ImGui::PopStyleColor();
                }
        ImGui::EndCombo();
    }
    return changed;
}
void shader_design_outputs(ShaderDesigner &d)
{
    const auto *fam = shader_design_family(d.family);
    if (!fam || fam->surface_outputs.empty())
        return;
    ui::section_title("Surface outputs", int(fam->surface_outputs.size()));
    for (const auto &member : fam->surface_outputs)
    {
        ImGui::PushID(member.c_str());
        ui::prop_label(member.c_str());
        auto &link = d.outputs[member];
        bool constant = false;
        if (shader_design_link_combo("##out", d, link, -1, {}, false, constant))
            shader_design_changed(d);
        RSR_TUT_CONTROL_N("reshader.output.", member.c_str());
        ImGui::PopID();
    }
}
void shader_design_properties(ShaderDesigner &d)
{
    const auto &t = ui::tok();
    if (d.selected < 0 || d.selected >= int(d.layers.size()))
        return;
    auto &l = d.layers[d.selected];
    const auto *f = shader_design_feature(l.feature);
    ui::section_title(f ? (f->label.empty() ? f->id.c_str() : f->label.c_str()) : "Layer");
    if (!f)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.err);
        ImGui::TextWrapped("The library has no feature %s. Remove the layer or reload the library.",
                           l.feature.c_str());
        ImGui::PopStyleColor();
        return;
    }
    if (!f->description.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextWrapped("%s", f->description.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::PushID(l.id.c_str());
    for (const auto &p : f->params)
    {
        ImGui::PushID(p.name.c_str());
        if (shader_design_value(p.label.empty() ? p.name.c_str() : p.label.c_str(), p.type, &p, l.values[p.name]))
            shader_design_changed(d);
        RSR_TUT_TARGET_RECT_N("reshader.param.", p.name.c_str(), ImVec2(ImGui::GetWindowPos().x, ImGui::GetItemRectMin().y),
                              ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowSize().x, ImGui::GetItemRectMax().y));
        ImGui::PopID();
    }
    if (!l.blend.empty())
    {
        /* The layer blend opacity is a live parameter of the composed shader (<layer>_blend_opacity). */
        static const sd::ParamInfo opacity{"blend_opacity", "float", {1.0f}, {0.0f}, {1.0f}, "Blend opacity", "slider", {}};
        ImGui::PushID("blend_opacity");
        if (shader_design_value(opacity.label.c_str(), opacity.type, &opacity, l.blendOpacity))
            shader_design_changed(d);
        RSR_TUT_TARGET("reshader.blend_opacity");
        ImGui::PopID();
    }
    for (auto &[name, path] : l.files)
    {
        ImGui::PushID(name.c_str());
        std::string before = path;
        shader_input(name.c_str(), path, true);
        RSR_TUT_TARGET_RECT_N("reshader.texture.", name.c_str(), ImVec2(ImGui::GetWindowPos().x, ImGui::GetItemRectMin().y),
                              ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowSize().x, ImGui::GetItemRectMax().y));
        if (path != before)
            shader_design_changed(d);
        ImGui::PopID();
    }
    if (!f->inputs.empty())
    {
        ui::section_title("Inputs", int(f->inputs.size()));
        for (const auto &in : f->inputs)
        {
            ImGui::PushID(in.name.c_str());
            ui::prop_label(in.name.c_str());
            bool constant = l.constants.count(in.name) > 0;
            std::string link = l.links.count(in.name) ? l.links[in.name] : std::string();
            if (shader_design_link_combo("##in", d, link, d.selected, in.type, shader_design_components(in.type) > 0,
                                         constant))
            {
                l.links.erase(in.name);
                l.constants.erase(in.name);
                if (constant)
                    l.constants[in.name] = std::vector<float>(shader_design_components(in.type), 0.f);
                else if (!link.empty())
                    l.links[in.name] = link;
                shader_design_changed(d);
            }
            RSR_TUT_CONTROL_N("reshader.input.", in.name.c_str());
            if (l.constants.count(in.name) &&
                shader_design_value("Value", in.type, nullptr, l.constants[in.name]))
                shader_design_changed(d);
            if (l.constants.count(in.name))
                RSR_TUT_TARGET_N("reshader.constant.", in.name.c_str());
            ImGui::PopID();
        }
    }
    ImGui::PopID();
}

/* ---------------------------------------------------------------- bottom panel: HLSL, compile, ABI, Uber layout */
std::string shader_design_pretty(const V &v)
{
    rapidjson::StringBuffer b;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> w(b);
    w.SetIndent(' ', 2);
    v.Accept(w);
    return b.GetString();
}
void shader_design_text(const char *id, const std::string &text, ImVec2 size)
{
    ui::push_font_mono();
    ImGui::InputTextMultiline(id, const_cast<std::string *>(&text), size, ImGuiInputTextFlags_ReadOnly);
    ui::pop_font();
}
void shader_design_messages(const std::vector<std::string> &lines, ImU32 color)
{
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    for (const auto &l : lines)
        ImGui::TextWrapped("%s", l.c_str());
    ImGui::PopStyleColor();
}
void shader_design_bottom(State &s, ShaderDesigner &d, ShaderWorkspace &w, const MaterialPreviewRequest &req,
                          ImVec2 size)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::BeginChild("bottom", size, ImGuiChildFlags_AlwaysUseWindowPadding);
    static const char *const tabs[] = {"HLSL", "Compile output", "ABI report", "Uber layout"};
    ui::segmented("bottom-tabs", &d.bottomTab, tabs, 4);
    RSR_TUT_TARGET_WINDOW("reshader.code");
    const auto *c = d.composed.get();
    if (d.bottomTab == 0)
    {
        static const char *const views[] = {"Surface", "Game pixel", "Preview"};
        ImGui::SameLine(0, m.space_l);
        ui::segmented("hlsl-view", &d.hlslView, views, 3);
    }
    ImGui::Dummy({0, m.space_xs});
    const ImVec2 room = ImGui::GetContentRegionAvail();
    if (d.bottomTab == 0)
    {
        if (d.hlslFor != c || d.hlslForView != d.hlslView)
        {
            d.hlslFor = c;
            d.hlslForView = d.hlslView;
            d.hlslCache = !c                ? std::string()
                          : d.hlslView == 0 ? c->surface_hlsl
                          : d.hlslView == 1 ? c->game_pixel_hlsl
                                            : c->preview_hlsl;
        }
        if (d.hlslCache.empty())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
            ImGui::TextUnformatted(d.family.empty() ? "Pick a shader family to generate code." : "No code yet.");
            ImGui::PopStyleColor();
        }
        else
            shader_design_text("##hlsl", d.hlslCache, room);
    }
    else if (d.bottomTab == 1)
    {
        ImGui::BeginChild("compile", room);
        if (c && !c->errors.empty())
            shader_design_messages(c->errors, t.err);
        if (d.program)
        {
            const auto error = material_preview_program_error(req);
            if (!error.empty())
                shader_design_messages({"Preview compile: " + error}, t.err);
        }
        if (!d.buildError.empty())
            shader_design_messages({d.buildError}, t.err);
        if (!d.buildReport.empty())
        {
            J doc;
            doc.Parse(d.buildReport.c_str());
            for (const char *key : {"shaderset", "pixel", "vertex", "manifest", "rpak"})
                if (!str(doc, key).empty())
                {
                    ImGui::PushID(key);
                    ui::prop_label(key);
                    if (ui::link_button(shader_file_name(str(doc, key)), ui::Icon::Folder))
                        shader_open(str(doc, key), true);
                    ImGui::PopID();
                }
        }
        ImGui::Dummy({0, m.space_xs});
        shader_log_view(w, std::max(m.row_h * 2, ImGui::GetContentRegionAvail().y), true);
        ImGui::EndChild();
    }
    else if (d.bottomTab == 2)
    {
        ImGui::BeginChild("abi", room);
        if (d.referenceJson.empty())
            shader_design_messages({"Pick a reference shader. Export needs its reflected ABI."}, t.dim);
        else if (!d.abiError.empty())
            shader_design_messages({d.abiError}, t.err);
        else if (d.abiJson.empty())
            shader_design_messages({"Reflecting the reference."}, t.dim);
        if (c && !c->errors.empty())
            shader_design_messages(c->errors, t.err);
        J doc;
        if (!d.buildReport.empty())
            doc.Parse(d.buildReport.c_str());
        if (!d.buildReport.empty() && !doc.HasParseError() && doc.HasMember("abi_plan"))
        {
            static std::string cache, cacheFor;
            if (cacheFor != d.buildReport)
            {
                cacheFor = d.buildReport;
                cache = shader_design_pretty(doc["abi_plan"]);
            }
            shader_design_text("##abi-plan", cache, ImGui::GetContentRegionAvail());
        }
        else if (!d.abiJson.empty())
            shader_design_messages({"Run Check ABI to plan the shader against the reference."}, t.dim);
        ImGui::EndChild();
    }
    else
    {
        if (!c || c->uber.empty())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
            ImGui::TextUnformatted("No constant buffer fields.");
            ImGui::PopStyleColor();
        }
        else if (ImGui::BeginTable("uber", 5,
                                   ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH,
                                   room))
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Field");
            ImGui::TableSetupColumn("Type");
            ImGui::TableSetupColumn("Offset");
            ImGui::TableSetupColumn("Size");
            ImGui::TableSetupColumn("Source");
            ImGui::TableHeadersRow();
            for (const auto &f : c->uber)
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(f.name.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(f.type.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%u", f.offset);
                ImGui::TableNextColumn();
                ImGui::Text("%u", f.size);
                ImGui::TableNextColumn();
                ImGui::PushStyleColor(ImGuiCol_Text, f.preserved ? t.dim : t.text);
                ImGui::TextUnformatted(f.preserved ? "Reference" : "Design");
                ImGui::PopStyleColor();
            }
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    (void)s;
}

/* ---------------------------------------------------------------- preview (centre) */
void shader_design_preview(ShaderDesigner &d, ShaderWorkspace &w, const MaterialPreviewRequest &req, ImVec2 size)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImRect bb = shader_stage("design-stage", w, size);
    auto *dl = ImGui::GetWindowDrawList();
    reshader_backdrop(bb);
    if (w.grid)
        reshader_grid(bb);
    if (d.program)
    {
        ImGui::SetCursorScreenPos(origin);
        // The floor grid is drawn behind the view, so the grid view renders without backdrop and studio floor.
        shader_live_view("design-preview", req, w.orbit, w.light, size, w.grid);
    }
    else
    {
        const char *text = sd::library().families.empty() ? "No shader families found in engine/res/designer"
                           : d.family.empty()               ? "Pick a shader family to start"
                           : d.layers.empty()               ? "Add features from the library"
                           : d.pending.valid()              ? "Composing"
                                                            : "Bind a surface output to preview";
        shader_stage_label(dl, bb.GetCenter(), text);
    }
    /* View toggles on the preview. */
    ImGui::SetCursorScreenPos({origin.x + m.space_m, origin.y + m.space_s});
    static const char *const meshes[] = {"Sphere", "Cube"};
    static const ui::Icon icons[] = {ui::Icon::Sphere, ui::Icon::Cube};
    ui::segmented("mesh", &d.mesh, meshes, 2, icons);
    ImGui::SameLine(0, m.space_s);
    if (ui::icon_button("orbit", ui::Icon::Refresh, "Orbit 30 degrees (O)"))
    {
        w.orbit = (w.orbit + 1) % 12;
        w.lightTool = false;
    }
    ImGui::SameLine(0, m.space_xs);
    if (ui::icon_button("light", ui::Icon::Sun, "Rotate the sun 30 degrees (L)", w.lightTool))
    {
        w.light = (w.light + 1) % 12;
        w.lightTool = true;
        w.flat = false;
    }
    ImGui::SameLine(0, m.space_xs);
    if (ui::icon_button("lighting", ui::Icon::Sun, "Switch studio and flat lighting", !w.flat))
        w.flat = !w.flat;
    ImGui::SameLine(0, m.space_xs);
    if (ui::icon_button("grid", ui::Icon::Grid, "Floor grid", w.grid))
        w.grid = !w.grid;
    ImGui::SameLine(0, m.space_xs);
    if (ui::icon_button("frame", ui::Icon::Home, "Reset view (Home)"))
        w.framePreview();
    ImGui::SameLine(0, m.space_xs);
    if (ui::icon_button("maximize", ui::Icon::Maximize, "Maximize preview (Ctrl Space)", w.maximized))
        w.maximized = !w.maximized;
    if (d.composed && d.composedRev == d.rev && !d.composed->errors.empty())
    {
        ImGui::SetCursorScreenPos({origin.x + m.space_m, bb.Max.y - m.chip_h - m.space_m});
        if (ui::chip(d.composed->errors.size() == 1 ? "1 compose error" : "Compose errors", ui::Tone::Err, true,
                     d.composed->errors.front().c_str()))
        {
            d.bottom = true;
            d.bottomTab = 1;
        }
    }
    else if (d.program)
    {
        /* Preview program compile failures (render thread, shader_compile_cache) show under the preview. */
        const auto error = material_preview_program_error(req);
        if (!error.empty())
        {
            ImGui::SetCursorScreenPos({origin.x + m.space_m, bb.Max.y - m.chip_h - m.space_m});
            if (ui::chip("Preview compile error", ui::Tone::Err, true, error.c_str()))
            {
                d.bottom = true;
                d.bottomTab = 1;
            }
        }
    }
    (void)t;
    RSR_TUT_TARGET_RECT("reshader.preview", origin, ImVec2(origin.x + size.x, origin.y + size.y));
    ImGui::SetCursorScreenPos({origin.x, origin.y + size.y});
    ImGui::Dummy({0, 0});
}
void shader_design_status(ShaderDesigner &d, float height)
{
    const auto &m = ui::met();
    const auto &t = ui::tok();
    auto *dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    dl->AddRectFilled(p, {p.x + width, p.y + height}, t.panel);
    dl->AddLine(p, {p.x + width, p.y}, t.line);
    RSR_TUT_TARGET_RECT("reshader.status", p, ImVec2(p.x + width, p.y + height));
    ImGui::SetCursorScreenPos({p.x + m.space_m, p.y + (height - ImGui::GetFrameHeight()) * .5f});
    ImGui::BeginGroup();
    ui::push_font_small();
    if (d.jobActive)
    {
        const float fs = ImGui::GetFontSize();
        shader_spinner(dl, {p.x + m.space_m + fs * .4f, p.y + height * .5f}, fs * .35f, t.accent);
        ImGui::Dummy({fs, 0});
        ImGui::SameLine(0, m.space_s);
        ImGui::TextUnformatted(d.jobKind == "reflect" ? "Reflecting reference" : "Building shader");
    }
    else if (!d.buildError.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.err);
        ImGui::TextUnformatted(d.buildError.substr(0, d.buildError.find('\n')).c_str());
        ImGui::PopStyleColor();
    }
    else if (shader_design_build_ok(d))
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.ok);
        ImGui::TextUnformatted("Build finished");
        ImGui::PopStyleColor();
    }
    else
    {
        ui::status_hint("Click", "Add feature");
        ImGui::SameLine(0, m.space_l);
        ui::status_hint("Drop", "Design, reference or texture");
        ImGui::SameLine(0, m.space_l);
        ui::status_hint("F3", "Commands");
    }
    ui::pop_font();
    ImGui::EndGroup();
    ImGui::SetCursorScreenPos({p.x, p.y + height});
    ImGui::Dummy({0, 0});
}

/* ---------------------------------------------------------------- entry point (ShadersPage) */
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
                      tab = d.bottomTab, mesh = d.mesh, flat = w.flat, grid = w.grid] {
            w.library = library;
            w.props = props;
            w.maximized = maximized;
            d.bottom = bottom;
            d.bottomTab = tab;
            d.mesh = mesh;
            w.flat = flat;
            w.grid = grid;
        });
    };
    shader_view_tutorial(w);
    const auto show = [&](const std::string &part, bool on) {
        const bool all = part == "all";
        if (all || part == "library")
            w.library = on;
        if (all || part == "properties")
            w.props = on;
        if (all || part == "code")
            d.bottom = on;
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
void shader_designer_ui(State &s)
{
    auto &w = shader_workspace();
    auto &d = shader_designer();
    w.previewPending = false; // set again this frame by the live preview while its surface is still loading
    const int tool = catalog_tool_index(s, "shader-design");
    if (tool >= 0)
        s.tool = tool;
    s.action = 0;
    shader_designer_register_palette();
    ui::palette::set_context("reshader-design");
    shader_sync_log(s, w);
    try
    {
        shader_design_poll(s, d);
        shader_design_run(s, d, w);
        shader_design_reflect(s, d);
        shader_design_compose(d);
        if (d.buildAfterReflect && shader_design_exportable(d))
        {
            d.buildAfterReflect = false;
            shader_design_build(s, d, 0);
        }
        else if (d.buildAfterReflect && !d.jobActive && !d.abiJson.empty() && !d.pending.valid() &&
                 d.composedRev == d.rev)
            d.buildAfterReflect = false; // composed with errors; Compile output shows them
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
    shader_design_tutorial(s, d, w);
    ImGui::PushID("reshader-design");
    shader_keys(w, true);
    if (rsr::keys::pressed("reshader.maximize"))
        w.maximized = !w.maximized;
    {
        const auto &io = ImGui::GetIO();
        if (!io.WantTextInput && io.KeyCtrl && !io.KeyShift && !io.KeyAlt &&
            ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
        {
            if (ImGui::IsKeyPressed(ImGuiKey_S, false) && !d.family.empty())
                d.cmd = ShaderDesignCmd::Save;
            if (ImGui::IsKeyPressed(ImGuiKey_O, false))
                d.cmd = ShaderDesignCmd::Open;
            if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) && shader_design_composed_ok(d) &&
                !d.referenceJson.empty() && !d.jobActive)
                d.cmd = ShaderDesignCmd::Compile;
        }
    }
    shader_design_header(s, d, w);

    MaterialPreviewRequest req;
    req.shape = d.mesh == 1 ? MaterialPreviewShape::Cube : MaterialPreviewShape::Sphere;
    req.program = d.program;
    req.full_mips = true;
    req.flat = w.flat;

    const auto &m = ui::met();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float statusH = m.chip_h + m.space_xs, bodyH = std::max(m.row_h * 4, avail.y - statusH);
    const float split = 6 * m.scale;
    const float minSide = m.label_w * 2;
    const auto panes = ui::pane_sides(
        ImGui::GetCursorScreenPos(), {avail.x, bodyH},
        {!w.maximized && w.library ? "shaderdesigner.library" : nullptr, avail.x / 6, minSide},
        {!w.maximized && w.props ? "shaderdesigner.props" : nullptr, avail.x / 4, ui::pane_form_least()}, minSide,
        split);
    const float libW = panes.first, propsW = panes.second, centreW = panes.rest;
    const ImVec2 start = ImGui::GetCursorPos();
    if (libW > 0)
    {
        shader_design_library(d, {libW, bodyH});
        ImGui::SameLine(0, split);
    }
    ImGui::BeginChild("centre", {centreW, bodyH}, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const bool bottom = d.bottom && !w.maximized;
    const float bottomH =
        ui::pane_sides(ImGui::GetCursorScreenPos(), {centreW, bodyH}, {},
                       {bottom ? "shaderdesigner.bottom" : nullptr, std::max(m.row_h * 4, bodyH / 3), m.row_h * 3},
                       m.row_h * 4, split, true)
            .second;
    shader_design_preview(d, w, req, {centreW, bodyH - bottomH - (bottom ? split : 0)});
    if (bottom)
    {
        ImGui::Dummy({centreW, split});
        shader_design_bottom(s, d, w, req, {centreW, bottomH});
    }
    ImGui::EndChild();
    if (propsW > 0)
    {
        ImGui::SameLine(0, split);
        const auto &t = ui::tok();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
        ImGui::BeginChild("properties", {propsW, bodyH}, ImGuiChildFlags_AlwaysUseWindowPadding);
        shader_design_layers(d);
        ImGui::Dummy({0, m.space_s});
        shader_design_outputs(d);
        ImGui::Dummy({0, m.space_s});
        shader_design_properties(d);
        RSR_TUT_TARGET_WINDOW("reshader.properties");
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
    ImGui::SetCursorPos({start.x, start.y + bodyH});
    shader_design_status(d, statusH);
    ImGui::PopID();
    shader_apply_pending(s, w);
}

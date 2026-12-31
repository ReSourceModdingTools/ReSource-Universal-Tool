// Shared shader/material workspace core: state, request helpers, preview, Uber fields, Uber reflection.
// Merge 2026-12-19 split (research/merge-20261219/SPEC.md). Owner: P9 designer preview and workspace core. Included by universal_shader_ui.inl in a fixed order.
// ReShader (ui2 S1, design D) and ReDesign with the Uber buffer workspace (ui3 M7, design 4.6).
// Backend work stays in the original modules, dispatched by the shared worker process queue.
// This file is included inside rsr::universal_internal; the inspector header is pulled in at file scope.
}
}
#include "engine/material_preview.hpp"
#include "foundation/runtime_settings.hpp"
namespace rsr
{
namespace universal_internal
{
enum class ShaderCmd : int
{
    None,
    OpenBatch,
    SaveBatchAs,
    LoadExample,
    RunAll,
    CancelRun,
    RunJob,
    NewJob,
    RemoveJob,
    AddJobs,
    FixJob,
    ConvertShader,
    PickShader,
    InspectContract,
    InspectJob,
    OpenOutput,
    OpenReport,
    LoadUber,
    ExportUber,
    SaveProject,
    SavePack,
    Validate,
    LoadMaterial,
    ResetReference,
    ReflectSlots,
    AddSlot,
    EditUber,
    OpenUber,
    InspectSource,
    Routes,
    PickSlot,
    LoadLibrary
};
/* One row of the jobs shelf, rebuilt only when the batch, a report or the busy state changes. */
struct ShaderSurface
{
    std::string albedo, normal, gloss, spec, ao;
    float tint[3] = {1, 1, 1}, glossScale = 1;
    bool available = false;
};

// Use only material inputs supplied with the job or its report.
ShaderSurface shader_surface(const V &data, const std::string &base)
{
    ShaderSurface out;
    if (!data.IsObject())
        return out;
    for (auto [name, slot] :
         {std::pair{"albedo", &out.albedo}, std::pair{"normal", &out.normal}, std::pair{"gloss", &out.gloss},
          std::pair{"specular", &out.spec}, std::pair{"ao", &out.ao}})
    {
        auto file = str(data, name);
        if (file.empty())
            continue;
        auto path = path_utf8(file);
        if (path.is_relative())
            path = path_utf8(base) / path;
        std::error_code ec;
        if (fs::is_regular_file(path, ec))
        {
            *slot = path_text(path, false);
            out.available = true;
        }
    }
    if (data.HasMember("c_albedoTint"))
    {
        const auto &tint = data["c_albedoTint"];
        if (tint.IsArray() && tint.Size() >= 3 && tint[0].IsNumber() && tint[1].IsNumber() && tint[2].IsNumber())
        {
            for (unsigned k = 0; k < 3; ++k)
                out.tint[k] = std::clamp(tint[k].GetFloat(), 0.f, 2.f);
            out.available = true;
        }
    }
    if (data.HasMember("c_glossScale") && data["c_glossScale"].IsNumber())
    {
        out.glossScale = std::clamp(data["c_glossScale"].GetFloat(), 0.f, 2.f);
        out.available = true;
    }
    return out;
}

struct ShaderJobView
{
    ShaderSurface sourceSurface, outputSurface;
    std::string id, profile, source, status, reason, fix, package, work, stages, manifest;
    ui::Tone tone = ui::Tone::Dim;
    int state = 0, fixKind = 0;
    bool verified = false;
};
struct ShaderResult
{
    ShaderSurface surface;
    std::string status, reason, package, work, stages, manifest;
    int percent = -1;
    bool verified = false;
};
/* A game material of the reference library. name tells the rows apart; packs are the packages that draw it. */
struct ShaderLibraryItem
{
    std::string label, name, family;
    std::uint64_t guid = 0;
    std::vector<fs::path> packs;
};
/* Render state read from a game package on a worker. adopt: the reference also becomes the edited material. */
struct ShaderRefJob
{
    std::atomic<bool> done = false;
    std::string text, error, family, name;
    bool adopt = true;
};
/* Game textures a loaded material references by GUID ($textures), read from the reference's packages on thumbnail
   workers.
   load guards the opened packages; results guards the decoded DDS bytes and asset names the UI thread reads. */
struct ShaderGameTextures
{
    std::mutex load, results;
    std::vector<fs::path> paths, uiPaths; // uiPaths: UI thread copy, so frames never wait on a worker
    std::vector<Package> packages;
    std::map<std::uint64_t, std::shared_ptr<const std::vector<std::uint8_t>>> dds;
    std::map<std::uint64_t, std::string> names;
};
std::shared_ptr<const std::vector<std::uint8_t>> shader_game_texture_dds(ShaderGameTextures &c, std::uint64_t guid)
{
    {
        std::scoped_lock lock(c.results);
        if (const auto it = c.dds.find(guid); it != c.dds.end())
            return it->second;
    }
    std::scoped_lock lock(c.load);
    {
        std::scoped_lock r(c.results);
        if (const auto it = c.dds.find(guid); it != c.dds.end())
            return it->second;
    }
    if (c.packages.size() != c.paths.size())
    {
        c.packages.clear();
        for (const auto &p : c.paths)
            c.packages.push_back(open_rpak_mapped(p));
    }
    std::shared_ptr<const std::vector<std::uint8_t>> bytes;
    std::string name;
    for (const auto &pkg : c.packages)
    {
        for (const auto &a : pkg.assets)
        {
            if (a.guid != guid || a.type != "txtr")
                continue;
            name = a.name;
            auto e = export_rpak_texture(pkg, a);
            for (auto &f : e.files)
                if (lower(path_text(path_utf8(f.path).extension())) == ".dds")
                {
                    bytes = std::make_shared<const std::vector<std::uint8_t>>(std::move(f.bytes));
                    break;
                }
            break;
        }
        if (bytes)
            break;
    }
    std::scoped_lock r(c.results);
    c.dds[guid] = bytes;
    c.names[guid] = name;
    return bytes;
}
struct ShaderWorkspace
{
    J batch, edits;
    int job = -1, selectedField = -1, materialTab = 0;
    std::map<std::string, std::string> fields;
    std::string settings = "{}", run = "native_run", output, manifest, reportPath;
    std::string renderState = "{}", reference = "{}", referenceName, uberField, uberValue, uberReport;
    bool pack = false, verify = false, advanced = false, stateJson = true, statePopout = false;
    struct Texture
    {
        int slot = 0;
        std::string role = "texture", dds, status;
        bool enabled = true;
        std::uint64_t guid = 0;
    }; // guid: game texture the reference material binds to this slot
    std::shared_ptr<ShaderGameTextures> gameTextures = std::make_shared<ShaderGameTextures>();
    std::vector<Texture> textures, materialTextures, opaqueTextures;
    std::vector<std::string> droppedTextures;
    int dropSlot = -1;
    /* UI state (ui2 S1 and ui3 M7) */
    ShaderCmd cmd = ShaderCmd::None;
    int cmdArg = -1, pendingModule = -1, pendingSpace = -1;
    int propsTab = 0, uberTab = 0, designTab = 0, previewMode = 1, mesh = 0, slot = 0, lastTab = -1;
    bool maximized = false, shelf = true, props = true, library = true, showAllFields = false;
    int orbit = 0, light = 0, frameId = 0;
    /* RePort Shaders lane: bench page (0 plan, 1 log), the page of the right side to return to, and the stage camera
       with the orbit steps and the reset it already followed. */
    int bench = 0, page = 0, cameraOrbit = 0, cameraFrame = 0;
    stage::Camera camera;
    MaterialPreviewOrbit
        cam; // live preview camera from mouse drags; orbit/light steps (O, L, toolbar) add 30 degrees each
    bool showShell = false, previewPending = false, showWrapper = false;
    bool grid = true, flat = false, lightTool = false, revealJob = false;
    /* ReShader page: the start page, the Convert tab, and the Parameters tab with its search and its rarely used rows. */
    bool start = true, convert = false, rare = false, openParameters = false;
    char paramFilter[64]{};
    bool convertOptions = false; // More options of the Convert tab, and its page
    int convertTab = 0;
    std::string fieldsShader, fieldsBuffer; // the files the last read of the parameters was for
    std::string sentEdits, sentOutput; // the changed parameters as last sent to a file, and that file
    std::shared_ptr<State::JobRun> sentRun; // the job that writes it
    std::optional<std::pair<std::string, std::string>> loadAfterExport; // the shader and buffer to read after it
    void framePreview()
    {
        orbit = light = 0;
        cam = {};
        lightTool = false;
        ++frameId;
    }
    float lightYaw = .6f;
    unsigned batchRev = 1, viewRev = 0, builtBatch = 0, builtView = 0, uberRev = 1, tintRev = 0;
    int builtBusy = -1;
    std::uint64_t reportSeen[3] = {0, 0, 0};
    unsigned long long preparedSeen[3] = {0, 0, 0};
    bool preparedInit[3] = {false, false, false};
    std::vector<ShaderJobView> views;
    std::map<std::string, ShaderResult> results;
    int failed = 0, done = 0;
    J uberDoc, routes;
    std::string jobError;
    /* Batch run in flight: request file, run ID, host page, phase (0 idle, 1 queued, 2 running) and live progress. */
    std::string runRequest, runId, runError;
    int runPage = -1, runPhase = 0, runIndex = -1, runCount = 0;
    bool runCancelled = false; // the last run ended by a cancel
    size_t runCompleted = 0, progressSeen = 0;
    std::shared_ptr<ShaderRefJob> refJob;
    std::string logText;
    size_t logSeen = 0;
    std::vector<int> logLines;
    char logLabel[32]{}, attention[32]{};
    std::vector<ShaderLibraryItem> library_items;
    std::uint64_t libraryVersion = 0; // the read of the game materials library_items comes from
    /* The rows the filter leaves and where each starts, measured again only when one of these changes. */
    struct LibraryRows
    {
        std::uint64_t version = 0;
        float width = 0, font = 0;
        std::string filter;
        std::vector<int> items;
        std::vector<float> top; // one more than items: the end of the list
    } libraryRows;
    bool defaultReference = false;    // the starting type still waits for its reference
    char filter[64]{};
    std::map<std::string, ui::ThumbKey, std::less<>> thumbKeys;
    ui::TextureView view;
    std::string viewPath, viewName;
    std::string avgPath;
    std::shared_ptr<std::atomic<std::uint32_t>> avg;
    ImVec4 ballTint{.72f, .70f, .67f, 1};
    float ballGloss = .45f;
    int packCheck = 0;
    bool packFound = false;
    ShaderWorkspace()
    {
        batch.Parse(R"({"target":"apex-s3","jobs":[]})");
        edits.SetObject();
        uberDoc.SetObject();
        routes.SetArray();
        fields["profile"] = "auto";
        fields["pixel"] = fields["vertex"] = "0";
    }
};
ShaderWorkspace &shader_workspace()
{
    static ShaderWorkspace w;
    return w;
}
fs::path shader_home()
{
    return root() / "modules/RePort/porting/shader_tool/converter-prototype";
}
void shader_string(V &object, J::AllocatorType &a, const char *key, const std::string &text)
{
    if (object.HasMember(key))
        object[key].SetString(text.c_str(), a);
    else
        object.AddMember(V(key, a), V(text.c_str(), a), a);
}
void shader_input(const char *label, std::string &text, bool file = false, bool directory = false)
{
    ImGui::PushID(label);
    ui::prop_label(label);
    ImGui::SetNextItemWidth(file || directory ? -40.f : -FLT_MIN);
    ImGui::InputText("##text", &text);
    if (file || directory)
    {
        ImGui::SameLine();
        if (rsr::browse_icon(directory))
        {
            auto p = pick(directory);
            if (!p.empty())
                text = p;
        }
    }
    ImGui::PopID();
}
const V *shader_field(State &s, const char *name)
{
    for (auto &f : s.catalog["tools"][s.tool]["actions"][s.action]["fields"].GetArray())
        if (str(f, "key") == name)
            return &f;
    return nullptr;
}
void shader_option(State &s, const char *name)
{
    if (auto f = shader_field(s, name))
        command_field(s, *f);
}
std::string &shader_value(State &s, const char *name)
{
    auto f = shader_field(s, name);
    if (!f)
        throw Error(std::string("Missing shader field: ") + name);
    return value(s, *f);
}
std::string shader_request(State &s, const char *action, const V &request)
{
    auto path =
        rsr::workspace_root() / "projects" / (std::string("shader-") + action + "-" + std::to_string(GetTickCount64()) + ".json");
    write(path, json(request));
    auto file = path_text(path, false);
    enqueue(s, {"shader-native", action, file});
    return file;
}

/* ---------------------------------------------------------------- shared helpers */
const char *shader_recipe_label(const std::string &profile)
{
    if (profile == "effects-white-gen")
        return "White gen (effects)";
    if (profile == "revenge-fix")
        return "Revenge fix";
    if (profile == "auto")
        return "Automatic";
    return profile.c_str();
}
const char *shader_file_name(const std::string &path)
{
    const auto at = path.find_last_of("/\\");
    return at == std::string::npos ? path.c_str() : path.c_str() + at + 1;
}
void shader_text(ImDrawList *d, ImVec2 p, ImU32 c, const char *text, float clipRight, float size = 0)
{
    ImFont *f = ImGui::GetFont();
    const float fs = size > 0 ? size : ImGui::GetFontSize();
    d->PushClipRect({p.x, p.y - 2}, {clipRight, p.y + fs * 3}, true);
    d->AddText(f, fs, p, c, text);
    d->PopClipRect();
}
/* Report text fingerprint: the report is parsed only when it changes (ui2 section 5). */
std::uint64_t shader_report_stamp(State &s)
{
    std::scoped_lock lock(s.mutex);
    const auto it = s.reports.find(s.page);
    if (it == s.reports.end() || it->second.empty())
        return 0;
    return std::hash<std::string_view>{}(it->second) + it->second.size();
}
void shader_sync_log(State &s, ShaderWorkspace &w)
{
    {
        std::scoped_lock lock(s.mutex);
        if (s.log.size() < w.logSeen)
        {
            w.logText.clear();
            w.logLines.clear();
            w.logSeen = 0;
        }
        if (s.log.size() > w.logSeen)
        {
            w.logText.append(s.log, w.logSeen, std::string::npos);
            w.logSeen = s.log.size();
        }
    }
    if (w.logLines.empty() && !w.logText.empty())
        w.logLines.push_back(0);
    for (size_t at = w.logLines.empty() ? 0 : size_t(w.logLines.back()); at < w.logText.size();)
    {
        const auto nl = w.logText.find('\n', at);
        if (nl == std::string::npos)
            break;
        if (nl + 1 < w.logText.size() || true)
        {
            if (int(nl + 1) != w.logLines.back())
                w.logLines.push_back(int(nl + 1));
        }
        at = nl + 1;
    }
    const int lines =
        int(w.logLines.size()) - (!w.logLines.empty() && w.logLines.back() >= int(w.logText.size()) ? 1 : 0);
    std::snprintf(w.logLabel, sizeof(w.logLabel), lines > 0 ? "Log %d lines" : "Log", lines);
}
void shader_log_view(ShaderWorkspace &w, float height, bool recent = false)
{
    if (recent)
    {
        const auto &m = ui::met();
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_s, m.space_s});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, m.space_xs});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::tok().bg);
        ImGui::BeginChild("recent-log", {0, height}, ImGuiChildFlags_AlwaysUseWindowPadding);
        const int count = int(w.logLines.size());
        for (int i = std::max(0, count - 8); i < count; ++i)
        {
            const auto start = w.logLines[i];
            if (size_t(start) >= w.logText.size())
                break;
            const auto length = (i + 1 < count ? w.logLines[i + 1] - 1 : int(w.logText.size())) - start;
            const std::string_view line(w.logText.data() + start, length);
            const auto &t = ui::tok();
            const auto color = line.find("Failed") != line.npos || line.find("Error") != line.npos ? t.err
                               : line.find("Done") != line.npos                                    ? t.ok
                                                                                                   : t.text;
            rsr::ui::log_entry_separator(i == std::max(0, count - 8));
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::TextWrapped("%.*s", length, line.data());
            ImGui::PopStyleColor();
        }
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4)
            ImGui::SetScrollHereY(1.f);
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
        return;
    }
    const auto &t = ui::tok();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.bg);
    ui::push_font_mono();
    ImGui::BeginChild("log-view", {0, height}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_HorizontalScrollbar);
    const int n = int(w.logLines.size());
    ImGuiListClipper clip;
    clip.Begin(n);
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            const char *b = w.logText.c_str() + w.logLines[i];
            const char *e =
                i + 1 < n ? w.logText.c_str() + w.logLines[i + 1] - 1 : w.logText.c_str() + w.logText.size();
            if (e < b)
                e = b;
            const bool bad = std::search(b, e, "rror", (const char *)"rror" + 4) != e ||
                             std::search(b, e, "ailed", (const char *)"ailed" + 5) != e;
            const bool warn = std::search(b, e, "arning", (const char *)"arning" + 6) != e;
            rsr::ui::log_entry_separator(i == 0);
            if (bad || warn)
                ImGui::PushStyleColor(ImGuiCol_Text, bad ? t.err : t.warn);
            ImGui::TextUnformatted(b, e);
            if (bad || warn)
                ImGui::PopStyleColor();
        }
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4)
        ImGui::SetScrollHereY(1.f);
    ImGui::EndChild();
    ui::pop_font();
    ImGui::PopStyleColor();
}
bool shader_pack_found(State &s, ShaderWorkspace &w)
{
    if (w.packCheck-- <= 0)
    {
        w.packCheck = 120;
        w.packFound = !effective_pack_tool(s).empty();
    }
    return w.packFound;
}
ui::ThumbKey shader_thumb_key(ShaderWorkspace &w, const std::string &path)
{
    const auto it = w.thumbKeys.find(path);
    if (it != w.thumbKeys.end())
        return it->second;
    const auto key = ui::thumb_key_file(path_utf8(path));
    w.thumbKeys.emplace(path, key);
    return key;
}
/* Material preview inputs (ReDesign, ReShader). Rendered only on the GPU by the shared native material preview. */
struct ShaderMaterialPreview
{
    std::string albedo, normal, gloss, spec, ao;
    float tint[3] = {1, 1, 1};
    float gloss_scale = 1.f;
    int shape = 0, orbit = 0, light = 0;
    bool flat = false, closeup = false, cutout = false;
};
/* GPU studio render of authored textures (primary path). */
MaterialPreviewRequest shader_gpu_request(const ShaderMaterialPreview &mp, unsigned side)
{
    auto f = std::make_shared<MaterialPreviewSurface>();
    f->albedo = path_utf8(mp.albedo);
    f->normal = path_utf8(mp.normal);
    f->gloss = path_utf8(mp.gloss);
    f->specular = path_utf8(mp.spec);
    f->ao = path_utf8(mp.ao);
    for (int k = 0; k < 3; ++k)
        f->tint[k] = mp.tint[k];
    f->gloss_scale = mp.gloss_scale;
    f->flat = mp.flat;
    MaterialPreviewRequest r;
    r.surface = std::move(f);
    r.shape = mp.shape == 1 ? MaterialPreviewShape::Cube : MaterialPreviewShape::Sphere;
    r.orbit = mp.orbit;
    r.lighting = mp.light;
    r.side = side;
    r.full_mips = true;
    return r;
}
/* Thumbnail/inspector source: the GPU render only. An empty image without a cancellation is a GPU failure and fails
   the thumbnail (cancelled renders retry later); the live view shows the error text. */
ui::ThumbSource shader_gpu_source(const ShaderMaterialPreview &mp)
{
    auto src = material_preview_source(shader_gpu_request(mp, 0));
    src.render = [gpu = std::move(src.render)](unsigned side) -> ui::RgbaImage {
        const auto epoch = material_preview_epoch();
        auto image = gpu ? gpu(side) : ui::RgbaImage{};
        if (image.rgba.empty() && material_preview_epoch() == epoch)
            throw Error("GPU material preview render failed");
        return image;
    };
    src.label = "Material preview";
    return src;
}
/* Cheap identity hash of the preview inputs (no allocation); write times are folded in by the caller. */
std::uint64_t shader_preview_hash(const ShaderMaterialPreview &mp)
{
    std::uint64_t h = 1469598103934665603ull;
    auto mix = [&](std::uint64_t v) {
        h = (h ^ v) * 1099511628211ull;
    };
    for (const auto *s : {&mp.albedo, &mp.normal, &mp.gloss, &mp.spec, &mp.ao})
        mix(std::hash<std::string>{}(*s));
    for (float f : mp.tint)
        mix(std::uint64_t(std::lround(f * 1000)));
    mix(std::uint64_t(std::lround(mp.gloss_scale * 1000)));
    mix(std::uint64_t(mp.shape));
    mix(mp.orbit);
    mix(mp.light);
    mix(mp.flat);
    if (mp.closeup)
        mix(1);
    mix(mp.cutout);
    return h;
}
std::uint64_t shader_file_stamp(const std::string &path)
{
    if (path.empty())
        return 0;
    std::error_code ec;
    const auto t = fs::last_write_time(path_utf8(path), ec);
    return ec ? 0 : std::uint64_t(t.time_since_epoch().count());
}
/* Big preview: a persistent TextureView whose source renders the material; the inspector does upload, fit and zoom. */
struct ShaderPreviewView
{
    ui::TextureView view;
    bool transparent = false;
    std::uint64_t hash = 0;
    int shape = 0, orbit = 0, light = 0;
    std::shared_ptr<const MaterialPreviewSurface> surface;
};
void shader_preview_update(ShaderPreviewView &pv, const ShaderMaterialPreview &mp, const char *name)
{
    const auto h = shader_preview_hash(mp);
    if (h == pv.hash && pv.view.key)
        return;
    pv.hash = h;
    pv.transparent = mp.cutout;
    std::uint64_t rev = 0;
    for (const auto *s : {&mp.albedo, &mp.normal, &mp.gloss, &mp.spec, &mp.ao})
        rev = rev * 31 + shader_file_stamp(*s);
    char id[48];
    std::snprintf(id, sizeof(id), "material-preview:%016llx", (unsigned long long)h);
    pv.view = ui::TextureView{};
    pv.view.key = ui::thumb_key(id, rev);
    pv.view.source = shader_gpu_source(mp);
    pv.view.name = name;
    pv.view.export_name = "material_preview";
    auto f = std::make_shared<MaterialPreviewSurface>();
    f->albedo = path_utf8(mp.albedo);
    f->normal = path_utf8(mp.normal);
    f->gloss = path_utf8(mp.gloss);
    f->specular = path_utf8(mp.spec);
    f->ao = path_utf8(mp.ao);
    for (int k = 0; k < 3; ++k)
        f->tint[k] = mp.tint[k];
    f->gloss_scale = mp.gloss_scale;
    f->flat = mp.flat;
    pv.surface = std::move(f);
    pv.shape = mp.shape;
    pv.orbit = mp.orbit;
    pv.light = mp.light;
}
/* Live orbit viewport shared by ReDesign and ReShader: the workspace camera plus the O/L steps; drags and resets go
   back to the workspace. */
void shader_live_view(const char *id, const MaterialPreviewRequest &req, int orbitStep, int lightStep, ImVec2 size,
                      bool transparent)
{
    auto &w = shader_workspace();
    const float step = std::numbers::pi_v<float> / 6;
    const MaterialPreviewOrbit in{w.cam.yaw + orbitStep * step, w.cam.pitch, w.cam.zoom,
                                  w.cam.light + lightStep * step};
    MaterialPreviewOrbit out = in;
    MaterialPreviewViewOptions o;
    o.transparent = transparent;
    const auto r = material_preview_view(id, req, out, size.x, size.y, o);
    w.cam.yaw += out.yaw - in.yaw;
    w.cam.pitch = out.pitch;
    w.cam.zoom = out.zoom;
    w.cam.light += out.light - in.light;
    if (r.pending)
        w.previewPending = true;
}
/* Draws the rendered material into rect: big views through the inspector, small ones from the thumbnail cache. */
void shader_preview_draw(const char *id, ShaderPreviewView &pv, ImVec2 size)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    MaterialPreviewRequest req;
    req.surface = pv.surface;
    req.shape = pv.shape == 1 ? MaterialPreviewShape::Cube : MaterialPreviewShape::Sphere;
    shader_live_view(id, req, pv.orbit, pv.light, size, pv.transparent);
    ImGui::SetCursorScreenPos({p.x, p.y + size.y});
    ImGui::Dummy({0, 0});
}
void shader_preview_thumb(ImDrawList *d, const ShaderMaterialPreview &mp, ImVec2 a, ImVec2 b, bool large = false)
{
    const auto &t = ui::tok();
    const auto h = shader_preview_hash(mp);
    char id[48];
    std::snprintf(id, sizeof(id), "material-thumb:%016llx", (unsigned long long)h);
    const auto r = ui::thumbnail(
        ui::thumb_key(id), [&] { return shader_gpu_source(mp); }, large ? ui::ThumbSize::Large : ui::ThumbSize::Small);
    const float side = std::min(b.x - a.x, b.y - a.y);
    const ImVec2 c{(a.x + b.x) * .5f, (a.y + b.y) * .5f};
    const ImVec2 q0{c.x - side * .5f, c.y - side * .5f}, q1{c.x + side * .5f, c.y + side * .5f};
    if (r.ready)
    {
        const float inset = mp.cutout ? .0625f : 0.f;
        d->AddImageRounded(r.texture, q0, q1, {inset, inset}, {1 - inset, 1 - inset}, IM_COL32_WHITE,
                           ui::met().radius_s);
    }
    else
    {
        d->AddCircleFilled({c.x, c.y - side * .04f}, side * .30f, ui::with_alpha(t.raised, 1.f), 48);
        d->AddCircle({c.x, c.y - side * .04f}, side * .30f, t.line, 48, 1.f);
        if (r.pending)
        {
            const float a0 = float(std::fmod(ImGui::GetTime() * 4.0, 6.2831853));
            d->PathArcTo({c.x, c.y - side * .04f}, side * .08f, a0, a0 + 1.9f);
            d->PathStroke(t.faint, 0, 1.5f * ui::met().scale);
        }
    }
}
void shader_spinner(ImDrawList *d, ImVec2 c, float r, ImU32 col)
{
    d->AddCircle(c, r, ui::with_alpha(col, .25f), 0, 2 * ui::met().scale);
    const float a = float(std::fmod(ImGui::GetTime() * 4.0, 6.2831853));
    d->PathArcTo(c, r, a, a + 1.9f);
    d->PathStroke(col, 0, 2 * ui::met().scale);
}
/* Preview stage: flat backdrop matching the renderer's edge colour. */
ImRect shader_stage(const char *id, ShaderWorkspace &w, ImVec2 size)
{
    (void)id;
    (void)w;
    const auto &t = ui::tok();
    auto *d = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImRect bb(p, {p.x + size.x, p.y + size.y});
    d->AddRectFilled(bb.Min, bb.Max, t.bg);
    return bb;
}
void shader_stage_label(ImDrawList *d, ImVec2 centre, const char *text)
{
    const auto &t = ui::tok();
    const auto &m = ui::met();
    ui::push_font_small();
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const ImVec2 a{centre.x - ts.x * .5f - m.space_s, centre.y},
        b{centre.x + ts.x * .5f + m.space_s, centre.y + ts.y + m.space_xs * 2};
    d->AddRectFilled(a, b, t.panel, m.radius_m);
    d->AddRect(a, b, t.line, m.radius_m);
    d->AddText({a.x + m.space_s, a.y + m.space_xs}, t.text, text);
    ui::pop_font();
}
/* Uber field value helpers: values come as "1, 0.96, 0.9" from the reflected editor. */
int shader_parse_floats(const char *text, float *out, int max)
{
    int n = 0;
    const char *p = text;
    while (*p && n < max)
    {
        while (*p == ' ' || *p == ',')
            ++p;
        if (!*p)
            break;
        char *end = nullptr;
        const float v = std::strtof(p, &end);
        if (end == p)
            return -1;
        out[n++] = v;
        p = end;
    }
    while (*p == ' ' || *p == ',')
        ++p;
    return *p ? -1 : n;
}
bool shader_colorish(const char *name)
{
    std::string_view n(name);
    for (const char *k : {"olor", "Color", "tint", "Tint", "lbedo", "Albedo", "mission"})
        if (n.find(k) != std::string_view::npos)
            return true;
    return false;
}
const char *shader_uber_value(ShaderWorkspace &w, const V &field)
{
    const char *name = field.HasMember("name") && field["name"].IsString() ? field["name"].GetString() : "";
    if (w.edits.IsObject())
    {
        const auto it = w.edits.FindMember(name);
        if (it != w.edits.MemberEnd() && it->value.IsString())
            return it->value.GetString();
    }
    return field.HasMember("value") && field["value"].IsString() ? field["value"].GetString() : "";
}
bool shader_has_fields(const ShaderWorkspace &w)
{
    return w.uberDoc.IsObject() && w.uberDoc.HasMember("fields") && w.uberDoc["fields"].IsArray();
}
/* Ball tint and gloss from the uber fields (albedo tint, gloss) and the albedo texture average. */
void shader_update_tint(ShaderWorkspace &w)
{
    const unsigned avg = w.avg ? w.avg->load() : 0u;
    const unsigned rev = w.uberRev * 31u + avg;
    if (rev == w.tintRev)
        return;
    w.tintRev = rev;
    ImVec4 c{.72f, .70f, .67f, 1};
    float gloss = .45f;
    if (avg >> 24)
    {
        c.x = float(avg & 255) / 255.f;
        c.y = float((avg >> 8) & 255) / 255.f;
        c.z = float((avg >> 16) & 255) / 255.f;
    }
    /* Fields arrive in buffer-offset order. Layered shaders repeat the tint and gloss per layer (L0, L1, ...); the
       first match is the base layer, and later layers (zero when unused) must not multiply it to black. */
    bool tinted = false, glossed = false;
    if (shader_has_fields(w))
        for (auto &f : w.uberDoc["fields"].GetArray())
        {
            const char *name = f.HasMember("name") && f["name"].IsString() ? f["name"].GetString() : "";
            std::string_view n(name);
            float v[4];
            const int k = shader_parse_floats(shader_uber_value(w, f), v, 4);
            if (!tinted && k >= 3 && (n.find("lbedo") != n.npos || n.find("iffuse") != n.npos) &&
                (n.find("int") != n.npos || n.find("olor") != n.npos))
            {
                tinted = true;
                c.x *= std::clamp(v[0], 0.f, 2.f);
                c.y *= std::clamp(v[1], 0.f, 2.f);
                c.z *= std::clamp(v[2], 0.f, 2.f);
            }
            else if (!glossed && k == 1 && (n.find("loss") != n.npos || n.find("oughness") != n.npos))
            {
                glossed = true;
                gloss = n.find("oughness") != n.npos ? 1.f - std::clamp(v[0], 0.f, 1.f) : std::clamp(v[0], 0.f, 1.f);
            }
        }
    w.ballTint = {std::clamp(c.x, 0.f, 1.f), std::clamp(c.y, 0.f, 1.f), std::clamp(c.z, 0.f, 1.f), 1};
    w.ballGloss = gloss;
}
void shader_albedo_average(ShaderWorkspace &w, const std::string &path)
{
    if (path == w.avgPath)
        return;
    w.avgPath = path;
    w.avg.reset();
    if (path.empty())
        return;
    auto cell = std::make_shared<std::atomic<std::uint32_t>>(0u);
    w.avg = cell;
    const fs::path file = path_utf8(path);
    ui::thumbnails_post([cell, file] {
        try
        {
            ui::ThumbSource src;
            src.file = file;
            const auto info = ui::texture_source_info(src);
            unsigned mip = 0;
            while (mip + 1 < info.mips && std::max(info.width >> mip, info.height >> mip) > 64)
                ++mip;
            const auto image = ui::decode_texture_mip(src, mip);
            const size_t n = size_t(image.width) * image.height;
            if (!n || image.rgba.size() < n * 4)
            {
                cell->store(1u);
                return;
            }
            double r = 0, g = 0, b = 0;
            for (size_t i = 0; i < n; ++i)
            {
                r += image.rgba[i * 4];
                g += image.rgba[i * 4 + 1];
                b += image.rgba[i * 4 + 2];
            }
            cell->store(IM_COL32(int(r / n), int(g / n), int(b / n), 255));
        }
        catch (...)
        {
            cell->store(1u);
        }
    });
}
/* Reflected uber fields as swatches, sliders, toggles or text; clipped; edits go live into w.edits. */
void shader_uber_fields(ShaderWorkspace &w, bool compact)
{
    const auto &m = ui::met();
    if (!shader_has_fields(w))
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().dim);
        ImGui::TextWrapped("Load the reflected fields to edit this buffer.");
        ImGui::PopStyleColor();
        return;
    }
    auto &fields = w.uberDoc["fields"];
    const int n = int(fields.Size());
    const int shown = compact && !w.showAllFields ? std::min(n, 6) : n;
    ImGuiListClipper clip;
    clip.Begin(shown);
    while (clip.Step())
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
        {
            auto &f = fields[unsigned(i)];
            ImGui::PushID(i);
            const char *name = f.HasMember("name") && f["name"].IsString() ? f["name"].GetString() : "field";
            const char *value = shader_uber_value(w, f);
            const bool editable = flag(f, "editable");
            ui::prop_label(name);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", name);
            float v[4]{};
            const int k = shader_parse_floats(value, v, 4);
            char buffer[160];
            bool changed = false;
            if (!editable)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().faint);
                ImGui::TextUnformatted(value);
                ImGui::PopStyleColor();
            }
            else if (!std::strcmp(value, "true") || !std::strcmp(value, "false"))
            {
                bool b = value[0] == 't';
                if (ImGui::Checkbox("##v", &b))
                {
                    std::snprintf(buffer, sizeof(buffer), "%s", b ? "true" : "false");
                    changed = true;
                }
                RSR_TUT_TARGET_N("buffers.field.", name);
            }
            else if (k >= 3 && shader_colorish(name))
            {
                ImGui::ColorEdit4("##swatch", v,
                                  ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel |
                                      (k == 3 ? ImGuiColorEditFlags_NoAlpha : 0) | ImGuiColorEditFlags_Float |
                                      ImGuiColorEditFlags_HDR);
                RSR_TUT_TARGET_N("buffers.field.", name);
                if (ImGui::IsItemEdited())
                {
                    if (k == 3)
                        std::snprintf(buffer, sizeof(buffer), "%.4g, %.4g, %.4g", v[0], v[1], v[2]);
                    else
                        std::snprintf(buffer, sizeof(buffer), "%.4g, %.4g, %.4g, %.4g", v[0], v[1], v[2], v[3]);
                    changed = true;
                }
                ImGui::SameLine();
                ui::push_font_mono();
                ImGui::TextUnformatted(value);
                ui::pop_font();
            }
            else if (k == 1)
            {
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::DragFloat("##v", &v[0], .005f, 0, 0, "%.3f"))
                {
                    std::snprintf(buffer, sizeof(buffer), "%.5g", v[0]);
                    changed = true;
                }
                RSR_TUT_TARGET_N("buffers.field.", name);
            }
            else
            {
                std::snprintf(buffer, sizeof(buffer), "%s", value);
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::InputText("##v", buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue))
                    changed = true;
                RSR_TUT_TARGET_N("buffers.field.", name);
            }
            if (changed)
            {
                shader_string(w.edits, w.edits.GetAllocator(), name, buffer);
                ++w.uberRev;
            }
            ImGui::PopID();
        }
    if (compact && n > 6)
    {
        ImGui::Dummy({0, m.space_xs});
        char label[48];
        std::snprintf(label, sizeof(label), w.showAllFields ? "Fewer fields##more" : "More fields %d##more", n - 6);
        if (ui::link_button(label, w.showAllFields ? ui::Icon::ChevronUp : ui::Icon::ChevronRight))
            w.showAllFields = !w.showAllFields;
    }
}
void shader_uber_summary(ShaderWorkspace &w)
{
    if (!shader_has_fields(w))
        return;
    const unsigned bytes =
        w.uberDoc.HasMember("bytes") && w.uberDoc["bytes"].IsUint() ? w.uberDoc["bytes"].GetUint() : 0u;
    char text[64];
    std::snprintf(text, sizeof(text), "%u fields", w.uberDoc["fields"].Size());
    ui::chip(text);
    ImGui::SameLine();
    std::snprintf(text, sizeof(text), "%u bytes", bytes);
    ui::chip(text, ui::Tone::Dim);
    if (w.edits.IsObject() && w.edits.MemberCount())
    {
        ImGui::SameLine();
        std::snprintf(text, sizeof(text), "%u edited", w.edits.MemberCount());
        ui::chip(text, ui::Tone::Accent, true);
    }
}
void shader_open(const std::string &path, bool folder)
{
    if (path.empty())
        return;
    const auto p = path_utf8(path);
    ShellExecuteW(nullptr, L"open", (folder ? p.parent_path() : p).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
/* Changed parameters that are in no file yet. The writer never replaces a file, so a file at the sent path holds them. */
bool shader_parameters_unsaved(const ShaderWorkspace &w)
{
    if (!w.edits.IsObject() || !w.edits.MemberCount() ||
        (!w.fieldsShader.empty() && ui::tutorial::in_workspace(path_utf8(w.fieldsShader))))
        return false;
    std::error_code ec;
    return !w.sentRun || w.sentRun->state != State::JobRun::Finished || w.sentRun->code || w.sentEdits != json(w.edits) ||
           !fs::is_regular_file(path_utf8(w.sentOutput), ec);
}
/* The file with the changed parameters is still being written, or waits for its turn. */
bool shader_parameters_saving(const State &s, const ShaderWorkspace &w)
{
    return w.cmd == ShaderCmd::ExportUber ||
           (w.sentRun && w.sentRun->state != State::JobRun::Finished && (s.running || !s.queue.empty()));
}
/* The changed parameters are shared with ReDesign: they belong to its material when it uses the shader they are for. */
bool shader_parameters_of_material(const State &s, const ShaderWorkspace &w)
{
    const auto it = s.values.find("materials/create/shaderset");
    return !w.fieldsShader.empty() && it != s.values.end() && it->second == w.fieldsShader;
}
int shader_parameters_question(HWND owner)
{
    return rsr::dialogs::message(owner, L"The changed parameters are not saved. Save them first?", L"ReShader",
                                 MB_YESNOCANCEL | MB_ICONQUESTION);
}
/* Closing RUT with changed parameters. Saving runs as a job, so RUT closes after it. */
bool shader_parameters_confirm_close(HWND owner)
{
    auto &s = state();
    auto &w = shader_workspace();
    if (!shader_parameters_unsaved(w) || shader_parameters_of_material(s, w))
        return true;
    const int answer = shader_parameters_question(owner);
    if (answer == IDNO)
        return true;
    if (answer == IDYES)
    {
        s.page = BuffersPage;
        s.workspace = true;
        if (!shader_parameters_saving(s, w) || w.sentEdits != json(w.edits))
            w.cmd = ShaderCmd::ExportUber;
        return close_when_saved(owner, [&s, &w] {
            return shader_parameters_saving(s, w)    ? CloseAnswer::Waiting
                   : shader_parameters_unsaved(w) ? CloseAnswer::Stopped
                                                  : CloseAnswer::Done;
        });
    }
    return false;
}
/* Uber reflection through the material-buffer tool, run from ReShader's Uber workspace or from ReDesign. */
void shader_load_uber(State &s, ShaderWorkspace &w, const std::string &shader, const std::string &buffer)
{
    const int tool = s.tool, action = s.action;
    s.tool = BuffersPage;
    s.action = 0;
    try
    {
        if (!shader.empty())
            shader_value(s, "shader") = shader;
        if (!buffer.empty() || tool != BuffersPage)
            shader_value(s, "buffer") = buffer;
        if (shader_value(s, "shader").empty())
            throw Error("Choose an S3 shader set first.");
        shader_value(s, "values").clear();
        w.fieldsShader = shader_value(s, "shader");
        w.fieldsBuffer = shader_value(s, "buffer");
        auto save = shader_value(s, "output");
        shader_value(s, "output").clear();
        enqueue(s, arguments(s));
        shader_value(s, "output") = save;
    }
    catch (...)
    {
        s.tool = tool;
        s.action = action;
        throw;
    }
    s.tool = tool;
    s.action = action;
    w.edits.SetObject();
    w.selectedField = -1;
    ++w.uberRev;
}
/* Merge 2026-12-19: page context helpers. The RePort lanes share the workspace state of the page they came from:
   Shaders lane (ReportShadersPage) and the shader designer (ShadersPage) use slot 0, Materials lane
   (ReportMaterialsPage) and the material designer (MaterialsPage) slot 1, Buffers slot 2. */
int shader_page_slot(int page) /* 0 shaders, 1 materials, 2 Uber buffer */
{
    switch (page)
    {
    case MaterialsPage:
    case ReportMaterialsPage:
        return 1;
    case BuffersPage:
        return 2;
    default:
        return 0; /* ShadersPage, ReportShadersPage */
    }
}
bool shader_materials_context(const State &s)
{
    return shader_page_slot(s.page) == 1;
}

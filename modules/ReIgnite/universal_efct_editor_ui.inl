// EFCT creator/editor page (Season 3 Apex EFCT v2). All format knowledge comes from
// rsr::efct_edit (schema profiles, typed field access, history, pack JSON, RPak writer).
// Compiled as its own translation unit by universal_efct_editor_ui.cpp, inside namespace
// rsr::universal_internal (universal_internal.hpp); entry points in universal_efct_editor.hpp.
namespace EfctEditorWorkspace
{
namespace ee = ::rsr::efct_edit;
namespace kit = ::rsr::ui;
using PackageSet = std::shared_ptr<const std::vector<Package>>;
// Operator group count comes from the format definition (EfctElement::groups), never a literal.
constexpr int kGroups = int(std::tuple_size_v<decltype(EfctElement::groups)>);
static_assert(std::size(ee::kGroupNames) == std::size_t(kGroups), "EFCT group names and groups disagree");

using Doc = ee::OpenEffect;
struct CompileOut
{
    double ms = 0;
    std::uint64_t generation = 0;
    EfctCompileResult result;
    std::string error;
    PackageSet packages;
    std::uint64_t guid = 0;
    EffectPeak peak;
    std::optional<EffectShot> shot;
    std::shared_ptr<const SceneEffectPreparation> scene;
};
struct LoadOut
{
    std::vector<Package> packages;
    std::vector<std::string> errors;
};
// element>=0 && group<0 && child<0 -> element header; op>=0 -> operator; child>=0 -> child link.
struct Selection
{
    int doc = -1, element = -1, group = -1, op = -1, child = -1;
};
struct AssetRef
{
    std::size_t package = 0, asset = 0;
    std::string label;
};
struct Handoff
{
    std::string package, guid;
    std::uint32_t part = 0;
};

#include "universal_efct_art.inl"
struct Ui
{
    std::vector<Doc> docs;
    ee::History history;
    Selection sel;
    fs::path documentPath;
    int documentFormat = 0; // 1 json, 2 rpak
    const ee::Schema *schema = nullptr;
    std::string schemaError;
    bool schemaTried = false;
    std::vector<ee::Template> templates;
    bool templatesLoaded = false;
    std::string templateError;
    PackageSet packages; // own set; falls back to ReSearch's loaded set when null
    rsr::map::Task<LoadOut> loader;
    std::shared_ptr<State::JobRun> pcfRun; // converts PCF files to a package that opens when it is done
    bool loadCommon = true;
    double compileMs = 0;
    bool commonLoaded = false;
    bool autoLoad = false;
    std::string autoTriedFor = "\x01", autoGame;
    const void *compiledSet = nullptr;
    PackageSet autoCommon, merged, mergedFrom; // common.rpak auto-load for package-less documents
    std::vector<AssetRef> efctAssets;
    std::vector<int> assetsShown; // the rows the filter leaves
    std::optional<std::string> assetsShownFor;
    const void *efctAssetsFor = nullptr;
    std::string assetFilter;
    int assetPick = -1;
    bool assetAppend = false;
    bool loadBehind = false; // the packages being loaded belong to the effect that is already open
    int startCard = -1;      // the start page card waiting for a new effect to show its subject on
    bool openAssetPopup = false, openNewPopup = false, openDiscardPopup = false, openPalette = false;
    // --ui-capture: RUT_CAPTURE_OPEN packages are loading; RUT_CAPTURE_SELECT picks the effect once they arrive.
    bool captureActive = false, captureOpenPending = false;
    std::string captureSelect;
    // --ui-capture: the effect plays its first pass while the time with the most live particles is kept (scan), then
    // the preview is paused there (held) for the saved frame.
    enum class CapturePeak
    {
        scan,
        held,
        done
    } capturePeak = CapturePeak::scan;
    std::size_t capturePeakParticles = 0;
    double capturePeakTime = 0, captureLastTime = 0;
    std::string newName = "new_effect";
    int newTemplate = -1;
    std::function<void()> pendingDiscard;
    std::string paletteFilter;
    std::uint64_t paletteRevision = 0;
    int paletteDoc = -1, paletteElement = -1, paletteGroup = -1, palettePickGroup = -1;
    std::string palettePick;
    HWND scene = nullptr;
    bool sceneFailed = false, sceneReady = false;
    std::uint64_t sceneGuid = 0;
    rsr::map::Task<CompileOut> compiler;
    ID3D11Device *device = nullptr; // of the window, lives as long as it
    std::shared_ptr<const SceneEffectPreparation> prepared; // materials of the last compile, for the next one
    std::uint64_t generation = 0;
    double compileDue = 0;
    bool compilePending = false;
    std::string blocker, runtime;
    bool partial = false, compiled = false;
    std::shared_ptr<const EfctProgram> program;
    PackageSet compiledPackages; // what the program was compiled with
    EffectPeak peak;
    std::optional<EffectShot> shot;
    bool playing = true, loop = true;
    float speed = 1;
    double manualTime = 0;
    bool cameraDrag = false;
    std::vector<ee::Issue> issues;
    bool issuesDirty = true;
    bool uncommitted = false;
    int uncommittedDoc = 0;
    std::string uncommittedLabel;
    std::string status, error;
    std::optional<Handoff> handoff;
    // Save into an existing RPak (efct_rpak_patch.hpp).
    std::string patchSource;
    bool patchEvery = false; // write every open effect, wherever it came from
    int patchMode = 0;
    bool patchBackup = true, patchAddMissing = true, openPatchPopup = false, openPatchConfirm = false,
         openPatchResult = false;
    rsr::map::Task<ee::RpakSaveResult> saver;
    ee::History::Snapshot saving; // what the running save writes
    double saverStarted = 0;
    std::optional<ee::RpakSaveResult> patchResult;
    std::vector<std::uint64_t> writtenGuids; // effects Save RPak last wrote to documentPath
    std::string patchError;
    std::map<std::string, EfctOperator> defaultOps;
    std::optional<EfctElement> defaultElement;
    // Docked panels, presets, palette and caches.
    bool expandFlags = false, showOutliner = true, showStack = false, showProperties = true, maximized = false,
         canvasHovered = false;
    int propBack = 1;            // page the back arrow of an operator goes to
    std::string settingsFilter;  // what the settings search looks for
    bool settingsFocus = false;  // put the cursor in the search field
    std::map<int, std::array<float, 3>> points; // control points moved for the preview
    int point = 0;                              // the one the panel and the preview show
    std::shared_ptr<const void> sceneOwner;     // what the scene shows the effect with
    int curvePoint = -1, curvePart = 0;
    bool tight = false, compact = false; // the window has room for 1 pane, or for narrow side panes
    int tightPane = 0;                   // preview, elements, settings
    std::optional<std::tuple<std::string, int, int, int, int>> tightSeen;
    int propTab = 1, stackTab = 0;
    Selection lastSel{-2};
    std::uint64_t revision = 1;
    char outlinerFilter[96]{};
    std::string dock;
    char hudParticles[64]{};
    double hudAt = -1;
    std::vector<std::string> issueWhere;
    std::size_t issueCounts[3]{};
    std::vector<std::string> log;
    std::string seenStatus, seenError;
    char logLabel[32]{};
    kit::Tone logTone = kit::Tone::Dim;
    std::size_t logErrors = 0;
    fs::path namedFor;
    std::string documentName;
};
Ui &ui()
{
    static Ui s;
    return s;
}

// ---- help shown beside the controls (operator_help.json) -----------
struct FieldDoc
{
    std::string meaning;
};
struct PointUse
{
    std::vector<std::uint32_t> settings; // by place in the operator: which control point it uses, and how
    std::vector<std::uint32_t> numbers;  // the settings that hold the number of a point
    std::string use;                     // control points the game fixes for this operator
};
struct PlainHelp
{
    std::map<std::string, std::string> operators;
    std::map<std::string, PointUse> points;
    std::map<std::uint32_t, FieldDoc> settings; // by place in the element header
    std::string error;
};
std::string doc_text(const V &v)
{
    if (v.IsNull())
        return {};
    if (v.IsString())
        return v.GetString();
    if (v.IsArray())
    {
        std::string out;
        for (auto &x : v.GetArray())
        {
            auto t = doc_text(x);
            if (t.empty())
                continue;
            if (!out.empty())
                out += ", ";
            out += t;
        }
        return out;
    }
    rapidjson::StringBuffer b;
    rapidjson::Writer<rapidjson::StringBuffer> w(b);
    v.Accept(w);
    return b.GetString();
}
const PlainHelp &plain_help()
{
    static const PlainHelp help = [] {
        PlainHelp h;
        try
        {
            J j;
            const auto text = read(root() / "modules/ReIgnite/operator_help.json");
            j.Parse(text.c_str());
            if (j.HasParseError() || !j.IsObject() || !j.HasMember("operators") || !j["operators"].IsObject() ||
                !j.HasMember("settings") || !j["settings"].IsObject() ||
                !j.HasMember("control_points") || !j["control_points"].IsObject())
                throw std::runtime_error("The help file is damaged.");
            const auto &ops = j["operators"];
            for (auto it = ops.MemberBegin(); it != ops.MemberEnd(); ++it)
                h.operators[it->name.GetString()] = doc_text(it->value);
            const auto &points = j["control_points"];
            for (auto it = points.MemberBegin(); it != points.MemberEnd(); ++it)
            {
                auto &p = h.points[it->name.GetString()];
                p.use = str(it->value, "use");
                if (it->value.HasMember("settings"))
                    for (const auto &at : it->value["settings"].GetArray())
                        p.settings.push_back(at.GetUint());
                if (it->value.HasMember("numbers"))
                    for (const auto &at : it->value["numbers"].GetArray())
                        p.numbers.push_back(at.GetUint());
            }
            const auto &settings = j["settings"];
            for (auto it = settings.MemberBegin(); it != settings.MemberEnd(); ++it)
                h.settings[std::uint32_t(std::stoul(it->name.GetString(), nullptr, 16))].meaning = doc_text(it->value);
        }
        catch (const std::exception &e)
        {
            h.error = e.what();
        }
        return h;
    }();
    return help;
}
const std::string *op_help(const std::string &name)
{
    const auto &ops = plain_help().operators;
    const auto it = ops.find(name);
    return it == ops.end() ? nullptr : &it->second;
}
const FieldDoc *find_field_doc(const std::map<std::uint32_t, FieldDoc> &m, std::uint32_t offset)
{
    auto it = m.find(offset);
    return it == m.end() ? nullptr : &it->second;
}
using art::counted;
bool busy()
{
    auto &s = ui();
    return s.loader.valid() || s.compiler.valid() || s.saver.valid();
}
void request_edit(const std::string &package, const std::string &guid, std::uint32_t part)
{
    ui().handoff = Handoff{package, guid, part};
}
// Exit path: a document save in flight completes (a half-written file would be lost); loads and compiles are abandoned.
void finish_saves()
{
    auto &s = ui();
    if (s.saver.valid())
        s.saver.wait();
}
void studio_shutdown();
void shutdown()
{
    auto &s = ui();
    if (s.loader.valid())
        s.loader.wait();
    if (s.compiler.valid())
        s.compiler.wait();
    if (s.saver.valid())
        s.saver.wait();
    if (s.scene)
    {
        clear_scene_view(s.scene);
        DestroyWindow(s.scene);
        s.scene = nullptr;
    }
    s.prepared.reset();
    studio_shutdown();
}

bool has_common(const PackageSet &set)
{
    return set && std::any_of(set->begin(), set->end(),
                              [](const Package &p) { return !_wcsicmp(p.path.filename().c_str(), L"common.rpak"); });
}
// Package-less documents resolve against ReSearch's packages plus the auto-loaded common.rpak
// (the shared particle materials every template references) unless that set already has one.
PackageSet active_packages(const State &st)
{
    auto &s = ui();
    if (s.packages && !s.packages->empty())
        return s.packages;
    const bool common = s.loadCommon && s.autoCommon && !s.autoCommon->empty();
    if (st.ruiPackages && !st.ruiPackages->empty())
    {
        if (!common || has_common(st.ruiPackages))
            return st.ruiPackages;
        if (s.mergedFrom != st.ruiPackages || !s.merged)
        {
            auto all = *st.ruiPackages;
            all.insert(all.end(), s.autoCommon->begin(), s.autoCommon->end());
            s.merged = std::make_shared<const std::vector<Package>>(std::move(all));
            s.mergedFrom = st.ruiPackages;
        }
        return s.merged;
    }
    if (common)
        return s.autoCommon;
    static const PackageSet empty = std::make_shared<const std::vector<Package>>();
    return empty;
}
HWND owner_window()
{
    auto *v = ImGui::GetMainViewport();
    return static_cast<HWND>(v->PlatformHandleRaw ? v->PlatformHandleRaw : v->PlatformHandle);
}
std::string lower(std::string t)
{
    for (auto &c : t)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return t;
}
// Case-insensitive substring test without allocating lowered copies (runs per row per frame).
bool matches(std::string_view text, std::string_view filter)
{
    const auto fold = [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    };
    return filter.empty() || std::search(text.begin(), text.end(), filter.begin(), filter.end(), fold) != text.end();
}

std::vector<fs::path> file_dialog(bool save, const wchar_t *title, const wchar_t *filter, const wchar_t *extension,
                                  bool multiple = false)
{
    return rsr::dialogs::choose({.title = title,
                                 .types = filter,
                                 .extension = extension,
                                 .save = save,
                                 .multiple = multiple,
                                 .owner = owner_window()});
}

// ---- document helpers ----------------------------------------------------------------------
Doc *current()
{
    auto &s = ui();
    return s.sel.doc >= 0 && s.sel.doc < int(s.docs.size()) ? &s.docs[s.sel.doc] : nullptr;
}
void schedule_compile()
{
    auto &s = ui();
    s.compilePending = true;
    s.compileDue = ImGui::GetTime() + .15;
}
void clamp_selection()
{
    auto &s = ui();
    auto &q = s.sel;
    if (s.docs.empty())
    {
        q = {};
        return;
    }
    q.doc = std::clamp(q.doc, 0, int(s.docs.size()) - 1);
    auto &def = s.docs[q.doc].def;
    if (q.element >= int(def.elements.size()))
    {
        q.element = int(def.elements.size()) - 1;
        q.group = q.op = q.child = -1;
    }
    if (q.element < 0)
    {
        q.group = q.op = q.child = -1;
        return;
    }
    auto &e = def.elements[q.element];
    if (q.group >= 0 && q.op >= int(e.groups[q.group].size()))
        q.op = int(e.groups[q.group].size()) - 1;
    if (q.op < 0)
        q.group = -1;
    if (q.child >= int(e.children.size()))
        q.child = int(e.children.size()) - 1;
}
// ---- tutorials: events of real edits, reported from the shared commit path ------------------------------
void tutorial_edit_event(std::string_view label)
{
    const auto starts = [&](std::string_view t) { return label.substr(0, t.size()) == t; };
    if (label == "Add element")
        RSR_TUT_EVENT("reignite.element_added");
    else if (label == "Duplicate element")
        RSR_TUT_EVENT("reignite.element_duplicated");
    else if (label == "Move element")
        RSR_TUT_EVENT("reignite.element_moved");
    else if (label == "Edit element Name")
        RSR_TUT_EVENT("reignite.element_renamed");
    else if (label == "Edit element Material")
        RSR_TUT_EVENT("reignite.material_edited");
    else if (label == "Edit element Max particles")
        RSR_TUT_EVENT("reignite.max_particles_edited");
    else if (label == "Add child link")
        RSR_TUT_EVENT("reignite.child_added");
    else if (label == "Set child target")
        RSR_TUT_EVENT("reignite.child_target_set");
    else if (label == "Edit child time")
        RSR_TUT_EVENT("reignite.child_time_edited");
    else if (label == "Duplicate operator")
        RSR_TUT_EVENT("reignite.operator_duplicated");
    else if (label == "Move operator")
        RSR_TUT_EVENT("reignite.operator_moved");
    else if (starts("Delete ") && label != "Delete child link")
        RSR_TUT_EVENT("reignite.selection_deleted");
    else if (label.find(": Reset ") != std::string_view::npos)
        RSR_TUT_EVENT("reignite.field_reset");
    else if (label.find(": Edit ") != std::string_view::npos)
        RSR_TUT_EVENT("reignite.field_edited");
}
void commit(int doc, std::string label)
{
    auto &s = ui();
    if (doc < 0 || doc >= int(s.docs.size()))
        return;
    if (rsr::ui::tutorial::g_live)
        tutorial_edit_event(label);
    try
    {
        s.history.edit(std::size_t(doc), s.docs[doc], std::move(label));
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
    s.issuesDirty = true;
    s.uncommitted = false;
    ++s.revision;
    if (doc == s.sel.doc)
        schedule_compile();
}
void commit(std::string label)
{
    commit(ui().sel.doc, std::move(label));
}
void live_change(std::string label)
{
    auto &s = ui();
    s.uncommitted = true;
    s.uncommittedDoc = s.sel.doc;
    s.uncommittedLabel = std::move(label);
}
// An edit still in progress becomes a step, so a save or undo that follows covers it.
void settle_edit()
{
    if (ui().uncommitted)
        commit(ui().uncommittedDoc, ui().uncommittedLabel);
}
bool unsaved()
{
    return ui().uncommitted || ui().history.unsaved();
}
// saved: the effects are what the file at `path` holds; a new effect is not saved anywhere yet.
// source: the package they were opened from.
void adopt_document(std::vector<EfctDefinition> defs, bool append, const fs::path &path = {}, int format = 0, bool saved = true,
                    const fs::path &source = {})
{
    auto &s = ui();
    if (append)
        settle_edit();
    s.uncommitted = false;
    if (!append)
    {
        s.docs.clear();
        s.documentPath = path;
        s.documentFormat = format;
    }
    const int first = int(s.docs.size());
    for (auto &d : defs)
        s.docs.push_back({std::move(d), source});
    if (append)
        s.history.add(std::span(s.docs).subspan(std::size_t(first)), "Add effect");
    else
        s.history.reset(s.docs, saved);
    s.sel = {};
    if (first < int(s.docs.size()))
    {
        s.sel.doc = first;
        if (!s.docs[first].def.elements.empty())
            s.sel.element = 0;
    }
    s.issuesDirty = true;
    s.sceneGuid = 0;
    ++s.revision;
    schedule_compile();
}
// A new attempt starts without the error of the last one; the same error again is reported again.
void forget_error()
{
    ui().error.clear();
    ui().seenError.clear();
}
void guard_discard(std::function<void()> action)
{
    auto &s = ui();
    if (unsaved())
    {
        s.pendingDiscard = std::move(action);
        s.openDiscardPopup = true;
    }
    else
        action();
}
std::vector<EfctDefinition> all_definitions()
{
    std::vector<EfctDefinition> out;
    for (auto &d : ui().docs)
        out.push_back(d.def);
    return out;
}
// The state undo or redo went to. It shows the effect that step changed.
void show_history()
{
    auto &s = ui();
    const auto count = s.docs.size();
    s.docs = s.history.effects();
    if (const int doc = int(s.history.changed()); doc != s.sel.doc || count != s.docs.size())
    {
        s.sel = {doc, 0};
        s.sceneGuid = 0;
    }
    ++s.revision;
    s.issuesDirty = true;
    clamp_selection();
    schedule_compile();
}
void undo()
{
    settle_edit();
    if (ui().history.undo())
    {
        show_history();
        RSR_TUT_EVENT("reignite.undone");
    }
}
void redo()
{
    settle_edit();
    if (ui().history.redo())
    {
        show_history();
        RSR_TUT_EVENT("reignite.redone");
    }
}

// Child links index elements; keep them valid across reorder/delete (-1 drops the link).
void remap_children(EfctDefinition &def, const std::vector<int> &map)
{
    for (auto &e : def.elements)
    {
        std::vector<EfctChild> kept;
        for (auto c : e.children)
        {
            if (c.index < map.size())
            {
                if (map[c.index] < 0)
                    continue;
                c.index = std::uint32_t(map[c.index]);
            }
            kept.push_back(c);
        }
        e.children = std::move(kept);
    }
}
void move_element(EfctDefinition &def, int from, int to)
{
    const int n = int(def.elements.size());
    if (from < 0 || from >= n || to < 0 || to >= n || from == to)
        return;
    std::vector<int> order(n);
    for (int i = 0; i < n; ++i)
        order[i] = i;
    const int moved = order[from];
    order.erase(order.begin() + from);
    order.insert(order.begin() + to, moved);
    std::vector<EfctElement> next;
    std::vector<int> map(n);
    for (int k = 0; k < n; ++k)
    {
        next.push_back(std::move(def.elements[order[k]]));
        map[order[k]] = k;
    }
    def.elements = std::move(next);
    remap_children(def, map);
}
void delete_element(EfctDefinition &def, int index)
{
    const int n = int(def.elements.size());
    if (index < 0 || index >= n)
        return;
    std::vector<int> map(n);
    for (int i = 0; i < n; ++i)
        map[i] = i < index ? i : i == index ? -1 : i - 1;
    def.elements.erase(def.elements.begin() + index);
    remap_children(def, map);
}
void duplicate_element(EfctDefinition &def, int index)
{
    const int n = int(def.elements.size());
    if (index < 0 || index >= n)
        return;
    std::vector<int> map(n);
    for (int i = 0; i < n; ++i)
        map[i] = i <= index ? i : i + 1;
    remap_children(def, map);
    auto copy = ee::duplicate_element(def.elements[index], all_definitions());
    def.elements.insert(def.elements.begin() + index + 1, std::move(copy));
}
template <class T> void move_in(std::vector<T> &v, int from, int to)
{
    if (from < 0 || to < 0 || from >= int(v.size()) || to >= int(v.size()) || from == to)
        return;
    T item = std::move(v[from]);
    v.erase(v.begin() + from);
    v.insert(v.begin() + to, std::move(item));
}

// ---- schema helpers --------------------------------------------------------------------------
const ee::Schema *schema()
{
    auto &s = ui();
    if (!s.schemaTried)
    {
        s.schemaTried = true;
        try
        {
            s.schema = &ee::Schema::get(root());
        }
        catch (const std::exception &e)
        {
            s.schemaError = e.what();
        }
    }
    return s.schema;
}
const ee::OperatorSchema *op_schema(const EfctOperator &op, int group)
{
    auto *sc = schema();
    return sc ? sc->find(op.name, group) : nullptr;
}
bool engine_loads(const std::string &name, int group)
{
    auto *sc = schema();
    if (!sc)
        return true;
    try
    {
        return sc->loads_in_engine(name, group);
    }
    catch (...)
    {
        return true;
    }
}
const EfctOperator *default_operator(const ee::OperatorSchema &o)
{
    auto &s = ui();
    const auto key = std::to_string(o.group) + ":" + o.name;
    auto it = s.defaultOps.find(key);
    if (it == s.defaultOps.end())
    {
        try
        {
            it = s.defaultOps.emplace(key, ee::make_operator(o)).first;
        }
        catch (...)
        {
            return nullptr;
        }
    }
    return &it->second;
}
const EfctElement *default_element()
{
    auto &s = ui();
    if (!s.defaultElement)
    {
        try
        {
            s.defaultElement = ee::make_element("default");
        }
        catch (...)
        {
            return nullptr;
        }
    }
    return &*s.defaultElement;
}
bool same_value(const ee::Value &a, const ee::Value &b)
{
    return a.s == b.s && a.f[0] == b.f[0] && a.f[1] == b.f[1] && a.f[2] == b.f[2] && a.f[3] == b.f[3];
}
std::string hex_bytes(const Bytes &b, std::size_t offset, std::size_t size)
{
    std::string out;
    out.reserve(size * 3);
    char t[4];
    for (std::size_t i = offset; i < offset + size && i < b.size(); ++i)
    {
        std::snprintf(t, sizeof(t), "%02X ", b[i]);
        out += t;
    }
    return out;
}
void field_tooltip(const ee::FieldSchema &f, const FieldDoc *doc = nullptr)
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
        return;
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26);
    ImGui::TextUnformatted(f.name.c_str());
    if (doc && !doc->meaning.empty())
        ImGui::TextUnformatted(doc->meaning.c_str());
    if (!f.default_text.empty())
        ImGui::TextDisabled("Default: %s", f.default_text.c_str());
    if (!f.editable)
        ImGui::TextDisabled("RUT fills this in when you save.");
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}



void hex_view(const char *id, const Bytes &bytes, const std::vector<ee::FieldSchema> *fields)
{
    std::vector<bool> covered(bytes.size(), false);
    if (fields)
        for (auto &f : *fields)
            for (std::uint32_t i = f.offset; i < f.offset + f.size && i < bytes.size(); ++i)
                covered[i] = true;
    std::size_t loose = 0;
    for (bool c : covered)
        loose += !c;
    if (fields && loose)
        ImGui::TextDisabled("RUT does not know what the highlighted parts do.");
    const float h = std::min(ImGui::GetTextLineHeightWithSpacing() * (float(bytes.size() + 15) / 16 + 1),
                             ImGui::GetTextLineHeightWithSpacing() * 14);
    ImGui::BeginChild(id, {0, h}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    ImGuiListClipper clip;
    clip.Begin(int((bytes.size() + 15) / 16));
    while (clip.Step())
        for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row)
        {
            ImGui::TextDisabled("%04X", row * 16);
            for (int c = 0; c < 16; ++c)
            {
                std::size_t i = std::size_t(row) * 16 + c;
                if (i >= bytes.size())
                    break;
                ImGui::SameLine(0, c == 8 ? 10.f : 5.f);
                if (fields && !covered[i])
                    ImGui::TextColored({1, .7f, .35f, 1}, "%02X", bytes[i]);
                else
                    ImGui::Text("%02X", bytes[i]);
            }
        }
    ImGui::EndChild();
}

// ---- packages ----------------------------------------------------------------------------------
void start_load(std::vector<fs::path> paths, PackageSet base)
{
    auto &s = ui();
    if (s.loader.valid() || paths.empty())
        return;
    if (s.loadCommon)
    {
        std::set<fs::path> dirs;
        for (auto &p : paths)
            dirs.insert(p.parent_path());
        for (auto &d : dirs)
        {
            auto c = d / "common.rpak";
            std::error_code ec;
            if (fs::exists(c, ec) && std::none_of(paths.begin(), paths.end(), [&](auto &p) {
                    return !_wcsicmp(p.filename().c_str(), L"common.rpak");
                }))
                paths.push_back(c);
        }
    }
    if (base)
        for (auto &p : *base)
            paths.erase(std::remove_if(paths.begin(), paths.end(),
                                       [&](auto &x) {
                                           std::error_code ec;
                                           return fs::equivalent(x, p.path, ec);
                                       }),
                        paths.end());
    s.status = "Loading " + counted(paths.size(), "package", "packages") + "...";
    s.loader = rsr::map::map_async([paths = std::move(paths), base] {
        LoadOut out;
        if (base)
            out.packages = *base;
        const rsr::job_log::Job log("reignite", "open " + std::to_string(paths.size()) + " package(s)");
        rsr::job_log::step("Open packages", paths.size());
        for (auto &p : paths)
        {
            try
            {
                out.packages.push_back(rsr::job_log::item("package", path_text(p, false), [&] { return open_rpak(p); }));
            }
            catch (const std::exception &e)
            {
                out.errors.push_back(path_text(p.filename()) + ": " + e.what());
            }
        }
        return out;
    });
}
void rebuild_assets(const PackageSet &set)
{
    auto &s = ui();
    if (s.efctAssetsFor == set.get())
        return;
    s.efctAssetsFor = set.get();
    s.efctAssets.clear();
    s.assetsShownFor.reset();
    s.assetPick = -1;
    if (!set)
        return;
    for (std::size_t p = 0; p < set->size(); ++p)
    {
        auto &pkg = (*set)[p];
        if (pkg.format != "rpak")
            continue;
        for (std::size_t a = 0; a < pkg.assets.size(); ++a)
        {
            auto &asset = pkg.assets[a];
            if (asset.type != "efct")
                continue;
            s.efctAssets.push_back(
                {p, a,
                 (asset.name.empty() ? hex64(asset.guid) : asset.name) + "  [" + path_text(pkg.path.filename()) + "]"});
        }
    }
    std::sort(s.efctAssets.begin(), s.efctAssets.end(), [](auto &a, auto &b) { return a.label < b.label; });
}
void open_asset(const PackageSet &set, std::size_t p, std::size_t a, bool append)
{
    auto &s = ui();
    try
    {
        auto def = inspect_efct((*set)[p], (*set)[p].assets[a]);
        if (def.guid == 0)
            def.guid = (*set)[p].assets[a].guid;
        s.packages = set;
        std::vector<EfctDefinition> defs;
        defs.push_back(std::move(def));
        adopt_document(std::move(defs), append, (*set)[p].path, 0, true, (*set)[p].path);
        const auto &opened = (*set)[p].assets[a];
        s.status = "Opened " + (opened.part ? opened.name + " of " : std::string()) + s.docs.back().def.name;
    }
    catch (const std::exception &e)
    {
        s.error = std::string("The effect could not be opened. ") + e.what();
    }
}
void resolve_handoff(const State &st)
{
    auto &s = ui();
    if (!s.handoff)
        return;
    auto request = std::move(*s.handoff);
    s.handoff.reset();
    auto set = st.ruiPackages;
    if (!set || set->empty())
    {
        s.error = "ReSearch has no packages open, so the effect could not be found.";
        return;
    }
    std::uint64_t guid = 0;
    try
    {
        auto g = request.guid;
        if (g.rfind("0x", 0) == 0 || g.rfind("0X", 0) == 0)
            g = g.substr(2);
        guid = std::stoull(g, nullptr, 16);
    }
    catch (...)
    {
        s.error = "The effect could not be found. Open it again from ReSearch.";
        return;
    }
    for (std::size_t p = 0; p < set->size(); ++p)
    {
        auto &pkg = (*set)[p];
        if (_stricmp(path_text(pkg.path, false).c_str(), request.package.c_str()) &&
            _stricmp(path_text(pkg.path).c_str(), request.package.c_str()))
            continue;
        for (std::size_t a = 0; a < pkg.assets.size(); ++a)
            if (pkg.assets[a].guid == guid && pkg.assets[a].type == "efct" && pkg.assets[a].part == request.part)
            {
                guard_discard([set, p, a] { open_asset(set, p, a, false); });
                return;
            }
    }
    for (std::size_t p = 0; p < set->size(); ++p)
        for (std::size_t a = 0; a < (*set)[p].assets.size(); ++a)
            if ((*set)[p].assets[a].guid == guid && (*set)[p].assets[a].type == "efct" &&
                (*set)[p].assets[a].part == request.part)
            {
                guard_discard([set, p, a] { open_asset(set, p, a, false); });
                return;
            }
    s.error = "The effect is not in the packages open in ReSearch.";
}

// ---- background work ---------------------------------------------------------------------------
// common.rpak under the user's configured game folder (Settings > Game folder): accepts the game
// root, its paks folder or paks\\Win64 directly.
fs::path configured_common_rpak(const State &st)
{
    auto it = st.deps.find("gamePaks");
    if (it == st.deps.end() || it->second.empty())
        return {};
    auto root = path_utf8(it->second);
    std::error_code ec;
    if (fs::is_regular_file(root, ec))
        root = root.parent_path();
    for (auto dir : {root, root / "Win64", root / "paks" / "Win64"})
    {
        auto c = dir / "common.rpak";
        if (fs::is_regular_file(c, ec))
            return c;
    }
    return {};
}
// Package-less documents (New/template/JSON) use ReSearch's packages via active_packages(); when
// that set has no common.rpak, common.rpak is loaded once in the background: beside ReSearch's
// packages (same game build) or else from the configured game folder. Recompile when the set changes.
void auto_packages(const State &st)
{
    auto &s = ui();
    if (!current())
        return;
    const auto chosen = st.deps.find("gamePaks");
    if (const auto game = chosen == st.deps.end() ? std::string{} : chosen->second; s.autoGame != game && !s.loader.valid())
    {
        s.autoGame = game;
        s.autoCommon.reset(); // the shared materials of the game before
    }
    auto set = active_packages(st);
    if (s.loadCommon && !has_common(set) && !s.loader.valid())
    {
        fs::path common;
        std::error_code ec;
        if (st.ruiPackages)
            for (auto &p : *st.ruiPackages)
            {
                auto c = p.path.parent_path() / "common.rpak";
                if (fs::is_regular_file(c, ec))
                {
                    common = c;
                    break;
                }
            }
        if (common.empty())
            common = configured_common_rpak(st);
        auto configured = st.deps.find("gamePaks");
        const std::string key =
            path_text(common) + "|" + (configured == st.deps.end() ? std::string() : configured->second);
        if (s.autoTriedFor != key)
        {
            s.autoTriedFor = key;
            if (common.empty())
                s.status = "Choose the game folder in Settings to see the game's materials. Until then the preview uses "
                           "placeholders.";
            else
            {
                s.autoLoad = true;
                s.status = "Loading " + path_text(common) + " in the background...";
                s.loader = rsr::map::map_async([common] {
                    LoadOut out;
                    try
                    {
                        const rsr::job_log::Job log("reignite", "open the common package");
                        out.packages.push_back(rsr::job_log::item("package", path_text(common, false), [&] { return open_rpak(common); }, false));
                    }
                    catch (const std::exception &e)
                    {
                        out.errors.push_back(path_text(common.filename()) + ": " + e.what());
                    }
                    return out;
                });
            }
        }
    }
    if (s.compiled && !s.compilePending && !s.compiler.valid() && set.get() != s.compiledSet)
        schedule_compile();
}
void place_weapon();
void point_overlay(const ImRect &canvas);
#include "universal_efct_layout.inl"
#include "universal_efct_pictures.inl"
// Takes the result of a finished package save.
void collect_save()
{
    auto &s = ui();
    if (!s.saver.valid() || s.saver.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    try
    {
        s.patchResult = s.saver.get();
        s.patchError.clear();
        if (std::erase_if(s.saving.effects, [&](const auto &e) {
                return std::ranges::find(s.patchResult->skipped, e->effect.def.guid) != s.patchResult->skipped.end();
            }))
            s.saving.whole = false;
        s.history.mark_saved(s.saving);
        s.status = "Saved into " + path_text(s.patchResult->written);
        RSR_TUT_EVENT("reignite.package_saved");
    }
    catch (const std::exception &e)
    {
        s.patchResult.reset();
        s.patchError = e.what();
        s.status = "Not saved";
    }
    s.openPatchResult = true;
}
void fit_camera();
void collect(const State &st)
{
    auto &s = ui();
    if (s.loader.valid() && s.loader.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        try
        {
            auto out = s.loader.get();
            auto loaded = std::make_shared<const std::vector<Package>>(std::move(out.packages));
            s.status = "Loaded " + counted(loaded->size(), "package", "packages");
            if (!out.errors.empty())
            {
                s.error.clear();
                for (auto &e : out.errors)
                    s.error += e + "\n";
            }
            // The auto-loaded common.rpak is kept apart so ReSearch's set stays live (active_packages merges it).
            if (s.autoLoad)
            {
                s.autoCommon = loaded;
                s.merged.reset();
                s.mergedFrom.reset();
                s.commonLoaded = !loaded->empty();
            }
            else
            {
                s.packages = loaded;
                rebuild_assets(s.packages);
                s.openAssetPopup = !s.loadBehind || s.docs.empty();
                if (s.captureOpenPending)
                {
                    // Same route as picking a row in "Open EFCT asset" and pressing Open.
                    s.captureOpenPending = false;
                    const auto want = lower(s.captureSelect);
                    for (int i = 0; !want.empty() && i < int(s.efctAssets.size()); ++i)
                        if (lower(s.efctAssets[i].label).find(want) != std::string::npos)
                        {
                            s.assetPick = i;
                            const auto a = s.efctAssets[i];
                            const auto set = s.packages;
                            guard_discard([set, a] { open_asset(set, a.package, a.asset, false); });
                            s.openAssetPopup = false;
                            break;
                        }
                    if (s.openAssetPopup)
                        s.assetFilter = s.captureSelect;
                }
            }
            s.autoLoad = s.loadBehind = false;
            schedule_compile();
        }
        catch (const std::exception &e)
        {
            s.error = e.what();
            s.autoLoad = s.loadBehind = false;
            s.captureOpenPending = false;
        }
    }
    auto_packages(st);
    collect_save();
    if (s.compiler.valid() && s.compiler.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        CompileOut out;
        try
        {
            out = s.compiler.get();
        }
        catch (const std::exception &e)
        {
            out.error = e.what();
            out.generation = s.generation;
        }
        if (out.generation == s.generation)
        {
            s.compileMs = out.ms;
            s.compiled = true;
            s.program = out.result.program;
            s.compiledPackages = out.packages;
            s.peak = out.peak;
            s.shot = out.shot;
            s.prepared = out.scene;
            s.runtime = out.result.runtime;
            s.blocker = out.error.empty() ? out.result.blocker : out.error;
            s.partial = s.program && !s.blocker.empty();
            if (!document_picture().ready)
                request_document_still();
            if (s.scene)
            {
                if (s.program)
                {
                    auto owner = std::make_shared<std::pair<PackageSet, std::shared_ptr<const EfctProgram>>>(
                        out.packages, s.program);
                    try
                    {
                        auto status = set_scene_effect(s.scene, s.program, owner, *out.packages, out.guid, out.scene);
                        s.sceneReady = status.ready;
                        if (!status.blocker.empty())
                        {
                            if (!status.ready || s.blocker.empty())
                                s.blocker = status.blocker;
                            else if (s.blocker.find(status.blocker) == std::string::npos)
                                s.blocker += "; " + status.blocker;
                        }
                        s.partial = s.program && !s.blocker.empty();
                        s.sceneOwner = owner;
                        if (status.ready)
                        {
                            place_weapon();
                            s.hudAt = -1;
                            set_scene_loop(s.scene, s.loop);
                            if (s.sceneGuid != out.guid)
                            {
                                fit_camera();
                                s.sceneGuid = out.guid;
                            }
                        }
                        else
                            s.sceneGuid = 0; // nothing is on show, so there is no view to keep
                    }
                    catch (const std::exception &e)
                    {
                        s.sceneReady = false;
                        s.sceneGuid = 0;
                        s.blocker = e.what();
                    }
                }
                else
                {
                    clear_scene_view(s.scene);
                    s.sceneReady = false;
                    s.sceneGuid = 0;
                }
            }
        }
    }
    if (s.compilePending && !s.compiler.valid() && ImGui::GetTime() >= s.compileDue)
    {
        s.compilePending = false;
        if (auto *d = current())
        {
            auto def = d->def;
            auto set = active_packages(st);
            s.compiledSet = set.get();
            const auto generation = ++s.generation;
            const auto guid = def.guid;
            s.compiler = rsr::map::map_async([def = std::move(def), set, generation, guid, device = s.device, previous = s.prepared,
                                                          frame = s.sceneGuid != guid] {
                CompileOut o;
                o.generation = generation;
                o.packages = set;
                o.guid = guid;
                const auto start = std::chrono::steady_clock::now();
                try
                {
                    o.result = compile_efct(def, *set);
                    if (o.result.program)
                    {
                        o.peak = effect_peak(*o.result.program);
                        o.shot = effect_shot(*o.result.program, o.peak.time, 0);
                        // The scene view reports what it cannot show; without a preparation it does this work itself.
                        if (device)
                            o.scene = prepare_scene_effect(device, o.result.program, set, *set, frame, previous);
                    }
                }
                catch (const std::exception &e)
                {
                    o.error = e.what();
                }
                o.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                return o;
            });
        }
        else
        {
            s.program.reset();
            s.compiled = false;
            if (s.scene)
            {
                clear_scene_view(s.scene);
                s.sceneReady = false;
            }
        }
    }
}

// ---- toolbar and popups ------------------------------------------------------------------------
void save_json(bool ask)
{
    auto &s = ui();
    if (s.docs.empty())
        return;
    fs::path path = s.documentFormat == 1 && !ask ? s.documentPath : fs::path();
    if (path.empty())
    {
        auto picked =
            file_dialog(true, L"Save effect as JSON", L"Effect JSON (*.json)\0*.json\0All files\0*.*\0\0", L"json");
        if (picked.empty())
            return;
        path = picked[0];
    }
    forget_error();
    try
    {
        settle_edit();
        auto defs = all_definitions();
        write(path, ee::to_pack_json(defs));
        s.documentPath = path;
        s.documentFormat = 1;
        s.history.mark_saved(s.history.snapshot());
        s.status = "Saved " + path_text(path);
        RSR_TUT_EVENT("reignite.json_saved");
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
}
void save_rpak(bool ask)
{
    auto &s = ui();
    if (s.docs.empty())
        return;
    fs::path path = s.documentFormat == 2 && !ask ? s.documentPath : fs::path();
    if (path.empty())
    {
        auto picked =
            file_dialog(true, L"Save as a new RPak", L"RPak (*.rpak)\0*.rpak\0All files\0*.*\0\0", L"rpak");
        if (picked.empty())
            return;
        path = picked[0];
    }
    forget_error();
    try
    {
        settle_edit();
        auto defs = all_definitions();
        std::vector<std::uint64_t> guids;
        for (const auto &d : defs)
            guids.push_back(d.guid);
        // A package that holds more than this document is not written anew: Save into RPak replaces the effects in it
        // and keeps the rest, after its own question.
        if (fs::exists(path))
        {
            auto own = guids;
            if (s.documentFormat == 2 && path == s.documentPath)
                own.insert(own.end(), s.writtenGuids.begin(), s.writtenGuids.end());
            if (const auto others = ee::other_assets(path, own); !others.empty())
            {
                s.patchSource = path_text(path, false);
                s.patchEvery = true;
                s.patchMode = 1;
                s.patchAddMissing = true;
                s.openPatchConfirm = true;
                s.status = path_text(path.filename()) + " also holds " + counted(others.size(), "other asset", "other assets");
                return;
            }
        }
        ee::save_rpak(defs, path);
        s.writtenGuids = std::move(guids);
        s.documentPath = path;
        s.documentFormat = 2;
        s.history.mark_saved(s.history.snapshot());
        s.status = "Wrote " + path_text(path);
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
}
// Open effects that a save into `package` writes: the ones opened from it and the ones that come from no package. For a
// package that none of them came from, all.
std::vector<std::size_t> patch_effects(const fs::path &package)
{
    auto &s = ui();
    std::map<fs::path, bool> same;
    const auto from = [&](const fs::path &source) {
        const auto [found, fresh] = same.try_emplace(source, source == package);
        if (std::error_code ec; fresh && !found->second)
            found->second = fs::equivalent(source, package, ec);
        return found->second;
    };
    const bool every = s.patchEvery || std::ranges::none_of(s.docs, [&](const Doc &d) { return !d.source.empty() && from(d.source); });
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < s.docs.size(); ++i)
        if (every || s.docs[i].source.empty() || from(s.docs[i].source))
            out.push_back(i);
    return out;
}
void start_patch(fs::path source, fs::path out, bool overwrite)
{
    auto &s = ui();
    if (s.saver.valid() || s.docs.empty())
        return;
    settle_edit();
    s.saving = s.history.snapshot();
    std::vector<EfctDefinition> defs;
    ee::History::Snapshot written{s.saving.document, {}, false};
    for (const auto i : patch_effects(source))
    {
        defs.push_back(s.docs[i].def);
        written.effects.push_back(s.saving.effects[i]);
    }
    if (defs.size() != s.docs.size())
        s.saving = std::move(written);
    ee::RpakSaveOptions options;
    options.overwrite_original = overwrite;
    options.keep_backup = s.patchBackup;
    options.add_missing = s.patchAddMissing;
    s.saverStarted = ImGui::GetTime();
    forget_error();
    s.status = "Saving into " + path_text(source.filename()) + "...";
    s.saver = rsr::map::map_async([source = std::move(source), out = std::move(out), options, defs = std::move(defs)] {
                             return rsr::job_log::run("reignite", "save into " + path_text(source.filename()), nullptr, [&] {
                                 rsr::job_log::step("Save package", 1);
                                 auto saved = rsr::job_log::item("package", path_text(source, false), [&] {
                                     return ee::save_into_rpak(source, defs, out, options);
                                 });
                                 for (const auto &name : saved.replaced)
                                     rsr::job_log::info("effect replaced: " + name);
                                 for (const auto &name : saved.added)
                                     rsr::job_log::info("effect added: " + name);
                                 for (const auto &warning : saved.warnings)
                                     rsr::job_log::warn(warning);
                                 return saved;
                             });
                         });
}
// Package the shown effect came from, or the 1st unsaved one when the shown one is saved; else the first loaded effects.rpak-like package holding one of the GUIDs.
fs::path default_patch_source(const State &st)
{
    auto &s = ui();
    if (const auto *d = current())
    {
        if (!d->source.empty() && s.history.unsaved(std::size_t(s.sel.doc)))
            return d->source;
        for (std::size_t i = 0; i < s.docs.size(); ++i)
            if (!s.docs[i].source.empty() && s.history.unsaved(i))
                return s.docs[i].source;
        if (!d->source.empty())
            return d->source;
    }
    auto set = active_packages(st);
    for (auto &d : s.docs)
        for (auto &p : *set)
            for (auto &a : p.assets)
                if (a.type == "efct" && a.guid == d.def.guid)
                    return p.path;
    return {};
}
void open_json_file(const fs::path &path)
{
    guard_discard([path] {
        auto &s = ui();
        forget_error();
        try
        {
            adopt_document(ee::from_pack_json(read(path)), false, path, 1);
            s.status = "Opened " + path_text(path);
            if (rsr::ui::tutorial::g_live && rsr::ui::tutorial::in_workspace(path))
                RSR_TUT_EVENT("reignite.example_loaded");
        }
        catch (const std::exception &e)
        {
            s.error = e.what();
        }
    });
}
void open_json()
{
    auto picked =
        file_dialog(false, L"Open effect JSON", L"Effect JSON (*.json)\0*.json\0All files\0*.*\0\0", L"json");
    if (!picked.empty())
        open_json_file(picked[0]);
}
// PCF files of TF|2 become a mod with the effects and all that they draw, in a new folder of the workspace, and the effects open.
void convert_pcf(std::vector<fs::path> paths)
{
    auto &s = ui();
    if (paths.empty() || s.pcfRun)
        return;
    const auto folder = workspace_root() / "projects" / "effects";
    const auto name = path_text(paths[0].stem());
    const auto out = path_utf8(free_folder(folder / path_utf8(name)));
    std::vector<std::string> args{"particles", "port", "--out", path_text(out)};
    for (const auto &path : paths)
        args.insert(args.end(), {"--input", path_text(path)});
    s.error.clear();
    s.status = "Converting " + counted(paths.size(), "PCF", "PCFs") + "...";
    s.pcfRun = enqueue(state(), std::move(args));
}
void collect_pcf()
{
    auto &s = ui();
    if (!s.pcfRun || s.pcfRun->state != State::JobRun::Finished || s.loader.valid())
        return;
    const auto run = std::exchange(s.pcfRun, nullptr);
    if (run->code == job_queue::kCancelled)
    {
        s.status = "Cancelled";
        return;
    }
    J d;
    const auto at = run->report.rfind("{\"package\"");
    if (run->code == 0 && at != std::string::npos)
        d.Parse<rapidjson::kParseStopWhenDoneFlag>(run->report.c_str() + at);
    if (run->code || at == std::string::npos || d.HasParseError() || !d.IsObject() || !d.HasMember("package"))
    {
        s.status.clear();
        s.error = "The PCF was not converted. The log says why.";
        return;
    }
    if (const auto left = d.HasMember("blocked") && d["blocked"].IsArray() ? d["blocked"].Size() : 0)
        kit::notify(kit::NotifyKind::Info, (counted(left, "effect was", "effects were") + " left out").c_str(),
                    "Season 3 cannot do everything they use. The log says what.");
    if (const auto left = d.HasMember("lacking") && d["lacking"].IsArray() ? d["lacking"].Size() : 0)
        kit::notify(kit::NotifyKind::Info, (counted(left, "material or model is", "materials or models are") + " missing").c_str(),
                    "The effects are drawn without them. The log says which and why.");
    start_load({path_utf8(str(d, "package"))}, s.packages);
}
void open_pcf_dialog()
{
    convert_pcf(file_dialog(false, L"Open TF|2 particle files", L"Particles (*.pcf)\0*.pcf\0All files\0*.*\0\0", L"pcf", true));
}
// Files dropped on the page open like the ones picked under File: any number of RPaks or PCFs, or 1 effect JSON.
void take_drops()
{
    auto &s = ui();
    auto &dropped = state().dropped[EfctEditorPage];
    if (dropped.empty() || s.loader.valid())
        return;
    std::vector<fs::path> paths;
    for (const auto &text : std::exchange(dropped, {}))
        paths.push_back(path_utf8(text));
    const auto all = [&](const wchar_t *extension) {
        return std::ranges::all_of(paths, [&](const fs::path &p) { return !_wcsicmp(p.extension().c_str(), extension); });
    };
    if (all(L".rpak"))
        start_load(std::move(paths), s.packages);
    else if (all(L".pcf"))
        convert_pcf(std::move(paths));
    else if (paths.size() == 1 && all(L".json"))
        open_json_file(paths[0]);
    else
        s.error = "ReIgnite opens RPaks, PCFs, or 1 effect JSON at a time. Nothing was opened.";
}
// ---- ReIgnite layout: commands, palette, menubar and command bar (ui2 E2) --------------------------
const char *const kPresetNames[] = {"Edit", "Stack", "Preview"};
enum PropTabId
{
    PropOperator,
    PropElement,
    PropEffect,
    PropIssues, // preview notes, checks and the log
    PropList,   // all operators
    PropSearch,
    PropSettings // bounds, culling and switches of the element
};
enum StackTabId
{
    StackCards,
    StackIssues,
    StackLog
};
// Shortcuts live in the shared registry (keybindings.cpp, Settings > Keymap).

void set_preset(int preset)
{
    auto &s = ui();
    s.maximized = false;
    s.showOutliner = preset == 0;
    s.showStack = preset == 1;
    s.showProperties = preset != 2;
}
int current_preset()
{
    auto &s = ui();
    if (s.maximized)
        return 2;
    for (int p = 0; p < 3; ++p)
    {
        if (s.showOutliner == (p == 0) && s.showStack == (p == 1) && s.showProperties == (p != 2))
            return p;
    }
    return -1;
}
void focus_issues()
{
    auto &s = ui();
    s.dock.clear();
    s.showProperties = true;
    s.maximized = false;
    s.propTab = PropIssues;
}
void open_add_operator(int d, int e, int g)
{
    auto &s = ui();
    if (d < 0 || e < 0)
        return;
    s.paletteRevision = s.revision;
    s.paletteDoc = d;
    s.paletteElement = e;
    s.paletteGroup = g;
    s.openPalette = true;
}
void save_into_rpak(const State &st);
// Back to where the effect came from: its own file, or the package it was opened from.
void save_current(const State &st)
{
    auto &s = ui();
    if (s.documentFormat == 2)
        save_rpak(false);
    else if (!s.documentFormat && !s.documentPath.empty())
        save_into_rpak(st);
    else
        save_json(false);
}
void open_rpak_dialog()
{
    auto &s = ui();
    if (s.loader.valid())
        return;
    auto picked =
        file_dialog(false, L"Open RPak package(s)", L"RPak (*.rpak)\0*.rpak\0All files\0*.*\0\0", L"rpak", true);
    if (!picked.empty())
        start_load(std::move(picked), s.packages);
}
void open_loaded(const State &st)
{
    auto &s = ui();
    if (!s.packages || s.packages->empty())
        s.packages = st.ruiPackages;
    rebuild_assets(active_packages(st));
    s.openAssetPopup = true;
}
// --ui-capture ReIgnite: RUT_CAPTURE_OPEN=<a.rpak>[;<b.rpak>...] loads through the Open RPak route (start_load,
// which also adds common.rpak beside them); RUT_CAPTURE_SELECT=<text> opens the first EFCT whose name contains it.
void capture_sample()
{
    auto &s = ui();
    const auto list = rsr::env_setting_text("RUT_CAPTURE_OPEN");
    if (list.empty())
        return;
    std::vector<fs::path> paths;
    for (std::size_t at = 0; at <= list.size();)
    {
        auto end = list.find(';', at);
        if (end == std::string::npos)
            end = list.size();
        if (end > at)
            paths.push_back(path_utf8(list.substr(at, end - at)));
        at = end + 1;
    }
    s.captureActive = true;
    s.captureSelect = rsr::env_setting_text("RUT_CAPTURE_SELECT");
    start_load(std::move(paths), s.packages);
    s.captureOpenPending = s.loader.valid();
}
// True while a capture-opened effect is still loading, compiling or has not simulated particles in the preview yet.
bool loading()
{
    auto &s = ui();
    if (!s.captureActive)
        return false;
    if (s.captureOpenPending || busy() || s.compilePending)
        return true;
    if (s.docs.empty())
        return false;
    if (!s.compiled)
        return true;
    if (s.sceneFailed || !s.program)
        return false;
    if (!s.scene)
        return true;
    if (!s.sceneReady)
        return false;
    const auto status = scene_view_status(s.scene);
    switch (s.capturePeak)
    {
    case Ui::CapturePeak::scan:
        if (status.live_particles > s.capturePeakParticles)
        {
            s.capturePeakParticles = status.live_particles;
            s.capturePeakTime = status.time;
        }
        // The first pass ends when the preview wraps or reaches the end of its time window.
        if (s.capturePeakParticles && (status.time < s.captureLastTime || status.time >= status.window))
        {
            s.playing = false; /* as the Pause button: the viewport keeps the preview paused */
            s.manualTime = s.capturePeakTime;
            set_scene_playing(s.scene, false);
            seek_scene_view(s.scene, s.capturePeakTime);
            s.capturePeak = Ui::CapturePeak::held;
        }
        s.captureLastTime = status.time;
        return true;
    case Ui::CapturePeak::held:
        // Drawn again at the held time before the frame is saved.
        if (status.live_particles == 0)
            return true;
        s.capturePeak = Ui::CapturePeak::done;
        return true;
    default:
        return false;
    }
}
void save_into_rpak(const State &st)
{
    auto &s = ui();
    if (s.saver.valid() || s.docs.empty())
        return;
    settle_edit();
    s.patchSource = path_text(default_patch_source(st));
    s.patchEvery = false;
    s.openPatchPopup = true;
}
// Asked on window close, as the other modules do. A save that needs another answer (which package, overwrite it)
// keeps RUT open on that question.
bool confirm_close(HWND owner)
{
    auto &s = ui();
    finish_saves();
    collect_save();
    if (!unsaved() || rsr::ui::tutorial::in_workspace(s.documentPath))
        return true;
    const int answer = rsr::dialogs::ask_unsaved(owner, L"The effects have unsaved changes. Save them first?", L"ReIgnite");
    if (answer == IDCANCEL)
        return false;
    if (answer == IDNO)
        return true;
    save_current(state());
    if (!unsaved())
        return true;
    state().page = EfctEditorPage;
    state().workspace = true;
    return close_when_saved(owner, [] {
        auto &s = ui();
        collect_save();
        if (s.saver.valid() || s.openPatchPopup || s.openPatchConfirm || s.dock == "Save into RPak" ||
            s.dock == "Overwrite RPak?")
            return CloseAnswer::Waiting;
        return unsaved() ? CloseAnswer::Stopped : CloseAnswer::Done;
    });
}
void add_element()
{
    auto &s = ui();
    auto *d = current();
    if (!d)
        return;
    d->def.elements.push_back(ee::new_element(d->def, all_definitions()));
    s.sel = {s.sel.doc, int(d->def.elements.size()) - 1};
    commit("Add element");
}
void add_child_link(int doc, int element)
{
    auto &s = ui();
    auto &def = s.docs[std::size_t(doc)].def;
    const auto target = ee::child_target(def, std::size_t(element));
    if (!target)
    {
        s.error = def.elements.size() < 2 ? "A child link needs a 2nd element. Add 1 first."
                                          : "Every other element already leads to this one, so a link would make a loop.";
        return;
    }
    auto &children = def.elements[std::size_t(element)].children;
    EfctChild child;
    child.index = *target;
    children.push_back(child);
    s.sel = {doc, element, -1, -1, int(children.size()) - 1};
    s.propTab = PropElement;
    commit(doc, "Add child link");
}
void add_child_link()
{
    auto &s = ui();
    if (current() && s.sel.element >= 0)
        add_child_link(s.sel.doc, s.sel.element);
}
void duplicate_selected()
{
    auto &s = ui();
    auto *d = current();
    if (!d || s.sel.element < 0)
        return;
    const int e = s.sel.element;
    duplicate_element(d->def, e);
    s.sel = {s.sel.doc, e + 1};
    commit("Duplicate element");
}
void delete_selected()
{
    auto &s = ui();
    auto *d = current();
    if (!d || s.sel.element < 0)
        return;
    auto &def = d->def;
    if (s.sel.op >= 0 && s.sel.group >= 0)
    {
        auto &list = def.elements[s.sel.element].groups[s.sel.group];
        auto name = list[s.sel.op].name;
        list.erase(list.begin() + s.sel.op);
        s.sel.op = std::min(s.sel.op, int(list.size()) - 1);
        clamp_selection();
        commit("Delete " + name);
        return;
    }
    const int e = s.sel.element;
    auto name = def.elements[e].name;
    delete_element(def, e);
    s.sel = {s.sel.doc, std::min(e, int(def.elements.size()) - 1)};
    clamp_selection();
    commit("Delete element " + name);
}
void move_selected(int delta)
{
    auto &s = ui();
    auto *d = current();
    if (!d || s.sel.element < 0)
        return;
    const int e = s.sel.element, to = e + delta;
    if (to < 0 || to >= int(d->def.elements.size()))
        return;
    move_element(d->def, e, to);
    s.sel = {s.sel.doc, to};
    commit("Move element");
}
void toggle_play()
{
    auto &s = ui();
    s.playing = !s.playing;
}
// The view commands work on the preview; without one they say why.
bool preview_runs()
{
    auto &s = ui();
    if (s.scene)
        return true;
    const std::string why = s.docs.empty()  ? "Open an effect first."
                            : s.sceneFailed ? "The preview could not start. " + s.blocker
                                            : "The preview is still starting. Try again in a moment.";
    kit::notify(kit::NotifyKind::Info, "There is no preview yet", why.c_str());
    return false;
}
void restart_effect()
{
    auto &s = ui();
    if (preview_runs())
    {
        restart_scene_view(s.scene);
        s.manualTime = 0;
        RSR_TUT_EVENT("reignite.restarted");
    }
}
void toggle_loop()
{
    auto &s = ui();
    s.loop = !s.loop;
    if (s.scene)
        set_scene_loop(s.scene, s.loop);
}
void fit_camera()
{
    auto &s = ui();
    if (!preview_runs())
        return;
    // Where the light of the effect is; the scene's own fit reaches for the furthest particle.
    if (s.shot)
        frame_scene_sphere(s.scene, s.shot->middle, s.shot->radius);
    else
        reset_scene_camera(s.scene, s.prepared);
}
void camera_mode(SceneCameraMode mode)
{
    auto &s = ui();
    if (preview_runs())
        set_scene_camera(s.scene, mode);
}
void open_dock(const char *id)
{
    auto &s = ui();
    s.dock = s.dock == id ? "" : id;
}

using CommandFn = void (*)(const State &);
using EnabledFn = bool (*)();
struct Command
{
    const char *menu;
    const char *label;
    const char *key;
    CommandFn run;
    EnabledFn enabled = nullptr;
};
bool has_doc()
{
    return current() != nullptr;
}
bool has_element()
{
    return current() && ui().sel.element >= 0;
}
bool not_loading()
{
    return !ui().loader.valid();
}
bool can_undo()
{
    return ui().uncommitted || ui().history.can_undo();
}
bool can_redo()
{
    return ui().history.can_redo();
}
bool can_save_into()
{
    return !ui().docs.empty() && !ui().saver.valid();
}
bool has_own_packages()
{
    auto &s = ui();
    return s.packages && !s.packages->empty();
}
void duplicate_effect(int d)
{
    auto &s = ui();
    Doc copy;
    copy.source = s.docs[std::size_t(d)].source;
    copy.def = ee::duplicate_effect(s.docs[std::size_t(d)].def, all_definitions());
    s.history.add(std::span(&copy, 1), "Duplicate effect");
    s.docs.push_back(std::move(copy));
    ++s.revision;
}
void remove_effect(int d)
{
    auto &s = ui();
    s.docs.erase(s.docs.begin() + d);
    s.history.remove(std::size_t(d), "Remove effect");
    s.sel = {std::min(d, int(s.docs.size()) - 1)};
    clamp_selection();
    s.issuesDirty = true;
    s.sceneGuid = 0;
    ++s.revision;
    schedule_compile();
}
bool has_effect()
{
    return current() != nullptr;
}
bool has_other_effect()
{
    return current() && ui().docs.size() > 1;
}
bool first_person()
{
    bool first = false, frame = false, game = false;
    if (preview_runs())
        scene_projection_flags(ui().scene, first, frame, game);
    return first;
}
void toggle_projection(bool game_)
{
    bool first = false, frame = false, game = false;
    scene_projection_flags(ui().scene, first, frame, game);
    bool &flag = game_ ? game : frame;
    flag = !flag;
    scene_projection_flags(ui().scene, first, frame, game, true);
}
const std::vector<Command> &commands()
{
    static const std::vector<Command> list = [] {
        std::vector<Command> c;
        c.push_back({"File", "New effect", nullptr, [](const State &) {
                         ui().openNewPopup = true;
                     }});
        c.push_back({"File", "Open RPak", nullptr, [](const State &) { open_rpak_dialog(); }, not_loading});
        c.push_back({"File", "Open PCF of TF|2", nullptr, [](const State &) { open_pcf_dialog(); },
                     [] { return not_loading() && !ui().pcfRun; }});
        c.push_back({"File", "Open from loaded packages", nullptr, [](const State &st) {
                         open_loaded(st);
                     }});
        c.push_back({"File", "Open JSON", nullptr, [](const State &) {
                         open_json();
                     }});
        c.push_back({"File", "Save", "efct.save", [](const State &st) { save_current(st); }, has_doc});
        c.push_back({"File", "Save JSON as", nullptr, [](const State &) { save_json(true); }, has_doc});
        c.push_back({"File", "Save RPak", nullptr, [](const State &) { save_rpak(true); }, has_doc});
        c.push_back({"File", "Save into RPak", nullptr, [](const State &st) { save_into_rpak(st); }, can_save_into});
        c.push_back({"File", "Packages", nullptr, [](const State &) { open_dock("Packages"); }});
        c.push_back({"File", "Load the game's shared materials", nullptr, [](const State &) {
                         ui().loadCommon = !ui().loadCommon;
                     }});
        c.push_back({"File", "Clear packages", nullptr,
                     [](const State &) {
                         ui().packages.reset();
                         schedule_compile();
                     },
                     has_own_packages});
        c.push_back({"Edit", "Undo", "efct.undo", [](const State &) { undo(); }, can_undo});
        c.push_back({"Edit", "Redo", "efct.redo", [](const State &) { redo(); }, can_redo});
        c.push_back({"Edit", "Duplicate element", nullptr, [](const State &) { duplicate_selected(); }, has_element});
        c.push_back({"Edit", "Delete selection", nullptr, [](const State &) { delete_selected(); }, has_element});
        c.push_back({"Edit", "Move element up", nullptr, [](const State &) { move_selected(-1); }, has_element});
        c.push_back({"Edit", "Move element down", nullptr, [](const State &) { move_selected(1); }, has_element});
        c.push_back({"Edit", "Duplicate effect", nullptr, [](const State &) { duplicate_effect(ui().sel.doc); }, has_effect});
        c.push_back({"Edit", "Remove effect", nullptr, [](const State &) { remove_effect(ui().sel.doc); }, has_other_effect});
        c.push_back({"Add", "Element", nullptr, [](const State &) { add_element(); }, has_doc});
        c.push_back({"Add", "Operator", "efct.add_operator",
                     [](const State &) {
                         auto &s = ui();
                         open_add_operator(s.sel.doc, s.sel.element, s.sel.group);
                     },
                     has_element});
        for (int g = 0; g < kGroups; ++g)
            c.push_back({"Add", ee::kGroupNames[g], nullptr, nullptr, has_element});
        c.push_back({"Add", "Child link", nullptr, [](const State &) { add_child_link(); }, has_element});
        c.push_back({"View", "Layout Edit", nullptr, [](const State &) {
                         set_preset(0);
                     }});
        c.push_back({"View", "Layout Stack", nullptr, [](const State &) {
                         set_preset(1);
                     }});
        c.push_back({"View", "Layout Preview", nullptr, [](const State &) {
                         set_preset(2);
                     }});
        c.push_back({"View", "Elements", "efct.toggle_outliner", [](const State &) {
                         auto &s = ui();
                         s.showOutliner = !s.showOutliner;
                         s.maximized = false;
                     }});
        c.push_back({"View", "Operator stack", "efct.toggle_stack", [](const State &) {
                         auto &s = ui();
                         s.showStack = !s.showStack;
                         s.maximized = false;
                     }});
        c.push_back({"View", "Settings", "efct.toggle_properties", [](const State &) {
                         auto &s = ui();
                         s.showProperties = !s.showProperties;
                         s.maximized = false;
                     }});
        c.push_back({"View", "Maximize viewport", "efct.maximize", [](const State &) {
                         ui().maximized = !ui().maximized;
                     }});
        c.push_back({"View", "Notes and log", nullptr, [](const State &) {
                         focus_issues();
                     }});
        c.push_back({"View", "Clear log", nullptr, [](const State &) {
                         ui().log.clear();
                         ui().logErrors = 0;
                     }, [] { return !ui().log.empty(); }});
        c.push_back({"View", "Fit camera", "efct.fit", [](const State &) {
                         fit_camera();
                     }});
        c.push_back({"View", "Orbit camera", "efct.camera_orbit", [](const State &) {
                         camera_mode(SceneCameraMode::orbit);
                     }});
        c.push_back({"View", "Fly camera", "efct.camera_fly", [](const State &) {
                         camera_mode(SceneCameraMode::free_roam);
                     }});
        c.push_back({"View", "Grid", nullptr, [](const State &) {
                         auto &s = ui();
                         if (preview_runs())
                         {
                             bool g = false, a = false;
                             scene_orientation_helpers(s.scene, g, a);
                             set_scene_orientation_helpers(s.scene, !g, a);
                         }
                     }});
        c.push_back({"View", "Axis gizmo", nullptr, [](const State &) {
                         auto &s = ui();
                         if (preview_runs())
                         {
                             bool g = false, a = false;
                             scene_orientation_helpers(s.scene, g, a);
                             set_scene_orientation_helpers(s.scene, g, !a);
                         }
                     }});
        c.push_back({"Scene", "Control points", "efct.control_points", [](const State &) {
                         open_dock("Control points");
                     }});
        c.push_back({"Scene", "Look", nullptr, [](const State &) {
                         open_dock("Look");
                     }});
        c.push_back({"Scene", "Weapon", "efct.weapon_view", [](const State &) {
                         open_dock("Weapon view");
                     }});
        c.push_back({"Scene", "16:9 frame", nullptr, [](const State &) { toggle_projection(false); }, first_person});
        c.push_back({"Scene", "Game projection", nullptr, [](const State &) { toggle_projection(true); }, first_person});
        c.push_back({"Playback", "Play or pause", "efct.play_pause", [](const State &) {
                         toggle_play();
                     }});
        c.push_back({"Playback", "Restart", "efct.restart", [](const State &) {
                         restart_effect();
                     }});
        c.push_back({"Playback", "Loop", nullptr, [](const State &) {
                         toggle_loop();
                     }});
        c.push_back({"Playback", "Normal speed", nullptr, [](const State &) {
                         ui().speed = 1;
                     }});
        c.push_back({"Playback", "Half speed", nullptr, [](const State &) {
                         ui().speed = .5f;
                     }});
        c.push_back({"Playback", "Quarter speed", nullptr, [](const State &) {
                         ui().speed = .25f;
                     }});
        return c;
    }();
    return list;
}
// Add > <group> entries carry no function pointer (a lambda cannot capture g); run them here.
void run_command(const Command &c, const State &st)
{
    if (c.enabled && !c.enabled())
        return;
    if (c.run)
    {
        c.run(st);
        return;
    }
    auto &s = ui();
    for (int g = 0; g < kGroups; ++g)
        if (!std::strcmp(c.label, ee::kGroupNames[g]))
            open_add_operator(s.sel.doc, s.sel.element, g);
}
bool command_checked(const Command &c)
{
    auto &s = ui();
    const std::string_view l = c.label;
    if (l == "Elements")
        return s.showOutliner && !s.maximized;
    if (l == "Operator stack")
        return s.showStack && !s.maximized;
    if (l == "Settings")
        return s.showProperties && !s.maximized;
    if (l == "Maximize viewport")
        return s.maximized;
    if (l == "Loop")
        return s.loop;
    if (l == "Load the game's shared materials")
        return s.loadCommon;
    if (l == "Layout Edit")
        return current_preset() == 0;
    if (l == "Layout Stack")
        return current_preset() == 1;
    if (l == "Layout Preview")
        return current_preset() == 2;
    if ((l == "16:9 frame" || l == "Game projection") && s.scene)
    {
        bool first = false, frame = false, game = false;
        scene_projection_flags(s.scene, first, frame, game);
        return first && (l == "16:9 frame" ? frame : game);
    }
    if ((l == "Grid" || l == "Axis gizmo") && s.scene)
    {
        bool g = false, a = false;
        scene_orientation_helpers(s.scene, g, a);
        return l == "Grid" ? g : a;
    }
    return false;
}
// Flat menu of one command group (no submenus).
void command_menu(const char *menu, const State &st)
{
    for (auto &c : commands())
    {
        if (std::strcmp(c.menu, menu))
            continue;
        const std::string shortcut = c.key ? rsr::keys::label(c.key) : std::string();
        const bool enabled = !c.enabled || c.enabled();
        const bool toggle = command_checked(c);
        if (ImGui::MenuItem(c.label, shortcut.empty() ? nullptr : shortcut.c_str(), toggle, enabled))
            run_command(c, st);
    }
}

// Commands go to the app-wide palette (Space or F3), listed first while ReIgnite is active.
const State *g_paletteState = nullptr;
void register_palette()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    for (const auto &c : commands())
    {
        kit::palette::Entry e;
        e.id = std::string("efct.cmd.") + c.menu + "." + c.label;
        e.label = c.label;
        e.group = std::string("ReIgnite ") + c.menu;
        e.context = "efct";
        if (c.key)
            e.action = c.key;
        e.kind = !std::strcmp(c.menu, "View") ? kit::palette::Kind::Panel : kit::palette::Kind::Command;
        e.icon = kit::Icon::ReIgnite;
        const Command *cmd = &c;
        e.run = [cmd] {
            if (g_paletteState)
                run_command(*cmd, *g_paletteState);
        };
        if (c.enabled)
            e.enabled = c.enabled;
        kit::palette::add(std::move(e));
    }
}

void collect_dock_requests()
{
    auto &s = ui();
    if (s.openNewPopup)
    {
        s.openNewPopup = false;
        s.dock = "New EFCT";
        if (!s.templatesLoaded)
        {
            s.templatesLoaded = true;
            try
            {
                s.templates = ee::templates(root());
                if (s.templates.empty())
                    s.templateError = "The starting effects are missing. Install RUT again.";
            }
            catch (const std::exception &e)
            {
                s.templateError = e.what();
            }
        }
    }
    if (s.openAssetPopup)
    {
        s.openAssetPopup = false;
        s.dock = "Open EFCT asset";
    }
    if (s.openPatchPopup)
    {
        s.openPatchPopup = false;
        s.dock = "Save into RPak";
    }
    if (s.openPatchConfirm)
    {
        s.openPatchConfirm = false;
        s.dock = "Overwrite RPak?";
    }
    if (s.openPatchResult)
    {
        s.openPatchResult = false;
        s.dock = "RPak save result";
    }
    if (s.openPalette)
    {
        s.openPalette = false;
        s.paletteFilter.clear();
        s.palettePick.clear();
        s.palettePickGroup = -1;
        s.dock = "Add operator";
    }
    if (s.openDiscardPopup)
    {
        s.openDiscardPopup = false;
        s.dock = "Discard changes?";
    }
}

// ---- inspector ---------------------------------------------------------------------------------
const char *header_section(const ee::FieldSchema &f)
{
    const auto n = lower(f.name + " " + f.meaning.substr(0, std::min<std::size_t>(f.meaning.size(), 80)));
    auto has = [&](const char *k) {
        return n.find(k) != std::string::npos;
    };
    if (f.kind == ee::FieldKind::Bool || has("flag"))
        return "Flags";
    if (has("name") || has("material") || has("guid") || has("index") || has("hash"))
        return "Identity";
    if (has("bound") || has("cull") || has("radius") || has("distance") || has("visib") || has("lod"))
        return "Bounds & culling";
    if (has("render") || has("sort") || has("draw") || has("depth") || has("blend") || has("color") || has("screen") ||
        has("view") || has("shadow") || has("light"))
        return "Rendering";
    if (has("particle") || has("count") || has("max") || has("initial"))
        return "Particles";
    if (has("time") || has("rate") || has("sim") || has("step") || has("delay") || has("duration") || has("speed") ||
        has("grav") || has("seed") || has("fps"))
        return "Simulation";
    return "Other";
}
// Display emitters first while preserving the serialized group indices for edits.
constexpr int displayGroups[] = {3, 0, 1, 2, 4, 5};
static_assert(std::size(displayGroups) == std::size_t(kGroups), "display order must list every EFCT group");
// Structural edits requested by row widgets; applied after the clipped loop.
struct RowEdit
{
    int kind = 0, d = -1, e = -1, g = -1, a = -1, b = -1, c = -1, x = -1;
};
void apply_row_edit(const RowEdit &m)
{
    auto &s = ui();
    if (!m.kind || m.d < 0 || m.d >= int(s.docs.size()))
        return;
    settle_edit();
    auto &def = s.docs[m.d].def;
    const int d = m.d;
    switch (m.kind)
    {
    case 1: {
        move_element(def, m.a, m.b);
        s.sel = {d, m.b};
        commit(d, "Move element");
        break;
    }
    case 2: {
        duplicate_element(def, m.e);
        s.sel = {d, m.e + 1};
        commit(d, "Duplicate element");
        break;
    }
    case 3: {
        auto name = def.elements[m.e].name;
        delete_element(def, m.e);
        s.sel = {d, std::min(m.e, int(def.elements.size()) - 1)};
        clamp_selection();
        commit(d, "Delete element " + name);
        break;
    }
    case 4: {
        auto &list = def.elements[m.e].groups[m.g];
        move_in(list, m.a, m.b);
        s.sel = {d, m.e, m.g, m.b, -1};
        commit(d, "Move operator");
        break;
    }
    case 5: {
        auto &list = def.elements[m.e].groups[m.g];
        auto copy = list[m.a];
        copy.source = {};
        ee::identify_operator(def.elements[m.e], copy);
        list.insert(list.begin() + m.a + 1, std::move(copy));
        s.sel = {d, m.e, m.g, m.a + 1, -1};
        commit(d, "Duplicate operator");
        break;
    }
    case 6: {
        auto &list = def.elements[m.e].groups[m.g];
        auto name = list[m.a].name;
        list.erase(list.begin() + m.a);
        s.sel = {d, m.e, m.g, std::min(m.a, int(list.size()) - 1), -1};
        clamp_selection();
        commit(d, "Delete " + name);
        break;
    }
    case 7: {
        // Drag payload indices are captured when the drag starts; reject them if the document changed since.
        const int n = int(def.elements.size());
        if (m.a < 0 || m.a >= n || m.c < 0 || m.c >= n || m.g < 0 || m.g >= kGroups || m.b < 0 ||
            m.b >= int(def.elements[m.a].groups[m.g].size()) || m.x < 0)
            break;
        auto &from = def.elements[m.a].groups[m.g];
        auto item = std::move(from[m.b]);
        from.erase(from.begin() + m.b);
        auto &to = def.elements[m.c].groups[m.g];
        const int at = std::min(m.x, int(to.size()));
        to.insert(to.begin() + at, std::move(item));
        s.sel = {d, m.c, m.g, at, -1};
        commit(d, "Move operator to element");
        break;
    }
    case 8: {
        def.elements.push_back(ee::new_element(def, all_definitions()));
        s.sel = {d, int(def.elements.size()) - 1};
        commit(d, "Add element");
        break;
    }
    case 9:
        duplicate_effect(d);
        break;
    case 10:
        remove_effect(d);
        break;
    case 11:
        add_child_link(d, m.e);
        break;
    }
}
#include "universal_efct_workshop.inl"
#include "universal_efct_sheets.inl"
#include "universal_efct_start.inl"


// ---- issues (rows cached when the document changes) ----------------------------------------------
void refresh_issues()
{
    auto &s = ui();
    if (!s.issuesDirty)
        return;
    s.issuesDirty = false;
    s.issues.clear();
    s.issueWhere.clear();
    if (auto *d = current())
    {
        try
        {
            s.issues = ee::validate(d->def);
        }
        catch (const std::exception &e)
        {
            s.issues.push_back({2, -1, -1, -1, std::string("validate failed: ") + e.what()});
        }
        for (const auto &other : s.docs)
            if (&other != d && d->def.guid && other.def.guid == d->def.guid)
                s.issues.push_back({2, -1, -1, -1,
                                    other.def.name + " has the same asset ID, so they cannot be saved together. Set another one on the Effect tab under Advanced"});
        for (auto &is : s.issues)
        {
            std::string where;
            if (is.element >= 0 && is.element < int(d->def.elements.size()))
            {
                auto &el = d->def.elements[is.element];
                where = el.name.empty() ? "element " + std::to_string(is.element) : el.name;
                if (is.group >= 0 && is.group < kGroups)
                {
                    where += std::string(", ") + ee::kGroupNames[is.group];
                    if (is.op >= 0 && is.op < int(el.groups[is.group].size()))
                        where += ", " + el.groups[is.group][is.op].name;
                }
            }
            s.issueWhere.push_back(where.empty() ? "Effect" : where);
        }
    }
    for (auto &c : s.issueCounts)
        c = 0;
    for (auto &i : s.issues)
        ++s.issueCounts[std::clamp(i.severity, 0, 2)];
}



void viewport(ID3D11Device *device)
{
    auto &s = ui();
    if (!s.scene && device && !s.docs.empty())
    {
        s.scene = create_offscreen_scene_view(owner_window(), 0xEFC7, device);
        if (!s.scene)
        {
            s.sceneFailed = true;
            s.blocker = scene_creation_error();
        }
        else
            try
            {
                if (s.sceneFailed)
                    s.blocker.clear();
                s.sceneFailed = false;
                set_scene_background(s.scene, RGB(11, 12, 15));
                set_scene_background_loading(s.scene, true);
                set_scene_camera(s.scene, SceneCameraMode::orbit);
                set_scene_orientation_helpers(s.scene, false, false);
                set_scene_loop(s.scene, s.loop);
                schedule_compile();
            }
            catch (const std::exception &e)
            {
                DestroyWindow(s.scene);
                s.scene = nullptr;
                s.sceneFailed = true;
                s.blocker = e.what();
            }
    }
    SceneStatus status;
    if (s.scene)
        status = scene_view_status(s.scene);
    // Native playback runs at 1x; other speeds drive the clock by seeking.
    const bool manual = std::fabs(s.speed - 1.f) > 1e-3f;
    if (s.scene && s.sceneReady)
    {
        const bool wantNative = s.playing && !manual;
        if (status.playing != wantNative)
        {
            if (!wantNative)
                s.manualTime = status.time;
            set_scene_playing(s.scene, wantNative);
        }
        if (s.playing && manual)
        {
            s.manualTime = status.time;
            s.manualTime += ImGui::GetIO().DeltaTime * s.speed;
            if (status.window > 0 && s.manualTime > status.window)
                s.manualTime = s.loop ? std::fmod(s.manualTime, status.window) : status.window;
            seek_scene_view(s.scene, s.manualTime);
        }
    }
    const ImVec2 room = ImGui::GetContentRegionAvail();
    const float benchH = std::min(bench_height(room.x), std::max(1.f, room.y - 1));
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size{std::max(1.f, room.x), std::max(1.f, room.y - benchH)};
    const ImRect canvas(origin, {origin.x + size.x, origin.y + size.y});
    RSR_TUT_TARGET_RECT("reignite.viewport", canvas.Min, canvas.Max);
    s.canvasHovered = false;
    fill(canvas.Min, canvas.Max, kStage);
    if (s.scene && size.x > 8 && size.y > 8)
    {
        ID3D11ShaderResourceView *srv = nullptr;
        try
        {
            srv = render_scene_canvas(s.scene, unsigned(size.x), unsigned(size.y));
        }
        catch (const std::exception &e)
        {
            // An effect the preview cannot draw stays open for editing; the reason is on the preview.
            s.sceneReady = false;
            s.partial = false;
            if (s.blocker != e.what())
                s.log.push_back("Preview stopped: " + std::string(s.blocker = e.what()));
        }
        if (srv)
        {
            ImGui::SetNextItemAllowOverlap();
            ImGui::Image((ImTextureID)(uintptr_t)srv, size);
            const bool hovered = ImGui::IsItemHovered();
            ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY); // the wheel zooms here, it does not scroll the column
            auto &io = ImGui::GetIO();
            s.canvasHovered = hovered;
            const ImGuiMouseButton lookButton =
                scene_view_status(s.scene).camera == SceneCameraMode::free_roam && !::rsr::free_roam_look_button()
                    ? ImGuiMouseButton_Left
                    : ImGuiMouseButton_Right;
            if (hovered && ImGui::IsMouseClicked(lookButton))
                s.cameraDrag = true;
            if (!ImGui::IsMouseDown(lookButton))
                s.cameraDrag = false;
            SceneCanvasInput input{};
            input.seconds = io.DeltaTime;
            input.boost = rsr::keys::held("camera.boost");
            if (hovered)
                input.wheel = io.MouseWheel;
            if (s.cameraDrag)
            {
                const ImVec2 look = scene_view_status(s.scene).camera == SceneCameraMode::free_roam
                                        ? ::rsr::free_roam_look_delta()
                                        : io.MouseDelta;
                input.look_x = look.x;
                input.look_y = look.y;
                if (!io.WantTextInput)
                {
                    input.forward =
                        float(rsr::keys::down("camera.forward")) - float(rsr::keys::down("camera.backward"));
                    input.right = float(rsr::keys::down("camera.right")) - float(rsr::keys::down("camera.left"));
                    input.up = float(rsr::keys::down("camera.up")) - float(rsr::keys::down("camera.down"));
                }
            }
            scene_canvas_input(s.scene, input);
            // The axis gizmo starts below the tool strips.
            draw_scene_overlay(s.scene, {canvas.Min.x, canvas.Min.y + std::min(56 * sc(), size.y * .55f)}, {canvas.Max.x, canvas.Max.y});
        }
        else
            ImGui::Dummy(size);
        point_overlay(canvas);
        stage_overlays(canvas, status);
    }
    else
    {
        ImGui::Dummy(size);
        const float u = sc();
        text(body(20), {canvas.Min.x + 24 * u, canvas.Min.y + 20 * u}, 28 * u, kText,
             s.sceneFailed ? "Preview unavailable" : "Preview starting");
        if (s.sceneFailed)
        {
            float y = canvas.Min.y + 50 * u;
            for (const auto &line : wrap(body(17), s.blocker, size.x - 48 * u))
            {
                text(body(17), {canvas.Min.x + 24 * u, y}, 24 * u, kDim, line);
                y += 24 * u;
            }
        }
    }
    ImGui::SetCursorScreenPos({canvas.Min.x, canvas.Max.y});
    bench(s.scene && s.sceneReady ? scene_view_status(s.scene) : status, benchH);
}


// The panes of a small window, 1 at a time.
void pane_tabs(float h)
{
    auto &s = ui();
    const float u = sc(), w = ImGui::GetContentRegionAvail().x;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    fill(p, {p.x + w, p.y + h}, kRaised);
    static constexpr const char *names[] = {"Preview", "Elements", "Settings"};
    for (int i = 0; i < 3; ++i)
    {
        const ImVec2 a{p.x + w * float(i) / 3, p.y}, b{p.x + w * float(i + 1) / 3, p.y + h};
        ImGui::PushID("pane");
        if (area(names[i], a, b))
            s.tightPane = i;
        RSR_TUT_TARGET_N("reignite.pane.", names[i]);
        ImGui::PopID();
        const bool on = s.tightPane == i, over = hovered();
        if (on || over)
            fill(a, b, on ? kSelected : kRowHover);
        if (on)
            fill(a, {b.x, a.y + 3 * u}, kAccent);
        const auto t = on ? semi(19) : body(19);
        text(t, {a.x + (b.x - a.x - width(t, names[i])) * .5f, a.y}, h, on ? kText : kDim, names[i]);
    }
    ImGui::SetCursorScreenPos({p.x, p.y + h});
    ImGui::Dummy({w, 0});
}

// ---- page ------------------------------------------------------------------------------------------------
void page_keys(const State &st)
{
    auto &s = ui();
    auto &io = ImGui::GetIO();
    if (kit::palette::is_open() || io.WantTextInput || !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
        return;
    if (rsr::keys::pressed("efct.undo"))
        undo();
    else if (rsr::keys::pressed("efct.redo"))
        redo();
    if (rsr::keys::pressed("efct.save"))
        save_current(st);
    if (!s.dock.empty() && ImGui::IsKeyPressed(ImGuiKey_Escape))
    {
        s.dock.clear();
        s.pendingDiscard = nullptr;
    }
    if (s.cameraDrag)
        return; /* WASD/QE fly the camera while RMB is held */
    for (auto &c : commands())
        if (c.key && std::strcmp(c.key, "efct.undo") && std::strcmp(c.key, "efct.redo") &&
            std::strcmp(c.key, "efct.save") && rsr::keys::pressed(c.key))
            run_command(c, st);
}
void track_log()
{
    auto &s = ui();
    auto stamp = [&](const std::string &text, bool error) {
        char t[16];
        const double now = ImGui::GetTime();
        std::snprintf(t, sizeof(t), "%02d:%02d  ", int(now / 60) % 60, int(now) % 60);
        s.log.push_back(std::string(t) + (error ? "Error: " : "") + text);
        if (error)
            s.logErrors++;
        std::snprintf(s.logLabel, sizeof(s.logLabel), s.log.size() == 1 ? "Log %zu line" : "Log %zu lines",
                      s.log.size());
        s.logTone = s.logErrors ? kit::Tone::Err : kit::Tone::Dim;
    };
    if (s.status != s.seenStatus)
    {
        s.seenStatus = s.status;
        if (!s.status.empty())
            stamp(s.status, false);
    }
    if (s.error != s.seenError)
    {
        s.seenError = s.error;
        if (!s.error.empty())
        {
            stamp(s.error, true);
            kit::notify(kit::NotifyKind::Err, "ReIgnite could not do this", s.error.c_str());
        }
    }
    if (s.documentPath != s.namedFor)
    {
        s.namedFor = s.documentPath;
        s.documentName = path_text(s.documentPath.filename());
    }
}

// ---- tutorials: states and requests (contract: research/tutorials/API.md) --------------------------------
// Requests edit only a document inside the tutorial workspace. The user's own document is moved out before an
// example opens and comes back when the tutorial ends.
struct TutorialKeep
{
    bool held = false, moved = false, created = false, awaitNew = false;
    std::vector<Doc> docs;
    ee::History history;
    Selection sel;
    fs::path path;
    int format = 0;
    bool outliner = true, stack = true, properties = true, maximized = false, playing = true, loop = true;
    int propTab = 0, stackTab = 0, patchMode = 0;
    std::string dock, patchSource, filter;
    std::optional<SceneCameraMode> camera;
};
TutorialKeep &tutorial_keep()
{
    static TutorialKeep k;
    return k;
}
// The path is checked on disk only when the document changes; the states below ask every frame.
bool tutorial_document()
{
    static fs::path checked;
    static bool inside = false;
    if (const auto &path = ui().documentPath; path != checked)
    {
        checked = path;
        inside = rsr::ui::tutorial::in_workspace(path);
    }
    return inside;
}
bool tutorial_practice()
{
    return current() && tutorial_document();
}
bool tutorial_unsaved()
{
    return unsaved() && !tutorial_document();
}
void tutorial_restore()
{
    auto &s = ui();
    auto k = std::move(tutorial_keep());
    tutorial_keep() = {};
    const bool practice = s.docs.empty() || rsr::ui::tutorial::in_workspace(s.documentPath);
    if (k.moved && !k.docs.empty() && practice && !(unsaved() && k.created))
    {
        s.docs = std::move(k.docs);
        s.history = std::move(k.history);
        s.uncommitted = false;
        s.documentPath = std::move(k.path);
        s.documentFormat = k.format;
        s.sel = k.sel;
        s.issuesDirty = true;
        s.sceneGuid = 0;
        ++s.revision;
        clamp_selection();
        schedule_compile();
    }
    s.showOutliner = k.outliner;
    s.showStack = k.stack;
    s.showProperties = k.properties;
    s.maximized = k.maximized;
    s.playing = k.playing;
    s.propTab = k.propTab;
    s.lastSel = s.sel;
    s.stackTab = k.stackTab;
    s.patchMode = k.patchMode;
    s.patchSource = std::move(k.patchSource);
    s.dock = std::move(k.dock);
    std::snprintf(s.outlinerFilter, sizeof(s.outlinerFilter), "%s", k.filter.c_str());
    if (s.loop != k.loop)
        toggle_loop();
    if (k.camera)
        camera_mode(*k.camera);
}
// Call inside a request handler, before it changes anything.
void tutorial_remember()
{
    auto &s = ui();
    auto &k = tutorial_keep();
    if (k.held)
        return;
    k.held = true;
    k.outliner = s.showOutliner;
    k.stack = s.showStack;
    k.properties = s.showProperties;
    k.maximized = s.maximized;
    k.playing = s.playing;
    k.loop = s.loop;
    k.propTab = s.propTab;
    k.stackTab = s.stackTab;
    k.patchMode = s.patchMode;
    k.patchSource = s.patchSource;
    k.dock = s.dock;
    k.filter = s.outlinerFilter;
    if (s.scene)
        k.camera = scene_view_status(s.scene).camera;
    rsr::ui::tutorial::on_exit([] { tutorial_restore(); });
}
// Moves the user's saved document out of the way; false while there is unsaved work.
bool tutorial_take_document()
{
    auto &s = ui();
    if (tutorial_unsaved())
        return false;
    tutorial_remember();
    auto &k = tutorial_keep();
    if (!s.docs.empty() && !rsr::ui::tutorial::in_workspace(s.documentPath))
    {
        k.docs = std::move(s.docs);
        k.history = std::exchange(s.history, {});
        k.path = s.documentPath;
        k.format = s.documentFormat;
        k.sel = s.sel;
        k.moved = true;
        s.docs.clear();
    }
    k.created = k.awaitNew = false;
    s.outlinerFilter[0] = 0;
    s.pendingDiscard = nullptr;
    s.dock.clear();
    return true;
}
void tutorial_name_practice()
{
    auto &s = ui();
    s.documentPath = rsr::ui::tutorial::workspace() / "reignite" / "practice_effect.json";
    s.documentFormat = 1;
    tutorial_keep().created = true;
    tutorial_keep().awaitNew = false;
}
void tutorial_show(std::string_view what)
{
    auto &s = ui();
    if (what == "layout_edit" || what == "layout_preview")
    {
        set_preset(0);
        s.maximized = what == "layout_preview";
        return;
    }
    s.dock.clear();
    s.maximized = false;
    if (what == "outliner")
        s.showOutliner = true;
    else if (what == "stack" || what == "log")
    {
        if (what == "log")
            focus_issues();
        else
        {
            s.showProperties = true;
            clamp_selection();
            if (s.sel.element < 0 && current() && !current()->def.elements.empty())
                s.sel = {s.sel.doc, 0};
            s.lastSel = s.sel;
            s.propTab = PropList;
        }
    }
    else
    {
        s.showProperties = true;
        if ((what == "element" || what == "element_settings") && s.sel.doc >= 0)
            s.sel = {s.sel.doc, std::max(0, s.sel.element)};
        clamp_selection();
        s.lastSel = s.sel;
        s.propTab = what == "element"            ? PropElement
                    : what == "element_settings" ? PropSettings
                    : what == "effect" ? PropEffect
                    : what == "issues" ? PropIssues
                                       : PropOperator;
    }
}
int tutorial_element()
{
    auto *d = current();
    return d && !d->def.elements.empty() ? std::clamp(ui().sel.element, 0, int(d->def.elements.size()) - 1) : -1;
}
// First operator the predicate accepts, the selected element first.
template <class Accept> bool tutorial_find_if(Accept &&accept, Selection &found)
{
    auto *d = current();
    const int first = tutorial_element();
    if (first < 0)
        return false;
    const int n = int(d->def.elements.size());
    for (int i = 0; i < n; ++i)
    {
        const int e = (first + i) % n;
        for (int g = 0; g < kGroups; ++g)
            for (int o = 0; o < int(d->def.elements[e].groups[g].size()); ++o)
                if (accept(d->def.elements[e].groups[g][o], g))
                {
                    found = {ui().sel.doc, e, g, o, -1};
                    return true;
                }
    }
    return false;
}
bool tutorial_find(std::string_view name, Selection &found)
{
    return tutorial_find_if([&](const EfctOperator &op, int) { return op.name == name; }, found);
}
bool tutorial_dropped(Selection &found)
{
    return tutorial_find_if([](const EfctOperator &op, int g) { return !engine_loads(op.name, g); }, found);
}
void tutorial_select(const Selection &q)
{
    auto &s = ui();
    s.dock.clear();
    s.maximized = false;
    s.showOutliner = s.showProperties = true;
    s.sel = q;
    s.lastSel = q;
    s.propTab = q.op >= 0 ? PropOperator : PropElement;
}
const ee::FieldSchema *tutorial_field(const EfctOperator &op, int group, std::string_view field)
{
    if (auto *os = op_schema(op, group))
        for (auto &f : os->fields)
            if (f.name == field)
                return &f;
    return nullptr;
}
bool tutorial_changed(std::string_view name, std::string_view field)
{
    Selection q;
    if (!tutorial_practice() || !tutorial_find(name, q))
        return false;
    const auto &op = current()->def.elements[q.element].groups[q.group][q.op];
    const auto *f = tutorial_field(op, q.group, field);
    const auto *fallback = f ? default_operator(*op_schema(op, q.group)) : nullptr;
    try
    {
        return fallback && !same_value(ee::read_field(*f, op), ee::read_field(*f, *fallback));
    }
    catch (...)
    {
        return false;
    }
}
bool tutorial_has(std::string_view name)
{
    Selection q;
    return tutorial_practice() && tutorial_find(name, q);
}
// "Operator/field=numbers"; without "=" the field returns to its default.
void tutorial_write_field(std::string_view text)
{
    const auto slash = text.find('/'), equals = text.find('=');
    Selection q;
    if (slash == std::string_view::npos || !tutorial_find(text.substr(0, slash), q))
        return;
    auto &op = current()->def.elements[q.element].groups[q.group][q.op];
    const bool reset = equals == std::string_view::npos;
    const auto *f = tutorial_field(op, q.group,
                                   text.substr(slash + 1, reset ? std::string_view::npos : equals - slash - 1));
    const auto *fallback = f ? default_operator(*op_schema(op, q.group)) : nullptr;
    if (!fallback)
        return;
    ee::Value v = ee::read_field(*f, reset ? *fallback : op);
    if (!reset)
    {
        std::istringstream in{std::string(text.substr(equals + 1))};
        for (double &x : v.f)
            if (!(in >> x))
            {
                x = 0;
                break;
            }
    }
    ee::write_field(*f, op, v);
    tutorial_select(q);
    commit(q.doc, op.name + (reset ? ": Reset " : ": Edit ") + f->name);
}
void tutorial_write_element(std::string_view text)
{
    const auto equals = text.find('=');
    const int e = tutorial_element();
    if (equals == std::string_view::npos || e < 0)
        return;
    const auto key = text.substr(0, equals);
    const std::string value(text.substr(equals + 1));
    auto &el = current()->def.elements[e];
    const char *label = "Name";
    if (key == "name")
        el.name = value;
    else if (key == "material")
    {
        el.material = value;
        label = "Material";
    }
    else
    {
        el.maximum_particles = std::uint32_t(std::stoul(value));
        label = "Max particles";
    }
    ee::sync_header(el);
    tutorial_select({ui().sel.doc, e});
    commit(std::string("Edit element ") + label);
}
void tutorial_write_child(std::string_view text)
{
    const int e = tutorial_element();
    if (e < 0 || current()->def.elements[e].children.empty())
        return;
    auto &def = current()->def;
    auto &link = def.elements[e].children.back();
    const auto equals = text.find('=');
    if (equals != std::string_view::npos)
    {
        link.time = std::stof(std::string(text.substr(equals + 1)));
        commit("Edit child time");
        return;
    }
    const int target = int(def.elements.size()) - 1;
    if (target != e)
    {
        link.index = std::uint32_t(target);
        commit("Set child target");
    }
}
void tutorial_add_operator(std::string_view name)
{
    auto &s = ui();
    auto *sc = schema();
    const int e = tutorial_element();
    if (!sc || e < 0)
        return;
    for (int g = 0; g < kGroups; ++g)
        for (auto *o : sc->in_group(g))
            if (o->name == name && engine_loads(o->name, g))
            {
                auto &list = current()->def.elements[e].groups[g];
                list.push_back(ee::make_operator(*o));
                ee::identify_operator(current()->def.elements[e], list.back());
                tutorial_select({s.sel.doc, e, g, int(list.size()) - 1, -1});
                commit("Add " + o->name);
                return;
            }
}
void tutorial_edit(std::string_view what)
{
    auto &s = ui();
    const auto q = s.sel;
    RowEdit edit;
    if (what == "undo")
        undo();
    else if (what == "redo")
        redo();
    else if (what == "add_element")
        add_element();
    else if (what == "add_child")
        add_child_link();
    else if (what == "duplicate_element")
        duplicate_selected();
    else if (what == "move_element_up")
        move_selected(-1);
    else if (what == "delete_selection")
        delete_selected();
    else if (what == "duplicate_operator" && q.op >= 0)
        edit = {5, q.doc, q.element, q.group, q.op};
    else if (what == "move_operator_up" && q.op > 0)
        edit = {4, q.doc, q.element, q.group, q.op, q.op - 1};
    else if (what == "delete_dropped")
    {
        if (Selection found; tutorial_dropped(found))
            edit = {6, found.doc, found.element, found.group, found.op};
    }
    else if (what == "select_first_error")
    {
        for (auto &i : s.issues)
            if (i.severity == 2 && i.element >= 0)
            {
                tutorial_select({q.doc, i.element, i.op >= 0 ? i.group : -1, i.op, -1});
                break;
            }
    }
    apply_row_edit(edit);
}
void tutorial_requests()
{
    auto &s = ui();
    // A package is being read or written: requests stay queued until it is done.
    if (s.loader.valid() || s.saver.valid())
        return;
    if (const char *arg = RSR_TUT_REQUEST("reignite.load_example"))
    {
        const auto file = rsr::ui::tutorial::example(arg);
        auto defs = ee::from_pack_json(read(file));
        if (tutorial_take_document())
        {
            adopt_document(std::move(defs), false, file, 1);
            s.status = "Opened " + path_text(file);
            RSR_TUT_EVENT("reignite.example_loaded");
        }
    }
    if (RSR_TUT_DO("reignite.start_empty") && tutorial_take_document())
    {
        adopt_document({}, false);
        tutorial_keep().awaitNew = true;
    }
    if (const char *arg = RSR_TUT_REQUEST("reignite.create_blank"); arg && s.docs.empty() && tutorial_take_document())
    {
        std::vector<EfctDefinition> defs;
        defs.push_back(ee::make_definition(arg));
        adopt_document(std::move(defs), false, {}, 0, false);
        s.status = std::string("Created ") + arg;
        tutorial_name_practice();
    }
    if (const char *arg = RSR_TUT_REQUEST("reignite.show"))
    {
        tutorial_remember();
        tutorial_show(arg);
    }
    if (const char *arg = RSR_TUT_REQUEST("reignite.dock"))
    {
        tutorial_remember();
        const std::string_view dock = arg;
        s.maximized = false;
        if (dock == "New EFCT")
            s.openNewPopup = true;
        else if (dock == "Add operator")
        {
            if (tutorial_practice())
                open_add_operator(s.sel.doc, tutorial_element(), -1);
        }
        else
            s.dock = dock;
    }
    if (const char *arg = RSR_TUT_REQUEST("reignite.open_patch"); arg && tutorial_practice())
    {
        tutorial_remember();
        s.patchSource = path_text(rsr::ui::tutorial::example(arg));
        s.patchMode = 0;
        s.maximized = false;
        s.dock = "Save into RPak";
    }
    if (const char *arg = RSR_TUT_REQUEST("reignite.set_camera"))
    {
        tutorial_remember();
        camera_mode(!std::strcmp(arg, "fly") ? SceneCameraMode::free_roam : SceneCameraMode::orbit);
    }
    if (const char *arg = RSR_TUT_REQUEST("reignite.playback"))
    {
        tutorial_remember();
        if (!std::strcmp(arg, "restart"))
            restart_effect();
        else
            s.playing = !std::strcmp(arg, "play");
    }
    if (const char *arg = RSR_TUT_REQUEST("reignite.select_element"); arg && tutorial_practice())
    {
        tutorial_remember();
        const auto &elements = current()->def.elements;
        for (int e = 0; e < int(elements.size()); ++e)
            if (elements[e].name == arg)
            {
                tutorial_select({s.sel.doc, e});
                break;
            }
    }
    if (const char *arg = RSR_TUT_REQUEST("reignite.select_operator"); arg && tutorial_practice())
    {
        tutorial_remember();
        if (Selection q; tutorial_find(arg, q))
            tutorial_select(q);
    }
    if (RSR_TUT_DO("reignite.select_dropped") && tutorial_practice())
    {
        tutorial_remember();
        if (Selection q; tutorial_dropped(q))
            tutorial_select(q);
    }
    if (const char *arg = RSR_TUT_REQUEST("reignite.add_operator"); arg && tutorial_practice())
    {
        tutorial_remember();
        tutorial_add_operator(arg);
    }
    if (const char *arg = RSR_TUT_REQUEST("reignite.set_field"); arg && tutorial_practice())
    {
        tutorial_remember();
        tutorial_write_field(arg);
    }
    if (const char *arg = RSR_TUT_REQUEST("reignite.reset_field"); arg && tutorial_practice())
    {
        tutorial_remember();
        tutorial_write_field(arg);
    }
    if (const char *arg = RSR_TUT_REQUEST("reignite.set_element"); arg && tutorial_practice())
    {
        tutorial_remember();
        tutorial_write_element(arg);
    }
    if (const char *arg = RSR_TUT_REQUEST("reignite.set_child"); arg && tutorial_practice())
    {
        tutorial_remember();
        tutorial_write_child(arg);
    }
    if (const char *arg = RSR_TUT_REQUEST("reignite.edit"); arg && tutorial_practice())
    {
        tutorial_remember();
        tutorial_edit(arg);
    }
}
void tutorial_frame()
{
    if (!rsr::ui::tutorial::g_live)
        return;
    auto &s = ui();
    // An effect the user creates in the practice step belongs to the tutorial folder.
    if (tutorial_keep().awaitNew && !s.docs.empty())
    {
        if (s.documentPath.empty())
            tutorial_name_practice();
        else
            tutorial_keep().awaitNew = false;
    }
    try
    {
        tutorial_requests();
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
    refresh_issues();
    const bool practice = tutorial_practice();
    const auto &q = s.sel;
    const auto camera = s.scene ? scene_view_status(s.scene).camera : SceneCameraMode::orbit;
    RSR_TUT_STATE("reignite.unsaved", tutorial_unsaved());
    RSR_TUT_STATE("reignite.practice", practice);
    RSR_TUT_STATE("reignite.nothing_open", s.docs.empty());
    RSR_TUT_STATE("reignite.no_errors", practice && !s.issueCounts[2]);
    RSR_TUT_STATE("reignite.no_warnings", practice && !s.issueCounts[1]);
    RSR_TUT_STATE("reignite.selected.second_element", practice && q.element == 1 && q.op < 0);
    RSR_TUT_STATE("reignite.selected.emit_continuously",
                  practice && q.op >= 0 && current()->def.elements[q.element].groups[q.group][q.op].name ==
                                               "emit_continuously");
    RSR_TUT_STATE("reignite.tab.effect", s.propTab == PropEffect && s.showProperties && s.dock.empty());
    RSR_TUT_STATE("reignite.tab.issues", s.propTab == PropIssues && s.showProperties && s.dock.empty());
    RSR_TUT_STATE("reignite.layout.is_edit", current_preset() == 0);
    RSR_TUT_STATE("reignite.layout.is_preview", current_preset() == 2);
    RSR_TUT_STATE("reignite.dock.new_effect", s.dock == "New EFCT");
    RSR_TUT_STATE("reignite.dock.add_operator", s.dock == "Add operator");
    RSR_TUT_STATE("reignite.dock.packages", s.dock == "Packages");
    RSR_TUT_STATE("reignite.playing", s.playing);
    RSR_TUT_STATE("reignite.paused", !s.playing);
    RSR_TUT_STATE("reignite.slow", s.speed < 1.f);
    RSR_TUT_STATE("reignite.camera.is_fly", camera == SceneCameraMode::free_roam);
    RSR_TUT_STATE("reignite.camera.is_orbit", camera == SceneCameraMode::orbit);
    RSR_TUT_STATE("reignite.has.emit_continuously", tutorial_has("emit_continuously"));
    RSR_TUT_STATE("reignite.has.render_animated_sprites", tutorial_has("render_animated_sprites"));
    RSR_TUT_STATE("reignite.has.lifetime", tutorial_has("Lifetime Random"));
    RSR_TUT_STATE("reignite.has.lifespan_decay", tutorial_has("Lifespan Decay"));
    RSR_TUT_STATE("reignite.has.radius", tutorial_has("Radius Random"));
    RSR_TUT_STATE("reignite.has.position", tutorial_has("Position Within Sphere Random"));
    RSR_TUT_STATE("reignite.has.movement", tutorial_has("Movement Basic"));
    RSR_TUT_STATE("reignite.has.fade", tutorial_has("Alpha Fade and Decay"));
    RSR_TUT_STATE("reignite.changed.lifetime_max", tutorial_changed("Lifetime Random", "lifetime_max"));
    RSR_TUT_STATE("reignite.changed.lifetime_min", tutorial_changed("Lifetime Random", "lifetime_min"));
    RSR_TUT_STATE("reignite.changed.radius_max", tutorial_changed("Radius Random", "radius_max"));
    RSR_TUT_STATE("reignite.changed.distance_max",
                  tutorial_changed("Position Within Sphere Random", "distance_max"));
    RSR_TUT_STATE("reignite.changed.gravity", tutorial_changed("Movement Basic", "gravity"));
}
void draw(const State &st, ID3D11Device *device)
{
    ui().device = device;
    kit::MetricsScope scope;
    auto &m = scope.values();
    const float u = m.scale;
    m.control_h = 30 * u;
    m.chip_h = 24 * u;
    m.row_h = 36 * u;

    m.icon_button = 28 * u;
    m.tab_strip_w = 44 * u;
    m.space_xs = 3 * u;
    const auto &t = kit::tok();

    ImGui::PushStyleColor(ImGuiCol_Text, t.text);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, t.dim);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, t.bg);
    ImGui::PushStyleColor(ImGuiCol_Header, t.accent_soft);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, t.hover);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5 * u);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {6 * u, 5 * u});
    auto &s = ui();
    schema();
    take_drops();
    collect_pcf();
    resolve_handoff(st);
    g_paletteState = &st;
    register_palette();
    kit::palette::set_context("efct");
    page_keys(st);
    track_log();
    poll_weapon();
    refresh_issues();
    tutorial_frame();
    studio_frame(device);
    {
        const ImVec2 room = ImGui::GetContentRegionAvail();
        s.tight = room.x <= 1000 * u || room.y <= 520 * u;
        s.compact = room.x <= 1560 * u;
    }
    header_bar(st);
    collect_dock_requests();
    if (s.startCard >= 0 && !s.docs.empty())
        show_card(st, std::exchange(s.startCard, -1));
    else if (s.dock != "New EFCT")
        s.startCard = -1; // the new effect was not made
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const bool start = s.docs.empty();
    const float tabsH = s.tight && !start ? 44 * u : 0;
    const float bodyH = std::max(1.f, avail.y - kFooter * u - tabsH);
    const bool searching = kit::palette::wants_dock();
    const bool docked = searching || (!s.maximized && !s.dock.empty());
    bool showO = !start && s.showOutliner && !s.maximized, showS = !start && s.showStack && !s.maximized,
         showP = docked || (!start && s.showProperties && !s.maximized);
    if (s.tight)
    {
        // 1 pane at a time. A panel, a page or an element that was asked for brings its pane to the front.
        const auto wanted = std::tuple(s.dock, s.propTab, s.sel.doc, s.sel.element, s.sel.op);
        if (searching || (s.tightSeen && *s.tightSeen != wanted))
            s.tightPane = 2;
        s.tightSeen = wanted;
        const int pane = start ? docked ? 2 : 0 : s.tightPane;
        showS = false;
        showO = pane == 1;
        showP = pane == 2;
    }
    else
        s.tightSeen.reset();
    const bool alone = s.tight && (showO || showP);
    if (start)
        showcase_frame(st, device);
    else
        close_hero();
    const float split = kit::met().space_xs;
    const ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
    const auto still = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::BeginChild("efct-body", {avail.x, bodyH}, 0, still);
    // The search and the task panels keep their own widths.
    const char *sideId = searching ? "efct.search" : docked ? "efct.task" : "efct.properties";
    auto sides = kit::pane_sides(ImGui::GetCursorScreenPos(), {avail.x, bodyH},
                                       {showO ? "efct.outliner" : nullptr, (s.compact ? 304 : 408) * u, kit::pane_list_least()},
                                       {showP ? sideId : nullptr, (searching ? 600 : s.compact ? 392 : kAsideWidth) * u, kit::pane_form_least()},
                                       kit::pane_form_least(), split);
    if (alone)
        sides.first = sides.second = avail.x;
    if (showO)
    {
        ImGui::BeginChild("efct-outliner", {sides.first, bodyH}, 0, still);
        rack(st);
        ImGui::EndChild();
        if (!alone)
            ImGui::SameLine(0, split);
    }
    if (alone)
        ;
    else if (start)
    {
        ImGui::BeginChild("efct-start", {sides.rest, bodyH});
        start_page(st, device);
        ImGui::EndChild();
    }
    else
    {
        // A body too low for the preview tools, the bench and the tabs of the stack scrolls instead of cutting them off.
        const float stackLeast = showS ? kStackTabs * u : 0, gap = showS ? split : 0;
        float centreW = sides.rest, centreH = bodyH;
        if (viewport_least(centreW) + gap + stackLeast > bodyH)
        {
            centreW = std::max(1.f, centreW - ImGui::GetStyle().ScrollbarSize);
            centreH = std::max(bodyH, viewport_least(centreW) + gap + stackLeast);
        }
        ImGui::BeginChild("efct-centre", {sides.rest, bodyH}, 0, 0);
        // The stack fits its content until its divider is dragged; the preview keeps at least half of the room that
        // the bench leaves.
        const float least = viewport_least(centreW);
        const float preferred = std::min(stack_content_height(centreW), (centreH - bench_height(centreW)) * .5f);
        const auto rows = kit::pane_sides(ImGui::GetCursorScreenPos(), {centreW, centreH}, {},
                                          {showS ? "efct.stack" : nullptr, preferred, stackLeast}, least, split, true);
        ImGui::BeginChild("efct-viewport", {centreW, rows.rest}, 0, still);
        viewport(device);
        ImGui::EndChild();
        if (showS)
        {
            ImGui::Dummy({centreW, split});
            ImGui::BeginChild("efct-stack", {centreW, rows.second}, 0, still);
            stack_area(st);
            ImGui::EndChild();
        }
        ImGui::EndChild();
    }
    if (showP)
    {
        if (!alone)
            ImGui::SameLine(0, split);
        if (searching)
        {
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
            kit::palette::dock_for_frame(ImGui::GetCursorScreenPos(), {sides.second, bodyH});
            ImGui::PopStyleVar();
            ImGui::Dummy({sides.second, bodyH});
        }
        else
        {
            ImGui::BeginChild(docked ? "efct-task" : "efct-inspector", {sides.second, bodyH}, 0, still);
            aside_background();
            // The preview is drawn first and its buttons can close the panel in this frame.
            if (!s.dock.empty())
                dock_panel(st);
            else if (!start && s.showProperties)
                inspector(st);
            ImGui::EndChild();
        }
    }
    ImGui::EndChild();
    if (tabsH > 0)
        pane_tabs(tabsH);
    ImGui::PopStyleVar(2);
    footer(st);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(5);
    // Fallback commit for edits whose widget never reported deactivation (colour pickers etc.).
    if (!ImGui::IsAnyItemActive())
        settle_edit();
}
// ---- headless page render: efct-ui-self-test <out.png> --------------------------------
// Optional: RSR_SCENE_UI_RPAK=<effects.rpak> and RSR_SCENE_UI_EFCT=<name part>, RSR_SCENE_UI_PRESET=0..2,
// RSR_SCENE_UI_SIZE=<w>x<h>. Renders on the hardware GPU into an offscreen target (no window is shown).
std::string env_text(const char *name)
{
    return rsr::env_setting_text(name);
}
void render_page_png(const char *png)
{
    auto gpu = rsr::create_map_hardware_device(D3D11_CREATE_DEVICE_BGRA_SUPPORT);
    Microsoft::WRL::ComPtr<ID3D11Device> device = gpu.device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context = gpu.context;
    if (!device || !context)
    {
        std::fprintf(stderr, "efct-ui-self-test: no hardware D3D11 device\n");
        return;
    }
    int width = 1920, height = 1080;
    {
        auto size = env_text("RSR_SCENE_UI_SIZE");
        if (!size.empty())
            sscanf_s(size.c_str(), "%dx%d", &width, &height);
    }
    HWND host = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, width, height, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr); /* never shown */
    auto *previous = ImGui::GetCurrentContext();
    auto *imgui = ImGui::CreateContext();
    ImGui::SetCurrentContext(imgui);
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = {float(width), float(height)};
    io.DeltaTime = 1.f / 60;
    kit::load_fonts();
    auto &style = ImGui::GetStyle();
    kit::studio_palette(style.Colors);
    kit::apply_style_metrics(style);
    ImGui::GetMainViewport()->PlatformHandleRaw = host;
    ImGui::GetMainViewport()->PlatformHandle = host;
    ImGui_ImplDX11_Init(device.Get(), context.Get());
    kit::thumbnails_attach(device.Get(), context.Get());
    D3D11_TEXTURE2D_DESC td{};
    td.Width = UINT(width);
    td.Height = UINT(height);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> target, staging;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
    device->CreateTexture2D(&td, nullptr, &target);
    device->CreateRenderTargetView(target.Get(), nullptr, &rtv);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    device->CreateTexture2D(&td, nullptr, &staging);
    static State st;
    auto &s = ui();
    {
        const auto paks = env_text("RSR_SCENE_UI_GAME_PAKS");
        if (!paks.empty())
            st.deps["gamePaks"] = paks;
    } // drives the real common.rpak auto-load
    // RSR_SCENE_UI_RESEARCH=<a.rpak;b.rpak>: packages loaded in ReSearch (the shared st.ruiPackages route).
    try
    {
        const auto list = env_text("RSR_SCENE_UI_RESEARCH");
        if (!list.empty())
        {
            auto set = std::make_shared<std::vector<Package>>();
            std::size_t at = 0;
            while (at <= list.size())
            {
                auto end = list.find(';', at);
                if (end == std::string::npos)
                    end = list.size();
                if (end > at)
                    set->push_back(open_rpak(path_utf8(list.substr(at, end - at))));
                at = end + 1;
            }
            st.ruiPackages = set;
        }
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "research packages: %s\n", e.what());
    }
    try
    {
        const auto rpak = env_text("RSR_SCENE_UI_RPAK");
        if (!rpak.empty())
        {
            auto set = std::make_shared<std::vector<Package>>();
            set->push_back(open_rpak(path_utf8(rpak)));
            const auto common = path_utf8(rpak).parent_path() / "common.rpak";
            std::error_code ec;
            if (fs::is_regular_file(common, ec))
                set->push_back(open_rpak(common));
            s.packages = set;
            rebuild_assets(s.packages);
            const auto want = lower(env_text("RSR_SCENE_UI_EFCT"));
            int pick = -1;
            for (int i = 0; i < int(s.efctAssets.size()); ++i)
                if (want.empty() || lower(s.efctAssets[i].label).find(want) != std::string::npos)
                {
                    pick = i;
                    break;
                }
            if (pick >= 0)
                open_asset(s.packages, s.efctAssets[pick].package, s.efctAssets[pick].asset, false);
        }
        else if (env_text("RSR_SCENE_UI_EMPTY").empty())
        {
            auto tpl = ee::templates(root());
            const auto pickName = lower(env_text("RSR_SCENE_UI_TEMPLATE"));
            size_t chosen = 0;
            for (size_t i = 0; i < tpl.size() && !pickName.empty(); ++i)
                if (lower(tpl[i].id).find(pickName) != std::string::npos)
                {
                    chosen = i;
                    break;
                }
            if (!tpl.empty())
            {
                std::vector<EfctDefinition> defs;
                defs.push_back(ee::instantiate(tpl[chosen], "P_preview_effect"));
                adopt_document(std::move(defs), false);
            }
        }
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
    {
        const auto preset = env_text("RSR_SCENE_UI_PRESET");
        if (!preset.empty())
            set_preset(std::atoi(preset.c_str()));
    }
    double uiSeconds = 0;
    int measured = 0;
    const int frames = std::max(30, std::atoi(env_text("RSR_SCENE_UI_FRAMES").c_str()));
    bool selected = false;
    // The state to show: a task panel, an inspector page and the element to select.
    const auto openDock = env_text("RSR_SCENE_UI_DOCK");
    const auto tabText = env_text("RSR_SCENE_UI_TAB"), elementText = env_text("RSR_SCENE_UI_ELEMENT");
    const int openTab = tabText.empty() ? -1 : std::atoi(tabText.c_str());
    const int pickElement = elementText.empty() ? -1 : std::atoi(elementText.c_str());
    const bool start = s.docs.empty();
    int stateFrame = 0;
    const bool flyTest = !env_text("RSR_SCENE_UI_FLY").empty();
    int flyFrames = 0;
    std::array<float, 3> flyStart{};
    bool flyMode = false;
    // Test switches are read once, not per frame.
    const bool openNew = !env_text("RSR_SCENE_UI_OPEN_NEW").empty();
    const bool nest = !env_text("RSR_SCENE_UI_NEST").empty();
    float cx = 0, cy = 0;
    const auto clickText = env_text("RSR_SCENE_UI_CLICK");
    const bool click = !clickText.empty() && sscanf_s(clickText.c_str(), "%f,%f", &cx, &cy) == 2;
    // Runs until background loads/compiles finish (they take wall time, not frames), then the fly check.
    for (int frame = 0;; ++frame)
    {
        if (openNew && frame == 5)
            s.openNewPopup = true;
        {
            if (click)
            {
                if (frame == 20)
                    io.AddMousePosEvent(cx, cy);
                if (frame == 22)
                    io.AddMouseButtonEvent(0, true);
                if (frame == 24)
                    io.AddMouseButtonEvent(0, false);
            }
        }
        s.device = device.Get();
        collect(st);
        const bool settled = !busy() && !s.compilePending && s.compiled;
        // Fly check: switch to free roam once the effect is live and drive the same canvas input the viewport sends.
        if (flyTest && settled && s.scene && s.sceneReady)
        {
            if (!flyFrames)
            {
                camera_mode(SceneCameraMode::free_roam);
                flyStart = scene_view_status(s.scene).eye;
            }
            if (flyFrames < 20)
            {
                SceneCanvasInput in{};
                in.seconds = 1.f / 60;
                in.forward = 1;
                in.right = .5f;
                in.look_x = 2;
                scene_canvas_input(s.scene, in);
            }
            ++flyFrames;
            flyMode = scene_view_status(s.scene).camera == SceneCameraMode::free_roam;
        }
        // Pictures arrive after the page: wait for them too, so the capture shows the finished page.
        const bool pictures = studio_busy() || kit::thumbnail_stats().jobs > 0;
        const bool idle = !busy() && !s.compilePending && !pictures;
        if (frame >= frames && ((settled && !pictures && (!flyTest || flyFrames >= 20)) || (idle && frame >= frames + 200)))
            break;
        if (settled && !selected && current() && !current()->def.elements.empty())
        {
            selected = true;
            auto &el = current()->def.elements[0];
            for (int g = 0; g < kGroups && s.sel.op < 0; ++g)
                if (!el.groups[g].empty())
                    s.sel = {s.sel.doc, 0, g, 0, -1};
            if (pickElement >= 0 && pickElement < int(current()->def.elements.size()))
                s.sel = {s.sel.doc, pickElement, -1, -1, -1};
            for (int g = 0; pickElement >= 0 && s.sel.element >= 0 && g < kGroups && s.sel.op < 0; ++g)
                if (!current()->def.elements[std::size_t(s.sel.element)].groups[g].empty())
                    s.sel = {s.sel.doc, s.sel.element, g, 0, -1};
            stateFrame = frame + 3;
        }
        if (frame == (settled && stateFrame ? stateFrame : start ? 10 : -1))
        {
            if (openDock == "Add operator" && s.sel.element >= 0)
                open_add_operator(s.sel.doc, s.sel.element, s.sel.group);
            else if (openDock == "New EFCT")
                s.openNewPopup = true;
            else if (openDock == "Save into RPak")
                save_into_rpak(st);
            else if (!openDock.empty())
                open_dock(openDock.c_str());
            if (openTab >= 0)
                s.propTab = openTab;
        }
        ImGui_ImplDX11_NewFrame();
        kit::kit_begin_frame();
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
        ImGui::Begin("ReIgnite page", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoBringToFrontOnFocus);
        ImGui::PopStyleVar();
        ImGui::SetWindowFocus();
        if (nest)
        {
            ImGui::BeginChild("tool-workspace", {0, 0});
            ImGui::BeginChild("tool-content", {0, 0});
            ImGui::TextWrapped("banner");
            ImGui::Button("Dismiss");
            ImGui::BeginChild("form", {0, 0}, false);
        }
        const auto t0 = std::chrono::steady_clock::now();
        draw(st, device.Get());
        const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (nest)
        {
            ImGui::EndChild();
            ImGui::EndChild();
            ImGui::EndChild();
        }
        ImGui::End();
        ImGui::Render();
        if (frame >= 10)
        {
            uiSeconds += dt;
            ++measured;
        }
        const float clear[4] = {.05f, .055f, .063f, 1};
        context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
        context->ClearRenderTargetView(rtv.Get(), clear);
        D3D11_VIEWPORT vp{0, 0, float(width), float(height), 0, 1};
        context->RSSetViewports(1, &vp);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    context->CopyResource(staging.Get(), target.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
    {
        SceneReadback image;
        image.width = unsigned(width);
        image.height = unsigned(height);
        image.rgba.resize(std::size_t(width) * height * 4);
        for (int y = 0; y < height; ++y)
            std::memcpy(image.rgba.data() + std::size_t(y) * width * 4,
                        static_cast<const std::uint8_t *>(mapped.pData) + std::size_t(y) * mapped.RowPitch,
                        std::size_t(width) * 4);
        context->Unmap(staging.Get(), 0);
        for (std::size_t i = 3; i < image.rgba.size(); i += 4)
            image.rgba[i] = 255;
        save_preview_png(image, path_utf8(png));
    }
    std::printf("{\"dock\":\"%s\",\"docs\":%d,\"error\":\"%s\"}\n", s.dock.c_str(), int(s.docs.size()),
                s.error.c_str());
    if (!env_text("RSR_SCENE_UI_VERBOSE").empty())
    {
        std::printf("blocker_text: %s\nstatus_text: %s\n", s.blocker.c_str(), s.status.c_str());
        if (s.scene)
        {
            const auto vs = scene_view_status(s.scene);
            std::printf("scene_note: %s\npackages: %zu\n", vs.blocker.c_str(), active_packages(st)->size());
            std::printf("scene: ready=%d live=%llu time=%.3f\n", int(vs.ready), (unsigned long long)vs.live_particles,
                        vs.time);
        }
    }
    if (flyTest)
    {
        std::array<float, 3> eye{};
        if (s.scene)
            eye = scene_view_status(s.scene).eye;
        const float moved = std::sqrt((eye[0] - flyStart[0]) * (eye[0] - flyStart[0]) +
                                      (eye[1] - flyStart[1]) * (eye[1] - flyStart[1]) +
                                      (eye[2] - flyStart[2]) * (eye[2] - flyStart[2]));
        std::printf("{\"fly\":{\"frames\":%d,\"free_roam\":%s,\"moved\":%.3f}}\n", flyFrames,
                    flyMode ? "true" : "false", moved);
    }
    std::printf("{\"reignite_page\":\"%s\",\"ui_ms\":%.3f,\"frames\":%d,\"blocker\":\"%s\"}\n", png,
                measured ? uiSeconds * 1000 / measured : 0.0, measured, s.blocker.empty() ? "" : "yes");
    shutdown();
    s.scene = nullptr;
    kit::thumbnails_detach();
    ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext(imgui);
    ImGui::SetCurrentContext(previous);
    DestroyWindow(host);
}
struct EfctUiTestRegistration
{
    EfctUiTestRegistration() { set_scene_ui_test_hook(&render_page_png); }
};
const EfctUiTestRegistration efctUiTestRegistration;
} // namespace EfctEditorWorkspace

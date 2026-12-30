/* ReArmory module: weapon configurations, mods and derived stats (approved layout
   brand/module_layouts/rearmory_replug_style.html). Every document action runs the worker off the UI thread (`rearmory`, see
   modules/rearmory/README.md GUI mapping); Install to game exports to a fresh folder and runs `redeploy install`
   (dry run first, --replace only after the user confirms). What the window shows is data: stats, curves, Stats tab
   rows, reference rows and mod names from the stat profile through `rearmory stats`; keys, mods, references and
   text from `rearmory load`; findings from `rearmory validate`; targets, view models, animation buttons, key table
   columns, labels for engine knowledge and findings, panel sizes and colours from modules/ReArmory/rearmory_view.json (re-read
   when it changes). The viewport is the shared scene preview (game shaders, bloom, LOD 0); animation buttons pick
   sequences from the shown model's own package animations; sounds play through the Miles event decoder. Every model
   reference (list thumbnails and reference rows, any key) is a real GPU render through ReSearch's model thumbnails (material_preview_thumb);
   the viewport camera is ReSearch's (rsr/preview_scene_camera.hpp). */
namespace rearmory
{
using skit::member;
using skit::num;
using skit::parse_object;
using skit::ready;
using skit::Run;
using skit::run;
using skit::text_of;
using ui::Tone;

enum class Kind
{
    Workspace,
    Load,
    Stats,
    Validate,
    Edit,
    Create,
    Export,
    InstallExport,
    InstallDry,
    InstallDryReplace,
    Install,
    Table,
    TableEdit
};
struct Job
{
    Kind kind;
    std::string label, extra;
    unsigned seq = 0;
    double started = 0; /* ImGui time the job started, for the elapsed time while it runs */
    std::future<Run> f;
};
struct ArmsLoad
{
    std::shared_ptr<const ModelPreview> model;
    std::shared_ptr<const std::vector<Package>> packs;
    std::string error;
};
struct ModelLoad
{
    std::shared_ptr<const ModelPreview> model;
    std::shared_ptr<const std::vector<Package>> packs;
    std::uint64_t guid = 0;
    std::string file, error, warning;
    std::vector<PreviewMatrix> pose; // reference pose from the model's default sequence; empty is the bind pose
    std::shared_ptr<const AnimationClip> poseClip; // that sequence, so first-person arms take the same reference pose
};
struct PoseLoad
{
    std::vector<PreviewMatrix> pose;
    std::shared_ptr<const AnimationClip> clip;
};
/* One model reference's thumbnail: the model loads off the UI thread, the shared thumbnail renderer draws it. */
struct Thumb
{
    std::shared_future<ModelLoad> job;
    ModelLoad m;
    std::future<float> measure;
    float aspect = 0; /* height over width on the gun wall, once measured */
};
struct Ui
{
    J cfg, ws, doc, stats, valid, install, installReplace;
    bool cfgRead = false, hasWs = false, hasDoc = false, hasStats = false, hasValid = false, hasInstall = false,
         hasReplace = false, installConfirm = false;
    fs::file_time_type cfgTime{};
    /* workspace scan files (refresh_workspace): the scan's snapshot (last result for the same arguments, then the rows
       found so far) and its phase and count; wsShown = snapshot the shown list came from */
    fs::path wsSnapshot, wsProgress, wsShown;
    fs::file_time_type wsSnapTime{}, wsProgTime{};
    std::string wsPhase;
    double wsDone = 0, wsTotal = 0;
    double cfgChecked = -100;
    std::string cfgError, folder, project, notice, noticeOk, installDir;
    std::vector<std::string> log, applied;
    std::string selMod;
    std::vector<Job> jobs;
    std::map<Kind, unsigned> seq;
    int target = 0, rightTab = 0, lowerTab = 0, viewIdx = 0;
    bool gameShaders = true, bloom = true, capture = false;
    /* --ui-capture only: RUT_CAPTURE_SELECT, lower case; the first workspace row whose weapon id, file or title
       contains it opens (through open_project, as a list click does) instead of the first row */
    std::string captureSelect;
    bool captureSelected = false;
    std::string search, keyFilter, name, addKey, addValue;
    int naming = 0; /* 1 new weapon, 2 duplicate, 3 new mod */
    bool adding = false, modAdding = false;
    /* a row the user just opened: its first field takes the keyboard on the next draw */
    bool focusName = false, focusAdd = false, focusModAdd = false, focusBrowse = false;
    std::string selKey, text;
    ui::ListView list; // the keys table
    /* weapon tables tab: the open table, its open record and selected row */
    J table;
    bool hasTable = false, tableStale = true, tableByFile = false, tableFindings = false;
    std::string tableId, tableRecord, tableRow, tableName, tableGame;
    ui::ListView tableList;
    bool textDirty = false;
    std::map<std::string, std::string> edits;
    unsigned scratchN = 0;
    fs::path scratch;
    /* viewport */
    HWND scene = nullptr;
    std::string sceneError, modelRef, override_;
    ImVec2 framedSize{};
    float vpLeast = 0; /* height the viewport's control rows and picture need at its width, last frame */
    std::shared_future<ModelLoad> modelJob;
    std::vector<std::shared_future<ModelLoad>> oldModels;
    /* One load per resolved model (loose file, or package reference against the loaded packages), shared by every
       thumbnail and the viewport: the same model named by many weapons opens and resolves its closure once. */
    std::map<std::string, std::shared_future<ModelLoad>> loads;
    /* The shown model's reference pose (its default sequence) loads after the model is on screen. */
    std::future<PoseLoad> poseJob;
    std::vector<std::future<PoseLoad>> oldPoses;
    std::int64_t sceneBackground = -1; /* backdrop last applied to the scene view */
    /* First-person arms for views flagged "arms" and models with no visible mesh (ReSearch's hands picker and
       companion loader). */
    std::future<::rsr::alpha::PreviewInventory> armsInvJob;
    std::shared_ptr<const std::vector<Package>> armsInvBase;
    ::rsr::alpha::PreviewInventory armsInv;
    std::uint64_t arms = 0, armsLoaded = 0;
    char armsSearch[128]{};
    bool armsFilter = true;
    std::future<ArmsLoad> armsJob;
    std::vector<std::future<ArmsLoad>> oldArms;
    std::shared_ptr<const ModelPreview> armsModel;
    std::shared_ptr<const AnimationClip> armsClip;
    /* the chosen arms' package asset, for thumbnails of weapons whose models have no visible mesh */
    std::uint64_t armsThumbGuid = 0;
    const Package *armsThumbPackage = nullptr;
    const Asset *armsThumbAsset = nullptr;
    std::shared_ptr<const std::vector<Package>> armsThumbBase;
    /* wrapped weapon list rows: key = row project and text width */
    struct RowText
    {
        float width = -1, scale = 0;
        std::string title, weapon, source;
        std::vector<std::string> lines[3];
    };
    std::map<std::string, RowText> rowText;
    ModelLoad model;
    bool bound = false;
    ::rsr::PreviewCameraState camera;
    std::future<skit::AnimList> animJob;
    std::vector<std::future<skit::AnimList>> oldAnims;
    std::shared_ptr<std::atomic<int>> animDone = std::make_shared<std::atomic<int>>(0),
                                      animTotal = std::make_shared<std::atomic<int>>(0);
    skit::AnimList anims;
    bool hasAnims = false;
    std::future<skit::ActorClip> clipJob;
    std::vector<std::future<skit::ActorClip>> oldClips;
    std::shared_ptr<const AnimationClip> clip;
    double clipTime = 0;
    bool clipLoop = true;
    int animButton = -1;
    std::map<int, size_t> animCursor;
    std::string clipName;
    /* audio */
    std::shared_future<std::shared_ptr<const Package>> bank;
    std::string bankPath, bankError;
    std::map<std::string, size_t> events;
    bool eventsRead = false;
    std::future<::rsr::AudioClip> soundJob;
    std::unique_ptr<::rsr::AudioPlayer> player;
    /* browse */
    std::map<std::string, std::shared_future<std::vector<std::string>>> names;
    bool sourcesOpen = false; /* the Sources list was shown on the last frame */
    std::string browsing, browseFilter, browseShown; /* reference whose list is open; filter; what the matches are for */
    std::vector<std::string> browseMatches;
    /* model thumbnails by project and reference */
    std::map<std::string, Thumb> thumbs;
    int thumbFrame = -1;
    int thumbBusy = -100; /* last frame a shown thumbnail was still loading or rendering */
    ~Ui()
    {
        std::error_code ec;
        if (!scratch.empty())
            fs::remove_all(scratch, ec);
    }
};
Ui &view()
{
    static Ui u;
    return u;
}

// ---------------------------------------------------------------- data helpers
float sc()
{
    return ui::met().scale;
}
std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}
std::string fmt(double x, int decimals = -1)
{
    char b[64];
    if (decimals >= 0)
        std::snprintf(b, sizeof b, "%.*f", decimals, x);
    else
        std::snprintf(b, sizeof b, "%g", x);
    return b;
}
std::string vtext(const V *v)
{
    if (!v || v->IsNull())
        return {};
    if (v->IsString())
        return text_of(v);
    if (v->IsNumber())
        return fmt(v->GetDouble());
    if (v->IsBool())
        return v->GetBool() ? "1" : "0";
    return skit::dump(*v);
}
const V *arr(const V *v)
{
    return v && v->IsArray() ? v : nullptr;
}
const V *obj(const V *v)
{
    return v && v->IsObject() ? v : nullptr;
}
const V *cf(const Ui &u, const char *k)
{
    return u.cfg.IsObject() ? member(u.cfg, k) : nullptr;
}
/* Layout px from the view file at UI scale; a size the file omits is 0 and the caller derives it from space. */
float L(const Ui &u, const char *k)
{
    const V *l = obj(cf(u, "layout"));
    return float(num(l ? member(*l, k) : nullptr, 0)) * sc();
}
ImU32 C(const Ui &u, const char *k)
{
    const auto *c = obj(cf(u, "colors"));
    const auto h = c ? text_of(member(*c, k)) : std::string();
    if (h.size() != 6 && h.size() != 8)
    {
        /* keys the view file lacks fall back to the theme tokens of the same role */
        const auto &t = ui::tok();
        const std::string_view n = k;
        return n == "accent" || n == "warn" ? t.accent
               : n == "ok"                  ? t.ok
               : n == "err"                 ? t.err
               : n == "dim" || n == "label" ? t.dim
               : n == "faint"               ? t.faint
               : n == "text" || n == "key"  ? t.text
               : n == "bg" || n == "filter" ? t.bg
               : n == "raised"              ? t.raised
               : n == "on_accent"           ? t.on_accent
               : n == "line" || n == "row_line" || n == "item_line" || n == "border" ? t.line
                                                                                     : t.panel;
    }
    const unsigned long v = std::strtoul(h.c_str(), nullptr, 16);
    const unsigned a = h.size() == 8 ? unsigned(v & 0xff) : 255u;
    const unsigned rgb = h.size() == 8 ? unsigned(v >> 8) : unsigned(v);
    return IM_COL32((rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff, a);
}
ImU32 tone_of(const Ui &u, const std::string &tone)
{
    return tone.empty() ? C(u, "text") : C(u, tone.c_str());
}
const V *target(const Ui &u)
{
    auto *t = arr(cf(u, "targets"));
    if (!t || t->Empty())
        return nullptr;
    return &(*t)[std::min<unsigned>(unsigned(std::max(0, u.target)), t->Size() - 1)];
}
std::string target_text(const Ui &u, const char *k)
{
    auto *t = target(u);
    return t ? text_of(member(*t, k)) : std::string();
}
std::string game_root_text(const State &s)
{
    return skit::game_root(s);
}
fs::path game_path(const State &s, const std::string &rel)
{
    const auto g = game_root_text(s);
    if (g.empty() || rel.empty())
        return {};
    return path_utf8(g) / path_utf8(rel);
}
bool path_exists(const fs::path &p)
{
    std::error_code ec;
    return !p.empty() && fs::exists(p, ec);
}
fs::path view_file()
{
    return root() / "modules/ReArmory/rearmory_view.json";
}
void read_cfg(Ui &u)
{
    if (ImGui::GetTime() - u.cfgChecked < 1)
        return;
    u.cfgChecked = ImGui::GetTime();
    std::error_code ec;
    const auto t = fs::last_write_time(view_file(), ec);
    if (u.cfgRead && (ec || t == u.cfgTime))
        return;
    u.cfgRead = true;
    u.cfgTime = t;
    try
    {
        J d;
        if (!parse_object(d, read(view_file())))
            throw Error("not a JSON object");
        u.cfg.Swap(d);
        u.cfgError.clear();
    }
    catch (const std::exception &e)
    {
        u.cfgError = "ReArmory view file " + path_text(view_file(), false) + ": " + e.what();
    }
}
void note_log(Ui &u, const std::string &text)
{
    char b[16];
    std::snprintf(b, sizeof b, "%6.1f  ", ImGui::GetTime());
    u.log.insert(u.log.begin(), b + text);
}
bool process_alive(DWORD pid)
{
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h)
        return GetLastError() == ERROR_ACCESS_DENIED;
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
}
/* Per-process scratch folder; folders of RUT processes that ended without cleanup are removed on first use. */
fs::path scratch_dir(Ui &u)
{
    if (u.scratch.empty())
    {
        const auto base = fs::temp_directory_path() / "rut-rearmory";
        u.scratch = base / std::to_string(GetCurrentProcessId());
        std::error_code ec;
        for (fs::directory_iterator i(base, ec), e; !ec && i != e; i.increment(ec))
        {
            const auto n = i->path().filename().wstring();
            if (n.empty() || n.find_first_not_of(L"0123456789") != std::wstring::npos)
                continue;
            const DWORD pid = DWORD(std::wcstoul(n.c_str(), nullptr, 10));
            if (pid != GetCurrentProcessId() && !process_alive(pid))
            {
                std::error_code rm;
                fs::remove_all(i->path(), rm);
            }
        }
    }
    fs::create_directories(u.scratch);
    return u.scratch;
}
fs::path fresh(Ui &u, const std::string &stem, const std::string &ext = {})
{
    fs::path p;
    do
        p = scratch_dir(u) / (stem + "-" + std::to_string(++u.scratchN) + ext);
    while (path_exists(p));
    return p;
}

// ---------------------------------------------------------------- document lookups
const V *rows(const V &o, const char *k)
{
    return arr(member(o, k));
}
const V *effective_row(const Ui &u, const std::string &key)
{
    if (!u.hasDoc)
        return nullptr;
    const auto want = lower(key);
    if (auto *e = rows(u.doc, "effective"))
        for (auto &r : e->GetArray())
            if (lower(text_of(member(r, "key"))) == want)
                return &r;
    return nullptr;
}
/* The document's root block name (the first segment of its entry paths). */
std::string root_block(const Ui &u)
{
    if (auto *e = u.hasDoc ? rows(u.doc, "entries") : nullptr)
        for (auto &r : e->GetArray())
        {
            const auto id = text_of(member(r, "id"));
            if (!id.empty())
                return id.substr(0, id.find('/'));
        }
    return {};
}
std::string key_path(const Ui &u, const std::string &key)
{
    if (auto *r = effective_row(u, key))
        if (auto id = text_of(member(*r, "id")); !id.empty())
            return id;
    return root_block(u) + "/" + key;
}
std::string block_path(const Ui &u, const std::string &key)
{
    const auto want = lower(key);
    if (auto *e = u.hasDoc ? rows(u.doc, "entries") : nullptr)
        for (auto &r : e->GetArray())
            if (lower(text_of(member(r, "key"))) == want && !member(r, "value"))
                return text_of(member(r, "id"));
    return {};
}
std::string mods_path(const Ui &u)
{
    const auto k = text_of(cf(u, "mod_block_key"));
    auto p = block_path(u, k);
    return p.empty() ? root_block(u) + "/" + k : p;
}
std::string mod_path(const Ui &u, const std::string &mod)
{
    auto p = block_path(u, mod);
    return p.empty() ? mods_path(u) + "/" + mod : p;
}
std::string mod_label(const Ui &u, const std::string &mod)
{
    if (auto *m = u.hasStats ? rows(u.stats, "mods") : nullptr)
        for (auto &r : m->GetArray())
            if (text_of(member(r, "name")) == mod)
                return text_of(member(r, "label"));
    return {};
}
const V *mod_row(const Ui &u, const std::string &mod)
{
    if (auto *m = u.hasDoc ? rows(u.doc, "mods") : nullptr)
        for (auto &r : m->GetArray())
            if (text_of(member(r, "name")) == mod)
                return &r;
    return nullptr;
}

// ---------------------------------------------------------------- worker
void add_path(std::vector<std::string> &a, const char *flag, const fs::path &p)
{
    if (path_exists(p))
    {
        a.push_back(flag);
        a.push_back(path_text(p, false));
    }
}
const V *open_row(const Ui &u);
/* Folders whose language text names the open weapon: the one it was found in, then the game. The worker finds the text
   there by content, loose or inside packages. */
void add_localization(std::vector<std::string> &a, const Ui &u, const State &s)
{
    std::string found;
    if (auto *x = open_row(u))
        found = text_of(member(*x, "root"));
    const auto game = game_root_text(s);
    if (!found.empty())
        add_path(a, "--localization", path_utf8(found));
    if (!game.empty() && game != found)
        add_path(a, "--localization", path_utf8(game));
}
void add_apply(std::vector<std::string> &a, const Ui &u)
{
    for (auto &m : u.applied)
    {
        a.push_back("--apply");
        a.push_back(m);
    }
}
std::string result(const Run &r, J &d)
{
    if (!r.error.empty())
        return r.error;
    const auto at = r.out.rfind("\n{");
    const std::string tail = at == std::string::npos ? r.out : r.out.substr(at + 1);
    if (!parse_object(d, tail) && !parse_object(d, r.out))
        return "the worker returned no JSON (exit " + std::to_string(r.code) + ")";
    if (text_of(member(d, "status")) == "error")
    {
        auto e = text_of(member(d, "error"));
        return e.empty() ? std::string("failed") : e;
    }
    if (auto *o = member(d, "ok"); o && o->IsBool() && !o->GetBool())
        return "blocked";
    return {};
}
/* Every asset name in RUT's asset locator index (the game packages ReSearch indexed), written once per locator
   version as a plain name list beside the other RUT caches. Worker threads only: the first call waits for the index. */
fs::path locator_names()
{
    static std::mutex m;
    std::lock_guard g(m);
    const auto locator = skit::scene_locator();
    std::error_code at;
    const auto index = rsr::installed_asset_index_file();
    const auto stamp = path_text(index, false) + std::to_string(fs::last_write_time(index, at).time_since_epoch().count()) +
                       ":" + std::to_string(fs::file_size(index, at));
    const auto dir = rsr::workspace_root() / "cache" / "rearmory";
    const auto file = dir / ("asset-names-" + std::to_string(std::hash<std::string>{}(stamp)) + ".txt");
    std::error_code ec;
    if (fs::is_regular_file(file, ec))
        return file;
    const std::array<std::string_view, 1> any{std::string_view{}};
    const auto names = locator->names_ending(any);
    fs::create_directories(dir, ec);
    for (auto &old : fs::directory_iterator(dir, ec))
        if (old.path().filename().string().rfind("asset-names-", 0) == 0)
            fs::remove(old.path(), ec);
    const auto part = fs::path(file).concat(".part");
    {
        std::ofstream out(part, std::ios::binary);
        for (const auto &n : names)
            out << n << '\n';
        if (!out)
            return {};
    }
    fs::rename(part, file, ec);
    return ec ? fs::path{} : file;
}
/* prepare runs on the worker before the command (slow inputs such as the asset name list stay off the UI thread). */
void start(Ui &u, State &s, Kind k, const std::string &label, std::vector<std::string> args,
           const std::string &extra = {}, std::function<void(std::vector<std::string> &)> prepare = {})
{
    Job j;
    j.kind = k;
    j.label = label;
    j.extra = extra;
    j.seq = ++u.seq[k];
    j.started = ImGui::GetTime();
    j.f = std::async(std::launch::async, [python = s.python, args = std::move(args), prepare = std::move(prepare)]() mutable {
        if (prepare)
            prepare(args);
        return run(python, args);
    });
    u.jobs.push_back(std::move(j));
    note_log(u, label + " started");
}
bool running(const Ui &u, Kind k)
{
    return std::any_of(u.jobs.begin(), u.jobs.end(), [k](const Job &j) { return j.kind == k; });
}
/* The oldest running job of kind k, or null. */
const Job *job_of(const Ui &u, Kind k)
{
    for (const auto &j : u.jobs)
        if (j.kind == k)
            return &j;
    return nullptr;
}
bool installing(const Ui &u)
{
    return running(u, Kind::InstallExport) || running(u, Kind::InstallDry) || running(u, Kind::InstallDryReplace) ||
           running(u, Kind::Install);
}
/* Folders searched for existing weapon files: the game folder, then the folders stored under the view json
   `sources_setting` (one per line). */
std::vector<std::string> source_folders(const Ui &u, const State &s)
{
    std::vector<std::string> out;
    if (auto g = game_root_text(s); !g.empty())
        out.push_back(g);
    if (auto key = text_of(cf(u, "sources_setting")); !key.empty())
        if (auto it = s.deps.find(key); it != s.deps.end())
        {
            std::string line;
            for (std::istringstream in(it->second); std::getline(in, line);)
                if (!line.empty() && std::find(out.begin(), out.end(), line) == out.end())
                    out.push_back(line);
        }
    return out;
}
void set_source_folders(Ui &u, State &s, const std::vector<std::string> &folders)
{
    const auto key = text_of(cf(u, "sources_setting"));
    if (key.empty())
        return;
    std::string v;
    for (auto &f : folders)
        if (f != game_root_text(s))
            v += f + "\n";
    s.deps[key] = v;
    settings(s);
}
/* A line list stored in the settings key the view json names under `key` (one path per line). */
std::vector<std::string> setting_lines(const Ui &u, const State &s, const char *key)
{
    std::vector<std::string> out;
    if (auto k = text_of(cf(u, key)); !k.empty())
        if (auto it = s.deps.find(k); it != s.deps.end())
        {
            std::string line;
            for (std::istringstream in(it->second); std::getline(in, line);)
                if (!line.empty() && std::find(out.begin(), out.end(), line) == out.end())
                    out.push_back(line);
        }
    return out;
}
void set_setting_lines(const Ui &u, State &s, const char *key, const std::vector<std::string> &lines)
{
    const auto k = text_of(cf(u, key));
    if (k.empty())
        return;
    std::string v;
    for (auto &l : lines)
        v += l + "\n";
    s.deps[k] = v;
    settings(s);
}
void open_project(Ui &u, State &s, const std::string &project);
std::string weapon_title(const V &x);
void take_table(Ui &u, J &d);
/* Shows a workspace result; the first weapon opens when nothing is open yet. */
void take_workspace(Ui &u, State &s, J &d, const fs::path &from)
{
    u.ws.Swap(d);
    u.hasWs = true;
    u.wsShown = from;
    auto *w = rows(u.ws, "weapons");
    /* --ui-capture with RUT_CAPTURE_SELECT: the first row matching it, as soon as a snapshot lists it */
    if (w && !u.captureSelect.empty() && !u.captureSelected)
        for (unsigned i = 0; i < w->Size(); ++i)
        {
            const auto &x = (*w)[i];
            const auto project = text_of(member(x, "project"));
            if (lower(text_of(member(x, "weapon")) + "\n" + project + "\n" + weapon_title(x)).find(u.captureSelect) ==
                std::string::npos)
                continue;
            u.captureSelected = true;
            open_project(u, s, project);
            return;
        }
    if (u.project.empty())
        if (w && !w->Empty())
            open_project(u, s, text_of(member((*w)[0], "project")));
}
/* The scan's snapshot when it changed since the last look: on refresh the last result for the same arguments, while
   the scan runs the rows found so far. A partial snapshot never replaces a longer list from the same snapshot file. */
void load_snapshot(Ui &u, State &s)
{
    std::error_code ec;
    const auto t = fs::last_write_time(u.wsSnapshot, ec);
    if (u.wsSnapshot.empty() || ec || t == u.wsSnapTime)
        return;
    /* the scan may be replacing the file at this moment: the next poll reads it */
    std::string body;
    J d;
    if (!try_read(u.wsSnapshot, body) || !parse_object(d, body) || !rows(d, "weapons"))
        return;
    u.wsSnapTime = t;
    if (u.hasWs && u.wsShown == u.wsSnapshot && text_of(member(d, "status")) != "complete")
        if (auto *shown = rows(u.ws, "weapons"); shown && shown->Size() >= rows(d, "weapons")->Size())
            return;
    take_workspace(u, s, d, u.wsSnapshot);
}
/* Phase and count of the running workspace scan, from its progress file. */
void read_scan_progress(Ui &u)
{
    std::error_code ec;
    const auto t = fs::last_write_time(u.wsProgress, ec);
    if (u.wsProgress.empty() || ec || t == u.wsProgTime)
        return;
    std::string body;
    J p;
    if (!try_read(u.wsProgress, body) || !parse_object(p, body))
        return;
    u.wsProgTime = t;
    u.wsPhase = text_of(member(p, "phase"));
    auto number = [&](const char *k) {
        const V *v = member(p, k);
        return v && v->IsNumber() ? v->GetDouble() : 0.0;
    };
    u.wsDone = number("done");
    u.wsTotal = number("total");
}
/* "Checking files 1200 / 213248"; empty before the scan's first update. */
std::string scan_text(const Ui &u)
{
    if (u.wsPhase.empty())
        return {};
    std::string t = u.wsPhase;
    if (u.wsTotal > 0)
        t += " " + std::to_string((long long)u.wsDone) + " / " + std::to_string((long long)u.wsTotal);
    else if (u.wsDone > 0)
        t += " " + std::to_string((long long)u.wsDone);
    return t;
}
void refresh_workspace(Ui &u, State &s)
{
    if (u.folder.empty())
        return;
    std::vector<std::string> a{"rearmory", "workspace", u.folder};
    if (const auto game = game_root_text(s); !game.empty())
        add_path(a, "--localization", path_utf8(game));
    /* existing weapon files are found in the game folder and every source folder the user added */
    for (const auto &src : source_folders(u, s))
        add_path(a, "--source", path_utf8(src));
    /* installed games found automatically that the user removed from Sources */
    for (const auto &x : setting_lines(u, s, "excluded_sources_setting"))
    {
        a.push_back("--exclude");
        a.push_back(x);
    }
    /* The scan keeps a snapshot and a progress file per argument set: the last result shows at once, rows found by
       the new scan stream in (poll), and the splash names the phase and count. */
    std::string key;
    for (const auto &x : a)
        key += x + '\n';
    const auto dir = rsr::workspace_root() / "cache" / "rearmory";
    const auto stem = "workspace-" + std::to_string(std::hash<std::string>{}(key));
    u.wsSnapshot = dir / (stem + ".json");
    u.wsProgress = dir / (stem + ".progress.json");
    u.wsSnapTime = u.wsProgTime = {};
    u.wsPhase.clear();
    u.wsDone = u.wsTotal = 0;
    std::error_code ec;
    fs::create_directories(dir, ec);
    fs::remove(u.wsProgress, ec);
    load_snapshot(u, s);
    for (const auto &[flag, file] : {std::pair{"--progress", u.wsProgress}, std::pair{"--snapshot", u.wsSnapshot}})
    {
        a.push_back(flag);
        a.push_back(path_text(file, false));
    }
    start(u, s, Kind::Workspace, "Workspace", std::move(a));
}
void refresh(Ui &u, State &s, bool validate = false)
{
    if (u.project.empty())
        return;
    const auto weapons = game_path(s, target_text(u, "weapons"));
    const auto engine = game_path(s, target_text(u, "engine"));
    std::vector<std::string> a{"rearmory", "load", u.project};
    add_path(a, "--folder", weapons);
    add_path(a, "--engine", engine);
    add_apply(a, u);
    add_localization(a, u, s);
    start(u, s, Kind::Load, "Load", std::move(a));
    std::vector<std::string> b{"rearmory", "stats", u.project};
    add_path(b, "--folder", weapons);
    add_apply(b, u);
    add_path(b, "--corpus", weapons);
    add_localization(b, u, s);
    if (auto p = text_of(cf(u, "profile")); !p.empty())
        add_path(b, "--profile", root() / path_utf8(p));
    start(u, s, Kind::Stats, "Stats", std::move(b));
    if (validate || u.hasValid)
    {
        std::vector<std::string> c{"rearmory", "validate", u.project};
        add_path(c, "--folder", weapons);
        if (auto g = game_root_text(s); !g.empty())
        {
            c.push_back("--root");
            c.push_back(g);
        }
        add_path(c, "--corpus", weapons);
        add_path(c, "--engine", engine);
        /* packaged game assets count as present: the locator's names are the validator's asset index */
        start(u, s, Kind::Validate, "Validate", std::move(c), {}, [](std::vector<std::string> &a) {
            if (const auto names = locator_names(); !names.empty())
                add_path(a, "--index", names);
        });
    }
}
void open_project(Ui &u, State &s, const std::string &project)
{
    if (project != u.project)
    {
        u.applied.clear();
        u.selMod.clear();
        u.selKey.clear();
        u.hasDoc = u.hasStats = u.hasValid = u.hasInstall = u.hasReplace = false;
        u.override_.clear();
        u.hasTable = false;
        u.tableRecord.clear();
        u.tableRow.clear();
    }
    u.tableStale = true;
    u.project = project;
    refresh(u, s);
}
void set_workspace(Ui &u, State &s, const std::string &folder)
{
    u.folder = folder;
    if (auto key = text_of(cf(u, "workspace_setting")); !key.empty())
    {
        s.deps[key] = folder;
        settings(s);
    }
    refresh_workspace(u, s);
}
/* One edit operation through `rearmory edit --ops FILE` (the JSON goes through a file, never a command line). */
void edit(Ui &u, State &s, const char *op, const std::string &path, const std::string *value)
{
    if (u.project.empty())
        return;
    rapidjson::StringBuffer b;
    rapidjson::Writer<rapidjson::StringBuffer> w(b);
    w.StartArray();
    w.StartObject();
    w.Key("op");
    w.String(op);
    w.Key("path");
    w.String(path.c_str(), rapidjson::SizeType(path.size()));
    if (value)
    {
        w.Key("value");
        w.String(value->c_str(), rapidjson::SizeType(value->size()));
    }
    w.EndObject();
    w.EndArray();
    const auto file = fresh(u, "edit", ".json");
    write(file, b.GetString());
    start(u, s, Kind::Edit, "Edit " + path,
          {"rearmory", "edit", u.project, "--in-place", "--ops", path_text(file, false)});
}
void set_key(Ui &u, State &s, const std::string &key, const std::string &value)
{
    u.list.hold(key); // the new value may no longer match the filter; the row stays where it was edited
    edit(u, s, "set", key_path(u, key), &value);
}
void save_text(Ui &u, State &s)
{
    if (u.project.empty() || !u.textDirty)
        return;
    const auto file = fresh(u, "text", ".txt");
    write(file, u.text);
    start(u, s, Kind::Edit, "Save weapon file",
          {"rearmory", "write-text", u.project, "--text-file", path_text(file, false), "--in-place"});
}
std::vector<std::string> install_args(const Ui &u, const State &s)
{
    std::vector<std::string> a{"redeploy", "install", "--source", u.installDir};
    if (auto g = game_root_text(s); !g.empty())
    {
        a.push_back("--game");
        a.push_back(g);
    }
    return a;
}
void start_install(Ui &u, State &s)
{
    if (u.project.empty() || installing(u))
        return;
    u.hasInstall = u.hasReplace = u.installConfirm = false;
    const auto dir = path_text(fresh(u, "install"), false);
    start(u, s, Kind::InstallExport, "Install to game", {"rearmory", "export", u.project, "--output", dir}, dir);
}
bool flag(const V &d, const char *k)
{
    auto *o = member(d, k);
    return o && o->IsBool() && o->GetBool();
}
bool blocking(const V &d)
{
    if (auto *c = rows(d, "collisions"))
        for (auto &x : c->GetArray())
            if (flag(x, "blocking"))
                return true;
    return false;
}

void finish(Ui &u, State &s, Job &j, J &d)
{
    const bool stale = j.seq != u.seq[j.kind];
    switch (j.kind)
    {
    case Kind::Workspace:
        if (stale)
            break;
        {
            /* the snapshot now holds this same result */
            std::error_code ec;
            if (const auto t = fs::last_write_time(u.wsSnapshot, ec); !ec)
                u.wsSnapTime = t;
        }
        take_workspace(u, s, d, u.wsSnapshot);
        break;
    case Kind::Load: {
        if (stale)
            break;
        u.doc.Swap(d);
        u.hasDoc = true;
        u.text = text_of(member(u.doc, "text"));
        u.textDirty = false;
        u.edits.clear();
        std::vector<std::string> keep;
        for (auto &m : u.applied)
            if (mod_row(u, m))
                keep.push_back(m);
        u.applied = std::move(keep);
        if (!mod_row(u, u.selMod))
        {
            u.selMod.clear();
            if (auto *m = rows(u.doc, "mods"); m && !m->Empty())
                u.selMod = text_of(member((*m)[0], "name"));
        }
        break;
    }
    case Kind::Stats:
        if (!stale)
        {
            u.stats.Swap(d);
            u.hasStats = true;
        }
        break;
    case Kind::Validate:
        if (!stale)
        {
            u.valid.Swap(d);
            u.hasValid = true;
        }
        break;
    case Kind::Table:
        if (!stale)
            take_table(u, d);
        break;
    case Kind::TableEdit:
        if (const auto record = text_of(member(d, "selected")); !record.empty() || !u.tableByFile)
            u.tableRecord = record.empty() ? u.tableRecord : record;
        else
            u.tableRecord.clear();
        u.tableStale = true;
        refresh(u, s); // the weapon's own checks use the tables
        break;
    case Kind::Edit:
        u.tableStale = true;
        refresh(u, s);
        refresh_workspace(u, s);
        RSR_TUT_EVENT("rearmory.edited");
        break;
    case Kind::Create:
        refresh_workspace(u, s);
        open_project(u, s, text_of(member(d, "project")));
        RSR_TUT_EVENT("rearmory.created");
        break;
    case Kind::Export:
        u.noticeOk = "Exported to " + j.extra;
        RSR_TUT_EVENT("rearmory.exported");
        break;
    case Kind::InstallExport: {
        u.installDir = j.extra;
        auto a = install_args(u, s);
        a.push_back("--dry-run");
        start(u, s, Kind::InstallDry, "Install preview", std::move(a));
        break;
    }
    case Kind::InstallDry:
        u.install.Swap(d);
        u.hasInstall = true;
        u.hasReplace = false;
        /* Blocked: a second dry run shows whether replacing the installed copy would clear it. */
        if (!flag(u.install, "ok") && blocking(u.install))
        {
            auto a = install_args(u, s);
            a.push_back("--replace");
            a.push_back("--dry-run");
            start(u, s, Kind::InstallDryReplace, "Install preview with replace", std::move(a));
        }
        break;
    case Kind::InstallDryReplace:
        u.installReplace.Swap(d);
        u.hasReplace = true;
        break;
    case Kind::Install:
        if (flag(d, "ok"))
        {
            u.hasInstall = u.hasReplace = u.installConfirm = false;
            u.noticeOk = "Installed to the game";
        }
        else
        {
            u.install.Swap(d);
            u.hasInstall = true;
            u.hasReplace = u.installConfirm = false;
        }
        break;
    }
}
void poll(Ui &u, State &s)
{
    /* collect first: finishing a job can start new ones */
    std::vector<Job> done;
    for (auto it = u.jobs.begin(); it != u.jobs.end();)
        if (ready(it->f))
        {
            done.push_back(std::move(*it));
            it = u.jobs.erase(it);
        }
        else
            ++it;
    for (auto &j : done)
    {
        J d;
        const Run r = j.f.get();
        const auto err = result(r, d);
        /* ok false (install collisions, validation errors) is a result shown in its panel, not a job failure */
        if (err.empty() || (d.IsObject() && member(d, "ok")))
        {
            note_log(u, j.label + " finished");
            finish(u, s, j, d);
            continue;
        }
        if (j.seq == u.seq[j.kind])
            u.notice = j.label + ": " + err;
        note_log(u, j.label + " failed: " + err);
    }
    if (job_of(u, Kind::Workspace))
    {
        load_snapshot(u, s);
        read_scan_progress(u);
    }
    /* Futures of superseded loads finish in the background; dropping them early would block the UI thread. */
    auto sweep = [](auto &v) { v.erase(std::remove_if(v.begin(), v.end(), [](auto &f) { return ready(f); }), v.end()); };
    sweep(u.oldModels);
    sweep(u.oldPoses);
    sweep(u.oldArms);
    sweep(u.oldAnims);
    sweep(u.oldClips);
}

// ---------------------------------------------------------------- drawing helpers
using plate::Face;
using plate::Type;
ImU32 hex_colour(const std::string &h, ImU32 none)
{
    if (h.size() != 6 && h.size() != 8)
        return none;
    const unsigned v = unsigned(std::strtoul(h.c_str(), nullptr, 16));
    return h.size() == 8 ? plate::rgb(v >> 8, int(v & 0xff)) : plate::rgb(v);
}
/* Text style from the view file ("type": face and CSS px); a style the file omits is the current font. */
Type T(const Ui &u, const char *k)
{
    const V *all = obj(cf(u, "type"));
    const V *x = all ? obj(member(*all, k)) : nullptr;
    const double px = num(x ? member(*x, "px") : nullptr, 0);
    if (!(px > 0))
        return {ImGui::GetFont(), ImGui::GetFontSize()};
    const auto f = text_of(member(*x, "face"));
    return plate::type(f == "semi"      ? Face::Semi
                       : f == "mono"    ? Face::Mono
                       : f == "saira"   ? Face::Saira
                       : f == "stencil" ? Face::Stencil
                                        : Face::Body,
                       float(px));
}
struct FontScope
{
    explicit FontScope(const Type &t) { ImGui::PushFont(t.font, t.size); }
    ~FontScope() { ImGui::PopFont(); }
    FontScope(const FontScope &) = delete;
    FontScope &operator=(const FontScope &) = delete;
};
/* A gradient of the view file ("gradients": CSS angle and stops) over a convex shape. */
void paint(const Ui &u, const char *k, const plate::Points &shape, ImVec2 a, ImVec2 b)
{
    const V *all = obj(cf(u, "gradients"));
    const V *g = all ? obj(member(*all, k)) : nullptr;
    std::vector<plate::Stop> stops;
    if (auto *s = g ? rows(*g, "stops") : nullptr)
        for (auto &x : s->GetArray())
            if (x.IsArray() && x.Size() == 2)
                stops.push_back({float(num(&x[0])), unsigned(std::strtoul(text_of(&x[1]).c_str(), nullptr, 16))});
    if (stops.size() > 1)
        plate::gradient(shape, a, b, float(num(member(*g, "angle"))), stops);
    else
        plate::fill(shape, C(u, "bone"));
}
void rect(ImVec2 a, ImVec2 b, ImU32 c, float r = 0)
{
    ImGui::GetWindowDrawList()->AddRectFilled(a, b, c, r);
}
void hline(float x0, float x1, float y, ImU32 c)
{
    ImGui::GetWindowDrawList()->AddLine({x0, y - .5f}, {x1, y - .5f}, c);
}
void vline(float x, float y0, float y1, ImU32 c)
{
    ImGui::GetWindowDrawList()->AddLine({x - .5f, y0}, {x - .5f, y1}, c);
}
void tip(const std::string &text)
{
    if (!text.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", text.c_str());
}
/* Part of a label that shows: what stands before the ID suffix. */
std::string visible(const std::string &label)
{
    return label.substr(0, label.find("##"));
}
/* Keyboard focus ring drawn inside a painted row; rows fill their window's width, where ImGui's own ring is clipped. */
void focus_frame(ImVec2 a, ImVec2 b)
{
    if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible)
        ImGui::GetWindowDrawList()->AddRect({a.x + 1, a.y + 1}, {b.x - 1, b.y - 1}, ImGui::GetColorU32(ImGuiCol_NavCursor), 0,
                                            0, 2 * sc());
}
/* Painted item at a screen rectangle, reachable with the keyboard. */
bool hit_area(const char *id, ImVec2 a, ImVec2 b, bool enabled = true)
{
    ImGui::SetCursorScreenPos(a);
    ImGui::BeginDisabled(!enabled);
    const bool hit = ImGui::InvisibleButton(id, {std::max(1.f, b.x - a.x), std::max(1.f, b.y - a.y)},
                                            ImGuiButtonFlags_EnableNav);
    ImGui::EndDisabled();
    return hit && enabled;
}
/* One line of text as a layout item of the given height. */
void line_text(const Ui &u, const char *style, ImU32 c, const std::string &s, float line)
{
    const auto t = T(u, style);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    plate::text(t, p, line, c, s);
    ImGui::Dummy({plate::width(t, s), line});
}
/* Text wrapped to w at a screen point; returns its height. */
float flow(const Type &t, ImVec2 p, float w, float line, ImU32 c, const std::string &s, bool name = false)
{
    const auto lines = plate::wrap(t, s, std::max(1.f, w), name);
    for (size_t i = 0; i < lines.size(); ++i)
        plate::text(t, {p.x, p.y + line * float(i)}, line, c, lines[i]);
    return line * float(lines.size());
}
/* Busy display for a running job, centred in a w x h area at the cursor: the brand HUD progress ring (animated),
   what is running and the time since it started. The ring is 1/4 of the area's shorter side. */
void busy_panel(const Ui &u, const Job &j, const std::string &label, float w, float h)
{
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float ring = std::min(w, h) * .25f;
    const int secs = int(std::max(0.0, ImGui::GetTime() - j.started));
    const std::string elapsed =
        secs >= 60 ? std::to_string(secs / 60) + " min " + std::to_string(secs % 60) + " s" : std::to_string(secs) + " s";
    /* the workspace scan names its phase and count, and the ring fills when the phase has a total */
    const bool scan = j.kind == Kind::Workspace;
    const std::string detail = scan ? scan_text(u) : std::string();
    const float fraction = scan && u.wsTotal > 0 ? float(std::clamp(u.wsDone / u.wsTotal, 0.0, 1.0)) : -1.f;
    const auto name = T(u, "button_strong"), compact = T(u, "small"), mono = T(u, "mono_small");
    const auto names = plate::wrap(name, label, w), details = plate::wrap(compact, detail, w);
    const float gap = name.size * .5f, block = ring + gap + name.size * float(names.size()) +
                                               compact.size * float(details.size()) + mono.size;
    float y = o.y + std::max(0.f, (h - block) * .5f);
    ui::draw_progress_ring(ImGui::GetWindowDrawList(), {o.x + w * .5f, y + ring * .5f}, ring, fraction, 1);
    y += ring + gap;
    auto centred = [&](const Type &t, ImU32 c, const std::string &s) {
        plate::text(t, {o.x + std::max(0.f, (w - plate::width(t, s)) * .5f), y}, t.size, c, s);
        y += t.size;
    };
    for (auto &s : names)
        centred(name, C(u, "strong"), s);
    for (auto &s : details)
        centred(compact, C(u, "text"), s);
    centred(mono, C(u, "text"), elapsed);
    /* painted only: claim the area as an item, so a caller that placed the cursor can end its window */
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy({w, h});
}
/* Painted button. `skin` names its colours in the view file (skin, skin_hover, skin_text); w stretches it. */
struct ButtonLook
{
    const char *skin = "plain";
    bool compact = false, chevron = false;
    float w = 0;
};
bool strong_skin(const ButtonLook &k)
{
    const std::string_view s = k.skin;
    return s == "primary" || s == "bone";
}
Type button_type(const Ui &u, const ButtonLook &k)
{
    return T(u, k.compact ? strong_skin(k) ? "button_small_strong" : "button_small" : strong_skin(k) ? "button_strong" : "button");
}
float button_w(const Ui &u, const std::string &label, const ButtonLook &k = {})
{
    return std::max(k.w, plate::width(button_type(u, k), visible(label)) +
                             2 * L(u, k.compact ? "button_small_pad" : "button_pad") +
                             (k.chevron ? L(u, "chevron_gap") + L(u, "chevron_w") : 0.f));
}
bool button(const Ui &u, const std::string &label, bool enabled = true, const ButtonLook &k = {})
{
    const auto t = button_type(u, k);
    const std::string text = visible(label), skin = k.skin;
    const float h = L(u, k.compact ? "button_small_h" : "button_h"), w = button_w(u, label, k);
    const ImVec2 p = ImGui::GetCursorScreenPos(), q{p.x + w, p.y + h};
    const bool hit = hit_area(label.c_str(), p, q, enabled);
    const float alpha = enabled ? 1.f : float(num(cf(u, "disabled_alpha"), 1));
    const ImU32 ink = ui::with_alpha(C(u, (skin + "_text").c_str()), alpha);
    rect(p, q, ui::with_alpha(C(u, (enabled && ImGui::IsItemHovered() ? skin + "_hover" : skin).c_str()), alpha),
         L(u, "radius"));
    const float mark = k.chevron ? L(u, "chevron_gap") + L(u, "chevron_w") : 0.f;
    plate::text(t, {p.x + (w - mark - plate::width(t, text)) * .5f, p.y}, h, ink, text);
    if (k.chevron)
    {
        const float cw = L(u, "chevron_w"), ch = L(u, "chevron_h"), x = q.x - L(u, k.compact ? "button_small_pad" : "button_pad") - cw,
                    y = p.y + (h - ch) * .5f;
        ImGui::GetWindowDrawList()->AddTriangleFilled({x, y}, {x + cw, y}, {x + cw * .5f, y + ch}, ink);
    }
    return hit;
}
/* Text that acts as a button. */
bool link(const Ui &u, const std::string &label, const char *style, float line)
{
    const auto t = T(u, style);
    const auto text = visible(label);
    const ImVec2 p = ImGui::GetCursorScreenPos(), q{p.x + plate::width(t, text), p.y + line};
    const bool hit = hit_area(label.c_str(), p, q);
    plate::text(t, p, line, C(u, "link"), text);
    if (ImGui::IsItemHovered())
        hline(p.x, q.x, p.y + (line + t.size) * .5f, C(u, "link"));
    return hit;
}
/* Page tab: red with white semibold text when on; an optional count badge after the label. */
bool tab(const Ui &u, const std::string &label, bool on, const std::string &badge = {}, ImU32 badgeFill = 0)
{
    const auto t = T(u, on ? "button_small_strong" : "button_small"), bt = T(u, "small_strong");
    const auto text = visible(label);
    const float h = L(u, "tab_h"), pad = L(u, "tab_pad"), tw = plate::width(t, text),
                bw = badge.empty() ? 0.f : plate::width(bt, badge) + 2 * L(u, "badge_pad"),
                w = 2 * pad + tw + (bw > 0 ? L(u, "badge_gap") + bw : 0.f);
    const ImVec2 p = ImGui::GetCursorScreenPos(), q{p.x + w, p.y + h};
    const bool hit = hit_area(label.c_str(), p, q);
    if (on || ImGui::IsItemHovered())
        rect(p, q, on ? C(u, "accent") : C(u, "plain"), L(u, "radius"));
    plate::text(t, {p.x + pad, p.y}, h, on ? C(u, "strong") : C(u, "off"), text);
    if (bw > 0)
    {
        const float bh = L(u, "badge_h"), x = p.x + pad + tw + L(u, "badge_gap"), y = p.y + (h - bh) * .5f;
        rect({x, y}, {x + bw, y + bh}, badgeFill, L(u, "field_radius"));
        plate::text(bt, {x + L(u, "badge_pad"), y}, bh, C(u, "on_warn"), badge);
    }
    return hit;
}
/* One part of a segmented control: bone with ink text when on. */
float segment_w(const Ui &u, const std::string &label)
{
    return std::max(plate::width(T(u, "small"), label), plate::width(T(u, "small_strong"), label)) + 2 * L(u, "segment_pad");
}
bool segment(const Ui &u, const std::string &label, bool on, bool enabled, bool first, bool last)
{
    const auto t = T(u, on ? "small_strong" : "small");
    const float w = segment_w(u, label), h = L(u, "button_small_h");
    const ImVec2 p = ImGui::GetCursorScreenPos(), q{p.x + w, p.y + h};
    const bool hit = hit_area(label.c_str(), p, q, enabled);
    const int corners = (first ? ImDrawFlags_RoundCornersLeft : 0) | (last ? ImDrawFlags_RoundCornersRight : 0);
    ImGui::GetWindowDrawList()->AddRectFilled(
        p, q, C(u, on && enabled ? "bone" : enabled && ImGui::IsItemHovered() ? "segment_hover" : "segment"), L(u, "radius"),
        corners ? corners : ImDrawFlags_RoundCornersNone);
    plate::text(t, {p.x + (w - plate::width(t, label)) * .5f, p.y}, h,
                C(u, !enabled ? "segment_off" : on ? "ink" : "segment_text"), label);
    focus_frame(p, q); /* its neighbours cover the outer ring */
    return hit;
}
float segments_w(const Ui &u, const std::vector<std::string> &labels)
{
    float w = 0;
    for (auto &l : labels)
        w += segment_w(u, l);
    return w;
}
int segments(const Ui &u, const char *id, const std::vector<std::string> &labels, int on,
             const std::vector<bool> &enabled = {}, const std::vector<std::string> &tips = {})
{
    int hit = -1;
    ImGui::PushID(id);
    for (size_t i = 0; i < labels.size(); ++i)
    {
        if (i)
            ImGui::SameLine(0, 0);
        ImGui::PushID(int(i));
        if (segment(u, labels[i], int(i) == on, enabled.size() <= i || enabled[i], i == 0, i + 1 == labels.size()))
            hit = int(i);
        RSR_TUT_CONTROL_N("rearmory.segment.", std::string(id) + "." + labels[i]);
        if (i < tips.size())
            tip(tips[i]);
        ImGui::PopID();
    }
    ImGui::PopID();
    return hit;
}
/* A heading strip across the current child; its compact buttons sit on the centre line. */
void head_begin(const Ui &u, const char *id, const char *height = "head_h", ImU32 fill = 0, const char *pad = "head_pad",
                const char *item = "button_small_h")
{
    const float h = L(u, height);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    if (fill)
        rect(p, {p.x + w, p.y + h}, fill);
    ImGui::BeginChild(id, {w, h}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    ImGui::SetCursorPos({L(u, pad), (h - L(u, item)) * .5f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {L(u, "head_gap"), 0});
}
void head_end()
{
    ImGui::PopStyleVar();
    ImGui::EndChild();
}
/* Place the next item so a group of `width` ends at the right padding of the current child, after the last item. */
void right_align(const Ui &u, float width, const char *pad = "head_pad")
{
    const float after = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SameLine(std::max(after, ImGui::GetWindowWidth() - L(u, pad) - width));
}
/* For controls after the last item of a head: when `width` more does not fit beside it, the head continues on a second
   strip of the same look. True when it did; the caller then lays its controls out from the left. */
bool head_wrap(const Ui &u, const char *id, float width, const char *height = "head_h", ImU32 fill = 0,
               const char *pad = "head_pad", const char *item = "button_small_h")
{
    const float after = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetStyle().ItemSpacing.x;
    if (after + width + L(u, pad) <= ImGui::GetWindowWidth())
        return false;
    head_end();
    head_begin(u, id, height, fill, pad, item);
    return true;
}
/* Single-line field: painted frame, white border while it is edited, optional mono tag right-aligned inside.
   `tail` keeps the end of a path in sight while it is not edited. */
struct FieldLook
{
    const char *type = "field", *height = "field_h", *fill = "field", *line = "field_line", *active = "field_active",
               *text = "strong", *hint = "faint";
    bool tail = false;
};
constexpr FieldLook kInput{"field_body", "button_small_h", "input", "input_line", "field_active", "text", "faint"},
    kInputMono{"field_mono", "button_small_h", "input", "input_line", "field_active", "text", "faint"},
    kPaper{"field_mono", "card_field_h", "paper", "paper_line", "paper_active", "ink", "ink_hint"},
    kPath{"field_mono", "ref_h", "field", "field_line", "field_active", "text", "faint", true};
bool field(const Ui &u, const char *id, std::string &buf, float w, const FieldLook &k = {}, const std::string &tag = {},
           bool error = false, const char *hint = nullptr)
{
    const auto t = T(u, k.type);
    const float h = L(u, k.height), pad = L(u, "field_pad"), radius = L(u, "field_radius");
    ImGui::PushFont(t.font, t.size);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, radius);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {pad, std::max(0.f, (h - ImGui::GetFontSize()) * .5f)});
    ImGui::PushStyleColor(ImGuiCol_FrameBg, C(u, k.fill));
    ImGui::PushStyleColor(ImGuiCol_Text, error ? C(u, "err") : C(u, k.text));
    ImGui::PushStyleColor(ImGuiCol_InputTextCursor, C(u, k.active));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, C(u, k.hint));
    ImGui::SetNextItemWidth(std::max(1.f, w));
    if (hint)
        ImGui::InputTextWithHint(id, hint, &buf);
    else
        ImGui::InputText(id, &buf);
    const bool committed = ImGui::IsItemDeactivatedAfterEdit(), active = ImGui::IsItemActive();
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(3);
    ImGui::PopFont();
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    const float valueW = plate::width(t, buf.empty() && hint ? std::string(hint) : buf), inner = mx.x - mn.x - 2 * pad;
    if (k.tail && !active && valueW > inner)
    {
        /* the shortest cut that leaves the end of the value whole */
        size_t lo = 0, hi = buf.size();
        while (lo < hi)
        {
            const size_t mid = (lo + hi) / 2;
            plate::width(t, "..." + buf.substr(mid)) <= inner ? hi = mid : lo = mid + 1;
        }
        while (lo < buf.size() && (static_cast<unsigned char>(buf[lo]) & 0xC0) == 0x80)
            ++lo;
        rect(mn, mx, C(u, k.fill), radius);
        plate::text(t, {mn.x + pad, mn.y}, mx.y - mn.y, error ? C(u, "err") : C(u, k.text), "..." + buf.substr(lo));
        tip(buf);
    }
    ImGui::GetWindowDrawList()->AddRect(mn, mx, active ? C(u, k.active) : error ? C(u, "err") : C(u, k.line), radius);
    /* The key tag sits right of the value only where both fit; otherwise the tag is the field's hover tip. */
    if (!tag.empty())
    {
        const auto compact = T(u, "mono_small");
        const float tagW = plate::width(compact, tag);
        const bool fits = tagW <= inner - valueW - L(u, "pair_gap");
        if (!active && fits)
            plate::text(compact, {mx.x - pad - tagW, mn.y}, mx.y - mn.y, C(u, "faint"), tag);
        if (!fits)
            tip(tag);
    }
    return committed;
}
bool entered()
{
    return ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
}
/* Escape closes the row that is open in the current panel. Keyboard navigation hands the same press to the parent
   window first, so the focus may already be on the page around the panel; a field being typed in keeps its Escape. */
bool escaped()
{
    if (!ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        return false;
    return ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) ||
           (!ImGui::GetIO().WantTextInput &&
            ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows | ImGuiFocusedFlags_NoPopupHierarchy));
}
/* The first field of a row that just opened takes the keyboard, once. */
void focus_opened(bool &pending)
{
    if (pending)
        ImGui::SetKeyboardFocusHere();
    pending = false;
}
/* Editable value bound to a document key: the buffer lives while it is edited and until the reload lands. */
void key_field(Ui &u, State &s, const std::string &id, const std::string &key, const std::string &value, float w,
               const std::string &tag, const FieldLook &look = {}, bool error = false)
{
    auto it = u.edits.find(id);
    std::string buf = it == u.edits.end() ? value : it->second;
    const bool committed = field(u, ("##" + id).c_str(), buf, w, look, tag, error);
    RSR_TUT_TARGET_N("rearmory.field.", key);
    if (committed)
    {
        u.edits[id] = buf;
        if (buf != value)
            set_key(u, s, key, buf);
    }
    else if (ImGui::IsItemActive())
        u.edits[id] = buf;
}
void checkbox_box(const Ui &u, ImVec2 p, bool on)
{
    auto *d = ImGui::GetWindowDrawList();
    const float k = L(u, "check");
    if (on)
    {
        d->AddRectFilled(p, {p.x + k, p.y + k}, C(u, "check_on"));
        d->PathLineTo({p.x + k * .25f, p.y + k * .5f});
        d->PathLineTo({p.x + k * .4375f, p.y + k * .6875f});
        d->PathLineTo({p.x + k * .75f, p.y + k * .3125f});
        d->PathStroke(C(u, "check_tick"), 0, 2 * sc());
    }
    else
        d->AddRect(p, {p.x + k, p.y + k}, C(u, "check_off"));
}
/* Value chip: gold for a mod that is ticked, grey for one that is not. */
float chip_w(const Ui &u, const std::string &s)
{
    return plate::width(T(u, "chip"), s) + 2 * L(u, "chip_pad");
}
void chip(const Ui &u, ImVec2 p, const std::string &s, bool on)
{
    const float h = L(u, "chip_h");
    const ImVec2 q{p.x + chip_w(u, s), p.y + h};
    if (on)
        paint(u, "chip", plate::plate_shape(p, q, 0), p, q);
    else
        rect(p, q, C(u, "chip_off"));
    plate::text(T(u, "chip"), {p.x + L(u, "chip_pad"), p.y}, h, C(u, on ? "chip_on" : "chip_off_text"), s);
}
bool popup_begin(const Ui &u, const char *id)
{
    ImGui::PushStyleColor(ImGuiCol_PopupBg, C(u, "popup"));
    ImGui::PushStyleColor(ImGuiCol_Border, C(u, "popup_line"));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {L(u, "popup_pad_x"), L(u, "popup_pad_y")});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {L(u, "bar_gap"), L(u, "sources_pad_y")});
    if (ImGui::BeginPopup(id))
        return true;
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    return false;
}
void popup_end()
{
    ImGui::EndPopup();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}
std::string level_text(const Ui &u, const std::string &level, const char *k)
{
    if (auto *f = obj(cf(u, "finding_levels")))
        if (auto *l = obj(member(*f, level.c_str())))
            return text_of(member(*l, k));
    return std::string_view(k) == "label" ? level : std::string();
}
/* Findings of the last validation per counted level, in the view file's order. */
struct LevelCount
{
    std::string text, tone;
    int n = 0;
};
std::vector<LevelCount> level_counts(const Ui &u)
{
    std::vector<LevelCount> out;
    auto *f = u.hasValid ? rows(u.valid, "findings") : nullptr;
    auto *levels = obj(cf(u, "finding_levels"));
    if (!f || !levels)
        return out;
    std::map<std::string, int> count;
    for (auto &x : f->GetArray())
        ++count[text_of(member(x, "level"))];
    for (auto &l : levels->GetObj())
        if (auto one = text_of(member(l.value, "one")); !one.empty())
        {
            const int n = count[std::string(l.name.GetString(), l.name.GetStringLength())];
            out.push_back({n == 1 ? one : text_of(member(l.value, "many")), text_of(member(l.value, "tone")), n});
        }
    return out;
}
/* Language text the last search could not read; those names show as weapon ids. */
const V *text_problems(const Ui &u)
{
    const auto *found = u.hasWs ? member(u.ws, "localization") : nullptr;
    return found ? rows(*found, "problems") : nullptr;
}
/* The weapon's name; its id when no language text has the name. */
std::string weapon_title(const V &x)
{
    for (const char *k : {"display_name", "weapon"})
        if (auto t = text_of(member(x, k)); !t.empty())
            return t;
    return path_text(path_utf8(text_of(member(x, "project"))).filename(), false);
}
/* The workspace row of the open weapon. */
const V *open_row(const Ui &u)
{
    if (auto *l = u.hasWs ? rows(u.ws, "weapons") : nullptr)
        for (auto &x : l->GetArray())
            if (text_of(member(x, "project")) == u.project)
                return &x;
    return nullptr;
}
/* Where a weapon came from: its source profile's label, else the folder, mod or package it was found in. */
std::string origin_text(const Ui &u, const V &x)
{
    const auto src = text_of(member(x, "source_profile"));
    auto *sources = obj(cf(u, "source_profiles"));
    std::string label = sources ? text_of(member(*sources, src.c_str())) : std::string();
    if (label.empty())
        label = src;
    if (label.empty())
        if (auto *o = obj(cf(u, "origin_labels")))
        {
            label = text_of(member(*o, text_of(member(x, "origin")).c_str()));
            if (auto at = label.find("{name}"); at != std::string::npos)
                label.replace(at, 6, text_of(member(x, "origin_name")));
        }
    return label;
}

// ---------------------------------------------------------------- viewport
std::string view_key(const Ui &u)
{
    auto *v = arr(cf(u, "views"));
    if (!v || v->Empty())
        return {};
    return text_of(member((*v)[std::min<unsigned>(unsigned(std::max(0, u.viewIdx)), v->Size() - 1)], "key"));
}
bool is_model(const Ui &u, const std::string &v);
const V *current_view(const Ui &u)
{
    auto *v = arr(cf(u, "views"));
    if (!v || v->Empty())
        return nullptr;
    return &(*v)[std::min<unsigned>(unsigned(std::max(0, u.viewIdx)), v->Size() - 1)];
}
/* A document row's value after the applied mods. */
std::string row_value(const V &r)
{
    auto m = vtext(member(r, "modded_value"));
    return m.empty() ? vtext(member(r, "value")) : m;
}
/* The shown model of the current view: {key, reference}. The view's own key (after #base and the applied mods) when
   the weapon sets it; otherwise another model the weapon references is promoted (any key whose value has a model
   extension, root and per-mode sections, mod blocks only through the applied values), other views' keys last. */
std::pair<std::string, std::string> view_model(const Ui &u)
{
    if (!u.override_.empty())
        return {{}, u.override_};
    const auto key = view_key(u);
    if (auto *r = effective_row(u, key))
        if (auto v = row_value(*r); !v.empty())
            return {key, v};
    auto *e = u.hasDoc ? rows(u.doc, "effective") : nullptr;
    if (!e)
        return {key, {}};
    const auto mods = lower(text_of(cf(u, "mod_block_key")));
    auto other_view = [&](const std::string &k) {
        if (auto *v = arr(cf(u, "views")))
            for (auto &x : v->GetArray())
                if (lower(text_of(member(x, "key"))) == lower(k))
                    return true;
        return false;
    };
    std::pair<std::string, std::string> later;
    for (auto &r : e->GetArray())
    {
        bool inMod = false;
        if (auto *p = arr(member(r, "path")))
            for (unsigned i = 1; i + 1 < p->Size(); ++i)
                inMod = inMod || (!mods.empty() && lower(text_of(&(*p)[i])) == mods);
        const auto k = text_of(member(r, "key"));
        const auto v = row_value(r);
        if (inMod || v.empty() || !is_model(u, v))
            continue;
        if (!other_view(k))
            return {k, v};
        if (later.second.empty())
            later = {k, v};
    }
    return later.second.empty() ? std::pair<std::string, std::string>{key, {}} : later;
}
std::string view_ref(const Ui &u)
{
    return view_model(u).second;
}
template <class F> void retire(F &f, std::vector<F> &old)
{
    if (f.valid())
        old.push_back(std::move(f));
}
void clear_model(Ui &u)
{
    retire(u.modelJob, u.oldModels);
    retire(u.poseJob, u.oldPoses);
    retire(u.armsJob, u.oldArms);
    u.armsLoaded = 0; /* the arms choice itself stays across weapons */
    u.armsModel.reset();
    u.armsClip.reset();
    if (u.scene)
        set_scene_companion_model(u.scene, {});
    retire(u.animJob, u.oldAnims);
    retire(u.clipJob, u.oldClips);
    u.model = {};
    u.anims = {};
    u.hasAnims = false;
    u.clip.reset();
    u.animButton = -1;
    u.animCursor.clear();
    u.bound = false;
    u.sceneError.clear();
    if (u.scene)
        clear_scene_view(u.scene);
}
/* Loads one model reference off the UI thread: a loose file in `project` or under the game folder (any source the
   reference names), else the indexed game packages by name, with the package closure its materials need. */
std::shared_future<ModelLoad> load_model(Ui &u, const State &s, const std::string &project, const std::string &ref)
{
    /* No default-clip pose here: thumbnails pose package models through ReSearch's request, and the viewport shows
       the model first and applies its pose when load_pose finishes. */
    fs::path file;
    for (const auto &base : {project, game_root_text(s)})
        if (!base.empty())
            if (auto p = path_utf8(base) / path_utf8(ref); path_exists(p) && fs::is_regular_file(p))
            {
                file = p;
                break;
            }
    auto base = s.ruiPackages ? s.ruiPackages : std::make_shared<const std::vector<Package>>();
    const auto key = !file.empty() ? path_text(file, false)
                                   : std::to_string(std::uintptr_t(s.ruiPackages.get())) + "\n" + skit::asset_key(ref);
    if (auto it = u.loads.find(key); it != u.loads.end())
        return it->second;
    return u.loads[key] = std::async(std::launch::async, [ref, file, base] {
        ModelLoad m;
        rsr::job_log::Job log("rearmory", "open " + ref);
        using clock = std::chrono::steady_clock;
        const auto t0 = clock::now();
        auto t1 = t0;
        const auto ms = [](clock::time_point a, clock::time_point b) {
            return long(std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count());
        };
        try
        {
            auto a = skit::load_actor_model(ref, file, base);
            t1 = clock::now();
            if (!a.model)
            {
                m.error = a.error.empty() ? ref + " was not found as a file or in the game packages" : a.error;
                log.fail(m.error);
                return m;
            }
            m.model = a.model;
            m.file = file.empty() ? ref : path_text(file, false);
            m.guid = a.guid;
            if (a.guid)
            {
                auto set = skit::package_closure(base, {a.guid});
                m.packs = set.packages;
                m.warning = set.error;
            }
        }
        catch (const std::exception &e)
        {
            m.error = ref + ": " + e.what();
            log.fail(e.what());
        }
        std::fprintf(stderr, "[rearmory] model %s: model %ld ms, closure %ld ms\n", ref.c_str(), ms(t0, t1),
                     ms(t1, clock::now()));
        return m;
    });
}
/* The model's reference pose from its default sequence (the first single-frame, else the first non-additive one). */
std::future<PoseLoad> load_pose(const ModelLoad &m)
{
    return std::async(std::launch::async, [packs = m.packs, guid = m.guid, model = m.model, ref = m.file] {
        const auto t0 = std::chrono::steady_clock::now();
        PoseLoad r;
        try
        {
            if (auto c = skit::load_default_clip(packs, guid, model); c.clip)
            {
                auto pose = skit::bind_reference_pose(*model, sample_animation(*c.clip, 0, false));
                if (pose.skinning.size() == model->bones.size())
                {
                    r.pose = std::move(pose.skinning);
                    r.clip = c.clip;
                }
            }
        }
        catch (const std::exception &)
        {
        }
        std::fprintf(stderr, "[rearmory] pose %s: %ld ms\n", ref.c_str(),
                     long(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
                              .count()));
        return r;
    });
}
/* ReSearch's model thumbnail (material_preview_thumb): LOD 0 with every submesh's own game material through the
   native game-shader path, ReSearch's sun, sky, shadow, bloom and framing. A model from the game packages goes in as
   its package asset (ReSearch's request, reference pose included); a loose file as the parsed model with its
   package closure for the materials. Models load one start per frame off the UI thread; null with the plain reason
   while none is ready. */
MaterialPreviewRequest thumb_request(const ModelLoad &m)
{
    MaterialPreviewRequest r;
    r.package_set = m.packs;
    if (m.packs && m.guid)
        for (const auto &p : *m.packs)
            for (const auto &a : p.assets)
                if (a.guid == m.guid && a.type == "mdl_")
                {
                    r.model_package = &p;
                    r.model_asset = &a;
                    return r;
                }
    r.model = m.model;
    return r;
}
enum class ThumbState
{
    Ready,
    Busy,
    NoMesh, /* loaded, but only bones and animations: nothing of its own to draw */
    Failed
};
/* On the wall a gun hangs in profile without a backdrop: the shared thumbnail camera turned back from its
   three-quarter angle to face the long side. */
constexpr int kWallOrbit = -int(thumbnail_view::kThreeQuarterDegrees);
/* Height over width of a model as that camera sees it. */
float wall_aspect(const ModelPreview &m)
{
    /* only what the thumbnail draws counts: the most detailed LOD with the default bodies */
    std::vector<bool> drawn(m.vertices.size(), m.submeshes.empty());
    auto lod = std::numeric_limits<std::uint32_t>::max();
    for (const auto &mesh : m.submeshes)
        lod = std::min(lod, mesh.lod);
    for (const auto &mesh : m.submeshes)
        if (mesh.lod == lod && !mesh.bodymodel)
            for (size_t i = mesh.first_index; i < std::min(m.indices.size(), size_t(mesh.first_index) + mesh.index_count); ++i)
                if (m.indices[i] < drawn.size())
                    drawn[m.indices[i]] = true;
    thumbnail_view::Footprint f;
    for (size_t i = 0; i < m.vertices.size(); ++i)
        if (drawn[i])
            f.add(m.vertices[i].position[0], m.vertices[i].position[1]);
    const auto b = thumbnail_view::basis(thumbnail_view::eye_azimuth(f) + kWallOrbit * std::numbers::pi / 180);
    double lo[2] = {INFINITY, INFINITY}, hi[2] = {-INFINITY, -INFINITY};
    for (size_t n = 0; n < m.vertices.size(); ++n)
    {
        if (!drawn[n])
            continue;
        const auto &v = m.vertices[n];
        const thumbnail_view::Vec p{v.position[0], v.position[1], v.position[2]};
        const double at[2] = {thumbnail_view::dot(p, b.right), thumbnail_view::dot(p, b.up)};
        for (int i = 0; i < 2; ++i)
        {
            lo[i] = std::min(lo[i], at[i]);
            hi[i] = std::max(hi[i], at[i]);
        }
    }
    return hi[0] > lo[0] && hi[1] > lo[1] ? float((hi[1] - lo[1]) / (hi[0] - lo[0])) : 1.f;
}
/* The side a square picture is drawn at so that a model of this aspect (height over width) fills the box. */
float picture_side(ImVec2 box, float aspect)
{
    return std::min(box.x / std::min(1.f, 1 / aspect), box.y / std::min(1.f, aspect));
}
/* The render of one request at the size its box shows it; Busy while the shared renderer works on it. */
ImTextureID request_thumb(Ui &u, MaterialPreviewRequest req, const std::string &ref, std::string &why, ThumbState &state,
                          bool wall, ImVec2 box, float aspect)
{
    const float scale = std::max(1.f, ImGui::GetIO().DisplayFramebufferScale.x);
    const auto size = unsigned(std::ceil(std::max(1.f, picture_side(box, wall ? aspect : 1.f)) * scale));
    req.transparent = wall;
    req.orbit = wall ? kWallOrbit : req.orbit;
    const auto th = material_preview_thumb(req, size);
    if (th.ready)
    {
        state = ThumbState::Ready;
        return th.texture.GetTexID();
    }
    if (th.failed)
    {
        why = material_preview_failure(req, size);
        if (why.empty())
            why = "No render for " + ref;
        state = ThumbState::Failed;
        return {};
    }
    u.thumbBusy = ImGui::GetFrameCount();
    why = "Rendering " + ref;
    state = ThumbState::Busy;
    return {};
}
ImTextureID model_thumb(Ui &u, State &s, const std::string &project, const std::string &ref, std::string &why,
                        ThumbState &state, bool wall, ImVec2 box, float &aspect)
{
    auto &t = u.thumbs[project + "\n" + ref];
    if (t.job.valid() && ready(t.job))
    {
        t.m = t.job.get();
        t.job = {};
    }
    state = ThumbState::Busy;
    if (t.m.model && t.m.model->vertices.empty())
    {
        why = ref + " has no visible mesh, only bones and animations";
        state = ThumbState::NoMesh;
        return {};
    }
    if (t.m.model)
    {
        if (wall && !(t.aspect > 0))
        {
            /* the thumbnail draws the reference pose, so that is what is measured; it reads sequence data */
            if (!t.measure.valid())
                t.measure = std::async(std::launch::async, [m = t.m] {
                    try
                    {
                        const auto r = thumb_request(m);
                        std::string note;
                        if (r.model_package && r.model_asset)
                            if (auto posed = ::rsr::map::model_reference_pose(*m.packs, *r.model_package, *r.model_asset, *m.model, note))
                                return wall_aspect(*posed);
                    }
                    catch (const std::exception &)
                    {
                        /* no readable sequence: the thumbnail keeps the bind pose too */
                    }
                    return wall_aspect(*m.model);
                });
            if (!ready(t.measure))
            {
                u.thumbBusy = ImGui::GetFrameCount();
                why = "Rendering " + ref;
                return {};
            }
            t.aspect = t.measure.get();
        }
        aspect = t.aspect;
        return request_thumb(u, thumb_request(t.m), ref, why, state, wall, box, aspect);
    }
    if (!t.m.error.empty())
    {
        why = t.m.error;
        state = ThumbState::Failed;
        return {};
    }
    /* The shown model loads first; thumbnails then start one per frame, no more at once than the CPU runs threads. */
    const auto inFlight = std::count_if(u.loads.begin(), u.loads.end(), [](auto &e) { return !ready(e.second); });
    if (!t.job.valid() && !t.m.model && t.m.error.empty() && !u.modelJob.valid() &&
        u.thumbFrame != ImGui::GetFrameCount() && size_t(inFlight) < std::max(1u, std::thread::hardware_concurrency()))
    {
        u.thumbFrame = ImGui::GetFrameCount();
        t.job = load_model(u, s, project, ref);
    }
    u.thumbBusy = ImGui::GetFrameCount();
    why = "Loading " + ref;
    return {};
}
/* The chosen first-person arms (ReSearch's hands, the Arms picker of the viewport) as a package model request: what
   the game draws for a weapon whose own models are only bones and animations. Null while none is chosen or loaded. */
const MaterialPreviewRequest *arms_thumb_request(Ui &u, const State &s, MaterialPreviewRequest &r)
{
    if (!u.arms || !s.ruiPackages)
        return nullptr;
    if (u.armsThumbGuid != u.arms || u.armsThumbBase != s.ruiPackages)
    {
        u.armsThumbGuid = u.arms;
        u.armsThumbBase = s.ruiPackages;
        u.armsThumbPackage = nullptr;
        u.armsThumbAsset = nullptr;
        for (const auto &p : *s.ruiPackages)
            for (const auto &a : p.assets)
                if (!u.armsThumbAsset && a.guid == u.arms && a.type == "mdl_")
                {
                    u.armsThumbPackage = &p;
                    u.armsThumbAsset = &a;
                }
    }
    if (!u.armsThumbAsset)
        return nullptr;
    r.package_set = s.ruiPackages;
    r.model_package = u.armsThumbPackage;
    r.model_asset = u.armsThumbAsset;
    return &r;
}
/* The render for the first of refs with something to draw (refs in preference order); a model with no visible mesh
   passes to the next, and when none has one the chosen first-person arms stand in, as in game. `shown` names what is
   drawn, `why` says why there is no render. */
struct Picture
{
    ImTextureID tex{};
    std::string shown, why;
    float aspect = 1;     /* height over width of the model, wall pictures only */
    bool missing = false; /* nothing to draw and nothing still loading */
};
Picture model_picture(Ui &u, State &s, const std::string &project, const std::vector<std::string> &refs, bool wall,
                      ImVec2 box)
{
    Picture out;
    std::string meshless;
    bool waiting = false, failed = false;
    for (const auto &ref : refs)
    {
        std::string w;
        ThumbState st = ThumbState::Busy;
        out.missing = false;
        out.tex = model_thumb(u, s, project, ref, w, st, wall, box, out.aspect);
        if (st == ThumbState::Ready)
        {
            out.shown = ref;
            break;
        }
        if (st == ThumbState::Busy)
        {
            out.why = w;
            waiting = true;
            break;
        }
        if (st == ThumbState::NoMesh)
            meshless += (meshless.empty() ? "" : "\n") + ref;
        else if (!failed)
        {
            out.why = w;
            failed = true;
        }
    }
    if (!out.tex && !waiting && !meshless.empty())
    {
        MaterialPreviewRequest r;
        if (auto *req = arms_thumb_request(u, s, r))
        {
            ThumbState st = ThumbState::Busy;
            std::string w;
            out.aspect = 1;
            out.tex = request_thumb(u, *req, u.armsThumbAsset->name, w, st, wall, box, out.aspect);
            waiting = st == ThumbState::Busy;
            if (out.tex)
                out.shown = meshless + "\nNo visible mesh; showing the first-person arms " + u.armsThumbAsset->name;
            else
                out.why = w;
        }
        else if (!failed)
            out.why = meshless + "\nNo visible mesh, only bones and animations; choose Arms in the first-person view to "
                                 "show the hands here";
    }
    out.missing = !out.tex && !waiting;
    if (out.missing && out.why.empty())
        out.why = "This weapon names no model file";
    return out;
}
/* The picture of one model reference in a box; hover shows the reference or why it has no render. Returns true when
   clicked. */
bool thumb_box(Ui &u, State &s, const char *id, ImVec2 p, ImVec2 size, const std::string &project, const std::string &ref)
{
    const auto pic = model_picture(u, s, project, {ref}, false, size);
    const ImVec2 q{p.x + size.x, p.y + size.y};
    const float side = std::min(size.x, size.y);
    const ImVec2 a{p.x + (size.x - side) * .5f, p.y + (size.y - side) * .5f};
    const bool hit = hit_area(id, p, q);
    rect(p, q, C(u, "picture"), L(u, "field_radius"));
    if (pic.tex)
        ImGui::GetWindowDrawList()->AddImage(ImTextureRef(pic.tex), a, {a.x + side, a.y + side});
    else if (pic.missing)
        ui::missing_picture(ImGui::GetWindowDrawList(), p, q);
    tip(pic.tex ? pic.shown + "\nClick to preview" : pic.why);
    return hit && pic.tex;
}
/* A gun hanging on the wall inside a..b, as large as its own proportions allow; a black silhouette while its weapon is
   the open one. */
void wall_picture(const Ui &u, const Picture &pic, ImVec2 a, ImVec2 b, bool selected)
{
    if (pic.missing)
    {
        const float inset = L(u, "item_gap");
        ui::missing_picture(ImGui::GetWindowDrawList(), {a.x, a.y + inset}, {b.x, b.y - inset}, "Model not found");
    }
    if (!pic.tex)
        return;
    const float side = picture_side({b.x - a.x, b.y - a.y}, pic.aspect);
    const ImVec2 p{(a.x + b.x - side) * .5f, (a.y + b.y - side) * .5f};
    auto image = [&](float down, ImU32 tint) {
        ImGui::GetWindowDrawList()->AddImage(ImTextureRef(pic.tex), {p.x, p.y + down}, {p.x + side, p.y + side + down}, {0, 0},
                                             {1, 1}, tint);
    };
    if (selected)
        return image(0, C(u, "gun_selected"));
    image(L(u, "item_shadow"), C(u, "gun_shadow"));
    image(0, IM_COL32_WHITE);
}
void ensure_model(Ui &u, State &s)
{
    const auto ref = view_ref(u);
    if (ref == u.modelRef)
        return;
    u.modelRef = ref;
    clear_model(u);
    if (!ref.empty())
        u.modelJob = load_model(u, s, u.project, ref);
}
void bind_model(Ui &u)
{
    if (!u.scene || !u.model.model || u.bound)
        return;
    u.bound = true;
    /* The model's animations are read whether or not it has a mesh to draw (arms-only rigs, empty hands). */
    if (u.model.packs && u.model.guid)
    {
        skit::AnimContext c{u.model.packs, u.model.guid, u.model.model};
        *u.animDone = 0;
        *u.animTotal = 0;
        u.animJob = std::async(std::launch::async,
                               [c, d = u.animDone, t = u.animTotal] { return skit::package_animations(c, d, t); });
    }
    auto st = u.model.packs ? set_scene_model(u.scene, u.model.model, u.model.packs, *u.model.packs, u.model.guid)
                            : set_scene_model(u.scene, u.model.model, u.model.model, {}, 0);
    if (!st.ready)
    {
        u.sceneError = st.blocker;
        return;
    }
    set_scene_model_lod(u.scene, 0);
    set_scene_model_pose(u.scene, u.model.pose);
    set_scene_three_quarter(u.scene, true);
    u.framedSize = {};
    set_scene_model_shading(u.scene, u.gameShaders ? SceneShading::Textured : SceneShading::Solid);
    auto l = scene_lighting_settings(u.scene);
    l.bloom = u.bloom;
    set_scene_lighting(u.scene, l);
    reset_scene_camera(u.scene);
}
/* First-person arms as the game draws them: every view flagged "arms" in the view json (the first-person view model
   is drawn with the player's arms), and any model with no visible mesh of its own. */
bool arms_wanted(const Ui &u)
{
    if (!u.model.model)
        return false;
    if (u.model.model->vertices.empty())
        return true;
    auto *v = u.override_.empty() ? current_view(u) : nullptr;
    return v && flag(*v, "arms");
}
/* With no clip playing, the arms take the shown model's reference sequence at frame 0 (bound to the arms' bones by
   name), so they sit where the view model's own reference pose places them. */
void pose_arms_reference(Ui &u)
{
    if (!u.scene || u.clip || !u.armsModel || !u.model.poseClip)
        return;
    if (auto c = bind_animation_model(*u.model.poseClip, *u.armsModel))
        set_scene_companion_pose(u.scene, sample_animation(*c, 0, false).skinning);
}
/* ReSearch's arms for every first-person view and every meshless model: the loaded models list, then the chosen arms
   as the scene companion with the package closure of the model and the arms, so both resolve their materials. */
void update_arms(Ui &u, const State &s)
{
    if (!arms_wanted(u))
    {
        /* a view without arms showing the same model: the arms come off, and on again when wanted */
        if (u.armsModel || u.armsLoaded)
        {
            retire(u.armsJob, u.oldArms);
            u.armsModel.reset();
            u.armsClip.reset();
            u.armsLoaded = 0;
            if (u.scene)
                set_scene_companion_model(u.scene, {});
        }
        return;
    }
    if (s.ruiPackages && s.ruiPackages != u.armsInvBase && !u.armsInvJob.valid())
    {
        u.armsInvBase = s.ruiPackages;
        u.armsInvJob = std::async(std::launch::async, [b = s.ruiPackages] { return ::rsr::alpha::CollectPreviewInventory(*b); });
    }
    if (u.armsInvJob.valid() && ready(u.armsInvJob))
        u.armsInv = u.armsInvJob.get();
    if (u.bound && u.arms != u.armsLoaded && !u.armsJob.valid())
    {
        u.armsLoaded = u.arms;
        u.armsModel.reset();
        u.armsClip.reset();
        if (u.scene)
            set_scene_companion_model(u.scene, {});
        if (u.arms && s.ruiPackages)
            u.armsJob = std::async(std::launch::async, [base = s.ruiPackages, w = u.model.guid, g = u.arms] {
                ArmsLoad r;
                try
                {
                    auto set = skit::package_closure(base, w ? std::vector<std::uint64_t>{w, g} : std::vector<std::uint64_t>{g});
                    r.packs = set.packages ? set.packages : base;
                    r.model = ::rsr::alpha::LoadPreviewCompanion(std::span<const Package>(*r.packs), g);
                }
                catch (const std::exception &e)
                {
                    r.error = e.what();
                }
                return r;
            });
    }
    if (u.armsJob.valid() && ready(u.armsJob))
    {
        auto a = u.armsJob.get();
        if (!a.model)
            u.notice = a.error;
        else if (u.scene && u.bound && u.sceneError.empty())
        {
            /* the primary model re-binds with the joint closure so the arms resolve their materials; the companion
               goes on only once that primary is in the scene */
            const auto st = set_scene_model(u.scene, u.model.model, a.packs, *a.packs, u.model.guid);
            if (!st.ready)
            {
                u.sceneError = st.blocker;
                return;
            }
            set_scene_model_lod(u.scene, 0);
            set_scene_model_pose(u.scene, u.model.pose);
            set_scene_model_shading(u.scene, u.gameShaders ? SceneShading::Textured : SceneShading::Solid);
            set_scene_companion_model(u.scene, a.model);
            u.armsModel = a.model;
            if (u.clip)
                u.armsClip = bind_animation_model(*u.clip, *a.model);
            else
                pose_arms_reference(u);
        }
    }
}
std::vector<size_t> anim_matches(const Ui &u, const V &button)
{
    std::vector<size_t> r;
    auto *m = arr(member(button, "match"));
    if (!m)
        return r;
    for (size_t i = 0; i < u.anims.items.size(); ++i)
    {
        const auto hay = lower(u.anims.items[i].name) + " " + u.anims.items[i].search;
        for (auto &w : m->GetArray())
            if (auto t = lower(text_of(&w)); !t.empty() && hay.find(t) != std::string::npos)
            {
                r.push_back(i);
                break;
            }
    }
    return r;
}
void play_anim(Ui &u, int button, const std::vector<size_t> &list)
{
    if (list.empty() || !u.model.packs || u.clipJob.valid())
        return;
    /* The first match plays; clicking the active button again steps to the next match. */
    size_t &cur = u.animCursor[button];
    if (u.animButton == button)
        cur = (cur + 1) % list.size();
    else
        cur = std::min(cur, list.size() - 1);
    u.animButton = button;
    const auto &e = u.anims.items[list[cur]];
    u.clipName = e.name;
    u.clipLoop = e.looping;
    u.clipJob = std::async(std::launch::async, skit::load_package_clip, u.model.packs, e.guid, e.name, u.model.model);
}
void open_in_remdl(Ui &u, State &s)
{
    const auto file = u.model.file;
    switch_module(s, ui::Module::ReMDL);
    auto *tools = arr(member(s.catalog, "tools"));
    if (!tools || s.tool < 0 || unsigned(s.tool) >= tools->Size())
        return;
    auto *actions = arr(member((*tools)[unsigned(s.tool)], "actions"));
    if (!actions || actions->Empty())
        return;
    if (s.action < 0 || unsigned(s.action) >= actions->Size())
        s.action = 0;
    studio_open_path(s, studio_page(), *actions, file);
}
void poll_viewport(Ui &u)
{
    if (u.modelJob.valid() && ready(u.modelJob))
    {
        u.model = u.modelJob.get();
        u.modelJob = {};
        if (!u.model.error.empty())
            u.sceneError = u.model.error;
        else if (u.model.model && u.model.packs && u.model.guid)
            u.poseJob = load_pose(u.model);
    }
    if (u.poseJob.valid() && ready(u.poseJob))
    {
        auto p = u.poseJob.get();
        u.model.pose = std::move(p.pose);
        u.model.poseClip = std::move(p.clip);
        if (u.scene && u.bound && u.sceneError.empty() && !u.clip)
        {
            set_scene_model_pose(u.scene, u.model.pose);
            pose_arms_reference(u);
            u.framedSize = {}; // the reference pose moves the mesh: frame it again (three-quarter fit of the posed mesh)
        }
    }
    if (u.animJob.valid() && ready(u.animJob))
    {
        u.anims = u.animJob.get();
        u.hasAnims = true;
    }
    if (u.clipJob.valid() && ready(u.clipJob))
    {
        auto c = u.clipJob.get();
        if (c.clip)
        {
            u.clip = c.clip;
            u.clipTime = 0;
            u.armsClip = u.armsModel ? bind_animation_model(*u.clip, *u.armsModel) : nullptr;
        }
        else
            u.notice = c.error;
    }
}
/* The painted bench behind the gun: steel, the bands of the view file ("bench", drawn to cover the view like an SVG
   sliced to its box) and the weapon's name in stencil. */
void bench_backdrop(const Ui &u, ImVec2 mn, ImVec2 mx, const std::string &name)
{
    auto *d = ImGui::GetWindowDrawList();
    d->PushClipRect(mn, mx, true);
    paint(u, "steel", plate::plate_shape(mn, mx, 0), mn, mx);
    const V *bench = obj(cf(u, "bench"));
    const V *box = bench ? rows(*bench, "box") : nullptr;
    const V *bands = bench ? rows(*bench, "bands") : nullptr;
    if (box && bands && box->Size() == 2 && num(&(*box)[0]) > 0 && num(&(*box)[1]) > 0)
    {
        const float bw = float(num(&(*box)[0])), bh = float(num(&(*box)[1]));
        const float k = std::max((mx.x - mn.x) / bw, (mx.y - mn.y) / bh);
        const ImVec2 o{(mn.x + mx.x - bw * k) * .5f, (mn.y + mx.y - bh * k) * .5f};
        for (auto &b : bands->GetArray())
        {
            plate::Points shape;
            if (auto *pts = rows(b, "points"))
                for (auto &p : pts->GetArray())
                    if (p.IsArray() && p.Size() == 2)
                        shape.push_back({o.x + float(num(&p[0])) * k, o.y + float(num(&p[1])) * k});
            plate::fill(shape, hex_colour(text_of(member(b, "color")), C(u, "accent")));
        }
    }
    if (!name.empty())
    {
        const auto t = T(u, "bench_name");
        const float x = L(u, "bench_name_x"), line = L(u, "bench_name_line");
        const auto lines = plate::wrap(t, name, std::max(1.f, mx.x - mn.x - 2 * x), true);
        float y = mx.y - L(u, "bench_name_bottom") - line * float(lines.size());
        for (auto &l : lines)
        {
            plate::text(t, {mn.x + x, y}, line, C(u, "bone"), l);
            y += line;
        }
    }
    d->PopClipRect();
}
std::string open_title(const Ui &u)
{
    if (auto *x = open_row(u))
        return weapon_title(*x);
    return u.hasDoc ? path_text(path_utf8(text_of(member(u.doc, "config"))).stem(), false) : std::string();
}
void viewport(Ui &u, State &s, ImVec2 size)
{
    ensure_model(u, s);
    poll_viewport(u);
    ImGui::BeginChild("##ra-vp", size, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const ImVec2 mn = ImGui::GetCursorScreenPos(), mx{mn.x + size.x, mn.y + size.y};
    if (!u.scene && u.sceneError.empty())
        if (auto *device = studio_device())
        {
            u.scene = create_offscreen_scene_view(studio_owner_window(), 0x5EA9, device);
            if (!u.scene)
                u.sceneError = scene_creation_error();
            else
            {
                set_scene_orientation_helpers(u.scene, false, false); /* the bench is the ground; Camera shows them */
                set_scene_background_alpha(u.scene, 0);             /* the painted bench shows behind the gun */
            }
        }
    /* Colour behind blended materials: the backdrop the user picked in Preferences, as in ReSearch. */
    if (u.scene && std::int64_t(scene_background_color()) != u.sceneBackground)
    {
        const auto bg = scene_background_color();
        set_scene_background(u.scene, RGB((bg >> 16) & 255, (bg >> 8) & 255, bg & 255));
        u.sceneBackground = bg;
    }
    bind_model(u);
    update_arms(u, s);
    const bool meshless = u.model.model && u.model.model->vertices.empty();
    const bool drawn = u.scene && u.bound && u.sceneError.empty() && size.x > 2 && size.y > 2;
    bench_backdrop(u, mn, mx, drawn && (!meshless || u.armsModel) ? open_title(u) : std::string());
    if (u.scene && u.clip && u.bound)
    {
        u.clipTime += ImGui::GetIO().DeltaTime;
        const auto pose = sample_animation(*u.clip, u.clipTime, u.clipLoop);
        set_scene_model_pose(u.scene, pose.skinning);
        if (u.armsClip)
            set_scene_companion_pose(u.scene, sample_animation(*u.armsClip, u.clipTime, u.clipLoop).skinning);
    }
    /* ReSearch's canvas and camera rules (orbit, free roam with the Settings look button, wheel, camera keys). */
    // The fit depends on the canvas shape, so fit again when that shape is first known or changes.
    if (drawn && (u.framedSize.x != size.x || u.framedSize.y != size.y) &&
        render_scene_canvas(u.scene, unsigned(size.x), unsigned(size.y)))
    {
        reset_scene_camera(u.scene);
        u.framedSize = size;
    }
    if (drawn)
        if (auto *srv = render_scene_canvas(u.scene, unsigned(size.x), unsigned(size.y)))
        {
            ImGui::SetCursorScreenPos(mn);
            const auto item = ::rsr::preview_scene_canvas((ImTextureID)(uintptr_t)srv, size);
            const bool hovered = item.hovered && !scene_overlay_wants_mouse(u.scene, {mn.x, mn.y}, {mx.x, mx.y});
            ::rsr::preview_scene_camera_input(u.scene, item, hovered, u.camera);
            draw_scene_overlay(u.scene, {mn.x, mn.y}, {mx.x, mx.y});
        }
    /* Centre message when nothing renders. */
    std::string msg;
    if (meshless && !u.armsModel)
        msg = "This model has no visible mesh, only bones and animations; choose Arms to see them play";
    else if (!u.sceneError.empty())
        msg = u.sceneError;
    else if (u.modelJob.valid())
        msg = "Loading " + u.modelRef;
    else if (u.modelRef.empty() && u.hasDoc && !view_key(u).empty())
        msg = "This weapon sets no " + view_key(u) + " and references no other model";
    const bool failed = !u.sceneError.empty();
    if (failed)
    {
        const float side = std::min(size.x, size.y) * .5f;
        ui::missing_picture(ImGui::GetWindowDrawList(), {mn.x + (size.x - side) * .5f, mn.y + (size.y - side * .75f) * .5f},
                            {mn.x + (size.x + side) * .5f, mn.y + (size.y + side * .75f) * .5f}, "Model not found");
        ImGui::SetCursorScreenPos({mn.x + (size.x - side) * .5f, mn.y + (size.y - side * .75f) * .5f});
        ImGui::Dummy({side, side * .75f});
        tip(msg);
    }
    else if (!msg.empty())
    {
        const auto t = T(u, "message");
        const float px = L(u, "message_pad_x"), py = L(u, "message_pad_y"), line = L(u, "message_line");
        const float room = std::max(L(u, "vp_pad_x") * 2, std::min(size.x - 2 * L(u, "message_inset"), size.x * .75f));
        const auto lines = plate::wrap(t, msg, std::max(1.f, room - 2 * px), true);
        float tw = 0;
        for (auto &l : lines)
            tw = std::max(tw, plate::width(t, l));
        const ImVec2 a{mn.x + (size.x - tw) * .5f - px, mn.y + size.y * .36f},
            b{a.x + tw + 2 * px, a.y + line * float(lines.size()) + 2 * py};
        rect(a, b, C(u, "segment"), L(u, "radius"));
        for (size_t i = 0; i < lines.size(); ++i)
            plate::text(t, {a.x + px, a.y + py + line * float(i)}, line,
                        C(u, "message_text"), lines[i]);
    }
    RSR_TUT_TARGET_RECT("rearmory.viewport", mn, mx);
    const float px = L(u, "vp_pad_x"), py = L(u, "vp_pad_y"), gap = L(u, "vp_gap"), h = L(u, "button_small_h");
    const ButtonLook compact{"segment", true};
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, 0});
    /* Top left: views and the first-person arms. Top right: display toggles and Open in ReMDL, on a row of their own
       when the view is too narrow for both. */
    ImGui::SetCursorScreenPos({mn.x + px, mn.y + py});
    std::vector<std::string> labels;
    if (auto *v = arr(cf(u, "views")))
        for (auto &x : v->GetArray())
            labels.push_back(text_of(member(x, "label")));
    float left = mn.x + px;
    if (!labels.empty())
    {
        if (int hit = segments(u, "views", labels, u.override_.empty() ? u.viewIdx : -1); hit >= 0)
        {
            u.viewIdx = hit;
            u.override_.clear();
        }
        left = ImGui::GetItemRectMax().x;
    }
    if (arms_wanted(u))
    {
        ImGui::SetCursorScreenPos({left + (labels.empty() ? 0.f : gap), mn.y + py});
        const auto &ms = u.armsInv.models;
        auto it = std::find_if(ms.begin(), ms.end(), [&](auto &m) { return m.guid == u.arms; });
        const bool listed = !u.armsInvJob.valid() && !ms.empty();
        ButtonLook look = compact;
        look.chevron = true;
        if (button(u, (it != ms.end() ? "Arms: " + it->name : std::string("Arms")) + "##arms", listed, look))
            ImGui::OpenPopup("##ra-arms");
        RSR_TUT_TARGET("rearmory.arms");
        left = ImGui::GetItemRectMax().x;
        tip(!s.ruiPackages         ? "Arms come from the loaded game packages; none are loaded"
            : u.armsInvJob.valid() ? "Reading the loaded models"
            : ms.empty()           ? "No model is loaded in the game packages"
            : u.armsJob.valid()    ? "Loading the arms"
                                   : "First-person arms for this model; its animations play on them");
        if (popup_begin(u, "##ra-arms"))
        {
            std::uint64_t pick = u.arms;
            if (::rsr::alpha::PreviewHandsList(pick, u.armsInv, u.armsSearch, sizeof(u.armsSearch), &u.armsFilter))
                u.arms = pick;
            popup_end();
        }
    }
    const std::vector<std::string> toggles{"Game shaders", "Shadows", "Bloom"};
    const bool loose = u.model.model && !u.model.guid && path_exists(path_utf8(u.model.file));
    auto display_toggles = [&] {
        ImGui::PushID("toggles");
        if (segment(u, toggles[0], u.gameShaders, true, true, false))
        {
            u.gameShaders = !u.gameShaders;
            if (u.scene && u.bound)
                set_scene_model_shading(u.scene, u.gameShaders ? SceneShading::Textured : SceneShading::Solid);
        }
        RSR_TUT_TARGET("rearmory.game_shaders");
        ImGui::SameLine(0, 0);
        segment(u, toggles[1], false, false, false, false);
        RSR_TUT_TARGET("rearmory.shadows");
        tip("The shared scene preview has no shadow pass yet, so there is nothing to switch");
        ImGui::SameLine(0, 0);
        if (segment(u, toggles[2], u.bloom, true, false, true))
        {
            u.bloom = !u.bloom;
            if (u.scene)
            {
                auto l = scene_lighting_settings(u.scene);
                l.bloom = u.bloom;
                set_scene_lighting(u.scene, l);
            }
        }
        RSR_TUT_TARGET("rearmory.bloom");
        ImGui::PopID();
    };
    auto open_remdl = [&] {
        if (button(u, "Open in ReMDL", loose, compact))
            open_in_remdl(u, s);
        RSR_TUT_TARGET("rearmory.open_remdl");
        tip(loose ? std::string() : "ReMDL opens model files; this model comes from the game packages");
    };
    std::vector<std::pair<std::string, const char *>> parts; /* the file line: model file, LOD, materials, warnings */
    if (u.model.model && u.scene && u.bound)
    {
        const auto st = scene_view_status(u.scene);
        parts = {{path_text(path_utf8(u.model.file).filename(), false), "message_text"},
                 {"LOD " + std::to_string(st.model_lod), "segment_text"},
                 {std::to_string(st.model_materials) + " materials", "segment_text"}};
        /* a model promoted from another key (the weapon sets none for this view) says which key it comes from */
        if (const auto shown = view_model(u); !shown.first.empty() && lower(shown.first) != lower(view_key(u)))
            parts.push_back({"No " + view_key(u) + ", showing " + shown.first, "segment_text"});
        if (!u.model.warning.empty())
            parts.push_back({"Some packages did not open", "warn"});
    }
    ButtonLook display = compact;
    display.chevron = true;
    const float wide = segments_w(u, toggles) + gap + button_w(u, "Open in ReMDL", compact), narrow = button_w(u, "Display", display);
    const bool folded = mx.x - px - wide < left + gap; /* 1 button when they do not fit beside the views */
    const float right = folded ? narrow : wide;
    float x = mx.x - px - right, y = mn.y + py;
    int topRows = 1;
    if (x < left + gap)
    {
        x = std::max(mn.x + px, x);
        y += h + gap;
        topRows = 2;
    }
    ImGui::SetCursorScreenPos({x, y});
    if (folded)
    {
        if (button(u, "Display", true, display))
            ImGui::OpenPopup("##ra-display");
        RSR_TUT_CONTROL("rearmory.display");
        tip("Shaders, shadows, bloom and the model file");
        if (popup_begin(u, "##ra-display"))
        {
            display_toggles();
            open_remdl();
            for (auto &part : parts)
                line_text(u, "small", C(u, part.second), part.first, L(u, "sources_line"));
            popup_end();
        }
    }
    else
    {
        display_toggles();
        ImGui::SameLine();
        open_remdl();
    }

    /* Bottom right: camera (as in ReSearch): orbit or free roam, frame, and the shared camera settings. */
    const float low = mx.y - py - h;
    float cameraX = mx.x - px;
    if (u.scene && u.bound && u.sceneError.empty())
    {
        const bool roam = scene_view_status(u.scene).camera == SceneCameraMode::free_roam;
        const std::vector<std::string> modes{"Orbit", "Free roam"};
        cameraX -= segments_w(u, modes) + 2 * gap + button_w(u, "Frame", compact) + button_w(u, "Camera", compact);
        ImGui::SetCursorScreenPos({std::max(mn.x + px, cameraX), low});
        const std::string look = ::rsr::free_roam_look_button() ? "right" : "left";
        if (int hit = segments(u, "camera", modes, roam ? 1 : 0, {},
                               {"Left drag orbits, the wheel zooms",
                                "Hold the " + look + " mouse button to look and fly with the camera keys"});
            hit >= 0)
            set_scene_camera(u.scene, hit == 1 ? SceneCameraMode::free_roam : SceneCameraMode::orbit);
        ImGui::SameLine();
        if (button(u, "Frame", true, compact))
            reset_scene_camera(u.scene);
        RSR_TUT_TARGET("rearmory.frame");
        ImGui::SameLine();
        if (button(u, "Camera", true, compact))
            ImGui::OpenPopup("##ra-camera");
        RSR_TUT_CONTROL("rearmory.camera");
        tip("Camera speed, grid and axes");
        if (popup_begin(u, "##ra-camera"))
        {
            scene_camera_controls(u.scene);
            RSR_TUT_TARGET_WINDOW("rearmory.camera_settings");
            popup_end();
        }
    }
    /* Bottom left: file, LOD and materials, then the animations; above the camera when they would meet it. */
    labels.clear();
    std::vector<bool> en;
    std::vector<std::string> tips;
    std::vector<std::vector<size_t>> lists;
    if (auto *a = arr(cf(u, "animations")))
        for (auto &v : a->GetArray())
        {
            labels.push_back(text_of(member(v, "label")));
            lists.push_back(anim_matches(u, v));
            const auto &l = lists.back();
            const int idx = int(labels.size()) - 1;
            en.push_back(!l.empty() && !u.clipJob.valid());
            tips.push_back(!u.model.packs ? std::string("Animations come from the model's game packages; this model has none")
                           : !u.hasAnims  ? std::string("Reading the model's animations")
                           : l.empty()    ? std::string("No sequence of this model matches")
                           : idx == u.animButton
                               ? u.clipName + " (" + std::to_string(u.animCursor[idx] + 1) + " of " +
                                     std::to_string(l.size()) + ", click for the next)"
                               : u.anims.items[l.front()].name);
        }
    const auto it = T(u, "small");
    const float ip = L(u, "info_pad"), ig = L(u, "info_gap");
    float info = parts.empty() ? 0.f : 2 * ip - ig;
    for (auto &p : parts)
        info += plate::width(it, p.first) + ig;
    const float anims = labels.empty() ? 0.f : segments_w(u, labels), room = size.x - 2 * px;
    /* rows the controls need without the file line, and with a line of its own for it */
    const int bottomRows = anims > cameraX - gap - (mn.x + px) ? 2 : 1;
    auto rows_h = [&](int n) { return float(n) * h + float(n - 1) * gap + 2 * py; };
    u.vpLeast = rows_h(topRows + bottomRows) + gap + L(u, "vp_picture_least");
    if (folded && size.y < rows_h(topRows + bottomRows + 1) + L(u, "vp_picture_least"))
        info = 0; /* it stands in the Display list instead of over the picture */
    const float both = info + anims + (info > 0 && anims > 0 ? gap : 0.f);
    const bool stacked = both > room; /* the animations stand above the file line */
    const float meets = cameraX - gap - (mn.x + px);
    float infoY = low, animY = low;
    if (stacked)
    {
        infoY = info > meets ? low - h - gap : low;
        animY = infoY - h - gap;
    }
    else if (both > meets)
        infoY = animY = low - h - gap;
    if (info > 0)
    {
        const ImVec2 a{mn.x + px, infoY}, b{std::min(mx.x - px, a.x + info), infoY + h};
        ImGui::SetCursorScreenPos(a);
        ImGui::Dummy({b.x - a.x, h});
        tip(u.model.warning.empty() ? u.model.file : u.model.file + "\n" + u.model.warning);
        rect(a, b, C(u, "segment"), L(u, "radius"));
        float tx = a.x + ip;
        for (auto &p : parts)
        {
            if (tx < b.x - ip)
                plate::text_within(it, {tx, a.y}, h, b.x - ip, C(u, p.second), p.first);
            tx += plate::width(it, p.first) + ig;
        }
    }
    if (!labels.empty())
    {
        ImGui::SetCursorScreenPos({mn.x + px + (stacked || !(info > 0) ? 0.f : info + gap), animY});
        if (int hit = segments(u, "anims", labels, u.animButton, en, tips); hit >= 0)
            play_anim(u, hit, lists[size_t(hit)]);
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

// ---------------------------------------------------------------- score sheet
int decimals(const V &st)
{
    auto *d = member(st, "decimals");
    return d && d->IsNumber() ? d->GetInt() : -1;
}
std::string stat_value(const V &st, const char *k)
{
    const auto *v = member(st, k);
    if (!v || !v->IsNumber())
        return {};
    const auto unit = text_of(member(st, "unit"));
    const auto n = fmt(v->GetDouble(), decimals(st));
    if (unit.empty())
        return n;
    return text_of(member(st, "unit_position")) == "before" ? unit + " " + n : n + " " + unit;
}
/* One stat: name, value with the change the ticked mods make, and a ruler over the range of every weapon. The solid
   marker is the value now, the faint one the weapon's own value. */
void stat_row(const Ui &u, const V &st, float w)
{
    const float h = L(u, "stat_row_h"), line = L(u, "stat_line");
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const auto label = T(u, "stat_label"), value = T(u, "stat_value");
    const double delta = num(member(st, "delta"));
    const bool modded = std::abs(delta) > 0;
    const bool has = member(st, "value") && member(st, "value")->IsNumber();
    ImGui::Dummy({w, h});
    std::string t = text_of(member(st, "label")) + "\n" + text_of(member(st, "expr"));
    const V *range = obj(member(st, "range"));
    const bool ranged = range && member(*range, "min") && member(*range, "max");
    const double lo = ranged ? num(member(*range, "min")) : 0, hi = ranged ? num(member(*range, "max")) : 0;
    if (has)
    {
        if (modded)
            t += "\nWithout mods: " + stat_value(st, "base_value") + "\nWith mods: " + stat_value(st, "value");
        if (ranged)
            t += "\nAll weapons: " + fmt(lo, decimals(st)) + " to " + fmt(hi, decimals(st));
    }
    else if (auto *m = arr(member(st, "missing")); m && !m->Empty())
    {
        std::string keys;
        for (auto &k : m->GetArray())
            keys += (keys.empty() ? "" : ", ") + text_of(&k);
        t += "\nNot set by this weapon: " + keys;
    }
    tip(t);
    const std::string val = has ? stat_value(st, "value") : "not set",
                      change = modded && has ? (delta > 0 ? "+" : "") + fmt(delta, decimals(st)) : std::string();
    const float gap = L(u, "stat_delta_gap"), vw = plate::width(value, val),
                cw = change.empty() ? 0.f : plate::width(value, change) + gap, vx = p.x + w - vw - cw;
    plate::text_within(label, p, line, vx - gap, C(u, "ink"), text_of(member(st, "label")));
    plate::text(value, {vx, p.y}, line, C(u, has ? "ink" : "ink_hint"), val);
    if (!change.empty())
        plate::text(value, {p.x + w - cw + gap, p.y}, line, C(u, "delta"), change);
    const float rh = L(u, "ruler_h"), base = p.y + line + rh, stroke = 2 * sc();
    for (int i = 0; i <= 10; ++i)
    {
        const float x = std::round(p.x + (w - 1) * float(i) / 10);
        rect({x, base - stroke - L(u, "ruler_tick")}, {x + std::max(1.f, sc()), base - stroke}, C(u, "ruler_tick"));
    }
    rect({p.x, base - stroke}, {p.x + w, base}, C(u, "ruler"));
    if (!has)
        return;
    const float mw = L(u, "ruler_marker_w"), mh = L(u, "ruler_marker_h");
    auto marker = [&](double f, ImU32 c) {
        const float x = p.x + w * float(std::clamp(f, 0.0, 1.0)), top = base - stroke - mh;
        ImGui::GetWindowDrawList()->AddTriangleFilled({x - mw * .5f, top}, {x + mw * .5f, top}, {x, base - stroke}, c);
    };
    if (modded && hi > lo)
        marker((num(member(st, "base_value")) - lo) / (hi - lo), C(u, "ruler_base"));
    marker(num(member(st, "fraction")), C(u, modded ? "ruler_changed" : "ruler"));
}
/* Largest 1, 2 or 5 times a power of 10 that puts the ticks of `span` at least `least` apart over `room`. */
double tick_step(double span, float room, float least)
{
    if (!(span > 0) || !(room > 0) || !(least > 0))
        return 0;
    const double want = span * least / room, ten = std::pow(10.0, std::floor(std::log10(want)));
    for (double k : {1.0, 2.0, 5.0})
        if (k * ten >= want)
            return k * ten;
    return 10 * ten;
}
/* Damage over distance: a target post at every point of the curve, its value on the plate. */
void curve_box(const Ui &u, const V &c, ImVec2 p, float w, float h)
{
    auto *d = ImGui::GetWindowDrawList();
    auto *pts = arr(member(c, "points"));
    const auto title = T(u, "curve_title"), axisType = T(u, "curve_axis"), valueType = T(u, "curve_target");
    const float line = L(u, "curve_title_line");
    std::vector<ImVec2> v;
    double maxD = 0, maxV = 0, minD = 0;
    for (unsigned i = 0; pts && i < pts->Size(); ++i)
    {
        const double dd = num(member((*pts)[i], "distance")), vv = num(member((*pts)[i], "value"));
        v.push_back({float(dd), float(vv)});
        maxD = std::max(maxD, dd);
        minD = i ? std::min(minD, dd) : dd;
        maxV = std::max(maxV, vv);
    }
    float titleMax = p.x + w;
    if (!v.empty())
    {
        const std::string range = fmt(minD) + " to " + fmt(maxD) + " " + text_of(member(c, "unit"));
        titleMax -= plate::width(axisType, range);
        plate::text(axisType, {titleMax, p.y}, line, C(u, "curve_ink"), range);
        titleMax -= L(u, "stat_delta_gap");
    }
    plate::text_within(title, p, line, titleMax, C(u, "curve_ink"), text_of(member(c, "label")));
    if (v.empty())
        return;
    if (auto *b = arr(member(c, "base_points")))
        for (auto &x : b->GetArray())
            maxV = std::max(maxV, num(member(x, "value")));
    const double axis = maxD * std::max(1.0, num(cf(u, "curve_axis_scale"), 1));
    const float x0 = p.x + L(u, "curve_left"), x1 = p.x + w - L(u, "curve_right"), y1 = p.y + h - L(u, "curve_bottom"),
                y0 = std::min(y1, p.y + line + L(u, "curve_top") - L(u, "curve_target_r") * .5f);
    auto X = [&](double dd) { return x0 + (axis > 0 ? float(dd / axis) : 0.f) * (x1 - x0); };
    auto Y = [&](double vv) { return maxV > 0 ? y1 - float(vv / maxV) * (y1 - y0) : y1; };
    std::vector<ImVec2> path{{x0, Y(v.front().y)}};
    for (auto &q : v)
        path.push_back({X(q.x), Y(q.y)});
    path.push_back({x1, Y(v.back().y)});
    for (size_t i = 0; i + 1 < path.size(); ++i)
        d->AddQuadFilled(path[i], path[i + 1], {path[i + 1].x, y1}, {path[i].x, y1}, C(u, "curve_fill"));
    d->AddPolyline(path.data(), int(path.size()), C(u, "curve_line"), 0, L(u, "curve_line"));
    const float stroke = L(u, "curve_line"), post = L(u, "curve_post"), r = L(u, "curve_target_r");
    rect({p.x, y1}, {p.x + w, y1 + stroke}, C(u, "curve_ink"));
    if (const double step = tick_step(axis, x1 - x0, L(u, "curve_tick_least")); step > 0)
        for (double at = 0; at <= axis * 1.0001; at += step)
        {
            const float x = X(at);
            rect({x - sc(), y1}, {x + sc(), y1 + stroke + L(u, "curve_tick")}, C(u, "curve_ink"));
            const auto label = fmt(at);
            const float lw = plate::width(axisType, label), top = y1 + stroke + L(u, "curve_tick");
            plate::text(axisType, {std::clamp(x - lw * .5f, p.x, std::max(p.x, p.x + w - lw)), top},
                        std::max(1.f, p.y + h - top), C(u, "curve_ink"), label);
        }
    for (auto &q : v)
    {
        const ImVec2 at{X(q.x), Y(q.y)};
        rect({at.x - post * .5f, at.y}, {at.x + post * .5f, y1}, C(u, "curve_ink"));
        d->AddCircleFilled(at, r, C(u, "curve_ink"));
        d->AddCircleFilled(at, r - stroke, C(u, "curve_target"));
        d->AddCircleFilled(at, L(u, "curve_target_inner"), C(u, "curve_target_inner"));
        const auto n = fmt(q.y);
        plate::text(valueType, {at.x - plate::width(valueType, n) * .5f, at.y - r}, 2 * r, C(u, "curve_target_text"), n);
    }
}
/* Height of the sheet: the layout's own, or more when the profile charts more stats than fit it. */
float stats_height(const Ui &u)
{
    auto *st = u.hasStats ? rows(u.stats, "stats") : nullptr;
    const unsigned cols = unsigned(std::max(1, int(num(cf(u, "stat_columns"), 1)))), n = st ? st->Size() : 0;
    return std::max(L(u, "stats_h"), L(u, "stats_edge") + L(u, "stats_pad_top") + L(u, "stats_pad_bottom") +
                                         float((n + cols - 1) / cols) * L(u, "stat_row_h"));
}
void stat_compare(Ui &u, float h)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const ImVec2 q{p.x + w, p.y + h};
    paint(u, "sheet", plate::plate_shape(p, q, 0), p, q);
    rect(p, {q.x, p.y + L(u, "stats_edge")}, C(u, "sheet_edge"));
    ImGui::BeginChild("##ra-cmp", {w, h}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    RSR_TUT_TARGET_RECT("rearmory.stats", p, q);
    const float px = L(u, "stats_pad_x"), py = L(u, "stats_edge") + L(u, "stats_pad_top"), gap = L(u, "stats_gap");
    const auto note = T(u, "field_body");
    if (u.hasStats)
    {
        auto *st = rows(u.stats, "stats");
        auto *cv = rows(u.stats, "curves");
        const bool curves = cv && !cv->Empty();
        const int cols = std::max(1, int(num(cf(u, "stat_columns"), 1)));
        const float curveW = curves ? std::min(L(u, "curve_w"), (w - 2 * px) / float(cols)) : 0.f;
        const float cw = (w - 2 * px - gap * float(cols - 1) - (curves ? gap + curveW : 0.f)) / float(cols);
        const unsigned n = st ? st->Size() : 0, per = (n + unsigned(cols) - 1) / unsigned(cols);
        /* When the weapon sets none of the charted keys, say so instead of a block of empty rulers. */
        unsigned set = 0;
        std::string unset;
        for (unsigned i = 0; i < n; ++i)
            if (auto *v = member((*st)[i], "value"); v && v->IsNumber())
                ++set;
            else if (auto *m = arr(member((*st)[i], "missing")))
                for (auto &k : m->GetArray())
                    if (const auto key = text_of(&k); (", " + unset + ", ").find(", " + key + ", ") == std::string::npos)
                        unset += (unset.empty() ? "" : ", ") + key;
        if (n && !set)
        {
            flow(note, {p.x + px, p.y + py}, w - 2 * px, L(u, "finding_line"), C(u, "ink"),
                 "This weapon sets none of the charted stat keys" + (unset.empty() ? std::string() : ": " + unset), true);
            ImGui::EndChild();
            return;
        }
        for (unsigned i = 0; i < n && cw > 1; ++i)
        {
            ImGui::SetCursorScreenPos(
                {p.x + px + float(i / per) * (cw + gap), p.y + py + float(i % per) * L(u, "stat_row_h")});
            stat_row(u, (*st)[i], cw);
        }
        if (curves)
        {
            const float ch = (h - py - L(u, "stats_pad_bottom")) / float(cv->Size());
            for (unsigned i = 0; i < cv->Size(); ++i)
                curve_box(u, (*cv)[i], {q.x - px - curveW, p.y + py + float(i) * ch}, curveW, ch);
        }
    }
    else if (running(u, Kind::Stats))
        plate::text(note, {p.x + px, p.y + py}, L(u, "finding_line"), C(u, "ink"), "Computing stats");
    ImGui::EndChild();
}

// ---------------------------------------------------------------- keys table, weapon file and validation
std::string changed_by(const V &r)
{
    std::string out;
    if (auto *c = arr(member(r, "changed_by")))
        for (auto &x : c->GetArray())
            out += (out.empty() ? "" : "  ") + text_of(member(x, "mod")) + " " + vtext(member(x, "raw"));
    return out;
}
bool key_matches(const V &r, const std::string &filter)
{
    if (filter.empty())
        return true;
    const auto f = lower(filter);
    return lower(text_of(member(r, "key"))).find(f) != std::string::npos ||
           lower(vtext(member(r, "value"))).find(f) != std::string::npos ||
           lower(changed_by(r)).find(f) != std::string::npos;
}
bool applied(const Ui &u, const std::string &mod)
{
    return std::find(u.applied.begin(), u.applied.end(), mod) != u.applied.end();
}
/* A value typed straight onto the page: no frame, the given type and colour. Returns true when the edit is done. */
bool bare_input(const Ui &u, const char *id, std::string &buf, const Type &t, ImU32 c, float w, float h)
{
    ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    ImGui::PushStyleColor(ImGuiCol_InputTextCursor, c);
    ImGui::PushFont(t.font, t.size);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {0, std::max(0.f, (h - ImGui::GetFontSize()) * .5f)});
    ImGui::SetNextItemWidth(w);
    ImGui::InputText(id, &buf);
    const bool committed = ImGui::IsItemDeactivatedAfterEdit();
    ImGui::PopStyleVar(2);
    ImGui::PopFont();
    ImGui::PopStyleColor(3);
    return committed;
}
void value_cell(Ui &u, State &s, const V &r, const std::string &key, float rh)
{
    const std::string id = "k:" + key, value = vtext(member(r, "value"));
    auto it = u.edits.find(id);
    std::string buf = it == u.edits.end() ? value : it->second;
    const bool committed = bare_input(u, "##v", buf, T(u, "mono"), C(u, "value"), -FLT_MIN, rh);
    RSR_TUT_TARGET_N("rearmory.key.", key);
    if (ImGui::IsItemActivated())
        u.selKey = key;
    if (committed)
    {
        u.edits[id] = buf;
        if (buf != value)
            set_key(u, s, key, buf);
    }
    else if (ImGui::IsItemActive())
        u.edits[id] = buf;
}
/* The mods that change a key, one chip each; hover lists them all when the column is too narrow. */
void changed_chips(const Ui &u, const V &r, float rh)
{
    auto *c = arr(member(r, "changed_by"));
    if (!c || c->Empty())
        return;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    float x = p.x;
    std::string all;
    for (auto &m : c->GetArray())
    {
        const auto mod = text_of(member(m, "mod"));
        const auto text = mod + " " + vtext(member(m, "raw"));
        chip(u, {x, p.y + (rh - L(u, "chip_h")) * .5f}, text, applied(u, mod));
        x += chip_w(u, text) + L(u, "chip_gap");
        all += (all.empty() ? "" : "\n") + text;
    }
    ImGui::Dummy({std::max(1.f, w), rh});
    if (x - L(u, "chip_gap") > p.x + w)
        tip(all);
}
/* The page's table look: header row from the view file's columns. True when the rows can follow (then EndTable);
   grid_end always. `lead` is the extra indent of the first column. */
bool grid_begin(Ui &u, const char *id, const V &cols, ImVec2 size, float &lead)
{
    const float hh = L(u, "table_head_h"), half = L(u, "cell_gap") * .5f;
    lead = std::max(0.f, L(u, "cell_pad") - half);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {half, 0});
    ImGui::PushStyleColor(ImGuiCol_TableBorderLight, C(u, "row_line"));
    ImGui::PushStyleColor(ImGuiCol_TableHeaderBg, C(u, "lower"));
    ImGui::PushStyleColor(ImGuiCol_TableRowBg, 0);
    ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, 0);
    ImGui::PushStyleColor(ImGuiCol_Header, C(u, "row_selected"));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, C(u, "row_hover"));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, C(u, "row_selected"));
    if (!ImGui::BeginTable(id, int(cols.Size()),
                          ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_Resizable |
                              ImGuiTableFlags_PadOuterX | ImGuiTableFlags_SizingStretchProp,
                          size))
        return false;
    ImGui::TableSetupScrollFreeze(0, 1);
    for (auto &c : cols.GetArray())
    {
        auto label = text_of(member(c, "label"));
        if (label.empty() && text_of(member(c, "field")) == "engine_known")
            label = target_text(u, "short");
        /* a column has a width in px or a share of what is left */
        const double px = num(member(c, "px"), 0);
        ImGui::TableSetupColumn(label.c_str(),
                                px > 0 ? ImGuiTableColumnFlags_WidthFixed : ImGuiTableColumnFlags_WidthStretch,
                                px > 0 ? float(px) * sc() : float(num(member(c, "flex"), 1)));
    }
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers, hh);
    {
        FontScope compact(T(u, "small"));
        ImGui::PushStyleColor(ImGuiCol_Text, C(u, "dim"));
        for (unsigned c = 0; c < cols.Size(); ++c)
        {
            ImGui::TableSetColumnIndex(int(c));
            ImGui::SetCursorPos({ImGui::GetCursorPosX() + (c ? 0.f : lead),
                                 ImGui::GetCursorPosY() + (hh - ImGui::GetFontSize()) * .5f});
            ImGui::TableHeader(ImGui::TableGetColumnName(int(c)));
        }
        ImGui::PopStyleColor();
    }
    return true;
}
void grid_end()
{
    ImGui::PopStyleColor(7);
    ImGui::PopStyleVar();
}
/* The selectable of a whole row, with the accent edge while it is selected. */
bool row_select(const Ui &u, bool on, ImVec2 p, float rh)
{
    const bool hit = ImGui::Selectable("##row", on, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap,
                                       {0, rh});
    if (on)
    {
        const ImVec2 a = ImGui::GetItemRectMin();
        rect({a.x, p.y}, {a.x + L(u, "row_edge"), p.y + rh}, C(u, "accent"));
    }
    return hit;
}
void keys_table(Ui &u, State &s, ImVec2 size)
{
    auto *cols = arr(cf(u, "key_columns"));
    auto *eff = u.hasDoc ? rows(u.doc, "effective") : nullptr;
    if (!cols || cols->Empty() || !eff)
        return;
    u.list.show(u.project + "\n" + u.keyFilter);
    std::vector<unsigned> shown;
    std::vector<std::string> keys;
    for (unsigned i = 0; i < eff->Size(); ++i)
    {
        auto key = text_of(member((*eff)[i], "key"));
        if (u.list.keep(key, key_matches((*eff)[i], u.keyFilter)))
        {
            shown.push_back(i);
            keys.push_back(std::move(key));
        }
    }
    const float rh = L(u, "table_row_h");
    float lead = 0;
    if (grid_begin(u, "##ra-key-table", *cols, size, lead))
    {
        u.list.anchor(std::move(keys), rh, L(u, "table_head_h"));
        const auto mono = T(u, "mono"), compact = T(u, "small");
        ImGuiListClipper clip;
        clip.Begin(int(shown.size()), rh);
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const auto &r = (*eff)[shown[size_t(i)]];
                const auto key = text_of(member(r, "key"));
                ImGui::TableNextRow(0, rh);
                ImGui::PushID(key.c_str());
                for (unsigned c = 0; c < cols->Size(); ++c)
                {
                    ImGui::TableSetColumnIndex(int(c));
                    const auto f = text_of(member((*cols)[c], "field"));
                    if (!c)
                        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + lead);
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    if (f == "value")
                        value_cell(u, s, r, key, rh);
                    else if (f == "key")
                    {
                        const float right = p.x + ImGui::GetContentRegionAvail().x;
                        if (row_select(u, key == u.selKey, p, rh))
                            u.selKey = key;
                        plate::text(mono, p, rh, C(u, "key"), key);
                        if (p.x + plate::width(mono, key) > right)
                            tip(key);
                    }
                    else if (f == "changed_by")
                        changed_chips(u, r, rh);
                    else if (f == "engine_known")
                    {
                        auto *k = member(r, "engine_known");
                        if (auto *m = k && k->IsBool() ? obj(cf(u, "engine_known")) : nullptr)
                            if (auto *e = obj(member(*m, k->GetBool() ? "true" : "false")))
                                plate::text(compact, p, rh, tone_of(u, text_of(member(*e, "tone"))),
                                            text_of(member(*e, "label")));
                    }
                    else
                        plate::text(compact, p, rh, C(u, "text"), vtext(member(r, f.c_str())));
                }
                ImGui::PopID();
            }
        ImGui::EndTable();
    }
    grid_end();
}
/* One line per finding: level, then its message. */
void finding_rows(const Ui &u, const V &findings)
{
    const float lw = L(u, "finding_level_w"), px = L(u, "finding_pad_x"), py = L(u, "finding_pad_y"),
                line = L(u, "finding_line");
    const auto body = T(u, "finding"), strong = T(u, "finding_level");
    const float w = ImGui::GetContentRegionAvail().x;
    for (auto &x : findings.GetArray())
    {
        const auto level = text_of(member(x, "level"));
        const auto label = level_text(u, level, "label");
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float indent = std::max(lw, plate::width(strong, label) + L(u, "cell_gap"));
        plate::text(strong, {p.x + px, p.y + py}, line, tone_of(u, level_text(u, level, "tone")), label);
        const float h = 2 * py + std::max(line, flow(body, {p.x + px + indent, p.y + py}, w - 2 * px - indent, line,
                                                     C(u, "text"), text_of(member(x, "message")), true));
        hline(p.x, p.x + w, p.y + h, C(u, "row_line"));
        ImGui::Dummy({w, h});
    }
}
void findings_list(const Ui &u, const char *id, ImVec2 size, const V &findings)
{
    ImGui::BeginChild(id, size, 0, 0);
    finding_rows(u, findings);
    ImGui::EndChild();
}
void validation(Ui &u, ImVec2 size)
{
    ImGui::BeginChild("##ra-log", size, 0, 0);
    RSR_TUT_TARGET_RECT("rearmory.validation", ImGui::GetWindowPos(),
                        ImVec2(ImGui::GetWindowPos().x + size.x, ImGui::GetWindowPos().y + size.y));
    const float px = L(u, "finding_pad_x"), py = L(u, "finding_pad_y"), line = L(u, "finding_line");
    const auto body = T(u, "finding");
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    if (auto *f = u.hasValid ? rows(u.valid, "findings") : nullptr)
        finding_rows(u, *f);
    else if (running(u, Kind::Validate))
        plate::text(body, {at.x + px, at.y + py}, line, C(u, "dim"), "Checking");
    else if (u.hasDoc)
        flow(body, {at.x + px, at.y + py}, w - 2 * px, line, C(u, "dim"),
             "Validate checks references, bases, engine keys and mods");
    ImGui::EndChild();
}
/* ---- weapon tables: the files the engine reads beside the weapon file (`rearmory table`, weapon_tables.json) ---- */
void load_table(Ui &u, State &s)
{
    u.tableStale = false;
    u.tableGame = game_root_text(s);
    std::vector<std::string> a{"rearmory", "table"};
    if (!u.project.empty())
        a.push_back(u.project);
    if (!u.tableId.empty())
        a.insert(a.end(), {"--table", u.tableId});
    if (!u.tableRecord.empty() && u.tableByFile)
        a.insert(a.end(), {"--record", u.tableRecord});
    if (!u.tableGame.empty())
        a.insert(a.end(), {"--game", u.tableGame});
    start(u, s, Kind::Table, "Weapon table", std::move(a));
}
/* One edit of the project's copy; the first edit of a table copies the game's file into the project. */
void table_edit(Ui &u, State &s, const std::vector<std::pair<const char *, std::string>> &op)
{
    rapidjson::StringBuffer b;
    rapidjson::Writer<rapidjson::StringBuffer> w(b);
    w.StartArray();
    w.StartObject();
    for (auto &[key, value] : op)
    {
        w.Key(key);
        w.String(value.c_str(), rapidjson::SizeType(value.size()));
    }
    w.EndObject();
    w.EndArray();
    const auto file = fresh(u, "table", ".json");
    write(file, b.GetString());
    std::vector<std::string> a{"rearmory", "table-edit", u.project, "--table", u.tableId, "--ops", path_text(file, false)};
    if (auto g = game_root_text(s); !g.empty())
        a.insert(a.end(), {"--game", g});
    start(u, s, Kind::TableEdit, "Edit " + text_of(member(u.table, "label")), std::move(a));
}
bool table_names(const Ui &u) // a name list: every record is one row
{
    return text_of(member(u.table, "kind")) == "names";
}
const V *table_record(const Ui &u)
{
    if (auto *r = u.hasTable ? rows(u.table, "records") : nullptr)
        for (auto &x : r->GetArray())
            if (text_of(member(x, "id")) == u.tableRecord)
                return &x;
    return nullptr;
}
void take_table(Ui &u, J &d)
{
    u.table.Swap(d);
    u.hasTable = true;
    u.tableId = text_of(member(u.table, "table"));
    u.tableByFile = false;
    for (auto it = u.edits.begin(); it != u.edits.end();)
        it = it->first.rfind("t:", 0) == 0 ? u.edits.erase(it) : std::next(it);
    if (auto *r = rows(u.table, "records"); r && !table_names(u))
    {
        if (!table_record(u))
            u.tableRecord = text_of(member(u.table, "selected"));
        if (!table_record(u) && !r->Empty())
            u.tableRecord = text_of(member((*r)[0], "id"));
        /* only the open record of such a table carries rows; picking another one reads its file */
        for (auto &x : r->GetArray())
            u.tableByFile = u.tableByFile || !member(x, "rows");
    }
}
/* Pellet spread or recoil path, both axes at one scale: a dot per shot and the random area around it. */
void pattern_plot(const Ui &u, const V &pts, ImVec2 p, float w, float h, bool path)
{
    auto *d = ImGui::GetWindowDrawList();
    const auto type = T(u, "mono_small");
    const float pad = L(u, "cell_pad"), dot = L(u, "curve_line"), line = L(u, "finding_line");
    /* positive pitch turns the view down; a spread's second number is up */
    const double up = path ? -1 : 1;
    double x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    for (auto &q : pts.GetArray())
    {
        const double x = num(member(q, "x")), y = up * num(member(q, "y")), rx = std::abs(num(member(q, "rx"))),
                     ry = std::abs(num(member(q, "ry")));
        x0 = std::min(x0, x - rx), x1 = std::max(x1, x + rx);
        y0 = std::min(y0, y - ry), y1 = std::max(y1, y + ry);
    }
    const double span = std::max(x1 - x0, y1 - y0);
    const float iw = w - 2 * pad, ih = h - 2 * pad - line;
    if (!(span > 0) || iw <= 0 || ih <= 0)
        return;
    const double k = std::min(iw / std::max(x1 - x0, span * 1e-6), ih / std::max(y1 - y0, span * 1e-6));
    const float cx = p.x + w * .5f, cy = p.y + pad + ih * .5f;
    auto at = [&](double x, double y) {
        return ImVec2{cx + float((x - (x0 + x1) * .5) * k), cy - float((y - (y0 + y1) * .5) * k)};
    };
    d->PushClipRect(p, {p.x + w, p.y + h}, true);
    const ImVec2 zero = at(0, 0);
    hline(p.x + pad, p.x + w - pad, zero.y, C(u, "row_line"));
    rect({zero.x, p.y + pad}, {zero.x + sc(), p.y + pad + ih}, C(u, "row_line"));
    std::vector<ImVec2> trail{zero};
    for (auto &q : pts.GetArray())
    {
        const double x = num(member(q, "x")), y = up * num(member(q, "y")), rx = std::abs(num(member(q, "rx"))),
                     ry = std::abs(num(member(q, "ry")));
        if (rx > 0 || ry > 0)
            rect(at(x - rx, y + ry), at(x + rx, y - ry), C(u, "curve_fill"));
        trail.push_back(at(x, y));
    }
    if (path)
        d->AddPolyline(trail.data(), int(trail.size()), C(u, "dim"), 0, sc());
    for (size_t i = 1; i < trail.size(); ++i)
        d->AddCircleFilled(trail[i], dot, C(u, "curve_line"));
    /* scale bar */
    if (const double step = tick_step(iw / k, iw, L(u, "curve_tick_least")); step > 0)
    {
        const float y = p.y + h - line, x = p.x + pad, len = float(step * k);
        rect({x, y + line * .5f}, {x + len, y + line * .5f + sc()}, C(u, "dim"));
        plate::text(type, {x + len + L(u, "cell_gap"), y}, line, C(u, "dim"), fmt(step) + (step == 1 ? " degree" : " degrees"));
    }
    d->PopClipRect();
}
/* A cell the user can type in when the project is open; plain text otherwise. */
bool table_cell(Ui &u, const std::string &id, const std::string &value, bool editable, float rh, std::string &out)
{
    if (!editable)
    {
        plate::text(T(u, "mono"), ImGui::GetCursorScreenPos(), rh, C(u, "text"), value);
        return false;
    }
    auto it = u.edits.find(id);
    out = it == u.edits.end() ? value : it->second;
    const bool committed = bare_input(u, "##v", out, T(u, "mono"), C(u, "value"), -FLT_MIN, rh);
    if (committed || ImGui::IsItemActive())
        u.edits[id] = out;
    return committed && out != value;
}
void table_rows(Ui &u, State &s, ImVec2 size, bool editable)
{
    const bool names = table_names(u);
    auto *cols = arr(cf(u, names ? "table_name_columns" : "table_columns"));
    auto *record = names ? nullptr : table_record(u);
    auto *list = names ? rows(u.table, "records") : record ? rows(*record, "rows") : nullptr;
    if (!cols || cols->Empty() || !list)
        return;
    u.tableList.show(u.project + "\n" + u.tableId + "\n" + (names ? std::string() : u.tableRecord) + "\n" + u.keyFilter);
    std::vector<unsigned> shown;
    std::vector<std::string> keys;
    const char *title = names ? "name" : "key";
    const auto wanted = lower(u.keyFilter);
    for (unsigned i = 0; i < list->Size(); ++i)
    {
        const auto &r = (*list)[i];
        auto id = text_of(member(r, "id"));
        const bool match = wanted.empty() || lower(text_of(member(r, title)) + "\n" + vtext(member(r, "value"))).find(wanted) != std::string::npos;
        if (u.tableList.keep(id, match))
        {
            shown.push_back(i);
            keys.push_back(std::move(id));
        }
    }
    const float rh = L(u, "table_row_h");
    float lead = 0;
    if (grid_begin(u, "##ra-weapon-table", *cols, size, lead))
    {
        u.tableList.anchor(std::move(keys), rh, L(u, "table_head_h"));
        const auto mono = T(u, "mono"), compact = T(u, "small");
        ImGuiListClipper clip;
        clip.Begin(int(shown.size()), rh);
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const auto &r = (*list)[shown[size_t(i)]];
                const auto id = text_of(member(r, "id"));
                ImGui::TableNextRow(0, rh);
                ImGui::PushID(id.c_str());
                for (unsigned c = 0; c < cols->Size(); ++c)
                {
                    ImGui::TableSetColumnIndex(int(c));
                    ImGui::PushID(int(c));
                    const auto f = text_of(member((*cols)[c], "field"));
                    if (!c)
                        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + lead);
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    const float right = p.x + ImGui::GetContentRegionAvail().x;
                    std::string typed;
                    if (!c)
                    {
                        if (row_select(u, id == u.tableRow, p, rh))
                            u.tableRow = id;
                        const auto text = vtext(member(r, f.c_str()));
                        plate::text(mono, p, rh, C(u, "key"), text);
                        if (p.x + plate::width(mono, text) > right)
                            tip(text);
                    }
                    else if (f == "name")
                    {
                        if (table_cell(u, "t:n:" + id, text_of(member(r, "name")), editable, rh, typed))
                            table_edit(u, s, {{"op", "rename"}, {"record", id}, {"name", typed}});
                    }
                    else if (f == "value" && (!names || member(r, "value")))
                    {
                        if (table_cell(u, "t:v:" + id, vtext(member(r, "value")), editable, rh, typed))
                            names ? table_edit(u, s, {{"op", "set"}, {"record", id}, {"value", typed}})
                                  : table_edit(u, s, {{"op", "set"}, {"record", u.tableRecord}, {"key", text_of(member(r, "key"))}, {"value", typed}});
                    }
                    else if (auto *used = arr(member(r, f.c_str())))
                    {
                        std::string text, all;
                        for (auto &x : used->GetArray())
                        {
                            text += (text.empty() ? "" : ", ") + text_of(&x);
                            all += (all.empty() ? "" : "\n") + text_of(&x);
                        }
                        plate::text(compact, p, rh, C(u, "dim"), text);
                        ImGui::Dummy({std::max(1.f, right - p.x), rh});
                        if (p.x + plate::width(compact, text) > right)
                            tip(all);
                    }
                    else
                        plate::text(compact, p, rh, C(u, "dim"), vtext(member(r, f.c_str())));
                    ImGui::PopID();
                }
                ImGui::PopID();
            }
        ImGui::EndTable();
    }
    grid_end();
}
/* Pickers and actions of the open table: one line, more when the panel is too narrow for it. */
void table_bar(Ui &u, State &s, float w, bool editable)
{
    const ButtonLook compact{"plain", true}, pick{"plain", true, true};
    const float cp = L(u, "cell_pad"), gap = L(u, "cell_gap");
    float y = ImGui::GetCursorPosY() + gap;
    const bool names = table_names(u), busy = running(u, Kind::TableEdit) || running(u, Kind::Table);
    const auto body = T(u, "field_body");
    auto popup_fit = [] {
        ImGui::SetNextWindowSizeConstraints({0, 0}, {FLT_MAX, ImGui::GetMainViewport()->WorkSize.y * .5f});
    };
    auto after = [&] { return ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + gap; };
    auto next = [&](float width) { // beside the last button, or on a row of its own when the panel is narrow
        if (after() + width + cp <= w)
            return ImGui::SameLine();
        y += L(u, "button_small_h") + gap;
        ImGui::SetCursorPos({cp, y});
    };
    ImGui::SetCursorPos({cp, y});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, 0});
    if (button(u, text_of(member(u.table, "label")) + "##table", true, pick))
        ImGui::OpenPopup("##ra-tables");
    RSR_TUT_CONTROL("rearmory.table");
    popup_fit();
    if (popup_begin(u, "##ra-tables"))
    {
        FontScope font(body);
        if (auto *t = arr(member(u.table, "tables")))
            for (auto &x : t->GetArray())
                if (const auto id = text_of(member(x, "id"));
                    ImGui::Selectable(text_of(member(x, "label")).c_str(), id == u.tableId) && id != u.tableId)
                {
                    u.tableId = id;
                    u.tableRecord.clear();
                    u.tableRow.clear();
                    u.adding = false;
                    u.tableStale = true;
                }
        popup_end();
    }
    if (!names)
    {
        auto *record = table_record(u);
        const auto one = text_of(member(u.table, "one"));
        const auto open = (record ? text_of(member(*record, "name")) : one) + "##record";
        next(button_w(u, open, pick));
        if (button(u, open, true, pick))
        {
            u.tableName.clear();
            ImGui::OpenPopup("##ra-records");
        }
        RSR_TUT_CONTROL("rearmory.table_record");
        popup_fit();
        if (popup_begin(u, "##ra-records"))
        {
            if (editable)
            {
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, L(u, "sources_pad_y")});
                field(u, "##record-name", u.tableName, L(u, "filter_w"), kInputMono, {}, false, "New name");
                ImGui::SameLine();
                const bool named = !u.tableName.empty() && record && !busy;
                if (button(u, "Add copy##record", named, {"primary", true}))
                {
                    table_edit(u, s, {{"op", "add"}, {"name", u.tableName}, {"copy_of", u.tableRecord}});
                    ImGui::CloseCurrentPopup();
                }
                tip("Copy the open " + one + " under the new name");
                ImGui::SameLine();
                if (button(u, "Rename##record", named, compact))
                {
                    table_edit(u, s, {{"op", "rename"}, {"record", u.tableRecord}, {"name", u.tableName}});
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (button(u, "Delete##record", record && !busy, compact))
                {
                    table_edit(u, s, {{"op", "delete"}, {"record", u.tableRecord}});
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopStyleVar();
            }
            FontScope font(body);
            if (auto *r = rows(u.table, "records"))
                for (auto &x : r->GetArray())
                {
                    const auto id = text_of(member(x, "id"));
                    if (ImGui::Selectable((text_of(member(x, "name")) + "##" + id).c_str(), id == u.tableRecord) && id != u.tableRecord)
                    {
                        u.tableRecord = id;
                        u.tableRow.clear();
                        u.tableStale = u.tableByFile;
                    }
                }
            popup_end();
        }
    }
    next(button_w(u, "Remove row##table", compact));
    if (button(u, "Remove row##table", editable && !busy && !u.tableRow.empty(), compact))
    {
        const V *hit = nullptr;
        if (auto *r = names ? rows(u.table, "records") : table_record(u) ? rows(*table_record(u), "rows") : nullptr)
            for (auto &x : r->GetArray())
                if (text_of(member(x, "id")) == u.tableRow)
                    hit = &x;
        if (hit && names)
            table_edit(u, s, {{"op", "delete"}, {"record", u.tableRow}});
        else if (hit)
            table_edit(u, s, {{"op", "remove"}, {"record", u.tableRecord}, {"key", text_of(member(*hit, "key"))}});
        u.tableRow.clear();
    }
    tip(editable ? "Remove the selected row" : "Open a weapon project to edit its tables");
    /* right group */
    auto *found = rows(u.table, "findings");
    const int n = found ? int(found->Size()) : 0;
    const std::string problems = n == 1 ? "1 finding##table" : std::to_string(n) + " findings##table";
    const auto *file = obj(member(u.table, "file"));
    const bool own = file && text_of(member(*file, "origin")) == "project";
    const float right = button_w(u, problems, compact) + button_w(u, "Use game file##table", compact) +
                        button_w(u, "Apply in running game##table", compact) + 2 * gap;
    const bool together = after() + right + cp <= w;
    if (together)
        right_align(u, right, "cell_pad");
    else
        next(button_w(u, problems, compact));
    if (button(u, problems, n > 0, {u.tableFindings && n > 0 ? "primary" : "plain", true}))
        u.tableFindings = !u.tableFindings;
    RSR_TUT_CONTROL("rearmory.table_findings");
    next(button_w(u, "Use game file##table", compact));
    if (button(u, "Use game file##table", own && !busy, compact))
        ImGui::OpenPopup("##ra-table-revert");
    tip(file ? own ? "This project has its own copy: " + text_of(member(*file, "path")) : "Read from the game: " + text_of(member(*file, "path"))
             : std::string());
    if (popup_begin(u, "##ra-table-revert"))
    {
        line_text(u, "field_body", C(u, "text"), "Delete this project's copy and its changes?", L(u, "button_small_h"));
        if (button(u, "Delete copy##table", !busy, {"primary", true}))
        {
            table_edit(u, s, {{"op", "revert"}, {"record", u.tableRecord}});
            u.tableRecord.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (button(u, "Cancel##revert", true, compact))
            ImGui::CloseCurrentPopup();
        popup_end();
    }
    next(button_w(u, "Apply in running game##table", compact));
    const auto *reload = obj(member(u.table, "reload"));
    const auto restart = reload ? text_of(member(*reload, "restart")) : std::string();
    if (button(u, "Apply in running game##table", reload && restart.empty(), compact))
        ImGui::OpenPopup("##ra-table-reload");
    RSR_TUT_CONTROL("rearmory.table_reload");
    tip(restart);
    if (popup_begin(u, "##ra-table-reload"))
    {
        auto commands = [&](const char *label, const char *side) {
            std::string text;
            if (auto *c = arr(member(*reload, side)))
                for (auto &x : c->GetArray())
                    text += (text.empty() ? "" : "; ") + text_of(&x);
            if (text.empty())
                return;
            if (button(u, label, true, compact))
                ImGui::SetClipboardText(text.c_str());
            tip(text);
        };
        if (reload)
        {
            commands("Copy server commands##table", "server");
            commands("Copy client commands##table", "client");
            for (const char *k : {"paste", "note"})
                if (const auto text = text_of(member(*reload, k)); !text.empty())
                    line_text(u, "small", C(u, "dim"), text, L(u, "finding_line"));
        }
        popup_end();
    }
    ImGui::PopStyleVar();
    ImGui::SetCursorPos({0, y + L(u, "button_small_h") + gap});
    ImGui::Dummy({0, 0});
    hline(ImGui::GetWindowPos().x, ImGui::GetWindowPos().x + w, ImGui::GetCursorScreenPos().y, C(u, "row_line"));
}
void tables_body(Ui &u, State &s, ImVec2 size)
{
    if (!u.hasTable)
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (running(u, Kind::Table))
            plate::text(T(u, "finding"), {at.x + L(u, "finding_pad_x"), at.y + L(u, "finding_pad_y")}, L(u, "finding_line"),
                        C(u, "dim"), "Reading");
        return;
    }
    if (auto *f = rows(u.table, "findings"); u.tableFindings && f && !f->Empty())
    {
        findings_list(u, "##ra-table-findings", size, *f);
        return;
    }
    const auto plot = text_of(member(u.table, "plot"));
    const auto *record = table_record(u);
    const auto *pts = record ? arr(member(*record, "points")) : nullptr;
    const float side = pts && !pts->Empty() ? std::min(size.y, size.x * .5f) : 0;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    table_rows(u, s, {std::max(1.f, size.x - side), size.y}, flag(u.table, "editable"));
    if (side > 0)
        pattern_plot(u, *pts, {at.x + size.x - side, at.y}, side, size.y, plot == "path");
}
void lower_panel(Ui &u, State &s, float w, float h)
{
    ImGui::BeginChild("##ra-lower", {w, h}, 0, ImGuiWindowFlags_NoScrollbar);
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        rect(p, {p.x + w, p.y + h}, C(u, "lower"));
    }
    const ButtonLook compact{"plain", true};
    head_begin(u, "##ra-keys-head", "lower_head_h", C(u, "raised"), "lower_pad", "tab_h");
    if (tab(u, "All keys", u.lowerTab == 0))
        u.lowerTab = 0;
    RSR_TUT_CONTROL("rearmory.tab.keys");
    ImGui::SameLine();
    if (tab(u, u.textDirty ? "Weapon file *###wf" : "Weapon file###wf", u.lowerTab == 1))
        u.lowerTab = 1;
    RSR_TUT_CONTROL("rearmory.tab.file");
    ImGui::SameLine();
    const auto levels = level_counts(u);
    int found = 0;
    std::string worst;
    for (auto &l : levels)
    {
        if (l.n && worst.empty())
            worst = l.tone;
        found += l.n;
    }
    if (tab(u, "Validation", u.lowerTab == 2, found ? std::to_string(found) : std::string(), tone_of(u, worst)))
        u.lowerTab = 2;
    RSR_TUT_CONTROL("rearmory.tab.validation");
    ImGui::SameLine();
    if (tab(u, "Tables", u.lowerTab == 3))
        u.lowerTab = 3;
    RSR_TUT_CONTROL("rearmory.tab.tables");
    const bool tables = u.lowerTab == 3, tableEdit = tables && u.hasTable && flag(u.table, "editable");
    if (tables && (u.tableStale || u.tableGame != game_root_text(s)) && !running(u, Kind::TableEdit))
        load_table(u, s);
    const float inset = (L(u, "lower_head_h") - L(u, "button_small_h")) * .5f;
    if (u.lowerTab == 2)
    {
        const auto t = T(u, "small");
        const float gap = L(u, "cell_gap");
        float need = 0;
        for (auto &l : levels)
            need += plate::width(t, std::to_string(l.n) + " " + l.text) + gap;
        if (need > 0)
        {
            if (!head_wrap(u, "##ra-keys-head2", need - gap, "lower_head_h", C(u, "raised"), "cell_pad", "tab_h"))
                right_align(u, need - gap, "cell_pad");
            ImVec2 p = ImGui::GetCursorScreenPos();
            p.y = ImGui::GetWindowPos().y;
            for (auto &l : levels)
            {
                const auto text = std::to_string(l.n) + " " + l.text;
                plate::text(t, p, L(u, "lower_head_h"), l.n ? tone_of(u, l.tone) : C(u, "dim"), text);
                p.x += plate::width(t, text) + gap;
            }
            ImGui::Dummy({need - gap, 1});
        }
    }
    else
    {
        /* the filter gives way first when the panel is narrow, down to its hint; then both take a strip of their own */
        const float gap = L(u, "head_gap"), add = button_w(u, tables ? "Add row##keys" : "Add key##keys", compact);
        const char *hint = tables ? "Filter rows" : "Filter keys";
        const float least = std::min(L(u, "filter_w"), plate::width(T(u, kInput.type), hint) + 2 * L(u, "field_pad"));
        const bool wrapped = head_wrap(u, "##ra-keys-head2", least + gap + add, "lower_head_h", C(u, "raised"), "lower_pad");
        const float used = wrapped ? L(u, "lower_pad") - gap : ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x;
        const float free = std::max(1.f, w - used - add - 2 * gap - L(u, "lower_pad")),
                    fw = wrapped ? free : std::min(L(u, "filter_w"), free);
        if (!wrapped)
            right_align(u, fw + gap + add, "lower_pad");
        ImGui::SetCursorPosY(inset);
        field(u, "##filter", u.keyFilter, fw, kInput, {}, false, hint);
        RSR_TUT_STRING("rearmory.key_filter", &u.keyFilter);
        ImGui::SameLine();
        ImGui::SetCursorPosY(inset);
        if (button(u, tables ? "Add row##keys" : "Add key##keys", tables ? tableEdit : u.hasDoc, compact))
        {
            u.adding = u.focusAdd = !u.adding;
            u.lowerTab = tables ? 3 : 0;
        }
        RSR_TUT_CONTROL("rearmory.add_key");
    }
    head_end();
    if (tables && u.hasTable)
        table_bar(u, s, w, tableEdit);
    if (u.adding && u.lowerTab != 2 && (!tables || tableEdit))
    {
        /* a name list takes a name only; a pattern takes a line without a key as its next shot */
        const bool names = tables && table_names(u), next = tables && !text_of(member(u.table, "entry_prefix")).empty();
        /* inline add row: key and value, Enter or Add commits, Escape closes */
        const float cp = L(u, "cell_pad"), gap = L(u, "cell_gap"), y = ImGui::GetCursorPosY() + gap;
        ImGui::SetCursorPos({cp, y});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, 0});
        const float fw =
            (w - 2 * cp - 3 * gap - button_w(u, "Add##key", compact) - button_w(u, "Cancel##key", compact)) * .5f;
        focus_opened(u.focusAdd);
        field(u, "##addk", u.addKey, fw, kInputMono, {}, false, names ? "Name" : next ? "Key, or empty for the next shot" : "Key");
        bool enter = ImGui::IsItemDeactivated() && entered();
        RSR_TUT_STRING("rearmory.new_key", &u.addKey);
        ImGui::SameLine();
        if (!names)
        {
            field(u, "##addv", u.addValue, fw, kInputMono, {}, false, "Value");
            enter = enter || (ImGui::IsItemDeactivated() && entered());
            RSR_TUT_STRING("rearmory.new_value", &u.addValue);
            ImGui::SameLine();
        }
        const bool full = !u.addKey.empty() || (next && !u.addValue.empty());
        if ((button(u, "Add##key", full, {"primary", true}) || enter) && full)
        {
            if (names)
                table_edit(u, s, {{"op", "add"}, {"name", u.addKey}});
            else if (tables && u.addKey.empty())
                table_edit(u, s, {{"op", "add_entry"}, {"record", u.tableRecord}, {"value", u.addValue}});
            else if (tables)
                table_edit(u, s, {{"op", "set"}, {"record", u.tableRecord}, {"key", u.addKey}, {"value", u.addValue}});
            else
                edit(u, s, "set", root_block(u) + "/" + u.addKey, &u.addValue);
            u.addKey.clear();
            u.addValue.clear();
            u.adding = false;
        }
        RSR_TUT_TARGET("rearmory.new_key_add");
        ImGui::SameLine();
        if (button(u, "Cancel##key", true, compact) || escaped())
            u.adding = false;
        RSR_TUT_CONTROL("rearmory.new_key_cancel");
        ImGui::PopStyleVar();
        ImGui::SetCursorPos({0, y + L(u, "button_small_h") + gap});
        ImGui::Dummy({0, 0});
    }
    const ImVec2 p = ImGui::GetCursorScreenPos(),
                 avail{w, std::max(1.f, ImGui::GetWindowPos().y + h - p.y)};
    if (u.lowerTab == 0)
    {
        RSR_TUT_TARGET_RECT("rearmory.keys", p, ImVec2(p.x + avail.x, p.y + avail.y));
        keys_table(u, s, avail);
    }
    else if (u.lowerTab == 2)
        validation(u, avail);
    else if (tables)
        tables_body(u, s, avail);
    else
    {
        FontScope mono(T(u, "mono"));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, C(u, "lower"));
        ImGui::PushStyleColor(ImGuiCol_Text, C(u, "key"));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {L(u, "text_pad_x"), L(u, "text_pad_y")});
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
        if (ImGui::InputTextMultiline("##text", &u.text, avail, ImGuiInputTextFlags_AllowTabInput))
            u.textDirty = true;
        RSR_TUT_TARGET("rearmory.text");
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
    }
    ImGui::EndChild();
}

// ---------------------------------------------------------------- inspector
const V *validation_ref(const Ui &u, const std::string &id)
{
    if (auto *r = u.hasValid ? rows(u.valid, "references") : nullptr)
        for (auto &x : r->GetArray())
            if (text_of(member(x, "id")) == id)
                return &x;
    return nullptr;
}
bool ref_error(const Ui &u, const std::string &id)
{
    auto *v = validation_ref(u, id);
    if (!v)
        return false;
    const auto st = text_of(member(*v, "status"));
    if (auto *e = arr(cf(u, "reference_status_error")))
        for (auto &x : e->GetArray())
            if (text_of(&x) == st)
                return true;
    return false;
}
std::string extension(const std::string &v)
{
    const auto dot = v.find_last_of('.');
    const auto slash = v.find_last_of("/\\");
    return dot == std::string::npos || (slash != std::string::npos && dot < slash) ? std::string()
                                                                                  : lower(v.substr(dot));
}
bool is_model(const Ui &u, const std::string &v)
{
    const auto e = extension(v);
    if (auto *m = arr(cf(u, "model_extensions")); m && !e.empty())
        for (auto &x : m->GetArray())
            if (lower(text_of(&x)) == e)
                return true;
    return false;
}
void ensure_bank(Ui &u, State &s)
{
    const auto bank = game_path(s, target_text(u, "audio_bank"));
    const auto key = path_text(bank, false);
    if (key != u.bankPath)
    {
        u.bankPath = key;
        u.events.clear();
        u.eventsRead = false;
        u.bankError.clear();
        u.bank = {};
        if (path_exists(bank))
            u.bank = std::async(std::launch::async, [bank] {
                         return std::shared_ptr<const Package>(std::make_shared<Package>(::rsr::open_audio_package(bank)));
                     }).share();
    }
    if (!u.eventsRead && u.bank.valid() && ready(u.bank))
    {
        u.eventsRead = true;
        try
        {
            const auto p = u.bank.get();
            for (size_t i = 0; i < p->assets.size(); ++i)
                if (p->assets[i].type == "miles_event")
                    u.events.emplace(lower(p->assets[i].name), i);
        }
        catch (const std::exception &e)
        {
            u.bankError = e.what();
        }
    }
}
void play_sound(Ui &u, const std::string &value)
{
    auto it = u.events.find(lower(value));
    if (it == u.events.end() || u.soundJob.valid())
        return;
    auto p = u.bank.get();
    const size_t index = it->second;
    u.soundJob = std::async(std::launch::async, [p, index] { return ::rsr::decode_miles_event(*p, p->assets.at(index)); });
}
void poll_sound(Ui &u)
{
    if (!u.soundJob.valid() || !ready(u.soundJob))
        return;
    try
    {
        auto clip = u.soundJob.get();
        if (!u.player)
            u.player = std::make_unique<::rsr::AudioPlayer>();
        u.player->stop();
        u.player->play(clip);
    }
    catch (const std::exception &e)
    {
        u.notice = std::string("Play: ") + e.what();
    }
}
/* Browse opens a list under the row: indexed game asset names with the value's extension, or the bank's sound
   events. */
void browse_button(Ui &u, const std::string &id, const std::string &key, const std::string &value, const ButtonLook &look)
{
    const auto ext = extension(value);
    const bool event = ext.empty() && u.events.count(lower(value));
    if (button(u, "Browse##" + id, !ext.empty() || event, look))
    {
        const bool open = u.browsing != id;
        u.browsing = open ? id : std::string();
        u.focusBrowse = open;
        u.browseFilter.clear();
        u.browseShown.clear();
        if (open && !ext.empty() && !u.names.count(ext))
            u.names[ext] = std::async(std::launch::async, [ext] {
                               const std::string_view sfx[] = {ext};
                               auto l = skit::scene_locator();
                               return l ? l->names_ending(sfx) : std::vector<std::string>();
                           }).share();
    }
    RSR_TUT_TARGET_N("rearmory.browse.", key);
    tip(!ext.empty() || event ? std::string() : "No indexed asset type or sound event matches this value");
}
void browse_list(Ui &u, State &s, const std::string &key, const std::string &value, float w)
{
    const auto ext = extension(value);
    const float h = L(u, "browse_h"), pad = L(u, "browse_pad"), line = L(u, "browse_line");
    const ImVec2 p = ImGui::GetCursorScreenPos(), q{p.x + w, p.y + h};
    ImGui::BeginChild("##browse", {w, h}, 0, ImGuiWindowFlags_NoScrollbar);
    rect(p, q, C(u, "field"), L(u, "field_radius"));
    ImGui::GetWindowDrawList()->AddRect(p, q, C(u, "field_active"), L(u, "field_radius"));
    ImGui::SetCursorPos({pad, pad});
    focus_opened(u.focusBrowse);
    field(u, "##bf", u.browseFilter, w - 2 * pad, kInput, {}, false, "Filter");
    ImGui::SetCursorPos({pad, 2 * pad + L(u, "button_small_h")});
    const auto names = ext.empty() ? u.names.end() : u.names.find(ext);
    const bool reading = !ext.empty() && (names == u.names.end() || !ready(names->second));
    if (reading)
        line_text(u, "small", C(u, "dim"), "Reading the ReSearch asset index", line);
    else
    {
        /* the matches are gathered once per filter, not once per frame */
        const auto f = lower(u.browseFilter), shown = "\n" + ext + "\n" + f;
        if (u.browseShown != shown)
        {
            u.browseShown = shown;
            u.browseMatches.clear();
            if (!ext.empty())
            {
                for (auto &n : names->second.get())
                    if (f.empty() || lower(n).find(f) != std::string::npos)
                        u.browseMatches.push_back(n);
            }
            else if (auto pack = u.bank.valid() && ready(u.bank) ? u.bank.get() : nullptr)
                for (auto &[n, i] : u.events)
                    if (f.empty() || n.find(f) != std::string::npos)
                        u.browseMatches.push_back(pack->assets[i].name);
        }
        std::string chosen;
        ImGui::BeginChild("##bl", {w - 2 * pad, h - 3 * pad - L(u, "button_small_h")});
        const auto mono = T(u, "mono");
        ImGui::PushStyleColor(ImGuiCol_Header, C(u, "accent"));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, C(u, "row_hover"));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, C(u, "accent"));
        ImGuiListClipper clip;
        clip.Begin(int(u.browseMatches.size()), line);
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const auto &n = u.browseMatches[size_t(i)];
                const bool on = lower(n) == lower(value);
                const ImVec2 a = ImGui::GetCursorScreenPos();
                const float room = ImGui::GetContentRegionAvail().x;
                ImGui::PushID(i);
                if (ImGui::Selectable("##n", on, 0, {0, line}))
                    chosen = n;
                ImGui::PopID();
                plate::text(mono, {a.x + pad, a.y}, line, C(u, on ? "strong" : "text"), n);
                if (plate::width(mono, n) + pad > room)
                    tip(n);
            }
        ImGui::PopStyleColor(3);
        ImGui::EndChild();
        if (!chosen.empty())
        {
            set_key(u, s, key, chosen);
            u.browsing.clear();
        }
    }
    if (escaped())
        u.browsing.clear();
    ImGui::EndChild();
}
void reference_row(Ui &u, State &s, const std::string &label, const std::string &key, const std::string &id,
                   const std::string &value, float w)
{
    const bool err = ref_error(u, id);
    ImGui::Dummy({0, L(u, "ref_top")});
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const auto compact = T(u, "small"), mono = T(u, "mono_small");
    const float lh = L(u, "ref_label_line"), gap = L(u, "ref_gap"), rh = L(u, "ref_h");
    const float keyW = plate::width(mono, key), keyX = std::max(p.x, p.x + w - keyW);
    plate::text_within(compact, p, lh, keyX - gap, C(u, err ? "err" : "label"), label);
    plate::text(mono, {keyX, p.y}, lh, C(u, "faint"), key);
    ImGui::Dummy({w, lh});
    if (err)
    {
        if (auto *v = validation_ref(u, id))
            tip(key + " is " + text_of(member(*v, "status")));
    }
    else if (plate::width(compact, label) + gap + keyW > w)
        tip(label + "\n" + key);
    const bool model = is_model(u, value), sound = !model && u.events.count(lower(value));
    const std::string act = model ? "Preview" : "Play";
    const ButtonLook look{"plain", true}, open{u.browsing == id ? "bone" : "plain", true};
    /* every model reference (any key) shows its real render; clicking it previews the model in the viewport */
    const float th = model ? L(u, "ref_picture_w") : 0, tg = model ? gap : 0;
    const float bw = button_w(u, act, look) + button_w(u, "Browse", open) + 2 * gap + th + tg;
    const ImVec2 r = ImGui::GetCursorScreenPos();
    if (model && thumb_box(u, s, ("##th" + id).c_str(), r, {th, rh}, u.project, value))
        u.override_ = value;
    ImGui::SetCursorScreenPos({r.x + th + tg, r.y});
    key_field(u, s, "r:" + id, key, value, w - bw, {}, kPath, err);
    ImGui::SameLine(0, gap);
    if (button(u, act + "##" + id, model || sound, look))
    {
        if (model)
            u.override_ = value;
        else
            play_sound(u, value);
    }
    RSR_TUT_TARGET_N("rearmory.act.", key);
    tip(model || sound                        ? std::string()
        : !path_exists(path_utf8(u.bankPath)) ? "No game audio bank under the game folder"
        : !u.eventsRead                       ? "Reading the game audio bank"
                                              : "Not a model file and not a sound event of the game audio bank");
    ImGui::SameLine(0, gap);
    browse_button(u, id, key, value, open);
    ImGui::SetCursorScreenPos({r.x, r.y + rh});
    ImGui::Dummy({w, 0});
    RSR_TUT_TARGET_RECT_N("rearmory.ref.", key, p, ImVec2(p.x + w, r.y + rh));
    if (u.browsing == id)
    {
        ImGui::Dummy({w, gap});
        browse_list(u, s, key, value, w);
    }
}
/* The weapon's tag: its file, where it came from, and its counts. */
void ticket(const Ui &u, float w)
{
    const float pad = L(u, "ins_pad"), strip = L(u, "ticket_strip_h"), band = L(u, "ticket_band_h"),
                cut = L(u, "ticket_cut"), low = L(u, "ticket_cut_low"), rule = L(u, "ticket_rule");
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const ImVec2 a{o.x + pad, o.y + L(u, "ticket_top")}, b{o.x + w - pad, a.y + strip + band};
    const float y = a.y + strip;
    plate::fill({a, {b.x - cut, a.y}, {b.x, a.y + cut}, {b.x, y}, {a.x, y}}, C(u, "bone"));
    paint(u, "ticket", {{a.x, y}, {b.x, y}, b, {a.x + low, b.y}, {a.x, b.y - low}}, {a.x, y}, b);
    /* gold rule with the 2 ticket notches; its left end follows the corner cut */
    const float gaps[] = {0, .74f, .75f, .76f, .77f, 1};
    for (int i = 0; i < 6; i += 2)
    {
        const float x0 = a.x + (b.x - a.x) * gaps[i], x1 = a.x + (b.x - a.x) * gaps[i + 1];
        plate::fill({{i ? x0 : a.x + low - rule, b.y - rule}, {x1, b.y - rule}, {x1, b.y}, {i ? x0 : a.x + low, b.y}},
                    C(u, "ticket_rule"));
    }
    const auto name = T(u, "ticket_file"), number = T(u, "ticket_count"), label = T(u, "ticket_label");
    const float sx = L(u, "ticket_strip_pad"), gap = L(u, "ticket_item_gap");
    std::string file = path_text(path_utf8(text_of(member(u.doc, "config"))).filename(), false);
    const std::string origin = open_row(u) ? origin_text(u, *open_row(u)) : std::string();
    const float ow = plate::width(name, origin), fx = a.x + sx, edge = b.x - L(u, "ticket_strip_right");
    ImGui::SetCursorScreenPos(a);
    ImGui::Dummy({b.x - a.x, strip});
    tip(u.project);
    const float ox = std::max(fx, edge - ow);
    plate::text_within(name, {ox, a.y}, strip, edge, C(u, "ink_dim"), origin);
    plate::text_within(name, {fx, a.y}, strip, ox - (origin.empty() ? 0.f : gap), C(u, "ink"), file);
    std::vector<std::pair<std::string, std::string>> items;
    if (const V *c = obj(member(u.doc, "counts")))
        for (const char *k : {"keys", "mods"})
            items.emplace_back(std::to_string(int(num(member(*c, k)))), k);
    for (auto &l : level_counts(u))
        if (l.n)
            items.emplace_back(std::to_string(l.n), l.text);
    float x = fx;
    for (auto &[n, t] : items)
    {
        const float nw = plate::width(number, n) + L(u, "ticket_label_gap"), tw = plate::width(label, t);
        if (x + nw + tw > b.x - sx)
            break; /* the Validation tab carries every count */
        plate::text(number, {x, y}, band - rule, C(u, "ticket_text"), n);
        plate::text(label, {x + nw, y}, band - rule, C(u, "ticket_text"), t);
        x += nw + tw + gap;
    }
    ImGui::SetCursorScreenPos({o.x, b.y});
    ImGui::Dummy({w, 0});
}
void inspector(Ui &u, State &s, float w, float h)
{
    ImGui::BeginChild("##ra-right", {w, h}, 0, ImGuiWindowFlags_NoScrollbar);
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        rect(p, {p.x + w, p.y + h}, C(u, "inspector"));
        vline(p.x + 1, p.y, p.y + h, C(u, "border"));
        RSR_TUT_TARGET_RECT("rearmory.inspector", p, ImVec2(p.x + w, p.y + h));
    }
    const float px = L(u, "ins_pad"), th = L(u, "tab_h");
    if (u.hasDoc)
        ticket(u, w);
    const float ty = ImGui::GetCursorPosY() + L(u, "tabs_pad_top");
    ImGui::SetCursorPos({px, ty});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {L(u, "head_gap"), 0});
    if (tab(u, "Stats", u.rightTab == 0))
        u.rightTab = 0;
    RSR_TUT_CONTROL("rearmory.tab.stats");
    ImGui::SameLine();
    if (tab(u, "References", u.rightTab == 1))
        u.rightTab = 1;
    RSR_TUT_CONTROL("rearmory.tab.references");
    if (u.rightTab == 0)
    {
        const float note = plate::width(T(u, "small"), "Base values"), used = ImGui::GetItemRectMax().x;
        if (used + L(u, "head_gap") + note + px <= ImGui::GetWindowPos().x + w)
        {
            right_align(u, note, "ins_pad");
            line_text(u, "small", C(u, "dim"), "Base values", th);
            tip("Fields show this weapon's own values; hover a field for the value with the ticked mods");
        }
    }
    ImGui::PopStyleVar();
    ensure_bank(u, s);
    ImGui::SetCursorPos({0, ty + th + L(u, "tabs_pad_bottom")});
    ImGui::BeginChild(u.rightTab ? "##ra-ins-refs" : "##ra-ins", {w, std::max(1.f, h - ImGui::GetCursorPosY())}, 0, 0);
    ImGui::SetCursorPosX(px);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {L(u, "row_gap"), 0});
    ImGui::BeginGroup();
    const float iw = ImGui::GetContentRegionAvail().x - px;
    const auto title = T(u, "group_title"), labels = T(u, "label"), values = T(u, "field");
    auto group = [&](const std::string &label, bool first) {
        if (!first)
            ImGui::Dummy({0, L(u, "group_top")});
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float gh = L(u, "group_h"), m = L(u, "group_mark"), my = p.y + (gh - m) * .5f;
        rect({p.x, my}, {p.x + m, my + m}, C(u, "group_mark"));
        plate::text(title, {p.x + m + L(u, "group_mark_gap"), p.y}, gh, C(u, "strong"), label);
        ImGui::Dummy({iw, gh});
    };
    if (u.rightTab == 0 && u.hasStats)
    {
        /* In a panel narrower than the layout's own, labels stand above their fields when that shows a value the
           column beside the label would cut. */
        const float beside = iw - L(u, "row_label_w") - L(u, "row_gap");
        bool above = false;
        if (auto *secs = w < L(u, "inspector_w") ? rows(u.stats, "sections") : nullptr)
            for (auto &sec : secs->GetArray())
                if (auto *lines = flag(sec, "references") ? nullptr : rows(sec, "lines"))
                    for (auto &line : lines->GetArray())
                        if (auto *fields = rows(line, "fields"); fields && !fields->Empty())
                        {
                            const float n = float(fields->Size()), gaps = L(u, "pair_gap") * (n - 1);
                            for (auto &f : fields->GetArray())
                            {
                                const float need = plate::width(values, vtext(member(f, "value"))) + 2 * L(u, "field_pad");
                                above |= need > (beside - gaps) / n && need <= (iw - gaps) / n;
                            }
                        }
        bool first = true;
        if (auto *secs = rows(u.stats, "sections"))
            for (unsigned si = 0; si < secs->Size(); ++si)
            {
                const auto &sec = (*secs)[si];
                group(text_of(member(sec, "label")), first);
                first = false;
                const bool refs = flag(sec, "references");
                auto *lines = rows(sec, "lines");
                ImGui::PushID(int(si));
                for (unsigned li = 0; lines && li < lines->Size(); ++li)
                {
                    const auto &line = (*lines)[li];
                    auto *fields = rows(line, "fields");
                    if (!fields || fields->Empty())
                        continue;
                    ImGui::PushID(int(li));
                    const auto label = text_of(member(line, "label"));
                    if (refs)
                    {
                        for (unsigned fi = 0; fi < fields->Size(); ++fi)
                        {
                            const auto &f = (*fields)[fi];
                            const auto key = text_of(member(f, "key"));
                            ImGui::PushID(int(fi));
                            reference_row(u, s, label, key, key_path(u, key), vtext(member(f, "value")), iw);
                            ImGui::PopID();
                        }
                        ImGui::PopID();
                        continue;
                    }
                    const float lw = above ? iw : L(u, "row_label_w"), gap = L(u, "row_gap"), fh = L(u, "field_h");
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    /* a label longer than its column wraps and the row grows */
                    const auto wrapped = plate::wrap(labels, label, lw, true);
                    const float text = labels.size * 1.2f, labelH = text * float(wrapped.size()),
                                rh = above ? labelH + L(u, "row_h") : std::max(L(u, "row_h"), labelH + L(u, "row_h") - fh);
                    const float ly = above ? 0.f : (rh - labelH) * .5f, fx = above ? 0.f : lw + gap,
                                fy = above ? labelH : (rh - fh) * .5f;
                    for (size_t i = 0; i < wrapped.size(); ++i)
                        plate::text(labels, {p.x, p.y + ly + text * float(i)}, text,
                                    C(u, "label"), wrapped[i]);
                    const unsigned n = fields->Size();
                    const float pg = L(u, "pair_gap"), fw = (iw - fx - pg * float(n - 1)) / float(n);
                    for (unsigned fi = 0; fi < n; ++fi)
                    {
                        const auto &f = (*fields)[fi];
                        const auto key = text_of(member(f, "key"));
                        const auto value = vtext(member(f, "value")), modded = vtext(member(f, "modded_value"));
                        auto tag = text_of(member(f, "tag"));
                        if (tag.empty())
                            tag = key;
                        /* the value the ticked mods give stands in the field as a gold chip */
                        const bool changed = !modded.empty() && modded != value;
                        const bool fits = changed && plate::width(values, value) + chip_w(u, modded) + pg <=
                                                         fw - 2 * L(u, "field_pad");
                        ImGui::SetCursorScreenPos({p.x + fx + float(fi) * (fw + pg), p.y + fy});
                        ImGui::PushID(int(fi));
                        key_field(u, s, "s:" + key, key, value, fw, fits ? std::string() : tag);
                        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
                        if (changed && !ImGui::IsItemActive())
                        {
                            if (fits)
                                chip(u, {mx.x - L(u, "pair_gap") - chip_w(u, modded), mn.y + (fh - L(u, "chip_h")) * .5f},
                                     modded, true);
                            else
                                ImGui::GetWindowDrawList()->AddRect(mn, mx, C(u, "ticket_rule"), L(u, "field_radius"));
                        }
                        std::string t = key;
                        if (auto d = text_of(member(f, "display")); !d.empty())
                            t += "\n" + d;
                        if (!modded.empty())
                            t += "\nWith mods: " + modded;
                        tip(t);
                        ImGui::PopID();
                    }
                    ImGui::SetCursorScreenPos({p.x, p.y + rh});
                    ImGui::Dummy({iw, 0});
                    ImGui::PopID();
                }
                ImGui::PopID();
            }
    }
    else if (u.rightTab == 1 && u.hasDoc)
    {
        /* Every reference the document holds (paths, identifiers, callbacks). */
        group("References", true);
        if (auto *r = rows(u.doc, "references"))
            for (unsigned i = 0; i < r->Size(); ++i)
            {
                const auto &x = (*r)[i];
                ImGui::PushID(int(i));
                std::string label = text_of(member(x, "kind"));
                if (auto script = text_of(member(x, "script")); !script.empty())
                    label += " in " + script;
                reference_row(u, s, label, text_of(member(x, "key")), text_of(member(x, "id")), vtext(member(x, "value")),
                              iw);
                ImGui::PopID();
            }
    }
    ImGui::Dummy({0, px});
    ImGui::EndGroup();
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::EndChild();
}

/* The row that names a new weapon, a duplicate or a mod: the name, then Create and Cancel. */
void name_row(Ui &u, State &s, const char *hint)
{
    const float px = L(u, "head_pad"), gap = L(u, "name_gap"), h = L(u, "button_small_h"),
                w = ImGui::GetContentRegionAvail().x - 2 * px;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos({p.x + px, p.y});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, 0});
    focus_opened(u.focusName);
    field(u, "##name", u.name, w, kInputMono, {}, false, hint);
    const bool enter = ImGui::IsItemDeactivated() && entered();
    RSR_TUT_STRING("rearmory.name", &u.name);
    ImGui::SetCursorScreenPos({p.x + px, p.y + h + gap});
    const float half = (w - gap) * .5f;
    if ((button(u, "Create", !u.name.empty(), {"primary", true, false, half}) || enter) && !u.name.empty())
    {
        const auto dir = path_text(path_utf8(u.folder) / path_utf8(u.name), false);
        if (u.naming == 1)
            start(u, s, Kind::Create, "New weapon", {"rearmory", "new", "--project", dir, "--weapon", u.name});
        else if (u.naming == 2)
            start(u, s, Kind::Create, "Duplicate", {"rearmory", "duplicate", u.project, "--to", dir, "--weapon", u.name});
        else if (u.naming == 3)
        {
            edit(u, s, "block", mods_path(u) + "/" + u.name, nullptr);
            u.selMod = u.name;
        }
        u.naming = 0;
        u.name.clear();
    }
    RSR_TUT_TARGET("rearmory.create");
    ImGui::SameLine();
    if (button(u, "Cancel##name", true, {"steel", true, false, half}) || escaped())
    {
        u.naming = 0;
        u.name.clear();
    }
    RSR_TUT_CONTROL("rearmory.name_cancel");
    ImGui::PopStyleVar();
    ImGui::SetCursorScreenPos({p.x, p.y + 2 * h + gap});
    ImGui::Dummy({0, L(u, "search_pad_bottom")});
}
/* The weapon's thumbnail models in preference order: the configured view keys it sets (views in the view json), then
   every other model file it references, any key; values set only inside a mod come last. The references are the
   row's `effective_paths` (after the #base chain, rearmory.effective_paths) when the workspace has them, else the
   file's own `paths`. model_picture draws the first one with a visible mesh. */
std::vector<std::string> weapon_model_refs(const Ui &u, const V &x)
{
    std::vector<std::string> r;
    auto *paths = arr(member(x, "effective_paths"));
    if (!paths)
        paths = arr(member(x, "paths"));
    if (!paths)
        return r;
    auto add = [&](auto &&want, bool modded) {
        for (auto &p : paths->GetArray())
            if (const auto v = text_of(member(p, "value"));
                !v.empty() && is_model(u, v) && (member(p, "mod") != nullptr) == modded &&
                want(text_of(member(p, "key"))) && std::find(r.begin(), r.end(), v) == r.end())
                r.push_back(v);
    };
    for (bool modded : {false, true})
    {
        if (auto *v = arr(cf(u, "views")))
            for (auto &view : v->GetArray())
                add([&](const std::string &k) { return lower(k) == lower(text_of(member(view, "key"))); }, modded);
        add([](const std::string &) { return true; }, modded);
    }
    return r;
}
/* One weapon label's text wrapped to width: name, weapon id, source, each in its own type. Cached per row until the
   width, the scale or the text changes. */
const Ui::RowText &row_text(Ui &u, const std::string &project, const std::string &title, const std::string &weapon,
                            const std::string &source, float width, const Type (&type)[3])
{
    auto &t = u.rowText[project];
    if (t.width == width && t.scale == sc() && t.title == title && t.weapon == weapon && t.source == source)
        return t;
    t.width = width;
    t.scale = sc();
    t.title = title;
    t.weapon = weapon;
    t.source = source;
    const std::string *texts[3] = {&t.title, &t.weapon, &t.source};
    for (int i = 0; i < 3; ++i)
        t.lines[i] = plate::wrap(type[i], *texts[i], std::max(1.f, width), true);
    return t;
}
/* The gun wall: every weapon hangs over its label; the open one is a black silhouette over a red label. */
void weapons_list(Ui &u, State &s, float w, float h)
{
    ImGui::BeginChild("##ra-list", {w, h}, 0, ImGuiWindowFlags_NoBackground);
    RSR_TUT_TARGET_RECT("rearmory.weapons", ImGui::GetWindowPos(),
                        ImVec2(ImGui::GetWindowPos().x + w, ImGui::GetWindowPos().y + h));
    const float left = L(u, "item_pad_left"), picture = L(u, "item_picture_h"), gap = L(u, "item_gap"),
                tx = L(u, "item_text_x"), ty = L(u, "item_text_y"), cut = L(u, "item_cut");
    const float lineH[3] = {L(u, "item_title_line"), L(u, "item_id_line"), L(u, "item_source_line")};
    const Type type[3] = {T(u, "weapon_title"), T(u, "weapon_id"), T(u, "small")};
    const auto f = lower(u.search);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    if (auto *list = u.hasWs ? rows(u.ws, "weapons") : nullptr)
    {
        ImGui::Dummy({0, L(u, "item_pad_top")});
        std::string wanted;
        for (unsigned i = 0; i < list->Size(); ++i)
        {
            const auto &x = (*list)[i];
            const auto project = text_of(member(x, "project"));
            const auto weapon = text_of(member(x, "weapon"));
            const auto title = weapon_title(x);
            if (!f.empty() && lower(title + " " + weapon).find(f) == std::string::npos)
                continue;
            const auto err = text_of(member(x, "error"));
            const bool sel = project == u.project;
            ImGui::PushID(int(i));
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float full = ImGui::GetContentRegionAvail().x, ww = std::max(1.f, full - left - L(u, "item_pad_right"));
            /* the text wraps and the label grows; the source shares the id's last line where both fit */
            const auto &rt = row_text(u, project, title, weapon, err.empty() ? origin_text(u, x) : err, ww - 2 * tx, type);
            const float idW = rt.lines[1].empty() ? 0.f : plate::width(type[1], rt.lines[1].back());
            const bool beside = err.empty() && rt.lines[1].size() && rt.lines[2].size() == 1 &&
                                idW + tx + plate::width(type[2], rt.lines[2][0]) <= ww - 2 * tx;
            const float textH = lineH[0] * float(std::max<size_t>(1, rt.lines[0].size())) +
                                lineH[1] * float(std::max<size_t>(1, rt.lines[1].size())) +
                                (beside ? 0.f : lineH[2] * float(rt.lines[2].size()));
            const float labelH = textH + 2 * ty, rowH = picture + labelH + gap;
            const ImVec2 a{p.x + left, p.y + picture}, b{a.x + ww, a.y + labelH};
            if (hit_area("##it", {a.x, p.y}, b))
                wanted = project;
            RSR_TUT_CONTROL_N("rearmory.weapon.", weapon);
            const bool hovered = ImGui::IsItemHovered();
            /* only the guns in sight are read and rendered */
            Picture pic;
            if (ImGui::IsRectVisible({a.x, p.y}, b))
                pic = model_picture(u, s, project, weapon_model_refs(u, x), true, {ww, picture});
            tip((err.empty() ? project : err) + (pic.tex || pic.why.empty() ? std::string() : "\n" + pic.why));
            wall_picture(u, pic, {a.x, p.y}, {b.x, a.y}, sel);
            const auto shape = plate::plate_shape(a, b, cut);
            if (sel)
                plate::fill(shape, C(u, "accent"));
            else
                paint(u, "bone_label", shape, a, b);
            if (hovered && !sel)
                plate::fill(shape, C(u, "list_line"));
            focus_frame(a, b);
            const ImU32 colors[3] = {C(u, sel ? "strong" : "ink"), C(u, sel ? "strong" : "ink_mono"),
                                     C(u, sel               ? "strong"
                                          : err.empty()     ? "ink_dim"
                                                            : "operator")};
            float y = a.y + ty;
            for (int k = 0; k < (beside ? 2 : 3); ++k)
            {
                for (const auto &line : rt.lines[k])
                {
                    plate::text(type[k], {a.x + tx, y}, lineH[k], colors[k], line);
                    y += lineH[k];
                }
                if (rt.lines[k].empty() && k < 2)
                    y += lineH[k];
            }
            if (beside)
                plate::text(type[2], {b.x - tx - plate::width(type[2], rt.lines[2][0]), y - lineH[1]}, lineH[1], colors[2],
                            rt.lines[2][0]);
            ImGui::SetCursorScreenPos({p.x, p.y + rowH});
            ImGui::Dummy({full, 0});
            ImGui::PopID();
        }
        /* opened after the loop: opening changes the lists the loop reads */
        if (!wanted.empty())
            open_project(u, s, wanted);
    }
    else if (const Job *j = job_of(u, Kind::Workspace))
        busy_panel(u, *j, "Reading the workspace", ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y);
    ImGui::PopStyleVar();
    ImGui::EndChild();
}
void gun_wall(Ui &u, State &s, float w, float h)
{
    ImGui::BeginChild("##ra-left", {w, h}, 0, ImGuiWindowFlags_NoScrollbar);
    const ImVec2 o = ImGui::GetCursorScreenPos(), e{o.x + w, o.y + h};
    paint(u, "steel", plate::plate_shape(o, e, 0), o, e);
    const float step = L(u, "peg_step"), dark = L(u, "peg_dark"), light = L(u, "peg_light");
    for (float y = o.y + step; step > 0 && y <= e.y; y += step)
    {
        rect({o.x, y - light - dark}, {e.x, y - light}, C(u, "peg_dark"));
        rect({o.x, y - light}, {e.x, y}, C(u, "peg_light"));
    }
    vline(e.x, o.y, e.y, C(u, "border"));
    const ButtonLook steel{"steel", true};
    head_begin(u, "##ra-w-head");
    line_text(u, "head_title", C(u, "strong"), "Weapons", L(u, "button_small_h"));
    const float headW = button_w(u, "New##w", steel) + button_w(u, "Duplicate", steel) + L(u, "head_gap");
    if (!head_wrap(u, "##ra-w-head2", headW))
        right_align(u, headW);
    if (button(u, "New##w", !u.folder.empty(), steel))
    {
        u.naming = u.naming == 1 ? 0 : 1;
        u.focusName = u.naming != 0;
    }
    RSR_TUT_CONTROL("rearmory.list_new");
    ImGui::SameLine();
    if (button(u, "Duplicate", !u.project.empty(), steel))
    {
        u.naming = u.naming == 2 ? 0 : 2;
        u.focusName = u.naming != 0;
    }
    RSR_TUT_CONTROL("rearmory.duplicate");
    head_end();
    if (u.naming == 1 || u.naming == 2)
        name_row(u, s, u.naming == 1 ? "Weapon name" : "New weapon name");
    ImGui::SetCursorPosX(L(u, "head_pad"));
    field(u, "##search", u.search, w - 2 * L(u, "head_pad"), kInput, {}, false, "Search weapons");
    RSR_TUT_STRING("rearmory.search", &u.search);
    ImGui::Dummy({0, L(u, "search_pad_bottom")});
    /* rows already shown while the scan continues: its phase and count stand below them */
    std::vector<std::string> scan;
    const auto t = T(u, "small");
    const float px = L(u, "scan_pad_x"), py = L(u, "scan_pad_y"), line = L(u, "item_source_line");
    if (u.hasWs && rows(u.ws, "weapons") && job_of(u, Kind::Workspace))
        if (const auto text = scan_text(u); !text.empty())
            scan = plate::wrap(t, "Reading the workspace: " + text, w - 2 * px, true);
    const float scanH = scan.empty() ? 0.f : 2 * py + line * float(scan.size());
    weapons_list(u, s, w, std::max(1.f, e.y - ImGui::GetCursorScreenPos().y - scanH));
    if (!scan.empty())
    {
        rect({o.x, e.y - scanH}, e, C(u, "panel"));
        for (size_t i = 0; i < scan.size(); ++i)
            plate::text(t, {o.x + px, e.y - scanH + py + line * float(i)}, line, C(u, "dim"), scan[i]);
    }
    ImGui::EndChild();
}
/* One override of the selected mod: `base becomes result` stands under the key when the profile knows both. */
std::string override_change(const V &o)
{
    return member(o, "result") ? vtext(member(o, "base")) + " becomes " + vtext(member(o, "result")) : std::string();
}
float card_height(const Ui &u, const V &m)
{
    float h = L(u, "card_title_h") + 2 * L(u, "card_pad_y");
    if (u.modAdding)
        h += L(u, "card_field_h") + 2 * L(u, "card_pad_y");
    if (auto *ov = rows(m, "overrides"))
        for (auto &o : ov->GetArray())
            if (!member(o, "block"))
                h += 2 * L(u, "card_row_pad") + L(u, "card_row_line") * (override_change(o).empty() ? 1.f : 2.f) + sc();
    return h;
}
/* Bone card with what the selected mod sets. */
void mod_sets(Ui &u, State &s, const V &m, ImVec2 a, ImVec2 b)
{
    const float w = b.x - a.x, px = L(u, "card_pad_x"), py = L(u, "card_pad_y"), th = L(u, "card_title_h");
    paint(u, "bone_card", plate::plate_shape(a, b, L(u, "card_cut")), a, b);
    ImGui::SetCursorScreenPos(a);
    ImGui::BeginChild("##ra-sets", {w, b.y - a.y}, 0, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    RSR_TUT_TARGET_WINDOW("rearmory.mod_sets");
    const auto label = mod_label(u, u.selMod);
    const auto title = (label.empty() ? u.selMod : label) + " sets";
    const auto tt = T(u, "card_title");
    const ButtonLook ink{"ink_button", true}, red{"primary", true};
    const float addX = b.x - L(u, "card_title_right") - button_w(u, "Add key##mod", ink), maxX = addX - L(u, "mod_gap");
    ImGui::Dummy({std::max(1.f, maxX - a.x), th});
    if (a.x + px + plate::width(tt, title) > maxX)
        tip(title);
    plate::text_within(tt, {a.x + px, a.y}, th, maxX, C(u, "ink"), title);
    ImGui::SetCursorScreenPos({addX, a.y + (th - L(u, "button_small_h")) * .5f});
    if (button(u, "Add key##mod", true, ink))
        u.modAdding = u.focusModAdd = !u.modAdding;
    RSR_TUT_CONTROL("rearmory.mod_add");
    float y = a.y + th;
    if (u.modAdding)
    {
        const float gap = L(u, "head_gap");
        ImGui::SetCursorScreenPos({a.x + px, y + py});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, 0});
        const float fw = (w - 2 * px - button_w(u, "Add##mod", red) - 2 * gap) * .5f;
        focus_opened(u.focusModAdd);
        field(u, "##mk", u.addKey, fw, kPaper, {}, false, "Key");
        bool enter = ImGui::IsItemDeactivated() && entered();
        RSR_TUT_STRING("rearmory.mod_key", &u.addKey);
        ImGui::SameLine();
        field(u, "##mv", u.addValue, fw, kPaper, {}, false, "Value or operator");
        enter = enter || (ImGui::IsItemDeactivated() && entered());
        RSR_TUT_STRING("rearmory.mod_value", &u.addValue);
        ImGui::SameLine();
        if ((button(u, "Add##mod", !u.addKey.empty(), red) || enter) && !u.addKey.empty())
        {
            edit(u, s, "set", mod_path(u, u.selMod) + "/" + u.addKey, &u.addValue);
            u.addKey.clear();
            u.addValue.clear();
            u.modAdding = false;
        }
        RSR_TUT_TARGET("rearmory.mod_key_add");
        if (escaped())
            u.modAdding = false;
        ImGui::PopStyleVar();
        y += L(u, "card_field_h") + 2 * py;
    }
    ImGui::SetCursorScreenPos({a.x, y});
    ImGui::BeginChild("##ra-set-rows", {w, std::max(1.f, b.y - py - y)}, 0, ImGuiWindowFlags_NoBackground);
    const auto mono = T(u, "mono"), note = T(u, "mono_small"), op = T(u, "operator");
    const float ww = ImGui::GetContentRegionAvail().x, line = L(u, "card_row_line"), rp = L(u, "card_row_pad"),
                under = L(u, "operator_line");
    auto *ov = rows(m, "overrides");
    for (unsigned i = 0; ov && i < ov->Size(); ++i)
    {
        const auto &o = (*ov)[i];
        if (member(o, "block"))
            continue;
        ImGui::PushID(int(i));
        const auto key = text_of(member(o, "key")), change = override_change(o);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float rh = sc() + 2 * rp + line * (change.empty() ? 1.f : 2.f);
        hline(p.x, p.x + ww, p.y + sc(), C(u, "card_line"));
        /* the operator, editable in place, underlined */
        const std::string id = "m:" + u.selMod + "/" + key, raw = vtext(member(o, "raw"));
        auto it = u.edits.find(id);
        std::string buf = it == u.edits.end() ? raw : it->second;
        const float ow = std::min(ww * .5f, plate::width(op, buf) + op.size * .5f), ox = p.x + ww - px - ow, oh = rh - sc();
        ImGui::SetCursorScreenPos({ox, p.y + sc()});
        const bool committed = bare_input(u, "##op", buf, op, C(u, "operator"), ow, oh);
        RSR_TUT_TARGET_N("rearmory.mod_set.", key);
        if (committed)
        {
            u.edits[id] = buf;
            if (buf != raw)
                edit(u, s, "set", mod_path(u, u.selMod) + "/" + key, &buf);
        }
        else if (ImGui::IsItemActive())
            u.edits[id] = buf;
        tip(change);
        const float uy = p.y + sc() + (oh + op.size) * .5f;
        rect({ox, uy}, {ox + ow, uy + under}, C(u, ImGui::IsItemActive() ? "operator" : "operator_line"));
        const float ty = p.y + sc() + rp, right = ox - L(u, "mod_gap");
        ImGui::SetCursorScreenPos({p.x + px, p.y + sc()});
        ImGui::Dummy({std::max(1.f, right - p.x - px), oh});
        if (p.x + px + plate::width(mono, key) > right)
            tip(key);
        plate::text_within(mono, {p.x + px, ty}, line, right, C(u, "ink"), key);
        if (!change.empty())
            plate::text_within(note, {p.x + px, ty + line}, line, right, C(u, "ink_dim"), change);
        ImGui::SetCursorScreenPos({p.x, p.y + rh});
        ImGui::Dummy({ww, 0});
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::EndChild();
}
/* Tick list: the box applies a mod to the preview and stats; the rest of the row selects it for the card below. */
void mod_list(Ui &u, State &s, const V &mods, ImVec2 a, ImVec2 b)
{
    rect(a, b, C(u, "list"));
    ImGui::SetCursorScreenPos(a);
    ImGui::BeginChild("##ra-mod-list", {b.x - a.x, b.y - a.y}, 0, ImGuiWindowFlags_NoBackground);
    const float rh = L(u, "mod_row_h"), edge = L(u, "mod_edge"), px = L(u, "mod_row_pad"), gap = L(u, "mod_gap"),
                k = L(u, "check"), ww = ImGui::GetContentRegionAvail().x;
    std::string toggled;
    for (unsigned i = 0; i < mods.Size(); ++i)
    {
        const auto name = text_of(member(mods[i], "name"));
        const bool on = applied(u, name);
        ImGui::PushID(int(i));
        const ImVec2 p = ImGui::GetCursorScreenPos(), q{p.x + ww, p.y + rh};
        const ImVec2 box{p.x + edge + px, p.y + (rh - k) * .5f};
        const float split = box.x + k + gap * .5f;
        if (name == u.selMod)
            rect(p, q, C(u, "selected"));
        else if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, q))
            rect(p, q, C(u, "row_hover"));
        if (hit_area("##chk", p, {split, q.y}))
            toggled = name;
        RSR_TUT_CONTROL_N("rearmory.mod_check.", name);
        tip(on ? "Applied to the preview and stats" : "Apply to the preview and stats");
        focus_frame(p, {split, q.y});
        if (hit_area("##row", {split, p.y}, q))
            u.selMod = name;
        RSR_TUT_CONTROL_N("rearmory.mod.", name);
        focus_frame({split, p.y}, q);
        if (i)
            hline(p.x, q.x, p.y + sc(), C(u, "list_line"));
        if (on)
            rect(p, {p.x + edge, q.y}, C(u, "check_on"));
        checkbox_box(u, box, on);
        const auto label = mod_label(u, name);
        const auto type = T(u, on ? "mod_on" : "mod"), mono = T(u, "mono_small");
        const auto &shown = label.empty() ? name : label;
        const float x = box.x + k + gap;
        float right = q.x - px;
        if (const float nw = plate::width(mono, name); !label.empty() && x + plate::width(type, label) + gap + nw <= right)
        {
            plate::text(mono, {right - nw, p.y}, rh, C(u, "dim"), name);
            right -= nw + gap;
        }
        else if (!label.empty())
            tip(label + "\n" + name);
        else if (x + plate::width(type, name) > right)
            tip(name);
        plate::text_within(type, {x, p.y}, rh, right, C(u, on ? "strong" : "off"), shown);
        ImGui::SetCursorScreenPos({p.x, q.y});
        ImGui::Dummy({ww, 0});
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (toggled.empty())
        return;
    std::vector<std::string> next; /* keep the document's mod order */
    for (auto &m : mods.GetArray())
        if (auto n = text_of(member(m, "name")); applied(u, n) != (n == toggled))
            next.push_back(n);
    u.applied = std::move(next);
    refresh(u, s);
}
void mods_column(Ui &u, State &s, float w, float h)
{
    ImGui::BeginChild("##ra-mods", {w, h}, 0, ImGuiWindowFlags_NoScrollbar);
    const ImVec2 o = ImGui::GetCursorScreenPos(), e{o.x + w, o.y + h};
    rect(o, e, C(u, "mods"));
    vline(e.x, o.y, e.y, C(u, "border"));
    RSR_TUT_TARGET_RECT("rearmory.mods", o, e);
    const ButtonLook plain{"plain", true};
    head_begin(u, "##ra-m-head");
    line_text(u, "head_title", C(u, "strong"), "Mods", L(u, "button_small_h"));
    if (!head_wrap(u, "##ra-m-head2", button_w(u, "New mod", plain)))
        right_align(u, button_w(u, "New mod", plain));
    if (button(u, "New mod", u.hasDoc, plain))
    {
        u.naming = u.naming == 3 ? 0 : 3;
        u.focusName = u.naming != 0;
    }
    RSR_TUT_CONTROL("rearmory.new_mod");
    head_end();
    const float pad = L(u, "mod_pad"), line = L(u, "mod_hint_line");
    ImVec2 p = ImGui::GetCursorScreenPos();
    auto *mods = u.hasDoc ? rows(u.doc, "mods") : nullptr;
    const bool none = u.hasDoc && (!mods || mods->Empty());
    p.y += flow(T(u, "small"), {p.x + pad, p.y}, w - 2 * pad, line, C(u, "dim"),
                none ? "This weapon has no mods" : "Ticked mods apply to the preview and stats");
    ImGui::SetCursorScreenPos({p.x, p.y + pad});
    ImGui::Dummy({0, 0});
    if (u.naming == 3)
        name_row(u, s, "Mod name");
    if (mods && !mods->Empty())
    {
        /* the list and the card share the column: each takes what it needs, and the card keeps at least half */
        const V *m = u.selMod.empty() ? nullptr : mod_row(u, u.selMod);
        const ImVec2 a{o.x + pad, ImGui::GetCursorScreenPos().y};
        const float right = e.x - pad, room = std::max(1.f, e.y - pad - a.y - (m ? pad : 0.f));
        const float wantList = L(u, "mod_row_h") * float(mods->Size()), wantCard = m ? card_height(u, *m) : 0.f;
        const float card = std::min(wantCard, std::max(room * .5f, room - wantList));
        const float list = std::max(1.f, std::min(wantList, room - card));
        mod_list(u, s, *mods, a, {right, a.y + list});
        if (m)
            mod_sets(u, s, *m, {a.x, a.y + list + pad}, {right, a.y + list + pad + card});
    }
    ImGui::EndChild();
}

// ---------------------------------------------------------------- bar, install strip, status
/* One folder of the Sources list; returns true when its action is clicked. */
bool source_row(const Ui &u, const std::string &path, const std::string &note, const char *action, const char *tone, float w)
{
    const auto mono = T(u, "mono"), body = T(u, "small");
    const float gap = L(u, "sources_note_gap"), line = L(u, "sources_line"), pad = L(u, "sources_pad_y");
    const float aw = action ? plate::width(body, action) + gap : 0.f, nw = note.empty() ? 0.f : plate::width(body, note) + gap;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = std::max(line, flow(mono, p, w - aw - nw, line, C(u, tone), path, true));
    if (!note.empty())
        plate::text(body, {p.x + w - aw - nw + gap, p.y}, line, C(u, "dim"), note);
    bool hit = false;
    if (action)
    {
        ImGui::SetCursorScreenPos({p.x + w - aw + gap, p.y});
        hit = link(u, action, "small", line);
    }
    hline(p.x, p.x + w, p.y + h + pad * .5f, C(u, "popup_row"));
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy({w, h});
    return hit;
}
/* Sources: where existing weapon files are found (game folder, added folders: loose files, mods, VPKs). */
void sources_popup(Ui &u, State &s)
{
    u.sourcesOpen = popup_begin(u, "##ra-sources");
    if (!u.sourcesOpen)
        return;
    RSR_TUT_TARGET_WINDOW("rearmory.sources_list");
    const float w = std::min(L(u, "sources_w"), ImGui::GetMainViewport()->WorkSize.x - 4 * L(u, "popup_pad_x"));
    auto folders = source_folders(u, s);
    const auto game = game_root_text(s);
    int drop = -1;
    for (int i = 0; i < int(folders.size()); ++i)
    {
        ImGui::PushID(i);
        const bool own = folders[size_t(i)] == game;
        if (source_row(u, folders[size_t(i)], own ? "Game folder (Settings)" : "", own ? nullptr : "Remove", "text", w))
            drop = i;
        ImGui::PopID();
    }
    /* folders the workspace search found by itself (installed games): listed and removable like added ones */
    auto excluded = setting_lines(u, s, "excluded_sources_setting");
    bool changed = false;
    if (auto *r = u.hasWs ? rows(u.ws, "roots") : nullptr)
        for (auto &x : r->GetArray())
        {
            if (auto *f = member(x, "found"); !f || !f->IsBool() || !f->GetBool())
                continue;
            const auto path = text_of(member(x, "path"));
            ImGui::PushID(path.c_str());
            if (source_row(u, path, "Found automatically", "Remove", "text", w))
            {
                excluded.push_back(path);
                changed = true;
            }
            ImGui::PopID();
        }
    for (int i = 0; i < int(excluded.size()) && !changed; ++i)
    {
        ImGui::PushID(("x" + std::to_string(i)).c_str());
        if (source_row(u, excluded[size_t(i)], "Removed", "Restore", "removed", w))
        {
            excluded.erase(excluded.begin() + i);
            changed = true;
        }
        ImGui::PopID();
    }
    if (changed)
    {
        set_setting_lines(u, s, "excluded_sources_setting", excluded);
        refresh_workspace(u, s);
    }
    if (auto *e = u.hasWs ? rows(u.ws, "package_errors") : nullptr)
        for (auto &x : e->GetArray())
        {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::Dummy({w, flow(T(u, "small"), p, w, L(u, "sources_line"), C(u, "warn"),
                                  text_of(member(x, "package")) + ": " + text_of(member(x, "error")), true)});
        }
    if (auto *e = text_problems(u))
        for (auto &x : e->GetArray())
        {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::Dummy({w, flow(T(u, "small"), p, w, L(u, "sources_line"), C(u, "warn"), "Text: " + text_of(&x), true)});
        }
    if (button(u, "Add folder", true, {"plain", true}))
        if (auto f = pick(true); !f.empty())
        {
            folders.push_back(f);
            set_source_folders(u, s, folders);
            refresh_workspace(u, s);
        }
    RSR_TUT_TARGET("rearmory.sources_add");
    if (drop >= 0)
    {
        folders.erase(folders.begin() + drop);
        set_source_folders(u, s, folders);
        refresh_workspace(u, s);
    }
    popup_end();
}
void module_bar(Ui &u, State &s)
{
    const auto titleType = T(u, "bar_title"), text = T(u, "bar_text"), note = T(u, "small");
    const std::string folder = u.folder.empty() ? std::string() : path_text(path_utf8(u.folder).filename(), false);
    const auto targetLabel = target_text(u, "label");
    const ButtonLook plain, primary{"primary"}, saving{u.textDirty ? "bone" : "plain"},
        sources{u.sourcesOpen ? "bone" : "plain"}, target{"plain", false, true};
    const float gap = L(u, "bar_gap"), pad = L(u, "bar_pad"), bh = L(u, "button_h"), rowH = L(u, "bar_h"),
                mark = 2 * L(u, "bar_line_gap") + sc();
    const float leftW = plate::width(titleType, "ReArmory") + (folder.empty() ? 0.f : 2 * gap + mark + plate::width(text, folder)) +
                        button_w(u, "New", plain) + button_w(u, "Open", plain) + button_w(u, "Sources", sources) +
                        button_w(u, "Save", saving) + button_w(u, "Import TF|2 weapon", plain) + 5 * gap;
    const float rightW = plate::width(note, "Target") + button_w(u, targetLabel, target) + button_w(u, "Validate", plain) +
                         button_w(u, "Install to game", plain) + button_w(u, "Export mod", primary) + 4 * gap;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    /* the output group takes a row of its own when both do not fit side by side */
    const bool two = leftW + gap + rightW + 2 * pad > w;
    const float h = two ? 2 * rowH - (rowH - bh) * .5f : rowH;
    rect(p, {p.x + w, p.y + h}, C(u, "bar"));
    hline(p.x, p.x + w, p.y + h, C(u, "bar_line"));
    ImGui::BeginChild("##ra-bar", {w, h}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    ImGui::SetCursorPos({pad, (rowH - bh) * .5f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, 0});
    line_text(u, "bar_title", C(u, "strong"), "ReArmory", bh);
    ImGui::SameLine();
    if (!folder.empty())
    {
        const ImVec2 m = ImGui::GetCursorScreenPos();
        const float lh = L(u, "bar_line_h"), x = m.x + L(u, "bar_line_gap");
        rect({x, m.y + (bh - lh) * .5f}, {x + sc(), m.y + (bh + lh) * .5f}, C(u, "bar_mark"));
        ImGui::Dummy({mark, bh});
        ImGui::SameLine();
        line_text(u, "bar_text", C(u, "text"), folder, bh);
        tip(u.folder);
        ImGui::SameLine();
    }
    if (button(u, "New", !u.folder.empty(), plain))
    {
        u.naming = u.naming == 1 ? 0 : 1;
        u.focusName = u.naming != 0;
    }
    RSR_TUT_CONTROL("rearmory.new");
    tip(u.folder.empty() ? "Open a workspace folder first" : "New weapon project in this workspace");
    ImGui::SameLine();
    if (button(u, "Open", true, plain))
        if (auto p2 = pick(true); !p2.empty())
        {
            /* a project folder opens in its workspace; any other folder becomes the workspace */
            if (path_exists(path_utf8(p2) / "rearmory.json"))
            {
                set_workspace(u, s, path_text(path_utf8(p2).parent_path(), false));
                open_project(u, s, p2);
            }
            else
            {
                u.project.clear();
                u.hasDoc = u.hasStats = u.hasValid = false;
                set_workspace(u, s, p2);
            }
        }
    RSR_TUT_TARGET("rearmory.open");
    tip("Open a workspace folder or a weapon project");
    ImGui::SameLine();
    if (button(u, "Sources", true, sources))
        ImGui::OpenPopup("##ra-sources");
    RSR_TUT_CONTROL("rearmory.sources");
    {
        std::string t = "Folders searched for existing weapon files";
        if (auto *e = u.hasWs ? rows(u.ws, "package_errors") : nullptr; e && !e->Empty())
            t += "\n" + std::to_string(e->Size()) + " packages could not be read";
        if (auto *e = text_problems(u); e && !e->Empty())
            t += "\n" + std::to_string(e->Size()) + " language text sources could not be read";
        tip(t);
    }
    const ImVec2 under{ImGui::GetItemRectMin().x, p.y + rowH};
    ImGui::SameLine();
    if (button(u, "Save", u.textDirty, saving))
        save_text(u, s);
    RSR_TUT_TARGET("rearmory.save");
    tip(u.textDirty ? "Save the Weapon file text" : "Edits save as you make them");
    ImGui::SameLine();
    /* A found weapon (a file, not a project) imports as it is; otherwise pick a weapon file. */
    std::error_code ec;
    const bool found = !u.project.empty() && fs::is_regular_file(path_utf8(u.project), ec);
    if (button(u, "Import TF|2 weapon", !u.folder.empty(), plain))
        if (auto cfg = found ? u.project : pick(false); !cfg.empty())
        {
            const auto stem = path_text(path_utf8(cfg).stem(), false);
            std::vector<std::string> a{"rearmory", "import", cfg, "--project",
                                       path_text(path_utf8(u.folder) / path_utf8(stem), false), "--folder",
                                       path_text(path_utf8(cfg).parent_path(), false)};
            if (auto prof = text_of(cf(u, "import_source_profile")); !prof.empty())
            {
                a.push_back("--source-profile");
                a.push_back(prof);
            }
            start(u, s, Kind::Create, "Import " + stem, std::move(a));
        }
    RSR_TUT_TARGET("rearmory.import");
    tip(found ? "Copy the open weapon into a project in this workspace to edit it" : std::string());
    /* right group: Target, Validate, Install to game, Export mod */
    if (two)
        ImGui::SetCursorPos({std::max(pad, w - pad - rightW), rowH});
    else
        right_align(u, rightW, "bar_pad");
    line_text(u, "small", C(u, "dim"), "Target", bh);
    ImGui::SameLine();
    if (button(u, targetLabel + "##target", true, target))
        ImGui::OpenPopup("##targets");
    RSR_TUT_CONTROL("rearmory.target");
    if (popup_begin(u, "##targets"))
    {
        FontScope font(text);
        if (auto *t = arr(cf(u, "targets")))
            for (unsigned i = 0; i < t->Size(); ++i)
                if (ImGui::Selectable(text_of(member((*t)[i], "label")).c_str(), int(i) == u.target) && int(i) != u.target)
                {
                    u.target = int(i);
                    refresh(u, s);
                }
        popup_end();
    }
    ImGui::SameLine();
    if (button(u, "Validate", !u.project.empty() && !running(u, Kind::Validate), plain))
    {
        u.lowerTab = 2;
        refresh(u, s, true);
    }
    RSR_TUT_CONTROL("rearmory.validate");
    ImGui::SameLine();
    const bool game = !game_root_text(s).empty();
    if (button(u, "Install to game", !u.project.empty() && !installing(u) && game, plain))
        start_install(u, s);
    RSR_TUT_TARGET("rearmory.install");
    tip(game ? "Export, preview the install, then install" : "Set the game folder in Settings");
    ImGui::SameLine();
    if (button(u, "Export mod", !u.project.empty() && !running(u, Kind::Export), primary))
        if (auto out = pick(true); !out.empty())
            start(u, s, Kind::Export, "Export mod", {"rearmory", "export", u.project, "--output", out}, out);
    RSR_TUT_TARGET("rearmory.export");
    tip("Export into a new, empty folder");
    ImGui::SetNextWindowPos(under);
    sources_popup(u, s);
    ImGui::PopStyleVar();
    ImGui::EndChild();
}
int file_count(const V *files, const char *k)
{
    auto *v = files ? member(*files, k) : nullptr;
    return v && v->IsArray() ? int(v->Size()) : int(num(v));
}
/* Install preview under the bar (inline, no popout): collisions, file counts, Install or Replace and install. */
void install_strip(Ui &u, State &s)
{
    if (!u.hasInstall && !installing(u))
        return;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, edge = L(u, "strip_edge"), pad = L(u, "strip_pad_x"),
                py = L(u, "strip_pad_y"), line = L(u, "strip_line"), tl = L(u, "strip_text_line"), gap = L(u, "strip_gap"),
                x0 = p.x + edge + pad, x1 = p.x + w - pad;
    const auto title = T(u, "strip_title"), body = T(u, "bar_text"), count = T(u, "strip_count"), mono = T(u, "mono");
    /* the text decides the height, so the plate under it is painted last, on the channel below */
    auto *d = ImGui::GetWindowDrawList();
    d->ChannelsSplit(2);
    d->ChannelsSetCurrent(1);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {L(u, "bar_gap"), 0});
    const bool ready_ = u.hasInstall, canInstall = ready_ && flag(u.install, "ok");
    const bool canReplace = ready_ && !canInstall && u.hasReplace && flag(u.installReplace, "ok");
    const ButtonLook plain, primary{"primary"};
    const std::string question = "Replace the installed copy?";
    float actions = 0;
    if (ready_)
        actions = button_w(u, "Close##install", plain) +
                  (canInstall ? button_w(u, "Install", primary) + L(u, "bar_gap") : 0.f) +
                  (!canReplace         ? 0.f
                   : u.installConfirm  ? plate::width(body, question) + button_w(u, "Replace", primary) + 2 * L(u, "bar_gap")
                                       : button_w(u, "Replace and install", plain) + L(u, "bar_gap"));
    const float stop = x1 - actions - gap; /* the summary wraps before the buttons */
    float x = x0, y = p.y + py;
    auto put = [&](const Type &t, ImU32 c, const std::string &str, float after) {
        const float tw = plate::width(t, str);
        if (x > x0 && x + tw > stop)
        {
            x = x0;
            y += line;
        }
        plate::text(t, {x, y}, line, c, str);
        x += tw + after;
    };
    auto say = [&](ImU32 c, const std::string &str) { y += flow(body, {x0, y}, x1 - x0, tl, c, str, true); };
    const float half = gap * .5f;
    put(title, C(u, "strip_mark"), "Install preview", 2 * gap);
    if (!ready_)
    {
        put(body, C(u, "text"), "Preparing the install", 0);
        y += line;
    }
    else
    {
        const auto &t = u.install;
        const V *files = obj(member(t, "files"));
        put(count, C(u, "strip_count"), std::to_string(file_count(files, "copy")), half);
        put(body, C(u, "text"), "files to copy", gap);
        put(count, C(u, "strip_count"), std::to_string(file_count(files, "identical")), half);
        put(body, C(u, "text"), "identical", gap);
        if (auto *m = rows(t, "mods"))
            for (auto &mod : m->GetArray())
            {
                put(body, C(u, "dim"), "into", half);
                put(mono, C(u, "text"), text_of(member(mod, "folder")), gap);
            }
        y += line;
        if (auto *c = rows(t, "collisions"))
            for (auto &hit : c->GetArray())
                say(C(u, flag(hit, "blocking") ? "err" : "warn"), text_of(member(hit, "message")));
        if (auto *e = rows(t, "errors"))
            for (auto &err : e->GetArray())
                say(C(u, "err"), vtext(&err));
        if (!canInstall && running(u, Kind::InstallDryReplace))
            say(C(u, "dim"), "Checking whether replacing the installed copy clears this");
        if (canReplace)
        {
            const V *rf = obj(member(u.installReplace, "files"));
            say(C(u, "warn"), "Replacing the installed copy overwrites " + std::to_string(file_count(rf, "overwrite")) +
                                  " files and removes " + std::to_string(file_count(rf, "remove")));
        }
        ImGui::SetCursorScreenPos({std::max(x0, x1 - actions), p.y + py});
        if (canInstall)
        {
            if (button(u, "Install", !installing(u), primary))
                start(u, s, Kind::Install, "Install", install_args(u, s));
            RSR_TUT_TARGET("rearmory.install_now");
            ImGui::SameLine();
        }
        if (canReplace)
        {
            if (!u.installConfirm)
            {
                if (button(u, "Replace and install", !installing(u), plain))
                    u.installConfirm = true;
            }
            else
            {
                line_text(u, "bar_text", C(u, "warn"), question, L(u, "button_h"));
                ImGui::SameLine();
                if (button(u, "Replace", !installing(u), primary))
                {
                    auto a = install_args(u, s);
                    a.push_back("--replace");
                    start(u, s, Kind::Install, "Install with replace", std::move(a));
                }
            }
            ImGui::SameLine();
        }
        if (button(u, "Close##install", true, plain))
            u.hasInstall = u.hasReplace = u.installConfirm = false;
    }
    ImGui::PopStyleVar();
    y += py;
    d->ChannelsSetCurrent(0);
    rect(p, {p.x + w, y}, C(u, "strip"));
    d->PushClipRect(p, {p.x + edge, y}, true);
    plate::stripes(p, {p.x + edge, y}, L(u, "strip_stripe"), L(u, "strip_period"), C(u, "strip_mark"), true);
    d->PopClipRect();
    d->ChannelsMerge();
    RSR_TUT_TARGET_RECT("rearmory.install_preview", p, ImVec2(p.x + w, y));
    ImGui::SetCursorScreenPos({p.x, y});
    ImGui::Dummy({w, 0});
}
void status_bar(Ui &u)
{
    const float h = L(u, "status_h"), pad = L(u, "status_pad"), gap = L(u, "status_gap"), w = ImGui::GetContentRegionAvail().x;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const auto t = T(u, "small");
    rect(p, {p.x + w, p.y + h}, C(u, "status"));
    hline(p.x, p.x + w, p.y + sc(), C(u, "status_line"));
    std::vector<std::string> items;
    if (u.hasDoc)
    {
        const V *c = obj(member(u.doc, "counts"));
        items.push_back(path_text(path_utf8(text_of(member(u.doc, "config"))).filename(), false) + "  " +
                        std::to_string(int(num(c ? member(*c, "keys") : nullptr))) + " keys  " +
                        std::to_string(int(num(c ? member(*c, "mods") : nullptr))) + " mods");
        const auto n = u.applied.size();
        items.push_back(std::to_string(n) + (n == 1 ? " mod" : " mods") + " applied to the preview");
    }
    for (auto &j : u.jobs)
        items.push_back(j.label);
    const auto target = target_text(u, "short");
    const float right = p.x + w - pad - plate::width(t, target);
    float x = p.x + pad;
    for (auto &i : items)
    {
        if (x < right - gap)
            plate::text_within(t, {x, p.y}, h, right - gap, C(u, "dim"), i);
        x += plate::width(t, i) + gap;
    }
    plate::text(t, {right, p.y}, h, C(u, "dim"), target);
    ImGui::Dummy({w, h});
    RSR_TUT_TARGET_RECT("rearmory.status", p, ImVec2(p.x + w, p.y + h));
}

// ---------------------------------------------------------------- page
// Drawn inside a column without lists (or above the empty state), so appearing or dismissing moves no rows.
void notices(Ui &u)
{
    if (!u.cfgError.empty())
        ui::hint_box(u.cfgError.c_str(), Tone::Err, ui::Icon::Warning);
    if (!u.notice.empty())
    {
        ui::hint_box(u.notice.c_str(), Tone::Warn, ui::Icon::Warning);
        if (ui::link_button("Dismiss##ra-notice"))
            u.notice.clear();
    }
    if (!u.noticeOk.empty())
    {
        ui::hint_box(u.noticeOk.c_str(), Tone::Ok, ui::Icon::Check);
        if (ui::link_button("Dismiss##ra-ok"))
            u.noticeOk.clear();
    }
}
/* Tutorials (app/tutorials/tut_rearmory.cpp): what they wait on and what they may ask for. The practice workspace is
   opened without being stored as the user's workspace, every edit asked for here needs a project inside the tutorial
   workspace, and what was open before comes back when the tutorial ends. */
bool tutorial_project(const Ui &u)
{
    return !u.project.empty() && ui::tutorial::in_workspace(path_utf8(u.project));
}
void tutorial_drop_jobs(Ui &u) // results of jobs started for the other workspace no longer count
{
    for (auto k : {Kind::Workspace, Kind::Load, Kind::Stats, Kind::Validate, Kind::Table})
        ++u.seq[k];
}
void tutorial_keep(Ui &u, State &s)
{
    struct Kept
    {
        std::string folder, project, search, keyFilter, selMod, selKey, override_;
        std::vector<std::string> applied;
        int rightTab, lowerTab, viewIdx, naming;
        bool adding, modAdding;
    };
    Kept k{u.folder,  u.project,  u.search,  u.keyFilter, u.selMod, u.selKey,  u.override_,
           u.applied, u.rightTab, u.lowerTab, u.viewIdx,  u.naming, u.adding, u.modAdding};
    ui::tutorial::on_exit([&u, &s, k = std::move(k)] {
        u.search = k.search;
        u.keyFilter = k.keyFilter;
        u.rightTab = k.rightTab;
        u.lowerTab = k.lowerTab;
        u.viewIdx = k.viewIdx;
        u.naming = k.naming;
        u.adding = k.adding;
        u.modAdding = k.modAdding;
        if (!ui::tutorial::in_workspace(path_utf8(u.folder)))
            return; // the user opened a workspace of their own meanwhile
        tutorial_drop_jobs(u);
        u.folder = k.folder;
        u.project = k.project;
        u.applied = k.applied;
        u.selMod = k.selMod;
        u.selKey = k.selKey;
        u.override_ = k.override_;
        u.textDirty = false;
        u.hasWs = u.hasDoc = u.hasStats = u.hasValid = u.hasInstall = u.hasReplace = u.installConfirm = false;
        u.hasTable = false;
        u.tableStale = true;
        u.tableRecord.clear();
        u.wsSnapshot.clear();
        u.wsProgress.clear();
        refresh(u, s);
        refresh_workspace(u, s);
    });
}
void tutorial_show(Ui &u, const std::string &wanted) // "name=value;name=value"
{
    std::istringstream in(wanted);
    for (std::string part; std::getline(in, part, ';');)
    {
        const auto at = part.find('=');
        const auto name = part.substr(0, at), value = at == std::string::npos ? std::string() : part.substr(at + 1);
        if (name == "right")
            u.rightTab = value == "references";
        else if (name == "lower")
            u.lowerTab = value == "file" ? 1 : value == "validation" ? 2 : value == "tables" ? 3 : 0;
        else if (name == "filter")
            u.keyFilter = value;
        else if (name == "search")
            u.search = value;
        else if (name == "mod")
            u.selMod = value;
        else if (name == "add")
            u.adding = value == "1";
        else if (name == "modadd")
            u.modAdding = value == "1";
        else if (name == "naming")
            u.naming = value == "new" ? 1 : value == "duplicate" ? 2 : value == "mod" ? 3 : 0;
    }
}
void tutorial_hooks(Ui &u, State &s)
{
    RSR_TUT_STATE("rearmory.unsaved", u.textDirty && !tutorial_project(u));
    RSR_TUT_STATE("rearmory.example_open", u.hasDoc && tutorial_project(u));
    RSR_TUT_STATE("rearmory.pistol_open",
                  u.hasDoc && tutorial_project(u) && path_utf8(u.project).filename() == "practice_pistol");
    RSR_TUT_STATE("rearmory.idle", !running(u, Kind::Load) && !running(u, Kind::Stats) && !running(u, Kind::Edit) &&
                                       !running(u, Kind::Create) && !running(u, Kind::Validate));
    RSR_TUT_STATE("rearmory.validated", u.hasValid && !running(u, Kind::Validate));
    RSR_TUT_STATE("rearmory.mod_applied", !u.applied.empty());
    RSR_TUT_STATE("rearmory.no_mod_applied", u.hasDoc && u.applied.empty());
    RSR_TUT_STATE("rearmory.text_changed", u.textDirty);
    RSR_TUT_STATE("rearmory.adding", u.adding);
    RSR_TUT_STATE("rearmory.mod_adding", u.modAdding);
    RSR_TUT_STATE("rearmory.naming_new", u.naming == 1);
    RSR_TUT_STATE("rearmory.naming_duplicate", u.naming == 2);
    RSR_TUT_STATE("rearmory.naming_mod", u.naming == 3);
    RSR_TUT_STATE("rearmory.has_install_preview", u.hasInstall);
    RSR_TUT_STATE("rearmory.model_shown", u.scene && u.bound && u.sceneError.empty());
    if (const char *name = RSR_TUT_REQUEST("rearmory.load_example"))
    {
        const auto folder = path_text(ui::tutorial::example("rearmory/workspace"), false);
        const auto project = path_text(path_utf8(folder) / path_utf8(name), false);
        if (!u.textDirty || tutorial_project(u))
        {
            tutorial_keep(u, s);
            if (u.folder != folder)
            {
                tutorial_drop_jobs(u);
                u.folder = folder;
                u.hasWs = false;
                u.project = project; // the workspace scan opens its first row when nothing is open
                u.hasDoc = false;
                u.applied.clear();
                u.selMod.clear();
                u.selKey.clear();
                u.override_.clear();
                u.hasStats = u.hasValid = u.hasInstall = u.hasReplace = false;
                refresh_workspace(u, s);
            }
            u.textDirty = false;
            open_project(u, s, project);
        }
    }
    if (const char *wanted = RSR_TUT_REQUEST("rearmory.show"))
    {
        tutorial_keep(u, s);
        tutorial_show(u, wanted);
    }
    if (const char *arg = RSR_TUT_REQUEST("rearmory.set_key"); arg && tutorial_project(u))
    {
        const std::string text = arg;
        if (const auto at = text.find('='); at != std::string::npos)
            set_key(u, s, text.substr(0, at), text.substr(at + 1));
    }
    if (const char *arg = RSR_TUT_REQUEST("rearmory.set_mod_key"); arg && tutorial_project(u) && !u.selMod.empty())
    {
        const std::string text = arg;
        if (const auto at = text.find('='); at != std::string::npos)
        {
            const auto value = text.substr(at + 1);
            edit(u, s, "set", mod_path(u, u.selMod) + "/" + text.substr(0, at), &value);
            u.modAdding = false;
            u.addKey.clear();
            u.addValue.clear();
        }
    }
    if (const char *arg = RSR_TUT_REQUEST("rearmory.add_text"); arg && tutorial_project(u))
    {
        u.lowerTab = 1;
        u.text = "// " + std::string(arg) + "\n" + u.text;
        u.textDirty = true;
    }
}
/* No workspace yet: the bare wall with 1 plate that says what the page does and opens a folder. */
void empty_wall(Ui &u, State &s, ImVec2 size)
{
    const ImVec2 o = ImGui::GetCursorScreenPos(), e{o.x + size.x, o.y + size.y};
    paint(u, "steel", plate::plate_shape(o, e, 0), o, e);
    const float step = L(u, "empty_peg"), dark = L(u, "peg_dark"), light = L(u, "peg_light");
    for (float y = o.y + step; step > 0 && y <= e.y; y += step)
    {
        rect({o.x, y - light - dark}, {e.x, y - light}, C(u, "empty_dark"));
        rect({o.x, y - light}, {e.x, y}, C(u, "empty_light"));
    }
    const float top = ImGui::GetCursorPosY();
    notices(u);
    const float used = ImGui::GetCursorPosY() - top;
    const auto title = T(u, "empty_title"), body = T(u, "empty_text"), label = T(u, "button_hero");
    const float px = L(u, "empty_pad_x"), tl = L(u, "empty_title_line"), bl = L(u, "empty_text_line"), gap = L(u, "empty_gap"),
                bh = L(u, "empty_button_h"), x = std::min(L(u, "empty_x"), size.x * .05f),
                w = std::max(1.f, std::min(L(u, "empty_w"), size.x - 2 * x));
    const auto heads = plate::wrap(title, "ReArmory", w - 2 * px, true);
    const auto lines = plate::wrap(body,
                                   "Weapon configurations, mods and stats for TF|2 and Apex Season 3. Choose a folder that "
                                   "holds weapon projects, or an empty folder for new ones.",
                                   w - 2 * px);
    const float h = L(u, "empty_pad_top") + tl * float(heads.size()) + bl * float(lines.size()) + gap + bh +
                    L(u, "empty_pad_bottom") + L(u, "empty_edge");
    const float room = std::max(0.f, size.y - used - h);
    const ImVec2 a{o.x + x, o.y + used + std::min(L(u, "empty_y"), room * .5f)}, b{a.x + w, a.y + h};
    const auto shape = plate::plate_shape(a, b, L(u, "empty_cut"), L(u, "empty_cut_low"));
    paint(u, "bone_card", shape, a, b);
    auto *d = ImGui::GetWindowDrawList();
    d->PushClipRect({a.x, b.y - L(u, "empty_edge")}, b, true);
    plate::fill(shape, C(u, "empty_edge"));
    d->PopClipRect();
    float y = a.y + L(u, "empty_pad_top");
    for (auto &l : heads)
    {
        plate::text(title, {a.x + px, y}, tl, C(u, "ink"), l);
        y += tl;
    }
    for (auto &l : lines)
    {
        plate::text(body, {a.x + px, y}, bl, C(u, "ink_mono"), l);
        y += bl;
    }
    y += gap;
    const std::string open = "Open workspace folder";
    const ImVec2 ba{a.x + px, y}, bb{ba.x + plate::width(label, open) + 2 * L(u, "empty_button_pad"), y + bh};
    const bool hit = hit_area("##ra-open-folder", ba, bb);
    rect(ba, bb, C(u, ImGui::IsItemHovered() ? "primary_hover" : "primary"), L(u, "radius"));
    plate::text(label, {ba.x + L(u, "empty_button_pad"), y}, bh, C(u, "primary_text"), open);
    if (hit)
        if (auto folder = pick(true); !folder.empty())
            set_workspace(u, s, folder);
}
/* The bench: preview, score sheet and the lower panel. */
void bench(Ui &u, State &s, float cw, float h)
{
    ImGui::BeginChild("##ra-centre", {cw, h}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const float top = ImGui::GetCursorPosY();
    notices(u);
    const float noticeH = ImGui::GetCursorPosY() - top; // taken from the preview; the keys panel stays put
    if (!u.hasDoc)
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float rest = std::max(1.f, h - noticeH);
        bench_backdrop(u, p, {p.x + cw, p.y + rest}, {});
        const Job *load = job_of(u, Kind::Load), *scan = job_of(u, Kind::Workspace);
        const auto t = T(u, "message");
        const std::string m = "Pick a weapon, or create or import one";
        const float px = L(u, "message_pad_x"), py = L(u, "message_pad_y"), line = L(u, "message_line");
        /* the words stand on a dark plate over the painted bench */
        const float bw = load || scan ? std::min(cw, rest) : std::min(cw, plate::width(t, m) + 2 * px),
                    bh = load || scan ? bw * .5f : line + 2 * py;
        const ImVec2 a{p.x + (cw - bw) * .5f, p.y + (rest - bh) * .5f}, b{a.x + bw, a.y + bh};
        rect(a, b, C(u, "segment"), L(u, "radius"));
        if (load || scan)
        {
            ImGui::SetCursorScreenPos(a);
            busy_panel(u, load ? *load : *scan, load ? "Loading the weapon" : "Reading the workspace", bw, bh);
        }
        else
            plate::text(t, {a.x + px, a.y + py}, line, C(u, "message_text"), m);
    }
    else
    {
        /* The score sheet is content height; the keys panel keeps its share of the body the layout file measured it
           at (body_h), so the preview keeps the mockup's proportion at any window size. */
        const float sh = stats_height(u), ref = L(u, "body_h");
        const float fallbackLower = ref > 0 ? L(u, "lower_h") * h / ref : L(u, "lower_h");
        /* The preview and the keys panel share a drag bar (the shared pane splitter, persisted in the layout
           ini). The preview keeps room for its top and bottom control rows; the keys panel for its heading. */
        const float bar = ::rsr::ui::pane_splitter_size();
        const float body = std::max(1.f, h - sh - bar);
        const float vpMost = std::max(1.f, body - L(u, "lower_head_h"));
        const float vpLeast = std::min(vpMost, noticeH + std::max(u.vpLeast, 2 * (L(u, "button_small_h") + 2 * L(u, "vp_pad_y"))));
        float vh = ::rsr::ui::pane_extent("rearmory-viewport", body - fallbackLower, vpLeast, vpMost);
        viewport(u, s, {cw, std::max(1.f, vh - noticeH)});
        vh = ::rsr::ui::pane_splitter("rearmory-viewport", vh, vpLeast, vpMost, true);
        stat_compare(u, sh);
        lower_panel(u, s, cw, std::max(1.f, body - vh));
    }
    ImGui::EndChild();
}
void draw(State &s)
{
    auto &u = view();
    read_cfg(u);
    if (u.folder.empty() && !u.capture)
        if (auto key = text_of(cf(u, "workspace_setting")); !key.empty())
            if (auto it = s.deps.find(key); it != s.deps.end() && !it->second.empty())
            {
                u.folder = it->second;
                refresh_workspace(u, s);
            }
    poll(u, s);
    tutorial_hooks(u, s);
    poll_sound(u);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {L(u, "bar_gap"), 0});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, C(u, "bg"));
    ImGui::BeginChild("rearmory-page", {0, 0}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    /* every panel paints its own surface */
    ImGui::PushStyleColor(ImGuiCol_ChildBg, 0);
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::GetIO().KeyCtrl &&
        ImGui::IsKeyPressed(ImGuiKey_S, false))
        save_text(u, s);
    module_bar(u, s);
    install_strip(u, s);
    const float statusH = L(u, "status_h");
    const ImVec2 avail{ImGui::GetContentRegionAvail().x, std::max(1.f, ImGui::GetContentRegionAvail().y - statusH)};
    ImGui::BeginChild("##ra-body", avail, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (u.folder.empty())
        empty_wall(u, s, avail);
    else
    {
        /* columns: sizes from the view file; the wall and the inspector take the sides, then the mods column takes
           its width from what is left and the bench has the rest */
        const float least = ::rsr::ui::pane_list_least();
        const auto sides = ::rsr::ui::pane_sides(ImGui::GetCursorScreenPos(), avail, {"rearmory.left", L(u, "wall_w"), least},
                                                 {"rearmory.right", L(u, "inspector_w"), ::rsr::ui::pane_form_least()},
                                                 3 * least);
        gun_wall(u, s, sides.first, avail.y);
        ImGui::SameLine(0, 0);
        const auto middle = ::rsr::ui::pane_sides(ImGui::GetCursorScreenPos(), {sides.rest, avail.y},
                                                  {"rearmory.mods", L(u, "mods_w"), least}, {}, 2 * least);
        mods_column(u, s, middle.first, avail.y);
        ImGui::SameLine(0, 0);
        bench(u, s, middle.rest, avail.y);
        ImGui::SameLine(0, 0);
        inspector(u, s, sides.second, avail.y);
    }
    ImGui::EndChild();
    status_bar(u);
    ImGui::PopStyleColor();
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}
bool loading()
{
    auto &u = view();
    if (!u.jobs.empty() || u.modelJob.valid() || u.animJob.valid() || u.clipJob.valid() || u.poseJob.valid() ||
        u.armsJob.valid() || u.thumbBusy >= ImGui::GetFrameCount() - 1)
        return true;
    /* --ui-capture: busy until the open weapon's model is requested and, once read, bound to the viewport */
    return u.capture && (view_ref(u) != u.modelRef || (u.scene && u.model.model && !u.bound && u.sceneError.empty()));
}
/* --ui-capture only: the workspace or project named by RUT_REARMORY_CAPTURE_INPUT, else the saved workspace; every
   value comes from the real worker run on those files (no sample data). */
/* App exit (universal_shutdown): every job this page started finishes while the app is still alive, then the scene
   view, audio and models are released, so no worker outlives the objects it uses during static destruction. */
void shutdown()
{
    auto &u = view();
    const auto finish = [](auto &f) {
        if (f.valid())
            f.wait();
    };
    for (auto &j : u.jobs)
        finish(j.f);
    finish(u.modelJob);
    finish(u.animJob);
    finish(u.clipJob);
    for (auto &f : u.oldModels)
        finish(f);
    for (auto &f : u.oldAnims)
        finish(f);
    for (auto &f : u.oldClips)
        finish(f);
    finish(u.poseJob);
    finish(u.armsJob);
    finish(u.armsInvJob);
    for (auto &f : u.oldArms)
        finish(f);
    for (auto &f : u.oldPoses)
        finish(f);
    for (auto &[key, t] : u.thumbs)
    {
        finish(t.job);
        finish(t.measure);
    }
    finish(u.bank);
    finish(u.soundJob);
    for (auto &[key, f] : u.names)
        finish(f);
    u.player.reset();
    for (auto &[key, f] : u.loads)
        finish(f);
    u.loads.clear();
    u.thumbs.clear();
    u.armsThumbBase.reset();
    u.armsThumbPackage = nullptr;
    u.armsThumbAsset = nullptr;
    u.armsThumbGuid = 0;
    u.model = {};
    u.clip.reset();
    if (u.scene)
    {
        DestroyWindow(u.scene);
        u.scene = nullptr;
    }
}
void capture_sample(State &s)
{
    auto &u = view();
    u.capture = true;
    u.cfgChecked = -100;
    read_cfg(u);
    /* RUT_CAPTURE_OPEN (first entry of a ';' list) or RUT_REARMORY_CAPTURE_INPUT; RUT_CAPTURE_SELECT picks the row */
    const auto env = [](const wchar_t *name) {
        std::array<wchar_t, 32768> b{};
        const auto n = rsr::env_setting_w(name, b.data(), DWORD(b.size()));
        return n && n < b.size() ? std::wstring(b.data(), n) : std::wstring();
    };
    auto input = env(L"RUT_CAPTURE_OPEN");
    input = input.substr(0, input.find(L';'));
    if (input.empty())
        input = env(L"RUT_REARMORY_CAPTURE_INPUT");
    u.captureSelect = lower(path_text(fs::path(env(L"RUT_CAPTURE_SELECT")), false));
    std::string path;
    if (!input.empty())
        path = path_text(fs::path(input), false);
    else if (auto key = text_of(cf(u, "workspace_setting")); !key.empty())
        if (auto it = s.deps.find(key); it != s.deps.end())
            path = it->second;
    if (path.empty())
        return;
    if (path_exists(path_utf8(path) / "rearmory.json"))
    {
        u.folder = path_text(path_utf8(path).parent_path(), false);
        refresh_workspace(u, s);
        open_project(u, s, path);
    }
    else
    {
        u.folder = path;
        refresh_workspace(u, s);
    }
    /* wait for the chain (workspace, then load and stats of the first weapon), then validate it */
    bool validated = false;
    while (!u.jobs.empty())
    {
        for (auto &j : u.jobs)
            j.f.wait();
        poll(u, s);
        if (u.jobs.empty() && !validated && !u.project.empty())
        {
            validated = true;
            refresh(u, s, true);
        }
    }
}
} // namespace rearmory

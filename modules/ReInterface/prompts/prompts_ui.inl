/* Use prompts (research/interact_module.md): the document, the worker jobs, the live preview and the tutorial bindings of
   the Prompts tab of ReInterface. The screen itself is in prompts_screen.inl.
   The document (*.rutinteract.json) is owned by the worker: `interact new`, `generate` (scripts and checks), `validate`,
   `export`, `install` and `import-map` all run off the UI thread. The live preview simulates the game's use flow (tap,
   hold, alternate) and draws the prompt and hold ring from the extracted S3 hint_display and extended_use_hint RUI
   layout. Selection, view, tab, preview and log are view state; only the document is saved. */
namespace interact
{
using skit::dump;
using skit::member;
using skit::num;
using skit::parse_object;
using skit::pretty;
using skit::ready;
using skit::Run;
using skit::run;
using skit::text_of;
using ui::Tone;

/* Extracted RUI layout at the 1920x1080 reference: hint_display prompt and extended_use_hint ring. */
constexpr float kRefW = 1920, kRefH = 1080, kPromptX = 1060, kPromptY = 620, kPromptSize = 36, kRingRadius = 36,
                kRingStroke = 3;
constexpr ImU32 kPromptColor = IM_COL32(220, 215, 210, 255), kRingColor = IM_COL32(0x99, 0x99, 0x99, 255);
struct PopKey
{
    float t, value, slope;
};
constexpr PopKey kRingPop[] = {{0, .5f, 20}, {.1f, 1.5f, 0}, {.15f, .8f, 0}, {.25f, 1, 4}};
/* Preview behaviour from the approved mockup (build.py): the movement that cancels a hold, the range used when
   the document keeps the game default (distance 0) and the distance slider range. The press/hold split is the
   item's hold.tapWindow (contract default 0.3 s, the stock split). A worker "preview" object overrides each. */
struct PreviewRules
{
    double tapWindow = .3, cancelMove = 64, defaultReach = 80, maxDistance = 220;
};

struct ActionType
{
    const char *type;
    const char *label;
};
constexpr ActionType kActions[] = {
    {"door", "Open or close door"}, {"sound", "Play sound"},     {"fx", "Play effect"},
    {"anim", "Play animation"},     {"move", "Move object"},     {"spawn", "Spawn loot"},
    {"zip", "Deploy zipline"},      {"message", "Show message"}, {"function", "Run function"}};
/* What to type for each kind of action (docs/rutinteract.schema.json), shown in the empty field. */
const char *action_hint(std::string_view t)
{
    if (t == "door")
        return "toggle, open, close, lock or unlock, or open:door_name for another door";
    if (t == "sound")
        return "sound name";
    if (t == "fx")
        return "particle effect name";
    if (t == "anim")
        return "sequence name";
    if (t == "move")
        return "how far as x, y, z, then ; and the seconds, for example 0,0,64; 2";
    if (t == "spawn")
        return "loot name, or evo_shield; 0,0,32 to place it higher";
    if (t == "zip")
        return "start; end; seconds, for example 0,0,0; 0,0,512; 2";
    if (t == "message")
        return "Sample Text";
    if (t == "function")
        return "function name, called as name( ent, player )";
    return "";
}
constexpr const char *kGroups[] = {"pilot", "owner pilot", "friendlies pilot", "enemies pilot", "enemies"};
constexpr const char *kPriorities[] = {"Low", "Medium", "High"}; // USABLE_PRIORITY_LOW, MEDIUM, HIGH = prio 0, 1, 2
constexpr const char *kDefaultClass = "prop_dynamic";
struct Slot
{
    const char *key;
    const char *label;
    const char *binding;
};
constexpr Slot kSlots[] = {{"tap", "Press", "use"}, {"hold", "Hold", "use_long"}, {"alt", "Alternate", "use_alt"}};
/* SetUsableByGroup values of the stock scripts, as people read them. */
const char *group_label(std::string_view group)
{
    constexpr const char *labels[] = {"Pilots", "Owner only", "Friendly pilots", "Enemy pilots", "Enemies"};
    static_assert(std::size(labels) == std::size(kGroups));
    for (size_t i = 0; i < std::size(kGroups); ++i)
        if (group == kGroups[i])
            return labels[i];
    return nullptr;
}
/* Default bindings of the three use inputs, keyboard and gamepad. */
const char *binding_key(std::string_view binding, bool pad)
{
    if (binding == "use_alt")
        return pad ? "Y" : "X";
    return pad ? "X" : "E";
}

/* What is open below the picture, and the groups of settings that open on request. */
enum
{
    kLowerNone,
    kLowerScripts,
    kLowerLog
};
enum
{
    kMoreHolding,
    kMoreHold,
    kMorePlacement,
    kMoreCount
};
struct Ui
{
    J doc;
    bool open = false;
    std::string path;
    bool dirty = false;
    int cur = 0;
    int view = 0, pane = 0, file = 0; // view: 0 Stage, 1 Flow
    int lower = kLowerNone;
    int stepSlot = 0, stepAction = -1; // the step chosen in Flow; -1 is the key press itself
    bool more[kMoreCount]{};           // which groups of extra settings are open
    std::string done;                  // the last job that ended well, shown until the next change
    unsigned long long doneRev = 0;
    std::function<void()> pending; // waits for the answer about unsaved changes
    std::future<Run> newJob, genJob, cmdJob;
    std::string cmdName, cmdDir;
    J gen;
    bool hasGen = false;
    std::string genError;
    unsigned long long rev = 1, sentRev = 0, genRev = 0;
    double editAt = -1;
    std::vector<std::string> log;
    std::string notice;
    J deleted; // the prompt deleted last, until another document opens
    int deletedAt = -1;
    rsr::ui::ListView list; // item list position across duplicate and delete
    PreviewRules rules;
    bool pad = false;
    float dist = 64;
    int key = 0;
    double start = 0, from = 0;
    bool busy = false;
    double coolUntil = 0;
    std::set<std::string> used;
    std::string msg;
    double msgStart = 0;
    std::string exportDir;
    double captureHold = -1; // --ui-capture only: hold progress kept on every frame
    bool capture = false;    // --ui-capture only: wait for the RUIs
    fs::path scratch;
    bool practice = false;              // tutorials only: the open document is a tutorial example
    std::function<void()> tutorialBack; // tutorials only: puts back what was open once no worker job runs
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

// ---------------------------------------------------------------- document
V *items(Ui &u)
{
    return u.doc.IsObject() && u.doc.HasMember("items") && u.doc["items"].IsArray() ? &u.doc["items"] : nullptr;
}
int count(Ui &u)
{
    auto *a = items(u);
    return a ? int(a->Size()) : 0;
}
V *item(Ui &u, int i)
{
    auto *a = items(u);
    return a && i >= 0 && i < int(a->Size()) && (*a)[unsigned(i)].IsObject() ? &(*a)[unsigned(i)] : nullptr;
}
V *item(Ui &u)
{
    return item(u, u.cur);
}
V &obj(Ui &u, V &o, const char *k)
{
    auto &a = u.doc.GetAllocator();
    if (!o.HasMember(k))
        o.AddMember(V(k, a), V(rapidjson::kObjectType), a);
    if (!o[k].IsObject())
        o[k].SetObject();
    return o[k];
}
V &arr(Ui &u, V &o, const char *k)
{
    auto &a = u.doc.GetAllocator();
    if (!o.HasMember(k))
        o.AddMember(V(k, a), V(rapidjson::kArrayType), a);
    if (!o[k].IsArray())
        o[k].SetArray();
    return o[k];
}
std::string gs(const V &o, const char *k)
{
    return text_of(member(o, k));
}
double gn(const V &o, const char *k)
{
    return num(member(o, k), 0);
}
bool gb(const V &o, const char *k)
{
    auto *v = member(o, k);
    return v && v->IsBool() && v->GetBool();
}
void touched(Ui &u)
{
    u.dirty = true;
    ++u.rev;
    u.editAt = ImGui::GetTime();
}
void put(Ui &u, V &o, const char *k, V &&v)
{
    auto &a = u.doc.GetAllocator();
    if (o.HasMember(k))
        o[k] = std::move(v);
    else
        o.AddMember(V(k, a), std::move(v), a);
    touched(u);
}
void ps(Ui &u, V &o, const char *k, const std::string &s)
{
    put(u, o, k, V(s.c_str(), u.doc.GetAllocator()));
}
void pn(Ui &u, V &o, const char *k, double d)
{
    put(u, o, k, V(d));
}
void pb(Ui &u, V &o, const char *k, bool b)
{
    put(u, o, k, V(b));
}
const char *action_label(std::string_view t)
{
    for (auto &a : kActions)
        if (t == a.type)
            return a.label;
    return nullptr;
}
/* A field of the document the way the page names it: "tap.actions[0].value" is "Press, action 1". */
std::string field_label(std::string_view field)
{
    constexpr std::pair<std::string_view, const char *> labels[] = {
        {"mod", "Mod name"}, {"map", "Attach to"}, {"name", "Name"},
        {"id", "Script id"}, {"place", "Source"}, {"classname", "Class"},
        {"target", "Script name"}, {"model", "Model"}, {"pos", "Position"},
        {"ang", "Rotation"}, {"group", "Who"}, {"dist", "Use range"},
        {"fov", "View angle"}, {"prio", "Priority"}, {"cooldown", "Cooldown"},
        {"single", "Single use"}, {"text", "text"}, {"duration", "Hold for"},
        {"tapWindow", "Tap window"}, {"busy", "text while holding"}, {"lockMovement", "Lock movement"},
        {"holster", "Holster weapon"}, {"exclusive", "1 player only"}, {"loopSound", "Loop sound"},
        {"doneSound", "Finish sound"}};
    const auto label = [&](std::string_view key) -> std::string {
        for (const auto &[name, shown] : labels)
            if (key == name)
                return shown;
        return {};
    };
    for (const auto &s : kSlots)
        if (const std::string_view key = s.key;
            field.starts_with(key) && (field.size() == key.size() || field[key.size()] == '.'))
        {
            const auto rest = field.size() > key.size() ? field.substr(key.size() + 1) : std::string_view();
            constexpr std::string_view actions = "actions[";
            std::string part = label(rest);
            if (rest.starts_with(actions))
            {
                const std::string index(rest.substr(actions.size()));
                part = "action " + std::to_string(std::atoi(index.c_str()) + 1);
            }
            return s.label + (part.empty() ? std::string() : ", " + part);
        }
    return label(field);
}
/* "1 file", "2 files" */
std::string counted(int64_t n, const char *what)
{
    return std::to_string(n) + " " + what + (n == 1 ? "" : "s");
}
/* The keys a prompt answers to: "E, hold E, X". */
std::string keys_summary(const V &it, bool pad)
{
    std::string o;
    for (auto &s : kSlots)
        if (auto *d = member(it, s.key); d && gb(*d, "on"))
        {
            if (std::string_view(s.key) == "hold")
                o += o.empty() ? "Hold " : ", hold ";
            else if (!o.empty())
                o += ", ";
            o += binding_key(s.binding, pad);
        }
    return o.empty() ? std::string("Off") : o;
}
void log(Ui &u, const std::string &text)
{
    char b[16];
    std::snprintf(b, sizeof b, "%6.1f  ", ImGui::GetTime());
    u.log.insert(u.log.begin(), b + text);
    if (u.log.size() > 200)
        u.log.resize(200);
}

/* Per-process scratch folder; folders of RUT processes that ended without cleanup are removed on first use. */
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
fs::path scratch_dir(Ui &u)
{
    if (u.scratch.empty())
    {
        const auto root = fs::temp_directory_path() / "rut-interact";
        u.scratch = root / std::to_string(GetCurrentProcessId());
        std::error_code ec;
        for (fs::directory_iterator i(root, ec), e; !ec && i != e; i.increment(ec))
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
fs::path write_scratch(Ui &u, const char *name)
{
    const auto f = scratch_dir(u) / name;
    write(f, pretty(u.doc));
    return f;
}
void reset_preview(Ui &u)
{
    u.busy = false;
    u.key = 0;
    u.used.clear();
    u.coolUntil = 0;
    u.msg.clear();
}
void select_item(Ui &u, int i);
void set_doc(Ui &u, J &&d, const std::string &path, bool dirty)
{
    u.doc.Swap(d);
    u.path = path;
    u.dirty = dirty;
    u.open = true;
    u.practice = false; // decided again at the next draw
    u.deletedAt = -1;
    select_item(u, u.cur);
    ++u.rev;
    u.editAt = -1;
    u.hasGen = false;
    reset_preview(u);
}

std::string file_dialog(bool save, const wchar_t *filter, const char *ext, const std::string &current = {})
{
    std::vector<wchar_t> p(32768, 0);
    if (!current.empty())
    {
        auto w = wide(current);
        std::copy_n(w.c_str(), std::min(w.size(), p.size() - 1), p.data());
    }
    OPENFILENAMEW o{};
    o.lStructSize = sizeof(o);
    o.lpstrFile = p.data();
    o.nMaxFile = DWORD(p.size());
    o.lpstrFilter = filter;
    o.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? rsr::dialogs::save_file(&o) : rsr::dialogs::open_file(&o)))
        return {};
    auto path = path_text(fs::path(p.data()), false);
    if (save && ext && !path.ends_with(ext))
    {
        if (path.ends_with(".json"))
            path.resize(path.size() - 5);
        path += ext;
    }
    return path;
}
constexpr const wchar_t *kDocFilter = L"Prompts (*.rutinteract.json)\0*.rutinteract.json\0All files\0*.*\0\0";
bool save(Ui &u, bool as)
{
    if (!u.open)
        return false;
    std::string path = u.path;
    if (as || path.empty())
    {
        path = file_dialog(true, kDocFilter, ".rutinteract.json",
                           path.empty() ? gs(u.doc, "mod") + ".rutinteract.json" : path);
        if (path.empty())
            return false;
    }
    try
    {
        write(path_utf8(path), pretty(u.doc));
    }
    catch (const std::exception &e)
    {
        u.notice = e.what();
        return false;
    }
    u.path = path;
    u.dirty = false;
    log(u, "Saved " + path);
    RSR_TUT_EVENT("reconnect.saved");
    return true;
}
bool confirm_close(HWND owner)
{
    auto &u = view();
    if (!u.open || !u.dirty || (!u.path.empty() && ui::tutorial::in_workspace(path_utf8(u.path))))
        return true;
    const int answer = rsr::dialogs::message(owner, L"The prompts have unsaved changes. Save them first?", L"ReInterface",
                                             MB_YESNOCANCEL | MB_ICONQUESTION);
    if (answer == IDNO || (answer == IDYES && save(u, false)))
        return true;
    state().page = ReConnectPage;
    state().workspace = true;
    return false;
}
void open_file(Ui &u, const std::string &path)
{
    J d;
    try
    {
        d.Parse(read(path_utf8(path)).c_str());
    }
    catch (const std::exception &e)
    {
        u.notice = e.what();
        return;
    }
    if (d.HasParseError() || !d.IsObject())
    {
        u.notice = "This is not a prompts file. Prompts files end in .rutinteract.json: " + path;
        return;
    }
    u.cur = 0;
    set_doc(u, std::move(d), path, false);
    u.notice.clear();
    log(u, "Opened " + path);
}

// ---------------------------------------------------------------- worker
std::string worker_line(const Run &r, J &d)
{
    if (!r.error.empty())
        return r.error;
    /* Every subcommand prints one JSON object last. */
    const auto at = r.out.rfind("\n{");
    const std::string tail = at == std::string::npos ? r.out : r.out.substr(at + 1);
    if (parse_object(d, tail) || parse_object(d, r.out))
        return {};
    /* The last line a stopped program printed is its reason. */
    const auto end = r.out.find_last_not_of(" \r\n");
    if (end == std::string::npos)
        return "The program that does this stopped without a message (code " + std::to_string(r.code) +
               "). Try again, then restart RUT";
    const auto line = r.out.find_last_of('\n', end);
    const auto begin = line == std::string::npos ? 0 : line + 1;
    return "The program that does this stopped: " + r.out.substr(begin, end - begin + 1);
}
void read_rules(Ui &u, const V &d)
{
    if (auto *p = member(d, "preview"); p && p->IsObject())
    {
        if (auto *v = member(*p, "tapWindow"); v && v->IsNumber())
            u.rules.tapWindow = v->GetDouble();
        if (auto *v = member(*p, "cancelMove"); v && v->IsNumber())
            u.rules.cancelMove = v->GetDouble();
        if (auto *v = member(*p, "defaultDistance"); v && v->IsNumber())
            u.rules.defaultReach = v->GetDouble();
        if (auto *v = member(*p, "maxDistance"); v && v->IsNumber())
            u.rules.maxDistance = v->GetDouble();
    }
}
bool busy(const Ui &u)
{
    return u.cmdJob.valid() || u.newJob.valid();
}
void start_cmd(Ui &u, State &s, const std::string &name, std::vector<std::string> args)
{
    if (busy(u))
        return;
    u.cmdName = name;
    log(u, name + " started");
    u.cmdJob =
        std::async(std::launch::async, [python = s.python, args = std::move(args)] { return run(python, args); });
}
void new_doc(Ui &u, State &s)
{
    if (busy(u))
        return;
    const auto file = path_text(scratch_dir(u) / "new.rutinteract.json", false);
    std::error_code ec;
    fs::remove(path_utf8(file), ec);
    u.cmdDir = file;
    u.newJob = std::async(std::launch::async,
                          [python = s.python, file] { return run(python, {"interact", "new", "--out", file}); });
}
void report_issues(Ui &u, const V &d, const char *list, const char *label)
{
    if (auto *e = member(d, list); e && e->IsArray())
        for (auto &x : e->GetArray())
        {
            std::string where;
            const int i = int(num(member(x, "item"), -1));
            if (auto *it = item(u, i))
                where = gs(*it, "name");
            if (const auto field = field_label(text_of(member(x, "field"))); !field.empty())
                where += (where.empty() ? "" : ", ") + field;
            log(u, std::string(label) + (where.empty() ? "" : " in " + where) + ": " + text_of(member(x, "message")));
        }
}
void finished(Ui &u, std::string text)
{
    u.done = std::move(text);
    u.doneRev = u.rev;
}
void finish_cmd(Ui &u, Run r)
{
    J d;
    const auto error = worker_line(r, d);
    const auto name = u.cmdName;
    u.cmdName.clear();
    if (!error.empty())
    {
        log(u, name + " failed: " + error);
        u.notice = name + " failed: " + error;
        return;
    }
    read_rules(u, d);
    report_issues(u, d, "errors", "Error");
    report_issues(u, d, "warnings", "Warning");
    const bool ok = gb(d, "ok");
    /* Refusals (for example install into a mod folder RUT did not write) surface as a notice, not only in the log. */
    if (!ok)
        if (auto *e = member(d, "errors"); e && e->IsArray() && !e->Empty())
            u.notice = name + ": " + text_of(member((*e)[0], "message"));
    if (name == "From a map" && ok)
    {
        J merged;
        try
        {
            merged.Parse(read(path_utf8(u.cmdDir)).c_str());
        }
        catch (const std::exception &e)
        {
            u.notice = name + " failed: " + e.what();
            log(u, u.notice);
            return;
        }
        if (merged.HasParseError() || !merged.IsObject())
        {
            u.notice = name + ": the prompts it made could not be read. Your prompts did not change. Try again.";
            log(u, u.notice);
            return;
        }
        const int deletedAt = u.deletedAt; // the same document with more prompts, so Bring back stays
        set_doc(u, std::move(merged), u.path, true);
        u.deletedAt = deletedAt;
        const auto added = int64_t(num(member(d, "added"), 0));
        log(u, "Added " + counted(added, "prompt") + " from the map");
        if (added)
            finished(u, "Added " + counted(added, "prompt") + " from the map");
        else
            u.notice = "Nothing was added: no new entity in this map has both a script name and a model. Give one a "
                       "script name in ReBuild, or choose New.";
        return;
    }
    if (auto *w = member(d, "written"); w && w->IsArray())
    {
        for (auto &f : w->GetArray())
            if (f.IsString())
                log(u, std::string("Wrote ") + f.GetString());
        log(u, name + (ok ? " finished: " : " stopped: ") + counted(w->Size(), "file"));
        if (ok)
            finished(u, name + ": done, " + counted(w->Size(), "file") + " written");
        if (name == "Save as mod" && ok)
            RSR_TUT_EVENT("reconnect.exported");
        return;
    }
    log(u, name + (ok ? " passed" : " found problems"));
    if (ok)
        finished(u, name + ": no problems");
    if (name == "Validate")
        RSR_TUT_EVENT("reconnect.validated");
}
/* generate, validate and export check functions against the configured game's scripts when one is set. */
std::vector<std::string> doc_args(const char *action, const std::string &file, State &s)
{
    std::vector<std::string> a{"interact", action, "--doc", file};
    if (auto game = std::string(skit::game_root(s)); !game.empty())
        a.insert(a.end(), {"--game", game});
    return a;
}
void schedule_generate(Ui &u, State &s)
{
    if (!u.open || u.genJob.valid() || u.rev == u.sentRev || (u.editAt >= 0 && ImGui::GetTime() - u.editAt < .3))
        return;
    std::string file;
    try
    {
        file = path_text(write_scratch(u, "live.rutinteract.json"), false);
    }
    catch (const std::exception &e)
    {
        u.genError = e.what();
        u.sentRev = u.rev;
        return;
    }
    u.sentRev = u.rev;
    u.genJob = std::async(std::launch::async,
                          [python = s.python, args = doc_args("generate", file, s)] { return run(python, args); });
}
void apply_generate(Ui &u, const Run &r)
{
    J d;
    const auto error = worker_line(r, d);
    u.genRev = u.sentRev;
    if (!error.empty())
    {
        u.genError = error;
        u.hasGen = false;
        return;
    }
    read_rules(u, d);
    u.gen.Swap(d);
    u.hasGen = true;
    u.genError.clear();
}
std::string doc_file(Ui &u)
{
    try
    {
        return path_text(write_scratch(u, "live.rutinteract.json"), false);
    }
    catch (const std::exception &e)
    {
        u.notice = e.what();
        return {};
    }
}
void do_validate(Ui &u, State &s)
{
    if (auto f = doc_file(u); !f.empty())
        start_cmd(u, s, "Validate", doc_args("validate", f, s));
}
void do_export(Ui &u, State &s)
{
    if (busy(u))
        return;
    if (auto d = pick(true); !d.empty())
        u.exportDir = d;
    else
        return;
    if (auto f = doc_file(u); !f.empty())
    {
        auto a = doc_args("export", f, s);
        // The files belong in the chosen folder, so an earlier run with another folder never stands in for this one.
        a.insert(a.end(), {"--out", u.exportDir, "--stage-cache", "off"});
        start_cmd(u, s, "Save as mod", std::move(a));
    }
}
void do_install(Ui &u, State &s)
{
    if (busy(u))
        return;
    auto game = skit::game_root(s);
    if (game.empty())
        game = pick(true);
    if (game.empty())
    {
        u.notice = "Nothing was installed. Choose the folder with r5apex.exe in it, or set the game folder in "
                   "Settings.";
        return;
    }
    if (auto f = doc_file(u); !f.empty())
        start_cmd(u, s, "Install to game", {"interact", "install", "--doc", f, "--game", game, "--stage-cache", "off"});
}
void do_import(Ui &u, State &s)
{
    if (busy(u))
        return;
    const auto map =
        file_dialog(false, L"Maps (*.bsp;*.ent)\0*.bsp;*.ent\0All files\0*.*\0\0", nullptr);
    if (map.empty())
        return;
    std::string f;
    try
    {
        f = path_text(write_scratch(u, "import.rutinteract.json"), false);
    }
    catch (const std::exception &e)
    {
        u.notice = e.what();
        return;
    }
    u.cmdDir = f;
    start_cmd(u, s, "From a map", {"interact", "import-map", "--map", map, "--doc", f});
}
void poll(Ui &u, State &s)
{
    if (ready(u.newJob))
    {
        auto r = u.newJob.get();
        J d;
        const auto error = worker_line(r, d);
        J doc;
        bool loaded = false;
        try
        {
            if (fs::exists(path_utf8(u.cmdDir)))
            {
                doc.Parse(read(path_utf8(u.cmdDir)).c_str());
                loaded = !doc.HasParseError() && doc.IsObject();
            }
        }
        catch (const std::exception &)
        {
        }
        if (loaded)
        {
            u.cur = 0;
            set_doc(u, std::move(doc), "", true);
            log(u, "New prompts");
        }
        else
            u.notice = "New prompts could not be made: " +
                       (error.empty() ? std::string("the file is missing. Try again.") : error);
    }
    if (ready(u.cmdJob))
        finish_cmd(u, u.cmdJob.get());
    if (ready(u.genJob))
        apply_generate(u, u.genJob.get());
    schedule_generate(u, s);
}
bool loading()
{
    auto &u = view();
    return u.genJob.valid() || u.cmdJob.valid() || u.newJob.valid();
}

// ---------------------------------------------------------------- items
/* Flow starts on the first key press that is turned on. */
void select_item(Ui &u, int i)
{
    u.cur = std::clamp(i, 0, std::max(0, count(u) - 1));
    u.busy = false;
    u.key = 0;
    u.stepSlot = 0;
    u.stepAction = -1;
    if (auto *it = item(u))
        for (int n = 0; n < int(std::size(kSlots)); ++n)
            if (auto *d = member(*it, kSlots[n].key); d && gb(*d, "on"))
            {
                u.stepSlot = n;
                break;
            }
}
std::string unique_id(Ui &u, const std::string &base)
{
    std::set<std::string> ids;
    if (auto *a = items(u))
        for (auto &it : a->GetArray())
            ids.insert(gs(it, "id"));
    for (int n = count(u) + 1;; ++n)
    {
        auto id = base + "_" + std::to_string(n);
        if (!ids.contains(id))
            return id;
    }
}
/* Adds a prompt: a blank one, a copy of `from`, or `from` itself with its own name (a sample). */
void add_item(Ui &u, const V *from = nullptr, bool sample = false)
{
    auto &a = u.doc.GetAllocator();
    if (!u.doc.IsObject())
        u.doc.SetObject();
    V copy(rapidjson::kObjectType);
    if (from)
        copy.CopyFrom(*from, a);
    else
    {
        for (auto &s : kSlots)
        {
            V sl(rapidjson::kObjectType);
            sl.AddMember("on", false, a);
            sl.AddMember("text", "", a);
            sl.AddMember("actions", V(rapidjson::kArrayType), a);
            copy.AddMember(V(s.key, a), std::move(sl), a);
        }
        copy.AddMember("place", "map", a);
        copy.AddMember("group", V(kGroups[0], a), a);
    }
    const auto id = unique_id(u, sample ? gs(*from, "id") : "prompt");
    const auto name = sample ? gs(*from, "name") : "Prompt " + id.substr(id.rfind('_') + 1);
    if (copy.HasMember("name"))
        copy["name"].SetString(name.c_str(), a);
    else
        copy.AddMember("name", V(name.c_str(), a), a);
    if (copy.HasMember("id"))
        copy["id"].SetString(id.c_str(), a);
    else
        copy.AddMember("id", V(id.c_str(), a), a);
    auto &list = arr(u, u.doc, "items");
    list.PushBack(std::move(copy), a);
    select_item(u, int(list.Size()) - 1);
    touched(u);
    RSR_TUT_EVENT("reconnect.item_added");
}
void delete_item(Ui &u)
{
    auto *a = items(u);
    if (!a || u.cur < 0 || u.cur >= int(a->Size()))
        return;
    u.deletedAt = u.cur;
    u.deleted.CopyFrom((*a)[unsigned(u.cur)], u.deleted.GetAllocator());
    const auto name = gs(u.deleted, "name");
    a->Erase(a->Begin() + u.cur);
    select_item(u, u.cur);
    touched(u);
    log(u, "Deleted " + name);
    finished(u, "Deleted " + name + ". To get it back, choose New, then Bring back.");
    RSR_TUT_EVENT("reconnect.item_deleted");
}
/* Puts the prompt deleted last back where it was. */
void restore_item(Ui &u)
{
    if (u.deletedAt < 0)
        return;
    auto &a = u.doc.GetAllocator();
    V copy(u.deleted, a);
    const auto id = gs(copy, "id");
    for (int i = 0; i < count(u); ++i)
        if (auto *it = item(u, i); it && gs(*it, "id") == id)
            put(u, copy, "id", V(unique_id(u, "prompt").c_str(), a));
    auto &list = arr(u, u.doc, "items");
    list.PushBack(std::move(copy), a);
    const int at = std::min(u.deletedAt, int(list.Size()) - 1);
    for (int i = int(list.Size()) - 1; i > at; --i)
        list[unsigned(i)].Swap(list[unsigned(i - 1)]);
    u.deletedAt = -1;
    select_item(u, at);
    touched(u);
    log(u, "Brought back " + gs(list[unsigned(at)], "name"));
}

/* ReBuild selection: the first selected entity (or the entity owning a selected brush). */
const map::Entity *rebuild_selection()
{
    const auto &ed = map_editor_session();
    if (ed.selection().empty())
        return nullptr;
    for (const auto id : ed.selection())
        for (const auto &e : ed.document().entities)
        {
            if (e.id == id)
                return &e;
            for (const auto &b : e.brushes)
                if (b.id == id)
                    return &e;
        }
    return nullptr;
}
void pick_in_rebuild(Ui &u, State &s)
{
    auto *it = item(u);
    if (!it)
        return;
    const auto *e = rebuild_selection();
    if (!e)
    {
        switch_module(s, ui::Module::ReBuild);
        u.notice = "Select an entity in ReBuild, then use Pick in ReBuild again";
        return;
    }
    const auto place = gs(*it, "place");
    auto &a = u.doc.GetAllocator();
    if (place == "spawn")
    {
        if (auto model = e->property("model"); !model.empty())
            ps(u, *it, "model", model);
        const auto o = e->origin();
        V p(rapidjson::kArrayType);
        p.PushBack(o.x, a).PushBack(o.y, a).PushBack(o.z, a);
        put(u, *it, "pos", std::move(p));
        double ang[3]{};
        std::istringstream in(e->property("angles"));
        in >> ang[0] >> ang[1] >> ang[2];
        V g(rapidjson::kArrayType);
        g.PushBack(ang[0], a).PushBack(ang[1], a).PushBack(ang[2], a);
        put(u, *it, "ang", std::move(g));
        log(u, "Picked " + e->property("classname") + " from ReBuild");
    }
    else
    {
        const auto name = e->property("script_name");
        if (name.empty())
        {
            u.notice = "The selected " + e->property("classname") +
                       " has no script name. Give it one in ReBuild, then use Pick in ReBuild again";
            return;
        }
        ps(u, *it, "target", name);
        if (auto cls = e->property("classname"); !cls.empty())
            ps(u, *it, "classname", cls);
        log(u, "Picked " + name + " from ReBuild");
    }
}

// ---------------------------------------------------------------- preview simulation
constexpr const char *kSampleText = "Sample Text"; // shown wherever a RUI text box was left empty
std::string or_sample(std::string v)
{
    return v.empty() ? std::string(kSampleText) : v;
}
double reach(Ui &u)
{
    auto *it = item(u);
    const double d = it ? gn(*it, "dist") : 0;
    return d > 0 ? d : u.rules.defaultReach;
}
bool usable(Ui &u, double now)
{
    auto *it = item(u);
    return it && u.dist <= reach(u) && !u.used.contains(gs(*it, "id")) && now > u.coolUntil;
}
bool slot_on(Ui &u, const char *k)
{
    auto *it = item(u);
    auto *d = it ? member(*it, k) : nullptr;
    return d && gb(*d, "on");
}
void fire(Ui &u, const char *slot, const char *label)
{
    auto *it = item(u);
    if (!it)
        return;
    std::string list, message;
    if (auto *d = member(*it, slot))
        if (auto *acts = member(*d, "actions"); acts && acts->IsArray())
            for (auto &a : acts->GetArray())
            {
                const auto t = gs(a, "type"), v = gs(a, "value");
                const char *l = action_label(t);
                if (!list.empty())
                    list += ", ";
                list += std::string(l ? l : t.c_str()) + " " + v;
                if (t == "message" && message.empty())
                    message = or_sample(v);
            }
    log(u, std::string(label) + ": " + (list.empty() ? "no actions" : list));
    if (std::string_view(slot) == "tap")
        RSR_TUT_EVENT("reconnect.press_ran");
    else if (std::string_view(slot) == "hold")
        RSR_TUT_EVENT("reconnect.hold_ran");
    if (!message.empty())
    {
        u.msg = message;
        u.msgStart = ImGui::GetTime();
    }
    if (gb(*it, "single"))
        u.used.insert(gs(*it, "id"));
    else if (const double c = gn(*it, "cooldown"); c > 0)
        u.coolUntil = ImGui::GetTime() + c;
}
void key_down(Ui &u, int key)
{
    const double now = ImGui::GetTime();
    if (u.key || !usable(u, now))
        return;
    u.key = key;
    u.start = now;
    if (key == 2)
    {
        if (slot_on(u, "alt"))
            fire(u, "alt", "Alternate");
        return;
    }
    if (slot_on(u, "hold"))
    {
        u.busy = true;
        u.from = u.dist;
        log(u, "Hold started");
    }
    else if (slot_on(u, "tap"))
        fire(u, "tap", "Press");
}
double tap_window(Ui &u)
{
    auto *it = item(u);
    auto *h = it ? member(*it, "hold") : nullptr;
    auto *v = h ? member(*h, "tapWindow") : nullptr;
    return v && v->IsNumber() && v->GetDouble() > 0 ? v->GetDouble() : u.rules.tapWindow;
}
void key_up(Ui &u)
{
    if (u.busy)
    {
        const double t = ImGui::GetTime() - u.start;
        u.busy = false;
        if (slot_on(u, "tap") && t <= tap_window(u))
            fire(u, "tap", "Press");
        else
        {
            char b[64];
            std::snprintf(b, sizeof b, "Hold cancelled: released after %.2f s", t);
            log(u, b);
            RSR_TUT_EVENT("reconnect.hold_cancelled");
        }
    }
    u.key = 0;
}
double hold_seconds(Ui &u)
{
    auto *it = item(u);
    auto *h = it ? member(*it, "hold") : nullptr;
    return h ? std::max(.01, gn(*h, "duration")) : 1;
}
void tick(Ui &u)
{
    if (!u.busy)
        return;
    if (u.captureHold >= 0)
        u.start = ImGui::GetTime() - hold_seconds(u) * u.captureHold;
    const double p = (ImGui::GetTime() - u.start) / hold_seconds(u);
    if (std::abs(u.dist - u.from) > u.rules.cancelMove)
    {
        u.busy = false;
        char b[64];
        std::snprintf(b, sizeof b, "Hold cancelled: moved more than %g units", u.rules.cancelMove);
        log(u, b);
        RSR_TUT_EVENT("reconnect.hold_cancelled");
    }
    else if (p >= 1)
    {
        u.busy = false;
        fire(u, "hold", "Hold");
    }
}
float ring_pop(float t)
{
    for (size_t n = 1; n < std::size(kRingPop); ++n)
    {
        const auto &a = kRingPop[n - 1];
        const auto &b = kRingPop[n];
        if (t < b.t)
        {
            const float d = b.t - a.t, x = (t - a.t) / d, x2 = x * x, x3 = x2 * x;
            return (2 * x3 - 3 * x2 + 1) * a.value + (x3 - 2 * x2 + x) * d * a.slope + (-2 * x3 + 3 * x2) * b.value +
                   (x3 - x2) * d * b.slope;
        }
    }
    return kRingPop[std::size(kRingPop) - 1].value;
}
/* Prompt text with %use%, %use_long% and %use_alt% (optionally %&...%) shown as the bound key.
   Localization tokens show as written. */
std::string markup(const std::string &text, bool pad)
{
    std::string o;
    for (size_t i = 0; i < text.size();)
    {
        if (text[i] == '%')
        {
            const auto end = text.find('%', i + 1);
            if (end != std::string::npos)
            {
                auto name = std::string_view(text).substr(i + 1, end - i - 1);
                if (!name.empty() && name[0] == '&')
                    name.remove_prefix(1);
                if (name == "use" || name == "use_long" || name == "use_alt")
                {
                    o += '[';
                    o += binding_key(name, pad);
                    o += ']';
                    i = end + 1;
                    continue;
                }
            }
        }
        o += text[i++];
    }
    return o;
}
/* The prompt and hold progress are the game's own RUIs: decompiled from the configured game packages, evaluated
   over game time by RUT's RUI preview bindings and painted by the Native RUI renderer. */
constexpr const char *kPromptRui = "ui/hint_display.rpak";
constexpr const char *kHoldRui = "ui/extended_use_hint.rpak";
constexpr const char *kHoldPictureRui = "ui/health_use_progress.rpak"; /* a hold whose document names a picture */
/* A message action calls Dev_PrintMessage, which shows the game announcement with its default style, duration
   and colour (client/cl_announcement.gnut). eventColor is SrgbToLinear(<0.5, 0.5, 0.5>). */
constexpr const char *kMessageRui = "ui/announcement_center.rpak";
constexpr double kMessageSeconds = 7.0;
constexpr const char *kMessageColor = "[0.214041,0.214041,0.214041]";
constexpr double kRuiStart = 10.0, kRuiRate = 60.0;
Microsoft::WRL::ComPtr<ID3D11Device> previewDeviceHud; // set by universal_draw
struct HudRui
{
    J project;
    std::string path;
    std::map<double, J> frames;
    double mid = kRuiStart, shown = -1;
    NativeRuiPreview preview;
    std::shared_ptr<native_rui_preview::PreviewTree> tree;
    ImVec4 box{0, 0, 0, 0};
    bool measured = false, done = false /* the last reply applied was the final one */;
    bool approximate = false; /* the shown frame needs sizes only the renderer knows */
    native_rui_preview::MeasureFeedback measures;
};
/* One RUI on the stage. The asset is loaded once; new values are only re-evaluated into it. */
/* What a slot has asked of the evaluator, shared with its loading thread: a superseded load may not send. */
struct HudSend
{
    std::mutex m;
    int generation = 0, id = 0;
};
struct HudSlot
{
    std::shared_ptr<HudSend> send = std::make_shared<HudSend>();
    std::string key, loading, seen /* asset wanted now */, values /* last sent to the evaluator */, args, error;
    std::vector<double> times;
    bool done = false;
    double started = 0;
    std::future<std::pair<std::shared_ptr<HudRui>, std::string>> job;
    std::shared_ptr<HudRui> rui;
};
struct Hud
{
    std::map<std::string, HudSlot> slots;
    std::map<std::string, std::string> messages /* text to slot */;
    double loaded = -1; /* when the last load finished */
    std::vector<std::future<std::pair<std::shared_ptr<HudRui>, std::string>>>
        dropped; /* superseded loads still finishing */
};
using HudReply = RuiLiveReply;
using HudEval = RuiLiveEval;
inline HudEval &hud_eval()
{
    return rui_live_eval();
}
/* New values replace the bindings and frames of the loaded RUI; its textures, fonts and pipeline stay. */
void hud_apply(HudRui &h, HudReply &r)
{
    if (r.hasReport)
    {
        auto &a = h.project.GetAllocator();
        h.project.RemoveMember("preview_bindings");
        V bindings(r.report, a);
        h.project.AddMember("preview_bindings", std::move(bindings), a);
        {
            J fresh;
            fresh.CopyFrom(h.project, fresh.GetAllocator(), true);
            h.project.Swap(fresh);
        } /* drops the replaced bindings' memory */
        h.frames.clear();
        h.measured = false;
    }
    for (auto &[t, f] : r.frames)
        h.frames.insert_or_assign(t, std::move(f));
    if (!r.frames.empty())
        h.shown = -1;
    h.done = r.done;
}
struct HudRequest
{
    std::vector<fs::path> dirs;
    native_rui_preview::PackageSnapshot loaded;
    std::string python;
};
/* The package that holds an asset: the loaded packages first, then every package under the configured game
   folder (ui packages searched first). */
std::pair<fs::path, native_rui_preview::PackageSnapshot> hud_package(const HudRequest &r, const char *asset)
{
    const auto guid = rsr::string_to_guid(asset);
    const auto holds = [&](const rsr::Package &p) {
        return std::any_of(p.assets.begin(), p.assets.end(), [&](const auto &a) { return a.guid == guid; });
    };
    if (r.loaded)
        for (const auto &p : *r.loaded)
            if (holds(p))
                return {p.path, r.loaded};
    std::map<std::wstring, std::pair<int, fs::path>> latest;
    std::error_code ec;
    for (const auto &dir : r.dirs)
        for (fs::directory_iterator i(dir, ec), end; !ec && i != end; i.increment(ec))
        {
            if (i->path().extension() != ".rpak")
                continue;
            std::wstring stem = i->path().stem().wstring();
            int patch = 0;
            if (const auto at = stem.rfind(L'('); at != std::wstring::npos && stem.back() == L')')
            {
                patch = _wtoi(stem.c_str() + at + 1);
                stem.resize(at);
            }
            const auto key = (dir / stem).wstring();
            if (!latest.contains(key) || latest[key].first < patch)
                latest[key] = {patch, i->path()};
        }
    std::vector<fs::path> order;
    for (auto &[key, v] : latest)
        order.push_back(v.second);
    std::stable_partition(order.begin(), order.end(),
                          [](const fs::path &p) { return p.filename().wstring().starts_with(L"ui"); });
    for (const auto &f : order)
    {
        try
        {
            auto p = rsr::open_rpak_mapped(f);
            if (!holds(p))
                continue;
            auto set = std::make_shared<std::vector<rsr::Package>>(r.loaded ? *r.loaded : std::vector<rsr::Package>{});
            set->push_back(std::move(p));
            const auto common = f.parent_path() / "common.rpak";
            if (f != common && fs::is_regular_file(common, ec))
                try
                {
                    set->push_back(rsr::open_rpak_mapped(common));
                }
                catch (const std::exception &)
                {
                }
            return {f, set};
        }
        catch (const std::exception &)
        {
        }
    }
    throw Error(std::string(asset) +
                " was not found. Set the game folder in Settings or open the UI package in ReSearch.");
}
/* Changes when RUT's decompiler or evaluator does, so cached results never outlive the code that made them. */
std::string hud_tool_stamp()
{
    std::error_code ec;
    std::string o;
    const auto add = [&](const fs::path &f) {
        const auto t = fs::last_write_time(f, ec);
        if (!ec)
            o += std::to_string(t.time_since_epoch().count()) + ";";
    };
    add(executable());
    for (fs::recursive_directory_iterator i(root() / "modules/ReInterface/rui", ec), e; !ec && i != e; i.increment(ec))
        if (i->path().extension() == ".py")
            add(i->path());
    return o;
}
std::string hud_hash(const std::string &s)
{
    return rsr::sha256_hex(std::span(reinterpret_cast<const std::uint8_t *>(s.data()), s.size()));
}
/* Writes beside the target and renames, so parallel loads and other RUT processes only ever see complete results. */
fs::path hud_partial(const fs::path &target)
{
    auto p = target;
    p += ".partial-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetCurrentThreadId());
    return p;
}
void hud_publish(const fs::path &partial, const fs::path &target)
{
    std::error_code ec;
    rsr::publish_rename(partial, target, ec);
    if (ec)
    {
        std::error_code rm;
        fs::remove_all(partial, rm);
    }
}
/* Decompiled RUIs persist across launches, keyed by package, asset and tool version. */
void hud_load(const HudRequest &r, const char *asset, HudRui &out)
{
    const auto [pack, packages] = hud_package(r, asset);
    const auto source_key = path_text(pack, false) + "|" + std::to_string(fs::file_size(pack)) + "|" +
                            std::to_string(fs::last_write_time(pack).time_since_epoch().count()) + "|" + asset + "|" +
                            hud_tool_stamp();
    const auto folder = fs::temp_directory_path() / "ReSource" / "interact-rui-v1" / hud_hash(source_key);
    fs::create_directories(folder.parent_path());
    const auto control = folder / "control.json";
    std::string text;
    if (!fs::is_regular_file(control))
    {
        const auto partial = hud_partial(folder);
        std::error_code rm;
        fs::remove_all(partial, rm);
        const int code = process({"rui", "decompile", path_text(pack, false), "--asset", asset, "--output",
                                  path_text(partial, false), "--stage-cache", "off"},
                                 r.python, &text, nullptr);
        if (code != 0 || !fs::is_regular_file(partial / "control.json"))
        {
            fs::remove_all(partial, rm);
            throw Error(text.empty() ? std::string("Could not decompile ") + asset : text);
        }
        fs::remove_all(folder / "control.json", rm);
        if (!fs::is_regular_file(control))
        {
            fs::remove(folder, rm);
            hud_publish(partial, folder);
        }
        else
            fs::remove_all(partial, rm);
        if (!fs::is_regular_file(control))
            throw Error(std::string("Could not store the decompiled ") + asset);
    }
    const auto source = read(control);
    if (out.project.Parse(source.c_str()).HasParseError())
        throw Error(std::string("The decompiled RUI cannot be read: ") + asset);
    out.path = path_text(control, false);
    out.tree = std::make_shared<native_rui_preview::PreviewTree>(packages, previewDeviceHud.Get(), r.python);
}
/* Composes the frame at a game time: the frame's values replace the static bindings. */
void hud_frame(HudRui &h, const std::string &python, double time)
{
    if (h.frames.empty())
        return;
    auto at = h.frames.upper_bound(time + 1e-6);
    if (at != h.frames.begin())
        --at;
    bool pending = false;
    for (auto &f : h.preview.pendingDirectories)
        pending |= f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    if (at->first == h.shown && !pending)
        return;
    J project;
    project.CopyFrom(h.project, project.GetAllocator());
    h.preview = load_played_rui_preview(project, at->second, h.path, previewDeviceHud.Get(), {}, {}, python, h.tree,
                                        h.preview.pipeline);
    h.approximate = native_rui_preview::MeasureFeedback::approximate(at->second);
    h.shown = at->first;
}
std::string hud_json(const std::vector<std::pair<const char *, std::string>> &strings, const std::string &numbers)
{
    J d;
    d.SetObject();
    auto &a = d.GetAllocator();
    for (auto &[k, v] : strings)
        d.AddMember(V(k, a), V(v.c_str(), a), a);
    rapidjson::StringBuffer b;
    rapidjson::Writer<rapidjson::StringBuffer> w(b);
    d.Accept(w);
    std::string o = b.GetString();
    if (!numbers.empty())
        o = o.substr(0, o.size() - 1) + (o.size() > 2 ? "," : "") + numbers + "}";
    return o;
}
std::vector<double> hud_times(double seconds)
{
    std::vector<double> times;
    const int frames = std::max(1, int(std::ceil(seconds * kRuiRate)));
    for (int i = 0; i <= frames; ++i)
        times.push_back(kRuiStart + std::min(seconds, i / kRuiRate));
    return times;
}
/* Keeps the RUIs in step with the current item; the previous ones stay on screen while new ones load. */
Hud &hud_update(Ui &u)
{
    static Hud h;
    auto &s = state();
    auto *it = item(u);
    if (!it)
        return h;
    std::string prompt, busy, icon;
    for (auto &k : kSlots)
        if (auto *sl = member(*it, k.key); sl && gb(*sl, "on"))
        {
            if (!prompt.empty())
                prompt += '\n';
            prompt += markup(or_sample(gs(*sl, "text")), u.pad);
        }
    if (auto *hold = member(*it, "hold"))
    {
        busy = or_sample(gs(*hold, "busy"));
        icon = gs(*hold, "icon");
    }
    HudRequest r;
    const double seconds = hold_seconds(u);
    r.python = s.python;
    r.loaded = s.ruiPackages;
    /* Candidate package folders; hud_package skips any that do not exist, so no file system query runs per frame. */
    if (const auto g = s.deps.find("gamePaks"); g != s.deps.end() && !g->second.empty())
    {
        const fs::path root = path_utf8(g->second);
        r.dirs = {root, root / "Win64", root / "paks" / "Win64"};
    }
    const auto promptArgs = hud_json({{"hintText", prompt}}, "");
    std::map<std::string, std::string> messageArgs;
    char times[96];
    std::snprintf(times, sizeof times, "%s\"startTime\":%.6f,\"endTime\":%.6f", icon.empty() ? "" : "\"isVisible\":1,",
                  kRuiStart, kRuiStart + seconds);
    /* The same values as the made script: DefaultExtendedUseRui, or the script's own function for a picture. */
    const auto holdArgs =
        icon.empty()
            ? hud_json({{"holdButtonHint", binding_key(kSlots[1].binding, u.pad)}, {"hintText", busy}}, times)
            : hud_json({{"icon", icon}, {"hintKeyboardMouse", busy}, {"hintController", busy}}, times);
    for (auto &k : kSlots)
        if (auto *sl = member(*it, k.key); sl && gb(*sl, "on"))
            if (auto *acts = member(*sl, "actions"); acts && acts->IsArray())
                for (auto &a : acts->GetArray())
                    if (gs(a, "type") == "message")
                    {
                        const std::string text = or_sample(gs(a, "value"));
                        std::snprintf(times, sizeof times, "\"startTime\":%.6f,\"duration\":%.6f,\"eventColor\":%s",
                                      kRuiStart, kMessageSeconds, kMessageColor);
                        messageArgs[text] = hud_json({{"messageText", text}, {"messageSubText", ""}}, times);
                    }
    std::string source = std::to_string(reinterpret_cast<std::uintptr_t>(r.loaded.get()));
    for (auto &d : r.dirs)
        source += path_text(d, false);
    /* Every RUI loads on its own, once, and appears as soon as it is ready; after that only its values are sent. */
    std::set<std::string> wanted;
    const auto want = [&](const std::string &name, const char *asset, const std::string &args,
                          std::vector<double> times) {
        wanted.insert(name);
        auto &slot = h.slots[name];
        slot.seen = source + asset;
        if (!previewDeviceHud)
            return;
        const auto values = args + std::to_string(times.size()) + "@" + std::to_string(times.back());
        /* The middle instant goes first: the RUI is framed by it. */
        const double mid = times[times.size() / 2];
        std::rotate(times.begin(), times.begin() + times.size() / 2, times.begin() + times.size() / 2 + 1);
        if (slot.seen != (slot.job.valid() ? slot.loading : slot.key) ||
            (!slot.job.valid() && !slot.rui && values != slot.values))
        {
            if (slot.job.valid())
                h.dropped.push_back(std::move(slot.job));
            slot.started = ImGui::GetTime();
            slot.loading = slot.seen;
            slot.values = values;
            slot.args = args;
            slot.times = times;
            slot.error.clear();
            slot.done = false;
            slot.rui.reset();
            slot.key.clear();
            slot.job = std::async(std::launch::async, [r, name, asset, args, mid, times = std::move(times),
                                                       send = slot.send, generation = [&] {
                                                           std::scoped_lock lock(slot.send->m);
                                                           return ++slot.send->generation;
                                                       }()]() mutable {
                auto rui = std::make_shared<HudRui>();
                std::string error;
                try
                {
                    hud_load(r, asset, *rui);
                    rui->mid = mid;
                    int id = 0;
                    {
                        std::scoped_lock lock(send->m);
                        if (generation != send->generation)
                            throw Error("Superseded");
                        id = send->id = hud_eval().request(r.python, name, rui->path, args, times, send->id);
                    }
                    HudReply reply;
                    if (!hud_eval().take(id, reply, true))
                        throw Error("The preview gave no result");
                    if (!reply.error.empty())
                        throw Error(reply.error);
                    hud_apply(*rui, reply);
                    /* First compose off the UI thread: fonts and texture directories are in before the RUI is shown. */
                    hud_frame(*rui, r.python, mid);
                    while (!rui->preview.pendingDirectories.empty())
                    {
                        for (auto &f : rui->preview.pendingDirectories)
                            f.wait();
                        rui->shown = -1;
                        hud_frame(*rui, r.python, mid);
                    }
                }
                catch (const std::exception &e)
                {
                    error = e.what();
                    rui.reset();
                }
                return std::pair{rui, error};
            });
        }
        else if (!slot.job.valid() && slot.rui && values != slot.values)
        {
            slot.values = values;
            slot.args = args;
            slot.times = times;
            slot.error.clear();
            slot.done = false;
            slot.rui->measures.clear();
            slot.rui->approximate = false;
            try
            {
                std::scoped_lock lock(slot.send->m);
                slot.send->id = hud_eval().request(r.python, name, slot.rui->path, args, times, slot.send->id);
                slot.rui->mid = mid;
            }
            catch (const std::exception &e)
            {
                slot.error = e.what();
                slot.done = true;
            }
        }
    };
    want("prompt", kPromptRui, promptArgs, {kRuiStart});
    want("hold", icon.empty() ? kHoldRui : kHoldPictureRui, holdArgs, hud_times(seconds));
    h.messages.clear();
    for (auto &[text, args] : messageArgs)
    {
        const auto name = "message " + std::to_string(h.messages.size());
        h.messages[text] = name;
        want(name, kMessageRui, args, hud_times(kMessageSeconds));
    }
    std::erase_if(h.dropped, [](auto &f) { return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
    for (auto i = h.slots.begin(); i != h.slots.end();)
    {
        auto &slot = i->second;
        const bool ready =
            slot.job.valid() && (u.capture || slot.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready);
        if (ready)
        {
            auto [rui, error] = slot.job.get();
            slot.rui = std::move(rui);
            slot.error = std::move(error);
            slot.key = slot.loading;
            slot.done = slot.rui && slot.rui->done;
            h.loaded = ImGui::GetTime();
        }
        if (!slot.job.valid() && slot.rui && !slot.done)
        {
            HudReply reply;
            while (!slot.done && hud_eval().take(slot.send->id, reply, u.capture))
            {
                slot.done = reply.done;
                if (!reply.error.empty())
                    slot.error = reply.error;
                else
                    hud_apply(*slot.rui, reply);
            }
        }
        /* The callback calculated with a size only the renderer knows: evaluate again with it. */
        else if (!slot.job.valid() && slot.rui && slot.error.empty() && slot.rui->approximate &&
                 slot.rui->measures.learn(slot.rui->preview))
        {
            slot.done = slot.rui->approximate = false;
            try
            {
                std::scoped_lock lock(slot.send->m);
                slot.send->id = hud_eval().request(r.python, i->first, slot.rui->path, slot.args, slot.times,
                                                   slot.send->id, 0.0, slot.rui->measures.request());
            }
            catch (const std::exception &e)
            {
                slot.error = e.what();
                slot.done = true;
            }
        }
        if (!wanted.contains(i->first) && !slot.job.valid())
            i = h.slots.erase(i);
        else
            ++i;
    }
    return h;
}
bool hud_draw(HudRui &r, ImDrawList *d, ImVec2 origin, float width)
{
    auto &p = r.preview;
    if (!p.error.empty() || p.layers.empty() || p.width <= 0)
        return false;
    const float scale = width / p.width;
    native_rui_preview::paint_layers(p, d, origin, scale, {0, 0}, native_rui_preview::use_additive_preview(p), nullptr,
                                     p.width * scale, p.height * scale);
    return true;
}
/* Grows box (HUD reference pixels) by what the RUI visibly draws: painted into a list that is never rendered. */
void hud_bounds(HudRui &r, ImVec4 &box)
{
    if (r.preview.width <= 0)
        return;
    ImDrawList scratch(ImGui::GetDrawListSharedData());
    scratch._ResetForNewFrame();
    scratch.PushTextureID(ImGui::GetIO().Fonts->TexID);
    scratch.PushClipRect({-1e7f, -1e7f}, {1e7f, 1e7f});
    if (!hud_draw(r, &scratch, {0, 0}, float(kRefW)))
        return;
    for (const auto &v : scratch.VtxBuffer)
        if (v.col & IM_COL32_A_MASK)
        {
            const float x = std::clamp(v.pos.x, 0.f, float(kRefW)), y = std::clamp(v.pos.y, 0.f, float(kRefH));
            box = {std::min(box.x, x), std::min(box.y, y), std::max(box.z, x), std::max(box.w, y)};
        }
}
void stage(Ui &u, ImVec2 size)
{
    auto *d = ImGui::GetWindowDrawList();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##stage", size);
    RSR_TUT_TARGET("reconnect.stage");
    d->AddRectFilled(o, {o.x + size.x, o.y + size.y}, IM_COL32(0, 0, 0, 255));
    const float k = std::min(size.x / kRefW, size.y / kRefH);
    const ImVec2 b{o.x + (size.x - kRefW * k) * .5f, o.y + (size.y - kRefH * k) * .5f};
    d->PushClipRect(o, {o.x + size.x, o.y + size.y}, true);
    const double now = ImGui::GetTime();
    auto *it = item(u);
    ImFont *font = ImGui::GetFont();
    if (it)
    {
        auto &h = hud_update(u);
        const auto slot = [&](const std::string &name) -> HudSlot * {
            const auto i = h.slots.find(name);
            return i == h.slots.end() ? nullptr : &i->second;
        };
        const auto rui = [&](const std::string &name) -> HudRui * {
            auto *v = slot(name);
            return v && !v->job.valid() && v->rui && v->key == v->seen && !v->rui->frames.empty() ? v->rui.get()
                                                                                                  : nullptr;
        };
        const auto found = h.messages.find(u.msg);
        const std::string messageSlot = found == h.messages.end() ? std::string() : found->second;
        HudRui *prompt = rui("prompt");
        HudRui *hold = rui("hold");
        HudRui *message = now - u.msgStart < kMessageSeconds ? rui(messageSlot) : nullptr;
        if (u.busy && hold)
            hud_frame(*hold, state().python, kRuiStart + (now - u.start));
        if (prompt)
            hud_frame(*prompt, state().python, kRuiStart);
        if (message)
            hud_frame(*message, state().python, kRuiStart + (now - u.msgStart));
        {
            /* Each RUI is framed by what it draws mid-animation, measured once, so it sits still and readable. */
            const auto measure = [&](HudRui *r) {
                if (!r)
                    return false;
                if (!r->measured && !r->frames.empty())
                {
                    hud_frame(*r, state().python, r->mid);
                    ImVec4 box{float(kRefW), float(kRefH), 0, 0};
                    hud_bounds(*r, box);
                    if (box.z > box.x && box.w > box.y)
                    {
                        r->box = box;
                        r->measured = true;
                    }
                }
                return r->measured;
            };
            /* Each RUI fills the area it is given, centred. */
            const float pad = ImGui::GetFontSize();
            const auto draw = [&](HudRui *r, float top, float bottom) {
                if (!measure(r))
                    return false;
                const auto &box = r->box;
                const float z = std::min(std::max(1.f, size.x - pad * 2) / (box.z - box.x),
                                         std::max(1.f, bottom - top - pad * 2) / (box.w - box.y));
                return hud_draw(*r, d,
                                {o.x + size.x * .5f - (box.x + box.z) * .5f * z,
                                 o.y + (top + bottom) * .5f - (box.y + box.w) * .5f * z},
                                kRefW * z);
            };
            HudRui *main = u.busy ? hold : prompt;
            bool placed = true;
            /* An item with a message keeps the space above for it, so nothing moves when it appears. */
            const float split = rui(messageSlot) ? size.y / 3 : 0;
            if (main && (u.busy || usable(u, now)))
            {
                const bool fresh = !main->measured;
                placed = draw(main, split, size.y);
                if (fresh && u.busy)
                    hud_frame(*main, state().python, kRuiStart + (now - u.start));
            }
            if (message)
            {
                const bool fresh = !message->measured;
                draw(message, 0, split);
                if (fresh)
                    hud_frame(*message, state().python, kRuiStart + (now - u.msgStart));
            }
            /* A RUI still loading or failed says so; the others keep drawing. */
            std::string status;
            const HudSlot *shown = slot(u.busy ? "hold" : "prompt");
            if (shown && !shown->job.valid() && !shown->error.empty())
                status = shown->error;
            else if (main && placed)
                status = main->preview.error;
            if (const HudSlot *v = message || now - u.msgStart >= kMessageSeconds ? nullptr : slot(messageSlot);
                v && !v->error.empty())
                status = v->error;
            if (message && !message->preview.error.empty())
                status = message->preview.error;
            /* Every load in flight is named with its elapsed time, then Ready, so nothing has to be tried to see
               whether it is there. */
            std::string progress;
            for (const auto &[name, v] : h.slots)
                if (v.job.valid())
                {
                    const auto what = name == "prompt" ? std::string("use prompt")
                                      : name == "hold" ? std::string("hold bar")
                                                       : std::string("message");
                    progress += "Loading the " + what + "  " + std::to_string(int(now - v.started)) + " s\n";
                }
            if (progress.empty() && h.loaded >= 0 && now - h.loaded < 2)
                progress = "Ready\n";
            float y = o.y + 68 * ui::met().scale; // below the plates on the picture
            if (!progress.empty())
            {
                d->AddText(font, ImGui::GetFontSize(), {o.x + 8, y}, IM_COL32(255, 255, 255, 255), progress.c_str());
                y += ImGui::CalcTextSize(progress.c_str()).y;
            }
            if (!status.empty())
                d->AddText(font, ImGui::GetFontSize(), {o.x + 8, y}, IM_COL32(255, 120, 100, 255), status.c_str(),
                           nullptr, size.x - 16);
        }
    }
    d->PopClipRect();
}

// ---------------------------------------------------------------- widgets
float sc()
{
    return ui::met().scale;
}
/* Tutorial bindings for document fields, called directly after the field. A write reaches the document only while a
   tutorial example is open, so neither a script line nor the write-back after a tutorial can touch the user's own. */
template <typename Bind> void tut_text(Ui &u, V &o, const char *k, Bind bind)
{
    if (!ui::tutorial::g_live)
        return;
    std::string v = gs(o, k);
    if (bind(&v) && u.practice)
        ps(u, o, k, v);
}
template <typename Bind> void tut_num(Ui &u, V &o, const char *k, Bind bind)
{
    if (!ui::tutorial::g_live)
        return;
    float v = float(gn(o, k));
    if (bind(&v) && u.practice)
        pn(u, o, k, std::round(double(v) * 1e4) / 1e4);
}
template <typename Bind> void tut_check(Ui &u, V &o, const char *k, Bind bind)
{
    if (!ui::tutorial::g_live)
        return;
    bool v = gb(o, k);
    if (bind(&v) && u.practice)
        pb(u, o, k, v);
}
#define RC_TUT_TEXT(id, u, o, k) tut_text(u, o, k, [](std::string *v) { return RSR_TUT_STRING(id, v); })
#define RC_TUT_NUM(id, u, o, k) tut_num(u, o, k, [](float *v) { return RSR_TUT_FLOAT(id, v); })
#define RC_TUT_CHECK(id, u, o, k) tut_check(u, o, k, [](bool *v) { return RSR_TUT_BOOL(id, v); })
void tut_slot_on(Ui &u, V &slot, std::string_view key)
{
    if (key == "tap")
        RC_TUT_CHECK("reconnect.press.on", u, slot, "on");
    else if (key == "hold")
        RC_TUT_CHECK("reconnect.hold.on", u, slot, "on");
    else
        RC_TUT_CHECK("reconnect.alt.on", u, slot, "on");
}
void tut_slot_prompt(Ui &u, V &slot, std::string_view key)
{
    if (key == "tap")
        RC_TUT_TEXT("reconnect.press.prompt", u, slot, "text");
    else if (key == "hold")
        RC_TUT_TEXT("reconnect.hold.prompt", u, slot, "text");
    else
        RC_TUT_TEXT("reconnect.alt.prompt", u, slot, "text");
}
/* Kind, value and add button of the last action in a slot. */
void tut_action_type(Ui &u, V &a, std::string_view key)
{
    if (!ui::tutorial::g_live)
        return;
    const auto type = gs(a, "type");
    int v = 0;
    for (int i = 0; i < int(std::size(kActions)); ++i)
        if (type == kActions[i].type)
            v = i;
    const bool wrote = key == "tap"    ? RSR_TUT_INT("reconnect.press.action_type", &v)
                       : key == "hold" ? RSR_TUT_INT("reconnect.hold.action_type", &v)
                                       : RSR_TUT_INT("reconnect.alt.action_type", &v);
    if (wrote && u.practice && v >= 0 && v < int(std::size(kActions)))
        ps(u, a, "type", kActions[v].type);
}
void tut_action_value(Ui &u, V &a, std::string_view key)
{
    if (key == "tap")
        RC_TUT_TEXT("reconnect.press.action_value", u, a, "value");
    else if (key == "hold")
        RC_TUT_TEXT("reconnect.hold.action_value", u, a, "value");
    else
        RC_TUT_TEXT("reconnect.alt.action_value", u, a, "value");
}
void tut_add_action(Ui &u, std::string_view key)
{
    if (!u.practice)
        return;
    if (key == "tap")
        RSR_TUT_CONTROL("reconnect.press.add_action");
    else if (key == "hold")
        RSR_TUT_CONTROL("reconnect.hold.add_action");
    else
        RSR_TUT_CONTROL("reconnect.alt.add_action");
}
bool text_field(Ui &u, V &o, const char *k, const char *id, float width = -FLT_MIN, const char *hint = "")
{
    std::string v = gs(o, k);
    ImGui::SetNextItemWidth(width);
    if (ImGui::InputTextWithHint(id, hint, &v))
    {
        ps(u, o, k, v);
        return true;
    }
    return false;
}
bool num_field(Ui &u, V &o, const char *k, const char *id, float width = -FLT_MIN)
{
    double v = gn(o, k);
    ImGui::SetNextItemWidth(width);
    if (ImGui::InputDouble(id, &v, 0, 0, "%g"))
    {
        pn(u, o, k, v);
        return true;
    }
    return false;
}
bool check_field(Ui &u, V &o, const char *k, const char *id)
{
    bool v = gb(o, k);
    if (ImGui::Checkbox(id, &v))
    {
        pb(u, o, k, v);
        return true;
    }
    return false;
}
bool vec_field(Ui &u, V &o, const char *k, const char *id)
{
    double p[3]{};
    skit::read3(member(o, k), p);
    float f[3] = {float(p[0]), float(p[1]), float(p[2])};
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputFloat3(id, f, "%g"))
    {
        auto &a = u.doc.GetAllocator();
        V v(rapidjson::kArrayType);
        for (float x : f)
            v.PushBack(double(x), a);
        put(u, o, k, std::move(v));
        return true;
    }
    return false;
}
/* hold.tapWindow: shows the contract default when the document leaves it unset. */
void tap_window_field(Ui &u, V &hold, const char *id)
{
    auto *v = member(hold, "tapWindow");
    double d = v && v->IsNumber() ? v->GetDouble() : view().rules.tapWindow;
    if (!(ImGui::GetCurrentContext()->NextItemData.HasFlags & ImGuiNextItemDataFlags_HasWidth))
        ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputDouble(id, &d, 0, 0, "%g s") && d > 0)
        pn(u, hold, "tapWindow", d);
    RC_TUT_NUM("reconnect.hold.tap_window", u, hold, "tapWindow");
}
void row_label(const char *label, float w)
{
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().dim);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::SameLine(w);
}
V &new_action(Ui &u, V &list)
{
    auto &a = u.doc.GetAllocator();
    V act(rapidjson::kObjectType);
    act.AddMember("type", "sound", a);
    act.AddMember("value", "", a);
    list.PushBack(std::move(act), a);
    touched(u);
    return list[list.Size() - 1];
}

// ---------------------------------------------------------------- script tabs
bool is_keyword(std::string_view w)
{
    static const std::set<std::string_view> k = {
        "global",   "function", "void",    "string", "entity",  "int",        "float", "bool",   "vector", "table",
        "array",    "var",      "asset",   "struct", "const",   "local",      "if",    "else",   "return", "foreach",
        "for",      "while",    "in",      "thread", "wait",    "waitthread", "true",  "false",  "null",   "break",
        "continue", "delete",   "typedef", "enum",   "untyped", "switch",     "case",  "default"};
    return k.contains(w);
}
/* Squirrel colouring with word wrap at the child width. */
void code_view(const std::string &text)
{
    const auto &t = ui::tok();
    ui::push_font_mono();
    ImFont *f = ImGui::GetFont();
    const float fs = ImGui::GetFontSize(), lh = ImGui::GetTextLineHeightWithSpacing();
    auto *d = ImGui::GetWindowDrawList();
    const float left = ImGui::GetCursorScreenPos().x, right = left + ImGui::GetContentRegionAvail().x;
    float x = left, y = ImGui::GetCursorScreenPos().y;
    const ImU32 str = t.ok, cmt = t.faint, kw = t.accent, txt = t.text;
    const auto width = [&](std::string_view s) {
        return f->CalcTextSizeA(fs, FLT_MAX, 0, s.data(), s.data() + s.size()).x;
    };
    auto put = [&](std::string_view s, ImU32 c, float w) {
        if (x > left && x + w > right && s.find_first_not_of(' ') != std::string_view::npos)
        {
            x = left;
            y += lh;
        }
        d->AddText(f, fs, {x, y}, c, s.data(), s.data() + s.size());
        x += w;
    };
    /* Words (with their trailing spaces) wrap as units; a word wider than the panel breaks between UTF-8 characters. */
    auto emit = [&](std::string_view s, ImU32 c) {
        for (size_t p = 0; p < s.size();)
        {
            size_t q = s.find(' ', p);
            q = q == std::string_view::npos ? s.size() : s.find_first_not_of(' ', q);
            q = std::min(q, s.size());
            const auto word = s.substr(p, q - p);
            p = q;
            if (const float w = width(word); w <= right - left)
            {
                put(word, c, w);
                continue;
            }
            for (size_t i = 0; i < word.size();)
            {
                size_t j = i + 1;
                while (j < word.size() && (static_cast<unsigned char>(word[j]) & 0xC0) == 0x80)
                    ++j;
                const auto glyph = word.substr(i, j - i);
                put(glyph, c, width(glyph));
                i = j;
            }
        }
    };
    size_t i = 0;
    while (i <= text.size())
    {
        const size_t e = std::min(text.find('\n', i), text.size());
        std::string line = text.substr(i, e - i);
        for (size_t p; (p = line.find('\t')) != std::string::npos;)
            line.replace(p, 1, "    ");
        std::string_view l(line);
        const auto first = l.find_first_not_of(' ');
        if (first != std::string_view::npos && l[first] == '#' &&
            (l.substr(first).starts_with("#if") || l.substr(first).starts_with("#endif") ||
             l.substr(first).starts_with("#else") || l.substr(first).starts_with("#elseif")))
            emit(l, kw);
        else
            for (size_t p = 0; p < l.size();)
            {
                const char c = l[p];
                if (c == '/' && p + 1 < l.size() && l[p + 1] == '/')
                {
                    emit(l.substr(p), cmt);
                    break;
                }
                if (c == '"' || (c == '$' && p + 1 < l.size() && l[p + 1] == '"'))
                {
                    /* A backslash escapes the next character, so "\\" ends the string and \" does not. */
                    size_t q = p + (c == '$' ? 2 : 1);
                    while (q < l.size() && l[q] != '"')
                        q += l[q] == '\\' ? 2 : 1;
                    q = std::min(q + 1, l.size());
                    emit(l.substr(p, q - p), str);
                    p = q;
                    continue;
                }
                if (std::isalpha((unsigned char)c) || c == '_')
                {
                    size_t q = p;
                    while (q < l.size() && (std::isalnum((unsigned char)l[q]) || l[q] == '_'))
                        ++q;
                    auto w = l.substr(p, q - p);
                    emit(w, is_keyword(w) ? kw : txt);
                    p = q;
                    continue;
                }
                size_t q = p + 1;
                while (q < l.size() &&
                       !(std::isalnum((unsigned char)l[q]) || l[q] == '_' || l[q] == '"' || l[q] == '$' || l[q] == '/'))
                    ++q;
                emit(l.substr(p, q - p), txt);
                p = q;
            }
        x = left;
        y += lh;
        i = e + 1;
    }
    ImGui::Dummy({right - left, y - ImGui::GetCursorScreenPos().y});
    ui::pop_font();
}
const V *gen_files(Ui &u)
{
    auto *f = u.hasGen ? member(u.gen, "files") : nullptr;
    return f && f->IsArray() ? f : nullptr;
}
/* ---- tutorials (app/tutorials/tut_reconnect.cpp): requests and states, every frame while one runs */
/* Called by every request that changes something: the document, view and preview settings from before the tutorial come
   back when it ends. A document of the user's own opened meanwhile stays; a running worker job is waited for. */
void tut_remember(Ui &u)
{
    static bool kept = false;
    if (kept)
        return;
    kept = true;
    auto doc = std::make_shared<J>();
    doc->CopyFrom(u.doc, doc->GetAllocator());
    ui::tutorial::on_exit([&u, doc, open = u.open, path = u.path, dirty = u.dirty, cur = u.cur, view = u.view,
                           pane = u.pane, file = u.file, pad = u.pad, dist = u.dist, lower = u.lower,
                           more = std::to_array(u.more)] {
        kept = false;
        u.tutorialBack = [&u, doc, open, path, dirty, cur, view, pane, file, pad, dist, lower, more] {
            u.view = view;
            u.pane = pane;
            u.lower = lower;
            std::ranges::copy(more, u.more);
            u.pad = pad;
            u.dist = dist;
            if (!u.open || !ui::tutorial::in_workspace(path_utf8(u.path)))
                return;
            u.cur = cur;
            set_doc(u, std::move(*doc), path, dirty);
            u.file = file;
            u.open = open;
            u.notice.clear();
        };
    });
}
void tut_open(Ui &u, const char *example)
{
    if (u.dirty && !ui::tutorial::in_workspace(path_utf8(u.path)))
        return; // never drop unsaved work
    tut_remember(u);
    u.file = 0;
    std::ranges::fill(u.more, true); // every field a lesson points at is on screen
    u.pad = false;
    u.dist = 64;
    open_file(u, path_text(ui::tutorial::example(example), false));
}
template <typename Test> bool tut_any_slot(Ui &u, Test test)
{
    if (auto *a = items(u))
        for (auto &it : a->GetArray())
            for (auto &s : kSlots)
                if (auto *sl = member(it, s.key); sl && sl->IsObject() && test(*sl))
                    return true;
    return false;
}
int tut_actions(Ui &u, const char *slot, std::string *newest = nullptr)
{
    auto *it = item(u);
    auto *sl = it ? member(*it, slot) : nullptr;
    auto *a = sl ? member(*sl, "actions") : nullptr;
    const int n = a && a->IsArray() ? int(a->Size()) : 0;
    if (n && newest)
        *newest = gs((*a)[unsigned(n - 1)], "type");
    return n;
}
void tutorial_frame(Ui &u)
{
    if (u.tutorialBack && !busy(u))
        std::exchange(u.tutorialBack, nullptr)();
    if (!ui::tutorial::running())
    {
        u.practice = false;
        return;
    }
    /* Requests. */
    if (!busy(u))
        if (const char *arg = RSR_TUT_REQUEST("reconnect.load_example"))
            tut_open(u, arg);
    if (const char *arg = RSR_TUT_REQUEST("reconnect.show_view"))
    {
        const bool flow = std::string_view(arg) == "flow";
        tut_remember(u);
        u.view = flow ? 1 : 0;
    }
    if (const char *arg = RSR_TUT_REQUEST("reconnect.show_pane"))
    {
        const std::string pane = arg;
        tut_remember(u);
        u.view = 0; // Flow shows the settings of 1 step instead
        u.pane = pane == "prompts" ? 0 : pane == "who" ? 1 : 2;
    }
    if (const char *arg = RSR_TUT_REQUEST("reconnect.show_lower"))
    {
        const bool scripts = std::string_view(arg) == "scripts";
        tut_remember(u);
        u.lower = scripts ? kLowerScripts : kLowerLog;
    }
    if (const char *arg = RSR_TUT_REQUEST("reconnect.show_step"))
    {
        tut_remember(u);
        u.view = 1;
        const bool hold = std::string_view(arg) == "hold";
        u.stepSlot = hold ? 1 : 0;
        u.stepAction = hold ? -1 : std::numeric_limits<int>::max(); // the hold itself, or the last action of Press
    }
    static std::string testedPath; // the workspace test reads the disk, so once per path
    static bool testedInside = false;
    if (testedPath != u.path)
    {
        testedPath = u.path;
        testedInside = !u.path.empty() && ui::tutorial::in_workspace(path_utf8(u.path));
    }
    u.practice = u.open && testedInside;
    /* The preview requests wait while the item is out of reach or cooling down, like the key itself. */
    const bool ready_ = !u.key && !u.busy && usable(u, ImGui::GetTime());
    if (ready_ && slot_on(u, "tap") && RSR_TUT_DO("reconnect.preview_press"))
    {
        key_down(u, 1);
        key_up(u);
    }
    else if (ready_ && slot_on(u, "hold") && RSR_TUT_DO("reconnect.preview_hold"))
    {
        key_down(u, 1);
        u.key = 0; // tick finishes the hold; preview_release ends it early
    }
    if (RSR_TUT_DO("reconnect.preview_release") && u.busy)
        key_up(u);
    if (u.practice && count(u) && RSR_TUT_DO("reconnect.duplicate_item"))
        add_item(u, item(u));

    /* States. */
    const auto *errors = u.hasGen && u.genRev == u.rev ? member(u.gen, "errors") : nullptr;
    const bool checked = u.practice && errors && errors->IsArray();
    std::string tapType, holdType;
    const int taps = tut_actions(u, "tap", &tapType), holds = tut_actions(u, "hold", &holdType);
    const auto *it = item(u);
    const bool spawn = it && gs(*it, "place") == "spawn";
    RSR_TUT_STATE("reconnect.unsaved", u.dirty && !u.practice);
    RSR_TUT_STATE("reconnect.practice_open", u.practice);
    RSR_TUT_STATE("reconnect.practice_empty", u.practice && !count(u));
    RSR_TUT_STATE("reconnect.practice_items", u.practice && count(u));
    RSR_TUT_STATE("reconnect.practice_errors", checked && !errors->Empty());
    RSR_TUT_STATE("reconnect.error_free", checked && errors->Empty());
    RSR_TUT_STATE("reconnect.other_item", u.practice && u.cur > 0);
    RSR_TUT_STATE("reconnect.other_script", u.practice && u.file > 0);
    RSR_TUT_STATE("reconnect.view_stage", u.view == 0);
    RSR_TUT_STATE("reconnect.view_flow", u.view == 1);
    RSR_TUT_STATE("reconnect.pane_prompts", u.pane == 0);
    RSR_TUT_STATE("reconnect.pane_who", u.pane == 1);
    RSR_TUT_STATE("reconnect.pane_placement", u.pane == 2);
    RSR_TUT_STATE("reconnect.press_on", slot_on(u, "tap"));
    RSR_TUT_STATE("reconnect.hold_on", slot_on(u, "hold"));
    RSR_TUT_STATE("reconnect.alt_on", slot_on(u, "alt"));
    RSR_TUT_STATE("reconnect.press_action", taps > 0);
    RSR_TUT_STATE("reconnect.press_message", tapType == "message");
    RSR_TUT_STATE("reconnect.hold_action", holds > 0);
    RSR_TUT_STATE("reconnect.hold_move", holdType == "move");
    RSR_TUT_STATE("reconnect.source_spawn", it && spawn);
    RSR_TUT_STATE("reconnect.source_map", it && !spawn);
    RSR_TUT_STATE("reconnect.idle_prompt", u.practice && tut_any_slot(u, [](const V &sl) {
                      auto *a = member(sl, "actions");
                      return gb(sl, "on") && (!a || !a->IsArray() || a->Empty());
                  }));
    RSR_TUT_STATE("reconnect.in_range", u.dist <= reach(u));
    RSR_TUT_STATE("reconnect.out_of_range", u.dist > reach(u));
    RSR_TUT_STATE("reconnect.keyboard", !u.pad);
    RSR_TUT_STATE("reconnect.gamepad", u.pad);
}
/* The 3 samples of the approved mockup: offered under New, and shown by --ui-capture. */
const J &samples()
{
    static const J d = [] {
        J parsed;
        parsed.Parse(R"({"format":"rutinteract","version":1,"mod":"MyInteracts","items":[
 {"name":"Zipline panel","id":"zip_panel","place":"spawn",
  "model":"mdl/props/zipline_balloon/zipline_balloon_panel.rmdl","target":"","pos":[1024,-512,64],"ang":[0,90,0],
  "group":"pilot","dist":0,"fov":45,"prio":0,"cooldown":2,"single":false,
  "tap":{"on":true,"text":"Press %use% to check the zipline",
   "actions":[{"type":"message","value":"Zipline is offline"}]},
  "hold":{"on":true,"text":"Hold %use_long% to deploy zipline","busy":"Deploying zipline","duration":1,
   "lockMovement":true,"holster":true,"exclusive":true,"loopSound":"","doneSound":"",
   "actions":[{"type":"zip","value":"1024, -512, 200; 1600, -512, 120"},{"type":"sound","value":"LootVault_Access"}]},
  "alt":{"on":true,"text":"Press %use_alt% to ping it","actions":[{"type":"function","value":"PingPanel"}]}},
 {"name":"Supply door","id":"supply_door","place":"map","model":"","target":"script_door_supply",
  "pos":[0,0,0],"ang":[0,0,0],"group":"pilot","dist":0,"fov":45,"prio":0,"cooldown":0,"single":false,
  "tap":{"on":true,"text":"#SURVIVAL_OPEN_DOOR","actions":[{"type":"door","value":"toggle"}]},
  "hold":{"on":false,"text":"Hold %use_long% to lock","busy":"Locking door","duration":2.2,
   "lockMovement":false,"holster":false,"exclusive":true,"loopSound":"","doneSound":"","actions":[]},
  "alt":{"on":false,"text":"","actions":[]}},
 {"name":"Data terminal","id":"data_terminal","place":"map","model":"","target":"script_switch_terminal",
  "pos":[0,0,0],"ang":[0,0,0],"group":"pilot","dist":96,"fov":30,"prio":1,"cooldown":0,"single":true,
  "tap":{"on":false,"text":"","actions":[]},
  "hold":{"on":true,"text":"Hold %use_long% to download","busy":"Downloading","duration":6,
   "lockMovement":true,"holster":true,"exclusive":true,"loopSound":"","doneSound":"",
   "actions":[{"type":"spawn","value":"evo_shield"},{"type":"message","value":"Download complete"}]},
  "alt":{"on":false,"text":"","actions":[]}}]})");
        return parsed;
    }();
    return d;
}

/* --ui-capture only: the samples, or the document named by
   RUT_INTERACT_CAPTURE_INPUT; generate runs through the real worker when it is present.
   RUT_INTERACT_CAPTURE_STATE=hold shows a hold in progress. */
void capture_sample(State &s, bool flow)
{
    auto &u = view();
    u.view = flow ? 1 : 0;
    u.capture = true;
    std::array<wchar_t, 32768> input{};
    const auto named = GetEnvironmentVariableW(L"RUT_INTERACT_CAPTURE_INPUT", input.data(), DWORD(input.size()));
    if (named && named < input.size())
        open_file(u, path_text(fs::path(input.data()), false));
    else
    {
        J d;
        d.CopyFrom(samples(), d.GetAllocator());
        u.cur = 0;
        set_doc(u, std::move(d), "", false);
    }
    if (!u.open)
        return;
    try
    {
        const auto file = path_text(write_scratch(u, "live.rutinteract.json"), false);
        u.sentRev = u.rev;
        apply_generate(u, run(s.python, doc_args("generate", file, s)));
    }
    catch (const std::exception &e)
    {
        u.genError = e.what();
    }
    std::array<wchar_t, 32> state{};
    const auto n = GetEnvironmentVariableW(L"RUT_INTERACT_CAPTURE_STATE", state.data(), DWORD(state.size()));
    if (n && n < state.size() && !wcscmp(state.data(), L"hold"))
    {
        u.busy = true;
        u.key = 1;
        u.from = u.dist;
        u.captureHold = .62;
        u.start = ImGui::GetTime() - hold_seconds(u) * u.captureHold;
        log(u, "Hold started");
    }
    if (n && n < state.size() && !wcscmp(state.data(), L"message"))
        if (auto *it = item(u))
            for (auto &k : kSlots)
                if (auto *sl = member(*it, k.key))
                    if (auto *acts = member(*sl, "actions"); acts && acts->IsArray())
                        for (auto &x : acts->GetArray())
                            if (u.msg.empty() && gs(x, "type") == "message")
                            {
                                u.msg = or_sample(gs(x, "value"));
                                u.msgStart = ImGui::GetTime() - 1.5;
                            }
}
} // namespace interact

/* ReConnect module: use prompts and interactable mods (research/interact_module.md).
   Approved layouts: brand/module_layouts/interact A stage and B flow, switched by the Stage / Flow toggle on the
   module bar; both views share one document and selection. The document (*.rutinteract.json) is owned by the
   worker: `interact new`, `generate` (script tabs and checks), `validate`, `export`, `install` and `import-map`
   all run off the UI thread. The live preview simulates the game's use flow (tap, hold, alternate) and draws
   the prompt and hold ring from the extracted S3 hint_display and extended_use_hint RUI layout.
   Selection, view, pane, preview and log are view state; only the document is saved. */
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
/* Value formats per action type (docs/rutinteract.schema.json), shown as field hints. */
const char *action_hint(std::string_view t)
{
    if (t == "door")
        return "toggle, open, close, lock or unlock[:script_name]";
    if (t == "sound")
        return "sound alias";
    if (t == "fx")
        return "particle asset";
    if (t == "anim")
        return "sequence";
    if (t == "move")
        return "x,y,z[; seconds]";
    if (t == "spawn")
        return "loot ref[; x,y,z offset]";
    if (t == "zip")
        return "x,y,z; x,y,z[; seconds]";
    if (t == "message")
        return "Sample Text";
    if (t == "function")
        return "name, called as name( ent, player )";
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
/* Default bindings of the three use inputs, keyboard and gamepad. */
const char *binding_key(std::string_view binding, bool pad)
{
    if (binding == "use_alt")
        return pad ? "Y" : "X";
    return pad ? "X" : "E";
}

struct Ui
{
    J doc;
    bool open = false;
    std::string path;
    bool dirty = false;
    int cur = 0;
    int view = 0, pane = 0, side = 0, file = 0;
    std::future<Run> newJob, genJob, cmdJob;
    std::string cmdName, cmdDir;
    J gen;
    bool hasGen = false;
    std::string genError;
    unsigned long long rev = 1, sentRev = 0, genRev = 0;
    double editAt = -1;
    std::vector<std::string> log;
    std::string notice;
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
    float rightW = 0;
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
std::string slots_summary(const V &it)
{
    std::string o;
    for (auto &s : kSlots)
        if (auto *d = member(it, s.key); d && gb(*d, "on"))
        {
            if (!o.empty())
                o += ", ";
            o += s.label;
        }
    return o.empty() ? std::string("No prompt") : o;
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
void set_doc(Ui &u, J &&d, const std::string &path, bool dirty)
{
    u.doc.Swap(d);
    u.path = path;
    u.dirty = dirty;
    u.open = true;
    u.practice = false; // decided again at the next draw
    u.cur = std::clamp(u.cur, 0, std::max(0, count(u) - 1));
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
    if (!(save ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o)))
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
constexpr const wchar_t *kDocFilter = L"ReConnect mod (*.rutinteract.json)\0*.rutinteract.json\0All files\0*.*\0\0";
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
        u.notice = "Not a JSON object: " + path;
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
    return "interact returned no JSON (exit " + std::to_string(r.code) + ")";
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
            const auto field = text_of(member(x, "field"));
            if (!field.empty())
                where += (where.empty() ? "" : " ") + field;
            log(u, std::string(label) + (where.empty() ? "" : " in " + where) + ": " + text_of(member(x, "message")));
        }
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
    if (name == "Import from map" && ok)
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
            u.notice = name + ": the merged document is not a JSON object";
            log(u, u.notice);
            return;
        }
        set_doc(u, std::move(merged), u.path, true);
        log(u, "Imported " + std::to_string(int64_t(num(member(d, "added"), 0))) + " interactables");
        return;
    }
    if (auto *w = member(d, "written"); w && w->IsArray())
    {
        for (auto &f : w->GetArray())
            if (f.IsString())
                log(u, std::string("Wrote ") + f.GetString());
        log(u, name + (ok ? " finished: " : " stopped: ") + std::to_string(w->Size()) + " files");
        if (name == "Export mod" && ok)
            RSR_TUT_EVENT("reconnect.exported");
        return;
    }
    log(u, name + (ok ? " passed" : " found problems"));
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
        start_cmd(u, s, "Export mod", std::move(a));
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
        return;
    if (auto f = doc_file(u); !f.empty())
        start_cmd(u, s, "Install to game", {"interact", "install", "--doc", f, "--game", game, "--stage-cache", "off"});
}
void do_import(Ui &u, State &s)
{
    if (busy(u))
        return;
    const auto map =
        file_dialog(false, L"Map files (*.bsp;*.map;*.json)\0*.bsp;*.map;*.json\0All files\0*.*\0\0", nullptr);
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
    start_cmd(u, s, "Import from map", {"interact", "import-map", "--map", map, "--doc", f});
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
            log(u, "New interact mod");
        }
        else
            u.notice = "interact new failed: " + (error.empty() ? std::string("no document written") : error);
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
void add_item(Ui &u)
{
    auto &a = u.doc.GetAllocator();
    if (!u.doc.IsObject())
        u.doc.SetObject();
    auto &list = arr(u, u.doc, "items");
    V copy(rapidjson::kObjectType);
    if (auto *cur = item(u))
        copy.CopyFrom(*cur, a);
    else
    {
        const char *slots[] = {"tap", "hold", "alt"};
        for (auto *k : slots)
        {
            V sl(rapidjson::kObjectType);
            sl.AddMember("on", false, a);
            sl.AddMember("text", "", a);
            sl.AddMember("actions", V(rapidjson::kArrayType), a);
            copy.AddMember(V(k, a), std::move(sl), a);
        }
        copy.AddMember("place", "map", a);
        copy.AddMember("group", V(kGroups[0], a), a);
    }
    const auto id = unique_id(u, "interact");
    const auto n = id.substr(id.rfind('_') + 1);
    if (copy.HasMember("name"))
        copy["name"].SetString(("Interact " + n).c_str(), a);
    else
        copy.AddMember("name", V(("Interact " + n).c_str(), a), a);
    if (copy.HasMember("id"))
        copy["id"].SetString(id.c_str(), a);
    else
        copy.AddMember("id", V(id.c_str(), a), a);
    list.PushBack(std::move(copy), a);
    u.cur = int(list.Size()) - 1;
    u.busy = false;
    touched(u);
    RSR_TUT_EVENT("reconnect.item_added");
}
void delete_item(Ui &u)
{
    auto *a = items(u);
    if (!a || u.cur < 0 || u.cur >= int(a->Size()))
        return;
    a->Erase(a->Begin() + u.cur);
    u.cur = std::clamp(u.cur, 0, std::max(0, int(a->Size()) - 1));
    u.busy = false;
    touched(u);
    RSR_TUT_EVENT("reconnect.item_deleted");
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
            u.notice = "The selected " + e->property("classname") + " has no script name";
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
            fire(u, "alt", "Alt");
        return;
    }
    if (slot_on(u, "hold"))
    {
        u.busy = true;
        u.from = u.dist;
        log(u, "flags 3 sent, hold started");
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
            std::snprintf(b, sizeof b, "cancelled: released after %.2f s", t);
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
        std::snprintf(b, sizeof b, "cancelled: moved more than %g units", u.rules.cancelMove);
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
/* The prompt and progress bar are the game's own RUIs: decompiled from the configured game packages, evaluated
   over game time by RUT's RUI preview bindings and painted by the Native RUI renderer. */
constexpr const char *kPromptRui = "ui/hint_display.rpak";
constexpr const char *kHoldRui = "ui/health_use_progress.rpak";
constexpr const char *kHoldIcon = "rui/hud/gametype_icons/survival/data_knife";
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
        throw Error(std::string("Unreadable control.json for ") + asset);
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
    rui_live_merge_frame(project, at->second);
    RuiPreviewInputs inputs;
    inputs.dummyText = false; /* a string the game leaves empty stays empty */
    h.preview = load_native_rui_preview(project, h.path, previewDeviceHud.Get(), {}, inputs, python, h.tree,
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
    if (icon.empty())
        icon = kHoldIcon;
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
    std::snprintf(times, sizeof times, "\"isVisible\":1,\"startTime\":%.6f,\"endTime\":%.6f", kRuiStart,
                  kRuiStart + seconds);
    const auto holdArgs = hud_json({{"icon", icon}, {"hintKeyboardMouse", busy}, {"hintController", busy}}, times);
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
                        throw Error("The RUI evaluator gave no result");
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
    want("hold", kHoldRui, holdArgs, hud_times(seconds));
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
            float y = o.y + 8;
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
void keycap(const char *key, float size = 0)
{
    const auto &m = ui::met();
    auto *d = ImGui::GetWindowDrawList();
    ui::push_font_semibold();
    ImFont *f = ImGui::GetFont();
    ui::pop_font();
    const float fs = size > 0 ? size : m.type_small;
    const ImVec2 ts = f->CalcTextSizeA(fs, FLT_MAX, 0, key);
    const float h = fs + 4 * m.scale, w = std::max(28 * m.scale, ts.x + 16 * m.scale);
    const float lh = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 q{p.x, p.y + (lh - h) * .5f};
    ImGui::Dummy({w, lh});
    d->AddRectFilled(q, {q.x + w, q.y + h}, IM_COL32(0xe6, 0xe4, 0xdf, 255), 3 * m.scale);
    d->AddText(f, fs, {q.x + (w - ts.x) * .5f, q.y + (h - ts.y) * .5f}, IM_COL32(0x17, 0x18, 0x1b, 255), key);
}
bool tab(const char *label, bool on)
{
    const auto &t = ui::tok();
    if (on)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, t.accent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, t.accent);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, t.accent);
        ImGui::PushStyleColor(ImGuiCol_Text, t.on_accent);
    }
    const bool r = ImGui::Button(label);
    if (on)
        ImGui::PopStyleColor(4);
    return r;
}
/* A 36 px heading strip (mockup .head) spanning the current child. */
void head_bg(float h)
{
    const auto &t = ui::tok();
    auto *d = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    d->AddRectFilled(p, {p.x + w, p.y + h}, t.panel);
    d->AddLine({p.x, p.y + h - 1}, {p.x + w, p.y + h - 1}, t.line);
}
void head_title(const char *title)
{
    ui::push_font_title();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(title);
    ui::pop_font();
}
float head_h()
{
    return std::round(40 * sc());
}
void head_begin(const char *id, float h = 0)
{
    if (h <= 0)
        h = head_h();
    head_bg(h);
    ImGui::BeginChild(id, {0, h}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    ImGui::SetCursorPos({12 * sc(), (h - ImGui::GetFrameHeight()) * .5f});
}
void head_end()
{
    ImGui::EndChild();
}
void right_align(float width)
{
    const float x = ImGui::GetWindowContentRegionMax().x - width;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), x));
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
bool type_combo(Ui &u, V &a, const char *id, float width)
{
    const auto t = gs(a, "type");
    const char *l = action_label(t);
    ImGui::SetNextItemWidth(width);
    bool changed = false;
    if (ImGui::BeginCombo(id, l ? l : t.c_str()))
    {
        for (auto &x : kActions)
            if (ImGui::Selectable(x.label, t == x.type))
            {
                ps(u, a, "type", x.type);
                changed = true;
            }
        ImGui::EndCombo();
    }
    return changed;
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

// ---------------------------------------------------------------- panels
void item_list(Ui &u)
{
    const auto &t = ui::tok();
    const auto &m = ui::met();
    const float h = std::round(8 * sc()) * 2 + ImGui::GetFontSize() + m.type_small + 2;
    std::vector<std::string> ids;
    for (int i = 0; i < count(u); ++i)
        ids.push_back(gs(*item(u, i), "id"));
    u.list.show(u.path);
    u.list.anchor(std::move(ids), h + ImGui::GetStyle().ItemSpacing.y, ImGui::GetCursorPosY(), false);
    for (int i = 0; i < count(u); ++i)
    {
        ImGui::PushID(i);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        if (ImGui::InvisibleButton("##item", {std::max(1.f, w), h}) && u.cur != i)
        {
            u.cur = i;
            u.busy = false;
            u.key = 0;
        }
        RSR_TUT_CONTROL_N("reconnect.item.", gs(*item(u, i), "id"));
        if (ImGui::BeginPopupContextItem("##item-menu"))
        {
            if (ImGui::MenuItem("Duplicate"))
            {
                u.cur = i;
                add_item(u);
            }
            if (ImGui::MenuItem("Delete"))
            {
                u.cur = i;
                delete_item(u);
            }
            ImGui::EndPopup();
        }
        auto *d = ImGui::GetWindowDrawList();
        const bool on = i == u.cur;
        if (on)
        {
            d->AddRectFilled(p, {p.x + w, p.y + h}, t.accent_soft);
            d->AddRectFilled(p, {p.x + 3 * sc(), p.y + h}, t.accent);
        }
        else if (ImGui::IsItemHovered())
            d->AddRectFilled(p, {p.x + w, p.y + h}, t.hover);
        d->AddLine({p.x, p.y + h - 1}, {p.x + w, p.y + h - 1}, t.line);
        /* Looked up after the menu: Duplicate and Delete reallocate or shift the item array. */
        if (auto *it = item(u, i))
        {
            ui::push_font_semibold();
            d->AddText({p.x + 12 * sc(), p.y + 8 * sc()}, t.text, gs(*it, "name").c_str());
            ui::pop_font();
            d->AddText(ImGui::GetFont(), m.type_small, {p.x + 12 * sc(), p.y + 8 * sc() + ImGui::GetFontSize() + 2},
                       t.dim, slots_summary(*it).c_str());
        }
        ImGui::PopID();
    }
    if (!count(u))
    {
        ImGui::Dummy({0, 8 * sc()});
        ImGui::Indent(12 * sc());
        ImGui::TextDisabled("No interactables");
        ImGui::Unindent(12 * sc());
    }
}
void notice(Ui &u)
{
    if (u.notice.empty())
        return;
    ui::hint_box(u.notice.c_str(), Tone::Warn, ui::Icon::Warning);
    if (ui::link_button("Dismiss##interact-notice"))
        u.notice.clear();
}
void list_column(Ui &u, float w, float h, bool withLog)
{
    ImGui::BeginChild("##list", {w, h}, 0, ImGuiWindowFlags_NoScrollbar);
    head_begin("##list-head");
    head_title("Interactables");
    ImGui::SameLine();
    const float bw = ImGui::CalcTextSize("New").x + ImGui::GetStyle().FramePadding.x * 2;
    right_align(bw + 12 * sc());
    if (ImGui::Button("New##item"))
        add_item(u);
    if (u.practice)
        RSR_TUT_CONTROL("reconnect.new_item");
    head_end();
    item_list(u);
    RSR_TUT_TARGET_RECT("reconnect.list", ImGui::GetWindowPos(),
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowSize().x,
                               withLog ? ImGui::GetCursorScreenPos().y
                                       : ImGui::GetWindowPos().y + ImGui::GetWindowSize().y));
    if (withLog)
    {
        head_begin("##log-head");
        head_title("Event log");
        head_end();
        ImGui::BeginChild("##log", {0, 0});
        ui::push_font_mono();
        for (auto &l : u.log)
        {
            rsr::ui::log_entry_separator(&l == &u.log.front());
            ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().dim);
            ImGui::TextUnformatted(l.c_str());
            ImGui::PopStyleColor();
        }
        ui::pop_font();
        RSR_TUT_TARGET_WINDOW("reconnect.log");
        ImGui::EndChild();
    }
    ImGui::EndChild();
}
void controls(Ui &u)
{
    const auto &m = ui::met();
    auto hold_button = [&](const char *id, const char *key, const char *label, int which) {
        ImGui::BeginGroup();
        ImGui::PushID(id);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float pad = 8 * sc();
        ImGui::Dummy({pad, 0});
        ImGui::SameLine(0, 0);
        keycap(key);
        ImGui::SameLine(0, 6 * sc());
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(0, 0);
        ImGui::Dummy({pad, 0});
        ImGui::PopID();
        ImGui::EndGroup();
        const ImVec2 q = ImGui::GetItemRectMax();
        ImGui::SetCursorScreenPos(p);
        ImGui::InvisibleButton(id, {q.x - p.x, q.y - p.y});
        const bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
        ImGui::GetWindowDrawList()->AddRect(p, q,
                                            act   ? ui::tok().accent
                                            : hov ? ui::tok().dim
                                                  : ui::tok().line,
                                            m.radius_s);
        if (ImGui::IsItemActivated())
            key_down(u, which);
        if (ImGui::IsItemDeactivated() && u.key == which)
            key_up(u);
    };
    hold_button("##use", binding_key("use", u.pad), "tap or hold", 1);
    RSR_TUT_TARGET("reconnect.preview.use");
    ImGui::SameLine();
    hold_button("##alt", binding_key("use_alt", u.pad), "alt", 2);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Distance");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150 * sc());
    ImGui::SliderFloat("##dist", &u.dist, 0, float(u.rules.maxDistance), "%.0f");
    RSR_TUT_FLOAT("reconnect.preview.distance", &u.dist);
    ImGui::SameLine();
    const auto &st = ImGui::GetStyle();
    const float w = ImGui::CalcTextSize("Keyboard").x + ImGui::CalcTextSize("Gamepad").x +
                    ImGui::CalcTextSize("Reset").x + st.FramePadding.x * 6 + st.ItemSpacing.x * 2;
    right_align(w);
    if (tab("Keyboard", !u.pad))
        u.pad = false;
    RSR_TUT_CONTROL("reconnect.preview.keyboard");
    ImGui::SameLine();
    if (tab("Gamepad", u.pad))
        u.pad = true;
    RSR_TUT_CONTROL("reconnect.preview.gamepad");
    ImGui::SameLine();
    if (ImGui::Button("Reset##preview"))
    {
        reset_preview(u);
        u.log.clear();
    }
    RSR_TUT_CONTROL("reconnect.preview.reset");
    if (u.pad)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().accent);
        ImGui::TextWrapped("Gamepad tap or hold depends on each player's gamepad_use_type setting");
        ImGui::PopStyleColor();
    }
}
/* Height of the control row under the stage. */
float controls_height(const Ui &u)
{
    return ImGui::GetFrameHeight() + 12 * sc() + (u.pad ? ImGui::GetTextLineHeightWithSpacing() : 0);
}
void preview_block(Ui &u, float w, float maxH)
{
    const float ctl = controls_height(u);
    float h = std::min(w * 9 / 16, std::max(60 * sc(), maxH - ctl));
    stage(u, {w, h});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::tok().panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {10 * sc(), 6 * sc()});
    ImGui::BeginChild("##controls", {w, 0}, ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar);
    controls(u);
    RSR_TUT_TARGET_WINDOW("reconnect.preview.controls");
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}
/* Checks for the current item from the worker's generate result (errors first, then warnings). */
void checks(Ui &u, bool inline_)
{
    const auto &t = ui::tok();
    int shown = 0;
    auto list = [&](const char *k, ImU32 c) {
        if (!u.hasGen)
            return;
        if (auto *e = member(u.gen, k); e && e->IsArray())
            for (auto &x : e->GetArray())
            {
                const int i = int(num(member(x, "item"), -1));
                if (i >= 0 && i != u.cur)
                    continue;
                std::string text = text_of(member(x, "message"));
                if (inline_ && shown)
                {
                    ImGui::SameLine(0, 16 * sc());
                }
                ImGui::PushStyleColor(ImGuiCol_Text, c);
                if (inline_)
                    ImGui::TextUnformatted(text.c_str());
                else
                    ImGui::TextWrapped("%s", text.c_str());
                ImGui::PopStyleColor();
                ++shown;
            }
    };
    if (!u.genError.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.err);
        ImGui::TextWrapped("%s", u.genError.c_str());
        ImGui::PopStyleColor();
        return;
    }
    list("errors", t.err);
    list("warnings", t.accent);
    if (!shown && u.hasGen)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.ok);
        ImGui::TextUnformatted("All checks pass");
        ImGui::PopStyleColor();
    }
    else if (!u.hasGen && u.open)
    {
        ImGui::TextDisabled(u.genJob.valid() ? "Checking" : "Waiting for the worker");
    }
}
float checks_width(Ui &u)
{
    float w = 0;
    auto add = [&](const char *k) {
        if (!u.hasGen)
            return;
        if (auto *e = member(u.gen, k); e && e->IsArray())
            for (auto &x : e->GetArray())
            {
                const int i = int(num(member(x, "item"), -1));
                if (i >= 0 && i != u.cur)
                    continue;
                w += ImGui::CalcTextSize(text_of(member(x, "message")).c_str()).x + 16 * sc();
            }
    };
    add("errors");
    add("warnings");
    if (w == 0)
        w = ImGui::CalcTextSize(u.hasGen ? "All checks pass" : "Waiting for the worker").x + 16 * sc();
    return w;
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
void script_head(Ui &u)
{
    const auto *files = gen_files(u);
    const int n = files ? int(files->Size()) : 0;
    u.file = std::clamp(u.file, 0, std::max(0, n - 1));
    const auto &style = ImGui::GetStyle();
    const float bw = ImGui::CalcTextSize("Copy").x + style.FramePadding.x * 2, fh = ImGui::GetFrameHeight(),
                step = fh + style.ItemSpacing.y;
    const float room = std::max(1.f, ImGui::GetContentRegionAvail().x - bw - 36 * sc());
    std::vector<std::string> labels;
    std::vector<ImVec2> at;
    float x = 0, y = 0;
    for (int i = 0; i < n; ++i)
    {
        labels.push_back(text_of(member((*files)[unsigned(i)], "label")));
        const float w = ImGui::CalcTextSize(labels.back().c_str(), nullptr, true).x + style.FramePadding.x * 2;
        if (x > 0 && x + w > room)
        {
            x = 0;
            y += step;
        }
        at.push_back({x, y});
        x += w + style.ItemSpacing.x;
    }
    head_begin("##files-head", head_h() + y);
    const ImVec2 origin = ImGui::GetCursorPos();
    for (int i = 0; i < n; ++i)
    {
        ImGui::SetCursorPos({origin.x + at[i].x, origin.y - y * .5f + at[i].y});
        ImGui::PushID(i);
        if (tab(labels[i].c_str(), i == u.file))
            u.file = i;
        RSR_TUT_CONTROL_N("reconnect.script.", labels[i]);
        ImGui::PopID();
    }
    if (!n)
        ImGui::TextDisabled(u.genJob.valid() ? "Generating" : "No scripts yet");
    ImGui::SetCursorPos({ImGui::GetWindowContentRegionMax().x - bw - 12 * sc(), origin.y - y * .5f});
    if (ImGui::Button("Copy##script") && n)
        ImGui::SetClipboardText(text_of(member((*files)[unsigned(u.file)], "text")).c_str());
    RSR_TUT_TARGET("reconnect.copy_script");
    head_end();
}
void script_body(Ui &u)
{
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::tok().bg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {12 * sc(), 10 * sc()});
    ImGui::BeginChild("##code", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    if (const auto *files = gen_files(u); files && u.file < int(files->Size()))
    {
        const auto &f = (*files)[unsigned(u.file)];
        if (auto p = text_of(member(f, "path")); !p.empty())
        {
            ImGui::TextDisabled("%s", p.c_str());
        }
        code_view(text_of(member(f, "text")));
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

// ---------------------------------------------------------------- editors
void actions_editor(Ui &u, V &slot, const char *key)
{
    auto &list = arr(u, slot, "actions");
    const float comboW = 180 * sc(), x = std::round(8 * sc());
    for (unsigned n = 0; n < list.Size(); ++n)
    {
        auto &a = list[n];
        if (!a.IsObject())
            continue;
        ImGui::PushID(int(n));
        type_combo(u, a, "##type", comboW);
        const bool newest = n + 1 == list.Size();
        if (newest)
            tut_action_type(u, a, key);
        const bool longValue = gs(a, "value").size() > 22;
        const float del = ImGui::GetFrameHeight();
        const char *hint = action_hint(gs(a, "type"));
        if (longValue)
        {
            ImGui::SameLine(0, x);
            if (ImGui::Button("×##del", {del, del}))
            {
                list.Erase(list.Begin() + n);
                touched(u);
                ImGui::PopID();
                break;
            }
            text_field(u, a, "value", "##value", -FLT_MIN, hint);
            if (newest)
                tut_action_value(u, a, key);
        }
        else
        {
            ImGui::SameLine(0, x);
            text_field(u, a, "value", "##value", ImGui::GetContentRegionAvail().x - del - x, hint);
            if (newest)
                tut_action_value(u, a, key);
            ImGui::SameLine(0, x);
            if (ImGui::Button("×##del", {del, del}))
            {
                list.Erase(list.Begin() + n);
                touched(u);
                ImGui::PopID();
                break;
            }
        }
        ImGui::PopID();
    }
    if (ImGui::Button((std::string("Add action##") + key).c_str()))
        new_action(u, list);
    tut_add_action(u, key);
}
void slot_card(Ui &u, V &it, const Slot &s)
{
    const auto &t = ui::tok();
    V &sl = obj(u, it, s.key);
    const bool on = gb(sl, "on");
    ImGui::PushID(s.key);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::PushStyleColor(ImGuiCol_Border, t.line);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {10 * sc(), 8 * sc()});
    ImGui::BeginChild("##slot", {0, 0},
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding);
    check_field(u, sl, "on", "##on");
    tut_slot_on(u, sl, s.key);
    ImGui::SameLine();
    ui::push_font_semibold();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(s.label);
    ui::pop_font();
    ImGui::SameLine();
    keycap(binding_key(s.binding, u.pad));
    if (on)
    {
        ImGui::Separator();
        const float lw = 120 * sc();
        row_label("Prompt", lw);
        text_field(u, sl, "text", "##text", -FLT_MIN, kSampleText);
        tut_slot_prompt(u, sl, s.key);
        if (std::string_view(s.key) == "hold")
        {
            row_label("While holding", lw);
            text_field(u, sl, "busy", "##busy", -FLT_MIN, kSampleText);
            RC_TUT_TEXT("reconnect.hold.busy", u, sl, "busy");
            row_label("Seconds", lw);
            num_field(u, sl, "duration", "##duration");
            RC_TUT_NUM("reconnect.hold.seconds", u, sl, "duration");
            row_label("Tap window", lw);
            tap_window_field(u, sl, "##tapwindow");
            const float cw = 150 * sc();
            row_label("Lock movement", cw);
            check_field(u, sl, "lockMovement", "##lock");
            RC_TUT_CHECK("reconnect.hold.lock_movement", u, sl, "lockMovement");
            row_label("Holster weapon", cw);
            check_field(u, sl, "holster", "##holster");
            RSR_TUT_TARGET("reconnect.hold.holster");
            row_label("One player only", cw);
            check_field(u, sl, "exclusive", "##exclusive");
            RSR_TUT_TARGET("reconnect.hold.exclusive");
            row_label("Loop sound", lw);
            text_field(u, sl, "loopSound", "##loop");
            RSR_TUT_TARGET("reconnect.hold.loop_sound");
            row_label("Finish sound", lw);
            text_field(u, sl, "doneSound", "##done");
            RSR_TUT_TARGET("reconnect.hold.finish_sound");
        }
        actions_editor(u, sl, s.key);
    }
    if (const std::string_view key = s.key; key == "tap")
        RSR_TUT_TARGET_WINDOW("reconnect.press.card");
    else if (key == "hold")
        RSR_TUT_TARGET_WINDOW("reconnect.hold.card");
    else
        RSR_TUT_TARGET_WINDOW("reconnect.alt.card");
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    ImGui::PopID();
    ImGui::Dummy({0, 4 * sc()});
}
void who_pane(Ui &u, V &it)
{
    const float lw = 130 * sc();
    row_label("Who", lw);
    ImGui::SetNextItemWidth(-FLT_MIN);
    const auto g = gs(it, "group");
    if (ImGui::BeginCombo("##group", g.empty() ? kGroups[0] : g.c_str()))
    {
        for (auto *x : kGroups)
            if (ImGui::Selectable(x, g == x))
                ps(u, it, "group", x);
        ImGui::EndCombo();
    }
    RSR_TUT_TARGET("reconnect.who");
    row_label("Distance", lw);
    num_field(u, it, "dist", "##dist");
    RC_TUT_NUM("reconnect.distance", u, it, "dist");
    row_label("View angle", lw);
    num_field(u, it, "fov", "##fov");
    RC_TUT_NUM("reconnect.view_angle", u, it, "fov");
    row_label("Priority", lw);
    {
        const int p = std::clamp(int(gn(it, "prio")), 0, int(std::size(kPriorities)) - 1);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##prio", kPriorities[p]))
        {
            for (int i = 0; i < int(std::size(kPriorities)); ++i)
                if (ImGui::Selectable(kPriorities[i], i == p))
                    pn(u, it, "prio", i);
            ImGui::EndCombo();
        }
        RSR_TUT_TARGET("reconnect.priority");
    }
    row_label("Cooldown", lw);
    num_field(u, it, "cooldown", "##cool");
    RC_TUT_NUM("reconnect.cooldown", u, it, "cooldown");
    row_label("Single use", lw);
    check_field(u, it, "single", "##single");
    RC_TUT_CHECK("reconnect.single_use", u, it, "single");
}
void place_pane(Ui &u, State &s, V &it)
{
    const float lw = 130 * sc();
    row_label("Name", lw);
    text_field(u, it, "name", "##name");
    RC_TUT_TEXT("reconnect.name", u, it, "name");
    row_label("Script id", lw);
    text_field(u, it, "id", "##id");
    RSR_TUT_TARGET("reconnect.script_id");
    const bool spawn = gs(it, "place") == "spawn";
    row_label("Source", lw);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##place", spawn ? "Spawn model" : "Map entity"))
    {
        if (ImGui::Selectable("Spawn model", spawn))
            ps(u, it, "place", "spawn");
        if (ImGui::Selectable("Map entity", !spawn))
            ps(u, it, "place", "map");
        ImGui::EndCombo();
    }
    if (int source = spawn ? 0 : 1; RSR_TUT_INT("reconnect.source", &source) && u.practice)
        ps(u, it, "place", source ? "map" : "spawn");
    if (spawn)
    {
        row_label("Model", lw);
        text_field(u, it, "model", "##model");
        RC_TUT_TEXT("reconnect.model", u, it, "model");
        row_label("Position", lw);
        vec_field(u, it, "pos", "##pos");
        RSR_TUT_TARGET("reconnect.position");
        row_label("Angles", lw);
        vec_field(u, it, "ang", "##ang");
        RSR_TUT_TARGET("reconnect.angles");
    }
    else
    {
        row_label("Script name", lw);
        text_field(u, it, "target", "##target");
        RC_TUT_TEXT("reconnect.script_name", u, it, "target");
        row_label("Class", lw);
        text_field(u, it, "classname", "##classname", -FLT_MIN, kDefaultClass);
        RSR_TUT_TARGET("reconnect.class");
    }
    ImGui::Dummy({lw - ImGui::GetStyle().ItemSpacing.x, 0});
    ImGui::SameLine();
    if (ImGui::Button("Pick in ReBuild"))
        pick_in_rebuild(u, s);
    RSR_TUT_TARGET("reconnect.pick_in_rebuild");
    ImGui::Dummy({0, 8 * sc()});
    ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().dim);
    if (ImGui::Button("Delete interactable"))
        delete_item(u);
    RSR_TUT_TARGET("reconnect.delete_item");
    ImGui::PopStyleColor();
}
void pane_tabs(int *v, const char *const *labels, int n)
{
    for (int i = 0; i < n; ++i)
    {
        if (tab(labels[i], *v == i))
            *v = i;
        if (const std::string_view label = labels[i]; label == "Prompts")
            RSR_TUT_CONTROL("reconnect.tab.prompts");
        else if (label == "Who can use")
            RSR_TUT_CONTROL("reconnect.tab.who");
        else
            RSR_TUT_CONTROL("reconnect.tab.placement");
        if (i + 1 < n)
            ImGui::SameLine();
    }
}

// ---------------------------------------------------------------- flow lanes
float lane_rows(const Slot &s)
{
    return std::string_view(s.key) == "hold" ? 3.f : 1.f;
}
bool node_begin(const char *id, float w, float h)
{
    const auto &t = ui::tok();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.raised);
    ImGui::PushStyleColor(ImGuiCol_Border, t.line);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {8 * sc(), 6 * sc()});
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, ui::met().radius_s);
    return ImGui::BeginChild(id, {w, h}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                             ImGuiWindowFlags_NoScrollbar);
}
void node_end()
{
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}
void wire(float h)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = 28 * sc();
    ImGui::Dummy({w, h});
    ImGui::GetWindowDrawList()->AddLine({p.x, p.y + h * .5f}, {p.x + w, p.y + h * .5f}, ui::tok().accent, 2 * sc());
}
void node_title(const char *text)
{
    ui::push_font_semibold();
    ImGui::TextUnformatted(text);
    ui::pop_font();
}
void lane(Ui &u, V &it, const Slot &s)
{
    V &sl = obj(u, it, s.key);
    const bool on = gb(sl, "on");
    ImGui::PushID(s.key);
    const float fh = ImGui::GetFrameHeight(), sp = ImGui::GetStyle().ItemSpacing.y,
                title = ImGui::GetTextLineHeightWithSpacing();
    const float h = 12 * sc() + title + lane_rows(s) * (fh + sp);
    if (!on)
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * .45f);
    if (node_begin("##key", 100 * sc(), h))
    {
        const float w = ImGui::GetContentRegionAvail().x;
        ui::push_font_semibold();
        const float tw = ImGui::CalcTextSize(s.label).x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (w - tw) * .5f);
        ImGui::TextUnformatted(s.label);
        ui::pop_font();
        const float kw = 28 * sc() + ImGui::GetFrameHeight() + 8 * sc();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, (w - kw) * .5f));
        keycap(binding_key(s.binding, u.pad), ui::met().type_body);
        ImGui::SameLine();
        check_field(u, sl, "on", "##on");
        tut_slot_on(u, sl, s.key);
    }
    node_end();
    const float wireW = 28 * sc(), right = ImGui::GetWindowContentRegionMax().x,
                indent = ImGui::GetCursorPosX() + 100 * sc();
    auto fits = [&](float need) {
        return ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + need <= right;
    };
    auto link = [&](float next) {
        if (fits(wireW + next))
            ImGui::SameLine(0, 0);
        else
            ImGui::SetCursorPosX(indent);
        wire(h);
        ImGui::SameLine(0, 0);
    };
    link(304 * sc());
    if (node_begin("##prompt", 304 * sc(), h))
    {
        node_title("Prompt");
        text_field(u, sl, "text", "##text", -FLT_MIN, kSampleText);
        tut_slot_prompt(u, sl, s.key);
    }
    node_end();
    if (std::string_view(s.key) == "hold")
    {
        link(264 * sc());
        char t[64];
        std::snprintf(t, sizeof t, "Hold %g s", gn(sl, "duration"));
        if (node_begin("##hold", 264 * sc(), h))
        {
            node_title(t);
            const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * .5f;
            num_field(u, sl, "duration", "##duration", half);
            RC_TUT_NUM("reconnect.hold.seconds", u, sl, "duration");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Seconds");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(half);
            tap_window_field(u, sl, "##tapwindow");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Tap window: a release inside it runs the press actions");
            text_field(u, sl, "busy", "##busy", -FLT_MIN, kSampleText);
            RC_TUT_TEXT("reconnect.hold.busy", u, sl, "busy");
            check_field(u, sl, "lockMovement", "Lock movement");
            RC_TUT_CHECK("reconnect.hold.lock_movement", u, sl, "lockMovement");
            ImGui::SameLine();
            check_field(u, sl, "holster", "Holster");
            RSR_TUT_TARGET("reconnect.hold.holster");
        }
        node_end();
    }
    auto &list = arr(u, sl, "actions");
    const float addW = ImGui::CalcTextSize("Add").x + ImGui::GetStyle().FramePadding.x * 2;
    for (unsigned n = 0; n < list.Size(); ++n)
    {
        auto &a = list[n];
        if (!a.IsObject())
            continue;
        ImGui::PushID(int(n));
        const float w = (gs(a, "value").size() > 22 ? 280 : 180) * sc();
        bool erased = false;
        link(w);
        if (node_begin("##act", w, h))
        {
            const auto ty = gs(a, "type");
            const char *l = action_label(ty);
            ui::push_font_semibold();
            ImGui::AlignTextToFramePadding();
            if (ImGui::Selectable(l ? l : ty.c_str(), false, ImGuiSelectableFlags_None,
                                  {ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - 8 * sc(), 0}))
                ImGui::OpenPopup("##types");
            if (n + 1 == list.Size())
                tut_action_type(u, a, s.key);
            ui::pop_font();
            if (ImGui::BeginPopup("##types"))
            {
                for (auto &x : kActions)
                    if (ImGui::Selectable(x.label, ty == x.type))
                        ps(u, a, "type", x.type);
                ImGui::EndPopup();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("×"))
            {
                list.Erase(list.Begin() + n);
                touched(u);
                erased = true;
            }
            if (!erased)
            {
                text_field(u, a, "value", "##value", -FLT_MIN, action_hint(gs(a, "type")));
                if (n + 1 == list.Size())
                    tut_action_value(u, a, s.key);
            }
        }
        node_end();
        ImGui::PopID();
        if (erased)
            break;
    }
    bool inRow = true;
    if (list.Empty())
        link(addW);
    else if ((inRow = fits(10 * sc() + addW)))
        ImGui::SameLine(0, 10 * sc());
    else
        ImGui::SetCursorPosX(indent);
    if (inRow)
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (h - ImGui::GetFrameHeight()) * .5f);
    if (ImGui::Button("Add"))
        new_action(u, list);
    tut_add_action(u, s.key);
    if (!on)
        ImGui::PopStyleVar();
    ImGui::Dummy({0, 4 * sc()});
    ImGui::PopID();
}

// ---------------------------------------------------------------- views
void stage_view(Ui &u, State &s, ImVec2 avail)
{
    const float form = ui::pane_form_least();
    const auto columns =
        ui::pane_sides(ImGui::GetCursorScreenPos(), avail, {"reconnect.stage.list", 240 * sc(), ui::pane_list_least()},
                       {"reconnect.stage.slots", std::max(380 * sc(), avail.x * 480 / 1920), form}, form);
    const float left = columns.first, mid = columns.rest;
    list_column(u, left, avail.y, false);
    ImGui::SetCursorPos({left, 0});
    ImGui::BeginChild("##mid", {mid, avail.y}, 0, ImGuiWindowFlags_NoScrollbar);
    const float noticeTop = ImGui::GetCursorPosY();
    notice(u);
    /* The stage keeps 16:9, so its pane ends where the picture fills the width. */
    const float used = ImGui::GetCursorPosY() - noticeTop, ctl = controls_height(u), room = avail.y - used,
                bar = ui::met().space_xs, rows = 3 * ui::met().row_h;
    preview_block(u, mid,
                  ui::pane_extent("reconnect.stage.preview", avail.y * .625f - used, rows + ctl,
                                  std::min(mid * 9 / 16 + ctl, room - bar - rows)));
    ui::pane_bar("reconnect.stage.preview", ui::PaneSide::Top, mid, bar);
    const auto lower = ui::pane_sides(ImGui::GetCursorScreenPos(), {mid, ImGui::GetContentRegionAvail().y}, {},
                                      {"reconnect.stage.log", std::min(380 * sc(), mid * .4f), ui::pane_list_least()},
                                      ui::pane_list_least());
    ImGui::BeginChild("##scripts", {lower.rest, 0}, 0, ImGuiWindowFlags_NoScrollbar);
    script_head(u);
    script_body(u);
    RSR_TUT_TARGET_WINDOW("reconnect.scripts");
    ImGui::EndChild();
    ImGui::SameLine(0, 0);
    ImGui::BeginChild("##events", {0, 0}, 0, ImGuiWindowFlags_NoScrollbar);
    head_begin("##log-head");
    head_title("Event log");
    head_end();
    const float checkH = std::round(56 * sc());
    ImGui::BeginChild("##log", {0, std::max(1.f, ImGui::GetContentRegionAvail().y - checkH)});
    ui::push_font_mono();
    for (auto &l : u.log)
    {
        rsr::ui::log_entry_separator(&l == &u.log.front());
        ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().dim);
        ImGui::TextUnformatted(l.c_str());
        ImGui::PopStyleColor();
    }
    ui::pop_font();
    RSR_TUT_TARGET_WINDOW("reconnect.log");
    ImGui::EndChild();
    RSR_TUT_TARGET_RECT("reconnect.checks", ImGui::GetCursorScreenPos(),
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowSize().x,
                               ImGui::GetWindowPos().y + ImGui::GetWindowSize().y));
    ImGui::Indent(12 * sc());
    checks(u, false);
    ImGui::Unindent(12 * sc());
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::SetCursorPos({left + mid, 0});
    ImGui::BeginChild("##right", {0, avail.y}, 0, ImGuiWindowFlags_NoScrollbar);
    head_begin("##pane-head");
    static const char *const panes[] = {"Prompts", "Who can use", "Placement"};
    pane_tabs(&u.pane, panes, 3);
    head_end();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {12 * sc(), 10 * sc()});
    ImGui::BeginChild("##pane", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    if (auto *it = item(u))
    {
        if (u.pane == 0)
            for (auto &sl : kSlots)
                slot_card(u, *it, sl);
        else if (u.pane == 1)
            who_pane(u, *it);
        else
            place_pane(u, s, *it);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    RSR_TUT_TARGET_WINDOW("reconnect.settings");
    ImGui::EndChild();
}
void flow_view(Ui &u, State &s, ImVec2 avail)
{
    const float form = ui::pane_form_least(), least = ui::pane_list_least(), listW = 240 * sc(),
                bar = ui::met().space_xs, rows = 3 * ui::met().row_h;
    const auto columns = ui::pane_sides(ImGui::GetCursorScreenPos(), avail, {},
                                        {"reconnect.flow.code", std::max(420 * sc(), avail.x * 600 / 1920), form},
                                        2 * form);
    const float main = columns.rest;
    const ui::PaneSpec list{"reconnect.flow.list", listW, least},
        side{"reconnect.flow.side", main - listW - std::max(listW, (main - listW) * 704 / 1080), form};
    const float ctl = controls_height(u);
    const float topH = ui::pane_extent(
        "reconnect.flow.top", std::min(avail.y * .55f, ui::pane_fit({main, avail.y}, list, side, form).rest * 9 / 16 + ctl),
        rows + ctl, avail.y - bar - rows);
    ImGui::BeginChild("##flow-main", {main, avail.y}, 0, ImGuiWindowFlags_NoScrollbar);
    const auto top = ui::pane_sides(ImGui::GetCursorScreenPos(), {main, topH}, list, side, form);
    const float stageW = top.rest;
    ImGui::BeginChild("##flow-left", {top.first, topH}, 0, ImGuiWindowFlags_NoScrollbar);
    list_column(u, top.first, topH, true);
    ImGui::EndChild();
    ImGui::SameLine(0, 0);
    ImGui::BeginChild("##flow-stage", {stageW, topH}, 0, ImGuiWindowFlags_NoScrollbar);
    preview_block(u, stageW, topH);
    ImGui::EndChild();
    ImGui::SameLine(0, 0);
    ImGui::BeginChild("##flow-side", {0, topH}, 0, ImGuiWindowFlags_NoScrollbar);
    head_begin("##side-head");
    static const char *const sides[] = {"Who can use", "Placement"};
    pane_tabs(&u.side, sides, 2);
    head_end();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {12 * sc(), 10 * sc()});
    ImGui::BeginChild("##side", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    if (auto *it = item(u))
    {
        if (u.side == 0)
            who_pane(u, *it);
        else
            place_pane(u, s, *it);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    RSR_TUT_TARGET_WINDOW("reconnect.settings");
    ImGui::EndChild();
    ui::pane_bar("reconnect.flow.top", ui::PaneSide::Top, main, bar);
    head_begin("##behaviour-head");
    head_title("Behaviour");
    ImGui::SameLine();
    right_align(checks_width(u) + 12 * sc());
    RSR_TUT_TARGET_RECT("reconnect.checks", ImGui::GetCursorScreenPos(),
                        ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowSize().x,
                               ImGui::GetCursorScreenPos().y + ImGui::GetFrameHeight()));
    checks(u, true);
    head_end();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {12 * sc(), 10 * sc()});
    ImGui::BeginChild("##lanes", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_HorizontalScrollbar);
    if (auto *it = item(u))
        for (auto &sl : kSlots)
            lane(u, *it, sl);
    RSR_TUT_TARGET_WINDOW("reconnect.lanes");
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::SameLine(0, 0);
    ImGui::BeginChild("##flow-code", {0, avail.y}, 0, ImGuiWindowFlags_NoScrollbar);
    notice(u);
    script_head(u);
    script_body(u);
    RSR_TUT_TARGET_WINDOW("reconnect.scripts");
    ImGui::EndChild();
}
void module_bar(Ui &u, State &s)
{
    const auto &t = ui::tok();
    const float h = std::round(48 * sc());
    head_bg(h);
    ImGui::BeginChild("##interact-bar", {0, h}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    ImGui::SetCursorPos({12 * sc(), (h - ImGui::GetFrameHeight()) * .5f});
    if (u.open)
    {
        std::string mod = gs(u.doc, "mod");
        ui::push_font_semibold();
        const float w =
            std::max(80 * sc(), ImGui::CalcTextSize(mod.c_str()).x + ImGui::GetStyle().FramePadding.x * 2 + 4);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
        ImGui::SetNextItemWidth(w);
        if (ImGui::InputText("##mod", &mod))
            ps(u, u.doc, "mod", mod);
        RC_TUT_TEXT("reconnect.mod_name", u, u.doc, "mod");
        ImGui::PopStyleColor();
        ui::pop_font();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Mod name");
        ImGui::SameLine();
        std::string mapName = gs(u.doc, "map");
        ImGui::SetNextItemWidth(
            std::max(140 * sc(), ImGui::CalcTextSize(mapName.c_str()).x + ImGui::GetStyle().FramePadding.x * 2 + 4));
        if (ImGui::InputTextWithHint("##map", "Every map", &mapName))
            ps(u, u.doc, "map", mapName);
        RSR_TUT_TARGET("reconnect.map_name");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Only run on this map");
        ImGui::SameLine();
    }
    const bool idle = !busy(u);
    if (!idle)
        ImGui::BeginDisabled();
    if (ImGui::Button("New"))
        new_doc(u, s);
    RSR_TUT_TARGET("reconnect.new");
    ImGui::SameLine();
    if (ImGui::Button("Open"))
        if (auto p = file_dialog(false, kDocFilter, nullptr); !p.empty())
            open_file(u, p);
    RSR_TUT_TARGET("reconnect.open");
    ImGui::SameLine();
    if (!u.open)
        ImGui::BeginDisabled();
    if (ImGui::Button("Save"))
        save(u, false);
    RSR_TUT_TARGET("reconnect.save");
    ImGui::SameLine();
    if (ImGui::Button("Import from map"))
        do_import(u, s);
    RSR_TUT_TARGET("reconnect.import");
    ImGui::SameLine(0, 24 * sc());
    static const char *const views[] = {"Stage", "Flow"};
    ImGui::SetNextItemWidth(170 * sc());
    ui::segmented("##interact-view", &u.view, views, 2);
    if (u.dirty)
    {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Unsaved");
    }
    if (!u.cmdName.empty())
    {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, t.accent);
        ImGui::TextUnformatted((u.cmdName + " running").c_str());
        ImGui::PopStyleColor();
    }
    ImGui::SameLine();
    right_align(u.rightW + 12 * sc());
    const float x0 = ImGui::GetCursorPosX();
    if (ImGui::Button("Validate"))
        do_validate(u, s);
    RSR_TUT_TARGET("reconnect.validate");
    ImGui::SameLine();
    if (ImGui::Button("Install to game"))
        do_install(u, s);
    RSR_TUT_TARGET("reconnect.install");
    ImGui::SameLine();
    if (ui::primary_button("Export mod"))
        do_export(u, s);
    u.rightW = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x - x0;
    if (!u.open)
        ImGui::EndDisabled();
    if (!idle)
        ImGui::EndDisabled();
    RSR_TUT_TARGET_WINDOW("reconnect.bar");
    ImGui::EndChild();
}
void status_bar(Ui &u)
{
    const float h = std::round(30 * sc());
    head_bg(h);
    ImGui::BeginChild("##interact-status", {0, h}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    ui::push_font_small();
    ImGui::SetCursorPos({12 * sc(), (h - ImGui::GetFontSize()) * .5f});
    ImGui::PushStyleColor(ImGuiCol_Text, ui::tok().dim);
    const std::string help = std::string(binding_key("use", u.pad)) + " press or hold, " +
                             binding_key("use_alt", u.pad) + " alternate (the preview is live)";
    ImGui::TextUnformatted(help.c_str());
    ImGui::SameLine(0, 24 * sc());
    ImGui::TextUnformatted("Season 3");
    if (!u.path.empty())
    {
        ImGui::SameLine(0, 24 * sc());
        ImGui::TextUnformatted(u.path.c_str());
    }
    ImGui::PopStyleColor();
    ui::pop_font();
    ImGui::EndChild();
}
/* E, X and the gamepad use buttons drive the preview while this page has focus and no text field is active.
   Releases always count, so a key let go after focus moved does not stay held; Ctrl+S also saves from a field. */
void keys(Ui &u)
{
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (focused && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false))
        save(u, false);
    const bool press = focused && !ImGui::GetIO().WantTextInput;
    constexpr ImGuiKey use[] = {ImGuiKey_E, ImGuiKey_GamepadFaceLeft}, alt[] = {ImGuiKey_X, ImGuiKey_GamepadFaceUp};
    const auto drive = [&](const ImGuiKey (&list)[2], int which) {
        for (auto k : list)
        {
            if (press && ImGui::IsKeyPressed(k, false))
                key_down(u, which);
            if (ImGui::IsKeyReleased(k) && u.key == which)
                key_up(u);
        }
    };
    drive(use, 1);
    drive(alt, 2);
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
                           pane = u.pane, side = u.side, file = u.file, pad = u.pad, dist = u.dist] {
        kept = false;
        u.tutorialBack = [&u, doc, open, path, dirty, cur, view, pane, side, file, pad, dist] {
            u.view = view;
            u.pane = pane;
            u.side = side;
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
        if (pane == "prompts")
            u.view = u.pane = 0; // Flow has no Prompts tab
        else if (u.view == 0)
            u.pane = pane == "who" ? 1 : 2;
        else
            u.side = pane == "who" ? 0 : 1;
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
        add_item(u);

    /* States. */
    const auto *errors = u.hasGen && u.genRev == u.rev ? member(u.gen, "errors") : nullptr;
    const bool checked = u.practice && errors && errors->IsArray();
    std::string tapType, holdType;
    const int taps = tut_actions(u, "tap", &tapType), holds = tut_actions(u, "hold", &holdType);
    const auto *it = item(u);
    const bool spawn = it && gs(*it, "place") == "spawn";
    const int pane = u.view == 0 ? u.pane : u.side + 1;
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
    RSR_TUT_STATE("reconnect.pane_prompts", pane == 0);
    RSR_TUT_STATE("reconnect.pane_who", pane == 1);
    RSR_TUT_STATE("reconnect.pane_placement", pane == 2);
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
void draw(State &s)
{
    auto &u = view();
    poll(u, s);
    tick(u);
    tutorial_frame(u);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * sc(), 6 * sc()});
    ImGui::BeginChild("interact-page", {0, 0}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    keys(u);
    module_bar(u, s);
    const float statusH = std::round(30 * sc());
    ImGui::BeginChild("##interact-body", {0, std::max(1.f, ImGui::GetContentRegionAvail().y - statusH)}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (!u.open)
    {
        notice(u);
        static const char *const buttons[] = {"New interact mod", "Open"};
        const int b = ui::empty_state(
            "interact-empty", ui::Icon::ReConnect, "ReConnect",
            "Use prompts for Apex Season 3: press, hold and alternate actions on spawned models or map entities, "
            "previewed live and exported as a mod.",
            buttons, 2);
        if (b == 0)
            new_doc(u, s);
        else if (b == 1)
            if (auto p = file_dialog(false, kDocFilter, nullptr); !p.empty())
                open_file(u, p);
        if (u.newJob.valid())
            ImGui::TextDisabled("Creating");
    }
    else if (u.view == 0)
        stage_view(u, s, avail);
    else
        flow_view(u, s, avail);
    ImGui::EndChild();
    status_bar(u);
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}

/* --ui-capture only: the approved mockup's sample document (build.py), or the document named by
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
        d.Parse(R"({"format":"rutinteract","version":1,"mod":"MyInteracts","items":[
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
        log(u, "flags 3 sent, hold started");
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

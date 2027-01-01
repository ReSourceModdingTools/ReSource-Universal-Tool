/* RePlug module: native plugins of a game (approved layout brand/module_layouts/replug_d and its _refused, _running
   and _noloader states). A plugin is a cartridge in a rack that the plugin loader powers, in load order.
   Every value comes from the worker (`plugins list`, `history`, `install`, `remove`, `rollback`, `voices`, `build`,
   `settings`; universal_replug.py);
   the worker makes every check again before it changes a file and journals each change. Sizes are the mockup's CSS
   pixels at UI scale 1. The rack, the cartridges and the side panel are painted objects with fixed colours; the header
   and status bar use the theme. */
namespace replug
{
using skit::member;
using skit::parse_object;
using skit::ready;
using skit::Run;
using skit::run;
using skit::text_of;

enum class Running
{
    Unknown,
    No,
    Yes
};
struct Setting // a number the plugin keeps in its settings file in the game
{
    std::string key, label;
    std::vector<std::string> choices; // named from 0 up; empty: a plain number, or on and off when it is 0 to 1
    int low = 0, high = 0, value = 0;
    bool bounded = false;
};
struct Plugin
{
    std::string name, path, state, owner, problem;
    bool replaced = false, leavesList = false, removable = false;
    std::string label, about; // from the plugin.json of a plugin that comes with RUT
    bool otherThanBuilt = false; // RUT has another build of it
    bool hasSettings = false;    // settings can still be empty: the plugin writes them when the game runs
    std::vector<Setting> settings;
};
struct Bundled // a plugin that comes with RUT
{
    std::string label, about;
    std::vector<std::string> files; // empty: a source template RUT builds when it needs it
    bool installed = false, notBuilt = false;
    bool canBuild = false; // its source comes with RUT
    std::vector<std::string> sources; // the DLLs an install takes, prerequisites first; empty: not offered
    // Voice lines ported from Titanfall 2 for a plugin that speaks; hasSource: that game was found.
    bool hasVoices = false, voicesInstalled = false, hasSource = false;
};
struct Game
{
    std::string label, root, folder, listing, historyFolder;
    bool hasLoader = false, loaderInstalled = false, loadsOne = false;
    std::string loader, loaderPath, loaderOwner, loaderState, port;
    std::vector<Plugin> plugins;
    std::vector<Bundled> bundled;
    std::vector<std::string> programs, warnings;
};
struct Backup // what the history still holds of a change
{
    double bytes = 0;
    bool loose = false; // not compressed
    bool needed = false; // the change is not finished, only this can undo it
};
struct Change
{
    std::string id, title, created, status;
    bool canRollBack = false, canRestore = false;
    Backup backup;
};
struct Notice // shown on the caution plate
{
    std::string title, text, refused; // refused: the DLL that did not go in
    std::string needs;                // the folder option only the user can answer, see build()
};
struct Ui
{
    Game game;
    std::vector<Change> changes;
    Notice notice;
    bool hasList = false, again = false, installing = false, reveal = false;
    std::string listError, historyError, runError;
    std::future<Run> listJob, historyJob, changeJob;
    std::future<bool> runJob;
    std::string changeText;
    std::string building;                 // the DLL the last build was asked for
    std::string settingPlugin;            // whose settings are being typed
    std::map<std::string, int> typed;     // setting key to the number typed so far
    std::string folder;   // set by ReDeploy; empty: the game folder of Settings
    std::string selected; // plugin name
    Running running = Running::Unknown;
    double nextRunCheck = 0;
    std::string lost; // for the log: a worker that ended without an answer
};
Ui &view()
{
    static Ui u;
    return u;
}

// ---------------------------------------------------------------- worker data
bool flag(const V &v, const char *key)
{
    const V *x = member(v, key);
    return x && x->IsBool() && x->GetBool();
}
std::string field(const V &v, const char *key)
{
    const V *x = member(v, key);
    return x && x->IsString() ? x->GetString() : "";
}
std::string shown_path(std::string p)
{
    std::replace(p.begin(), p.end(), '/', '\\');
    return p;
}
std::vector<std::string> strings(const V &v, const char *key)
{
    std::vector<std::string> out;
    if (const V *a = member(v, key); a && a->IsArray())
        for (const auto &x : a->GetArray())
            out.push_back(text_of(&x));
    return out;
}
/* The worker's result in d, or what to show when there is none. */
bool result(const Run &r, J &d, Notice &n)
{
    if (!r.error.empty())
        n.text = r.error;
    else if (!parse_object(d, r.out))
    {
        view().lost += "Plugins: no answer, exit code " + std::to_string(r.code) + "\n";
        n.text = "The plugins could not be read or changed. Open File and press Rescan, then try again.";
    }
    else if (flag(d, "ok"))
        return true;
    else if (const V *e = member(d, "errors"); e && e->IsArray() && e->Size())
    {
        const V &first = (*e)[0];
        n.title = field(first, "title");
        n.text = field(first, "reason");
        n.refused = field(first, "plugin");
        n.needs = field(first, "needs");
        if (n.title.empty())
            n.text = field(first, "message");
        else
            n.text += " Nothing was changed."; // refusals come before the first write
    }
    else
        n.text = "This failed and gave no reason. Open File and press Rescan, then try again.";
    return false;
}
Game read_game(const V &d)
{
    Game g;
    g.label = field(d, "game");
    g.root = field(d, "root");
    g.folder = field(d, "folder");
    g.listing = field(d, "listing");
    g.historyFolder = field(d, "history_folder");
    g.programs = strings(d, "programs");
    g.warnings = strings(d, "warnings");
    if (const V *l = member(d, "loader"); l && l->IsObject())
    {
        g.hasLoader = true;
        g.loader = field(*l, "name");
        g.loaderPath = shown_path(field(*l, "path"));
        g.loaderOwner = field(*l, "owner");
        g.loaderState = field(*l, "state");
        g.port = shown_path(field(*l, "folder"));
        g.loaderInstalled = flag(*l, "installed");
        g.loadsOne = flag(*l, "loads_one");
    }
    if (const V *rows = member(d, "plugins"); rows && rows->IsArray())
        for (const auto &row : rows->GetArray())
        {
            g.plugins.push_back({field(row, "name"), shown_path(field(row, "path")), field(row, "state"),
                                 field(row, "owner"), field(row, "remove_problem"), flag(row, "replaced_file"),
                                 flag(row, "leaves_list"), flag(row, "removable"),
                                 field(row, "label"), field(row, "about"), flag(row, "other_than_built")});
            const V *settings = member(row, "settings");
            if (!settings || !settings->IsArray())
                continue;
            g.plugins.back().hasSettings = true;
            for (const auto &x : settings->GetArray())
            {
                auto whole = [&](const char *key) { const V *v = member(x, key); return v && v->IsInt() ? v->GetInt() : 0; };
                const V *high = member(x, "high");
                g.plugins.back().settings.push_back({field(x, "key"), field(x, "label"), strings(x, "choices"), whole("low"),
                                                     whole("high"), whole("value"), high && high->IsInt()});
            }
        }
    if (const V *rows = member(d, "bundled"); rows && rows->IsArray())
        for (const auto &row : rows->GetArray())
        {
            if (!field(row, "pack").empty()) // it comes with the plugin it is a part of
                continue;
            Bundled b{field(row, "label"), field(row, "about"), strings(row, "files"), flag(row, "installed"),
                      flag(row, "not_built"), flag(row, "can_build"), strings(row, "sources")};
            if (const V *v = member(row, "voices"); v && v->IsObject())
            {
                b.hasVoices = true;
                b.voicesInstalled = flag(*v, "installed");
                b.hasSource = flag(*v, "source");
            }
            g.bundled.push_back(std::move(b));
        }
    return g;
}
Backup read_backup(const V &row)
{
    const V *b = member(row, "backup"), *bytes = b && b->IsObject() ? member(*b, "bytes") : nullptr;
    if (!bytes || !bytes->IsNumber())
        return {};
    return {bytes->GetDouble(), bytes->GetDouble() > 0 && !flag(*b, "compressed"), field(row, "state") == "pending"};
}
std::vector<Change> read_changes(const V &d)
{
    std::vector<Change> out;
    const V *rows = member(d, "transactions");
    if (!rows || !rows->IsArray())
        return out;
    for (const auto &row : rows->GetArray())
    {
        Change c;
        const auto action = field(row, "action");
        c.id = field(row, "id");
        c.title = (action == "install"    ? "Install "
                   : action == "remove"   ? "Remove "
                   : action == "rollback" ? "Roll back "
                   : action == "parts"    ? "Switch parts of "
                   : action == "restore"  ? "Put back originals of "
                                          : action + " ") +
                  field(row, "target");
        c.created = field(row, "created"); // ISO yyyy-mm-ddThh:mm:ss
        c.canRollBack = flag(row, "can_rollback");
        c.canRestore = flag(row, "can_restore");
        c.backup = read_backup(row);
        if (!field(row, "rolled_back_by").empty())
            c.status = "Rolled back";
        else if (field(row, "state") == "aborted")
            c.status = "Not applied";
        else if (field(row, "state") == "pending")
            c.status = "Not finished";
        else if (flag(row, "no_backup"))
            c.status = "noBackup";
        out.push_back(std::move(c));
    }
    return out;
}
std::string folder_in_use(const Ui &u, const State &s)
{
    return u.folder.empty() ? skit::game_root(s) : u.folder;
}
std::future<Run> start(const Ui &u, const State &s, std::vector<std::string> a)
{
    a.insert(a.begin(), "plugins");
    const auto folder = folder_in_use(u, s);
    if (ui::tutorial::in_workspace(fs::u8path(folder)))
        a.insert(a.end(), {"--backup", "on"}); // the lessons undo what they had the user do
    a.insert(a.end(), {"--game", folder});
    return std::async(std::launch::async, [python = s.python, a = std::move(a)] { return run(python, a); });
}
void read_plugins(Ui &u, State &s)
{
    if (folder_in_use(u, s).empty())
        return;
    if (u.listJob.valid() || u.historyJob.valid())
    {
        u.again = true; // the running read may be of another folder or an older state
        return;
    }
    u.listJob = start(u, s, {"list"});
    u.historyJob = start(u, s, {"history"});
}
bool busy(const Ui &u)
{
    return u.changeJob.valid();
}
bool locked(const Ui &u)
{
    return busy(u) || u.running == Running::Yes;
}
void change(Ui &u, State &s, std::vector<std::string> a, std::string label)
{
    if (locked(u))
        return;
    u.installing = a[0] == "install";
    u.notice = {};
    u.changeText = std::move(label);
    u.changeJob = start(u, s, std::move(a));
}
void install(Ui &u, State &s)
{
    auto files = PackingOriginal::pick(false, false, true, L"*.dll");
    if (files.empty())
        return;
    const auto label = files.size() == 1 ? "Installing " + path_text(fs::u8path(files[0]).filename(), false)
                                         : "Installing " + std::to_string(files.size()) + " plugins";
    files.insert(files.begin(), "install");
    change(u, s, std::move(files), label);
}
/* Compiles a plugin whose source comes with RUT. option and folder answer what the last try was missing. */
void build(Ui &u, State &s, const std::string &dll, const std::string &label, const std::string &option = {},
           const std::string &folder = {})
{
    if (locked(u))
        return;
    if (option == "sdk-source")
        s.values["replug/sdk"] = folder; // the folder New plugin builds with
    std::vector<std::string> a{"build", dll};
    if (const auto &sdk = s.values["replug/sdk"]; !sdk.empty())
        a.insert(a.end(), {"--sdk-source", sdk});
    if (!option.empty() && option != "sdk-source")
        a.insert(a.end(), {"--" + option, folder});
    u.building = dll;
    change(u, s, std::move(a), label);
}
void open_folder(Ui &u, State &s, const std::string &folder)
{
    u.folder = folder;
    u.hasList = false;
    u.listError.clear();
    u.notice = {};
    u.changes.clear();
    u.running = Running::Unknown;
    u.runJob = {}; // of the previous folder; takes milliseconds
    read_plugins(u, s);
}
const Plugin *selected(const Ui &u, int *index = nullptr)
{
    for (size_t i = 0; i < u.game.plugins.size(); ++i)
        if (u.game.plugins[i].name == u.selected)
        {
            if (index)
                *index = int(i);
            return &u.game.plugins[i];
        }
    return nullptr;
}
void poll(Ui &u, State &s)
{
    s.log += std::exchange(u.lost, {});
    if (ready(u.changeJob))
    {
        J d;
        Notice n;
        if (result(u.changeJob.get(), d, n))
        {
            RSR_TUT_EVENT("replug.changed");
            if (const V *rows = member(d, "installed"); rows && rows->IsArray() && rows->Size())
            {
                u.selected = field((*rows)[0], "name");
                u.reveal = true;
            }
            // Voices that did not go in (or out) are said on the plate; the plugin change itself went through.
            if (const V *rows = member(d, "voices"); rows && rows->IsArray())
                for (const auto &row : rows->GetArray())
                {
                    const auto status = field(row, "status");
                    if (status != "no-source" && status != "kept" && status != "failed")
                        continue;
                    u.notice.title = status == "failed" ? "Voices failed" : "No voices added";
                    if (!u.notice.text.empty())
                        u.notice.text += " ";
                    u.notice.text += field(row, "plugin") + ": " + field(row, "detail");
                }
        }
        else
        {
            if (n.title.empty())
                n.title = u.installing ? "Installation failed" : "Change failed";
            u.typed.clear(); // the fields show what the file says
            if (!u.installing)
                n.refused.clear();
            u.notice = std::move(n);
        }
        u.changeText.clear();
        read_plugins(u, s);
    }
    if (u.again && (!u.listJob.valid() || ready(u.listJob)) && (!u.historyJob.valid() || ready(u.historyJob)))
    {
        u.again = false;
        u.listJob = {};
        u.historyJob = {};
        read_plugins(u, s);
    }
    if (!u.again && ready(u.listJob))
    {
        J d;
        Notice n;
        u.hasList = result(u.listJob.get(), d, n);
        u.listError = n.text;
        if (u.hasList)
        {
            u.game = read_game(d);
            const V *state = member(d, "running");
            u.running = !state || !state->IsBool() ? Running::Unknown : state->GetBool() ? Running::Yes : Running::No;
            u.runError = field(d, "running_error");
            if (!selected(u))
                u.selected = u.game.plugins.empty() ? "" : u.game.plugins[0].name;
        }
    }
    if (!u.again && ready(u.historyJob))
    {
        J d;
        Notice n;
        u.changes.clear();
        if (result(u.historyJob.get(), d, n))
            u.changes = read_changes(d);
        u.historyError = n.text;
    }
    /* The game can start or close at any time; the worker checks again before each change. */
    if (ready(u.runJob))
        u.running = u.runJob.get() ? Running::Yes : Running::No;
    if (u.hasList && u.running != Running::Unknown && !u.runJob.valid() && ImGui::GetTime() >= u.nextRunCheck)
    {
        u.nextRunCheck = ImGui::GetTime() + 2;
        u.runJob = std::async(std::launch::async, [programs = u.game.programs] {
            for (const auto &p : programs)
                if (!game::running_games(fs::u8path(p)).empty())
                    return true;
            return false;
        });
    }
}

// ---------------------------------------------------------------- parts ReDeploy's page draws with
using plate::rgb;
using plate::sc;
using plate::fill;
using plate::kWhite;
/* Gold contacts, 10 wide every 16, along x or y. */
void pins(ImVec2 a, ImVec2 b, ImU32 c, bool vertical = false)
{
    const float s = sc(), end = vertical ? b.y : b.x;
    for (float p = vertical ? a.y : a.x; p < end; p += 16 * s)
        vertical ? fill({a.x, p}, {b.x, std::min(end, p + 10 * s)}, c) : fill({p, a.y}, {std::min(end, p + 10 * s), b.y}, c);
}
struct Paint
{
    unsigned fill, deep, light; // block, and the two ends of the ticket band
    ImU32 text;
};
Paint paint_of(const std::string &owner)
{
    if (owner == "rut")
        return {0xff7a1a, 0xd85f0d, 0xff8426, rgb(0x1f1206)};
    if (owner == "installer")
        return {0x3f6487, 0x33526f, 0x4a759d, kWhite};
    return {0x6c7073, 0x585b5e, 0x7c8184, kWhite};
}
std::string owner_text(const std::string &owner)
{
    return owner == "rut" ? "RUT" : owner == "installer" ? "Plugin installer" : "Other";
}

// ---------------------------------------------------------------- plugin projects
#include "replug_scaffold.inl"

bool loading()
{
    auto &u = view();
    return u.listJob.valid() || u.historyJob.valid() || u.changeJob.valid() || scaffold().job.valid();
}
} // namespace replug

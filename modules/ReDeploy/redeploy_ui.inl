/* ReDeploy module: mods installed in the game (layout brand/module_layouts/redeploy_replug_style).
   Every value comes from the worker (`redeploy scan --files [--verify]`, `history`, `install`, `enable`, `disable`,
   `rollback`; universal_redeploy.py). Every label, column, filter, scope group, tone, colour, size and default pane
   size comes from modules/ReDeploy/redeploy/redeploy-ui.json (sizes in pixels at UI scale 1, colours as #rrggbb or a theme
   token name), reloaded on Rescan; a worker value the file does not name is shown as reported. The page has 2 tabs,
   Mods and Plugins, each with its own selection and scroll position. Selection, filter, tabs, pane sizes and the game
   folder override are view state; the override, the open page tab and pane sizes are kept in the project values
   (redeploy/...). Mutations run in the worker, which checks that the game is closed and journals a
   backup of each change. This file holds the state and the worker calls; redeploy_yard.inl draws the page.
   redeploy_tf2.inl holds the offer to port the TF|2 content a mod needs (universal_tf2port.py). */
namespace redeploy
{
using skit::member;
using skit::num;
using skit::parse_object;
using skit::ready;
using skit::Run;
using skit::run;
using skit::text_of;

struct Row
{
    int group = -1; // >= 0: scope group heading; -1: file row
    int file = -1;
};
enum class Running
{
    Unknown,
    Yes,
    No
};
/* A mod folder on its way into the game: the worker's dry run is shown first, then the same options install it. */
struct Install
{
    bool open = false, replace = true, enable = true;
    bool again = false;   // the plan is out of date (options, game folder or installed files changed)
    bool declined = false; // install without the TF|2 content the mod needs
    bool hasPlan = false; // plan holds the worker's answer, also when it refuses the install
    std::string source, error;
    std::deque<std::string> queue; // further dropped folders and mods of an archive, installed one after another
    J plan;
    rsr::map::Task<Run> job;
};
/* A cancellable worker run: `owner` holds its job object and its output while it runs. */
struct Task
{
    std::shared_ptr<State> owner = std::make_shared<State>();
    rsr::map::Task<Run> job;
    fs::path work; // removed once the run has ended, for a run that was given up
    void stop()
    {
        if (HANDLE h = owner->job.load())
            TerminateJobObject(h, 130);
    }
    ~Task()
    {
        while (job.valid() && job.wait_for(std::chrono::milliseconds(20)) != std::future_status::ready)
            stop();
    }
};
/* 1 mod whose list names TF|2 content. */
struct Need
{
    std::string source, folder, id, title; // folder with the list, folder name in the game, mod id and shown name
    std::string error, out, local;  // local: installed folder of the content made here
    bool ported = false, placed = false;
    J check, made; // answers of tf2port check and port
};
enum class Step
{
    None,
    Checking,
    Ready,
    Porting,
    Placing, // both installs, through redeploy install
    Done,
    Failed
};
/* 1 source file, or 1 pak that could not be read, as the page lists it. */
struct OfferRow
{
    std::string label, tone, path, note;
};
struct Tally
{
    int needed = 0, present = 0, made = 0, missing = 0;         // assets
    int can = 0, cannot = 0, bare = 0, models = 0, materials = 0; // source files; bare: models without collision
};
struct Offer
{
    Step step = Step::None;
    std::vector<Need> needs;
    size_t at = 0;
    std::string key;     // what the checks were made for
    std::string error;
    std::string phase;   // the worker's step with its counts
    int done = 0, total = 0;
    bool enable = true;  // the local mod follows its mod
    bool placing = false; // cmdJob installs needs[at]
    bool replan = false; // check the plan again before the install
    int tab = 0;
    Tally tally;
    std::vector<OfferRow> rows;
    fs::path work;
    std::unique_ptr<Task> task;
};
/* A conflict only the user can settle: which of these mods wins, or which copy of 1 mod stays. */
struct Choice
{
    std::string how, winner, key; // how: "decide" of the worker's conflict; key: what is kept once the user agrees
    std::vector<std::string> others;
    std::set<std::string> files;
};
/* What is installed once the folder that was asked for has been checked. */
struct Waiting
{
    std::string game, name; // game: its id in rsr::source_games; name: of the bundled mod or the plugin file
    bool voices = false;
};
struct Ui
{
    J prof;
    J tf2;               // modules/ReDeploy/profiles/tf2port/source-content.json
    Waiting waiting;
    unsigned sourcesRev = 0; // of rsr::source_games, for what is shown
    Offer offer;
    std::set<std::string> needing, localContent; // installed folders with a TF|2 content list, and made from one
    std::vector<std::unique_ptr<Task>> leaving; // given up, still ending
    std::vector<rsr::map::Task<void>> sweeps;      // working folders being removed
    bool scanAgain = false;                     // scan once the running one is through
    bool otherGame = false;                     // another game was chosen; what is shown is still of the one before
    std::string profError;
    J scan, hist;
    bool hasScan = false, hasHist = false;
    std::string scanError, histError, notice;
    rsr::map::Task<Run> scanJob, histJob, cmdJob;
    std::function<void(const std::vector<std::string> &)> cmdAgain; // starts the command of cmdJob again with more arguments
    std::string cmdText;
    std::string deleting; // the change whose backup is deleted at the next click
    bool started = false, verify = false, capture = false, focusFilter = false, restored = false;
    std::string game;     // folder override; empty: RUT settings
    std::string selected; // mod folder
    int filter = 0, tab = 0;
    ui::ListView list;
    char query[256]{};
    std::string goTo;        // part of the right column to scroll to: a key of sideTabs
    bool cost = false;       // the memory table is open
    bool sheet = false;      // the file sheet is open below the containers
    bool plugins = false;    // the page shows its Plugins tab, else Mods; the right column shows the selection of that tab
    bool findOpen = false;   // Ctrl F shows the filter box while it is in use
    bool longList = false;   // the mods do not fit the page
    int addKind = 0;         // Add list: all, mods, plugins
    char find[128]{};        // Add list filter
    std::vector<Choice> choices;
    unsigned long long choicesRev = ~0ull;
    std::string choicesFor;
    std::string lost;        // for the log: a worker that ended without an answer
    bool noFolder = false;   // the last scan failed because the folder is not a game folder
    Install install;
    bool installing = false; // cmdJob is the install of install.source
    Running running = Running::Unknown;
    rsr::map::Task<bool> runJob;
    rsr::map::Task<Run> renewJob;     // puts the mods onto the scripts the game has now, see renew
    std::set<std::string> renewed; // games it was done for in this run of RUT
    std::string renewedOlder;      // the files of older scripts that the last scan named
    double nextRenew = 0;
    double nextRunCheck = 0;
    bool bayWas = false, revealBay = false;
    float bayScroll = 0;       // deck scroll before the bay opened
    std::string shownSelected; // selection the deck last scrolled to
    bool bundled = false;      // the Add list is open
    J bundles;                 // answer of `bundled list`
    bool hasBundles = false;
    std::string bundlesError, bundling; // bundling: name of the bundled mod cmdJob installs or removes
    std::chrono::steady_clock::time_point bundleStart{};
    unsigned long long bundlesFor = 0;  // scan the list was asked for
    rsr::map::Task<Run> bundlesJob;
    std::shared_ptr<State> bundleOwner; // output of the running install
    unsigned long long scanRev = 0, rowsRev = ~0ull;
    std::string rowsFor;
    std::vector<Row> rows;
    std::vector<std::string> groups;
    std::vector<float> fits; // widths of the file columns sized from their content, at fitScale
    float fitScale = 0;
};
Ui &view()
{
    static Ui u;
    return u;
}
float sc()
{
    return ui::met().scale;
}

// ---------------------------------------------------------------- data file
const V *pm(const char *a, const char *b = nullptr)
{
    const V *v = member(view().prof, a);
    return b && v ? member(*v, b) : v;
}
std::string txt(const char *key)
{
    const V *v = pm("text", key);
    return v && v->IsString() ? text_of(v) : std::string(key);
}
float lay(const char *key)
{
    return float(num(pm("layout", key)));
}
/* A layout size in screen pixels. */
float px(const char *key)
{
    return std::round(lay(key) * sc());
}
/* "#rrggbb" or a theme token name. */
ImU32 resolve(const std::string &c)
{
    const auto &t = ui::tok();
    if (!c.empty() && c[0] == '#')
        return hex(c);
    const std::pair<const char *, ImU32> tokens[] = {
        {"bg", t.bg},         {"panel", t.panel},     {"raised", t.raised},       {"hover", t.hover},
        {"line", t.line},     {"text", t.text},       {"dim", t.dim},             {"faint", t.faint},
        {"accent", t.accent}, {"on_accent", t.on_accent}, {"accent_soft", t.accent_soft}, {"ok", t.ok},
        {"warn", t.warn},     {"err", t.err}};
    for (const auto &[name, value] : tokens)
        if (c == name)
            return value;
    return t.text;
}
ImU32 col(const char *key)
{
    return resolve(text_of(pm("colors", key)));
}
/* Tone colours from the data file: text (cells, legend), tagFill and tagText. */
ImU32 tone_part(const std::string &tone, const char *part)
{
    const V *t = pm("tones");
    const V *e = t && t->IsObject() && t->HasMember(tone.c_str()) ? &(*t)[tone.c_str()] : nullptr;
    if (!e)
        e = t && t->IsObject() && t->HasMember("neutral") ? &(*t)["neutral"] : nullptr;
    return resolve(text_of(e ? member(*e, part) : nullptr));
}
std::string fmt(std::string t, std::initializer_list<std::pair<const char *, std::string>> vars)
{
    for (const auto &[k, v] : vars)
    {
        const std::string tag = std::string("{") + k + "}";
        for (size_t at = 0; (at = t.find(tag, at)) != std::string::npos; at += v.size())
            t.replace(at, tag.size(), v);
    }
    return t;
}
/* Entry of a data table keyed by a worker value: a string label or {"label", "tone", ...}. */
const V *entry(const char *table, const std::string &key)
{
    const V *t = pm(table);
    return t && t->IsObject() && t->HasMember(key.c_str()) ? &(*t)[key.c_str()] : nullptr;
}
std::string label_of(const char *table, const std::string &key)
{
    const V *e = entry(table, key);
    if (e && e->IsString())
        return text_of(e);
    const V *l = e ? member(*e, "label") : nullptr;
    return l && l->IsString() ? text_of(l) : key;
}
std::string tone_of(const char *table, const std::string &key)
{
    const V *e = entry(table, key);
    const V *t = e ? member(*e, "tone") : nullptr;
    return t && t->IsString() ? text_of(t) : std::string("neutral");
}
void load_profile(Ui &u)
{
    u.profError.clear();
    try
    {
        J d;
        d.Parse(read(root() / "modules/ReDeploy/redeploy/redeploy-ui.json").c_str());
        if (d.HasParseError() || !d.IsObject())
            throw Error("not a JSON object");
        u.prof.Swap(d);
    }
    catch (const std::exception &e)
    {
        u.profError = e.what();
        if (!u.prof.IsObject())
            u.prof.SetObject();
    }
    J d;
    std::error_code ec;
    const auto source = root() / "modules/ReDeploy/profiles/tf2port/source-content.json";
    if (fs::is_regular_file(source, ec))
        d.Parse(read(source).c_str());
    if (d.HasParseError() || !d.IsObject())
        d.SetObject(); // without it no mod is recognised as needing content
    u.tf2.Swap(d);
}

// ---------------------------------------------------------------- formatting
std::string lower(std::string s)
{
    for (auto &c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string number(double v, int decimals)
{
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", std::max(0, decimals), v);
    return b;
}
std::string unit_name(int i)
{
    const V *units = pm("sizes", "units");
    return units && units->IsArray() && i < int(units->Size()) ? text_of(&(*units)[i]) : std::string();
}
double size_base()
{
    return std::max(2.0, num(pm("sizes", "base"), 1024));
}
std::string size_text(double bytes)
{
    const V *units = pm("sizes", "units");
    const int n = units && units->IsArray() ? int(units->Size()) : 1;
    const double base = size_base();
    int i = 0;
    while (i + 1 < n && bytes >= base)
    {
        bytes /= base;
        ++i;
    }
    return (i ? number(bytes, int(num(pm("sizes", "decimals")))) : number(bytes, 0)) + " " + unit_name(i);
}
/* Totals in one fixed unit (data file totalSize), so the per-platform lines compare at a glance. */
std::string total_text(double bytes)
{
    const int unit = int(num(pm("totalSize", "unit")));
    return number(bytes / std::pow(size_base(), unit), int(num(pm("totalSize", "decimals")))) + " " + unit_name(unit);
}
std::string shown_path(std::string p)
{
    const std::string sep = text_of(pm("pathSeparator"));
    if (!sep.empty())
        for (size_t at = 0; (at = p.find('/', at)) != std::string::npos; at += sep.size())
            p.replace(at, 1, sep);
    return p;
}
/* A folder below one of the data file's environment folders is shown as %NAME%\rest. */
std::string collapse_vars(const std::string &path)
{
    if (const V *vars = pm("pathVariables"); vars && vars->IsArray())
        for (const auto &v : vars->GetArray())
        {
            const auto name = text_of(&v);
            std::wstring wide(32768, L'\0');
            const auto n = GetEnvironmentVariableW(fs::u8path(name).wstring().c_str(), wide.data(), DWORD(wide.size()));
            if (!n || n >= wide.size())
                continue;
            wide.resize(n);
            const auto prefix = path_text(fs::path(wide), false);
            if (prefix.size() < path.size() && lower(path.substr(0, prefix.size())) == lower(prefix) &&
                (path[prefix.size()] == '\\' || path[prefix.size()] == '/'))
                return "%" + name + "%" + path.substr(prefix.size());
        }
    return path;
}
std::string join(const V *a, const std::string &sep = ", ")
{
    std::string out;
    if (a && a->IsArray())
        for (const auto &x : a->GetArray())
            out += (out.empty() ? "" : sep) + (x.IsString() ? text_of(&x) : x.IsNumber() ? number(x.GetDouble(), 0) : "");
    return out;
}
size_t count(const V *a)
{
    return a && a->IsArray() ? a->Size() : 0;
}
bool contains(const V *a, const std::string &s)
{
    if (a && a->IsArray())
        for (const auto &x : a->GetArray())
            if (x.IsString() && text_of(&x) == s)
                return true;
    return false;
}

// ---------------------------------------------------------------- worker
/* The game chosen in RUT; u.game is only the practice folder of a lesson or a capture. */
std::string game_arg(Ui &u, State &s)
{
    return !u.game.empty() ? u.game : skit::game_root(s);
}
std::vector<std::string> with_game(Ui &u, State &s, std::vector<std::string> a)
{
    if (auto g = game_arg(u, s); !g.empty())
    {
        if (!a.empty() && a.front() == "redeploy" && ui::tutorial::in_workspace(fs::u8path(g)))
            a.insert(a.end(), {"--backup", "on"}); // the lessons undo what they had the user do
        a.insert(a.end(), {"--game", g});
    }
    return a;
}
/* Worker result object, or an error text. */
std::string result(const Run &r, J &d, const char *what)
{
    if (!r.error.empty())
        return r.error;
    if (!parse_object(d, r.out))
    {
        view().lost += std::string("ReDeploy ") + what + ": no answer, exit code " + std::to_string(r.code) + "\n";
        return txt("noAnswer");
    }
    if (const V *ok = member(d, "ok"); ok && ok->IsBool() && !ok->GetBool())
    {
        std::string all;
        if (const V *e = member(d, "errors"); e && e->IsArray())
            for (const auto &x : e->GetArray())
                all += (all.empty() ? "" : "\n") + text_of(member(x, "message"));
        return all.empty() ? std::string(what) + " failed" : all;
    }
    return {};
}
/* Reads the mods and the plugins again. verify: also compares every file with what was installed. */
void start_scan(Ui &u, State &s, bool verify = false)
{
    if (u.scanJob.valid())
        return;
    u.verify = verify;
    load_profile(u);
    auto &p = replug::view();
    if (const auto game = game_arg(u, s); p.folder != game)
        replug::open_folder(p, s, game);
    else
        replug::read_plugins(p, s);
    std::vector<std::string> a{"redeploy", "scan", "--files"};
    if (u.verify)
        a.push_back("--verify");
    u.scanJob = rsr::map::map_async([python = s.python, a = with_game(u, s, a)] { return run(python, a); });
    if (!u.histJob.valid())
        u.histJob = rsr::map::map_async([python = s.python, a = with_game(u, s, {"redeploy", "history"})] {
            return run(python, a);
        });
}
bool busy(const Ui &u)
{
    return u.cmdJob.valid() || u.renewJob.valid() || replug::busy(replug::view());
}
/* Nothing can be changed now: a change is being written or the game runs. */
bool locked(const Ui &u)
{
    return busy(u) || u.otherGame || u.running == Running::Yes || replug::view().running == replug::Running::Yes;
}
/* A folder that cannot be a game folder: unset, missing, or with neither a mods folder nor a program in it. */
bool no_game_folder(const std::string &path)
{
    std::error_code ec;
    const auto root = fs::u8path(path);
    if (path.empty() || !fs::is_directory(root, ec))
        return true;
    if (fs::is_directory(root / "mods", ec))
        return false;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
        if (lower(path_text(it->path().extension(), false)) == ".exe")
            return false;
    return true;
}
void start_cmd(Ui &u, State &s, std::vector<std::string> a, std::string label)
{
    if (busy(u))
        return;
    u.cmdAgain = [&u, &s, a, label](const std::vector<std::string> &more) {
        auto again = a;
        again.insert(again.end(), more.begin(), more.end());
        start_cmd(u, s, std::move(again), label);
    };
    u.cmdText = std::move(label);
    u.notice.clear();
    u.cmdJob = rsr::map::map_async([python = s.python, a = with_game(u, s, std::move(a))] {
        return run(python, a);
    });
}
const V *mods(const Ui &u)
{
    const V *m = u.hasScan ? member(u.scan, "mods") : nullptr;
    return m && m->IsArray() ? m : nullptr;
}
const V *find_mod(const Ui &u, const std::string &folder)
{
    if (const V *m = mods(u))
        for (const auto &x : m->GetArray())
            if (text_of(member(x, "folder")) == folder)
                return &x;
    return nullptr;
}
/* The worker checks the source against the installed files and writes nothing. */
void start_plan(Ui &u, State &s)
{
    auto &in = u.install;
    in.hasPlan = false;
    in.error.clear();
    in.again = in.job.valid(); // one check at a time; the running one is stale and is repeated when it ends
    if (!in.open || in.again)
        return;
    std::vector<std::string> a{"redeploy", "install", "--source", in.source, "--dry-run"};
    if (in.replace)
        a.push_back("--replace");
    if (!in.enable)
        a.push_back("--no-enable");
    in.job = rsr::map::map_async([python = s.python, a = with_game(u, s, std::move(a))] { return run(python, a); });
}
void queue_install(Ui &u, State &s, const std::string &source)
{
    auto &in = u.install;
    if (in.open || u.offer.step != Step::None)
    {
        if (source != in.source && std::find(in.queue.begin(), in.queue.end(), source) == in.queue.end())
            in.queue.push_back(source);
        return;
    }
    in.open = true;
    u.plugins = false; // the plan hangs over the containers
    in.declined = false;
    in.source = source;
    start_plan(u, s);
}
void offer_leave(Ui &u);
bool offer_places_more(const Ui &u, size_t after = 0);
/* Closes the shown plan and opens the next dropped folder, if there is one. */
void next_install(Ui &u, State &s)
{
    auto &in = u.install;
    offer_leave(u);
    in.open = in.hasPlan = in.again = false;
    in.error.clear();
    if (in.queue.empty())
        return;
    const auto source = in.queue.front();
    in.queue.pop_front();
    queue_install(u, s, source);
}
void cancel_install(Ui &u, State &s)
{
    if (!u.installing)
        next_install(u, s);
}
void start_install(Ui &u, State &s)
{
    auto &in = u.install;
    if (busy(u) || !in.hasPlan || !in.error.empty())
        return;
    std::vector<std::string> a{"redeploy", "install", "--source", in.source};
    if (in.replace)
        a.push_back("--replace");
    if (!in.enable)
        a.push_back("--no-enable");
    if (!in.queue.empty() || offer_places_more(u))
        a.push_back("--merge-later");
    u.installing = true;
    start_cmd(u, s, std::move(a),
              fmt(txt("running"), {{"action", label_of("historyActions", "install")},
                                   {"target", path_text(fs::u8path(in.source).filename(), false)}}));
}
#include "redeploy_tf2.inl"
#include "redeploy_bundled.inl"

void install_plugins(State &s, std::vector<std::string> files);
std::vector<std::string> texts(const V *a)
{
    std::vector<std::string> out;
    if (a && a->IsArray())
        for (const auto &x : a->GetArray())
            out.push_back(text_of(&x));
    return out;
}
/* The answer for an archive names its first mod, which this plan is for from now on. Its other mods are planned next, and its
   plugins go in like dropped ones. False when the archive holds no mod. */
bool take_archive(Ui &u, State &s, const J &d)
{
    if (!d.IsObject() || !member(d, "archive"))
        return true;
    auto &in = u.install;
    const V *source = member(d, "source");
    if (source)
        in.source = text_of(source);
    for (auto &mod : texts(member(d, "more")))
        if (std::find(in.queue.begin(), in.queue.end(), mod) == in.queue.end())
            in.queue.push_back(std::move(mod));
    auto plugins = texts(member(d, "plugins"));
    if (plugins.empty())
        return true;
    if (locked(u))
        u.notice = txt("dropLocked");
    else
        install_plugins(s, std::move(plugins));
    return source != nullptr;
}
void poll_plan(Ui &u, State &s)
{
    auto &in = u.install;
    if (!ready(in.job))
        return;
    const Run r = in.job.get();
    if (!in.open)
        return;
    if (in.again)
        return start_plan(u, s);
    J d;
    in.error = result(r, d, "install");
    if (!take_archive(u, s, d))
        return next_install(u, s);
    if (d.IsObject() && member(d, "mods")) // a refused plan still lists its mods and collisions
    {
        in.plan.Swap(d);
        in.hasPlan = true;
    }
    if (in.hasPlan && in.error.empty())
        offer_from_plan(u, s);
}
/* Whether a program of this game folder runs. */
bool game_runs(const fs::path &root)
{
    std::error_code ec;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
        if (lower(path_text(it->path().extension(), false)) == ".exe" && !game::running_games(it->path()).empty())
            return true;
    return false;
}
/* The game can start or close at any time; the worker checks again before each change. */
void poll_running(Ui &u)
{
    if (ready(u.runJob))
        u.running = u.runJob.get() ? Running::Yes : Running::No;
    if (!u.hasScan || u.runJob.valid() || ImGui::GetTime() < u.nextRunCheck)
        return;
    u.nextRunCheck = ImGui::GetTime() + 2;
    u.runJob = rsr::map::map_async([root = fs::u8path(text_of(member(u.scan, "game")))] { return game_runs(root); });
}
void poll(Ui &u, State &s)
{
    s.log += std::exchange(u.lost, {});
    auto &p = replug::view();
    const bool shown = !p.reveal;
    replug::poll(p, s);
    if (shown && p.reveal) // a plugin was installed
    {
        if (!u.install.open)
            u.plugins = true;
        p.reveal = p.reveal && !u.install.open;
        if (u.install.open && !u.installing)
            start_plan(u, s); // the mod of the same archive or drop can need it
    }
    replug::scaffold_poll(replug::scaffold());
    poll_plan(u, s);
    poll_running(u);
    if (ready(u.scanJob))
    {
        J d;
        u.scanError = result(u.scanJob.get(), d, "scan");
        if (u.scanError.empty())
        {
            u.scan.Swap(d);
            u.hasScan = true;
            u.noFolder = false;
            ++u.scanRev;
            mark_content(u);
            if (auto older = join(member(u.scan, "older_scripts"), "\n"); older != std::exchange(u.renewedOlder, older) && !older.empty())
                u.renewed.erase(game_arg(u, s)); // the game was updated since RUT started
            const V *m = mods(u);
            if (m && m->Size() && !find_mod(u, u.selected))
                u.selected = text_of(member((*m)[0], "folder"));
        }
        else
        {
            u.hasScan = false;
            ++u.scanRev;
            u.noFolder = no_game_folder(game_arg(u, s));
        }
    }
    if (ready(u.histJob))
    {
        J d;
        u.histError = result(u.histJob.get(), d, "history");
        u.hasHist = u.histError.empty();
        if (u.hasHist)
            u.hist.Swap(d);
    }
    poll_offer(u, s);
    poll_bundled(u, s);
    if (ready(u.cmdJob))
    {
        J d;
        auto error = u.bundling.empty() ? result(u.cmdJob.get(), d, "change") : task_result(u.cmdJob.get(), d);
        const auto again = std::exchange(u.cmdAgain, {});
        if (const V *question = d.IsObject() ? member(d, "question") : nullptr; question && again)
        {
            std::vector<std::string> answer;
            if (skit::ask_other_mods(s, *question, L"ReDeploy", answer))
                return again(answer); // the same install: what waits for it still does
            error = txt("nothingInstalled");
        }
        const bool bundling = !std::exchange(u.bundling, {}).empty();
        const bool installed = std::exchange(u.installing, false);
        u.cmdText.clear();
        if (error.empty())
            RSR_TUT_EVENT("redeploy.changed");
        if (offer_placed(u, s, d, error, installed))
            return;
        if (bundling)
        {
            u.notice = error.empty() ? bundled_notes(d) : bundled_partly(d, error);
            return start_scan(u, s); // also after an error: what was installed before it stays
        }
        if (!error.empty())
        {
            u.notice = error;
            if (installed)
                start_plan(u, s); // shows what stops it now
        }
        else
        {
            if (installed)
            {
                if (const V *m = member(d, "mods"); count(m))
                {
                    u.selected = text_of(member((*m)[0], "folder"));
                    u.plugins = false;
                }
                next_install(u, s);
            }
            else if (u.install.open)
                start_plan(u, s);
            u.notice = join(member(d, "warnings"), " ");
            if (const V *c = member(d, "changed"); c && c->IsBool() && !c->GetBool())
            {
                const V *en = member(d, "enabled");
                u.notice = fmt(txt("noChange"),
                               {{"target", text_of(member(d, "id"))},
                                {"state", lower(label_of("loadStates", en && en->IsBool() && en->GetBool()
                                                                           ? "enabled"
                                                                           : "disabled"))}});
            }
            start_scan(u, s);
        }
    }
}

// ---------------------------------------------------------------- derived per mod
std::vector<const V *> involved(const Ui &u, const std::string &folder)
{
    std::vector<const V *> out;
    if (const V *c = u.hasScan ? member(u.scan, "conflicts") : nullptr; c && c->IsArray())
        for (const auto &x : c->GetArray())
            if (contains(member(x, "mods"), folder))
                out.push_back(&x);
    return out;
}
double severity_rank(const V &c)
{
    const V *e = entry("severities", text_of(member(c, "severity")));
    return num(e ? member(*e, "rank") : nullptr);
}
std::string severity_tone(const V &c)
{
    return tone_of("severities", text_of(member(c, "severity")));
}
/* Switch action of a load state (data file loadStates.<state>.action); empty: the mod cannot be switched. */
std::string action_of(const std::string &state)
{
    const V *e = entry("loadStates", state);
    return text_of(e ? member(*e, "action") : nullptr);
}
struct Tag
{
    std::string label, tone;
};
/* List tag: the load state when the mod does not load, else its worst conflict (named when its severity says so),
   else the conflict count, else clean. */
Tag mod_tag(const Ui &u, const V &mod)
{
    const auto state = text_of(member(mod, "load_state"));
    if (state != "enabled")
        return {label_of("loadStates", state), tone_of("loadStates", state)};
    const auto list = involved(u, text_of(member(mod, "folder")));
    if (list.empty())
        return {txt("clean"), "ok"};
    const V *worst = *std::max_element(list.begin(), list.end(),
                                       [](const V *a, const V *b) { return severity_rank(*a) < severity_rank(*b); });
    const V *sev = entry("severities", text_of(member(*worst, "severity")));
    if (const V *named = sev ? member(*sev, "nameInList") : nullptr; named && named->IsBool() && named->GetBool())
        return {label_of("conflictKinds", text_of(member(*worst, "kind"))), severity_tone(*worst)};
    return {list.size() == 1 ? txt("conflictOne") : fmt(txt("conflictMany"), {{"n", std::to_string(list.size())}}),
            severity_tone(*worst)};
}
std::string mod_title(const V &mod)
{
    auto id = text_of(member(mod, "id"));
    return id.empty() ? text_of(member(mod, "folder")) : id;
}
struct Issue
{
    std::string kind, path, message;
};
std::vector<Issue> issues(const V &mod)
{
    std::vector<Issue> out;
    if (const V *p = member(mod, "problems"); p && p->IsArray())
        for (const auto &x : p->GetArray())
            out.push_back({"problem", {}, text_of(&x)});
    if (const V *p = member(mod, "issues"); p && p->IsArray())
        for (const auto &x : p->GetArray())
            out.push_back({text_of(member(x, "kind")), text_of(member(x, "path")), text_of(member(x, "message"))});
    auto list = [&](const V *a, const char *kind) {
        if (a && a->IsArray())
            for (const auto &x : a->GetArray())
                out.push_back({kind, text_of(&x), {}});
    };
    if (const V *l = member(mod, "localization"))
        list(member(*l, "missing"), "missing_localization");
    if (const V *l = member(mod, "scripts"))
        list(member(*l, "missing"), "missing_script");
    if (const V *l = member(mod, "ownership"))
        list(member(*l, "declared_missing"), "declared_missing");
    if (const V *paks = member(mod, "paks"); paks && paks->IsObject())
        for (const auto &p : paks->GetObj())
            if (const V *r = member(p.value, "residency"))
                list(member(*r, "unknown_paks"), "unknown_pak_cost");
    return out;
}
/* Who wins a file of this mod: the scope's load rule (data file loadsWhen), then the conflict naming the path. */
std::pair<std::string, std::string> owner(const V &mod, const V &file, const std::vector<const V *> &conflicts)
{
    const auto scope = text_of(member(file, "scope"));
    const auto state = text_of(member(mod, "load_state"));
    if (const V *scopes = pm("scopes"); scopes && scopes->IsArray())
        for (const auto &x : scopes->GetArray())
            if (text_of(member(x, "key")) == scope)
                if (const V *w = member(x, "loadsWhen"); w && w->IsArray() && !contains(w, state))
                    return {txt("ownerNotLoaded"), "dim"};
    const auto path = lower(text_of(member(file, "path")));
    const auto self = text_of(member(mod, "folder"));
    for (const V *c : conflicts)
    {
        const auto key = lower(text_of(member(*c, "key")));
        /* Override conflicts are keyed below the overrides folder; the file row keeps it. */
        if (key != path && (path.size() <= key.size() || path.compare(path.size() - key.size(), key.size(), key) != 0 ||
                            path[path.size() - key.size() - 1] != '/'))
            continue;
        const V *w = member(*c, "winner");
        if (!w || !w->IsString())
            return {txt("ownerUnverified"), "dim"};
        const auto winner = text_of(w);
        return {winner == self ? txt("ownerSelf") : winner, winner == self ? "neutral" : severity_tone(*c)};
    }
    return {txt("ownerSelf"), "neutral"};
}

// ---------------------------------------------------------------- page state
void browse_game(Ui &u, State &s)
{
    if (auto g = pick(true); !g.empty())
    {
        u.game.clear();
        rsr::universal_save_game_install(g); // for all of RUT
    }
}
void install_plugins(State &s, std::vector<std::string> files)
{
    const auto label = fmt(txt("bundledInstalling"), {{"mod", files.size() == 1 ? path_text(fs::u8path(files[0]).filename(), false)
                                                                           : fmt(txt("pluginMany"), {{"n", std::to_string(files.size())}})}});
    files.insert(files.begin(), "install");
    replug::change(replug::view(), s, std::move(files), label);
}
/* The plugin files directly in a folder that holds no mod. */
std::vector<std::string> plugin_files(const fs::path &folder)
{
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
    {
        const auto name = lower(path_text(it->path().filename(), false));
        if (name == "mod.vdf")
            return {};
        if (it.depth() == 0 && lower(path_text(it->path().extension(), false)) == ".dll")
            out.push_back(path_text(it->path(), false));
    }
    return out;
}
/* Folders and archives dropped on the page are planned one after another; plugin files go in as 1 change. */
void take_drops(Ui &u, State &s)
{
    auto &dropped = s.dropped[ReDeployPage];
    if (dropped.empty() || u.scanJob.valid() || replug::view().listJob.valid())
        return;
    const auto paths = std::exchange(dropped, {});
    std::vector<std::string> files;
    if (!u.hasScan && !replug::view().hasList)
    {
        u.notice = txt("dropNoGame");
        return;
    }
    for (const auto &p : paths)
    {
        std::error_code ec;
        if (fs::is_directory(fs::u8path(p), ec))
        {
            if (auto found = plugin_files(fs::u8path(p)); !found.empty())
                files.insert(files.end(), found.begin(), found.end());
            else if (u.hasScan)
                queue_install(u, s, p);
            else
                u.notice = txt("dropNoGame");
        }
        else if (lower(path_text(fs::u8path(p).extension(), false)) == ".dll")
            files.push_back(p);
        else if (rsr::archive_extension(wide(lower(path_text(fs::u8path(p).extension(), false)))))
        {
            if (u.hasScan)
                queue_install(u, s, p);
            else
                u.notice = txt("dropNoGame");
        }
        else
            u.notice = fmt(txt("dropNotFolder"), {{"path", path_text(fs::u8path(p).filename(), false)}});
    }
    if (files.empty())
        return;
    if (locked(u))
        u.notice = txt("dropLocked");
    else
        install_plugins(s, std::move(files));
}
bool visible(const Ui &u, const V &mod)
{
    const V *f = pm("filters");
    if (f && f->IsArray() && u.filter < int(f->Size()))
        if (const V *states = member((*f)[u.filter], "states");
            count(states) && !contains(states, text_of(member(mod, "load_state"))))
            return false;
    if (!u.query[0])
        return true;
    const auto q = lower(u.query);
    if (const V *fields = pm("filterFields"); fields && fields->IsArray())
        for (const auto &k : fields->GetArray())
            if (lower(text_of(member(mod, text_of(&k).c_str()))).find(q) != std::string::npos)
                return true;
    return false;
}
void toggle_mod(Ui &u, State &s, const V &mod)
{
    const auto action = action_of(text_of(member(mod, "load_state")));
    if (action.empty() || locked(u))
        return;
    u.list.hold(text_of(member(mod, "folder")));
    start_cmd(u, s, {"redeploy", action, "--mod", text_of(member(mod, "folder"))},
              fmt(txt("running"), {{"action", label_of("historyActions", action)}, {"target", mod_title(mod)}}));
}
/* A mod's folder as shown: below the scan's mods folder, or where its pack keeps it. */
std::string mod_path(const Ui &u, const std::string &folder)
{
    const V *mod = find_mod(u, folder);
    if (mod && !text_of(member(*mod, "pack")).empty())
        return shown_path(text_of(member(*mod, "path")));
    return fmt(txt("folderValue"), {{"mods", path_text(fs::u8path(text_of(member(u.scan, "mods_folder"))).filename(), false)},
                                    {"sep", text_of(pm("pathSeparator"))},
                                    {"folder", shown_path(folder)}});
}
std::string field_value(const Ui &u, const V &mod, const std::string &k, std::string &tone, bool &mono)
{
    const V *own = member(mod, "ownership");
    if (k == "folder")
    {
        mono = true;
        return mod_path(u, text_of(member(mod, "folder")));
    }
    if (k == "order")
        return number(num(member(mod, "order")) + 1, 0);
    if (k == "playlists")
    {
        auto v = join(member(mod, "playlist_filter"));
        return v.empty() ? txt("playlistsAll") : v;
    }
    if (k == "convars")
        return std::to_string(count(member(mod, "convars")));
    if (k == "localization")
    {
        const V *l = member(mod, "localization");
        const size_t n = count(l ? member(*l, "files") : nullptr), miss = count(l ? member(*l, "missing") : nullptr);
        auto v = n == 1 ? txt("fileOne") : fmt(txt("fileMany"), {{"n", std::to_string(n)}});
        if (miss)
        {
            tone = "warn";
            v += fmt(txt("missingSuffix"), {{"n", std::to_string(miss)}});
        }
        return v;
    }
    if (k == "files")
        return number(num(own ? member(*own, "files") : nullptr), 0);
    if (k == "size")
        return size_text(num(own ? member(*own, "bytes") : nullptr));
    if (k == "hashes")
    {
        size_t verified = 0, declared = 0;
        if (const V *f = member(mod, "files"); f && f->IsArray())
            for (const auto &x : f->GetArray())
            {
                const auto st = text_of(member(x, "state"));
                verified += st == "verified";
                declared += !st.empty() && st != "undeclared";
            }
        const size_t modified = count(own ? member(*own, "modified") : nullptr);
        if (!count(member(mod, "producers")))
        {
            tone = "dim";
            return txt("hashesNone");
        }
        if (modified)
        {
            tone = tone_of("hashStates", "modified");
            return fmt(txt("hashesModified"), {{"n", std::to_string(modified)}});
        }
        if (verified)
        {
            tone = tone_of("hashStates", "verified");
            return fmt(txt("hashesVerified"), {{"n", std::to_string(verified)}});
        }
        tone = "dim";
        return fmt(txt("hashesDeclared"), {{"n", std::to_string(declared)}});
    }
    /* Any other key is the mod.vdf field or scan value of that name. */
    const V *v = member(mod, k.c_str());
    if (v && v->IsArray())
        return join(v);
    if (v && v->IsNumber())
        return number(v->GetDouble(), 0);
    if (v && v->IsBool())
        return txt(v->GetBool() ? "yes" : "no");
    return text_of(v);
}
void build_rows(Ui &u, const V &mod)
{
    if (u.rowsRev == u.scanRev && u.rowsFor == u.selected)
        return;
    u.rowsRev = u.scanRev;
    u.rowsFor = u.selected;
    u.rows.clear();
    u.groups.clear();
    u.fits.clear();
    const V *files = member(mod, "files");
    if (!files || !files->IsArray())
        return;
    std::vector<std::string> keys;
    if (const V *sc = pm("scopes"); sc && sc->IsArray())
        for (const auto &x : sc->GetArray())
        {
            keys.push_back(text_of(member(x, "key")));
            u.groups.push_back(text_of(member(x, "group")));
        }
    for (const auto &x : files->GetArray()) // scopes the data file does not name keep the worker's name
        if (auto k = text_of(member(x, "scope")); std::find(keys.begin(), keys.end(), k) == keys.end())
        {
            keys.push_back(k);
            u.groups.push_back(k);
        }
    for (int g = 0; g < int(keys.size()); ++g)
    {
        bool any = false;
        for (int i = 0; i < int(files->Size()); ++i)
            if (text_of(member((*files)[i], "scope")) == keys[g])
            {
                if (!any)
                    u.rows.push_back({g, -1});
                any = true;
                u.rows.push_back({-1, i});
            }
    }
}
std::string scope_label(const std::string &k)
{
    if (const V *sc = pm("scopes"); sc && sc->IsArray())
        for (const auto &x : sc->GetArray())
            if (text_of(member(x, "key")) == k)
                return text_of(member(x, "label"));
    return k;
}
std::string contexts_of(const V *rows)
{
    std::vector<std::string> seen;
    if (rows && rows->IsArray())
        for (const auto &r : rows->GetArray())
            if (auto c = text_of(member(r, "context")); std::find(seen.begin(), seen.end(), c) == seen.end())
                seen.push_back(c);
    std::string out;
    for (const auto &c : seen)
        out += (out.empty() ? "" : ", ") + label_of("contexts", c);
    return out;
}
void keys(Ui &u, State &s)
{
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
        return;
    if (ImGui::IsKeyPressed(ImGuiKey_F5, false) && !busy(u))
        start_scan(u, s);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_F))
    {
        rsr::keys::claim_chord(ImGuiMod_Ctrl | ImGuiKey_F);
        u.focusFilter = u.findOpen = true;
        u.plugins = false;
    }
}

#include "redeploy_yard.inl"
#include "redeploy_page.inl"

/* Tutorials (app/tutorials/tut_redeploy.cpp): what they wait on and what they may ask for. The practice game folder is
   used without being stored as the user's choice; the folder in use before comes back when the tutorial ends. Mods are
   only switched or rolled back by the user's own click. */
struct TutorialFolder
{
    bool pending = false; // applied once no worker job reads the other folder any more
    std::string game;
};
TutorialFolder &tutorial_folder()
{
    static TutorialFolder f;
    return f;
}
void tutorial_keep(Ui &u)
{
    struct Kept
    {
        std::string game, selected, query, plugin;
        int filter, tab;
        bool cost, sheet, bundled, plugins;
    };
    Kept k{u.game, u.selected, u.query, replug::view().selected, u.filter, u.tab, u.cost, u.sheet, u.bundled, u.plugins};
    ui::tutorial::on_exit([&u, k = std::move(k)] {
        u.filter = k.filter;
        u.tab = k.tab;
        u.cost = k.cost;
        u.sheet = k.sheet;
        u.bundled = k.bundled;
        u.plugins = k.plugins;
        u.query[k.query.copy(u.query, sizeof u.query - 1)] = 0;
        u.list.held.clear();
        auto &f = tutorial_folder();
        if (!f.pending && !ui::tutorial::in_workspace(fs::u8path(u.game)))
            return; // the user chose a folder of their own meanwhile
        u.selected = k.selected;
        replug::view().selected = k.plugin;
        f = {true, k.game};
    });
}
const V *tutorial_scan_mod(const Ui &u, const char *folder)
{
    return u.hasScan && ui::tutorial::in_workspace(fs::u8path(text_of(member(u.scan, "game")))) ? find_mod(u, folder)
                                                                                                 : nullptr;
}
bool tutorial_plugins(const Ui &u)
{
    const auto &p = replug::view();
    return !tutorial_folder().pending && p.hasList && !p.again && !u.scanJob.valid() &&
           ui::tutorial::in_workspace(fs::u8path(p.game.root));
}
bool tutorial_can_roll_back(const Ui &u)
{
    if (const V *list = u.hasHist ? member(u.hist, "transactions") : nullptr; list && list->IsArray())
        for (const auto &x : list->GetArray())
            if (const V *can = member(x, "can_rollback"); can && can->IsBool() && can->GetBool())
                return true;
    return false;
}
void tutorial_hooks(Ui &u, State &s)
{
    auto &f = tutorial_folder();
    auto &p = replug::view();
    const char *example = RSR_TUT_REQUEST("redeploy.load_example");
    const char *plugged = RSR_TUT_REQUEST("replug.load_example");
    if (plugged)
        example = plugged;
    if (example)
    {
        tutorial_keep(u);
        f = {true, path_text(ui::tutorial::example(example), false)};
        u.filter = u.tab = 0;
        u.cost = u.sheet = u.bundled = replug::scaffold().open = false;
        u.plugins = plugged != nullptr;
        u.query[0] = 0;
        u.list.held.clear();
        u.selected.clear();
    }
    if (f.pending && !u.scanJob.valid() && !u.histJob.valid() && !p.listJob.valid() && !p.historyJob.valid() && !busy(u))
    {
        f.pending = false;
        u.game = f.game;
        u.hasScan = u.hasHist = false;
        u.running = Running::Unknown;
        u.install.queue.clear();
        next_install(u, s); // a plan belongs to the folder it was made for
        u.notice.clear();
        start_scan(u, s);
    }
    if (const char *wanted = RSR_TUT_REQUEST("redeploy.show")) // "page=plugins;tab=0;side=history;filter=0;query=text;mod=folder;add=1;find=1"
    {
        tutorial_keep(u);
        u.bundled = replug::scaffold().open = false;
        std::istringstream in(wanted);
        for (std::string part; std::getline(in, part, ';');)
        {
            const auto at = part.find('=');
            const auto name = part.substr(0, at), value = at == std::string::npos ? std::string() : part.substr(at + 1);
            if (name == "tab" || name == "find" || name == "filter" || name == "query" || name == "mod")
                u.plugins = false; // all of these are on the Mods tab
            if (name == "page")
                u.plugins = value == "plugins";
            else if (name == "tab")
            {
                u.tab = std::atoi(value.c_str());
                u.sheet = true;
            }
            else if (name == "side")
            {
                u.goTo = value;
                u.cost = u.cost || value == "cost";
            }
            else if (name == "add")
                u.bundled = value == "1";
            else if (name == "find")
                u.findOpen = value == "1";
            else if (name == "filter")
                u.filter = std::atoi(value.c_str());
            else if (name == "query")
                u.query[value.copy(u.query, sizeof u.query - 1)] = 0;
            else if (name == "mod")
                u.selected = value;
            u.list.held.clear();
        }
    }
    if (const char *name = RSR_TUT_REQUEST("replug.select"))
    {
        p.selected = name;
        p.reveal = u.plugins = true;
        u.bundled = false;
    }
    const bool plugins = tutorial_plugins(u);
    RSR_TUT_STATE("replug.example_open", plugins);
    RSR_TUT_STATE("replug.idle", !f.pending && !p.listJob.valid() && !p.historyJob.valid() && !busy(u));
    RSR_TUT_STATE("replug.compass_out",
                  plugins && std::none_of(p.game.plugins.begin(), p.game.plugins.end(),
                                          [](const replug::Plugin &x) { return x.name == "Practice_Compass.dll"; }));
    RSR_TUT_STATE("replug.can_roll_back", plugins && std::any_of(p.changes.begin(), p.changes.end(),
                                                                 [](const replug::Change &c) { return c.canRollBack; }));
    RSR_TUT_STATE("redeploy.example_open", !f.pending && tutorial_scan_mod(u, "Practice.BigCrates"));
    RSR_TUT_STATE("redeploy.idle", !f.pending && !u.scanJob.valid() && !u.histJob.valid() && !busy(u));
    RSR_TUT_STATE("redeploy.quiet_on", [&] {
        const V *m = tutorial_scan_mod(u, "Practice.QuietCrates");
        return m && text_of(member(*m, "load_state")) == "enabled";
    }());
    RSR_TUT_STATE("redeploy.can_roll_back",
                  tutorial_scan_mod(u, "Practice.BigCrates") && tutorial_can_roll_back(u));
    RSR_TUT_STATE("redeploy.verified", u.verify && u.hasScan && !u.scanJob.valid());
}
/* The open page tab is kept once it is not the stored one; what a tutorial opens is not the user's choice. */
const char *kPageTab = "redeploy/page";
void keep_page_tab(const Ui &u, State &s)
{
    const auto it = s.values.find(kPageTab);
    if (!ui::tutorial::running() && u.plugins != (it != s.values.end() && it->second == "plugins"))
        s.values[kPageTab] = u.plugins ? "plugins" : "mods";
}
constexpr int kGameRuns = -1000; // no exit code of the worker: the game runs, so nothing was started
void restore_game(Ui &u, State &s)
{
    if (u.restored)
        return;
    u.restored = true;
    for (const char *own : {"redeploy/game", "replug/game"}) // from before there was 1 choice for all of RUT
        if (auto it = s.values.find(own); it != s.values.end())
        {
            rsr::universal_keep_game_folder(it->second);
            s.values.erase(it);
        }
    if (auto it = s.values.find(kPageTab); it != s.values.end() && it->second == "plugins")
        u.plugins = true;
}
/* An update of the game gives it other scripts than its mods were put onto. Once for each game in a run of RUT, on every page,
   the worker looks for that and puts the mods onto the new ones. It also merges what installs with --merge-later left. A game
   that runs is asked again later. */
void renew(State &s)
{
    auto &u = view();
    if (u.capture)
        return;
    restore_game(u, s);
    if (ready(u.renewJob))
    {
        const Run r = u.renewJob.get();
        if (r.code == kGameRuns)
        {
            u.renewed.clear(); // asked again below; a game that was done before has nothing left to do
            return;
        }
        J d;
        load_profile(u);
        const auto error = result(r, d, "merge");
        s.log += std::exchange(u.lost, {});
        const V *changed = error.empty() ? member(d, "changed") : nullptr;
        if (!error.empty())
            u.notice = error;
        else if (changed && changed->IsBool() && changed->GetBool())
        {
            u.notice = txt("modsRenewed");
            if (const auto more = join(member(d, "warnings"), " "); !more.empty())
                u.notice += " " + more;
            if (u.started)
                u.scanAgain = true;
        }
        if (!error.empty() || (changed && changed->IsBool() && changed->GetBool()))
            s.log += "ReDeploy: " + u.notice + "\n";
    }
    const auto game = game_arg(u, s);
    if (game.empty() || u.renewed.contains(game) || busy(u) || u.scanJob.valid() || u.install.open || u.offer.step == Step::Placing ||
        ImGui::GetTime() < u.nextRenew) // mods that still come are merged with the others
        return;
    u.nextRenew = ImGui::GetTime() + 10;
    if (no_game_folder(game))
        return;
    u.renewed.insert(game);
    u.renewJob = rsr::map::map_async([python = s.python, root = fs::u8path(game), a = with_game(u, s, {"redeploy", "merge", "--when-older"})] {
        if (!game_runs(root))
            return run(python, a);
        Run r;
        r.code = kGameRuns;
        return r;
    });
}
/* Shows the game that is chosen now. What runs for the one before ends first. */
void follow_game(Ui &u, State &s)
{
    u.otherGame = !u.capture && u.started && !tutorial_folder().pending && game_arg(u, s) != replug::view().folder;
    if (!u.otherGame || busy(u) || u.scanJob.valid() || u.histJob.valid())
        return;
    u.otherGame = false;
    offer_leave(u); // made for the other game
    u.hasScan = u.hasHist = u.hasBundles = false;
    u.running = Running::Unknown;
    u.notice.clear();
    start_scan(u, s);
    if (u.install.open)
        start_plan(u, s);
}
void draw(State &s)
{
    auto &u = view();
    restore_game(u, s);
    if (!u.started)
    {
        u.started = true;
        start_scan(u, s);
    }
    poll(u, s);
    tutorial_hooks(u, s);
    follow_game(u, s);
    take_drops(u, s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ImGui::BeginChild("redeploy-page", {0, 0}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    keys(u, s);
    yard::header(u, s);
    const float statusH = px("statusHeight");
    ImGui::BeginChild("##redeploy-body", {0, std::max(1.f, ImGui::GetContentRegionAvail().y - statusH)}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
    yard::page(u, s);
    ImGui::EndChild();
    yard::status_bar(u, s);
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    keep_page_tab(u, s);
}
/* RePlug's old page opens this one on its Plugins tab. */
void show_plugins()
{
    auto &u = view();
    u.plugins = true;
    u.bundled = false;
}
bool loading()
{
    auto &u = view();
    return u.scanJob.valid() || u.bundlesJob.valid() || u.histJob.valid() || u.cmdJob.valid() || u.install.job.valid() ||
           u.offer.task || !u.leaving.empty() || !u.sweeps.empty() || u.scanAgain || replug::loading();
}
/* --ui-capture only: scans the game folder named by RUT_REDEPLOY_CAPTURE_GAME (else the configured one) through
   the real worker and marks the status bar as sample data. RUT_REDEPLOY_CAPTURE_VERIFY=1 hashes.
   RUT_REDEPLOY_CAPTURE_SOURCE names a mod folder whose install plan, and TF|2 offer, is shown.
   RUT_REDEPLOY_CAPTURE_BUNDLED=1 shows the mods that come with RUT; the id of 1 of them shows it being installed. */
void capture_sample(State &s)
{
    auto &u = view();
    u.capture = u.restored = u.started = true;
    std::array<wchar_t, 32768> input{};
    if (const auto n = GetEnvironmentVariableW(L"RUT_REDEPLOY_CAPTURE_GAME", input.data(), DWORD(input.size()));
        n && n < input.size())
        u.game = path_text(fs::path(input.data()), false);
    start_scan(u, s, GetEnvironmentVariableW(L"RUT_REDEPLOY_CAPTURE_VERIFY", input.data(), DWORD(input.size())) > 0);
    u.scanJob.wait();
    u.histJob.wait();
    for (auto *job : {&replug::view().listJob, &replug::view().historyJob})
        if (job->valid())
            job->wait();
    u.bundled = GetEnvironmentVariableW(L"RUT_REDEPLOY_CAPTURE_BUNDLED", input.data(), DWORD(input.size())) > 0;
    poll(u, s);
    if (u.bundlesJob.valid())
    {
        u.bundlesJob.wait();
        poll(u, s);
    }
    if (const V *mods = member(u.bundles, "mods"); u.bundled && mods && mods->IsArray())
    {
        GetEnvironmentVariableW(L"RUT_REDEPLOY_CAPTURE_BUNDLED", input.data(), DWORD(input.size()));
        for (const auto &mod : mods->GetArray())
            if (const auto id = text_of(member(mod, "id")); id == path_text(fs::path(input.data()), false))
            {
                u.bundling = id;
                u.cmdText = fmt(txt("bundledInstalling"), {{"mod", text_of(member(mod, "label"))}});
                u.bundleStart = std::chrono::steady_clock::now() - std::chrono::seconds(192);
                u.bundleOwner = std::make_shared<State>();
                u.bundleOwner->log = "bundled-progress 1 1 430 254\nConverting 70 models from Titanfall 2\n";
                u.cmdJob = rsr::map::Task<Run>(std::async(std::launch::deferred, [] { return Run{}; }), {});
            }
    }
    if (const auto n = GetEnvironmentVariableW(L"RUT_REDEPLOY_CAPTURE_SOURCE", input.data(), DWORD(input.size()));
        n && n < input.size())
    {
        queue_install(u, s, path_text(fs::path(input.data()), false));
        while (u.install.job.valid() || u.offer.task)
        {
            (u.install.job.valid() ? u.install.job : u.offer.task->job).wait();
            poll(u, s);
        }
    }
}
} // namespace redeploy

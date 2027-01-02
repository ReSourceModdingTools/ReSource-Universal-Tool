// Mod browser page, compiled as its own translation unit.
// Finds mods of the community, installs, updates and removes them through ReDeploy, and publishes the user's own. Everything
// that reads the web or the game folder runs in modules/ModBrowser/scripts/universal_mod_browser.py, in the background.
#define RUT_UNIVERSAL_TU_MODBROWSER
#include "foundation/archive_types.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/dialogs.hpp"
#include "app/universal_internal.hpp"
#include "app/universal_redirect.hpp"
#include "engine/ui_hint.hpp"
#include "engine/ui_thumbnails.hpp"
#include "foundation/ui_tutorial.hpp"
#include <deque>
#include <set>
#include <unordered_map>
#include <unordered_set>
namespace rsr
{
namespace universal_internal
{
namespace mod_browser
{
namespace
{
using skit::member;
using skit::num;
using skit::text_of;
using ui::Icon;

// ---------------------------------------------------------------- what the worker tells
struct Mod
{
    std::string package, name, team, version, description, picture, updated, created, find;
    std::vector<std::string> categories, sections, needs;
    double downloads = 0, likes = 0, bytes = 0;
    bool pinned = false;
};
struct Part // 1 mod folder of an installed package
{
    std::string folder, state;
};
struct Own
{
    std::string package, name, team, version, newest, picture, find; // package is empty for a mod that came as files
    std::vector<Part> parts;
    bool update = false;
    bool on() const
    {
        return std::ranges::any_of(parts, [](const Part &p) { return p.state != "disabled"; });
    }
    const std::string &key() const { return package.empty() ? parts.front().folder : package; }
};
struct Version
{
    std::string version, created;
    double downloads = 0, bytes = 0;
};
struct Changes
{
    bool ready = false;
    std::string text;
};

// ---------------------------------------------------------------- the worker, off the UI thread
struct Task
{
    std::shared_ptr<State> owner;
    rsr::map::Task<skit::Run> run;
    std::string rest;
    bool active() const { return run.valid(); }
    // The lines the worker wrote since the last call.
    std::vector<std::string> lines()
    {
        std::vector<std::string> out;
        if (!owner)
            return out;
        {
            std::scoped_lock lock(owner->mutex);
            rest += owner->log;
            owner->log.clear();
        }
        std::size_t start = 0;
        for (std::size_t end; (end = rest.find('\n', start)) != std::string::npos; start = end + 1)
            out.push_back(rest.substr(start, end - start));
        rest.erase(0, start);
        return out;
    }
};
Task start(const State &s, std::vector<std::string> args, std::string input = {})
{
    Task task;
    task.owner = std::make_shared<State>();
    task.run = rsr::map::map_async([owner = task.owner, python = s.python, args = std::move(args), input = std::move(input)] {
        skit::Run r;
        try
        {
            r.code = process(args, python, &r.out, owner.get(), {}, false, input.empty() ? nullptr : &input);
        }
        catch (const std::exception &e)
        {
            r.error = e.what();
        }
        return r;
    });
    return task;
}
// The answer: the last line that is a JSON object. What went wrong is in error, one sentence.
J answer_of(Task &task, State &s, std::string &error)
{
    const auto r = task.run.get();
    J j;
    std::size_t at = r.out.rfind("\n{");
    at = at == std::string::npos ? (r.out.starts_with('{') ? 0 : r.out.size()) : at + 1;
    error = r.error;
    if (!skit::parse_object(j, r.out.substr(at)))
    {
        j.SetObject();
        if (error.empty())
        {
            error = "The mod browser stopped before it was done. The log says why.";
            s.log += r.out;
        }
        return j;
    }
    if (const V *errors = member(j, "errors"); errors && errors->IsArray())
        for (const auto &e : errors->GetArray())
        {
            if (!error.empty())
                error += "\n";
            error += e.IsObject() ? text_of(member(e, "message")) : text_of(&e);
        }
    return j;
}
bool good(const J &j)
{
    const V *ok = member(j, "ok");
    return ok && ok->IsBool() && ok->GetBool();
}
std::vector<std::string> texts(const V *a)
{
    std::vector<std::string> out;
    if (a && a->IsArray())
        for (const auto &x : a->GetArray())
            out.push_back(text_of(&x));
    return out;
}
bool truth(const V *v)
{
    return v && v->IsBool() && v->GetBool();
}

// ---------------------------------------------------------------- state
enum Page
{
    Browse,
    Installed,
    Publish
};
struct Job
{
    std::vector<std::string> args;
    std::string key;   // the card the progress shows on: a package, a mod folder or a file; empty for every installed mod
    std::string title; // what the notice says when it is done
    bool changes = true;
};
struct Step
{
    std::string what, unit;
    double done = 0, total = 0;
};
struct Sorting
{
    const char *key, *label;
};
constexpr Sorting kBrowseSorts[] = {{"downloads", "Most downloaded"}, {"likes", "Most liked"}, {"updated", "Last updated"}, {"created", "Newest"}, {"name", "Name"}};
constexpr Sorting kOwnSorts[] = {{"name", "Name"}, {"team", "Team"}, {"update", "Updates first"}};
constexpr const char *kShow[] = {"All", "On", "Off", "Updates"};
struct Form
{
    std::string folder, picture, name, version, description, changes, team, token;
    double bytes = 0;
    std::set<std::string> categories; // slugs
    std::vector<std::string> needs;   // full names
};
struct Ui
{
    Page page = Browse;
    std::string open; // the mod whose page shows
    bool restored = false, wasOpen = false;

    Task list, own, pictures, versions, changes, categories, about, token, release;
    bool hasList = false, hasOwn = false, listAsked = false, wantOwn = false;
    std::string listError, ownError;
    std::vector<Mod> mods;
    std::unordered_map<std::string, std::size_t> index;
    std::string community;
    std::vector<std::pair<std::string, int>> sections, tags;
    int all = 0;
    std::vector<Own> installed;
    std::unordered_map<std::string, std::size_t> ownIndex;

    std::string find, ownFind, needFind;
    std::string section;
    std::set<std::string> chosen;
    int sort = 0, ownSort = 0, show = 0;
    bool compact = false, rows = false;
    std::vector<std::size_t> shown, ownShown;
    bool filter = true, ownFilter = true;

    std::unordered_map<std::string, std::string> loaded; // picture of a package on this PC, empty when there is none
    std::vector<std::string> wanted;                     // pictures on the screen that are not loaded

    std::unordered_map<std::string, std::vector<Version>> history;
    std::unordered_map<std::string, std::string> historyError;
    std::unordered_map<std::string, Changes> log; // by full name with version
    std::string versionsOf, changesOf, opened;

    std::deque<Job> queue;
    std::optional<Job> now;
    Task job;
    Step step;
    std::optional<Job> asked;
    J question;

    Form form;
    std::vector<std::pair<std::string, std::string>> slugs; // name and slug of every category
    bool slugsAsked = false, tokenAsked = false, tokenSaved = false;
};
Ui &view()
{
    static Ui u;
    return u;
}
std::string folded(std::string text)
{
    return lower(std::move(text));
}
const Mod *mod_of(const Ui &u, const std::string &package)
{
    const auto it = u.index.find(folded(package));
    return it == u.index.end() ? nullptr : &u.mods[it->second];
}
const Own *own_of(const Ui &u, const std::string &package)
{
    const auto it = u.ownIndex.find(folded(package));
    return it == u.ownIndex.end() ? nullptr : &u.installed[it->second];
}
// "Team-Name-1.2.3" without its version.
std::string package_of(const std::string &full)
{
    return full.substr(0, full.rfind('-'));
}
const char *kPublishKey = "mods/publish";
void restore(Ui &u, State &s)
{
    u.restored = true;
    const auto value = [&](const char *key) {
        const auto it = s.values.find(key);
        return it == s.values.end() ? std::string() : it->second;
    };
    u.compact = value("mods/small") == "1";
    u.rows = value("mods/rows") == "1";
    J j;
    if (!skit::parse_object(j, value(kPublishKey)))
        return;
    auto &f = u.form;
    for (auto [key, text] : {std::pair{"folder", &f.folder}, {"picture", &f.picture}, {"name", &f.name}, {"version", &f.version}, {"description", &f.description}, {"changes", &f.changes}, {"team", &f.team}})
        *text = text_of(member(j, key));
    f.bytes = num(member(j, "bytes"));
    f.needs = texts(member(j, "needs"));
    for (auto &slug : texts(member(j, "categories")))
        f.categories.insert(slug);
}
// What is typed on Publish is kept with the settings, so nothing is lost when RUT closes.
void keep_form(const Ui &u, State &s)
{
    const auto &f = u.form;
    rapidjson::StringBuffer out;
    rapidjson::Writer<rapidjson::StringBuffer> w(out);
    const auto text = [&](const char *key, const std::string &value) {
        w.Key(key);
        w.String(value.c_str(), rapidjson::SizeType(value.size()));
    };
    w.StartObject();
    text("folder", f.folder);
    text("picture", f.picture);
    text("name", f.name);
    text("version", f.version);
    text("description", f.description);
    text("changes", f.changes);
    text("team", f.team);
    w.Key("bytes");
    w.Double(f.bytes);
    w.Key("needs");
    w.StartArray();
    for (const auto &n : f.needs)
        w.String(n.c_str());
    w.EndArray();
    w.Key("categories");
    w.StartArray();
    for (const auto &c : f.categories)
        w.String(c.c_str());
    w.EndArray();
    w.EndObject();
    s.values[kPublishKey] = out.GetString();
}
void with_game(const State &s, std::vector<std::string> &args)
{
    if (const auto game = skit::game_root(s); !game.empty()) // the game at the click, also when another one is chosen meanwhile
        args.insert(args.end(), {"--game", game});
}
void push(Ui &u, State &s, Job job)
{
    if (job.changes)
        with_game(s, job.args);
    u.queue.push_back(std::move(job));
}

// ---------------------------------------------------------------- answers
void take_list(Ui &u, const J &j)
{
    u.mods.clear();
    u.index.clear();
    u.sections.clear();
    u.tags.clear();
    u.community = text_of(member(j, "community_name"));
    if (const V *counts = member(j, "counts"))
    {
        u.all = int(num(member(*counts, "all")));
        for (auto [key, to] : {std::pair{"sections", &u.sections}, {"categories", &u.tags}})
            if (const V *o = member(*counts, key); o && o->IsObject())
                for (auto entry = o->MemberBegin(); entry != o->MemberEnd(); ++entry)
                    to->push_back({entry->name.GetString(), int(num(&entry->value))});
    }
    if (const V *rows = member(j, "packages"); rows && rows->IsArray())
        for (const auto &r : rows->GetArray())
        {
            Mod m;
            for (auto [key, text] : {std::pair{"package", &m.package}, {"name", &m.name}, {"team", &m.team}, {"version", &m.version}, {"description", &m.description}, {"picture", &m.picture}, {"updated", &m.updated}, {"created", &m.created}, {"find", &m.find}})
                *text = text_of(member(r, key));
            m.categories = texts(member(r, "categories"));
            m.sections = texts(member(r, "sections"));
            m.needs = texts(member(r, "needs"));
            m.downloads = num(member(r, "downloads"));
            m.likes = num(member(r, "likes"));
            m.bytes = num(member(r, "bytes"));
            m.pinned = truth(member(r, "pinned"));
            if (!m.picture.empty())
                u.loaded[m.package] = m.picture;
            u.index[folded(m.package)] = u.mods.size();
            u.mods.push_back(std::move(m));
        }
    u.hasList = u.filter = true;
}
void take_own(Ui &u, const J &j)
{
    u.installed.clear();
    u.ownIndex.clear();
    for (const char *key : {"packages", "others"})
        if (const V *rows = member(j, key); rows && rows->IsArray())
            for (const auto &r : rows->GetArray())
            {
                Own o;
                for (auto [name, text] : {std::pair{"package", &o.package}, {"version", &o.version}, {"team", &o.team}, {"newest", &o.newest}, {"picture", &o.picture}})
                    *text = text_of(member(r, name));
                o.update = truth(member(r, "update"));
                if (const V *mods = member(r, "mods"); mods && mods->IsArray())
                    for (const auto &m : mods->GetArray())
                    {
                        o.parts.push_back({text_of(member(m, "folder")), text_of(member(m, "state"))});
                        if (o.name.empty())
                            o.name = text_of(member(m, "name"));
                    }
                if (o.parts.empty())
                    continue;
                if (!o.package.empty())
                {
                    const auto cut = o.package.find('-');
                    o.team = o.package.substr(0, cut);
                    if (const Mod *m = mod_of(u, o.package))
                        o.name = m->name;
                    else if (const V *card = member(r, "card"); card && card->IsObject())
                        o.name = text_of(member(*card, "name"));
                    u.ownIndex[folded(o.package)] = u.installed.size();
                }
                o.find = folded(o.name + " " + o.team);
                u.installed.push_back(std::move(o));
            }
    u.hasOwn = u.ownFilter = true;
}
void fail(const std::string &title, const std::string &error)
{
    ui::notify(ui::NotifyKind::Err, title.c_str(), error.c_str());
}
void finish_job(Ui &u, State &s)
{
    std::string error;
    const bool cancelled = u.job.owner->cancel;
    const J j = answer_of(u.job, s, error);
    Job job = std::move(*u.now);
    u.now.reset();
    u.step = {};
    if (job.changes)
        u.wantOwn = true;
    if (cancelled)
        return;
    if (const V *question = member(j, "question"); question && question->IsObject())
    {
        const auto option = text_of(member(*question, "option"));
        if (member(*question, "yes"))
        {
            // Mods that did not come from here use names this one replaces: ReDeploy's own question.
            std::vector<std::string> more;
            if (skit::ask_other_mods(s, *question, L"Mod browser", more))
            {
                job.args.insert(job.args.end(), more.begin(), more.end());
                u.queue.push_front(std::move(job));
            }
            else
                u.release = start(s, {"mods", "release"});
            return;
        }
        u.question.CopyFrom(*question, u.question.GetAllocator());
        u.asked = std::move(job);
        return;
    }
    if (!good(j))
    {
        std::string names; // a part that failed stops only what needs it
        if (const V *rows = member(j, "installed"); rows && rows->IsArray())
            for (const auto &row : rows->GetArray())
                names += (names.empty() ? "" : ", ") + text_of(member(row, "package"));
        fail(job.title + (names.empty() ? " did not work" : " is not complete"), names.empty() ? error : error + "\nInstalled: " + names);
        return;
    }
    if (job.args[1] == "publish")
    {
        ui::notify(ui::NotifyKind::Ok, "Published", u.form.name.c_str());
        u.form.changes.clear();
        keep_form(u, s);
        u.listAsked = false;
    }
    else if (job.args[1] == "build")
        ui::notify(ui::NotifyKind::Ok, "Archive saved", text_of(member(j, "archive")).c_str());
    else if (job.args[1] == "install" || job.args[1] == "update")
        ui::notify(ui::NotifyKind::Ok, job.args[1] == "install" ? "Installed" : "Updated", job.title.c_str());
}
void poll(Ui &u, State &s)
{
    std::string error;
    if (!u.listAsked)
    {
        u.listAsked = true;
        u.listError.clear();
        u.list = start(s, {"mods", "list", "--sort", "downloads"});
    }
    if (skit::ready(u.list.run))
    {
        const J j = answer_of(u.list, s, error);
        if (good(j))
        {
            take_list(u, j);
            u.wantOwn = true;
        }
        else
            u.listError = error;
    }
    if (u.wantOwn && !u.own.active() && !u.list.active())
    {
        u.wantOwn = false;
        std::vector<std::string> args{"mods", "installed", "--offline"}; // the list was just loaded
        with_game(s, args);
        u.own = start(s, std::move(args));
    }
    if (skit::ready(u.own.run))
    {
        const J j = answer_of(u.own, s, error);
        u.ownError = good(j) ? "" : error;
        if (good(j))
            take_own(u, j);
        u.hasOwn = true;
    }
    // Pictures: 1 worker at a time takes the ones on the screen, and each shows as soon as it is there.
    for (const auto &line : u.pictures.lines())
        if (J j; line.starts_with("mods-picture ") && skit::parse_object(j, line.substr(line.find(' ') + 1)))
            u.loaded[text_of(member(j, "package"))] = text_of(member(j, "picture"));
    if (skit::ready(u.pictures.run))
    {
        const J j = answer_of(u.pictures, s, error);
        if (!good(j))
            for (const auto &p : u.pictures.owner->values) // the ones it was asked for
                u.loaded.try_emplace(p.first);
    }
    if (!u.pictures.active() && !u.wanted.empty())
    {
        std::vector<std::string> args{"mods", "pictures"};
        args.insert(args.end(), u.wanted.begin(), u.wanted.end());
        u.pictures = start(s, std::move(args));
        for (const auto &p : u.wanted)
            u.pictures.owner->values[p];
    }
    u.wanted.clear();
    if (skit::ready(u.versions.run))
    {
        const J j = answer_of(u.versions, s, error);
        if (good(j))
        {
            auto &out = u.history[u.versionsOf];
            if (const V *rows = member(j, "versions"); rows && rows->IsArray())
                for (const auto &r : rows->GetArray())
                    out.push_back({text_of(member(r, "version")), text_of(member(r, "created")), num(member(r, "downloads")), num(member(r, "bytes"))});
        }
        else
            u.historyError[u.versionsOf] = error;
    }
    if (skit::ready(u.changes.run))
    {
        const J j = answer_of(u.changes, s, error);
        const auto text = text_of(member(j, "changes"));
        u.log[u.changesOf] = {true, !good(j) ? error : text.empty() ? "This version has no changelog." : text};
    }
    if (u.page == Publish && !u.slugsAsked)
    {
        u.slugsAsked = true;
        u.categories = start(s, {"mods", "categories"});
    }
    if (skit::ready(u.categories.run))
    {
        const J j = answer_of(u.categories, s, error);
        if (const V *rows = member(j, "categories"); rows && rows->IsArray())
            for (const auto &r : rows->GetArray())
                u.slugs.push_back({text_of(member(r, "name")), text_of(member(r, "slug"))});
        if (!good(j))
            fail("The categories did not load", error);
    }
    if (u.page == Publish && !u.tokenAsked)
    {
        u.tokenAsked = true;
        u.token = start(s, {"mods", "token", "state"});
    }
    if (skit::ready(u.token.run))
    {
        const J j = answer_of(u.token, s, error);
        if (good(j))
            u.tokenSaved = truth(member(j, "saved"));
        else
            fail("The token was not saved", error);
    }
    if (skit::ready(u.about.run))
    {
        const J j = answer_of(u.about, s, error);
        auto &f = u.form;
        if (good(j))
        {
            for (auto [key, text] : {std::pair{"mod", &f.folder}, {"name", &f.name}, {"version", &f.version}, {"description", &f.description}})
                *text = text_of(member(j, key));
            if (const auto icon = text_of(member(j, "icon")); !icon.empty())
                f.picture = icon;
            f.bytes = num(member(j, "bytes"));
            keep_form(u, s);
        }
        else
            fail("That folder cannot be published", error);
    }
    if (skit::ready(u.release.run))
        answer_of(u.release, s, error);
    for (const auto &line : u.job.lines())
        if (J j; line.starts_with("mods-step ") && skit::parse_object(j, line.substr(line.find(' ') + 1)))
            u.step = {text_of(member(j, "what")), text_of(member(j, "unit")), num(member(j, "done")), num(member(j, "total"))};
    if (skit::ready(u.job.run))
        finish_job(u, s);
    if (!u.job.active() && !u.asked && !u.queue.empty())
    {
        u.now = std::move(u.queue.front());
        u.queue.pop_front();
        u.job = start(s, u.now->args);
    }
}

// ---------------------------------------------------------------- look: the approved modbrowser.html
void colours(ui::Tokens &t, bool light)
{
    t.accent = light ? IM_COL32(47, 111, 224, 255) : IM_COL32(91, 157, 255, 255);
    t.on_accent = light ? IM_COL32_WHITE : IM_COL32(6, 20, 44, 255);
    if (light)
        return;
    t.bg = IM_COL32(22, 24, 28, 255);
    t.panel = IM_COL32(30, 32, 37, 255);
    t.raised = IM_COL32(34, 37, 43, 255);
    t.hover = IM_COL32(51, 55, 62, 255); // the box of every button that is not selected
    t.text = IM_COL32(226, 228, 232, 255);
    t.dim = IM_COL32(161, 168, 180, 255);
    t.faint = IM_COL32(125, 133, 145, 255);
}
// Text boxes stand on the raised colour here, because the page itself is the darkest one.
void field_colours(ui::Tokens &t, bool light)
{
    colours(t, light);
    t.bg = t.raised;
}
// The track of a switch that is off has the box of a button, or it would vanish on this page.
void off_colours(ui::Tokens &t, bool light)
{
    colours(t, light);
    t.bg = t.hover;
}
float px(float value)
{
    return value * ui::met().scale;
}
ImDrawList *paint()
{
    return ImGui::GetWindowDrawList();
}
float text_width(const char *text, bool semibold = false)
{
    if (semibold)
        ui::push_font_semibold();
    const float w = ImGui::CalcTextSize(text, nullptr, true).x;
    if (semibold)
        ui::pop_font();
    return w;
}
std::string grouped(double value)
{
    auto text = std::to_string((long long)value);
    for (int at = int(text.size()) - 3; at > 0; at -= 3)
        text.insert(std::size_t(at), ",");
    return text;
}
std::string count_text(double value)
{
    char b[32];
    for (auto [unit, letter] : {std::pair{1e6, "M"}, {1e3, "K"}})
        if (value >= unit)
        {
            std::snprintf(b, sizeof b, "%.1f%s", std::floor(value / unit * 10) / 10, letter);
            return b;
        }
    return std::to_string((long long)value);
}
std::string size_text(double bytes)
{
    char b[32];
    for (auto [unit, name] : {std::pair{1e9, "GB"}, {1e6, "MB"}, {1e3, "KB"}})
        if (bytes >= unit)
        {
            std::snprintf(b, sizeof b, bytes / unit < 10 ? "%.1f %s" : "%.0f %s", bytes / unit, name);
            return b;
        }
    return std::to_string((long long)bytes) + " bytes";
}
std::string age_text(const std::string &iso)
{
    int y = 0, mo = 0, d = 0, h = 0, mi = 0;
    if (std::sscanf(iso.c_str(), "%d-%d-%dT%d:%d", &y, &mo, &d, &h, &mi) < 3)
        return iso;
    using namespace std::chrono;
    const auto then = sys_days(year(y) / mo / d) + hours(h) + minutes(mi);
    const double days = double(duration_cast<minutes>(system_clock::now() - then).count()) / (24 * 60);
    for (auto [length, name] : {std::pair{365.25, "year"}, {30.44, "month"}, {7., "week"}, {1., "day"}, {1. / 24, "hour"}})
        if (days >= length)
        {
            const int n = int(days / length);
            return std::to_string(n) + " " + name + (n == 1 ? " ago" : "s ago");
        }
    return "just now";
}
void words(ImVec2 at, float right, ImU32 color, const std::string &text, bool semibold = false)
{
    if (semibold)
        ui::push_font_semibold();
    ui::text_fit(paint(), at, right, color, text.c_str());
    if (semibold)
        ui::pop_font();
}
void small_words(ImVec2 at, float right, ImU32 color, const std::string &text)
{
    ui::push_font_small();
    ui::text_fit(paint(), at, right, color, text.c_str());
    ui::pop_font();
}
void heading(const char *text)
{
    ui::push_font_semibold();
    ImGui::TextUnformatted(text);
    ui::pop_font();
}
bool button(const char *label, bool main, ImVec2 size, bool enabled = true, Icon icon = Icon::None)
{
    return main ? ui::primary_button(label, icon, size, enabled) : ui::secondary_button(label, icon, size, enabled);
}
float button_width(const char *label)
{
    return text_width(label, true) + px(32);
}
bool square(const char *id, Icon icon, const char *tip, bool on, float side)
{
    const bool pressed = button(id, on, {side, side}, true, icon);
    ui::item_tooltip(tip);
    return pressed;
}
// 1 row of a list of choices: a square check, the name, how many there are. A chosen row is a band in the accent.
bool option(const char *id, const std::string &name, int count, bool on, float width)
{
    const auto &t = ui::tok();
    const float h = px(34), box = px(18), pad = px(10);
    const auto p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, {width, h});
    const bool hovered = ImGui::IsItemHovered();
    auto *d = paint();
    if (on || hovered)
        d->AddRectFilled(p, {p.x + width, p.y + h}, on ? t.accent : t.panel, px(4));
    const ImVec2 a{p.x + pad, p.y + (h - box) / 2}, b{a.x + box, a.y + box};
    if (on)
    {
        d->AddRectFilled(a, b, t.on_accent, px(3));
        ui::draw_icon(d, Icon::Check, {(a.x + b.x) / 2, (a.y + b.y) / 2}, px(14), t.accent);
    }
    else
        d->AddRect(a, b, t.faint, px(3), 0, px(1.5f));
    float right = p.x + width - pad;
    if (count >= 0)
    {
        const auto text = std::to_string(count);
        ui::push_font_small();
        const auto size = ImGui::CalcTextSize(text.c_str());
        right -= size.x;
        d->AddText({right, p.y + (h - size.y) / 2}, on ? t.on_accent : t.faint, text.c_str());
        ui::pop_font();
        right -= px(8);
    }
    words({b.x + pad, p.y + (h - ImGui::GetTextLineHeight()) / 2}, right, on ? t.on_accent : t.text, name, on);
    return pressed;
}
// A button that opens a list: its text on the left, an arrow on the right.
bool drop_button(const char *id, const std::string &text, ImVec2 size)
{
    const auto p = ImGui::GetCursorScreenPos();
    const bool pressed = ui::secondary_button(id, Icon::None, size);
    words({p.x + px(14), p.y + (size.y - ImGui::GetTextLineHeight()) / 2}, p.x + size.x - px(38), ui::tok().text, text);
    ui::draw_icon(paint(), Icon::ChevronDown, {p.x + size.x - px(22), p.y + size.y / 2}, px(18), ui::tok().text);
    return pressed;
}
template <std::size_t N> bool sort_button(const char *id, const Sorting (&sorts)[N], int &value)
{
    float width = 0;
    for (const auto &e : sorts)
        width = std::max(width, text_width(e.label, true) + px(56));
    const std::string popup = std::string(id) + "-list";
    if (drop_button(id, sorts[value].label, {width, px(40)}))
        ImGui::OpenPopup(popup.c_str());
    ImGui::SetNextWindowPos({ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + px(4)});
    bool changed = false;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(4), px(4)});
    if (ImGui::BeginPopup(popup.c_str()))
    {
        for (int i = 0; i < int(N); ++i)
            if (option(sorts[i].label, sorts[i].label, -1, value == i, width))
            {
                value = i;
                changed = true;
                ImGui::CloseCurrentPopup();
            }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    return changed;
}
bool find_field(const char *id, std::string &text, const char *hint, float width)
{
    ui::TokensScope field(field_colours);
    char buffer[256];
    buffer[text.copy(buffer, sizeof buffer - 1)] = 0;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {ImGui::GetStyle().FramePadding.x, (px(40) - ImGui::GetFontSize()) / 2});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    const bool changed = ui::search_field(id, buffer, int(sizeof buffer), hint, nullptr, width);
    ImGui::PopStyleVar(2);
    if (changed)
        text = buffer;
    return changed;
}
// The picture of a package. One that is not on this PC yet is asked for, only while its card is on the screen.
void picture(Ui &u, const std::string &file, const std::string &package, ImVec2 a, float side, float alpha = 1)
{
    const ImVec2 b{a.x + side, a.y + side};
    if (!ImGui::IsRectVisible(a, b))
        return;
    auto *d = paint();
    d->AddRectFilled(a, b, ui::with_alpha(ui::tok().raised, alpha), px(4));
    fs::path path = file.empty() ? fs::path() : fs::u8path(file);
    if (file.empty() && !package.empty())
    {
        const auto it = u.loaded.find(package);
        if (it == u.loaded.end())
            u.wanted.push_back(package);
        else if (!it->second.empty())
            path = fs::u8path(it->second);
        else
            ui::draw_icon(d, Icon::Image, {(a.x + b.x) / 2, (a.y + b.y) / 2}, side / 5, ui::with_alpha(ui::tok().faint, alpha));
    }
    if (path.empty())
        return;
    const auto thumb = ui::thumbnail(ui::thumb_key_file(path), [&] {
        ui::ThumbSource source;
        source.file = path;
        return source;
    }, ui::ThumbSize::Large);
    if (thumb.ready)
        d->AddImageRounded(thumb.texture, a, b, {0, 0}, {1, 1}, IM_COL32(255, 255, 255, int(alpha * 255)), px(4));
}
// What happens to this card now: false when nothing does.
bool step_of(const Ui &u, const std::string &key, std::string &text, float &share, bool &stops)
{
    share = 0;
    if (u.now && u.now->key == key)
    {
        const auto &st = u.step;
        stops = st.what.empty() || st.what == "Downloading" || st.what == "Uploading";
        text = st.what.empty() ? "Starting" : st.what;
        if (st.total > 0)
        {
            share = float(st.done / st.total);
            text += " " + grouped(st.done) + " of " + grouped(st.total) + (st.unit == "MB" ? " MB" : "");
        }
        else if (st.unit == "MB")
            text += " " + grouped(st.done) + " MB";
        else
            share = st.what.empty() ? 0.f : 1.f;
        return true;
    }
    if (std::ranges::any_of(u.queue, [&](const Job &j) { return j.key == key; }))
    {
        text = "Waiting";
        stops = true;
        return true;
    }
    return false;
}
// The progress in the place of the button that started it. While it can still be stopped, a click stops it.
bool progress(Ui &u, const std::string &key, ImVec2 size)
{
    std::string text;
    float share = 0;
    bool stops = false;
    if (!step_of(u, key, text, share, stops))
        return false;
    const auto &t = ui::tok();
    const auto p = ImGui::GetCursorScreenPos();
    ImGui::PushID("progress");
    ImGui::BeginDisabled(!stops);
    const bool pressed = ImGui::InvisibleButton("##stop", size);
    ImGui::EndDisabled();
    ImGui::PopID();
    if (stops && ImGui::IsItemHovered())
        text = "Cancel";
    auto *d = paint();
    const ImVec2 b{p.x + size.x, p.y + size.y};
    d->AddRectFilled(p, b, t.hover, px(4));
    if (share > 0)
    {
        d->PushClipRect(p, {p.x + size.x * std::min(share, 1.f), b.y}, true);
        d->AddRectFilled(p, b, IM_COL32(47, 98, 176, 255), px(4));
        d->PopClipRect();
    }
    const auto w = text_width(text.c_str());
    ui::text_fit(d, {p.x + std::max(px(8), (size.x - w) / 2), p.y + (size.y - ImGui::GetTextLineHeight()) / 2}, b.x - px(8), IM_COL32_WHITE, text.c_str());
    if (pressed && stops)
    {
        if (u.now && u.now->key == key)
        {
            u.job.owner->cancel = true;
            if (const HANDLE job = u.job.owner->job)
                TerminateJobObject(job, ui::job_log::kCancelled);
        }
        else
            std::erase_if(u.queue, [&](const Job &j) { return j.key == key; });
    }
    return true;
}

// ---------------------------------------------------------------- actions
void install(Ui &u, State &s, const std::string &package, const std::string &version, const std::string &title)
{
    push(u, s, {{"mods", "install", version.empty() ? package : package + "-" + version, "--ask-plugins"}, package, title});
}
void update(Ui &u, State &s, const Own &o)
{
    push(u, s, {{"mods", "update", o.package, "--ask-plugins"}, o.package, o.name});
}
void remove(Ui &u, State &s, const Own &o)
{
    if (!o.package.empty())
        push(u, s, {{"mods", "remove", o.package}, o.key(), "Removing " + o.name});
    else
        push(u, s, {{"redeploy", "uninstall", "--mod", o.parts.front().folder}, o.key(), "Removing " + o.name});
}
void turn(Ui &u, State &s, Own &o, bool on)
{
    for (auto &p : o.parts)
    {
        push(u, s, {{"redeploy", on ? "enable" : "disable", "--mod", p.folder}, "", "Turning " + o.name + (on ? " on" : " off")});
        p.state = on ? "enabled" : "disabled";
    }
    u.ownFilter = true;
}
void install_files(Ui &u, State &s, const std::vector<std::string> &files)
{
    for (const auto &f : files)
        push(u, s, {{"mods", "install", f, "--ask-plugins"}, f, path_text(fs::u8path(f).filename(), false)});
    if (!files.empty())
    {
        u.page = Installed;
        u.open.clear();
    }
}
void open_mod(Ui &u, const std::string &package)
{
    u.open = package;
    u.opened.clear();
}

// ---------------------------------------------------------------- cards
struct Grid
{
    int columns;
    float card, gap;
};
Grid grid_of(float width, bool compact)
{
    const float gap = px(20), least = px(compact ? 170.f : 280.f);
    const int columns = std::max(1, int((width + gap) / (least + gap)));
    return {columns, (width - gap * float(columns - 1)) / float(columns), gap};
}
// Every row of a grid, only the ones on the screen are drawn. draw(index, corner, width).
template <class Draw> void grid(std::size_t count, const Grid &g, float height, Draw draw)
{
    ImGuiListClipper clip;
    const float gap = px(28);
    clip.Begin(int((count + std::size_t(g.columns) - 1) / std::size_t(g.columns)), height + gap);
    while (clip.Step())
        for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row)
        {
            const auto p = ImGui::GetCursorScreenPos();
            for (int c = 0; c < g.columns; ++c)
                if (const auto i = std::size_t(row) * std::size_t(g.columns) + std::size_t(c); i < count)
                    draw(i, ImVec2(p.x + float(c) * (g.card + g.gap), p.y));
            ImGui::SetCursorScreenPos(p);
            ImGui::Dummy({1, height + gap});
        }
}
// The picture, the name and the team, which open the page of the mod. Returns where the next line starts.
float card_top(Ui &u, const std::string &file, const std::string &package, const std::string &name, const std::string &team, ImVec2 p, float w, float alpha, bool opens)
{
    const float body = ImGui::GetTextLineHeight(), compact = ui::met().type_small;
    const float height = w + px(10) + px(26) + px(22);
    ImGui::SetCursorScreenPos(p);
    if (opens)
    {
        if (ImGui::InvisibleButton("##open", {w, height}))
            open_mod(u, package);
        if (ImGui::IsItemHovered())
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    picture(u, file, package, p, w, alpha);
    float y = p.y + w + px(10);
    words({p.x, y + (px(26) - body) / 2}, p.x + w, ui::with_alpha(ui::tok().text, std::max(alpha, .6f)), name, true);
    y += px(26);
    if (!team.empty())
        small_words({p.x, y + (px(22) - compact) / 2}, p.x + w, ui::tok().dim, "by " + team);
    return y + px(22);
}
float amount(ImVec2 p, Icon icon, const std::string &text, float size)
{
    const auto &t = ui::tok();
    ui::draw_icon(paint(), icon, {p.x + size / 2, p.y}, size, t.dim);
    const float x = p.x + size + px(5);
    paint()->AddText({x, p.y - ImGui::GetTextLineHeight() / 2}, t.dim, text.c_str());
    return x + ImGui::CalcTextSize(text.c_str()).x;
}
float browse_height(float w, bool compact)
{
    return w + px(10 + 26 + 22) + (compact ? px(6) : px(4 + 44 + 8)) + px(36);
}
void mod_card(Ui &u, State &s, const Mod &m, ImVec2 p, float w, bool compact, bool sample = false, float alpha = 1)
{
    const auto &t = ui::tok();
    float y = card_top(u, sample ? u.form.picture : std::string(), sample ? std::string() : m.package, m.name, m.team, p, w, alpha, !sample && alpha == 1);
    if (!compact)
    {
        ui::push_font_small();
        ui::text_fit_lines(paint(), {p.x, y + px(4)}, w, 2, ui::with_alpha(t.text, alpha * .85f), m.description.c_str());
        ui::pop_font();
        y += px(56);
    }
    else
        y += px(6);
    ImGui::SetCursorScreenPos({p.x, y});
    if (!sample && alpha == 1 && progress(u, m.package, {w, px(36)}))
        return;
    const float middle = y + px(18);
    ui::push_font_small();
    float x = amount({p.x, middle}, Icon::Download, count_text(m.downloads), px(16));
    const Own *own = sample ? nullptr : own_of(u, m.package);
    const float state = own && !own->update ? ImGui::CalcTextSize("Installed").x : button_width(own ? "Update" : "Install");
    // The likes go first when a narrow card has no room for them beside its button.
    if (const auto likes = count_text(m.likes); !compact && x + px(14 + 16 + 8 + 10) + ImGui::CalcTextSize(likes.c_str()).x + state <= p.x + w)
        amount({x + px(14), middle}, Icon::Heart, likes, px(16));
    ui::pop_font();
    if (own && !own->update)
    {
        if (compact)
            ui::draw_icon(paint(), Icon::Check, {p.x + w - px(10), middle}, px(18), t.dim);
        else
        {
            ui::push_font_small();
            const float tw = ImGui::CalcTextSize("Installed").x;
            paint()->AddText({p.x + w - tw, middle - ImGui::GetTextLineHeight() / 2}, t.dim, "Installed");
            ui::pop_font();
        }
        return;
    }
    const char *label = own ? "Update" : "Install";
    const float bw = text_width(label, true) + px(28);
    ImGui::SetCursorScreenPos({p.x + w - bw, y});
    if (button(label, own != nullptr, {bw, px(36)}, alpha == 1))
    {
        if (sample)
            return;
        if (own)
            update(u, s, *own);
        else
            install(u, s, m.package, "", m.name);
    }
}
void on_off(Ui &u, State &s, Own &o, ImVec2 p, float height)
{
    bool on = o.on();
    const auto &m = ui::met();
    ImGui::SetCursorScreenPos({p.x, p.y + (height - m.control_h) / 2});
    {
        ui::TokensScope track(on ? colours : off_colours);
        if (ui::toggle_switch("##on", &on))
            turn(u, s, o, on);
    }
    ui::push_font_small();
    paint()->AddText({p.x + ui::toggle_switch_width() + px(8), p.y + (height - ImGui::GetTextLineHeight()) / 2}, ui::tok().dim, on ? "On" : "Off");
    ui::pop_font();
}
std::string version_text(const Own &o)
{
    return o.version.empty() ? "" : "Version " + o.version + (o.update ? ", " + o.newest + " is out" : "");
}
float own_height(float w)
{
    return w + px(10 + 26 + 22 + 22 + 8 + 36);
}
void own_card(Ui &u, State &s, Own &o, ImVec2 p, float w)
{
    float y = card_top(u, o.picture, o.package, o.name, o.team, p, w, o.on() ? 1.f : .35f, mod_of(u, o.package) != nullptr);
    small_words({p.x, y + (px(22) - ui::met().type_small) / 2}, p.x + w, ui::tok().dim, version_text(o));
    y += px(30);
    ImGui::SetCursorScreenPos({p.x, y});
    if (progress(u, o.key(), {w, px(36)}))
        return;
    on_off(u, s, o, {p.x, y}, px(36));
    float x = p.x + w - px(36);
    ImGui::SetCursorScreenPos({x, y});
    if (square("##remove", Icon::Trash, "Remove", false, px(36)))
        remove(u, s, o);
    if (o.update)
    {
        const float bw = text_width("Update", true) + px(28);
        ImGui::SetCursorScreenPos({x - px(8) - bw, y});
        if (button("Update", true, {bw, px(36)}))
            update(u, s, o);
    }
}
void own_row(Ui &u, State &s, Own &o, ImVec2 p, float w)
{
    const auto &t = ui::tok();
    const float h = px(88), side = px(68), body = ImGui::GetTextLineHeight();
    paint()->AddLine(p, {p.x + w, p.y}, ui::with_alpha(t.hover, .7f), std::max(1.f, px(1)));
    float right = p.x + w;
    const float bw = button_width("Remove"), mid = p.y + (h - px(40)) / 2;
    const bool opens = mod_of(u, o.package) != nullptr;
    ImGui::SetCursorScreenPos({right - px(320), mid});
    if (!progress(u, o.key(), {px(320), px(40)}))
    {
        ImGui::SetCursorScreenPos({right - bw, mid});
        if (button("Remove", false, {bw, px(40)}))
            remove(u, s, o);
        right -= bw + px(20) + px(90);
        on_off(u, s, o, {right, p.y}, h);
        if (o.update)
        {
            const auto label = "Update to " + o.newest;
            const float uw = button_width(label.c_str());
            ImGui::SetCursorScreenPos({right - px(20) - uw, mid});
            if (button(label.c_str(), true, {uw, px(40)}))
                update(u, s, o);
        }
        right -= px(20 + 190);
    }
    else
        right -= px(320);
    right -= px(170);
    words({right, p.y + (h - body) / 2}, right + px(150), t.dim, o.version.empty() ? "" : "Version " + o.version);
    const float x = p.x + side + px(20);
    if (opens)
    {
        ImGui::SetCursorScreenPos({p.x, p.y + px(1)});
        if (ImGui::InvisibleButton("##open", {std::max(1.f, right - px(20) - p.x), h - px(2)}))
            open_mod(u, o.package);
        if (ImGui::IsItemHovered())
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    picture(u, o.picture, o.package, {p.x, p.y + (h - side) / 2}, side, o.on() ? 1.f : .35f);
    words({x, p.y + h / 2 - px(24)}, right - px(20), t.text, o.name, true);
    if (!o.team.empty())
        small_words({x, p.y + h / 2 + px(3)}, right - px(20), t.dim, "by " + o.team);
}

// ---------------------------------------------------------------- pages
// A sentence in the middle of the page, with a button under it.
bool message(const char *id, const std::string &text, const char *label)
{
    const auto p = ImGui::GetCursorScreenPos();
    const auto room = ImGui::GetContentRegionAvail();
    const float width = std::min(room.x, px(720));
    float y = p.y + room.y / 4;
    for (const auto &[a, b] : ui::wrap_lines(text.c_str(), width))
    {
        const float w = ImGui::CalcTextSize(a, b).x;
        paint()->AddText({p.x + (room.x - w) / 2, y}, ui::tok().text, a, b);
        y += ImGui::GetTextLineHeight() * 1.35f;
    }
    if (!label)
        return false;
    const float w = button_width(label);
    ImGui::SetCursorScreenPos({p.x + (room.x - w) / 2, y + px(14)});
    ImGui::PushID(id);
    const bool pressed = button(label, false, {w, px(40)});
    ImGui::PopID();
    return pressed;
}
void refilter(Ui &u)
{
    u.filter = false;
    u.shown.clear();
    std::vector<std::string> words_;
    std::istringstream in(folded(u.find));
    for (std::string w; in >> w;)
        words_.push_back(w);
    for (std::size_t i = 0; i < u.mods.size(); ++i)
    {
        const auto &m = u.mods[i];
        if ((u.section.empty() || std::ranges::find(m.sections, u.section) != m.sections.end()) &&
            (u.chosen.empty() || std::ranges::any_of(m.categories, [&](const auto &c) { return u.chosen.contains(c); })) &&
            std::ranges::all_of(words_, [&](const auto &w) { return m.find.find(w) != std::string::npos; }))
            u.shown.push_back(i);
    }
    const std::string_view by = kBrowseSorts[u.sort].key;
    std::ranges::stable_sort(u.shown, [&](std::size_t x, std::size_t y) {
        const auto &a = u.mods[x], &b = u.mods[y];
        if (a.pinned != b.pinned)
            return a.pinned;
        return by == "downloads" ? a.downloads > b.downloads : by == "likes" ? a.likes > b.likes : by == "updated" ? a.updated > b.updated : by == "created" ? a.created > b.created : folded(a.name) < folded(b.name);
    });
}
void side_heading(const char *text)
{
    heading(text);
    ImGui::Dummy({0, px(8)});
}
void view_buttons(State &s, bool &second, Icon icon, const char *tip, const char *key)
{
    ImGui::SameLine(0, px(10));
    if (square("##large", Icon::Grid, "Large pictures", !second, px(40)))
        s.values[key] = (second = false) ? "1" : "0";
    ImGui::SameLine(0, px(10));
    if (square("##second", icon, tip, second, px(40)))
        s.values[key] = (second = true) ? "1" : "0";
}
void browse_page(Ui &u, State &s)
{
    const float side = px(252);
    ImGui::BeginChild("##mods-side", {side, 0});
    side_heading("Sections");
    if (option("##all", "All", u.all, u.section.empty(), side - px(14)))
    {
        u.section.clear();
        u.filter = true;
    }
    for (const auto &[name, count] : u.sections)
        if (option(("section " + name).c_str(), name, count, u.section == name, side - px(14)))
        {
            u.section = u.section == name ? "" : name;
            u.filter = true;
        }
    ImGui::Dummy({0, px(24)});
    side_heading("Categories");
    for (const auto &[name, count] : u.tags)
        if (const bool on = u.chosen.contains(name); option(("category " + name).c_str(), name, count, on, side - px(14)))
        {
            if (on)
                u.chosen.erase(name);
            else
                u.chosen.insert(name);
            u.filter = true;
        }
    ImGui::EndChild();
    ImGui::SameLine(0, px(26));
    ImGui::BeginChild("##mods-body", {0, 0}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    float sort_w = 0;
    for (const auto &e : kBrowseSorts)
        sort_w = std::max(sort_w, text_width(e.label, true) + px(56));
    if (find_field("##mods-search", u.find, "Search mods", std::max(px(120), ImGui::GetContentRegionAvail().x - sort_w - px(110))))
        u.filter = true;
    RSR_TUT_TARGET("mods.search");
    ImGui::SameLine(0, px(10));
    if (sort_button("##mods-sort", kBrowseSorts, u.sort))
        u.filter = true;
    view_buttons(s, u.compact, Icon::SmallGrid, "Small pictures", "mods/small");
    if (u.filter)
        refilter(u);
    const auto p = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, line = (px(48) - ImGui::GetTextLineHeight()) / 2;
    const auto count = u.shown.empty() ? "No mods" : grouped(double(u.shown.size())) + (u.shown.size() == 1 ? " mod" : " mods");
    const float cw = text_width(count.c_str());
    if (u.hasList)
    {
        words({p.x, p.y + line}, p.x + width - cw - px(20), ui::tok().text, u.community, true);
        paint()->AddText({p.x + width - cw, p.y + line}, ui::tok().dim, count.c_str());
    }
    ImGui::Dummy({0, px(48)});
    ImGui::BeginChild("##mods-grid", {0, 0});
    RSR_TUT_TARGET_WINDOW("mods.grid");
    if (!u.listError.empty())
    {
        if (message("again", u.listError, "Try again"))
            u.listAsked = false;
    }
    else if (!u.hasList)
        message("", "Loading the mods", nullptr);
    else if (u.mods.empty())
        message("", "Nobody has published a mod here yet.", nullptr);
    else if (u.shown.empty())
    {
        std::string where;
        for (const auto &c : u.chosen)
            where += (where.empty() ? " in " : " or ") + c;
        if (message("clear", "No mod" + where + (u.find.empty() ? " here." : " matches \"" + u.find + "\"."), "Clear search"))
        {
            u.find.clear();
            u.chosen.clear();
            u.section.clear();
            u.filter = true;
        }
    }
    else
    {
        const auto g = grid_of(ImGui::GetContentRegionAvail().x, u.compact);
        grid(u.shown.size(), g, browse_height(g.card, u.compact), [&](std::size_t i, ImVec2 at) {
            const auto &m = u.mods[u.shown[i]];
            ImGui::PushID(m.package.c_str());
            mod_card(u, s, m, at, g.card, u.compact);
            ImGui::PopID();
        });
    }
    ImGui::EndChild();
    ImGui::EndChild();
}
bool fits_show(const Own &o, int show)
{
    return show == 0 || (show == 1 && o.on()) || (show == 2 && !o.on()) || (show == 3 && o.update);
}
void own_page(Ui &u, State &s)
{
    const float side = px(252);
    ImGui::BeginChild("##own-side", {side, 0});
    side_heading("Show");
    for (int i = 0; i < int(std::size(kShow)); ++i)
        if (option(kShow[i], kShow[i], int(std::ranges::count_if(u.installed, [&](const Own &o) { return fits_show(o, i); })), u.show == i, side - px(14)))
        {
            u.show = i;
            u.ownFilter = true;
        }
    ImGui::EndChild();
    ImGui::SameLine(0, px(26));
    ImGui::BeginChild("##own-body", {0, 0}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    float sort_w = 0;
    for (const auto &e : kOwnSorts)
        sort_w = std::max(sort_w, text_width(e.label, true) + px(56));
    if (find_field("##own-search", u.ownFind, "Search your mods", std::max(px(120), ImGui::GetContentRegionAvail().x - sort_w - px(110))))
        u.ownFilter = true;
    ImGui::SameLine(0, px(10));
    if (sort_button("##own-sort", kOwnSorts, u.ownSort))
        u.ownFilter = true;
    view_buttons(s, u.rows, Icon::List, "List", "mods/rows");
    if (u.ownFilter)
    {
        u.ownFilter = false;
        u.ownShown.clear();
        const auto wanted = folded(u.ownFind);
        for (std::size_t i = 0; i < u.installed.size(); ++i)
            if (fits_show(u.installed[i], u.show) && u.installed[i].find.find(wanted) != std::string::npos)
                u.ownShown.push_back(i);
        std::ranges::stable_sort(u.ownShown, [&](std::size_t x, std::size_t y) {
            const auto &a = u.installed[x], &b = u.installed[y];
            if (u.ownSort == 2 && a.update != b.update)
                return a.update;
            if (u.ownSort == 1 && a.team != b.team)
                return folded(a.team) < folded(b.team);
            return folded(a.name) < folded(b.name);
        });
    }
    const auto p = ImGui::GetCursorScreenPos();
    if (u.hasOwn && u.ownError.empty())
        words({p.x, p.y + (px(48) - ImGui::GetTextLineHeight()) / 2}, p.x + ImGui::GetContentRegionAvail().x, ui::tok().text,
              std::to_string(u.ownShown.size()) + (u.ownShown.size() == 1 ? " mod" : " mods"), true);
    ImGui::Dummy({0, px(48)});
    ImGui::BeginChild("##own-grid", {0, 0});
    // Files that are being installed have no card yet.
    for (std::size_t i = 0; i <= u.queue.size(); ++i)
    {
        const Job *job = i ? &u.queue[i - 1] : u.now ? &*u.now : nullptr;
        std::error_code ec;
        if (!job || job->args[1] != "install" || !fs::exists(fs::u8path(job->key), ec))
            continue;
        const auto at = ImGui::GetCursorScreenPos();
        const std::string key = job->key;
        words({at.x, at.y + (px(40) - ImGui::GetTextLineHeight()) / 2}, at.x + ImGui::GetContentRegionAvail().x - px(340), ui::tok().text, job->title, true);
        ImGui::SetCursorScreenPos({at.x + ImGui::GetContentRegionAvail().x - px(320), at.y});
        ImGui::PushID(key.c_str());
        progress(u, key, {px(320), px(40)});
        ImGui::PopID();
        ImGui::SetCursorScreenPos({at.x, at.y + px(52)});
        ImGui::Dummy({0, 0});
    }
    if (!u.ownError.empty())
    {
        if (message("again", u.ownError, "Try again"))
            u.wantOwn = true;
    }
    else if (!u.hasOwn)
        message("", "Loading your mods", nullptr);
    else if (u.installed.empty())
    {
        if (message("browse", "You have no mods yet.", "Browse mods"))
            u.page = Browse;
    }
    else if (u.ownShown.empty())
    {
        if (message("clear", "None of your mods is here.", "Show all"))
        {
            u.ownFind.clear();
            u.show = 0;
            u.ownFilter = true;
        }
    }
    else if (u.rows)
    {
        const float w = ImGui::GetContentRegionAvail().x;
        ImGuiListClipper clip;
        clip.Begin(int(u.ownShown.size()), px(88));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                auto &o = u.installed[u.ownShown[std::size_t(i)]];
                const auto at = ImGui::GetCursorScreenPos();
                ImGui::PushID(o.key().c_str());
                own_row(u, s, o, at, w);
                ImGui::PopID();
                ImGui::SetCursorScreenPos(at);
                ImGui::Dummy({1, px(88)});
            }
    }
    else
    {
        const auto g = grid_of(ImGui::GetContentRegionAvail().x, false);
        grid(u.ownShown.size(), g, own_height(g.card), [&](std::size_t i, ImVec2 at) {
            auto &o = u.installed[u.ownShown[i]];
            ImGui::PushID(o.key().c_str());
            own_card(u, s, o, at, g.card);
            ImGui::PopID();
        });
    }
    ImGui::EndChild();
    ImGui::EndChild();
}
void version_row(Ui &u, State &s, const Mod &m, const Version &v, const Own *own, float w)
{
    const auto &t = ui::tok();
    const float h = px(46), bw = std::max(px(104), button_width("Installed"));
    const bool on = u.opened == v.version;
    const auto p = ImGui::GetCursorScreenPos();
    ImGui::SetNextItemAllowOverlap();
    if (ImGui::InvisibleButton("##row", {w, h}))
        u.opened = on ? "-" : v.version;
    if (on || ImGui::IsItemHovered())
        paint()->AddRectFilled(p, {p.x + w, p.y + h}, on ? t.accent : t.panel, px(4));
    const ImU32 ink = on ? t.on_accent : t.text, soft = on ? t.on_accent : t.dim;
    float x = p.x + px(14);
    words({x, p.y + (h - ImGui::GetTextLineHeight()) / 2}, x + px(100), ink, v.version, true);
    x += px(110);
    const float limit = p.x + w - bw - px(16);
    for (const auto &text : {age_text(v.created), grouped(v.downloads) + (v.downloads == 1 ? " download" : " downloads"), size_text(v.bytes)})
    {
        small_words({x, p.y + (h - ui::met().type_small) / 2}, std::min(x + px(160), limit), soft, text);
        x += px(170);
    }
    if (own && own->version == v.version)
    {
        ui::push_font_small();
        const float tw = ImGui::CalcTextSize("Installed").x;
        paint()->AddText({p.x + w - px(6) - (bw + tw) / 2, p.y + (h - ImGui::GetTextLineHeight()) / 2}, soft, "Installed");
        ui::pop_font();
    }
    else
    {
        ImGui::SetCursorScreenPos({p.x + w - px(6) - bw, p.y + px(6)});
        if (button("Install", false, {bw, h - px(12)}))
            install(u, s, m.package, v.version, m.name + " " + v.version);
    }
    ImGui::SetCursorScreenPos({p.x, p.y + h});
    ImGui::Dummy({0, 0});
    if (!on)
        return;
    const auto key = m.package + "-" + v.version;
    const auto it = u.log.find(key);
    if (it == u.log.end() && !u.changes.active())
    {
        u.changesOf = key;
        u.changes = start(s, {"mods", "changelog", key});
    }
    ImGui::Dummy({0, px(10)});
    ImGui::Indent(px(14));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::min(px(1000), w - px(28)));
    ImGui::TextUnformatted(it != u.log.end() ? it->second.text.c_str() : "Loading what changed");
    ImGui::PopTextWrapPos();
    ImGui::Unindent(px(14));
    ImGui::Dummy({0, px(16)});
}
void mod_page(Ui &u, State &s)
{
    const Mod *found = mod_of(u, u.open);
    if (!found)
    {
        u.open.clear();
        return;
    }
    const Mod m = *found;
    const Own *own = own_of(u, m.package);
    const auto &t = ui::tok();
    const float room = ImGui::GetContentRegionAvail().x, left = std::min(px(440), room / 3);
    ImGui::BeginChild("##mod-left", {left + px(12), 0});
    const float w = left;
    auto p = ImGui::GetCursorScreenPos();
    picture(u, "", m.package, p, w);
    ImGui::Dummy({w, w + px(14)});
    if (!progress(u, m.package, {w, px(48)}))
    {
        const auto label = !own ? std::string("Install") : own->update ? "Update to " + own->newest : std::string("Installed");
        if (button((label + "##main").c_str(), !own || own->update, {w, px(48)}, !own || own->update))
        {
            if (own)
                update(u, s, *own);
            else
                install(u, s, m.package, "", m.name);
        }
    }
    RSR_TUT_TARGET("mods.install");
    ImGui::Dummy({0, px(14)});
    if (own)
    {
        p = ImGui::GetCursorScreenPos();
        on_off(u, s, u.installed[std::size_t(own - u.installed.data())], p, px(40));
        const float bw = button_width("Remove");
        ImGui::SetCursorScreenPos({p.x + w - bw, p.y});
        if (button("Remove", false, {bw, px(40)}))
            remove(u, s, *own);
        ImGui::Dummy({0, px(14)});
    }
    p = ImGui::GetCursorScreenPos();
    float x = amount({p.x, p.y + px(18)}, Icon::Download, grouped(m.downloads), px(18));
    x = amount({x + px(24), p.y + px(18)}, Icon::Heart, grouped(m.likes), px(18));
    std::string tags;
    for (const auto &c : m.categories)
        tags += (tags.empty() ? "" : ", ") + c;
    const float tw = std::min(text_width(tags.c_str()), p.x + w - x - px(16));
    if (tw > 0)
        words({p.x + w - tw, p.y + px(18) - ImGui::GetTextLineHeight() / 2}, p.x + w + 1, t.dim, tags);
    ImGui::Dummy({0, px(36)});
    if (!m.needs.empty())
    {
        ImGui::Dummy({0, px(24)});
        heading("Needed mods");
        ImGui::Dummy({0, px(14)});
        for (const auto &full : m.needs)
        {
            const auto package = package_of(full);
            const Mod *need = mod_of(u, package);
            p = ImGui::GetCursorScreenPos();
            const float side = px(64);
            ImGui::PushID(full.c_str());
            if (ImGui::InvisibleButton("##need", {w, side}) && need)
                open_mod(u, package);
            if (need && ImGui::IsItemHovered())
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ImGui::PopID();
            picture(u, "", need ? need->package : package, p, side);
            words({p.x + side + px(14), p.y + side / 2 - px(23)}, p.x + w, t.text, need ? need->name : package, true);
            small_words({p.x + side + px(14), p.y + side / 2 + px(3)}, p.x + w, t.dim, own_of(u, package) ? "Installed" : "Installed along with it");
            ImGui::Dummy({0, px(10)});
        }
    }
    ImGui::EndChild();
    ImGui::SameLine(0, px(36));
    ImGui::BeginChild("##mod-right", {0, 0});
    const float wide_ = ImGui::GetContentRegionAvail().x - px(12);
    ui::push_font_display();
    p = ImGui::GetCursorScreenPos();
    ui::text_fit(paint(), p, p.x + wide_, t.text, m.name.c_str());
    ImGui::Dummy({0, px(42)});
    ui::pop_font();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.dim), "by %s", m.team.c_str());
    ImGui::Dummy({0, px(16)});
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::min(px(1000), wide_));
    ImGui::TextUnformatted(m.description.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Dummy({0, px(26)});
    heading("Versions");
    ImGui::Dummy({0, px(12)});
    if (const auto bad = u.historyError.find(m.package); bad != u.historyError.end())
        ImGui::TextUnformatted(bad->second.c_str());
    else if (const auto it = u.history.find(m.package); it == u.history.end())
    {
        if (!u.versions.active())
        {
            u.versionsOf = m.package;
            u.versions = start(s, {"mods", "versions", m.package});
        }
        ImGui::TextUnformatted("Loading the versions");
    }
    else
    {
        if (u.opened.empty() && !it->second.empty())
            u.opened = it->second.front().version;
        for (const auto &v : it->second)
        {
            ImGui::PushID(v.version.c_str());
            version_row(u, s, m, v, own, wide_);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}

// ---------------------------------------------------------------- publish
void field_name(const char *text)
{
    ui::push_font_small();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::tok().dim), "%s", text);
    ui::pop_font();
    ImGui::Dummy({0, px(4)});
}
bool field(const char *id, std::string &text, float width, const char *hint = "", ImGuiInputTextFlags flags = 0, float height = 0)
{
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {px(14), (px(40) - ImGui::GetFontSize()) / 2});
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ui::tok().raised);
    bool changed;
    if (height > 0)
        changed = ImGui::InputTextMultiline(id, &text, {width, height}, flags | ImGuiInputTextFlags_WordWrap);
    else
    {
        ImGui::SetNextItemWidth(width);
        changed = ImGui::InputTextWithHint(id, hint, &text, flags);
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    return changed;
}
void gap(float height)
{
    ImGui::Dummy({0, px(height)});
}
void take_folder(Ui &u, State &s, const std::string &folder)
{
    if (!u.about.active())
        u.about = start(s, {"mods", "about", folder});
}
std::vector<std::string> package_args(const Form &f, const char *action)
{
    std::vector<std::string> a{"mods", action, f.folder};
    for (auto [key, value] : {std::pair{"--icon", &f.picture}, {"--name", &f.name}, {"--version", &f.version}, {"--description", &f.description}, {"--changes", &f.changes}})
        if (!value->empty())
            a.push_back(std::string(key) + "=" + *value); // a text may start with a dash
    for (const auto &n : f.needs)
        a.insert(a.end(), {"--needs", n});
    return a;
}
void needs_picker(Ui &u, State &s, float width)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(12), px(12)});
    if (ImGui::BeginPopup("needs-list"))
    {
        find_field("##needs-search", u.needFind, "Search mods", width);
        gap(8);
        ImGui::BeginChild("##needs-rows", {width, px(34 * 9)});
        const auto wanted = folded(u.needFind);
        std::vector<const Mod *> rows;
        for (const auto &m : u.mods)
            if (m.find.find(wanted) != std::string::npos)
                rows.push_back(&m);
        ImGuiListClipper clip;
        clip.Begin(int(rows.size()), px(34));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const auto &m = *rows[std::size_t(i)];
                const auto full = m.package + "-" + m.version;
                const auto it = std::ranges::find_if(u.form.needs, [&](const auto &n) { return package_of(n) == m.package; });
                const bool on = it != u.form.needs.end();
                if (option(m.package.c_str(), m.name + " by " + m.team, -1, on, ImGui::GetContentRegionAvail().x))
                {
                    if (on)
                        u.form.needs.erase(it);
                    else
                        u.form.needs.push_back(full);
                    keep_form(u, s);
                }
            }
        ImGui::EndChild();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}
const char *missing_part(const Ui &u)
{
    const auto &f = u.form;
    return f.folder.empty()        ? "Choose the mod folder first."
           : f.picture.empty()     ? "Choose a picture first."
           : f.name.empty()        ? "Give it a name first."
           : f.version.empty()     ? "Give it a version first."
           : f.description.empty() ? "Describe it first."
                                   : nullptr;
}
void publish_page(Ui &u, State &s)
{
    auto &f = u.form;
    const auto &t = ui::tok();
    bool changed = false;
    const float room = ImGui::GetContentRegionAvail().x, form = std::min(px(680), room / 2);
    ImGui::BeginChild("##publish-form", {form + px(14), 0});
    auto p = ImGui::GetCursorScreenPos();
    const float side = px(180);
    picture(u, f.picture, "", p, side);
    const float x = p.x + side + px(20);
    ImGui::Dummy({side, side});
    const auto after = ImGui::GetCursorScreenPos();
    words({x, p.y}, p.x + form, t.text, "Picture", true);
    small_words({x, p.y + px(26)}, p.x + form, t.dim, "Any picture. RUT sizes it for you.");
    ImGui::SetCursorScreenPos({x, p.y + px(62)});
    if (button("Choose picture", false, {button_width("Choose picture"), px(40)}))
    {
        std::wstring kinds;
        for (const auto &e : ui::thumbnail_file_extensions())
            kinds += (kinds.empty() ? L"*" : L";*") + wide(e);
        const std::wstring types = L"Pictures" + std::wstring(1, L'\0') + kinds + std::wstring(2, L'\0');
        if (const auto file = dialogs::choose_one({.title = L"Choose a picture", .types = types.c_str()}); !file.empty())
        {
            f.picture = path_text(file, false);
            changed = true;
        }
    }
    ImGui::SetCursorScreenPos(after);
    gap(18);
    const float version = px(160), space = px(16);
    p = ImGui::GetCursorScreenPos();
    field_name("Name");
    changed |= field("##name", f.name, form - version - space);
    const auto below = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos({p.x + form - version, p.y});
    ImGui::BeginGroup();
    field_name("Version");
    changed |= field("##version", f.version, version, "1.0.0");
    ImGui::EndGroup();
    ImGui::SetCursorScreenPos(below);
    gap(18);
    field_name("Short description");
    changed |= field("##description", f.description, form);
    gap(18);
    field_name("Categories");
    std::string chosen;
    for (const auto &[name, slug] : u.slugs)
        if (f.categories.contains(slug))
            chosen += (chosen.empty() ? "" : ", ") + name;
    if (drop_button("##categories", chosen.empty() ? "Choose" : chosen, {form, px(40)}))
        ImGui::OpenPopup("categories-list");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(4), px(4)});
    if (ImGui::BeginPopup("categories-list"))
    {
        for (const auto &[name, slug] : u.slugs)
            if (const bool on = f.categories.contains(slug); option(slug.c_str(), name, -1, on, form / 2))
            {
                if (on)
                    f.categories.erase(slug);
                else
                    f.categories.insert(slug);
                changed = true;
            }
        if (u.slugs.empty())
            ImGui::TextUnformatted(u.categories.active() ? "Loading" : "There are no categories.");
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    gap(18);
    field_name("Mod folder");
    p = ImGui::GetCursorScreenPos();
    if (ui::secondary_button("##folder", Icon::None, {form, px(40)}))
        if (const auto folder = dialogs::choose_one({.title = L"Choose the mod folder", .start = fs::u8path(f.folder), .folder = true}); !folder.empty())
            take_folder(u, s, path_text(folder, false));
    RSR_TUT_TARGET("mods.folder");
    ui::item_tooltip(f.folder.c_str());
    {
        const float y = p.y + (px(40) - ImGui::GetTextLineHeight()) / 2;
        const auto size = f.folder.empty() ? std::string() : size_text(f.bytes);
        ui::push_font_small();
        const auto extent = ImGui::CalcTextSize(size.c_str());
        paint()->AddText({p.x + form - px(14) - extent.x, p.y + (px(40) - extent.y) / 2}, t.dim, size.c_str());
        ui::pop_font();
        words({p.x + px(14), y}, p.x + form - px(24) - extent.x, t.text, f.folder.empty() ? "Choose" : path_text(fs::u8path(f.folder).filename(), false));
    }
    gap(18);
    field_name("What changed");
    changed |= field("##changes", f.changes, form, "", 0, px(40) + ImGui::GetTextLineHeight() * float(std::ranges::count(f.changes, '\n')));
    gap(18);
    field_name("Needed mods");
    for (std::size_t i = 0; i < f.needs.size(); ++i)
    {
        p = ImGui::GetCursorScreenPos();
        const Mod *m = mod_of(u, package_of(f.needs[i]));
        ImGui::PushID(int(i));
        words({p.x, p.y + (px(40) - ImGui::GetTextLineHeight()) / 2}, p.x + form - px(60), t.text, m ? m->name + " by " + m->team : f.needs[i]);
        ImGui::SetCursorScreenPos({p.x + form - px(40), p.y});
        const bool gone = square("##gone", Icon::Trash, "Remove", false, px(40));
        ImGui::PopID();
        ImGui::SetCursorScreenPos({p.x, p.y + px(48)});
        if (gone)
        {
            f.needs.erase(f.needs.begin() + std::ptrdiff_t(i));
            changed = true;
            break;
        }
    }
    if (button("Add a mod", false, {button_width("Add a mod"), px(40)}))
        ImGui::OpenPopup("needs-list");
    needs_picker(u, s, form * .75f);
    gap(18);
    p = ImGui::GetCursorScreenPos();
    const float team = (form - space) / 2;
    ImGui::BeginGroup();
    field_name("Team");
    changed |= field("##team", f.team, team);
    ImGui::EndGroup();
    ImGui::SetCursorScreenPos({p.x + team + space, p.y});
    ImGui::BeginGroup();
    field_name(u.tokenSaved ? "Token, saved on this PC" : "Token of the team");
    if (u.tokenSaved)
    {
        if (button("Forget token", false, {button_width("Forget token"), px(40)}, !u.token.active()))
            u.token = start(s, {"mods", "token", "forget"});
    }
    else
    {
        const float bw = button_width("Save");
        field("##token", f.token, team - bw - px(10), "", ImGuiInputTextFlags_Password);
        ui::item_tooltip("On the page of your team, under Service Accounts.\nWindows keeps it, encrypted for your account.");
        ImGui::SameLine(0, px(10));
        if (button("Save", false, {bw, px(40)}, !f.token.empty() && !u.token.active()))
        {
            u.token = start(s, {"mods", "token", "save"}, f.token + "\n"); // never on the command line, which others can read
            f.token.clear();
        }
    }
    ImGui::EndGroup();
    gap(24);
    ImGui::EndChild();
    ImGui::SameLine(0, px(62));
    ImGui::BeginChild("##publish-preview", {0, 0});
    heading("Preview");
    gap(14);
    p = ImGui::GetCursorScreenPos();
    const float width = std::min(px(900), ImGui::GetContentRegionAvail().x), space_ = px(20), card = (width - space_ * 2) / 3;
    Mod sample;
    sample.name = f.name.empty() ? "Name" : f.name;
    sample.team = f.team.empty() ? "your team" : f.team;
    sample.description = f.description;
    for (int i = 0; i < 3; ++i)
    {
        const ImVec2 at{p.x + float(i) * (card + space_), p.y};
        ImGui::PushID(i);
        ImGui::BeginDisabled();
        if (i == 1)
            mod_card(u, s, sample, at, card, false, true);
        else if (const std::size_t n = std::size_t(i) / 2; n < u.mods.size())
        {
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, .3f);
            mod_card(u, s, u.mods[n], at, card, false, false, .3f);
            ImGui::PopStyleVar();
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos({p.x, p.y + browse_height(card, false) + px(44)});
    if (!progress(u, "publish", {px(260), px(48)}))
    {
        const char *lacks = missing_part(u);
        const char *more = lacks             ? lacks
                           : f.team.empty() ? "Type the name of your team first."
                           : !u.tokenSaved  ? "Save the token of your team first."
                                            : nullptr;
        if (button("Publish", true, {px(220), px(48)}, !more))
        {
            auto a = package_args(f, "publish");
            a.insert(a.end(), {"--team", f.team});
            for (const auto &c : f.categories)
                a.insert(a.end(), {"--category", c});
            push(u, s, {std::move(a), "publish", "Publishing", false});
        }
        RSR_TUT_TARGET("mods.publish");
        ImGui::SameLine(0, px(20));
        if (button("Save as archive", false, {button_width("Save as archive"), px(48)}, !lacks))
            if (const auto file = dialogs::choose_one({.title = L"Save as archive", .types = L"Archive\0*.zip\0", .extension = L"zip", .start = fs::u8path(f.name + "-" + f.version + ".zip"), .save = true}); !file.empty())
            {
                auto a = package_args(f, "build");
                a.insert(a.end(), {"--output", path_text(file, false), "--replace"});
                push(u, s, {std::move(a), "publish", "Saving the archive", false});
            }
        gap(14);
        ui::push_font_small();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(t.dim), "%s", more ? more : "Share only what you made or have permission to share.");
        ui::pop_font();
    }
    ImGui::EndChild();
    if (changed)
        keep_form(u, s);
}

// ---------------------------------------------------------------- over the page
void ask_over(Ui &u, State &s)
{
    const auto &q = u.question;
    const bool plugin = text_of(member(q, "option")) == "--plugins";
    const float width = std::min(px(720), ImGui::GetWindowWidth() - px(40)), pad = px(28), inner = width - pad * 2;
    const auto lines = plugin ? std::vector<std::string>() : texts(member(q, "lines"));
    const auto head = text_of(member(q, "head")), ask = text_of(member(q, "ask"));
    const float line = px(26), rows = std::min(float(lines.size()) * line, px(260));
    const float text = float(ui::wrap_lines(ask.c_str(), inner).size()) * line;
    const float height = pad * 2 + px(28) + px(14) + (rows > 0 ? rows + px(14) : 0) + text + px(18) + px(40);
    const auto o = ImGui::GetWindowPos();
    const ImVec2 a{o.x + (ImGui::GetWindowWidth() - width) / 2, o.y + (ImGui::GetWindowHeight() - height) / 2};
    paint()->AddRectFilled(a, {a.x + width, a.y + height}, ui::tok().raised, px(6));
    float y = a.y + pad;
    const float x = a.x + pad;
    words({x, y}, x + inner, ui::tok().text, head, true);
    y += px(42);
    if (rows > 0)
    {
        ImGui::SetCursorScreenPos({x, y});
        ImGui::BeginChild("##ask-lines", {inner, rows});
        for (const auto &l : lines)
            ImGui::TextUnformatted(l.c_str());
        ImGui::EndChild();
        y += rows + px(14);
    }
    for (const auto &[b, e] : ui::wrap_lines(ask.c_str(), inner))
    {
        paint()->AddText({x, y}, ui::tok().text, b, e);
        y += line;
    }
    y += px(18);
    ImGui::SetCursorScreenPos({x, y});
    int answer = 0;
    const char *yes = u.asked->args[1] == "remove" ? "Remove" : u.asked->args[1] == "update" ? "Update" : "Install";
    if (button(yes, true, {button_width(yes), px(40)}))
        answer = 1;
    if (plugin)
    {
        ImGui::SameLine(0, px(10));
        const auto without = std::string(yes) + " without the plugin";
        if (button(without.c_str(), false, {button_width(without.c_str()), px(40)}))
            answer = 2;
    }
    ImGui::SameLine(0, px(10));
    if (button("Cancel", false, {button_width("Cancel"), px(40)}) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        answer = 3;
    if (!answer)
        return;
    Job job = std::move(*u.asked);
    u.asked.reset();
    if (answer == 3)
    {
        u.release = start(s, {"mods", "release"});
        return;
    }
    if (answer == 1)
        job.args.push_back(text_of(member(q, "option")));
    else
        std::erase(job.args, "--ask-plugins");
    u.queue.push_front(std::move(job));
}
void take_drops(Ui &u, State &s)
{
    const auto dropped = std::exchange(s.dropped[ModBrowserPage], {});
    if (dropped.empty())
        return;
    if (u.page == Publish)
    {
        std::vector<std::string> archives; // are for the game on every page
        for (const auto &f : dropped)
        {
            std::error_code ec;
            if (fs::is_directory(fs::u8path(f), ec))
                take_folder(u, s, f);
            else if (ui::thumbnail_file_supported(fs::u8path(f)))
            {
                u.form.picture = f;
                keep_form(u, s);
            }
            else
                archives.push_back(f);
        }
        if (!archives.empty())
            install_files(u, s, archives);
        return;
    }
    install_files(u, s, dropped);
}
void header(Ui &u, State &s)
{
    const float h = px(60), pad = px(32);
    const auto p = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, y = p.y + px(10);
    float x = p.x + pad;
    if (!u.open.empty())
    {
        ImGui::SetCursorScreenPos({x, y});
        if (square("##back", Icon::ChevronLeft, "Back", false, px(40)))
            u.open.clear();
        x += px(48);
    }
    for (auto [page, label] : {std::pair{Browse, "Browse"}, {Installed, "Installed"}, {Publish, "Publish"}})
    {
        const float w = button_width(label);
        ImGui::SetCursorScreenPos({x, y});
        if (button(label, u.page == page, {w, px(40)}))
        {
            u.page = page;
            u.open.clear();
        }
        RSR_TUT_CONTROL_N("mods.tab.", label);
        x += w + px(8);
    }
    if (u.page != Publish && u.open.empty())
    {
        float right = p.x + width - pad;
        if (u.page == Installed)
        {
            const float w = button_width("Update all");
            right -= w;
            ImGui::SetCursorScreenPos({right, y});
            if (button("Update all", true, {w, px(40)}, std::ranges::any_of(u.installed, &Own::update)))
                for (const auto &o : u.installed)
                    if (std::string text; o.update)
                    {
                        float share;
                        bool stops;
                        if (!step_of(u, o.package, text, share, stops))
                            update(u, s, o);
                    }
            right -= px(8);
        }
        const float w = button_width("Install from a file");
        ImGui::SetCursorScreenPos({right - w, y});
        if (button("Install from a file", false, {w, px(40)}))
        {
            const std::wstring types = L"Mods" + std::wstring(1, L'\0') + std::wstring(kArchivePatterns) + std::wstring(2, L'\0');
            std::vector<std::string> files;
            for (const auto &f : dialogs::choose({.title = L"Install from a file", .types = types.c_str(), .multiple = true}))
                files.push_back(path_text(f, false));
            install_files(u, s, files);
        }
        RSR_TUT_TARGET("mods.file");
    }
    ImGui::SetCursorScreenPos({p.x, p.y + h});
    ImGui::Dummy({0, 0});
}
} // namespace

bool loading()
{
    const auto &u = view();
    return u.list.active() || u.own.active() || u.pictures.active() || u.versions.active() || u.changes.active();
}
bool confirm_close(HWND owner)
{
    const auto &u = view();
    if (!u.now)
        return true;
    return dialogs::message(owner, L"A mod is still being installed or sent. Close anyway?", L"Mod browser", MB_OKCANCEL | MB_ICONWARNING, {L"&Close", L"&Keep open"}) == IDOK;
}
void draw(State &s)
{
    auto &u = view();
    if (!u.restored)
        restore(u, s);
    poll(u, s);
    take_drops(u, s);
    if (const char *wanted = RSR_TUT_REQUEST("mods.show"))
    {
        u.page = std::string_view(wanted) == "publish" ? Publish : std::string_view(wanted) == "installed" ? Installed : Browse;
        u.open.clear();
    }
    ui::TokensScope look(colours);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, 0);
    const auto origin = ImGui::GetCursorScreenPos();
    const auto room = ImGui::GetContentRegionAvail();
    paint()->AddRectFilled(origin, {origin.x + room.x, origin.y + room.y}, ui::tok().bg);
    ImGui::BeginChild("mods-page", room, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    header(u, s);
    // The bands of the lists start 10 px before the text, as far as the page may go to the left.
    ImGui::SetCursorPos({px(32), px(72)});
    ImGui::BeginChild("##mods-main", {std::max(1.f, room.x - px(64)), std::max(1.f, room.y - px(72))}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (!u.open.empty())
        mod_page(u, s);
    else if (u.page == Browse)
        browse_page(u, s);
    else if (u.page == Installed)
        own_page(u, s);
    else
        publish_page(u, s);
    ImGui::EndChild();
    const bool drop = ui::os_drag_count() > 0 && u.page != Publish;
    if (u.asked || drop)
    {
        ImGui::SetCursorPos({0, 0});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(16, 18, 22, 230));
        ImGui::BeginChild("##mods-over", room, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleColor();
        if (u.asked)
            ask_over(u, s);
        else
        {
            ui::push_font_display();
            const auto size = ImGui::CalcTextSize("Drop to install");
            paint()->AddText({origin.x + (room.x - size.x) / 2, origin.y + (room.y - size.y) / 2}, IM_COL32_WHITE, "Drop to install");
            ui::pop_font();
        }
        ImGui::EndChild();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}
} // namespace mod_browser
} // namespace universal_internal
} // namespace rsr

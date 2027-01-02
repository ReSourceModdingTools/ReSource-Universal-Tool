#include "foundation/source_games.hpp"
#include "foundation/map_parallel.hpp"
#include "app/universal_internal.hpp"
#include "foundation/dialogs.hpp"
namespace rsr::source_games
{
namespace
{
using namespace universal_internal;
constexpr const char *kOldKey = "redeploy/tf2"; // the 1 folder of ReDeploy before every game had its own, in saved projects
/* 1 run of the worker that ends with this object. */
struct Work
{
    std::shared_ptr<State> owner;
    rsr::map::Task<std::string> answer;
    std::string id, folder; // what is being checked; both empty: the list is read
    bool moving = false;    // the folder of the old setting is being checked
    void stop()
    {
        if (!owner)
            return;
        owner->cancel = true;
        if (HANDLE h = owner->job.load())
            TerminateJobObject(h, 130);
    }
    ~Work()
    {
        while (answer.valid() && answer.wait_for(std::chrono::milliseconds(20)) != std::future_status::ready)
            stop();
    }
};
struct Known
{
    std::vector<Game> games;
    std::string error;
    std::map<std::string, std::string> problems;
    unsigned revision = 0;
    bool wanted = false, read = false;
    std::string old; // the folder of the old setting that was looked at
    std::unique_ptr<Work> reading, checking;
    std::vector<std::unique_ptr<Work>> leaving; // cancelled, still ending
};
Known &known()
{
    static Known k;
    return k;
}
bool same(const std::string &a, const std::string &b)
{
    return !_wcsicmp(path_utf8(a).c_str(), path_utf8(b).c_str());
}
std::vector<std::string> chosen(const std::string &id)
{
    const auto &all = state().sourceGames;
    const auto it = all.find(id);
    return it == all.end() ? std::vector<std::string>{} : it->second;
}
/* Saves the chosen folders; a failure is told and leaves the setting as it was. */
bool save(const std::string &id, const std::vector<std::string> &folders)
{
    auto &s = state();
    auto &value = s.sourceGames[id];
    const auto before = std::exchange(value, folders);
    try
    {
        settings(s);
        return true;
    }
    catch (const std::exception &e)
    {
        value = before;
        known().problems[id] = std::string("The settings could not be saved. ") + e.what();
        return false;
    }
}
std::unique_ptr<Work> start(const std::string &id, const std::string &folder)
{
    auto work = std::make_unique<Work>();
    work->owner = std::make_shared<State>();
    work->id = id;
    work->folder = folder;
    std::vector<std::string> args{"tf2port", "sources"};
    if (!folder.empty())
        args.insert(args.end(), {"--folder", folder});
    work->answer = rsr::map::map_async([owner = work->owner, python = state().python, args = std::move(args)] {
        std::string out;
        process(args, python, &out, owner.get());
        return out;
    });
    return work;
}
/* The answer is the last line that starts an object. Returns an error, or nothing. */
std::string parse(Work &work, J &d)
{
    try
    {
        auto out = work.answer.get();
        if (const auto at = out.rfind("\n{"); at != std::string::npos)
            out.erase(0, at + 1);
        d.Parse(out.c_str(), out.size());
    }
    catch (const std::exception &e)
    {
        return e.what();
    }
    if (d.HasParseError() || !d.IsObject())
        return "RUT could not look at the folders of the source games. The log has the reason.";
    if (flag(d, "ok") && d.HasMember("sources") && d["sources"].IsArray())
        return {};
    if (d.HasMember("errors") && d["errors"].IsArray() && d["errors"].Size() && d["errors"][0].IsObject())
        return str(d["errors"][0], "message");
    return "RUT could not look at the folders of the source games.";
}
Folder folder_of(const V &row)
{
    return {str(row, "folder"), str(row, "problem"), flag(row, "chosen"), strings(row, "kinds")};
}
void take_list(const J &d)
{
    auto &k = known();
    k.games.clear();
    for (const auto &row : d["sources"].GetArray())
    {
        Game game{str(row, "id"), str(row, "label"), str(row, "expected"), {}};
        if (row.HasMember("folders") && row["folders"].IsArray())
            for (const auto &one : row["folders"].GetArray())
                game.folders.push_back(folder_of(one));
        k.games.push_back(std::move(game));
    }
}
const V *candidate(const J &d, const std::string &id)
{
    for (const auto &row : d["sources"].GetArray())
        if (str(row, "id") == id && row.HasMember("candidate") && row["candidate"].IsObject())
            return &row["candidate"];
    return nullptr;
}
bool add(const std::string &id, const std::string &folder)
{
    auto all = chosen(id);
    if (std::none_of(all.begin(), all.end(), [&](const auto &one) { return same(one, folder); }))
        all.push_back(folder);
    return save(id, all);
}
void reread()
{
    auto &k = known();
    if (k.reading) // it may have read the settings from before the change
        k.reading->stop(), k.leaving.push_back(std::move(k.reading));
    k.reading = start({}, {});
}
/* The folder of the old setting goes to the game whose files it holds. It stays where it is while the folder cannot be
   read, for example on a drive that is not connected. */
void move_old(const J &d)
{
    auto &s = state();
    const auto folder = known().checking->folder;
    for (const auto &row : d["sources"].GetArray())
        if (const auto id = str(row, "id"); const V *found = candidate(d, id))
            if (str(*found, "problem").empty())
            {
                if (chosen(id).empty() && !add(id, folder))
                    return;
                break;
            }
    s.values.erase(kOldKey);
}
void take_check(Work &work)
{
    auto &k = known();
    J d;
    const auto error = parse(work, d);
    if (work.moving)
    {
        if (!error.empty())
            return;
        move_old(d);
        reread();
        return;
    }
    const V *found = error.empty() ? candidate(d, work.id) : nullptr;
    auto &problem = k.problems[work.id];
    problem = !error.empty() ? error : found ? str(*found, "problem") : "RUT does not know this game.";
    if (problem.empty() && add(work.id, str(*found, "folder")))
        reread(); // the list shows the folder once it was read
}
bool done(const std::unique_ptr<Work> &work)
{
    return work && work->answer.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}
}
void poll()
{
    auto &k = known();
    auto &s = state();
    if (!s.loaded)
        return;
    std::erase_if(k.leaving, [](const auto &work) {
        work->stop(); // again: the worker may not have had its job object before
        return done(work);
    });
    if (const auto it = s.values.find(kOldKey); it != s.values.end() && !k.checking && it->second != k.old)
    {
        k.old = it->second;
        std::error_code ec;
        if (!k.old.empty() && fs::is_directory(path_utf8(k.old), ec))
        {
            k.checking = start({}, k.old);
            k.checking->moving = true;
        }
    }
    if (done(k.checking))
    {
        take_check(*k.checking);
        k.checking.reset();
    }
    if (k.wanted && !k.read && !k.reading && !(k.checking && k.checking->moving))
        k.reading = start({}, {});
    if (done(k.reading))
    {
        J d;
        k.error = parse(*k.reading, d);
        k.reading.reset();
        if (k.error.empty())
            take_list(d);
        k.read = true;
        ++k.revision;
    }
}
const std::vector<Game> &list()
{
    known().wanted = true;
    return known().games;
}
const Game *find(const std::string &id)
{
    for (const auto &game : list())
        if (game.id == id)
            return &game;
    return nullptr;
}
bool read()
{
    list();
    return known().read && !known().reading && !(known().checking && known().checking->moving);
}
bool busy()
{
    const auto &k = known();
    return k.reading || k.checking || !k.leaving.empty() || (k.wanted && !k.read);
}
const std::string &error()
{
    return known().error;
}
unsigned revision()
{
    return known().revision;
}
void choose(const std::string &id)
{
    auto &k = known();
    if (k.checking)
        return;
    const auto *game = find(id);
    const auto title = game ? L"Choose a folder of " + path_utf8(game->label).wstring() : std::wstring(L"Select folder");
    const auto *at = used(game);
    const auto picked = dialogs::choose_one({.title = title.c_str(), .start = at ? path_utf8(at->path) : fs::path{}, .folder = true});
    if (picked.empty())
        return;
    k.problems[id].clear();
    k.checking = start(id, path_text(picked, false));
}
bool checking(const std::string &id)
{
    const auto &work = known().checking;
    return work && work->id == id && !work->moving;
}
void cancel()
{
    auto &k = known();
    if (!k.checking || k.checking->moving)
        return;
    k.checking->stop();
    k.leaving.push_back(std::move(k.checking));
}
const std::string &problem(const std::string &id)
{
    return known().problems[id];
}
void remove(const std::string &id, const std::string &folder)
{
    auto all = chosen(id);
    std::erase_if(all, [&](const auto &one) { return same(one, folder); });
    if (save(id, all))
        known().problems[id].clear(), reread();
}
void raise(const std::string &id, const std::string &folder)
{
    auto all = chosen(id);
    const auto it = std::find_if(all.begin(), all.end(), [&](const auto &one) { return same(one, folder); });
    if (it == all.end() || it == all.begin())
        return;
    std::iter_swap(it, it - 1);
    if (save(id, all))
        reread();
}
std::string kinds(const Folder &folder)
{
    std::string out;
    for (const auto &kind : folder.kinds)
        out += (out.empty() ? "" : ", ") + kind;
    if (!out.empty())
        out[0] = char(std::toupper(static_cast<unsigned char>(out[0])));
    return out;
}
const Folder *used(const Game *game)
{
    if (game)
        for (const auto &folder : game->folders)
            if (folder.problem.empty())
                return &folder;
    return nullptr;
}
}

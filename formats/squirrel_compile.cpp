// rewire compile runner: compiles a workspace with the game's own VMs and maps the errors back.
//
// Hosts (by context, never mixed):
//   SERVER  the dedicated server executable named in the game's loader.dll (the SDK loader's SERVER_GAME_DLL)
//   CLIENT  the client executable from the game profile (modules/*/game-profiles.json "executable")
//   UI      the same client process; the UI VM is created at client boot
// The compile host plugin (plugins/squirrel_compile/ResourceSquirrelCompile.dll) is installed for the run with
// the game's existing PluginLoader convention: copied into the profile's "pluginDir" and listed in its
// "pluginListing". It reports only the contexts its process owns, so a context is never passed by a VM that
// lacks that context's natives.
//
// Launch settings and how they are derived:
//   working folder     the game folder
//   map (+map)         needed for SERVER and CLIENT VMs: the first level that has a level list
//                      (scripts/levels/<map>.rson, the workspace's own first) and an installed client VPK
//                      (vpk/<language>client_<map>.bsp.pak000_dir.vpk); see chooseMap
//   -noconsole         dedicated.dll console switch, so the server opens no console window
//   -windowed -nosound engine switches, so the client takes no exclusive display and plays no audio
//   window             started hidden; the plugin keeps the client's top-level windows hidden and unfocused
// Restore: plugin files, plugins.txt and mods.vdf are put back byte for byte; every file the game writes after
// the plugin loads is journaled by the plugin (first touch copied aside) and restored or deleted here; the
// session log folder the SDK opened is removed. Only the processes started here are stopped, by handle.
#include "foundation/squirrel_compile.hpp"
#include "foundation/job_log.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/map_mod_rpak_only.hpp"
#include "foundation/runtime_settings.hpp"
#include <windows.h>
#include <winioctl.h>
#include <rapidjson/document.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;
namespace rsr::rewire
{
namespace
{

std::string narrow(const std::wstring &w)
{
    if (w.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
std::wstring widen(const std::string &s)
{
    if (s.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
std::string text(const fs::path &p)
{
    return narrow(p.wstring());
}
fs::path fromText(const std::string &s)
{
    return fs::path(widen(s));
}
std::optional<std::string> readFile(const fs::path &p)
{
    std::ifstream f(p, std::ios::binary);
    if (!f)
        return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(f), {});
}
bool writeFile(const fs::path &p, const std::string &data)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f)
        return false;
    f.write(data.data(), (std::streamsize)data.size());
    return (bool)f;
}
std::string lower(std::string s)
{
    for (auto &c : s)
        c = (char)std::tolower((unsigned char)c);
    return s;
}
bool inside(const fs::path &path, const fs::path &folder)
{
    const auto r = path.lexically_normal().lexically_relative(folder.lexically_normal());
    return !r.empty() && *r.begin() != "..";
}
bool same(const fs::path &a, const fs::path &b)
{
    std::error_code ec;
    return fs::equivalent(a, b, ec);
}
std::vector<std::string> split(const std::string &line)
{ // tab separated, escaped by the plugin
    std::vector<std::string> out(1);
    for (size_t i = 0; i < line.size(); ++i)
    {
        const char c = line[i];
        if (c == '\t')
        {
            out.emplace_back();
            continue;
        }
        if (c == '\\' && i + 1 < line.size())
        {
            const char n = line[++i];
            out.back() += n == 't' ? '\t' : n == 'n' ? '\n' : n == 'r' ? '\r' : n;
            continue;
        }
        out.back() += c;
    }
    return out;
}
std::vector<std::string> lines(const std::string &s)
{
    std::vector<std::string> out;
    std::istringstream in(s);
    for (std::string l; std::getline(in, l);)
    {
        if (!l.empty() && l.back() == '\r')
            l.pop_back();
        if (!l.empty())
            out.push_back(l);
    }
    return out;
}

fs::path toolRoot()
{
    wchar_t p[32768];
    const DWORD n = GetModuleFileNameW(nullptr, p, 32768);
    return n && n < 32768 ? fs::path(p).parent_path().parent_path() : fs::path();
}

// ---------------------------------------------------------------- game layout
struct Layout
{
    fs::path game, client, server, pluginDir, listing;
    std::string serverNote;
    std::set<std::string> prerequisites;
};

std::optional<Layout> layout(const fs::path &game, std::string &failure)
{
    Layout l;
    l.game = game;
    std::error_code ec;
    for (const auto &folder : rsr::tool_folders())
    {
        const auto json = readFile(folder / "game-profiles.json");
        if (!json)
            continue;
        rapidjson::Document d;
        d.Parse(json->data(), json->size());
        if (d.HasParseError() || !d.IsObject())
            continue;
        // components the profiles mark listFirst are prerequisites that must stay at the top of the listing
        if (d.HasMember("components") && d["components"].IsObject())
            for (auto c = d["components"].MemberBegin(); c != d["components"].MemberEnd(); ++c)
                if (c->value.IsObject() && c->value.HasMember("listFirst") && c->value["listFirst"].IsBool() &&
                    c->value["listFirst"].GetBool() && c->value.HasMember("installPath") &&
                    c->value["installPath"].IsString())
                    l.prerequisites.insert(lower(text(fromText(c->value["installPath"].GetString()).filename())));
        if (!d.HasMember("games") || !d["games"].IsObject())
            continue;
        for (auto g = d["games"].MemberBegin(); g != d["games"].MemberEnd(); ++g)
        {
            const auto &v = g->value;
            auto str = [&](const char *k) {
                return v.HasMember(k) && v[k].IsString() ? std::string(v[k].GetString()) : std::string();
            };
            const auto exe = str("executable"), dir = str("pluginDir"), listing = str("pluginListing");
            if (!l.client.empty() || exe.empty() || dir.empty() || listing.empty() ||
                !fs::is_regular_file(game / fromText(exe), ec))
                continue;
            l.client = game / fromText(exe);
            l.pluginDir = game / fromText(dir);
            l.listing = l.pluginDir / fromText(listing);
        }
    }
    // A prerequisite can be a part of a larger plugin.
    for (const auto &name : std::set<std::string>(l.prerequisites))
        for (const auto &pack : rsr::map::packs_with(name))
            l.prerequisites.insert(lower(pack.file));
    if (l.client.empty())
    {
        failure = "No game profile with a plugin listing matches " + text(game);
        return std::nullopt;
    }
    // The SDK loader tells the dedicated server apart by its executable name; read it from the installed loader.
    if (const auto loader = readFile(game / "loader.dll"))
    {
        static const std::regex name(R"([A-Za-z0-9_.\-]+\.exe)");
        for (std::sregex_iterator it(loader->begin(), loader->end(), name), end; it != end; ++it)
        {
            const fs::path candidate = game / fromText(it->str());
            if (fs::is_regular_file(candidate, ec) && !same(candidate, l.client))
            {
                l.server = candidate;
                break;
            }
        }
        if (l.server.empty())
            l.serverNote = "loader.dll names no dedicated server executable present in the game folder";
    }
    else
        l.serverNote = "loader.dll not found in the game folder, so the dedicated server cannot be identified";
    return l;
}

// ---------------------------------------------------------------- workspace
struct Workspace
{
    fs::path root;
    bool mod = false;
    std::string modId;
    fs::path levelSource;
};

std::string vdfValue(const std::string &vdf, const std::string &key)
{
    const std::regex r("\"" + key + "\"\\s+\"([^\"]*)\"", std::regex::icase);
    std::smatch m;
    return std::regex_search(vdf, m, r) ? m[1].str() : std::string();
}
std::optional<Workspace> workspace(const fs::path &folder, std::string &failure)
{
    std::error_code ec;
    if (!fs::is_directory(folder, ec))
    {
        failure = "Workspace folder does not exist: " + text(folder);
        return std::nullopt;
    }
    const fs::path start = fs::absolute(folder, ec).lexically_normal();
    for (fs::path p = start; !p.empty(); p = p.parent_path())
    { // a mod: the nearest folder with mod.vdf
        if (const auto vdf = readFile(p / "mod.vdf"))
        {
            Workspace w{p, true, vdfValue(*vdf, "id")};
            if (w.modId.empty())
            {
                failure = "mod.vdf has no id: " + text(p / "mod.vdf");
                return std::nullopt;
            }
            return w;
        }
        if (p == p.root_path())
            break;
    }
    if (fs::is_directory(start / "scripts", ec))
        return Workspace{start};
    for (fs::path p = start; !p.empty() && p != p.root_path(); p = p.parent_path())
        if (lower(text(p.filename())) == "scripts")
            return Workspace{p.parent_path()};
    failure = "The workspace has no scripts folder; open a mod, a game content folder or a folder inside scripts/";
    return std::nullopt;
}
// The map selects the level script list. A level is loadable when the game has a level list for it
// (scripts/levels/<map>.rson, the workspace's own first) and its client VPK is installed
// (vpk/<language>client_<map>.bsp.pak000_dir.vpk).
std::optional<std::string> chooseMap(const Workspace &w, const fs::path &game)
{
    std::error_code ec;
    std::set<std::string> installed;
    const std::string marker = "client_", suffix = ".bsp.pak000_dir.vpk";
    for (fs::directory_iterator it(game / "vpk", ec), end; !ec && it != end; it.increment(ec))
    {
        const std::string name = lower(text(it->path().filename()));
        const size_t at = name.find(marker);
        if (at != std::string::npos && name.size() > suffix.size() && name.ends_with(suffix) &&
            at + marker.size() <= name.size() - suffix.size())
            installed.insert(name.substr(at + marker.size(), name.size() - suffix.size() - at - marker.size()));
    }
    for (const fs::path &levels : {w.root / "scripts" / "levels", game / "platform" / "scripts" / "levels"})
    {
        std::vector<std::string> maps;
        for (fs::directory_iterator it(levels, ec), end; !ec && it != end; it.increment(ec))
            if (lower(text(it->path().extension())) == ".rson" && installed.count(lower(text(it->path().stem()))))
                maps.push_back(text(it->path().stem()));
        std::sort(maps.begin(), maps.end());
        if (!maps.empty())
            return maps.front();
    }
    return std::nullopt;
}

// ---------------------------------------------------------------- junction for mods outside the game
bool junction(const fs::path &link, const fs::path &target)
{
    if (!CreateDirectoryW(link.c_str(), nullptr))
        return false;
    HANDLE h = CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE)
    {
        RemoveDirectoryW(link.c_str());
        return false;
    }
    const std::wstring substitute = L"\\??\\" + fs::absolute(target).wstring(), print = fs::absolute(target).wstring();
    const USHORT subBytes = (USHORT)(substitute.size() * 2), printBytes = (USHORT)(print.size() * 2);
    std::vector<BYTE> buffer(8 + 8 + subBytes + 2 + printBytes + 2);
    auto *b = buffer.data();
    *reinterpret_cast<DWORD *>(b) = IO_REPARSE_TAG_MOUNT_POINT;
    *reinterpret_cast<USHORT *>(b + 4) = (USHORT)(buffer.size() - 8);
    auto *m = reinterpret_cast<USHORT *>(b + 8);
    m[0] = 0;
    m[1] = subBytes;
    m[2] = (USHORT)(subBytes + 2);
    m[3] = printBytes;
    memcpy(b + 16, substitute.data(), subBytes);
    memcpy(b + 16 + subBytes + 2, print.data(), printBytes);
    DWORD out = 0;
    const bool ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, buffer.data(), (DWORD)buffer.size(), nullptr, 0, &out,
                                    nullptr) != 0;
    CloseHandle(h);
    if (!ok)
        RemoveDirectoryW(link.c_str());
    return ok;
}

// ---------------------------------------------------------------- run-time installation, undone in the destructor
struct Installation
{
    struct Saved
    {
        fs::path path;
        std::optional<std::string> bytes;
        fs::file_time_type time;
    };
    std::vector<Saved> saved; // restored in reverse
    fs::path link;
    std::vector<std::string> &problems;
    explicit Installation(std::vector<std::string> &p) : problems(p) {}
    bool save(const fs::path &p)
    {
        std::error_code ec;
        saved.push_back({p, readFile(p), fs::last_write_time(p, ec)});
        return true;
    }
    ~Installation()
    {
        if (!link.empty() && !RemoveDirectoryW(link.c_str()))
            problems.push_back("could not remove " + text(link));
        for (auto it = saved.rbegin(); it != saved.rend(); ++it)
        {
            std::error_code ec;
            if (it->bytes)
            {
                if (readFile(it->path) != it->bytes && !writeFile(it->path, *it->bytes))
                    problems.push_back("could not restore " + text(it->path));
                fs::last_write_time(it->path, it->time, ec);
            }
            else if (fs::exists(it->path, ec) && !fs::remove(it->path, ec))
                problems.push_back("could not remove " + text(it->path));
        }
    }
};

// Undo what the game wrote, from the plugin's journal: M = restore the copy, N = delete, D = remove if empty.
void restoreJournal(const fs::path &job, std::vector<std::string> &problems)
{
    const auto journal = readFile(job / "journal.txt");
    if (!journal)
        return;
    std::vector<fs::path> folders;
    for (const auto &l : lines(*journal))
    {
        const auto f = split(l);
        if (f.size() < 2)
            continue;
        const fs::path path = fromText(f[1]);
        std::error_code ec;
        if (f[0] == "M" && f.size() > 2)
        {
            fs::create_directories(path.parent_path(), ec);
            if (!CopyFileW(fromText(f[2]).c_str(), path.c_str(), FALSE))
                problems.push_back("could not restore " + f[1]);
        }
        else if (f[0] == "N")
        {
            if (fs::is_regular_file(path, ec) && !fs::remove(path, ec))
                problems.push_back("could not delete " + f[1]);
        }
        else if (f[0] == "D")
            folders.push_back(path);
        else if (f[0] == "X")
            problems.push_back("could not back up " + f[1] + " before the game wrote it");
    }
    std::sort(folders.begin(), folders.end(),
              [](const fs::path &a, const fs::path &b) { return a.native().size() > b.native().size(); });
    for (const auto &d : folders)
    {
        std::error_code ec;
        if (fs::is_empty(d, ec))
            fs::remove(d, ec);
    }
}

// ---------------------------------------------------------------- one host process
struct Host
{
    std::string label;
    fs::path exe;
    std::wstring arguments;
    unsigned report = 0;
    bool hide = false;
};
struct Events
{
    std::set<std::string> vms, begun;
    std::map<std::string, bool> ended;
    std::vector<std::vector<std::string>> errors;
    std::vector<std::string> logdirs;
    std::string fail, fatal;
    bool ready = false;
};
Events readEvents(const fs::path &job)
{
    Events e;
    if (const auto s = readFile(job / "events.txt"))
        for (const auto &l : lines(*s))
        {
            const auto f = split(l);
            if (f[0] == "ready")
                e.ready = true;
            else if (f[0] == "vm" && f.size() > 1)
                e.vms.insert(f[1]);
            else if (f[0] == "begin" && f.size() > 1)
                e.begun.insert(f[1]);
            else if (f[0] == "end" && f.size() > 2)
                e.ended[f[1]] = f[2] == "1";
            else if (f[0] == "error" && f.size() >= 9)
                e.errors.push_back(f);
            else if (f[0] == "logdir" && f.size() > 1)
                e.logdirs.push_back(f[1]);
            else if (f[0] == "fail" && f.size() > 1)
                e.fail = f[1];
            else if (f[0] == "fatal" && f.size() > 2 && e.fatal.empty())
                e.fatal = f[1] + ": " + f[2];
        }
    return e;
}
std::vector<std::string> names(unsigned contexts)
{
    std::vector<std::string> n;
    if (contexts & context_server)
        n.push_back("SERVER");
    if (contexts & context_client)
        n.push_back("CLIENT");
    if (contexts & context_ui)
        n.push_back("UI");
    return n;
}
std::wstring environment(const fs::path &job)
{
    std::wstring block;
    if (wchar_t *env = GetEnvironmentStringsW())
    {
        for (const wchar_t *p = env; *p; p += wcslen(p) + 1)
            if (_wcsnicmp(p, L"RUT_SQUIRREL_COMPILE=", 21) != 0)
            {
                block += p;
                block.push_back(L'\0');
            }
        FreeEnvironmentStringsW(env);
    }
    block += L"RUT_SQUIRREL_COMPILE=" + job.wstring();
    block.push_back(L'\0');
    block.push_back(L'\0');
    return block;
}

// Runs one host until every context it reports has finished, it exits, or the caller cancels.
Events run(const Host &host, const fs::path &game, const fs::path &job, const std::string &overlay,
           const std::atomic_bool &cancel, const std::function<void(const std::string &)> &progress, std::string &note,
           std::vector<std::string> &problems)
{
    std::error_code ec;
    fs::create_directories(job, ec);
    std::string request = "report=";
    for (const auto &n : names(host.report))
        request += n + ",";
    request += "\noverlay=" + overlay + "\nhide_windows=" + (host.hide ? "1" : "0") + "\n";
    writeFile(job / "request.txt", request);

    std::wstring command = L"\"" + host.exe.wstring() + L"\" " + host.arguments;
    auto env = environment(job);
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(host.exe.c_str(), command.data(), nullptr, nullptr, FALSE,
                        CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, env.data(), game.c_str(), &si, &pi))
    {
        note =
            "could not start " + text(host.exe.filename()) + " (Windows error " + std::to_string(GetLastError()) + ")";
        return {};
    }
    CloseHandle(pi.hThread);
    rsr::job_log::Program program(pi.dwProcessId, text(host.exe));
    const auto started = std::chrono::steady_clock::now();
    Events e;
    bool exited = false;
    const auto wanted = names(host.report);
    for (;;)
    {
        {
            const map::PermitPause pause; // the core belongs to the program now
            exited = WaitForSingleObject(pi.hProcess, 200) == WAIT_OBJECT_0;
        }
        e = readEvents(job);
        const bool done =
            std::all_of(wanted.begin(), wanted.end(), [&](const std::string &n) { return e.ended.count(n) > 0; });
        if (done || exited || !e.fail.empty() || !e.fatal.empty() || cancel)
            break;
        const auto seconds =
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started).count();
        std::string state = !e.ready ? "starting" : e.begun.empty() ? "loading" : "compiling";
        progress(host.label + ": " + state + " (" + std::to_string(seconds) + " s)");
    }
    if (!exited)
    {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, INFINITE);
    }
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    program.ended(code);
    CloseHandle(pi.hProcess);
    e = readEvents(job);
    if (cancel)
        note = "cancelled";
    else if (!e.fail.empty())
        note = "compile host: " + e.fail;
    else if (!e.fatal.empty())
        note = "the game stopped: " + e.fatal;
    else if (exited)
        note = text(host.exe.filename()) + " exited (code " + std::to_string(code) + ") before finishing";
    else if (!e.ready)
        note = "the compile host plugin did not load in " + text(host.exe.filename());
    restoreJournal(job, problems);
    for (const auto &d : e.logdirs)
    {
        const fs::path p = fromText(d);
        if (inside(p, game))
            fs::remove_all(p, ec);
    }
    return e;
}

} // namespace

CompileResult compile(const CompileRequest &request, const std::atomic_bool &cancel,
                      const std::function<void(const std::string &)> &progress)
{
    CompileResult result;
    const auto report = [&](const std::string &vm, const std::string &note) {
        result.contexts.push_back({vm, false, false, note});
    };
    auto l = layout(request.game, result.failure);
    if (!l)
        return result;
    auto w = workspace(request.workspace, result.failure);
    if (!w)
        return result;
    const fs::path plugin = toolRoot() / "plugins/squirrel_compile/ResourceSquirrelCompile.dll";
    std::error_code ec;
    if (!fs::is_regular_file(plugin, ec))
    {
        result.failure = "Compile host plugin missing; run plugins/build_plugin.ps1 -Plugin squirrel_compile";
        return result;
    }
    if (!fs::is_regular_file(l->listing, ec))
    {
        result.failure = "Plugin listing missing: " + text(l->listing);
        return result;
    }

    wchar_t temp[MAX_PATH + 1]{};
    GetTempPathW(MAX_PATH + 1, temp);
    const fs::path job = fs::path(temp) / ("rut-squirrel-compile-" + std::to_string(GetCurrentProcessId()) + "-" +
                                           std::to_string(GetTickCount64()));
    const fs::path modsFolder = l->game / "mods",
                   modList = modsFolder / "mods.vdf"; // SDK MOD_BASE_DIRECTORY / MOD_STATUS_LIST_FILE
    const std::optional<std::string> chosen = chooseMap(*w, l->game);
    if (!chosen && (request.contexts & (context_server | context_client)))
    {
        result.failure =
            "No loadable level: no scripts/levels/<map>.rson has an installed client VPK in " + text(l->game / "vpk");
        return result;
    }
    const std::string map = chosen.value_or(std::string());
    std::vector<std::string> problems;
    {
        Installation install(problems);
        // plugin, listing entry and mod status list, all restored byte for byte
        const fs::path installed = l->pluginDir / plugin.filename();
        install.save(installed);
        install.save(l->listing);
        install.save(modList);
        if (!CopyFileW(plugin.c_str(), installed.c_str(), FALSE))
        {
            result.failure = "Could not install the compile host into " + text(l->pluginDir);
            return result;
        }
        // listed right after the leading listFirst prerequisites (runtime_diagnostics convention), before every
        // other plugin, so the journal covers what those plugins write; prerequisites keep their required order
        const auto listingText = readFile(l->listing);
        if (!listingText)
        {
            result.failure = "Could not read the plugin listing: " + text(l->listing);
            return result;
        }
        std::string listing;
        bool placed = false;
        for (const auto &line : lines(*listingText))
        {
            if (lower(line) == lower(text(plugin.filename())))
                continue;
            if (!placed && !l->prerequisites.count(lower(line)))
            {
                listing += text(plugin.filename()) + "\r\n";
                placed = true;
            }
            listing += line + "\r\n";
        }
        if (!placed)
            listing += text(plugin.filename()) + "\r\n";
        writeFile(l->listing, listing);
        std::string overlay;
        if (w->mod)
        {
            const bool installedMod = same(w->root.parent_path(), modsFolder);
            if (!installedMod)
            {
                for (fs::directory_iterator it(modsFolder, ec), end; !ec && it != end; it.increment(ec))
                    if (const auto vdf = readFile(it->path() / "mod.vdf");
                        vdf && lower(vdfValue(*vdf, "id")) == lower(w->modId))
                    {
                        result.failure = "A mod with id " + w->modId + " is already installed at " + text(it->path()) +
                                         "; open that folder to compile it";
                        return result;
                    }
                install.link = modsFolder / ("rut-squirrel-compile-" + std::to_string(GetCurrentProcessId()));
                if (!junction(install.link, w->root))
                {
                    install.link.clear();
                    result.failure = "Could not link the workspace mod into " + text(modsFolder);
                    return result;
                }
            }
            // mods missing from the status list are enabled by the SDK; a listed "0" is enabled for this run only
            if (auto vdf = readFile(modList))
            {
                const std::regex off(
                    "\"" + std::regex_replace(w->modId, std::regex(R"([.^$|()\[\]{}*+?\\])"), R"(\$&)") + "\"\\s+\"0\"",
                    std::regex::icase);
                std::smatch m;
                if (std::regex_search(*vdf, m, off))
                {
                    std::string on = *vdf;
                    on[(size_t)(m.position(0) + m.length(0) - 2)] = '1';
                    writeFile(modList, on);
                }
            }
        }
        else
            overlay = text(w->root);

        std::vector<Host> hosts;
        if (request.contexts & context_server)
        {
            if (l->server.empty())
                report("SERVER", l->serverNote);
            else
                hosts.push_back({"SERVER", l->server, L"-noconsole +map " + widen(map), context_server, false});
        }
        if (request.contexts & (context_client | context_ui))
        {
            std::wstring args = L"-windowed -nosound";
            if (request.contexts & context_client)
                args += L" +map " + widen(map);
            hosts.push_back({names(request.contexts & (context_client | context_ui)).size() > 1
                                 ? "CLIENT and UI"
                                 : names(request.contexts & (context_client | context_ui))[0],
                             l->client, args, request.contexts & (context_client | context_ui), true});
        }
        const fs::path ws = fs::absolute(request.workspace, ec).lexically_normal();
        int index = 0;
        for (const auto &host : hosts)
        {
            if (cancel)
            {
                for (const auto &n : names(host.report))
                    report(n, "cancelled");
                continue;
            }
            std::string note;
            rsr::job_log::Item checking("scripts", host.label, false, false);
            const auto e = run(host, l->game, job / std::to_string(index++), overlay, cancel, progress, note, problems);
            for (const auto &n : names(host.report))
            {
                ContextResult c{n};
                const auto failedHere = [&](const std::string &vm) {
                    return std::any_of(e.errors.begin(), e.errors.end(), [&](const auto &f) { return f[1] == vm; });
                };
                const bool errors = failedHere(n);
                c.ran = e.ended.count(n) > 0 || (e.begun.count(n) > 0 && errors);
                c.passed = e.ended.count(n) > 0 && e.ended.at(n) && !errors;
                if (!c.ran)
                {
                    c.note = !note.empty()    ? note
                             : e.vms.count(n) ? "the VM was created but did not finish compiling"
                                              : "the VM was not created";
                    for (const auto &other : names(host.report))
                        if (other != n && failedHere(other))
                        {
                            c.note = "not reached: " + other + " failed to compile first; " + c.note;
                            break;
                        }
                }
                if (!c.ran)
                    checking.note(n + ": " + c.note);
                result.contexts.push_back(c);
            }
            if (!e.errors.empty())
                checking.fail(std::to_string(e.errors.size()) + " script error(s)");
            for (const auto &f : e.errors)
            {
                // error, vm, line, column, full path, relative path, compiler file name, message, source line
                Diagnostic d{f[1]};
                d.line = std::atoi(f[2].c_str());
                d.column = std::atoi(f[3].c_str());
                d.message = f[7];
                d.source = f[8];
                fs::path path = f[4].empty() ? fs::path() : fromText(f[4]);
                if (!install.link.empty() && inside(path, install.link))
                    path = w->root / path.lexically_relative(install.link);
                if (path.empty() && !f[5].empty() && fs::is_regular_file(w->root / fromText(f[5]), ec))
                    path = w->root / fromText(f[5]);
                if (path.empty())
                    path = fromText(f[5].empty() ? f[6] : f[5]);
                d.path = path.is_absolute() && inside(path, ws) ? path.lexically_normal().lexically_relative(ws) : path;
                result.diagnostics.push_back(std::move(d));
            }
        }
    }
    fs::remove_all(job, ec);
    if (!problems.empty() && result.failure.empty())
    {
        result.failure = "Restore incomplete: " + problems.front();
        if (problems.size() > 1)
            result.failure += " (+" + std::to_string(problems.size() - 1) + " more)";
    }
    return result;
}

namespace
{
constexpr const char *realms[] = {"SERVER", "CLIENT", "UI"};
}
// Tri-state condition: 1 true, 0 false, -1 undecided (names a symbol that is not a realm).
int realm_condition(const std::string &expr, const std::string &realm)
{
    std::size_t p = 0;
    std::function<int()> orExpr, andExpr, unary;
    auto skip = [&] { while (p < expr.size() && std::isspace((unsigned char)expr[p])) ++p; };
    unary = [&]() -> int {
        skip();
        if (p < expr.size() && expr[p] == '!') { ++p; const int v = unary(); return v < 0 ? v : !v; }
        if (p < expr.size() && expr[p] == '(') { ++p; const int v = orExpr(); skip(); if (p < expr.size() && expr[p] == ')') ++p; return v; }
        const auto s = p;
        while (p < expr.size() && (std::isalnum((unsigned char)expr[p]) || expr[p] == '_')) ++p;
        const auto name = expr.substr(s, p - s);
        if (name.empty()) return -1;
        if (name == "true" || name == "false") return name == "true";
        return std::any_of(std::begin(realms), std::end(realms), [&](const char *r) { return name == r; })
                   ? int(name == realm) : -1;
    };
    andExpr = [&]() -> int {
        int v = unary();
        for (skip(); expr.compare(p, 2, "&&") == 0; skip()) { p += 2; const int r = unary(); v = (v == 0 || r == 0) ? 0 : (v < 0 || r < 0) ? -1 : 1; }
        return v;
    };
    orExpr = [&]() -> int {
        int v = andExpr();
        for (skip(); expr.compare(p, 2, "||") == 0; skip()) { p += 2; const int r = andExpr(); v = (v == 1 || r == 1) ? 1 : (v < 0 || r < 0) ? -1 : 0; }
        return v;
    };
    const int v = orExpr();
    skip();
    return p == expr.size() ? v : -1;
}
// Lines without comments and string bodies, and which realm VM compiles each one.
RealmRows realm_rows(const std::string &text)
{
    RealmRows out;
    // strip comments and string bodies, keep line structure
    std::string code;
    code.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        const char c = text[i];
        if (c == '\r') // CRLF sources: '.' and '$' stop at a carriage return
            continue;
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '/')
            while (i < text.size() && text[i] != '\n')
                ++i;
        else if (c == '/' && i + 1 < text.size() && text[i + 1] == '*')
        {
            for (i += 2; i + 1 < text.size() && !(text[i] == '*' && text[i + 1] == '/'); ++i)
                if (text[i] == '\n')
                    code += '\n';
            ++i;
            continue;
        }
        else if (c == '"' || c == '\'')
        {
            code += c;
            const bool verbatim = c == '"' && i > 0 && text[i - 1] == '@';
            for (++i; i < text.size() && text[i] != c; ++i)
            {
                if (text[i] == '\\' && !verbatim)
                    ++i;
                else if (text[i] == '\n')
                    code += '\n';
            }
        }
        if (i < text.size())
            code += text[i];
    }
    auto &rows = out.rows;
    for (std::size_t at = 0; at <= code.size();)
    {
        auto eol = code.find('\n', at);
        if (eol == std::string::npos)
            eol = code.size();
        rows.push_back(code.substr(at, eol - at));
        at = eol + 1;
    }
    static const std::regex directive(R"(^\s*#\s*(if|elseif|else|endif)\b(.*)$)");
    out.directive.resize(rows.size());
    std::vector<std::pair<std::string, std::string>> found(rows.size()); // keyword and condition
    for (std::size_t n = 0; n < rows.size(); ++n)
        if (std::smatch m; std::regex_search(rows[n], m, directive))
        {
            out.directive[n] = true;
            found[n] = {m[1].str(), m[2].str()};
        }
    for (std::size_t r = 0; r < std::size(realms); ++r)
    {
        struct Frame { int state; bool taken, undecided; int line; }; // current branch; some branch true; some undecided
        std::vector<Frame> stack;
        out.state[r].assign(rows.size(), 1);
        for (std::size_t n = 0; n < rows.size(); ++n)
        {
            const int outer = stack.empty() ? 1 : stack.back().state;
            out.state[r][n] = static_cast<signed char>(outer);
            if (!out.directive[n])
                continue;
            const auto &[kind, condition] = found[n];
            if (kind == "if")
            {
                const int v = outer == 0 ? 0 : outer < 0 ? -1 : realm_condition(condition, realms[r]);
                stack.push_back({v, v == 1, v < 0, int(n + 1)});
            }
            else if (stack.empty())
            {
                if (r == 0)
                    out.issues.push_back({int(n + 1), "#" + kind + " without #if", false});
            }
            else
            {
                auto &f = stack.back();
                const int parent = stack.size() > 1 ? stack[stack.size() - 2].state : 1;
                if (kind == "endif")
                    stack.pop_back();
                else
                {
                    f.state = parent == 0 || f.taken         ? 0
                              : parent < 0 || f.undecided    ? -1
                              : kind == "else"               ? 1
                                                             : realm_condition(condition, realms[r]);
                    f.taken = f.taken || f.state == 1;
                    f.undecided = f.undecided || f.state < 0;
                }
            }
        }
        if (!stack.empty() && r == 0)
            out.issues.push_back({stack.back().line, "#if without #endif", true});
    }
    return out;
}

// What may stand before a name in a declaration: the words, brackets and spaces of a type.
static bool type_text(std::string_view text, std::string_view others)
{
    return std::all_of(text.begin(), text.end(), [&](const unsigned char c) {
        return std::isalnum(c) || std::isspace(c) || c == '_' || others.find(char(c)) != std::string_view::npos;
    });
}

// "function name(" with at most a return type before it. Read by hand, because a pattern with 2 open-ended parts
// next to each other takes too long for std::regex on a long row, which then throws.
static bool defines_function(const std::string &row)
{
    static const std::regex named(R"(^function\s+\w+\s*\()");
    for (auto at = row.find("function"); at != std::string::npos; at = row.find("function", at + 1))
        if (at == 0 || std::isspace(static_cast<unsigned char>(row[at - 1])))
            return type_text(std::string_view(row).substr(0, at), "<>,:[]") &&
                   std::regex_search(row.begin() + std::ptrdiff_t(at), row.end(), named);
    return false;
}

// "type s" or "type s = value": a member or variable that is named s.
static bool declares_s(const std::string &row)
{
    std::string_view text = std::string_view(row).substr(0, row.find('='));
    const auto trim = [&] {
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
            text.remove_suffix(1);
    };
    trim();
    if (text.empty() || text.back() != 's')
        return false;
    text.remove_suffix(1);
    const auto before = text.size();
    trim();
    return text.size() < before && !text.empty() && text.back() != '<' && text.back() != ',' && text.back() != '[' &&
           type_text(text, "<>,[]");
}

// The original lines, for a report.
static std::vector<std::string> source_rows(const std::string &text)
{
    std::vector<std::string> source;
    for (std::size_t at = 0; at <= text.size();)
    {
        auto eol = text.find('\n', at);
        if (eol == std::string::npos)
            eol = text.size();
        source.push_back(text.substr(at, eol - at - (eol > at && text[eol - 1] == '\r')));
        at = eol + 1;
    }
    return source;
}

// Mirrors what the game's compiler refuses
// before it runs anything, per realm VM: a global declaration after that realm's first function ("Global
// declarations must be before all other functions") and unbalanced #if/#endif. Realms are the compiler's own
// preprocessor symbols; a condition naming any other symbol is not decided here and its block is skipped.
std::vector<Diagnostic> check_structure(const std::string &text, const std::filesystem::path &path)
{
    const auto split = realm_rows(text);
    const auto &rows = split.rows;
    const auto source = source_rows(text);
    static const std::regex global_decl(R"(^\s*global\s+(\w+))");
    // A file without the "untyped" directive is compiled typed: the script slot table of an entity (.s) is a var
    // there, and the compiler refuses to index a var. A file that declares its own member named s is left alone.
    static const std::regex untyped_directive(R"(^\s*untyped\b)");
    static const std::regex slot_index(R"([\w)\]]\s*\.\s*s\s*[.\[])");
    const bool typed = std::none_of(rows.begin(), rows.end(), [&](const std::string &row) {
        return std::regex_search(row, untyped_directive) || declares_s(row);
    });
    std::vector<Diagnostic> found;
    for (std::size_t r = 0; r < std::size(realms); ++r)
    {
        const std::string realm = realms[r];
        int depth = 0, first_function = 0;
        for (std::size_t n = 0; n < rows.size(); ++n)
        {
            const auto &row = rows[n];
            std::smatch m;
            if (split.directive[n])
            {
                if (r == 0)
                    for (const auto &issue : split.issues)
                        if (!issue.open && issue.line == int(n + 1))
                            found.push_back({"", path, issue.line, 1, issue.message, source[n]});
                continue;
            }
            if (split.state[r][n] != 1)
                continue;
            if (depth == 0)
            {
                if (std::regex_search(row, m, global_decl))
                {
                    if (first_function)
                        found.push_back({realm, path, int(n + 1), int(row.find("global")) + 1,
                                         "Global declarations must be before all other functions (first function at line " +
                                             std::to_string(first_function) + ")",
                                         source[n]});
                }
                else if (!first_function && defines_function(row))
                    first_function = int(n + 1);
            }
            if (typed && std::regex_search(row, m, slot_index))
                found.push_back({realm, path, int(n + 1), int(m.position(0)) + 2,
                                 "May not index into type \"var\": the .s slot table of an entity needs an untyped "
                                 "file; keep the value in a typed variable, struct member or callback capture",
                                 source[n]});
            for (const char c : row)
                depth += c == '{' ? 1 : c == '}' ? -1 : 0;
            if (depth < 0)
                depth = 0;
        }
        if (r == 0)
            for (const auto &issue : split.issues)
                if (issue.open)
                    found.push_back({"", path, issue.line, 1, issue.message, source[std::size_t(issue.line) - 1]});
    }
    return found;
}

namespace
{
struct Word
{
    std::string_view text; // a name, or 1 other character
    std::size_t row = 0, column = 0;
    bool name = false;
};

// The names and signs of the lines that are not directives, without comments and string bodies.
std::vector<Word> words_of(const RealmRows &split)
{
    std::vector<Word> out;
    for (std::size_t n = 0; n < split.rows.size(); ++n)
    {
        if (split.directive[n])
            continue;
        const std::string_view row = split.rows[n];
        for (std::size_t at = 0; at < row.size();)
        {
            const auto word = [&](std::size_t i) {
                return i < row.size() && (std::isalnum(static_cast<unsigned char>(row[i])) || row[i] == '_');
            };
            auto end = at + 1;
            if (word(at))
                while (word(end))
                    ++end;
            if (word(at) || !std::isspace(static_cast<unsigned char>(row[at])))
                out.push_back({row.substr(at, end - at), n, at,
                               word(at) && !std::isdigit(static_cast<unsigned char>(row[at]))});
            at = end;
        }
    }
    return out;
}

struct Enum
{
    std::set<std::string, std::less<>> members;
    std::string place; // where it was first declared
};
using Enums = std::map<std::string, Enum, std::less<>>;
} // namespace

// The game runs a script that reads a member an enum does not have, and the script then fails at that line. What an
// enum has is taken from all files together, as each side sees them: a global enum holds for every file of the side,
// any other only for its own file. A member or declaration in an undecided #if counts as there.
std::vector<Diagnostic> check_enums(const std::vector<ScriptFile> &files)
{
    struct Read
    {
        RealmRows split;
        std::vector<Word> words;
        std::array<Enums, std::size(realms)> own;
    };
    std::vector<Read> all(files.size());
    std::array<Enums, std::size(realms)> shared;
    const auto on_side = [](const ScriptFile &file, std::size_t r) { return !file.contexts || file.contexts >> r & 1; };
    for (std::size_t f = 0; f < files.size(); ++f)
    {
        auto &one = all[f];
        one.split = realm_rows(files[f].text);
        one.words = words_of(one.split);
        const auto &words = one.words;
        for (std::size_t i = 0; i + 2 < words.size(); ++i)
        {
            if (words[i].text != "enum" || !words[i + 1].name || words[i + 2].text != "{")
                continue;
            const bool global = i && words[i - 1].text == "global";
            const auto &name = words[i + 1];
            std::array<Enum *, std::size(realms)> into{};
            for (std::size_t r = 0; r < std::size(realms); ++r)
                if (on_side(files[f], r) && one.split.state[r][name.row] != 0)
                {
                    into[r] = &(global ? shared : one.own)[r][std::string(name.text)];
                    if (into[r]->place.empty())
                        into[r]->place = files[f].path.filename().string() + ":" + std::to_string(name.row + 1);
                }
            for (i += 3; i < words.size() && words[i].text != "}"; ++i)
            {
                const auto &before = words[i - 1];
                if (words[i].name && (before.text == "{" || before.text == "," || (before.row != words[i].row && before.text != "=")))
                    for (std::size_t r = 0; r < std::size(realms); ++r)
                        if (into[r] && one.split.state[r][words[i].row] != 0)
                            into[r]->members.emplace(words[i].text);
            }
        }
    }
    std::vector<Diagnostic> found;
    for (std::size_t f = 0; f < files.size(); ++f)
    {
        const auto &one = all[f];
        const auto &words = one.words;
        std::vector<std::string> source; // original lines, filled when 1 is needed
        std::size_t block = 0;           // first row of the outermost block
        int depth = 0;
        for (std::size_t i = 0; i < words.size(); ++i)
        {
            if (words[i].text == "{" && !depth++)
                block = words[i].row;
            else if (words[i].text == "}" && depth)
                --depth;
            if (i + 2 >= words.size() || !words[i].name || words[i + 1].text != "." || !words[i + 2].name ||
                (i && words[i - 1].text == ".") || (i + 3 < words.size() && words[i + 3].text == "("))
                continue;
            const auto &name = words[i], &member = words[i + 2];
            std::string sides, place;
            for (std::size_t r = 0; r < std::size(realms); ++r)
            {
                if (!on_side(files[f], r) || one.split.state[r][name.row] == 0)
                    continue;
                const auto own = one.own[r].find(name.text);
                const auto global = shared[r].find(name.text);
                const Enum *known = own != one.own[r].end() ? &own->second : global != shared[r].end() ? &global->second : nullptr;
                if (!known || known->members.contains(member.text))
                    continue;
                sides += (sides.empty() ? "" : ", ") + std::string(realms[r]);
                place = known->place;
            }
            if (sides.empty())
                continue;
            if (source.empty())
                source = source_rows(files[f].text);
            // Code that asks for the member first, "MEMBER" in name, in the same function is fine.
            const std::regex asks("\"" + std::string(member.text) + "\"\\s+in\\s+" + std::string(name.text) + "\\b");
            bool asked = false;
            for (auto n = depth ? block : member.row; n <= member.row && n < source.size() && !asked; ++n)
                asked = std::regex_search(source[n], asks);
            if (!asked)
                found.push_back({sides, files[f].path, int(member.row + 1), int(member.column + 1),
                                 "The enum " + std::string(name.text) + " (" + place + ") has no " + std::string(member.text),
                                 member.row < source.size() ? source[member.row] : ""});
        }
    }
    return found;
}

} // namespace rsr::rewire

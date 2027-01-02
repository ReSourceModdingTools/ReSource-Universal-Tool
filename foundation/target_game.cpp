#include "target_game.hpp"
#include "core.hpp"
#include "map_vpk_source.hpp"
#include "job_log.hpp"
#include "replace_file.hpp"
#include "runtime_settings.hpp"
#include "rapidjson/document.h"
#include "rapidjson/stringbuffer.h"
#include "rapidjson/writer.h"
#include <windows.h>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <set>
#include <utility>
namespace rsr::map
{
std::shared_ptr<const rapidjson::Document> settings_now(); // modules/ReBuild/map_vpk_source.cpp
}
namespace rsr::target_games
{
namespace
{
namespace fs = std::filesystem;
constexpr const wchar_t *kVariable = L"RUT_BUILD_GAME";
thread_local std::wstring pinned;
std::mutex hold_mutex;
std::set<const void *> holders;
std::wstring held_game;

std::string text_of(const rapidjson::Value &v, const char *key)
{
    return v.IsObject() && v.HasMember(key) && v[key].IsString() ? v[key].GetString() : std::string{};
}
std::vector<std::string> list_of(const rapidjson::Value &v, const char *key)
{
    std::vector<std::string> out;
    if (v.IsObject() && v.HasMember(key) && v[key].IsArray())
        for (const auto &e : v[key].GetArray())
            if (e.IsString() && e.GetStringLength())
                out.emplace_back(e.GetString(), e.GetStringLength());
    return out;
}
std::string bytes_of(const fs::path &file)
{
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
fs::path from_utf8(const std::string &s)
{
    return fs::path(std::u8string(s.begin(), s.end()));
}
std::string utf8(const std::wstring &s)
{
    const auto u = fs::path(s).u8string();
    return {u.begin(), u.end()};
}
std::wstring variable(const wchar_t *name)
{
    std::wstring out(GetEnvironmentVariableW(name, nullptr, 0), L'\0');
    if (!out.empty())
        out.resize(GetEnvironmentVariableW(name, out.data(), DWORD(out.size())));
    return out;
}
struct Stamp
{
    std::uint64_t size = 0, written = 0;
    bool operator==(const Stamp &) const = default;
};
// The game whose text stands in this file.
const Target *in_file(const fs::path &file, const std::vector<const Target *> &games)
{
    WIN32_FILE_ATTRIBUTE_DATA facts{};
    if (!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &facts) ||
        facts.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        return nullptr;
    const Stamp now{std::uint64_t(facts.nFileSizeHigh) << 32 | facts.nFileSizeLow,
                    std::uint64_t(facts.ftLastWriteTime.dwHighDateTime) << 32 | facts.ftLastWriteTime.dwLowDateTime};
    static std::mutex mutex;
    static std::map<fs::path, std::pair<Stamp, const Target *>> known;
    const std::lock_guard lock(mutex);
    if (const auto at = known.find(file); at != known.end() && at->second.first == now)
        return at->second.second;
    const auto bytes = bytes_of(file);
    const Target *found = nullptr;
    for (const auto *game : games)
        if (std::any_of(game->text.begin(), game->text.end(), [&](const auto &t) { return bytes.find(t) != bytes.npos; }))
        {
            if (found) // text of 2 games tells nothing
            {
                found = nullptr;
                break;
            }
            found = game;
        }
    known[file] = {now, found};
    return found;
}
std::wstring own() // what counts before the settings
{
    if (!pinned.empty())
        return pinned;
    {
        const std::lock_guard lock(hold_mutex);
        if (!holders.empty() && !held_game.empty())
            return held_game;
    }
    return variable(kVariable);
}
struct Saved
{
    std::string id, folder;
    std::map<std::string, std::string> folders;
};
Saved read_saved()
{
    Saved out;
    const auto file = map::settings_now();
    if (!file->IsObject())
        return out;
    out.id = text_of(*file, "game");
    if (file->HasMember("dependencies"))
        out.folder = text_of((*file)["dependencies"], "gamePaks");
    if (file->HasMember("games") && (*file)["games"].IsObject())
        for (auto it = (*file)["games"].MemberBegin(); it != (*file)["games"].MemberEnd(); ++it)
            if (it->value.IsString() && it->value.GetStringLength())
                out.folders[it->name.GetString()] = it->value.GetString();
    return out;
}
Choice from_token(const std::wstring &token)
{
    if (const auto *game = find(utf8(token)))
    {
        const auto folders = saved_folders();
        const auto at = folders.find(game->id);
        return {game, at == folders.end() ? fs::path{} : map::normalize_game_install(from_utf8(at->second))};
    }
    const auto folder = map::normalize_game_install(token);
    return {recognise(folder), folder};
}
}
const std::vector<Target> &all()
{
    static const auto list = [] {
        std::vector<Target> out;
        rapidjson::Document d;
        d.Parse(bytes_of(profile_path("target-games.json")).c_str());
        if (d.HasParseError() || !d.IsObject() || !d.HasMember("games") || !d["games"].IsArray())
            return out;
        for (const auto &g : d["games"].GetArray())
        {
            Target t{text_of(g, "id"),          text_of(g, "label"),     text_of(g, "profile"),
                     list_of(g, "aliases"), list_of(g, "files"), list_of(g, "text"), {}};
            if (g.IsObject() && g.HasMember("discovery") && g["discovery"].IsObject())
            {
                rapidjson::StringBuffer buffer;
                rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
                g["discovery"].Accept(writer);
                t.discovery = buffer.GetString();
            }
            if (!t.id.empty() && !t.label.empty())
                out.push_back(std::move(t));
        }
        return out;
    }();
    return list;
}
const Target *find(std::string_view name)
{
    const auto same = [&](const std::string &known) {
        return known.size() == name.size() && !_strnicmp(known.data(), name.data(), name.size());
    };
    for (const auto &game : all())
        if (same(game.id) || same(game.label) || std::any_of(game.aliases.begin(), game.aliases.end(), same))
            return &game;
    return nullptr;
}
const Target *recognise(const fs::path &folder)
{
    if (folder.empty())
        return nullptr;
    static std::mutex mutex;
    static std::map<fs::path, std::pair<ULONGLONG, const Target *>> recent;
    const auto now = GetTickCount64();
    {
        const std::lock_guard lock(mutex);
        if (const auto at = recent.find(folder); at != recent.end() && now - at->second.first < 1000)
            return at->second.second;
    }
    std::vector<std::pair<std::string, std::vector<const Target *>>> files; // each file once, in the order of the data
    for (const auto &game : all())
        for (const auto &file : game.files)
        {
            auto at = std::find_if(files.begin(), files.end(), [&](const auto &f) { return f.first == file; });
            if (at == files.end())
                at = files.insert(files.end(), {file, {}});
            at->second.push_back(&game);
        }
    const Target *found = nullptr;
    for (const auto &[file, games] : files)
        if ((found = in_file(folder / from_utf8(file), games)))
            break;
    const std::lock_guard lock(mutex);
    recent[folder] = {now, found};
    return found;
}
Choice choose(std::string_view id, const std::string &folder_in_use)
{
    const auto *wanted = find(id);
    if (folder_in_use.empty())
        return {wanted, {}};
    const auto folder = map::normalize_game_install(from_utf8(folder_in_use));
    if (const auto *found = recognise(folder))
        return {found, folder};
    std::error_code ec;
    return {fs::is_directory(folder, ec) ? nullptr : wanted, folder};
}
Choice saved()
{
    const auto s = read_saved();
    return choose(s.id, s.folder);
}
Choice current()
{
    const auto token = own();
    return token.empty() ? saved() : from_token(token);
}
fs::path folder()
{
    if (const auto token = own(); !token.empty())
        return fs::path(token).is_absolute() ? map::normalize_game_install(token) : from_token(token).folder;
    const auto s = read_saved();
    return s.folder.empty() ? fs::path{} : map::normalize_game_install(from_utf8(s.folder));
}
std::map<std::string, std::string> saved_folders()
{
    return read_saved().folders;
}
std::wstring token()
{
    if (auto given = own(); !given.empty())
        return given;
    const auto s = read_saved();
    return from_utf8(s.folder.empty() ? s.id : s.folder).wstring();
}
std::wstring child_environment()
{
    std::wstring out;
    const auto game = token();
    const std::wstring name = std::wstring(kVariable) + L"=";
    std::vector<std::wstring> entries;
    if (wchar_t *block = GetEnvironmentStringsW())
    {
        for (const wchar_t *p = block; *p; p += wcslen(p) + 1)
            if (_wcsnicmp(p, name.c_str(), name.size()))
                entries.emplace_back(p);
        FreeEnvironmentStringsW(block);
    }
    if (!game.empty())
        entries.push_back(name + game);
    // Windows wants the block sorted by name.
    std::stable_sort(entries.begin(), entries.end(), [](const std::wstring &a, const std::wstring &b) {
        const auto key = [](const std::wstring &e) { return int(e.find(L'=', 1) == e.npos ? e.size() : e.find(L'=', 1)); };
        return CompareStringOrdinal(a.c_str(), key(a), b.c_str(), key(b), TRUE) == CSTR_LESS_THAN;
    });
    for (const auto &entry : entries)
        out.append(entry).push_back(L'\0');
    out.push_back(L'\0');
    return out;
}
Pin::Pin(std::wstring token) : before_(std::exchange(pinned, std::move(token)))
{
}
Pin::~Pin()
{
    pinned = std::move(before_);
}
void hold(const void *owner)
{
    auto game = token();
    const std::lock_guard lock(hold_mutex);
    if (holders.empty())
        held_game = std::move(game);
    holders.insert(owner);
}
void release(const void *owner)
{
    const std::lock_guard lock(hold_mutex);
    holders.erase(owner);
}
bool held()
{
    const std::lock_guard lock(hold_mutex);
    return !holders.empty();
}
Choice holding(const fs::path &file)
{
    for (auto at = file; !at.empty() && at != at.parent_path(); at = at.parent_path())
        if (const auto *game = recognise(at))
            return {game, at};
    return {};
}
fs::path here(const fs::path &file)
{
    const auto chosen = current();
    const auto owner = holding(file);
    if (!owner.game || chosen.folder.empty() || owner.game == chosen.game)
        return file;
    return chosen.folder / file.lexically_relative(owner.folder);
}
const Target *made_for(const fs::path &document)
{
    rapidjson::Document d;
    d.Parse(bytes_of(document).c_str());
    if (d.HasParseError() || !d.IsObject())
        return nullptr;
    if (const auto *game = find(text_of(d, "game")))
        return game;
    for (const auto &file : list_of(d, "providers"))
        if (const auto owner = holding(from_utf8(file)); owner.game)
            return owner.game;
    return nullptr;
}
std::size_t mark(const fs::path &document, const Target &game)
{
    rapidjson::Document d;
    d.Parse(bytes_of(document).c_str());
    if (d.HasParseError() || !d.IsObject())
        throw Error("Cannot read " + path_text(document, false));
    auto &memory = d.GetAllocator();
    d.RemoveMember("game");
    d.AddMember("game", rapidjson::Value(game.id.c_str(), memory), memory);
    std::size_t missing = 0;
    if (d.HasMember("providers") && d["providers"].IsArray())
    {
        rapidjson::Value kept(rapidjson::kArrayType);
        for (const auto &file : list_of(d, "providers"))
        {
            const auto from = from_utf8(file), to = here(from);
            std::error_code ec;
            if (to != from && !fs::is_regular_file(to, ec))
                ++missing;
            else
                kept.PushBack(rapidjson::Value((to == from ? file : path_text(to)).c_str(), memory), memory);
        }
        d["providers"] = std::move(kept);
    }
    rapidjson::StringBuffer out;
    rapidjson::Writer<rapidjson::StringBuffer> writer(out);
    d.Accept(writer);
    replace_file(document, {reinterpret_cast<const std::uint8_t *>(out.GetString()), out.GetSize()});
    return missing;
}
std::string told()
{
    const auto choice = current();
    return choice.folder.empty() ? std::string{}
                                 : "Game: " + (choice.game ? choice.game->label + ", " : std::string{}) + path_text(choice.folder, false);
}
void tell()
{
    if (const auto text = told(); !text.empty())
        job_log::info(text);
}
void say()
{
    static std::once_flag once;
    std::call_once(once, [] {
        if (GetEnvironmentVariableW(L"RUT_SAY_GAME", nullptr, 0) > 1)
            if (const auto text = told(); !text.empty())
                std::cerr << text << std::endl;
    });
}
}

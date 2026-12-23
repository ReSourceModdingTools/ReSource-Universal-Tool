#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "live_content_core.hpp"
#include <windows.h>
#include <algorithm>
#include <bit>
#include <cctype>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include "foundation/guid.hpp"
#include "vendor/rapidjson/document.h"
#include "vendor/rapidjson/error/en.h"
#include "vendor/rapidjson/prettywriter.h"
#include "vendor/rapidjson/stringbuffer.h"

namespace live
{
namespace
{
using Bytes = std::vector<std::uint8_t>;
constexpr std::string_view sidecarSuffix = ".asset.json";

std::wstring wide(std::string_view utf8)
{
    const auto size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), nullptr, 0);
    std::wstring out(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), out.data(), size);
    return out;
}
fs::path pathOf(std::string_view utf8)
{
    return fs::path(wide(utf8));
}
std::string readText(const fs::path &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("cannot open " + text(path));
    std::ostringstream out;
    out << in.rdbuf();
    auto value = out.str();
    if (value.starts_with("\xEF\xBB\xBF"))
        value.erase(0, 3);
    return value;
}
void parseJson(rapidjson::Document &out, const fs::path &path)
{
    const auto value = readText(path);
    out.Parse<rapidjson::kParseCommentsFlag | rapidjson::kParseTrailingCommasFlag>(value.data(), value.size());
    if (out.HasParseError())
        throw std::runtime_error(text(path) + " is not valid JSON at byte " + std::to_string(out.GetErrorOffset()) +
                                 ": " + rapidjson::GetParseError_En(out.GetParseError()));
    if (!out.IsObject())
        throw std::runtime_error(text(path) + " does not hold a JSON object");
}

struct Hash // FNV-1a
{
    std::uint64_t value = 0xcbf29ce484222325;
    void add(const void *data, std::size_t size)
    {
        for (auto at = static_cast<const std::uint8_t *>(data); size--; ++at)
            value = (value ^ *at) * 0x100000001b3;
    }
    void add(std::string_view text)
    {
        add(text.data(), text.size());
        add("", 1); // the end of the text, so that "ab","c" is not "a","bc"
    }
    void number(std::uint64_t n) { add(&n, sizeof(n)); }
};
std::string hex(std::uint64_t value)
{
    char out[17];
    std::snprintf(out, sizeof(out), "%016llx", value);
    return out;
}
template <class T> T get(const std::uint8_t *at)
{
    T value;
    std::memcpy(&value, at, sizeof(value));
    return value;
}
// Moves a finished file to its place. When another running game was faster, its file is the same.
void publish(const fs::path &from, const fs::path &to)
{
    std::error_code error, ignored;
    fs::rename(from, to, error);
    if (!error)
        return;
    fs::remove(from, ignored);
    if (!fs::is_regular_file(to, ignored))
        throw std::runtime_error("cannot write " + text(to) + ": " + error.message());
}
// The stream files the packer writes beside a package when an asset needs them.
constexpr struct
{
    const char *field, *extension;
} streamFiles[] = {{"streamFileMandatory", ".starpak"}, {"streamFileOptional", ".opt.starpak"}};
// If the process that made this folder still runs.
bool inUse(const fs::path &work)
{
    const auto name = text(work.filename());
    const auto process = OpenProcess(SYNCHRONIZE, FALSE, DWORD(std::strtoul(name.c_str() + name.find('-') + 1, nullptr, 10)));
    if (!process)
        return GetLastError() == ERROR_ACCESS_DENIED;
    const bool runs = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    CloseHandle(process);
    return runs;
}
std::string extensionOf(std::string_view name)
{
    const auto slash = name.rfind('/');
    const auto dot = name.rfind('.');
    return dot == name.npos || (slash != name.npos && dot < slash) ? std::string() : std::string(name.substr(dot));
}
}

std::string lower(std::string_view value)
{
    std::string out(value);
    for (auto &c : out)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
std::string text(const fs::path &path)
{
    const auto value = path.generic_u8string();
    return {reinterpret_cast<const char *>(value.data()), value.size()};
}
std::string gameName(std::string_view name)
{
    const auto slash = [](char c) { return c == '/' || c == '\\'; };
    if (name.size() > 2 && slash(name[0]) && slash(name[1]))
        if (const auto end = name.find_first_of("/\\", 2); end != name.npos)
            name.remove_prefix(end + 1);
    std::string out;
    out.reserve(name.size());
    for (std::size_t i = 0; i < name.size(); ++i)
    {
        if (!slash(name[i]))
            out += char(std::tolower(static_cast<unsigned char>(name[i])));
        else if (out == ".")
            out.clear();
        else if (!out.empty() && out.back() != '/')
            out += '/';
    }
    return out;
}
bool matches(std::string_view pattern, std::string_view name)
{
    std::size_t p = 0, n = 0, star = pattern.npos, retry = 0;
    while (n < name.size())
    {
        if (p < pattern.size() && pattern[p] == '*')
        {
            star = p++;
            retry = n;
        }
        else if (p < pattern.size() && pattern[p] == name[n])
            ++p, ++n;
        else if (star != pattern.npos)
        {
            p = star + 1;
            n = ++retry;
        }
        else
            return false;
    }
    while (p < pattern.size() && pattern[p] == '*')
        ++p;
    return p == pattern.size();
}

std::map<std::string, std::string> readVdf(const fs::path &path, std::string_view header)
{
    const auto input = readText(path);
    std::map<std::string, std::string> out;
    std::string key;
    bool haveKey = false, inside = false;
    int depth = 0;
    const auto space = [&](std::size_t i) { return std::isspace(static_cast<unsigned char>(input[i])) != 0; };
    for (std::size_t i = 0; i < input.size();)
    {
        if (space(i))
        {
            ++i;
            continue;
        }
        if (input.compare(i, 2, "//") == 0)
        {
            i = std::min(input.find('\n', i), input.size());
            continue;
        }
        if (input[i] == '{' || input[i] == '}')
        {
            if (input[i++] == '{')
            {
                if (depth++ == 0)
                    inside = haveKey && lower(key) == header;
            }
            else if (--depth < 0)
                throw std::runtime_error(text(path) + " closes a brace that was not opened");
            haveKey = false;
            continue;
        }
        std::string token;
        if (input[i] == '"')
        {
            for (++i; i < input.size() && input[i] != '"'; ++i)
            {
                if (input[i] == '\\' && i + 1 < input.size() && (input[i + 1] == '"' || input[i + 1] == '\\'))
                    ++i;
                token += input[i];
            }
            if (i++ >= input.size())
                throw std::runtime_error(text(path) + " has text without a closing quote");
        }
        else
            while (i < input.size() && !space(i) && input[i] != '{' && input[i] != '}')
                token += input[i++];
        if (!haveKey)
        {
            key = std::move(token);
            haveKey = true;
            continue;
        }
        if (depth == 1 && inside)
            out.emplace(lower(key), std::move(token));
        haveKey = false;
    }
    if (depth)
        throw std::runtime_error(text(path) + " has a brace that is not closed");
    return out;
}

bool Config::isManaged(std::string_view name) const
{
    return std::any_of(managed.begin(), managed.end(), [&](const auto &pattern) { return matches(pattern, name); });
}
Config readConfig(const fs::path &path)
{
    rapidjson::Document json;
    parseJson(json, path);
    const auto fail = [&](const std::string &what) { throw std::runtime_error(text(path) + ": " + what); };
    const auto string = [&](const rapidjson::Value &from, const char *name) {
        const auto found = from.FindMember(name);
        if (found == from.MemberEnd() || !found->value.IsString())
            fail(std::string("\"") + name + "\" is missing or is not text");
        return std::string(found->value.GetString(), found->value.GetStringLength());
    };
    const auto strings = [&](const rapidjson::Value &from, const char *name) {
        const auto found = from.FindMember(name);
        if (found == from.MemberEnd() || !found->value.IsArray())
            fail(std::string("\"") + name + "\" is missing or is not a list");
        std::vector<std::string> out;
        for (const auto &item : found->value.GetArray())
        {
            if (!item.IsString())
                fail(std::string("\"") + name + "\" holds something that is not text");
            out.emplace_back(item.GetString(), item.GetStringLength());
        }
        return out;
    };
    if (string(json, "format") != "resource-live-content-v1")
        fail("the format is not resource-live-content-v1");
    Config out;
    out.packer = string(json, "packer");
    out.cache = string(json, "cache");
    out.roots = strings(json, "roots");
    for (const auto &pattern : strings(json, "managed"))
        out.managed.push_back(gameName(pattern));
    const auto types = json.FindMember("types");
    if (types == json.MemberEnd() || !types->value.IsArray())
        fail("\"types\" is missing or is not a list");
    for (const auto &row : types->value.GetArray())
    {
        if (!row.IsObject())
            fail("\"types\" holds something that is not an object");
        TypeRule rule{string(row, "type"), gameName(string(row, "folder")), string(row, "asset"), {}};
        for (const auto &extension : strings(row, "sources"))
            rule.sources.push_back(lower(extension));
        if (rule.folder.empty() || rule.type.empty())
            fail("a type has no name or no folder");
        if (rule.folder.back() != '/')
            rule.folder += '/';
        out.types.push_back(std::move(rule));
    }
    return out;
}

std::vector<Root> findRoots(const fs::path &game, const Config &config, const Log &log)
{
    std::vector<Root> out;
    const auto mods = game / "mods";
    std::error_code error;
    std::map<std::string, std::string> states;
    if (fs::is_regular_file(mods / "mods.vdf", error))
    {
        try
        {
            states = readVdf(mods / "mods.vdf", "modlist");
        }
        catch (const std::exception &problem)
        {
            log(std::string("the list of enabled mods could not be read, so no mod is used: ") + problem.what());
            return out;
        }
    }
    std::set<std::string> ids;
    fs::recursive_directory_iterator at(mods, fs::directory_options::skip_permission_denied, error), end;
    while (!error && at != end)
    {
        const auto &entry = *at;
        std::error_code ignored;
        if (entry.is_regular_file(ignored) && lower(text(entry.path().filename())) == "mod.vdf")
        {
            try
            {
                const auto info = readVdf(entry.path(), "mod");
                const auto id = info.find("id");
                if (id == info.end() || id->second.empty())
                    log(text(entry.path()) + " has no id, so this mod is not used");
                else
                {
                    auto unique = lower(id->second);
                    const auto state = states.find(unique);
                    std::replace(unique.begin(), unique.end(), '.', '_'); // as the SDK compares them
                    if (!ids.insert(unique).second)
                        log(text(entry.path()) + " has the id of another mod, so this one is not used");
                    else if (state == states.end() || std::atoi(state->second.c_str()) != 0)
                        out.push_back({id->second, entry.path().parent_path(), {}, true});
                }
            }
            catch (const std::exception &problem)
            {
                log(std::string("a mod is not used: ") + problem.what());
            }
        }
        at.increment(error);
    }
    if (error && fs::exists(mods))
        log("the mods folder could not be read completely: " + error.message());
    for (const auto &name : config.roots)
    {
        const auto path = (game / pathOf(name)).lexically_normal();
        std::error_code ignored;
        if (fs::is_directory(path, ignored))
            out.push_back({name, path, {}});
        else
            log("the extra folder " + name + " does not exist");
    }
    return out;
}
void scan(Root &root, const Log &log)
{
    root.files.clear();
    std::error_code error;
    fs::recursive_directory_iterator at(root.path, fs::directory_options::skip_permission_denied, error), end;
    while (!error && at != end)
    {
        std::error_code ignored;
        if (at->is_regular_file(ignored))
        {
            FileState state;
            state.size = at->file_size(ignored);
            state.time = at->last_write_time(ignored).time_since_epoch().count();
            state.path = text(at->path().lexically_relative(root.path));
            auto name = gameName(state.path);
            root.files.emplace(std::move(name), std::move(state));
        }
        at.increment(error);
    }
    if (error)
        log(root.id + " could not be read completely: " + error.message());
}

std::vector<LooseAsset> findAssets(const Config &config, const Root &root, const Log &log)
{
    std::map<std::string, LooseAsset> found;
    const auto ruleOf = [&](std::string_view name, auto &&accepts) {
        const TypeRule *best = nullptr;
        for (const auto &rule : config.types)
            if (name.starts_with(rule.folder) && accepts(rule) &&
                (!best || rule.folder.size() > best->folder.size()))
                best = &rule;
        return best;
    };
    for (const auto &[name, state] : root.files)
    {
        if (config.isManaged(name))
            continue;
        const auto extension = extensionOf(name);
        const auto stem = [&](std::size_t cut) {
            return std::pair(name.substr(0, name.size() - cut), state.path.substr(0, state.path.size() - cut));
        };
        if (extension == ".rpak")
        {
            const auto [key, path] = stem(extension.size());
            auto &asset = found[key];
            if (!asset.type.empty())
                log(root.id + ": " + state.path + " is used instead of the source file " + asset.source);
            asset = {key, {}, state.path, name, {}, true};
            continue;
        }
        if (name.ends_with(sidecarSuffix))
        {
            const auto [key, path] = stem(sidecarSuffix.size());
            auto &asset = found[key];
            if (asset.package)
                continue;
            try
            {
                rapidjson::Document json;
                parseJson(json, root.path / pathOf(state.path));
                const auto type = json.FindMember("_type");
                const auto rule = ruleOf(name, [](const TypeRule &) { return true; });
                std::string typeName = type != json.MemberEnd() && type->value.IsString() ? type->value.GetString()
                                       : rule                                             ? rule->type
                                                                                          : std::string();
                if (typeName.empty())
                    throw std::runtime_error("it has no \"_type\" and is not in the folder of a known type");
                const auto named = json.FindMember("_path");
                asset.key = key;
                asset.type = typeName;
                asset.path = named != json.MemberEnd() && named->value.IsString()
                                 ? named->value.GetString()
                                 : path + (rule && rule->type == typeName ? rule->asset : ".rpak");
                asset.sidecar = name;
            }
            catch (const std::exception &problem)
            {
                log(root.id + ": " + state.path + " is not used: " + problem.what());
                found.erase(key);
            }
            continue;
        }
        const auto rule = ruleOf(name, [&](const TypeRule &candidate) {
            return std::find(candidate.sources.begin(), candidate.sources.end(), extension) != candidate.sources.end();
        });
        if (!rule)
            continue;
        const auto [key, path] = stem(extension.size());
        auto &asset = found[key];
        if (asset.package)
        {
            log(root.id + ": " + asset.path + " is used instead of the source file " + state.path);
            continue;
        }
        asset.source = name;
        if (asset.sidecar.empty())
        {
            asset.key = key;
            asset.type = rule->type;
            asset.path = path + rule->asset;
        }
    }
    std::vector<LooseAsset> out;
    for (auto &[key, asset] : found)
        if (!asset.key.empty())
            out.push_back(std::move(asset));
    return out;
}
std::vector<LooseAsset> affected(const std::vector<LooseAsset> &assets, const Root &root,
                                 const std::set<std::string> &changed)
{
    std::vector<LooseAsset> out;
    for (const auto &asset : assets)
    {
        std::string described; // the text of its JSON files, which name the other files it is made from
        for (const auto &name : {asset.source, asset.sidecar})
            if (const auto file = root.files.find(name); file != root.files.end() && name.ends_with(".json"))
            {
                try
                {
                    described += lower(readText(root.path / pathOf(file->second.path)));
                }
                catch (const std::exception &)
                {
                    // It is being written; the change that ends the write comes here again.
                }
            }
        std::replace(described.begin(), described.end(), '\\', '/');
        for (const auto &name : changed)
        {
            const auto stem = name.substr(0, name.size() - extensionOf(name).size());
            const bool own = asset.package ? name == asset.source
                                           : name.size() > asset.key.size() && name.starts_with(asset.key) &&
                                                 name[asset.key.size()] == '.';
            if (own || (!stem.empty() && described.find(stem) != described.npos))
            {
                out.push_back(asset);
                break;
            }
        }
    }
    return out;
}

std::string fourcc(std::uint32_t type)
{
    std::string out(reinterpret_cast<const char *>(&type), 4);
    while (!out.empty() && !out.back())
        out.pop_back();
    return out;
}
bool PakInfo::compressed() const
{
    return flags & (1 << 8 | 1 << 9 | 1 << 15); // RTech, Oodle, Zstandard
}
bool PakInfo::needsModule() const
{
    return flags & 3;
}

namespace
{
constexpr std::size_t pakHeaderSize = 0x80, pakAssetSize = 0x50, createdOffset = 8;
constexpr std::uint32_t pakMagic = 0x6b615052, datatableType = 0x6c627464; // "RPak", "dtbl"

struct Place
{
    std::uint32_t page = 0, offset = 0;
};
class PakFile
{
  public:
    PakFile(const fs::path &path, bool write)
        : path_(path), file_(path, std::ios::binary | std::ios::in | (write ? std::ios::out : std::ios::openmode{}))
    {
        if (!file_)
            fail("it cannot be opened");
        file_.seekg(0, std::ios::end);
        size_ = std::uint64_t(file_.tellg());
    }
    [[noreturn]] void fail(const std::string &why) const { throw std::runtime_error(text(path_) + ": " + why); }
    Bytes read(std::uint64_t at, std::uint64_t count)
    {
        if (at > size_ || count > size_ - at)
            fail("it ends before the data it describes");
        Bytes out(count);
        file_.seekg(std::streamoff(at));
        if (count && !file_.read(reinterpret_cast<char *>(out.data()), std::streamsize(count)))
            fail("it cannot be read");
        return out;
    }
    void write(std::uint64_t at, std::uint64_t value)
    {
        file_.seekp(std::streamoff(at));
        if (!file_.write(reinterpret_cast<const char *>(&value), sizeof(value)).flush())
            fail("it cannot be written");
    }
    void addPage(std::uint64_t at, std::uint32_t size) { pages_.push_back({at, size}); }
    std::uint64_t resolve(Place place, std::uint64_t count) const
    {
        if (place.page >= pages_.size() || place.offset > pages_[place.page].size ||
            count > pages_[place.page].size - place.offset)
            fail("it points outside its pages");
        return pages_[place.page].at + place.offset;
    }
    Bytes at(Place place, std::uint64_t count) { return read(resolve(place, count), count); }
    // The rest of the page from this place.
    Bytes rest(Place place) { return at(place, pages_.at(checked(place.page)).size - std::uint64_t(place.offset)); }
    std::string string(Place place)
    {
        const auto page = pageBytes(place.page);
        if (place.offset > page->size())
            fail("it points outside its pages");
        const auto from = page->begin() + place.offset;
        const auto end = std::find(from, page->end(), std::uint8_t(0));
        if (end == page->end())
            fail("it holds text without an end");
        return std::string(from, end);
    }

  private:
    struct Page
    {
        std::uint64_t at;
        std::uint32_t size;
    };
    std::uint32_t checked(std::uint32_t page) const
    {
        if (page >= pages_.size())
            fail("it points outside its pages");
        return page;
    }
    const Bytes *pageBytes(std::uint32_t page)
    {
        const auto [found, added] = cache_.try_emplace(checked(page));
        if (added)
            found->second = read(pages_[page].at, pages_[page].size);
        return &found->second;
    }
    fs::path path_;
    std::fstream file_;
    std::uint64_t size_ = 0;
    std::vector<Page> pages_;
    std::map<std::uint32_t, Bytes> cache_;
};

// Column types of a Season 3 datatable and the bytes of 1 cell of each.
std::size_t cellSize(std::uint32_t type)
{
    switch (type)
    {
    case 0: // bool
    case 1: // int
    case 2: // float
        return 4;
    case 3: // vector
        return 12;
    case 4: // string
    case 5: // asset
    case 6: // asset without precache
        return 8;
    }
    return 0;
}
std::uint64_t datatableChecksum(PakFile &file, const Bytes &header)
{
    const auto columnCount = get<std::uint32_t>(header.data()), rowCount = get<std::uint32_t>(header.data() + 4);
    const auto stride = get<std::uint32_t>(header.data() + 0x20);
    constexpr std::size_t columnSize = 16;
    const auto columns = columnCount ? file.at(get<Place>(header.data() + 8), std::uint64_t(columnCount) * columnSize)
                                     : Bytes();
    const auto rows = rowCount ? file.at(get<Place>(header.data() + 0x10), std::uint64_t(rowCount) * stride) : Bytes();
    Hash hash;
    hash.number(columnCount);
    hash.number(rowCount);
    for (std::uint32_t c = 0; c < columnCount; ++c)
    {
        const auto column = columns.data() + c * columnSize;
        const auto type = get<std::uint32_t>(column + 8), offset = get<std::uint32_t>(column + 12);
        const auto size = cellSize(type);
        if (!size || offset > stride || size > stride - offset)
            file.fail("it has a datatable column the engine does not have");
        hash.add(file.string(get<Place>(column)));
        hash.number(type);
        for (std::uint32_t r = 0; r < rowCount; ++r)
        {
            const auto cell = rows.data() + std::size_t(r) * stride + offset;
            if (size == 8)
                hash.add(file.string(get<Place>(cell)));
            else
                hash.add(cell, size);
        }
    }
    return hash.value ? hash.value : 1; // 0 is a datatable without a checksum
}
}

PakInfo readPak(const fs::path &path, bool complete)
{
    PakFile file(path, false);
    const auto header = file.read(0, pakHeaderSize);
    if (get<std::uint32_t>(header.data()) != pakMagic)
        file.fail("it is not an RPAK");
    if (const auto version = get<std::uint16_t>(header.data() + 4); version != 8)
        file.fail("it is version " + std::to_string(version) + "; Season 3 loads version 8");
    PakInfo out;
    out.flags = get<std::uint16_t>(header.data() + 6);
    out.created = get<std::uint64_t>(header.data() + createdOffset);
    if (get<std::uint16_t>(header.data() + 0x50))
        file.fail("it is 1 part of a patched package; merge the parts first");
    if (out.compressed())
        return out; // its tables can only be read after it was decompressed

    const auto slabs = get<std::uint16_t>(header.data() + 0x4c), pages = get<std::uint16_t>(header.data() + 0x4e);
    const auto pointers = get<std::uint32_t>(header.data() + 0x54), assets = get<std::uint32_t>(header.data() + 0x58);
    const auto uses = get<std::uint32_t>(header.data() + 0x5c), dependents = get<std::uint32_t>(header.data() + 0x60);
    const auto streams = file.read(pakHeaderSize, get<std::uint16_t>(header.data() + 0x48));
    for (std::size_t from = 0; from < streams.size() && streams[from];)
    {
        const auto end = std::find(streams.begin() + std::ptrdiff_t(from), streams.end(), std::uint8_t(0));
        out.streams.emplace_back(streams.begin() + std::ptrdiff_t(from), end);
        from += out.streams.back().size() + 1;
    }
    std::uint64_t at = pakHeaderSize + get<std::uint16_t>(header.data() + 0x48) +
                       std::uint64_t(get<std::uint16_t>(header.data() + 0x4a)) + slabs * 16ull;
    const auto pageTable = file.read(at, pages * 12ull);
    at += pageTable.size() + pointers * 8ull;
    const auto assetTable = file.read(at, assets * std::uint64_t(pakAssetSize));
    at += assetTable.size();
    const auto useTable = file.read(at, uses * 8ull);
    at += useTable.size() + dependents * 4ull;
    for (std::uint32_t i = 0; i < pages; ++i)
    {
        const auto size = get<std::uint32_t>(pageTable.data() + i * 12 + 8);
        file.addPage(at, size);
        at += size;
    }
    std::vector<std::pair<std::uint64_t, std::uint64_t>> checksums;
    for (std::uint32_t i = 0; i < assets; ++i)
    {
        const auto entry = assetTable.data() + std::size_t(i) * pakAssetSize;
        PakAsset asset{get<std::uint64_t>(entry), get<std::uint32_t>(entry + 0x4c), get<std::uint32_t>(entry + 0x48),
                       {}};
        const auto first = get<std::uint32_t>(entry + 0x38), count = get<std::uint32_t>(entry + 0x40);
        if (count && (first > uses || count > uses - first))
            file.fail("an asset uses entries that are not there");
        for (std::uint32_t u = 0; u < count; ++u)
            asset.uses.push_back(
                get<std::uint64_t>(file.at(get<Place>(useTable.data() + (std::size_t(first) + u) * 8), 8).data()));
        if (complete && asset.type == datatableType)
        {
            constexpr std::uint64_t headerSize = 0x28, checksumOffset = 0x18;
            const auto place = get<Place>(entry + 0x10);
            const auto table = file.at(place, headerSize);
            if (!get<std::uint64_t>(table.data() + checksumOffset))
                checksums.emplace_back(file.resolve(place, headerSize) + checksumOffset,
                                       datatableChecksum(file, table));
        }
        out.assets.push_back(std::move(asset));
    }
    if (!checksums.empty())
    {
        PakFile target(path, true);
        for (const auto &[where, value] : checksums)
            target.write(where, value);
        out.checksums = checksums.size();
    }
    return out;
}
void setCreated(const fs::path &path, std::uint64_t created)
{
    PakFile(path, true).write(createdOffset, created);
}

Plan plan(const std::vector<const PakInfo *> &paks, const TypeOf &typeOf, const IsLive &isLive, bool nothingInUse)
{
    Plan out;
    out.problems.resize(paks.size());
    std::map<std::uint64_t, std::set<std::size_t>> holders;
    for (std::size_t i = 0; i < paks.size(); ++i)
        for (const auto &asset : paks[i]->assets)
        {
            const auto type = typeOf(asset.type);
            const auto name = fourcc(asset.type);
            if (!type.registered)
                out.problems[i].push_back(
                    {asset.guid, Problem::Kind::type, "this game does not register the type " + name});
            else if (type.version != asset.version)
                out.problems[i].push_back({asset.guid, Problem::Kind::type,
                                           "it is " + name + " version " + std::to_string(asset.version) +
                                               " and this game loads version " + std::to_string(type.version)});
            else if (!nothingInUse && !type.swapsLive() && isLive(asset.guid))
                out.problems[i].push_back({asset.guid, Problem::Kind::later,
                                           "the engine cannot replace a loaded " + name +
                                               ", so it is applied at the next map change"});
            else
                holders[asset.guid].insert(i);
        }
    // An asset with a problem takes those that need it with it, so repeat until nothing changes.
    for (bool changed = true; changed;)
    {
        changed = false;
        for (std::size_t i = 0; i < paks.size(); ++i)
            for (const auto &asset : paks[i]->assets)
            {
                const auto holder = holders.find(asset.guid);
                if (holder == holders.end() || !holder->second.contains(i))
                    continue;
                for (const auto use : asset.uses)
                    if (use && !holders.contains(use) && !isLive(use))
                    {
                        out.problems[i].push_back(
                            {asset.guid, Problem::Kind::missing, "it uses asset 0x" + hex(use) + ", which is not loaded"});
                        holder->second.erase(i);
                        if (holder->second.empty())
                            holders.erase(holder);
                        changed = true;
                        break;
                    }
            }
    }
    std::vector<bool> placed(paks.size());
    std::set<std::uint64_t> before;
    for (bool changed = true; changed;)
    {
        changed = false;
        for (std::size_t i = 0; i < paks.size(); ++i)
        {
            if (placed[i] || !out.problems[i].empty())
                continue;
            std::set<std::uint64_t> own;
            for (const auto &asset : paks[i]->assets)
                own.insert(asset.guid);
            const bool ready = std::all_of(paks[i]->assets.begin(), paks[i]->assets.end(), [&](const PakAsset &asset) {
                return std::all_of(asset.uses.begin(), asset.uses.end(), [&](std::uint64_t use) {
                    return !use || own.contains(use) || before.contains(use) || isLive(use);
                });
            });
            if (!ready)
                continue;
            placed[i] = changed = true;
            before.merge(own);
            out.order.push_back(i);
        }
    }
    for (std::size_t i = 0; i < paks.size(); ++i)
        if (!placed[i] && out.problems[i].empty())
            for (const auto &asset : paks[i]->assets)
                for (const auto use : asset.uses)
                    if (use && !before.contains(use) && !isLive(use) &&
                        std::none_of(paks[i]->assets.begin(), paks[i]->assets.end(),
                                     [&](const PakAsset &own) { return own.guid == use; }))
                    {
                        out.problems[i].push_back({asset.guid, Problem::Kind::missing,
                                                   "it uses asset 0x" + hex(use) +
                                                       ", whose package is not loaded or needs this one first"});
                        break;
                    }
    return out;
}

std::uint64_t now()
{
    FILETIME time;
    GetSystemTimeAsFileTime(&time);
    return std::uint64_t(time.dwHighDateTime) << 32 | time.dwLowDateTime;
}

Stager::Stager(Config config, fs::path packer, fs::path cache, std::string streams, Log log)
    : config_(std::move(config)), packer_(std::move(packer)), cache_(std::move(cache)),
      work_(cache_ / ("work-" + std::to_string(GetCurrentProcessId()))), streams_(std::move(streams)),
      log_(std::move(log))
{
    fs::create_directories(work_);
}
Stager::Run Stager::run(const std::vector<std::wstring> &arguments) const
{
    std::wstring command = L"\"" + packer_.wstring() + L"\"";
    for (const auto &argument : arguments)
        command += L" \"" + argument + L"\"";
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr;
    if (!CreatePipe(&read, &write, &inherit, 0))
        return {false, "no pipe could be made, Windows error " + std::to_string(GetLastError())};
    SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
    // Only this pipe is inherited: the game's own files must not stay open in the packer.
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    Bytes storage(size);
    STARTUPINFOEXW start{};
    start.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    InitializeProcThreadAttributeList(start.lpAttributeList, 1, 0, &size);
    UpdateProcThreadAttribute(start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &write, sizeof(write),
                              nullptr, nullptr);
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdOutput = start.StartupInfo.hStdError = write;
    PROCESS_INFORMATION process{};
    const bool started =
        CreateProcessW(packer_.c_str(), command.data(), nullptr, nullptr, TRUE,
                       CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, cache_.c_str(), &start.StartupInfo,
                       &process);
    const auto error = GetLastError();
    DeleteProcThreadAttributeList(start.lpAttributeList);
    CloseHandle(write);
    Run out;
    if (!started)
        out.output = text(packer_) + " could not be started, Windows error " + std::to_string(error);
    else
    {
        char part[4096];
        for (DWORD got = 0; ReadFile(read, part, sizeof(part), &got, nullptr) && got;)
            out.output.append(part, got);
        WaitForSingleObject(process.hProcess, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(process.hProcess, &code);
        out.ok = code == 0;
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    CloseHandle(read);
    while (!out.output.empty() && std::isspace(static_cast<unsigned char>(out.output.back())))
        out.output.pop_back();
    return out;
}
Stager::Run Stager::pack(const Root &root, const std::vector<LooseAsset> &assets, const fs::path &to) const
{
    rapidjson::Document json(rapidjson::kObjectType);
    auto &memory = json.GetAllocator();
    const auto string = [&](const std::string &value) {
        return rapidjson::Value(value.data(), rapidjson::SizeType(value.size()), memory);
    };
    json.AddMember("version", 8, memory);
    json.AddMember("name", string(text(to.stem())), memory);
    json.AddMember("assetsDir", string(text(root.path) + "/"), memory);
    json.AddMember("outputDir", string(text(to.parent_path()) + "/"), memory);
    json.AddMember("createdTime", "now", memory);
    for (const auto &[field, extension] : streamFiles)
        json.AddMember(rapidjson::StringRef(field), string(streams_ + "/" + text(to.stem()) + extension), memory);
    rapidjson::Value files(rapidjson::kArrayType);
    for (const auto &asset : assets)
    {
        rapidjson::Value entry(rapidjson::kObjectType);
        if (!asset.sidecar.empty())
        {
            rapidjson::Document fields;
            try
            {
                parseJson(fields, root.path / pathOf(root.files.at(asset.sidecar).path));
            }
            catch (const std::exception &problem)
            {
                return {false, problem.what()};
            }
            entry.CopyFrom(fields, memory);
        }
        if (!entry.HasMember("_type"))
            entry.AddMember("_type", string(asset.type), memory);
        if (!entry.HasMember("_path"))
            entry.AddMember("_path", string(asset.path), memory);
        files.PushBack(entry, memory);
    }
    json.AddMember("files", files, memory);
    rapidjson::StringBuffer buffer;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
    json.Accept(writer);
    const auto manifest = fs::path(to).replace_extension(".json");
    {
        std::ofstream out(manifest, std::ios::binary);
        out.write(buffer.GetString(), std::streamsize(buffer.GetSize()));
        if (!out.flush())
            return {false, "cannot write " + text(manifest)};
    }
    std::error_code ignored;
    fs::remove(to, ignored);
    for (const auto &[field, extension] : streamFiles)
        fs::remove(fs::path(to).replace_extension(extension), ignored);
    auto result = run({manifest.wstring()});
    fs::remove(manifest, ignored);
    if (result.ok && !fs::is_regular_file(to, ignored))
        return {false, "the packer made no package: " + result.output};
    return result;
}
// The assets the packer accepts. A bad file must not keep the others from loading, so halves are tried until each
// bad one is alone.
std::vector<LooseAsset> Stager::packable(const Root &root, const std::vector<LooseAsset> &assets,
                                         const fs::path &to) const
{
    const auto result = pack(root, assets, to);
    if (result.ok)
        return assets;
    if (assets.size() == 1)
    {
        log_(root.id + ": " + assets[0].path + " (" + assets[0].type + ") was not packed: " + result.output);
        return {};
    }
    const auto middle = assets.begin() + std::ptrdiff_t(assets.size() / 2);
    auto out = packable(root, {assets.begin(), middle}, to);
    const auto second = packable(root, {middle, assets.end()}, to);
    out.insert(out.end(), second.begin(), second.end());
    return out;
}
std::string Stager::keyOf(const Root &root, const std::vector<LooseAsset> &assets, bool all) const
{
    Hash hash;
    hash.add(root.id);
    std::error_code ignored;
    hash.number(fs::file_size(packer_, ignored)); // another packer can make other packages
    hash.number(std::uint64_t(fs::last_write_time(packer_, ignored).time_since_epoch().count()));
    for (const auto &asset : assets)
    {
        hash.add(asset.type);
        hash.add(asset.path);
        hash.add(asset.source);
        hash.add(asset.sidecar);
    }
    const auto add = [&](const std::string &name, const FileState &file) {
        hash.add(name);
        hash.number(file.size);
        hash.number(std::uint64_t(file.time));
    };
    if (all) // a source can name any other file of its mod
    {
        for (const auto &[name, file] : root.files)
            if (!config_.isManaged(name))
                add(name, file);
    }
    else
        for (const auto &asset : assets)
            if (const auto file = root.files.find(asset.source); file != root.files.end())
                add(file->first, file->second);
    return hex(hash.value);
}
std::optional<Staged> Stager::stagePackage(const Root &root, const LooseAsset &asset) const
{
    const auto from = root.path / pathOf(root.files.at(asset.source).path);
    const auto to = cache_ / (keyOf(root, {asset}, false) + ".rpak");
    const auto part = work_ / to.filename();
    try
    {
        std::error_code ignored;
        if (!fs::is_regular_file(to, ignored))
        {
            fs::copy_file(from, part, fs::copy_options::overwrite_existing);
            if (readPak(part, false).compressed())
                if (const auto result = run({L"-decompress", part.wstring()}); !result.ok)
                    throw std::runtime_error("it could not be decompressed: " + result.output);
            if (readPak(part, true).needsModule())
                fs::copy_file(fs::path(from).replace_extension(".dll"), fs::path(to).replace_extension(".dll"),
                              fs::copy_options::overwrite_existing);
            publish(part, to);
        }
        return Staged{root.id, to, readPak(to, false), {asset}, true};
    }
    catch (const std::exception &problem)
    {
        std::error_code ignored;
        fs::remove(part, ignored);
        log_(root.id + ": " + asset.path + " is not used: " + problem.what());
        return std::nullopt;
    }
}
std::vector<Staged> Stager::stage(const Root &root, const std::vector<LooseAsset> &assets, bool edit)
{
    std::vector<Staged> out;
    std::vector<LooseAsset> sources;
    for (const auto &asset : assets)
        if (!asset.package)
            sources.push_back(asset);
        else if (auto staged = stagePackage(root, asset))
            out.push_back(std::move(*staged));
    if (sources.empty())
        return out;
    // Beside a cached package is the list of what the packer accepted.
    const auto to = cache_ / (keyOf(root, sources, true) + (edit ? "-edit.rpak" : ".rpak"));
    const auto list = fs::path(to).replace_extension(".list");
    try
    {
        std::error_code ignored;
        if (!fs::is_regular_file(to, ignored) || !fs::is_regular_file(list, ignored))
        {
            const auto work = work_ / to.filename(), names = work_ / list.filename();
            const auto good = packable(root, sources, work);
            if (good.empty())
                return out;
            if (good.size() != sources.size())
                if (const auto result = pack(root, good, work); !result.ok)
                    throw std::runtime_error("the remaining files cannot be packed together: " + result.output);
            const auto info = readPak(work, true);
            {
                std::ofstream file(names, std::ios::binary);
                for (const auto &asset : good)
                    file << asset.key << '\n';
                if (!file.flush())
                    throw std::runtime_error("cannot write " + text(names));
            }
            for (const auto &[field, extension] : streamFiles)
                if (const auto made = fs::path(work).replace_extension(extension); fs::is_regular_file(made, ignored))
                    publish(made, fs::path(to).replace_extension(extension));
            publish(names, list);
            publish(work, to);
            log_(root.id + ": packed " + std::to_string(good.size()) + " of " + std::to_string(sources.size()) +
                 " loose assets" +
                 (info.checksums ? ", datatables " + std::to_string(info.checksums) : std::string()));
        }
        std::set<std::string> good;
        std::istringstream accepted(readText(list));
        for (std::string name; std::getline(accepted, name);)
            good.insert(name);
        std::erase_if(sources, [&](const LooseAsset &asset) { return !good.contains(asset.key); });
        out.push_back({root.id, to, readPak(to, false), sources, false});
    }
    catch (const std::exception &problem)
    {
        log_(root.id + ": its loose assets are not used: " + problem.what());
    }
    return out;
}
std::vector<LooseAsset> Stager::owners(const Root &root, const Staged &staged, const std::set<std::uint64_t> &guids)
{
    std::vector<LooseAsset> out, unknown;
    auto left = guids;
    std::set<std::uint64_t> held;
    for (const auto &asset : staged.info.assets)
        held.insert(asset.guid);
    if (staged.package)
        return staged.assets;
    for (const auto &asset : staged.assets)
    {
        const auto guid = rsr::string_to_guid(asset.path);
        if (left.erase(guid))
            out.push_back(asset);
        else if (!held.contains(guid))
            unknown.push_back(asset); // its GUID is not made from its path
    }
    const auto alone = work_ / "owner.rpak";
    for (const auto &asset : unknown)
    {
        if (left.empty())
            break;
        if (!pack(root, {asset}, alone).ok)
            continue;
        const auto info = readPak(alone, false);
        if (std::any_of(info.assets.begin(), info.assets.end(),
                        [&](const PakAsset &item) { return left.erase(item.guid) != 0; }))
            out.push_back(asset);
    }
    std::error_code ignored;
    fs::remove(alone, ignored);
    for (const auto &[field, extension] : streamFiles)
        fs::remove(fs::path(alone).replace_extension(extension), ignored);
    return out;
}
void Stager::clean(const std::set<fs::path> &used) const
{
    std::error_code error;
    std::vector<fs::path> old;
    for (fs::directory_iterator at(cache_, error), end; !error && at != end; at.increment(error))
    {
        const auto extension = lower(text(at->path().extension()));
        const bool ours = extension == ".rpak" || extension == ".dll" || extension == ".list" ||
                          extension == ".starpak";
        const auto name = text(at->path().filename());
        std::error_code ignored;
        const bool work = at->is_directory(ignored) && name.starts_with("work-") && !inUse(at->path());
        if (work || (ours && at->last_write_time(ignored) < started_ &&
                     !used.contains(cache_ / (name.substr(0, name.find('.')) + ".rpak"))))
            old.push_back(at->path());
    }
    for (const auto &path : old)
        fs::remove_all(path, error); // 1 that another running game still has open stays until the next start
}

Code::Code(const fs::path &executable)
{
    std::ifstream in(executable, std::ios::binary);
    const auto read = [&](std::uint64_t at, std::size_t size) {
        Bytes out(size);
        in.seekg(std::streamoff(at));
        if (size && !in.read(reinterpret_cast<char *>(out.data()), std::streamsize(size)))
            throw std::runtime_error(text(executable) + " cannot be read as a program");
        return out;
    };
    const auto dos = read(0, sizeof(IMAGE_DOS_HEADER));
    const auto pe = std::uint64_t(get<IMAGE_DOS_HEADER>(dos.data()).e_lfanew);
    const auto file = get<IMAGE_FILE_HEADER>(read(pe + 4, sizeof(IMAGE_FILE_HEADER)).data());
    const auto table = pe + 4 + sizeof(IMAGE_FILE_HEADER) + file.SizeOfOptionalHeader;
    for (unsigned i = 0; i < file.NumberOfSections; ++i)
    {
        const auto section =
            get<IMAGE_SECTION_HEADER>(read(table + i * sizeof(IMAGE_SECTION_HEADER), sizeof(IMAGE_SECTION_HEADER)).data());
        if (section.Characteristics & IMAGE_SCN_MEM_EXECUTE)
            sections_.push_back({section.VirtualAddress, read(section.PointerToRawData, section.SizeOfRawData)});
    }
}
std::optional<std::uint32_t> Code::find(std::string_view pattern) const
{
    std::vector<int> want;
    std::istringstream in{std::string(pattern)};
    for (std::string token; in >> token;)
        want.push_back(token == "??" ? -1 : std::stoi(token, nullptr, 16));
    std::optional<std::uint32_t> found;
    for (const auto &section : sections_)
        for (auto at = section.bytes.begin(); at != section.bytes.end();)
        {
            at = std::search(at, section.bytes.end(), want.begin(), want.end(),
                             [](std::uint8_t byte, int value) { return value < 0 || byte == value; });
            if (at == section.bytes.end())
                break;
            if (found)
                return std::nullopt;
            found = section.address + std::uint32_t(at++ - section.bytes.begin());
        }
    return found;
}
const std::vector<Pattern> patterns = {
    {"read from VPK", "48 89 5C 24 ?? 57 48 81 EC ?? ?? ?? ?? 49 8B C0 4C 8D 8C 24 ?? ?? ?? ??"},
    {"read from cache", "40 53 48 81 EC ?? ?? ?? ?? 80 3D ?? ?? ?? ?? ?? 49 8B D8"},
    {"read KeyValues", "48 89 5C 24 10 4C 89 4C 24 20 48 89 4C 24 08 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24"},
    {"pak load call", "48 8D 15 ?? ?? ?? ?? 48 8B CE 45 8D 41 04 E8 ?? ?? ?? ?? 89 03 8B 0B"},
    {"pak unload call", "E8 ?? ?? ?? ?? 85 FF 74 0C"},
    {"pak frame", "40 53 48 83 EC ?? F3 0F 10 05 ?? ?? ?? ?? 32 DB"},
    {"paks finished flag",
     "80 3D ?? ?? ?? ?? 00 0F 85 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 8B 01 FF 90 B8 02 00 00"},
    {"common paks",
     "4C 8D 15 ?? ?? ?? ?? 4C 89 74 24 58 4C 8D 1D ?? ?? ?? ?? 45 33 C9 41 80 BA F4 FE FF FF 00 "
     "75 3A 4D 8B 02 49 63 C1 48 69 C8 18 01 00 00 49 03 CB 4C 2B C1 0F B6 11 42 0F B6 04 01 2B "
     "D0 75 07 48 FF C1 85 C0 75 ED 85 D2 75 10 41 FF C1 49 81 C2 18 01 00 00 41 83 F9 ??"},
    {"asset lookup", "8B D1 4C 8D 0D ?? ?? ?? ?? 81 E2 FF FF 03 00"},
    {"pak slots", "8B C1 8B F9 25 FF 01 00 00 48 69 C8 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 39 3C 01"},
};
}

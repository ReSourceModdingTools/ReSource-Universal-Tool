#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "rpak_only_maps_core.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include "foundation/guid.hpp"
#include "foundation/plugin_mods.hpp"
#include "vendor/rapidjson/document.h"
#include "vendor/rapidjson/error/en.h"

namespace rpak_only_maps
{
namespace
{
bool slash(char c)
{
    return c == '/' || c == '\\';
}
bool absolute(std::string_view name)
{
    return (name.size() > 2 && name[1] == ':' && slash(name[2])) || (!name.empty() && slash(name[0]));
}
template <class T> T get(const std::uint8_t *at)
{
    T value;
    std::memcpy(&value, at, sizeof(value));
    return value;
}
}

std::string rootKey(const fs::path &root)
{
    auto out = modfiles::lower(modfiles::text(root));
    while (!out.empty() && out.back() == '/')
        out.pop_back();
    return out;
}

bool isPlaceOf(std::string_view place, std::string_view name)
{
    if (name.empty() || place.size() <= name.size() || !slash(place[place.size() - name.size() - 1]))
        return false;
    return std::equal(name.begin(), name.end(), place.end() - std::ptrdiff_t(name.size()), [](char a, char b) {
        const auto key = [](char c) { return slash(c) ? '/' : char(std::tolower(static_cast<unsigned char>(c))); };
        return key(a) == key(b);
    });
}
std::vector<std::string> candidates(std::string_view request, const std::vector<std::string> &roots)
{
    std::vector<std::string> out;
    if (request.empty())
        return out;
    // //PATHID/name is a relative request; any other leading slash or a drive is a place on disk.
    const bool tagged = request.size() > 2 && slash(request[0]) && slash(request[1]);
    if (tagged || !absolute(request))
    {
        if (auto name = modfiles::gameName(request); !name.empty())
            out.push_back(std::move(name));
        return out;
    }
    std::string full;
    for (const char c : request)
        full += slash(c) ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
    for (const auto &root : roots)
    {
        if (root.empty() || full.size() <= root.size() + 1 || full.compare(0, root.size(), root) != 0 ||
            full[root.size()] != '/')
            continue;
        for (std::size_t at = root.size(); at != full.npos; at = full.find('/', at + 1))
            if (auto name = modfiles::gameName(std::string_view(full).substr(at + 1));
                !name.empty() && std::find(out.begin(), out.end(), name) == out.end())
                out.push_back(std::move(name));
        break;
    }
    return out;
}

bool wildcard(std::string_view pattern, std::string_view name)
{
    std::size_t p = 0, n = 0, star = pattern.npos, mark = 0;
    while (n < name.size())
    {
        if (p < pattern.size() && pattern[p] == '*')
            star = p++, mark = n;
        else if (p < pattern.size() && name[n] != '/' && (pattern[p] == '?' || pattern[p] == name[n]))
            ++p, ++n;
        else if (star != pattern.npos && name[mark] != '/')
            p = star + 1, n = ++mark;
        else
            return false;
    }
    while (p < pattern.size() && pattern[p] == '*')
        ++p;
    return p == pattern.size();
}

Mapping::Mapping(const fs::path &path)
{
    // The engine and RUT open the same file; nothing is denied to them.
    file_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file_ == INVALID_HANDLE_VALUE)
    {
        file_ = nullptr;
        throw std::runtime_error("it cannot be opened, Windows error " + std::to_string(GetLastError()));
    }
    LARGE_INTEGER size{};
    FILETIME written{};
    if (!GetFileSizeEx(file_, &size) || !size.QuadPart || !GetFileTime(file_, nullptr, nullptr, &written))
    {
        CloseHandle(file_);
        file_ = nullptr;
        throw std::runtime_error("it is empty or its size cannot be read");
    }
    map_ = CreateFileMappingW(file_, nullptr, PAGE_READONLY, 0, 0, nullptr);
    data_ = map_ ? static_cast<const std::uint8_t *>(MapViewOfFile(map_, FILE_MAP_READ, 0, 0, 0)) : nullptr;
    if (!data_)
    {
        const auto error = GetLastError();
        if (map_)
            CloseHandle(map_);
        CloseHandle(file_);
        map_ = file_ = nullptr;
        throw std::runtime_error("it cannot be mapped, Windows error " + std::to_string(error));
    }
    size_ = std::uint64_t(size.QuadPart);
    const auto ticks = (std::uint64_t(written.dwHighDateTime) << 32) | written.dwLowDateTime;
    time_ = std::int64_t(ticks / 10000000ull) - 11644473600ll; // 100 ns since 1601 to seconds since 1970
}
Mapping::~Mapping()
{
    if (data_)
        UnmapViewOfFile(data_);
    if (map_)
        CloseHandle(map_);
    if (file_)
        CloseHandle(file_);
}

Wraps readWraps(const Mapping &pak)
{
    // Layout of a version 8 package, as plugins/live_content/live_content_core.cpp readPak and formats/wrap.cpp write_wrap_pak have it.
    constexpr std::uint64_t headerSize = 0x80, slabSize = 16, pageSize = 12, pointerSize = 8, assetSize = 0x50;
    constexpr std::uint32_t magic = 0x6b615052;
    constexpr std::uint16_t compressedFlags = 1 << 8 | 1 << 9 | 1 << 15; // RTech, Oodle, Zstandard
    const auto fail = [](const std::string &why) { throw std::runtime_error(why); };
    const auto bytes = pak.data();
    const auto total = pak.size();
    if (total < headerSize || get<std::uint32_t>(bytes) != magic)
        fail("it is not an RPAK");
    if (const auto version = get<std::uint16_t>(bytes + 4); version != 8)
        fail("it is version " + std::to_string(version) + "; Season 3 loads version 8");
    if (get<std::uint16_t>(bytes + 6) & compressedFlags)
        fail("it is compressed, so its files are served only while the game has it loaded");
    if (get<std::uint16_t>(bytes + 0x50))
        fail("it is 1 part of a patched package, so its files are served only while the game has it loaded");
    const std::uint64_t pages = get<std::uint16_t>(bytes + 0x4e), assets = get<std::uint32_t>(bytes + 0x58);
    const auto pageTable = headerSize + get<std::uint16_t>(bytes + 0x48) + get<std::uint16_t>(bytes + 0x4a) +
                           get<std::uint16_t>(bytes + 0x4c) * slabSize;
    const auto assetTable = pageTable + pages * pageSize + get<std::uint32_t>(bytes + 0x54) * pointerSize;
    std::uint64_t at = assetTable + assets * assetSize + get<std::uint32_t>(bytes + 0x5c) * 8ull +
                       get<std::uint32_t>(bytes + 0x60) * 4ull;
    if (at > total)
        fail("its tables end after the file does");
    std::vector<std::pair<std::uint64_t, std::uint64_t>> place(pages); // start and size of each page in the file
    for (std::uint64_t i = 0; i < pages; ++i)
    {
        const std::uint64_t size = get<std::uint32_t>(bytes + pageTable + i * pageSize + 8);
        if (size > total - at)
            fail("page " + std::to_string(i) + " ends after the file does");
        place[i] = {at, size};
        at += size;
    }
    // A place is a page number and an offset in that page.
    const auto resolve = [&](const std::uint8_t *from, std::uint64_t size, const char *what) {
        const std::uint64_t page = get<std::uint32_t>(from), offset = get<std::uint32_t>(from + 4);
        if (page >= pages || offset > place[page].second || size > place[page].second - offset)
            fail(std::string("a WRAP asset has its ") + what + " outside its page");
        return place[page].first + offset;
    };
    Wraps out;
    for (std::uint64_t i = 0; i < assets; ++i)
    {
        const auto row = bytes + assetTable + i * assetSize;
        if (get<std::uint32_t>(row + 0x4c) != wrapType)
            continue;
        if (get<std::uint32_t>(row + 0x48) != wrapVersion || get<std::uint32_t>(row + 0x44) != wrapHeaderSize)
            fail("it has a WRAP asset that is not version 1 with a 16-byte header");
        const auto header = bytes + resolve(row + 0x10, wrapHeaderSize, "header");
        const std::uint64_t size = get<std::uint32_t>(header);
        out[get<std::uint64_t>(row)] = {resolve(header + 8, size, "payload"), size};
    }
    return out;
}

PakOnDisk::PakOnDisk(fs::path path, bool always, std::string scope)
    : path_(std::move(path)), name_(modfiles::lower(modfiles::text(path_.filename()))), scope_(scope.empty() ? name_ : modfiles::lower(scope)), always_(always)
{
    const Mapping pak(path_);
    wraps_ = readWraps(pak);
    size_ = pak.size(), time_ = pak.time();
}
std::int64_t PakOnDisk::time() const
{
    const std::lock_guard lock(mutex_);
    return time_;
}
bool PakOnDisk::has(std::uint64_t guid) const
{
    const std::lock_guard lock(mutex_);
    return wraps_.contains(guid);
}
std::optional<std::uint64_t> PakOnDisk::sizeOf(std::uint64_t guid) const
{
    const std::lock_guard lock(mutex_);
    const auto found = wraps_.find(guid);
    return found == wraps_.end() ? std::nullopt : std::optional(found->second.second);
}
std::size_t PakOnDisk::count() const
{
    const std::lock_guard lock(mutex_);
    return wraps_.size();
}
std::vector<std::uint64_t> PakOnDisk::guids() const
{
    const std::lock_guard lock(mutex_);
    std::vector<std::uint64_t> out;
    for (const auto &[guid, place] : wraps_)
        out.push_back(guid);
    return out;
}
std::optional<Opened> PakOnDisk::open(std::uint64_t guid) const
{
    const std::lock_guard lock(mutex_);
    auto pak = live_.lock();
    if (!pak)
    {
        pak = std::make_shared<const Mapping>(path_);
        // Written again since it was last read: its files are where the new tables say.
        if (pak->size() != size_ || pak->time() != time_)
        {
            wraps_ = readWraps(*pak);
            size_ = pak->size(), time_ = pak->time();
        }
        live_ = pak;
    }
    const auto found = wraps_.find(guid);
    if (found == wraps_.end())
        return std::nullopt;
    return Opened{pak, pak->data() + found->second.first, found->second.second};
}

const DiskFile *Store::find(std::string_view gameName) const
{
    const auto found = files.find(rsr::string_to_guid(gameName));
    return found == files.end() ? nullptr : &found->second;
}
std::vector<std::string> Store::list(std::string_view wildcardRequest) const
{
    std::vector<std::string> out;
    const auto pattern = modfiles::gameName(wildcardRequest);
    const auto cut = pattern.rfind('/');
    const auto folder = cut == pattern.npos ? std::string() : pattern.substr(0, cut);
    const auto file = cut == pattern.npos ? pattern : pattern.substr(cut + 1);
    std::set<std::string> seen;
    for (const auto &name : names)
        if (name.folder == folder && wildcard(file, name.file) && seen.insert(name.file).second &&
            find(folder.empty() ? name.file : folder + "/" + name.file))
            out.push_back(name.shown);
    return out;
}

Store readStore(const std::vector<fs::path> &mods, const Log &log)
{
    Store out;
    for (const auto &mod : mods)
    {
        const auto path = mod / requirementsFile;
        std::error_code error;
        if (!fs::is_regular_file(path, error))
            continue;
        try
        {
            std::ifstream in(path, std::ios::binary);
            std::stringstream text;
            text << in.rdbuf();
            const auto value = text.str();
            rapidjson::Document json;
            json.Parse(value.data(), value.size());
            if (json.HasParseError() || !json.IsObject())
                throw std::runtime_error(json.HasParseError() ? rapidjson::GetParseError_En(json.GetParseError())
                                                              : "it is not an object");
            const auto format = json.FindMember("format");
            if (format == json.MemberEnd() || !format->value.IsString() ||
                std::string_view(format->value.GetString()) != requirementsFormat)
                throw std::runtime_error(std::string("its format is not ") + requirementsFormat);
            ++out.mods;
            if (const auto plugins = json.FindMember("plugins"); plugins != json.MemberEnd() && plugins->value.IsArray())
                for (const auto &row : plugins->value.GetArray())
                    if (row.IsObject() && row.HasMember("contract") && row["contract"].IsUint() &&
                        row["contract"].GetUint() > contract)
                        log("FAIL " + modfiles::text(path) + " asks for contract " +
                            std::to_string(row["contract"].GetUint()) + ", this plugin has " +
                            std::to_string(contract) + ": update the plugin");
            const auto rows = [&](const char *key) {
                const auto found = json.FindMember(key);
                return found != json.MemberEnd() && found->value.IsArray() ? &found->value : nullptr;
            };
            const auto files = rows("files"), lights = rows("sceneLights");
            if (!files && !lights)
                continue;
            // The mod says which package; where the SDK keeps packages inside a mod is found, not assumed. The
            // SDK's preload list of the mod names the packages it keeps loaded across levels.
            std::multimap<std::string, fs::path> inside;
            std::set<std::string> preloaded;
            fs::recursive_directory_iterator at(mod, fs::directory_options::skip_permission_denied, error), end;
            for (; !error && at != end; at.increment(error))
            {
                if (!at->is_regular_file(error))
                    continue;
                const auto file = modfiles::lower(modfiles::text(at->path().filename()));
                inside.emplace(file, at->path());
                if (file != preloadFile)
                    continue;
                std::ifstream list(at->path(), std::ios::binary);
                std::stringstream listText;
                listText << list.rdbuf();
                const auto rson = listText.str();
                for (std::size_t from = rson.find('"'); from != rson.npos; from = rson.find('"', from))
                {
                    const auto to = rson.find('"', from + 1);
                    if (to == rson.npos)
                        break;
                    preloaded.insert(modfiles::lower(rson.substr(from + 1, to - from - 1)));
                    from = to + 1;
                }
            }
            const auto open = [&](const auto &row, const char *key) -> std::shared_ptr<const PakOnDisk> {
                if (!row.IsObject() || !row.HasMember("pak") || !row["pak"].IsString())
                {
                    log("FAIL " + modfiles::text(path) + " has a \"" + key + "\" row without \"pak\"");
                    return nullptr;
                }
                const std::string pak = row["pak"].GetString();
                const auto found = inside.equal_range(modfiles::lower(pak));
                if (std::distance(found.first, found.second) != 1)
                {
                    log("FAIL package " + pak + " of " + modfiles::text(mod) +
                        (found.first == found.second ? " is not in the mod folder"
                                                     : " is in the mod folder more than once") +
                        ", so its files are served only while the game has it loaded");
                    return nullptr;
                }
                std::string with;
                if (const auto level = row.FindMember("with"); level != row.MemberEnd() && level->value.IsString())
                    with = level->value.GetString();
                try
                {
                    return std::make_shared<const PakOnDisk>(
                        found.first->second, with.empty() && preloaded.contains(modfiles::lower(pak)), with);
                }
                catch (const std::exception &problem)
                {
                    log("FAIL package " + modfiles::text(found.first->second) + ": " + problem.what());
                    return nullptr;
                }
            };
            for (rapidjson::SizeType i = 0; lights && i < lights->Size(); ++i)
            {
                const auto &row = (*lights)[i];
                const auto package = open(row, "sceneLights");
                if (!package)
                    continue;
                const auto folder = row.FindMember("folder");
                if (folder == row.MemberEnd() || !folder->value.IsString())
                {
                    log("FAIL " + modfiles::text(path) + " has a \"sceneLights\" row without \"folder\"");
                    continue;
                }
                ++out.paks;
                out.lights.push_back({package, modfiles::gameName(folder->value.GetString())});
                log("package " + modfiles::text(package->path()) + ": the light of a scene for every map");
            }
            for (rapidjson::SizeType i = 0; files && i < files->Size(); ++i)
            {
                const auto &row = (*files)[i];
                const auto package = open(row, "files");
                if (!package)
                    continue;
                const std::string pak = row["pak"].GetString();
                out.scoped = out.scoped || !package->always();
                ++out.paks;
                std::size_t named = 0;
                if (const auto paths = row.FindMember("paths"); paths != row.MemberEnd() && paths->value.IsArray())
                    for (const auto &entry : paths->value.GetArray())
                    {
                        if (!entry.IsString())
                            continue;
                        const std::string shown = entry.GetString();
                        const auto name = modfiles::gameName(shown);
                        const auto guid = name.empty() ? 0 : rsr::string_to_guid(name);
                        if (name.empty() || !package->has(guid))
                        {
                            log("FAIL " + modfiles::text(path) + " lists " + shown + " in " + pak +
                                ", but the package has no WRAP asset for that name");
                            continue;
                        }
                        const auto cut = name.rfind('/');
                        const auto tail = shown.find_last_of("/\\");
                        out.names.push_back({cut == name.npos ? std::string() : name.substr(0, cut),
                                             cut == name.npos ? name : name.substr(cut + 1),
                                             tail == shown.npos ? shown : shown.substr(tail + 1)});
                        out.known.emplace(guid, name);
                        ++named;
                    }
                log("package " + modfiles::text(package->path()) + ": " + std::to_string(package->count()) +
                    " WRAP assets, " + std::to_string(named) + " named, served " +
                    (package->always() ? "always (the mod preloads it)"
                                        : "while the game has " + package->scope() + " loaded"));
                for (const auto guid : package->guids())
                    if (!out.files.emplace(guid, DiskFile{package, guid}).second)
                        log("FAIL package " + pak + " of " + modfiles::text(mod) +
                            " holds a file an earlier package already supplies; the earlier one is used");
            }
        }
        catch (const std::exception &problem)
        {
            log("FAIL " + modfiles::text(path) + ": " + problem.what());
        }
    }
    return out;
}

const std::vector<Pattern> patterns = {
    {"open", "44 89 4C 24 20 4C 89 44 24 18 48 89 54 24 10 55 41 55"},
    {"read from VPK", "48 89 5C 24 08 57 48 81 EC C0 04 00 00"},
    {"open on disk", "48 89 5C 24 18 57 48 83 EC 50 41 80 38 72"},
    {"size per path", "4C 8B DC 4D 89 4B 20 55 56 41 56"},
    {"stat", "48 83 EC 58 48 8B C2 48 85 D2"},
    {"read from cache", "40 53 48 81 EC 30 01 00 00 80 3D ?? ?? ?? ?? 00"},
    {"read KeyValues", "48 89 5C 24 10 4C 89 4C 24 20 48 89 4C 24 08 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 E1"},
    {"mounted VPK", "85 D2 78 17 3B 91 B0 02 00 00"},
    {"file time", "48 89 74 24 20 48 89 54 24 10 55 41 56"},
    {"find first", "48 83 EC 38 E8 ?? ?? ?? ?? 48 83 C4 38"},
    {"find next", "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 41 56 41 57 48 83 EC 30 0F B7 C2"},
    {"find is directory", "0F B7 C2 48 69 D0 18 02 00 00"},
    {"find close", "48 85 D2 0F 88 ?? ?? ?? ?? 57"},
    {"open async", "48 89 74 24 10 48 89 7C 24 18 41 56 48 83 EC 40 33 FF"},
    {"asset lookup", "8B D1 4C 8D 0D ?? ?? ?? ?? 81 E2 FF FF 03 00"},
    {"asset tracker", "41 0F B6 94 CF ?? ?? ?? ??"},
    {"pak slots", "8B C1 8B F9 25 FF 01 00 00 48 69 C8 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 39 3C 01"},
};
}

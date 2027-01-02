#include "foundation/load_trace.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/runtime_settings.hpp"
#include "foundation/target_game.hpp"
#include "foundation/publish_rename.hpp"
#include "formats/parallel_open.hpp"
#include "foundation/core.hpp"
#include "foundation/map_naming.hpp"
#include "foundation/universal.hpp"
#include "engine/vtf_decode.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "rapidjson/document.h"
#include <algorithm>
#include <cwchar>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
namespace rsr::map
{
namespace
{
namespace fs = std::filesystem;
std::wstring lower(std::wstring s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](wchar_t c) { return c >= L'A' && c <= L'Z' ? wchar_t(c + L'a' - L'A') : c; });
    return s;
}
std::string utf8(const fs::path &p)
{
    auto u = p.u8string();
    return {u.begin(), u.end()};
}
fs::path from_utf8(const std::string &s)
{
    return fs::path(std::u8string(s.begin(), s.end()));
}
fs::path rut_root()
{
    wchar_t p[32768];
    auto n = GetModuleFileNameW(nullptr, p, 32768);
    if (!n || n == 32768)
        return {};
    return fs::path(p).parent_path().parent_path();
}
fs::path settings_file()
{
    return rsr::workspace_root() / "universal-settings.json";
}
// The settings as they are on disk now. The game folder is asked for many times a frame, so the file is only read again
// when its size or time changed.
std::shared_ptr<const rapidjson::Document> read_settings()
{
    struct Revision
    {
        fs::path file;
        std::uint64_t size = 0, written = 0;
        bool operator==(const Revision &) const = default;
    };
    static std::mutex mutex;
    static Revision known;
    static std::shared_ptr<const rapidjson::Document> kept;
    Revision now{settings_file()};
    WIN32_FILE_ATTRIBUTE_DATA facts{};
    const bool there = GetFileAttributesExW(now.file.c_str(), GetFileExInfoStandard, &facts);
    if (there)
    {
        now.size = std::uint64_t(facts.nFileSizeHigh) << 32 | facts.nFileSizeLow;
        now.written = std::uint64_t(facts.ftLastWriteTime.dwHighDateTime) << 32 | facts.ftLastWriteTime.dwLowDateTime;
        std::lock_guard lock(mutex);
        if (kept && known == now)
            return kept;
    }
    auto read = std::make_shared<rapidjson::Document>();
    std::ifstream f(now.file, std::ios::binary);
    if (!f)
        return read;
    const std::string text{std::istreambuf_iterator<char>(f), {}};
    read->Parse(text.c_str());
    if (there && text.size() == now.size)
    {
        std::lock_guard lock(mutex);
        known = std::move(now);
        kept = read;
    }
    return read;
}
fs::path game_folder()
{
    return target_games::folder();
}
std::wstring widen(std::string_view s)
{
    return {s.begin(), s.end()};
}
// "<head>.bsp.pak000_<part>.vpk" (lower-case leaf), per RespawnMapVpkNaming.
struct VpkLeaf
{
    std::wstring head, part;
};
bool split_map_vpk_leaf(const std::wstring &name, VpkLeaf &leaf)
{
    const auto marker = widen(RespawnMapVpkNaming::part_marker), ext = widen(RespawnMapVpkNaming::extension);
    const auto at = name.rfind(marker);
    if (at == std::wstring::npos || !name.ends_with(ext) || at + marker.size() + ext.size() >= name.size())
        return false;
    leaf.head = name.substr(0, at);
    leaf.part = name.substr(at + marker.size(), name.size() - at - marker.size() - ext.size());
    return !leaf.head.empty();
}
}
fs::path cache_map_texture(const Bytes &bytes)
{
    return cache_map_file(bytes, "map-textures", ".vtf");
}
fs::path cache_map_file(const Bytes &bytes, std::string_view name, std::string_view extension)
{
    const auto folder = rsr::workspace_root() / L"cache" / fs::path(name);
    const auto file = folder / (sha256_hex(bytes) + std::string(extension));
    std::error_code ec;
    if (!fs::is_regular_file(file, ec) || read_file(file) != bytes)
    {
        fs::create_directories(folder);
        auto part = file;
        part += L"." + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetCurrentThreadId()) +
                L".part";
        {
            std::ofstream f(part, std::ios::binary | std::ios::trunc);
            f.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
            f.close();
            if (!f)
                throw std::runtime_error("cannot write " + utf8(part));
        }
        publish_rename(part, file);
    }
    return file;
}
namespace
{
std::string plain_name(std::string s)
{
    std::replace(s.begin(), s.end(), '\\', '/');
    std::transform(s.begin(), s.end(), s.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 'a' - 'A') : c; });
    return s;
}
// materials/<name><extension> in lower case.
std::string material_member(std::string_view name, std::string_view extension)
{
    auto wanted = plain_name(std::string(name));
    wanted.erase(0, std::min(wanted.find_first_not_of('/'), wanted.size()));
    if (wanted.empty())
        throw std::runtime_error("The name is empty");
    return "materials/" + wanted + std::string(extension);
}
// Gives take(bytes, origin) the installed copies of a file, in the order map_vpk_source.hpp states, until it accepts one
// by not throwing.
template <class Take>
bool find_installed_file(const std::string &member, const std::vector<fs::path> &installs, const fs::path &excluded_mod,
                         Take take, std::string &error)
{
    const auto plain = plain_name;
    const auto relative = checked_relative(member);
    std::string refused; // why a file of that name was not usable
    // A directory VPK stores its names as plain text, so a file that lacks this one needs no parsing.
    const auto stem = member.substr(member.rfind('/') + 1, member.rfind('.') - member.rfind('/') - 1);
    const auto mentions = [&](const fs::path &path) {
        const auto bytes = read_file(path);
        return plain_name(std::string(bytes.begin(), bytes.end())).find(stem) != std::string::npos;
    };
    // A file or VPK that cannot be read is passed over; another install may hold the file.
    const auto loose = [&](const fs::path &root) {
        const auto file = root / relative;
        std::error_code ec;
        if (!fs::is_regular_file(file, ec))
            return false;
        try
        {
            take(read_file(file), file);
            return true;
        }
        catch (const std::exception &e)
        {
            refused = utf8(file) + ": " + e.what();
            return false;
        }
    };
    const auto entries = [](const fs::path &folder) {
        std::vector<fs::path> paths;
        std::error_code ec;
        for (fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec))
            paths.push_back(it->path());
        std::sort(paths.begin(), paths.end());
        return paths;
    };
    const auto directory_part =
        L"_" + widen(RespawnMapVpkNaming::dir_part) + widen(RespawnMapVpkNaming::extension);
    const auto archived = [&](const fs::path &folder) {
        for (const auto &path : entries(folder))
        {
            if (!lower(path.filename().wstring()).ends_with(directory_part))
                continue;
            try
            {
                if (!mentions(path))
                    continue;
                const auto package = open_vpk(path);
                for (const auto &asset : package.assets)
                    if (plain(asset.name) == member)
                    {
                        const auto data = export_vpk(package, asset, false);
                        if (data.files.empty())
                            throw std::runtime_error("the file is empty");
                        take(data.files.front().bytes, path);
                        return true;
                    }
            }
            catch (const std::exception &e)
            {
                refused = utf8(path) + ": " + e.what();
            }
        }
        return false;
    };
    std::vector<fs::path> roots;
    const auto add = [&](const fs::path &path) {
        if (path.empty())
            return;
        const auto root = normalize_game_install(path);
        std::error_code ec;
        if (fs::is_directory(root, ec) &&
            std::none_of(roots.begin(), roots.end(),
                         [&](const auto &r) { return lower(r.wstring()) == lower(root.wstring()); }))
            roots.push_back(root);
    };
    for (const auto &path : installs)
        add(path);
    add(game_folder());
    const auto search = [&](const fs::path &root) {
        if (archived(root / L"vpk") || loose(root / L"platform") || loose(root))
            return true;
        for (const auto &mod : entries(root / L"mods"))
            if (lower(mod.lexically_normal().wstring()) != lower(excluded_mod.lexically_normal().wstring()) &&
                (archived(mod / L"vpk") || loose(mod)))
                return true;
        return false;
    };
    std::size_t searched = 0;
    for (; searched < roots.size(); ++searched)
        if (search(roots[searched]))
            return true;
    for (const auto &path : universal_game_candidates())
        add(from_utf8(path));
    for (; searched < roots.size(); ++searched)
        if (search(roots[searched]))
            return true;
    error = "no installed game holds " + member +
            (refused.empty() ? std::string{} : " in a readable form (" + refused + ")");
    return false;
}
}
bool resolve_installed_vpk_texture(std::string_view name, const std::vector<fs::path> &installs,
                                   const fs::path &excluded_mod, InstalledVpkTexture &out, std::string &error)
{
    out = {};
    error.clear();
    try
    {
        return find_installed_file(
            material_member(name, ".vtf"), installs, excluded_mod,
            [&](const Bytes &bytes, const fs::path &origin) {
                const auto image = VPKTexture::Decode(bytes);
                if (image.faces != 1 || image.depth != 1)
                    throw std::runtime_error("it is not a 2D texture");
                out = {cache_map_texture(bytes), origin};
            },
            error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
    }
    return false;
}
bool resolve_installed_vpk_material(std::string_view name, const std::vector<fs::path> &installs,
                                    const fs::path &excluded_mod, InstalledVpkMaterial &out, std::string &error)
{
    out = {};
    error.clear();
    try
    {
        std::vector<std::string> wanted{material_member(name, ".vmt")};
        for (std::size_t i = 0; i < wanted.size(); ++i)
        {
            const auto route = wanted[i];
            std::vector<std::string> named;
            std::string why;
            const bool material = route.ends_with(".vmt");
            const bool found = find_installed_file(
                route, installs, excluded_mod,
                [&](const Bytes &bytes, const fs::path &origin) {
                    if (material)
                        named = vmt_dependencies(bytes);
                    else
                        (void)VPKTexture::Decode(bytes);
                    out.files.push_back(
                        {route, material ? cache_map_file(bytes, "map-materials", ".vmt") : cache_map_texture(bytes),
                         origin});
                },
                why);
            if (!found && !i)
            {
                error = why;
                return false;
            }
            if (!found)
                out.missing.push_back(why);
            for (auto &file : named)
                if (file = plain_name(std::move(file)); std::find(wanted.begin(), wanted.end(), file) == wanted.end())
                    wanted.push_back(std::move(file));
        }
        return true;
    }
    catch (const std::exception &e)
    {
        out = {};
        error = e.what();
    }
    return false;
}
InstalledVpkMaterial placeholder_sprite_material(std::string_view name)
{
    // The keys every sprite material of the installed games sets, and a VTF 7.5 of 1 white DXT1 block.
    const auto material = material_member(name, ".vmt"), texture = material_member(name, ".vtf");
    const auto plain = material.substr(material.find('/') + 1, material.rfind('.') - material.find('/') - 1);
    const std::string text = "\"Sprite\"\n{\n\t\"$spriteorientation\" \"vp_parallel\"\n"
                             "\t\"$spriteorigin\" \"[ 0.50 0.50 ]\"\n\t\"$basetexture\" \"" +
                             plain + "\"\n}\n";
    constexpr std::size_t header = 88, block = 8; // 80 bytes and 1 resource row
    Bytes vtf(header + block);
    const auto put = [&](std::size_t at, std::uint32_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i)
            vtf[at + i] = std::uint8_t(value >> (8 * i));
    };
    put(0, 0x00465456, 4); // "VTF"
    put(4, 7, 4);
    put(8, 5, 4);
    put(12, header, 4);
    put(16, 4, 2); // width
    put(18, 4, 2); // height
    put(20, 0x300, 4); // no mips, no lower detail levels
    put(24, 1, 2);     // frames: what a beam divides by
    for (const std::size_t at : {32, 36, 40, 48}) // reflectivity and bump scale: 1.0
        put(at, 0x3f800000, 4);
    put(52, 13, 4); // DXT1
    put(56, 1, 1);  // mips
    put(57, 0xffffffff, 4); // no low-resolution image
    put(63, 1, 2);          // depth
    put(68, 1, 4);          // resources
    put(80, 0x30, 4);       // image
    put(84, header, 4);
    put(header, 0xffffffff, 4); // both block colors white
    InstalledVpkMaterial out;
    out.files.push_back({material, cache_map_file(Bytes(text.begin(), text.end()), "map-materials", ".vmt"), {}});
    out.files.push_back({texture, cache_map_texture(vtf), {}});
    return out;
}
std::filesystem::path normalize_game_install(std::filesystem::path root)
{
    root = root.lexically_normal();
    if (!root.has_filename() && root != root.root_path())
        root = root.parent_path();
    if (lower(root.filename().wstring()) == L"win64" && lower(root.parent_path().filename().wstring()) == L"paks")
        root = root.parent_path();
    auto leaf = lower(root.filename().wstring());
    if (leaf == L"vpk" || leaf == L"paks")
        root = root.parent_path();
    return root;
}
std::vector<std::string> game_module_paks(const fs::path &game)
{
    struct Module
    {
        fs::path file;
        std::uintmax_t size = 0;
        fs::file_time_type time;
        bool operator==(const Module &) const = default;
    };
    std::vector<Module> modules;
    for (const auto &folder : {game, game / L"bin" / L"x64_retail"})
    {
        std::error_code ec;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        {
            std::error_code e;
            const auto kind = lower(it->path().extension().wstring());
            if ((kind == L".dll" || kind == L".exe") && it->is_regular_file(e))
                modules.push_back({it->path(), it->file_size(e), it->last_write_time(e)});
        }
    }
    static std::mutex mutex;
    static std::map<fs::path, std::pair<std::vector<Module>, std::vector<std::string>>> kept;
    const std::lock_guard lock(mutex);
    auto &known = kept[game];
    if (known.first == modules)
        return known.second;
    const auto names_in = [](const Bytes &bytes) {
        constexpr std::string_view ending = ".rpak";
        const std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        std::set<std::string> names;
        for (std::size_t at = 0; (at = text.find(ending, at)) != text.npos; at += ending.size())
        {
            auto begin = at;
            while (begin && (std::isalnum(static_cast<unsigned char>(text[begin - 1])) || text[begin - 1] == '_'))
                --begin;
            if (begin != at && at + ending.size() < text.size() && text[at + ending.size()] == '\0')
                {
                std::string name(text.substr(begin, at - begin));
                std::ranges::transform(name, name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
                names.insert(std::move(name));
            }
        }
        return names;
    };
    // What the program names depends on the kind of level; what a module adds to that is loaded with every one.
    std::set<std::string> added, program;
    for (const auto &module : modules)
    {
        try
        {
            (lower(module.file.extension().wstring()) == L".exe" ? program : added).merge(names_in(read_file(module.file)));
        }
        catch (const std::exception &e)
        {
            rsr::load_trace("assets: the packages that " + utf8(module.file.filename()) + " loads are unknown: " + e.what());
        }
    }
    std::error_code ec;
    std::erase_if(added, [&](const std::string &name) {
        return program.contains(name) || !fs::is_regular_file(game / L"paks" / L"Win64" / from_utf8(name + ".rpak"), ec);
    });
    known = {std::move(modules), {added.begin(), added.end()}};
    return known.second;
}
std::shared_ptr<const rapidjson::Document> settings_now() // for foundation/target_game.cpp
{
    return read_settings();
}
std::filesystem::path environment_game_folder()
{
    target_games::say();
    return game_folder();
}
std::vector<fs::path> chosen_source_folders()
{
    std::vector<fs::path> folders;
    const auto settings = read_settings();
    const auto &j = *settings;
    if (!j.IsObject())
        return folders;
    if (const auto games = j.FindMember("sourceGames"); games != j.MemberEnd() && games->value.IsObject())
        for (auto game = games->value.MemberBegin(); game != games->value.MemberEnd(); ++game)
            if (game->value.IsArray())
                for (const auto &folder : game->value.GetArray())
                    if (folder.IsString() && folder.GetStringLength())
                        folders.push_back(from_utf8(folder.GetString()));
    return folders;
}
bool may_run_code_from(const fs::path &path)
{
    const auto real = [](const fs::path &p) {
        std::error_code ec;
        auto found = fs::weakly_canonical(p, ec);
        return lower((ec ? p.lexically_normal() : found).wstring());
    };
    const auto file = real(path);
    const auto inside = [&](const fs::path &folder) {
        auto base = real(folder);
        while (!base.empty() && (base.back() == L'\\' || base.back() == L'/'))
            base.pop_back();
        return !base.empty() && file.starts_with(base) && (file.size() == base.size() || file[base.size()] == L'\\');
    };
    const auto chosen = chosen_source_folders();
    if (std::none_of(chosen.begin(), chosen.end(), inside))
        return true;
    const auto installed = universal_game_candidates(false);
    return inside(game_folder()) || std::any_of(installed.begin(), installed.end(), [&](const auto &p) { return inside(from_utf8(p)); });
}
std::filesystem::path watched_game_folder()
{
    return game_folder(); // the settings are only read again after their file changed
}
std::string game_folder_missing_text()
{
    const auto choice = target_games::current();
    return (choice.game ? choice.game->label + " was" : std::string("No game was")) +
           (choice.game ? " not found on this PC, and the files of another game are not used in its place. " : " found on this PC. ") +
           "Choose its folder in Settings, or run: resource_universal.exe setup --game <folder>";
}
bool is_map_vpk_path(const fs::path &path)
{
    return lower(path.extension().wstring()) == L".vpk";
}
bool resolve_retail_map_vpk(const fs::path &path, RetailMapVpk &out, std::string &error)
{
    using N = RespawnMapVpkNaming;
    VpkLeaf input;
    if (!split_map_vpk_leaf(lower(path.filename().wstring()), input))
    {
        error = "Not a map VPK (<language><context>_<map>" + std::string(N::part_marker) + "<part>" +
                std::string(N::extension) + "): " + utf8(path.filename());
        return false;
    }
    // The set is read from the files beside the input: data archive heads are <context>_<map>, directory heads add the
    // language in front.
    std::vector<std::wstring> archive_heads;
    std::vector<std::pair<std::wstring, fs::path>> dirs;
    std::error_code ec;
    for (const auto &entry : fs::directory_iterator(path.parent_path(), ec))
    {
        VpkLeaf leaf;
        if (!entry.is_regular_file(ec) || !split_map_vpk_leaf(lower(entry.path().filename().wstring()), leaf))
            continue;
        if (leaf.part == widen(N::dir_part))
            dirs.emplace_back(leaf.head, entry.path());
        else
            archive_heads.push_back(leaf.head);
    }
    std::wstring set_head;
    if (input.part == widen(N::dir_part))
    {
        for (const auto &h : archive_heads)
            if (input.head.ends_with(h) && h.size() > set_head.size())
                set_head = h;
        out.dir_vpk = path;
    }
    else
    {
        set_head = input.head;
        std::sort(dirs.begin(), dirs.end());
        const auto base = widen(N::base_language) + set_head;
        const std::pair<std::wstring, fs::path> *pick = nullptr;
        for (const auto &d : dirs)
            if (d.first.ends_with(set_head) && (!pick || d.first == base))
                pick = &d;
        if (!pick)
        {
            error = "Directory VPK for " + utf8(path.filename()) + " not found beside it";
            return false;
        }
        out.dir_vpk = pick->second;
    }
    const auto context_end = set_head.find(L'_');
    if (set_head.empty() || context_end == std::wstring::npos || context_end + 1 >= set_head.size())
    {
        error = "Map VPK set has no data archive or no map name: " + utf8(path.filename());
        return false;
    }
    out.map = utf8(fs::path(set_head.substr(context_end + 1)));
    if (!fs::is_regular_file(out.dir_vpk, ec))
    {
        error = "Directory VPK not found: " + utf8(out.dir_vpk);
        return false;
    }
    return true;
}
fs::path retail_map_vpk_cached_bsp(const RetailMapVpk &vpk)
{
    auto m = from_utf8(vpk.map);
    return rsr::workspace_root() / L"cache" / L"map-vpk" / m / L"maps" / (m.wstring() + L".bsp");
}
bool extract_retail_map_vpk(const RetailMapVpk &vpk, fs::path &bsp, std::string &error)
{
    std::error_code ec;
    error.clear();
    bsp = retail_map_vpk_cached_bsp(vpk);
    if (fs::is_regular_file(bsp, ec))
        return true;
    auto final_dir = bsp.parent_path().parent_path();
    auto staging = final_dir;
    staging += L".partial";
    fs::remove_all(staging, ec);
    fs::create_directories(staging, ec);
    if (ec)
    {
        error = "Cannot create VPK cache folder: " + utf8(staging);
        return false;
    }
    // Only maps/ (BSP, lumps, sidecars) is read from the cache.
    try
    {
        const auto package = open_vpk(vpk.dir_vpk);
        std::vector<const Asset *> members;
        for (const auto &asset : package.assets)
            if (const auto name = from_utf8(asset.name); lower(name.begin()->wstring()) == L"maps")
                members.push_back(&asset);
        MEMORYSTATUSEX memory{sizeof(memory)};
        GlobalMemoryStatusEx(&memory);
        parallel_for_budgeted(
            members.size(),
            [&](std::size_t i) {
                std::uint64_t bytes = members[i]->preload.size;
                for (const auto &chunk : members[i]->chunks)
                    bytes += chunk.expanded;
                return bytes;
            },
            memory.ullAvailPhys / 2, [&](std::size_t i) {
                for (const auto &file : export_vpk(package, *members[i], false).files)
                {
                    const auto path = staging / checked_relative(file.path);
                    std::error_code made;
                    fs::create_directories(path.parent_path(), made);
                    std::ofstream out(path, std::ios::binary);
                    out.write(reinterpret_cast<const char *>(file.bytes.data()), std::streamsize(file.bytes.size()));
                    if (!out.flush())
                        throw Error("cannot write " + utf8(path));
                }
            });
    }
    catch (const std::exception &e)
    {
        error = e.what();
    }
    if (!error.empty())
    {
        error = "Cannot unpack " + utf8(vpk.dir_vpk.filename()) + ": " + error;
        return false;
    }
    if (!fs::is_regular_file(staging / L"maps" / bsp.filename(), ec))
    {
        error = "VPK does not contain maps/" + utf8(bsp.filename());
        return false;
    }
    ec.clear();
    fs::remove_all(final_dir, ec);
    ec.clear();
    rsr::publish_rename(staging, final_dir, ec);
    if (ec)
    {
        error = "Cannot finalize VPK cache " + utf8(final_dir) + ": " + ec.message();
        return false;
    }
    return true;
}
std::vector<RetailMapVpk> list_retail_apex_maps(std::string &error)
{
    return list_retail_apex_maps_at(game_folder(), error);
}
std::vector<RetailMapVpk> list_retail_apex_maps_at(const std::filesystem::path &game, std::string &error)
{
    std::vector<RetailMapVpk> maps;
    if (game.empty())
    {
        error = game_folder_missing_text();
        return maps;
    }
    std::error_code ec;
    auto folder = game / L"vpk";
    fs::directory_iterator it(folder, ec);
    if (ec)
    {
        error = "Cannot read " + utf8(folder);
        return maps;
    }
    // A map set is one whose directory tree holds maps/<map>.bsp; shared-content sets carry no BSP.
    std::set<std::wstring> seen;
    for (const auto &entry : it)
    {
        VpkLeaf leaf;
        if (!split_map_vpk_leaf(lower(entry.path().filename().wstring()), leaf) ||
            leaf.part != widen(RespawnMapVpkNaming::dir_part))
            continue;
        RetailMapVpk vpk;
        std::string ignored;
        if (!resolve_retail_map_vpk(entry.path(), vpk, ignored) || !seen.insert(lower(vpk.dir_vpk.wstring())).second)
            continue;
        const auto bsp = "maps/" + vpk.map + ".bsp";
        bool has_bsp = false;
        try
        {
            const auto package = open_vpk(vpk.dir_vpk);
            for (const auto &a : package.assets)
            {
                auto n = a.name;
                std::replace(n.begin(), n.end(), '\\', '/');
                std::transform(n.begin(), n.end(), n.begin(),
                               [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 'a' - 'A') : c; });
                if (n == bsp)
                {
                    has_bsp = true;
                    break;
                }
            }
        }
        catch (const std::exception &)
        {
            continue;
        }
        if (has_bsp && std::none_of(maps.begin(), maps.end(), [&](const RetailMapVpk &m) { return m.map == vpk.map; }))
            maps.push_back(std::move(vpk));
    }
    std::sort(maps.begin(), maps.end(), [](const auto &a, const auto &b) { return a.map < b.map; });
    if (maps.empty())
        error = "No map directory VPKs in " + utf8(folder);
    return maps;
}
bool ensure_apex_map_asset_sidecar(const fs::path &bsp, std::string &error)
{
    error.clear();
    std::error_code ec;
    auto sidecar = bsp;
    sidecar += L".assets.json";
    if (fs::exists(sidecar, ec))
        return true;
    auto game = game_folder();
    if (game.empty())
        return true;
    auto paks = game / L"paks" / L"Win64";
    if (!fs::is_directory(paks, ec))
        return true;
    // Map package first, then shared packages; identical duplicates resolve to the first provider.
    std::vector<std::wstring> stems{lower(bsp.stem().wstring())};
    for (const auto &name : game_module_paks(game))
        stems.push_back(widen(name));
    stems.insert(stems.end(), {L"common_mp", L"common", L"common_early"});
    std::vector<fs::path> providers;
    for (const auto &stem : stems)
    {
        auto base = paks / (stem + L".rpak");
        if (fs::is_regular_file(base, ec))
            providers.push_back(base);
        for (auto &e : fs::directory_iterator(paks, ec))
        {
            auto n = lower(e.path().filename().wstring());
            if (e.is_regular_file(ec) && n.size() == stem.size() + 9 && n.starts_with(stem + L"(") &&
                n.ends_with(L").rpak"))
                providers.push_back(e.path());
        }
    }
    if (providers.empty())
        return true;
    auto escape = [](std::string s) {
        std::string o;
        for (char c : s)
        {
            if (c == '"' || c == '\\')
                o += '\\';
            o += c;
        }
        return o;
    };
    const auto *made_for = target_games::recognise(game);
    std::string json = "{\"schema\":\"resource-map-editor-assets-v1\"," +
                       (made_for ? "\"game\":\"" + made_for->id + "\"," : std::string{}) + "\"providers\":[";
    for (std::size_t i = 0; i < providers.size(); ++i)
    {
        if (i)
            json += ',';
        json += '"' + escape(utf8(providers[i])) + '"';
    }
    json += "],\"bindings\":[]}\n";
    std::ofstream out(sidecar, std::ios::binary);
    out << json;
    if (!out)
    {
        error = "Cannot write " + utf8(sidecar);
        return false;
    }
    return true;
}
}

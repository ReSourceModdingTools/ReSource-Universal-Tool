// Converts installed RUT map mods from map VPKs to WRAP assets in an RPAK.
#include "modules/ReBuild/map_mod_vpk_convert.hpp"
#include "formats/scratch.hpp"
#include "formats/wrap.hpp"
#include "foundation/core.hpp"
#include "foundation/guid.hpp"
#include "foundation/map_naming.hpp"
#include "foundation/map_vpk_source.hpp"
#include "modules/ReBuild/map_mod_package.hpp"
#include "foundation/map_mod_rpak_only.hpp"
#include <algorithm>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
namespace rsr::map
{
namespace
{
using Path = std::filesystem::path;
using Identities = std::multiset<std::pair<std::uint64_t, std::string>>; // GUID and type of each asset
void check(bool good, const std::string &why)
{
    if (!good)
        throw Error(why);
}
std::string system_text()
{
    return std::system_category().message(int(GetLastError()));
}
struct ReceiptFile
{
    std::string path, sha;
    std::uint64_t bytes{};
};
struct Receipt
{
    rapidjson::Document json;
    std::string map;
    std::map<std::string, ReceiptFile> files; // by lower-case path
};
// Empty when the folder is not a map mod RUT built. A damaged receipt is an error, not another author's mod.
std::optional<Receipt> read_receipt(const Path &mod)
{
    const auto path = mod / path_utf8(MapModReceipt::file);
    if (!fs::is_regular_file(fs::symlink_status(path)))
        return {};
    const auto bytes = read_file(path);
    Receipt out;
    out.json.Parse<rapidjson::kParseIterativeFlag | rapidjson::kParseValidateEncodingFlag>(
        reinterpret_cast<const char *>(bytes.data()), bytes.size());
    check(!out.json.HasParseError() && out.json.IsObject(), "The mod receipt is not valid JSON: " + path_text(path));
    const auto text = [](const rapidjson::Value &object, const char *key) {
        const auto field = object.FindMember(key);
        return field != object.MemberEnd() && field->value.IsString()
                   ? std::string(field->value.GetString(), field->value.GetStringLength())
                   : std::string();
    };
    if (text(out.json, "schema") != MapModReceipt::schema)
        return {};
    out.map = text(out.json, "map");
    check(map_name_valid(out.map), "The mod receipt has no valid map name: " + path_text(path));
    const auto files = out.json.FindMember("files");
    check(files != out.json.MemberEnd() && files->value.IsArray(),
          "The mod receipt has no file list: " + path_text(path));
    for (const auto &row : files->value.GetArray())
    {
        check(row.IsObject(), "The mod receipt has a damaged file list: " + path_text(path));
        const auto size = row.FindMember("bytes");
        check(size != row.MemberEnd() && size->value.IsUint64(),
              "The mod receipt has a damaged file list: " + path_text(path));
        ReceiptFile file{text(row, "path"), text(row, "sha256"), size->value.GetUint64()};
        check(!file.path.empty() && !file.sha.empty(), "The mod receipt has a damaged file list: " + path_text(path));
        checked_relative(file.path);
        auto key = lower(file.path);
        check(out.files.emplace(std::move(key), std::move(file)).second,
              "The mod receipt lists a file twice: " + path_text(path));
    }
    return out;
}
void require_unchanged(const Path &mod, const ReceiptFile &file)
{
    // No part of the path below the mod may lead somewhere else.
    auto path = mod;
    for (const auto &part : checked_relative(file.path))
    {
        path /= part;
        const auto attributes = GetFileAttributesW(path.c_str());
        check(attributes != INVALID_FILE_ATTRIBUTES, "A file of the mod is missing, nothing was changed: " + file.path);
        check(!(attributes & FILE_ATTRIBUTE_REPARSE_POINT),
              "A file of the mod is behind a link, nothing was changed: " + file.path);
    }
    check(fs::is_regular_file(path) && fs::file_size(path) == file.bytes &&
              sha256_hex(file_view(path)->span()) == lower(file.sha),
          "A file was changed after RUT built the mod, nothing was changed: " + file.path);
}
// A new file, never an existing one.
class NewFile
{
  public:
    explicit NewFile(const Path &path) : path_(path)
    {
        handle_ = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE)
            throw Error("Cannot create " + path_text(path) + ": " + system_text());
        own_scratch(path);
    }
    ~NewFile()
    {
        if (handle_ != INVALID_HANDLE_VALUE)
            CloseHandle(handle_);
    }
    NewFile(const NewFile &) = delete;
    NewFile &operator=(const NewFile &) = delete;
    void write(std::span<const std::uint8_t> bytes)
    {
        while (!bytes.empty())
        {
            const auto want = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), std::size_t(1) << 30));
            DWORD written{};
            if (!WriteFile(handle_, bytes.data(), want, &written, nullptr) || !written)
                throw Error("Cannot write " + path_text(path_) + ": " + system_text());
            bytes = bytes.subspan(written);
        }
    }
    void finish()
    {
        if (!FlushFileBuffers(handle_))
            throw Error("Cannot flush " + path_text(path_) + ": " + system_text());
        CloseHandle(std::exchange(handle_, INVALID_HANDLE_VALUE));
    }

  private:
    Path path_;
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};
// The changes made so far. Unless committed, undo takes them back in reverse order.
class Changes
{
  public:
    // Never replaces a file and never falls back to a copy.
    void move(const Path &from, const Path &to)
    {
        if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH))
            throw Error("Cannot move " + path_text(from) + " to " + path_text(to) + ": " + system_text());
        moves_.emplace_back(from, to);
    }
    // Creates a folder of the mod with its missing parents.
    void folder(const Path &path)
    {
        if (fs::is_directory(path))
            return;
        folder(path.parent_path());
        if (fs::create_directory(path))
            folders_.push_back(path);
    }
    void temporary(const Path &path) { temporary_.push_back(path); }
    void backup(const Path &path) { backup_ = path; }
    void commit() { *this = {}; }
    // Returns what could not be put back; empty when the earlier state is complete.
    std::string undo()
    {
        std::string problems;
        for (; !moves_.empty(); moves_.pop_back())
        {
            const auto &[from, to] = moves_.back();
            if (!MoveFileExW(to.c_str(), from.c_str(), MOVEFILE_WRITE_THROUGH))
                problems += "; could not put back " + path_text(from) + " from " + path_text(to) + ": " + system_text();
        }
        std::error_code ec;
        for (const auto &path : temporary_)
            fs::remove(path, ec);
        for (; !folders_.empty(); folders_.pop_back())
            fs::remove(folders_.back(), ec); // only when empty
        // What is left in the backup are links to, or copies of, files that stayed in the mod.
        if (!backup_.empty() && problems.empty())
        {
            fs::remove_all(backup_, ec);
            fs::remove(backup_.parent_path(), ec); // only when empty
        }
        return problems;
    }

  private:
    std::vector<std::pair<Path, Path>> moves_;
    std::vector<Path> temporary_, folders_;
    Path backup_;
};
struct Member
{
    const Package *vpk{};
    const Asset *asset{};
    std::uint64_t size{};
    Bytes read() const
    {
        auto exported = export_vpk(*vpk, *asset, false);
        check(exported.files.size() == 1, "A VPK file could not be read as 1 file: " + asset->name);
        return std::move(exported.files.front().bytes);
    }
};
using Members = std::map<std::string, Member>; // by lower-case path
// The union of the client and server archives.
Members collect_members(const std::vector<Package> &vpks)
{
    Members out;
    for (const auto &vpk : vpks)
        for (const auto &asset : vpk.assets)
        {
            Member member{&vpk, &asset};
            const auto bytes = member.read();
            member.size = bytes.size();
            const auto [found, added] = out.try_emplace(lower(asset.name), member);
            check(added || found->second.read() == bytes,
                  "The client and server VPK hold different versions of " + asset.name + ", nothing was changed");
        }
    return out;
}
Identities identities(const Package &pak)
{
    Identities out;
    for (const auto &asset : pak.assets)
        out.emplace(asset.guid, asset.type);
    return out;
}
// Every member must be in the written pak, and nothing else.
void verify_pak(const Path &pak, const Members &members)
{
    Identities expected;
    const auto written = open_rpak_mapped(pak);
    std::map<std::uint64_t, const Asset *> files;
    for (const auto &asset : written.assets)
        if (asset.type == "wrap")
            files.emplace(asset.guid, &asset);
    for (const auto &[name, member] : members)
    {
        const auto guid = string_to_guid(name);
        const auto found = files.find(guid);
        check(found != files.end() && read_wrap(written, *found->second) == member.read(),
              "The new pak does not give back " + member.asset->name);
        expected.emplace(guid, "wrap");
    }
    check(identities(written) == expected, "The new pak holds more than the files of the VPKs");
}
// The packages of preload.rson in their order, with 1 more at the end.
std::string preload_with(std::string text, const std::string &pak)
{
    const auto line = "    \"" + pak + "\"\n";
    if (text.empty())
        return "Paks:\n[\n" + line + "]\n";
    const auto end = text.rfind(']');
    check(end != text.npos, "preload.rson has no package list");
    if (text.find('"' + pak + '"') != text.npos)
        return text;
    return text.insert(end, (end && text[end - 1] != '\n' ? "\n" : "") + line);
}
// A file that takes its place in the mod, with the row the receipt gets for it.
struct Output
{
    ReceiptFile row;
    Path staged;
};
std::string updated_receipt(Receipt &receipt, const std::set<std::string> &removed, const std::vector<Output> &outputs)
{
    auto &json = receipt.json;
    auto &memory = json.GetAllocator();
    const auto string = [&](const std::string &value) {
        return rapidjson::Value(value.c_str(), static_cast<rapidjson::SizeType>(value.size()), memory);
    };
    std::map<std::string, const ReceiptFile *> changed;
    for (const auto &output : outputs)
        changed.emplace(lower(output.row.path), &output.row);
    rapidjson::Value kept(rapidjson::kArrayType);
    for (auto &row : json["files"].GetArray())
    {
        const auto path = lower(row["path"].GetString());
        if (removed.contains(path))
            continue;
        if (const auto found = changed.find(path); found != changed.end())
        {
            row["bytes"].SetUint64(found->second->bytes);
            row["sha256"] = string(found->second->sha);
        }
        kept.PushBack(row, memory);
    }
    for (const auto &output : outputs)
        if (!receipt.files.contains(lower(output.row.path)))
        {
            rapidjson::Value row(rapidjson::kObjectType);
            row.AddMember("path", string(output.row.path), memory);
            row.AddMember("bytes", rapidjson::Value(output.row.bytes), memory);
            row.AddMember("sha256", string(output.row.sha), memory);
            kept.PushBack(row, memory);
        }
    json["files"] = kept;
    const auto requirement = map_mod_plugin_requirement_json();
    rapidjson::Document value(&memory);
    value.Parse(requirement.data(), requirement.size());
    check(!value.HasParseError(), "The plugin requirement is not valid JSON");
    json.RemoveMember("requires_plugins");
    json.AddMember("requires_plugins", static_cast<rapidjson::Value &>(value), memory);
    rapidjson::StringBuffer text;
    rapidjson::Writer<rapidjson::StringBuffer> writer(text);
    check(json.Accept(writer), "The mod receipt could not be written");
    return std::string(text.GetString(), text.GetSize()) + "\n";
}
std::span<const std::uint8_t> bytes_of(const std::string &text)
{
    return {reinterpret_cast<const std::uint8_t *>(text.data()), text.size()};
}
// The files RUT put in the mod's VPK folder.
struct VpkFolder
{
    Path path; // relative to the mod
    std::set<std::string> archives, switches;
    std::vector<std::string> directories;
};
VpkFolder find_vpk_folder(const Receipt &receipt)
{
    VpkFolder out;
    for (const auto &[key, file] : receipt.files)
        if (const auto path = checked_relative(key); path_text(path.extension()) == RespawnMapVpkNaming::extension)
        {
            check(out.archives.empty() || out.path == path.parent_path(), "The mod keeps VPKs in more than 1 folder");
            out.path = path.parent_path();
            out.archives.insert(key);
        }
    if (out.archives.empty())
        return out;
    check(!out.path.empty(), "The mod keeps its VPKs outside a VPK folder");
    std::vector<std::string> data;
    for (const auto context : RespawnMapVpkNaming::contexts)
    {
        const auto key = [&](const std::string &name) { return lower(path_text(out.path / path_utf8(name))); };
        const auto directory = key(RespawnMapVpkNaming::dir_name(context, receipt.map));
        if (!out.archives.contains(directory))
            continue;
        out.directories.push_back(directory);
        data.push_back(key(std::string(context) + "_" + receipt.map + std::string(RespawnMapVpkNaming::part_marker)));
    }
    for (const auto &archive : out.archives)
        check(std::ranges::find(out.directories, archive) != out.directories.end() ||
                  std::ranges::any_of(data, [&](const auto &prefix) { return archive.starts_with(prefix); }),
              "This VPK is not one of the map's own archives: " + archive);
    for (const auto &[key, file] : receipt.files)
        if (!out.archives.contains(key) && checked_relative(key).parent_path() == out.path)
            out.switches.insert(key);
    return out;
}
void convert(const Path &mod, MapModVpkConvertResult &out, bool dry_run, Changes &changes)
{
    const auto attributes = GetFileAttributesW(mod.c_str());
    check(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY),
          "The mod folder does not exist: " + path_text(mod));
    check(!(attributes & FILE_ATTRIBUTE_REPARSE_POINT), "The mod folder is a link: " + path_text(mod));
    auto receipt = read_receipt(mod);
    check(receipt.has_value(), "This is not a map mod RUT built: " + path_text(mod));
    out.resource_mod = true;
    out.map = receipt->map;
    const auto pak_folder = map_layout_folder("pakFolder");
    const auto level_name = receipt->map + ".rpak", files_name = map_files_pak_name(receipt->map),
               presence_name = map_presence_pak_name(receipt->map);
    const auto level_route = pak_folder + level_name, files_route = pak_folder + files_name,
               presence_route = pak_folder + presence_name,
               preload_route = pak_folder + "preload.rson", requirements_route = std::string(mod_requirements_file);
    out.files_pak = mod / checked_relative(files_route);
    const auto folder = find_vpk_folder(*receipt);
    if (folder.archives.empty())
    {
        out.already = true;
        return;
    }

    // The other files RUT put in the VPK folder only switch it on. They stay when the user keeps own files there.
    auto removed = folder.archives;
    bool own_files = false;
    if (fs::is_directory(mod / folder.path))
        for (const auto &item : fs::directory_iterator(mod / folder.path))
            own_files |= !receipt->files.contains(lower(path_text(item.path().lexically_relative(mod))));
    if (own_files)
        out.warnings.push_back("The VPK folder holds files RUT did not make, so it stays: " + path_text(folder.path));
    else
        removed.insert(folder.switches.begin(), folder.switches.end());
    for (const auto &key : removed)
        require_unchanged(mod, receipt->files.at(key));
    out.vpk_files = removed.size();

    std::vector<Package> vpks;
    for (const auto &directory : folder.directories)
        vpks.push_back(open_vpk(mod / checked_relative(receipt->files.at(directory).path)));
    const auto members = collect_members(vpks);
    out.members = members.size();
    for (const auto &[name, member] : members)
    {
        out.member_bytes += member.size;
        // Without the plugin the game would find a loose map, start it and fail on the files it lacks, so the copies
        // RUT made leave with the VPKs.
        if (!fs::is_regular_file(mod / checked_relative(name)))
            continue;
        const auto row = receipt->files.find(name);
        if (row == receipt->files.end())
        {
            out.warnings.push_back("The mod also has a loose file RUT did not make, so it stays: " + name);
            continue;
        }
        if (!std::ranges::equal(file_view(mod / checked_relative(name))->span(), member.read()))
        {
            out.warnings.push_back("The loose file differs from the one in the VPK, so it stays: " + name);
            continue;
        }
        require_unchanged(mod, row->second);
        removed.insert(name);
        ++out.loose_copies;
    }

    // What this writes may take the place of a file the receipt describes, never of one it does not know.
    std::vector<std::string> routes{presence_route, preload_route, requirements_route};
    if (!members.empty())
    {
        check(!receipt->files.contains(lower(files_route)),
              "The mod already has a package with this name, nothing was changed: " + files_route);
        routes.insert(routes.begin(), {files_route, level_route});
    }
    const auto listed = [&](const std::string &route) { return receipt->files.contains(lower(route)); };
    for (const auto &route : routes)
        if (listed(route))
            require_unchanged(mod, receipt->files.at(lower(route)));
        else
            check(!fs::exists(fs::symlink_status(mod / checked_relative(route))),
                  "This file is not in the mod receipt, nothing was changed: " + route);
    std::string preload;
    if (listed(preload_route))
    {
        const auto bytes = read_file(mod / checked_relative(preload_route));
        preload.assign(bytes.begin(), bytes.end());
    }
    preload = preload_with(std::move(preload), presence_name);

    const auto problem = plugin_problem("The converted map", RpakOnlyMapsPlugin::file, plugin_state(mod, RpakOnlyMapsPlugin::file));
    check(problem.empty(), problem);
    auto requirements = read_mod_requirements(mod);
    for (const auto &plugin : requirements.plugins)
        check(lower(plugin.file) == lower(RpakOnlyMapsPlugin::file),
              "The mod already needs another plugin, nothing was changed: " + plugin.file);
    const auto provide = [&](const std::string &pak, const std::vector<std::string> &paths, const std::string &with) {
        auto entry = std::ranges::find(requirements.files, pak, &ModRpakContents::pak);
        if (entry == requirements.files.end())
            entry = requirements.files.insert(entry, ModRpakContents{pak, {}, with});
        for (const auto &path : paths)
            if (std::ranges::find(entry->paths, path) == entry->paths.end())
                entry->paths.push_back(path);
    };
    if (!members.empty())
    {
        std::vector<std::string> names;
        for (const auto &[name, member] : members)
            names.push_back(member.asset->name);
        provide(files_name, names, level_name);
    }
    provide(presence_name, map_presence_routes(receipt->map), {});
    if (dry_run)
        return;

    const auto backup = next_map_mod_backup(mod.parent_path());
    std::vector<Output> outputs;
    const auto stage = [&](const Path &target, const std::function<void(NewFile &)> &write) {
        changes.folder(target.parent_path());
        auto name = target.filename();
        name += L".";
        name += backup.filename();
        const auto staged = target.parent_path() / name;
        NewFile file(staged);
        changes.temporary(staged);
        write(file);
        file.finish();
        return staged;
    };
    const auto stage_bytes = [&](const Path &target, std::span<const std::uint8_t> bytes) {
        const auto staged = stage(target, [&](NewFile &file) { file.write(bytes); });
        check(std::ranges::equal(file_view(staged)->span(), bytes),
              "The new file was not written correctly: " + path_text(target));
        return staged;
    };
    const auto add = [&](const std::string &route, const Path &staged) {
        const auto row = receipt->files.find(lower(route));
        outputs.push_back({{row == receipt->files.end() ? route : row->second.path,
                            sha256_hex(file_view(staged)->span()), fs::file_size(staged)},
                           staged});
    };
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const auto created = (std::uint64_t(now.dwHighDateTime) << 32) | now.dwLowDateTime;
    if (!members.empty())
    {
        std::vector<WrapStream> streams;
        for (const auto &[name, member] : members)
            streams.push_back({member.asset->name, member.size,
                               [&member](const std::function<void(std::span<const std::uint8_t>)> &sink) {
                                   sink(member.read());
                               }});
        const auto staged = stage(out.files_pak, [&](NewFile &file) {
            write_wrap_pak({}, streams, created, [&](std::span<const std::uint8_t> bytes) { file.write(bytes); });
        });
        verify_pak(staged, members);
        add(files_route, staged);
        // The plugin serves the files while the game has the level package loaded, so there must be one.
        if (!listed(level_route))
            add(level_route, stage_bytes(mod / checked_relative(level_route), empty_pak(created)));
    }
    // The receipt lists the packages in the order of preload.rson, so the presence package follows all others.
    add(presence_route,
        stage_bytes(mod / checked_relative(presence_route), map_presence_pak(receipt->map, created)));
    add(preload_route, stage_bytes(mod / checked_relative(preload_route), bytes_of(preload)));
    add(requirements_route, stage_bytes(mod / checked_relative(requirements_route),
                                        bytes_of(mod_requirements_json(requirements.files))));
    const auto receipt_path = mod / path_utf8(MapModReceipt::file);
    const auto new_receipt = stage_bytes(receipt_path, bytes_of(updated_receipt(*receipt, removed, outputs)));

    // The backup is the complete earlier mod: it can be put back as it is, and a later rebuild recognises and removes
    // it. Files that stay are linked into it, the replaced ones are moved there.
    fs::create_directories(backup.parent_path());
    check(fs::create_directory(backup), "The backup folder already exists: " + path_text(backup));
    changes.backup(backup);
    auto replaced = removed;
    for (const auto &output : outputs)
        replaced.insert(lower(output.row.path));
    for (const auto &[key, file] : receipt->files)
    {
        const auto relative = checked_relative(file.path);
        const auto from = mod / relative, to = backup / relative;
        if (!fs::is_regular_file(fs::symlink_status(from)))
        {
            out.warnings.push_back("The mod lacks a file of its receipt: " + file.path);
            continue;
        }
        fs::create_directories(to.parent_path());
        if (replaced.contains(key))
            continue;
        std::error_code unsupported;
        fs::create_hard_link(from, to, unsupported);
        if (unsupported)
            fs::copy_file(from, to);
    }
    // New files first, VPKs next, receipt last: a stop in between leaves every map file in a pak or in the VPKs.
    for (const auto &output : outputs)
    {
        const auto relative = checked_relative(output.row.path);
        if (listed(output.row.path))
            changes.move(mod / relative, backup / relative);
        changes.move(output.staged, mod / relative);
    }
    for (const auto &key : removed)
    {
        const auto relative = checked_relative(receipt->files.at(key).path);
        changes.move(mod / relative, backup / relative);
    }
    changes.move(receipt_path, backup / path_utf8(MapModReceipt::file));
    changes.move(new_receipt, receipt_path);
    changes.commit();
    out.converted = true;
    out.backup_directory = backup;
    std::error_code ec;
    for (const auto &key : removed)
        fs::remove((mod / checked_relative(key)).parent_path(), ec); // only when empty
    if (!own_files && fs::exists(mod / folder.path, ec))
        out.warnings.push_back("The empty VPK folder could not be removed: " + path_text(folder.path));
}
Path plain_folder(const Path &folder)
{
    const auto path = fs::absolute(folder).lexically_normal();
    return path.has_filename() ? path : path.parent_path();
}
}
bool convert_map_mod_vpks(const Path &mod, MapModVpkConvertResult &out, std::string &error, bool dry_run)
{
    MapModVpkConvertResult result;
    Changes changes;
    error.clear();
    bool good = false;
    try
    {
        convert(plain_folder(mod), result, dry_run, changes);
        good = true;
    }
    catch (const std::exception &problem)
    {
        error = problem.what();
        error += changes.undo();
    }
    out = std::move(result);
    return good;
}
int run_map_mod_vpk_convert(std::span<const std::string> args)
{
    try
    {
        std::string mod, mods;
        bool dry_run = false;
        for (std::size_t i = 0; i < args.size(); ++i)
        {
            const auto &key = args[i];
            if (key == "--dry-run")
            {
                dry_run = true;
                continue;
            }
            check(key == "--mod" || key == "--mods", "Unknown option: " + key);
            check(i + 1 < args.size() && !args[i + 1].empty(), key + " needs a folder");
            auto &value = key == "--mod" ? mod : mods;
            check(value.empty(), key + " was given twice");
            value = args[++i];
        }
        check(mod.empty() != mods.empty(), "Give either --mod or --mods");
        std::vector<Path> folders;
        if (!mod.empty())
            folders.push_back(plain_folder(path_utf8(mod)));
        else
            for (const auto &item : fs::directory_iterator(plain_folder(path_utf8(mods))))
                if (item.is_directory())
                    folders.push_back(item.path());
        std::ranges::sort(folders);
        std::size_t converted = 0, ready = 0, already = 0, skipped = 0, failed = 0;
        std::ostringstream rows;
        const char *comma = "";
        for (const auto &folder : folders)
        {
            MapModVpkConvertResult result;
            std::string error;
            bool good = false;
            try
            {
                if (!mods.empty() && !read_receipt(folder))
                {
                    ++skipped;
                    continue;
                }
                good = convert_map_mod_vpks(folder, result, error, dry_run);
            }
            catch (const std::exception &problem)
            {
                error = problem.what();
            }
            const char *state = !good              ? "failed"
                                : result.already   ? "nothing to do, the mod has no VPK"
                                : result.converted ? "converted"
                                                   : "can be converted";
            ++(!good ? failed : result.already ? already : result.converted ? converted : ready);
            rows << std::exchange(comma, ",") << "{\"mod\":" << json_string(path_text(folder))
                 << ",\"map\":" << json_string(result.map) << ",\"state\":" << json_string(state)
                 << ",\"files_in_pak\":" << result.members << ",\"file_bytes\":" << result.member_bytes
                 << ",\"loose_copies\":" << result.loose_copies << ",\"vpk_files\":" << result.vpk_files
                 << ",\"backup\":" << json_string(path_text(result.backup_directory))
                 << ",\"error\":" << json_string(error) << ",\"warnings\":[";
            for (std::size_t i = 0; i < result.warnings.size(); ++i)
                rows << (i ? "," : "") << json_string(result.warnings[i]);
            rows << "]}";
        }
        std::cout << "{\"dry_run\":" << (dry_run ? "true" : "false") << ",\"converted\":" << converted
                  << ",\"can_be_converted\":" << ready << ",\"nothing_to_do\":" << already << ",\"skipped\":" << skipped
                  << ",\"failed\":" << failed << ",\"mods\":[" << rows.str() << "]}\n";
        return failed ? 2 : 0;
    }
    catch (const std::exception &problem)
    {
        std::cerr << "Map mod VPK conversion: " << problem.what() << '\n';
        return 2;
    }
}
}

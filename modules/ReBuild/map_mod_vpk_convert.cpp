// Converts installed RUT map mods from map VPKs to WRAP assets in an RPAK.
#include "modules/ReBuild/map_mod_vpk_convert.hpp"
#include "formats/scratch.hpp"
#include "formats/rpak_resident_models.hpp"
#include "formats/wrap.hpp"
#include "foundation/core.hpp"
#include "foundation/guid.hpp"
#include "foundation/map_naming.hpp"
#include "foundation/map_pak_lists.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/runtime_settings.hpp"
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
    // The name of a file; the rules for new names (map_name_valid) can be later than the mod.
    check(!out.map.empty() && checked_relative(out.map) == path_utf8(out.map).filename(),
          "The mod receipt has no valid map name: " + path_text(path));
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
// No part of the path below the mod may lead somewhere else.
Path require_inside(const Path &mod, const std::string &route)
{
    auto path = mod;
    for (const auto &part : checked_relative(route))
    {
        path /= part;
        const auto attributes = GetFileAttributesW(path.c_str());
        check(attributes != INVALID_FILE_ATTRIBUTES, "A file of the mod is missing, nothing was changed: " + route);
        check(!(attributes & FILE_ATTRIBUTE_REPARSE_POINT),
              "A file of the mod is behind a link, nothing was changed: " + route);
    }
    return path;
}
bool as_built(const Path &path, const ReceiptFile &file)
{
    return fs::is_regular_file(path) && fs::file_size(path) == file.bytes &&
           sha256_hex(file_view(path)->span()) == lower(file.sha);
}
void require_unchanged(const Path &mod, const ReceiptFile &file)
{
    check(as_built(require_inside(mod, file.path), file),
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
// A file that takes its place in the mod, with the row the receipt gets for it.
struct Output
{
    ReceiptFile row;
    Path staged;
    bool listed = true; // false for a file of the user's that RUT adds to without making it its own
};
// `every_map` replaces the list of packages every map needs, and `needs_plugin` adds the plugin the mod needs.
std::string updated_receipt(Receipt &receipt, const std::set<std::string> &removed, const std::vector<Output> &outputs,
                            const std::optional<std::vector<std::string>> &every_map, bool needs_plugin)
{
    auto &json = receipt.json;
    auto &memory = json.GetAllocator();
    const auto string = [&](const std::string &value) {
        return rapidjson::Value(value.c_str(), static_cast<rapidjson::SizeType>(value.size()), memory);
    };
    std::map<std::string, const ReceiptFile *> changed;
    for (const auto &output : outputs)
        if (output.listed)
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
        if (output.listed && !receipt.files.contains(lower(output.row.path)))
        {
            rapidjson::Value row(rapidjson::kObjectType);
            row.AddMember("path", string(output.row.path), memory);
            row.AddMember("bytes", rapidjson::Value(output.row.bytes), memory);
            row.AddMember("sha256", string(output.row.sha), memory);
            kept.PushBack(row, memory);
        }
    json["files"] = kept;
    if (every_map)
    {
        rapidjson::Value names(rapidjson::kArrayType);
        for (const auto &name : *every_map)
            names.PushBack(string(name), memory);
        json.RemoveMember(MapModReceipt::every_map_paks);
        json.AddMember(rapidjson::StringRef(MapModReceipt::every_map_paks), names, memory);
    }
    if (needs_plugin)
    {
        const auto requirement = map_mod_plugin_requirement_json();
        rapidjson::Document value(&memory);
        value.Parse(requirement.data(), requirement.size());
        check(!value.HasParseError(), "The plugin requirement is not valid JSON");
        json.RemoveMember("requires_plugins");
        json.AddMember("requires_plugins", static_cast<rapidjson::Value &>(value), memory);
    }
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
// Writes the new files of a mod beside the old ones and then puts them in place, with a complete backup.
class Update
{
  public:
    Update(const Path &mod, Receipt &receipt, Changes &changes)
        : mod_(mod), receipt_(receipt), changes_(changes), backup_(next_map_mod_backup(mod.parent_path()))
    {
    }
    std::vector<Output> outputs;
    std::set<std::string> removed; // lower-case paths
    Path stage(const Path &target, const std::function<void(NewFile &)> &write)
    {
        changes_.folder(target.parent_path());
        auto name = target.filename();
        name += L".";
        name += backup_.filename();
        const auto staged = target.parent_path() / name;
        NewFile file(staged);
        changes_.temporary(staged);
        write(file);
        file.finish();
        return staged;
    }
    Path stage_bytes(const Path &target, std::span<const std::uint8_t> bytes)
    {
        const auto staged = stage(target, [&](NewFile &file) { file.write(bytes); });
        check(std::ranges::equal(file_view(staged)->span(), bytes),
              "The new file was not written correctly: " + path_text(target));
        return staged;
    }
    void add(const std::string &route, const Path &staged, bool listed = true)
    {
        const auto row = receipt_.files.find(lower(route));
        outputs.push_back({{row == receipt_.files.end() ? route : row->second.path,
                            sha256_hex(file_view(staged)->span()), fs::file_size(staged)},
                           staged,
                           listed});
    }
    // Returns the backup folder.
    Path publish(const std::optional<std::vector<std::string>> &every_map, bool needs_plugin,
                 std::vector<std::string> &warnings)
    {
        const auto receipt_path = mod_ / path_utf8(MapModReceipt::file);
        const auto new_receipt =
            stage_bytes(receipt_path, bytes_of(updated_receipt(receipt_, removed, outputs, every_map, needs_plugin)));
        // The backup is the complete earlier mod: it can be put back as it is, and a later rebuild recognises and removes
        // it. Files that stay are linked into it, the replaced ones are moved there.
        fs::create_directories(backup_.parent_path());
        check(fs::create_directory(backup_), "The backup folder already exists: " + path_text(backup_));
        changes_.backup(backup_);
        auto replaced = removed;
        for (const auto &output : outputs)
            replaced.insert(lower(output.row.path));
        for (const auto &[key, file] : receipt_.files)
        {
            const auto relative = checked_relative(file.path);
            const auto from = mod_ / relative, to = backup_ / relative;
            if (!fs::is_regular_file(fs::symlink_status(from)))
            {
                warnings.push_back("The mod lacks a file of its receipt: " + file.path);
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
        // New files first, removed ones next, receipt last: a stop in between leaves every file of the map somewhere the
        // game finds it.
        for (const auto &output : outputs)
        {
            const auto relative = checked_relative(output.row.path);
            if (fs::exists(fs::symlink_status(mod_ / relative)))
            {
                fs::create_directories((backup_ / relative).parent_path());
                changes_.move(mod_ / relative, backup_ / relative);
            }
            changes_.move(output.staged, mod_ / relative);
        }
        for (const auto &key : removed)
        {
            const auto relative = checked_relative(receipt_.files.at(key).path);
            changes_.move(mod_ / relative, backup_ / relative);
        }
        changes_.move(receipt_path, backup_ / path_utf8(MapModReceipt::file));
        changes_.move(new_receipt, receipt_path);
        changes_.commit();
        return backup_;
    }

  private:
    const Path &mod_;
    Receipt &receipt_;
    Changes &changes_;
    Path backup_;
};
// The receipt of a mod folder that may be changed.
Receipt open_mod(const Path &mod)
{
    const auto attributes = GetFileAttributesW(mod.c_str());
    check(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY),
          "The mod folder does not exist: " + path_text(mod));
    check(!(attributes & FILE_ATTRIBUTE_REPARSE_POINT), "The mod folder is a link: " + path_text(mod));
    auto receipt = read_receipt(mod);
    check(receipt.has_value(), "This is not a map mod RUT built: " + path_text(mod));
    return std::move(*receipt);
}
// The packages the receipt says every map needs; nothing for a mod from before that was declared.
std::optional<std::vector<std::string>> declared_every_map(const Receipt &receipt)
{
    const auto field = receipt.json.FindMember(MapModReceipt::every_map_paks);
    if (field == receipt.json.MemberEnd())
        return {};
    check(field->value.IsArray(), "The mod receipt has a damaged package list");
    std::vector<std::string> out;
    for (const auto &name : field->value.GetArray())
    {
        check(name.IsString(), "The mod receipt has a damaged package list");
        out.emplace_back(name.GetString(), name.GetStringLength());
    }
    return out;
}
void convert(const Path &mod, MapModVpkConvertResult &out, bool dry_run, Changes &changes)
{
    auto receipt = open_mod(mod);
    out.resource_mod = true;
    out.map = receipt.map;
    const auto pak_folder = map_layout_folder("pakFolder");
    const auto level_name = receipt.map + ".rpak", files_name = map_files_pak_name(receipt.map),
               presence_name = map_presence_pak_name(receipt.map);
    const auto level_route = pak_folder + level_name, files_route = pak_folder + files_name,
               presence_route = pak_folder + presence_name,
               preload_route = pak_folder + "preload.rson", requirements_route = std::string(mod_requirements_file);
    out.files_pak = mod / checked_relative(files_route);
    const auto folder = find_vpk_folder(receipt);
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
            own_files |= !receipt.files.contains(lower(path_text(item.path().lexically_relative(mod))));
    if (own_files)
        out.warnings.push_back("The VPK folder holds files RUT did not make, so it stays: " + path_text(folder.path));
    else
        removed.insert(folder.switches.begin(), folder.switches.end());
    for (const auto &key : removed)
        require_unchanged(mod, receipt.files.at(key));
    out.vpk_files = removed.size();

    std::vector<Package> vpks;
    for (const auto &directory : folder.directories)
        vpks.push_back(open_vpk(mod / checked_relative(receipt.files.at(directory).path)));
    const auto members = collect_members(vpks);
    out.members = members.size();
    for (const auto &[name, member] : members)
    {
        out.member_bytes += member.size;
        // Without the plugin the game would find a loose map, start it and fail on the files it lacks, so the copies
        // RUT made leave with the VPKs.
        if (!fs::is_regular_file(mod / checked_relative(name)))
            continue;
        const auto row = receipt.files.find(name);
        if (row == receipt.files.end())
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
        check(!receipt.files.contains(lower(files_route)),
              "The mod already has a package with this name, nothing was changed: " + files_route);
        routes.insert(routes.begin(), {files_route, level_route});
    }
    const auto listed = [&](const std::string &route) { return receipt.files.contains(lower(route)); };
    for (const auto &route : routes)
        if (listed(route))
            require_unchanged(mod, receipt.files.at(lower(route)));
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
    provide(presence_name, map_presence_routes(receipt.map), {});
    if (dry_run)
        return;

    Update update(mod, receipt, changes);
    update.removed = removed;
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
        const auto staged = update.stage(out.files_pak, [&](NewFile &file) {
            write_wrap_pak({}, streams, created, [&](std::span<const std::uint8_t> bytes) { file.write(bytes); });
        });
        verify_pak(staged, members);
        update.add(files_route, staged);
        // The plugin serves the files while the game has the level package loaded, so there must be one.
        if (!listed(level_route))
            update.add(level_route, update.stage_bytes(mod / checked_relative(level_route), empty_pak(created)));
    }
    // The receipt lists the packages in the order of preload.rson, so the presence package follows all others.
    update.add(presence_route,
        update.stage_bytes(mod / checked_relative(presence_route), map_presence_pak(receipt.map, created)));
    update.add(preload_route, update.stage_bytes(mod / checked_relative(preload_route), bytes_of(preload)));
    update.add(requirements_route, update.stage_bytes(mod / checked_relative(requirements_route),
                                        bytes_of(mod_requirements_json(requirements.files))));
    auto every_map = declared_every_map(receipt);
    if (every_map && std::ranges::find(*every_map, presence_name) == every_map->end())
        every_map->push_back(presence_name);
    out.backup_directory = update.publish(every_map, true, out.warnings);
    out.converted = true;
    std::error_code ec;
    for (const auto &key : removed)
        fs::remove((mod / checked_relative(key)).parent_path(), ec); // only when empty
    if (!own_files && fs::exists(mod / folder.path, ec))
        out.warnings.push_back("The empty VPK folder could not be removed: " + path_text(folder.path));
}
void repair(const Path &mod, MapModRepairResult &out, bool dry_run, Changes &changes,
            const std::vector<std::string> &map_paks)
{
    auto receipt = open_mod(mod);
    out.resource_mod = true;
    out.map = receipt.map;
    const auto level_name = lower(receipt.map + ".rpak");
    auto every_map = declared_every_map(receipt);
    const bool lists_done = every_map.has_value();
    if (!lists_done)
    {
        // Earlier mods declare it for the packages whose files the game must see before it opens the map.
        every_map.emplace();
        for (const auto &file : read_mod_requirements(mod).files)
            if (file.with.empty())
                every_map->push_back(file.pak);
    }
    std::set<std::string> global;
    for (const auto &name : *every_map)
        global.insert(lower(name));
    std::set<std::string> declared;
    for (const auto &name : map_paks)
    {
        check(!global.contains(lower(name)), "The mod declares that every map needs this package: " + name);
        declared.insert(lower(name));
    }
    // Each change adds to what the file holds, so a file that was changed after RUT built the mod is repaired too. Its
    // receipt row stays as it is, and with it the difference that shows the change.
    const auto listed = [&](const std::string &route) {
        const auto row = receipt.files.find(lower(route));
        return row != receipt.files.end() && as_built(mod / checked_relative(route), row->second);
    };

    struct Platform
    {
        std::set<std::string> paks; // the map's, by lower-case name
        std::vector<std::string> preload;
    };
    std::map<std::string, Platform> platforms; // by lower-case folder
    std::vector<std::pair<std::string, Bytes>> packages;
    // A package can have copies for other platforms that were added later, for a dedicated server for example.
    std::map<std::string, std::set<std::string>> named; // the map's packages by the folder of all platforms
    for (const auto &[key, file] : receipt.files)
        if (const auto path = checked_relative(key); path_text(path.extension()) == ".rpak")
            named[path_text(path.parent_path().parent_path())].insert(path_text(path.filename()));
    auto missing = declared;
    for (auto &[root, names] : named)
    {
        names.insert(declared.begin(), declared.end());
        if (root.empty() || !fs::is_directory(mod / checked_relative(root)))
            continue;
        std::vector<Path> folders;
        for (const auto &item : fs::directory_iterator(mod / checked_relative(root)))
            if (item.is_directory())
                folders.push_back(item.path());
        std::ranges::sort(folders);
        for (const auto &folder : folders)
            for (const auto &name : names)
            {
                const auto route = root + "/" + path_text(folder.filename()) + "/" + name;
                if (!fs::is_regular_file(mod / checked_relative(route)))
                    continue;
                platforms[lower(path_text(checked_relative(route).parent_path()))].paks.insert(name);
                missing.erase(name);
                const auto view = file_view(mod / checked_relative(route));
                if (resident_model_room(view->span()).empty())
                    continue;
                require_inside(mod, route);
                Bytes bytes(view->span().begin(), view->span().end());
                give_resident_model_room(bytes);
                const auto row = receipt.files.find(lower(route));
                out.model_paks.push_back(row == receipt.files.end() ? route : row->second.path);
                packages.emplace_back(out.model_paks.back(), std::move(bytes));
            }
    }

    check(missing.empty(), "The mod has no such package: " + (missing.empty() ? "" : *missing.begin()));
    std::vector<std::pair<std::string, std::string>> preloads; // path and new text; empty text takes the file out
    std::vector<LevelPak> level;
    const auto text_of = [&](const std::string &route) {
        const auto bytes = read_file(mod / checked_relative(route));
        return std::string(bytes.begin(), bytes.end());
    };
    std::set<std::string> undeclared;
    std::error_code ec; // a row of the user's can be anything
    for (auto &[folder, platform] : platforms)
    {
        const auto route = folder + "/" + PakLists::preload_file;
        if (!fs::is_regular_file(mod / checked_relative(route)))
            continue;
        const auto text = text_of(route);
        const auto context = lower(path_text(path_utf8(folder).filename())) == lower(PakLists::server_platform)
                                 ? PakContext::server
                                 : PakContext::client;
        std::set<std::string> moved;
        for (const auto &row : preload_paks(text))
        {
            const auto name = lower(row);
            if (global.contains(name) || name == level_name)
                continue;
            if (!platform.paks.contains(name))
            {
                if (fs::is_regular_file(mod / path_utf8(folder) / path_utf8(row), ec) && undeclared.insert(name).second)
                    out.warnings.push_back("Added after RUT built the mod, so it still loads on every map: " + row +
                                           ". If only this map needs it, repair the mod with --map-pak " + row);
                continue;
            }
            // Of a repaired mod only what is declared now moves; another row was put back by the user.
            if ((lists_done && !declared.contains(name)) || !moved.insert(name).second)
                continue;
            const auto known = std::ranges::find(level, name, [](const LevelPak &pak) { return lower(pak.name); });
            if (known == level.end())
                level.push_back({row, context});
            else if (known->context != context)
                known->context = PakContext::both;
        }
        if (!moved.empty())
            preloads.emplace_back(route, preload_without(text, moved));
    }
    for (const auto &pak : level)
        out.map_paks.push_back(pak.name);
    if (lists_done && packages.empty() && level.empty())
    {
        out.already = true;
        return;
    }
    std::string list_route, list;
    bool own_list = true;
    if (!level.empty())
    {
        list_route = level_list_route(mod, receipt.map);
        if (list_route == shared_level_list(receipt.map))
            out.warnings.push_back("The mod already has " + list_route +
                                   ", so its packages were added there. The game loads packages of that file twice.");
        if (fs::exists(fs::symlink_status(mod / checked_relative(list_route))))
        {
            list = text_of(list_route);
            own_list = receipt.files.contains(lower(list_route));
        }
        list = level_list_with(std::move(list), level);
    }
    if (dry_run)
        return;

    Update update(mod, receipt, changes);
    for (const auto &[route, bytes] : packages)
        update.add(route, update.stage_bytes(mod / checked_relative(route), bytes), listed(route));
    if (!level.empty())
        update.add(list_route, update.stage_bytes(mod / checked_relative(list_route), bytes_of(list)), own_list);
    // The user may have changed the list: then his file stays his, without the packages that moved.
    for (const auto &[route, text] : preloads)
    {
        const auto row = receipt.files.find(route);
        if (text.empty() && row != receipt.files.end())
            update.removed.insert(route);
        else
            update.add(route,
                       update.stage_bytes(mod / checked_relative(route), bytes_of(text.empty() ? preload_list({}) : text)),
                       listed(route));
    }
    out.backup_directory = update.publish(every_map, false, out.warnings);
    out.repaired = true;
}
Path plain_folder(const Path &folder)
{
    const auto path = fs::absolute(folder).lexically_normal();
    return path.has_filename() ? path : path.parent_path();
}
// Runs a change of 1 mod; a failure puts back what it did.
template <typename Result, typename Work>
bool change_mod(const Path &mod, Result &out, std::string &error, bool dry_run, Work work)
{
    Result result;
    Changes changes;
    error.clear();
    bool good = false;
    try
    {
        work(plain_folder(mod), result, dry_run, changes);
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
struct ModSelection
{
    std::vector<Path> folders;
    std::vector<std::string> map_paks;
    bool every{}, dry_run{};
};
// Args: --mod DIR or --mods DIR, [--dry-run]; of a repair also [--map-pak NAME]..., with --mod.
ModSelection select_mods(std::span<const std::string> args, bool repairs = false)
{
    std::string mod, mods;
    ModSelection out;
    for (std::size_t i = 0; i < args.size(); ++i)
    {
        const auto &key = args[i];
        if (key == "--dry-run")
        {
            out.dry_run = true;
            continue;
        }
        if (repairs && key == "--map-pak")
        {
            check(i + 1 < args.size(), key + " needs the name of a package");
            const auto name = checked_relative(args[++i]);
            check(!name.has_parent_path() && path_text(name.extension()) == ".rpak", "Not the name of a package: " + args[i]);
            out.map_paks.push_back(args[i]);
            continue;
        }
        check(key == "--mod" || key == "--mods", "Unknown option: " + key);
        check(i + 1 < args.size() && !args[i + 1].empty(), key + " needs a folder");
        auto &value = key == "--mod" ? mod : mods;
        check(value.empty(), key + " was given twice");
        value = args[++i];
    }
    check(mod.empty() != mods.empty(), "Give either --mod or --mods");
    out.every = !mods.empty();
    check(!out.every || out.map_paks.empty(), "--map-pak belongs to 1 mod, so give --mod");
    if (!out.every)
        out.folders.push_back(plain_folder(path_utf8(mod)));
    else
        for (const auto &item : fs::directory_iterator(plain_folder(path_utf8(mods))))
            if (item.is_directory())
                out.folders.push_back(item.path());
    std::ranges::sort(out.folders);
    return out;
}
std::string names_json(const std::vector<std::string> &names)
{
    std::string out = "[";
    for (const auto &name : names)
        out += (out.size() > 1 ? "," : "") + json_string(name);
    return out + "]";
}
}
bool convert_map_mod_vpks(const Path &mod, MapModVpkConvertResult &out, std::string &error, bool dry_run)
{
    return change_mod(mod, out, error, dry_run, convert);
}
bool repair_map_mod(const Path &mod, MapModRepairResult &out, std::string &error, bool dry_run,
                    const std::vector<std::string> &map_paks)
{
    return change_mod(mod, out, error, dry_run,
                      [&](const Path &folder, MapModRepairResult &result, bool dry, Changes &changes) {
                          repair(folder, result, dry, changes, map_paks);
                      });
}
namespace
{
// A file of the backup that is neither still in the mod nor as the receipt lists it: RUT did not make it.
std::optional<std::string> file_of_others(const Path &mod, const Path &backup)
{
    const auto receipt = read_receipt(backup);
    check(receipt.has_value(), "The backup has no receipt");
    for (const auto &entry : fs::recursive_directory_iterator(backup))
    {
        if (entry.is_directory())
            continue;
        const auto relative = entry.path().lexically_relative(backup);
        if (relative == path_utf8(MapModReceipt::file))
            continue;
        std::error_code missing;
        if (fs::equivalent(entry.path(), mod / relative, missing))
            continue;
        const auto route = path_text(relative);
        const auto row = receipt->files.find(lower(route));
        if (row == receipt->files.end() || row->second.bytes != entry.file_size() ||
            row->second.sha != sha256_hex(file_view(entry.path())->span()))
            return route;
    }
    return {};
}
// The earlier mod stays only when the user keeps backups of installs, or when it holds a file RUT did not make.
void settle_backup(const Path &mod, Path &backup, std::vector<std::string> &warnings)
{
    if (backup.empty() || runtime_setting_flag("keepInstallBackups", false))
        return;
    try
    {
        if (const auto other = file_of_others(mod, backup))
        {
            warnings.push_back("The backup is kept because RUT did not make this file in it: " + *other);
            return;
        }
        fs::remove_all(backup);
        std::error_code not_empty;
        fs::remove(backup.parent_path(), not_empty);
        backup.clear();
    }
    catch (const std::exception &problem)
    {
        warnings.push_back("The backup could not be deleted: " + path_text(backup) + ": " + problem.what());
    }
}
}
int run_map_mod_repair(std::span<const std::string> args)
{
    try
    {
        const auto selection = select_mods(args, true);
        std::size_t repaired = 0, ready = 0, already = 0, skipped = 0, failed = 0;
        std::ostringstream rows;
        const char *comma = "";
        for (const auto &folder : selection.folders)
        {
            MapModRepairResult result;
            std::string error;
            bool good = false;
            try
            {
                if (selection.every && !read_receipt(folder))
                {
                    ++skipped;
                    continue;
                }
                good = repair_map_mod(folder, result, error, selection.dry_run, selection.map_paks);
                if (good)
                    settle_backup(folder, result.backup_directory, result.warnings);
            }
            catch (const std::exception &problem)
            {
                error = problem.what();
            }
            const char *state = !good             ? "failed"
                                : result.already  ? "nothing to do"
                                : result.repaired ? "repaired"
                                                  : "can be repaired";
            ++(!good ? failed : result.already ? already : result.repaired ? repaired : ready);
            rows << std::exchange(comma, ",") << "{\"mod\":" << json_string(path_text(folder))
                 << ",\"map\":" << json_string(result.map) << ",\"state\":" << json_string(state)
                 << ",\"load_with_the_map\":" << names_json(result.map_paks)
                 << ",\"model_packages\":" << names_json(result.model_paks)
                 << ",\"backup\":" << json_string(path_text(result.backup_directory))
                 << ",\"error\":" << json_string(error) << ",\"warnings\":" << names_json(result.warnings) << '}';
        }
        std::cout << "{\"dry_run\":" << (selection.dry_run ? "true" : "false") << ",\"repaired\":" << repaired
                  << ",\"can_be_repaired\":" << ready << ",\"nothing_to_do\":" << already << ",\"skipped\":" << skipped
                  << ",\"failed\":" << failed << ",\"mods\":[" << rows.str() << "]}\n";
        return failed ? 2 : 0;
    }
    catch (const std::exception &problem)
    {
        std::cerr << "Map mod repair: " << problem.what() << '\n';
        return 2;
    }
}
int run_map_mod_vpk_convert(std::span<const std::string> args)
{
    try
    {
        const auto selection = select_mods(args);
        const bool dry_run = selection.dry_run;
        std::size_t converted = 0, ready = 0, already = 0, skipped = 0, failed = 0;
        std::ostringstream rows;
        const char *comma = "";
        for (const auto &folder : selection.folders)
        {
            MapModVpkConvertResult result;
            std::string error;
            bool good = false;
            try
            {
                if (selection.every && !read_receipt(folder))
                {
                    ++skipped;
                    continue;
                }
                good = convert_map_mod_vpks(folder, result, error, dry_run);
                if (good)
                    settle_backup(folder, result.backup_directory, result.warnings);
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

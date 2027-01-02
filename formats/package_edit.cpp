#include "formats/package_edit.hpp"
#include "foundation/package_time.hpp"
#include "formats/rpak.hpp"
#include "formats/scratch.hpp"
#include "foundation/job_log.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/load_trace.hpp"
#include "foundation/map_pak_lists.hpp"
#include "foundation/publish_rename.hpp"
#include "foundation/runtime_settings.hpp"
#include "foundation/spawn.hpp"
#include "vendor/rapidjson/document.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>

namespace rsr
{
namespace
{
constexpr std::size_t package_bytes = 128;
constexpr const char *catalogue_type = "Ptch";
constexpr const char *catalogue_file = "patch_master.rpak"; // the engine opens the game's catalogue by this name
// The engine starts in this level: its package is loaded beside those of the mods, not after them.
constexpr const char *first_level = "mp_lobby";

std::string token()
{
    return std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
}
void write_new(const fs::path &file, std::span<const std::uint8_t> bytes)
{
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.flush();
    if (!out)
        throw Error("Could not write " + path_text(file) + ". Is the drive full?");
}
struct Scratch
{
    fs::path folder;
    explicit Scratch(std::string_view name) : folder(new_scratch_folder(name)) {}
    ~Scratch()
    {
        std::error_code ec;
        fs::remove_all(folder, ec);
    }
};
fs::path packer_program(fs::path packer)
{
    if (packer.empty())
        packer = install_root() / "modules/RePackage/repackage/bin/RePackage.exe";
    std::error_code ec;
    if (!fs::is_regular_file(packer, ec))
        throw Error("RePackage.exe was not found at " + path_text(packer));
    return packer;
}
// Runs the packer to its end. Its last line is the reason when it fails.
void run_packer(const fs::path &packer, const std::wstring &arguments)
{
    struct Handle
    {
        HANDLE value = nullptr;
        ~Handle()
        {
            if (value && value != INVALID_HANDLE_VALUE)
                CloseHandle(value);
        }
    };
    SECURITY_ATTRIBUTES shared{sizeof shared, nullptr, TRUE};
    Handle job{CreateJobObjectW(nullptr, nullptr)}, read, write;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job.value || !SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof limits) ||
        !CreatePipe(&read.value, &write.value, &shared, 0) ||
        !SetHandleInformation(read.value, HANDLE_FLAG_INHERIT, 0))
        throw Error("RePackage.exe could not be started");
    STARTUPINFOW start{sizeof start};
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdOutput = start.hStdError = write.value;
    PROCESS_INFORMATION process{};
    auto command = L"\"" + packer.wstring() + L"\" " + arguments;
    if (!spawn_process(packer.c_str(), command.data(), CREATE_NO_WINDOW, nullptr, start, process, job.value))
        throw Error("RePackage.exe could not be started (Windows " + std::to_string(GetLastError()) + ")");
    Handle program{process.hProcess}, thread{process.hThread};
    CloseHandle(std::exchange(write.value, nullptr));
    std::string text;
    char part[4096];
    {
        const map::PermitPause pause; // the core belongs to the program now
        for (DWORD count = 0; ReadFile(read.value, part, sizeof part, &count, nullptr) && count;)
        {
            text.append(part, count);
            job_log::beat();
        }
        WaitForSingleObject(program.value, INFINITE);
    }
    DWORD code = 1;
    GetExitCodeProcess(program.value, &code);
    if (!code)
        return;
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
        text.pop_back();
    if (const auto line = text.rfind('\n'); line != text.npos)
        text.erase(0, line + 1);
    if (const std::string_view own = "RePackage: "; text.starts_with(own))
        text.erase(0, own.size());
    throw Error(text.empty() ? "RePackage.exe stopped with code " + std::to_string(code) : text);
}
// The image as the packer reads it, and what its handles stand for.
std::vector<std::string> stream_names(const Bytes &image, bool optional)
{
    const View view{image};
    std::size_t begin = package_bytes, size = view.u16(72);
    if (optional)
        begin += size, size = view.u16(74);
    std::vector<std::string> names;
    std::string name;
    for (const auto c : view.slice(begin, size).bytes)
        if (c)
            name += static_cast<char>(c);
        else if (!name.empty())
            names.push_back(std::exchange(name, {}));
    return names;
}
bool same_content(const fs::path &a, const fs::path &b)
{
    std::error_code ec;
    if (fs::equivalent(a, b, ec) && !ec)
        return true;
    if (fs::file_size(a, ec) != fs::file_size(b, ec) || ec)
        return false;
    const auto digest = [](const fs::path &file) {
        return sha256_stream([&](const Sha256Sink &sink) {
            std::ifstream in(file, std::ios::binary);
            std::vector<char> part(1 << 20);
            while (in.read(part.data(), static_cast<std::streamsize>(part.size())), in.gcount())
                sink({reinterpret_cast<const std::uint8_t *>(part.data()), static_cast<std::size_t>(in.gcount())});
            if (!in.eof())
                throw Error("Could not read " + path_text(file));
        });
    };
    return digest(a) == digest(b);
}
unsigned version_of(const RpakChain &chain)
{
    return View{chain.inputs.front().source_header}.u16(4);
}

// The packages are still the ones that were read.
void unchanged(const EditedPackage &edited)
{
    verify_rpak_chain_sources(edited.result);
    for (const auto &source : edited.sources)
        verify_rpak_chain_sources(source);
}

struct Catalogue
{
    std::uint64_t guid = 0;
    std::map<std::string, unsigned> newest; // lower-case file name of the package, number of its newest patch
};
std::optional<Catalogue> read_catalogue(const fs::path &file)
{
    if (!rpak_may_contain_type(file, catalogue_type))
        return {};
    const auto package = open_rpak(file);
    for (const auto &asset : package.assets)
        if (asset.type == catalogue_type)
        {
            const auto text = export_rpak(package, asset, false).files.at(0).bytes;
            rapidjson::Document json;
            json.Parse(reinterpret_cast<const char *>(text.data()), text.size());
            if (json.HasParseError())
                throw Error("The patch catalogue of " + path_text(file) + " could not be read");
            Catalogue result{asset.guid, {}};
            for (const auto &row : json["entries"].GetArray())
                result.newest[lower(row["name"].GetString())] = row["version"].GetUint();
            return result;
        }
    return {};
}
Bytes catalogue_package(const Catalogue &catalogue, unsigned version, const std::string &name, const fs::path &packer)
{
    const Scratch scratch("patch-catalogue");
    auto json = std::format("{{\"version\":{},\"name\":{},\"assetsDir\":\".\",\"outputDir\":\".\",\"files\":[{{\"_type\":"
                            "\"{}\",\"_path\":\"patches.rpak\",\"$guid\":\"0x{}\",\"entries\":[",
                            version, json_string(name), catalogue_type, hex64(catalogue.guid));
    for (bool first = true; const auto &[package, number] : catalogue.newest)
    {
        json += std::format("{}{{\"name\":{},\"version\":{}}}", first ? "" : ",", json_string(package), number);
        first = false;
    }
    json += "]}]}";
    const auto manifest = scratch.folder / "catalogue.json";
    write_new(manifest, {reinterpret_cast<const std::uint8_t *>(json.data()), json.size()});
    pack_manifest(manifest, packer);
    const auto file = scratch.folder / path_utf8(name + ".rpak");
    const auto written = read_catalogue(file);
    if (!written || written->guid != catalogue.guid || written->newest != catalogue.newest)
        throw Error("The patch catalogue does not give its entries back");
    return read_file(file);
}
// <root>/paks/<platform>: the game folder or the mod that brings the package.
fs::path content_root(const fs::path &folder)
{
    const auto paks = folder.parent_path();
    return lower(path_text(paks.filename())) == "paks" ? paks.parent_path() : fs::path();
}
std::string catalogue_name(const fs::path &folder, const std::string &family)
{
    const auto root = content_root(folder);
    auto name = lower(root.empty() ? family : path_text(root.filename())) + "_patches";
    for (auto &c : name)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-')
            c = '_';
    return name;
}
// result is made now, from the files of base.
void follows(RpakChain &result, const RpakChain &base)
{
    renew_package_time(result.image);
    result.normalized_sha256 = sha256_hex(result.image);
    result.selected_path = base.selected_path;
    result.family = base.family;
    result.inputs = base.inputs;
}
}

EditedPackage edited_from(const fs::path &package, const Bytes &changed)
{
    const Scratch scratch("package-change");
    const auto file = scratch.folder / package.filename();
    write_new(file, changed);
    EditedPackage edited;
    edited.base = open_rpak_family(package);
    edited.result = open_rpak_family(file);
    follows(edited.result, edited.base);
    edited.result.streams = edited.base.streams;
    return edited;
}
void pack_manifest(const fs::path &manifest, fs::path packer)
{
    run_packer(packer_program(std::move(packer)), L"\"" + manifest.wstring() + L"\"");
}
EditedPackage edit_package(const PackageChange &change, fs::path packer)
{
    packer = packer_program(std::move(packer));
    if (change.put.empty() && change.take.empty())
        throw Error("Nothing to change was given");
    const Scratch scratch("package-edit");
    EditedPackage edited;
    edited.base = open_rpak_family(change.package);
    const auto version = version_of(edited.base);

    std::string arguments;
    const auto line = [&](const std::string &text) { arguments += text + '\n'; };
    const auto image = [&](const RpakChain &chain, std::size_t index) {
        const auto file = scratch.folder / std::format("{}.rpak", index);
        write_new(file, chain.image);
        return path_text(file);
    };
    line(image(edited.base, 0));
    std::vector<ChainStreamReference> offered = edited.base.streams;
    for (std::size_t i = 0; i < change.put.size(); ++i)
    {
        const auto &put = change.put[i];
        auto source = open_rpak_family(put.package);
        if (version_of(source) != version)
            throw Error(std::format("{} is an RPAK of version {} and {} of version {}. Port the assets with RePort first",
                                    path_text(put.package.filename()), version_of(source),
                                    path_text(change.package.filename()), version));
        line("--put");
        line(image(source, i + 1));
        for (const auto &[there, here] : put.assets)
            line(std::format("0x{}=0x{}", hex64(there), hex64(here)));
        offered.insert(offered.end(), source.streams.begin(), source.streams.end());
        source.image = {};
        source.ranges = {};
        edited.sources.push_back(std::move(source));
    }
    if (!change.take.empty())
        line("--take");
    for (const auto guid : change.take)
        line("0x" + hex64(guid));
    // Version 7 has room for 13 page counts of its stream groups, version 8 for 4.
    line("--streams");
    line(version == 7 ? "13" : "4");
    line("--output");
    const auto output = scratch.folder / "edited.rpak";
    line(path_text(output));
    const auto list = scratch.folder / "arguments.txt";
    write_new(list, {reinterpret_cast<const std::uint8_t *>(arguments.data()), arguments.size()});
    run_packer(packer, L"-edit \"@" + list.wstring() + L"\"");

    auto &result = edited.result;
    result.image = read_file(output);
    follows(result, edited.base);
    for (const bool optional : {false, true})
    {
        auto &names = optional ? result.optional_streams : result.mandatory_streams;
        names = stream_names(result.image, optional);
        for (std::size_t handle = 0; handle < names.size(); ++handle)
        {
            const auto leaf = lower(path_text(path_utf8(names[handle]).filename()));
            const ChainStreamReference *found = nullptr;
            for (const auto &stream : offered)
                if (lower(path_text(stream.path.filename())) == leaf)
                {
                    if (!found)
                        found = &stream;
                    else if (!same_content(found->path, stream.path))
                        throw Error(path_text(found->path) + " and " + path_text(stream.path) +
                                    " have the same name and different content. Give 1 of them another name first");
                }
            if (!found)
                throw Error("The changed package names a STARPAK of none of the packages: " + names[handle]);
            result.streams.push_back({names[handle], found->path, handle, optional});
            if (std::ranges::none_of(edited.base.streams, [&](const auto &stream) {
                    return lower(path_text(stream.path.filename())) == leaf;
                }) &&
                std::ranges::find(edited.new_streams, found->path) == edited.new_streams.end())
                edited.new_streams.push_back(found->path);
        }
    }
    unchanged(edited);
    return edited;
}
fs::path save_package_copy(const EditedPackage &edited, const fs::path &folder)
{
    unchanged(edited);
    return save_flattened_rpak_chain(edited.result, folder, "_patched_");
}
bool game_opens(const fs::path &package)
{
    std::error_code ec;
    const auto folder = package.parent_path();
    auto file = folder / catalogue_file;
    // A dedicated server has its own package folder and reads the list of the game beside it.
    for (fs::directory_iterator it(folder.parent_path(), ec), end; !ec && !fs::exists(file) && it != end; it.increment(ec))
        if (fs::exists(it->path() / catalogue_file))
            file = it->path() / catalogue_file;
    if (!fs::is_regular_file(file, ec))
        return true;
    static std::mutex mutex;
    static std::map<fs::path, std::pair<fs::file_time_type, std::optional<Catalogue>>> read;
    std::lock_guard lock(mutex);
    const auto time = fs::last_write_time(file, ec);
    auto known = read.find(file);
    if (known == read.end() || known->second.first != time)
    {
        std::optional<Catalogue> list;
        try
        {
            list = read_catalogue(file);
        }
        catch (const std::exception &error)
        {
            load_trace("rpak: the patch list " + path_text(file) + " cannot be read: " + error.what());
        }
        known = read.insert_or_assign(file, std::pair{time, std::move(list)}).first;
    }
    const auto &list = known->second.second;
    if (!list)
        return true;
    unsigned long number = 0;
    auto family = package_family_name(package, &number);
    const auto entry = list->newest.find(lower(path_text(fs::path(family + L".rpak"))));
    const unsigned long opened = entry == list->newest.end() ? 0 : entry->second;
    return number == opened ||
           !fs::exists(folder / (opened ? std::format(L"{}({:02}).rpak", family, opened) : family + L".rpak"), ec);
}
bool game_package_folder(const fs::path &folder)
{
    std::error_code ec;
    return fs::exists(folder / catalogue_file, ec);
}
fs::path replace_with_backup(const fs::path &file, const Bytes &original, const Bytes &bytes,
                             const std::function<void(const fs::path &)> &check)
{
    const auto number = token();
    auto temporary = file, backup = file;
    temporary += ".rsr-write-" + number;
    backup += ".bak-" + number;
    if (fs::exists(temporary) || fs::exists(backup))
        throw Error("The names for the new file and the backup are taken: " + path_text(backup));
    bool replacing = false;
    try
    {
        own_scratch(temporary);
        write_new(temporary, bytes);
        if (read_file(temporary) != bytes)
            throw Error("The new file does not read back: " + path_text(temporary));
        check(temporary);
        if (read_file(file) != original)
            throw Error(path_text(file) + " changed since it was opened. Open it again");
        replacing = true;
        if (!ReplaceFileW(file.c_str(), temporary.c_str(), backup.c_str(), 0, nullptr, nullptr))
        {
            const auto error = GetLastError();
            std::error_code ec;
            if (!fs::exists(file) && fs::exists(backup))
                fs::copy_file(backup, file, fs::copy_options::none, ec);
            throw Error(std::format("{} could not be replaced (Windows {}). Kept: {} and {}", path_text(file), error,
                                    path_text(backup), path_text(temporary)));
        }
        if (read_file(backup) != original || read_file(file) != bytes)
            throw Error("The replaced file does not read back. The backup is " + path_text(backup));
        return backup;
    }
    catch (...)
    {
        std::error_code ec;
        if (!replacing)
            fs::remove(temporary, ec);
        throw;
    }
}
fs::path overwrite_package(const EditedPackage &edited)
{
    const auto &file = edited.base.selected_path;
    const auto folder = file.parent_path();
    if (game_package_folder(folder))
        throw Error(path_text(file.filename()) + " belongs to the game and is not overwritten. Save a patched copy");
    unchanged(edited);
    std::vector<fs::path> created;
    try
    {
        for (const auto &stream : edited.new_streams)
        {
            const auto target = folder / stream.filename();
            if (fs::exists(target))
            {
                if (!same_content(stream, target))
                    throw Error("Another file has the name of a new STARPAK: " + path_text(target));
                continue;
            }
            created.push_back(target);
            fs::copy_file(stream, target);
            if (!same_content(stream, target))
                throw Error("The copy of a STARPAK differs: " + path_text(target));
        }
        return replace_with_backup(file, read_file(file), serialize_flattened_rpak_chain(edited.result),
                                   [&](const fs::path &written) { (void)open_rpak_family(written); });
    }
    catch (...)
    {
        std::error_code ec;
        for (const auto &path : created)
            fs::remove(path, ec);
        throw;
    }
}
fs::path game_of_mod(const fs::path &folder)
{
    std::error_code ec;
    const auto root = content_root(fs::weakly_canonical(folder, ec));
    for (auto at = root.parent_path(); at.has_relative_path(); at = at.parent_path())
        if (game_package_folder(at / "paks" / folder.filename()))
            return at;
    return {};
}
bool loads_after_mods(const fs::path &package, const fs::path &folder)
{
    auto family = lower(path_text(package_family_name(package)));
    if (family == first_level)
        return false;
    std::set<fs::path> roots;
    std::error_code ec;
    for (const auto &from : {package.parent_path(), folder})
        for (auto at = from.empty() ? fs::path() : content_root(fs::weakly_canonical(from, ec)); at.has_relative_path();
             at = at.parent_path())
            if (at == content_root(fs::weakly_canonical(from, ec)) || game_package_folder(at / "paks" / from.filename()))
                roots.insert(at);
    const auto map_archive = "_" + family + ".bsp.pak000_dir.vpk";
    for (const auto &root : roots)
    {
        for (fs::directory_iterator at(root / "vpk", ec), end; !ec && at != end; at.increment(ec))
            if (lower(path_text(at->path().filename())).ends_with(map_archive))
                return true;
        for (const auto &settings :
             {root / map::PakLists::level_folder, root / "platform" / map::PakLists::level_folder,
              root / path_utf8(map::own_level_list(path_text(root.filename()), "any")).parent_path()})
            for (fs::directory_iterator at(settings, ec), end; !ec && at != end; at.increment(ec))
            {
                if (lower(path_text(at->path().extension())) != map::PakLists::level_suffix)
                    continue;
                if (lower(path_text(at->path().stem())) == family)
                    return true;
                try
                {
                    const auto text = read_file(at->path());
                    for (const auto &pak : map::level_paks({reinterpret_cast<const char *>(text.data()), text.size()}))
                        if (lower(path_text(path_utf8(pak.name).stem())) == family)
                            return true;
                }
                catch (const Error &)
                {
                    // A list that cannot be read shows nothing about this package.
                }
            }
    }
    return false;
}
SavedPatch save_next_patch(const EditedPackage &edited, const fs::path &chosen, fs::path packer)
{
    packer = packer_program(std::move(packer));
    if (chosen.empty())
        throw Error("Choose the package folder of a mod");
    fs::create_directories(chosen);
    const auto folder = fs::canonical(chosen);
    if (game_package_folder(folder))
        throw Error("This is the game's own package folder. Choose the package folder of a mod");
    unchanged(edited);
    const auto patch = next_rpak_patch(edited.base, edited.result.image);
    SavedPatch saved;
    saved.file = folder / path_utf8(patch.name);
    if (fs::exists(saved.file))
        throw Error(patch.name + " is in this folder already. Open that file to add the next patch to it");
    for (const auto &needed : patch.needs)
        if (!same_content(needed, beside_package(saved.file, needed.filename())))
            throw Error("The patch needs " + path_text(needed.filename()) +
                        ", which is neither in this folder nor in the game it belongs to. Choose the package folder "
                        "of a mod in that game");
    if (reconstruct_rpak_chain(saved.file, patch.file).image != edited.result.image)
        throw Error("The patch file does not give the changed package back. Nothing was saved");

    // The mod's catalogue so far, else that of the game.
    const auto preload_file = folder / map::PakLists::preload_file;
    const auto preload_bytes = fs::exists(preload_file) ? read_file(preload_file) : Bytes();
    const std::string preload(preload_bytes.begin(), preload_bytes.end());
    std::optional<Catalogue> catalogue;
    for (const auto &name : map::preload_paks(preload))
        if (const auto file = folder / path_utf8(name).filename(); !catalogue && fs::is_regular_file(file))
            if (catalogue = read_catalogue(file); catalogue)
                saved.catalogue = file;
    std::optional<Catalogue> stock;
    for (const auto &from : {saved.file, edited.base.selected_path})
        if (const auto file = beside_package(from, catalogue_file); !stock && fs::is_regular_file(file))
            stock = read_catalogue(file);
    if (!stock)
        throw Error(std::string(catalogue_file) + " of the game was not found. The game needs its entries beside the "
                                                  "new one. Save a patched copy, or choose a mod in the game folder");
    if (catalogue && catalogue->guid != stock->guid)
        throw Error(path_text(saved.catalogue) + " is not a catalogue of this game");
    if (!catalogue)
    {
        catalogue = Catalogue{stock->guid, {}};
        saved.catalogue = folder / path_utf8(catalogue_name(folder, edited.base.family) + ".rpak");
        if (fs::exists(saved.catalogue))
            throw Error(path_text(saved.catalogue) + " exists and is not listed in " + map::PakLists::preload_file);
    }
    for (const auto &[name, number] : stock->newest)
        catalogue->newest[name] = std::max(catalogue->newest[name], number);
    catalogue->newest[lower(edited.base.family) + ".rpak"] = patch.number;
    const auto version = version_of(edited.base);
    const auto catalogue_bytes =
        catalogue_package(*catalogue, version, path_text(saved.catalogue.stem()), packer);

    const auto stage = folder / (".rsr-patch-" + token());
    if (!fs::create_directory(stage))
        throw Error("Could not create " + path_text(stage));
    own_scratch(stage);
    std::vector<fs::path> created;
    bool catalogue_changed = false;
    const auto old_catalogue = fs::exists(saved.catalogue) ? read_file(saved.catalogue) : Bytes();
    try
    {
        std::vector<std::pair<fs::path, fs::path>> moves;
        for (const auto &stream : edited.new_streams)
        {
            const auto target = folder / stream.filename();
            if (fs::exists(target))
            {
                if (!same_content(stream, target))
                    throw Error("Another file has the name of a new STARPAK: " + path_text(target));
                continue;
            }
            fs::copy_file(stream, stage / stream.filename());
            if (!same_content(stream, stage / stream.filename()))
                throw Error("The copy of a STARPAK differs: " + path_text(stream));
            moves.emplace_back(stage / stream.filename(), target);
            saved.streams.push_back(target);
        }
        write_new(stage / saved.file.filename(), patch.file);
        moves.emplace_back(stage / saved.file.filename(), saved.file);
        write_new(stage / saved.catalogue.filename(), catalogue_bytes);
        for (const auto &[from, to] : moves)
        {
            created.push_back(to);
            publish_rename(from, to);
        }
        // From here on the game would use the patch.
        catalogue_changed = true;
        publish_rename(stage / saved.catalogue.filename(), saved.catalogue);
        const auto listed = map::preload_with(preload, path_text(saved.catalogue.filename()));
        if (listed != preload)
        {
            write_new(stage / map::PakLists::preload_file,
                      {reinterpret_cast<const std::uint8_t *>(listed.data()), listed.size()});
            publish_rename(stage / map::PakLists::preload_file, preload_file);
        }
        saved.listed = true;
        std::error_code ec;
        fs::remove_all(stage, ec);
        return saved;
    }
    catch (...)
    {
        std::error_code ec;
        for (const auto &path : created)
            fs::remove(path, ec);
        if (catalogue_changed)
        {
            if (old_catalogue.empty())
                fs::remove(saved.catalogue, ec);
            else
                write_new(saved.catalogue, old_catalogue);
        }
        fs::remove_all(stage, ec);
        throw;
    }
}
}

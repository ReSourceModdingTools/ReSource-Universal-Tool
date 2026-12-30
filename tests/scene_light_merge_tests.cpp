// Offline tests of the merge that lights the menu scene in any map.
// scene_light_merge_tests <scene folder> <maps folder> [<mod folder with lit maps>]
// <scene folder> holds what formats/menu_scene_lighting/scene_pack.py makes. Every BSP somewhere inside <maps folder>
// is merged and checked. A map that <mod folder> has lit already, by build_scene, must come out the same.
#include <algorithm>
#include <functional>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include "foundation/guid.hpp"
#include "formats/scene_light_merge.hpp"
#include "foundation/plugin_mods.hpp"
#include "plugins/rpak_only_maps/rpak_only_maps_core.hpp"

namespace
{
namespace fs = std::filesystem;
using scene_light::Bytes;
constexpr std::size_t archive = 16 + 0x28 * 16, gameLump = 0x23;

std::optional<Bytes> load(const fs::path &path, std::uint64_t at = 0, std::uint64_t size = ~0ull)
{
    std::error_code gone;
    const auto all = fs::file_size(path, gone);
    if (gone)
        return {};
    Bytes data(std::size_t((std::min)(size, all > at ? all - at : 0)));
    std::ifstream in(path, std::ios::binary);
    in.seekg(std::streamoff(at));
    in.read(reinterpret_cast<char *>(data.data()), std::streamsize(data.size()));
    return data;
}
template <class T> T get(const Bytes &data, std::size_t at)
{
    T value;
    if (at + sizeof(T) > data.size())
        throw std::runtime_error("a record ends outside its lump");
    std::memcpy(&value, data.data() + at, sizeof(T));
    return value;
}
void need(bool ok, const char *what)
{
    if (!ok)
        throw std::runtime_error(what);
}
}

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::cout << "SKIP: give <scene or mod folder> <maps folder> [<mod folder with lit maps>]\n";
        return 0;
    }
    // The scene as files, or the mod that ships it.
    std::shared_ptr<const mod_packages::PakOnDisk> pak;
    std::string folder;
    mod_packages::readRows({argv[1]}, "", 0, "sceneLights", [](const std::string &) {}, [&](const mod_packages::Row &row) {
        pak = row.pak;
        folder = modfiles::gameName(row.json["folder"].GetString());
    });
    const auto scene = scene_light::readScene([&](const std::string &name) -> std::optional<Bytes> {
        if (!pak)
            return load(fs::path(argv[1]) / name);
        const auto file = pak->open(rsr::string_to_guid(folder + "/" + name));
        return file ? std::optional(Bytes(file->data, file->data + file->size)) : std::nullopt;
    });
    const auto lit = argc > 3 ? rpak_only_maps::readStore({argv[3]}, [](const std::string &) {}) : rpak_only_maps::Store();
    int failures = 0, compared = 0, maps = 0;
    for (const auto &entry : fs::recursive_directory_iterator(argv[2], fs::directory_options::skip_permission_denied))
    {
        if (!entry.is_regular_file() || entry.path().extension() != ".bsp")
            continue;
        const auto root = entry.path().parent_path().parent_path();
        const auto name = "maps/" + modfiles::lower(entry.path().filename().string());
        std::string note;
        try
        {
            const auto read = [&](const std::string &file) { return load(root / file); };
            const auto bsp = [&](std::uint64_t at, std::uint64_t size) { return *load(entry.path(), at, size); };
            const auto merged = scene_light::merge(scene, name, bsp, read);
            ++maps;
            if (merged.present)
            {
                std::cout << "PASS " << entry.path().string() << " has the scene already\n";
                continue;
            }
            scene_light::check(scene, name, merged, bsp, read);
            const auto &cubemap = merged.files.at(scene_light::cubemapName(name));
            const auto frames = get<std::uint16_t>(cubemap, 24);
            note = std::to_string(frames) + " cubemaps, height " + std::to_string(int(merged.height));
            const auto packed = merged.files.find(name + ".0028.bsp_lump");
            const auto holds = [&](const auto *from, const auto *to) {
                return std::search(from, to, std::boyer_moore_horspool_searcher(cubemap.begin(), cubemap.end())) != to;
            };
            const auto place = get<std::uint32_t>(bsp(archive, 4), 0);
            // An archive that never held the cubemap only moves out of the BSP.
            if (packed != merged.files.end() && (read(packed->first) || bsp(place, packed->second.size()) != packed->second))
            {
                need(holds(packed->second.data(), packed->second.data() + packed->second.size()),
                     "the zip archive lacks the cubemap");
                note += ", in its archive";
            }
            if (lit.find(name))
            {
                auto files = merged.files;
                files[name] = merged.header;
                for (const auto &[file, data] : files)
                {
                    const auto found = lit.find(file);
                    const auto want = found ? found->pak->open(found->guid) : std::nullopt;
                    const auto own = want ? std::nullopt : read(file);
                    if (want && file.ends_with(".0028.bsp_lump") && holds(want->data, want->data + want->size))
                        continue; // that builder makes a new archive with another order of its records
                    // That builder also puts the cubemap in the map's zip archive. The plugin serves it by its name.
                    auto mine = data;
                    if (want && file == name && want->size == mine.size())
                    {
                        std::copy_n(want->data + archive, 16, mine.begin() + archive);
                    }
                    // That builder left the places of the BSP in the game lump's table; check() checked ours.
                    if (want && file == name + ".0023.bsp_lump" && want->size == mine.size() && mine.size() >= 4)
                    {
                        const auto was = get<std::uint32_t>(bsp(16 + gameLump * 16, 4), 0);
                        for (std::size_t at = 12; at + 8 <= mine.size() && at < 4 + get<std::uint32_t>(mine, 0) * std::size_t(16); at += 16)
                        {
                            const auto moved = get<std::uint32_t>(mine, at) + was;
                            if (!std::memcmp(&moved, want->data + at, 4))
                                std::memcpy(&mine[at], &moved, 4);
                        }
                    }
                    if (want ? want->size == mine.size() && !std::memcmp(want->data, mine.data(), mine.size())
                             : own ? *own == data : data.empty())
                        continue;
                    if (want && want->size == mine.size())
                        for (std::size_t i = 0; i < mine.size(); ++i)
                            if (mine[i] != want->data[i])
                            {
                                note += "\n     first difference at " + std::to_string(i);
                                break;
                            }
                    note += "\n     DIFFERS " + file + (want || own ? "" : " (not in the lit map)");
                    ++failures;
                }
                note += ", compared";
                ++compared;
            }
            std::cout << "PASS " << entry.path().string() << ": " << note << (merged.note.empty() ? "" : ", ")
                      << merged.note << '\n';
        }
        catch (const std::exception &error)
        {
            std::cout << "FAIL " << entry.path().string() << ": " << error.what() << '\n';
            ++failures;
        }
    }
    std::cout << maps << " maps, " << compared << " compared, " << failures << " failures\n";
    return failures != 0;
}
